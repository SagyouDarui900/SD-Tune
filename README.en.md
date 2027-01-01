# SD-Tune

[日本語](README.md) | [English](README.en.md)

SD-Tune is a 64-bit VST3 plugin that detects the pitch of input audio and corrects it to a specified scale or MIDI note. In addition to pitch correction, it provides two independent harmony voices and formant shifting.

- **Format**: VST3 (64-bit)
- **Operating system**: Windows 10 / Windows 11 (x64)
- **Framework**: JUCE 8 (C++20)
- **Version**: 1.2.0
- **License**: MIT License (plugin source code). Distributing the VST3 binary linked against JUCE 8 is subject to the AGPLv3 conditions (see "License").

## Features

- **YIN pitch detection and voiced gate**
  - Automatic decimation by sample rate (`44.1 / 48 kHz`: 1, `88.2 / 96 kHz`: 2, `192 kHz`: 4), parabolic interpolation, and octave-continuity hysteresis (`±12 st ± 80 cent`).
  - Fixed `2.0 ms` analysis hops, independent of the host buffer size, over `65.0 Hz–1400.0 Hz` (C2–F6).
  - A Schmidt-trigger voicing gate using dual Enter/Stay thresholds — RMS (Enter `-58.0 dBFS` / Stay `-61.0 dBFS`), CMNDF (Enter `0.26` / Stay `0.35`), energy ratio above 4 kHz (Enter `0.50` / Stay `0.60`), and ZCR (Enter `0.33` / Stay `0.38`) — identifies unvoiced segments and sibilance. A 3-hop (`6.0 ms`) hangover reduces frame chatter, and an asymmetric RMS/HF/ZCR window keeps `16 ms` of past context in low-latency modes without adding latency. In unvoiced segments, the target pitch is held and Tone 1 crossfades to dry audio over `3.0 ms` while Tone 2 is muted.
- **Target pitch selection and vibrato control**
  - Target pitch follows this priority order: `To MIDI` (monophonic, last-note priority) → `To MIDI + MIDI Chord` → `To Scale` (12-note switches / scale preset) → `Thru`.
  - When unvoiced audio continues for `50 ms`, the IIR state and EPOCH tracking are reset together.
  - Vibrato separation with a `3.5 Hz` 2-stage cascaded low-pass filter (`Nuance`, with `±0.65 st` soft clamping and leap attenuation), IIR portamento (`Tune Speed`, `0–150 ms`), and overall correction amount (`Amount`). `To MIDI` mode also responds to MIDI Pitch Bend (`±2.0 st`).
  - `Humanize` gradually relaxes the correction back toward the raw input pitch while the same target note is sustained (time constant `0.5 s`). `Note Transition` glides the target pitch over `0–200 ms` when the note changes. At `0 %` both behave as before the change (available from the HUMANIZE / NOTE TRANS knobs in the lower control deck and through host automation).
  - There are `23` scale presets (14 scales including the church modes, Blues, and Harmonic Major, 7 chords, and 2 utilities). While `LOCK` is on (default), applying a factory preset keeps the current key/scale (the 12-note switches). While it is off, the preset overwrites the mask with chromatic.
- **Dual peak-sync TD-PSOLA engine**
  - EPOCH tracking runs at the native rate before decimation, which limits time-quantization jitter at high sample rates.
  - Tone 1 and Tone 2 share the corrected pitch trajectory, each with independent Transpose, Fine, Formant Shift, Formant Preserve (`Presv`), Level, and equal-power Pan (4-point cubic Catmull-Rom interpolation and normalized OLA).
- **Latency compensation (PDC) and output protection**
  - By default, `16.0 ms` lookahead PDC (`706 / 768 / 1411 / 1536 / 3072` samples) is reported to the host, keeping Tone 1, Tone 2, and Bypass in phase and time sync. The `LAT` button in the second header row switches to the `8.0 ms` / `4.0 ms` low-latency modes (non-automatable). Switching re-initialises the DSP and the host re-compensates to the new delay. In low-latency modes the PSOLA safe-read width and the EPOCH search range narrow, so sound quality may degrade below about `126 Hz` (`8.0 ms`) or `255 Hz` (`4.0 ms`).
  - During host bypass, `processBlockBypassed()` delays the input by the current delay amount and outputs it, so the delay amount is kept. Pitch detection, PSOLA, and the limiter do not run during bypass.
  - `Calib` is smoothed over `5.0 ms` and Tone 1 / Tone 2 `Trans` over `3.0 ms`, so abrupt automation or preset changes are less likely to click. While smoothing, the pitch glides from the old value to the new one over a few milliseconds (a short ramp, not a true crossfade).
  - Zero-latency two-stage safety limiter at the output (`-0.3 dBFS` soft-knee IIR and `0.0 dBFS` hard clamp).
