#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
#include "PitchDetector.h"

namespace sdtune
{

/**
 * Native-rate EPOCH pitch-mark tracker on the BPF signal.
 *
 * Extracted from PsolaVoice so that two voices receiving identical
 * (nRef, nWrite, bpfRing, T0, voiced, shouldResetEpoch) inputs can share
 * one tracker and run the peak search once per sample instead of twice.
 * The per-sample update/reset entry points are idempotent for a given
 * nWrite: the first caller performs the work, later callers for the same
 * nWrite observe the result. Sharing therefore requires that all voices
 * using one tracker are called with the same nWrite sequence and the
 * same inputs per sample (true for tone1Voice / tone2Voice in
 * PluginProcessor). A voice that does not call setSharedEpochTracker()
 * uses its own internal tracker, which keeps standalone use unchanged.
 *
 * Epoch rules (unchanged from the per-voice implementation):
 * - Initial EPOCH established in [n_ref - 1.20*T0, n_ref - 0.80*T0],
 *   tracked forward in [p_{k-1} + 0.80*T0, p_{k-1} + 1.20*T0]
 * - History holds the most recent kEpochHistoryLen marks, oldest to newest
 */
class EpochTracker
{
public:
    static constexpr int kEpochHistoryLen = 512;

    void reset() noexcept
    {
        validEpoch      = false;
        epochWriteIdx   = 0;
        epochCount      = 0;
        cachedStepT0    = -1.0;
        lastResetStamp  = kNoStamp;
        lastUpdateStamp = kNoStamp;
    }

    // Idempotent per nWrite: only the first caller for a sample resets.
    void resetForSample(int64_t nWrite) noexcept
    {
        if (lastResetStamp == nWrite)
            return;
        lastResetStamp = nWrite;
        validEpoch = false;
        epochWriteIdx = 0;
        epochCount    = 0;
        // Keep lastUpdateStamp: a reset followed by an update in the same
        // sample must still run the update, and lastUpdateStamp cannot
        // equal nWrite yet at the first call for this sample.
    }

    // Idempotent per nWrite: only the first caller for a sample updates.
    void updateForSample(int64_t nRef, int64_t nWrite, const std::vector<float>& bpfRing, double T0) noexcept
    {
        if (lastUpdateStamp == nWrite)
            return;
        lastUpdateStamp = nWrite;
        updateEpochs(nRef, nWrite, bpfRing, T0);
    }

    bool updatedForSample(int64_t nWrite) const noexcept { return lastUpdateStamp == nWrite; }
    bool hasValidEpoch() const noexcept { return validEpoch; }

    // Test hook: iterations of the catch-up loop in the last
    // updateEpochs() call (one peak search per iteration; the seed
    // search is not counted). Used by the stale-chain regression test.
    int getLastCatchUpIterationsForTest() const noexcept { return lastCatchUpIterations; }

    // Closest epoch to targetTime within [minSafeEpoch, maxSafeEpoch],
    // with the newer epoch winning a tie. Binary search over the
    // monotonically increasing epochs (logical order oldest -> newest);
    // returns exactly what a newest-first linear scan would return.
    int64_t findClosestEpoch(double targetTime, int64_t minSafeEpoch, int64_t maxSafeEpoch) const noexcept
    {
        if (epochCount <= 0)
            return std::clamp(static_cast<int64_t>(std::llround(targetTime)), minSafeEpoch, maxSafeEpoch);

        // Physical slot for logical index i (0 = oldest, epochCount-1 = newest).
        auto epochAt = [this](int i) noexcept -> int64_t
        {
            int p = epochWriteIdx - epochCount + i;
            if (p < 0)
                p += kEpochHistoryLen;
            return epochs[static_cast<size_t>(p)];
        };

        // First logical index with epoch >= minSafeEpoch.
        int lo = 0, hi = epochCount;
        while (lo < hi)
        {
            const int mid = lo + (hi - lo) / 2;
            if (epochAt(mid) < minSafeEpoch)
                lo = mid + 1;
            else
                hi = mid;
        }
        const int firstInRange = lo;

        // Last logical index with epoch <= maxSafeEpoch.
        lo = 0; hi = epochCount;
        while (lo < hi)
        {
            const int mid = lo + (hi - lo) / 2;
            if (epochAt(mid) <= maxSafeEpoch)
                lo = mid + 1;
            else
                hi = mid;
        }
        const int lastInRange = lo - 1;

        if (firstInRange > lastInRange)
            return std::clamp(getLatestEpoch(), minSafeEpoch, maxSafeEpoch);

        // First logical index in range with epoch >= targetTime.
        lo = firstInRange; hi = lastInRange + 1;
        while (lo < hi)
        {
            const int mid = lo + (hi - lo) / 2;
            if (static_cast<double>(epochAt(mid)) < targetTime)
                lo = mid + 1;
            else
                hi = mid;
        }

        // Candidates are lo (if in range) and lo-1 (if in range). The newer
        // epoch wins a tie, so lo is taken first and only a strictly smaller
        // distance replaces it.
        int64_t bestEpoch = -1;
        double bestDist = 1.0e18;
        if (lo <= lastInRange)
        {
            bestEpoch = epochAt(lo);
            bestDist = std::abs(static_cast<double>(bestEpoch) - targetTime);
        }
        if (lo - 1 >= firstInRange)
        {
            const int64_t ep = epochAt(lo - 1);
            const double dist = std::abs(static_cast<double>(ep) - targetTime);
            if (dist < bestDist)
            {
                bestDist = dist;
                bestEpoch = ep;
            }
        }
        return bestEpoch;
    }

