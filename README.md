# SD-Tune — Pitch Correction & Dual Harmony VST3

[English](README.md) | [日本語](README.ja.md)

SD-Tune is a 64-bit **VST3** pitch-correction and dual-tone harmony plugin written in **C++20** and **JUCE 8**.  
It combines a classic intuitive workflow (12-note scale snap, MIDI absolute / chord tracking, KeroVee-inspired dual voice formant shifting) with a high-contrast Y2K / BMS-style vector UI, using modern streaming DSP for low-jitter, artifact-free pitch and formant processing.

---

## Features

- **Streaming YIN Pitch & 3-Metric Voicing Detector**
  - Decimated YIN autocorrelation (`D = 1` at `44.1/48 kHz`, `D = 2` at `88.2/96 kHz`, `D = 4` at `192 kHz`) with parabolic sub-sample interpolation and octave-continuity hysteresis (±12 st ± 80 cent).
  - Block-size-independent `2.0 ms` analysis hops over `65.0 Hz – 1400.0 Hz` (C2 – F6).
  - Unvoiced / sibilance protection using RMS (≥ −58.0 dBFS), CMNDF (≤ 0.30), 4 kHz+ energy ratio (≤ 0.55), and rate-normalized ZCR (≤ 0.35) — holds target pitch and crossfades Tone 1 to PDC-aligned dry audio over 3.0 ms while muting Tone 2.

- **Target Pitch & Decoupled Vibrato Control**
  - Priority chain: `To MIDI` (monophonic last-note stack) → `To MIDI + MIDI Chord` (pitch-class snap) → `To Scale` (12-note selector or Scale/Chord preset menu) → `Thru`.
  - Centralized 50 ms unvoiced reset snaps IIR states and analysis epochs simultaneously, eliminating initial pitch-bend artifacts while bridging short unvoiced consonants.
  - 6.0 Hz 1st-order LPF vibrato extraction (`Nuance`), nonlinear `Tune Speed` portamento (0 – 150 ms), and parallel `Amount` blend.

- **Dual Peak-Sync TD-PSOLA Engine**
  - Native-rate EPOCH tracking eliminates high-sample-rate quantization jitter.
  - Independent `Tone 1` and `Tone 2` voices share the corrected base trajectory, adding per-voice Transpose, Fine, Formant Shift, Presv, Level, and equal-power Pan.
  - 4-point cubic Catmull-Rom Hermite interpolation and normalized OLA keep formant clarity intact and level flat.

- **Fixed 16.0 ms PDC & Safety Limiter**
  - Fixed 16.0 ms lookahead (`706 / 768 / 1411 / 1536 / 3072` samples across 44.1 – 192 kHz) keeps Tone 1, Tone 2, and Bypass strictly phase/sample-synchronized.
  - Zero-latency 2-stage `SafetyLimiter` (−0.3 dBFS soft-knee IIR + 0.0 dBFS hard clamp).

- **UI & Real-Time Safety**
  - Lock-free zero-allocation audio processing (`juce::AbstractFifo` decimated `PitchPacket` at 8.0 ms intervals, fixed MIDI arrays).
  - Aspect-ratio-locked `840 × 460 px` Y2K vector UI with 4 switchable themes (Light/Dark × Orange/Cyan), auto-scrolling mini keyboard, 160-point pitch trajectory scope (1.28 s), and bidirectional detune meter (−50 c … +50 c).

---

## Factory Presets

| # | Name | Description |
|---|------|-------------|
| 1 | `INIT` | Balanced chromatic correction (Speed 85%, Nuance 80%, Amount 100%) |
| 2 | `KEROVEE HARD` | Classic hard-quantized robotic correction (Speed 100%, Nuance 100%) |
| 3 | `NATURAL VOCAL` | Smooth transparent correction preserving natural vibrato (Speed 45%, Nuance 30%, Amount 85%) |
| 4 | `OCTAVE DOUBLE` | Tone 1 main + Tone 2 −12 st formant-preserved octave layer (−6.0 dB) |
| 5 | `3RD HARMONY` | Panned main (−20%) and +4 st major-third harmony (+20%, +1.5 st formant shift) |
| 6 | `FORMANT SHIFT` | +5 st pitch + formant shift (Presv OFF) for vocal character transformation |

---

## Building & Testing (Windows x64)

### Requirements

| Tool | Version |
|------|---------|
| OS | Windows 10 / 11 (x64) |
| CMake | 3.22 or later |
| Visual Studio | 2022 (or Build Tools 2022) with Desktop C++ workload |
| C++ standard | C++20 |

### Steps

```powershell
# 1. Clone the repository with the JUCE submodule
git clone --recurse-submodules https://github.com/SagyouDarui900/SD_tune.git
cd SD_tune

# 2. Configure
cmake -S . -B build -G "Visual Studio 17 2022" -A x64

# 3. Build (Release)
cmake --build build --config Release -- /nr:false /m:1

# 4. Run tests
ctest --test-dir build -C Release --output-on-failure
```

> **Note:** `/nr:false /m:1` avoids the MSBuild node-reuse hang that can occur with Visual Studio 2022 Build Tools.

The built plugin is at:
```
build/SDTune_artefacts/Release/VST3/SD-Tune.vst3
```

### CI

GitHub Actions runs the full build & test suite on every push and pull request to `main`.  
See [`.github/workflows/ci.yml`](.github/workflows/ci.yml) for details.

---

## Project Structure

```
sd-tune-vst3/
├── CMakeLists.txt          # Top-level build script
├── Source/
│   ├── PluginProcessor.*   # Audio processor (APVTS, DSP, PDC, FIFO)
│   ├── PluginEditor.*      # GUI editor, resizable layout
│   ├── dsp/
│   │   ├── PitchDetector.h # YIN autocorrelation engine
│   │   ├── PsolaVoice.h    # Peak-sync TD-PSOLA voice
│   │   ├── TargetResolver.h# Target pitch priority chain
│   │   ├── SafetyLimiter.h # 2-stage output protection
│   │   ├── DcBlocker.h     # 1st-order HP DC filter
│   │   ├── FactoryPresets.h# 6 built-in presets
│   │   └── ScalePresets.h  # Scale / chord preset list
│   └── ui/
│       ├── PitchVisualizer.h  # Mini piano, pitch scope, detune meter
│       └── RetroLookAndFeel.h # Y2K vector LookAndFeel (4 themes)
├── Tests/
│   ├── PitchDetectorTest.cpp
│   ├── PsolaVoiceTest.cpp
│   ├── TargetResolverTest.cpp
│   └── IntegrationTest.cpp    # 6-group end-to-end test
├── Resources/
│   └── Fonts/              # Embedded OFL fonts
├── JUCE/                   # git submodule (JUCE 8)
├── LICENSE                 # MIT
└── .github/
    └── workflows/
        └── ci.yml
```

---

## Licenses

- **Plugin source code:** MIT License — see [LICENSE](LICENSE)
- **Embedded fonts** (`Encode Sans Expanded`, `Chakra Petch`): SIL Open Font License 1.1 — see `Resources/Fonts/OFL.txt` and `Resources/Fonts/ChakraPetch-OFL.txt`
- **JUCE 8:** subject to [JUCE licensing terms](https://juce.com/juce-8-licence/)
