#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <BinaryData.h>
#include <algorithm>
#include <cmath>

#include "SDCommonUI.h"

namespace sdtune
{

// ---------------------------------------------------------------------------
// SD-Tune-specific decoration helper. The shared SD-Series geometry
// (palette, pixel snapping, honeycomb cells, parallel 45-degree traces,
// chamfered frames, gussets, fade vias, knob drawing) lives in
// SDCommonUI.h (namespace sd::ui), copied here by sync.sh. Only the
// rosette-cell style routing below is specific to this plug-in.
// ---------------------------------------------------------------------------
namespace decor
{

// Appends one rosette cell to the fill path for its style and to the matching
// outline path. Style 0 = dark fill (headerBandBg) with a light outline,
// style 1 = light fill (textInverted) with a dark outline,
// style 2 = sub fill (subDecor) with a light outline. Any of the paths may
// be nullptr to skip that part.
inline void addRosetteCell(juce::Path* darkFill, juce::Path* lightFill, juce::Path* subFill,
                           juce::Path* darkOutline, juce::Path* lightOutline,
                           juce::Point<float> centre, float radius, int style)
{
    if (style == 0)
    {
        if (darkFill != nullptr)     sd::ui::addHexagon(*darkFill, centre.x, centre.y, radius);
        if (lightOutline != nullptr) sd::ui::addHexagon(*lightOutline, centre.x, centre.y, radius);
    }
    else if (style == 1)
    {
        if (lightFill != nullptr)   sd::ui::addHexagon(*lightFill, centre.x, centre.y, radius);
        if (darkOutline != nullptr) sd::ui::addHexagon(*darkOutline, centre.x, centre.y, radius);
    }
    else
    {
        if (subFill != nullptr)      sd::ui::addHexagon(*subFill, centre.x, centre.y, radius);
        if (lightOutline != nullptr) sd::ui::addHexagon(*lightOutline, centre.x, centre.y, radius);
    }
}

} // namespace decor

/**
 * SD-Series Y2K / BMS BGA-inspired opaque high-contrast vector LookAndFeel:
 *  - Strictly opaque solid surfaces (no blur, no shadows, no translucency)
 *  - Butt-capped rotary value arcs (unipolar or center-zero bipolar) + 9 dot scale ticks
 *  - Opaque center cap + pivot dot + straight needle
 *  - Crisp capsule buttons (including black-key variant for 12-note keyboard)
 *  - Fixed Light / Orange palette; Audiowide (display) + Share Tech Mono (body)
 */
class RetroLookAndFeel : public juce::LookAndFeel_V4
{
public:
    RetroLookAndFeel()
    {
        displayTypeface = juce::Typeface::createSystemTypefaceFor(
            BinaryData::AudiowideRegular_ttf,
            BinaryData::AudiowideRegular_ttfSize);
        monoTypeface = juce::Typeface::createSystemTypefaceFor(
            BinaryData::ShareTechMonoRegular_ttf,
            BinaryData::ShareTechMonoRegular_ttfSize);

        setColour(juce::ComboBox::backgroundColourId, sd::ui::kPalette.baseBg);
        setColour(juce::ComboBox::textColourId, sd::ui::kPalette.textMain);
        setColour(juce::ComboBox::outlineColourId, sd::ui::kPalette.textMain);
        setColour(juce::ComboBox::arrowColourId, sd::ui::kPalette.textMain);

        setColour(juce::PopupMenu::backgroundColourId, sd::ui::kPalette.baseBg);
        setColour(juce::PopupMenu::textColourId, sd::ui::kPalette.textMain);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, sd::ui::kPalette.mainAccent);
        setColour(juce::PopupMenu::highlightedTextColourId, sd::ui::kPalette.textInverted);
    }

    // Base design size is 960x600. All heights passed to the font getters below
    // are base sizes; they are scaled by the UI scale set from the editor
    // (s = min(W / 960, H / 600)).
    void setUiScale(float newScale) noexcept
    {
        uiScale = juce::jlimit(0.5f, 3.0f, newScale);
    }

    float getUiScale() const noexcept { return uiScale; }

    const sd::ui::ThemePalette& getCurrentPalette() const noexcept { return sd::ui::kPalette; }

    // Base-size getters: the height is a 960x600 base size and the UI
    // scale is applied here, so every call site that passes a base size
    // scales with the window.
    juce::Font displayFont(float height) const
    {
        return juce::Font(displayFontOptions(height * uiScale));
    }

    juce::Font monoFont(float height) const
    {
        return juce::Font(monoFontOptions(height * uiScale));
    }

    // Physical-pixel getters: the height is already in device pixels
    // (derived from a component height or a cache render scale), so no
    // UI scale is applied. Use these wherever the size comes from real
    // pixel geometry instead of a base size, to avoid double scaling.
    juce::Font displayFontPhysical(float heightPx) const
    {
        return juce::Font(displayFontOptions(heightPx));
    }

