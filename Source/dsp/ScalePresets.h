#pragma once

#include <array>
#include <cstdint>

namespace sdtune
{

enum class ScalePresetCategory : uint8_t
{
    Utility = 0,
    Scale   = 1,
    Chord   = 2
};

struct ScalePresetDef
{
    ScalePresetCategory category;
    const char* name;
    bool usesRoot;
    std::array<int, 12> intervals;
    int count;
};

inline constexpr std::array<const char*, 12> kNoteNames = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

inline constexpr std::array<const char*, 12> kScaleParamIds = {
    "scale_c", "scale_cs", "scale_d", "scale_ds", "scale_e", "scale_f",
    "scale_fs", "scale_g", "scale_gs", "scale_a", "scale_as", "scale_b"
};

inline constexpr std::array<const char*, 40> kAllParamIds = {
    "scale_c", "scale_cs", "scale_d", "scale_ds", "scale_e", "scale_f",
    "scale_fs", "scale_g", "scale_gs", "scale_a", "scale_as", "scale_b",
    "calib", "t1_level", "t2_level", "tune_scale", "tune_midi", "tune_chord",
    "tune_speed", "nuance", "amount", "master_vol", "byp_level", "byp_pan",
    "t1_pan", "t1_trans", "t1_fine", "t1_shift", "t1_presv",
    "t2_pan", "t2_trans", "t2_fine", "t2_shift", "t2_presv",
    // Audit fix 2026-12-22 (P0/P1/P2): key/scale lock, Humanize,
    // Note Transition, latency mode.
    "scale_lock", "humanize", "note_trans", "latency_mode",
    // Diatonic harmony mode toggles (Tone 1 / Tone 2)
    "t1_diatonic", "t2_diatonic"
};

inline constexpr ScalePresetDef kScalePresets[] = {
    { ScalePresetCategory::Utility, "Chromatic (All On)", false, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 }, 12 },
    { ScalePresetCategory::Utility, "Clear All",          false, { 0 },                                      0  },
    { ScalePresetCategory::Scale,   "Major",              true,  { 0, 2, 4, 5, 7, 9, 11 },                   7  },
    { ScalePresetCategory::Scale,   "Natural Minor",      true,  { 0, 2, 3, 5, 7, 8, 10 },                   7  },
    { ScalePresetCategory::Scale,   "Harmonic Minor",     true,  { 0, 2, 3, 5, 7, 8, 11 },                   7  },
    { ScalePresetCategory::Scale,   "Melodic Minor",      true,  { 0, 2, 3, 5, 7, 9, 11 },                   7  },
    { ScalePresetCategory::Scale,   "Major Pentatonic",   true,  { 0, 2, 4, 7, 9 },                          5  },
    { ScalePresetCategory::Scale,   "Minor Pentatonic",   true,  { 0, 3, 5, 7, 10 },                         5  },
    { ScalePresetCategory::Scale,   "Whole Tone",         true,  { 0, 2, 4, 6, 8, 10 },                      6  },
    // Audit fix 2026-12-22 (P1): church modes, Blues and Harmonic Major.
    // Inserted before the Chord presets, so the chord indices shift
    // from 9..15 to 16..22.
    { ScalePresetCategory::Scale,   "Dorian",             true,  { 0, 2, 3, 5, 7, 9, 10 },                   7  },
    { ScalePresetCategory::Scale,   "Phrygian",           true,  { 0, 1, 3, 5, 7, 8, 10 },                   7  },
    { ScalePresetCategory::Scale,   "Lydian",             true,  { 0, 2, 4, 6, 7, 9, 11 },                   7  },
    { ScalePresetCategory::Scale,   "Mixolydian",          true,  { 0, 2, 4, 5, 7, 9, 10 },                   7  },
    { ScalePresetCategory::Scale,   "Locrian",            true,  { 0, 1, 3, 5, 6, 8, 10 },                   7  },
    { ScalePresetCategory::Scale,   "Blues",              true,  { 0, 3, 5, 6, 7, 10 },                      6  },
    { ScalePresetCategory::Scale,   "Harmonic Major",     true,  { 0, 2, 4, 5, 7, 8, 11 },                   7  },
    { ScalePresetCategory::Chord,   "Major Triad",        true,  { 0, 4, 7 },                                3  },
    { ScalePresetCategory::Chord,   "Minor Triad",        true,  { 0, 3, 7 },                                3  },
    { ScalePresetCategory::Chord,   "Dominant 7th",       true,  { 0, 4, 7, 10 },                            4  },
    { ScalePresetCategory::Chord,   "Major 7th",          true,  { 0, 4, 7, 11 },                            4  },
    { ScalePresetCategory::Chord,   "Minor 7th",          true,  { 0, 3, 7, 10 },                            4  },
    { ScalePresetCategory::Chord,   "Sus4",               true,  { 0, 5, 7 },                                3  },
    { ScalePresetCategory::Chord,   "Dim7",               true,  { 0, 3, 6, 9 },                             4  }
};

inline constexpr int kNumScalePresets = static_cast<int>(sizeof(kScalePresets) / sizeof(kScalePresets[0]));

inline std::array<bool, 12> buildScaleMask(int presetIndex, int rootIndex) noexcept
{
    std::array<bool, 12> mask {};
    if (presetIndex < 0 || presetIndex >= kNumScalePresets)
    {
        mask.fill(true);
        return mask;
    }

    const auto& preset = kScalePresets[presetIndex];
    const int root = preset.usesRoot ? (((rootIndex % 12) + 12) % 12) : 0;

    for (int i = 0; i < preset.count; ++i)
    {
        const int pitchClass = (root + preset.intervals[static_cast<size_t>(i)]) % 12;
        mask[static_cast<size_t>(pitchClass)] = true;
    }
    return mask;
}

} // namespace sdtune
