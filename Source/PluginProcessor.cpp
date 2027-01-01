#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "StrictParse.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
inline void computeEqualPowerPan(float panPercent, float& gL, float& gR) noexcept
{
    constexpr float kHalfPi = 1.5707963267948966f;
    const float clamped = std::clamp(panPercent, -100.0f, 100.0f);
    const float theta   = ((clamped + 100.0f) * 0.005f) * kHalfPi;
    gL = std::cos(theta);
    gR = std::sin(theta);
}

// Audit fix 2026-12-22 (P1): repairs a restored A/B slot tree the
// same way setStateInformation() repairs the main state. Every
// declared parameter must be present with a finite value, otherwise
// it is reset to its declared default, so a later toggleAB() ->
// replaceState(slot) cannot leak a stale value from the reused
// instance into a parameter the saved slot predates. Since the
// 2026-12-23 fix (P1-3) the same function also repairs the main state
// tree before replaceState(), so the repair logic lives in one place.
void sanitizeSlotStateTree(juce::AudioProcessor& proc, juce::ValueTree& slot)
{
    if (!slot.isValid())
        return;

    // Strip nested slot holders and state-level metadata that must not live
    // inside a parameter ValueTree.
    for (auto nested = slot.getChildWithName("ABSlotOther"); nested.isValid();
         nested = slot.getChildWithName("ABSlotOther"))
        slot.removeChild(nested, nullptr);
    slot.removeProperty("schemaVersion", nullptr);
    slot.removeProperty("abActiveSlot", nullptr);

    for (auto* param : proc.getParameters())
    {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(param);
        if (ranged == nullptr)
            continue;

        const auto id = ranged->getParameterID();
        const auto& range = ranged->getNormalisableRange();
        const double defPlain = static_cast<double>(ranged->convertFrom0to1(ranged->getDefaultValue()));

        juce::ValueTree child;
        for (int i = slot.getNumChildren() - 1; i >= 0; --i)
        {
            auto c = slot.getChild(i);
            if (c.hasType("PARAM") && c.getProperty("id").toString() == id)
            {
                if (!child.isValid())
                    child = c;
                else
                    slot.removeChild(i, nullptr); // remove duplicate PARAM node
            }
        }

        if (!child.isValid())
        {
            juce::ValueTree p("PARAM");
            p.setProperty("id", id, nullptr);
            p.setProperty("value", defPlain, nullptr);
            slot.addChild(p, -1, nullptr);
        }
        else
        {
            const auto prop = child.getProperty("value");
            double v = defPlain;
            bool valid = false;
            if (prop.isDouble() || prop.isInt() || prop.isInt64())
            {
                v = static_cast<double>(prop);
                valid = std::isfinite(v);
            }
            else if (prop.isString())
            {
                if (auto parsed = sdtune::tryParseDouble(prop.toString().toStdString()))
                {
                    v = *parsed;
                    valid = std::isfinite(v);
                }
            }
            if (!valid)
                child.setProperty("value", defPlain, nullptr);
            else
                child.setProperty("value", static_cast<double>(range.snapToLegalValue(static_cast<float>(
                                               std::clamp(v, static_cast<double>(range.start),
                                                          static_cast<double>(range.end))))),
                                  nullptr);
        }
    }
}
} // namespace

SDTuneAudioProcessor::SDTuneAudioProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "Parameters", createParameterLayout())
{
    inputRingL.assign(sdtune::PitchDetector::kInputRingSize, 0.0f);
    inputRingR.assign(sdtune::PitchDetector::kInputRingSize, 0.0f);

    tuneSpeedParam        = apvts.getRawParameterValue("tune_speed");
    nuanceParam           = apvts.getRawParameterValue("nuance");
    amountParam           = apvts.getRawParameterValue("amount");
    calibParam            = apvts.getRawParameterValue("calib");
    tuneScaleParam        = apvts.getRawParameterValue("tune_scale");
    tuneMidiParam         = apvts.getRawParameterValue("tune_midi");
    tuneChordParam        = apvts.getRawParameterValue("tune_chord");

    for (size_t i = 0; i < 12; ++i)
        scaleNoteParams[i] = apvts.getRawParameterValue(sdtune::kScaleParamIds[i]);

    masterVolParam        = apvts.getRawParameterValue("master_vol");
    bypLevelParam         = apvts.getRawParameterValue("byp_level");
    bypPanParam           = apvts.getRawParameterValue("byp_pan");
    t1LevelParam          = apvts.getRawParameterValue("t1_level");
    t1PanParam            = apvts.getRawParameterValue("t1_pan");
    t1TransParam          = apvts.getRawParameterValue("t1_trans");
    t1FineParam           = apvts.getRawParameterValue("t1_fine");
    t1ShiftParam          = apvts.getRawParameterValue("t1_shift");
    t1PresvParam          = apvts.getRawParameterValue("t1_presv");
    t2LevelParam          = apvts.getRawParameterValue("t2_level");
    t2PanParam            = apvts.getRawParameterValue("t2_pan");
    t2TransParam          = apvts.getRawParameterValue("t2_trans");
    t2FineParam           = apvts.getRawParameterValue("t2_fine");
    t2ShiftParam          = apvts.getRawParameterValue("t2_shift");
    t2PresvParam          = apvts.getRawParameterValue("t2_presv");

    // Audit fix 2026-12-22 (P0/P1/P2)
    scaleLockParam   = apvts.getRawParameterValue("scale_lock");
    humanizeParam    = apvts.getRawParameterValue("humanize");
    noteTransParam   = apvts.getRawParameterValue("note_trans");
    latencyModeParam = apvts.getRawParameterValue("latency_mode");
    t1DiatonicParam  = apvts.getRawParameterValue("t1_diatonic");
    t2DiatonicParam  = apvts.getRawParameterValue("t2_diatonic");
}

