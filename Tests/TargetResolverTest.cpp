#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>

#include "dsp/FactoryPresets.h"
#include "dsp/ScalePresets.h"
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
void testScalePresetIntervals()
{
    // Audit fix 2026-12-22 (P1): 23 presets (7 new scales inserted
    // before the chords, so the chord indices shift from 9..15 to
    // 16..22).
    CHECK(sdtune::kNumScalePresets == 23);

    const auto chrom = sdtune::buildScaleMask(0, 5);
    for (bool b : chrom) CHECK(b);

    const auto clear = sdtune::buildScaleMask(1, 5);
    for (bool b : clear) CHECK(!b);

    const auto dMaj = sdtune::buildScaleMask(2, 2);
    const std::array<bool, 12> expDMaj = { false, true, true, false, true, false, true, true, false, true, false, true };
    CHECK(dMaj == expDMaj);

    const auto aMin = sdtune::buildScaleMask(3, 9);
    const std::array<bool, 12> expAMin = { true, false, true, false, true, true, false, true, false, true, false, true };
    CHECK(aMin == expAMin);

    const auto cHarm = sdtune::buildScaleMask(4, 0);
    const std::array<bool, 12> expCHarm = { true, false, true, true, false, true, false, true, true, false, false, true };
    CHECK(cHarm == expCHarm);

    const auto cMel = sdtune::buildScaleMask(5, 0);
    const std::array<bool, 12> expCMel = { true, false, true, true, false, true, false, true, false, true, false, true };
    CHECK(cMel == expCMel);

    CHECK(sdtune::buildScaleMask(6, 0) == sdtune::buildScaleMask(7, 9));

    const auto csWhole = sdtune::buildScaleMask(8, 1);
    const std::array<bool, 12> expCsWhole = { false, true, false, true, false, true, false, true, false, true, false, true };
    CHECK(csWhole == expCsWhole);

    // New scales (audit fix 2026-12-22, P1), all at root C.
    const auto cDor = sdtune::buildScaleMask(9, 0);
    const std::array<bool, 12> expCDor = { true, false, true, true, false, true, false, true, false, true, true, false };
    CHECK(cDor == expCDor);

    const auto cPhr = sdtune::buildScaleMask(10, 0);
    const std::array<bool, 12> expCPhr = { true, true, false, true, false, true, false, true, true, false, true, false };
    CHECK(cPhr == expCPhr);

    const auto cLyd = sdtune::buildScaleMask(11, 0);
    const std::array<bool, 12> expCLyd = { true, false, true, false, true, false, true, true, false, true, false, true };
    CHECK(cLyd == expCLyd);

    const auto cMix = sdtune::buildScaleMask(12, 0);
    const std::array<bool, 12> expCMix = { true, false, true, false, true, true, false, true, false, true, true, false };
    CHECK(cMix == expCMix);

    const auto cLoc = sdtune::buildScaleMask(13, 0);
    const std::array<bool, 12> expCLoc = { true, true, false, true, false, true, true, false, true, false, true, false };
    CHECK(cLoc == expCLoc);

    const auto cBlues = sdtune::buildScaleMask(14, 0);
    const std::array<bool, 12> expCBlues = { true, false, false, true, false, true, true, true, false, false, true, false };
    CHECK(cBlues == expCBlues);

    const auto cHarmMaj = sdtune::buildScaleMask(15, 0);
    const std::array<bool, 12> expCHarmMaj = { true, false, true, false, true, true, false, true, true, false, false, true };
    CHECK(cHarmMaj == expCHarmMaj);

    // Chords moved to 16..22; Dim7 is now 22.
    const auto cDim7 = sdtune::buildScaleMask(22, 0);
    const std::array<bool, 12> expCDim7 = { true, false, false, true, false, false, true, false, false, true, false, false };
    CHECK(cDim7 == expCDim7);

    std::cout << "  [OK] Scale Preset interval table checks passed\n";
}

