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
        {
            // P1-6: still end the drag. Slider::mouseUp() resets the
            // current drag (ScopedDragNotification -> stoppedDragging()),
            // which closes the parameter change gesture; returning early
            // left the gesture open until the next mouseDown.
            juce::Slider::mouseUp(e);
            return;
        }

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

/**
 * Compact calibration control for the second header row (24 px high):
 * shows "CALIB 440.0 Hz". Same operation scheme as RetroSlider (P1-1):
 *  - Vertical drag changes the value (0.1 Hz/px, Shift = 0.01 Hz/px),
 *    accumulated from the last drag position so pressing/releasing Shift
 *    mid-drag does not jump the value
 *  - Mouse wheel changes the value (0.1 Hz/notch, Shift = 0.01 Hz/notch)
 *  - Double-click / Ctrl + Click: reset to 440.0 Hz
 *  - Shift + Double-click / Alt + Click: open inline text editor
 *  - Right-click: host parameter context menu (via the editor)
 * Automation gestures are begun/ended around drags, wheel moves and text
 * edits. Dragging is vertical only: the control is narrow, so horizontal
 * movement must not change the value.
 */
class CalibControl : public juce::Component
{
public:
    CalibControl(SDTuneAudioProcessor& proc, RetroLookAndFeel& laf)
        : processor(proc), lookAndFeel(laf)
    {
        // P1-1: the editor's mouseUp() reads the component ID to find the
        // parameter for the host context menu.
        setComponentID("calib");
        valueLabel.setEditable(true, false, false);
        valueLabel.setInterceptsMouseClicks(false, false);
        valueLabel.setJustificationType(juce::Justification::centredRight);
        valueLabel.setColour(juce::Label::textColourId, lookAndFeel.getCurrentPalette().textMain);
        valueLabel.onTextChange = [this] { applyLabelText(); };
        addAndMakeVisible(valueLabel);
        refreshFromParameter();
    }

    void refreshFromParameter()
    {
        if (dragging || valueLabel.isBeingEdited())
            return;
        valueLabel.setText(juce::String(currentHz(), 1) + " Hz", juce::dontSendNotification);
    }

    void paint(juce::Graphics& g) override
    {
        const auto& pal = lookAndFeel.getCurrentPalette();
        g.setColour(pal.textMain);
        g.setFont(lookAndFeel.displayFont(11.5f));
        g.drawText("CALIB", juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(getWidth()) * 0.42f,
                                                    static_cast<float>(getHeight())),
                   juce::Justification::centredLeft, false);
    }

    void resized() override
    {
        valueLabel.setFont(lookAndFeel.monoFont(12.0f));
        const int labelX = juce::roundToInt(static_cast<float>(getWidth()) * 0.42f);
        valueLabel.setBounds(labelX, 0, getWidth() - labelX, getHeight());
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        // Same guard order as RetroSlider::mouseDown: Alt opens the text
        // editor, a popup-menu click does nothing, Ctrl resets. Only a
        // plain left drag begins a change gesture.
        if (e.mods.isAltDown())
        {
            valueLabel.showEditor();
            return;
        }
        if (e.mods.isPopupMenu())
            return;

        if (e.mods.isCtrlDown())
        {
            if (auto* param = getCalibParam())
            {
                param->beginChangeGesture();
                setHz(440.0f);
                param->endChangeGesture();
            }
            return;
        }

        lastDragPos = e.position;
        accumulatedHz = currentHz();
        dragging = true;
        if (auto* param = getCalibParam())
            param->beginChangeGesture();
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (! dragging || e.mods.isPopupMenu() || e.mods.isAltDown() || e.mods.isCtrlDown())
            return;
        // Delta accumulation: only the movement since the last event is
        // scaled by the current Shift state, so pressing/releasing Shift
        // mid-drag cannot jump the value.
        const float dy = lastDragPos.y - e.position.y;
        lastDragPos = e.position;
        const float step = e.mods.isShiftDown() ? 0.01f : 0.1f; // Hz per px
        accumulatedHz = juce::jlimit(430.0f, 450.0f, accumulatedHz + dy * step);
        setHz(accumulatedHz);
    }

    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        if (e.mods.isAnyMouseButtonDown())
            return;
        // Skip duplicate wheel events for the same timestamp (same guard
        // as juce::Slider::Pimpl::mouseWheelMove).
        if (e.eventTime == lastMouseWheelTime)
            return;
        lastMouseWheelTime = e.eventTime;

        const float step = e.mods.isShiftDown() ? 0.01f : 0.1f; // Hz per notch
        const float deltaHz = wheel.deltaY * (wheel.isReversed ? -1.0f : 1.0f) * step;
        // Exact-zero comparison would warn (-Wfloat-equal); deltas
        // below 1e-6 Hz are far under the 0.01 Hz step and a no-op.
        if (std::abs(deltaHz) < 1e-6f)
            return;
        if (auto* param = getCalibParam())
        {
            param->beginChangeGesture();
            setHz(currentHz() + deltaHz);
            param->endChangeGesture();
        }
        refreshFromParameter();
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (! dragging)
            return;
        dragging = false;
        if (auto* param = getCalibParam())
            param->endChangeGesture();
        refreshFromParameter();
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        // Same assignment as RetroSlider::mouseDoubleClick. Note this is
        // reversed from the previous behaviour (plain double-click used to
        // open the text editor; Shift + double-click now does that).
        if (e.mods.isShiftDown())
        {
            valueLabel.showEditor();
            return;
        }
        if (auto* param = getCalibParam())
        {
            param->beginChangeGesture();
            setHz(440.0f);
            param->endChangeGesture();
        }
    }

