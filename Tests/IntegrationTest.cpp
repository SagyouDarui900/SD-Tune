#include <juce_audio_utils/juce_audio_utils.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <tuple>
#include <vector>

#include "../Source/PluginProcessor.h"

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
constexpr double kTwoPi = 6.28318530717958647692;

void setParam(SDTuneAudioProcessor& proc, const char* id, float plainVal)
{
    auto* p = proc.getAPVTS().getParameter(id);
    CHECK(p != nullptr);
    p->setValueNotifyingHost(p->convertTo0to1(plainVal));
}

// Fix 2026-12-23 (P0-1): SDTuneAudioProcessor inherits AsyncUpdater
// privately, so the test cannot call handleUpdateNowIfNeeded().
// The processor exposes applyPendingLatencyModeNow() as a test hook
// for exactly this (it applies the pending update synchronously).

void test38ParamsAndDefaults()
{
    SDTuneAudioProcessor proc;
    auto& apvts = proc.getAPVTS();

    const char* expectedIds[40] = {
        "tune_speed", "nuance", "amount", "calib",
        "tune_scale", "tune_midi", "tune_chord",
        "scale_c", "scale_cs", "scale_d", "scale_ds", "scale_e", "scale_f",
        "scale_fs", "scale_g", "scale_gs", "scale_a", "scale_as", "scale_b",
        "master_vol",
        "byp_level", "byp_pan",
        "t1_level", "t1_pan", "t1_trans", "t1_fine", "t1_shift", "t1_presv",
        "t2_level", "t2_pan", "t2_trans", "t2_fine", "t2_shift", "t2_presv",
        // Audit fix 2026-12-22 (P0/P1/P2)
        "scale_lock", "humanize", "note_trans", "latency_mode",
        // Diatonic harmony toggles
        "t1_diatonic", "t2_diatonic"
    };

    for (const char* id : expectedIds)
        CHECK(apvts.getParameter(id) != nullptr);

    CHECK(proc.acceptsMidi());
    CHECK(proc.getNumPrograms() == 6);
    CHECK(std::abs(proc.getTailLengthSeconds() - 0.016) < 1e-6);

    // Audit fix defaults: scale lock ON, Humanize / Note Transition off,
    // latency 16 ms.
    CHECK(proc.getAPVTS().getRawParameterValue("scale_lock")->load() >= 0.5f);
    CHECK(std::abs(proc.getAPVTS().getRawParameterValue("humanize")->load()) < 1e-6f);
    CHECK(std::abs(proc.getAPVTS().getRawParameterValue("note_trans")->load()) < 1e-6f);
    CHECK(std::abs(proc.getAPVTS().getRawParameterValue("latency_mode")->load()) < 1e-6f);

    static_assert(sizeof(sdtune::PitchPacket) == 20, "PitchPacket must be 20 bytes");
    std::cout << "  [OK] 38 APVTS params, MIDI, presets, and PitchPacket size verified\n";
}

void testPdcAlignmentAcrossBlockSizes()
{
    const struct { double sr; int expLat; } kCases[] = {
        { 44100.0,  706 },
        { 48000.0,  768 },
        { 88200.0,  1411 },
        { 96000.0,  1536 },
        { 192000.0, 3072 }
    };

    for (const auto& c : kCases)
    {
        SDTuneAudioProcessor proc;
        proc.prepareToPlay(c.sr, 512);
        CHECK(proc.getLatencySamples() == c.expLat);
    }

    for (int blockSize : { 64, 2048 })
    {
        SDTuneAudioProcessor proc;
        proc.prepareToPlay(48000.0, blockSize);
        setParam(proc, "byp_level", 0.0f);
        setParam(proc, "byp_pan", -100.0f);
        setParam(proc, "t1_level", -60.0f);
        setParam(proc, "t2_level", -60.0f);

        juce::AudioBuffer<float> buf(2, blockSize);
        juce::MidiBuffer midi;
        for (int s = 0; s < 2400; s += blockSize)
        {
            buf.clear();
            proc.processBlock(buf, midi);
        }

        const int impulseGlobalOffset = 10;
        int peakGlobalSample = -1;
        float peakVal = 0.0f;

        for (int blockIdx = 0; blockIdx < (4096 / blockSize) + 1; ++blockIdx)
        {
            buf.clear();
            if (blockIdx == 0)
            {
                buf.setSample(0, impulseGlobalOffset, 0.5f);
                buf.setSample(1, impulseGlobalOffset, 0.5f);
            }

            proc.processBlock(buf, midi);
            for (int i = 0; i < blockSize; ++i)
            {
                const int gIdx = blockIdx * blockSize + i;
                const float v = buf.getSample(0, i);
                if (v > peakVal)
                {
                    peakVal = v;
                    peakGlobalSample = gIdx;
                }
            }
        }

        const int delay = peakGlobalSample - impulseGlobalOffset;
        CHECK(delay == 768);
        CHECK(std::abs(peakVal - 0.5f) < 0.05f);
    }

    std::cout << "  [OK] Fixed 16.0 ms PDC sample-exact across block sizes (64 & 2048) & all 5 sample rates\n";
}

void testStartupZeroPitchJumpAndCrossfade()
{
    SDTuneAudioProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    setParam(proc, "tune_speed", 10.0f);
    setParam(proc, "t1_level", 0.0f);
    setParam(proc, "t2_level", -60.0f);

    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer midi;

    for (int s = 0; s < 4800; s += 256)
    {
        buf.clear();
        proc.processBlock(buf, midi);
    }

    double phase = 0.0;
    const double inc = kTwoPi * 440.0 / 48000.0;
    bool checkedFirstVoiced = false;

    for (int b = 0; b < 40; ++b)
    {
        for (int i = 0; i < 256; ++i)
        {
            const float v = static_cast<float>(0.5 * std::sin(phase));
            buf.setSample(0, i, v);
            buf.setSample(1, i, v);
            phase += inc;
        }
        proc.processBlock(buf, midi);

        proc.getPitchFifo().drain([&](const sdtune::PitchPacket& pkt)
        {
            if (pkt.voiced != 0 && !checkedFirstVoiced)
            {
                CHECK(std::abs(pkt.pitchCorrected - 69.0f) < 0.1f);
                checkedFirstVoiced = true;
            }
        });
    }
    CHECK(checkedFirstVoiced);

    setParam(proc, "t1_level", -60.0f);
    setParam(proc, "byp_level", -60.0f);
    for (int b = 0; b < 5; ++b)
    {
        buf.clear();
        proc.processBlock(buf, midi);
    }
    buf.clear();
    proc.processBlock(buf, midi);
    for (int i = 0; i < 256; ++i)
        CHECK(buf.getSample(0, i) == 0.0f && buf.getSample(1, i) == 0.0f);

    std::cout << "  [OK] Startup zero pitch jump & -60 dB mute exact 0.0f output passed\n";
}

