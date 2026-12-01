#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <functional>

#include "PluginProcessor.h"
#include "ui/PitchVisualizer.h"
#include "ui/RetroLookAndFeel.h"

namespace sdtune
{

/**
 * Custom rotary slider implementing all SD-Series UX rules (Section 4.3):
 *  - Left drag: normal sensitivity (240 px sweep)
 *  - Shift + Drag: 1/7.5 fine adjustment sensitivity (1800 px sweep, smoothly tracked without jumps)
 *  - Double-click / Ctrl + Click: reset to default value
 *  - Shift + Double-click / Alt + Click / Click value box: open inline text editor
 *  - Right-click: suppresses drag so host parameter context menu opens cleanly
 */
class RetroSlider : public juce::Slider
{
public:
    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isAltDown())
        {
            showTextBox();
            return;
        }
        if (e.mods.isPopupMenu())
            return;

        if (e.mods.isCtrlDown() && isDoubleClickReturnEnabled())
        {
            startedDragging();
            setValue(getDoubleClickReturnValue(), juce::sendNotificationSync);
            stoppedDragging();
            wasCtrlReset = true;
            return;
        }

        wasCtrlReset = false;
        accumulatedNorm = valueToProportionOfLength(getValue());
        lastDragPos = e.position;
        juce::Slider::mouseDown(e);
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (!isEnabled() || e.mods.isPopupMenu() || e.mods.isAltDown() || e.mods.isCtrlDown())
            return;

        const float dx = e.position.x - lastDragPos.x;
        const float dy = lastDragPos.y - e.position.y;
        lastDragPos = e.position;

        const double pixelsPerFullSweep = e.mods.isShiftDown() ? 1800.0 : 240.0; // Shift = 1/7.5x of 240
        const double deltaNorm = static_cast<double>(dx + dy) / pixelsPerFullSweep;
        accumulatedNorm = juce::jlimit(0.0, 1.0, accumulatedNorm + deltaNorm);
        setValue(snapValue(proportionOfLengthToValue(accumulatedNorm), notDragging), juce::sendNotificationSync);
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        if (e.mods.isShiftDown())
        {
            showTextBox();
            return;
        }
        juce::Slider::mouseDoubleClick(e);
        accumulatedNorm = valueToProportionOfLength(getValue());
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            return;

        if (wasCtrlReset)
        {
            wasCtrlReset = false;
            return;
        }

        juce::Slider::mouseUp(e);
    }

private:
    juce::Point<float> lastDragPos {};
    double accumulatedNorm = 0.0;
    bool wasCtrlReset = false;
};

} // namespace sdtune

class SDTuneAudioProcessorEditor : public juce::AudioProcessorEditor,
                                     private juce::Timer,
                                     private juce::AudioProcessorValueTreeState::Listener
{
public:
    explicit SDTuneAudioProcessorEditor(SDTuneAudioProcessor&);
    ~SDTuneAudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    struct LabeledKnob
    {
        sdtune::RetroSlider slider;
        juce::Label label;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };

    void timerCallback() override;
    void parameterChanged(const juce::String& parameterID, float newValue) override;
    void mouseUp(const juce::MouseEvent& event) override;

    void setupKnob(LabeledKnob& knob, const juce::String& paramId, const juce::String& name,
                   bool bipolar,
                   std::function<juce::String(double)> textFormatter = nullptr,
                   std::function<double(const juce::String&)> textParser = nullptr);
    void setupToggleButton(juce::TextButton& btn, const juce::String& paramId, const juce::String& text,
                           bool isBlackKey, std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>& attachment);

    void showScalePresetMenu();
    void updateVisualStates();
    void applyTheme();
    void rebuildSidebarDecorPath();

    SDTuneAudioProcessor& audioProcessor;
    sdtune::RetroLookAndFeel lookAndFeel;
    sdtune::PitchVisualizer visualizer;

    // Top-right 6 Factory Preset Pills
    std::array<juce::TextButton, sdtune::kNumFactoryPresets> presetButtons;
    int lastPresetIdx = 0;
    int lastObservedProgram = 0;
    std::atomic<bool> isApplyingPreset { false };

    // Sidebar Theme Controls
    juce::TextButton lightDarkButton { "LIGHT" };
    juce::TextButton colorThemeButton { "ORG" };
    bool isDarkTheme = false;
    bool isCyanTheme = false;

    // Column 1: SCALE & TUNE TO
    std::array<juce::TextButton, 12> scaleNoteButtons;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, 12> scaleNoteAttachments;
    juce::TextButton scalePresetButton { "SCALE PRESET" };
    juce::TextButton tuneScaleButton   { "SCALE" };
    juce::TextButton tuneMidiButton    { "MIDI" };
    juce::TextButton tuneChordButton   { "CHORD" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> tuneScaleAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> tuneMidiAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> tuneChordAttachment;

    // Column 2: CORRECTION & MIX (7 knobs)
    LabeledKnob tuneSpeedKnob, nuanceKnob, amountKnob, calibKnob;
    LabeledKnob bypLevelKnob, bypPanKnob, masterVolKnob;

    // Column 3: TONE 1 (MAIN) (5 knobs + 1 toggle)
    LabeledKnob t1LevelKnob, t1PanKnob, t1TransKnob, t1FineKnob, t1ShiftKnob;
    juce::TextButton t1PresvButton { "PRESV" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> t1PresvAttachment;

    // Column 4: TONE 2 (HARMONY) (5 knobs + 1 toggle)
    LabeledKnob t2LevelKnob, t2PanKnob, t2TransKnob, t2FineKnob, t2ShiftKnob;
    juce::TextButton t2PresvButton { "PRESV" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> t2PresvAttachment;

    // Cached Y2K honeycomb & 45-degree geometric vector decor paths
    juce::Path sidebarDecorStrokePath;
    juce::Path sidebarDecorFillPath;
    juce::Path sidebarDecorSubFillPath;

    // Cached telemetry for sidebar repaint checks
    sdtune::PitchPacket lastTelePacket {};
    float lastCalibHz = 440.0f;
    bool  lastT1Muted = false;
    bool  lastT2Muted = true;
    bool  lastBypMuted = false;

    // Power-saving idle state (60 Hz -> 2 Hz when silent > 1 s)
    bool              isSilentIdle = false;
    std::atomic<bool> isSilentIdleAtomic { false };
    std::atomic<bool> paramsDirty { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SDTuneAudioProcessorEditor)
};
