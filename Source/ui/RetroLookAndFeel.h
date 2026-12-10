#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <BinaryData.h>
#include <algorithm>
#include <cmath>

namespace sdtune
{

struct ColorPalette
{
    juce::Colour baseBg;
    juce::Colour sidebarBg;
    juce::Colour mainAccent;
    juce::Colour subDecor;
    juce::Colour textMain;
    juce::Colour textInverted;
    juce::Colour headerBandBg;
    juce::Colour borderLine;
};

// Fixed Light / Orange palette (same as SD-EQ v1.1.3). No theme switching.
inline const ColorPalette kFixedPalette = {
    juce::Colour(0xFFFFFFFF), // baseBg
    juce::Colour(0xFFFF9800), // sidebarBg
    juce::Colour(0xFFFF8C00), // mainAccent
    juce::Colour(0xFFFFCC80), // subDecor
    juce::Colour(0xFF3B2E25), // textMain
    juce::Colour(0xFFFFFFFF), // textInverted
    juce::Colour(0xFF3B2E25), // headerBandBg
    juce::Colour(0xFFD6D6D6)  // borderLine
};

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

        setColour(juce::ComboBox::backgroundColourId, kFixedPalette.baseBg);
        setColour(juce::ComboBox::textColourId, kFixedPalette.textMain);
        setColour(juce::ComboBox::outlineColourId, kFixedPalette.textMain);
        setColour(juce::ComboBox::arrowColourId, kFixedPalette.textMain);