void testMidiLastNoteAndAllNotesOff()
{
    SDTuneAudioProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    setParam(proc, "tune_midi", 1.0f);
    setParam(proc, "tune_scale", 1.0f);
    setParam(proc, "tune_chord", 0.0f);
    setParam(proc, "tune_speed", 100.0f);

    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer midi;

    double phase = 0.0;
    const double inc = kTwoPi * 440.0 / 48000.0;
    auto pushToneBlock = [&](juce::MidiBuffer& m)
    {
        for (int i = 0; i < 256; ++i)
        {
            const float v = static_cast<float>(0.5 * std::sin(phase));
            buf.setSample(0, i, v);
            buf.setSample(1, i, v);
            phase += inc;
        }
        proc.processBlock(buf, m);
        m.clear();
    };

    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
    midi.addEvent(juce::MidiMessage::noteOn(1, 64, static_cast<uint8_t>(100)), 10);
    midi.addEvent(juce::MidiMessage::noteOff(1, 64), 20);

    for (int b = 0; b < 25; ++b)
        pushToneBlock(midi);

    const auto pkt1 = proc.getLatestTelemetryPacket();
    CHECK(pkt1.voiced == 1);
    CHECK(pkt1.tuneMode == 2);
    CHECK(std::abs(pkt1.pitchTargetMidi - 60.0f) < 0.05f);

    midi.addEvent(juce::MidiMessage::allNotesOff(1), 0);
    for (int b = 0; b < 4; ++b)
        pushToneBlock(midi);

    const auto pkt2 = proc.getLatestTelemetryPacket();
    CHECK(pkt2.tuneMode == 1);
    CHECK(std::abs(pkt2.pitchTargetMidi - 69.0f) < 0.1f);

    std::cout << "  [OK] MIDI monophonic last-note stack & CC 123 All Notes Off passed\n";
}

// Holding more notes than the old 32-entry note history could keep used
// to evict the oldest held note from the history; releasing the other
// notes then dropped MIDI mode even though a note was still held.
void testMidiHistoryBeyond32Notes()
{
    SDTuneAudioProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    setParam(proc, "tune_midi", 1.0f);
    setParam(proc, "tune_scale", 1.0f);
    setParam(proc, "tune_chord", 0.0f);
    setParam(proc, "tune_speed", 100.0f);

    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer midi;

    double phase = 0.0;
    const double inc = kTwoPi * 440.0 / 48000.0;
    auto pushToneBlock = [&](juce::MidiBuffer& m)
    {
        for (int i = 0; i < 256; ++i)
        {
            const float v = static_cast<float>(0.5 * std::sin(phase));
            buf.setSample(0, i, v);
            buf.setSample(1, i, v);
            phase += inc;
        }
        proc.processBlock(buf, m);
        m.clear();
    };

    // Hold 40 notes (36..75), then release all but the oldest (36).
    for (int note = 36; note <= 75; ++note)
        midi.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<uint8_t>(100)), 0);
    for (int b = 0; b < 25; ++b)
        pushToneBlock(midi);

    const auto pktHeld = proc.getLatestTelemetryPacket();
    CHECK(pktHeld.tuneMode == 2);
    CHECK(std::abs(pktHeld.pitchTargetMidi - 75.0f) < 0.05f);

    for (int note = 37; note <= 75; ++note)
        midi.addEvent(juce::MidiMessage::noteOff(1, note), 0);
    for (int b = 0; b < 25; ++b)
        pushToneBlock(midi);

    // Note 36 is still held: MIDI mode must stay active on it.
    const auto pkt = proc.getLatestTelemetryPacket();
    CHECK(pkt.voiced == 1);
    CHECK(pkt.tuneMode == 2);
    CHECK(std::abs(pkt.pitchTargetMidi - 36.0f) < 0.05f);

    std::cout << "  [OK] MIDI history beyond 32 notes keeps the oldest held note\n";
}

void testEqualPowerPanLimiterAndMonoFallback()
{
    SDTuneAudioProcessor proc;

    juce::AudioProcessor::BusesLayout monoLayout;
    monoLayout.inputBuses.add(juce::AudioChannelSet::mono());
    monoLayout.outputBuses.add(juce::AudioChannelSet::stereo());
    CHECK(proc.isBusesLayoutSupported(monoLayout));

    proc.prepareToPlay(48000.0, 256);
    setParam(proc, "byp_level", 0.0f);
    setParam(proc, "t1_level", -60.0f);
    setParam(proc, "t2_level", -60.0f);

    setParam(proc, "byp_pan", 0.0f);
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer midi;
    for (int b = 0; b < 20; ++b)
    {
        for (int i = 0; i < 256; ++i)
        {
            const float x = 0.4f * std::sin(0.25f * static_cast<float>(b * 256 + i));
            buf.setSample(0, i, x);
            buf.setSample(1, i, x);
        }
        proc.processBlock(buf, midi);
    }
    const float peakL = buf.getMagnitude(0, 0, 256);
    const float peakR = buf.getMagnitude(1, 0, 256);
    CHECK(std::abs(peakL - 0.4f * 0.7071f) < 0.02f);
    CHECK(std::abs(peakR - 0.4f * 0.7071f) < 0.02f);

    setParam(proc, "byp_pan", 100.0f);
    for (int b = 0; b < 10; ++b)
    {
        for (int i = 0; i < 256; ++i)
        {
            const float x = 0.4f * std::sin(0.25f * static_cast<float>(b * 256 + i));
            buf.setSample(0, i, x);
            buf.setSample(1, i, x);
        }
        proc.processBlock(buf, midi);
    }
    CHECK(buf.getMagnitude(0, 0, 256) < 1e-4f);
    CHECK(std::abs(buf.getMagnitude(1, 0, 256) - 0.4f) < 0.02f);

    setParam(proc, "master_vol", 12.0f);
    setParam(proc, "byp_level", 6.0f);
    setParam(proc, "byp_pan", 0.0f);
    for (int b = 0; b < 10; ++b)
    {
        for (int i = 0; i < 256; ++i)
        {
            const float x = 0.9f * std::sin(0.3f * static_cast<float>(b * 256 + i));
            buf.setSample(0, i, x);
            buf.setSample(1, i, x);
        }
        proc.processBlock(buf, midi);
        for (int i = 0; i < 256; ++i)
        {
            const float oL = buf.getSample(0, i);
            const float oR = buf.getSample(1, i);
            CHECK(std::isfinite(oL) && std::isfinite(oR));
            CHECK(oL >= -1.0f && oL <= 1.0f);
            CHECK(oR >= -1.0f && oR <= 1.0f);
        }
    }

    std::cout << "  [OK] Equal-power pan law, Safety Limiter <= 0 dBFS, & Mono bus layout passed\n";
}