void testTuneToPrioritiesAndCalib()
{
    sdtune::TargetResolver tr;
    tr.prepare(48000.0);

    const auto cMajMask = sdtune::buildScaleMask(2, 0);
    const auto fsmMask  = sdtune::buildScaleMask(17, 6);

    CHECK(std::abs(sdtune::TargetResolver::hzToMidi(442.0f, 442.0f) - 69.0f) < 1e-4f);

    const float b4Hz = 440.0f * std::pow(2.0f, (83.0f - 69.0f) / 12.0f);
    auto r1 = tr.processSample(b4Hz, true, true, 440.0f, true, true, false, cMajMask, fsmMask, true, 48, 100.0f, 100.0f, 100.0f, 0.0f, 0.0f);
    CHECK(r1.tuneMode == 2);
    CHECK(std::abs(r1.mTarget - 48.0f) < 1e-4f);
    CHECK(std::abs(r1.mCorrected - 48.0f) < 1e-4f);

    const float g4Hz = 440.0f * std::pow(2.0f, (67.0f - 69.0f) / 12.0f);
    auto r2 = tr.processSample(g4Hz, true, true, 440.0f, true, true, true, cMajMask, fsmMask, true, 66, 100.0f, 100.0f, 100.0f, 0.0f, 0.0f);
    CHECK(r2.tuneMode == 3);
    CHECK(std::abs(r2.mTarget - 66.0f) < 1e-4f);

    const float csPlusHz = 440.0f * std::pow(2.0f, (61.7f - 69.0f) / 12.0f);
    auto r3 = tr.processSample(csPlusHz, true, true, 440.0f, true, true, false, cMajMask, fsmMask, false, 48, 100.0f, 100.0f, 100.0f, 0.0f, 0.0f);
    CHECK(r3.tuneMode == 1);
    CHECK(std::abs(r3.mTarget - 62.0f) < 1e-3f);

    const auto allOff = sdtune::buildScaleMask(1, 0);
    auto r4 = tr.processSample(csPlusHz, true, false, 440.0f, true, false, false, allOff, fsmMask, false, 48, 100.0f, 100.0f, 100.0f, 0.0f, 0.0f);
    CHECK(std::abs(r4.mTarget - 62.0f) < 1e-3f);

    auto r5 = tr.processSample(csPlusHz, true, false, 440.0f, false, false, false, cMajMask, fsmMask, false, 48, 100.0f, 100.0f, 100.0f, 0.0f, 0.0f);
    CHECK(r5.tuneMode == 0);
    CHECK(std::abs(r5.mTarget - r5.mIn) < 1e-5f);

    std::cout << "  [OK] TuneTo priority rules & Calib immediate check passed\n";
}

void testVoicedOnsetSnapAndVibrato()
{
    sdtune::TargetResolver tr;
    tr.prepare(48000.0);
    const auto cMajMask = sdtune::buildScaleMask(2, 0);
    const auto emptyMask = sdtune::buildScaleMask(1, 0);

    const float c4Hz = 261.6256f;
    tr.processSample(c4Hz, true, true, 440.0f, true, false, false, cMajMask, emptyMask, false, 60, 0.0f, 100.0f, 100.0f, 0.0f, 0.0f);

    const float sharpA4 = 440.0f * std::pow(2.0f, 0.4f / 12.0f);
    const auto snapped = tr.processSample(sharpA4, true, true, 440.0f, true, false, false, cMajMask, emptyMask, false, 60, 0.0f, 100.0f, 100.0f, 0.0f, 0.0f);
    CHECK(tr.getHasValidPitchState());
    CHECK(std::abs(snapped.mCorrected - 69.0f) < 0.02f);

    double maxSwingNuance0 = 0.0;
    double maxSwingNuance100 = 0.0;

    tr.prepare(48000.0);
    for (int n = 0; n < 48000 / 2; ++n)
    {
        const float midi = 69.0f + 0.5f * std::sin(2.0f * 3.14159265f * 6.0f * static_cast<float>(n) / 48000.0f);
        const float hz = 440.0f * std::pow(2.0f, (midi - 69.0f) / 12.0f);
        const auto res = tr.processSample(hz, true, (n == 0), 440.0f, true, false, false, cMajMask, emptyMask, false, 60, 85.0f, 0.0f, 100.0f, 0.0f, 0.0f);
        if (n > 12000)
            maxSwingNuance0 = std::max(maxSwingNuance0, static_cast<double>(std::abs(res.mCorrected - 69.0f)));
    }

    tr.prepare(48000.0);
    for (int n = 0; n < 48000 / 2; ++n)
    {
        const float midi = 69.0f + 0.5f * std::sin(2.0f * 3.14159265f * 6.0f * static_cast<float>(n) / 48000.0f);
        const float hz = 440.0f * std::pow(2.0f, (midi - 69.0f) / 12.0f);
        const auto res = tr.processSample(hz, true, (n == 0), 440.0f, true, false, false, cMajMask, emptyMask, false, 60, 85.0f, 100.0f, 100.0f, 0.0f, 0.0f);
        if (n > 12000)
            maxSwingNuance100 = std::max(maxSwingNuance100, static_cast<double>(std::abs(res.mCorrected - 69.0f)));
    }

    CHECK(maxSwingNuance0 > 0.25);
    CHECK(maxSwingNuance100 < 0.01);
    std::cout << "  [OK] Voiced-onset snap init & Nuance vibrato swing passed\n";
}

