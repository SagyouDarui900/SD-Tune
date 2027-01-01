#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

#include "dsp/DcBlocker.h"
#include "dsp/FactoryPresets.h"
#include "dsp/PitchDetector.h"
#include "dsp/PsolaVoice.h"
#include "dsp/SafetyLimiter.h"
#include "dsp/ScalePresets.h"
#include "dsp/TargetResolver.h"

namespace sdtune
{

struct PitchPacket
{
    float    pitchInMidi     = 0.0f;  // Detected continuous MIDI note (m_in)
    float    pitchTargetMidi = 0.0f;  // Target MIDI note (m_target)
    float    pitchCorrected  = 0.0f;  // Corrected continuous MIDI note (m_corrected)
    float    detuneCents     = 0.0f;  // Cent deviation ((m_in - m_target) * 100.0f, + = sharp/up)
    uint8_t  voiced          = 0;     // 1: Voiced, 0: Unvoiced/Thru
    uint8_t  tuneMode        = 0;     // 0: Thru, 1: Scale, 2: MIDI, 3: MIDI Chord
    uint16_t padding         = 0;
};
static_assert(sizeof(PitchPacket) == 20, "PitchPacket size mismatch");

template <typename T, int Capacity>
class LockFreeFifo
{
public:
    void reset() noexcept
    {
        fifo.reset();
        buffer.fill({});
    }

    void push(const T& item) noexcept
    {
        const auto scope = fifo.write(1);
        if (scope.blockSize1 > 0)
            buffer[static_cast<size_t>(scope.startIndex1)] = item;
    }

    template <typename Callback>
    void drain(Callback&& onItem) noexcept
    {
        const int numReady = fifo.getNumReady();
        if (numReady <= 0)
            return;

        const auto scope = fifo.read(numReady);
        for (int i = 0; i < scope.blockSize1; ++i)
            onItem(buffer[static_cast<size_t>(scope.startIndex1 + i)]);
        for (int i = 0; i < scope.blockSize2; ++i)
            onItem(buffer[static_cast<size_t>(scope.startIndex2 + i)]);
    }

private:
    juce::AbstractFifo fifo { Capacity };
    std::array<T, Capacity> buffer {};
};

} // namespace sdtune

