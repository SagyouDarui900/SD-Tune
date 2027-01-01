#include "PluginEditor.h"
#include "StrictParse.h"
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>

namespace
{
// Layout spec (base window 960x600, aspect 16:10):
//   two-row header 960x52 (row 1: 28, row 2: 24) | piano roll 960x320
//   control deck 960x228 (38%) = header band 18 (sd::ui::kHeaderBandH)
//     + 2 rows x 98 + bottom margin 14
//   deck columns are 240 px each; column 2 holds 4 knobs per row.
constexpr int kBaseWidth    = 960;
constexpr int kBaseHeight   = 600;
constexpr int kHeaderRow1H  = 28;
constexpr int kHeaderRow2H  = 24;
constexpr int kCanvasH      = 320;
constexpr int kVisH         = kHeaderRow1H + kHeaderRow2H + kCanvasH; // 372
constexpr int kRowH         = 98;
constexpr int kBottomMargin = 14;
constexpr int kColW1        = 240;
constexpr int kColW234      = 240;

juce::String formatDetectedPitchReadout(const sdtune::PitchPacket& pkt)
{
    if (pkt.voiced == 0 || pkt.pitchInMidi <= 0.0f)
        return "--- --c";

    const int nearest = juce::roundToInt(pkt.pitchInMidi);
    const int cents = juce::roundToInt((pkt.pitchInMidi - static_cast<float>(nearest)) * 100.0f);
    const juce::String sign = (cents >= 0) ? "+" : "";
    return sdtune::formatMidiNoteName(nearest) + " " + sign + juce::String(cents) + "c";
}

// Header row 1 shows the note name only ("C4"); the Hz value is shown
// by the CALIB control in header row 2, so no Hz suffix is appended
// here. (The former " (440 Hz)" suffix was dropped in the two-row
// header redesign; there is no integer-rounding issue: juce::String
// with 0 decimal places keeps the 442.5 Hz value as "442.5".)
juce::String formatTargetNoteReadout(const sdtune::PitchPacket& pkt)
{
    if (pkt.voiced == 0 || pkt.pitchTargetMidi <= 0.0f)
        return "---";

    const int targetNote = juce::roundToInt(pkt.pitchTargetMidi);
    return sdtune::formatMidiNoteName(targetNote);
}
} // namespace

// P0-3 (range extension): CalibControl text input uses the same strict
// validation as the knob parsers. The label shows "440.0 Hz", so a
// trailing "Hz" (case-insensitive) is allowed, but trailing garbage such
// as "12abc" is rejected and the value is left unchanged (previously the
// leading "12" was accepted and clamped to 430 Hz). A non-positive value
// still reverts to the current value, as before.
void sdtune::CalibControl::applyLabelText()
{
    if (auto v = sdtune::tryParseDoubleWithSuffix(valueLabel.getText().toStdString(), "Hz"))
    {
        if (*v > 0.0)
        {
            if (auto* param = getCalibParam())
            {
                param->beginChangeGesture();
                setHz(static_cast<float>(*v));
                param->endChangeGesture();
            }
            refreshFromParameter();
            return;
        }
    }
    refreshFromParameter();
}