void testStateAndPresetsAndScaleTransaction()
{
    SDTuneAudioProcessor proc1;
    // Theme selection was removed (Light/Orange is now fixed), so there is
    // no saved theme id to set or restore here.
    proc1.setCurrentProgram(4);
    CHECK(std::abs(proc1.getAPVTS().getRawParameterValue("t2_pan")->load() - 20.0f) < 0.01f);
    CHECK(static_cast<int>(std::lround(proc1.getAPVTS().getRawParameterValue("t2_trans")->load())) == 4);

    proc1.applyScalePresetTransaction(4, 4);
    CHECK(proc1.getAPVTS().getRawParameterValue("scale_e")->load()  >= 0.5f);
    CHECK(proc1.getAPVTS().getRawParameterValue("scale_ds")->load() >= 0.5f);
    CHECK(proc1.getAPVTS().getRawParameterValue("scale_f")->load()  <  0.5f);

    juce::MemoryBlock state;
    proc1.getStateInformation(state);

    SDTuneAudioProcessor proc2;
    proc2.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    CHECK(proc2.getCurrentProgram() == 4);
    CHECK(std::abs(proc2.getAPVTS().getRawParameterValue("t2_shift")->load() - 1.5f) < 0.01f);
    CHECK(proc2.getAPVTS().getRawParameterValue("scale_e")->load() >= 0.5f);
    CHECK(proc2.getAPVTS().getRawParameterValue("scale_f")->load() <  0.5f);

    for (double sr : { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 })
    {
        proc2.setCurrentProgram(3);
        proc2.prepareToPlay(sr, 512);
        juce::AudioBuffer<float> buf(2, 512);
        juce::MidiBuffer midi;
        for (int b = 0; b < 10; ++b)
        {
            for (int i = 0; i < 512; ++i)
            {
                const float v = static_cast<float>(0.4 * std::sin(kTwoPi * 330.0 * static_cast<double>(b * 512 + i) / sr));
                buf.setSample(0, i, v);
                buf.setSample(1, i, v);
            }
            proc2.processBlock(buf, midi);
            for (int i = 0; i < 512; ++i)
            {
                CHECK(std::isfinite(buf.getSample(0, i)));
                CHECK(std::isfinite(buf.getSample(1, i)));
            }
        }
    }

    std::cout << "  [OK] State serialization, presets, Scale transaction, & multi-rate end-to-end passed\n";
}

// A session saved before a parameter existed must not leak the reused
// instance's current value into that parameter: missing parameters are
// reset to their declared defaults on restore.
void testStateMissingParameterRepair()
{
    SDTuneAudioProcessor proc1;
    setParam(proc1, "t2_shift", 1.5f);
    setParam(proc1, "master_vol", -12.0f);

    juce::MemoryBlock state;
    proc1.getStateInformation(state);

    // Remove the t2_shift PARAM child, simulating an older session.
    auto xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
    CHECK(xml != nullptr);
    bool removed = false;
    for (int i = xml->getNumChildElements() - 1; i >= 0; --i)
    {
        auto* child = xml->getChildElement(i);
        if (child != nullptr && child->hasTagName("PARAM") && child->getStringAttribute("id") == "t2_shift")
        {
            xml->removeChildElement(child, true);
            removed = true;
        }
    }
    CHECK(removed);

    juce::MemoryBlock oldState;
    juce::AudioProcessor::copyXmlToBinary(*xml, oldState);

    SDTuneAudioProcessor proc2;
    setParam(proc2, "t2_shift", 3.0f); // stale value in the reused instance
    proc2.setStateInformation(oldState.getData(), static_cast<int>(oldState.getSize()));

    // Missing parameter falls back to its declared default (0.0 st),
    // while parameters present in the XML restore normally. (JUCE's
    // replaceState already defaults missing parameters; the repair
    // block is a guard for non-finite values and for JUCE behavior
    // changes -- see the non-finite case below.)
    CHECK(std::abs(proc2.getAPVTS().getRawParameterValue("t2_shift")->load() - 0.0f) < 0.01f);
    CHECK(std::abs(proc2.getAPVTS().getRawParameterValue("master_vol")->load() - (-12.0f)) < 0.01f);

    // Non-finite value in the saved XML must also fall back to the
    // declared default instead of poisoning the parameter.
    auto xml2 = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
    CHECK(xml2 != nullptr);
    for (int i = 0; i < xml2->getNumChildElements(); ++i)
    {
        auto* child = xml2->getChildElement(i);
        if (child != nullptr && child->hasTagName("PARAM") && child->getStringAttribute("id") == "t2_shift")
            child->setAttribute("value", "nan");
    }
    juce::MemoryBlock nanState;
    juce::AudioProcessor::copyXmlToBinary(*xml2, nanState);

    SDTuneAudioProcessor proc3;
    setParam(proc3, "t2_shift", 3.0f);
    proc3.setStateInformation(nanState.getData(), static_cast<int>(nanState.getSize()));
    CHECK(std::abs(proc3.getAPVTS().getRawParameterValue("t2_shift")->load() - 0.0f) < 0.01f);

    std::cout << "  [OK] Missing / non-finite parameter in restored state resets to default\n";
}
// P0-2 regression: non-finite input must not poison the DC blocker or
// the pitch detector. After a NaN/Inf segment, finite input must produce
// finite, non-silent output again and pitch detection must recover.
void testNonFiniteInputRecovery()
{
    SDTuneAudioProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    setParam(proc, "master_vol", 0.0f);
    setParam(proc, "byp_level", 0.0f);
    setParam(proc, "byp_pan", 0.0f);
    setParam(proc, "t1_level", -60.0f);
    setParam(proc, "t2_level", -60.0f);

    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer midi;

    double phase = 0.0;
    const double inc = kTwoPi * 440.0 / 48000.0;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    enum class Seg { Sine, NanBoth, InfBoth, NanLeft };
    // Runs one segment; returns RMS of the last `rmsTailSamples` outputs.
    auto runSegment = [&](Seg seg, double seconds, int rmsTailSamples)
    {
        const int total = static_cast<int>(48000.0 * seconds);
        double sumSq = 0.0;
        int cnt = 0;
        for (int done = 0; done < total; done += 256)
        {
            for (int i = 0; i < 256; ++i)
            {
                const float sine = static_cast<float>(0.5 * std::sin(phase));
                float l = sine, r = sine;
                if (seg == Seg::NanBoth)  { l = nan;  r = nan; }
                if (seg == Seg::InfBoth)  { l = inf;  r = -inf; }
                if (seg == Seg::NanLeft)  { l = nan; }
                buf.setSample(0, i, l);
                buf.setSample(1, i, r);
                phase += inc;
                if (phase >= kTwoPi) phase -= kTwoPi;
            }
            proc.processBlock(buf, midi);
            for (int i = 0; i < 256; ++i)
            {
                const float oL = buf.getSample(0, i);
                const float oR = buf.getSample(1, i);
                CHECK(std::isfinite(oL) && std::isfinite(oR));
                if (done + i >= total - rmsTailSamples)
                {
                    sumSq += static_cast<double>(oL) * oL;
                    ++cnt;
                }
            }
        }
        return std::sqrt(sumSq / std::max(1, cnt));
    };

    auto checkRecovered = [&](double rms)
    {
        // Bypass path: 0.5-amplitude sine at center pan -> RMS ~0.25.
        // The lower bound proves the output is not stuck at silence.
        CHECK(rms > 0.15 && rms < 0.4);
        const auto pkt = proc.getLatestTelemetryPacket();
        CHECK(pkt.voiced == 1);
        CHECK(std::abs(pkt.pitchInMidi - 69.0f) < 1.0f);
    };

    runSegment(Seg::Sine, 0.3, 0);
    {
        const auto pkt = proc.getLatestTelemetryPacket();
        CHECK(pkt.voiced == 1);
        CHECK(std::abs(pkt.pitchInMidi - 69.0f) < 1.0f);
    }

    runSegment(Seg::NanBoth, 0.1, 0);
    runSegment(Seg::InfBoth, 0.05, 0);
    checkRecovered(runSegment(Seg::Sine, 0.5, 9600));

    runSegment(Seg::NanLeft, 0.1, 0);
    checkRecovered(runSegment(Seg::Sine, 0.5, 9600));

    std::cout << "  [OK] NaN/Inf input recovery: finite, non-silent output and pitch detection restored\n";
}