juce::AudioProcessorValueTreeState::ParameterLayout SDTuneAudioProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
    params.reserve(40);

    // 1..3 Correction curve
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("tune_speed", 1), "Tune Speed",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 85.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("nuance", 1), "Nuance",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 80.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("amount", 1), "Amount",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 100.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    // 4 Master Tuning Reference (smoothed 5.0 ms since the 2026-12-22
    // audit fix; was read immediately before that)
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("calib", 1), "Calib",
        juce::NormalisableRange<float>(430.0f, 450.0f, 0.1f), 440.0f,
        juce::AudioParameterFloatAttributes().withLabel("Hz")));

    // 5..7 Tune To Modes
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("tune_scale", 1), "To Scale", true));

    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("tune_midi", 1), "To MIDI", false));

    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("tune_chord", 1), "MIDI Chord", false));

    // 8..19 Allowed Scale Notes (12 pitch classes, default all ON)
    for (size_t i = 0; i < 12; ++i)
    {
        params.push_back(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID(sdtune::kScaleParamIds[i], 1),
            juce::String("Scale ") + sdtune::kNoteNames[i],
            true));
    }

    // 20 Master Vol
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("master_vol", 1), "Master Vol",
        juce::NormalisableRange<float>(-24.0f, 12.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")));

    // 21..22 Bypass
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("byp_level", 1), "Bypass Level",
        juce::NormalisableRange<float>(-60.0f, 6.0f, 0.1f), -60.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("byp_pan", 1), "Bypass Pan",
        juce::NormalisableRange<float>(-100.0f, 100.0f, 0.5f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    // 23..28 Tone 1
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("t1_level", 1), "Tone 1 Level",
        juce::NormalisableRange<float>(-60.0f, 6.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("t1_pan", 1), "Tone 1 Pan",
        juce::NormalisableRange<float>(-100.0f, 100.0f, 0.5f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    params.push_back(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID("t1_trans", 1), "Tone 1 Trans", -12, 12, 0,
        juce::AudioParameterIntAttributes().withLabel("st")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("t1_fine", 1), "Tone 1 Fine",
        juce::NormalisableRange<float>(-100.0f, 100.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("cent")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("t1_shift", 1), "Tone 1 Shift",
        juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("st")));

    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("t1_presv", 1), "Tone 1 Presv", true));

    // 29..34 Tone 2
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("t2_level", 1), "Tone 2 Level",
        juce::NormalisableRange<float>(-60.0f, 6.0f, 0.1f), -60.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("t2_pan", 1), "Tone 2 Pan",
        juce::NormalisableRange<float>(-100.0f, 100.0f, 0.5f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    params.push_back(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID("t2_trans", 1), "Tone 2 Trans", -12, 12, 0,
        juce::AudioParameterIntAttributes().withLabel("st")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("t2_fine", 1), "Tone 2 Fine",
        juce::NormalisableRange<float>(-100.0f, 100.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("cent")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("t2_shift", 1), "Tone 2 Shift",
        juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("st")));

    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("t2_presv", 1), "Tone 2 Presv", true));

    // 35 Key/Scale Lock (audit fix 2026-12-22, P0/P1): when ON
    // (default), applying a factory preset keeps the current 12-note
    // scale mask instead of overwriting it with chromatic. There is no
    // separate "key" parameter; the key/scale is defined only by the
    // 12 scale-note toggles.
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("scale_lock", 1), "Scale Lock", true));

    // 36 Humanize (audit fix 2026-12-22, P2): on a sustained target
    // note the correction relaxes back toward the raw input pitch
    // (0.5 s time constant, scaled by this amount). 0% = no
    // relaxation (pre-fix behaviour).
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("humanize", 1), "Humanize",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    // 37 Note Transition (audit fix 2026-12-22, P2): glide time
    // applied to the snapped target when the note changes, 0..200 ms.
    // 0% = no glide (pre-fix behaviour).
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("note_trans", 1), "Note Transition",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    // 38 Latency Mode (audit fix 2026-12-22, P2): 16 ms (default),
    // 8 ms, 4 ms. Marked non-automatable so host automation cannot
    // trigger a mid-playback DSP re-init and PDC shift.
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("latency_mode", 1), "Latency Mode",
        juce::StringArray { "16 ms", "8 ms", "4 ms" }, 0,
        juce::AudioParameterChoiceAttributes().withAutomatable(false)));

    // 39..40 Diatonic harmony mode toggles (false = semitone, true = scale degree)
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("t1_diatonic", 1), "Tone 1 Diatonic", false));
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("t2_diatonic", 1), "Tone 2 Diatonic", false));

    return { params.begin(), params.end() };
}

void SDTuneAudioProcessor::resetAllDsp(bool resetModules) noexcept
{
    std::fill(inputRingL.begin(), inputRingL.end(), 0.0f);
    std::fill(inputRingR.begin(), inputRingR.end(), 0.0f);

    if (resetModules)
    {
        dcBlocker.reset();
        pitchDetector.reset();
        targetResolver.reset();
        tone1Voice.reset();
        tone2Voice.reset();
        safetyLimiter.reset();
    }

    totalSamplesWritten       = 0;
    unvoicedSamples           = unvoicedResetThreshold;
    voicedBlend               = 0.0f;
    prevShouldResetPitchState = true;
    prevAllOutputsMuted       = false;
    pitchHopSubCounter        = 0;
    silentSampleCounter       = 0;

    activeNotes.fill(false);
    noteHistory.fill(0);
    noteHistoryCount = 0;
    midiChordMask.fill(false);
    // Fix 2026-12-30 (3-1): the sustain state is MIDI state too, so
    // a DSP reset clears it as well (the instruction only names
    // handleAsyncUpdate(), but resetAllDsp() clears every other MIDI
    // field above, and a reset that left a held pedal behind would
    // keep notes sounding after the reset).
    sustainPedalDown = false;
    sustainedNotes.fill(false);
    midiPitchBendSt = 0.0f;

    pitchFifo.reset();
}

void SDTuneAudioProcessor::prepareToPlay(double sampleRate, int /*samplesPerBlock*/)
{
    const double sr = (sampleRate > 0.0) ? sampleRate : 48000.0;
    currentSampleRate.store(sr, std::memory_order_relaxed);
    // Audit fix 2026-12-22 (P2): the latency follows the latency_mode
    // parameter (16 ms default, 8 / 4 ms low-latency modes).
    int mode = currentLatencyMode.load(std::memory_order_relaxed);
    if (latencyModeParam != nullptr)
        mode = juce::jlimit(0, 2, static_cast<int>(std::lround(latencyModeParam->load())));
    currentLatencyMode.store(mode, std::memory_order_relaxed);
    // Local name must not be `latencySamples`: it would shadow
    // juce::AudioProcessor::latencySamples (-Wshadow).
    const int newLatencySamples = latencySamplesForMode(mode, sr);
    currentLatencySamples.store(newLatencySamples, std::memory_order_relaxed);
    setLatencySamples(newLatencySamples);

    dcBlocker.prepare(sr);
    pitchDetector.prepare(sr, latencyMsForMode(mode));
    targetResolver.prepare(sr);
    // Both voices share one EpochTracker: they receive identical
    // (nRef, nWrite, bpfRing, f0Hz, voiced, shouldResetEpoch) inputs, so
    // the epoch peak search runs once per sample instead of twice.
    tone1Voice.setSharedEpochTracker(&epochTracker);
    tone2Voice.setSharedEpochTracker(&epochTracker);
    tone1Voice.prepare(sr, newLatencySamples);
    tone2Voice.prepare(sr, newLatencySamples);
    safetyLimiter.prepare(sr);

    unvoicedResetThreshold = std::max(1, static_cast<int>(std::round(sr * 0.050)));
    crossfadeStepPerSample = 1.0f / std::max(1.0f, static_cast<float>(std::round(sr * 0.003)));
    silentThresholdSamples = std::max(1, static_cast<int>(std::round(sr * 1.0)));

    constexpr double kSmoothSec = 0.005;
    tuneSpeedSmooth.reset(sr, kSmoothSec);
    nuanceSmooth.reset(sr, kSmoothSec);
    amountSmooth.reset(sr, kSmoothSec);
    calibSmooth.reset(sr, kSmoothSec);
    humanizeSmooth.reset(sr, kSmoothSec);
    noteTransSmooth.reset(sr, kSmoothSec);
    // Audit fix 2026-12-22 (P2): 3.0 ms ramps for the transpose steps.
    constexpr double kTransSmoothSec = 0.003;
    t1TransSmooth.reset(sr, kTransSmoothSec);
    t2TransSmooth.reset(sr, kTransSmoothSec);
    masterGainSmooth.reset(sr, kSmoothSec);
    bypGainSmooth.reset(sr, kSmoothSec);
    bypPanSmooth.reset(sr, kSmoothSec);
    t1GainSmooth.reset(sr, kSmoothSec);
    t1PanSmooth.reset(sr, kSmoothSec);
    t1FineSmooth.reset(sr, kSmoothSec);
    t1ShiftSmooth.reset(sr, kSmoothSec);
    t2GainSmooth.reset(sr, kSmoothSec);
    t2PanSmooth.reset(sr, kSmoothSec);
    t2FineSmooth.reset(sr, kSmoothSec);
    t2ShiftSmooth.reset(sr, kSmoothSec);

    tuneSpeedSmooth.setCurrentAndTargetValue(tuneSpeedParam->load());
    nuanceSmooth.setCurrentAndTargetValue(nuanceParam->load());
    amountSmooth.setCurrentAndTargetValue(amountParam->load());
    calibSmooth.setCurrentAndTargetValue(std::clamp(calibParam->load(), 430.0f, 450.0f));
    humanizeSmooth.setCurrentAndTargetValue(std::clamp(humanizeParam->load(), 0.0f, 100.0f));
    noteTransSmooth.setCurrentAndTargetValue(std::clamp(noteTransParam->load(), 0.0f, 100.0f));
    t1TransSmooth.setCurrentAndTargetValue(static_cast<float>(static_cast<int>(std::lround(t1TransParam->load()))));
    t2TransSmooth.setCurrentAndTargetValue(static_cast<float>(static_cast<int>(std::lround(t2TransParam->load()))));
    masterGainSmooth.setCurrentAndTargetValue(std::pow(10.0f, masterVolParam->load() * 0.05f));
    bypGainSmooth.setCurrentAndTargetValue(levelDbToLinear(bypLevelParam->load()));
    bypPanSmooth.setCurrentAndTargetValue(bypPanParam->load());
    t1GainSmooth.setCurrentAndTargetValue(levelDbToLinear(t1LevelParam->load()));
    t1PanSmooth.setCurrentAndTargetValue(t1PanParam->load());
    t1FineSmooth.setCurrentAndTargetValue(t1FineParam->load());
    t1ShiftSmooth.setCurrentAndTargetValue(t1ShiftParam->load());
    t2GainSmooth.setCurrentAndTargetValue(levelDbToLinear(t2LevelParam->load()));
    t2PanSmooth.setCurrentAndTargetValue(t2PanParam->load());
    t2FineSmooth.setCurrentAndTargetValue(t2FineParam->load());
    t2ShiftSmooth.setCurrentAndTargetValue(t2ShiftParam->load());

    // All DSP modules above already ran reset() inside prepare(); skip
    // resetting them a second time to avoid ~1.87 MB of redundant zeroing.
    resetAllDsp(false);
    isIdleSilentAtomic.store(false, std::memory_order_release);
}

