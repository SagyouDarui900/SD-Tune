#include "PluginEditor.h"
#include <cmath>

namespace
{
constexpr int kBaseWidth  = 840;
constexpr int kBaseHeight = 460;
constexpr int kPresetBarH = 24;
constexpr int kVisTotalH  = 168; // PresetBar (24) + PitchVisualizer (144)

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
    const juce::String hzStr = " (" + juce::String(calibHz, 0) + "Hz)";
    if (pkt.voiced == 0 || pkt.pitchTargetMidi <= 0.0f)
        return "---" + hzStr;

    const int targetNote = juce::roundToInt(pkt.pitchTargetMidi);
    return sdtune::formatMidiNoteName(targetNote) + hzStr;
}
} // namespace

SDTuneAudioProcessorEditor::SDTuneAudioProcessorEditor(SDTuneAudioProcessor& p)
    : AudioProcessorEditor(&p),
      audioProcessor(p),
      visualizer(p, lookAndFeel)
{
    setLookAndFeel(&lookAndFeel);

    const int savedTheme = juce::jlimit(0, 3, audioProcessor.getSavedThemeId());
    isDarkTheme = (savedTheme & 1) != 0;
    isCyanTheme = (savedTheme & 2) != 0;

    setResizable(true, true);
    if (auto* boundsConstrainer = getConstrainer())
    {
        boundsConstrainer->setFixedAspectRatio(static_cast<double>(kBaseWidth) / static_cast<double>(kBaseHeight));
        boundsConstrainer->setMinimumSize(630, 345);
        boundsConstrainer->setMaximumSize(1680, 920);
    }
    setSize(kBaseWidth, kBaseHeight);

    addAndMakeVisible(visualizer);

    // Top-right 6 Factory Preset Pills
    lastPresetIdx = audioProcessor.getCurrentProgram();
    lastObservedProgram = lastPresetIdx;
    for (int i = 0; i < sdtune::kNumFactoryPresets; ++i)
    {
        auto& btn = presetButtons[static_cast<size_t>(i)];
        btn.setButtonText(sdtune::kFactoryPresets[i].name);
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
            isApplyingPreset.store(false, std::memory_order_release);
        };
        addAndMakeVisible(btn);
    }

    // Sidebar theme buttons
    auto prepSidebarBtn = [this](juce::TextButton& b)
    {
        b.getProperties().set("onSidebar", true);
        addAndMakeVisible(b);
    };
    prepSidebarBtn(lightDarkButton);
    lightDarkButton.onClick = [this]
    {
        isDarkTheme = !isDarkTheme;
        applyTheme();
    };
    prepSidebarBtn(colorThemeButton);
    colorThemeButton.onClick = [this]
    {
        isCyanTheme = !isCyanTheme;
        applyTheme();
    };

    // Column 1: 12-note Piano Capsule Switches & Scale Controls
    static constexpr std::array<bool, 12> kIsBlack = {
        false, true, false, true, false, false, true, false, true, false, true, false
    };
    for (size_t i = 0; i < 12; ++i)
    {
        setupToggleButton(scaleNoteButtons[i], sdtune::kScaleParamIds[i], sdtune::kNoteNames[i],
                          kIsBlack[i], scaleNoteAttachments[i]);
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

    // Column 2: CORRECTION & MIX
    setupKnob(tuneSpeedKnob, "tune_speed", "SPEED",  false, fmtPct, parseStandardUnitValue);
    setupKnob(nuanceKnob,    "nuance",     "NUANCE", false, fmtPct, parseStandardUnitValue);
    setupKnob(amountKnob,    "amount",     "AMOUNT", false, fmtPct, parseStandardUnitValue);
    setupKnob(calibKnob,     "calib",      "CALIB",  false,
              [](double v) { return juce::String(v, 1) + " Hz"; }, parseStandardUnitValue);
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

    applyTheme();
    updateVisualStates();
    startTimerHz(60);
}

