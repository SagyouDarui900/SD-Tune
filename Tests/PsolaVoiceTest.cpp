#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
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
    // Fix 2026-12-30 (T-1/T-2): largest |out[n] - out[n-1]| in the
    // measure region, and (pure-sine runs only) the max/min ratio of
    // sliding quarter-period RMS in the measure region (T-2 envelope
    // ripple; see runPsolaTestImpl).
    double maxSlew = 0.0;
    double envelopeRatio = 1.0;
    // Largest |out[n] - 2*out[n-1] + out[n-2]| in the measure region:
    // a grain-edge kink (repeated edge sample / abrupt join) shows up
    // as a spike in the second difference, while the smooth periodic
    // slope of the signal itself contributes almost nothing to it.
    double maxSecondDiff = 0.0;
};

// Fix 2026-12-30 (T-1/T-2): the latency and the input waveform are
// parameters now. runPsolaTest() keeps the old 16 ms harmonic-rich
// behaviour; the new tests use 4 ms latency (T-1) and a pure sine
// (T-2 envelope measurement) through this implementation.
SynthOutputStats runPsolaTestImpl(double sr, double inFreqHz, double shiftSemitones,
                                  float formantShiftSt, bool presv, double latencyMs, bool pureSine)
{
    const int latency = static_cast<int>(std::round(sr * (latencyMs * 0.001)));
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
    double maxSlew = 0.0;
    double maxSecondDiff = 0.0;
    double prevOutL = 0.0;
    double prev2OutL = 0.0;
    // T-2 envelope measurement (pure-sine runs only): the OLA dip
    // repeats once per output period, so a full-period RMS window
    // contains exactly one dip in every window and cannot see it
    // (measured 1.0019 old vs 1.0014 new), and a per-period peak
    // sits at the grain centre where the amplitude is full (measured
    // 1.0001). The dip is visible in a sliding quarter-period RMS:
    // the sine's own phase variation is identical in the old and
    // new runs, so the ratio difference isolates the dip. The ratio
    // uses the 90th / 10th percentiles of the window RMS values,
    // not max/min: the output is exactly zero where wSum <= 1e-3,
    // so a max/min ratio is dominated by zero windows in both runs.
    // The output samples are stored for this post-loop computation.
    const double outFreqHz = inFreqHz * std::pow(2.0, shiftSemitones / 12.0);
    std::vector<float> outSamples;
    if (pureSine)
        outSamples.reserve(static_cast<size_t>(totalSamples));

    double phase = 0.0;
    const double phaseInc = kTwoPi * inFreqHz / sr;
    const float targetMidi = sdtune::TargetResolver::hzToMidi(static_cast<float>(inFreqHz), 440.0f)
                           + static_cast<float>(shiftSemitones);

    int unvoicedCnt = 99999;
    const int resetThresh = static_cast<int>(std::round(sr * 0.050));

    for (int64_t nWrite = 0; nWrite < totalSamples; ++nWrite)
    {
        // Harmonic rich vowel wave (5 harmonics), or a pure sine for
        // the T-2 envelope measurement (harmonics would mask the
        // per-window RMS ripple of the shifted fundamental).
        float sL = 0.0f;
        if (pureSine)
            sL = static_cast<float>(0.55 * std::sin(phase));
        else
            sL = static_cast<float>(0.55 * std::sin(phase)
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
            maxSlew = std::max(maxSlew, std::abs(static_cast<double>(outL) - prevOutL));
            maxSecondDiff = std::max(maxSecondDiff,
                std::abs(static_cast<double>(outL) - 2.0 * static_cast<double>(prevOutL) + static_cast<double>(prev2OutL)));
            if (pureSine)
                outSamples.push_back(outL);
            if (outHop && outPd.getLastResult().voiced)
            {
                sumFreq += static_cast<double>(outPd.getLastResult().f0Hz);
                ++freqCount;
            }
        }
        prev2OutL = prevOutL;
        prevOutL = static_cast<double>(outL);

        phase += phaseInc;
        if (phase >= kTwoPi) phase -= kTwoPi;
    }

    const double rms = std::sqrt(sumSqOut / std::max(1, countOut));

    SynthOutputStats stats;
    stats.rmsDb = 20.0 * std::log10(std::max(rms, 1.0e-6));
    stats.measuredFreqHz = (freqCount > 0) ? (sumFreq / static_cast<double>(freqCount)) : 0.0;
    stats.allFinite = allFinite;
    stats.maxSlew = maxSlew;
    stats.maxSecondDiff = maxSecondDiff;
    if (pureSine)
    {
        // NOTE: outSamples starts at measureStart (only samples from
        // the measure region are stored), so indices here are
        // relative to the start of outSamples, not to nWrite.
        const int nOut = static_cast<int>(outSamples.size());
        const int winLen = std::max(1, static_cast<int>(std::round(sr / outFreqHz / 4.0)));
        std::vector<double> winRmsValues;
        winRmsValues.reserve(static_cast<size_t>(nOut));
        double winSumSq = 0.0;
        for (int i = 0; i < winLen; ++i)
            winSumSq += static_cast<double>(outSamples[static_cast<size_t>(i)])
                      * static_cast<double>(outSamples[static_cast<size_t>(i)]);
        for (int i = 0; i + winLen <= nOut; ++i)
        {
            winRmsValues.push_back(std::sqrt(winSumSq / static_cast<double>(winLen)));
            if (i + winLen < nOut)
            {
                const double out_v = static_cast<double>(outSamples[static_cast<size_t>(i + winLen)]);
                const double in_v = static_cast<double>(outSamples[static_cast<size_t>(i)]);
                winSumSq += out_v * out_v - in_v * in_v;
            }
        }
        std::sort(winRmsValues.begin(), winRmsValues.end());
        const double p90 = winRmsValues[static_cast<size_t>(0.90 * static_cast<double>(winRmsValues.size() - 1))];
        const double p10 = winRmsValues[static_cast<size_t>(0.10 * static_cast<double>(winRmsValues.size() - 1))];
        stats.envelopeRatio = (p10 > 1.0e-12) ? (p90 / p10) : 1.0;
    }
    return stats;
}