    // Closest epoch to targetTime over the whole history. Used when a
    // voice (re)joins the chain: on a freshly seeded chain the closest
    // epoch to nRef - T0 is exactly the seed epoch, so a voice that was
    // active at seed time starts its synthesis cursor at the same place
    // as the former per-voice implementation.
    int64_t findClosestEpochTo(double targetTime) const noexcept
    {
        if (epochCount <= 0)
            return static_cast<int64_t>(std::llround(targetTime));

        int pOldest = epochWriteIdx - epochCount;
        if (pOldest < 0)
            pOldest += kEpochHistoryLen;
        const int64_t oldest = epochs[static_cast<size_t>(pOldest)];
        return findClosestEpoch(targetTime, oldest, getLatestEpoch());
    }

private:
    static constexpr int64_t kNoStamp = INT64_MIN;

    static int64_t findPeakInWindow(const std::vector<float>& bpfRing, int64_t startPos, int64_t endPos,
                                    double preferredPos = -1.0) noexcept
    {
        int64_t bestPos = startPos;
        const double halfSpan = std::max(1.0, static_cast<double>(endPos - startPos) * 0.5);
        auto scoreAt = [&](int64_t idx) noexcept -> float
        {
            const float v = bpfRing[static_cast<size_t>(idx & PitchDetector::kInputRingMask)];
            if (preferredPos < 0.0)
                return v;
            const double normDist = std::min(1.0, std::abs(static_cast<double>(idx) - preferredPos) / halfSpan);
            return v * static_cast<float>(1.0 - 0.25 * normDist);
        };
        float bestScore = scoreAt(startPos);

        for (int64_t idx = startPos + 1; idx <= endPos; ++idx)
        {
            const float s = scoreAt(idx);
            if (s > bestScore)
            {
                bestScore = s;
                bestPos = idx;
            }
        }
        return bestPos;
    }

    void pushEpoch(int64_t pos) noexcept
    {
        epochs[static_cast<size_t>(epochWriteIdx)] = pos;
        epochWriteIdx = (epochWriteIdx + 1) % kEpochHistoryLen;
        if (epochCount < kEpochHistoryLen)
            ++epochCount;
    }

    int64_t getLatestEpoch() const noexcept
    {
        const int idx = (epochWriteIdx + kEpochHistoryLen - 1) % kEpochHistoryLen;
        return epochs[static_cast<size_t>(idx)];
    }