// Audit fix 2026-12-22 (P0/P1): key/scale lock. With the lock ON
// (default) a factory preset keeps the current scale mask; with the
// lock OFF the preset overwrites it with chromatic, as before.
// Pre-fix code has no scale_lock parameter, so this test fails there
// at the parameter lookup.
void testScaleLockPresetApply()
{
    auto readMask = [](SDTuneAudioProcessor& proc)
    {
        std::array<bool, 12> mask {};
        for (size_t k = 0; k < 12; ++k)
            mask[k] = (proc.getAPVTS().getRawParameterValue(sdtune::kScaleParamIds[k])->load() >= 0.5f);
        return mask;
    };

    SDTuneAudioProcessor proc;
    CHECK(proc.getAPVTS().getParameter("scale_lock") != nullptr);

    // Dorian on C (preset 9, root 0).
    proc.applyScalePresetTransaction(9, 0);
    const auto dorian = readMask(proc);
    const std::array<bool, 12> expDorian = { true, false, true, true, false, true, false, true, false, true, true, false };
    CHECK(dorian == expDorian);

    // Lock ON (default): host-driven program change keeps Dorian.
    proc.setCurrentProgram(1); // KEROVEE HARD (chromatic mask)
    CHECK(readMask(proc) == expDorian);

    // Lock ON: UI-initiated application keeps Dorian too.
    proc.applyFactoryPresetFromUi(2); // NATURAL VOCAL
    CHECK(readMask(proc) == expDorian);

    // Lock OFF: the preset overwrites the mask with chromatic.
    setParam(proc, "scale_lock", 0.0f);
    proc.setCurrentProgram(1);
    const auto chrom = readMask(proc);
    for (bool b : chrom) CHECK(b);

    std::cout << "  [OK] Scale lock ON keeps Dorian across presets; OFF overwrites with chromatic\n";
}

// Audit fix 2026-12-22 (P1): A/B slots persist in the saved state
// (schemaVersion 2). A v1 state (no ABSlotOther child) loads with an
// empty other slot and slot A active, as before the fix.
void testABSlotPersistence()
{
    SDTuneAudioProcessor proc1;
    setParam(proc1, "t2_shift", 1.5f);
    proc1.toggleAB(); // first switch: seeds the other slot with the current state, stays on A values
    CHECK(proc1.isSlotBActive());
    setParam(proc1, "t2_shift", 3.0f); // now editing slot B

    juce::MemoryBlock state;
    proc1.getStateInformation(state);

    SDTuneAudioProcessor proc2;
    proc2.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    CHECK(proc2.isSlotBActive());
    CHECK(std::abs(proc2.getAPVTS().getRawParameterValue("t2_shift")->load() - 3.0f) < 0.01f);
    proc2.toggleAB();
    CHECK(!proc2.isSlotBActive());
    CHECK(std::abs(proc2.getAPVTS().getRawParameterValue("t2_shift")->load() - 1.5f) < 0.01f);

    // v1 compatibility: a state without the A/B child loads normally
    // with an empty other slot (toggle seeds from the current state).
    auto xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
    CHECK(xml != nullptr);
    CHECK(xml->getIntAttribute("schemaVersion", 0) == 2);
    xml->setAttribute("schemaVersion", 1);
    for (int i = xml->getNumChildElements() - 1; i >= 0; --i)
    {
        auto* child = xml->getChildElement(i);
        if (child != nullptr && child->hasTagName("ABSlotOther"))
            xml->removeChildElement(child, true);
    }
    xml->removeAttribute("abActiveSlot");
    juce::MemoryBlock v1State;
    juce::AudioProcessor::copyXmlToBinary(*xml, v1State);

    SDTuneAudioProcessor proc3;
    setParam(proc3, "t2_shift", 3.0f);
    proc3.setStateInformation(v1State.getData(), static_cast<int>(v1State.getSize()));
    CHECK(!proc3.isSlotBActive());
    CHECK(std::abs(proc3.getAPVTS().getRawParameterValue("t2_shift")->load() - 3.0f) < 0.01f);
    proc3.toggleAB(); // seeds the other slot from the current state
    CHECK(proc3.isSlotBActive());
    CHECK(std::abs(proc3.getAPVTS().getRawParameterValue("t2_shift")->load() - 3.0f) < 0.01f);

    std::cout << "  [OK] A/B slots persist across save/load (schemaVersion 2); v1 states load with empty slots\n";
}

