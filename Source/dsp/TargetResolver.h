#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include "ScalePresets.h"

namespace sdtune
{

struct TargetResolveResult
{
    float   mIn        = 69.0f;
    float   mTarget    = 69.0f;
    float   mCorrected = 69.0f;
    uint8_t tuneMode   = 0;     // 0: Thru, 1: Scale, 2: MIDI, 3: MIDI Chord
};

/**
 * Modules 2 & 3: Target Pitch Resolver & Decoupled Vibrato/Trajectory Smoother
 *
 * - Calib conversion (immediate within this module, no smoothing here;
 *   the caller pre-smooths calib over 5.0 ms - see PluginProcessor::calibSmooth)
 * - Priority rules:
 *     1. To MIDI && !MIDI Chord && hasActiveMidi -> absolute last MIDI note
 *     2. To MIDI && MIDI Chord  && hasActiveMidi -> snap m_in to nearest active MIDI pitch class
 *     3. To Scale -> snap m_in to nearest allowed scale pitch class (all OFF = chromatic)
 *     4. Thru -> m_target = m_in
 * - First voiced sample after centralized 50 ms reset snaps m_core & m_track IIR states cleanly
 * - 3.5 Hz 2-stage cascaded LPF vibrato extraction (fix 2026-12-30, 1-3;
 *   was 6.0 Hz 1st-order) + TuneSpeed portamento + Nuance + Amount blend
 * - Note Transition (audit fix 2026-12-22, P2): a 0..200 ms glide applied
 *   to the snapped target before the TuneSpeed tracker. At 0% the glide
 *   is bypassed (mGlide == mTarget), so the pre-fix behaviour is kept.
 * - Humanize (audit fix 2026-12-22, P2): on a sustained target note the
 *   correction relaxes back toward the raw input pitch with a 0.5 s time
 *   constant, scaled by the Humanize amount. At 0% there is no relaxation.
 */
class TargetResolver
{
public:
    // Fix 2026-12-30 (1-3): 3.5 Hz 2-stage cascade. A 6.0 Hz 1st-order
    // LPF attenuates a 5.5 Hz vibrato by only ~2.7 dB, so most of it
    // stayed in mCore and the Nuance re-injection (deltaVib) was weak.
    // Two 3.5 Hz stages leave ~29% of a 5.5 Hz vibrato in mCore, so
    // deltaVib carries ~115% of the input vibrato amplitude (phase
    // lag overshoot) and Nuance 0% keeps the vibrato clearly.
    static constexpr double kVibratoCutoffHz = 3.5;

    void prepare(double sr) noexcept
    {
        sampleRate = (sr > 0.0) ? sr : 44100.0;
        constexpr double kTwoPi = 6.28318530717958647692;
        vibAlpha = std::exp(-kTwoPi * kVibratoCutoffHz / sampleRate);

        lastCachedSpeed = -1.0;
        cachedTuneAlpha = 0.0;
        lastCachedNoteTrans = -1.0;
        cachedGlideAlpha = 0.0;
        // Humanize recurrence step: exp(-1 / (0.5 * sampleRate)), the
        // per-sample factor of exp(-holdSec / 0.5).
        humanizeExpStep = std::exp(-1.0 / (0.5 * sampleRate));
        // Hold timer saturates at 10 s of samples (see processSample);
        // past that the Humanize relaxation has converged (exp(-20)).
        holdCapSamples = static_cast<int>(std::round(sampleRate * 10.0));
        // Vibrato-injection fade-in after target leaps (~25 ms).
        vibFadeStep = 1.0 / std::max(1.0, sampleRate * 0.025);
        // Minimum dwell time before a borderline target flip resets Humanize (~20 ms).
        holdResetDwellSamples = std::max(1, static_cast<int>(std::round(sampleRate * 0.020)));
        reset();
    }