SDTuneAudioProcessorEditor::SDTuneAudioProcessorEditor(SDTuneAudioProcessor& p)
    : AudioProcessorEditor(&p),
      audioProcessor(p),
      visualizer(p, lookAndFeel),
      calibControl(p, lookAndFeel)
{
    setLookAndFeel(&lookAndFeel);

    setResizable(true, true);
    if (auto* boundsConstrainer = getConstrainer())
    {
        boundsConstrainer->setFixedAspectRatio(16.0 / 10.0);
        boundsConstrainer->setMinimumSize(720, 450);
        // Maximum 1920x1200, clamped to the Full HD work-area height
        int maxH = 1200;
        if (auto* primary = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
            maxH = juce::jmin(1200, primary->userArea.getHeight());
        boundsConstrainer->setMaximumSize(juce::roundToInt(static_cast<float>(maxH) * 16.0f / 10.0f), maxH);
    }
    setSize(kBaseWidth, kBaseHeight);

    addAndMakeVisible(visualizer);
    addAndMakeVisible(calibControl);
    // P1-1: let the editor receive CalibControl mouse events, so a
    // right-click opens the host parameter context menu (same registration
    // as setupKnob() does for the sliders). CalibControl carries the
    // component ID "calib", which mouseUp() uses to find the parameter.
    calibControl.addMouseListener(this, true);

    // Header range switch (piano roll: 14 / 24 semitones)
    range14Button.setClickingTogglesState(true);
    range14Button.setToggleState(true, juce::dontSendNotification);
    range14Button.setTooltip("Piano roll range: 14 semitones");
    range14Button.onClick = [this]
    {
        visualizer.setSpanSemitones(14);
        range14Button.setToggleState(true, juce::dontSendNotification);
        range24Button.setToggleState(false, juce::dontSendNotification);
    };
    addAndMakeVisible(range14Button);

    range24Button.setClickingTogglesState(true);
    range24Button.setToggleState(false, juce::dontSendNotification);
    range24Button.setTooltip("Piano roll range: 24 semitones");
    range24Button.onClick = [this]
    {
        visualizer.setSpanSemitones(24);
        range24Button.setToggleState(true, juce::dontSendNotification);
        range14Button.setToggleState(false, juce::dontSendNotification);
    };
    addAndMakeVisible(range24Button);

    // Header A/B compare slot button (between the range switch and the preset pills)
    abBtn.setButtonText("A");
    abBtn.setClickingTogglesState(false);
    abBtn.setTooltip("A/B compare: click to switch slots, right-click to copy the current slot to the other");
    abBtn.onClick = [this]
    {
        audioProcessor.toggleAB();
        updateVisualStates();
        // toggleAB() replaces the whole state (including the 12-note
        // scale mask), so the header scale name must be re-derived.
        refreshScaleNameFromMask();
        lastScaleMaskCache = readScaleMask();
        repaint();
    };
    abBtn.addMouseListener(this, false);
    addAndMakeVisible(abBtn);

    // Top-right 6 Factory Preset Pills (short labels fit the 28 px first header row;
    // full preset names are shown as tooltips)
    static constexpr std::array<const char*, sdtune::kNumFactoryPresets> kPresetShortNames = {
        "INIT", "KEROVEE", "NATURAL", "OCTAVE", "3RD HARM", "FORMANT"
    };
    lastPresetIdx = audioProcessor.getCurrentProgram();
    lastObservedProgram = lastPresetIdx;
    for (int i = 0; i < sdtune::kNumFactoryPresets; ++i)
    {
        auto& btn = presetButtons[static_cast<size_t>(i)];
        btn.setButtonText(kPresetShortNames[static_cast<size_t>(i)]);
        btn.setTooltip(sdtune::kFactoryPresets[static_cast<size_t>(i)].name);
        btn.setClickingTogglesState(false);
        btn.setToggleState(i == lastPresetIdx, juce::dontSendNotification);
        btn.onClick = [this, i]
        {
            isApplyingPreset.store(true, std::memory_order_release);
            lastPresetIdx = i;
            lastObservedProgram = i;
            // UI-initiated: gesture-wrapped application (host-driven
            // setCurrentProgram() emits no gestures).
            audioProcessor.applyFactoryPresetFromUi(i);
            audioProcessor.updateHostDisplay(juce::AudioProcessor::ChangeDetails().withProgramChanged(true));
            for (int k = 0; k < sdtune::kNumFactoryPresets; ++k)
                presetButtons[static_cast<size_t>(k)].setToggleState(k == i, juce::dontSendNotification);
            // Factory presets overwrite the scale mask with chromatic
            // unless the scale lock is on (audit fix 2026-12-22);
            // re-derive the header name from the actual mask either way.
            refreshScaleNameFromMask();
            lastScaleMaskCache = readScaleMask();
            presetToggleDirty.store(false, std::memory_order_release);
            isApplyingPreset.store(false, std::memory_order_release);
        };
        addAndMakeVisible(btn);
    }

    // Column 1: 12-note Piano Capsule Switches & Scale Controls
    static constexpr std::array<bool, 12> kIsBlack = {
        false, true, false, true, false, false, true, false, true, false, true, false
    };
    for (size_t i = 0; i < 12; ++i)
    {
        setupToggleButton(scaleNoteButtons[i], sdtune::kScaleParamIds[i], sdtune::kNoteNames[i],
                          kIsBlack[i], scaleNoteAttachments[i]);
        scaleNoteButtons[i].getProperties().set("pianoKey", true);
        // Manual note toggle -> the scale no longer matches a preset.
        // ButtonAttachment updates the button from the parameter with
        // dontSendNotification, so preset application never fires this.
        scaleNoteButtons[i].onClick = [this] { markScaleCustom(); };
    }
    // Keep black keys above white keys in z-order so neighboring white keys
    // never cover the right half of black keys or clip their '#' labels.
    for (size_t i = 0; i < 12; ++i)
    {
        if (kIsBlack[i])
            scaleNoteButtons[i].toFront(false);
    }

    scalePresetButton.setClickingTogglesState(false);
    // Priority 24: SCALE PRESET is a stateless single action (it only
    // opens the preset menu), so it carries the corner-triangle
    // marker. The preset pills and the A/B button show state
    // (current preset / active slot) and stay unmarked.
    scalePresetButton.getProperties().set("singleAction", true);
    scalePresetButton.onClick = [this] { showScalePresetMenu(); };
    addAndMakeVisible(scalePresetButton);

    // Audit fix 2026-12-22 (P0/P1): key/scale lock. ON (default) keeps
    // the current 12-note scale mask when a factory preset is applied;
    // OFF lets the preset overwrite it with chromatic.
    setupToggleButton(scaleLockButton, "scale_lock", "LOCK", false, scaleLockAttachment);
    scaleLockButton.setTooltip("Scale Lock ON: factory presets keep the current key/scale. OFF: presets overwrite the 12 scale notes with chromatic.");

    setupToggleButton(tuneScaleButton, "tune_scale", "SCALE", false, tuneScaleAttachment);
    setupToggleButton(tuneMidiButton,  "tune_midi",  "MIDI",  false, tuneMidiAttachment);
    setupToggleButton(tuneChordButton, "tune_chord", "CHORD", false, tuneChordAttachment);

    // P0-3: strict text parsers. Slider::valueFromTextFunction returns a
    // plain double, so a failed parse cannot be signalled to the caller.
    // The per-parameter factories below return the parameter's live value
    // instead, so an invalid entry leaves the value unchanged. The
    // lambdas only capture `this` (by value) and the parameter ID, so
    // they stay valid after the constructor returns.
    auto currentParamValue = [this](const juce::String& paramId, double fallback) -> double
    {
        if (auto* v = audioProcessor.getAPVTS().getRawParameterValue(paramId))
            return static_cast<double>(v->load());
        if (auto* param = audioProcessor.getAPVTS().getParameter(paramId))
            return static_cast<double>(param->convertFrom0to1(param->getDefaultValue()));
        return fallback;
    };
    auto makeParseDb = [this, currentParamValue](const juce::String& paramId)
    {
        return [this, currentParamValue, paramId](const juce::String& text) -> double
        {
            return sdtune::parseDbValue(text.toStdString(), currentParamValue(paramId, 0.0));
        };
    };
    auto makeParsePan = [this, currentParamValue](const juce::String& paramId)
    {
        return [this, currentParamValue, paramId](const juce::String& text) -> double
        {
            return sdtune::parsePanValue(text.toStdString(), currentParamValue(paramId, 0.0));
        };
    };
    // P0-3 (range extension): the same strict validation + current-value
    // retention for the knobs that used parseStandardUnitValue. The suffix
    // is the one this knob's formatter prints, so entering the displayed
    // text unchanged still parses.
    auto makeParseStandard = [this, currentParamValue](const juce::String& paramId)
    {
        return [this, currentParamValue, paramId](const juce::String& text) -> double
        {
            juce::String suffix;
            if (paramId == "tune_speed" || paramId == "nuance" || paramId == "amount"
                || paramId == "humanize" || paramId == "note_trans")
                suffix = "%";
            else if (paramId == "master_vol")
                suffix = "dB";
            else if (paramId == "t1_trans" || paramId == "t2_trans"
                     || paramId == "t1_shift" || paramId == "t2_shift")
                suffix = "st";
            else if (paramId == "t1_fine" || paramId == "t2_fine")
                suffix = "c";
            return sdtune::parseStandardValue(text.toStdString(), suffix.toStdString(),
                                              currentParamValue(paramId, 0.0));
        };
    };

    // Formatters
    auto fmtPct  = [](double v) { return juce::String(v, 1) + " %"; };
    auto fmtPan  = [](double v)
    {
        const int iv = juce::roundToInt(v);
        if (iv == 0) return juce::String("C");
        return (iv < 0 ? "L" : "R") + juce::String(std::abs(iv));
    };
    auto fmtDb = [](double v)
    {
        if (v <= -59.9) return juce::String("MUTE");
        if (std::abs(v) < 0.05) v = 0.0; // suppress "-0.0 dB"
        return juce::String(v, 1) + " dB";
    };
    auto fmtTrans = [](double v)
    {
        const int iv = juce::roundToInt(v);
        return (iv > 0 ? "+" : "") + juce::String(iv) + " st";
    };
    auto fmtShift = [](double v)
    {
        if (std::abs(v) < 0.05) v = 0.0; // suppress "-0.0 st"
        return (v > 0.05 ? "+" : "") + juce::String(v, 1) + " st";
    };
    auto fmtFine = [](double v)
    {
        const int iv = juce::roundToInt(v);
        return (iv > 0 ? "+" : "") + juce::String(iv) + " c";
    };

    // Column 2: CORRECTION & MIX (SPEED / NUANCE / AMOUNT / HUMANIZE +
    // NOTE TRANS / BYP LVL / BYP PAN / MASTER)
    setupKnob(tuneSpeedKnob, "tune_speed", "SPEED",  false, fmtPct, makeParseStandard("tune_speed"));
    setupKnob(nuanceKnob,    "nuance",     "NUANCE", false, fmtPct, makeParseStandard("nuance"));
    setupKnob(amountKnob,    "amount",     "AMOUNT", false, fmtPct, makeParseStandard("amount"));
    setupKnob(humanizeKnob,  "humanize",   "HUMANIZE", false, fmtPct, makeParseStandard("humanize"));
    setupKnob(noteTransKnob, "note_trans", "NOTE TRANS", false, fmtPct, makeParseStandard("note_trans"));
    setupKnob(bypLevelKnob,  "byp_level",  "BYP LVL", false, fmtDb, makeParseDb("byp_level"));
    setupKnob(bypPanKnob,    "byp_pan",    "BYP PAN", true,  fmtPan, makeParsePan("byp_pan"));
    setupKnob(masterVolKnob, "master_vol", "MASTER",  true,
              [](double v)
              {
                  if (std::abs(v) < 0.05) v = 0.0; // suppress "-0.0 dB"
                  return (v > 0.05 ? "+" : "") + juce::String(v, 1) + " dB";
              }, makeParseStandard("master_vol"));

    // Column 3: TONE 1 (MAIN)
    setupKnob(t1LevelKnob, "t1_level", "LEVEL", false, fmtDb, makeParseDb("t1_level"));
    setupKnob(t1PanKnob,   "t1_pan",   "PAN",   true,  fmtPan, makeParsePan("t1_pan"));
    setupKnob(t1TransKnob, "t1_trans", "TRANS", true,  fmtTrans, makeParseStandard("t1_trans"));
    setupKnob(t1FineKnob,  "t1_fine",  "FINE",  true,  fmtFine, makeParseStandard("t1_fine"));
    setupKnob(t1ShiftKnob, "t1_shift", "SHIFT", true,  fmtShift, makeParseStandard("t1_shift"));
    setupToggleButton(t1PresvButton, "t1_presv", "PRESV", false, t1PresvAttachment);
    setupToggleButton(t1DiatonicButton, "t1_diatonic", "DIAT", false, t1DiatonicAttachment);
    t1DiatonicButton.setTooltip("Diatonic scale-degree shift for Tone 1 (OFF = semitones).");

    // Column 4: TONE 2 (HARMONY)
    setupKnob(t2LevelKnob, "t2_level", "LEVEL", false, fmtDb, makeParseDb("t2_level"));
    setupKnob(t2PanKnob,   "t2_pan",   "PAN",   true,  fmtPan, makeParsePan("t2_pan"));
    setupKnob(t2TransKnob, "t2_trans", "TRANS", true,  fmtTrans, makeParseStandard("t2_trans"));
    setupKnob(t2FineKnob,  "t2_fine",  "FINE",  true,  fmtFine, makeParseStandard("t2_fine"));
    setupKnob(t2ShiftKnob, "t2_shift", "SHIFT", true,  fmtShift, makeParseStandard("t2_shift"));
    setupToggleButton(t2PresvButton, "t2_presv", "PRESV", false, t2PresvAttachment);
    setupToggleButton(t2DiatonicButton, "t2_diatonic", "DIAT", false, t2DiatonicAttachment);
    t2DiatonicButton.setTooltip("Diatonic scale-degree shift for Tone 2 (OFF = semitones).");

    // Latency mode cycler in the second header row (audit fix
    // 2026-12-22, P2; moved from the sidebar in the two-row header
    // redesign). It replaces the static "16.0 ms PDC" micro-tag.
    // Click cycles 16 -> 8 -> 4 ms; switching re-initialises the DSP,
    // so the host re-compensates to the new delay.
    latencyButton.setClickingTogglesState(false);
    latencyButton.setComponentID("latency_mode");
    // Fix 2026-12-30 (3-3): the 4 ms mode narrows the epoch search
    // below ~255 Hz, so the tooltip says so. Layout and button size
    // are unchanged.
    latencyButton.setTooltip("Latency Mode: 16 ms (best low-end quality) / 8 ms (epoch window narrows below ~126 Hz) / 4 ms (live monitoring, recommended above ~255 Hz).");
    latencyButton.onClick = [this]
    {
        if (auto* param = audioProcessor.getAPVTS().getParameter("latency_mode"))
        {
            const float cur = audioProcessor.getAPVTS().getRawParameterValue("latency_mode")->load();
            const int next = (static_cast<int>(std::lround(cur)) + 1) % 3;
            param->beginChangeGesture();
            param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(next)));
            param->endChangeGesture();
        }
        updateLatencyButtonText();
    };
    latencyButton.addMouseListener(this, true);
    addAndMakeVisible(latencyButton);

    // Register parameter listeners for instant visual update + silent idle wakeup
    auto& apvts = audioProcessor.getAPVTS();
    for (const auto* id : sdtune::kAllParamIds)
        apvts.addParameterListener(id, this);

    applyFixedPalette();
    updateVisualStates();
    refreshScaleNameFromMask(); // sync the header scale name with the actual mask (covers restored state)
    lastScaleMaskCache = readScaleMask();
    startTimerHz(60);
}

