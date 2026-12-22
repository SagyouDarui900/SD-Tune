#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>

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
} // namespace

int main()
{
    std::cout << "Running TargetResolverTest...\n";
    testScalePresetIntervals();
    testTuneToPrioritiesAndCalib();
    testVoicedOnsetSnapAndVibrato();
    testHumanizeRelaxesSustainedNotes();
    testNoteTransitionGlide();
    std::cout << "All TargetResolverTest checks PASSED.\n";
    return 0;
}