    void updateEpochs(int64_t nRef, int64_t nWrite, const std::vector<float>& bpfRing, double T0) noexcept
    {
        const int64_t minRingValid = nWrite - static_cast<int64_t>(PitchDetector::kInputRingSize) + 8;
        const int64_t maxSearchPos = nWrite - 4;

        // L3: the step bounds are pure functions of T0; recompute only when
        // T0 changes (f0Hz updates at most once per hop).
        if (T0 != cachedStepT0)
        {
            cachedStepLo = static_cast<int64_t>(std::llround(0.80 * T0));
            cachedStepHi = static_cast<int64_t>(std::llround(1.20 * T0));
            cachedStepT0 = T0;
        }

        // Stale chain guard: if the newest epoch is more than
        // 2 * cachedStepHi (~2.4 * T0) behind nRef, the chain predates
        // a mute (or another gap) and catching up sample by sample
        // would cost up to 256 peak searches in one call. Drop the
        // chain so the seed branch below re-establishes a fresh epoch
        // in [nRef - 1.20*T0, nRef - 0.80*T0] from the rings, which
        // stayed warm during the mute. Short gaps below the threshold
        // still use the catch-up loop below as a backstop.
        if (validEpoch && getLatestEpoch() < nRef - 2 * cachedStepHi)
        {
            validEpoch    = false;
            epochWriteIdx = 0;
            epochCount    = 0;
        }

        if (!validEpoch)
        {
            int64_t sLo = nRef - cachedStepHi;
            int64_t sHi = nRef - cachedStepLo;
            sLo = std::clamp(sLo, minRingValid, maxSearchPos);
            sHi = std::clamp(sHi, sLo, maxSearchPos);

            const int64_t p0 = findPeakInWindow(bpfRing, sLo, sHi);
            pushEpoch(p0);
            validEpoch = true;
        }

        const int64_t minStep = std::max<int64_t>(4, cachedStepLo);
        const int64_t maxStep = std::max<int64_t>(minStep + 2, cachedStepHi);

        int safety = 0;
        lastCatchUpIterations = 0;
        while (safety < 256)
        {
            const int64_t prev = getLatestEpoch();
            const int64_t nextLo = prev + minStep;
            const int64_t nextHi = prev + maxStep;
            if (nextHi > maxSearchPos)
                break;

            const int64_t clampedLo = std::max(nextLo, minRingValid);
            const int64_t pk = findPeakInWindow(bpfRing, clampedLo, nextHi);
            pushEpoch(pk);
            ++safety;
            ++lastCatchUpIterations;
        }
    }

    std::array<int64_t, kEpochHistoryLen> epochs {};
    int  epochWriteIdx = 0;
    int  epochCount    = 0;
    bool validEpoch = false;

    int64_t lastResetStamp  = kNoStamp;
    int64_t lastUpdateStamp = kNoStamp;

    // L3: cached epoch step bounds (pure functions of T0).
    double  cachedStepT0 = -1.0;
    int64_t cachedStepLo = 0;
    int64_t cachedStepHi = 0;

    // Test hook (see getLastCatchUpIterationsForTest).
    int lastCatchUpIterations = 0;
};

/**
 * Module 4: Peak-Sync TD-PSOLA Engine with Normalized OLA & 4-pt Catmull-Rom Formant Resampling
 *
 * - Native-rate EPOCH pitch-mark tracking on BPF signal (no decimation jitter),
 *   via EpochTracker (shareable between voices; see EpochTracker above)
 * - Shared m_corrected base + voice-specific Trans (immediate) / Fine / Shift / Presv
 * - Centralized reset via shouldResetEpoch (sync'd with TargetResolver 50 ms threshold)
 * - Catmull-Rom 4-point Hermite interpolation clamped safely within [n_ref - latency + 4, n_ref + latency - 4]
 * - Stereo phase-locked synthesis + Normalized OLA (safe 1e-3 weight floor)
 *
 * Epoch chain joining: a voice holds a per-voice synthesis cursor
 * (nextSynthTime) and a joined flag. When the tracker holds a valid,
 * current chain and the voice is not joined (fresh seed, centralized
 * reset, or unmute), the voice joins at the epoch closest to nRef - T0.
 * On a fresh seed that is exactly the seed epoch, so a continuously
 * active voice behaves bit-identically to the former per-voice tracker.
 * A muted voice detaches without resetting the shared chain; on unmute
 * it joins the ongoing chain instead of re-seeding, which can shift
 * grain placement by less than one period right after unmute.
 */
class PsolaVoice
{
public:
    static constexpr int kOutputRingSize  = 32768; // 2^15
    static constexpr int kOutputRingMask  = kOutputRingSize - 1;
    static constexpr int kEpochHistoryLen = EpochTracker::kEpochHistoryLen;

    PsolaVoice()
    {
        outRingL.assign(kOutputRingSize, 0.0f);
        outRingR.assign(kOutputRingSize, 0.0f);
        normWeightRing.assign(kOutputRingSize, 0.0f);
        prepare(48000.0, 768);
    }