    juce::Font monoFontPhysical(float heightPx) const
    {
        return juce::Font(monoFontOptions(heightPx));
    }

    // Compatibility wrappers: heavy -> display, numeric/medium -> mono.
    // Heights are base sizes; the UI scale is applied exactly once here
    // (these call the private options builders directly, not the
    // base-size getters above, so there is no double scaling).
    juce::FontOptions getHeavyFontOptions(float height) const
    {
        return displayFontOptions(height * uiScale);
    }

    juce::FontOptions getNumericFontOptions(float height) const
    {
        return monoFontOptions(height * uiScale);
    }

    juce::FontOptions getMediumFontOptions(float height) const
    {
        return monoFontOptions(height * uiScale);
    }

    juce::Font getLabelFont(juce::Label& label) override
    {
        if (dynamic_cast<juce::Slider*>(label.getParentComponent()) != nullptr)
        {
            // Knob value boxes: mono 12.0 px (base size)
            return juce::Font(getMediumFontOptions(12.0f));
        }
        // Any other label: mono, at least 11.5 px (base size)
        const float baseH = static_cast<float>(label.getHeight()) / juce::jmax(0.5f, uiScale);
        return juce::Font(getMediumFontOptions(juce::jmax(11.5f, baseH * 0.85f)));
    }

    juce::Font getComboBoxFont(juce::ComboBox& cb) override
    {
        // cb.getHeight() is a physical pixel height, so the physical
        // getter is used (the 14 px cap is scaled explicitly).
        return monoFontPhysical(juce::jlimit(10.0f, 14.0f * uiScale,
                                             static_cast<float>(cb.getHeight()) * 0.68f));
    }

    juce::Font getPopupMenuFont() override
    {
        return monoFont(13.0f);
    }