SDTuneAudioProcessorEditor::~SDTuneAudioProcessorEditor()
{
    stopTimer();

    // Close any open PopupMenu before the lookAndFeel member is
    // destroyed; the menus hold a raw pointer to it via
    // menu.setLookAndFeel(&lookAndFeel).
    juce::PopupMenu::dismissAllActiveMenus();

    auto removeSliderListener = [this](LabeledKnob& k) { k.slider.removeMouseListener(this); };
    for (auto* k : { &tuneSpeedKnob, &nuanceKnob, &amountKnob, &humanizeKnob, &noteTransKnob,
                     &bypLevelKnob, &bypPanKnob, &masterVolKnob,
                     &t1LevelKnob, &t1PanKnob, &t1TransKnob, &t1FineKnob, &t1ShiftKnob,
                     &t2LevelKnob, &t2PanKnob, &t2TransKnob, &t2FineKnob, &t2ShiftKnob })
    {
        removeSliderListener(*k);
    }

    for (auto& b : scaleNoteButtons)
        b.removeMouseListener(this);
    for (auto* b : { &tuneScaleButton, &tuneMidiButton, &tuneChordButton, &t1PresvButton, &t2PresvButton,
                     &scaleLockButton, &latencyButton })
        b->removeMouseListener(this);
    abBtn.removeMouseListener(this);
    calibControl.removeMouseListener(this);

    auto& apvts = audioProcessor.getAPVTS();
    for (const auto* id : sdtune::kAllParamIds)
        apvts.removeParameterListener(id, this);

    setLookAndFeel(nullptr);
}

void SDTuneAudioProcessorEditor::setupKnob(LabeledKnob& knob, const juce::String& paramId, const juce::String& name,
                                           bool bipolar,
                                           std::function<juce::String(double)> textFormatter,
                                           std::function<double(const juce::String&)> textParser)
{
    knob.slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    // Shared 270-degree sweep (sd::ui::drawKnob draws the same range).
    // RetroSlider maps drags to the normalised value directly (240 px per
    // full sweep), so the value-per-pixel drag feel is unchanged; only the
    // drawn angle per value changes from the former 288-degree default.
    knob.slider.setRotaryParameters(sd::ui::kKnobStartAngle, sd::ui::kKnobEndAngle, true);
    knob.slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 74, 16);
    knob.slider.setMouseDragSensitivity(240);
    knob.slider.setComponentID(paramId);
    knob.slider.getProperties().set("bipolar", bipolar);
    knob.slider.addMouseListener(this, true);
    addAndMakeVisible(knob.slider);

    if (auto* param = audioProcessor.getAPVTS().getParameter(paramId))
    {
        const float defNorm = param->getDefaultValue();
        knob.slider.setDoubleClickReturnValue(true, param->convertFrom0to1(defNorm));
    }

    knob.attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        audioProcessor.getAPVTS(), paramId, knob.slider);

    if (textFormatter)
        knob.slider.textFromValueFunction = std::move(textFormatter);
    if (textParser)
        knob.slider.valueFromTextFunction = std::move(textParser);

    knob.slider.updateText();

    knob.label.setText(name, juce::dontSendNotification);
    knob.label.setJustificationType(juce::Justification::centred);
    knob.label.setColour(juce::Label::textColourId, lookAndFeel.getCurrentPalette().textMain);
    knob.label.setFont(lookAndFeel.monoFont(11.5f));
    addAndMakeVisible(knob.label);
}

void SDTuneAudioProcessorEditor::setupToggleButton(
    juce::TextButton& btn, const juce::String& paramId, const juce::String& text, bool isBlackKey,
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>& attachment)
{
    btn.setButtonText(text);
    btn.setClickingTogglesState(true);
    btn.setComponentID(paramId);
    btn.getProperties().set("pianoBlackKey", isBlackKey);
    btn.addMouseListener(this, true);
    addAndMakeVisible(btn);

    attachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        audioProcessor.getAPVTS(), paramId, btn);
}

SDTuneAudioProcessorEditor::HeaderLayout SDTuneAudioProcessorEditor::getHeaderLayout() const
{
    const float scaleX = static_cast<float>(getWidth()) / static_cast<float>(kBaseWidth);
    const float scaleY = static_cast<float>(getHeight()) / static_cast<float>(kBaseHeight);
    const int row1H = juce::roundToInt(static_cast<float>(kHeaderRow1H) * scaleY);
    const int row2Y = row1H;
    const int row2H = juce::roundToInt(static_cast<float>(kHeaderRow2H) * scaleY);
    const int ctrlH = juce::roundToInt(20.0f * scaleY);
    const int row1CtrlY = (row1H - ctrlH) / 2;
    const int row2CtrlY = row2Y + (row2H - ctrlH) / 2;

    HeaderLayout layout;

    // Row 1 (y0-28): logo, status badge, DETECTED / TARGET, A/B, presets.
    // Left block ends at x416+34=450; the right block starts at x488,
    // leaving a 38 px gap at base size (29 px at the 720 px minimum).
    layout.logoRect          = { juce::roundToInt(8.0f * scaleX), 0,
                                 juce::roundToInt(96.0f * scaleX), row1H };
    // Status badge is 112 px wide (plan table said 96): "THRU (UNVOICED)"
    // needs about 97 px at monoFont(11.5f), plus padding. paint() also
    // shortens it to "THRU" if it still does not fit.
    layout.statusBadgeRect   = { juce::roundToInt(112.0f * scaleX), row1CtrlY,
                                 juce::roundToInt(112.0f * scaleX), ctrlH };
    layout.detectedLabelRect = { juce::roundToInt(236.0f * scaleX), 0,
                                 juce::roundToInt(52.0f * scaleX), row1H };
    layout.detectedValueRect = { juce::roundToInt(292.0f * scaleX), 0,
                                 juce::roundToInt(72.0f * scaleX), row1H };
    layout.targetLabelRect   = { juce::roundToInt(372.0f * scaleX), 0,
                                 juce::roundToInt(40.0f * scaleX), row1H };
    layout.targetValueRect   = { juce::roundToInt(416.0f * scaleX), 0,
                                 juce::roundToInt(34.0f * scaleX), row1H };
    layout.abRect = { juce::roundToInt(488.0f * scaleX), row1CtrlY,
                      juce::roundToInt(28.0f * scaleX), ctrlH };
    const int pillsX = juce::roundToInt(524.0f * scaleX);
    const int pillW = juce::roundToInt(68.0f * scaleX);
    const int pillGap = juce::roundToInt(4.0f * scaleX);
    for (int i = 0; i < sdtune::kNumFactoryPresets; ++i)
        layout.presetRects[static_cast<size_t>(i)] = { pillsX + i * (pillW + pillGap), row1CtrlY, pillW, ctrlH };

    // Row 2 (y28-52): PITCH SCOPE badge, scale-name readout, range
    // switch, CALIB, LAT, LIM indicator, spec tag (right-aligned).
    layout.titleRect   = { juce::roundToInt(8.0f * scaleX), row2Y,
                           juce::roundToInt(100.0f * scaleX), row2H };
    layout.readoutRect = { juce::roundToInt(112.0f * scaleX), row2Y,
                           juce::roundToInt(104.0f * scaleX), row2H };
    const int rangeW = juce::roundToInt(36.0f * scaleX);
    layout.range14Rect = { juce::roundToInt(224.0f * scaleX), row2CtrlY, rangeW, ctrlH };
    layout.range24Rect = { juce::roundToInt(264.0f * scaleX), row2CtrlY, rangeW, ctrlH };
    layout.calibRect   = { juce::roundToInt(308.0f * scaleX), row2CtrlY,
                           juce::roundToInt(142.0f * scaleX), ctrlH };
    layout.latencyRect = { juce::roundToInt(458.0f * scaleX), row2CtrlY,
                           juce::roundToInt(84.0f * scaleX), ctrlH };
    const int limH = juce::roundToInt(18.0f * scaleY);
    layout.limRect = { juce::roundToInt(550.0f * scaleX), row2Y + (row2H - limH) / 2,
                       juce::roundToInt(44.0f * scaleX), limH };
    const int tagW = juce::roundToInt(152.0f * scaleX);
    layout.specTagRect = { getWidth() - juce::roundToInt(8.0f * scaleX) - tagW, row2Y, tagW, row2H };

    return layout;
}

juce::String SDTuneAudioProcessorEditor::getScalePresetShortName(int presetIdx)
{
    const int clamped = juce::jlimit(0, sdtune::kNumScalePresets - 1, presetIdx);
    juce::String name (sdtune::kScalePresets[static_cast<size_t>(clamped)].name);
    // "Chromatic (All On)" -> "Chromatic": drop a parenthetical suffix
    const int parenPos = name.indexOf(" (");
    if (parenPos >= 0)
        name = name.substring(0, parenPos);
    return name.toUpperCase();
}

