#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <random>
#include <vector>

#include "dsp/DcBlocker.h"
#include "dsp/PitchDetector.h"

#define CHECK(cond)                                                                         \
    do                                                                                      \
    {                                                                                       \
        if (!(cond))                                                                        \
        {                                                                                   \
            std::cerr << "FAILED: " << #cond << " at line " << __LINE__ << std::endl;       \
            std::exit(1);                                                                   \
        }                                                                                   \
    } while (false)

namespace
{
constexpr double kTwoPi = 6.28318530717958647692;

void checkDecimationAndSizes(double sr, int expectedD, int expectedLatency, int expectedHop)
{
    sdtune::PitchDetector pd;
    pd.prepare(sr);
    CHECK(pd.getDecimationFactor() == expectedD);
    CHECK(pd.getLatencySamples() == expectedLatency);
    CHECK(pd.getHopSamples() == expectedHop);
    CHECK(pd.getYinWindowLen() <= 738);
    CHECK(pd.getEffectiveSampleRate() >= 44000.0 && pd.getEffectiveSampleRate() <= 48100.0);
}

void checkPitchAccuracy(double sr, double freqHz, double maxCentsErr)
{
    sdtune::DcBlocker dc;
    sdtune::PitchDetector pd;
    dc.prepare(sr);
    pd.prepare(sr);

    const int totalSamples = static_cast<int>(sr * 0.25);
    double phase = 0.0;
    const double phaseInc = kTwoPi * freqHz / sr;

    int voicedCount = 0;
    double maxObservedErr = 0.0;

    for (int n = 0; n < totalSamples; ++n)
    {
        float sig = static_cast<float>(0.6 * std::sin(phase));
        if (freqHz * 2.0 < sr * 0.4) sig += static_cast<float>(0.25 * std::sin(2.0 * phase));
        if (freqHz * 3.0 < sr * 0.4) sig += static_cast<float>(0.10 * std::sin(3.0 * phase));

        float r = sig;
        dc.processSample(sig, r);
        const bool hop = pd.pushSample(sig, n);

        if (hop && n > static_cast<int>(sr * 0.08))
        {
            const auto& res = pd.getLastResult();
            CHECK(res.voiced);
            const double centErr = std::abs(1200.0 * std::log2(static_cast<double>(res.f0Hz) / freqHz));
            maxObservedErr = std::max(maxObservedErr, centErr);
            CHECK(centErr <= maxCentsErr);
            ++voicedCount;
        }

        phase += phaseInc;
        if (phase >= kTwoPi) phase -= kTwoPi;
    }

    CHECK(voicedCount > 10);
    std::cout << "  [OK] sr=" << sr << " Hz, f0=" << freqHz
              << " Hz -> max err = " << maxObservedErr << " cents\n";
}

void checkOctaveHysteresis()
{
    const double sr = 48000.0;
    sdtune::PitchDetector pd;
    pd.prepare(sr);

    double p1 = 0.0;
    int64_t nWrite = 0;
    for (int i = 0; i < static_cast<int>(sr * 0.12); ++i, ++nWrite)
    {
        const float x = static_cast<float>(0.6 * std::sin(p1) + 0.15 * std::sin(2.0 * p1));
        pd.pushSample(x, nWrite);
        p1 += kTwoPi * 220.0 / sr;
    }
    CHECK(pd.getLastResult().voiced);
    CHECK(std::abs(1200.0 * std::log2(pd.getLastResult().f0Hz / 220.0)) < 5.0);

    for (int i = 0; i < static_cast<int>(sr * 0.08); ++i, ++nWrite)
    {
        const float x = static_cast<float>(0.32 * std::sin(p1) + 0.55 * std::sin(2.0 * p1));
        const bool hop = pd.pushSample(x, nWrite);
        if (hop && i > static_cast<int>(sr * 0.035))
        {
            const auto& res = pd.getLastResult();
            CHECK(res.voiced);
            CHECK(res.f0Hz < 260.0f && res.f0Hz > 190.0f);
        }
        p1 += kTwoPi * 220.0 / sr;
    }
    std::cout << "  [OK] Octave hysteresis preserved fundamental\n";
}

void checkVoicingGateAndSibilance()
{
    const double sr = 48000.0;
    sdtune::PitchDetector pd;
    pd.prepare(sr);

    int64_t nWrite = 0;
    double p = 0.0;

    for (int i = 0; i < static_cast<int>(sr * 0.10); ++i, ++nWrite)
    {
        const float x = static_cast<float>(0.5 * std::sin(p));
        pd.pushSample(x, nWrite);
        p += kTwoPi * 330.0 / sr;
    }
    CHECK(pd.getLastResult().voiced);
    const float heldFreq = pd.getLastResult().f0Hz;

    std::mt19937 rng(12345);
    std::uniform_real_distribution<double> dist(-1.0, 1.0);
    double sPhase = 0.0;
    float frozenUnvoicedF0 = -1.0f;
    int unvoicedCheckCount = 0;

    for (int i = 0; i < static_cast<int>(sr * 0.08); ++i, ++nWrite)
    {
        const float s = static_cast<float>(0.35 * std::sin(sPhase) + 0.20 * dist(rng));
        const bool hop = pd.pushSample(s, nWrite);
        sPhase += kTwoPi * 7500.0 / sr;
        if (hop && i > static_cast<int>(sr * 0.04))
        {
            const auto& res = pd.getLastResult();
            CHECK(!res.voiced);
            if (frozenUnvoicedF0 < 0.0f)
                frozenUnvoicedF0 = res.f0Hz;
            // Pitch MUST stay frozen across unvoiced hops and remain near held pre-sibilance 330 Hz
            CHECK(std::abs(res.f0Hz - frozenUnvoicedF0) < 1.0e-5f);
            CHECK(std::abs(res.f0Hz - heldFreq) < 10.0f);
            ++unvoicedCheckCount;
        }
    }
    CHECK(unvoicedCheckCount >= 10);

    for (int i = 0; i < static_cast<int>(sr * 0.06); ++i, ++nWrite)
    {
        const float silentTone = static_cast<float>(0.0003 * std::sin(p));
        const bool hop = pd.pushSample(silentTone, nWrite);
        p += kTwoPi * 220.0 / sr;
        if (hop && i > static_cast<int>(sr * 0.04))
            CHECK(!pd.getLastResult().voiced);
    }

    std::cout << "  [OK] 3-metric voicing gate & sibilance hold passed\n";
}
} // namespace

int main()
{
    std::cout << "Running PitchDetectorTest...\n";
    checkDecimationAndSizes(44100.0,  1, 706,  88);
    checkDecimationAndSizes(48000.0,  1, 768,  96);
    checkDecimationAndSizes(88200.0,  2, 1411, 176);
    checkDecimationAndSizes(96000.0,  2, 1536, 192);
    checkDecimationAndSizes(192000.0, 4, 3072, 384);

    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        checkPitchAccuracy(sr, 82.4069,  1.5);
        checkPitchAccuracy(sr, 220.0,    1.5);
        checkPitchAccuracy(sr, 440.0,    1.5);
        checkPitchAccuracy(sr, 1318.51,  1.5);
    }

    checkOctaveHysteresis();
    checkVoicingGateAndSibilance();

    std::cout << "All PitchDetectorTest checks PASSED.\n";
    return 0;
}