    // Share one EpochTracker between voices. Pass nullptr to return to
    // the internal tracker. Call before prepare().
    void setSharedEpochTracker(EpochTracker* shared) noexcept
    {
        tracker = (shared != nullptr) ? shared : &internalTracker;
        epochJoined = false;
    }

    void prepare(double sr, int latencySamplesIn) noexcept
    {
        sampleRate     = (sr > 0.0) ? sr : 44100.0;
        latencySamples = std::max(64, latencySamplesIn);

        // Build the Hann table now (message thread) so its function-
        // local static initialization (guard + 4097 cos calls) never
        // runs on the audio thread at the first grain.
        (void)hannWindow(0.0f);

        hMin = std::max(32, static_cast<int>(std::round(sampleRate * 0.0015)));
        hMax = std::max(hMin + 1, static_cast<int>(std::round(sampleRate / 60.0)));

        reset();
    }

    void reset() noexcept
    {
        std::fill(outRingL.begin(),   outRingL.end(),   0.0f);
        std::fill(outRingR.begin(),   outRingR.end(),   0.0f);
        std::fill(normWeightRing.begin(), normWeightRing.end(), 0.0f);

        resetEpochState();
        nextSynthTime = 0.0;
        lastValidT0   = sampleRate / 220.0;
        toutCacheValid = false;
        wasSkipping = false;
    }

    // Full epoch reset: clears the (possibly shared) tracker chain and
    // detaches this voice. Used by prepare/reset and while host-bypassed,
    // where the chain must start clean on unbypass.
    void resetEpochState() noexcept
    {
        tracker->reset();
        epochJoined = false;
    }