juce::String SDTuneAudioProcessorEditor::getScaleNameText() const
{
    if (scaleNameIsCustom)
        return "CUSTOM";
    return juce::String(sdtune::kNoteNames[static_cast<size_t>(juce::jlimit(0, 11, lastScaleRootIdx))])
        + " " + getScalePresetShortName(lastScalePresetIdx);
}

std::array<bool, 12> SDTuneAudioProcessorEditor::readScaleMask() const
{
    std::array<bool, 12> mask {};
    for (size_t k = 0; k < 12; ++k)
        if (auto* v = audioProcessor.getAPVTS().getRawParameterValue(sdtune::kScaleParamIds[k]))
            mask[k] = (v->load() >= 0.5f);
    return mask;
}

void SDTuneAudioProcessorEditor::markScaleCustom()
{
    lastScaleMaskCache = readScaleMask();
    refreshScaleNameFromMask();
}

void SDTuneAudioProcessorEditor::refreshScaleNameFromMask()
{
    const std::array<bool, 12> mask = readScaleMask();

    for (int p = 0; p < sdtune::kNumScalePresets; ++p)
    {
        const int roots = sdtune::kScalePresets[static_cast<size_t>(p)].usesRoot ? 12 : 1;
        for (int r = 0; r < roots; ++r)
        {
            if (sdtune::buildScaleMask(p, r) == mask)
            {
                lastScalePresetIdx = p;
                lastScaleRootIdx = r;
                scaleNameIsCustom = false;
                repaint(getHeaderLayout().readoutRect);
                return;
            }
        }
    }

    scaleNameIsCustom = true;
    repaint(getHeaderLayout().readoutRect);
}

void SDTuneAudioProcessorEditor::showScalePresetMenu()
{
    juce::PopupMenu menu;
    menu.setLookAndFeel(&lookAndFeel);

    // ID encoding: presetIndex * 16 + rootIndex + 1
    menu.addItem(1, sdtune::kScalePresets[0].name);
    menu.addItem(17, sdtune::kScalePresets[1].name);

    menu.addSeparator();
    menu.addSectionHeader("SCALE");
    for (int p = 0; p < sdtune::kNumScalePresets; ++p)
    {
        // Audit fix 2026-12-22 (P1): the sections follow the preset
        // categories instead of hardcoded index ranges, so the 7 new
        // scales do not push the chords into the wrong section.
        if (sdtune::kScalePresets[static_cast<size_t>(p)].category != sdtune::ScalePresetCategory::Scale)
            continue;
        juce::PopupMenu sub;
        for (int r = 0; r < 12; ++r)
            sub.addItem(p * 16 + r + 1, sdtune::kNoteNames[static_cast<size_t>(r)] + juce::String(" ") + sdtune::kScalePresets[p].name);
        menu.addSubMenu(sdtune::kScalePresets[p].name, sub);
    }

    menu.addSeparator();
    menu.addSectionHeader("CHORD");
    for (int p = 0; p < sdtune::kNumScalePresets; ++p)
    {
        if (sdtune::kScalePresets[static_cast<size_t>(p)].category != sdtune::ScalePresetCategory::Chord)
            continue;
        juce::PopupMenu sub;
        for (int r = 0; r < 12; ++r)
            sub.addItem(p * 16 + r + 1, sdtune::kNoteNames[static_cast<size_t>(r)] + juce::String(" ") + sdtune::kScalePresets[p].name);
        menu.addSubMenu(sdtune::kScalePresets[p].name, sub);
    }

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&scalePresetButton),
                       [safeThis = juce::Component::SafePointer<SDTuneAudioProcessorEditor>(this)](int itemId)
                       {
                           if (safeThis != nullptr && itemId > 0)
                           {
                               const int decoded = itemId - 1;
                               const int presetIdx = decoded / 16;
                               const int rootIdx   = decoded % 16;
                               safeThis->audioProcessor.applyScalePresetTransaction(presetIdx, rootIdx);
                               // Record the applied scale preset for the header
                               // readout (root is ignored by buildScaleMask for
                               // presets with usesRoot == false)
                               safeThis->lastScalePresetIdx = presetIdx;
                               safeThis->lastScaleRootIdx = rootIdx;
                               safeThis->scaleNameIsCustom = false;
                               safeThis->lastScaleMaskCache = safeThis->readScaleMask();
                               safeThis->repaint(safeThis->getHeaderLayout().readoutRect);
                           }
                       });
}

void SDTuneAudioProcessorEditor::mouseUp(const juce::MouseEvent& event)
{
    if (event.mods.isPopupMenu() && event.eventComponent != nullptr)
    {
        juce::String paramId = event.eventComponent->getComponentID();
        if (paramId.isEmpty())
        {
            if (auto* parentSlider = event.eventComponent->findParentComponentOfClass<sdtune::RetroSlider>())
                paramId = parentSlider->getComponentID();
            else if (auto* parentBtn = event.eventComponent->findParentComponentOfClass<juce::TextButton>())
                paramId = parentBtn->getComponentID();
        }

        if (paramId.isNotEmpty())
        {
            if (auto* param = audioProcessor.getAPVTS().getParameter(paramId))
            {
                if (auto* hostCtx = getHostContext())
                {
                    if (auto menu = hostCtx->getContextMenuForParameter(param))
                        menu->getEquivalentPopupMenu().showMenuAsync(
                            juce::PopupMenu::Options().withParentComponent(this));
                }
            }
        }
    }
}

void SDTuneAudioProcessorEditor::mouseDown(const juce::MouseEvent& event)
{
    // Right-click on the A/B button opens the copy menu (the editor is
    // registered as a mouse listener on abBtn; plain clicks still reach
    // the button's own onClick).
    if (event.mods.isPopupMenu() && event.eventComponent == &abBtn)
        showAbMenu();
}

void SDTuneAudioProcessorEditor::showAbMenu()
{
    juce::PopupMenu menu;
    menu.setLookAndFeel(&lookAndFeel);
    menu.addItem(1, audioProcessor.isSlotBActive() ? "Copy B -> A" : "Copy A -> B");
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&abBtn),
                       [safeThis = juce::Component::SafePointer<SDTuneAudioProcessorEditor>(this)](int result)
                       {
                           if (safeThis != nullptr && result == 1)
                               safeThis->audioProcessor.copyCurrentToOtherAB();
                       });
}

void SDTuneAudioProcessorEditor::parameterChanged(const juce::String& parameterID, float)
{
    paramsDirty.store(true, std::memory_order_release);

    if (!isApplyingPreset.load(std::memory_order_acquire)
        && parameterID != "calib"
        && parameterID != "scale_lock"
        && parameterID != "latency_mode")
    {
        // Poll-only preset-highlight reset: parameterChanged can run on
        // the audio thread, so it only raises a flag here. timerCallback
        // (message thread, checked before the silence early-return)
        // clears the highlight. Knob drags fire parameterChanged many
        // times; the flag collapses them into one reset.
        presetToggleDirty.store(true, std::memory_order_release);
    }

    // No callAsync wake-up here: parameterChanged can run on the audio
    // thread during host automation, and callAsync allocates and locks
    // the message queue. The timer keeps running at 10 Hz while silent
    // and checks paramsDirty before the silence check, so the UI still
    // follows parameter changes within 0.1 s (poll-only wake-up, same
    // as SD-Verb / SD-EQ).
}

const juce::String& SDTuneAudioProcessorEditor::getDetectedPitchReadoutCached()
{
    const auto& pkt = lastTelePacket;
    const bool showValue = (pkt.voiced != 0 && pkt.pitchInMidi > 0.0f);
    const int nearest = showValue ? juce::roundToInt(pkt.pitchInMidi) : 0;
    const int cents = showValue ? juce::roundToInt((pkt.pitchInMidi - static_cast<float>(nearest)) * 100.0f) : 0;

    // The displayed text is a pure function of (voiced, nearest, cents).
    if (static_cast<int>(pkt.voiced) != cachedDetectedVoiced
        || nearest != cachedDetectedNote || cents != cachedDetectedCents)
    {
        cachedDetectedPitchStr = formatDetectedPitchReadout(pkt);
        cachedDetectedVoiced = static_cast<int>(pkt.voiced);
        cachedDetectedNote = nearest;
        cachedDetectedCents = cents;
    }
    return cachedDetectedPitchStr;
}

const juce::String& SDTuneAudioProcessorEditor::getTargetNoteReadoutCached()
{
    const auto& pkt = lastTelePacket;
    const bool showValue = (pkt.voiced != 0 && pkt.pitchTargetMidi > 0.0f);
    const int targetNote = showValue ? juce::roundToInt(pkt.pitchTargetMidi) : 0;

    // The displayed text is a pure function of (voiced, targetNote).
    // Note name only; the Hz value is shown by the CALIB control.
    if (static_cast<int>(pkt.voiced) != cachedTargetVoiced
        || targetNote != cachedTargetNote)
    {
        cachedTargetNoteStr = formatTargetNoteReadout(pkt);
        cachedTargetVoiced = static_cast<int>(pkt.voiced);
        cachedTargetNote = targetNote;
    }
    return cachedTargetNoteStr;
}