private:
    float currentHz() const
    {
        if (auto* v = processor.getAPVTS().getRawParameterValue("calib"))
            return v->load();
        return 440.0f;
    }

    juce::RangedAudioParameter* getCalibParam()
    {
        return processor.getAPVTS().getParameter("calib");
    }

    void setHz(float hz)
    {
        const float clamped = juce::jlimit(430.0f, 450.0f, hz);
        if (auto* param = getCalibParam())
            param->setValueNotifyingHost(param->convertTo0to1(clamped));
        valueLabel.setText(juce::String(clamped, 1) + " Hz", juce::dontSendNotification);
    }

    // Strict text validation (P0-3 range extension): defined in
    // PluginEditor.cpp so it can share tryParseDoubleWithSuffix with the
    // knob parsers. Rejects trailing garbage ("12abc"); a non-positive
    // value still reverts to the current value.
    void applyLabelText();

    SDTuneAudioProcessor& processor;
    RetroLookAndFeel& lookAndFeel;
    juce::Label valueLabel;
    juce::Point<float> lastDragPos {};
    float accumulatedHz = 440.0f;
    juce::Time lastMouseWheelTime {};
    bool dragging = false;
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
    void checkReviewModeEntry();
    void parameterChanged(const juce::String& parameterID, float newValue) override;
    void mouseUp(const juce::MouseEvent& event) override;
    void mouseDown(const juce::MouseEvent& event) override;
    void showAbMenu();

    void setupKnob(LabeledKnob& knob, const juce::String& paramId, const juce::String& name,
                   bool bipolar,
                   std::function<juce::String(double)> textFormatter = nullptr,
                   std::function<double(const juce::String&)> textParser = nullptr);
    void setupToggleButton(juce::TextButton& btn, const juce::String& paramId, const juce::String& text,
                           bool isBlackKey, std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>& attachment);

    void showScalePresetMenu();
    void updateVisualStates();
    void updateLimiterIndicator();
    void applyFixedPalette();
    void rebuildDeckDecorPath();

    // Two-row header layout (base size): row 1 is 28 px (logo, status
    // badge, DETECTED / TARGET readouts, A/B, 6 preset pills), row 2 is
    // 24 px (PITCH SCOPE badge, scale-name readout, range switch, CALIB,
    // LAT, LIM indicator, spec tag). Shared by paint() and resized().
    // limRect / specTagRect / logoRect / statusBadgeRect / the DETECTED
    // and TARGET rects are paint-only; the rest place components.
    struct HeaderLayout
    {
        juce::Rectangle<int> logoRect;
        juce::Rectangle<int> statusBadgeRect;
        juce::Rectangle<int> detectedLabelRect;
        juce::Rectangle<int> detectedValueRect;
        juce::Rectangle<int> targetLabelRect;
        juce::Rectangle<int> targetValueRect;
        juce::Rectangle<int> abRect;
        std::array<juce::Rectangle<int>, sdtune::kNumFactoryPresets> presetRects;
        juce::Rectangle<int> titleRect;
        juce::Rectangle<int> readoutRect;
        juce::Rectangle<int> range14Rect;
        juce::Rectangle<int> range24Rect;
        juce::Rectangle<int> calibRect;
        juce::Rectangle<int> latencyRect;
        juce::Rectangle<int> limRect;
        juce::Rectangle<int> specTagRect;
    };
    HeaderLayout getHeaderLayout() const;

    // Header scale-name readout: last applied scale preset + root, or CUSTOM
    // after a manual note-button toggle. Initial state is preset 0 (Chromatic)
    // at root C, matching the processor default (all 12 notes on).
    int lastScalePresetIdx = 0;
    int lastScaleRootIdx = 0;
    bool scaleNameIsCustom = false;
    // Last scale mask seen by the header readout logic. The timer
    // compares the live mask against this to catch mask changes that
    // bypass the editor's own controls (A/B swap, host state load,
    // host automation of the scale note parameters).
    std::array<bool, 12> lastScaleMaskCache {};
    std::array<bool, 12> readScaleMask() const;
    void markScaleCustom();
    void refreshScaleNameFromMask();
    juce::String getScaleNameText() const;
    static juce::String getScalePresetShortName(int presetIdx);

    SDTuneAudioProcessor& audioProcessor;
    sdtune::RetroLookAndFeel lookAndFeel;
    sdtune::PitchVisualizer visualizer;
    sdtune::CalibControl calibControl;

    // Latency mode cycler in the second header row, replacing the
    // static "16.0 ms PDC" micro-tag. Click cycles 16 -> 8 -> 4 ms;
    // switching re-initialises the DSP.
    juce::TextButton latencyButton { "LAT 16 ms" };
    void updateLatencyButtonText();

    // Top-right 6 Factory Preset Pills (short labels; full names in tooltips)
    std::array<juce::TextButton, sdtune::kNumFactoryPresets> presetButtons;
    int lastPresetIdx = 0;
    int lastObservedProgram = 0;
    std::atomic<bool> isApplyingPreset { false };

    // Header range switch (14 / 24 semitones) for the piano roll
    juce::TextButton range14Button { "14st" };
    juce::TextButton range24Button { "24st" };

    // Header A/B compare slot button (right-click copies the current slot)
    juce::TextButton abBtn { "A" };

    // Column 1: SCALE & TUNE TO
    std::array<juce::TextButton, 12> scaleNoteButtons;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, 12> scaleNoteAttachments;
    juce::TextButton scalePresetButton { "SCALE PRESET" };
    // Audit fix 2026-12-22 (P0/P1): key/scale lock toggle next to
    // SCALE PRESET. ON (default) keeps the current scale mask when a
    // factory preset is applied.
    juce::TextButton scaleLockButton { "LOCK" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> scaleLockAttachment;
    juce::TextButton tuneScaleButton   { "SCALE" };
    juce::TextButton tuneMidiButton    { "MIDI" };
    juce::TextButton tuneChordButton   { "CHORD" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> tuneScaleAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> tuneMidiAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> tuneChordAttachment;

    // Column 2: CORRECTION & MIX (8 knobs: 4 per row)
    LabeledKnob tuneSpeedKnob, nuanceKnob, amountKnob, humanizeKnob;
    LabeledKnob noteTransKnob, bypLevelKnob, bypPanKnob, masterVolKnob;

    // Column 3: TONE 1 (MAIN) (5 knobs + 2 toggles)
    LabeledKnob t1LevelKnob, t1PanKnob, t1TransKnob, t1FineKnob, t1ShiftKnob;
    juce::TextButton t1PresvButton { "PRESV" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> t1PresvAttachment;
    juce::TextButton t1DiatonicButton { "DIAT" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> t1DiatonicAttachment;

    // Column 4: TONE 2 (HARMONY) (5 knobs + 2 toggles)
    LabeledKnob t2LevelKnob, t2PanKnob, t2TransKnob, t2FineKnob, t2ShiftKnob;
    juce::TextButton t2PresvButton { "PRESV" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> t2PresvAttachment;
    juce::TextButton t2DiatonicButton { "DIAT" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> t2DiatonicAttachment;

    // Cached Zone C deck bus-line decor (rebuilt in resized(), drawn in paint())
    juce::Path deckBusStrokePath;
    juce::Path deckBusViaPath;

    // Cached telemetry for header row 1 repaint checks
    sdtune::PitchPacket lastTelePacket {};
    bool  lastT1Muted = false;
    bool  lastT2Muted = true;
    bool  lastBypMuted = false;
    bool  prevHostPlayingForReview = true;

    // Limiter indicator state (P2-b): lit while the safety limiter is
    // reducing (GR > 0.01 dB). Read from the processor's atomic in
    // timerCallback(); only the LIM rect is repainted on change.
    bool lastLimiterLit = false;

    // Power-saving idle state (60 Hz -> 10 Hz when silent > 1 s).
    // Wake-up is poll-only: the 10 Hz timer checks paramsDirty before
    // the silence check, so parameter changes during silence still
    // reach the UI within 0.1 s without a callAsync from the audio
    // thread (same approach as SD-Verb / SD-EQ).
    bool              isSilentIdle = false;
    std::atomic<bool> paramsDirty { false };

    // Set by parameterChanged() (which can run on the audio thread) when a
    // parameter edit invalidates the preset highlight; timerCallback()
    // clears the highlight on the message thread. Poll-only, like
    // paramsDirty: no callAsync, no allocation, no lock on the audio
    // thread, and knob drags collapse into a single flag.
    std::atomic<bool> presetToggleDirty { false };

    // Cached header row 1 readout strings, rebuilt only when the displayed
    // value changes (see getDetectedPitchReadoutCached /
    // getTargetNoteReadoutCached). The TARGET readout is the note name
    // only; the Hz value is shown by the CALIB control.
    juce::String cachedDetectedPitchStr { "--- --c" };
    juce::String cachedTargetNoteStr { "---" };
    int cachedDetectedVoiced = -1;
    int cachedDetectedNote = 0;
    int cachedDetectedCents = 0;
    int cachedTargetVoiced = -1;
    int cachedTargetNote = 0;

    // P0-5: a TooltipWindow must exist for the setTooltip() calls to show
    // anything. Declared last so it is destroyed first (members are
    // destroyed in reverse declaration order), before the buttons it
    // shows tips for. Default delay (700 ms), default appearance.
    juce::TooltipWindow tooltipWindow { this };

    const juce::String& getDetectedPitchReadoutCached();
    const juce::String& getTargetNoteReadoutCached();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SDTuneAudioProcessorEditor)
};
