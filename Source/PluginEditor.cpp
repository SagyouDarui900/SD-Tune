#include "PluginEditor.h"
#include <cmath>

namespace
{
// Layout spec (base window 960x600, aspect 16:10):
//   sidebar 164 | piano roll 796x372 (62%) = header 26 + canvas 346
//   control deck 784x228 (38%) = header band 22 + 2 rows x 96 + bottom margin 14
constexpr int kBaseWidth    = 960;
constexpr int kBaseHeight   = 600;
constexpr int kSidebarW     = 164;
constexpr int kHeaderH      = 26;
constexpr int kCanvasH      = 346;
constexpr int kVisH         = kHeaderH + kCanvasH; // 372
constexpr int kBandH        = 22;
constexpr int kRowH         = 96;
constexpr int kBottomMargin = 14;
constexpr int kColW1        = 208;
constexpr int kColW234      = 192;

void addHexagonToPath(juce::Path& path, float cx, float cy, float radius)
{
    constexpr float kDeg60 = 1.0471975511965977f;
    for (int i = 0; i < 6; ++i)
    {
        const float angle = static_cast<float>(i) * kDeg60;
        const float px = cx + radius * std::cos(angle);
        const float py = cy + radius * std::sin(angle);
        if (i == 0)
            path.startNewSubPath(px, py);
        else
            path.lineTo(px, py);
    }
    path.closeSubPath();
}

// Chamfered rectangle: top-right corner cut at 45 degrees (Y2K header shape,
// same as SD-EQ drawChamferedRect).
void drawChamferedRect(juce::Graphics& g, float x, float y, float w, float h, float ch)
{
    juce::Path p;
    p.startNewSubPath(x, y);
    p.lineTo(x + w - ch, y);
    p.lineTo(x + w, y + ch);
    p.lineTo(x + w, y + h);
    p.lineTo(x, y + h);
    p.closeSubPath();
    g.fillPath(p);
}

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
            audioProcessor.setCurrentProgram(i);
            audioProcessor.updateHostDisplay(juce::AudioProcessor::ChangeDetails().withProgramChanged(true));
            for (int k = 0; k < sdtune::kNumFactoryPresets; ++k)
                presetButtons[static_cast<size_t>(k)].setToggleState(k == i, juce::dontSendNotification);
            // All factory presets use the chromatic scale mask
            refreshScaleNameFromMask();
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
    scalePresetButton.onClick = [this] { showScalePresetMenu(); };
    addAndMakeVisible(scalePresetButton);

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
              [](double v) { return (v > 0.05 ? "+" : "") + juce::String(v, 1) + " dB"; }, parseStandardUnitValue);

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

    // Register parameter listeners for instant visual update + silent idle wakeup
    auto& apvts = audioProcessor.getAPVTS();
    for (const auto* id : sdtune::kAllParamIds)
        apvts.addParameterListener(id, this);

    applyFixedPalette();
    updateVisualStates();
    refreshScaleNameFromMask(); // sync the header scale name with the actual mask (covers restored state)
    startTimerHz(60);
}

SDTuneAudioProcessorEditor::~SDTuneAudioProcessorEditor()
{
    stopTimer();

    auto removeSliderListener = [this](LabeledKnob& k) { k.slider.removeMouseListener(this); };
    for (auto* k : { &tuneSpeedKnob, &nuanceKnob, &amountKnob, &bypLevelKnob, &bypPanKnob, &masterVolKnob,
                     &t1LevelKnob, &t1PanKnob, &t1TransKnob, &t1FineKnob, &t1ShiftKnob,
                     &t2LevelKnob, &t2PanKnob, &t2TransKnob, &t2FineKnob, &t2ShiftKnob })
    {
        removeSliderListener(*k);
    }

    for (auto& b : scaleNoteButtons)
        b.removeMouseListener(this);
    for (auto* b : { &tuneScaleButton, &tuneMidiButton, &tuneChordButton, &t1PresvButton, &t2PresvButton })
        b->removeMouseListener(this);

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
    knob.slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 60, 16);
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
    layout.titleRect = { x, 0, juce::roundToInt(84.0f * scaleX), headerH };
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

void SDTuneAudioProcessorEditor::markScaleCustom()
{
    if (! scaleNameIsCustom)
    {
        scaleNameIsCustom = true;
        repaint(getHeaderLayout().readoutRect);
    }
}