- **Real-time processing and user interface**
  - Lock-free implementation with no dynamic memory allocation in `processBlock()` (`juce::AbstractFifo` packet transfer at `8.0 ms` intervals).
  - Fixed aspect ratio (`16:10`) resize (reference `960 × 600 px`). The UI uses a fixed Light / Orange palette. There is no theme switch. Display fonts are Audiowide and Share Tech Mono.
  - Auto-scrolling mini keyboard, `160`-point (`1.28 s`) pitch trajectory scope, and detune meter (`-50 cent to +50 cent`).
  - The `A` / `B` button in the header compares two setting slots. Click switches slots; right-click copies the current slot to the other slot. Switching does not send automation notifications to the host. The A/B slot contents and the active slot are saved with the project and restored on reload.

## Glossary

- **YIN algorithm**: A method that estimates the fundamental frequency (pitch) of an audio signal from its autocorrelation function and difference function.
- **CMNDF (Cumulative Mean Normalized Difference Function)**: A cumulative mean normalized difference function computed inside the YIN algorithm. A smaller value means the input signal is more periodic (voiced).
- **ZCR (Zero-Crossing Rate)**: The number of times an audio waveform crosses the zero-amplitude axis in a fixed time. Unvoiced segments with much sibilance or noise have a higher value.
- **TD-PSOLA (Time-Domain Pitch Synchronous Overlap-Add)**: A time-domain signal processing method that cuts short windows from an audio waveform in sync with the pitch period (EPOCH) and overlaps them at the target pitch interval to change pitch or formants.
- **Formant**: A peak in the frequency spectrum produced by vocal-tract resonance. Formant Preserve keeps the original voice character when the pitch changes.
- **PDC (Plugin Delay Compensation)**: A function that reports the delay caused by lookahead processing inside a plugin to the DAW, so playback timing matches other tracks.
- **EPOCH**: The start position of one pitch period in an audio waveform. TD-PSOLA cuts waveform windows in sync with this position.
- **A/B slot**: An area that holds one of two parameter settings. A and B can be switched to compare settings.

## Usage

1. Select the scale notes allowed as correction targets with the `SCALE PRESET` button or the 12 note-name switches at the top. To specify pitch with MIDI notes, enable `To MIDI` (single note) or `MIDI Chord` (chord).
2. Adjust `Tune Speed`, `Nuance`, and `Amount` for correction tracking speed, vibrato retention, and overall amount.
3. In the `Tone 1` / `Tone 2` sections, set Level, Pan, pitch shift (`Trans` / `Fine`), formant shift (`Shift`), and formant preserve (`Presv`) for each voice.

### Screen operations

| Operation | Action |
| :--- | :--- |
| Drag / mouse wheel | Change a parameter value |
| Double-click | Return a parameter to its initial value |
| `Alt` + click / `Shift` + double-click | Enter a value from the keyboard |
| `Shift` + drag | Fine knob adjustment (`1800 px` for the full range) |
| `Ctrl` + click | Return a parameter to its initial value |
| Scope drag | Enter review mode and scroll the history. Dragging right moves toward older data, dragging left toward newer data |
| Scope double-click | Exit review mode and return to the live view |
| Click the `REVIEW` badge at the top-right of the scope | Exit review mode and return to the live view |
| Header `A` / `B` button (click) | Switch A/B slots |
| Header `A` / `B` button (right-click) | Copy the current slot to the other slot |
| Drag the lower-right corner of the window | Resize while keeping the `16:10` aspect ratio |

## Parameters

All parameters support DAW automation and project save.