        setColour(juce::PopupMenu::backgroundColourId, kFixedPalette.baseBg);
        setColour(juce::PopupMenu::textColourId, kFixedPalette.textMain);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, kFixedPalette.mainAccent);
        setColour(juce::PopupMenu::highlightedTextColourId, kFixedPalette.textInverted);
    }

    // Base design size is 960x600. All heights passed to the font getters below
    // are base sizes; they are scaled by the UI scale set from the editor
    // (s = min(W / 960, H / 600)).
    void setUiScale(float newScale) noexcept
    {
        uiScale = juce::jlimit(0.5f, 3.0f, newScale);
    }

    float getUiScale() const noexcept { return uiScale; }

    const ColorPalette& getCurrentPalette() const noexcept { return kFixedPalette; }

    juce::Font displayFont(float height) const
    {
        return juce::Font(displayFontOptions(height));
    }

    juce::Font monoFont(float height) const
    {
        return juce::Font(monoFontOptions(height));
    }

    // Compatibility wrappers: heavy -> displayFont, numeric/medium -> monoFont.
    // Heights are base sizes; the UI scale is applied here (existing behaviour).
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
        return monoFont(std::max(10.0f, static_cast<float>(cb.getHeight()) * 0.68f));
    }

    juce::Font getPopupMenuFont() override
    {
        return monoFont(13.0f);
    }

    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPos, const float rotaryStartAngle,
                          const float rotaryEndAngle, juce::Slider& slider) override
    {
        const auto& p = getCurrentPalette();
        const bool moduleBypassed = static_cast<bool>(slider.getProperties().getWithDefault("moduleBypassed", false));
        const bool isBipolar      = static_cast<bool>(slider.getProperties().getWithDefault("bipolar", false));
        const bool active         = slider.isEnabled() && !moduleBypassed;

        const float cx = static_cast<float>(x) + static_cast<float>(width) * 0.5f;
        const float cy = static_cast<float>(y) + static_cast<float>(height) * 0.5f;
        const float angle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);

        // All small dimensions scale with the knob width so the dots and arcs
        // keep their proportions at any editor size.
        const float r = std::min(width, height) * 0.36f;
        const float unit = static_cast<float>(width) / 44.0f;
        // Dot ring radius: keep the dots inside the knob bounds.
        const float dotR = std::min(r + 4.8f * unit, std::min(width, height) * 0.5f - 2.5f * unit);
        const float dotRad = 1.5f * unit;

        // 1. 9 evenly-spaced circular scale dots around outer perimeter
        for (int i = 0; i < 9; ++i)
        {
            const float t = static_cast<float>(i) / 8.0f;
            const float dotAngle = rotaryStartAngle + t * (rotaryEndAngle - rotaryStartAngle);
            const float dx = cx + std::sin(dotAngle) * dotR;
            const float dy = cy - std::cos(dotAngle) * dotR;

            bool reached = false;
            if (isBipolar)
            {
                const float lo = std::min(0.5f, sliderPos) - 0.01f;
                const float hi = std::max(0.5f, sliderPos) + 0.01f;
                reached = (t >= lo && t <= hi);
            }
            else
            {
                reached = (sliderPos + 0.001f) >= t;
            }

            const auto dotCol = active
                ? (reached ? p.mainAccent : p.borderLine)
                : p.borderLine;
            g.setColour(dotCol);
            g.fillEllipse(dx - dotRad, dy - dotRad, dotRad * 2.0f, dotRad * 2.0f);
        }

        // 2. Track & Value arc with flat butt-capped endpoints
        {
            juce::Path bgArc;
            bgArc.addCentredArc(cx, cy, r, r, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
            g.setColour(p.borderLine);
            g.strokePath(bgArc, juce::PathStrokeType(2.8f * unit, juce::PathStrokeType::mitered, juce::PathStrokeType::butt));
        }

        if (isBipolar)
        {
            const float midAngle = 0.5f * (rotaryStartAngle + rotaryEndAngle);
            if (std::abs(sliderPos - 0.5f) > 0.005f)
            {
                juce::Path valArc;
                valArc.addCentredArc(cx, cy, r, r, 0.0f,
                                     std::min(midAngle, angle), std::max(midAngle, angle), true);
                g.setColour(active ? p.mainAccent : p.borderLine);
                g.strokePath(valArc, juce::PathStrokeType(2.8f * unit, juce::PathStrokeType::mitered, juce::PathStrokeType::butt));
            }
        }
        else if (sliderPos > 0.001f)
        {
            juce::Path valArc;
            valArc.addCentredArc(cx, cy, r, r, 0.0f, rotaryStartAngle, angle, true);
            g.setColour(active ? p.mainAccent : p.borderLine);
            g.strokePath(valArc, juce::PathStrokeType(2.8f * unit, juce::PathStrokeType::mitered, juce::PathStrokeType::butt));
        }

        // 3. Opaque center circle
        const float ir = r - 3.6f * unit;
        g.setColour(p.baseBg);
        g.fillEllipse(cx - ir, cy - ir, ir * 2.0f, ir * 2.0f);
        g.setColour(active ? (slider.isMouseOverOrDragging() ? p.mainAccent : p.textMain) : p.borderLine);
        g.drawEllipse(cx - ir, cy - ir, ir * 2.0f, ir * 2.0f, 1.5f * unit);

        // 4. Center pivot dot + straight needle
        g.fillEllipse(cx - 1.8f * unit, cy - 1.8f * unit, 3.6f * unit, 3.6f * unit);

        const float px = cx + std::sin(angle) * (ir - 1.5f * unit);
        const float py = cy - std::cos(angle) * (ir - 1.5f * unit);
        g.drawLine(cx, cy, px, py, 1.6f * unit);
    }

    void drawButtonBackground(juce::Graphics& g, juce::Button& button,
                              const juce::Colour&, bool shouldDrawButtonAsHighlighted,
                              bool shouldDrawButtonAsDown) override
    {
        const auto& p = getCurrentPalette();
        const auto bounds = button.getLocalBounds().toFloat().reduced(0.8f);
        const float corner = bounds.getHeight() * 0.5f; // piano / sidebar variants (existing)
        const float rad = std::min(5.0f, bounds.getHeight() * 0.45f); // standard buttons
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
                g.drawRoundedRectangle(bounds, corner, 1.5f);
            }
            else
            {
                g.setColour(shouldDrawButtonAsHighlighted ? p.headerBandBg : p.sidebarBg);
                g.fillRoundedRectangle(bounds, corner);
                g.setColour(p.textInverted);
                g.drawRoundedRectangle(bounds, corner, 1.4f);
            }
            return;
        }

        if (isDimmed)
        {
            g.setColour(isOn ? p.subDecor : p.baseBg);
            g.fillRoundedRectangle(bounds, rad);
            g.setColour(p.borderLine);
            g.drawRoundedRectangle(bounds, rad, 1.4f);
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
                g.fillRoundedRectangle(bounds, corner);
                g.setColour(p.mainAccent);
                g.drawRoundedRectangle(bounds, corner, 1.5f);
            }
            else
            {
                g.setColour(shouldDrawButtonAsHighlighted ? p.headerBandBg : p.textMain);
                g.fillRoundedRectangle(bounds, corner);
                g.setColour(p.borderLine);
                g.drawRoundedRectangle(bounds, corner, 1.4f);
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
            g.drawRoundedRectangle(bounds, rad, bounds.getHeight() * 0.07f);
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
            g.setColour(isOn ? p.textMain : p.borderLine);
        else if (isBlackKey)
            g.setColour(p.textInverted);
        else if (!button.isEnabled())
            g.setColour(p.borderLine);
        else
            g.setColour(isOn ? p.textInverted : p.textMain);

        const float fs = std::max(10.0f, static_cast<float>(button.getHeight()) * 0.58f);
        g.setFont(monoFont(fs));
        g.drawFittedText(button.getButtonText(), button.getLocalBounds().reduced(2, 0), juce::Justification::centred, 1, 0.88f);
    }

    void drawComboBox(juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox&) override
    {
        const auto& p = getCurrentPalette();
        auto bounds = juce::Rectangle<float>(0.8f, 0.8f, static_cast<float>(w) - 1.6f, static_cast<float>(h) - 1.6f);
        const float rad = static_cast<float>(h) * 0.28f;
        g.setColour(p.baseBg);
        g.fillRoundedRectangle(bounds, rad);
        g.setColour(p.textMain);
        g.drawRoundedRectangle(bounds, rad, static_cast<float>(h) * 0.08f);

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