// Audit fix 2026-12-22 (P2): Humanize relaxes the correction back
// toward the raw input pitch on a sustained target note (0.5 s time
// constant). A steady 442 Hz tone (mIn = 69.078) against C major
// (target 69.0) stays corrected at Humanize 0, and drifts back toward
// the raw pitch at Humanize 100.
void testHumanizeRelaxesSustainedNotes()
{
    const auto cMajMask = sdtune::buildScaleMask(2, 0);
    const auto emptyMask = sdtune::buildScaleMask(1, 0);
    const float sharpA4 = 442.0f; // mIn = 69.078, target 69.0

    sdtune::TargetResolver tr;
    tr.prepare(48000.0);
    float lastCorrected = 0.0f;
    for (int n = 0; n < 72000; ++n)
    {
        const auto res = tr.processSample(sharpA4, true, (n == 0), 440.0f, true, false, false,
                                          cMajMask, emptyMask, false, 60,
                                          100.0f, 100.0f, 100.0f, 0.0f, 0.0f);
        lastCorrected = res.mCorrected;
    }
    CHECK(std::abs(lastCorrected - 69.0f) < 0.005f);

    tr.prepare(48000.0);
    float earlyCorrected = 0.0f;
    float lateCorrected = 0.0f;
    for (int n = 0; n < 72000; ++n)
    {
        const auto res = tr.processSample(sharpA4, true, (n == 0), 440.0f, true, false, false,
                                          cMajMask, emptyMask, false, 60,
                                          100.0f, 100.0f, 100.0f, 100.0f, 0.0f);
        if (n == 4800)  earlyCorrected = res.mCorrected; // 0.1 s
        if (n == 71999) lateCorrected  = res.mCorrected; // 1.5 s
    }
    // relax(0.1 s) = 0.18 -> ~69.014; relax(1.5 s) = 0.95 -> ~69.074.
    CHECK(earlyCorrected < 69.03f);
    CHECK(lateCorrected > 69.05f && lateCorrected < 69.0783f);

    std::cout << "  [OK] Humanize 0 holds 69.0; Humanize 100 relaxes 69.014 -> 69.074 over 1.5 s\n";
}