| Parameter ID | Display name | Range / choices | Initial value | Description |
| :--- | :--- | :--- | :--- | :--- |
| `tune_speed` | Tune Speed | `0.0 to 100.0 %` | `85.0 %` | Pitch correction tracking speed (portamento time `0–150 ms`) |
| `nuance` | Nuance | `0.0 to 100.0 %` | `80.0 %` | Amount of vibrato suppression from the residual extracted by a 3.5 Hz 2-stage cascaded LPF (with soft clamp and leap gating) |
| `amount` | Amount | `0.0 to 100.0 %` | `100.0 %` | Ratio of the correction target applied to the detected pitch |
| `calib` | Calib | `430.0 to 450.0 Hz` | `440.0 Hz` | Frequency of reference note A4 |
| `tune_scale` | To Scale | `Off` / `On` | `On` | Enables snapping to the 12-note scale setting |
| `tune_midi` | To MIDI | `Off` / `On` | `Off` | Enables correction to input MIDI notes (single note, last-note priority) |
| `tune_chord` | MIDI Chord | `Off` / `On` | `Off` | Enables snapping to multiple input MIDI notes (chord) |
| `scale_c` to `scale_b` | Scale C to B | `Off` / `On` | `On` (all notes) | The 12 note-name switches allowed when `To Scale` is on |
| `master_vol` | Master Vol | `-24.0 to +12.0 dB` | `0.0 dB` | Final output level |
| `byp_level` | Bypass Level | `-60.0 to +6.0 dB` | `-60.0 dB` | Output level of the uncorrected dry audio (Bypass path) |
| `byp_pan` | Bypass Pan | `-100.0 to +100.0 %` | `0.0 %` | Left/right position of the uncorrected dry audio (Bypass path) |
| `t1_level` | Tone 1 Level | `-60.0 to +6.0 dB` | `0.0 dB` | Tone 1 output level |
| `t1_pan` | Tone 1 Pan | `-100.0 to +100.0 %` | `0.0 %` | Tone 1 left/right position |
| `t1_trans` | Tone 1 Trans | `-12 to +12 st` | `0 st` | Tone 1 transpose in semitones |
| `t1_fine` | Tone 1 Fine | `-100.0 to +100.0 cent` | `0.0 cent` | Tone 1 fine adjustment in cents |
| `t1_shift` | Tone 1 Shift | `-12.0 to +12.0 st` | `0.0 st` | Tone 1 formant shift amount |
| `t1_presv` | Tone 1 Presv | `Off` / `On` | `On` | Enables Tone 1 formant preserve |
| `t2_level` | Tone 2 Level | `-60.0 to +6.0 dB` | `-60.0 dB` | Tone 2 output level |
| `t2_pan` | Tone 2 Pan | `-100.0 to +100.0 %` | `0.0 %` | Tone 2 left/right position |
| `t2_trans` | Tone 2 Trans | `-12 to +12 st` | `0 st` | Tone 2 transpose in semitones |
| `t2_fine` | Tone 2 Fine | `-100.0 to +100.0 cent` | `0.0 cent` | Tone 2 fine adjustment in cents |
| `t2_shift` | Tone 2 Shift | `-12.0 to +12.0 st` | `0.0 st` | Tone 2 formant shift amount |
| `t2_presv` | Tone 2 Presv | `Off` / `On` | `On` | Enables Tone 2 formant preserve |
| `t1_diatonic` | Tone 1 Diatonic | `Off` / `On` | `Off` | Applies Tone 1 `Trans` as diatonic scale degrees within the active scale mask |
| `t2_diatonic` | Tone 2 Diatonic | `Off` / `On` | `Off` | Applies Tone 2 `Trans` as diatonic scale degrees within the active scale mask |
| `scale_lock` | Scale Lock | `Off` / `On` | `On` | Keeps the current key/scale (the 12-note switches) when a factory preset is applied. While off, the preset overwrites them with chromatic |
| `humanize` | Humanize | `0.0 to 100.0 %` | `0.0 %` | Gradually relaxes the correction back toward the raw input pitch while the same target note is sustained (time constant `0.5 s`). At `0 %` it behaves as before. Operated from the HUMANIZE knob in the lower control deck |
| `note_trans` | Note Transition | `0.0 to 100.0 %` | `0.0 %` | Glides the target pitch over `0–200 ms` when the note changes. At `0 %` it behaves as before. Operated from the NOTE TRANS knob in the lower control deck |
| `latency_mode` | Latency Mode | `16 ms` / `8 ms` / `4 ms` | `16 ms` | Latency mode. Switching re-initialises the DSP and the host re-compensates to the new delay. Also switchable from the `LAT` button in the second header row |

## Factory Presets

| # | Preset name | Settings |
| :---: | :--- | :--- |
| 1 | `INIT` | Standard chromatic correction (`Speed 85%`, `Nuance 80%`, `Amount 100%`) |
| 2 | `KEROVEE HARD` | Stepped pitch correction with tracking speed and nuance suppression at maximum (`Speed 100%`, `Nuance 100%`) |
| 3 | `NATURAL VOCAL` | Correction that keeps vibrato (`Speed 45%`, `Nuance 30%`, `Amount 85%`, `Humanize 20%`, `Note Trans 15%`) |
| 4 | `OCTAVE DOUBLE` | Tone 1 body with a Tone 2 `-12 st` formant-preserved octave layer (`-6.0 dB`, `Humanize 10%`, `Note Trans 10%`) |
| 5 | `3RD HARMONY` | Tone 1 (`Pan -20%`) with a Tone 2 `+4 st` major-third harmony (`Level -4.5 dB`, `Pan +20%`, `Shift +1.5 st`, `Humanize 10%`, `Note Trans 10%`) |
| 6 | `FORMANT SHIFT` | `+5 st` pitch shift with formant tracking (`Presv OFF`) for voice character change |

## Installation and Build

### Installation

#### Installer (recommended)