class SDTuneAudioProcessor : public juce::AudioProcessor,
                              private juce::AsyncUpdater
{
public:
    SDTuneAudioProcessor();
    ~SDTuneAudioProcessor() override = default;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override
    {
        const double sr = currentSampleRate.load(std::memory_order_relaxed);
        return static_cast<double>(currentLatencySamples.load(std::memory_order_relaxed))
             / ((sr > 0.0) ? sr : 48000.0);
    }

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    // UI-initiated factory preset application: same parameter writes as
    // setCurrentProgram(), but wrapped in change gestures so the host
    // records them as one user edit. Host-driven setCurrentProgram()
    // must not emit gestures (some DAWs would otherwise latch-record
    // 34 parameter touches on a program change / project load).
    void applyFactoryPresetFromUi(int index);
    const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState& getAPVTS() noexcept { return apvts; }
    sdtune::LockFreeFifo<sdtune::PitchPacket, 1024>& getPitchFifo() noexcept { return pitchFifo; }

    bool isIdleSilent() const noexcept { return isIdleSilentAtomic.load(std::memory_order_acquire); }
    int getLatencySamplesReported() const noexcept { return currentLatencySamples.load(std::memory_order_relaxed); }
    // Latency mode: 0 = 16 ms (default), 1 = 8 ms, 2 = 4 ms.
    // The value is the latency_mode parameter index.
    int getLatencyMode() const noexcept { return currentLatencyMode.load(std::memory_order_relaxed); }
    // Test hook (IntegrationTest only): applies a pending
    // latency_mode change synchronously on the calling thread.
    // Production code never calls this; in normal use the
    // AsyncUpdater delivers the change on the message thread.
    // handleAsyncUpdate() is private and the AsyncUpdater base is
    // private, so the test cannot drive the update itself.
    // Must run on the message thread: handleAsyncUpdate() calls
    // suspendProcessing(), which would deadlock if called from the
    // audio thread while processBlock() is running.
    void applyPendingLatencyModeNow()
    {
        JUCE_ASSERT_MESSAGE_THREAD;
        if (isUpdatePending())
            handleAsyncUpdate();
    }
    // Safety-limiter gain reduction in dB, sampled once per processBlock()
    // (0 while bypassed). DSP side only; the editor indicator is separate.
    float getLimiterGrDb() const noexcept { return limiterGrDbAtomic.load(std::memory_order_relaxed); }
    // Host transport state as seen by the last processBlock() call. True
    // when the playhead is unavailable: the editor's REVIEW auto-entry
    // must not treat a missing playhead as "stopped".
    bool isHostPlaying() const noexcept { return hostPlayingAtomic.load(std::memory_order_relaxed); }
    static double latencyMsForMode(int mode) noexcept
    {
        return (mode == 1) ? 8.0 : (mode == 2) ? 4.0 : 16.0;
    }
    static int latencySamplesForMode(int mode, double sampleRate) noexcept
    {
        return std::max(64, static_cast<int>(std::round(sampleRate * (latencyMsForMode(mode) * 0.001))));
    }

    sdtune::PitchPacket getLatestTelemetryPacket() const noexcept
    {
        sdtune::PitchPacket pkt;
        pkt.pitchInMidi     = teleInMidiAtomic.load(std::memory_order_relaxed);
        pkt.pitchTargetMidi = teleTargetMidiAtomic.load(std::memory_order_relaxed);
        pkt.pitchCorrected  = teleCorrectedMidiAtomic.load(std::memory_order_relaxed);
        pkt.detuneCents     = teleDetuneCentsAtomic.load(std::memory_order_relaxed);
        pkt.voiced          = static_cast<uint8_t>(teleVoicedAtomic.load(std::memory_order_relaxed));
        pkt.tuneMode        = static_cast<uint8_t>(teleTuneModeAtomic.load(std::memory_order_relaxed));
        return pkt;
    }

    void applyScalePresetTransaction(int presetIndex, int rootIndex);

    void toggleAB();
    void copyCurrentToOtherAB();
    bool isSlotBActive() const noexcept { return slotBActive; }

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

private:
    void resetAllDsp(bool resetModules = true) noexcept;
    void applyFactoryPreset(int index, bool withGestures);
    // Applies a pending latency_mode change on the message thread
    // (AsyncUpdater): suspends processing and re-runs prepareToPlay().
    // Never called from the audio thread.
    void handleAsyncUpdate() override;
    void handleMidiMessage(const juce::MidiMessage& msg) noexcept;
    // Applies every event in the buffer to the MIDI state. Used on the
    // early-return paths (empty block, unsupported bus layout) so note
    // on/off state cannot desynchronize from the host.
    void consumeMidiMessages(juce::MidiBuffer& midiMessages) noexcept;
    void rebuildChordMask() noexcept;
    // Fix 2026-12-30 (3-1): releases one note exactly as a Note Off
    // does (clears activeNotes, removes it from noteHistory, rebuilds
    // the chord mask unless rebuildMask is false). Used by
    // handleMidiMessage() for Note Off and for the notes a
    // sustain-pedal release flushes (one rebuild for the whole flush).
    void releaseMidiNote(int note, bool rebuildMask = true) noexcept;
    // Pushes the current parameter values into all smoothed targets.
    // With skipToTarget the smoothers are also fast-forwarded by
    // numSamples (host bypass: the values are not read per sample, and
    // unbypassing must not ramp from stale pre-bypass values).
    void updateSmoothedTargets(bool skipToTarget, int numSamples) noexcept;
    // Idle-silence counter shared by processBlock/processBlockBypassed:
    // counts up while stopped with input and output below -90 dBFS.
    void updateIdleSilenceCounter(bool isPlaying, float inAbs, float outAbs) noexcept;

    static float levelDbToLinear(float db) noexcept
    {
        return (db <= -59.9f) ? 0.0f : std::pow(10.0f, db * 0.05f);
    }

    juce::AudioProcessorValueTreeState apvts;

    // 38 APVTS raw pointers (lock-free audio-thread reads)
    std::atomic<float>* tuneSpeedParam = nullptr;
    std::atomic<float>* nuanceParam    = nullptr;
    std::atomic<float>* amountParam    = nullptr;
    // Audit fix 2026-12-22 (P2): calib, t1_trans and t2_trans are now
    // smoothed (5.0 ms / 3.0 ms) instead of read immediately. The old
    // immediate read made abrupt automation / preset jumps click: a
    // calib step moves m_in and the PSOLA target period at once, and a
    // t1/t2_trans step moves the voice target by whole semitones at
    // once. The ramps are short enough that steady-state tracking is
    // unchanged; only a step change now glides over a few ms instead
    // of jumping in one sample.
    std::atomic<float>* calibParam           = nullptr;
    std::atomic<float>* tuneScaleParam        = nullptr;
    std::atomic<float>* tuneMidiParam         = nullptr;
    std::atomic<float>* tuneChordParam        = nullptr;
    std::array<std::atomic<float>*, 12> scaleNoteParams {};
    std::atomic<float>* masterVolParam        = nullptr;

    // Audit fix 2026-12-22: key/scale lock (P0/P1), Humanize /
    // Note Transition and latency mode (P2).
    std::atomic<float>* scaleLockParam   = nullptr;
    std::atomic<float>* humanizeParam    = nullptr;
    std::atomic<float>* noteTransParam   = nullptr;
    std::atomic<float>* latencyModeParam = nullptr;

    std::atomic<float>* bypLevelParam         = nullptr;
    std::atomic<float>* bypPanParam           = nullptr;
    std::atomic<float>* t1LevelParam          = nullptr;
    std::atomic<float>* t1PanParam            = nullptr;
    std::atomic<float>* t1TransParam          = nullptr;
    std::atomic<float>* t1FineParam           = nullptr;
    std::atomic<float>* t1ShiftParam          = nullptr;
    std::atomic<float>* t1PresvParam          = nullptr;
    std::atomic<float>* t2LevelParam          = nullptr;
    std::atomic<float>* t2PanParam            = nullptr;
    std::atomic<float>* t2TransParam          = nullptr;
    std::atomic<float>* t2FineParam           = nullptr;
    std::atomic<float>* t2ShiftParam          = nullptr;
    std::atomic<float>* t2PresvParam          = nullptr;
    std::atomic<float>* t1DiatonicParam       = nullptr;
    std::atomic<float>* t2DiatonicParam       = nullptr;

    // 5.0 ms SmoothedValues for continuous parameters. Audit fix
    // 2026-12-22 (P2): calib joins this set (5.0 ms) and t1/t2_trans
    // get their own 3.0 ms ramps (see the calibParam comment above).
    juce::SmoothedValue<float> tuneSpeedSmooth;
    juce::SmoothedValue<float> nuanceSmooth;
    juce::SmoothedValue<float> amountSmooth;
    juce::SmoothedValue<float> calibSmooth;
    juce::SmoothedValue<float> humanizeSmooth;
    juce::SmoothedValue<float> noteTransSmooth;
    juce::SmoothedValue<float> t1TransSmooth;
    juce::SmoothedValue<float> t2TransSmooth;
    juce::SmoothedValue<float> masterGainSmooth;
    juce::SmoothedValue<float> bypGainSmooth;
    juce::SmoothedValue<float> bypPanSmooth;
    juce::SmoothedValue<float> t1GainSmooth;
    juce::SmoothedValue<float> t1PanSmooth;
    juce::SmoothedValue<float> t1FineSmooth;
    juce::SmoothedValue<float> t1ShiftSmooth;
    juce::SmoothedValue<float> t2GainSmooth;
    juce::SmoothedValue<float> t2PanSmooth;
    juce::SmoothedValue<float> t2FineSmooth;
    juce::SmoothedValue<float> t2ShiftSmooth;

    // Cached equal-power pan gains (M3): pure functions of the pan value;
    // reused while the pan value is unchanged (e.g. when not smoothing).
    // The sentinel 1000.0f is outside the clamped [-100, 100] pan range.
    float cachedBypPan = 1000.0f, cachedBypPanL = 0.7071f, cachedBypPanR = 0.7071f;
    float cachedT1Pan = 1000.0f, cachedT1PanL = 0.7071f, cachedT1PanR = 0.7071f;
    float cachedT2Pan = 1000.0f, cachedT2PanL = 0.7071f, cachedT2PanR = 0.7071f;

    // DSP modules & streaming ring buffers (pre-allocated)
    sdtune::DcBlocker      dcBlocker;
    sdtune::PitchDetector  pitchDetector;
    sdtune::TargetResolver targetResolver;
    sdtune::EpochTracker   epochTracker; // shared by tone1Voice / tone2Voice (set in prepareToPlay)
    sdtune::PsolaVoice     tone1Voice;
    sdtune::PsolaVoice     tone2Voice;
    sdtune::SafetyLimiter  safetyLimiter;

    std::vector<float> inputRingL;
    std::vector<float> inputRingR;

    // Audio-thread latency state. prepareToPlay() (message thread)
    // writes these; getTailLengthSeconds() can be called by the host
    // from any thread and processBlock() reads them, so all three are
    // atomic. processBlock() snapshots the latency once per block.
    std::atomic<double> currentSampleRate   { 48000.0 };
    std::atomic<int>    currentLatencySamples { 768 };
    // Audit fix 2026-12-22 (P2): latency mode, 0 = 16 ms (default),
    // 1 = 8 ms, 2 = 4 ms. prepareToPlay() derives
    // currentLatencySamples from this. A mode change during
    // processBlock() no longer re-runs prepareToPlay() on the audio
    // thread: it stores the new mode in pendingLatencyMode and defers
    // the re-init to handleAsyncUpdate() on the message thread (brief
    // dropout while suspended, host re-compensates to the new delay).
    std::atomic<int>    currentLatencyMode  { 0 };
    // Pending latency mode for the AsyncUpdater hand-off, or -1 when
    // no change is pending. Last-write-wins: rapid changes coalesce
    // into a single handleAsyncUpdate() applying the newest mode.
    std::atomic<int>    pendingLatencyMode  { -1 };
    int64_t totalSamplesWritten       = 0;

    // Centralized unvoiced/silence state machine (50.0 ms reset threshold + 3.0 ms crossfade)
    int   unvoicedSamples             = 0;
    int   unvoicedResetThreshold      = 2400; // 50 ms @ 48 kHz
    float voicedBlend                 = 0.0f;
    float crossfadeStepPerSample      = 1.0f / 144.0f; // 3.0 ms @ 48 kHz
    bool  prevShouldResetPitchState   = true;
    // Previous all-outputs-muted state, for the rising-edge
    // clearLastResult() in processBlock() (P0-2 (a)).
    bool  prevAllOutputsMuted         = false;

    // Zero-allocation MIDI state. noteHistory is sized for all 128
    // notes so holding more notes than the history could keep can never
    // evict a still-held note and desynchronize hasMidiNote from
    // activeNotes.
    std::array<bool, 128>    activeNotes {};
    std::array<uint8_t, 128> noteHistory {};
    int                      noteHistoryCount = 0;
    std::array<bool, 12>     midiChordMask {};
    // Fix 2026-12-30 (3-1): MIDI sustain pedal (CC 64) state. While
    // sustainPedalDown is true, a Note Off only records the note in
    // sustainedNotes; the note is released when the pedal is lifted.
    bool                     sustainPedalDown = false;
    std::array<bool, 128>    sustainedNotes {};
    float                    midiPitchBendSt = 0.0f;

    // SPSC Lock-Free FIFO (decimated to every 4 YIN hops = 8.0 ms)
    sdtune::LockFreeFifo<sdtune::PitchPacket, 1024> pitchFifo;
    int pitchHopSubCounter = 0;

    // Idle silence detection (-90 dBFS for 1.0 s while stopped)
    int               silentSampleCounter    = 0;
    int               silentThresholdSamples = 48000;
    std::atomic<bool> isIdleSilentAtomic { false };

    // Latest header telemetry atomics
    std::atomic<float> teleInMidiAtomic        { 0.0f };
    std::atomic<float> teleTargetMidiAtomic    { 0.0f };
    std::atomic<float> teleCorrectedMidiAtomic { 0.0f };
    std::atomic<float> teleDetuneCentsAtomic   { 0.0f };
    std::atomic<int>   teleVoicedAtomic        { 0 };
    std::atomic<int>   teleTuneModeAtomic      { 0 };
    // Safety-limiter gain reduction (dB), stored once per block (P2-b).
    std::atomic<float> limiterGrDbAtomic       { 0.0f };
    // Host transport state from the last processBlock() /
    // processBlockBypassed() call (see isHostPlaying()). Defaults to
    // playing: a missing playhead must not look like a stopped
    // transport, and before the first block there is no transport
    // information at all, so the conservative default also applies.
    std::atomic<bool>  hostPlayingAtomic       { true };

    // A/B slot comparison (no host automation notification on swap)
    juce::ValueTree otherSlotState;
    bool slotBActive = false;
    // Fix 2026-12-30 (3-4): the factory-preset program number of the
    // other A/B slot, swapped/copied together with its state and
    // persisted as the "abOtherProgram" state attribute.
    int otherSlotProgram = 0;

    std::atomic<int> currentProgramAtomic { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SDTuneAudioProcessor)
};