// Audit fix 2026-12-22 (P2): Note Transition glides the snapped
// target over 0..200 ms when the note changes. Step A4 -> Bb4 with
// instant Tune Speed: at 0% the correction reaches the new note at
// once, at 100% it is still gliding after 20 ms (tau 200 ms) and
// settles after ~0.5 s.
void testNoteTransitionGlide()
{
    const auto chromMask = sdtune::buildScaleMask(0, 0);
    const auto emptyMask = sdtune::buildScaleMask(1, 0);
    const float a4Hz  = 440.0f;
    const float bb4Hz = 440.0f * std::pow(2.0f, 1.0f / 12.0f); // mIn 70.0

    sdtune::TargetResolver tr;
    tr.prepare(48000.0);
    for (int n = 0; n < 4800; ++n)
        tr.processSample(a4Hz, true, (n == 0), 440.0f, true, false, false,
                         chromMask, emptyMask, false, 60,
                         100.0f, 100.0f, 100.0f, 0.0f, 0.0f);

    float afterStep = 0.0f;
    for (int n = 0; n < 480; ++n)
    {
        const auto res = tr.processSample(bb4Hz, true, false, 440.0f, true, false, false,
                                          chromMask, emptyMask, false, 60,
                                          100.0f, 100.0f, 100.0f, 0.0f, 0.0f);
        afterStep = res.mCorrected;
    }
    CHECK(std::abs(afterStep - 70.0f) < 0.01f);

    tr.prepare(48000.0);
    for (int n = 0; n < 4800; ++n)
        tr.processSample(a4Hz, true, (n == 0), 440.0f, true, false, false,
                         chromMask, emptyMask, false, 60,
                         100.0f, 100.0f, 100.0f, 0.0f, 100.0f);

    float gliding20ms = 0.0f;
    float settled500ms = 0.0f;
    for (int n = 0; n < 24000; ++n)
    {
        const auto res = tr.processSample(bb4Hz, true, false, 440.0f, true, false, false,
                                          chromMask, emptyMask, false, 60,
                                          100.0f, 100.0f, 100.0f, 0.0f, 100.0f);
        if (n == 959)   gliding20ms  = res.mCorrected; // 20 ms
        if (n == 23999) settled500ms = res.mCorrected; // 500 ms
    }
    // 1 - exp(-20/200) = 0.095 -> ~69.10; 1 - exp(-500/200) = 0.92 -> ~69.92.
    CHECK(gliding20ms > 69.0f && gliding20ms < 69.5f);
    CHECK(settled500ms > 69.8f && settled500ms < 70.0f);

    std::cout << "  [OK] Note Transition 0% steps at once; 100% glides 69.10 @20 ms -> 69.92 @500 ms\n";
}
// Fix 2026-12-23 (P1-4 (b), S-2): the Humanize relaxation was
// changed from a per-sample std::exp(-holdSec / 0.5) to a recurrence
// (humanizeExpState *= exp(-1 / (0.5 * sr))). This test compares the
// production output against a direct-exp reference model over 1.2M
// samples (25 s at 48 kHz), including the lift from 0% mid-note:
// Humanize runs at 0% for the first 0.5 s, then switches to 100%.
// The recurrence advances whether or not Humanize is on, so the
// relaxation must already be converged (relax = 1 - exp(-1)) at the
// switch; gating the advance on the ratio would ramp from 0 instead.
// Tolerance is 1e-5 on mCorrected: the measured max deviation is
// ~3.8e-6 in both scenarios, which is the float half-ulp at
// mCorrected ~= 69 (2^-18), from the float cast of mCorrected; the
// double-rounding part (recurrence vs direct exp, plus the 10 s hold
// cap freezing the state at exp(-20)) is ~1e-10. A real recurrence
// error is far above the tolerance: gating the advance on the ratio
// moves mCorrected by up to ~0.05 at the lift (measured in scratch).
void testHumanizeRecurrenceMatchesDirectExp()
{
    const auto cMajMask = sdtune::buildScaleMask(2, 0);
    const auto emptyMask = sdtune::buildScaleMask(1, 0);
    const double sr = 48000.0;
    const float sharpA4 = 442.0f; // mIn = 69.078, target 69.0

    // Reference model: relax(n) = ratio(n) * (1 - exp(-n / (0.5*sr))),
    // mCorrected = mIn + (1 - relax) * (mTarget - mIn). With
    // tuneSpeed 100 / nuance 0 / amount 100 / noteTrans 0 the
    // production mSmoothed equals mTarget (up to ~1e-14 of
    // vibrato-extraction rounding), so the reference and the
    // production output agree to the double rounding of the recurrence.
    auto runScenario = [&](bool liftFromZero, int numSamples, int& exactMatches)
    {
        sdtune::TargetResolver tr;
        tr.prepare(sr);
        double maxAbsDiff = 0.0;
        exactMatches = 0;
        float mIn = 0.0f, mTarget = 0.0f;
        for (int n = 0; n < numSamples; ++n)
        {
            const float humanizePct = (liftFromZero && n < 24000) ? 0.0f : 100.0f;
            const auto res = tr.processSample(sharpA4, true, (n == 0), 440.0f, true, false, false,
                                              cMajMask, emptyMask, false, 60,
                                              100.0f, 0.0f, 100.0f, humanizePct, 0.0f);
            if (n == 0)
            {
                mIn = res.mIn;
                mTarget = res.mTarget;
            }
            const double ratio = static_cast<double>(humanizePct) * 0.01;
            const double relaxRef = ratio * (1.0 - std::exp(-static_cast<double>(n) / (0.5 * sr)));
            const double ref = static_cast<double>(mIn)
                + (1.0 - relaxRef) * (static_cast<double>(mTarget) - static_cast<double>(mIn));
            const double diff = std::abs(static_cast<double>(res.mCorrected) - ref);
            maxAbsDiff = std::max(maxAbsDiff, diff);
            if (static_cast<float>(ref) == res.mCorrected)
                ++exactMatches;
            CHECK(diff <= 1e-5);
        }
        return maxAbsDiff;
    };

    int exactA = 0, exactB = 0;
    const double maxA = runScenario(false, 1200000, exactA);
    const double maxB = runScenario(true, 1200000, exactB);
    std::cout << "  [OK] Humanize recurrence matches direct exp over 1.2M samples; max |diff| = "
              << maxA << " (always on, " << exactA << "/1200000 exact float matches), "
              << maxB << " (lift from 0% at 0.5 s, " << exactB << "/1200000 exact float matches)\n";
}