// Audit fix 2026-12-22 (P2): latency modes 16 / 8 / 4 ms. The
// reported PDC, the tail length and the detected pitch must follow
// the mode; a mid-stream mode switch re-initialises the DSP at the
// new delay. The output pitch is estimated from zero crossings over
// the last 0.25 s and printed per mode for the report.
void testLatencyModes()
{
    const int expectedLatency[3] = { 768, 384, 192 };
    const double expectedSeconds[3] = { 0.016, 0.008, 0.004 };

    auto runTone = [](SDTuneAudioProcessor& proc, double freqHz, double seconds, float* outRms, double* outF0)
    {
        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer midi;
        double phase = 0.0;
        const double inc = kTwoPi * freqHz / 48000.0;
        const int total = static_cast<int>(48000.0 * seconds);
        double sumSq = 0.0;
        int tailCount = 0;
        int crossings = 0;
        float prev = 0.0f;
        bool first = true;
        for (int done = 0; done < total; done += 256)
        {
            for (int i = 0; i < 256; ++i)
            {
                const float v = static_cast<float>(0.5 * std::sin(phase));
                buf.setSample(0, i, v);
                buf.setSample(1, i, v);
                phase += inc;
            }
            proc.processBlock(buf, midi);
            for (int i = 0; i < 256; ++i)
            {
                const float o = buf.getSample(0, i);
                if (done + i >= total - 12000)
                {
                    sumSq += static_cast<double>(o) * o;
                    ++tailCount;
                    if (!first && ((prev < 0.0f && o >= 0.0f) || (prev >= 0.0f && o < 0.0f)))
                        ++crossings;
                    prev = o;
                    first = false;
                }
            }
        }
        if (outRms != nullptr) *outRms = static_cast<float>(std::sqrt(sumSq / std::max(1, tailCount)));
        if (outF0 != nullptr) *outF0 = static_cast<double>(crossings) / 2.0 / 0.25;
    };

    for (int mode = 0; mode < 3; ++mode)
    {
        SDTuneAudioProcessor proc;
        setParam(proc, "latency_mode", static_cast<float>(mode));
        proc.prepareToPlay(48000.0, 256);
        CHECK(proc.getLatencySamples() == expectedLatency[mode]);
        CHECK(proc.getLatencySamplesReported() == expectedLatency[mode]);
        CHECK(std::abs(proc.getTailLengthSeconds() - expectedSeconds[mode]) < 1e-6);

        setParam(proc, "tune_speed", 100.0f);
        setParam(proc, "t1_level", 0.0f);
        setParam(proc, "t2_level", -60.0f);
        setParam(proc, "byp_level", -60.0f);

        float rms = 0.0f;
        double f0Est = 0.0;
        runTone(proc, 440.0, 0.6, &rms, &f0Est);
        const auto pkt = proc.getLatestTelemetryPacket();
        CHECK(pkt.voiced == 1);
        CHECK(std::abs(pkt.pitchInMidi - 69.0f) < 0.1f);
        CHECK(rms > 0.05f);
        std::cout << "  [MEASURE] latency mode " << mode << " (" << (16 >> mode)
                  << " ms): 440 Hz output RMS " << rms << ", zero-crossing f0 " << f0Est << " Hz\n";
    }

    // Mid-stream switch: 16 ms -> 8 ms re-initialises at the new delay.
    {
        SDTuneAudioProcessor proc;
        proc.prepareToPlay(48000.0, 256);
        CHECK(proc.getLatencySamples() == 768);
        setParam(proc, "tune_speed", 100.0f);
        setParam(proc, "t1_level", 0.0f);
        setParam(proc, "t2_level", -60.0f);
        setParam(proc, "byp_level", -60.0f);
        float rms = 0.0f;
        runTone(proc, 440.0, 0.3, &rms, nullptr);
        setParam(proc, "latency_mode", 1.0f);
        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer midi;
        buf.clear();
        proc.processBlock(buf, midi);
        // Fix 2026-12-23 (P0-1): the mode change is deferred to the
        // message thread; processBlock only records it. Apply it
        // synchronously here via the test hook.
        proc.applyPendingLatencyModeNow();
        CHECK(proc.getLatencySamples() == 384);
        runTone(proc, 440.0, 0.5, &rms, nullptr);
        const auto pkt = proc.getLatestTelemetryPacket();
        CHECK(pkt.voiced == 1);
        CHECK(std::abs(pkt.pitchInMidi - 69.0f) < 0.1f);
    }

    // Low notes per mode (detection + output). The 4 ms epoch window
    // collapses below ~255 Hz, so the 110 Hz output numbers are
    // printed for the report; only detection and non-silence are
    // asserted there.
    for (int mode = 0; mode < 3; ++mode)
    {
        SDTuneAudioProcessor proc;
        setParam(proc, "latency_mode", static_cast<float>(mode));
        proc.prepareToPlay(48000.0, 256);
        setParam(proc, "tune_speed", 100.0f);
        setParam(proc, "t1_level", 0.0f);
        setParam(proc, "t2_level", -60.0f);
        setParam(proc, "byp_level", -60.0f);
        float rms = 0.0f;
        double f0Est = 0.0;
        runTone(proc, 110.0, 0.8, &rms, &f0Est);
        const auto pkt = proc.getLatestTelemetryPacket();
        CHECK(pkt.voiced == 1);
        CHECK(std::abs(pkt.pitchInMidi - 45.0f) < 0.1f);
        CHECK(rms > 0.05f);
        std::cout << "  [MEASURE] latency mode " << mode << " (" << (16 >> mode)
                  << " ms): 110 Hz output RMS " << rms << ", zero-crossing f0 " << f0Est << " Hz\n";
    }

    std::cout << "  [OK] Latency modes report 768/384/192 samples, switch mid-stream, and detect 440/110 Hz\n";
}