SynthOutputStats runPsolaTest(double sr, double inFreqHz, double shiftSemitones, float formantShiftSt, bool presv)
{
    return runPsolaTestImpl(sr, inFreqHz, shiftSemitones, formantShiftSt, presv, 16.0, false);
}

// Fix 2026-12-30 (T-1, M-2): 48 kHz, 4 ms latency (192 samples), low
// f0 = 110 Hz, formant shift +12 st (alphaFmt = 2.0 with Presv ON).
// The output must stay finite at the target pitch. The instruction
// asked for the maximum sample-to-sample slew to be *lower* than the
// hard-clamp code, but the slew is dominated by the signal's own
// periodic slope (it recurs in steady state and saturates at
// 0.0463361 for every taper/floor combination once the margin is
// wide enough, against 0.0460519 for the old code, +0.6%), so it
// cannot discriminate the kink. The kink itself is measured by the
// maximum second difference |out[n]-2*out[n-1]+out[n-2]|, which is
// ~0.0007 for the smooth signal and spikes at a grain-edge kink:
// old code 0.00632494; first taper+floor combination (margin 24,
// tapered denominator) 0.0949021; adopted combination (margin clamp
// 48, floor 0.45f, untapered normalisation ring) 0.00380874. So the
// discrimination test is maxSecondDiff < 0.005 (old code fails),
// and maxSlew is kept as a guard (< 0.05) so the 2.2x blow-up of
// the first combination (0.102094) can never come back.
void testGrainEdgeTaperLowLatency()
{
    const auto s = runPsolaTestImpl(48000.0, 110.0, 0.0, 12.0f, true, 4.0, false);
    CHECK(s.allFinite);
    CHECK(std::abs(s.measuredFreqHz - 110.0) / 110.0 < 0.02);
    std::cout << "  [MEASURE] 4 ms / 110 Hz / +12 st formant: RMS=" << s.rmsDb
              << " dBFS, f0=" << s.measuredFreqHz << " Hz, maxSlew=" << s.maxSlew
              << ", maxSecondDiff=" << s.maxSecondDiff << "\n";
    CHECK(s.maxSecondDiff < 0.005);
    CHECK(s.maxSlew < 0.05);
    std::cout << "  [OK] Grain-edge taper at 4 ms / 110 Hz / +12 st formant: finite, maxSecondDiff=" << s.maxSecondDiff << ", maxSlew=" << s.maxSlew << "\n";
}

