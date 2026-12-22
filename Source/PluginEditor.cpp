#include "PluginEditor.h"
#include <cmath>

namespace
{
// Layout spec (base window 960x600, aspect 16:10):
//   sidebar 164 | piano roll 796x372 (62%) = header 26 + canvas 346
//   control deck 784x228 (38%) = header band 18 (sd::ui::kHeaderBandH)
//     + 2 rows x 98 + bottom margin 14
constexpr int kBaseWidth    = 960;
constexpr int kBaseHeight   = 600;
constexpr int kSidebarW     = 164;
constexpr int kHeaderH      = 26;
constexpr int kCanvasH      = 346;
constexpr int kVisH         = kHeaderH + kCanvasH; // 372
constexpr int kRowH         = 98;
constexpr int kBottomMargin = 14;
constexpr int kColW1        = 208;
constexpr int kColW234      = 192;

double parseStandardUnitValue(const juce::String& text)
{
    return text.trim().getDoubleValue();
}

juce::String formatDetectedPitchReadout(const sdtune::PitchPacket& pkt)
{
    if (pkt.voiced == 0 || pkt.pitchInMidi <= 0.0f)
        return "--- --c";

    const int nearest = juce::roundToInt(pkt.pitchInMidi);
    const int cents = juce::roundToInt((pkt.pitchInMidi - static_cast<float>(nearest)) * 100.0f);
    const juce::String sign = (cents >= 0) ? "+" : "";
    return sdtune::formatMidiNoteName(nearest) + " " + sign + juce::String(cents) + "c";
}

juce::String formatTargetNoteReadout(const sdtune::PitchPacket& pkt, float calibHz)
{
    const juce::String hzStr = " (" + juce::String(calibHz, 0) + " Hz)";
    if (pkt.voiced == 0 || pkt.pitchTargetMidi <= 0.0f)
        return "---" + hzStr;

    const int targetNote = juce::roundToInt(pkt.pitchTargetMidi);
    return sdtune::formatMidiNoteName(targetNote) + hzStr;
}
} // namespace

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

    // Top-right 6 Factory Preset Pills (short labels fit the 26 px header bar;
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

    // Formatters
    auto fmtPct  = [](double v) { return juce::String(v, 1) + " %"; };
    auto fmtPan  = [](double v)
    {
        const int iv = juce::roundToInt(v);
        if (iv == 0) return juce::String("C");
        return (iv < 0 ? "L" : "R") + juce::String(std::abs(iv));
    };
    auto parsePan = [](const juce::String& text) -> double
    {
        auto t = text.trim().toUpperCase();
        if (t == "C" || t == "0") return 0.0;
        if (t.startsWith("L")) return -t.substring(1).getDoubleValue();
        if (t.startsWith("R")) return  t.substring(1).getDoubleValue();
        return t.getDoubleValue();
    };
    auto fmtDb = [](double v)
    {
        if (v <= -59.9) return juce::String("MUTE");
        if (std::abs(v) < 0.05) v = 0.0; // suppress "-0.0 dB"
        return juce::String(v, 1) + " dB";
    };
    auto parseDb = [](const juce::String& text) -> double
    {
        if (text.trim().equalsIgnoreCase("MUTE")) return -60.0;
        return text.trim().getDoubleValue();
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

    // Column 2: CORRECTION & MIX (SPEED / NUANCE / AMOUNT + BYP LVL / BYP PAN / MASTER)
    setupKnob(tuneSpeedKnob, "tune_speed", "SPEED",  false, fmtPct, parseStandardUnitValue);
    setupKnob(nuanceKnob,    "nuance",     "NUANCE", false, fmtPct, parseStandardUnitValue);
    setupKnob(amountKnob,    "amount",     "AMOUNT", false, fmtPct, parseStandardUnitValue);
    setupKnob(bypLevelKnob,  "byp_level",  "BYP LVL", false, fmtDb, parseDb);
    setupKnob(bypPanKnob,    "byp_pan",    "BYP PAN", true,  fmtPan, parsePan);
    setupKnob(masterVolKnob, "master_vol", "MASTER",  true,
              [](double v)
              {
                  if (std::abs(v) < 0.05) v = 0.0; // suppress "-0.0 dB"
                  return (v > 0.05 ? "+" : "") + juce::String(v, 1) + " dB";
              }, parseStandardUnitValue);

    // Column 3: TONE 1 (MAIN)
    setupKnob(t1LevelKnob, "t1_level", "LEVEL", false, fmtDb, parseDb);
    setupKnob(t1PanKnob,   "t1_pan",   "PAN",   true,  fmtPan, parsePan);
    setupKnob(t1TransKnob, "t1_trans", "TRANS", true,  fmtTrans, parseStandardUnitValue);
    setupKnob(t1FineKnob,  "t1_fine",  "FINE",  true,  fmtFine, parseStandardUnitValue);
    setupKnob(t1ShiftKnob, "t1_shift", "SHIFT", true,  fmtShift, parseStandardUnitValue);
    setupToggleButton(t1PresvButton, "t1_presv", "PRESV", false, t1PresvAttachment);

    // Column 4: TONE 2 (HARMONY)
    setupKnob(t2LevelKnob, "t2_level", "LEVEL", false, fmtDb, parseDb);
    setupKnob(t2PanKnob,   "t2_pan",   "PAN",   true,  fmtPan, parsePan);
    setupKnob(t2TransKnob, "t2_trans", "TRANS", true,  fmtTrans, parseStandardUnitValue);
    setupKnob(t2FineKnob,  "t2_fine",  "FINE",  true,  fmtFine, parseStandardUnitValue);
    setupKnob(t2ShiftKnob, "t2_shift", "SHIFT", true,  fmtShift, parseStandardUnitValue);
    setupToggleButton(t2PresvButton, "t2_presv", "PRESV", false, t2PresvAttachment);

    // Audit fix 2026-12-22 (P2): latency mode cycler in the sidebar
    // (replaces the static "16.0 ms PDC" micro-tag). Click cycles
    // 16 -> 8 -> 4 ms; switching re-initialises the DSP, so the host
    // re-compensates to the new delay.
    latencyButton.setClickingTogglesState(false);
    latencyButton.setComponentID("latency_mode");
    latencyButton.setTooltip("Latency mode: click to cycle 16 ms (default) -> 8 ms -> 4 ms. Switching re-initialises the DSP.");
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
    for (auto* k : { &tuneSpeedKnob, &nuanceKnob, &amountKnob, &bypLevelKnob, &bypPanKnob, &masterVolKnob,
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
    const int sidebarW = juce::roundToInt(static_cast<float>(kSidebarW) * scaleX);
    const int headerH  = juce::roundToInt(static_cast<float>(kHeaderH) * scaleY);
    const int ctrlH    = juce::roundToInt(20.0f * scaleY);
    const int ctrlY    = (headerH - ctrlH) / 2;

    HeaderLayout layout;
    int x = sidebarW + juce::roundToInt(8.0f * scaleX);
    // PITCH SCOPE capsule badge (100 px: badge fill + fitted display text)
    layout.titleRect = { x, 0, juce::roundToInt(100.0f * scaleX), headerH };
    x = layout.titleRect.getRight() + juce::roundToInt(4.0f * scaleX);
    // Scale-name readout: 104 px (measured: the longest preset-only name,
    // "MAJOR PENTATONIC", needs 100.3 px at 12 px Medium squeezed to 0.88)
    layout.readoutRect = { x, 0, juce::roundToInt(104.0f * scaleX), headerH };
    x = layout.readoutRect.getRight() + juce::roundToInt(8.0f * scaleX);

    const int rangeW = juce::roundToInt(36.0f * scaleX);
    const int rangeGap = juce::roundToInt(4.0f * scaleX);
    layout.range14Rect = { x, ctrlY, rangeW, ctrlH };
    layout.range24Rect = { x + rangeW + rangeGap, ctrlY, rangeW, ctrlH };
    x = layout.range24Rect.getRight() + juce::roundToInt(8.0f * scaleX);

    // A/B slot button (28 px wide) sits between the range switch and the
    // preset pills; the pills shrink to the remaining width.
    const int abW = juce::roundToInt(28.0f * scaleX);
    layout.abRect = { x, ctrlY, abW, ctrlH };
    x = layout.abRect.getRight() + juce::roundToInt(8.0f * scaleX);

    // Preset pills take the remaining width up to the right edge (CALIB moved
    // to the sidebar): pill width is ~73 px at base size
    const int pillsX = x;
    const int pillsW = getWidth() - juce::roundToInt(8.0f * scaleX) - pillsX;
    const int pillGap = juce::roundToInt(4.0f * scaleX);
    const int pillW = (pillsW - pillGap * (sdtune::kNumFactoryPresets - 1)) / sdtune::kNumFactoryPresets;
    for (int i = 0; i < sdtune::kNumFactoryPresets; ++i)
        layout.presetRects[static_cast<size_t>(i)] = { pillsX + i * (pillW + pillGap), ctrlY, pillW, ctrlH };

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
    // Record the post-toggle mask so the timer's external-change
    // detection does not immediately re-derive (and possibly
    // un-custom) the name for a manual note-button edit.
    lastScaleMaskCache = readScaleMask();
    if (! scaleNameIsCustom)
    {
        scaleNameIsCustom = true;
        repaint(getHeaderLayout().readoutRect);
    }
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

    if (!isApplyingPreset.load(std::memory_order_acquire) && parameterID != "calib")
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
    // Cache key at the parameter's 0.1 Hz resolution: keying on the
    // rounded integer left the displayed Hz up to ~1 Hz stale within
    // one integer band.
    const int calibTenths = juce::roundToInt(lastCalibHz * 10.0f);

    // The displayed text is a pure function of (voiced, targetNote, calibHz).
    if (static_cast<int>(pkt.voiced) != cachedTargetVoiced
        || targetNote != cachedTargetNote || calibTenths != cachedTargetCalibHz)
    {
        cachedTargetNoteStr = formatTargetNoteReadout(pkt, lastCalibHz);
        cachedTargetVoiced = static_cast<int>(pkt.voiced);
        cachedTargetNote = targetNote;
        cachedTargetCalibHz = calibTenths;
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

    lastCalibHz = apvts.getRawParameterValue("calib")->load();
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
        k.slider.getProperties().set("moduleBypassed", bypassed);
        k.label.setColour(juce::Label::textColourId, bypassed ? pal.textDisabled : pal.textMain);
        k.slider.setColour(juce::Slider::textBoxTextColourId, bypassed ? pal.textDisabled : pal.textMain);
        k.slider.repaint();
    };

    // Correction & Mix knobs keep active color
    for (auto* k : { &tuneSpeedKnob, &nuanceKnob, &amountKnob, &masterVolKnob })
        setBypassState(*k, false);
    setBypassState(bypLevelKnob, false);         // LVL itself is always active
    setBypassState(bypPanKnob, lastBypMuted);    // PAN dims when LVL is MUTE

    // Tone 1 dimming when muted (-60 dB)
    setBypassState(t1LevelKnob, false);
    for (auto* k : { &t1PanKnob, &t1TransKnob, &t1FineKnob, &t1ShiftKnob })
        setBypassState(*k, lastT1Muted);
    t1PresvButton.getProperties().set("moduleBypassed", lastT1Muted);
    t1PresvButton.repaint();

    // Tone 2 dimming when muted (-60 dB) per Section 4.2
    setBypassState(t2LevelKnob, lastT2Muted);
    for (auto* k : { &t2PanKnob, &t2TransKnob, &t2FineKnob, &t2ShiftKnob })
        setBypassState(*k, lastT2Muted);
    t2PresvButton.getProperties().set("moduleBypassed", lastT2Muted);
    t2PresvButton.repaint();

    repaint();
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

    for (auto* k : { &tuneSpeedKnob, &nuanceKnob, &amountKnob, &bypLevelKnob, &bypPanKnob, &masterVolKnob,
                     &t1LevelKnob, &t1PanKnob, &t1TransKnob, &t1FineKnob, &t1ShiftKnob,
                     &t2LevelKnob, &t2PanKnob, &t2TransKnob, &t2FineKnob, &t2ShiftKnob })
    {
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
        repaint(0, 0, juce::roundToInt(static_cast<float>(kSidebarW) * static_cast<float>(getWidth())
                                       / static_cast<float>(kBaseWidth)), getHeight());
        // The header readout shows the scale name now (no longer the detected
        // pitch), so it is not repainted on telemetry changes
    }
}

void SDTuneAudioProcessorEditor::checkReviewModeEntry()
{
    if (visualizer.isReviewMode() || visualizer.isReviewAutoEntrySuppressed()
        || visualizer.getHistoryCount() <= sdtune::PitchVisualizer::kScopePoints)
        return;

    const uint32_t now = juce::Time::getMillisecondCounter();
    if (now - visualizer.getLastPacketArrivalMs() >= 500
        || now - visualizer.getLastVoicedPacketMs() >= 2000)
        visualizer.enterReviewMode();
}

void SDTuneAudioProcessorEditor::rebuildDeckDecorPath()
{
    deckBusStrokePath.clear();
    deckBusViaPath.clear();

    const float scaleX = static_cast<float>(getWidth()) / static_cast<float>(kBaseWidth);
    const float scaleY = static_cast<float>(getHeight()) / static_cast<float>(kBaseHeight);
    const float scale = juce::jmin(scaleX, scaleY);
    const float sidebarW = static_cast<float>(kSidebarW) * scaleX;
    const float visH = static_cast<float>(kVisH) * scaleY;
    const float bandBottom = visH + sd::ui::kHeaderBandH * scale;
    // Zone C: horizontal bus line just below the column header bands
    // (ctrlY + 4), above the knob labels (which start at ctrlY + 8 at base
    // size). Pixel-snapped for its kLineSub stroke width.
    const float busY = sd::ui::snapForWidth(bandBottom + 4.0f * scaleY,
                                            sd::ui::strokeWidth(sd::ui::kLineSub, scale));

    const float colXf[4] = {
        sidebarW,
        sidebarW + static_cast<float>(kColW1) * scaleX,
        sidebarW + static_cast<float>(kColW1 + kColW234) * scaleX,
        sidebarW + static_cast<float>(kColW1 + kColW234 * 2) * scaleX
    };
    const float colWf[4] = {
        static_cast<float>(kColW1) * scaleX,
        static_cast<float>(kColW234) * scaleX,
        static_cast<float>(kColW234) * scaleX,
        static_cast<float>(kColW234) * scaleX
    };

    deckBusStrokePath.startNewSubPath(sidebarW + 4.0f * scaleX, busY);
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

void SDTuneAudioProcessorEditor::rebuildSidebarDecorPath(float renderScale)
{
    sidebarDecorLightFillPath.clear();
    sidebarDecorSubFillPath.clear();
    sidebarDecorWhite2Path.clear();
    sidebarDecorWhite1Path.clear();
    sidebarDecorSub1Path.clear();
    sidebarDecorWhite15Path.clear();
    sidebarDecorAccentInnerPath.clear();

    // Uniform scale for all decor geometry and stroke widths (the window
    // aspect is fixed, so scaleX == scaleY in practice, but decor must not
    // depend on that). Coordinates below are base-size (960x600) values
    // multiplied by sc; right-anchored elements hang from sbW.
    //
    // The paths are drawn into the sidebar image under an
    // AffineTransform::scale(renderScale), so axis-aligned coordinates are
    // snapped in physical pixel space with snapForWidthScaled(), the snap
    // parity chosen from each line's scaled width (main lines kLineMain,
    // auxiliary lines kLineSub). 45-degree segments keep dx == dy by
    // deriving their endpoints from the snapped horizontal/vertical runs.
    const float scaleX = static_cast<float>(getWidth()) / static_cast<float>(kBaseWidth);
    const float scaleY = static_cast<float>(getHeight()) / static_cast<float>(kBaseHeight);
    const float sc = juce::jmin(scaleX, scaleY);
    const float sbW = static_cast<float>(kSidebarW) * scaleX;

    const float mainW = sd::ui::strokeWidth(sd::ui::kLineMain, sc);
    const float subW  = sd::ui::strokeWidth(sd::ui::kLineSub, sc);
    auto snapMain = [renderScale, mainW](float v) { return sd::ui::snapForWidthScaled(v, mainW, renderScale); };
    auto snapSub  = [renderScale, subW](float v) { return sd::ui::snapForWidthScaled(v, subW, renderScale); };

    auto addVia = [](juce::Path& path, float cx, float cy, float r) {
        path.addEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f);
    };

    // Zone A (sidebar top-right): dense hexagon cell inside a double
    // parallel 45-degree frame with a corner gusset in the chamfer pocket.
    // The title text ("SD-Tune", x = 11..~102) ends well left of the cell
    // (centre x = sbW-22, R = 10 -> x = 132..152 at base size) and the top
    // frame line sits at y = 6, above the title rect (y = 10..37).
    {
        const float cx = sbW - 22.0f * sc;
        const float cy = 24.0f * sc;
        const float rTop = 10.0f * sc;
        // Priority 20: the former headerBandBg cell is now an accent
        // cell (subDecor fill, white outline, mainAccent inner frame).
        sdtune::decor::addRosetteCell(&sidebarDecorSubFillPath, &sidebarDecorLightFillPath,
                              &sidebarDecorWhite15Path, &sidebarDecorAccentInnerPath,
                              { cx, cy }, rTop, true, 3.0f * sc);

        // Main frame line (kLineMain, pixel-snapped) + auxiliary parallel
        // line (kLineSub, subDecor) offset 3.5 px inward. The offset
        // polyline keeps the perpendicular spacing exact through the
        // 45-degree bend. The bend endpoints are derived from the snapped
        // top/right runs so the diagonal keeps dx == dy (14 * sc).
        const float frameTopY = snapMain(6.0f * sc);
        const float frameRightX = snapMain(sbW - 6.0f * sc);
        const float diag = 14.0f * sc;
        const juce::Point<float> framePts[4] = {
            { 100.0f * sc, frameTopY },
            { frameRightX - diag, frameTopY },
            { frameRightX, frameTopY + diag },
            { frameRightX, 118.0f * sc }
        };
        sidebarDecorWhite2Path.startNewSubPath(framePts[0]);
        for (int i = 1; i < 4; ++i)
            sidebarDecorWhite2Path.lineTo(framePts[i]);
        sd::ui::addOffsetPolyline(sidebarDecorSub1Path, framePts, 4, -3.5f * sc);

        // Double gusset in the chamfer pocket (right-angle corner at the
        // frame's top-right, legs 9 / 6 px). The shared gusset takes the
        // inner triangle's perpendicular offset; converted from the
        // former innerLeg form as (leg - innerLeg) / (1 + sqrt(2)).
        const float gussetLeg = 9.0f * sc;
        const float gussetInnerOffset = (gussetLeg - 6.0f * sc) / (1.0f + std::sqrt(2.0f));
        sd::ui::addCornerGusset(sidebarDecorWhite1Path, frameRightX, frameTopY,
                                -1.0f, 1.0f, gussetLeg, true, gussetInnerOffset);
        addVia(sidebarDecorLightFillPath, frameRightX, 118.0f * sc, 2.2f * sc);
    }

    // Zone B (sidebar lower part, below the latency mode button band
    // at y = 240..256): double-line Y-trace with a split gusset, double
    // staircase trace, framed 6-cell honeycomb rosette with fade vias, and
    // parallel bus traces filling the lower sidebar. Nothing here overlaps
    // the title, monitors, CALIB control or the latency button.
    {
        // Y-trace: one trunk splits at 45 degrees into two parallel buses
        // (Tone 1 / Tone 2). Each run is a double line: main kLineMain
        // white on the outside, auxiliary kLineSub subDecor 3.5 px inside
        // it. The centreline is derived from the snapped main-line
        // verticals (trunk main x = centre - 2, branch mains at centre
        // -/+ 2 via the offset helper), so the main line lands on
        // physical pixels while the offset helper keeps the exact 3.5 px
        // perpendicular spacing to the auxiliary line. The 45-degree
        // endpoints are derived from the snapped verticals, keeping
        // dx == dy.
        const float splitY = 282.0f * sc;
        const float cx = snapMain(64.0f * sc) + 2.0f * sc;
        const float branchLX = snapMain(46.0f * sc) + 2.0f * sc;
        const float branchRX = snapMain(82.0f * sc) + 2.0f * sc;
        const juce::Point<float> trunkPts[2] = { { cx, 264.0f * sc }, { cx, splitY } };
        const juce::Point<float> branchLPts[3] = {
            { cx, splitY }, { branchLX, splitY + (cx - branchLX) }, { branchLX, 312.0f * sc }
        };
        const juce::Point<float> branchRPts[3] = {
            { cx, splitY }, { branchRX, splitY + (branchRX - cx) }, { branchRX, 312.0f * sc }
        };
        for (const auto* pts : { trunkPts, branchLPts, branchRPts })
        {
            const int n = (pts == trunkPts) ? 2 : 3;
            sd::ui::addOffsetPolyline(sidebarDecorWhite2Path, pts, n, 2.0f * sc);
            sd::ui::addOffsetPolyline(sidebarDecorSub1Path, pts, n, -1.5f * sc);
        }
        addVia(sidebarDecorLightFillPath, cx, splitY, 2.2f * sc);
        addVia(sidebarDecorLightFillPath, branchLX, splitY + (cx - branchLX), 2.2f * sc);
        addVia(sidebarDecorLightFillPath, branchRX, splitY + (branchRX - cx), 2.2f * sc);
        addVia(sidebarDecorSubFillPath, branchLX, 312.0f * sc, 1.8f * sc);
        addVia(sidebarDecorSubFillPath, branchRX, 312.0f * sc, 1.8f * sc);

        // Triangular gusset in the V pocket below the split point (double
        // triangle, kLineSub white). The apex x and the horizontal base
        // y coordinates are snapped; the remaining points shift by the
        // same deltas so the triangle shape is preserved.
        const float pocketApexX = snapSub(cx);
        const float pocketDx = pocketApexX - cx;
        const float pocketBaseY = snapSub(295.0f * sc);
        const float pocketDy = pocketBaseY - 295.0f * sc;
        sidebarDecorWhite1Path.startNewSubPath(pocketApexX, 287.0f * sc + pocketDy);
        sidebarDecorWhite1Path.lineTo(59.0f * sc + pocketDx, pocketBaseY);
        sidebarDecorWhite1Path.lineTo(73.0f * sc + pocketDx, pocketBaseY);
        sidebarDecorWhite1Path.closeSubPath();
        const float pocketBaseY2 = snapSub(294.0f * sc);
        const float pocketDy2 = pocketBaseY2 - 294.0f * sc;
        sidebarDecorWhite1Path.startNewSubPath(pocketApexX, 289.5f * sc + pocketDy2);
        sidebarDecorWhite1Path.lineTo(62.0f * sc + pocketDx, pocketBaseY2);
        sidebarDecorWhite1Path.lineTo(70.0f * sc + pocketDx, pocketBaseY2);
        sidebarDecorWhite1Path.closeSubPath();

        // Short parallel traces flanking the Y at trunk height, with end
        // vias (main kLineMain and auxiliary kLineSub 3.5 px below it,
        // each snapped for its own width).
        const float flankY = snapMain(272.0f * sc);
        const float flankAuxY = snapSub(flankY + 3.5f * sc);
        const float flankSegs[2][2] = { { 12.0f, 38.0f }, { 94.0f, 140.0f } };
        for (const auto& seg : flankSegs)
        {
            sidebarDecorWhite2Path.startNewSubPath(seg[0] * sc, flankY);
            sidebarDecorWhite2Path.lineTo(seg[1] * sc, flankY);
            sidebarDecorSub1Path.startNewSubPath(seg[0] * sc, flankAuxY);
            sidebarDecorSub1Path.lineTo(seg[1] * sc, flankAuxY);
            addVia(sidebarDecorLightFillPath, seg[1] * sc, flankY, 2.2f * sc);
        }

        // Staircase trace (pitch quantization motif): main kLineSub white
        // line with pixel-snapped horizontal / vertical runs, auxiliary
        // kLineSub subDecor line offset 3.5 px, small via at every corner.
        const float stX[5] = { 12.0f, 44.0f, 84.0f, 124.0f, 152.0f };
        const float stY0 = 330.0f;
        const float stDy = 14.0f;
        const float stairRaw[8][2] = {
            { stX[0], stY0 },             { stX[1], stY0 },
            { stX[1], stY0 + stDy },      { stX[2], stY0 + stDy },
            { stX[2], stY0 + 2.0f * stDy }, { stX[3], stY0 + 2.0f * stDy },
            { stX[3], stY0 + 3.0f * stDy }, { stX[4], stY0 + 3.0f * stDy }
        };
        juce::Point<float> stairPts[8];
        for (int i = 0; i < 8; ++i)
            stairPts[i] = { snapSub(stairRaw[i][0] * sc),
                            snapSub(stairRaw[i][1] * sc) };
        sidebarDecorWhite1Path.startNewSubPath(stairPts[0]);
        for (int i = 1; i < 8; ++i)
            sidebarDecorWhite1Path.lineTo(stairPts[i]);
        sd::ui::addOffsetPolyline(sidebarDecorSub1Path, stairPts, 8, -3.5f * sc);
        for (int i = 1; i < 7; ++i)
            addVia(sidebarDecorLightFillPath, stairPts[i].x, stairPts[i].y, 1.8f * sc);

        // Framed dense honeycomb rosette: 6 cells, uniform R = 11 px,
        // gap = 2.2 px, 2 columns x 3 rows on the exact hex lattice.
        // Priority 20: the centre 2 cells are subDecor accent cells,
        // the surrounding 4 are textInverted cells; every cell has a
        // textInverted outline and a mainAccent inner second frame
        // (no headerBandBg fill). The rosette is enclosed
        // by a double parallel chamfered frame (main kLineMain white, aux
        // kLineSub subDecor 3.5 px inside, chamfer corrected with
        // tan(22.5 deg)) with gussets at the top-left (outside) and
        // bottom-right (inside) corners and a fade via column inside the
        // right side of the frame. All four frame edges are snapped for
        // the main line width.
        const float frameX = snapMain(28.0f * sc);
        const float frameY = snapMain(388.0f * sc);
        const float frameW = snapMain(28.0f * sc + 84.0f * sc) - frameX;
        const float frameH = snapMain(388.0f * sc + 92.0f * sc) - frameY;
        const float frameChamfer = 14.0f * sc;
        sd::ui::addChamferedRectOutline(sidebarDecorWhite2Path, frameX, frameY,
                                        frameW, frameH, frameChamfer);
        sd::ui::addChamferedRectInnerOutline(sidebarDecorSub1Path, frameX, frameY,
                                             frameW, frameH, frameChamfer, 3.5f * sc);
        const float sqrt2p1 = 1.0f + std::sqrt(2.0f);
        sd::ui::addCornerGusset(sidebarDecorWhite1Path, frameX, frameY,
                                -1.0f, -1.0f, 12.0f * sc, true, 4.0f * sc / sqrt2p1);
        sd::ui::addCornerGusset(sidebarDecorWhite1Path,
                                snapSub(frameX + frameW - 3.5f * sc),
                                snapSub(frameY + frameH - 3.5f * sc),
                                -1.0f, -1.0f, 10.0f * sc, true, 3.5f * sc / sqrt2p1);

        const float hexR = 11.0f * sc;
        const float hexGap = 2.2f * sc;
        const juce::Point<float> hexOrigin { 56.0f * sc, 408.0f * sc };
        for (int col = 0; col < 2; ++col)
        {
            for (int row = 0; row < 3; ++row)
            {
                const auto centre = sd::ui::hexCellCenter(hexOrigin, col, row, hexR, hexGap);
                const bool accentCell = (row == 1); // centre 2 cells accent
                sdtune::decor::addRosetteCell(&sidebarDecorSubFillPath, &sidebarDecorLightFillPath,
                                      &sidebarDecorWhite15Path, &sidebarDecorAccentInnerPath,
                                      centre, hexR, accentCell, 3.0f * sc);
            }
        }
        sidebarFadeViaTopA = { 98.0f * sc, 410.0f * sc };

        // Parallel bus traces below the frame: two 45-degree jog runs
        // (main kLineMain white snapped for its width, aux kLineSub
        // subDecor offset 3.5 px) with end vias, a bottom-left corner
        // gusset and a fade via column at the lower right. The second
        // horizontal run of each jog shifts by the first run's snap
        // delta so the 45-degree segment keeps dx == dy (14 * sc).
        const float bus1Y1 = snapMain(500.0f * sc);
        const float bus1Y2 = bus1Y1 + 14.0f * sc;
        const juce::Point<float> bus1Pts[4] = {
            { 12.0f * sc, bus1Y1 },
            { 110.0f * sc, bus1Y1 },
            { 124.0f * sc, bus1Y2 },
            { 152.0f * sc, bus1Y2 }
        };
        const float bus2Y1 = snapMain(550.0f * sc);
        const float bus2Y2 = bus2Y1 - 14.0f * sc;
        const juce::Point<float> bus2Pts[4] = {
            { 12.0f * sc, bus2Y1 },
            { 40.0f * sc, bus2Y1 },
            { 54.0f * sc, bus2Y2 },
            { 152.0f * sc, bus2Y2 }
        };
        for (const auto* pts : { bus1Pts, bus2Pts })
        {
            sidebarDecorWhite2Path.startNewSubPath(pts[0]);
            for (int i = 1; i < 4; ++i)
                sidebarDecorWhite2Path.lineTo(pts[i]);
            sd::ui::addOffsetPolyline(sidebarDecorSub1Path, pts, 4, -3.5f * sc);
            addVia(sidebarDecorLightFillPath, pts[3].x, pts[3].y, 2.2f * sc);
            addVia(sidebarDecorSubFillPath, pts[0].x, pts[0].y, 1.8f * sc);
        }
        sd::ui::addCornerGusset(sidebarDecorWhite1Path, snapSub(10.0f * sc), snapSub(590.0f * sc),
                                1.0f, -1.0f, 14.0f * sc, true, 5.0f * sc / sqrt2p1);
        sidebarFadeViaTopB = { sbW - 18.0f * sc, 552.0f * sc };

        // Density pass (priority 22): the motifs above used to sit as
        // isolated islands with wide empty orange between them (the
        // strip right of the rosette frame, the gaps between the Y,
        // staircase, frame and buses, and the bottom field). The
        // ties below connect them with the existing vocabulary only:
        // double 45-degree traces, honeycomb cells in the priority-20
        // white/subDecor policy, vias and double corner gussets. All
        // geometry goes into the same cached paths, so it is rendered
        // into the sidebar static image with the rest of the decor.
        // Sidebar width and colours are unchanged.
        auto addMainSeg = [this](juce::Point<float> a, juce::Point<float> b) {
            sidebarDecorWhite2Path.startNewSubPath(a);
            sidebarDecorWhite2Path.lineTo(b);
        };
        auto addDoubleSeg = [this, sc](juce::Point<float> a, juce::Point<float> b) {
            const juce::Point<float> pts[2] = { a, b };
            sidebarDecorWhite2Path.startNewSubPath(a);
            sidebarDecorWhite2Path.lineTo(b);
            sd::ui::addOffsetPolyline(sidebarDecorSub1Path, pts, 2, -3.5f * sc);
        };
        auto addCell = [this, sc](float cellCx, float cellCy, float cellR, bool accent) {
            sdtune::decor::addRosetteCell(&sidebarDecorSubFillPath, &sidebarDecorLightFillPath,
                                  &sidebarDecorWhite15Path, &sidebarDecorAccentInnerPath,
                                  { cellCx, cellCy }, cellR, accent, 3.0f * sc);
        };

        const float frameRight = frameX + frameW;
        const float frameBottom = frameY + frameH;

        // Y branches -> staircase: left branch jogs at 45 degrees onto
        // the staircase corner (44, 330); right branch runs straight
        // onto the corner (84, 344).
        {
            const float jogDy = 4.0f * sc; // 45-degree jog: dx == dy
            const juce::Point<float> jogPts[3] = {
                { branchLX, 312.0f * sc },
                { branchLX, 330.0f * sc - jogDy },
                { branchLX - jogDy, 330.0f * sc }
            };
            sidebarDecorWhite2Path.startNewSubPath(jogPts[0]);
            sidebarDecorWhite2Path.lineTo(jogPts[1]);
            sidebarDecorWhite2Path.lineTo(jogPts[2]);
            sd::ui::addOffsetPolyline(sidebarDecorSub1Path, jogPts, 3, -3.5f * sc);
        }
        addDoubleSeg({ branchRX, 312.0f * sc }, { branchRX, 344.0f * sc });
        addVia(sidebarDecorLightFillPath, branchRX, 344.0f * sc, 1.8f * sc);

        // Flank cells beside the Y, tied up to the flank traces.
        addCell(24.0f * sc, 300.0f * sc, 8.0f * sc, false);
        addCell(116.0f * sc, 300.0f * sc, 8.0f * sc, true);
        addMainSeg({ snapMain(24.0f * sc), flankY }, { snapMain(24.0f * sc), 292.0f * sc });
        addMainSeg({ snapMain(116.0f * sc), flankY }, { snapMain(116.0f * sc), 292.0f * sc });
        addVia(sidebarDecorLightFillPath, snapMain(24.0f * sc), flankY, 1.8f * sc);
        addVia(sidebarDecorLightFillPath, snapMain(116.0f * sc), flankY, 1.8f * sc);

        // Staircase -> rosette frame top edge.
        addDoubleSeg({ 56.0f * sc, 344.0f * sc }, { 56.0f * sc, frameY });
        addDoubleSeg({ 98.0f * sc, 358.0f * sc }, { 98.0f * sc, frameY });
        addVia(sidebarDecorLightFillPath, 56.0f * sc, 344.0f * sc, 1.8f * sc);
        addVia(sidebarDecorLightFillPath, 98.0f * sc, 358.0f * sc, 1.8f * sc);
        addVia(sidebarDecorLightFillPath, 56.0f * sc, frameY, 1.8f * sc);
        addVia(sidebarDecorLightFillPath, 98.0f * sc, frameY, 1.8f * sc);

        // Left of the frame: accent cell tied to the frame's left edge.
        addCell(14.0f * sc, 434.0f * sc, 8.0f * sc, true);
        addMainSeg({ snapMain(14.0f * sc), 402.0f * sc }, { snapMain(14.0f * sc), 426.0f * sc });
        addMainSeg({ snapMain(14.0f * sc), 442.0f * sc }, { snapMain(14.0f * sc), 466.0f * sc });
        addMainSeg({ 22.0f * sc, 434.0f * sc }, { frameX, 434.0f * sc });
        addVia(sidebarDecorLightFillPath, snapMain(14.0f * sc), 402.0f * sc, 1.8f * sc);
        addVia(sidebarDecorLightFillPath, snapMain(14.0f * sc), 466.0f * sc, 1.8f * sc);
        addVia(sidebarDecorLightFillPath, frameX, 434.0f * sc, 1.8f * sc);

        // Right of the frame: two cells on a vertical tie, connected
        // to the frame's right edge, with a gusset at the lower right.
        addCell(136.0f * sc, 424.0f * sc, 10.0f * sc, false);
        addCell(136.0f * sc, 456.0f * sc, 10.0f * sc, true);
        addMainSeg({ frameRight, 424.0f * sc }, { 126.0f * sc, 424.0f * sc });
        addMainSeg({ frameRight, 456.0f * sc }, { 126.0f * sc, 456.0f * sc });
        addMainSeg({ snapMain(136.0f * sc), 400.0f * sc }, { snapMain(136.0f * sc), 414.0f * sc });
        addMainSeg({ snapMain(136.0f * sc), 434.0f * sc }, { snapMain(136.0f * sc), 446.0f * sc });
        addMainSeg({ snapMain(136.0f * sc), 466.0f * sc }, { snapMain(136.0f * sc), frameBottom });
        addVia(sidebarDecorLightFillPath, frameRight, 424.0f * sc, 1.8f * sc);
        addVia(sidebarDecorLightFillPath, frameRight, 456.0f * sc, 1.8f * sc);
        addVia(sidebarDecorLightFillPath, snapMain(136.0f * sc), 400.0f * sc, 1.8f * sc);
        addVia(sidebarDecorLightFillPath, snapMain(136.0f * sc), frameBottom, 1.8f * sc);
        sd::ui::addCornerGusset(sidebarDecorWhite1Path, snapSub(152.0f * sc), snapSub(480.0f * sc),
                                -1.0f, -1.0f, 12.0f * sc, true, 4.0f * sc / sqrt2p1);

        // Frame bottom -> bus 1.
        addDoubleSeg({ 56.0f * sc, frameBottom }, { 56.0f * sc, bus1Y1 });
        addDoubleSeg({ 98.0f * sc, frameBottom }, { 98.0f * sc, bus1Y1 });
        addDoubleSeg({ 136.0f * sc, frameBottom }, { 136.0f * sc, bus1Y2 });
        addVia(sidebarDecorLightFillPath, 56.0f * sc, bus1Y1, 1.8f * sc);
        addVia(sidebarDecorLightFillPath, 98.0f * sc, bus1Y1, 1.8f * sc);
        addVia(sidebarDecorLightFillPath, 136.0f * sc, bus1Y2, 1.8f * sc);

        // Bottom field: two vertical buses and a bottom trace frame a
        // pair of cells; a fade via column fills the centre gap
        // between the two buses; a gusset mirrors the bottom-left one
        // (placed clear of the fade via column B rings).
        addDoubleSeg({ 26.0f * sc, bus1Y1 }, { 26.0f * sc, 578.0f * sc });
        addDoubleSeg({ 124.0f * sc, bus1Y2 }, { 124.0f * sc, 578.0f * sc });
        addDoubleSeg({ 26.0f * sc, 578.0f * sc }, { 136.0f * sc, 578.0f * sc });
        addVia(sidebarDecorLightFillPath, 26.0f * sc, bus1Y1, 1.8f * sc);
        addVia(sidebarDecorLightFillPath, 26.0f * sc, bus2Y1, 1.8f * sc);
        addVia(sidebarDecorLightFillPath, 124.0f * sc, bus1Y2, 1.8f * sc);
        addVia(sidebarDecorLightFillPath, 124.0f * sc, bus2Y2, 1.8f * sc);
        addVia(sidebarDecorLightFillPath, 80.0f * sc, 578.0f * sc, 1.8f * sc);
        addCell(64.0f * sc, 562.0f * sc, 9.0f * sc, true);
        addCell(96.0f * sc, 562.0f * sc, 9.0f * sc, false);
        addMainSeg({ 64.0f * sc, 571.0f * sc }, { 64.0f * sc, 578.0f * sc });
        addMainSeg({ 96.0f * sc, 571.0f * sc }, { 96.0f * sc, 578.0f * sc });
        sd::ui::addCornerGusset(sidebarDecorWhite1Path, snapSub(156.0f * sc), snapSub(592.0f * sc),
                                -1.0f, -1.0f, 10.0f * sc, true, 3.5f * sc / sqrt2p1);
        sidebarFadeViaTopC = { 80.0f * sc, 518.0f * sc };
    }
}

void SDTuneAudioProcessorEditor::ensureSidebarStaticImage()
{
    const float scaleX = static_cast<float>(getWidth()) / static_cast<float>(kBaseWidth);
    const float sidebarW = static_cast<float>(kSidebarW) * scaleX;
    const float renderScale = juce::jlimit(1.0f, 4.0f,
        juce::Component::getApproximateScaleFactorForComponent(this));

    if (sidebarStaticImage.isValid()
        && sidebarCacheW == getWidth() && sidebarCacheH == getHeight()
        && std::abs(sidebarCacheRenderScale - renderScale) < 1e-6f)
    {
        return;
    }

    // The decor paths depend on the size and on the render scale (their
    // coordinates are snapped in physical pixels); rebuild them first so
    // the image always matches the current bounds and display scale.
    rebuildSidebarDecorPath(renderScale);

    sidebarCacheW = getWidth();
    sidebarCacheH = getHeight();
    sidebarCacheRenderScale = renderScale;

    const float scaleY = static_cast<float>(getHeight()) / static_cast<float>(kBaseHeight);
    rebuildSidebarStaticImage(sidebarW, scaleX, scaleY, renderScale);
}

void SDTuneAudioProcessorEditor::rebuildSidebarStaticImage(float sidebarW, float scaleX, float scaleY, float renderScale)
{
    const int imgW = juce::roundToInt(sidebarW * renderScale);
    const int imgH = juce::roundToInt(static_cast<float>(getHeight()) * renderScale);
    if (imgW < 8 || imgH < 8)
    {
        sidebarStaticImage = {};
        return;
    }

    sidebarStaticImage = juce::Image(juce::Image::RGB, imgW, imgH, true);
    juce::Graphics g(sidebarStaticImage);
    g.addTransform(juce::AffineTransform::scale(renderScale, renderScale));

    const auto& pal = lookAndFeel.getCurrentPalette();
    const float scale = juce::jmin(scaleX, scaleY);
    const float heightF = static_cast<float>(getHeight());

    // Opaque left sidebar background
    const juce::Rectangle<float> sidebarRect(0.0f, 0.0f, sidebarW, heightF);
    g.setColour(pal.sidebarBg);
    g.fillRect(sidebarRect);

    // Dense honeycomb rosette & multi-parallel 45-degree circuit decor
    // inside the sidebar. Stroke widths follow the shared hierarchy
    // (main frame kLineMain, auxiliary parallels kLineSub, rosette
    // outlines kLineMid, all times the uniform scale) and are stroked
    // mitered / butt so 45-degree corners stay sharp. Decor is drawn
    // right after the background fill, before any text, so it never
    // covers labels.
    {
        juce::Graphics::ScopedSaveState state(g);
        g.reduceClipRegion(sidebarRect.toNearestInt());

        const auto stroke = [&g](const juce::Path& path, float width) {
            g.strokePath(path, sd::ui::decorStroke(width));
        };

        // Priority 20: honeycomb cells use only the subDecor /
        // textInverted fills with textInverted outlines and
        // mainAccent inner frames; no headerBandBg decor fill or
        // outline remains.
        g.setColour(pal.subDecor);
        g.fillPath(sidebarDecorSubFillPath);
        g.setColour(pal.textInverted);
        g.fillPath(sidebarDecorLightFillPath);

        g.setColour(pal.subDecor);
        stroke(sidebarDecorSub1Path, sd::ui::strokeWidth(sd::ui::kLineSub, scale));
        g.setColour(pal.textInverted);
        stroke(sidebarDecorWhite1Path, sd::ui::strokeWidth(sd::ui::kLineSub, scale));
        stroke(sidebarDecorWhite15Path, sd::ui::strokeWidth(sd::ui::kLineMid, scale));
        g.setColour(pal.mainAccent);
        stroke(sidebarDecorAccentInnerPath, sd::ui::strokeWidth(sd::ui::kLineSub, scale));
        g.setColour(pal.textInverted);
        stroke(sidebarDecorWhite2Path, sd::ui::strokeWidth(sd::ui::kLineMain, scale));

        // Stepped fade via arrays (inside the rosette frame, at the
        // lower right of the sidebar, and between the bottom buses)
        sd::ui::drawFadeVias(g, sidebarFadeViaTopA.x, sidebarFadeViaTopA.y, 11.0f, scale, pal.textInverted);
        sd::ui::drawFadeVias(g, sidebarFadeViaTopB.x, sidebarFadeViaTopB.y, 11.0f, scale, pal.textInverted);
        sd::ui::drawFadeVias(g, sidebarFadeViaTopC.x, sidebarFadeViaTopC.y, 11.0f, scale, pal.textInverted);
    }

    // Sidebar boundary (SD-EQ): textMain kLineMain line + mainAccent via
    // at each end. The line's left edge is snapped in physical pixels.
    const float boundaryW = sd::ui::strokeWidth(sd::ui::kLineMain, scaleX);
    const float boundaryX = sd::ui::snapForWidthScaled(sidebarW - boundaryW, boundaryW, renderScale);
    g.setColour(pal.textMain);
    g.fillRect(boundaryX, 0.0f, sidebarW - boundaryX, heightF);
    g.setColour(pal.mainAccent);
    g.fillEllipse(sidebarW - 2.8f * scaleX, 2.2f * scaleY, 3.6f * scale, 3.6f * scale);
    g.fillEllipse(sidebarW - 2.8f * scaleX, heightF - 2.2f * scaleY - 3.6f * scale,
                  3.6f * scale, 3.6f * scale);

    // Sidebar title & spec tag (fonts are base sizes; the LookAndFeel
    // scales them, with the 10.5 px floor of priority 4). Priority 19:
    // headings and labels on the sidebarBg orange are textMain; the
    // headerBandBg spec-tag bands keep white text. Priority 4: the
    // 10.5 px Audiowide small headings use monoFont instead, and the
    // text frames carry height floors so the floored fonts keep
    // their padding at the minimum window size.
    g.setColour(pal.textMain);
    g.setFont(lookAndFeel.displayFont(22.0f));
    g.drawFittedText("SD-Tune", juce::Rectangle<int>(juce::roundToInt(11.0f * scaleX), juce::roundToInt(10.0f * scaleY),
                                                       juce::roundToInt(sidebarW - 26.0f * scaleX), juce::roundToInt(27.0f * scaleY)),
                     juce::Justification::centredLeft, 1, 0.88f);

    g.setFont(lookAndFeel.monoFont(10.5f));
    g.drawFittedText("PITCH & HARMONY", juce::Rectangle<int>(juce::roundToInt(11.0f * scaleX), juce::roundToInt(38.0f * scaleY),
                                                               juce::roundToInt(sidebarW - 22.0f * scaleX), juce::roundToInt(juce::jmax(13.0f * scaleY, 12.0f))),
                     juce::Justification::centredLeft, 1, 0.88f);

    // The fitted-text minimum scales below (0.80 / 0.75) let the long
    // mono tags stay fully visible at the minimum size, where the
    // 10.5 px floor makes them wider than the sidebar: at 720 px
    // wide the tag rect is 100.5 px and the texts need about 121 px
    // and 126 px unsqueezed (Share Tech Mono at the floored size).
    const float yinBandH = juce::jmax(14.0f * scaleY, 13.0f);
    g.setColour(pal.headerBandBg);
    g.fillRect(11.0f * scaleX, 54.0f * scaleY, sidebarW - 24.0f * scaleX, yinBandH);
    g.setColour(pal.textInverted);
    g.setFont(lookAndFeel.monoFont(10.5f));
    g.drawFittedText("YIN + PSOLA // DUAL TONE",
                     juce::Rectangle<int>(juce::roundToInt(14.0f * scaleX), juce::roundToInt(54.0f * scaleY),
                                          juce::roundToInt(sidebarW - 30.0f * scaleX), juce::roundToInt(yinBandH)),
                     juce::Justification::centredLeft, 1, 0.80f);

    // Sidebar Monitors labels (values are drawn per repaint in paint())
    g.setColour(pal.textMain);
    g.setFont(lookAndFeel.monoFont(10.5f));
    g.drawText("DETECTED PITCH", juce::Rectangle<float>(11.0f * scaleX, 82.0f * scaleY, sidebarW - 22.0f * scaleX, juce::jmax(13.0f * scaleY, 11.5f)),
               juce::Justification::centredLeft, false);
    g.drawText("TARGET NOTE", juce::Rectangle<float>(11.0f * scaleX, 130.0f * scaleY, sidebarW - 22.0f * scaleX, juce::jmax(13.0f * scaleY, 11.5f)),
               juce::Justification::centredLeft, false);

    // (The PDC micro-tag band at y240..256 used to be drawn here as
    // static text; since the 2026-12-22 audit fix it is the latency
    // mode button, placed in resized().)
}

void SDTuneAudioProcessorEditor::paint(juce::Graphics& g)
{
    const auto& pal    = lookAndFeel.getCurrentPalette();
    const float scaleX = static_cast<float>(getWidth()) / static_cast<float>(kBaseWidth);
    const float scaleY = static_cast<float>(getHeight()) / static_cast<float>(kBaseHeight);

    const float sidebarW = static_cast<float>(kSidebarW) * scaleX;
    const float headerH  = static_cast<float>(kHeaderH) * scaleY;
    const float visH     = static_cast<float>(kVisH) * scaleY;

    // 1. Opaque main background
    g.fillAll(pal.baseBg);

    // 2. Opaque left sidebar. Static decor, titles and labels come from the
    // cached image (L5); only the pitch readouts and the status badge are
    // drawn per repaint.
    ensureSidebarStaticImage();
    if (sidebarStaticImage.isValid())
        g.drawImage(sidebarStaticImage, juce::Rectangle<float>(0.0f, 0.0f, sidebarW, static_cast<float>(getHeight())));

    // Sidebar Monitors: DETECTED PITCH & TARGET NOTE (dynamic values,
    // L6). Priority 19: values on the sidebarBg orange are textMain.
    g.setColour(pal.textMain);
    g.setFont(lookAndFeel.displayFont(18.0f));
    g.drawFittedText(getDetectedPitchReadoutCached(),
                     juce::Rectangle<int>(juce::roundToInt(11.0f * scaleX), juce::roundToInt(96.0f * scaleY),
                                          juce::roundToInt(sidebarW - 22.0f * scaleX), juce::roundToInt(26.0f * scaleY)),
                     juce::Justification::centredLeft, 1, 0.88f);

    g.setFont(lookAndFeel.displayFont(18.0f));
    g.drawFittedText(getTargetNoteReadoutCached(),
                     juce::Rectangle<int>(juce::roundToInt(11.0f * scaleX), juce::roundToInt(144.0f * scaleY),
                                          juce::roundToInt(sidebarW - 22.0f * scaleX), juce::roundToInt(26.0f * scaleY)),
                     juce::Justification::centredLeft, 1, 0.88f);

    // Capsule Status Badge (TUNE: SCALE / TUNE: MIDI / TUNE: CHORD / THRU (UNVOICED))
    const auto badgeRect = juce::Rectangle<float>(11.0f * scaleX, 180.0f * scaleY, sidebarW - 24.0f * scaleX, 24.0f * scaleY);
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
    g.setFont(lookAndFeel.monoFont(11.5f));
    g.drawFittedText(badgeText, badgeRect.reduced(5.0f * scaleX, 0.0f).toNearestInt(), juce::Justification::centred, 1, 0.88f);

    // 3. Inline header bar (26 px): title, scale-name readout, range switch, presets
    const auto header = getHeaderLayout();
    g.setColour(pal.textMain);
    g.fillRect(sidebarW, headerH - sd::ui::kLineMid * scaleY,
               static_cast<float>(getWidth()) - sidebarW, sd::ui::kLineMid * scaleY);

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

    // Header readout shows the current scale name (the detected pitch is
    // already shown large in the sidebar). Long names fall back to the preset
    // name only when they do not fit even squeezed to 0.88.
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

    // 4. Visualizer/Control Horizontal Divider & 4-Column Dividers
    // (kLineMid thick, centred on the boundary)
    g.setColour(pal.textMain);
    g.fillRect(sidebarW, visH - sd::ui::kLineMid * scaleY * 0.5f,
               static_cast<float>(getWidth()) - sidebarW, sd::ui::kLineMid * scaleY);

    const float ctrlX = sidebarW;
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
    // resized(); in column 1 it runs behind the piano-key buttons).
    if (deckBusStrokePath.isEmpty())
        rebuildDeckDecorPath();
    g.setColour(pal.borderLine);
    g.strokePath(deckBusStrokePath, sd::ui::strokeType(sd::ui::kLineSub, scale));
    g.setColour(pal.mainAccent);
    g.fillPath(deckBusViaPath);
}

void SDTuneAudioProcessorEditor::resized()
{
    const float scaleX = static_cast<float>(getWidth()) / static_cast<float>(kBaseWidth);
    const float scaleY = static_cast<float>(getHeight()) / static_cast<float>(kBaseHeight);
    const float scale  = juce::jmin(scaleX, scaleY);
    lookAndFeel.setUiScale(scale);

    // The sidebar decor path is rebuilt inside
    // ensureSidebarStaticImage() (called from paint() before the path
    // is drawn) whenever the cached size or render scale changes, so
    // resized() does not rebuild it here as well.
    rebuildDeckDecorPath();

    const int sidebarW = juce::roundToInt(static_cast<float>(kSidebarW) * scaleX);
    const int headerH  = juce::roundToInt(static_cast<float>(kHeaderH) * scaleY);
    const int visH     = juce::roundToInt(static_cast<float>(kVisH) * scaleY);

    // Inline header bar controls (CALIB lives in the sidebar now)
    {
        const auto header = getHeaderLayout();
        range14Button.setBounds(header.range14Rect);
        range24Button.setBounds(header.range24Rect);
        abBtn.setBounds(header.abRect);
        for (int i = 0; i < sdtune::kNumFactoryPresets; ++i)
            presetButtons[static_cast<size_t>(i)].setBounds(header.presetRects[static_cast<size_t>(i)]);
    }

    // Sidebar CALIB control: below the TARGET NOTE readout and status badge,
    // above the latency mode button (y240)
    calibControl.setBounds(juce::roundToInt(11.0f * scaleX),
                           juce::roundToInt(216.0f * scaleY),
                           sidebarW - juce::roundToInt(22.0f * scaleX),
                           juce::roundToInt(20.0f * scaleY));

    // Sidebar latency mode button (audit fix 2026-12-22, P2): on the
    // former PDC micro-tag band (y240..256).
    latencyButton.setBounds(juce::roundToInt(11.0f * scaleX),
                            juce::roundToInt(240.0f * scaleY),
                            sidebarW - juce::roundToInt(24.0f * scaleX),
                            juce::roundToInt(16.0f * scaleY));

    // Piano roll canvas below the header bar
    visualizer.setBounds(sidebarW, headerH, getWidth() - sidebarW, visH - headerH);

    // Control deck: header band 18 (kHeaderBandH, uniform scale) + 2 rows
    // + bottom margin 14. Rows are measured from the band's bottom edge,
    // so they absorb the band-height change (22 -> 18).
    const int ctrlX = sidebarW;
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

    // Knob cell: label 16 + rotary 50 (outer ~48) + value box 74x16,
    // centred in 64x98. The value box width is capped at the cell width
    // (64 at base size), so it never overflows its column.
    auto placeKnob = [this, scaleX, scaleY](LabeledKnob& k, juce::Rectangle<int> cell)
    {
        // Priority 4: label and value-box heights carry a 14 px
        // floor so the floored 10.5 px fonts keep their padding at
        // the minimum size (cell 48x73 px there: 14 + 38 + 14 = 66
        // plus padding). The value-box width stays capped at the
        // cell width; the longest value text ("-12.0 dB", 8 mono
        // characters) measures about 40 px at the floored size and
        // fits the 48 px cell.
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
        const int innerW = colW[0] - juce::roundToInt(16.0f * scaleX); // 192

        // Row 0: 2-row piano keyboard (black keys top, white keys bottom)
        auto keyBox = juce::Rectangle<int>(innerX, ctrlY, innerW, rowH);
        const int keyMargin = juce::roundToInt(2.0f * scaleY);
        const int keyGap = juce::roundToInt(4.0f * scaleY);
        const int keyH = (keyBox.getHeight() - keyMargin * 2 - keyGap) / 2;
        const int blackY = keyBox.getY() + keyMargin;
        const int whiteY = blackY + keyH + keyGap;

        const float wkW = static_cast<float>(innerW) / 7.0f;
        const int   bkW = juce::roundToInt(wkW * 0.70f); // black keys narrower than white keys

        // White keys indices in 12 notes: C=0, D=2, E=4, F=5, G=7, A=9, B=11
        static constexpr std::array<int, 7> kWhiteIndices = { 0, 2, 4, 5, 7, 9, 11 };
        for (int w = 0; w < 7; ++w)
        {
            const int x0 = keyBox.getX() + juce::roundToInt(static_cast<float>(w) * wkW);
            const int wInt = juce::roundToInt(wkW) - 1;
            scaleNoteButtons[static_cast<size_t>(kWhiteIndices[static_cast<size_t>(w)])].setBounds(
                x0, whiteY, wInt, keyH);
        }

        // Black keys: C#=1 between 0/1, D#=3 between 1/2, F#=6 between 3/4, G#=8 between 4/5, A#=10 between 5/6
        struct BlackPos { int idx; float boundary; };
        static constexpr std::array<BlackPos, 5> kBlackPositions = {
            BlackPos{ 1, 1.0f }, BlackPos{ 3, 2.0f },
            BlackPos{ 6, 4.0f }, BlackPos{ 8, 5.0f }, BlackPos{ 10, 6.0f }
        };
        for (const auto& bp : kBlackPositions)
        {
            const int cx = keyBox.getX() + juce::roundToInt(bp.boundary * wkW);
            scaleNoteButtons[static_cast<size_t>(bp.idx)].setBounds(
                cx - bkW / 2, blackY, bkW, keyH);
        }

        // Row 1: SCALE PRESET + LOCK (top half) + SCALE/MIDI/CHORD (bottom half)
        const int row1Y = ctrlY + rowH;
        const int halfH = rowH / 2;
        const int presetBtnH = juce::roundToInt(32.0f * scaleY);
        // Audit fix 2026-12-22 (P0/P1): the scale lock toggle shares
        // the top half with SCALE PRESET.
        const int lockBtnW = juce::roundToInt(52.0f * scaleX);
        const int presetGap = juce::roundToInt(6.0f * scaleX);
        scalePresetButton.setBounds(innerX, row1Y + (halfH - presetBtnH) / 2, innerW - lockBtnW - presetGap, presetBtnH);
        scaleLockButton.setBounds(innerX + innerW - lockBtnW, row1Y + (halfH - presetBtnH) / 2, lockBtnW, presetBtnH);

        const int modeBtnH = juce::roundToInt(34.0f * scaleY);
        const int modeBtnW = juce::roundToInt(60.0f * scaleX);
        const int modeGap = (innerW - modeBtnW * 3) / 2;
        const int modeY = row1Y + halfH + (halfH - modeBtnH) / 2;
        tuneScaleButton.setBounds(innerX, modeY, modeBtnW, modeBtnH);
        tuneMidiButton.setBounds(innerX + modeBtnW + modeGap, modeY, modeBtnW, modeBtnH);
        tuneChordButton.setBounds(innerX + (modeBtnW + modeGap) * 2, modeY, modeBtnW, modeBtnH);
    }

    // Column 2: CORRECTION & MIX (3 knobs per row)
    {
        const int cellW = colW[1] / 3;
        auto row0 = juce::Rectangle<int>(colX[1], ctrlY, colW[1], rowH);
        placeKnob(tuneSpeedKnob, row0.removeFromLeft(cellW));
        placeKnob(nuanceKnob,    row0.removeFromLeft(cellW));
        placeKnob(amountKnob,    row0);

        auto row1 = juce::Rectangle<int>(colX[1], ctrlY + rowH, colW[1], rowH);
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
        const int btnW = juce::roundToInt(56.0f * scaleX);
        const int btnH = juce::roundToInt(34.0f * scaleY);
        t1PresvButton.setBounds(
            juce::Rectangle<int>(colX[2] + cellW * 2, ctrlY + rowH, cellW, rowH)
                .withSizeKeepingCentre(btnW, btnH));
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
        const int btnW = juce::roundToInt(56.0f * scaleX);
        const int btnH = juce::roundToInt(34.0f * scaleY);
        t2PresvButton.setBounds(
            juce::Rectangle<int>(colX[3] + cellW * 2, ctrlY + rowH, cellW, rowH)
                .withSizeKeepingCentre(btnW, btnH));
    }
}