    void reset() noexcept
    {
        hasValidPitchState = false;
        mCorePrev  = 69.0;
        // Fix 2026-12-30 (1-3): reset() has no mIn in scope, so the
        // second cascade stage is initialised to the same constant
        // as the first stage here; the !hasValidPitchState block in
        // processSample() re-initialises both from mIn on the first
        // voiced sample.
        mCorePrev2 = 69.0;
        mTrackPrev = 69.0;
        lastResult = { 69.0f, 69.0f, 69.0f, 0 };
        targetCacheValid = false;
        // Note Transition glide and Humanize hold timer restart with
        // the pitch state (see processSample).
        mGlidePrev = 69.0;
        prevMTargetForHold = 69.0f;
        samplesSinceTargetChange = 0;
        pendingHoldResetSamples = 0;
        vibGateEnv = 1.0;
        // Glide-coefficient cache and Humanize recurrence state restart
        // with the pitch state; the step itself is set by prepare().
        lastCachedNoteTrans = -1.0;
        cachedGlideAlpha = 0.0;
        humanizeExpState = 1.0;
    }

    /**
     * Transpose a MIDI note by diatonic scale degrees within mask.
     * If mask has no notes enabled (chromatic), shifts by raw semitones.
     */
    static float transposeDiatonic(float midiNote, int steps, const std::array<bool, 12>& mask) noexcept
    {
        if (steps == 0)
            return midiNote;

        int activeCount = 0;
        for (bool on : mask)
            if (on) ++activeCount;

        if (activeCount == 0 || activeCount == 12)
            return midiNote + static_cast<float>(steps);

        const float snapped = snapToPitchClassMask(midiNote, mask);
        const float fracOffset = midiNote - snapped;
        int curNote = static_cast<int>(std::lround(snapped));
        const int dir = (steps > 0) ? 1 : -1;
        int remaining = std::abs(steps);
        int safety = 0;

        while (remaining > 0 && safety < 128)
        {
            curNote += dir;
            const int pc = ((curNote % 12) + 12) % 12;
            if (mask[static_cast<size_t>(pc)])
                --remaining;
            ++safety;
        }
        return static_cast<float>(curNote) + fracOffset;
    }

    static uint8_t resolveActiveMode(bool tuneScale, bool tuneMidi, bool tuneChord, bool hasMidiNote) noexcept
    {
        if (tuneMidi && hasMidiNote)
            return tuneChord ? static_cast<uint8_t>(3) : static_cast<uint8_t>(2);
        if (tuneScale)
            return static_cast<uint8_t>(1);
        return static_cast<uint8_t>(0);
    }

    static float hzToMidi(float hz, float calibHz) noexcept
    {
        const float safeHz    = std::max(1.0f, hz);
        const float safeCalib = std::clamp(calibHz, 430.0f, 450.0f);
        return 69.0f + 12.0f * std::log2(safeHz / safeCalib);
    }

    static float snapToPitchClassMask(float mIn, const std::array<bool, 12>& mask) noexcept
    {
        bool anyEnabled = false;
        for (bool on : mask)
        {
            if (on)
            {
                anyEnabled = true;
                break;
            }
        }
        if (!anyEnabled)
            return std::round(mIn); // Chromatic fallback when all 12 pitch classes are OFF

        const int centerNote = static_cast<int>(std::round(mIn));
        float bestNote = mIn;
        float bestDist = 1.0e9f;

        for (int n = centerNote - 12; n <= centerNote + 12; ++n)
        {
            const int pc = ((n % 12) + 12) % 12;
            if (!mask[static_cast<size_t>(pc)])
                continue;

            const float dist = std::abs(static_cast<float>(n) - mIn);
            if (dist < bestDist - 1.0e-6f)
            {
                bestDist = dist;
                bestNote = static_cast<float>(n);
            }
        }
        return bestNote;
    }

