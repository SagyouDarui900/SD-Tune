#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <BinaryData.h>
#include <array>
#include <cmath>

namespace sdtune
{

enum class ThemeId : int
{
    LightOrange = 0,
    DarkOrange  = 1,
    LightCyan   = 2,
    DarkCyan    = 3
};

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

inline ColorPalette getPalette(ThemeId id) noexcept
{
    switch (id)
    {
        case ThemeId::LightOrange:
            return {
                juce::Colour(0xFFFFFFFF), // baseBg
                juce::Colour(0xFFFF9800), // sidebarBg
                juce::Colour(0xFFFF8C00), // mainAccent
                juce::Colour(0xFFFFCC80), // subDecor
                juce::Colour(0xFF3B2E25), // textMain
                juce::Colour(0xFFFFFFFF), // textInverted
                juce::Colour(0xFF3B2E25), // headerBandBg
                juce::Colour(0xFFD6D6D6)  // borderLine
            };
        case ThemeId::DarkOrange:
            return {
                juce::Colour(0xFF1E1F22),
                juce::Colour(0xFFE67E00),
                juce::Colour(0xFFFF9800),
                juce::Colour(0xFF663D00),
                juce::Colour(0xFFF2F3F5),
                juce::Colour(0xFFFFFFFF),
                juce::Colour(0xFFCC6E00),
                juce::Colour(0xFF3A3D42)
            };
        case ThemeId::LightCyan:
            return {
                juce::Colour(0xFFFFFFFF),
                juce::Colour(0xFF00A8E8),
                juce::Colour(0xFF0096D6),
                juce::Colour(0xFF80D8FF),
                juce::Colour(0xFF1E2A32),
                juce::Colour(0xFFFFFFFF),
                juce::Colour(0xFF1E2A32),
                juce::Colour(0xFFD0DCE2)
            };
        case ThemeId::DarkCyan:
            return {
                juce::Colour(0xFF1B2024),
                juce::Colour(0xFF0088BD),
                juce::Colour(0xFF00B4F0),
                juce::Colour(0xFF004C6B),
                juce::Colour(0xFFEDF2F7),
                juce::Colour(0xFFFFFFFF),
                juce::Colour(0xFF0077A8),
                juce::Colour(0xFF354049)
            };
        default:
            return getPalette(ThemeId::LightOrange);
    }
}

/**
 * SD-Series Y2K / BMS BGA-inspired opaque high-contrast vector LookAndFeel:
 *  - Strictly opaque solid surfaces (no blur, no shadows, no translucency)
 *  - Butt-capped rotary value arcs (unipolar or center-zero bipolar) + 9 dot scale ticks
 *  - Opaque double-ring center cap + pivot dot + straight needle
 *  - Crisp capsule buttons (including black-key variant for 12-note keyboard)
 */
class RetroLookAndFeel : public juce::LookAndFeel_V4
{
public:
    RetroLookAndFeel()
    {
        heavyTypeface = juce::Typeface::createSystemTypefaceFor(
            BinaryData::ChakraPetchBold_ttf,
            BinaryData::ChakraPetchBold_ttfSize);
        numericTypeface = juce::Typeface::createSystemTypefaceFor(
            BinaryData::ChakraPetchSemiBold_ttf,
            BinaryData::ChakraPetchSemiBold_ttfSize);
        mediumTypeface = juce::Typeface::createSystemTypefaceFor(
            BinaryData::ChakraPetchMedium_ttf,
            BinaryData::ChakraPetchMedium_ttfSize);
        setTheme(ThemeId::LightOrange);
    }

    // Base design size is 960x600. All heights passed to the font getters below
    // are base sizes; they are scaled by the UI scale set from the editor
    // (s = min(W / 960, H / 600)).
    void setUiScale(float newScale) noexcept
    {
        uiScale = juce::jlimit(0.5f, 3.0f, newScale);
    }

    float getUiScale() const noexcept { return uiScale; }