void SDTuneAudioProcessorEditor::updateVisualStates()
{
    auto& apvts = audioProcessor.getAPVTS();

    std::array<bool, 12> scaleMask {};
    for (size_t i = 0; i < 12; ++i)
        scaleMask[i] = (apvts.getRawParameterValue(sdtune::kScaleParamIds[i])->load() >= 0.5f);
    visualizer.setScaleMask(scaleMask);

    lastT1Muted = (apvts.getRawParameterValue("t1_level")->load() <= -59.9f);
    lastT2Muted = (apvts.getRawParameterValue("t2_level")->load() <= -59.9f);
    lastBypMuted = (apvts.getRawParameterValue("byp_level")->load() <= -59.9f);

    calibControl.refreshFromParameter();

    // Latency mode button (audit fix 2026-12-22, P2): read the live
    // parameter, not the applied mode, so the label follows an edit
    // even before the next audio block applies it.
    updateLatencyButtonText();

    // A/B slot display (kept in sync on preset apply, timer ticks and clicks)
    const bool isSlotB = audioProcessor.isSlotBActive();
    abBtn.setButtonText(isSlotB ? "B" : "A");
    abBtn.setToggleState(isSlotB, juce::dontSendNotification);

    const auto& pal = lookAndFeel.getCurrentPalette();
    auto setBypassState = [&pal](LabeledKnob& k, bool bypassed)
    {
        const bool prev = static_cast<bool>(k.slider.getProperties().getWithDefault("moduleBypassed", false));
        if (prev == bypassed)
            return;
        k.slider.getProperties().set("moduleBypassed", bypassed);
        k.label.setColour(juce::Label::textColourId, bypassed ? pal.textDisabled : pal.textMain);
        k.slider.setColour(juce::Slider::textBoxTextColourId, bypassed ? pal.textDisabled : pal.textMain);
        k.slider.repaint();
    };

    // Correction & Mix knobs keep active color
    for (auto* k : { &tuneSpeedKnob, &nuanceKnob, &amountKnob, &humanizeKnob, &noteTransKnob,
                     &masterVolKnob })
        setBypassState(*k, false);
    setBypassState(bypLevelKnob, false);         // LVL itself is always active
    setBypassState(bypPanKnob, lastBypMuted);    // PAN dims when LVL is MUTE

    // Tone 1 dimming when muted (-60 dB)
    setBypassState(t1LevelKnob, false);
    for (auto* k : { &t1PanKnob, &t1TransKnob, &t1FineKnob, &t1ShiftKnob })
        setBypassState(*k, lastT1Muted);
    t1PresvButton.getProperties().set("moduleBypassed", lastT1Muted);
    t1PresvButton.repaint();
    t1DiatonicButton.getProperties().set("moduleBypassed", lastT1Muted);
    t1DiatonicButton.repaint();

    // Tone 2 dimming when muted (-60 dB) per Section 4.2
    setBypassState(t2LevelKnob, false);          // LVL itself is always active
    for (auto* k : { &t2PanKnob, &t2TransKnob, &t2FineKnob, &t2ShiftKnob })
        setBypassState(*k, lastT2Muted);
    t2PresvButton.getProperties().set("moduleBypassed", lastT2Muted);
    t2PresvButton.repaint();
    t2DiatonicButton.getProperties().set("moduleBypassed", lastT2Muted);
    t2DiatonicButton.repaint();

    // CHORD depends on MIDI: while MIDI is OFF, CHORD (and its connector
    // line in paint()) goes low-contrast. Display only; the tune_chord
    // parameter itself is untouched.
    const bool midiOn = (apvts.getRawParameterValue("tune_midi")->load() >= 0.5f);
    tuneChordButton.getProperties().set("moduleBypassed", !midiOn);
    tuneChordButton.repaint();

    repaint();
}

void SDTuneAudioProcessorEditor::updateLimiterIndicator()
{
    // P2-b: the safety limiter's GR is published once per block by the
    // processor (getLimiterGrDb(), 0 dB when idle, positive while
    // reducing). Only the LIM rect is repainted, and only when the
    // lit state changes.
    const bool lit = audioProcessor.getLimiterGrDb() > 0.01f;
    if (lit != lastLimiterLit)
    {
        lastLimiterLit = lit;
        repaint(getHeaderLayout().limRect);
    }
}

void SDTuneAudioProcessorEditor::updateLatencyButtonText()
{
    float v = 0.0f;
    if (auto* p = audioProcessor.getAPVTS().getRawParameterValue("latency_mode"))
        v = p->load();
    const int mode = juce::jlimit(0, 2, static_cast<int>(std::lround(v)));
    static constexpr const char* kLabels[3] = { "LAT 16 ms", "LAT 8 ms", "LAT 4 ms" };
    latencyButton.setButtonText(kLabels[static_cast<size_t>(mode)]);
}

void SDTuneAudioProcessorEditor::applyFixedPalette()
{
    // Fixed Light/Orange palette: no theme switching, just the knob textbox
    // colours for the fixed palette.
    const auto& pal = lookAndFeel.getCurrentPalette();

    for (auto* k : { &tuneSpeedKnob, &nuanceKnob, &amountKnob, &humanizeKnob, &noteTransKnob,
                     &bypLevelKnob, &bypPanKnob, &masterVolKnob,
                     &t1LevelKnob, &t1PanKnob, &t1TransKnob, &t1FineKnob, &t1ShiftKnob,
                     &t2LevelKnob, &t2PanKnob, &t2TransKnob, &t2FineKnob, &t2ShiftKnob })
    {
        k->label.setColour(juce::Label::textColourId, pal.textMain);
        k->slider.setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        // Knob value boxes match the other four plug-ins: baseBg fill,
        // textMain text (textDisabled while the module is bypassed, set in
        // updateVisualStates()).
        k->slider.setColour(juce::Slider::textBoxBackgroundColourId, pal.baseBg);
        k->slider.setColour(juce::Slider::textBoxHighlightColourId, pal.subDecor.withAlpha(0.45f));
        k->slider.setColour(juce::Slider::textBoxTextColourId, pal.textMain);
    }

    sendLookAndFeelChange();
    updateVisualStates();
}

void SDTuneAudioProcessorEditor::timerCallback()
{
    const int curProg = audioProcessor.getCurrentProgram();
    if (curProg != lastObservedProgram)
    {
        // A host program change is the newest event in this tick, so a
        // preset-highlight reset requested before it is stale and must
        // not clear the freshly applied preset's highlight.
        presetToggleDirty.exchange(false, std::memory_order_acq_rel);
        lastObservedProgram = curProg;
        lastPresetIdx = curProg;
        for (int k = 0; k < sdtune::kNumFactoryPresets; ++k)
            presetButtons[static_cast<size_t>(k)].setToggleState(k == curProg, juce::dontSendNotification);
        // Host-driven program change re-derives the scale name from
        // the actual mask (the mask is chromatic unless the scale lock
        // is on; audit fix 2026-12-22).
        refreshScaleNameFromMask();
    }

    // Preset-highlight reset requested by parameterChanged() (audio
    // thread safe flag; handled here on the message thread, before the
    // silence early-return below so it also runs at the 10 Hz idle rate).
    if (presetToggleDirty.exchange(false, std::memory_order_acq_rel) && lastPresetIdx != -1)
    {
        lastPresetIdx = -1;
        for (int k = 0; k < sdtune::kNumFactoryPresets; ++k)
            presetButtons[static_cast<size_t>(k)].setToggleState(false, juce::dontSendNotification);
    }

    // Limiter indicator (P2-b): runs on every tick, silent or not.
    updateLimiterIndicator();

    // Keep A/B indicator synced even if setStateInformation changed
    // slotBActive with identical parameter values.
    const bool isSlotB = audioProcessor.isSlotBActive();
    if (abBtn.getToggleState() != isSlotB)
    {
        abBtn.setButtonText(isSlotB ? "B" : "A");
        abBtn.setToggleState(isSlotB, juce::dontSendNotification);
    }

    if (paramsDirty.exchange(false, std::memory_order_acq_rel))
    {
        updateVisualStates();

        // Catch scale-mask changes that did not go through the editor's
        // own controls (host setStateInformation while the editor is
        // open, host automation of the scale note parameters). Manual
        // note-button edits update lastScaleMaskCache in
        // markScaleCustom(), so they keep their CUSTOM marking.
        const std::array<bool, 12> mask = readScaleMask();
        if (mask != lastScaleMaskCache)
        {
            lastScaleMaskCache = mask;
            refreshScaleNameFromMask();
        }
    }

    const bool silent = audioProcessor.isIdleSilent();
    if (silent)
    {
        if (!isSilentIdle)
        {
            isSilentIdle = true;
            startTimerHz(10);
        }
        checkReviewModeEntry();
        return;
    }

    if (isSilentIdle)
    {
        isSilentIdle = false;
        startTimerHz(60);
    }

    visualizer.pushNewAudioData();
    checkReviewModeEntry();

    const auto pkt = audioProcessor.getLatestTelemetryPacket();
    const bool teleChanged =
        (pkt.voiced != lastTelePacket.voiced)
        || (pkt.tuneMode != lastTelePacket.tuneMode)
        || (std::abs(pkt.pitchInMidi - lastTelePacket.pitchInMidi) > 0.01f)
        || (std::abs(pkt.pitchTargetMidi - lastTelePacket.pitchTargetMidi) > 0.1f);

    if (teleChanged)
    {
        lastTelePacket = pkt;
        // DETECTED / TARGET live in header row 1 now: repaint that row
        // only (the scale name in row 2 does not change with telemetry).
        const float scaleY = static_cast<float>(getHeight()) / static_cast<float>(kBaseHeight);
        repaint(0, 0, getWidth(), juce::roundToInt(static_cast<float>(kHeaderRow1H) * scaleY));
    }
}

