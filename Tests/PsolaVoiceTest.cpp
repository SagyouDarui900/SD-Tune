#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>

#include "dsp/DcBlocker.h"
#include "dsp/PitchDetector.h"
#include "dsp/PsolaVoice.h"
#include "dsp/TargetResolver.h"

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

struct SynthOutputStats
{
    double rmsDb = -96.0;
    double measuredFreqHz = 0.0;
    bool allFinite = true;
};

SynthOutputStats runPsolaTest(double sr, double inFreqHz, double shiftSemitones, float formantShiftSt, bool presv)
{
    const int latency = static_cast<int>(std::round(sr * 0.016));
    sdtune::DcBlocker dc;
    sdtune::PitchDetector pd;
    sdtune::PitchDetector outPd; // Measure fundamental f0 of synthesized PSOLA output
    sdtune::PsolaVoice voice;

    dc.prepare(sr);
    pd.prepare(sr);
    outPd.prepare(sr);
    voice.prepare(sr, latency);

    std::vector<float> inRingL(sdtune::PitchDetector::kInputRingSize, 0.0f);
    std::vector<float> inRingR(sdtune::PitchDetector::kInputRingSize, 0.0f);

    const int totalSamples = static_cast<int>(sr * 0.45);
    const int measureStart = static_cast<int>(sr * 0.22);

    double sumSqOut = 0.0;
    int countOut = 0;
    double sumFreq = 0.0;
    int freqCount = 0;
    bool allFinite = true;

    double phase = 0.0;
    const double phaseInc = kTwoPi * inFreqHz / sr;
    const float targetMidi = sdtune::TargetResolver::hzToMidi(static_cast<float>(inFreqHz), 440.0f)
                           + static_cast<float>(shiftSemitones);

    int unvoicedCnt = 99999;
    const int resetThresh = static_cast<int>(std::round(sr * 0.050));

    for (int64_t nWrite = 0; nWrite < totalSamples; ++nWrite)
    {
        // Harmonic rich vowel wave (5 harmonics)
        float sL = static_cast<float>(0.55 * std::sin(phase)
                                    + 0.25 * std::sin(2.0 * phase)
                                    + 0.12 * std::sin(3.0 * phase)
                                    + 0.05 * std::sin(4.0 * phase));
        float sR = sL;
        dc.processSample(sL, sR);

        const size_t wSlot = static_cast<size_t>(nWrite & sdtune::PitchDetector::kInputRingMask);
        inRingL[wSlot] = sL;
        inRingR[wSlot] = sR;

        pd.pushSample(0.5f * (sL + sR), nWrite);
        const auto& pr = pd.getLastResult();

        if (!pr.voiced) ++unvoicedCnt;
        else            unvoicedCnt = 0;
        const bool shouldReset = (unvoicedCnt >= resetThresh);

        const int64_t nRef = nWrite - static_cast<int64_t>(latency);
        float outL = 0.0f, outR = 0.0f;
        voice.processSample(nRef, nWrite, pd.getBpfRing(), inRingL, inRingR,
                            pr.f0Hz, pr.voiced, shouldReset,
                            targetMidi, 440.0f, formantShiftSt, presv,
                            false, pr.voiced, outL, outR);

        if (!std::isfinite(outL) || !std::isfinite(outR))
            allFinite = false;

        const bool outHop = outPd.pushSample(outL, nWrite);

        if (nWrite >= measureStart)
        {
            sumSqOut += static_cast<double>(outL * outL);
            ++countOut;
            if (outHop && outPd.getLastResult().voiced)
            {
                sumFreq += static_cast<double>(outPd.getLastResult().f0Hz);
                ++freqCount;
            }
        }

        phase += phaseInc;
        if (phase >= kTwoPi) phase -= kTwoPi;
    }

    const double rms = std::sqrt(sumSqOut / std::max(1, countOut));

    SynthOutputStats stats;
    stats.rmsDb = 20.0 * std::log10(std::max(rms, 1.0e-6));
    stats.measuredFreqHz = (freqCount > 0) ? (sumFreq / static_cast<double>(freqCount)) : 0.0;
    stats.allFinite = allFinite;
    return stats;
}