// Fix 2026-12-23 (P0-1): a latency_mode change detected on the audio
// thread is applied here, on the message thread only. prepareToPlay()
// re-initialises the DSP (~1.87 MB of zeroing, including two
// PitchDetector resets) and calls setLatencySamples() and
// pitchFifo.reset(), none of which may run on the audio thread.
// suspendProcessing() waits for the current processBlock() to finish,
// so the re-init cannot race audio processing. The block that detected
// the change keeps processing at the old latency until this runs.
void SDTuneAudioProcessor::handleAsyncUpdate()
{
    const int mode = pendingLatencyMode.exchange(-1, std::memory_order_relaxed);
    if (mode < 0 || mode == currentLatencyMode.load(std::memory_order_relaxed))
        return;

    // Preserve currently held MIDI notes across the latency re-init so
    // switching latency_mode mid-phrase does not drop held notes.
    suspendProcessing(true);
    const auto savedActiveNotes = activeNotes;
    const auto savedNoteHistory = noteHistory;
    const int  savedHistoryCount = noteHistoryCount;
    const auto savedChordMask = midiChordMask;
    // Fix 2026-12-30 (3-1): the sustain state is preserved too;
    // prepareToPlay() -> resetAllDsp(false) clears it, so it is
    // restored here like the other MIDI state.
    const bool savedSustainPedalDown = sustainPedalDown;
    const auto savedSustainedNotes = sustainedNotes;
    prepareToPlay(currentSampleRate.load(std::memory_order_relaxed), 0);
    activeNotes = savedActiveNotes;
    noteHistory = savedNoteHistory;
    noteHistoryCount = savedHistoryCount;
    midiChordMask = savedChordMask;
    sustainPedalDown = savedSustainPedalDown;
    sustainedNotes = savedSustainedNotes;
    suspendProcessing(false);
}

void SDTuneAudioProcessor::releaseResources()
{
    resetAllDsp(true);
}

bool SDTuneAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto& mainIn  = layouts.getMainInputChannelSet();
    const auto& mainOut = layouts.getMainOutputChannelSet();

    if (mainOut != juce::AudioChannelSet::stereo())
        return false;

    return mainIn == juce::AudioChannelSet::stereo()
        || mainIn == juce::AudioChannelSet::mono();
}

void SDTuneAudioProcessor::rebuildChordMask() noexcept
{
    midiChordMask.fill(false);
    for (int n = 0; n < 128; ++n)
    {
        if (activeNotes[static_cast<size_t>(n)])
            midiChordMask[static_cast<size_t>(n % 12)] = true;
    }
}

void SDTuneAudioProcessor::consumeMidiMessages(juce::MidiBuffer& midiMessages) noexcept
{
    for (const auto metadata : midiMessages)
        handleMidiMessage(metadata.getMessage());
}

void SDTuneAudioProcessor::releaseMidiNote(int note, bool rebuildMask) noexcept
{
    const int clampedNote = std::clamp(note, 0, 127);
    activeNotes[static_cast<size_t>(clampedNote)] = false;

    for (int i = 0; i < noteHistoryCount; ++i)
    {
        if (noteHistory[static_cast<size_t>(i)] == static_cast<uint8_t>(clampedNote))
        {
            for (int j = i; j < noteHistoryCount - 1; ++j)
                noteHistory[static_cast<size_t>(j)] = noteHistory[static_cast<size_t>(j + 1)];
            --noteHistoryCount;
            break;
        }
    }
    if (rebuildMask)
        rebuildChordMask();
}

void SDTuneAudioProcessor::handleMidiMessage(const juce::MidiMessage& msg) noexcept
{
    if (msg.isAllNotesOff() || msg.isAllSoundOff())
    {
        activeNotes.fill(false);
        noteHistoryCount = 0;
        midiChordMask.fill(false);
        // Fix 2026-12-30 (3-1): All Notes/Sound Off also lifts the
        // pedal and forgets the notes it was holding.
        sustainPedalDown = false;
        sustainedNotes.fill(false);
        midiPitchBendSt = 0.0f;
        return;
    }

    // MIDI Pitch Wheel (+/- 2.0 semitones standard range)
    if (msg.isPitchWheel())
    {
        const int wheel = msg.getPitchWheelValue(); // 0..16383, center 8192
        midiPitchBendSt = (static_cast<float>(wheel - 8192) / 8192.0f) * 2.0f;
        return;
    }

    // Fix 2026-12-30 (3-1): sustain pedal (CC 64). The MIDI on/off
    // boundary is 64, as usual: >= 64 holds, < 64 releases.
    if (msg.isController() && msg.getControllerNumber() == 64)
    {
        if (msg.getControllerValue() >= 64)
        {
            sustainPedalDown = true;
        }
        else
        {
            sustainPedalDown = false;
            for (int n = 0; n < 128; ++n)
            {
                if (sustainedNotes[static_cast<size_t>(n)])
                {
                    sustainedNotes[static_cast<size_t>(n)] = false;
                    releaseMidiNote(n, false);
                }
            }
            rebuildChordMask();
        }
        return;
    }

    if (msg.isNoteOn())
    {
        const int note = std::clamp(msg.getNoteNumber(), 0, 127);
        activeNotes[static_cast<size_t>(note)] = true;
        // Fix 2026-12-30 (3-1): re-striking a sustained note makes it
        // a live note again, so it is no longer pedal-held.
        sustainedNotes[static_cast<size_t>(note)] = false;

        // Remove duplicate occurrence in ring stack
        for (int i = 0; i < noteHistoryCount; ++i)
        {
            if (noteHistory[static_cast<size_t>(i)] == static_cast<uint8_t>(note))
            {
                for (int j = i; j < noteHistoryCount - 1; ++j)
                    noteHistory[static_cast<size_t>(j)] = noteHistory[static_cast<size_t>(j + 1)];
                --noteHistoryCount;
                break;
            }
        }

        if (noteHistoryCount >= static_cast<int>(noteHistory.size()))
        {
            for (int j = 0; j < static_cast<int>(noteHistory.size()) - 1; ++j)
                noteHistory[static_cast<size_t>(j)] = noteHistory[static_cast<size_t>(j + 1)];
            noteHistoryCount = static_cast<int>(noteHistory.size()) - 1;
        }

        noteHistory[static_cast<size_t>(noteHistoryCount)] = static_cast<uint8_t>(note);
        ++noteHistoryCount;
        rebuildChordMask();
    }
    else if (msg.isNoteOff())
    {
        const int note = std::clamp(msg.getNoteNumber(), 0, 127);
        // Fix 2026-12-30 (3-1): while the pedal is down the note
        // stays active and is only recorded as pedal-held; it is
        // released when the pedal is lifted (see the CC 64 branch).
        if (sustainPedalDown)
        {
            sustainedNotes[static_cast<size_t>(note)] = true;
            return;
        }
        releaseMidiNote(note);
    }
}