    void processSample(int64_t nRef,
                       int64_t nWrite,
                       const std::vector<float>& bpfRing,
                       const std::vector<float>& inRingL,
                       const std::vector<float>& inRingR,
                       float f0Hz,
                       bool voiced,
                       bool shouldResetEpoch,
                       float targetVoiceMidi,
                       float calibHz,
                       float formantShiftSt,
                       bool presvOn,
                       bool skipSynthesisLoop,
                       bool allowNewGrains,
                       float& outL,
                       float& outR) noexcept
    {
        // Centralized reset clears the shared chain even if this voice is
        // muted; resetForSample makes the second voice's call a no-op.
        if (shouldResetEpoch)
        {
            tracker->resetForSample(nWrite);
            epochJoined = false;
        }

        const size_t outSlot = static_cast<size_t>(nRef & kOutputRingMask);

        if (skipSynthesisLoop)
        {
            // Voice is fully muted & smoothed; clear output slot and detach
            // from the epoch chain (the shared chain keeps running for the
            // other voice; this voice joins it again on unmute).
            epochJoined = false;
            if (!wasSkipping)
            {
                // First muted sample: clear the tail of grains written
                // before the mute. A grain placed at synthCenter < nRef + H
                // writes up to synthCenter + H, i.e. up to about nRef + 2H
                // (H <= hMax), so the range is [nRef, nRef + 2 * hMax].
                // normWeightRing is cleared too: a surviving weight would be
                // reused by the normalized-OLA readout on unmute.
                const int64_t clearEnd = nRef + 2LL * static_cast<int64_t>(hMax);
                for (int64_t idx = nRef; idx <= clearEnd; ++idx)
                {
                    const size_t slot = static_cast<size_t>(idx & kOutputRingMask);
                    outRingL[slot]   = 0.0f;
                    outRingR[slot]   = 0.0f;
                    normWeightRing[slot] = 0.0f;
                }
            }
            wasSkipping = true;
            outRingL[outSlot]   = 0.0f;
            outRingR[outSlot]   = 0.0f;
            normWeightRing[outSlot] = 0.0f;
            outL = 0.0f;
            outR = 0.0f;
            return;
        }
        wasSkipping = false;

        if (voiced && f0Hz > 0.0f)
        {
            const double clampedF0 = std::clamp(static_cast<double>(f0Hz),
                                                PitchDetector::kMinFreqHz,
                                                PitchDetector::kMaxFreqHz);
            lastValidT0 = sampleRate / clampedF0;
        }

        const double T0 = lastValidT0;

        // Target period T_out from m_voice & immediate Calib.
        // M1: Tout / alphaFmt are pure functions of the inputs below, so they
        // are cached and recomputed only when an input changes. In steady
        // state (f0Hz changes only per hop, parameters settled) this removes
        // the per-sample pow calls entirely.
        double Tout = 0.0;
        double alphaFmt = 0.0;
        if (!toutCacheValid
            || targetVoiceMidi != cachedTargetVoiceMidi
            || calibHz != cachedCalibHz
            || formantShiftSt != cachedFormantShiftSt
            || presvOn != cachedPresvOn
            || T0 != cachedT0)
        {
            const double safeCalib = std::clamp(static_cast<double>(calibHz), 430.0, 450.0);
            const double fVoice = std::clamp(
                safeCalib * std::pow(2.0, (static_cast<double>(targetVoiceMidi) - 69.0) / 12.0),
                16.0, 6000.0);
            Tout = sampleRate / fVoice;

            const double shiftRatio = std::pow(2.0, static_cast<double>(formantShiftSt) / 12.0);
            alphaFmt = presvOn ? shiftRatio : ((T0 / Tout) * shiftRatio);

            cachedTout = Tout;
            cachedAlphaFmt = alphaFmt;
            cachedTargetVoiceMidi = targetVoiceMidi;
            cachedCalibHz = calibHz;
            cachedFormantShiftSt = formantShiftSt;
            cachedPresvOn = presvOn;
            cachedT0 = T0;
            toutCacheValid = true;
        }
        else
        {
            Tout = cachedTout;
            alphaFmt = cachedAlphaFmt;
        }

        // Grain half-length H:
        //  - Standard case: clamp(round(min(T0, Tout)), H_min, H_max)
        //  - Downward shift with formant preserve OFF (alphaFmt < 1): expand H
        //    up to min(Tout, T0 / alphaFmt) so the read span stays within one
        //    input period while achieving full OLA overlap (zero valley dropout).
        const double desiredH = (alphaFmt < 1.0 && Tout > T0)
            ? std::min(Tout, T0 / std::max(alphaFmt, 1.0e-4))
            : std::min(T0, Tout);
        const int H = std::clamp(static_cast<int>(std::round(desiredH)), hMin, hMax);

        // 1. Maintain native-rate EPOCH marks up to nWrite - 4 (shared:
        // only the first voice called for this nWrite runs the search)
        if (voiced)
            tracker->updateForSample(nRef, nWrite, bpfRing, T0);

        // Join the chain once it is valid and current for this sample.
        // Joining only on a current chain keeps a stale chain (both voices
        // muted for a while) from placing the cursor far in the past; the
        // update above first catches the chain up to nWrite - 4.
        if (!epochJoined && tracker->hasValidEpoch() && tracker->updatedForSample(nWrite))
        {
            nextSynthTime = static_cast<double>(tracker->findClosestEpochTo(static_cast<double>(nRef) - T0));
            epochJoined = true;
        }

        if (epochJoined && tracker->hasValidEpoch() && allowNewGrains)
        {
            // Advance synthesis cursor cleanly up to current window. The
            // jump branch is reachable only when the cursor is far behind
            // (joining after both voices were muted for a long time while
            // the tracker catches up); in continuous operation the loop
            // runs at most a couple of iterations, so the jump never
            // changes the continuously-active output.
            const double gap = static_cast<double>(nRef) - static_cast<double>(H) - nextSynthTime;
            if (gap > 64.0 * Tout)
                nextSynthTime += std::ceil(gap / Tout) * Tout;
            while (nextSynthTime + static_cast<double>(H) < static_cast<double>(nRef))
                nextSynthTime += Tout;

            const double horizon = static_cast<double>(nRef) + static_cast<double>(H);
            int safetyGrains = 0;

            const double minSafePos = static_cast<double>(nRef - static_cast<int64_t>(latencySamples) + 4);
            const double maxSafePos = static_cast<double>(nRef + static_cast<int64_t>(latencySamples) - 4);
            const double grainSpan = std::ceil(static_cast<double>(H) * alphaFmt);

            // Cap the span used for the epoch search window so the
            // window always stays at least one full period wide on each
            // side of nRef. At low f0 with a large formant shift the raw
            // span exceeds the safe half-width (e.g. 48 kHz, 65 Hz,
            // alphaFmt 2.0: span 1476 > 764), which inverted the window
            // and collapsed the search to nRef alone -- generally not an
            // epoch mark -- so grains lost epoch alignment. Epoch marks
            // are spaced 0.8-1.2 * T0 apart, so a +-T0 window always
            // contains at least one. Grain reads that would leave the
            // safe range are still clamped per sample in
            // synthesizeGrain().
            const double maxWindowSpan = std::max(0.0, static_cast<double>(latencySamples - 4) - T0);
            const double effectiveGrainSpan = std::min(grainSpan, maxWindowSpan);

            int64_t minSafeEpoch = static_cast<int64_t>(std::ceil(minSafePos + effectiveGrainSpan));
            int64_t maxSafeEpoch = static_cast<int64_t>(std::floor(maxSafePos - effectiveGrainSpan));
            if (minSafeEpoch > maxSafeEpoch)
            {
                minSafeEpoch = static_cast<int64_t>(std::round((minSafePos + maxSafePos) * 0.5));
                maxSafeEpoch = minSafeEpoch;
            }

            while (nextSynthTime < horizon && safetyGrains < 16)
            {
                const int64_t epochPk = tracker->findClosestEpoch(nextSynthTime, minSafeEpoch, maxSafeEpoch);
                synthesizeGrain(nRef, epochPk, nextSynthTime, H, alphaFmt, inRingL, inRingR);
                nextSynthTime += Tout;
                ++safetyGrains;
            }
        }

        // 2. Normalized OLA readout & ring slot consume-clear
        // Normalize overlaps where weightSum > 1.0, preserve natural Hann taper on downward shifts (weightSum < 1.0)
        // Fix 2026-12-30 (M-2): normalize by the untapered Hann sum
        // (normWeightRing), not by the tapered weight sum. The 1-1
        // taper deliberately shrinks w near grain edges; dividing the
        // tapered output by the tapered sum boosts exactly those edge
        // slots (up to 1/floor) and amplifies the grain-join kink
        // (measured: taper+floor 0.45f gave maxSecondDiff 0.0949 vs
        // 0.0063 for the old hard-clamp code). Dividing by the
        // untapered sum leaves the taper dip un-boosted (a smooth dip
        // instead of a boosted jump). Away from grain edges
        // edgeFade == 1, so the two sums agree and nothing changes.
        const float wSum = normWeightRing[outSlot];
        if (wSum > 1.0e-3f)
        {
            // Fix 2026-12-30 (1-2): the former floor of 1.0f left the
            // valleys between grains un-lifted on downward shifts
            // (Tout > T0, H ~= T0 < Tout, so the window is short
            // against the grain spacing and wSum < 1.0 in the valleys),
            // a periodic dip / slight tremolo and thinning. A soft
            // floor of 0.45f (midpoint of the 0.35f-0.5f range in the
            // instruction) lifts the valleys while still bounding the
            // gain at fade-in/out edges and just after unvoiced
            // segments, where wSum is near zero.
            const float invW = 1.0f / std::max(wSum, 0.45f);
            outL = outRingL[outSlot] * invW;
            outR = outRingR[outSlot] * invW;
        }
        else
        {
            outL = 0.0f;
            outR = 0.0f;
        }

        outRingL[outSlot]   = 0.0f;
        outRingR[outSlot]   = 0.0f;
        normWeightRing[outSlot] = 0.0f;
    }