void testNormalizedOlaFlatnessAndShifts()
{
    // Theoretical RMS of (0.55, 0.25, 0.12, 0.05) sine sum:
    // sqrt((0.3025 + 0.0625 + 0.0144 + 0.0025)/2) = sqrt(0.3819/2) = 0.43698 -> -7.19 dBFS
    const double expectedInDb = -7.19;

    // 1. Identity (0 st): Normalized OLA keeps amplitude & frequency exact
    const auto s0 = runPsolaTest(48000.0, 220.0, 0.0, 0.0f, true);
    CHECK(s0.allFinite);
    CHECK(std::abs(s0.rmsDb - expectedInDb) < 0.8);
    CHECK(std::abs(s0.measuredFreqHz - 220.0) / 220.0 < 0.01);
    std::cout << "  [OK] 0 st OLA: RMS=" << s0.rmsDb << " dBFS, f0=" << s0.measuredFreqHz << " Hz\n";

    // 2. Pitch UP +5 st (220 -> 293.665 Hz)
    const double expUp5 = 220.0 * std::pow(2.0, 5.0 / 12.0);
    const auto sUp5 = runPsolaTest(48000.0, 220.0, 5.0, 0.0f, true);
    CHECK(sUp5.allFinite);
    CHECK(std::abs(sUp5.rmsDb - expectedInDb) < 1.5);
    CHECK(std::abs(sUp5.measuredFreqHz - expUp5) / expUp5 < 0.015);
    std::cout << "  [OK] +5 st OLA: RMS=" << sUp5.rmsDb << " dBFS, f0=" << sUp5.measuredFreqHz << " Hz (exp " << expUp5 << ")\n";

    // 3. Pitch UP +12 st (220 -> 440 Hz)
    const auto sUp12 = runPsolaTest(48000.0, 220.0, 12.0, 0.0f, true);
    CHECK(sUp12.allFinite);
    CHECK(std::abs(sUp12.rmsDb - expectedInDb) < 1.5);
    CHECK(std::abs(sUp12.measuredFreqHz - 440.0) / 440.0 < 0.015);
    std::cout << "  [OK] +12 st OLA: RMS=" << sUp12.rmsDb << " dBFS, f0=" << sUp12.measuredFreqHz << " Hz\n";

    // 4. Pitch DOWN -12 st (440 -> 220 Hz, OCTAVE DOUBLE case)
    const auto sDn12 = runPsolaTest(48000.0, 440.0, -12.0, 0.0f, true);
    CHECK(sDn12.allFinite);
    CHECK(sDn12.rmsDb > -14.0 && sDn12.rmsDb < -3.0);
    CHECK(std::abs(sDn12.measuredFreqHz - 220.0) / 220.0 < 0.02);
    std::cout << "  [OK] -12 st OLA: RMS=" << sDn12.rmsDb << " dBFS, f0=" << sDn12.measuredFreqHz << " Hz\n";

    // 5. Extreme formant shift +12 st on low pitch (80 Hz) @ 192 kHz
    const auto sExt = runPsolaTest(192000.0, 80.0, 0.0, 12.0f, true);
    CHECK(sExt.allFinite);
    CHECK(sExt.rmsDb > -15.0);
    std::cout << "  [OK] Extreme +12 st formant @ 192 kHz: RMS=" << sExt.rmsDb << " dBFS, finite & stable\n";
}

void testEpochResetContinuity()
{
    sdtune::PsolaVoice voice;
    voice.prepare(48000.0, 768);
    std::vector<float> bpf(sdtune::PitchDetector::kInputRingSize, 0.0f);
    std::vector<float> inL(sdtune::PitchDetector::kInputRingSize, 0.0f);
    std::vector<float> inR(sdtune::PitchDetector::kInputRingSize, 0.0f);

    for (int i = 0; i < 4096; ++i)
    {
        const float v = std::sin(static_cast<float>(i) * 0.03f);
        bpf[static_cast<size_t>(i)] = v;
        inL[static_cast<size_t>(i)] = v;
        inR[static_cast<size_t>(i)] = v;
    }

    float oL = 0.0f, oR = 0.0f;
    CHECK(!voice.getHasValidEpoch());

    voice.processSample(1000, 1768, bpf, inL, inR, 220.0f, true, false, 57.0f, 440.0f, 0.0f, true, false, true, oL, oR);
    CHECK(voice.getHasValidEpoch());

    voice.processSample(1001, 1769, bpf, inL, inR, 220.0f, false, false, 57.0f, 440.0f, 0.0f, true, false, true, oL, oR);
    CHECK(voice.getHasValidEpoch());

    voice.processSample(1002, 1770, bpf, inL, inR, 220.0f, false, true, 57.0f, 440.0f, 0.0f, true, false, false, oL, oR);
    CHECK(!voice.getHasValidEpoch());

    std::cout << "  [OK] Initial EPOCH & centralized reset continuity passed\n";
}
} // namespace

int main()
{
    std::cout << "Running PsolaVoiceTest...\n";
    testNormalizedOlaFlatnessAndShifts();
    testEpochResetContinuity();
    std::cout << "All PsolaVoiceTest checks PASSED.\n";
    return 0;
}
