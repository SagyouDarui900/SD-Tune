#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sdtune
{

struct PitchFrameResult
{
    float f0Hz       = 220.0f;
    bool  voiced     = false;
    float cmndf      = 1.0f;
    float rmsDb      = -96.0f;
    float hfRatio    = 0.0f;
    float zcr        = 0.0f;
    float confidence = 0.0f;
};

/**
 * Module 1: Streaming YIN Pitch & 3-Metric Voicing Detector
 *
 * - Native-rate 2nd-order Butterworth BPF (50 Hz - 1800 Hz) into 2^15 ring buffer for EPOCH
 * - Sample-rate decimated BPF stream (~44.1-48 kHz) into YIN ring buffer (D = 1, 2, 4)
 * - 2.0 ms hop trigger (block-size independent)
 * - YIN + Parabolic interpolation + +/-12st octave hysteresis
 * - 3-metric voicing gate: RMS >= -58 dBFS, CMNDF <= 0.30, HF ratio <= 0.55 & ZCR <= 0.35
 */
class PitchDetector
{
public:
    static constexpr int    kInputRingSize        = 32768; // 2^15
    static constexpr int    kInputRingMask        = kInputRingSize - 1;
    static constexpr int    kYinRingSize          = 4096;  // 2^12
    static constexpr int    kYinRingMask          = kYinRingSize - 1;
    static constexpr int    kMaxYinLag            = 1024;
    static constexpr double kMinFreqHz            = 65.0;
    static constexpr double kMaxFreqHz            = 1400.0;
    static constexpr float  kYinThreshold         = 0.12f;
    static constexpr float  kOctaveHystCmndfMax   = 0.22f;
    static constexpr float  kVoicedRmsMinDb       = -58.0f;
    static constexpr float  kVoicedCmndfMax       = 0.30f;
    static constexpr float  kVoicedHfRatioMax     = 0.55f;
    static constexpr float  kVoicedZcrMax         = 0.35f;

    // Fix 2026-12-30 (2-1): Schmidt-trigger voicing gate. Enter
    // (unvoiced -> voiced) is stricter than the old single
    // thresholds; Stay (voiced -> voiced) is looser, so a frame
    // whose metrics wobble around the old thresholds no longer
    // chatters voiced on/off every 2 ms hop. The RMS Stay value is
    // kVoicedRmsMinDb - 3.0f = -61.0 dB.
    static constexpr float  kVoicedCmndfEnter     = 0.26f;
    static constexpr float  kVoicedHfRatioEnter   = 0.50f;
    static constexpr float  kVoicedZcrEnter       = 0.33f;
    static constexpr float  kVoicedCmndfStay      = 0.35f;
    static constexpr float  kVoicedHfRatioStay    = 0.60f;
    static constexpr float  kVoicedZcrStay        = 0.38f;

    // Fix 2026-12-30 (2-1): the voicing gate as a pure function of
    // the previous frame's voiced state, so analyzeFrame() and the
    // hysteresis test share one implementation. freqValid is applied
    // by the caller, not here.
    static bool voicingGate(bool prevVoiced, float rmsDb, float cmndfVal,
                            float hfRatio, float zcr) noexcept
    {
        if (prevVoiced)
        {
            return (rmsDb >= kVoicedRmsMinDb - 3.0f)
                && (cmndfVal <= kVoicedCmndfStay)
                && (hfRatio <= kVoicedHfRatioStay)
                && (zcr <= kVoicedZcrStay);
        }
        return (rmsDb >= kVoicedRmsMinDb)
            && (cmndfVal <= kVoicedCmndfEnter)
            && (hfRatio <= kVoicedHfRatioEnter)
            && (zcr <= kVoicedZcrEnter);
    }

    PitchDetector()
    {
        rawMonoRing.assign(kInputRingSize, 0.0f);
        hfMonoRing.assign(kInputRingSize, 0.0f);
        bpfMonoRing.assign(kInputRingSize, 0.0f);
        yinRing.assign(kYinRingSize, 0.0f);
        yinScratch.assign(2 * kMaxYinLag, 0.0f);
        prepare(48000.0);
    }

    // Audit fix 2026-12-22 (P2): the analysis latency follows the
    // latency mode (16.0 ms default, 8.0 / 4.0 ms low-latency modes).
    // The YIN window itself does not depend on the latency; only the
    // nRef offset and the RMS/ZCR window in analyzeFrame() shrink.
    void prepare(double sr, double latencyMs = 16.0) noexcept
    {
        sampleRate = (sr > 0.0) ? sr : 44100.0;
        latencySamples = std::max(64, static_cast<int>(std::round(sampleRate * (latencyMs * 0.001))));

        // Integer decimation factor: D = 1 (44.1/48k), D = 2 (88.2/96k), D = 4 (192k)
        decimationFactor = std::max(1, static_cast<int>(std::round(sampleRate / 48000.0)));
        effectiveSampleRate = sampleRate / static_cast<double>(decimationFactor);

        yinWindowLen = std::clamp(
            static_cast<int>(std::floor(effectiveSampleRate / kMinFreqHz)),
            32, kMaxYinLag - 2);
        minLag = std::max(2, static_cast<int>(std::floor(effectiveSampleRate / kMaxFreqHz)) - 2);
        maxLag = std::min(kMaxYinLag - 1, yinWindowLen);

        hopSamples = std::max(1, static_cast<int>(std::round(sampleRate * 0.002)));

        // Configure Butterworth filters. The 1800 Hz lowpass is a
        // 4th-order cascade (two biquads) so high-frequency noise is
        // attenuated by ~90 dB at the decimation folding band instead
        // of ~45 dB with a single 2nd-order stage.
        hpf50.setHighPass(sampleRate, 50.0);
        lpf1800Stage1.setLowPass(sampleRate, 1800.0, 0.54119610f);
        lpf1800Stage2.setLowPass(sampleRate, 1800.0, 1.30656297f);
        hpf4000.setHighPass(sampleRate, 4000.0);

        reset();
    }

    void reset() noexcept
    {
        std::fill(rawMonoRing.begin(), rawMonoRing.end(), 0.0f);
        std::fill(hfMonoRing.begin(),  hfMonoRing.end(),  0.0f);
        std::fill(bpfMonoRing.begin(), bpfMonoRing.end(), 0.0f);
        std::fill(yinRing.begin(),     yinRing.end(),     0.0f);
        yinCmndf.fill(1.0f);

        hpf50.reset();
        lpf1800Stage1.reset();
        lpf1800Stage2.reset();
        hpf4000.reset();

        analysisEnabled = true;
        yinWriteCount = 0;
        decimCounter  = 0;
        hopCounter    = 0;

        resetPitchHistory();
        lastResult = {};
    }

    void resetPitchHistory() noexcept
    {
        prevFrameVoiced = false;
        prevF0Hz        = 0.0f;
        // Fix 2026-12-30 (2-2): the 3-frame median filter state.
        f0MedianBuf = {};
        f0MedianCount = 0;
        f0MedianIndex = 0;
    }

    // Fix 2026-12-30 (2-2): test hook for the 3-frame median filter.
    // Feeds one clamped voiced candidate through the same
    // medianFilterF0() analyzeFrame() uses and returns the filtered
    // f0. It does not touch prevFrameVoiced / prevF0Hz / lastResult,
    // but it does advance the median filter state (f0MedianBuf /
    // f0MedianCount / f0MedianIndex), so it must only be called on a
    // dedicated instance, never on a detector in live use.
    float medianFilterF0ForTest(float clampedCand) noexcept
    {
        return medianFilterF0(std::clamp(clampedCand,
                                          static_cast<float>(kMinFreqHz),
                                          static_cast<float>(kMaxFreqHz)));
    }

    // Clears the last analysis result (voiced=false) without touching
    // the rings. Used while host-bypassed so the first samples after
    // unbypass do not act on a stale pre-bypass voiced result before
    // the first post-bypass hop runs.
    void clearLastResult() noexcept
    {
        lastResult = {};
        resetPitchHistory();
    }

    /**
     * Feeds one DC-blocked mono sample at absolute index nWrite.
     * Returns true when a 2.0 ms hop analysis frame was evaluated.
     */
    bool pushSample(float monoSample, int64_t nWrite) noexcept
    {
        const size_t ringSlot = static_cast<size_t>(nWrite & kInputRingMask);
        rawMonoRing[ringSlot] = monoSample;

        const float hfSample = hpf4000.process(monoSample);
        hfMonoRing[ringSlot] = hfSample;

        const float bpfSample = lpf1800Stage2.process(lpf1800Stage1.process(hpf50.process(monoSample)));
        bpfMonoRing[ringSlot] = bpfSample;

        if (decimCounter == 0)
        {
            const size_t ySlot = static_cast<size_t>(yinWriteCount & kYinRingMask);
            yinRing[ySlot] = bpfSample;
            ++yinWriteCount;
        }
        if (++decimCounter >= decimationFactor)
            decimCounter = 0;

        if (++hopCounter >= hopSamples)
        {
            hopCounter = 0;
            // M6: when analysis is disabled (all outputs muted) the rings keep
            // being fed, so detection resumes on fresh data when re-enabled.
            if (analysisEnabled)
            {
                analyzeFrame(nWrite);
                return true;
            }
            return false;
        }
        return false;
    }

    // M6: disables only the YIN analysis; pushSample keeps feeding the rings
    // (biquads + decimation), so no re-acquisition delay occurs on resume.
    void setAnalysisEnabled(bool enabled) noexcept
    {
        if (!enabled && analysisEnabled)
            hopCounter = 0;
        analysisEnabled = enabled;
    }

    bool isAnalysisEnabled() const noexcept { return analysisEnabled; }

    const PitchFrameResult& getLastResult() const noexcept { return lastResult; }
    const std::vector<float>& getBpfRing() const noexcept { return bpfMonoRing; }

    int getDecimationFactor() const noexcept { return decimationFactor; }
    double getEffectiveSampleRate() const noexcept { return effectiveSampleRate; }
    int getYinWindowLen() const noexcept { return yinWindowLen; }
    int getHopSamples() const noexcept { return hopSamples; }
    int getLatencySamples() const noexcept { return latencySamples; }

private:
    // BiquadT is shared by the four pre-filters. hpf50 uses the double
    // instantiation (BiquadD) as a preventive change: the verification
    // (2026-12-23, P1-4) measured the float-vs-double response deviation
    // at 192 kHz / 50 Hz as at most 0.02 dB (20 Hz), 0.00 dB at 50 Hz and
    // above, so an audible effect is not established. The other three
    // stages stay float so the BPF signal feeding YIN is unchanged.
    template <typename T>
    struct BiquadT
    {
        T b0 = T(1.0), b1 = T(0.0), b2 = T(0.0), a1 = T(0.0), a2 = T(0.0);
        T z1 = T(0.0), z2 = T(0.0);

        void reset() noexcept { z1 = T(0.0); z2 = T(0.0); }

        void setLowPass(double sr, double freqHz, T q = T(0.70710678118654752440)) noexcept
        {
            constexpr T kPi = T(3.14159265358979323846);
            const T w0 = T(2.0) * kPi * std::min(static_cast<T>(freqHz), T(0.45) * static_cast<T>(sr)) / static_cast<T>(sr);
            const T cosW0 = std::cos(w0);
            const T alpha = std::sin(w0) / (T(2.0) * q);
            const T a0Inv = T(1.0) / (T(1.0) + alpha);

            b0 = ((T(1.0) - cosW0) * T(0.5)) * a0Inv;
            b1 =  (T(1.0) - cosW0)        * a0Inv;
            b2 = b0;
            a1 = (-T(2.0) * cosW0)        * a0Inv;
            a2 = (T(1.0) - alpha)         * a0Inv;
            reset();
        }

        void setHighPass(double sr, double freqHz) noexcept
        {
            constexpr T kPi = T(3.14159265358979323846);
            constexpr T kInvSqrt2 = T(0.70710678118654752440);
            const T w0 = T(2.0) * kPi * std::min(static_cast<T>(freqHz), T(0.45) * static_cast<T>(sr)) / static_cast<T>(sr);
            const T cosW0 = std::cos(w0);
            const T alpha = std::sin(w0) * kInvSqrt2;
            const T a0Inv = T(1.0) / (T(1.0) + alpha);

            b0 =  ((T(1.0) + cosW0) * T(0.5)) * a0Inv;
            b1 = -(T(1.0) + cosW0)         * a0Inv;
            b2 = b0;
            a1 = (-T(2.0) * cosW0)         * a0Inv;
            a2 = (T(1.0) - alpha)          * a0Inv;
            reset();
        }

        // Input/output stay float at the boundary; the state and
        // coefficients run in T.
        float process(float x) noexcept
        {
            const T y = b0 * static_cast<T>(x) + z1;
            z1 = b1 * static_cast<T>(x) - a1 * y + z2;
            z2 = b2 * static_cast<T>(x) - a2 * y;
            return static_cast<float>(y);
        }
    };

    using Biquad  = BiquadT<float>;
    using BiquadD = BiquadT<double>;

    float parabolicRefine(int tau0) const noexcept
    {
        if (tau0 <= 1 || tau0 >= maxLag - 1)
            return static_cast<float>(tau0);

        const float s0 = yinCmndf[static_cast<size_t>(tau0 - 1)];
        const float s1 = yinCmndf[static_cast<size_t>(tau0)];
        const float s2 = yinCmndf[static_cast<size_t>(tau0 + 1)];
        const float denom = 2.0f * (s0 - 2.0f * s1 + s2);

        if (denom <= 1.0e-12f)
            return static_cast<float>(tau0);

        const float delta = std::clamp((s0 - s2) / denom, -0.5f, 0.5f);
        return static_cast<float>(tau0) + delta;
    }

    int findLocalMinimumNear(int centerLag, int searchRadius) const noexcept
    {
        const int lo = std::max(minLag, centerLag - searchRadius);
        const int hi = std::min(maxLag - 1, centerLag + searchRadius);

        int bestTau = lo;
        float bestVal = yinCmndf[static_cast<size_t>(lo)];
        for (int t = lo + 1; t <= hi; ++t)
        {
            const float val = yinCmndf[static_cast<size_t>(t)];
            if (val < bestVal)
            {
                bestVal = val;
                bestTau = t;
            }
        }

        // Slide to true valley bottom if still decreasing right outside lo..hi
        while (bestTau + 1 <= maxLag - 1 && yinCmndf[static_cast<size_t>(bestTau + 1)] < yinCmndf[static_cast<size_t>(bestTau)])
            ++bestTau;
        while (bestTau - 1 >= minLag && yinCmndf[static_cast<size_t>(bestTau - 1)] < yinCmndf[static_cast<size_t>(bestTau)])
            --bestTau;

        return bestTau;
    }

    void analyzeFrame(int64_t nWrite) noexcept
    {
        const int64_t nRef = nWrite - static_cast<int64_t>(latencySamples);

        // 1. Evaluate RMS, HF energy ratio, and ZCR over an asymmetric window
        // that extends 16 ms into the past and up to min(latency-4, 8 ms) ahead.
        // This preserves >= 1 full low-frequency cycle even in 4 ms / 8 ms modes
        // without adding any latency.
        const int winBack = std::min(static_cast<int>(kInputRingSize) / 4,
                                     std::max(32, static_cast<int>(std::round(sampleRate * 0.016))));
        const int winFwd  = std::min(latencySamples - 4,
                                     std::max(32, static_cast<int>(std::round(sampleRate * 0.008))));
        const int64_t winStart = nRef - static_cast<int64_t>(winBack);
        const int64_t winEnd   = nRef + static_cast<int64_t>(winFwd);
        const int winLen = static_cast<int>(winEnd - winStart);

        // Energy sums use float with four independent partial sums (same
        // pattern as the YIN difference function below), so the reduction
        // has no serial double dependency chain and can be vectorized.
        // The sums differ from the previous double accumulation only by
        // float rounding (relative error ~1e-6..1e-4 over the longest
        // 3072-sample window at 192 kHz); rmsDb / hfRatio move by far
        // less than the voicing-gate margins, and the pitch tests bound
        // the resulting f0 change to 1.5 cents. The zero-crossing count
        // is sequential by definition and stays exact.
        float t0 = 0.0f, t1 = 0.0f, t2 = 0.0f, t3 = 0.0f;
        float h0 = 0.0f, h1 = 0.0f, h2 = 0.0f, h3 = 0.0f;
        int zeroCrossings = 0;
        float prevRaw = rawMonoRing[static_cast<size_t>(winStart & kInputRingMask)];

        int64_t idx = winStart;
        const int64_t winEnd4 = winStart + (static_cast<int64_t>(winLen) & ~int64_t{3});
        for (; idx < winEnd4; idx += 4)
        {
            const size_t s0 = static_cast<size_t>(idx & kInputRingMask);
            const size_t s1 = static_cast<size_t>((idx + 1) & kInputRingMask);
            const size_t s2 = static_cast<size_t>((idx + 2) & kInputRingMask);
            const size_t s3 = static_cast<size_t>((idx + 3) & kInputRingMask);

            const float r0 = rawMonoRing[s0];
            const float r1 = rawMonoRing[s1];
            const float r2 = rawMonoRing[s2];
            const float r3 = rawMonoRing[s3];

            t0 += r0 * r0;
            t1 += r1 * r1;
            t2 += r2 * r2;
            t3 += r3 * r3;

            const float f0 = hfMonoRing[s0];
            const float f1 = hfMonoRing[s1];
            const float f2 = hfMonoRing[s2];
            const float f3 = hfMonoRing[s3];

            h0 += f0 * f0;
            h1 += f1 * f1;
            h2 += f2 * f2;
            h3 += f3 * f3;

            // Zero crossings in sample order; the very first window sample
            // has no predecessor inside the window.
            if (idx > winStart)
            {
                if ((prevRaw < 0.0f && r0 >= 0.0f) || (prevRaw >= 0.0f && r0 < 0.0f))
                    ++zeroCrossings;
            }
            if ((r0 < 0.0f && r1 >= 0.0f) || (r0 >= 0.0f && r1 < 0.0f))
                ++zeroCrossings;
            if ((r1 < 0.0f && r2 >= 0.0f) || (r1 >= 0.0f && r2 < 0.0f))
                ++zeroCrossings;
            if ((r2 < 0.0f && r3 >= 0.0f) || (r2 >= 0.0f && r3 < 0.0f))
                ++zeroCrossings;
            prevRaw = r3;
        }
        for (; idx < winEnd; ++idx)
        {
            const size_t slot = static_cast<size_t>(idx & kInputRingMask);
            const float raw = rawMonoRing[slot];
            const float hf  = hfMonoRing[slot];

            t0 += raw * raw;
            h0 += hf * hf;

            if (idx > winStart)
            {
                if ((prevRaw < 0.0f && raw >= 0.0f) || (prevRaw >= 0.0f && raw < 0.0f))
                    ++zeroCrossings;
                prevRaw = raw;
            }
        }

        const float sumSqTotal = (t0 + t1) + (t2 + t3);
        const float sumSqHf    = (h0 + h1) + (h2 + h3);

        const float rms = std::sqrt(sumSqTotal / static_cast<float>(std::max(1, winLen)));
        const float rmsDb = 20.0f * std::log10(std::max(rms, 1.0e-6f));
        const float hfRatio = (sumSqTotal > 1.0e-12f)
            ? (sumSqHf / sumSqTotal)
            : 0.0f;

        const float rawZcr = static_cast<float>(zeroCrossings) / static_cast<float>(std::max(1, winLen - 1));
        const float zcrRateScale = static_cast<float>(sampleRate / 48000.0);
        const float zcr = rawZcr * zcrRateScale;

        // Early silence exit (save YIN CPU during true silence, holds previous f0).
        // Fix 2026-12-30 (M-1): the RMS cut follows the 2-1 hysteresis.
        // A frame after a voiced frame may stay voiced down to -61 dB
        // (Stay), so it must reach the gate instead of exiting here;
        // only below the Stay floor is it true silence. The extra YIN
        // work is limited to the near-silent -61..-58 dB band.
        const float earlyExitRmsDb = prevFrameVoiced ? (kVoicedRmsMinDb - 3.0f) : kVoicedRmsMinDb;
        if (rmsDb < earlyExitRmsDb || yinWriteCount < 2 * yinWindowLen)
        {
            if (rmsDb < kVoicedRmsMinDb - 9.0f || yinWriteCount < 2 * yinWindowLen)
            {
                unvoicedHangoverCount = 0;
                prevFrameVoiced = false;
                f0MedianBuf = {};
                f0MedianCount = 0;
                f0MedianIndex = 0;
            }
            else if (prevFrameVoiced && ++unvoicedHangoverCount >= 3)
            {
                unvoicedHangoverCount = 0;
                prevFrameVoiced = false;
                f0MedianBuf = {};
                f0MedianCount = 0;
                f0MedianIndex = 0;
            }
            lastResult.voiced     = false;
            lastResult.cmndf      = 1.0f;
            lastResult.rmsDb      = rmsDb;
            lastResult.hfRatio    = hfRatio;
            lastResult.zcr        = zcr;
            lastResult.confidence = 0.0f;
            return;
        }

        // 2. YIN Difference Function & CMNDF over latest 2 * W_det decimated samples.
        // H1: the 2*W window is first copied to a linear scratch buffer so the
        // difference function runs on contiguous data (no ring masking per
        // sample). Accumulation is float with four independent partial sums,
        // so the reduction can be vectorized without reassociation.
        // The CMNDF values differ from the previous double accumulation only
        // by float rounding (relative error ~1e-6); tau selection is unchanged
        // except in razor-edge ties, which the pitch tests bound to 1.5 cents.
        const int64_t yStart = yinWriteCount - static_cast<int64_t>(2 * yinWindowLen);
        yinCmndf[0] = 1.0f;

        const int scratchLen = yinWindowLen + maxLag;
        for (int i = 0; i < scratchLen; ++i)
            yinScratch[static_cast<size_t>(i)] = yinRing[static_cast<size_t>((yStart + i) & kYinRingMask)];

        float runningSum = 0.0f;
        for (int tau = 1; tau <= maxLag; ++tau)
        {
            const float* p0 = yinScratch.data();
            const float* p1 = yinScratch.data() + static_cast<size_t>(tau);

            float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f, s3 = 0.0f;
            int j = 0;
            const int jEnd4 = yinWindowLen & ~3;
            for (; j < jEnd4; j += 4)
            {
                const float d0 = p0[j]     - p1[j];
                const float d1 = p0[j + 1] - p1[j + 1];
                const float d2 = p0[j + 2] - p1[j + 2];
                const float d3 = p0[j + 3] - p1[j + 3];
                s0 += d0 * d0;
                s1 += d1 * d1;
                s2 += d2 * d2;
                s3 += d3 * d3;
            }
            for (; j < yinWindowLen; ++j)
            {
                const float d = p0[j] - p1[j];
                s0 += d * d;
            }
            const float diffSum = (s0 + s1) + (s2 + s3);
            runningSum += diffSum;

            yinCmndf[static_cast<size_t>(tau)] = (runningSum > 1.0e-12f)
                ? diffSum * static_cast<float>(tau) / runningSum
                : 1.0f;
        }

        // 3. First dip below kYinThreshold (0.12), fallback to global minimum
        int tau0 = -1;
        for (int tau = minLag; tau < maxLag; ++tau)
        {
            if (yinCmndf[static_cast<size_t>(tau)] < kYinThreshold)
            {
                while (tau + 1 < maxLag && yinCmndf[static_cast<size_t>(tau + 1)] < yinCmndf[static_cast<size_t>(tau)])
                    ++tau;
                tau0 = tau;
                break;
            }
        }

        if (tau0 < 0)
        {
            tau0 = minLag;
            float minVal = yinCmndf[static_cast<size_t>(minLag)];
            for (int tau = minLag + 1; tau < maxLag; ++tau)
            {
                const float val = yinCmndf[static_cast<size_t>(tau)];
                if (val < minVal)
                {
                    minVal = val;
                    tau0 = tau;
                }
            }
        }

        float tauHat = parabolicRefine(tau0);
        float cmndfVal = yinCmndf[static_cast<size_t>(tau0)];
        float fCand = static_cast<float>(effectiveSampleRate / static_cast<double>(std::max(1.0f, tauHat)));

        // 4. Continuity hysteresis against +/- 1 octave jumps (+/- 12 st +/- 80 cent)
        if (prevFrameVoiced && prevF0Hz > 0.0f && fCand > 0.0f)
        {
            auto tryOctaveCandidate = [&](float lagScale) noexcept
            {
                const int targetTau = static_cast<int>(std::round(lagScale * tauHat));
                if (targetTau < minLag || targetTau >= maxLag)
                    return;
                const int radius = std::max(4, static_cast<int>(std::round(targetTau * 0.08)));
                const int altTau = findLocalMinimumNear(targetTau, radius);
                const float altCmndf = yinCmndf[static_cast<size_t>(altTau)];
                if (altCmndf < kOctaveHystCmndfMax)
                {
                    tau0 = altTau;
                    tauHat = parabolicRefine(altTau);
                    cmndfVal = altCmndf;
                    fCand = static_cast<float>(effectiveSampleRate / static_cast<double>(std::max(1.0f, tauHat)));
                }
            };

            const float centDiff = 1200.0f * std::log2(fCand / prevF0Hz);
            if (std::abs(centDiff - 1200.0f) <= 80.0f)
                tryOctaveCandidate(2.0f);
            else if (std::abs(centDiff + 1200.0f) <= 80.0f)
                tryOctaveCandidate(0.5f);
        }

        // 5. Final 3-metric Voicing & Sibilance Gate (fix 2026-12-30,
        // 2-1: Schmidt trigger on prevFrameVoiced; see voicingGate()).
        const bool freqValid = (fCand >= 64.0f && fCand <= 1410.0f);
        const bool isVoiced = freqValid
                           && voicingGate(prevFrameVoiced, rmsDb, cmndfVal, hfRatio, zcr);

        if (isVoiced)
        {
            // Fix 2026-12-30 (2-2): 3-frame median filter on the
            // voiced f0, after the octave hysteresis in section 4.
            // The first two voiced frames pass through unchanged
            // (attack, ~4 ms); from the third frame the median of
            // the latest three candidates is used, so a single-frame
            // spike outside the octave-hysteresis range is removed.
            const float clampedCand = std::clamp(fCand, static_cast<float>(kMinFreqHz), static_cast<float>(kMaxFreqHz));
            lastResult.f0Hz       = medianFilterF0(clampedCand);
            lastResult.confidence = std::clamp(1.0f - cmndfVal, 0.0f, 1.0f);
            // Note (S-4): prevF0Hz takes the median-filtered f0, so
            // the section-4 octave hysteresis on the next frame
            // compares against a value one frame behind the raw
            // candidate. That is the intended one-frame step delay.
            prevF0Hz              = lastResult.f0Hz;
            prevFrameVoiced       = true;
            unvoicedHangoverCount = 0;
        }
        else
        {
            // Hold lastResult.f0Hz on unvoiced frames to avoid pitch-bend spikes on consonant/vowel edges
            lastResult.confidence = 0.0f;
            if (!prevFrameVoiced || ++unvoicedHangoverCount >= 3)
            {
                unvoicedHangoverCount = 0;
                prevFrameVoiced       = false;
                f0MedianBuf = {};
                f0MedianCount = 0;
                f0MedianIndex = 0;
            }
        }

        lastResult.voiced  = isVoiced;
        lastResult.cmndf   = cmndfVal;
        lastResult.rmsDb   = rmsDb;
        lastResult.hfRatio = hfRatio;
        lastResult.zcr     = zcr;
    }

    double sampleRate          = 48000.0;
    double effectiveSampleRate = 48000.0;
    int    latencySamples      = 768;
    int    decimationFactor    = 1;
    int    yinWindowLen        = 738;
    int    unvoicedHangoverCount = 0;
    int    minLag              = 32;
    int    maxLag              = 738;
    int    hopSamples          = 96;

    std::vector<float> rawMonoRing;
    std::vector<float> hfMonoRing;
    std::vector<float> bpfMonoRing;
    std::vector<float> yinRing;
    std::vector<float> yinScratch; // H1: linear copy of the 2*W YIN window (2 * kMaxYinLag)

    std::array<float, kMaxYinLag + 1> yinCmndf {};

    BiquadD hpf50; // double (preventive; see BiquadT comment above)
    Biquad lpf1800Stage1;
    Biquad lpf1800Stage2;
    Biquad hpf4000;

    bool analysisEnabled = true; // M6: false skips analyzeFrame only; rings stay warm
    int64_t yinWriteCount = 0;
    int     decimCounter  = 0;
    int     hopCounter    = 0;

    bool             prevFrameVoiced = false;
    float            prevF0Hz        = 0.0f;
    PitchFrameResult lastResult {};

    // Fix 2026-12-30 (2-2): 3-frame median filter state for f0Hz.
    // f0MedianBuf holds the latest three voiced candidates in ring
    // order; f0MedianCount saturates at 3.
    std::array<float, 3> f0MedianBuf {};
    int f0MedianCount = 0;
    int f0MedianIndex = 0;

    // Fix 2026-12-30 (2-2): returns clampedCand unchanged while
    // fewer than three voiced candidates have been seen, then the
    // median of the latest three. Called only for voiced frames.
    float medianFilterF0(float clampedCand) noexcept
    {
        f0MedianBuf[static_cast<size_t>(f0MedianIndex)] = clampedCand;
        f0MedianIndex = (f0MedianIndex + 1) % 3;
        if (f0MedianCount < 3)
            ++f0MedianCount;
        if (f0MedianCount < 3)
            return clampedCand;
        const float a = f0MedianBuf[0];
        const float b = f0MedianBuf[1];
        const float c = f0MedianBuf[2];
        return std::max(std::min(a, b), std::min(std::max(a, b), c));
    }
};

} // namespace sdtune