void SDTuneAudioProcessorEditor::refreshScaleNameFromMask()
{
    std::array<bool, 12> mask {};
    for (size_t k = 0; k < 12; ++k)
        if (auto* v = audioProcessor.getAPVTS().getRawParameterValue(sdtune::kScaleParamIds[k]))
            mask[k] = (v->load() >= 0.5f);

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
    for (int p = 2; p <= 8; ++p)
    {
        juce::PopupMenu sub;
        for (int r = 0; r < 12; ++r)
            sub.addItem(p * 16 + r + 1, sdtune::kNoteNames[static_cast<size_t>(r)] + juce::String(" ") + sdtune::kScalePresets[p].name);
        menu.addSubMenu(sdtune::kScalePresets[p].name, sub);
    }

    menu.addSeparator();
    menu.addSectionHeader("CHORD");
    for (int p = 9; p < sdtune::kNumScalePresets; ++p)
    {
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
        // L7: queue at most one preset-toggle reset; knob drags fire
        // parameterChanged many times with the same effect.
        if (!presetToggleAsyncPending.exchange(true, std::memory_order_acq_rel))
        {
            juce::MessageManager::callAsync([safeThis = juce::Component::SafePointer<SDTuneAudioProcessorEditor>(this)]
            {
                if (safeThis != nullptr)
                {
                    safeThis->presetToggleAsyncPending.store(false, std::memory_order_release);
                    if (safeThis->lastPresetIdx != -1)
                    {
                        safeThis->lastPresetIdx = -1;
                        for (int k = 0; k < sdtune::kNumFactoryPresets; ++k)
                            safeThis->presetButtons[static_cast<size_t>(k)].setToggleState(false, juce::dontSendNotification);
                    }
                }
            });
        }
    }

    if (isSilentIdleAtomic.load(std::memory_order_acquire))
    {
        juce::MessageManager::callAsync([safeThis = juce::Component::SafePointer<SDTuneAudioProcessorEditor>(this)]
        {
            if (safeThis != nullptr)
            {
                if (safeThis->isSilentIdle)
                {
                    safeThis->isSilentIdle = false;
                    safeThis->isSilentIdleAtomic.store(false, std::memory_order_release);
                    safeThis->startTimerHz(60);
                }
                if (safeThis->paramsDirty.exchange(false, std::memory_order_acq_rel))
                    safeThis->updateVisualStates();
            }
        });
    }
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
    const int calibInt = juce::roundToInt(lastCalibHz);

    // The displayed text is a pure function of (voiced, targetNote, calibHz).
    if (static_cast<int>(pkt.voiced) != cachedTargetVoiced
        || targetNote != cachedTargetNote || calibInt != cachedTargetCalibHz)
    {
        cachedTargetNoteStr = formatTargetNoteReadout(pkt, lastCalibHz);
        cachedTargetVoiced = static_cast<int>(pkt.voiced);
        cachedTargetNote = targetNote;
        cachedTargetCalibHz = calibInt;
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

    // A/B slot display (kept in sync on preset apply, timer ticks and clicks)
    const bool isSlotB = audioProcessor.isSlotBActive();
    abBtn.setButtonText(isSlotB ? "B" : "A");
    abBtn.setToggleState(isSlotB, juce::dontSendNotification);

    const auto& pal = lookAndFeel.getCurrentPalette();
    auto setBypassState = [&pal](LabeledKnob& k, bool bypassed)
    {
        k.slider.getProperties().set("moduleBypassed", bypassed);
        k.label.setColour(juce::Label::textColourId, bypassed ? pal.borderLine : pal.textMain);
        k.slider.setColour(juce::Slider::textBoxTextColourId, bypassed ? pal.borderLine : pal.textMain);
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
        k->slider.setColour(juce::Slider::textBoxBackgroundColourId, pal.sidebarBg);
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
        lastObservedProgram = curProg;
        lastPresetIdx = curProg;
        for (int k = 0; k < sdtune::kNumFactoryPresets; ++k)
            presetButtons[static_cast<size_t>(k)].setToggleState(k == curProg, juce::dontSendNotification);
        // Host-driven program change also resets the scale mask (chromatic)
        refreshScaleNameFromMask();
    }

    if (paramsDirty.exchange(false, std::memory_order_acq_rel))
        updateVisualStates();

    const bool silent = audioProcessor.isIdleSilent();
    if (silent)
    {
        if (!isSilentIdle)
        {
            isSilentIdle = true;
            isSilentIdleAtomic.store(true, std::memory_order_release);
            startTimerHz(10);
        }
        checkReviewModeEntry();
        return;
    }

    if (isSilentIdle)
    {
        isSilentIdle = false;
        isSilentIdleAtomic.store(false, std::memory_order_release);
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
    const float bandBottom = visH + static_cast<float>(kBandH) * scaleY;
    // Zone C: horizontal bus line just below the column header bands
    // (ctrlY + 4), above the knob labels (which start at ctrlY + 7).
    const float busY = bandBottom + 4.0f * scaleY;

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
        const float cx = colXf[i] + colWf[i] * 0.5f;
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

void SDTuneAudioProcessorEditor::rebuildSidebarDecorPath()
{
    sidebarDecorStrokePath.clear();
    sidebarDecorFillPath.clear();
    sidebarDecorSubFillPath.clear();
    sidebarDecorSubStrokePath.clear();

    const float scaleX = static_cast<float>(getWidth()) / static_cast<float>(kBaseWidth);
    const float scaleY = static_cast<float>(getHeight()) / static_cast<float>(kBaseHeight);
    const float scale  = juce::jmin(scaleX, scaleY);
    const float sbW    = static_cast<float>(getWidth()) * (static_cast<float>(kSidebarW)
                                                            / static_cast<float>(kBaseWidth));

    // Zone A (sidebar top-right, x = sbW-44..sbW-8, y = 6..125): keep the
    // existing upper-right hexagon + 45-degree bent framing lines. The title
    // text ("SD-Tune", x = 11..~102) and subtitle end well left of the hexagon
    // (centre x = sbW-14, r = 12 -> x = 138..162) and the top line sits at
    // y = 6, above the title rect (y = 10..37), so nothing overlaps.
    {
        const float rTop = 12.0f * scale;
        const float cx1 = sbW - 14.0f * scaleX;
        const float cy1 = 20.0f * scaleY;
        addHexagonToPath(sidebarDecorSubFillPath, cx1, cy1, rTop * 0.72f);
        addHexagonToPath(sidebarDecorStrokePath, cx1, cy1, rTop);

        for (int k = 0; k < 2; ++k)
        {
            const float off = static_cast<float>(k) * 3.8f * scale;
            sidebarDecorStrokePath.startNewSubPath(cx1 - 30.0f * scaleX, 6.0f * scaleY + off);
            sidebarDecorStrokePath.lineTo(sbW - 22.0f * scaleX - off, 6.0f * scaleY + off);
            sidebarDecorStrokePath.lineTo(sbW - 8.0f * scaleX - off, 19.0f * scaleY + off * 1.4f);
            sidebarDecorStrokePath.lineTo(sbW - 8.0f * scaleX - off, 118.0f * scaleY);
        }
    }

    // Zone B (sidebar lower part, y = 220..height-16): Y-trace, staircase
    // trace and a regular 6-hexagon honeycomb. All of it sits below the PDC
    // micro-tag (y = 242..254); the old random 10-hexagon cluster, the
    // y = 310 / 420 bent lines and the 4 vertical dots are removed.
    // Decor colours here are subDecor / textInverted only.
    {
        // Y-trace: one trunk splits at 45 degrees into two parallel wires
        // (Tone 1 / Tone 2). Vias (3.0 px dia) at the split and at both
        // branch ends.
        const float cx = sbW * 0.5f;
        const float yTop = 266.0f * scaleY;
        const float ySplit = 284.0f * scaleY;
        const float yEnd = 302.0f * scaleY;
        const float branchDx = 18.0f * scaleX;
        const float stubLen = 10.0f * scaleY;
        sidebarDecorStrokePath.startNewSubPath(cx, yTop);
        sidebarDecorStrokePath.lineTo(cx, ySplit);
        sidebarDecorStrokePath.startNewSubPath(cx, ySplit);
        sidebarDecorStrokePath.lineTo(cx - branchDx, yEnd);
        sidebarDecorStrokePath.startNewSubPath(cx, ySplit);
        sidebarDecorStrokePath.lineTo(cx + branchDx, yEnd);
        sidebarDecorStrokePath.startNewSubPath(cx - branchDx, yEnd);
        sidebarDecorStrokePath.lineTo(cx - branchDx, yEnd + stubLen);
        sidebarDecorStrokePath.startNewSubPath(cx + branchDx, yEnd);
        sidebarDecorStrokePath.lineTo(cx + branchDx, yEnd + stubLen);
        const float viaR = 1.5f * scale;
        sidebarDecorFillPath.addEllipse(cx - viaR, ySplit - viaR, viaR * 2.0f, viaR * 2.0f);
        sidebarDecorFillPath.addEllipse(cx - branchDx - viaR, yEnd - viaR, viaR * 2.0f, viaR * 2.0f);
        sidebarDecorFillPath.addEllipse(cx + branchDx - viaR, yEnd - viaR, viaR * 2.0f, viaR * 2.0f);

        // Staircase trace: horizontal/vertical steps, small via (3.0 px dia)
        // at every corner. Base y = 330..372.
        const float stY0 = 330.0f * scaleY;
        const float stDy = 14.0f * scaleY;
        const float stX[5] = { 8.0f * scaleX, 44.0f * scaleX, 84.0f * scaleX,
                               124.0f * scaleX, 156.0f * scaleX };
        sidebarDecorStrokePath.startNewSubPath(stX[0], stY0);
        sidebarDecorStrokePath.lineTo(stX[1], stY0);
        sidebarDecorStrokePath.lineTo(stX[1], stY0 + stDy);
        sidebarDecorStrokePath.lineTo(stX[2], stY0 + stDy);
        sidebarDecorStrokePath.lineTo(stX[2], stY0 + 2.0f * stDy);
        sidebarDecorStrokePath.lineTo(stX[3], stY0 + 2.0f * stDy);
        sidebarDecorStrokePath.lineTo(stX[3], stY0 + 3.0f * stDy);
        sidebarDecorStrokePath.lineTo(stX[4], stY0 + 3.0f * stDy);
        const float stCorners[6][2] = {
            { stX[1], stY0 }, { stX[1], stY0 + stDy },
            { stX[2], stY0 + stDy }, { stX[2], stY0 + 2.0f * stDy },
            { stX[3], stY0 + 2.0f * stDy }, { stX[3], stY0 + 3.0f * stDy }
        };
        for (const auto& c : stCorners)
            sidebarDecorFillPath.addEllipse(c[0] - viaR, c[1] - viaR, viaR * 2.0f, viaR * 2.0f);

        // Regular honeycomb: 6 hexagons, r = 9.0 px, pointy-top
        // (addHexagonToPath starts at angle 0), horizontal spacing sqrt(3)*r,
        // vertical spacing 1.5*r, even rows shifted by half a step.
        // 2 columns x 3 rows; the middle row (the centre 2) is filled with
        // textInverted, the surrounding 4 are subDecor outlines.
        // Base rows y = 400 / 413.5 / 427, x0 = 70.
        const float hexR = 9.0f * scale;
        const float hexDx = std::sqrt(3.0f) * hexR;
        const float hexDy = 1.5f * hexR;
        const float hexY0 = 400.0f * scaleY;
        const float hexX0 = 70.0f * scaleX;
        for (int row = 0; row < 3; ++row)
        {
            const float cy = hexY0 + static_cast<float>(row) * hexDy;
            const float xOff = (row % 2 == 0) ? 0.0f : hexDx * 0.5f;
            for (int col = 0; col < 2; ++col)
            {
                const float hcx = hexX0 + xOff + static_cast<float>(col) * hexDx;
                if (row == 1)
                    addHexagonToPath(sidebarDecorFillPath, hcx, cy, hexR * 0.82f);
                else
                    addHexagonToPath(sidebarDecorSubStrokePath, hcx, cy, hexR);
            }
        }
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

    // The decor paths depend on the size; rebuild them first so the image
    // always matches the current bounds.
    rebuildSidebarDecorPath();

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

    // Vector honeycomb & 45-degree lines inside sidebar
    {
        juce::Graphics::ScopedSaveState state(g);
        g.reduceClipRegion(sidebarRect.toNearestInt());

        g.setColour(pal.subDecor);
        g.fillPath(sidebarDecorSubFillPath);

        g.setColour(pal.textInverted);
        g.fillPath(sidebarDecorFillPath);
        g.strokePath(sidebarDecorStrokePath, juce::PathStrokeType(juce::jmax(1.1f, 1.3f * scale)));

        // Honeycomb outlines in subDecor (Zone B)
        g.setColour(pal.subDecor);
        g.strokePath(sidebarDecorSubStrokePath, juce::PathStrokeType(juce::jmax(1.1f, 1.3f * scale)));
    }

    // Sidebar boundary (SD-EQ): textMain 2 px line + mainAccent via at each end
    g.setColour(pal.textMain);
    g.fillRect(sidebarW - 2.0f * scaleX, 0.0f, 2.0f * scaleX, heightF);
    g.setColour(pal.mainAccent);
    g.fillEllipse(sidebarW - 2.8f * scaleX, 2.2f * scaleY, 3.6f * scale, 3.6f * scale);
    g.fillEllipse(sidebarW - 2.8f * scaleX, heightF - 2.2f * scaleY - 3.6f * scale,
                  3.6f * scale, 3.6f * scale);

    // Sidebar title & spec tag (fonts are base sizes; the LookAndFeel scales them)
    g.setColour(pal.textInverted);
    g.setFont(lookAndFeel.displayFont(22.0f));
    g.drawFittedText("SD-Tune", juce::Rectangle<int>(juce::roundToInt(11.0f * scaleX), juce::roundToInt(10.0f * scaleY),
                                                       juce::roundToInt(sidebarW - 26.0f * scaleX), juce::roundToInt(27.0f * scaleY)),
                     juce::Justification::centredLeft, 1, 0.88f);

    g.setFont(lookAndFeel.displayFont(10.5f));
    g.drawFittedText("PITCH & HARMONY", juce::Rectangle<int>(juce::roundToInt(11.0f * scaleX), juce::roundToInt(38.0f * scaleY),
                                                               juce::roundToInt(sidebarW - 22.0f * scaleX), juce::roundToInt(13.0f * scaleY)),
                     juce::Justification::centredLeft, 1, 0.88f);

    g.setColour(pal.headerBandBg);
    g.fillRect(11.0f * scaleX, 54.0f * scaleY, sidebarW - 24.0f * scaleX, 14.0f * scaleY);
    g.setColour(pal.textInverted);
    g.setFont(lookAndFeel.monoFont(10.5f));
    g.drawFittedText("YIN + PSOLA // DUAL TONE",
                     juce::Rectangle<int>(juce::roundToInt(14.0f * scaleX), juce::roundToInt(54.0f * scaleY),
                                          juce::roundToInt(sidebarW - 30.0f * scaleX), juce::roundToInt(14.0f * scaleY)),
                     juce::Justification::centredLeft, 1, 0.88f);

    // Sidebar Monitors labels (values are drawn per repaint in paint())
    g.setColour(pal.textInverted);
    g.setFont(lookAndFeel.displayFont(10.5f));
    g.drawText("DETECTED PITCH", juce::Rectangle<float>(11.0f * scaleX, 82.0f * scaleY, sidebarW - 22.0f * scaleX, 13.0f * scaleY),
               juce::Justification::centredLeft, false);
    g.drawText("TARGET NOTE", juce::Rectangle<float>(11.0f * scaleX, 130.0f * scaleY, sidebarW - 22.0f * scaleX, 13.0f * scaleY),
               juce::Justification::centredLeft, false);

    // Sidebar Micro-tag for PDC fixed latency (moved below the CALIB control)
    g.setColour(pal.textInverted);
    g.setFont(lookAndFeel.monoFont(10.5f));
    g.drawFittedText("16.0 ms PDC // ZERO-ALLOC",
                     juce::Rectangle<int>(juce::roundToInt(11.0f * scaleX), juce::roundToInt(242.0f * scaleY),
                                          juce::roundToInt(sidebarW - 22.0f * scaleX), juce::roundToInt(12.0f * scaleY)),
                     juce::Justification::centredLeft, 1, 0.88f);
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

    // Sidebar Monitors: DETECTED PITCH & TARGET NOTE (dynamic values, L6)
    g.setColour(pal.textInverted);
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
        g.setColour(pal.sidebarBg);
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
    g.fillRect(sidebarW, headerH - 1.5f, static_cast<float>(getWidth()) - sidebarW, 1.5f);

    g.setFont(lookAndFeel.displayFont(12.5f));
    g.drawText("PITCH SCOPE", header.titleRect.toFloat(), juce::Justification::centredLeft, false);

    // Header readout shows the current scale name (the detected pitch is
    // already shown large in the sidebar). Long names fall back to the preset
    // name only when they do not fit even squeezed to 0.88.
    {
        const juce::Font scaleFont = lookAndFeel.monoFont(12.0f);
        juce::String scaleText = getScaleNameText();
        if (juce::GlyphArrangement::getStringWidth(scaleFont, scaleText) * 0.88f
                > static_cast<float>(header.readoutRect.getWidth()))
            scaleText = getScalePresetShortName(lastScalePresetIdx);
        g.setFont(scaleFont);
        g.drawFittedText(scaleText, header.readoutRect, juce::Justification::centredLeft, 1, 0.88f);
    }

    // 4. Visualizer/Control Horizontal Divider & 4-Column Dividers
    g.setColour(pal.textMain);
    g.fillRect(sidebarW, visH - 1.0f, static_cast<float>(getWidth()) - sidebarW, 1.5f);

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
        g.fillRect(colXf[i] - 0.75f, visH, 1.5f, static_cast<float>(getHeight()) - visH);

    // 5. 4 Solid Header Bands (22 px), 45-degree chamfered top-right corner
    const float scale = juce::jmin(scaleX, scaleY);
    const float bandH = static_cast<float>(kBandH) * scaleY;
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
        const bool dimHeader = (i == 2 && lastT1Muted) || (i == 3 && lastT2Muted);
        g.setColour(dimHeader ? pal.borderLine : pal.headerBandBg);
        drawChamferedRect(g, bandRect.getX(), bandRect.getY(),
                          bandRect.getWidth(), bandRect.getHeight(), 6.0f * scale);

        g.setColour(dimHeader ? pal.textMain : pal.textInverted);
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
    g.strokePath(deckBusStrokePath, juce::PathStrokeType(1.0f * scale));
    g.setColour(pal.mainAccent);
    g.fillPath(deckBusViaPath);
}

void SDTuneAudioProcessorEditor::resized()
{
    const float scaleX = static_cast<float>(getWidth()) / static_cast<float>(kBaseWidth);
    const float scaleY = static_cast<float>(getHeight()) / static_cast<float>(kBaseHeight);
    const float scale  = juce::jmin(scaleX, scaleY);
    lookAndFeel.setUiScale(scale);

    rebuildSidebarDecorPath();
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
    // above the PDC micro-tag (y242)
    calibControl.setBounds(juce::roundToInt(11.0f * scaleX),
                           juce::roundToInt(216.0f * scaleY),
                           sidebarW - juce::roundToInt(22.0f * scaleX),
                           juce::roundToInt(20.0f * scaleY));

    // Piano roll canvas below the header bar
    visualizer.setBounds(sidebarW, headerH, getWidth() - sidebarW, visH - headerH);

    // Control deck: header band 22 + 2 rows x 96 + bottom margin 14
    const int ctrlX = sidebarW;
    const int ctrlY = visH + juce::roundToInt(static_cast<float>(kBandH) * scaleY);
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

    // Knob cell: label 16 + rotary 50 (outer ~48) + value box 60x16, centred in 64x96
    auto placeKnob = [this, scaleX, scaleY](LabeledKnob& k, juce::Rectangle<int> cell)
    {
        const int lblH = juce::roundToInt(16.0f * scaleY);
        const int valH = juce::roundToInt(16.0f * scaleY);
        const int knobPx = juce::roundToInt(50.0f * juce::jmin(scaleX, scaleY));
        const int topPad = (cell.getHeight() - (lblH + knobPx + valH)) / 2;
        k.label.setFont(lookAndFeel.monoFont(11.5f));
        k.label.setBounds(cell.getX(), cell.getY() + topPad, cell.getWidth(), lblH);
        k.slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false,
                                 juce::roundToInt(60.0f * scaleX), valH);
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

        // Row 1: SCALE PRESET (top half) + SCALE/MIDI/CHORD (bottom half)
        const int row1Y = ctrlY + rowH;
        const int halfH = rowH / 2;
        const int presetBtnH = juce::roundToInt(32.0f * scaleY);
        scalePresetButton.setBounds(innerX, row1Y + (halfH - presetBtnH) / 2, innerW, presetBtnH);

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