    bool getHasValidEpoch() const noexcept { return epochJoined && tracker->hasValidEpoch(); }
    int getLatestHForTest(double f0Hz, double outHz) const noexcept
    {
        const double T0 = sampleRate / std::clamp(f0Hz, 65.0, 1400.0);
        const double Tout = sampleRate / std::clamp(outHz, 16.0, 6000.0);
        return std::clamp(static_cast<int>(std::round(std::min(T0, Tout))), hMin, hMax);
    }

    // Test access to the interpolation paths (bit-identity checks).
    static float readCatmullRomForTest(const std::vector<float>& ring, double pos) noexcept
    {
        return readCatmullRom(ring, pos);
    }
    static void readCatmullRomStereoForTest(const std::vector<float>& ringL,
                                            const std::vector<float>& ringR,
                                            double pos, float& outL, float& outR) noexcept
    {
        readCatmullRomStereo(ringL, ringR, pos, outL, outR);
    }

private:
    // Catmull-Rom polynomial evaluation for one channel. The coefficients
    // depend on the channel's samples, so they cannot be shared between
    // channels; the arithmetic (including evaluation order) is kept
    // identical to the former per-channel readCatmullRom so the stereo
    // path is bit-identical to two mono reads.
    static float evalCatmullRom(float ym1, float y0, float y1, float y2, float t) noexcept
    {
        const float c0 = -0.5f * ym1 + 1.5f * y0 - 1.5f * y1 + 0.5f * y2;
        const float c1 =         ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
        const float c2 = -0.5f * ym1             + 0.5f * y1;
        const float c3 =                      y0;

        return ((c0 * t + c1) * t + c2) * t + c3;
    }