void SDTuneAudioProcessor::updateSmoothedTargets(bool skipToTarget, int numSamples) noexcept
{
    tuneSpeedSmooth.setTargetValue(tuneSpeedParam->load());
    nuanceSmooth.setTargetValue(nuanceParam->load());
    amountSmooth.setTargetValue(amountParam->load());
    calibSmooth.setTargetValue(std::clamp(calibParam->load(), 430.0f, 450.0f));
    humanizeSmooth.setTargetValue(std::clamp(humanizeParam->load(), 0.0f, 100.0f));
    noteTransSmooth.setTargetValue(std::clamp(noteTransParam->load(), 0.0f, 100.0f));
    t1TransSmooth.setTargetValue(static_cast<float>(static_cast<int>(std::lround(t1TransParam->load()))));
    t2TransSmooth.setTargetValue(static_cast<float>(static_cast<int>(std::lround(t2TransParam->load()))));
    masterGainSmooth.setTargetValue(std::pow(10.0f, masterVolParam->load() * 0.05f));

    bypGainSmooth.setTargetValue(levelDbToLinear(bypLevelParam->load()));
    bypPanSmooth.setTargetValue(bypPanParam->load());
    t1GainSmooth.setTargetValue(levelDbToLinear(t1LevelParam->load()));
    t1PanSmooth.setTargetValue(t1PanParam->load());
    t1FineSmooth.setTargetValue(t1FineParam->load());
    t1ShiftSmooth.setTargetValue(t1ShiftParam->load());
    t2GainSmooth.setTargetValue(levelDbToLinear(t2LevelParam->load()));
    t2PanSmooth.setTargetValue(t2PanParam->load());
    t2FineSmooth.setTargetValue(t2FineParam->load());
    t2ShiftSmooth.setTargetValue(t2ShiftParam->load());

    if (skipToTarget)
    {
        tuneSpeedSmooth.skip(numSamples);
        nuanceSmooth.skip(numSamples);
        amountSmooth.skip(numSamples);
        calibSmooth.skip(numSamples);
        humanizeSmooth.skip(numSamples);
        noteTransSmooth.skip(numSamples);
        t1TransSmooth.skip(numSamples);
        t2TransSmooth.skip(numSamples);
        masterGainSmooth.skip(numSamples);
        bypGainSmooth.skip(numSamples);
        bypPanSmooth.skip(numSamples);
        t1GainSmooth.skip(numSamples);
        t1PanSmooth.skip(numSamples);
        t1FineSmooth.skip(numSamples);
        t1ShiftSmooth.skip(numSamples);
        t2GainSmooth.skip(numSamples);
        t2PanSmooth.skip(numSamples);
        t2FineSmooth.skip(numSamples);
        t2ShiftSmooth.skip(numSamples);
    }
}

void SDTuneAudioProcessor::updateIdleSilenceCounter(bool isPlaying, float inAbs, float outAbs) noexcept
{
    constexpr float kIdleSilenceAmp = 3.16227766e-5f; // -90.0 dBFS
    if (!isPlaying && inAbs <= kIdleSilenceAmp && outAbs <= kIdleSilenceAmp)
    {
        if (silentSampleCounter < silentThresholdSamples)
            ++silentSampleCounter;
    }
    else
    {
        silentSampleCounter = 0;
    }
}

void SDTuneAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples        = buffer.getNumSamples();
    const int numInputChannels  = getTotalNumInputChannels();
    const int numOutputChannels = getTotalNumOutputChannels();

    // Fix 2026-12-23 (P0-1): a latency_mode change only records the
    // pending mode here; the re-init is deferred to handleAsyncUpdate()
    // on the message thread (see above). The current block keeps the
    // old latency, so nRef stays consistent within the block.
    if (latencyModeParam != nullptr)
    {
        const int newMode = juce::jlimit(0, 2, static_cast<int>(std::lround(latencyModeParam->load())));
        // Fix 2026-12-30 (3-4): do not re-store / re-trigger a mode
        // that is already pending; the AsyncUpdater coalesces
        // repeated triggers anyway, but the guard keeps the pending
        // hand-off to one store per distinct mode.
        if (newMode != currentLatencyMode.load(std::memory_order_relaxed)
            && newMode != pendingLatencyMode.load(std::memory_order_relaxed))
        {
            pendingLatencyMode.store(newMode, std::memory_order_relaxed);
            triggerAsyncUpdate();
        }
    }

    // Snapshot the latency once per block (P1-3): the mode can only
    // change between blocks now, but the snapshot keeps nRef
    // consistent even if a message-thread prepareToPlay() lands
    // mid-block.
    const int blockLatencySamples = currentLatencySamples.load(std::memory_order_relaxed);

    // Process MIDI events cleanly even if buffer is empty
    if (numSamples == 0)
    {
        consumeMidiMessages(midiMessages);
        return;
    }

    if (numOutputChannels < 2 || numInputChannels < 1)
    {
        consumeMidiMessages(midiMessages);
        buffer.clear();
        return;
    }

    if (numInputChannels == 1)
        buffer.copyFrom(1, 0, buffer, 0, 0, numSamples);

    // Update smoothed targets once per block
    updateSmoothedTargets(false, numSamples);

    // Boolean parameter reads. Continuous parameters including calib,
    // humanize, note_trans (5.0 ms) and t1/t2_trans (3.0 ms) are
    // smoothed per sample in the loop below.
    const bool tuneScale = (tuneScaleParam->load() >= 0.5f);
    const bool tuneMidi  = (tuneMidiParam->load()  >= 0.5f);
    const bool tuneChord = (tuneChordParam->load() >= 0.5f);
    const bool t1Presv   = (t1PresvParam->load()   >= 0.5f);
    const bool t2Presv   = (t2PresvParam->load()   >= 0.5f);

    std::array<bool, 12> scaleMask {};
    for (size_t k = 0; k < 12; ++k)
        scaleMask[k] = (scaleNoteParams[k]->load() >= 0.5f);

    bool isPlaying = false;
    bool playHeadAvailable = false;
    if (auto* ph = getPlayHead())
    {
        if (const auto pos = ph->getPosition())
        {
            isPlaying = pos->getIsPlaying();
            playHeadAvailable = true;
        }
    }
    // Host transport state for the editor's REVIEW auto-entry (see
    // isHostPlaying()): a missing playhead counts as playing, so the
    // editor cannot mistake "no playhead" for a stopped transport.
    hostPlayingAtomic.store(playHeadAvailable ? isPlaying : true, std::memory_order_relaxed);

    float* chL = buffer.getWritePointer(0);
    float* chR = buffer.getWritePointer(1);

    auto midiIt  = midiMessages.cbegin();
    auto midiEnd = midiMessages.cend();


    const auto& bpfRing = pitchDetector.getBpfRing();
    sdtune::PitchPacket latestPkt = getLatestTelemetryPacket();

    for (int i = 0; i < numSamples; ++i)
    {
        while (midiIt != midiEnd && (*midiIt).samplePosition <= i)
        {
            handleMidiMessage((*midiIt).getMessage());
            ++midiIt;
        }

        float rawInL = chL[i];
        float rawInR = chR[i];

        // Non-finite input guard: a NaN/Inf sample would otherwise poison
        // the DcBlocker state and the PitchDetector biquad states, which
        // never recover on their own (the SafetyLimiter would then zero
        // every output sample permanently). Zero non-finite samples here,
        // before any stateful processing, as processBlockBypassed does.
        if (!std::isfinite(rawInL)) rawInL = 0.0f;
        if (!std::isfinite(rawInR)) rawInR = 0.0f;

        // Module 0: 5.0 Hz Input DC Blocker
        float dcL = rawInL;
        float dcR = rawInR;
        dcBlocker.processSample(dcL, dcR);

        // Push to streaming 2^15 input ring buffers @ n_write
        const int64_t nWrite = totalSamplesWritten;
        const int64_t nRef   = nWrite - static_cast<int64_t>(blockLatencySamples);
        const size_t  wSlot  = static_cast<size_t>(nWrite & sdtune::PitchDetector::kInputRingMask);

        inputRingL[wSlot] = dcL;
        inputRingR[wSlot] = dcR;

        // Advance smoothed parameters (moved before the detector: the
        // all-outputs-muted state must be known before YIN runs)
        const float curTuneSpeed  = tuneSpeedSmooth.getNextValue();
        const float curNuance     = nuanceSmooth.getNextValue();
        const float curAmount     = amountSmooth.getNextValue();
        const float curMasterGain = masterGainSmooth.getNextValue();
        // Audit fix 2026-12-22 (P2): calib (5.0 ms) and t1/t2_trans
        // (3.0 ms) are smoothed per sample; a step change now glides
        // instead of jumping in one sample (see PluginProcessor.h).
        const float curCalib      = calibSmooth.getNextValue();
        const float curHumanize   = humanizeSmooth.getNextValue();
        const float curNoteTrans  = noteTransSmooth.getNextValue();
        const float curT1Trans    = t1TransSmooth.getNextValue();
        const float curT2Trans    = t2TransSmooth.getNextValue();

        const float curBypGain    = bypGainSmooth.getNextValue();
        const float curBypPan     = bypPanSmooth.getNextValue();
        const float curT1Gain     = t1GainSmooth.getNextValue();
        const float curT1Pan      = t1PanSmooth.getNextValue();
        const float curT1Fine     = t1FineSmooth.getNextValue();
        const float curT1Shift    = t1ShiftSmooth.getNextValue();
        const float curT2Gain     = t2GainSmooth.getNextValue();
        const float curT2Pan      = t2PanSmooth.getNextValue();
        const float curT2Fine     = t2FineSmooth.getNextValue();
        const float curT2Shift    = t2ShiftSmooth.getNextValue();

        // M6: when every output (BYP/T1/T2) is at 0 and not smoothing, skip
        // the YIN analysis. pushSample keeps feeding the detector rings, so
        // detection resumes on fresh data as soon as any output is unmuted
        // (no ~30 ms re-acquisition delay).
        const bool allOutputsMuted = (curBypGain <= 0.0f && !bypGainSmooth.isSmoothing())
                                  && (curT1Gain <= 0.0f && !t1GainSmooth.isSmoothing())
                                  && (curT2Gain <= 0.0f && !t2GainSmooth.isSmoothing());
        pitchDetector.setAnalysisEnabled(!allOutputsMuted);
        // Fix 2026-12-23 (P0-2 (a)): on the rising edge of a full mute,
        // drop the last voiced result. Without this, lastResult stays
        // voiced while analysis is stopped, the 50 ms unvoiced reset
        // never progresses during the mute, and the epoch chain goes
        // stale (see PsolaVoice.h). Clearing here lets the reset run
        // during the mute so the resume starts from fresh pitch state.
        if (allOutputsMuted && !prevAllOutputsMuted)
            pitchDetector.clearLastResult();
        prevAllOutputsMuted = allOutputsMuted;

        // Module 1: Streaming YIN & 3-Metric Voicing Detector
        const float xMono = 0.5f * (dcL + dcR);
        const bool hopTriggered = pitchDetector.pushSample(xMono, nWrite);
        const auto& pitchRes = pitchDetector.getLastResult();

        // Centralized Unvoiced/Silence State Reset Manager (50.0 ms)
        if (!pitchRes.voiced)
        {
            if (unvoicedSamples < unvoicedResetThreshold)
                ++unvoicedSamples;
        }
        else
        {
            unvoicedSamples = 0;
        }

        const bool shouldResetPitchState = (unvoicedSamples >= unvoicedResetThreshold);
        const bool risingEdgeReset = shouldResetPitchState && !prevShouldResetPitchState;
        prevShouldResetPitchState = shouldResetPitchState;

        if (risingEdgeReset)
            pitchDetector.resetPitchHistory();

        // 3.0 ms smooth unvoiced crossfade envelope
        if (pitchRes.voiced)
            voicedBlend = std::min(1.0f, voicedBlend + crossfadeStepPerSample);
        else
            voicedBlend = std::max(0.0f, voicedBlend - crossfadeStepPerSample);

        const bool hasMidiNote    = (noteHistoryCount > 0);
        const int  latestMidiNote = hasMidiNote ? static_cast<int>(noteHistory[static_cast<size_t>(noteHistoryCount - 1)]) : 60;

        // Modules 2 & 3: Target Resolver & Vibrato/Trajectory Control
        const auto targetRes = targetResolver.processSample(
            pitchRes.f0Hz,
            pitchRes.voiced,
            shouldResetPitchState,
            curCalib,
            tuneScale,
            tuneMidi,
            tuneChord,
            scaleMask,
            midiChordMask,
            hasMidiNote,
            latestMidiNote,
            curTuneSpeed,
            curNuance,
            curAmount,
            curHumanize,
            curNoteTrans,
            midiPitchBendSt);

        // Push decimated PitchPacket every 4 YIN hops (4 * 2.0 ms = 8.0 ms)
        if (hopTriggered)
        {
            latestPkt.pitchInMidi     = targetRes.mIn;
            latestPkt.pitchTargetMidi = targetRes.mTarget;
            latestPkt.pitchCorrected  = targetRes.mCorrected;
            latestPkt.detuneCents     = (targetRes.mIn - targetRes.mTarget) * 100.0f;
            latestPkt.voiced          = pitchRes.voiced ? 1 : 0;
            latestPkt.tuneMode        = targetRes.tuneMode;
            latestPkt.padding         = 0;

            if (pitchHopSubCounter == 0)
                pitchFifo.push(latestPkt);
            pitchHopSubCounter = (pitchHopSubCounter + 1) & 3;
        }

        // PDC-aligned dry reference sample @ n_ref
        const size_t rSlot   = static_cast<size_t>(nRef & sdtune::PitchDetector::kInputRingMask);
        const float  dryRefL = inputRingL[rSlot];
        const float  dryRefR = inputRingR[rSlot];

        // Module 4A & 4B: Dual TD-PSOLA Engines sharing base m_corrected
        const bool skipT1 = (curT1Gain <= 0.0f && !t1GainSmooth.isSmoothing());
        const bool skipT2 = (curT2Gain <= 0.0f && !t2GainSmooth.isSmoothing());
        const bool allowNewGrains = pitchRes.voiced || (voicedBlend > 1.0e-4f);

        const bool t1Diatonic = (t1DiatonicParam != nullptr) && (t1DiatonicParam->load() >= 0.5f);
        const bool t2Diatonic = (t2DiatonicParam != nullptr) && (t2DiatonicParam->load() >= 0.5f);
        const float t1TargetMidi = (t1Diatonic
            ? sdtune::TargetResolver::transposeDiatonic(targetRes.mCorrected, static_cast<int>(std::lround(curT1Trans)), scaleMask)
            : (targetRes.mCorrected + curT1Trans)) + curT1Fine * 0.01f;
        const float t2TargetMidi = (t2Diatonic
            ? sdtune::TargetResolver::transposeDiatonic(targetRes.mCorrected, static_cast<int>(std::lround(curT2Trans)), scaleMask)
            : (targetRes.mCorrected + curT2Trans)) + curT2Fine * 0.01f;

        float t1SynthL = 0.0f, t1SynthR = 0.0f;
        tone1Voice.processSample(
            nRef, nWrite, bpfRing, inputRingL, inputRingR,
            pitchRes.f0Hz, pitchRes.voiced, shouldResetPitchState,
            t1TargetMidi,
            curCalib, curT1Shift, t1Presv, skipT1, allowNewGrains,
            t1SynthL, t1SynthR);

        float t2SynthL = 0.0f, t2SynthR = 0.0f;
        tone2Voice.processSample(
            nRef, nWrite, bpfRing, inputRingL, inputRingR,
            pitchRes.f0Hz, pitchRes.voiced, shouldResetPitchState,
            t2TargetMidi,
            curCalib, curT2Shift, t2Presv, skipT2, allowNewGrains,
            t2SynthL, t2SynthR);

        // Unvoiced 3.0 ms protection: Tone 1 crossfades to clean dry @ n_ref; Tone 2 mutes to 0.0f
        const float t1OutL = dryRefL * (1.0f - voicedBlend) + t1SynthL * voicedBlend;
        const float t1OutR = dryRefR * (1.0f - voicedBlend) + t1SynthR * voicedBlend;
        const float t2OutL = t2SynthL * voicedBlend;
        const float t2OutR = t2SynthR * voicedBlend;

        // Equal-power stereo pan & summing.
        // M3: the pan gains are pure functions of the pan value; while the
        // pan is unchanged (e.g. when the smoother has settled) the cached
        // gains are reused instead of recomputing cos/sin per sample.
        float bypPanL = 0.0f, bypPanR = 0.0f;
        float t1PanL  = 0.0f, t1PanR  = 0.0f;
        float t2PanL  = 0.0f, t2PanR  = 0.0f;
        if (curBypPan == cachedBypPan) { bypPanL = cachedBypPanL; bypPanR = cachedBypPanR; }
        else { computeEqualPowerPan(curBypPan, bypPanL, bypPanR); cachedBypPan = curBypPan; cachedBypPanL = bypPanL; cachedBypPanR = bypPanR; }
        if (curT1Pan == cachedT1Pan) { t1PanL = cachedT1PanL; t1PanR = cachedT1PanR; }
        else { computeEqualPowerPan(curT1Pan, t1PanL, t1PanR); cachedT1Pan = curT1Pan; cachedT1PanL = t1PanL; cachedT1PanR = t1PanR; }
        if (curT2Pan == cachedT2Pan) { t2PanL = cachedT2PanL; t2PanR = cachedT2PanR; }
        else { computeEqualPowerPan(curT2Pan, t2PanL, t2PanR); cachedT2Pan = curT2Pan; cachedT2PanL = t2PanL; cachedT2PanR = t2PanR; }

        float mixL = dryRefL * curBypGain * bypPanL
                   + t1OutL  * curT1Gain  * t1PanL
                   + t2OutL  * curT2Gain  * t2PanL;

        float mixR = dryRefR * curBypGain * bypPanR
                   + t1OutR  * curT1Gain  * t1PanR
                   + t2OutR  * curT2Gain  * t2PanR;

        mixL *= curMasterGain;
        mixR *= curMasterGain;

        // Module 5: Transparent Safety Limiter
        safetyLimiter.processSample(mixL, mixR);

        chL[i] = mixL;
        chR[i] = mixR;

        ++totalSamplesWritten;

        // Idle silence counter (< -90 dBFS while stopped for 1.0 s)
        const float inAbs  = std::max(std::abs(rawInL), std::abs(rawInR));
        const float outAbs = std::max(std::abs(mixL),   std::abs(mixR));
        updateIdleSilenceCounter(isPlaying, inAbs, outAbs);
    }

    // Consume any remaining trailing MIDI events past last sample
    while (midiIt != midiEnd)
    {
        handleMidiMessage((*midiIt).getMessage());
        ++midiIt;
    }

    teleInMidiAtomic.store(latestPkt.pitchInMidi, std::memory_order_relaxed);
    teleTargetMidiAtomic.store(latestPkt.pitchTargetMidi, std::memory_order_relaxed);
    teleCorrectedMidiAtomic.store(latestPkt.pitchCorrected, std::memory_order_relaxed);
    teleDetuneCentsAtomic.store(latestPkt.detuneCents, std::memory_order_relaxed);
    teleVoicedAtomic.store(static_cast<int>(latestPkt.voiced), std::memory_order_relaxed);
    teleTuneModeAtomic.store(static_cast<int>(latestPkt.tuneMode), std::memory_order_relaxed);
    // Fix 2026-12-23 (P2-b): publish the limiter GR once per block for
    // the indicator (getLimiterGrDb()); reading it does not touch the
    // limiter state.
    limiterGrDbAtomic.store(safetyLimiter.getCurrentGrDb(), std::memory_order_relaxed);

    isIdleSilentAtomic.store(silentSampleCounter >= silentThresholdSamples, std::memory_order_release);
}