void SDTuneAudioProcessorEditor::checkReviewModeEntry()
{
    const bool playing = audioProcessor.isHostPlaying();
    const bool stoppedNow = prevHostPlayingForReview && !playing;
    prevHostPlayingForReview = playing;

    if (visualizer.isReviewMode() || visualizer.isReviewAutoEntrySuppressed()
        || visualizer.getHistoryCount() <= sdtune::PitchVisualizer::kScopePoints)
        return;

    // Only auto-enter REVIEW right after transport stops so live
    // monitoring while stopped does not freeze every 2 s of silence.
    if (stoppedNow)
    {
        visualizer.enterReviewMode();
        return;
    }
    if (playing)
        return;
}

void SDTuneAudioProcessorEditor::rebuildDeckDecorPath()
{
    deckBusStrokePath.clear();
    deckBusViaPath.clear();

    const float scaleX = static_cast<float>(getWidth()) / static_cast<float>(kBaseWidth);
    const float scaleY = static_cast<float>(getHeight()) / static_cast<float>(kBaseHeight);
    const float scale = juce::jmin(scaleX, scaleY);
    const float visH = static_cast<float>(kVisH) * scaleY;
    const float bandBottom = visH + sd::ui::kHeaderBandH * scale;
    // Zone C: horizontal bus line just below the column header bands
    // (ctrlY + 4), above the knob labels (which start at ctrlY + 8 at base
    // size) and 6 px above the piano keys (which start at ctrlY + 10).
    // Pixel-snapped for its kLineSub stroke width.
    const float busY = sd::ui::snapForWidth(bandBottom + 4.0f * scaleY,
                                            sd::ui::strokeWidth(sd::ui::kLineSub, scale));

    const float colXf[4] = {
        0.0f,
        static_cast<float>(kColW1) * scaleX,
        static_cast<float>(kColW1 + kColW234) * scaleX,
        static_cast<float>(kColW1 + kColW234 * 2) * scaleX
    };
    const float colWf[4] = {
        static_cast<float>(kColW1) * scaleX,
        static_cast<float>(kColW234) * scaleX,
        static_cast<float>(kColW234) * scaleX,
        static_cast<float>(kColW234) * scaleX
    };

    deckBusStrokePath.startNewSubPath(4.0f * scaleX, busY);
    deckBusStrokePath.lineTo(static_cast<float>(getWidth()) - 4.0f * scaleX, busY);

    const float viaR = 1.8f * scale; // 3.6 px dia vias
    for (int i = 0; i < 4; ++i)
    {
        // Short vertical stub from the header-band bottom edge to the bus,
        // with a via at each column centre on the bus line.
        const float cx = sd::ui::snapForWidth(colXf[i] + colWf[i] * 0.5f,
                                              sd::ui::strokeWidth(sd::ui::kLineSub, scale));
        deckBusStrokePath.startNewSubPath(cx, bandBottom);
        deckBusStrokePath.lineTo(cx, busY);
        deckBusViaPath.addEllipse(cx - viaR, busY - viaR, viaR * 2.0f, viaR * 2.0f);
    }
    for (int i = 1; i < 4; ++i)
    {
        // Circular vias at the top and bottom ends of each column divider
        // (the top one sits on the bus line; the bottom one near the edge).
        deckBusViaPath.addEllipse(colXf[i] - viaR, busY - viaR, viaR * 2.0f, viaR * 2.0f);
        deckBusViaPath.addEllipse(colXf[i] - viaR,
                                  static_cast<float>(getHeight()) - 5.0f * scaleY - viaR,
                                  viaR * 2.0f, viaR * 2.0f);
    }
}