    static float readCatmullRom(const std::vector<float>& ring, double pos) noexcept
    {
        const double fl = std::floor(pos);
        const int64_t idx0 = static_cast<int64_t>(fl);
        const float t = static_cast<float>(pos - fl);

        const float ym1 = ring[static_cast<size_t>((idx0 - 1) & PitchDetector::kInputRingMask)];
        const float y0  = ring[static_cast<size_t>((idx0)     & PitchDetector::kInputRingMask)];
        const float y1  = ring[static_cast<size_t>((idx0 + 1) & PitchDetector::kInputRingMask)];
        const float y2  = ring[static_cast<size_t>((idx0 + 2) & PitchDetector::kInputRingMask)];

        return evalCatmullRom(ym1, y0, y1, y2, t);
    }

    // Stereo read sharing floor / index / t / ring slots between channels
    // (the coefficient computation stays per channel). Bit-identical to
    // readCatmullRom(inRingL, pos) + readCatmullRom(inRingR, pos).
    static void readCatmullRomStereo(const std::vector<float>& ringL,
                                     const std::vector<float>& ringR,
                                     double pos, float& outL, float& outR) noexcept
    {
        const double fl = std::floor(pos);
        const int64_t idx0 = static_cast<int64_t>(fl);
        const float t = static_cast<float>(pos - fl);

        const size_t sM1 = static_cast<size_t>((idx0 - 1) & PitchDetector::kInputRingMask);
        const size_t s0  = static_cast<size_t>((idx0)     & PitchDetector::kInputRingMask);
        const size_t s1  = static_cast<size_t>((idx0 + 1) & PitchDetector::kInputRingMask);
        const size_t s2  = static_cast<size_t>((idx0 + 2) & PitchDetector::kInputRingMask);

        outL = evalCatmullRom(ringL[sM1], ringL[s0], ringL[s1], ringL[s2], t);
        outR = evalCatmullRom(ringR[sM1], ringR[s0], ringR[s1], ringR[s2], t);
    }

    // M5: Hann window table w(x) = 0.5 * (1 + cos(pi * x)), x in [-1, 1],
    // 4096 intervals with linear interpolation (max error ~1.5e-7).
    // Replaces a per-grain-sample cos call.
    static const std::array<float, 4097>& hannTable() noexcept
    {
        static const std::array<float, 4097> table = []
        {
            std::array<float, 4097> t {};
            constexpr float kPi = 3.14159265358979323846f;
            for (int i = 0; i <= 4096; ++i)
            {
                const float x = -1.0f + 2.0f * static_cast<float>(i) / 4096.0f;
                t[static_cast<size_t>(i)] = 0.5f * (1.0f + std::cos(kPi * x));
            }
            return t;
        }();
        return table;
    }

    static float hannWindow(float x) noexcept
    {
        const float f = (x + 1.0f) * 2048.0f;
        const int i = std::clamp(static_cast<int>(f), 0, 4095);
        const float frac = f - static_cast<float>(i);
        const auto& t = hannTable();
        return t[static_cast<size_t>(i)] * (1.0f - frac) + t[static_cast<size_t>(i + 1)] * frac;
    }