    TargetResolveResult processSample(float f0Hz,
                                      bool voiced,
                                      bool shouldResetPitchState,
                                      float calibHz,
                                      bool tuneScale,
                                      bool tuneMidi,
                                      bool tuneChord,
                                      const std::array<bool, 12>& scaleMask,
                                      const std::array<bool, 12>& midiChordMask,
                                      bool hasMidiNote,
                                      int latestMidiNote,
                                      float tuneSpeedPct,
                                      float nuancePct,
                                      float amountPct,
                                      float humanizePct = 0.0f,
                                      float noteTransPct = 0.0f,
                                      float midiPitchBendSt = 0.0f) noexcept
    {
        if (shouldResetPitchState)
            hasValidPitchState = false;

        const uint8_t activeMode = resolveActiveMode(tuneScale, tuneMidi, tuneChord, hasMidiNote);

        if (!voiced || f0Hz <= 0.0f)
        {
            // Hold last pitch values across brief unvoiced gaps
            lastResult.tuneMode = activeMode;
            return lastResult;
        }

        // M2: mIn / mTarget are pure functions of the inputs below, and f0Hz
        // only changes per hop (2 ms). Cache them; the vibrato IIR below
        // still runs per sample on the cached values.
        float mIn = 0.0f;
        float mTarget = 0.0f;
        if (!targetCacheValid
            || f0Hz != cachedF0Hz
            || calibHz != cachedCalibHz
            || activeMode != cachedActiveMode
            || scaleMask != cachedScaleMask
            || midiChordMask != cachedMidiChordMask
            || hasMidiNote != cachedHasMidiNote
            || latestMidiNote != cachedLatestMidiNote
            || midiPitchBendSt != cachedMidiPitchBendSt)
        {
            mIn = hzToMidi(f0Hz, calibHz);

            mTarget = mIn;
            switch (activeMode)
            {
                case 2: // To MIDI (Monophonic last-note absolute pitch + pitch bend)
                    mTarget = static_cast<float>(latestMidiNote) + midiPitchBendSt;
                    break;
                case 3: // To MIDI + MIDI Chord (Pitch-class snap + pitch bend)
                    mTarget = snapToPitchClassMask(mIn, midiChordMask) + midiPitchBendSt;
                    break;
                case 1: // To Scale
                    mTarget = snapToPitchClassMask(mIn, scaleMask);
                    break;
                default: // Thru
                    mTarget = mIn;
                    break;
            }

            cachedF0Hz = f0Hz;
            cachedCalibHz = calibHz;
            cachedActiveMode = activeMode;
            cachedScaleMask = scaleMask;
            cachedMidiChordMask = midiChordMask;
            cachedHasMidiNote = hasMidiNote;
            cachedLatestMidiNote = latestMidiNote;
            cachedMidiPitchBendSt = midiPitchBendSt;
            cachedMIn = mIn;
            cachedMTarget = mTarget;
            targetCacheValid = true;
        }
        else
        {
            mIn = cachedMIn;
            mTarget = cachedMTarget;
        }

        if (!hasValidPitchState)
        {
            mCorePrev  = static_cast<double>(mIn);
            mCorePrev2 = static_cast<double>(mIn);
            mTrackPrev = static_cast<double>(mTarget);
            hasValidPitchState = true;
            // Fresh pitch state: the Note Transition glide restarts at
            // the new target and the Humanize hold timer restarts.
            mGlidePrev = static_cast<double>(mTarget);
            samplesSinceTargetChange = 0;
            pendingHoldResetSamples = 0;
            vibGateEnv = 1.0;
            humanizeExpState = 1.0;
            prevMTargetForHold = mTarget;
        }
        else if (activeMode != 0 && std::abs(mTarget - prevMTargetForHold) >= 0.65f)
        {
            // Hysteresis + dwell guard so boundary wobble does not
            // continuously reset the Humanize hold timer. Large leaps
            // (>= 0.90 st) reset immediately.
            const float diff = std::abs(mTarget - prevMTargetForHold);
            if (diff >= 0.90f || ++pendingHoldResetSamples >= holdResetDwellSamples)
            {
                samplesSinceTargetChange = 0;
                pendingHoldResetSamples = 0;
                vibGateEnv = 0.0; // fade deltaVib back in after the note leap
                humanizeExpState = 1.0;
                prevMTargetForHold = mTarget;
            }
            else if (samplesSinceTargetChange < holdCapSamples)
            {
                ++samplesSinceTargetChange;
            }
        }
        else
        {
            pendingHoldResetSamples = 0;
            // Saturating increment: the hold timer only feeds the
            // Humanize relaxation, which has converged by 10 s
            // (exp(-20) ~= 2e-9). Without the cap the signed int
            // overflows after ~3.1 h at 192 kHz (~12.4 h at 48 kHz).
            if (samplesSinceTargetChange < holdCapSamples)
                ++samplesSinceTargetChange;
        }

        // 1. 3.5 Hz 2-stage cascaded LPF skeleton trajectory &
        // vibrato separation (fix 2026-12-30, 1-3). Both stages share
        // vibAlpha (one 3.5 Hz 1st-order section each); deltaVib is
        // taken from the second stage's output.
        const double mCore1 = vibAlpha * mCorePrev + (1.0 - vibAlpha) * static_cast<double>(mIn);
        mCorePrev = mCore1;
        const double mCore2 = vibAlpha * mCorePrev2 + (1.0 - vibAlpha) * mCore1;
        mCorePrev2 = mCore2;
        const double rawDeltaVib = static_cast<double>(mIn) - mCore2;
        // Soft-clamp vibrato residual to avoid large step-response overshoot (+/-0.65 st max).
        constexpr double kMaxVibSt = 0.65;
        const double clampedVib = kMaxVibSt * std::tanh(rawDeltaVib / kMaxVibSt);

        // 1b. Note Transition glide (P2): the TuneSpeed tracker below
        // follows mGlide instead of mTarget. At 0% the glide is a
        // pass-through, so mGlide == mTarget exactly.
        const double noteTransRatio = std::clamp(static_cast<double>(noteTransPct) * 0.01, 0.0, 1.0);
        double mGlide = static_cast<double>(mTarget);
        if (noteTransRatio > 0.0)
        {
            // Glide coefficient cache, same 1.0e-7 tolerance as the
            // TuneSpeed cache below: the coefficient is a pure function
            // of noteTransRatio and sampleRate (the latter only changes
            // in prepare(), which invalidates the cache).
            if (std::abs(noteTransRatio - lastCachedNoteTrans) > 1.0e-7)
            {
                const double tauMs = 200.0 * noteTransRatio;
                cachedGlideAlpha = std::exp(-1.0 / (tauMs * 0.001 * sampleRate));
                lastCachedNoteTrans = noteTransRatio;
            }
            mGlide = cachedGlideAlpha * mGlidePrev + (1.0 - cachedGlideAlpha) * static_cast<double>(mTarget);
        }
        mGlidePrev = mGlide;

        // 2. TuneSpeed target tracking IIR
        const double s = std::clamp(static_cast<double>(tuneSpeedPct) * 0.01, 0.0, 1.0);
        double mTrack = mGlide;
        if (s < 0.999)
        {
            if (std::abs(s - lastCachedSpeed) > 1.0e-7)
            {
                const double tauMs = 150.0 * std::pow(1.0 - s, 2.2);
                cachedTuneAlpha = std::exp(-1.0 / (tauMs * 0.001 * sampleRate));
                lastCachedSpeed = s;
            }
            mTrack = cachedTuneAlpha * mTrackPrev + (1.0 - cachedTuneAlpha) * mGlide;
        }
        mTrackPrev = mTrack;

        // 3. Nuance vibrato re-injection & Amount blend, with Humanize
        // relaxation (P2): on a sustained target note the correction
        // eases back toward the raw input pitch with a 0.5 s time
        // constant. At 0% relax == 0 and the formula is unchanged.
        const double nuanceRatio = std::clamp(static_cast<double>(nuancePct) * 0.01, 0.0, 1.0);
        const double amountRatio = std::clamp(static_cast<double>(amountPct) * 0.01, 0.0, 1.0);
        const double humanizeRatio = std::clamp(static_cast<double>(humanizePct) * 0.01, 0.0, 1.0);
        double relax = 0.0;
        if (humanizeRatio > 0.0)
            relax = humanizeRatio * (1.0 - humanizeExpState);
        // Advance the recurrence every voiced sample, whether or not
        // Humanize is currently on: humanizeExpState tracks
        // exp(-holdSec / 0.5), so gating the advance on the ratio would
        // leave a stale 1.0 behind and the relaxation would ramp from 0
        // over ~0.5 s when Humanize is turned on mid-note instead of
        // applying the already-converged value at once. The advance
        // stops at the hold cap, where the value has converged.
        if (samplesSinceTargetChange < holdCapSamples)
            humanizeExpState *= humanizeExpStep;
        // Advance post-leap vibrato fade-in envelope (~25 ms).
        if (vibGateEnv < 1.0)
            vibGateEnv = std::min(1.0, vibGateEnv + vibFadeStep);
        // Attenuate deltaVib while far from the tracked target (leaps / portamento).
        const double trackDist = std::abs(static_cast<double>(mIn) - mTrack);
        const double distGate = (trackDist <= 0.75) ? 1.0
                              : (trackDist >= 1.50) ? 0.0
                              : (1.50 - trackDist) / 0.75;
        const double deltaVib    = clampedVib * vibGateEnv * distGate;
        const double mSmoothed   = mTrack + (1.0 - nuanceRatio) * deltaVib;
        const double mCorrected  = static_cast<double>(mIn) + amountRatio * (1.0 - relax) * (mSmoothed - static_cast<double>(mIn));

        lastResult.mIn        = mIn;
        lastResult.mTarget    = mTarget;
        lastResult.mCorrected = static_cast<float>(mCorrected);
        lastResult.tuneMode   = activeMode;
        return lastResult;
    }