// Fix 2026-12-30 (T-3, 1-3): discriminating vibrato-separation
// test. The instruction's ratio check (Nuance 100% <= 35% of
// Nuance 0%) is NOT used here: it already passes on the pre-fix
// code (testVoicedOnsetSnapAndVibrato: 100% swing < 0.01), so it
// cannot tell the 1-3 change apart. Instead this test checks the
// Nuance 0% absolute swing at 5.5 Hz / +-50 cent / 440 Hz. With the
// old 6.0 Hz 1st-order LPF, |1 - H(jw)| at 5.5 Hz is ~0.68, so the
// swing is ~0.34 st; with the new 3.5 Hz 2-stage cascade it is
// ~1.15, so the swing is ~0.57 st. The 0.45 st threshold sits
// between the two measured values (see the discrimination note in
// FIX-2026-12-30.md). Nuance 100% is still checked as a guard
// (swing < 0.01, as in testVoicedOnsetSnapAndVibrato).
void testVibratoSeparationDiscriminatesCascade()
{
    const auto cMajMask = sdtune::buildScaleMask(2, 0);
    const auto emptyMask = sdtune::buildScaleMask(1, 0);

    double maxSwingNuance0 = 0.0;
    double maxSwingNuance100 = 0.0;

    sdtune::TargetResolver tr;
    tr.prepare(48000.0);
    for (int n = 0; n < 48000 / 2; ++n)
    {
        const float midi = 69.0f + 0.5f * std::sin(2.0f * 3.14159265f * 5.5f * static_cast<float>(n) / 48000.0f);
        const float hz = 440.0f * std::pow(2.0f, (midi - 69.0f) / 12.0f);
        const auto res = tr.processSample(hz, true, (n == 0), 440.0f, true, false, false, cMajMask, emptyMask, false, 60, 85.0f, 0.0f, 100.0f, 0.0f, 0.0f);
        if (n > 12000)
            maxSwingNuance0 = std::max(maxSwingNuance0, static_cast<double>(std::abs(res.mCorrected - 69.0f)));
    }

    tr.prepare(48000.0);
    for (int n = 0; n < 48000 / 2; ++n)
    {
        const float midi = 69.0f + 0.5f * std::sin(2.0f * 3.14159265f * 5.5f * static_cast<float>(n) / 48000.0f);
        const float hz = 440.0f * std::pow(2.0f, (midi - 69.0f) / 12.0f);
        const auto res = tr.processSample(hz, true, (n == 0), 440.0f, true, false, false, cMajMask, emptyMask, false, 60, 85.0f, 100.0f, 100.0f, 0.0f, 0.0f);
        if (n > 12000)
            maxSwingNuance100 = std::max(maxSwingNuance100, static_cast<double>(std::abs(res.mCorrected - 69.0f)));
    }

    std::cout << "  [MEASURE] 5.5 Hz vibrato swing: Nuance 0%=" << maxSwingNuance0
              << " st, Nuance 100%=" << maxSwingNuance100 << " st\n";
    CHECK(maxSwingNuance0 > 0.45);
    CHECK(maxSwingNuance100 < 0.01);
    std::cout << "  [OK] Vibrato separation at 5.5 Hz discriminates the 2-stage cascade (Nuance 0% swing=" << maxSwingNuance0 << " st)\n";
}

