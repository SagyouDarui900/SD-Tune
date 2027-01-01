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

void checkPitchAccuracy(double sr, double freqHz, double maxCentsErr, double latencyMs = 16.0)
{
    sdtune::DcBlocker dc;
    sdtune::PitchDetector pd;
    dc.prepare(sr);
    pd.prepare(sr, latencyMs);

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
              << " Hz, latency=" << latencyMs << " ms -> max err = " << maxObservedErr << " cents\n";
}

// Audit fix 2026-12-22 (P2): the latency mode only changes the nRef
// offset and the RMS/ZCR window; the YIN window itself is unchanged,
// so the detected latency samples must follow the mode exactly.
void checkLatencySamples(double sr, double latencyMs, int expectedLatency)
{
    sdtune::PitchDetector pd;
    pd.prepare(sr, latencyMs);
    CHECK(pd.getLatencySamples() == expectedLatency);
}

// The RMS/HF energy sums in analyzeFrame use float 4-way partial sums.
// Compare the reported rmsDb / zcr against a double-precision reference
// computed from the exact samples pushed into the detector, and keep the
// detected pitch within the 1.5-cent tolerance used by the accuracy tests.
void checkMetricsMatchDoubleReference(double sr, double freqHz)
{
    sdtune::DcBlocker dc;
    sdtune::PitchDetector pd;
    dc.prepare(sr);
    pd.prepare(sr);

    const int totalSamples = static_cast<int>(sr * 0.3);
    std::vector<float> history;
    history.reserve(static_cast<size_t>(totalSamples));

    double phase = 0.0;
    const double phaseInc = kTwoPi * freqHz / sr;
    int checked = 0;

    for (int n = 0; n < totalSamples; ++n)
    {
        float sig = static_cast<float>(0.6 * std::sin(phase));
        if (freqHz * 2.0 < sr * 0.4) sig += static_cast<float>(0.25 * std::sin(2.0 * phase));
        if (freqHz * 3.0 < sr * 0.4) sig += static_cast<float>(0.10 * std::sin(3.0 * phase));

        float r = sig;
        dc.processSample(sig, r);
        history.push_back(sig);
        const bool hop = pd.pushSample(sig, n);

        if (hop && n > static_cast<int>(sr * 0.1))
        {
            const auto& res = pd.getLastResult();
            CHECK(res.voiced);
            const double centErr = std::abs(1200.0 * std::log2(static_cast<double>(res.f0Hz) / freqHz));
            CHECK(centErr <= 1.5);

            // Replicate the asymmetric analyzeFrame window in double precision.
            const int latency = pd.getLatencySamples();
            const int winBack = std::min(static_cast<int>(sdtune::PitchDetector::kInputRingSize) / 4,
                                         std::max(32, static_cast<int>(std::round(sr * 0.016))));
            const int winFwd  = std::min(latency - 4,
                                         std::max(32, static_cast<int>(std::round(sr * 0.008))));
            const int64_t nRef = static_cast<int64_t>(n) - latency;
            const int64_t winStart = nRef - winBack;
            const int64_t winEnd = nRef + winFwd;
            CHECK(winStart >= 0);
            const int winLen = static_cast<int>(winEnd - winStart);

            double sumSq = 0.0;
            int crossings = 0;
            for (int64_t idx = winStart; idx < winEnd; ++idx)
            {
                const float v = history[static_cast<size_t>(idx)];
                sumSq += static_cast<double>(v) * static_cast<double>(v);
                if (idx > winStart)
                {
                    const float prev = history[static_cast<size_t>(idx - 1)];
                    if ((prev < 0.0f && v >= 0.0f) || (prev >= 0.0f && v < 0.0f))
                        ++crossings;
                }
            }
            const double refRmsDb = 20.0 * std::log10(std::max(std::sqrt(sumSq / winLen), 1.0e-6));
            CHECK(std::abs(static_cast<double>(res.rmsDb) - refRmsDb) < 0.01);

            const double refZcr = static_cast<double>(crossings) / static_cast<double>(winLen - 1)
                                * (sr / 48000.0);
            CHECK(std::abs(static_cast<double>(res.zcr) - refZcr) < 1.0e-5);
            CHECK(std::isfinite(res.hfRatio) && res.hfRatio >= 0.0f);
            ++checked;
        }

        phase += phaseInc;
        if (phase >= kTwoPi) phase -= kTwoPi;
    }

    CHECK(checked > 10);
    std::cout << "  [OK] sr=" << sr << " Hz, f0=" << freqHz
              << " Hz -> float partial sums match double reference (" << checked << " frames)\n";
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
// Fix 2026-12-30 (T-4, 2-1): voicing-gate hysteresis, tested
// through the shared voicingGate() pure function (the same function
// analyzeFrame() uses). The cmndf sequence 0.28/0.32 straddles the
// old single threshold 0.30: old code toggles voiced every frame,
// new code stays voiced throughout once entered (Stay 0.35) and
// never enters from unvoiced at 0.28 (Enter 0.26).
//
// Discrimination note (S-5): the pre-fix code has no voicingGate(),
// so this test does not compile against the unmodified pre-fix
// tree. The scratch check ports only the hook to the pre-fix tree
// with the old single-threshold logic (see FIX-2026-12-30.md):
// the transition-count CHECK then fails (5 transitions, not 0).
void checkVoicingHysteresis()
{
    using PD = sdtune::PitchDetector;
    // Enter is stricter than the old 0.30: 0.28 does not enter.
    CHECK(!PD::voicingGate(false, -40.0f, 0.28f, 0.40f, 0.20f));
    CHECK(PD::voicingGate(false, -40.0f, 0.25f, 0.40f, 0.20f));
    // Stay is looser than the old 0.30: 0.32 stays voiced, 0.36 drops.
    CHECK(PD::voicingGate(true, -40.0f, 0.32f, 0.40f, 0.20f));
    CHECK(!PD::voicingGate(true, -40.0f, 0.36f, 0.40f, 0.20f));
    // RMS Stay is -61 dB: -60 dB stays voiced once entered, but does
    // not enter from unvoiced.
    CHECK(PD::voicingGate(true, -60.0f, 0.25f, 0.40f, 0.20f));
    CHECK(!PD::voicingGate(false, -60.0f, 0.25f, 0.40f, 0.20f));
    // hfRatio Stay 0.60 vs Enter 0.50.
    CHECK(!PD::voicingGate(false, -40.0f, 0.25f, 0.57f, 0.20f));
    CHECK(PD::voicingGate(true, -40.0f, 0.25f, 0.57f, 0.20f));
    // zcr Stay 0.38 vs Enter 0.33.
    CHECK(!PD::voicingGate(false, -40.0f, 0.25f, 0.40f, 0.36f));
    CHECK(PD::voicingGate(true, -40.0f, 0.25f, 0.40f, 0.36f));

    // Transition count over the borderline sequence, starting voiced.
    int transitions = 0;
    bool prev = true;
    for (float c : { 0.28f, 0.32f, 0.28f, 0.32f, 0.28f, 0.32f })
    {
        const bool v = PD::voicingGate(prev, -40.0f, c, 0.40f, 0.20f);
        if (v != prev)
            ++transitions;
        prev = v;
    }
    std::cout << "  [MEASURE] voicing transitions over cmndf 0.28/0.32 x3 (old single threshold: 5): " << transitions << "\n";
    CHECK(transitions == 0);
    std::cout << "  [OK] Voicing gate hysteresis: Enter 0.26 / Stay 0.35, no chatter at the boundary\n";
}

// Fix 2026-12-30 (T-4, M-1): the same hysteresis through the real
// analyzeFrame() path, not just the voicingGate() pure function.
// A -40 dBFS 220 Hz sine enters voiced; dropping it to -60 dBFS
// (inside the Stay band -61..-58 dB) keeps it voiced, while the
// same -60 dBFS tone fed to a fresh detector never enters. On the
// pre-fix code the first case fails: the early silence exit
// (rmsDb < -58 dB) returned unvoiced before the gate, so the Stay
// RMS was unreachable. The RMS window is centred 768 samples
// behind the write position and spans +-384 samples, so the quiet
// section is only counted once 2000 samples of quiet have passed
// (window fully quiet, YIN window flushed).
void checkVoicingHysteresisThroughAnalyzeFrame()
{
    const double sr = 48000.0;
    const double phaseInc = kTwoPi * 220.0 / sr;

    // Feeds amp sine for nSamples, counting hops (total and voiced)
    // once nWrite passes countAfter. With endAmp > 0 the amplitude
    // ramps geometrically from amp to endAmp across the feed, so the
    // YIN window never sees an abrupt step (a step breaks the YIN
    // CMNDF for a whole window and drops voicing before the Stay
    // band is reached; a real tail decays gradually).
    auto feedSine = [&](sdtune::PitchDetector& pd, sdtune::DcBlocker& dc,
                        double amp, int nSamples, int64_t& nWrite, double& phase,
                        int64_t countAfter, int& totalHops, int& voicedHops,
                        double endAmp = -1.0)
    {
        for (int i = 0; i < nSamples; ++i, ++nWrite)
        {
            const double a = (endAmp > 0.0)
                ? amp * std::pow(endAmp / amp, static_cast<double>(i) / static_cast<double>(nSamples))
                : amp;
            float sig = static_cast<float>(a * std::sin(phase));
            float r = sig;
            dc.processSample(sig, r);
            const bool hop = pd.pushSample(sig, nWrite);
            if (hop && nWrite > countAfter)
            {
                ++totalHops;
                if (pd.getLastResult().voiced)
                    ++voicedHops;
            }
            phase += phaseInc;
            if (phase >= kTwoPi) phase -= kTwoPi;
        }
    };

    // Case 1: loud, then quiet. -40 dBFS sine: rms 0.01, amp 0.01*sqrt(2).
    // -60 dBFS sine: rms 0.001, amp 0.001*sqrt(2).
    {
        sdtune::DcBlocker dc;
        sdtune::PitchDetector pd;
        dc.prepare(sr);
        pd.prepare(sr);
        int64_t nWrite = 0;
        double phase = 0.0;
        int totalLoud = 0, voicedLoud = 0;
        feedSine(pd, dc, 0.01 * std::sqrt(2.0), static_cast<int>(sr * 0.20),
                 nWrite, phase, static_cast<int64_t>(sr * 0.10), totalLoud, voicedLoud);
        CHECK(totalLoud > 10);
        CHECK(voicedLoud == totalLoud);
        // Gradual tail decay -40 -> -60 dBFS over 0.15 s, then hold
        // at -60 dBFS for 0.15 s and count hops once the RMS/YIN
        // windows are fully quiet (2000 samples into the hold).
        int totalRamp = 0, voicedRamp = 0;
        feedSine(pd, dc, 0.01 * std::sqrt(2.0), static_cast<int>(sr * 0.15),
                 nWrite, phase, INT64_MAX, totalRamp, voicedRamp, 0.001 * std::sqrt(2.0));
        const int64_t holdStart = nWrite;
        int totalQuiet = 0, voicedQuiet = 0;
        feedSine(pd, dc, 0.001 * std::sqrt(2.0), static_cast<int>(sr * 0.15),
                 nWrite, phase, holdStart + 2000, totalQuiet, voicedQuiet);
        const auto& lr = pd.getLastResult();
        std::cout << "  [DIAG] last quiet hop: voiced=" << lr.voiced << " f0=" << lr.f0Hz
                  << " rmsDb=" << lr.rmsDb << " cmndf=" << lr.cmndf
                  << " hfRatio=" << lr.hfRatio << " zcr=" << lr.zcr
                  << " conf=" << lr.confidence << "\n";
        std::cout << "  [MEASURE] Stay RMS: -60 dBFS after voiced, hops voiced "
                  << voicedQuiet << "/" << totalQuiet << "\n";
        CHECK(totalQuiet > 20);
        CHECK(voicedQuiet == totalQuiet);
    }

    // Case 2: the same -60 dBFS tone from silence never enters.
    {
        sdtune::DcBlocker dc;
        sdtune::PitchDetector pd;
        dc.prepare(sr);
        pd.prepare(sr);
        int64_t nWrite = 0;
        double phase = 0.0;
        int total = 0, voiced = 0;
        feedSine(pd, dc, 0.001 * std::sqrt(2.0), static_cast<int>(sr * 0.20),
                 nWrite, phase, static_cast<int64_t>(sr * 0.10), total, voiced);
        std::cout << "  [MEASURE] Enter RMS: -60 dBFS from unvoiced, hops voiced "
                  << voiced << "/" << total << "\n";
        CHECK(total > 10);
        CHECK(voiced == 0);
    }

    std::cout << "  [OK] Voicing hysteresis through analyzeFrame(): -60 dBFS stays voiced, never enters\n";
}

// Fix 2026-12-30 (T-5, 2-2): 3-frame median filter, tested through
// the medianFilterF0ForTest() hook (the same medianFilterF0()
// analyzeFrame() uses). The outlier is 660 Hz (+7.0 st from 440 Hz),
// deliberately outside the section-4 octave-hysteresis range
// (+12 st +- 80 cent): an 880 Hz outlier would already be corrected
// by section 4, so it could not isolate the median's effect (see
// the verification report, 2-2 / T-5).
//
// Discrimination note (S-5): the pre-fix code has no
// medianFilterF0ForTest(), so this test does not compile against
// the unmodified pre-fix tree. The scratch check ports only the
// hook to the pre-fix tree as a pass-through (see FIX-2026-12-30.md):
// the 660 Hz CHECK then fails (output 660 Hz, not 440 Hz).
void checkThreeFrameMedianFilter()
{
    sdtune::PitchDetector pd;
    pd.prepare(48000.0);

    // Attack: the first two voiced frames pass through unchanged.
    CHECK(pd.medianFilterF0ForTest(440.0f) == 440.0f);
    CHECK(pd.medianFilterF0ForTest(440.0f) == 440.0f);
    // Third frame: median(440, 440, 660) = 440, the spike is removed.
    CHECK(std::abs(pd.medianFilterF0ForTest(660.0f) - 440.0f) < 0.01f);
    // Fourth frame: median(440, 660, 440) = 440.
    CHECK(std::abs(pd.medianFilterF0ForTest(440.0f) - 440.0f) < 0.01f);

    // A real step is delayed by one frame, not removed: after a
    // reset, median(440, 440, 523.25) = 440, then
    // median(440, 523.25, 523.25) = 523.25.
    pd.resetPitchHistory();
    CHECK(pd.medianFilterF0ForTest(440.0f) == 440.0f);
    CHECK(pd.medianFilterF0ForTest(440.0f) == 440.0f);
    CHECK(std::abs(pd.medianFilterF0ForTest(523.25f) - 440.0f) < 0.01f);
    CHECK(std::abs(pd.medianFilterF0ForTest(523.25f) - 523.25f) < 0.01f);

    std::cout << "  [OK] 3-frame median filter removes a single-frame 660 Hz spike and delays a real step by one frame\n";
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

    checkMetricsMatchDoubleReference(48000.0, 220.0);
    checkMetricsMatchDoubleReference(44100.0, 440.0);
    checkMetricsMatchDoubleReference(192000.0, 220.0);
    checkMetricsMatchDoubleReference(192000.0, 82.4069);

    checkOctaveHysteresis();
    checkVoicingGateAndSibilance();
    checkVoicingHysteresis();
    checkVoicingHysteresisThroughAnalyzeFrame();
    checkThreeFrameMedianFilter();

    // Audit fix 2026-12-22 (P2): low-latency modes. The YIN accuracy
    // must hold at 8 ms and 4 ms as well; the latency samples must
    // follow the mode at every sample rate.
    checkLatencySamples(44100.0, 16.0, 706);
    checkLatencySamples(44100.0,  8.0, 353);
    checkLatencySamples(44100.0,  4.0, 176);
    checkLatencySamples(48000.0, 16.0, 768);
    checkLatencySamples(48000.0,  8.0, 384);
    checkLatencySamples(48000.0,  4.0, 192);
    checkLatencySamples(96000.0,  8.0, 768);
    checkLatencySamples(96000.0,  4.0, 384);
    checkLatencySamples(192000.0, 8.0, 1536);
    checkLatencySamples(192000.0, 4.0, 768);

    for (double latencyMs : { 8.0, 4.0 })
    {
        checkPitchAccuracy(48000.0, 82.4069, 1.5, latencyMs);
        checkPitchAccuracy(48000.0, 110.0,   1.5, latencyMs);
        checkPitchAccuracy(48000.0, 220.0,   1.5, latencyMs);
        checkPitchAccuracy(48000.0, 440.0,   1.5, latencyMs);
    }

    std::cout << "All PitchDetectorTest checks PASSED.\n";
    return 0;
}