void SDTuneAudioProcessorEditor::paint(juce::Graphics& g)
{
    const auto& pal    = lookAndFeel.getCurrentPalette();
    const float scaleX = static_cast<float>(getWidth()) / static_cast<float>(kBaseWidth);
    const float scaleY = static_cast<float>(getHeight()) / static_cast<float>(kBaseHeight);

    const float headerH = static_cast<float>(kHeaderRow1H + kHeaderRow2H) * scaleY;
    const float visH    = static_cast<float>(kVisH) * scaleY;
    const auto header = getHeaderLayout();

    // 1. Opaque main background
    g.fillAll(pal.baseBg);

    // 2. Header row 1 (28 px): logo, status badge, DETECTED / TARGET.
    // Priority 19: values on dark fills use textInverted; the DETECTED
    // and TARGET values sit on the white background, so they are textMain.
    g.setColour(pal.textMain);
    g.setFont(lookAndFeel.displayFont(20.0f));
    g.drawFittedText("SD-Tune", header.logoRect, juce::Justification::centredLeft, 1, 0.88f);

    // Capsule Status Badge (TUNE: SCALE / TUNE: MIDI / TUNE: CHORD / THRU (UNVOICED))
    {
        const auto badgeRect = header.statusBadgeRect.toFloat();
        const float badgeCorner = badgeRect.getHeight() * 0.5f;

        juce::String badgeText = "THRU (UNVOICED)";
        const bool voiced = (lastTelePacket.voiced != 0);
        if (voiced)
        {
            switch (lastTelePacket.tuneMode)
            {
                case 1:  badgeText = "TUNE: SCALE"; break;
                case 2:  badgeText = "TUNE: MIDI";  break;
                case 3:  badgeText = "TUNE: CHORD"; break;
                default: badgeText = "TUNE: THRU";  break;
            }
            g.setColour(pal.textInverted);
            g.fillRoundedRectangle(badgeRect, badgeCorner);
            // Priority 19: the voiced badge text was sidebarBg orange on
            // white (2.16:1); textMain keeps the same badge readable.
            g.setColour(pal.textMain);
        }
        else
        {
            g.setColour(pal.headerBandBg);
            g.fillRoundedRectangle(badgeRect, badgeCorner);
            g.setColour(pal.textInverted);
        }
        const juce::Font badgeFont = lookAndFeel.monoFont(11.5f);
        // "THRU (UNVOICED)" is the longest badge text: shorten it to
        // "THRU" when it does not fit the badge even before squeezing.
        if (badgeText == "THRU (UNVOICED)"
            && juce::GlyphArrangement::getStringWidth(badgeFont, badgeText)
               > badgeRect.getWidth() - 10.0f * scaleX)
            badgeText = "THRU";
        g.setFont(badgeFont);
        g.drawFittedText(badgeText, badgeRect.reduced(5.0f * scaleX, 0.0f).toNearestInt(),
                         juce::Justification::centred, 1, 0.88f);
    }

    g.setColour(pal.textMain);
    g.setFont(lookAndFeel.monoFont(10.5f));
    g.drawText("DETECTED", header.detectedLabelRect, juce::Justification::centredLeft, false);
    g.drawText("TARGET", header.targetLabelRect, juce::Justification::centredLeft, false);
    g.setFont(lookAndFeel.displayFont(16.0f));
    g.drawFittedText(getDetectedPitchReadoutCached(), header.detectedValueRect,
                     juce::Justification::centredLeft, 1, 0.88f);
    g.drawFittedText(getTargetNoteReadoutCached(), header.targetValueRect,
                     juce::Justification::centredLeft, 1, 0.88f);

    // 3. Header row 2 (24 px): PITCH SCOPE badge, scale-name readout,
    // range switch, CALIB, LAT, LIM indicator, spec tag. The CALIB and
    // LAT controls are child components placed in resized(); the badge,
    // readout, LIM and spec tag are drawn here.
    g.setColour(pal.textMain);
    g.fillRect(0.0f, headerH - sd::ui::kLineMid * scaleY,
               static_cast<float>(getWidth()), sd::ui::kLineMid * scaleY);

    // PITCH SCOPE capsule badge (same shape as the other plug-ins' upper
    // visualizer headings: headerBandBg fill + textInverted text)
    {
        const auto scopeBadgeRect = header.titleRect.toFloat()
                                   .withHeight(18.0f * scaleY)
                                   .withCentre(header.titleRect.toFloat().getCentre());
        g.setColour(pal.headerBandBg);
        g.fillRoundedRectangle(scopeBadgeRect, scopeBadgeRect.getHeight() * 0.5f);
        g.setColour(pal.textInverted);
        g.setFont(lookAndFeel.displayFont(11.5f));
        g.drawFittedText("PITCH SCOPE", scopeBadgeRect.reduced(4.0f * scaleX, 0.0f).toNearestInt(),
                         juce::Justification::centred, 1, 0.65f);
    }

    // Header readout shows the current scale name. Long names fall back
    // to the preset name only when they do not fit even squeezed to 0.88.
    {
        const juce::Font scaleFont = lookAndFeel.monoFont(12.0f);
        juce::String scaleText = getScaleNameText();
        // Priority 4: at the minimum size the 10.5 px font floor
        // widens this readout (78 px rect), so the preset-only
        // fallback triggers earlier and the fitted squeeze may go
        // to 0.80 instead of truncating the preset name.
        if (juce::GlyphArrangement::getStringWidth(scaleFont, scaleText) * 0.85f
                > static_cast<float>(header.readoutRect.getWidth()))
            scaleText = getScalePresetShortName(lastScalePresetIdx);
        // The badge block above leaves textInverted (white) set; the
        // readout sits on the white header background, so restore the
        // main text colour before drawing.
        g.setColour(pal.textMain);
        g.setFont(scaleFont);
        g.drawFittedText(scaleText, header.readoutRect, juce::Justification::centredLeft, 1, 0.80f);
    }

    // LIM indicator (P2-b): small pill in the free space of row 2. Lit
    // (mainAccent fill) while the safety limiter is reducing
    // (GR > 0.01 dB); idle it is an outline with dimmed text.
    {
        const auto limRect = header.limRect.toFloat();
        const float limCorner = limRect.getHeight() * 0.5f;
        if (lastLimiterLit)
        {
            g.setColour(pal.mainAccent);
            g.fillRoundedRectangle(limRect, limCorner);
            g.setColour(pal.textMain);
        }
        else
        {
            g.setColour(pal.borderLine);
            g.drawRoundedRectangle(limRect, limCorner, sd::ui::strokeWidth(sd::ui::kLineSub, scaleX));
            g.setColour(pal.textDisabled);
        }
        g.setFont(lookAndFeel.monoFont(10.5f));
        g.drawFittedText("LIM", limRect.toNearestInt(), juce::Justification::centred, 1, 0.88f);
    }

    // Spec tag, right-aligned in row 2 (moved from the sidebar):
    // headerBandBg band with textInverted text, as before.
    {
        const auto tagRect = header.specTagRect.toFloat();
        const auto bandRect = tagRect.withHeight(18.0f * scaleY).withCentre(tagRect.getCentre());
        g.setColour(pal.headerBandBg);
        g.fillRect(bandRect);
        g.setColour(pal.textInverted);
        g.setFont(lookAndFeel.monoFont(10.5f));
#ifdef JucePlugin_VersionString
        const juce::String specTagText = "v" + juce::String(JucePlugin_VersionString) + " // YIN + PSOLA";
#else
        const juce::String specTagText = "v1.2.0 // YIN + PSOLA";
#endif
        g.drawFittedText(specTagText,
                         bandRect.reduced(3.0f * scaleX, 0.0f).toNearestInt(),
                         juce::Justification::centred, 1, 0.80f);
    }

    // 4. Visualizer/Control Horizontal Divider & 4-Column Dividers
    // (kLineMid thick, centred on the boundary)
    g.setColour(pal.textMain);
    g.fillRect(0.0f, visH - sd::ui::kLineMid * scaleY * 0.5f,
               static_cast<float>(getWidth()), sd::ui::kLineMid * scaleY);

    const float ctrlX = 0.0f;
    const float colXf[4] = {
        ctrlX,
        ctrlX + static_cast<float>(kColW1) * scaleX,
        ctrlX + static_cast<float>(kColW1 + kColW234) * scaleX,
        ctrlX + static_cast<float>(kColW1 + kColW234 * 2) * scaleX
    };
    const float colWf[4] = {
        static_cast<float>(kColW1) * scaleX,
        static_cast<float>(kColW234) * scaleX,
        static_cast<float>(kColW234) * scaleX,
        static_cast<float>(kColW234) * scaleX
    };

    for (int i = 1; i < 4; ++i)
        g.fillRect(colXf[i] - sd::ui::kLineMid * scaleX * 0.5f, visH,
                   sd::ui::kLineMid * scaleX, static_cast<float>(getHeight()) - visH);

    // 5. 4 Solid Header Bands (kHeaderBandH, uniform scale), 45-degree
    // chamfered top-right corner
    const float scale = juce::jmin(scaleX, scaleY);
    const float bandH = sd::ui::kHeaderBandH * scale;
    const float bandY = visH;
    const char* colTitles[4] = {
        "1. SCALE & TUNE TO",
        "2. CORRECTION & MIX",
        "3. TONE 1 (MAIN)",
        "4. TONE 2 (HARMONY)"
    };
    for (int i = 0; i < 4; ++i)
    {
        const auto bandRect = juce::Rectangle<float>(colXf[i] + 4.0f * scaleX,
                                                     bandY,
                                                     colWf[i] - 8.0f * scaleX,
                                                     bandH);
        // Header bands stay headerBandBg even while the module is muted
        // (TONE 1 / TONE 2), so the section titles keep their contrast.
        g.setColour(pal.headerBandBg);
        sd::ui::drawChamferedRect(g, bandRect, sd::ui::kChamfer * scale);

        g.setColour(pal.textInverted);
        g.setFont(lookAndFeel.displayFont(12.5f));
        g.drawFittedText(colTitles[i], bandRect.reduced(5.0f * scaleX, 0.0f).toNearestInt(),
                         juce::Justification::centredLeft, 1, 0.88f);
    }

    // Zone C: horizontal bus line below the header bands with a stub + via
    // at each column centre and vias at the divider ends (cached in
    // resized()). The piano keys start 6 px below the bus line now
    // (ctrlY + 10 vs busY ctrlY + 4), so it no longer runs behind them.
    if (deckBusStrokePath.isEmpty())
        rebuildDeckDecorPath();
    g.setColour(pal.borderLine);
    g.strokePath(deckBusStrokePath, sd::ui::strokeType(sd::ui::kLineSub, scale));
    g.setColour(pal.mainAccent);
    g.fillPath(deckBusViaPath);

    // MIDI -> CHORD connector line: CHORD depends on MIDI, so the 10 px
    // gap between the two buttons carries a horizontal trace with a via
    // at each end. MainAccent while MIDI is ON, low-contrast
    // textDisabled while OFF (the CHORD button dims the same way in
    // updateVisualStates()). The vias sit just inside the gap so the
    // buttons (drawn after this paint) do not cover them.
    {
        const auto midiBounds = tuneMidiButton.getBounds();
        const auto chordBounds = tuneChordButton.getBounds();
        if (! midiBounds.isEmpty() && ! chordBounds.isEmpty())
        {
            const bool midiOn = tuneMidiButton.getToggleState();
            const float cy = static_cast<float>(midiBounds.getCentreY());
            const float x0 = static_cast<float>(midiBounds.getRight());
            const float x1 = static_cast<float>(chordBounds.getX());
            const float viaR = 1.8f * scale;
            const juce::Colour lineCol = midiOn ? pal.mainAccent : pal.textDisabled;
            g.setColour(lineCol);
            g.drawLine(x0, cy, x1, cy, sd::ui::strokeWidth(sd::ui::kLineSub, scale));
            const float viaCx0 = x0 + 1.0f * scale + viaR;
            const float viaCx1 = x1 - 1.0f * scale - viaR;
            g.fillEllipse(viaCx0 - viaR, cy - viaR, viaR * 2.0f, viaR * 2.0f);
            g.fillEllipse(viaCx1 - viaR, cy - viaR, viaR * 2.0f, viaR * 2.0f);
        }
    }
}