SDTuneAudioProcessorEditor::~SDTuneAudioProcessorEditor()
{
    stopTimer();

    auto removeSliderListener = [this](LabeledKnob& k) { k.slider.removeMouseListener(this); };
    for (auto* k : { &tuneSpeedKnob, &nuanceKnob, &amountKnob, &calibKnob, &bypLevelKnob, &bypPanKnob, &masterVolKnob,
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
    knob.slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 72, 13);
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
    knob.label.setFont(lookAndFeel.getNumericFontOptions(9.5f));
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

void SDTuneAudioProcessorEditor::parameterChanged(const juce::String& parameterID, float)
{
    paramsDirty.store(true, std::memory_order_release);

    if (!isApplyingPreset.load(std::memory_order_acquire) && parameterID != "calib")
    {
        juce::MessageManager::callAsync([safeThis = juce::Component::SafePointer<SDTuneAudioProcessorEditor>(this)]
        {
            if (safeThis != nullptr && safeThis->lastPresetIdx != -1)
            {
                safeThis->lastPresetIdx = -1;
                for (int k = 0; k < sdtune::kNumFactoryPresets; ++k)
                    safeThis->presetButtons[static_cast<size_t>(k)].setToggleState(false, juce::dontSendNotification);
            }
        });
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

    const auto& pal = lookAndFeel.getCurrentPalette();
    auto setBypassState = [&pal](LabeledKnob& k, bool bypassed)
    {
        k.slider.getProperties().set("moduleBypassed", bypassed);
        k.label.setColour(juce::Label::textColourId, bypassed ? pal.borderLine : pal.textMain);
        k.slider.setColour(juce::Slider::textBoxTextColourId, bypassed ? pal.borderLine : pal.textMain);
        k.slider.repaint();
    };

    // Correction & Mix knobs keep active color
    for (auto* k : { &tuneSpeedKnob, &nuanceKnob, &amountKnob, &calibKnob, &masterVolKnob })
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

void SDTuneAudioProcessorEditor::applyTheme()
{
    int idx = 0;
    if (isDarkTheme) idx += 1;
    if (isCyanTheme) idx += 2;

    audioProcessor.setSavedThemeId(idx);
    lookAndFeel.setTheme(static_cast<sdtune::ThemeId>(idx));
    const auto& pal = lookAndFeel.getCurrentPalette();
    lightDarkButton.setButtonText(isDarkTheme ? "DARK" : "LIGHT");
    colorThemeButton.setButtonText(isCyanTheme ? "CYN" : "ORG");

    for (auto* k : { &tuneSpeedKnob, &nuanceKnob, &amountKnob, &calibKnob, &bypLevelKnob, &bypPanKnob, &masterVolKnob,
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
    }

    const int curIdx = (isDarkTheme ? 1 : 0) + (isCyanTheme ? 2 : 0);
    const int savedIdx = juce::jlimit(0, 3, audioProcessor.getSavedThemeId());
    if (savedIdx != curIdx)
    {
        isDarkTheme = (savedIdx & 1) != 0;
        isCyanTheme = (savedIdx & 2) != 0;
        applyTheme();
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
        return;
    }

    if (isSilentIdle)
    {
        isSilentIdle = false;
        isSilentIdleAtomic.store(false, std::memory_order_release);
        startTimerHz(60);
    }

    visualizer.pushNewAudioData();

    const auto pkt = audioProcessor.getLatestTelemetryPacket();
    const bool teleChanged =
        (pkt.voiced != lastTelePacket.voiced)
        || (pkt.tuneMode != lastTelePacket.tuneMode)
        || (std::abs(pkt.pitchInMidi - lastTelePacket.pitchInMidi) > 0.01f)
        || (std::abs(pkt.pitchTargetMidi - lastTelePacket.pitchTargetMidi) > 0.1f);

    if (teleChanged)
    {
        lastTelePacket = pkt;
        repaint(0, 0, juce::roundToInt(164.0f * static_cast<float>(getWidth()) / static_cast<float>(kBaseWidth)), getHeight());
    }
}

void SDTuneAudioProcessorEditor::rebuildSidebarDecorPath()
{
    sidebarDecorStrokePath.clear();
    sidebarDecorFillPath.clear();
    sidebarDecorSubFillPath.clear();

    const float scaleX = static_cast<float>(getWidth()) / static_cast<float>(kBaseWidth);
    const float scaleY = static_cast<float>(getHeight()) / static_cast<float>(kBaseHeight);
    const float scale  = juce::jmin(scaleX, scaleY);
    const float sbW    = static_cast<float>(getWidth()) * (164.0f / static_cast<float>(kBaseWidth));

    // Upper-right accent hexagon + 45-degree bent framing lines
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

    // Lower asymmetric Y2K Honeycomb Cluster (below status badge)
    struct HexSpec { float x; float y; float r; int style; };
    const HexSpec cluster[] = {
        {  36.0f, 306.0f, 18.0f, 0 },
        {  68.0f, 323.0f, 18.0f, 1 },
        {  36.0f, 341.0f, 17.0f, 2 },
        { 100.0f, 306.0f, 14.0f, 0 },
        { 100.0f, 340.0f, 15.0f, 0 },
        {  68.0f, 359.0f, 14.0f, 1 },
        {  14.0f, 324.0f, 11.0f, 1 },
        {  16.0f, 366.0f, 10.0f, 0 },
        { 124.0f, 364.0f, 11.0f, 2 },
        { 128.0f, 282.0f,  9.5f, 0 }
    };

    for (const auto& h : cluster)
    {
        const float cx = h.x * scaleX;
        const float cy = h.y * scaleY;
        const float r  = h.r * scale;

        if (h.style == 1)
        {
            addHexagonToPath(sidebarDecorFillPath, cx, cy, r * 0.82f);
        }
        else if (h.style == 2)
        {
            addHexagonToPath(sidebarDecorSubFillPath, cx, cy, r * 0.78f);
            addHexagonToPath(sidebarDecorStrokePath, cx, cy, r);
        }
        else
        {
            addHexagonToPath(sidebarDecorStrokePath, cx, cy, r);
            addHexagonToPath(sidebarDecorStrokePath, cx, cy, r * 0.64f);
        }
    }

    for (int k = 0; k < 2; ++k)
    {
        const float off = static_cast<float>(k) * 3.8f * scale;
        sidebarDecorStrokePath.startNewSubPath(0.0f, 276.0f * scaleY + off);
        sidebarDecorStrokePath.lineTo(28.0f * scaleX - off * 0.5f, 276.0f * scaleY + off);
        sidebarDecorStrokePath.lineTo(46.0f * scaleX - off * 0.5f, 294.0f * scaleY + off);
        sidebarDecorStrokePath.lineTo(116.0f * scaleX, 294.0f * scaleY + off);
        sidebarDecorStrokePath.lineTo(134.0f * scaleX + off * 0.5f, 276.0f * scaleY + off);
        sidebarDecorStrokePath.lineTo(sbW - 20.0f * scaleX, 276.0f * scaleY + off);

        sidebarDecorStrokePath.startNewSubPath(0.0f, 392.0f * scaleY - off);
        sidebarDecorStrokePath.lineTo(84.0f * scaleX, 392.0f * scaleY - off);
        sidebarDecorStrokePath.lineTo(104.0f * scaleX + off * 0.5f, 372.0f * scaleY - off);
        sidebarDecorStrokePath.lineTo(sbW - 6.0f * scaleX, 372.0f * scaleY - off);
    }
}

void SDTuneAudioProcessorEditor::paint(juce::Graphics& g)
{
    const auto& pal    = lookAndFeel.getCurrentPalette();
    const float scaleX = static_cast<float>(getWidth()) / static_cast<float>(kBaseWidth);
    const float scaleY = static_cast<float>(getHeight()) / static_cast<float>(kBaseHeight);
    const float scale  = juce::jmin(scaleX, scaleY);

    const float sidebarW = 164.0f * scaleX;
    const float presetH  = static_cast<float>(kPresetBarH) * scaleY;
    const float visH     = static_cast<float>(kVisTotalH) * scaleY;

    // 1. Opaque main background
    g.fillAll(pal.baseBg);

    // 2. Opaque left sidebar
    const juce::Rectangle<float> sidebarRect(0.0f, 0.0f, sidebarW, static_cast<float>(getHeight()));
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

        // 4 vertical dots
        const float dotCx     = sidebarW - 13.0f * scaleX;
        const float dotStartY = 304.0f * scaleY;
        const float dotDia    = 5.5f * scale;
        const float dotStep   = 10.0f * scaleY;
        for (int i = 0; i < 4; ++i)
        {
            const float cy = dotStartY + static_cast<float>(i) * dotStep;
            if (i == 0)
                g.fillEllipse(dotCx - dotDia * 0.5f, cy - dotDia * 0.5f, dotDia, dotDia);
            else
                g.drawEllipse(dotCx - dotDia * 0.5f, cy - dotDia * 0.5f, dotDia, dotDia, 1.3f * scale);
        }
    }

    // Crisp 2 px divider + dark outer seam
    g.setColour(pal.baseBg);
    g.fillRect(sidebarW - 4.0f * scaleX, 0.0f, 2.0f, static_cast<float>(getHeight()));
    g.setColour(pal.textMain);
    g.fillRect(sidebarW - 1.5f, 0.0f, 1.5f, static_cast<float>(getHeight()));

    // Sidebar title & spec tag
    g.setColour(pal.textInverted);
    g.setFont(lookAndFeel.getHeavyFontOptions(22.0f * scaleY));
    g.drawFittedText("SD-Tune", juce::Rectangle<int>(juce::roundToInt(11.0f * scaleX), juce::roundToInt(9.0f * scaleY),
                                                       juce::roundToInt(sidebarW - 26.0f * scaleX), juce::roundToInt(27.0f * scaleY)),
                     juce::Justification::centredLeft, 1, 0.85f);

    g.setFont(lookAndFeel.getNumericFontOptions(10.2f * scaleY));
    g.drawFittedText("PITCH & HARMONY", juce::Rectangle<int>(juce::roundToInt(11.0f * scaleX), juce::roundToInt(36.0f * scaleY),
                                                               juce::roundToInt(sidebarW - 22.0f * scaleX), juce::roundToInt(13.0f * scaleY)),
                     juce::Justification::centredLeft, 1);

    g.setColour(pal.headerBandBg);
    g.fillRect(11.0f * scaleX, 51.0f * scaleY, sidebarW - 24.0f * scaleX, 13.0f * scaleY);
    g.setColour(pal.textInverted);
    g.setFont(lookAndFeel.getNumericFontOptions(7.8f * scaleY));
    g.drawFittedText("YIN + PSOLA // DUAL TONE",
                     juce::Rectangle<int>(juce::roundToInt(14.0f * scaleX), juce::roundToInt(51.0f * scaleY),
                                          juce::roundToInt(sidebarW - 30.0f * scaleX), juce::roundToInt(13.0f * scaleY)),
                     juce::Justification::centredLeft, 1, 0.78f);

    // Sidebar Monitors: DETECTED PITCH & TARGET NOTE
    g.setColour(pal.textInverted);
    g.setFont(lookAndFeel.getNumericFontOptions(10.5f * scaleY));
    g.drawText("DETECTED PITCH", juce::Rectangle<float>(11.0f * scaleX, 74.0f * scaleY, sidebarW - 22.0f * scaleX, 13.0f * scaleY),
               juce::Justification::centredLeft, false);

    g.setFont(lookAndFeel.getHeavyFontOptions(20.0f * scaleY));
    g.drawFittedText(formatDetectedPitchReadout(lastTelePacket),
                     juce::Rectangle<int>(juce::roundToInt(11.0f * scaleX), juce::roundToInt(88.0f * scaleY),
                                          juce::roundToInt(sidebarW - 22.0f * scaleX), juce::roundToInt(24.0f * scaleY)),
                     juce::Justification::centredLeft, 1, 0.80f);

    g.setFont(lookAndFeel.getNumericFontOptions(10.5f * scaleY));
    g.drawText("TARGET NOTE", juce::Rectangle<float>(11.0f * scaleX, 121.0f * scaleY, sidebarW - 22.0f * scaleX, 13.0f * scaleY),
               juce::Justification::centredLeft, false);

    g.setFont(lookAndFeel.getHeavyFontOptions(18.0f * scaleY));
    g.drawFittedText(formatTargetNoteReadout(lastTelePacket, lastCalibHz),
                     juce::Rectangle<int>(juce::roundToInt(11.0f * scaleX), juce::roundToInt(135.0f * scaleY),
                                          juce::roundToInt(sidebarW - 22.0f * scaleX), juce::roundToInt(24.0f * scaleY)),
                     juce::Justification::centredLeft, 1, 0.78f);

    // Capsule Status Badge (TUNE: SCALE / TUNE: MIDI / TUNE: CHORD / THRU (UNVOICED))
    const auto badgeRect = juce::Rectangle<float>(11.0f * scaleX, 169.0f * scaleY, sidebarW - 24.0f * scaleX, 24.0f * scaleY);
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
    g.setFont(lookAndFeel.getHeavyFontOptions(9.8f * scaleY));
    g.drawFittedText(badgeText, badgeRect.reduced(5.0f * scaleX, 0.0f).toNearestInt(), juce::Justification::centred, 1, 0.80f);

    // Sidebar Micro-tag for PDC fixed latency
    g.setColour(pal.textInverted);
    g.setFont(lookAndFeel.getNumericFontOptions(8.5f * scaleY));
    g.drawText("16.0 ms PDC // ZERO-ALLOC",
               juce::Rectangle<float>(11.0f * scaleX, 200.0f * scaleY, sidebarW - 22.0f * scaleX, 12.0f * scaleY),
               juce::Justification::centredLeft, false);

    // 3. Top-right Preset Bar strip
    g.setColour(pal.baseBg);
    g.fillRect(sidebarW, 0.0f, static_cast<float>(getWidth()) - sidebarW, presetH);
    g.setColour(pal.textMain);
    g.fillRect(sidebarW, presetH - 1.5f, static_cast<float>(getWidth()) - sidebarW, 1.5f);

    g.setFont(lookAndFeel.getNumericFontOptions(9.0f * scaleY));
    g.drawFittedText("PRESETS",
                     juce::Rectangle<int>(juce::roundToInt(sidebarW + 8.0f * scaleX), 0,
                                          juce::roundToInt(60.0f * scaleX), juce::roundToInt(presetH - 1.5f)),
                     juce::Justification::centredLeft, 1, 0.85f);

    // 4. Visualizer/Control Horizontal Divider & 4-Column Dividers
    g.setColour(pal.textMain);
    g.fillRect(sidebarW, visH - 1.0f, static_cast<float>(getWidth()) - sidebarW, 1.5f);

    const float ctrlX = sidebarW;
    const float ctrlW = static_cast<float>(getWidth()) - sidebarW;
    const float colW  = ctrlW / 4.0f;

    for (int i = 1; i < 4; ++i)
        g.fillRect(ctrlX + colW * static_cast<float>(i) - 0.75f, visH, 1.5f, static_cast<float>(getHeight()) - visH);

    // 5. 4 Solid Header Bands
    const float bandH = 18.0f * scaleY;
    const float bandY = visH + 3.0f * scaleY;
    const char* colTitles[4] = {
        "1. SCALE & TUNE TO",
        "2. CORRECTION & MIX",
        "3. TONE 1 (MAIN)",
        "4. TONE 2 (HARMONY)"
    };
    for (int i = 0; i < 4; ++i)
    {
        const auto bandRect = juce::Rectangle<float>(ctrlX + colW * static_cast<float>(i) + 4.0f * scaleX,
                                                     bandY,
                                                     colW - 8.0f * scaleX,
                                                     bandH);
        const bool dimHeader = (i == 2 && lastT1Muted) || (i == 3 && lastT2Muted);
        g.setColour(dimHeader ? pal.borderLine : pal.headerBandBg);
        g.fillRect(bandRect);

        g.setColour(dimHeader ? pal.textMain : pal.textInverted);
        g.setFont(lookAndFeel.getHeavyFontOptions(9.2f * scaleY));
        g.drawFittedText(colTitles[i], bandRect.reduced(5.0f * scaleX, 0.0f).toNearestInt(),
                         juce::Justification::centredLeft, 1, 0.78f);
    }

    // Subtle footer micro-specs in Col 1, Col 3, Col 4 Row 3
    const float footerY = visH + 218.0f * scaleY;
    g.setColour(pal.borderLine);
    g.setFont(lookAndFeel.getNumericFontOptions(8.2f * scaleY));
    g.drawFittedText("CHROMATIC WHEN ALL OFF\nLAST-NOTE MIDI PRIORITY",
                     juce::Rectangle<int>(juce::roundToInt(ctrlX + 6.0f * scaleX), juce::roundToInt(footerY),
                                          juce::roundToInt(colW - 12.0f * scaleX), juce::roundToInt(30.0f * scaleY)),
                     juce::Justification::centred, 2);
    g.drawFittedText(lastT1Muted ? "VOICE 1 MUTED (-60 dB)" : "MAIN PITCH VOICE\nCATMULL-ROM OLA",
                     juce::Rectangle<int>(juce::roundToInt(ctrlX + colW * 2.0f + 6.0f * scaleX), juce::roundToInt(footerY),
                                          juce::roundToInt(colW - 12.0f * scaleX), juce::roundToInt(30.0f * scaleY)),
                     juce::Justification::centred, 2);
    g.drawFittedText(lastT2Muted ? "HARMONY MUTED\nCPU LOOP SKIPPED" : "HARMONY VOICE\nSHARED BASE PITCH",
                     juce::Rectangle<int>(juce::roundToInt(ctrlX + colW * 3.0f + 6.0f * scaleX), juce::roundToInt(footerY),
                                          juce::roundToInt(colW - 12.0f * scaleX), juce::roundToInt(30.0f * scaleY)),
                     juce::Justification::centred, 2);
}

void SDTuneAudioProcessorEditor::resized()
{
    rebuildSidebarDecorPath();

    const float scaleX = static_cast<float>(getWidth()) / static_cast<float>(kBaseWidth);
    const float scaleY = static_cast<float>(getHeight()) / static_cast<float>(kBaseHeight);

    const int sidebarW = juce::roundToInt(164.0f * scaleX);
    const int presetH  = juce::roundToInt(static_cast<float>(kPresetBarH) * scaleY);
    const int visH     = juce::roundToInt(static_cast<float>(kVisTotalH) * scaleY);

    // Top-right Preset Bar (6 Factory Preset pills)
    {
        const int barX = sidebarW + juce::roundToInt(70.0f * scaleX);
        const int barW = getWidth() - barX - juce::roundToInt(6.0f * scaleX);
        const int btnGap = juce::roundToInt(3.0f * scaleX);
        const int btnW = (barW - btnGap * 5) / 6;
        const int btnH = juce::roundToInt(17.0f * scaleY);
        const int btnY = (presetH - btnH) / 2;

        for (int i = 0; i < sdtune::kNumFactoryPresets; ++i)
        {
            presetButtons[static_cast<size_t>(i)].setBounds(
                barX + i * (btnW + btnGap), btnY, btnW, btnH);
        }
    }

    // Top-right Visualizer below Preset Bar
    visualizer.setBounds(sidebarW, presetH, getWidth() - sidebarW, visH - presetH);

    // Bottom of Sidebar: Theme toggle pills
    {
        const int btnW = juce::roundToInt(64.0f * scaleX);
        const int btnH = juce::roundToInt(23.0f * scaleY);
        const int btnY = getHeight() - btnH - juce::roundToInt(14.0f * scaleY);
        lightDarkButton.setBounds(juce::roundToInt(11.0f * scaleX), btnY, btnW, btnH);
        colorThemeButton.setBounds(sidebarW - btnW - juce::roundToInt(11.0f * scaleX), btnY, btnW, btnH);
    }

    // Bottom-right 4 Columns (bottom margin 12px)
    const int ctrlX = sidebarW;
    const int ctrlY = visH + juce::roundToInt(24.0f * scaleY);
    const int ctrlW = getWidth() - sidebarW;
    const int ctrlH = getHeight() - ctrlY - juce::roundToInt(12.0f * scaleY);
    const int colW  = ctrlW / 4;

    const int rowH = ctrlH / 4;

    auto colRect = [&](int idx) -> juce::Rectangle<int>
    {
        return juce::Rectangle<int>(ctrlX + colW * idx, ctrlY, colW, ctrlH)
            .reduced(juce::roundToInt(4.0f * scaleX), 0);
    };

    auto placeKnob = [this, scaleX, scaleY](LabeledKnob& k, juce::Rectangle<int> cell)
    {
        const int lblH = juce::roundToInt(11.0f * scaleY);
        k.label.setFont(lookAndFeel.getNumericFontOptions(9.5f * scaleY));
        k.label.setBounds(cell.removeFromTop(lblH));
        k.slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false,
                                 juce::jmin(juce::roundToInt(72.0f * scaleX), cell.getWidth()),
                                 juce::roundToInt(13.0f * scaleY));
        k.slider.setBounds(cell);
    };

    // Column 1: SCALE & TUNE TO
    {
        auto col = colRect(0);
        const int keyAreaH = juce::roundToInt(static_cast<float>(rowH) * 1.5f);
        auto keyBox = col.removeFromTop(keyAreaH);
        const int keyH = (keyBox.getHeight() - juce::roundToInt(4.0f * scaleY)) / 2;
        const int whiteY = keyBox.getY() + keyH + juce::roundToInt(4.0f * scaleY);
        const int blackY = keyBox.getY();

        const float wkW = static_cast<float>(keyBox.getWidth()) / 7.0f;
        const int   bkW = juce::roundToInt(wkW * 0.90f);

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

        col.removeFromTop(juce::roundToInt(8.0f * scaleY));
        const int btnH = juce::roundToInt(23.0f * scaleY);
        scalePresetButton.setBounds(col.removeFromTop(btnH).reduced(4, 0));

        col.removeFromTop(juce::roundToInt(8.0f * scaleY));
        auto modeRow = col.removeFromTop(btnH);
        const int gap = juce::roundToInt(3.0f * scaleX);
        const int thirdW = (modeRow.getWidth() - gap * 2) / 3;
        tuneScaleButton.setBounds(modeRow.getX(), modeRow.getY(), thirdW, btnH);
        tuneMidiButton.setBounds(modeRow.getX() + thirdW + gap, modeRow.getY(), thirdW, btnH);
        tuneChordButton.setBounds(modeRow.getX() + (thirdW + gap) * 2, modeRow.getY(), thirdW, btnH);
    }

    // Column 2: CORRECTION & MIX (7 knobs on 2x4 grid)
    {
        auto col = colRect(1);
        const int halfW = col.getWidth() / 2;

        auto r0 = col.removeFromTop(rowH);
        placeKnob(tuneSpeedKnob, r0.removeFromLeft(halfW));
        placeKnob(nuanceKnob,    r0);

        auto r1 = col.removeFromTop(rowH);
        placeKnob(amountKnob,    r1.removeFromLeft(halfW));
        placeKnob(calibKnob,     r1);

        auto r2 = col.removeFromTop(rowH);
        placeKnob(bypLevelKnob,  r2.removeFromLeft(halfW));
        placeKnob(bypPanKnob,    r2);

        auto r3 = col.removeFromTop(rowH);
        placeKnob(masterVolKnob, r3.withSizeKeepingCentre(halfW, r3.getHeight()));
    }

    // Column 3: TONE 1 (MAIN)
    {
        auto col = colRect(2);
        const int halfW = col.getWidth() / 2;

        auto r0 = col.removeFromTop(rowH);
        placeKnob(t1LevelKnob, r0.removeFromLeft(halfW));
        placeKnob(t1PanKnob,   r0);

        auto r1 = col.removeFromTop(rowH);
        placeKnob(t1TransKnob, r1.removeFromLeft(halfW));
        placeKnob(t1FineKnob,  r1);

        auto r2 = col.removeFromTop(rowH);
        placeKnob(t1ShiftKnob, r2.removeFromLeft(halfW));
        t1PresvButton.setBounds(r2.withSizeKeepingCentre(halfW - juce::roundToInt(10.0f * scaleX),
                                                         juce::roundToInt(24.0f * scaleY)));
    }

    // Column 4: TONE 2 (HARMONY)
    {
        auto col = colRect(3);
        const int halfW = col.getWidth() / 2;

        auto r0 = col.removeFromTop(rowH);
        placeKnob(t2LevelKnob, r0.removeFromLeft(halfW));
        placeKnob(t2PanKnob,   r0);

        auto r1 = col.removeFromTop(rowH);
        placeKnob(t2TransKnob, r1.removeFromLeft(halfW));
        placeKnob(t2FineKnob,  r1);

        auto r2 = col.removeFromTop(rowH);
        placeKnob(t2ShiftKnob, r2.removeFromLeft(halfW));
        t2PresvButton.setBounds(r2.withSizeKeepingCentre(halfW - juce::roundToInt(10.0f * scaleX),
                                                         juce::roundToInt(24.0f * scaleY)));
    }
}
