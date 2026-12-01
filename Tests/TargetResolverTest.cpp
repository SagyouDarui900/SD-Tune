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
    CHECK(sdtune::kNumScalePresets == 16);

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

    const auto cDim7 = sdtune::buildScaleMask(15, 0);
    const std::array<bool, 12> expCDim7 = { true, false, false, true, false, false, true, false, false, true, false, false };
    CHECK(cDim7 == expCDim7);

    std::cout << "  [OK] Scale Preset interval table checks passed\n";
}

void testTuneToPrioritiesAndCalib()
{
    sdtune::TargetResolver tr;
    tr.prepare(48000.0);

    const auto cMajMask = sdtune::buildScaleMask(2, 0);
    const auto fsmMask  = sdtune::buildScaleMask(10, 6);

    CHECK(std::abs(sdtune::TargetResolver::hzToMidi(442.0f, 442.0f) - 69.0f) < 1e-4f);

    const float b4Hz = 440.0f * std::pow(2.0f, (83.0f - 69.0f) / 12.0f);
    auto r1 = tr.processSample(b4Hz, true, true, 440.0f, true, true, false, cMajMask, fsmMask, true, 48, 100.0f, 100.0f, 100.0f);
    CHECK(r1.tuneMode == 2);
    CHECK(std::abs(r1.mTarget - 48.0f) < 1e-4f);
    CHECK(std::abs(r1.mCorrected - 48.0f) < 1e-4f);

    const float g4Hz = 440.0f * std::pow(2.0f, (67.0f - 69.0f) / 12.0f);
    auto r2 = tr.processSample(g4Hz, true, true, 440.0f, true, true, true, cMajMask, fsmMask, true, 66, 100.0f, 100.0f, 100.0f);
    CHECK(r2.tuneMode == 3);
    CHECK(std::abs(r2.mTarget - 66.0f) < 1e-4f);

    const float csPlusHz = 440.0f * std::pow(2.0f, (61.7f - 69.0f) / 12.0f);
    auto r3 = tr.processSample(csPlusHz, true, true, 440.0f, true, true, false, cMajMask, fsmMask, false, 48, 100.0f, 100.0f, 100.0f);
    CHECK(r3.tuneMode == 1);
    CHECK(std::abs(r3.mTarget - 62.0f) < 1e-3f);

    const auto allOff = sdtune::buildScaleMask(1, 0);
    auto r4 = tr.processSample(csPlusHz, true, false, 440.0f, true, false, false, allOff, fsmMask, false, 48, 100.0f, 100.0f, 100.0f);
    CHECK(std::abs(r4.mTarget - 62.0f) < 1e-3f);

    auto r5 = tr.processSample(csPlusHz, true, false, 440.0f, false, false, false, cMajMask, fsmMask, false, 48, 100.0f, 100.0f, 100.0f);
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
    tr.processSample(c4Hz, true, true, 440.0f, true, false, false, cMajMask, emptyMask, false, 60, 0.0f, 100.0f, 100.0f);

    const float sharpA4 = 440.0f * std::pow(2.0f, 0.4f / 12.0f);
    const auto snapped = tr.processSample(sharpA4, true, true, 440.0f, true, false, false, cMajMask, emptyMask, false, 60, 0.0f, 100.0f, 100.0f);
    CHECK(tr.getHasValidPitchState());
    CHECK(std::abs(snapped.mCorrected - 69.0f) < 0.02f);

    double maxSwingNuance0 = 0.0;
    double maxSwingNuance100 = 0.0;

    tr.prepare(48000.0);
    for (int n = 0; n < 48000 / 2; ++n)
    {
        const float midi = 69.0f + 0.5f * std::sin(2.0f * 3.14159265f * 6.0f * static_cast<float>(n) / 48000.0f);
        const float hz = 440.0f * std::pow(2.0f, (midi - 69.0f) / 12.0f);
        const auto res = tr.processSample(hz, true, (n == 0), 440.0f, true, false, false, cMajMask, emptyMask, false, 60, 85.0f, 0.0f, 100.0f);
        if (n > 12000)
            maxSwingNuance0 = std::max(maxSwingNuance0, static_cast<double>(std::abs(res.mCorrected - 69.0f)));
    }

    tr.prepare(48000.0);
    for (int n = 0; n < 48000 / 2; ++n)
    {
        const float midi = 69.0f + 0.5f * std::sin(2.0f * 3.14159265f * 6.0f * static_cast<float>(n) / 48000.0f);
        const float hz = 440.0f * std::pow(2.0f, (midi - 69.0f) / 12.0f);
        const auto res = tr.processSample(hz, true, (n == 0), 440.0f, true, false, false, cMajMask, emptyMask, false, 60, 85.0f, 100.0f, 100.0f);
        if (n > 12000)
            maxSwingNuance100 = std::max(maxSwingNuance100, static_cast<double>(std::abs(res.mCorrected - 69.0f)));
    }

    CHECK(maxSwingNuance0 > 0.25);
    CHECK(maxSwingNuance100 < 0.01);
    std::cout << "  [OK] Voiced-onset snap init & Nuance vibrato swing passed\n";
}
} // namespace

int main()
{
    std::cout << "Running TargetResolverTest...\n";
    testScalePresetIntervals();
    testTuneToPrioritiesAndCalib();
    testVoicedOnsetSnapAndVibrato();
    std::cout << "All TargetResolverTest checks PASSED.\n";
    return 0;
}