// Host bypass: keep the 16.0 ms internal latency instead of passing the
// signal through undelayed. The input is written to the same ring buffers
// processBlock() uses, and the sample from nRef = totalSamplesWritten -
// currentLatencySamples is output, so the delay stays aligned when the
// host unbypasses.
//
// The detector chain stays warm while bypassed: the DC blocker and
// PitchDetector::pushSample() (with analysis disabled, the M6 pattern)
// keep running so rawMonoRing / hfMonoRing / bpfMonoRing / yinRing and
// yinWriteCount stay in sync with totalSamplesWritten. Without this,
// the first analysis frames after unbypass would read pre-bypass data
// at [nWrite - latency .. nWrite] and the YIN ring would splice
// pre-bypass and post-bypass audio, producing wrong pitch / clicks
// for roughly 16-32 ms. Pitch/epoch state is held in the reset state
// so the unbypass attack starts clean. No PSOLA or limiting runs here;
// the output is the delayed dry reference, exactly as in processBlock.
void SDTuneAudioProcessor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples        = buffer.getNumSamples();
    const int numInputChannels  = getTotalNumInputChannels();
    const int numOutputChannels = getTotalNumOutputChannels();

    // Fix 2026-12-23 (P0-1): same deferral as processBlock(): record
    // the pending mode; handleAsyncUpdate() applies it on the message
    // thread. Fix 2026-12-30 (3-4): same already-pending guard as
    // processBlock().
    if (latencyModeParam != nullptr)
    {
        const int newMode = juce::jlimit(0, 2, static_cast<int>(std::lround(latencyModeParam->load())));
        if (newMode != currentLatencyMode.load(std::memory_order_relaxed)
            && newMode != pendingLatencyMode.load(std::memory_order_relaxed))
        {
            pendingLatencyMode.store(newMode, std::memory_order_relaxed);
            triggerAsyncUpdate();
        }
    }

    if (numSamples == 0)
    {
        consumeMidiMessages(midiMessages);
        return;
    }

    if (numOutputChannels < 2 || numInputChannels < 1)
    {
        consumeMidiMessages(midiMessages);
        buffer.clear();
        return;
    }

    if (numInputChannels == 1)
        buffer.copyFrom(1, 0, buffer, 0, 0, numSamples);

    // Hold pitch/epoch state in the reset state for the whole bypass,
    // so unbypassing starts from a clean attack (the 50 ms unvoiced
    // reset in processBlock then behaves as after a long silence).
    unvoicedSamples           = unvoicedResetThreshold;
    voicedBlend               = 0.0f;
    prevShouldResetPitchState = true;
    pitchDetector.clearLastResult();
    pitchDetector.setAnalysisEnabled(false);
    targetResolver.reset();
    tone1Voice.resetEpochState();
    tone2Voice.resetEpochState();

    // Keep the smoothed parameters tracking their targets so unbypass
    // does not ramp from stale pre-bypass values.
    updateSmoothedTargets(true, numSamples);

    bool isPlaying = false;
    bool playHeadAvailable = false;
    if (auto* ph = getPlayHead())
    {
        if (const auto pos = ph->getPosition())
        {
            isPlaying = pos->getIsPlaying();
            playHeadAvailable = true;
        }
    }

    // Host transport state for the editor's REVIEW auto-entry (see
    // isHostPlaying()): a missing playhead counts as playing, so the
    // editor cannot mistake "no playhead" for a stopped transport.
    // Updated here as well as in processBlock(), so the state does
    // not go stale while bypassed.
    hostPlayingAtomic.store(playHeadAvailable ? isPlaying : true, std::memory_order_relaxed);

    // Clamped so the delay never goes negative; 768 before prepareToPlay.
    const int latency = std::max(0, currentLatencySamples.load(std::memory_order_relaxed));

    float* chL = buffer.getWritePointer(0);
    float* chR = buffer.getWritePointer(1);

    auto midiIt  = midiMessages.cbegin();
    auto midiEnd = midiMessages.cend();


    for (int i = 0; i < numSamples; ++i)
    {
        while (midiIt != midiEnd && (*midiIt).samplePosition <= i)
        {
            handleMidiMessage((*midiIt).getMessage());
            ++midiIt;
        }

        // Non-finite samples are zeroed, as the SafetyLimiter does in processBlock().
        float inL = chL[i];
        float inR = chR[i];
        if (!std::isfinite(inL)) inL = 0.0f;
        if (!std::isfinite(inR)) inR = 0.0f;

        const float rawInL = inL;
        const float rawInR = inR;

        // Module 0: 5.0 Hz Input DC Blocker (same as processBlock, so
        // the shared input rings hold the same signal in both paths)
        dcBlocker.processSample(inL, inR);

        const int64_t nWrite = totalSamplesWritten;
        const int64_t nRef   = nWrite - static_cast<int64_t>(latency);
        const size_t  wSlot  = static_cast<size_t>(nWrite & sdtune::PitchDetector::kInputRingMask);
        const size_t  rSlot  = static_cast<size_t>(nRef & sdtune::PitchDetector::kInputRingMask);

        inputRingL[wSlot] = inL;
        inputRingR[wSlot] = inR;

        // Keep the detector rings warm (analysis disabled: biquads and
        // decimation only, no YIN cost).
        const float xMono = 0.5f * (inL + inR);
        pitchDetector.pushSample(xMono, nWrite);

        chL[i] = inputRingL[rSlot];
        chR[i] = inputRingR[rSlot];

        ++totalSamplesWritten;

        // Idle silence counter, same rule as processBlock (input and
        // output below -90 dBFS while stopped for 1.0 s)
        const float inAbs  = std::max(std::abs(rawInL), std::abs(rawInR));
        const float outAbs = std::max(std::abs(chL[i]), std::abs(chR[i]));
        updateIdleSilenceCounter(isPlaying, inAbs, outAbs);
    }

    while (midiIt != midiEnd)
    {
        handleMidiMessage((*midiIt).getMessage());
        ++midiIt;
    }

    // Telemetry: clear every field while bypassed so no pre-bypass
    // pitch value survives in the packet (the UI gates on voiced, but
    // the packet itself stays consistent for tests and future use).
    teleInMidiAtomic.store(0.0f, std::memory_order_relaxed);
    teleTargetMidiAtomic.store(0.0f, std::memory_order_relaxed);
    teleCorrectedMidiAtomic.store(0.0f, std::memory_order_relaxed);
    teleDetuneCentsAtomic.store(0.0f, std::memory_order_relaxed);
    teleVoicedAtomic.store(0, std::memory_order_relaxed);
    teleTuneModeAtomic.store(0, std::memory_order_relaxed);
    // Fix 2026-12-23 (P2-b): the limiter does not run while bypassed,
    // so no stale GR value survives.
    limiterGrDbAtomic.store(0.0f, std::memory_order_relaxed);

    isIdleSilentAtomic.store(silentSampleCounter >= silentThresholdSamples, std::memory_order_release);
}