// Fix 2026-12-23 (P1-2): every factory preset carries humanize /
// note_trans, so applying a preset resets both instead of leaving
// the previous values in place. Fix 2026-12-30 (3-2): the values
// are no longer 0% on all six: NATURAL VOCAL is 20%/15% and
// OCTAVE DOUBLE / 3RD HARMONY are 10%/10%; INIT, KEROVEE HARD and
// FORMANT SHIFT stay 0%/0%.
//
// Discrimination note (S-5): this test needs the FactoryPreset
// humanize / noteTrans members (FactoryPresets.h), which do not exist
// in the pre-fix code, so it does not compile against the unmodified
// pre-fix tree; that non-compilation is the discrimination for the
// members' existence. The behavioural discrimination for P1-2
// (presets actually resetting the values) is
// testFactoryPresetResetsHumanizeNoteTrans in IntegrationTest, which
// runs unmodified on pre-fix code and fails there (humanize stays 80).
void testFactoryPresetHumanizeDefaults()
{
    CHECK(sdtune::kNumFactoryPresets == 6);
    const float expectedHumanize[6] = { 0.0f, 0.0f, 20.0f, 10.0f, 10.0f, 0.0f };
    const float expectedNoteTrans[6] = { 0.0f, 0.0f, 15.0f, 10.0f, 10.0f, 0.0f };
    for (int i = 0; i < sdtune::kNumFactoryPresets; ++i)
    {
        CHECK(sdtune::kFactoryPresets[i].humanize == expectedHumanize[i]);
        CHECK(sdtune::kFactoryPresets[i].noteTrans == expectedNoteTrans[i]);
    }
    std::cout << "  [OK] Factory presets carry humanize/note_trans 0/0, 0/0, 20/15, 10/10, 10/10, 0/0\n";
}

// Fix 2026-12-23 (P1-4 (c)): the Humanize hold timer saturates at
// 10 s of samples instead of growing until the signed int overflows
// (~3.1 h at 192 kHz). At a 1000 Hz sample rate the cap is 10000
// samples; 25000 samples of one sustained target must stop there.
// The correction stays finite and converged past the cap.
//
// Discrimination note (S-5): this test needs the
// getSamplesSinceTargetChangeForTest() hook (TargetResolver.h), which
// does not exist in the pre-fix code. To reproduce the scratch check,
// port only the getter to the pre-fix TargetResolver and run the test
// there: the counter keeps growing (25000, not the capped 10000), so
// the counter CHECK fails. The mCorrected CHECK alone passes on
// pre-fix code (the correction is fully relaxed by 10 s either way);
// only the counter CHECK discriminates the fix.
void testHoldTimerSaturates()
{
    const auto cMajMask = sdtune::buildScaleMask(2, 0);
    const auto emptyMask = sdtune::buildScaleMask(1, 0);
    sdtune::TargetResolver tr;
    tr.prepare(1000.0);

    float lastCorrected = 0.0f;
    for (int n = 0; n < 25000; ++n)
    {
        const auto res = tr.processSample(442.0f, true, (n == 0), 440.0f, true, false, false,
                                          cMajMask, emptyMask, false, 60,
                                          100.0f, 100.0f, 100.0f, 100.0f, 0.0f);
        lastCorrected = res.mCorrected;
    }
    CHECK(tr.getSamplesSinceTargetChangeForTest() == 10000);
    CHECK(std::isfinite(lastCorrected));
    // Fully relaxed by 10 s: within 0.001 of the raw input pitch.
    CHECK(std::abs(lastCorrected - 69.078f) < 0.001f);
    std::cout << "  [OK] Hold timer saturates at 10000 samples (10 s @ 1000 Hz); mCorrected=" << lastCorrected << "\n";
}
} // namespace

int main()
{
    std::cout << "Running TargetResolverTest...\n";
    testScalePresetIntervals();
    testTuneToPrioritiesAndCalib();
    testVoicedOnsetSnapAndVibrato();
    testVibratoSeparationDiscriminatesCascade();
    testHumanizeRelaxesSustainedNotes();
    testNoteTransitionGlide();
    testFactoryPresetHumanizeDefaults();
    testHoldTimerSaturates();
    testHumanizeRecurrenceMatchesDirectExp();
    std::cout << "All TargetResolverTest checks PASSED.\n";
    return 0;
}