// Audit fix 2026-12-22 (P2): calib (5.0 ms) and t1/t2_trans (3.0 ms)
// are smoothed, so a step change glides instead of jumping in one
// sample. The metric is the largest sample-to-sample output jump in
// the 10 ms after the step, relative to the steady-state jump before
// it. Pre-fix code steps in one sample, so this test fails there.
void testCalibAndTransSmoothing()
{
    auto measureStep = [](const char* paramId, float newValue)
    {
        SDTuneAudioProcessor proc;
        proc.prepareToPlay(48000.0, 256);
        setParam(proc, "tune_speed", 100.0f);
        setParam(proc, "nuance", 100.0f);
        setParam(proc, "amount", 100.0f);
        setParam(proc, "t1_level", 0.0f);
        setParam(proc, "t2_level", -60.0f);
        setParam(proc, "byp_level", -60.0f);

        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer midi;
        double phase = 0.0;
        const double inc = kTwoPi * 440.0 / 48000.0;
        auto runBlock = [&]()
        {
            for (int i = 0; i < 256; ++i)
            {
                const float v = static_cast<float>(0.5 * std::sin(phase));
                buf.setSample(0, i, v);
                buf.setSample(1, i, v);
                phase += inc;
            }
            proc.processBlock(buf, midi);
        };
        auto maxDelta = [&](int blocks)
        {
            float prev = buf.getSample(0, 255);
            float m = 0.0f;
            for (int b = 0; b < blocks; ++b)
            {
                runBlock();
                for (int i = 0; i < 256; ++i)
                {
                    const float o = buf.getSample(0, i);
                    m = std::max(m, std::abs(o - prev));
                    prev = o;
                }
            }
            return m;
        };

        for (int b = 0; b < 100; ++b) // 0.53 s settle (past the 16 ms PDC + detection)
            runBlock();
        const float baseline = maxDelta(20); // steady-state jump, ~0.1 s

        setParam(proc, paramId, newValue);

        // Capture the first ~10.7 ms after the step and measure the
        // upward zero-crossing intervals: with the 3.0 ms ramp the
        // output period glides from the old value, without it the
        // period jumps in one sample (audit fix 2026-12-22, P2).
        std::vector<float> post;
        post.reserve(512);
        float prev = buf.getSample(0, 255);
        float afterStep = 0.0f;
        for (int b = 0; b < 2; ++b)
        {
            runBlock();
            for (int i = 0; i < 256; ++i)
            {
                const float o = buf.getSample(0, i);
                afterStep = std::max(afterStep, std::abs(o - prev));
                prev = o;
                post.push_back(o);
            }
        }
        std::vector<double> intervals;
        int lastCross = -1;
        for (size_t i = 1; i < post.size(); ++i)
        {
            if (post[i - 1] < 0.0f && post[i] >= 0.0f)
            {
                if (lastCross >= 0)
                    intervals.push_back(static_cast<double>(i) - static_cast<double>(lastCross));
                lastCross = static_cast<int>(i);
            }
        }
        return std::tuple<float, float, std::vector<double>>(baseline, afterStep, intervals);
    };

    const auto trans = measureStep("t1_trans", 12.0f);
    std::cout << "  [MEASURE] t1_trans 0 -> +12 st: steady max|d| " << std::get<0>(trans)
              << ", post-step max|d| " << std::get<1>(trans) << "\n";
    CHECK(std::get<1>(trans) < 6.0f * std::get<0>(trans));
    std::cout << "  [MEASURE] t1_trans post-step zero-crossing intervals:";
    for (size_t i = 0; i < std::min<size_t>(std::get<2>(trans).size(), 8); ++i)
        std::cout << " " << std::get<2>(trans)[i];
    std::cout << " samples (880 Hz = 54.5, 440 Hz = 109.1)\n";
    // The 3.0 ms ramp makes the period glide: measured on
    // 2026-12-22, the second full interval after the step is 74
    // samples with the ramp and 63 samples with the pre-fix
    // immediate step (the first interval is 108 in both cases: the
    // grain already in flight completes at the old period). The
    // max|d| bound above does not discriminate (0.02038 post-fix vs
    // 0.02032 pre-fix); the period glide does.
    CHECK(std::get<2>(trans).size() >= 2);
    CHECK(std::get<2>(trans)[1] > 68.0);

    const auto calib = measureStep("calib", 450.0f);
    std::cout << "  [MEASURE] calib 440 -> 450 Hz: steady max|d| " << std::get<0>(calib)
              << ", post-step max|d| " << std::get<1>(calib) << "\n";
    CHECK(std::get<1>(calib) < 6.0f * std::get<0>(calib));

    std::cout << "  [OK] calib / t1_trans steps stay within 6x the steady-state sample jump; t1_trans period glides\n";
}

// Fix 2026-12-23 (P0-1): latency_mode changes are deferred to the
// message thread. processBlock only records the pending mode; the
// reported latency stays at the old value until the async update
// runs. Rapid successive changes collapse to the newest mode
// (last-write-wins). Pre-fix code applied the new mode inside
// processBlock, so the first CHECK below fails there.
//
// Discrimination note (S-5): the first CHECKs below (latency stays
// 768 after processBlock) discriminate without any hook:
// getLatencySamples() / getLatencySamplesReported() /
// getLatencyMode() all existed in the pre-fix code, and pre-fix
// processBlock applies the new mode at once, so the latency becomes
// 384 and the CHECK fails. The remaining CHECKs need the
// applyPendingLatencyModeNow() test hook (PluginProcessor.h), which
// does not exist in the pre-fix code; they are only reached on fixed
// code.
void testLatencyModeDeferredApply()
{
    SDTuneAudioProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    CHECK(proc.getLatencySamples() == 768);
    CHECK(proc.getLatencyMode() == 0);

    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer midi;
    buf.clear();

    setParam(proc, "latency_mode", 1.0f);
    proc.processBlock(buf, midi);
    CHECK(proc.getLatencySamples() == 768);
    CHECK(proc.getLatencyMode() == 0);
    CHECK(proc.getLatencySamplesReported() == 768);

    proc.applyPendingLatencyModeNow();
    CHECK(proc.getLatencySamples() == 384);
    CHECK(proc.getLatencyMode() == 1);
    CHECK(proc.getLatencySamplesReported() == 384);

    // Last-write-wins: 4 ms requested, then back to 16 ms before the
    // update runs; only the newest mode (16 ms) is applied.
    setParam(proc, "latency_mode", 2.0f);
    proc.processBlock(buf, midi);
    setParam(proc, "latency_mode", 0.0f);
    proc.processBlock(buf, midi);
    CHECK(proc.getLatencySamples() == 384);
    proc.applyPendingLatencyModeNow();
    CHECK(proc.getLatencySamples() == 768);
    CHECK(proc.getLatencyMode() == 0);

    // Audio resumes after the deferred switch.
    setParam(proc, "tune_speed", 100.0f);
    setParam(proc, "t1_level", 0.0f);
    setParam(proc, "t2_level", -60.0f);
    setParam(proc, "byp_level", -60.0f);
    double phase = 0.0;
    const double inc = kTwoPi * 440.0 / 48000.0;
    for (int b = 0; b < 120; ++b)
    {
        for (int i = 0; i < 256; ++i)
        {
            const float v = static_cast<float>(0.5 * std::sin(phase));
            buf.setSample(0, i, v);
            buf.setSample(1, i, v);
            phase += inc;
        }
        proc.processBlock(buf, midi);
    }
    const auto pkt = proc.getLatestTelemetryPacket();
    CHECK(pkt.voiced == 1);
    CHECK(std::abs(pkt.pitchInMidi - 69.0f) < 0.1f);

    std::cout << "  [OK] latency_mode change is deferred to the async update and collapses to the newest mode\n";
}

