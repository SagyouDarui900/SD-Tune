#include <juce_audio_utils/juce_audio_utils.h>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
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

void test34ParamsAndDefaults()
{
    SDTuneAudioProcessor proc;
    auto& apvts = proc.getAPVTS();

    const char* expectedIds[34] = {
        "tune_speed", "nuance", "amount", "calib",
        "tune_scale", "tune_midi", "tune_chord",
        "scale_c", "scale_cs", "scale_d", "scale_ds", "scale_e", "scale_f",
        "scale_fs", "scale_g", "scale_gs", "scale_a", "scale_as", "scale_b",
        "master_vol",
        "byp_level", "byp_pan",
        "t1_level", "t1_pan", "t1_trans", "t1_fine", "t1_shift", "t1_presv",
        "t2_level", "t2_pan", "t2_trans", "t2_fine", "t2_shift", "t2_presv"
    };

    for (const char* id : expectedIds)
        CHECK(apvts.getParameter(id) != nullptr);

    CHECK(proc.acceptsMidi());
    CHECK(proc.getNumPrograms() == 6);
    CHECK(std::abs(proc.getTailLengthSeconds() - 0.016) < 1e-6);

    static_assert(sizeof(sdtune::PitchPacket) == 20, "PitchPacket must be 20 bytes");
    std::cout << "  [OK] 34 APVTS params, MIDI, presets, and PitchPacket size verified\n";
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
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    std::cout << "Running IntegrationTest...\n";
    test34ParamsAndDefaults();
    testPdcAlignmentAcrossBlockSizes();
    testStartupZeroPitchJumpAndCrossfade();
    testMidiLastNoteAndAllNotesOff();
    testMidiHistoryBeyond32Notes();
    testEqualPowerPanLimiterAndMonoFallback();
    testStateAndPresetsAndScaleTransaction();
    testStateMissingParameterRepair();
    testNonFiniteInputRecovery();

    std::cout << "All IntegrationTest checks PASSED.\n";
    return 0;
}