1. Download `SD-Tune-v1.2.0-win64-setup.exe` from the Releases page on GitHub and run it.
2. The installer places `SD-Tune.vst3` in the following directory.
   ```text
   C:\Program Files\Common Files\VST3\SD-Audio\SD-Tune.vst3
   ```
   If Windows SmartScreen shows a warning, select "More info" and then "Run anyway".
3. Start the DAW and rescan VST3 plugins.

#### ZIP (manual placement)

1. Download `SD-Tune-v1.2.0-win64-vst3.zip` from the Releases page on GitHub.
2. Extract the zip and place the `SD-Tune.vst3` folder in the following directory.
   ```text
   C:\Program Files\Common Files\VST3\SD-Tune.vst3
   ```
   Placing it in the `SD-Audio` subfolder (`C:\Program Files\Common Files\VST3\SD-Audio\SD-Tune.vst3`) is also acceptable.
3. Start the DAW and rescan VST3 plugins.

### Build steps (Windows x64)

Requirements: Windows 10 / 11 (x64), CMake 3.22 or later, Visual Studio 2022 (Desktop development with C++ workload)

```powershell
# 1. Clone with the JUCE submodule
git clone --recurse-submodules https://github.com/SagyouDarui900/SD-Tune.git
cd SD-Tune

# 2. Configure CMake
cmake -S . -B build -G "Visual Studio 17 2022" -A x64

# 3. Release build
cmake --build build --config Release -- /nr:false /m:1
```

> `/nr:false /m:1` avoids the wait state caused by MSBuild node reuse in the Visual Studio 2022 Build Tools environment.

The build output is `build/SDTune_artefacts/Release/VST3/SD-Tune.vst3`.

### Tests

```powershell
ctest --test-dir build -C Release --output-on-failure
```

- `PitchDetectorTest`: Unit tests for YIN pitch detection and the voiced gate
- `PsolaVoiceTest`: Tests for TD-PSOLA voice pitch and formant conversion
- `TargetResolverTest`: Tests for the target pitch priority chain
- `StrictParseTest`: Unit tests for strict locale-independent numeric parsing
- `IntegrationTest`: End-to-end integration tests for the whole processor

### CI

GitHub Actions runs the build and tests on pushes and pull requests to `main`. A push of a `v*` tag runs the Windows build and tests and creates a Release. The workflows are `.github/workflows/ci.yml` and `.github/workflows/release.yml`.

## Notes on Specifications

### Directory Structure

```text
SD-Tune/
├── CMakeLists.txt
├── LICENSE
├── Resources/
│   └── Fonts/               # Audiowide, Share Tech Mono fonts (SIL OFL 1.1)
├── Source/
│   ├── PluginEditor.*       # GUI editor
│   ├── PluginProcessor.*    # Audio processor, APVTS, FIFO
│   ├── StrictParse.h        # Strict locale-independent numeric parsing
│   ├── dsp/
│   │   ├── DcBlocker.h
│   │   ├── FactoryPresets.h
│   │   ├── PitchDetector.h
│   │   ├── PsolaVoice.h
│   │   ├── SafetyLimiter.h
│   │   ├── ScalePresets.h
│   │   └── TargetResolver.h
│   └── ui/
│       ├── PitchVisualizer.h
│       ├── RetroLookAndFeel.h
│       └── SDCommonUI.h
├── Tests/
│   ├── IntegrationTest.cpp
│   ├── PitchDetectorTest.cpp
│   ├── PsolaVoiceTest.cpp
│   ├── StrictParseTest.cpp
│   └── TargetResolverTest.cpp
├── .github/
│   └── workflows/
│       ├── ci.yml
│       └── release.yml
├── installer/
│   └── SD-Tune.iss          # Windows installer (Inno Setup)
└── JUCE/                    # git submodule (JUCE 8)
```

## Notes

- From v1.1.0, the key/scale lock (`LOCK`, on by default) is added. While it is on, applying a factory preset keeps the 12-note switches. Previously the preset overwrote them with chromatic.
- From v1.1.0, the manufacturer code changes from `Sdau` to `SgDr`. Existing projects may need to rescan the plugin.
- This plugin was created with the support of generative AI. Support for environment-specific issues and feature requests may not be available. Pull requests for bug fixes are welcome.
- The author is not responsible for any damage or problems arising from the use of this software.

## License

- **Plugin source code**: MIT License ([LICENSE](LICENSE), Copyright (c) 2026 🈂️行)
- **Embedded fonts**: SIL Open Font License 1.1 (`Resources/Fonts/Audiowide-OFL.txt`, `Resources/Fonts/ShareTechMono-OFL.txt`)
- **JUCE 8**: Subject to the [JUCE license terms](https://juce.com/juce-8-licence/). JUCE 8 is available under AGPLv3 or a commercial license. Distributing a VST3 binary linked against JUCE 8 is subject to the AGPLv3 conditions (currently distributed under AGPLv3).

This section is a wording clarification, not legal advice. Refer to the original text of each license.
