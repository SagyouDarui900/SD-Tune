#pragma once

#include <array>

namespace sdtune
{

struct FactoryPreset
{
    const char* name;
    float tuneSpeed;    // 0..100 %
    float nuance;       // 0..100 %
    float amount;       // 0..100 %
    float calib;        // 430..450 Hz
    bool tuneScale;
    bool tuneMidi;
    bool tuneChord;
    std::array<bool, 12> scaleMask;
    float masterVol;    // -24..+12 dB
    float bypLevel;     // -60..+6 dB
    float bypPan;       // -100..+100 %
    float t1Level;      // -60..+6 dB
    float t1Pan;        // -100..+100 %
    int   t1Trans;      // -12..+12 st
    float t1Fine;       // -100..+100 cent
    float t1Shift;      // -12..+12 st
    bool  t1Presv;
    float t2Level;      // -60..+6 dB
    float t2Pan;        // -100..+100 %
    int   t2Trans;      // -12..+12 st
    float t2Fine;       // -100..+100 cent
    float t2Shift;      // -12..+12 st
    bool  t2Presv;
    float humanize;     // 0..100 %
    float noteTrans;    // 0..100 %
};

inline constexpr std::array<bool, 12> kChromaticMask = {
    true, true, true, true, true, true, true, true, true, true, true, true
};

inline constexpr FactoryPreset kFactoryPresets[] = {
    {
        "INIT",
        85.0f, 80.0f, 100.0f, 440.0f,
        true, false, false, kChromaticMask,
        0.0f, -60.0f, 0.0f,
        0.0f,  0.0f,  0, 0.0f, 0.0f, true,
        -60.0f, 0.0f, 0, 0.0f, 0.0f, true, 0.0f, 0.0f
    },
    {
        "KEROVEE HARD",
        100.0f, 100.0f, 100.0f, 440.0f,
        true, false, false, kChromaticMask,
        0.0f, -60.0f, 0.0f,
        0.0f,  0.0f,  0, 0.0f, 0.0f, true,
        -60.0f, 0.0f, 0, 0.0f, 0.0f, true, 0.0f, 0.0f
    },
    {
        "NATURAL VOCAL",
        45.0f, 30.0f, 85.0f, 440.0f,
        true, false, false, kChromaticMask,
        0.0f, -60.0f, 0.0f,
        0.0f,  0.0f,  0, 0.0f, 0.0f, true,
        // Fix 2026-12-30 (3-2): humanize 20%, note_trans 15%, so the
        // new Humanize / Note Transition features are actually used.
        -60.0f, 0.0f, 0, 0.0f, 0.0f, true, 20.0f, 15.0f
    },
    {
        "OCTAVE DOUBLE",
        85.0f, 80.0f, 100.0f, 440.0f,
        true, false, false, kChromaticMask,
        0.0f, -60.0f, 0.0f,
        0.0f,   0.0f,  0, 0.0f, 0.0f, true,
        // Fix 2026-12-30 (3-2): humanize 10%, note_trans 10%.
        -6.0f,  0.0f, -12, 0.0f, 0.0f, true, 10.0f, 10.0f
    },
    {
        "3RD HARMONY",
        85.0f, 80.0f, 100.0f, 440.0f,
        true, false, false, kChromaticMask,
        0.0f, -60.0f, 0.0f,
        0.0f, -20.0f, 0, 0.0f, 0.0f, true,
        // Fix 2026-12-30 (3-2): humanize 10%, note_trans 10%.
        -4.5f, 20.0f, 4, 0.0f, 1.5f, true, 10.0f, 10.0f
    },
    {
        "FORMANT SHIFT",
        85.0f, 80.0f, 100.0f, 440.0f,
        true, false, false, kChromaticMask,
        0.0f, -60.0f, 0.0f,
        0.0f,  0.0f,  5, 0.0f, 0.0f, false,
        -60.0f, 0.0f, 0, 0.0f, 0.0f, true, 0.0f, 0.0f
    }
};

inline constexpr int kNumFactoryPresets = static_cast<int>(sizeof(kFactoryPresets) / sizeof(kFactoryPresets[0]));

} // namespace sdtune