int SDTuneAudioProcessor::getNumPrograms()
{
    return sdtune::kNumFactoryPresets;
}

int SDTuneAudioProcessor::getCurrentProgram()
{
    return juce::jlimit(0, sdtune::kNumFactoryPresets - 1, currentProgramAtomic.load(std::memory_order_relaxed));
}

void SDTuneAudioProcessor::setCurrentProgram(int index)
{
    // Host-driven program change: plain notifications only, no change
    // gestures (see applyFactoryPresetFromUi).
    applyFactoryPreset(index, false);
}

void SDTuneAudioProcessor::applyFactoryPresetFromUi(int index)
{
    applyFactoryPreset(index, true);
}

void SDTuneAudioProcessor::applyFactoryPreset(int index, bool withGestures)
{
    const int idx = juce::jlimit(0, sdtune::kNumFactoryPresets - 1, index);
    currentProgramAtomic.store(idx, std::memory_order_relaxed);
    const auto& p = sdtune::kFactoryPresets[idx];

    // Audit fix 2026-12-22 (P0/P1): key/scale lock. When ON (the
    // default), a factory preset keeps the current 12-note scale mask
    // instead of overwriting it with the preset's chromatic mask, so
    // a Dorian (or other) scale survives a preset change. The lock
    // covers only the 12 scale-note toggles: the preset's tune-mode
    // switches (tune_scale / tune_midi / tune_chord) and all other
    // parameters are still applied. When OFF, the preset overwrites
    // the mask exactly as before this fix.
    const bool scaleLocked = (scaleLockParam != nullptr && scaleLockParam->load() >= 0.5f);

    std::vector<std::pair<juce::RangedAudioParameter*, float>> pending;
    pending.reserve(35);
    auto queueParam = [this, &pending](const char* id, float plainValue)
    {
        if (auto* param = apvts.getParameter(id))
            pending.emplace_back(param, param->convertTo0to1(plainValue));
    };

    queueParam("tune_speed", p.tuneSpeed);
    queueParam("nuance",     p.nuance);
    queueParam("amount",     p.amount);
    queueParam("calib",      p.calib);
    queueParam("humanize",   p.humanize);
    queueParam("note_trans", p.noteTrans);
    queueParam("tune_scale", p.tuneScale ? 1.0f : 0.0f);
    queueParam("tune_midi",  p.tuneMidi  ? 1.0f : 0.0f);
    queueParam("tune_chord", p.tuneChord ? 1.0f : 0.0f);

    if (!scaleLocked)
    {
        for (size_t k = 0; k < 12; ++k)
            queueParam(sdtune::kScaleParamIds[k], p.scaleMask[k] ? 1.0f : 0.0f);
    }

    queueParam("master_vol", p.masterVol);
    queueParam("byp_level",  p.bypLevel);
    queueParam("byp_pan",    p.bypPan);
    queueParam("t1_level",   p.t1Level);
    queueParam("t1_pan",     p.t1Pan);
    queueParam("t1_trans",   static_cast<float>(p.t1Trans));
    queueParam("t1_fine",    p.t1Fine);
    queueParam("t1_shift",   p.t1Shift);
    queueParam("t1_presv",   p.t1Presv ? 1.0f : 0.0f);
    queueParam("t2_level",   p.t2Level);
    queueParam("t2_pan",     p.t2Pan);
    queueParam("t2_trans",   static_cast<float>(p.t2Trans));
    queueParam("t2_fine",    p.t2Fine);
    queueParam("t2_shift",   p.t2Shift);
    queueParam("t2_presv",   p.t2Presv ? 1.0f : 0.0f);

    if (withGestures)
        for (auto& kv : pending)
            kv.first->beginChangeGesture();
    for (auto& kv : pending)
        kv.first->setValueNotifyingHost(kv.second);
    if (withGestures)
        for (auto& kv : pending)
            kv.first->endChangeGesture();
}