    void synthesizeGrain(int64_t nRef,
                         int64_t epochPk,
                         double synthCenter,
                         int H,
                         double alphaFmt,
                         const std::vector<float>& inRingL,
                         const std::vector<float>& inRingR) noexcept
    {
        const float invH = 1.0f / static_cast<float>(std::max(1, H));

        const double minSafePos = static_cast<double>(nRef - static_cast<int64_t>(latencySamples) + 4);
        const double maxSafePos = static_cast<double>(nRef + static_cast<int64_t>(latencySamples) - 4);

        const int64_t idxStart = std::max(nRef, static_cast<int64_t>(std::ceil(synthCenter - static_cast<double>(H))));
        const int64_t idxEnd   = std::min(nRef + static_cast<int64_t>(kOutputRingSize - 16),
                                          static_cast<int64_t>(std::floor(synthCenter + static_cast<double>(H))));

        for (int64_t idx = idxStart; idx <= idxEnd; ++idx)
        {
            const double d = static_cast<double>(idx) - synthCenter;

            // Fix 2026-12-30 (1-1, M-2): the former hard clamp of
            // srcPos to [minSafePos, maxSafePos] repeated one sample
            // value across the grain edge (a kink / buzz, worst at low
            // f0 with a large formant shift, e.g. 4 ms mode below
            // ~255 Hz). Use the raw position instead: samples outside
            // the safe range contribute nothing, and samples
            // approaching the edge fade smoothly to zero over a margin
            // before it, so no repeated edge sample remains. The margin
            // scales with H * alphaFmt (the grain's read span) and is
            // clamped to [4, 48] samples: the instruction's example
            // upper bound of 24 left a measurable kink (maxSecondDiff
            // 0.0127 with the untapered normalisation below), and 48
            // brings it to 0.0038, below the old code's 0.0063 (see
            // FIX-2026-12-30.md). The tapered w goes to the output
            // buffers only; the untapered Hann weight goes
            // to normWeightRing, which the readout below uses as the
            // OLA denominator (M-2). (The former tapered weightRing was
            // removed 2026-12-30 (S-2): after the M-2 denominator
            // separation it was written and cleared but never read.) The taper can change the output
            // whenever rawSrcPos reaches the edge, including 16 ms
            // mode at low f0 with a large formant shift (e.g. 65 Hz,
            // alphaFmt 2.0); it is only in the usual band that the
            // output is unchanged.
            const double rawSrcPos = static_cast<double>(epochPk) + d * alphaFmt;
            if (rawSrcPos <= minSafePos || rawSrcPos >= maxSafePos)
                continue;

            const double distToEdge = std::min(rawSrcPos - minSafePos, maxSafePos - rawSrcPos);
            const double margin = std::clamp(static_cast<double>(H) * alphaFmt * 0.15, 4.0, 48.0);
            float edgeFade = 1.0f;
            if (distToEdge < margin)
            {
                const float u = static_cast<float>(distToEdge / margin);
                edgeFade = 0.5f * (1.0f - std::cos(3.14159265f * u)); // 0 -> 1 smooth taper
            }
            const float hann = hannWindow(static_cast<float>(d) * invH);
            const float w = hann * edgeFade;
            if (w <= 0.0f)
                continue;

            float sL = 0.0f, sR = 0.0f;
            readCatmullRomStereo(inRingL, inRingR, rawSrcPos, sL, sR);

            const size_t slot = static_cast<size_t>(idx & kOutputRingMask);
            outRingL[slot]   += w * sL;
            outRingR[slot]   += w * sR;
            normWeightRing[slot] += hann;
        }
    }

    double sampleRate     = 48000.0;
    int    latencySamples = 768;
    int    hMin           = 72;
    int    hMax           = 800;

    std::vector<float> outRingL;
    std::vector<float> outRingR;
    // Untapered Hann weight sum per slot, used only as the OLA
    // normalization denominator (see the readout above).
    std::vector<float> normWeightRing;

    EpochTracker  internalTracker;
    EpochTracker* tracker = &internalTracker;
    bool          epochJoined = false;
    // True while consecutive processSample() calls take the muted
    // (skipSynthesisLoop) branch; the grain-tail clear above runs only
    // on the first muted sample. Reset by reset().
    bool          wasSkipping = false;

    double nextSynthTime = 0.0;
    double lastValidT0   = 218.1818;

    // M1: cached Tout / alphaFmt (pure functions of the inputs below).
    bool   toutCacheValid = false;
    double cachedTout = 0.0;
    double cachedAlphaFmt = 0.0;
    float  cachedTargetVoiceMidi = 0.0f;
    float  cachedCalibHz = 0.0f;
    float  cachedFormantShiftSt = 0.0f;
    bool   cachedPresvOn = false;
    double cachedT0 = 0.0;
};

} // namespace sdtune