    // Knob drawing is the shared SD-Series knob (sd::ui::drawKnob): fixed
    // 270-degree sweep, 9 dot ticks, butt-capped arcs, pixel-snapped
    // centre. The sliders use the same sweep via setRotaryParameters().
    // While the module is bypassed the knob is drawn disabled (value arc
    // in borderLine, invisible against the track), as before.
    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPos, float, float, juce::Slider& slider) override
    {
        const bool moduleBypassed = static_cast<bool>(slider.getProperties().getWithDefault("moduleBypassed", false));
        const bool bipolar = static_cast<bool>(slider.getProperties().getWithDefault("bipolar", false));
        const float center = juce::jlimit(0.0f, 1.0f,
            static_cast<float>(static_cast<double>(slider.getProperties().getWithDefault("bipolarCenter", 0.5))));

        sd::ui::drawKnob(g, juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y),
                                                  static_cast<float>(width), static_cast<float>(height)),
                         sliderPos, slider.isMouseOverOrDragging(), slider.isMouseButtonDown(),
                         slider.isEnabled() && !moduleBypassed, bipolar, center);
    }

    void drawButtonBackground(juce::Graphics& g, juce::Button& button,
                              const juce::Colour&, bool shouldDrawButtonAsHighlighted,
                              bool shouldDrawButtonAsDown) override
    {
        const auto& p = getCurrentPalette();
        const auto bounds = button.getLocalBounds().toFloat().reduced(0.8f);
        const float w = bounds.getWidth();
        const float h = bounds.getHeight();
        // Corner radius cap: tall narrow buttons (piano black keys) must not
        // collapse into ellipses, so the radius is limited by width as well
        // as height. The sidebar pill keeps its half-height radius, capped
        // by a quarter of the width.
        const float corner = std::min(h * 0.5f, w * 0.25f); // sidebar variant
        const float rad = juce::jmin(5.0f * uiScale, w * 0.25f, h * 0.45f);
        const bool isOn = button.getToggleState();
        const bool onSidebar   = static_cast<bool>(button.getProperties().getWithDefault("onSidebar", false));
        const bool isBlackKey  = static_cast<bool>(button.getProperties().getWithDefault("pianoBlackKey", false));
        const bool isDimmed    = static_cast<bool>(button.getProperties().getWithDefault("moduleBypassed", false));
        const bool isDark      = static_cast<bool>(button.getProperties().getWithDefault("darkStyle", false));

        if (onSidebar)
        {
            if (isOn)
            {
                g.setColour(shouldDrawButtonAsDown ? p.subDecor : p.textInverted);
                g.fillRoundedRectangle(bounds, corner);
                g.setColour(p.textInverted);
                g.drawRoundedRectangle(bounds, corner, sd::ui::kFrameLine * uiScale);
            }
            else
            {
                g.setColour(shouldDrawButtonAsHighlighted ? p.headerBandBg : p.sidebarBg);
                g.fillRoundedRectangle(bounds, corner);
                g.setColour(p.textInverted);
                g.drawRoundedRectangle(bounds, corner, sd::ui::kFrameLine * uiScale);
            }
            return;
        }

        if (isDimmed)
        {
            g.setColour(isOn ? p.subDecor : p.baseBg);
            g.fillRoundedRectangle(bounds, rad);
            g.setColour(p.borderLine);
            g.drawRoundedRectangle(bounds, rad, sd::ui::kFrameLine * uiScale);
            return;
        }

        if (isBlackKey)
        {
            if (isOn)
            {
                // Darker accent fill with a bright accent rim: still reads as a
                // black key, but distinct from both the white-key ON fill and
                // the black-key OFF fill
                g.setColour(shouldDrawButtonAsDown ? p.headerBandBg
                                                   : p.mainAccent.darker(0.35f));
                g.fillRoundedRectangle(bounds, rad);
                g.setColour(p.mainAccent);
                g.drawRoundedRectangle(bounds, rad, sd::ui::kFrameLine * uiScale);
            }
            else
            {
                g.setColour(shouldDrawButtonAsHighlighted ? p.headerBandBg : p.textMain);
                g.fillRoundedRectangle(bounds, rad);
                g.setColour(p.borderLine);
                g.drawRoundedRectangle(bounds, rad, sd::ui::kFrameLine * uiScale);
            }
            return;
        }

        // Standard button (SD-EQ v1.1.3): ON = accent fill, OFF = baseBg fill
        // with an accent outline.
        const juce::Colour accent = isDark ? p.textMain : p.mainAccent;
        const juce::Colour border = button.isEnabled() ? accent : p.borderLine;

        g.setColour(isOn ? border : p.baseBg);
        g.fillRoundedRectangle(bounds, rad);
        if (!isOn)
        {
            g.setColour(border);
            g.drawRoundedRectangle(bounds, rad, sd::ui::kFrameLine * uiScale);
        }
    }

    void drawButtonText(juce::Graphics& g, juce::TextButton& button,
                        bool, bool) override
    {
        const auto& p = getCurrentPalette();
        const bool isOn       = button.getToggleState();
        const bool onSidebar  = static_cast<bool>(button.getProperties().getWithDefault("onSidebar", false));
        const bool isBlackKey = static_cast<bool>(button.getProperties().getWithDefault("pianoBlackKey", false));
        const bool isDimmed   = static_cast<bool>(button.getProperties().getWithDefault("moduleBypassed", false));

        if (onSidebar)
            g.setColour(isOn ? p.sidebarBg : p.textInverted);
        else if (isDimmed)
            g.setColour(isOn ? p.textMain : p.textDisabled);
        else if (isBlackKey)
            g.setColour(p.textInverted);
        else if (!button.isEnabled())
            g.setColour(p.textDisabled);
        else
            g.setColour(isOn ? p.textInverted : p.textMain);

        // Font size cap: tall buttons (piano black keys) must not grow the
        // text until it ellipsizes. fs is derived from the physical button
        // height, so the physical getter is used (no extra UI scale).
        const float fs = juce::jlimit(10.0f, 14.0f * uiScale,
                                      static_cast<float>(button.getHeight()) * 0.52f);
        g.setFont(monoFontPhysical(fs));
        g.drawFittedText(button.getButtonText(), button.getLocalBounds().reduced(2, 0), juce::Justification::centred, 1, 0.65f);
    }

    void drawComboBox(juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox&) override
    {
        const auto& p = getCurrentPalette();
        auto bounds = juce::Rectangle<float>(0.8f, 0.8f, static_cast<float>(w) - 1.6f, static_cast<float>(h) - 1.6f);
        const float rad = std::min(5.0f * uiScale, static_cast<float>(h) * 0.28f);
        g.setColour(p.baseBg);
        g.fillRoundedRectangle(bounds, rad);
        g.setColour(p.textMain);
        g.drawRoundedRectangle(bounds, rad, sd::ui::kFrameLine * uiScale);

        juce::Path arrow;
        const float ax = static_cast<float>(w) - static_cast<float>(h) * 0.625f;
        const float ay = static_cast<float>(h) * 0.5f;
        const float ahw = static_cast<float>(h) * 0.19f;
        arrow.addTriangle(ax - ahw, ay - static_cast<float>(h) * 0.125f,
                          ax + ahw, ay - static_cast<float>(h) * 0.125f,
                          ax, ay + static_cast<float>(h) * 0.156f);
        g.fillPath(arrow);
    }

private:
    juce::FontOptions displayFontOptions(float height) const
    {
        if (displayTypeface != nullptr)
            return juce::FontOptions(displayTypeface).withHeight(height);
        return juce::FontOptions(height, juce::Font::bold);
    }

    juce::FontOptions monoFontOptions(float height) const
    {
        if (monoTypeface != nullptr)
            return juce::FontOptions(monoTypeface).withHeight(height);
        return juce::FontOptions(height, juce::Font::plain);
    }

    juce::Typeface::Ptr displayTypeface;
    juce::Typeface::Ptr monoTypeface;
    float uiScale = 1.0f;
};

} // namespace sdtune