void SDTuneAudioProcessorEditor::resized()
{
    const float scaleX = static_cast<float>(getWidth()) / static_cast<float>(kBaseWidth);
    const float scaleY = static_cast<float>(getHeight()) / static_cast<float>(kBaseHeight);
    const float scale  = juce::jmin(scaleX, scaleY);
    lookAndFeel.setUiScale(scale);

    rebuildDeckDecorPath();

    const int visH = juce::roundToInt(static_cast<float>(kVisH) * scaleY);

    // Two-row header controls
    {
        const auto header = getHeaderLayout();
        range14Button.setBounds(header.range14Rect);
        range24Button.setBounds(header.range24Rect);
        abBtn.setBounds(header.abRect);
        for (int i = 0; i < sdtune::kNumFactoryPresets; ++i)
            presetButtons[static_cast<size_t>(i)].setBounds(header.presetRects[static_cast<size_t>(i)]);
        calibControl.setBounds(header.calibRect);
        latencyButton.setBounds(header.latencyRect);
    }

    // Piano roll canvas below the two-row header (full width now)
    visualizer.setBounds(0, juce::roundToInt(static_cast<float>(kHeaderRow1H + kHeaderRow2H) * scaleY),
                         getWidth(), juce::roundToInt(static_cast<float>(kCanvasH) * scaleY));

    // Control deck: header band 18 (kHeaderBandH, uniform scale) + 2 rows
    // + bottom margin 14. Rows are measured from the band's bottom edge,
    // so they absorb the band-height change (22 -> 18).
    const int ctrlX = 0;
    const int ctrlY = visH + juce::roundToInt(sd::ui::kHeaderBandH * scale);
    const int ctrlH = getHeight() - ctrlY - juce::roundToInt(static_cast<float>(kBottomMargin) * scaleY);
    const int rowH  = ctrlH / 2;

    const int colX[4] = {
        ctrlX,
        ctrlX + juce::roundToInt(static_cast<float>(kColW1) * scaleX),
        ctrlX + juce::roundToInt(static_cast<float>(kColW1 + kColW234) * scaleX),
        ctrlX + juce::roundToInt(static_cast<float>(kColW1 + kColW234 * 2) * scaleX)
    };
    const int colW[4] = {
        juce::roundToInt(static_cast<float>(kColW1) * scaleX),
        juce::roundToInt(static_cast<float>(kColW234) * scaleX),
        juce::roundToInt(static_cast<float>(kColW234) * scaleX),
        juce::roundToInt(static_cast<float>(kColW234) * scaleX)
    };

    // Knob cell: label 16 + rotary 50 (outer ~48) + value box 74x16.
    // Column 2 cells are 60 px wide at base size, columns 3/4 are 80 px.
    // The value box width is capped at the cell width, so it never
    // overflows its column.
    auto placeKnob = [this, scaleX, scaleY](LabeledKnob& k, juce::Rectangle<int> cell)
    {
        // Priority 4: label and value-box heights carry a 14 px
        // floor so the floored 10.5 px fonts keep their padding at
        // the minimum size (column 2 cell 45x73 px there: 14 + 38 +
        // 14 = 66 plus padding). The value-box width stays capped at
        // the cell width; the longest value text ("-12.0 dB", 8 mono
        // characters, about 50 px at base size) fits the 60 px cell,
        // but can clip in the 45 px minimum-size cell, as before
        // (48 px cell) — a pre-existing constraint, not a new one.
        const int lblH = juce::roundToInt(juce::jmax(16.0f * scaleY, 14.0f));
        const int valH = juce::roundToInt(juce::jmax(16.0f * scaleY, 14.0f));
        const int knobPx = juce::roundToInt(50.0f * juce::jmin(scaleX, scaleY));
        const int topPad = (cell.getHeight() - (lblH + knobPx + valH)) / 2;
        k.label.setFont(lookAndFeel.monoFont(11.5f));
        k.label.setBounds(cell.getX(), cell.getY() + topPad, cell.getWidth(), lblH);
        k.slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false,
                                 juce::jmin(cell.getWidth(), juce::roundToInt(74.0f * scaleX)), valH);
        k.slider.setBounds(cell.getX(), cell.getY() + topPad + lblH, cell.getWidth(), knobPx + valH);
    };

    // Column 1: SCALE & TUNE TO
    {
        const int innerX = colX[0] + juce::roundToInt(8.0f * scaleX);
        const int innerW = colW[0] - juce::roundToInt(16.0f * scaleX); // 224

        // Row 0: one-piece piano keyboard. White keys are 88 px high,
        // starting at ctrlY + 10 (6 px below the deck bus line at
        // ctrlY + 4); black keys are 52 px high (about 59% of the white
        // keys) and overlap the top of the white keys. Black keys are
        // added after the white keys, so they draw on top; their
        // narrower width leaves the white keys clickable beside them.
        const int keyY = ctrlY + juce::roundToInt(10.0f * scaleY);
        const int whiteH = juce::roundToInt(88.0f * scaleY);
        const int blackH = juce::roundToInt(52.0f * scaleY);

        const float wkW = static_cast<float>(innerW) / 7.0f; // 32 px white keys
        const int   bkW = juce::roundToInt(wkW * 0.70f); // black keys narrower than white keys

        // White keys indices in 12 notes: C=0, D=2, E=4, F=5, G=7, A=9, B=11
        static constexpr std::array<int, 7> kWhiteIndices = { 0, 2, 4, 5, 7, 9, 11 };
        for (int w = 0; w < 7; ++w)
        {
            const int x0 = innerX + juce::roundToInt(static_cast<float>(w) * wkW);
            const int wInt = juce::roundToInt(wkW) - 1;
            scaleNoteButtons[static_cast<size_t>(kWhiteIndices[static_cast<size_t>(w)])].setBounds(
                x0, keyY, wInt, whiteH);
        }

        // Black keys: C#=1 between 0/1, D#=3 between 1/2, F#=6 between 3/4, G#=8 between 4/5, A#=10 between 5/6
        struct BlackPos { int idx; float boundary; };
        static constexpr std::array<BlackPos, 5> kBlackPositions = {
            BlackPos{ 1, 1.0f }, BlackPos{ 3, 2.0f },
            BlackPos{ 6, 4.0f }, BlackPos{ 8, 5.0f }, BlackPos{ 10, 6.0f }
        };
        for (const auto& bp : kBlackPositions)
        {
            const int cx = innerX + juce::roundToInt(bp.boundary * wkW);
            scaleNoteButtons[static_cast<size_t>(bp.idx)].setBounds(
                cx - bkW / 2, keyY, bkW, blackH);
        }

        // Row 1: SCALE PRESET + LOCK (top half) + SCALE/MIDI/CHORD (bottom half).
        // The PRESET/LOCK boundary (146/156) aligns with the MIDI/CHORD
        // boundary (146/156) at base size.
        const int row1Y = ctrlY + rowH;
        const int halfH = rowH / 2;
        const int presetBtnH = juce::roundToInt(32.0f * scaleY);
        // Audit fix 2026-12-22 (P0/P1): the scale lock toggle shares
        // the top half with SCALE PRESET.
        const int lockBtnW = juce::roundToInt(68.0f * scaleX);
        const int presetGap = juce::roundToInt(10.0f * scaleX);
        scalePresetButton.setBounds(innerX, row1Y + (halfH - presetBtnH) / 2, innerW - lockBtnW - presetGap, presetBtnH);
        scaleLockButton.setBounds(innerX + innerW - lockBtnW, row1Y + (halfH - presetBtnH) / 2, lockBtnW, presetBtnH);

        const int modeBtnH = juce::roundToInt(34.0f * scaleY);
        const int modeBtnW = juce::roundToInt(68.0f * scaleX);
        const int modeGap = (innerW - modeBtnW * 3) / 2;
        const int modeY = row1Y + halfH + (halfH - modeBtnH) / 2;
        tuneScaleButton.setBounds(innerX, modeY, modeBtnW, modeBtnH);
        tuneMidiButton.setBounds(innerX + modeBtnW + modeGap, modeY, modeBtnW, modeBtnH);
        tuneChordButton.setBounds(innerX + (modeBtnW + modeGap) * 2, modeY, modeBtnW, modeBtnH);
    }

    // Column 2: CORRECTION & MIX (4 knobs per row)
    {
        const int cellW = colW[1] / 4;
        auto row0 = juce::Rectangle<int>(colX[1], ctrlY, colW[1], rowH);
        placeKnob(tuneSpeedKnob, row0.removeFromLeft(cellW));
        placeKnob(nuanceKnob,    row0.removeFromLeft(cellW));
        placeKnob(amountKnob,    row0.removeFromLeft(cellW));
        placeKnob(humanizeKnob,  row0);

        auto row1 = juce::Rectangle<int>(colX[1], ctrlY + rowH, colW[1], rowH);
        placeKnob(noteTransKnob, row1.removeFromLeft(cellW));
        placeKnob(bypLevelKnob,  row1.removeFromLeft(cellW));
        placeKnob(bypPanKnob,    row1.removeFromLeft(cellW));
        placeKnob(masterVolKnob, row1);
    }

    // Column 3: TONE 1 (MAIN)
    {
        const int cellW = colW[2] / 3;
        auto row0 = juce::Rectangle<int>(colX[2], ctrlY, colW[2], rowH);
        placeKnob(t1LevelKnob, row0.removeFromLeft(cellW));
        placeKnob(t1PanKnob,   row0.removeFromLeft(cellW));
        placeKnob(t1TransKnob, row0);

        auto row1 = juce::Rectangle<int>(colX[2], ctrlY + rowH, colW[2], rowH);
        placeKnob(t1FineKnob,  row1.removeFromLeft(cellW));
        placeKnob(t1ShiftKnob, row1.removeFromLeft(cellW));
        auto btnCell = juce::Rectangle<int>(colX[2] + cellW * 2, ctrlY + rowH, cellW, rowH);
        const int btnW = juce::roundToInt(56.0f * scaleX);
        const int btnH = juce::roundToInt(24.0f * scaleY);
        const int btnGap = juce::roundToInt(4.0f * scaleY);
        const int totalH = btnH * 2 + btnGap;
        const int by0 = btnCell.getY() + (btnCell.getHeight() - totalH) / 2;
        const int bx0 = btnCell.getX() + (btnCell.getWidth() - btnW) / 2;
        t1PresvButton.setBounds(bx0, by0, btnW, btnH);
        t1DiatonicButton.setBounds(bx0, by0 + btnH + btnGap, btnW, btnH);
    }

    // Column 4: TONE 2 (HARMONY)
    {
        const int cellW = colW[3] / 3;
        auto row0 = juce::Rectangle<int>(colX[3], ctrlY, colW[3], rowH);
        placeKnob(t2LevelKnob, row0.removeFromLeft(cellW));
        placeKnob(t2PanKnob,   row0.removeFromLeft(cellW));
        placeKnob(t2TransKnob, row0);

        auto row1 = juce::Rectangle<int>(colX[3], ctrlY + rowH, colW[3], rowH);
        placeKnob(t2FineKnob,  row1.removeFromLeft(cellW));
        placeKnob(t2ShiftKnob, row1.removeFromLeft(cellW));
        auto btnCell = juce::Rectangle<int>(colX[3] + cellW * 2, ctrlY + rowH, cellW, rowH);
        const int btnW = juce::roundToInt(56.0f * scaleX);
        const int btnH = juce::roundToInt(24.0f * scaleY);
        const int btnGap = juce::roundToInt(4.0f * scaleY);
        const int totalH = btnH * 2 + btnGap;
        const int by0 = btnCell.getY() + (btnCell.getHeight() - totalH) / 2;
        const int bx0 = btnCell.getX() + (btnCell.getWidth() - btnW) / 2;
        t2PresvButton.setBounds(bx0, by0, btnW, btnH);
        t2DiatonicButton.setBounds(bx0, by0 + btnH + btnGap, btnW, btnH);
    }
}