    juce::FontOptions getHeavyFontOptions(float height) const
    {
        if (heavyTypeface != nullptr)
            return juce::FontOptions(heavyTypeface).withHeight(height * uiScale);
        return juce::FontOptions(height * uiScale, juce::Font::bold);
    }

    juce::FontOptions getNumericFontOptions(float height) const
    {
        if (numericTypeface != nullptr)
            return juce::FontOptions(numericTypeface).withHeight(height * uiScale);
        return juce::FontOptions(height * uiScale, juce::Font::bold);
    }

    juce::FontOptions getMediumFontOptions(float height) const
    {
        if (mediumTypeface != nullptr)
            return juce::FontOptions(mediumTypeface).withHeight(height * uiScale);
        return juce::FontOptions(height * uiScale, juce::Font::plain);
    }

    juce::Font getLabelFont(juce::Label& label) override
    {
        if (dynamic_cast<juce::Slider*>(label.getParentComponent()) != nullptr)
        {
            // Knob value boxes: Chakra Petch Medium 12.0 px (base size)
            return juce::Font(getMediumFontOptions(12.0f));
        }
        // Any other label: Medium, at least 11.5 px (base size)
        const float baseH = static_cast<float>(label.getHeight()) / juce::jmax(0.5f, uiScale);
        return juce::Font(getMediumFontOptions(juce::jmax(11.5f, baseH * 0.85f)));
    }

    juce::Font getPopupMenuFont() override
    {
        return juce::Font(getNumericFontOptions(12.0f));
    }

    void setTheme(ThemeId newTheme) noexcept
    {
        theme = newTheme;
        palette = getPalette(newTheme);

        setColour(juce::Label::textColourId, palette.textMain);
        setColour(juce::PopupMenu::backgroundColourId, palette.baseBg);
        setColour(juce::PopupMenu::textColourId, palette.textMain);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, palette.mainAccent);
        setColour(juce::PopupMenu::highlightedTextColourId, palette.textInverted);
    }