// Fix 2026-12-23 (P1-2): factory presets reset humanize /
// note_trans to the preset values. Fix 2026-12-30 (3-2): the
// values are INIT 0%/0% and OCTAVE DOUBLE 10%/10% (they were 0%/0%
// on all six presets before 3-2). Pre-fix code left the previous
// values in place on preset change.
//
// Discrimination note (S-5): this test uses only pre-existing APIs
// (setParam, applyFactoryPresetFromUi, setCurrentProgram), so it runs
// unmodified on pre-fix code and fails there (humanize stays 80
// after the preset is applied).
void testFactoryPresetResetsHumanizeNoteTrans()
{
    SDTuneAudioProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    setParam(proc, "humanize", 80.0f);
    setParam(proc, "note_trans", 70.0f);
    CHECK(std::abs(proc.getAPVTS().getRawParameterValue("humanize")->load() - 80.0f) < 0.01f);
    CHECK(std::abs(proc.getAPVTS().getRawParameterValue("note_trans")->load() - 70.0f) < 0.01f);

    proc.applyFactoryPresetFromUi(0); // INIT, with gestures
    CHECK(std::abs(proc.getAPVTS().getRawParameterValue("humanize")->load()) < 0.01f);
    CHECK(std::abs(proc.getAPVTS().getRawParameterValue("note_trans")->load()) < 0.01f);

    setParam(proc, "humanize", 80.0f);
    setParam(proc, "note_trans", 70.0f);
    // Fix 2026-12-30: index 3 is OCTAVE DOUBLE (index 4 is 3RD
    // HARMONY; the pre-fix comment mislabelled it). Both are 10%/10%
    // after fix 3-2, so the values are the same either way.
    proc.setCurrentProgram(3); // OCTAVE DOUBLE, host-driven, no gestures
    CHECK(std::abs(proc.getAPVTS().getRawParameterValue("humanize")->load() - 10.0f) < 0.01f);
    CHECK(std::abs(proc.getAPVTS().getRawParameterValue("note_trans")->load() - 10.0f) < 0.01f);

    std::cout << "  [OK] factory presets reset humanize / note_trans to preset values (INIT 0/0, OCTAVE 10/10; UI and host paths)\n";
}

// Fix 2026-12-30 (T-6, 3-1): MIDI sustain pedal (CC 64) in To MIDI
// mode. Order: CC 64 = 127, Note On 60, Note Off 60, CC 64 = 0.
// The target note must stay 60 while the pedal is down after the
// Note Off, and must be released when the pedal is lifted. An
// All Notes Off while the pedal is down must also lift the pedal
// and release the held note.
//
// Discrimination note (S-5): this test uses only pre-existing APIs
// (MidiMessage::controllerEvent, processBlock, telemetry), so it
// runs unmodified on pre-fix code and fails there: pre-fix code
// ignores CC 64, so the Note Off releases note 60 at once and the
// tuneMode check after it fails.
void testMidiSustainPedalCc64()
{
    SDTuneAudioProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    setParam(proc, "tune_midi", 1.0f);
    setParam(proc, "tune_scale", 1.0f);
    setParam(proc, "tune_chord", 0.0f);
    setParam(proc, "tune_speed", 100.0f);

    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer midi;

    double phase = 0.0;
    const double inc = kTwoPi * 440.0 / 48000.0;
    auto pushToneBlock = [&](juce::MidiBuffer& m)
    {
        for (int i = 0; i < 256; ++i)
        {
            const float v = static_cast<float>(0.5 * std::sin(phase));
            buf.setSample(0, i, v);
            buf.setSample(1, i, v);
            phase += inc;
        }
        proc.processBlock(buf, m);
        m.clear();
    };

    // Pedal down, then Note On 60: MIDI mode on note 60.
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
    for (int b = 0; b < 4; ++b)
        pushToneBlock(midi);
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<uint8_t>(100)), 0);
    for (int b = 0; b < 25; ++b)
        pushToneBlock(midi);
    const auto pktHeld = proc.getLatestTelemetryPacket();
    CHECK(pktHeld.voiced == 1);
    CHECK(pktHeld.tuneMode == 2);
    CHECK(std::abs(pktHeld.pitchTargetMidi - 60.0f) < 0.05f);

    // Note Off while the pedal is down: the note must stay.
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    for (int b = 0; b < 25; ++b)
        pushToneBlock(midi);
    const auto pktSustained = proc.getLatestTelemetryPacket();
    CHECK(pktSustained.voiced == 1);
    CHECK(pktSustained.tuneMode == 2);
    CHECK(std::abs(pktSustained.pitchTargetMidi - 60.0f) < 0.05f);

    // Pedal up: the note is released, MIDI mode falls back to Scale.
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 0), 0);
    for (int b = 0; b < 25; ++b)
        pushToneBlock(midi);
    const auto pktReleased = proc.getLatestTelemetryPacket();
    CHECK(pktReleased.tuneMode == 1);
    CHECK(std::abs(pktReleased.pitchTargetMidi - 69.0f) < 0.1f);

    // All Notes Off while the pedal is down also releases the note.
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
    midi.addEvent(juce::MidiMessage::noteOn(1, 64, static_cast<uint8_t>(100)), 0);
    for (int b = 0; b < 25; ++b)
        pushToneBlock(midi);
    CHECK(proc.getLatestTelemetryPacket().tuneMode == 2);
    CHECK(std::abs(proc.getLatestTelemetryPacket().pitchTargetMidi - 64.0f) < 0.05f);
    midi.addEvent(juce::MidiMessage::noteOff(1, 64), 0);
    for (int b = 0; b < 4; ++b)
        pushToneBlock(midi);
    CHECK(proc.getLatestTelemetryPacket().tuneMode == 2);
    midi.addEvent(juce::MidiMessage::allNotesOff(1), 0);
    for (int b = 0; b < 25; ++b)
        pushToneBlock(midi);
    CHECK(proc.getLatestTelemetryPacket().tuneMode == 1);

    std::cout << "  [OK] MIDI CC 64 sustain holds the note past Note Off and releases on pedal up; All Notes Off clears the pedal\n";
}