    bool getHasValidPitchState() const noexcept { return hasValidPitchState; }
    // Test hook for the saturating hold timer (P1-4 (c)).
    int getSamplesSinceTargetChangeForTest() const noexcept { return samplesSinceTargetChange; }

private:
    double sampleRate      = 48000.0;
    double vibAlpha        = 0.9995; // exp(-2*pi*3.5/48000) = 0.999542; prepare() recomputes it
    double lastCachedSpeed = -1.0;
    double cachedTuneAlpha = 0.0;
    // Note Transition glide-coefficient cache (same 1.0e-7 tolerance as
    // the TuneSpeed cache). Invalidated by prepare()/reset().
    double lastCachedNoteTrans = -1.0;
    double cachedGlideAlpha = 0.0;
    // Humanize recurrence: humanizeExpState tracks exp(-holdSec / 0.5)
    // and advances by humanizeExpStep per voiced sample. The step is a
    // pure function of the sample rate, set once by prepare().
    double humanizeExpState = 1.0;
    double humanizeExpStep = 1.0;
    // Hold-timer cap (10 s of samples, set by prepare()). The
    // Humanize relaxation has converged by then, so stopping the
    // counter (and the recurrence advance) changes nothing audible.
    int holdCapSamples = 480000;

    bool   hasValidPitchState = false;
    double mCorePrev          = 69.0;
    double mCorePrev2         = 69.0; // 2nd cascade stage (fix 2026-12-30, 1-3)
    double mTrackPrev         = 69.0;

    // P2 (audit fix 2026-12-22): Note Transition glide state and
    // Humanize hold timer (see processSample steps 1b and 3).
    double mGlidePrev = 69.0;
    float  prevMTargetForHold = 69.0f;
    int    samplesSinceTargetChange = 0;
    int    pendingHoldResetSamples = 0;
    int    holdResetDwellSamples = 960;
    double vibGateEnv = 1.0;
    double vibFadeStep = 1.0 / 1200.0;

    // M2: cached mIn / mTarget (pure functions of the inputs below).
    bool   targetCacheValid = false;
    float  cachedF0Hz = 0.0f;
    float  cachedCalibHz = 0.0f;
    uint8_t cachedActiveMode = 0;
    std::array<bool, 12> cachedScaleMask {};
    std::array<bool, 12> cachedMidiChordMask {};
    bool   cachedHasMidiNote = false;
    int    cachedLatestMidiNote = 0;
    float  cachedMidiPitchBendSt = 0.0f;
    float  cachedMIn = 69.0f;
    float  cachedMTarget = 69.0f;

    TargetResolveResult lastResult {};
};

} // namespace sdtune