    const ColorPalette& getCurrentPalette() const noexcept { return palette; }
    ThemeId getThemeId() const noexcept { return theme; }

    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPos, const float rotaryStartAngle,
                          const float rotaryEndAngle, juce::Slider& slider) override
    {
        const bool moduleBypassed = static_cast<bool>(slider.getProperties().getWithDefault("moduleBypassed", false));
        const bool isBipolar      = static_cast<bool>(slider.getProperties().getWithDefault("bipolar", false));
        const bool active         = slider.isEnabled() && !moduleBypassed;

        const float boundsSize = static_cast<float>(juce::jmin(width, height));
        const float cx = static_cast<float>(x) + static_cast<float>(width) * 0.5f;
        const float cy = static_cast<float>(y) + static_cast<float>(height) * 0.5f;
        const float angle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);

        const float dotOrbitR = boundsSize * 0.455f;
        const float dotSize   = juce::jmax(2.0f, boundsSize * 0.056f);
        const float arcRadius = boundsSize * 0.365f;
        const float thickness = juce::jmax(1.8f, boundsSize * 0.072f);

        // 1. 9 evenly-spaced circular scale dots around outer perimeter
        for (int i = 0; i < 9; ++i)
        {
            const float t = static_cast<float>(i) / 8.0f;
            const float dotAngle = rotaryStartAngle + t * (rotaryEndAngle - rotaryStartAngle);
            const float dx = cx + std::sin(dotAngle) * dotOrbitR;
            const float dy = cy - std::cos(dotAngle) * dotOrbitR;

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
                ? (reached ? palette.mainAccent : palette.borderLine)
                : palette.borderLine;
            g.setColour(dotCol);
            g.fillEllipse(dx - dotSize * 0.5f, dy - dotSize * 0.5f, dotSize, dotSize);
        }

        // 2. Track & Value arc with flat butt-capped endpoints
        {
            juce::Path bgArc;
            bgArc.addCentredArc(cx, cy, arcRadius, arcRadius, 0.0f, rotaryStartAngle, rotaryEndAngle, true);
            g.setColour(active ? palette.subDecor : palette.borderLine);
            g.strokePath(bgArc, juce::PathStrokeType(thickness, juce::PathStrokeType::curved, juce::PathStrokeType::butt));
        }

        if (isBipolar)
        {
            const float midAngle = 0.5f * (rotaryStartAngle + rotaryEndAngle);
            if (std::abs(sliderPos - 0.5f) > 0.005f)
            {
                juce::Path valArc;
                valArc.addCentredArc(cx, cy, arcRadius, arcRadius, 0.0f,
                                     std::min(midAngle, angle), std::max(midAngle, angle), true);
                g.setColour(active ? palette.mainAccent : palette.subDecor);
                g.strokePath(valArc, juce::PathStrokeType(thickness, juce::PathStrokeType::curved, juce::PathStrokeType::butt));
            }
        }
        else if (sliderPos > 0.001f)
        {
            juce::Path valArc;
            valArc.addCentredArc(cx, cy, arcRadius, arcRadius, 0.0f, rotaryStartAngle, angle, true);
            g.setColour(active ? palette.mainAccent : palette.subDecor);
            g.strokePath(valArc, juce::PathStrokeType(thickness, juce::PathStrokeType::curved, juce::PathStrokeType::butt));
        }

        // 3. Opaque double-ring center circle
        const float outerCapR = arcRadius * 0.72f;
        const float innerCapR = outerCapR * 0.75f;

        g.setColour(palette.baseBg);
        g.fillEllipse(cx - outerCapR, cy - outerCapR, outerCapR * 2.0f, outerCapR * 2.0f);

        g.setColour(active ? palette.textMain : palette.borderLine);
        g.drawEllipse(cx - outerCapR, cy - outerCapR, outerCapR * 2.0f, outerCapR * 2.0f, 1.4f);

        g.setColour(active ? palette.mainAccent : palette.subDecor);
        g.drawEllipse(cx - innerCapR, cy - innerCapR, innerCapR * 2.0f, innerCapR * 2.0f, 1.1f);

        // 4. Center pivot dot + straight needle
        const float centerDotR = juce::jmax(1.4f, outerCapR * 0.17f);
        g.setColour(active ? palette.textMain : palette.borderLine);
        g.fillEllipse(cx - centerDotR, cy - centerDotR, centerDotR * 2.0f, centerDotR * 2.0f);

        const float px = cx + std::sin(angle) * innerCapR;
        const float py = cy - std::cos(angle) * innerCapR;
        g.drawLine(cx, cy, px, py, juce::jmax(1.4f, boundsSize * 0.038f));
    }

    void drawButtonBackground(juce::Graphics& g, juce::Button& button,
                              const juce::Colour&, bool shouldDrawButtonAsHighlighted,
                              bool shouldDrawButtonAsDown) override
    {
        const auto bounds = button.getLocalBounds().toFloat().reduced(0.8f);
        const float corner = bounds.getHeight() * 0.5f;
        const bool isOn = button.getToggleState();
        const bool onSidebar   = static_cast<bool>(button.getProperties().getWithDefault("onSidebar", false));
        const bool isBlackKey  = static_cast<bool>(button.getProperties().getWithDefault("pianoBlackKey", false));
        const bool isDimmed    = static_cast<bool>(button.getProperties().getWithDefault("moduleBypassed", false));

        if (onSidebar)
        {
            if (isOn)
            {
                g.setColour(shouldDrawButtonAsDown ? palette.subDecor : palette.textInverted);
                g.fillRoundedRectangle(bounds, corner);
                g.setColour(palette.textInverted);
                g.drawRoundedRectangle(bounds, corner, 1.5f);
            }
            else
            {
                g.setColour(shouldDrawButtonAsHighlighted ? palette.headerBandBg : palette.sidebarBg);
                g.fillRoundedRectangle(bounds, corner);
                g.setColour(palette.textInverted);
                g.drawRoundedRectangle(bounds, corner, 1.4f);
            }
            return;
        }

        if (isDimmed)
        {
            g.setColour(isOn ? palette.subDecor : palette.baseBg);
            g.fillRoundedRectangle(bounds, corner);
            g.setColour(palette.borderLine);
            g.drawRoundedRectangle(bounds, corner, 1.4f);
            return;
        }

        if (isBlackKey)
        {
            if (isOn)
            {
                // Darker accent fill with a bright accent rim: still reads as a
                // black key, but distinct from both the white-key ON fill and
                // the black-key OFF fill
                g.setColour(shouldDrawButtonAsDown ? palette.headerBandBg
                                                   : palette.mainAccent.darker(0.35f));
                g.fillRoundedRectangle(bounds, corner);
                g.setColour(palette.mainAccent);
                g.drawRoundedRectangle(bounds, corner, 1.5f);
            }
            else
            {
                g.setColour(shouldDrawButtonAsHighlighted ? palette.headerBandBg : palette.textMain);
                g.fillRoundedRectangle(bounds, corner);
                g.setColour(palette.borderLine);
                g.drawRoundedRectangle(bounds, corner, 1.4f);
            }
            return;
        }

        if (isOn)
        {
            g.setColour(shouldDrawButtonAsDown ? palette.headerBandBg : palette.mainAccent);
            g.fillRoundedRectangle(bounds, corner);
            // Darker rim, mirroring the black-key ON treatment (bright rim on a
            // darker fill): the white-key ON state now has a visible outline too
            g.setColour(palette.mainAccent.darker(0.35f));
            g.drawRoundedRectangle(bounds, corner, 1.5f);
        }
        else
        {
            g.setColour(shouldDrawButtonAsHighlighted ? palette.subDecor : palette.baseBg);
            g.fillRoundedRectangle(bounds, corner);
            g.setColour(palette.mainAccent);
            g.drawRoundedRectangle(bounds, corner, 1.5f);
        }
    }

    void drawButtonText(juce::Graphics& g, juce::TextButton& button,
                        bool, bool) override
    {
        const bool isOn       = button.getToggleState();
        const bool onSidebar  = static_cast<bool>(button.getProperties().getWithDefault("onSidebar", false));
        const bool isBlackKey = static_cast<bool>(button.getProperties().getWithDefault("pianoBlackKey", false));
        const bool isPianoKey = static_cast<bool>(button.getProperties().getWithDefault("pianoKey", false));
        const bool isDimmed   = static_cast<bool>(button.getProperties().getWithDefault("moduleBypassed", false));

        if (onSidebar)
            g.setColour(isOn ? palette.sidebarBg : palette.textInverted);
        else if (isDimmed)
            g.setColour(isOn ? palette.textMain : palette.borderLine);
        else if (isBlackKey)
            g.setColour(palette.textInverted);
        else
            g.setColour(isOn ? palette.textInverted : palette.textMain);

        // Buttons / section labels: SemiBold 12.5 px (base). Piano key names: Medium 12.0 px.
        // No text below 11.5 px (base size); the size is capped so it fits the button height.
        // Horizontal squeeze is limited to 0.88 (no crushed text).
        const float maxBase = static_cast<float>(button.getHeight()) * 0.70f / juce::jmax(0.5f, uiScale);
        if (isPianoKey)
            g.setFont(getMediumFontOptions(juce::jlimit(11.5f, 12.0f, juce::jmax(11.5f, maxBase))));
        else
            g.setFont(getNumericFontOptions(juce::jlimit(11.5f, 12.5f, juce::jmax(11.5f, maxBase))));
        g.drawFittedText(button.getButtonText(), button.getLocalBounds().reduced(2, 0), juce::Justification::centred, 1, 0.88f);
    }

private:
    juce::Typeface::Ptr heavyTypeface;
    juce::Typeface::Ptr numericTypeface;
    juce::Typeface::Ptr mediumTypeface;
    float uiScale = 1.0f;
    ThemeId theme = ThemeId::LightOrange;
    ColorPalette palette {};
};

} // namespace sdtune