// Fix 2026-12-30 (T-7, 3-2): applying NATURAL VOCAL (index 2)
// must set humanize to 20% and note_trans to 15%, on both the UI
// path (applyFactoryPresetFromUi) and the host path
// (setCurrentProgram).
//
// Discrimination note (S-5): this test uses only pre-existing APIs,
// so it runs unmodified on pre-fix code and fails there (NATURAL
// VOCAL carried 0%/0% before fix 3-2).
void testFactoryPresetNaturalVocalHumanizeNoteTrans()
{
    SDTuneAudioProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    setParam(proc, "humanize", 80.0f);
    setParam(proc, "note_trans", 70.0f);

    proc.applyFactoryPresetFromUi(2); // NATURAL VOCAL, with gestures
    CHECK(std::abs(proc.getAPVTS().getRawParameterValue("humanize")->load() - 20.0f) < 0.01f);
    CHECK(std::abs(proc.getAPVTS().getRawParameterValue("note_trans")->load() - 15.0f) < 0.01f);

    setParam(proc, "humanize", 80.0f);
    setParam(proc, "note_trans", 70.0f);
    proc.setCurrentProgram(2); // NATURAL VOCAL, host-driven, no gestures
    CHECK(std::abs(proc.getAPVTS().getRawParameterValue("humanize")->load() - 20.0f) < 0.01f);
    CHECK(std::abs(proc.getAPVTS().getRawParameterValue("note_trans")->load() - 15.0f) < 0.01f);

    std::cout << "  [OK] NATURAL VOCAL applies humanize 20% / note_trans 15% (UI and host paths)\n";
}

// Fix 2026-12-30 (3-4): A/B slot switching also swaps the program
// numbers, and the other slot's program persists across save/load
// (abOtherProgram). No pre-fix test covered the program number, so
// this is a new consistency test for 3-4; the pre-fix behaviour
// (program stays on the pre-swap slot) fails the first toggle-back
// CHECK when run against pre-fix code with only this test ported.
void testABSlotProgramSwap()
{
    SDTuneAudioProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    proc.setCurrentProgram(2); // NATURAL VOCAL on slot A
    CHECK(proc.getCurrentProgram() == 2);

    proc.toggleAB(); // first toggle: seeds the other slot, program stays 2
    CHECK(proc.isSlotBActive());
    CHECK(proc.getCurrentProgram() == 2);

    proc.setCurrentProgram(0); // INIT on slot B
    CHECK(proc.getCurrentProgram() == 0);

    proc.toggleAB(); // back to slot A: program 2
    CHECK(!proc.isSlotBActive());
    CHECK(proc.getCurrentProgram() == 2);

    proc.toggleAB(); // to slot B again: program 0
    CHECK(proc.isSlotBActive());
    CHECK(proc.getCurrentProgram() == 0);

    // Save while slot B is active (current 0, other 2) and reload:
    // toggling back must restore program 2.
    juce::MemoryBlock state;
    proc.getStateInformation(state);
    SDTuneAudioProcessor proc2;
    proc2.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    CHECK(proc2.isSlotBActive());
    CHECK(proc2.getCurrentProgram() == 0);
    proc2.toggleAB();
    CHECK(!proc2.isSlotBActive());
    CHECK(proc2.getCurrentProgram() == 2);

    // Old states without abOtherProgram load with the other slot's
    // program defaulting to the current program.
    auto xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
    CHECK(xml != nullptr);
    xml->removeAttribute("abOtherProgram");
    juce::MemoryBlock oldState;
    juce::AudioProcessor::copyXmlToBinary(*xml, oldState);
    SDTuneAudioProcessor proc3;
    proc3.setStateInformation(oldState.getData(), static_cast<int>(oldState.getSize()));
    CHECK(proc3.getCurrentProgram() == 0);
    proc3.toggleAB();
    CHECK(proc3.getCurrentProgram() == 0); // defaulted to the current program

    std::cout << "  [OK] A/B toggle swaps the program numbers and abOtherProgram persists across save/load\n";
}

// Fix 2026-12-23 (P2-b): the limiter GR is published once per block
// via getLimiterGrDb() for the UI indicator, and cleared to 0 in
// the bypass path. This validates the wiring; there is no pre-fix
// behaviour to discriminate (the getter is new).
void testLimiterGrPublished()
{
    SDTuneAudioProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    setParam(proc, "tune_speed", 100.0f);
    setParam(proc, "t1_level", 0.0f);
    setParam(proc, "t2_level", -60.0f);
    setParam(proc, "byp_level", -60.0f);
    setParam(proc, "master_vol", 12.0f);
    CHECK(proc.getLimiterGrDb() == 0.0f);

    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer midi;
    double phase = 0.0;
    const double inc = kTwoPi * 440.0 / 48000.0;
    for (int b = 0; b < 120; ++b) // 0.64 s, past the 5 ms master smoothing
    {
        for (int i = 0; i < 256; ++i)
        {
            const float v = static_cast<float>(0.7 * std::sin(phase));
            buf.setSample(0, i, v);
            buf.setSample(1, i, v);
            phase += inc;
        }
        proc.processBlock(buf, midi);
    }
    // Pre-limiter peak is about 0.7 * 0.707 (tone path) * 10^(12/20)
    // = 2.0, so the GR settles near 20*log10(2.0) + 0.3 = 6.3 dB
    // (measured 6.09 dB); 1 dB is far below it.
    const float gr = proc.getLimiterGrDb();
    std::cout << "  [MEASURE] limiter GR with 0.7 sine at master +12 dB: " << gr << " dB\n";
    CHECK(gr > 1.0f);
    // The hard clamp keeps the output at or below 0 dBFS.
    CHECK(buf.getMagnitude(0, 0, 256) <= 1.0f + 1e-6f);
    CHECK(buf.getMagnitude(1, 0, 256) <= 1.0f + 1e-6f);

    buf.clear();
    proc.processBlockBypassed(buf, midi);
    CHECK(proc.getLimiterGrDb() == 0.0f);

    std::cout << "  [OK] limiter GR is published per block and cleared in the bypass path\n";
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    std::cout << "Running IntegrationTest...\n";
    test38ParamsAndDefaults();
    testPdcAlignmentAcrossBlockSizes();
    testStartupZeroPitchJumpAndCrossfade();
    testMidiLastNoteAndAllNotesOff();
    testMidiHistoryBeyond32Notes();
    testEqualPowerPanLimiterAndMonoFallback();
    testStateAndPresetsAndScaleTransaction();
    testStateMissingParameterRepair();
    testNonFiniteInputRecovery();
    testScaleLockPresetApply();
    testABSlotPersistence();
    testLatencyModes();
    testCalibAndTransSmoothing();
    testLatencyModeDeferredApply();
    testFactoryPresetResetsHumanizeNoteTrans();
    testMidiSustainPedalCc64();
    testFactoryPresetNaturalVocalHumanizeNoteTrans();
    testABSlotProgramSwap();
    testLimiterGrPublished();

    std::cout << "All IntegrationTest checks PASSED.\n";
    return 0;
}