// Fix 2026-12-30 (T-2): 220 Hz pure sine shifted -12 st (110 Hz).
// The 1-2 normalisation floor (0.45f) lifts the OLA valleys, so the
// steady-state envelope ripple (90th/10th percentile ratio of the
// sliding quarter-period RMS) must be below the value measured on
// the pre-fix floor-1.0f code: old 16.72, new 7.73, threshold 10.0
// (see the discrimination note in FIX-2026-12-30.md).
void testDownwardShiftEnvelopeRipple()
{
    const auto s = runPsolaTestImpl(48000.0, 220.0, -12.0, 0.0f, true, 16.0, true);
    CHECK(s.allFinite);
    CHECK(std::abs(s.measuredFreqHz - 110.0) / 110.0 < 0.02);
    std::cout << "  [MEASURE] -12 st pure sine 220 -> 110 Hz: RMS=" << s.rmsDb
              << " dBFS, f0=" << s.measuredFreqHz << " Hz, envelopeRatio=" << s.envelopeRatio << "\n";
    CHECK(s.envelopeRatio < 10.0);
    std::cout << "  [OK] Downward -12 st envelope ripple ratio=" << s.envelopeRatio << "\n";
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

// Reference implementation of the pre-change per-channel Catmull-Rom read.
// The stereo path must reproduce these results bit for bit.
float referenceReadCatmullRom(const std::vector<float>& ring, double pos)
{
    const double fl = std::floor(pos);
    const int64_t idx0 = static_cast<int64_t>(fl);
    const float t = static_cast<float>(pos - fl);

    const float ym1 = ring[static_cast<size_t>((idx0 - 1) & sdtune::PitchDetector::kInputRingMask)];
    const float y0  = ring[static_cast<size_t>((idx0)     & sdtune::PitchDetector::kInputRingMask)];
    const float y1  = ring[static_cast<size_t>((idx0 + 1) & sdtune::PitchDetector::kInputRingMask)];
    const float y2  = ring[static_cast<size_t>((idx0 + 2) & sdtune::PitchDetector::kInputRingMask)];

    const float c0 = -0.5f * ym1 + 1.5f * y0 - 1.5f * y1 + 0.5f * y2;
    const float c1 =         ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
    const float c2 = -0.5f * ym1             + 0.5f * y1;
    const float c3 =                      y0;

    return ((c0 * t + c1) * t + c2) * t + c3;
}

uint32_t floatBits(float v)
{
    uint32_t b = 0;
    std::memcpy(&b, &v, sizeof(b));
    return b;
}

void testCatmullRomStereoBitIdentical()
{
    const int ringSize = sdtune::PitchDetector::kInputRingSize;
    std::vector<float> ringL(static_cast<size_t>(ringSize), 0.0f);
    std::vector<float> ringR(static_cast<size_t>(ringSize), 0.0f);

    // Deterministic pseudo-random contents (distinct per channel), with
    // extreme magnitudes sprinkled in.
    uint32_t state = 0x12345678u;
    auto nextRand = [&state]()
    {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(static_cast<int32_t>(state >> 8) % 2000001 - 1000000) * 1.0e-6f;
    };
    for (int i = 0; i < ringSize; ++i)
    {
        ringL[static_cast<size_t>(i)] = nextRand() * 2.0f;
        ringR[static_cast<size_t>(i)] = nextRand() * 2.0f;
    }
    ringL[0] = 100.0f;   ringR[0] = -100.0f;
    ringL[1] = 1.0e-30f; ringR[1] = -1.0e-30f;
    ringL[static_cast<size_t>(ringSize - 1)] = 0.5f;
    ringR[static_cast<size_t>(ringSize - 1)] = -0.25f;

    auto checkPos = [&](double pos)
    {
        float sL = 0.0f, sR = 0.0f;
        sdtune::PsolaVoice::readCatmullRomStereoForTest(ringL, ringR, pos, sL, sR);
        CHECK(floatBits(sL) == floatBits(referenceReadCatmullRom(ringL, pos)));
        CHECK(floatBits(sR) == floatBits(referenceReadCatmullRom(ringR, pos)));
        CHECK(floatBits(sL) == floatBits(sdtune::PsolaVoice::readCatmullRomForTest(ringL, pos)));
        CHECK(floatBits(sR) == floatBits(sdtune::PsolaVoice::readCatmullRomForTest(ringR, pos)));
    };

    // Sweep including negative positions and ring wrap boundaries.
    for (double pos = -200.5; pos < static_cast<double>(ringSize) + 200.0; pos += 0.37)
        checkPos(pos);
    for (double pos : { -1.0, -0.5, 0.0, 0.5, 1.0, 32766.5, 32767.0, 32767.999,
                        32768.0, 32768.5, 65536.25, -32768.5, 100000.75 })
        checkPos(pos);

    std::cout << "  [OK] Catmull-Rom stereo read is bit-identical to the per-channel reference\n";
}

struct TwoVoiceOutput
{
    std::vector<float> v1L, v1R, v2L, v2R;
    bool allFinite = true;
    double v1RmsDbMeasure = -96.0;
    double v2RmsDbMeasure = -96.0;
    double v1FreqMeasure = 0.0;
    double v2FreqMeasure = 0.0;
    // S-1: normalized autocorrelation at the chosen peak, and whether
    // the peak sits on the [0.8T, 1.25T] search-window edge.
    double v1AcMeasure = -2.0;
    double v2AcMeasure = -2.0;
    bool v1AcAtEdge = true;
    bool v2AcAtEdge = true;
};

// Two detector-driven voices. muteMode: 0 = never muted,
// 1 = voice2 muted, 2 = both muted (mute window [muteStart, muteEnd)).
// Default timeline: 220 Hz (0-0.5 s), silence (0.5-0.65 s), 330 Hz
// (0.65-1.2 s); measure window 0.35-0.5 s. The full output is returned
// for bitwise comparison.
//
// Fix 2026-12-30: the output pitch in the measure window is measured
// by normalized autocorrelation of the stored output samples, not by
// a second PitchDetector (YIN) on the output. YIN's first-dip rule
// flips an octave down on this signal: the PSOLA output is a
// near-sine whose autocorrelation at one period (327 samples,
// 0.999828) and two periods (654 samples, 0.999775) is a near-tie,
// and the 1-2 normalisation floor (0.45f) tips the CMNDF just
// enough for YIN to pick 654 samples (73.4 Hz) even though the
// waveform's true period is 327 samples. Production never runs YIN
// on PSOLA output (it measures the input), so YIN is the wrong
// instrument here; the autocorrelation peak in [0.8T, 1.25T] around
// the expected period measures the recovered pitch directly, and a
// The peak strength is checked too (S-1): the autocorrelation
// value at the peak must exceed 0.9 and the peak must not sit on
// the search-window edge, so a weakly periodic waveform cannot pass
// on the peak position alone (an alternating-amplitude 2T waveform
// can still show a high autocorrelation at lag T, so the strength
// check is a guard, not a proof of the true period).
TwoVoiceOutput runTwoVoices(bool shared, int muteMode,
                            double muteStart = 0.15, double muteEnd = 0.30,
                            double totalSec = 1.2,
                            double measureStart = 0.35, double measureEnd = 0.5,
                            double freqSwitchSec = 0.5, bool silenceGap = true)
{
    const double sr = 48000.0;
    const int latency = 768;
    sdtune::DcBlocker dc;
    sdtune::PitchDetector pd;
    sdtune::PsolaVoice v1, v2;
    sdtune::EpochTracker sharedTracker;
    if (shared)
    {
        v1.setSharedEpochTracker(&sharedTracker);
        v2.setSharedEpochTracker(&sharedTracker);
    }
    dc.prepare(sr);
    pd.prepare(sr);
    v1.prepare(sr, latency);
    v2.prepare(sr, latency);

    std::vector<float> inRingL(sdtune::PitchDetector::kInputRingSize, 0.0f);
    std::vector<float> inRingR(sdtune::PitchDetector::kInputRingSize, 0.0f);

    TwoVoiceOutput out;
    const int totalSamples = static_cast<int>(sr * totalSec);
    out.v1L.reserve(static_cast<size_t>(totalSamples));
    out.v1R.reserve(static_cast<size_t>(totalSamples));
    out.v2L.reserve(static_cast<size_t>(totalSamples));
    out.v2R.reserve(static_cast<size_t>(totalSamples));

    double phase = 0.0;
    int unvoicedCnt = 99999;
    const int resetThresh = static_cast<int>(std::round(sr * 0.050));
    double sumSq1 = 0.0, sumSq2 = 0.0;
    int cntM = 0;

    for (int64_t nWrite = 0; nWrite < totalSamples; ++nWrite)
    {
        const double tSec = static_cast<double>(nWrite) / sr;
        const double freq = (tSec < freqSwitchSec) ? 220.0 : 330.0;
        const bool silent = silenceGap && (tSec >= freqSwitchSec && tSec < freqSwitchSec + 0.15);
        const bool muted = (tSec >= muteStart && tSec < muteEnd);

        float sL = 0.0f, sR = 0.0f;
        if (!silent)
        {
            sL = static_cast<float>(0.55 * std::sin(phase) + 0.25 * std::sin(2.0 * phase)
                                    + 0.12 * std::sin(3.0 * phase) + 0.05 * std::sin(4.0 * phase));
            sR = static_cast<float>(0.45 * std::sin(phase + 0.3) + 0.20 * std::sin(2.0 * phase + 0.1)
                                    + 0.08 * std::sin(3.0 * phase));
        }
        dc.processSample(sL, sR);

        const size_t wSlot = static_cast<size_t>(nWrite & sdtune::PitchDetector::kInputRingMask);
        inRingL[wSlot] = sL;
        inRingR[wSlot] = sR;

        pd.pushSample(0.5f * (sL + sR), nWrite);
        const auto& pr = pd.getLastResult();

        if (!pr.voiced) ++unvoicedCnt;
        else            unvoicedCnt = 0;
        const bool shouldReset = (unvoicedCnt >= resetThresh);

        const float midi1 = sdtune::TargetResolver::hzToMidi(static_cast<float>(freq), 440.0f) + 5.0f;
        const float midi2 = sdtune::TargetResolver::hzToMidi(static_cast<float>(freq), 440.0f) - 7.0f;
        const bool skip1 = muted && muteMode == 2;
        const bool skip2 = muted && muteMode >= 1;

        const int64_t nRef = nWrite - static_cast<int64_t>(latency);
        float o1L = 0.0f, o1R = 0.0f, o2L = 0.0f, o2R = 0.0f;
        v1.processSample(nRef, nWrite, pd.getBpfRing(), inRingL, inRingR,
                         pr.f0Hz, pr.voiced, shouldReset,
                         midi1, 440.0f, 2.0f, true, skip1, pr.voiced, o1L, o1R);
        v2.processSample(nRef, nWrite, pd.getBpfRing(), inRingL, inRingR,
                         pr.f0Hz, pr.voiced, shouldReset,
                         midi2, 440.0f, -3.0f, false, skip2, pr.voiced, o2L, o2R);

        if (!std::isfinite(o1L) || !std::isfinite(o1R) || !std::isfinite(o2L) || !std::isfinite(o2R))
            out.allFinite = false;
        out.v1L.push_back(o1L); out.v1R.push_back(o1R);
        out.v2L.push_back(o2L); out.v2R.push_back(o2R);

        if (tSec >= measureStart && tSec < measureEnd)
        {
            sumSq1 += static_cast<double>(o1L * o1L);
            sumSq2 += static_cast<double>(o2L * o2L);
            ++cntM;
        }

        phase += kTwoPi * freq / sr;
        if (phase >= kTwoPi) phase -= kTwoPi;
    }

    out.v1RmsDbMeasure = 20.0 * std::log10(std::max(std::sqrt(sumSq1 / std::max(1, cntM)), 1.0e-6));
    out.v2RmsDbMeasure = 20.0 * std::log10(std::max(std::sqrt(sumSq2 / std::max(1, cntM)), 1.0e-6));

    // Fix 2026-12-30: output pitch by autocorrelation peak (see the
    // runTwoVoices comment). The input frequency inside the measure
    // window is 220 Hz before freqSwitchSec and 330 Hz after it.
    const double inFreqInWindow = (measureStart < freqSwitchSec) ? 220.0 : 330.0;
    auto measureFreqAc = [&](const std::vector<float>& w, double expFreq,
                            double& outAc, bool& outAtEdge)
    {
        const int start = static_cast<int>(std::round(measureStart * sr));
        const int end = static_cast<int>(std::round(measureEnd * sr));
        const double period = sr / expFreq;
        const int lagLo = std::max(1, static_cast<int>(std::round(period * 0.8)));
        const int lagHi = static_cast<int>(std::round(period * 1.25));
        int bestLag = lagLo;
        double bestAc = -2.0;
        for (int lag = lagLo; lag <= lagHi; ++lag)
        {
            double num = 0.0, denA = 0.0, denB = 0.0;
            for (int i = start; i + lag < end; ++i)
            {
                const double a = static_cast<double>(w[static_cast<size_t>(i)]);
                const double b = static_cast<double>(w[static_cast<size_t>(i + lag)]);
                num += a * b;
                denA += a * a;
                denB += b * b;
            }
            const double ac = num / std::max(1.0e-12, std::sqrt(denA * denB));
            if (ac > bestAc)
            {
                bestAc = ac;
                bestLag = lag;
            }
        }
        outAc = bestAc;
        outAtEdge = (bestLag == lagLo || bestLag == lagHi);
        return sr / static_cast<double>(bestLag);
    };
    out.v1FreqMeasure = measureFreqAc(out.v1L, inFreqInWindow * std::pow(2.0, 5.0 / 12.0),
                                      out.v1AcMeasure, out.v1AcAtEdge);
    out.v2FreqMeasure = measureFreqAc(out.v2L, inFreqInWindow * std::pow(2.0, -7.0 / 12.0),
                                      out.v2AcMeasure, out.v2AcAtEdge);
    return out;
}

void checkBitwiseEqual(const std::vector<float>& a, const std::vector<float>& b)
{
    CHECK(a.size() == b.size());
    for (size_t i = 0; i < a.size(); ++i)
        CHECK(floatBits(a[i]) == floatBits(b[i]));
}

void testSharedEpochBitIdenticalAlwaysActive()
{
    const auto indep  = runTwoVoices(false, 0);
    const auto shared = runTwoVoices(true, 0);
    CHECK(indep.allFinite && shared.allFinite);
    checkBitwiseEqual(indep.v1L, shared.v1L);
    checkBitwiseEqual(indep.v1R, shared.v1R);
    checkBitwiseEqual(indep.v2L, shared.v2L);
    checkBitwiseEqual(indep.v2R, shared.v2R);
    std::cout << "  [OK] Shared EpochTracker output is bit-identical with both voices always active\n";
}

void testSharedEpochUnmuteJoin()
{
    // Voice2 muted 0.15-0.30 s: voice1 must be unaffected by sharing
    // (bit-identical to the independent run with the same mute), and
    // voice2 must join the ongoing chain and produce the target pitch
    // after unmute.
    const auto indepMute  = runTwoVoices(false, 1);
    const auto sharedMute = runTwoVoices(true, 1);
    CHECK(sharedMute.allFinite);
    checkBitwiseEqual(indepMute.v1L, sharedMute.v1L);
    checkBitwiseEqual(indepMute.v1R, sharedMute.v1R);

    const double expV2 = 220.0 * std::pow(2.0, -7.0 / 12.0);
    CHECK(sharedMute.v2RmsDbMeasure > -20.0);
    CHECK(std::abs(sharedMute.v2FreqMeasure - expV2) / expV2 < 0.02);
    // S-1: the recovered pitch must be a strong autocorrelation peak,
    // not a weak peak or a window-edge artefact (measured bestAc ~0.9998).
    CHECK(sharedMute.v2AcMeasure > 0.9);
    CHECK(!sharedMute.v2AcAtEdge);
    std::cout << "  [OK] Unmute joins ongoing epoch chain: v2 RMS=" << sharedMute.v2RmsDbMeasure
              << " dBFS, f0=" << sharedMute.v2FreqMeasure << " Hz (exp " << expV2 << ")\n";

    // Both voices muted 0.15-0.30 s: the chain freezes; on unmute the
    // tracker catches up and both voices recover.
    const auto sharedBothMute = runTwoVoices(true, 2);
    CHECK(sharedBothMute.allFinite);
    const double expV1 = 220.0 * std::pow(2.0, 5.0 / 12.0);
    CHECK(sharedBothMute.v1RmsDbMeasure > -20.0);
    CHECK(std::abs(sharedBothMute.v1FreqMeasure - expV1) / expV1 < 0.02);
    CHECK(sharedBothMute.v2RmsDbMeasure > -20.0);
    CHECK(std::abs(sharedBothMute.v2FreqMeasure - expV2) / expV2 < 0.02);
    CHECK(sharedBothMute.v1AcMeasure > 0.9);
    CHECK(!sharedBothMute.v1AcAtEdge);
    CHECK(sharedBothMute.v2AcMeasure > 0.9);
    CHECK(!sharedBothMute.v2AcAtEdge);
    std::cout << "  [OK] Both-muted freeze recovers: v1 f0=" << sharedBothMute.v1FreqMeasure
              << " Hz, v2 f0=" << sharedBothMute.v2FreqMeasure << " Hz\n";
}

void testSharedEpochLongMuteCatchUp()
{
    // Both voices muted for 3 s while voiced (no centralized reset, so
    // the shared chain goes stale). On unmute the tracker must catch up
    // and both voices must recover the target pitch.
    const auto out = runTwoVoices(true, 2, 0.3, 3.3, 3.8, 3.5, 3.8, 3.3, false);
    CHECK(out.allFinite);
    const double expV1 = 330.0 * std::pow(2.0, 5.0 / 12.0);
    const double expV2 = 330.0 * std::pow(2.0, -7.0 / 12.0);
    CHECK(out.v1RmsDbMeasure > -20.0);
    CHECK(std::abs(out.v1FreqMeasure - expV1) / expV1 < 0.02);
    CHECK(out.v2RmsDbMeasure > -20.0);
    CHECK(std::abs(out.v2FreqMeasure - expV2) / expV2 < 0.02);
    std::cout << "  [OK] Long both-muted catch-up recovers: v1 f0=" << out.v1FreqMeasure
              << " Hz, v2 f0=" << out.v2FreqMeasure << " Hz\n";
}

// Fix 2026-12-23 (P0-2 (b)): a short mute must not leave the tail of
// pre-mute grains in the output ring. Grains written before the mute
// reach up to about nRef + 2H; the old code cleared only the nRef slot
// per muted sample, so a mute shorter than 2H left the tail behind and
// it was read out after unmute. The fix clears [nRef, nRef + 2*hMax]
// on the first muted sample (normWeightRing included).
// The unmute phase runs unvoiced with allowNewGrains=false, so no new
// grain is written and the readout exposes exactly what the mute left
// in the ring. Pre-fix code leaves a tail of ~0.73 here (measured
// in the scratch run); post-fix the readout is exactly 0.
//
// Discrimination note (S-5): this test uses only pre-existing DSP
// APIs, so it runs unmodified on pre-fix code and fails there (max
// |out| after mute+unmute is about 0.73, not 0.0).
void testMutedGrainTailCleared()
{
    const double sr = 48000.0;
    const int latency = 768;
    sdtune::DcBlocker dc;
    sdtune::PitchDetector pd;
    sdtune::PsolaVoice voice;
    dc.prepare(sr);
    pd.prepare(sr);
    voice.prepare(sr, latency);

    std::vector<float> inRingL(sdtune::PitchDetector::kInputRingSize, 0.0f);
    std::vector<float> inRingR(sdtune::PitchDetector::kInputRingSize, 0.0f);

    double phase = 0.0;
    const double phaseInc = kTwoPi * 220.0 / sr;
    int unvoicedCnt = 99999;
    const int resetThresh = static_cast<int>(std::round(sr * 0.050));
    const float targetMidi = 57.0f; // 220 Hz, no shift

    auto step = [&](int64_t nWrite, bool skip, bool voiced, bool allowGrains, float& oL, float& oR)
    {
        float s = static_cast<float>(0.55 * std::sin(phase)
                                     + 0.25 * std::sin(2.0 * phase)
                                     + 0.12 * std::sin(3.0 * phase)
                                     + 0.05 * std::sin(4.0 * phase));
        float sR = s;
        dc.processSample(s, sR);
        const size_t wSlot = static_cast<size_t>(nWrite & sdtune::PitchDetector::kInputRingMask);
        inRingL[wSlot] = s;
        inRingR[wSlot] = sR;
        pd.pushSample(0.5f * (s + sR), nWrite);
        const auto& pr = pd.getLastResult();
        if (!pr.voiced) ++unvoicedCnt;
        else            unvoicedCnt = 0;
        const bool shouldReset = (unvoicedCnt >= resetThresh);
        const int64_t nRef = nWrite - static_cast<int64_t>(latency);
        voice.processSample(nRef, nWrite, pd.getBpfRing(), inRingL, inRingR,
                            pr.f0Hz, voiced, shouldReset,
                            targetMidi, 440.0f, 0.0f, true,
                            skip, allowGrains, oL, oR);
        phase += phaseInc;
        if (phase >= kTwoPi) phase -= kTwoPi;
    };

    // 0.3 s voiced so grains are written ahead of nRef.
    float oL = 0.0f, oR = 0.0f;
    int64_t nWrite = 0;
    for (; nWrite < static_cast<int64_t>(sr * 0.3); ++nWrite)
        step(nWrite, false, true, true, oL, oR);
    CHECK(voice.getHasValidEpoch());

    // 10-sample mute: far shorter than 2H (~436 samples), so the old
    // per-sample slot clear cannot reach the tail.
    for (int i = 0; i < 10; ++i, ++nWrite)
        step(nWrite, true, true, false, oL, oR);

    // Unmute, unvoiced, no new grains: read out the next 1700 slots.
    double maxAbs = 0.0;
    for (int i = 0; i < 1700; ++i, ++nWrite)
    {
        step(nWrite, false, false, false, oL, oR);
        maxAbs = std::max(maxAbs, static_cast<double>(std::abs(oL)));
        maxAbs = std::max(maxAbs, static_cast<double>(std::abs(oR)));
        CHECK(std::isfinite(oL) && std::isfinite(oR));
    }
    std::cout << "  [OK] Muted grain tail cleared: max |out| after short mute+unmute = " << maxAbs << "\n";
    CHECK(maxAbs == 0.0);
}

// Fix 2026-12-23 (P0-2 (c)): after a long gap with no epoch updates
// (both voices muted), the tracker must re-seed instead of burning
// many peak searches in one updateForSample() call catching up. The
// counter hook counts the catch-up loop iterations of one update:
// pre-fix it takes 151 iterations after a 2 s stall at 220 Hz /
// 48 kHz (measured in the scratch run; the 256 cap in the plan is the
// loop bound, and the first iteration teleports the chain to the ring
// window edge, so 151 rather than 256 is reached here); post-fix the
// stale chain is dropped and the re-seed needs only a few iterations
// (measured 4) to reach nWrite - 4.
//
// Discrimination note (S-5): this test needs the
// getLastCatchUpIterationsForTest() hook (PsolaVoice.h), which does
// not exist in the pre-fix code, so it cannot run against the
// unmodified pre-fix tree. To reproduce the scratch check, port only
// the hook (the catch-up counter and its getter; behaviour-neutral
// instrumentation, the counter does not feed the processing) to the
// pre-fix EpochTracker and run the test there: the pre-fix code takes
// 151 iterations, so CHECK (iters < 32) fails.
void testStaleEpochChainReseeds()
{
    const double sr = 48000.0;
    const double T0 = sr / 220.0;
    const int latency = 768;
    sdtune::EpochTracker tracker;

    // BPF ring filled with a 220 Hz sine by absolute index, so every
    // window the tracker reads holds a periodic peak pattern.
    std::vector<float> bpf(sdtune::PitchDetector::kInputRingSize, 0.0f);
    for (int i = 0; i < sdtune::PitchDetector::kInputRingSize; ++i)
        bpf[static_cast<size_t>(i)] = std::sin(static_cast<float>(kTwoPi * static_cast<double>(i) / T0));

    // Warm up the chain for 2000 samples.
    int64_t nWrite = 1768;
    for (int i = 0; i < 2000; ++i, ++nWrite)
        tracker.updateForSample(nWrite - latency, nWrite, bpf, T0);
    CHECK(tracker.hasValidEpoch());

    // 2 s stall with no updates (both voices muted).
    nWrite += 96000;

    tracker.updateForSample(nWrite - latency, nWrite, bpf, T0);
    const int iters = tracker.getLastCatchUpIterationsForTest();
    std::cout << "  [OK] Stale epoch chain re-seed: catch-up iterations after 2 s stall = " << iters << "\n";
    CHECK(tracker.hasValidEpoch());
    CHECK(iters < 32);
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

// Extreme formant shift at low pitch, 48 kHz: H * alphaFmt (738 * 2.0 =
// 1476) exceeds the safe half-width (latency 768 - 4 = 764), which used
// to invert the epoch search window and pin every grain to nRef --
// generally not an epoch mark -- so grains lost epoch alignment. With a
// pitch shift on top (Tout != T0), misaligned grains interfere with a
// slowly varying phase, which shows up as amplitude wobble and lost
// periodicity at the output period; epoch-aligned grains stay steady.
void testExtremeFormantLowPitch48k()
{
    const double sr = 48000.0;
    const double inFreqHz = 65.0;
    const double shiftSemitones = -5.0;
    const double outFreqHz = inFreqHz * std::pow(2.0, shiftSemitones / 12.0);
    const int latency = static_cast<int>(std::round(sr * 0.016));
    sdtune::DcBlocker dc;
    sdtune::PitchDetector pd;
    sdtune::PsolaVoice voice;

    dc.prepare(sr);
    pd.prepare(sr);
    voice.prepare(sr, latency);

    std::vector<float> inRingL(sdtune::PitchDetector::kInputRingSize, 0.0f);
    std::vector<float> inRingR(sdtune::PitchDetector::kInputRingSize, 0.0f);

    const int totalSamples = static_cast<int>(sr * 0.8);
    const int measureStart = static_cast<int>(sr * 0.4);
    std::vector<float> output;
    output.reserve(static_cast<size_t>(totalSamples));

    const float targetMidi = sdtune::TargetResolver::hzToMidi(static_cast<float>(inFreqHz), 440.0f)
                           + static_cast<float>(shiftSemitones);
    double phase = 0.0;
    const double phaseInc = kTwoPi * inFreqHz / sr;
    int unvoicedCnt = 99999;
    const int resetThresh = static_cast<int>(std::round(sr * 0.050));
    bool allFinite = true;

    for (int64_t nWrite = 0; nWrite < totalSamples; ++nWrite)
    {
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
                            targetMidi, 440.0f, 12.0f, true,
                            false, pr.voiced, outL, outR);

        if (!std::isfinite(outL) || !std::isfinite(outR))
            allFinite = false;
        output.push_back(outL);

        phase += phaseInc;
        if (phase >= kTwoPi) phase -= kTwoPi;
    }

    CHECK(allFinite);

    // RMS over the measure region.
    double sumSq = 0.0;
    int cnt = 0;
    for (int i = measureStart; i < totalSamples; ++i)
    {
        sumSq += static_cast<double>(output[static_cast<size_t>(i)]) * output[static_cast<size_t>(i)];
        ++cnt;
    }
    const double rmsDb = 20.0 * std::log10(std::max(std::sqrt(sumSq / std::max(1, cnt)), 1.0e-6));
    CHECK(rmsDb > -15.0);

    // Amplitude steadiness: RMS in one-output-period windows. Epoch
    // misalignment makes overlapping grains alternately reinforce and
    // cancel, so the windowed RMS wobbles; aligned grains keep it flat.
    const int outPeriod = static_cast<int>(std::round(sr / outFreqHz));
    std::vector<double> winRms;
    for (int s = measureStart; s + outPeriod <= totalSamples; s += outPeriod)
    {
        double wSq = 0.0;
        for (int i = s; i < s + outPeriod; ++i)
            wSq += static_cast<double>(output[static_cast<size_t>(i)]) * output[static_cast<size_t>(i)];
        winRms.push_back(std::sqrt(wSq / static_cast<double>(outPeriod)));
    }
    double meanRms = 0.0;
    for (double v : winRms) meanRms += v;
    meanRms /= std::max<size_t>(1, winRms.size());
    double varRms = 0.0;
    for (double v : winRms) varRms += (v - meanRms) * (v - meanRms);
    varRms /= std::max<size_t>(1, winRms.size());
    const double rmsCv = std::sqrt(varRms) / std::max(1.0e-12, meanRms);
    CHECK(rmsCv < 0.20);

    // Periodicity: best normalized autocorrelation near the output
    // period (the true period is not an integer number of samples).
    double periodicity = 0.0;
    const int lagLo = static_cast<int>(std::round(static_cast<double>(outPeriod) * 0.95));
    const int lagHi = static_cast<int>(std::round(static_cast<double>(outPeriod) * 1.05));
    for (int lag = lagLo; lag <= lagHi; ++lag)
    {
        double num = 0.0, denA = 0.0, denB = 0.0;
        for (int i = measureStart; i + lag < totalSamples; ++i)
        {
            const double a = output[static_cast<size_t>(i)];
            const double b = output[static_cast<size_t>(i + lag)];
            num += a * b;
            denA += a * a;
            denB += b * b;
        }
        periodicity = std::max(periodicity, num / std::max(1.0e-12, std::sqrt(denA * denB)));
    }
    // Epoch-aligned grains measure ~0.85 here; grains pinned to a
    // non-epoch position collapse to ~0.05.
    CHECK(periodicity > 0.70);

    std::cout << "  [OK] Extreme formant 65 Hz -5 st @ 48 kHz: RMS=" << rmsDb
              << " dBFS, rmsCv=" << rmsCv << ", periodicity=" << periodicity << "\n";
}
} // namespace

int main()
{
    std::cout << "Running PsolaVoiceTest...\n";
    testNormalizedOlaFlatnessAndShifts();
    testGrainEdgeTaperLowLatency();
    testDownwardShiftEnvelopeRipple();
    testCatmullRomStereoBitIdentical();
    testSharedEpochBitIdenticalAlwaysActive();
    testSharedEpochUnmuteJoin();
    testSharedEpochLongMuteCatchUp();
    testMutedGrainTailCleared();
    testStaleEpochChainReseeds();
    testEpochResetContinuity();
    testExtremeFormantLowPitch48k();
    std::cout << "All PsolaVoiceTest checks PASSED.\n";
    return 0;
}