const juce::String SDTuneAudioProcessor::getProgramName(int index)
{
    if (index >= 0 && index < sdtune::kNumFactoryPresets)
        return sdtune::kFactoryPresets[index].name;
    return {};
}

void SDTuneAudioProcessor::applyScalePresetTransaction(int presetIndex, int rootIndex)
{
    const auto mask = sdtune::buildScaleMask(presetIndex, rootIndex);

    // Group all 12 pitch-class toggles into one gesture block so the
    // host records the scale change as a single Undo step.
    std::array<juce::RangedAudioParameter*, 12> scaleParams {};
    for (size_t k = 0; k < 12; ++k)
    {
        scaleParams[k] = apvts.getParameter(sdtune::kScaleParamIds[k]);
        if (scaleParams[k] != nullptr)
            scaleParams[k]->beginChangeGesture();
    }
    for (size_t k = 0; k < 12; ++k)
    {
        if (scaleParams[k] != nullptr)
            scaleParams[k]->setValueNotifyingHost(mask[k] ? 1.0f : 0.0f);
    }
    for (size_t k = 0; k < 12; ++k)
    {
        if (scaleParams[k] != nullptr)
            scaleParams[k]->endChangeGesture();
    }
}

void SDTuneAudioProcessor::toggleAB()
{
    auto cur = apvts.copyState();
    if (!otherSlotState.isValid())
    {
        otherSlotState = cur.createCopy();
        // Fix 2026-12-30 (3-4): the first toggle copies the current
        // slot into the other slot, so the other slot's program is
        // the current program.
        otherSlotProgram = currentProgramAtomic.load(std::memory_order_relaxed);
        slotBActive = true;
        return;
    }
    auto next = otherSlotState.createCopy();
    // Exclude latency_mode from A/B switching so comparing slots never
    // triggers a DSP re-init, dropout, or PDC shift.
    if (latencyModeParam != nullptr)
    {
        const double curLat = static_cast<double>(juce::jlimit(
            0, 2, static_cast<int>(std::lround(latencyModeParam->load()))));
        for (auto c : next)
        {
            if (c.hasType("PARAM") && c.getProperty("id").toString() == "latency_mode")
            {
                c.setProperty("value", curLat, nullptr);
                break;
            }
        }
    }
    // Fix 2026-12-30 (3-4): swap the program numbers together with
    // the states, so the displayed / remembered preset number follows
    // the slot that is now active.
    const int curProgram = currentProgramAtomic.load(std::memory_order_relaxed);
    const int otherProgram = otherSlotProgram;
    otherSlotState = cur.createCopy();
    otherSlotProgram = curProgram;
    apvts.replaceState(next);
    currentProgramAtomic.store(otherProgram, std::memory_order_relaxed);
    slotBActive = !slotBActive;
    updateHostDisplay(juce::AudioProcessor::ChangeDetails().withProgramChanged(true));
}

void SDTuneAudioProcessor::copyCurrentToOtherAB()
{
    otherSlotState = apvts.copyState().createCopy();
    // Fix 2026-12-30 (3-4): copying the current slot also copies its
    // program number to the other slot.
    otherSlotProgram = currentProgramAtomic.load(std::memory_order_relaxed);
}

juce::AudioProcessorEditor* SDTuneAudioProcessor::createEditor()
{
    return new SDTuneAudioProcessorEditor(*this);
}

void SDTuneAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    std::unique_ptr<juce::XmlElement> xml(state.createXml());
    if (xml != nullptr)
    {
        xml->setAttribute("currentProgram", currentProgramAtomic.load(std::memory_order_relaxed));
        // Audit fix 2026-12-22 (P1): schemaVersion 2 persists the A/B
        // slots (SD-Voice schemaVersion 2 pattern). The XML container
        // is kept instead of SD-Voice's ValueTree::writeToStream, so
        // v1 states keep loading through the same path and the
        // missing / non-finite parameter repair test keeps working
        // unchanged. SD-Tune stores only the *other* slot (the live
        // APVTS state is the active slot), while SD-Voice stores both
        // slots; the schemaVersion / slot-child / active-slot shape is
        // the same, and v1 states load with an empty other slot.
        xml->setAttribute("schemaVersion", 2);
        xml->setAttribute("abActiveSlot", slotBActive ? 1 : 0);
        // Fix 2026-12-30 (3-4): persist the other slot's program
        // number with the slot itself.
        xml->setAttribute("abOtherProgram", otherSlotProgram);
        if (otherSlotState.isValid())
        {
            std::unique_ptr<juce::XmlElement> slotXml(otherSlotState.createXml());
            if (slotXml != nullptr)
            {
                auto* holder = new juce::XmlElement("ABSlotOther");
                holder->addChildElement(slotXml.release());
                xml->addChildElement(holder);
            }
        }
        copyXmlToBinary(*xml, destData);
    }
}

void SDTuneAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName(apvts.state.getType()))
    {
        // uiTheme from old sessions is ignored (theme selection was removed);
        // it must not fail loading.
        const int progIdx = juce::jlimit(0, sdtune::kNumFactoryPresets - 1, xmlState->getIntAttribute("currentProgram", 0));
        currentProgramAtomic.store(progIdx, std::memory_order_relaxed);

        // Audit fix 2026-12-22 (P1): extract the A/B slot before
        // replaceState so the holder never becomes part of the live
        // APVTS state (SD-Voice strips its ABSlotA/B holders the same
        // way). v1 states have no ABSlotOther child: the other slot
        // stays empty and slot A is active, which is exactly the
        // pre-fix reset behaviour.
        juce::ValueTree restoredOtherSlot;
        // Strip every ABSlotOther holder (not just the first) so a
        // crafted state cannot leave one behind in apvts.state.
        while (auto* holder = xmlState->getChildByName("ABSlotOther"))
        {
            if (!restoredOtherSlot.isValid())
            {
                if (auto* slotEl = holder->getChildByName(apvts.state.getType()))
                {
                    juce::ValueTree slot = juce::ValueTree::fromXml(*slotEl);
                    if (slot.isValid() && slot.hasType(apvts.state.getType()))
                    {
                        sanitizeSlotStateTree(*this, slot);
                        restoredOtherSlot = slot;
                    }
                }
            }
            xmlState->removeChildElement(holder, true);
        }
        const bool restoredSlotBActive = xmlState->getBoolAttribute("abActiveSlot", false);

        // Fix 2026-12-23 (P1-3): repair the main state tree with the
        // same sanitizeSlotStateTree() used for the A/B slot, before
        // replaceState(). Missing parameters are added at their
        // declared default and non-finite values are replaced, so an
        // older session loaded into a reused instance cannot leak stale
        // values. The previous replaceState()-then-setValueNotifyingHost
        // repair is removed: state loading no longer emits host
        // parameter-change notifications for the repaired parameters,
        // and the repair logic lives in one place.
        juce::ValueTree mainTree = juce::ValueTree::fromXml(*xmlState);
        sanitizeSlotStateTree(*this, mainTree);
        apvts.replaceState(mainTree);

        // A/B slot state is restored from the saved state now. A state
        // that claims slot B is active but carries no stored other slot
        // (e.g. a hand-edited state) cannot swap anywhere, so it falls
        // back to slot A.
        otherSlotState = restoredOtherSlot;
        slotBActive = restoredSlotBActive && otherSlotState.isValid();
        // Fix 2026-12-30 (3-4): states saved before this fix have no
        // abOtherProgram attribute; they default to the current
        // program, which keeps old states loading exactly as before.
        otherSlotProgram = juce::jlimit(0, sdtune::kNumFactoryPresets - 1,
                                        xmlState->getIntAttribute("abOtherProgram", progIdx));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new SDTuneAudioProcessor();
}
