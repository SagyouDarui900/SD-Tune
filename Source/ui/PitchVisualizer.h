#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <cmath>
#include "../PluginProcessor.h"
#include "RetroLookAndFeel.h"

namespace sdtune
{

inline juce::String formatMidiNoteName(int midiNote)
{
    static constexpr std::array<const char*, 12> kNames = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    const int clamped = juce::jlimit(0, 127, midiNote);
    const int pc = clamped % 12;
    const int oct = (clamped / 12) - 1;
    return juce::String(kNames[static_cast<size_t>(pc)]) + juce::String(oct);
}

/**
 * Piano-roll pitch visualizer (layout spec, base window 960x600):
 *  - Left strip: 52 px mini piano keyboard (base size)
 *  - Center: 684 px pitch scope, 14 semitone lanes by default (24.7 px/lane = 1 px per
 *    4 cents), 24 semitone wide range on request. Sub-pixel input (1.25 px) and
 *    corrected (2.5 px) trajectories, unvoiced gap breaks, smooth 1st-order auto-follow.
 *  - Right meter: 48 px vertical detune meter (-50c .. +50c).
 *  - The static background (keyboard, lane bands, grid, 0-cent dotted lines) is
 *    prerendered into opaque RGB images once and blitted with drawImageAt; it is
 *    rebuilt only on resize, theme change, scale-mask change or range change.
 *    The lane pattern repeats every 12 semitones, so one cached octave tile covers
 *    any view position by integer-pixel tiling. No parallax, shadows, blur,
 *    real-time gradients or multi-layer alpha.
 */
class PitchVisualizer : public juce::Component
{
public:
    static constexpr int kScopePoints = 160;
    static constexpr int kDefaultSpanSemitones = 14;
    static constexpr int kWideSpanSemitones = 24;

    PitchVisualizer(SDTuneAudioProcessor& proc, RetroLookAndFeel& laf)
        : processor(proc), lookAndFeel(laf)
    {
        history.fill({});
        setOpaque(false);
    }

    void setScaleMask(const std::array<bool, 12>& mask) noexcept
    {
        scaleMask = mask;
        repaint();
    }

    void setSpanSemitones(int span) noexcept
    {
        const int clamped = (span >= 20) ? kWideSpanSemitones : kDefaultSpanSemitones;
        if (clamped != spanSemitones)
        {
            spanSemitones = clamped;
            repaint();
        }
    }

    int getSpanSemitones() const noexcept { return spanSemitones; }

    bool pushNewAudioData()
    {
        bool receivedAny = false;
        processor.getPitchFifo().drain([this, &receivedAny](const PitchPacket& pkt)
        {
            history[static_cast<size_t>(writeIdx)] = pkt;
            writeIdx = (writeIdx + 1) % kScopePoints;
            latestPacket = pkt;
            receivedAny = true;

            if (pkt.voiced != 0)
            {
                const float centerTarget = 0.5f * (pkt.pitchInMidi + pkt.pitchCorrected);
                // Smooth auto-follow center note cleanly inside valid vocal range [36..96]
                targetViewCenterMidi = juce::jlimit(36.0f, 96.0f, centerTarget);
            }
        });

        // Smoothly glide piano view range toward active voice octave
        const float viewDiff = targetViewCenterMidi - viewCenterMidi;
        if (std::abs(viewDiff) > 0.02f)
        {
            viewCenterMidi += viewDiff * 0.18f;
            receivedAny = true;
        }

        if (receivedAny)
            repaint();

        return receivedAny;
    }

    const PitchPacket& getLatestPacket() const noexcept { return latestPacket; }

    void paint(juce::Graphics& g) override
    {
        const auto& pal = lookAndFeel.getCurrentPalette();
        const auto bounds = getLocalBounds().toFloat();

        if (bounds.getWidth() < 40.0f || bounds.getHeight() < 20.0f)
            return;

        ensureBackgroundCache();
        if (! laneTile.isValid() || ! detuneImage.isValid())
            return;

        const float s = uiScale();
        const float pianoW  = 52.0f * s;
        const float detuneW = 48.0f * s;
        const float scopeW  = std::max(40.0f, bounds.getWidth() - pianoW - detuneW);
        const float scopeX  = pianoW;
        const float detuneX = bounds.getWidth() - detuneW;
        const float heightF = bounds.getHeight();

        const float minMidi = viewCenterMidi - static_cast<float>(spanSemitones) * 0.5f;
        const float maxMidi = viewCenterMidi + spanSemitones * 0.5f;

        // 1. Static background: one cached octave tile, stacked by integer pixels.
        //    The tile covers midi [12k, 12k+12); its top edge is midi 12k+12.
        const int octaveBase = 12 * static_cast<int>(std::floor(minMidi / 12.0f));
        const float tileTopY = midiToYPos(static_cast<float>(octaveBase + 12));
        int yStart = juce::roundToInt(tileTopY);
        while (yStart > 0)
            yStart -= tileHeightPx;
        for (int y = yStart; y < static_cast<int>(heightF); y += tileHeightPx)
            g.drawImageAt(laneTile, 0, y);

        // 2. Static detune meter background
        g.drawImageAt(detuneImage, juce::roundToInt(detuneX), 0);

        // 3. Divider between scope and detune meter (piano/scope divider is in the tile)
        g.setColour(pal.textMain);
        g.fillRect(detuneX - 0.75f, 0.0f, 1.5f, heightF);

        // 4. C-note labels on the mini piano + active target row highlight
        const int noteLo = static_cast<int>(std::floor(minMidi));
        const int noteHi = static_cast<int>(std::ceil(maxMidi));
        const int activeTarget = (latestPacket.voiced != 0)
            ? static_cast<int>(std::round(latestPacket.pitchTargetMidi))
            : -1;

        if (activeTarget >= noteLo && activeTarget <= noteHi)
        {
            const float yTgt = midiToYPos(static_cast<float>(activeTarget));
            g.setColour(pal.mainAccent);
            g.fillRect(1.0f, yTgt - laneHeightQ * 0.5f, pianoW - 2.0f, laneHeightQ);

            // Highlight frame at the right end of the target lane
            const float frameW = 48.0f * s;
            g.drawRect(scopeX + scopeW - frameW, yTgt - laneHeightQ * 0.5f,
                       frameW, laneHeightQ, juce::jmax(1.5f, 2.0f * s));
        }

        for (int note = noteLo; note <= noteHi; ++note)
        {
            const int pc = ((note % 12) + 12) % 12;
            if (pc != 0)
                continue;

            const float y = midiToYPos(static_cast<float>(note));
            g.setColour((note == activeTarget) ? pal.textInverted : pal.textMain);
            g.setFont(lookAndFeel.getMediumFontOptions(12.0f));
            g.drawText(formatMidiNoteName(note),
                       juce::Rectangle<float>(2.0f * s, y - laneHeightQ * 0.5f,
                                              pianoW - 10.0f * s, laneHeightQ),
                       juce::Justification::centredLeft, false);
        }

        // 5. Pitch trajectories (sub-pixel, unvoiced gaps break the lines)
        paintTrajectories(g, juce::Rectangle<float>(scopeX, 0.0f, scopeW, heightF),
                          minMidi, maxMidi, pal, s);

        // 6. Right-end current lock markers: hollow circle = input, filled = corrected (7 px)
        if (latestPacket.voiced != 0)
        {
            const float xEnd = scopeX + scopeW;
            const float dotR = 3.5f * s;

            const float yInEnd = midiToYPos(latestPacket.pitchInMidi);
            g.setColour(pal.textMain);
            g.drawEllipse(xEnd - dotR, yInEnd - dotR, dotR * 2.0f, dotR * 2.0f,
                          juce::jmax(1.2f, 1.5f * s));

            const float yCorrEnd = midiToYPos(latestPacket.pitchCorrected);
            g.setColour(pal.mainAccent);
            g.fillEllipse(xEnd - dotR, yCorrEnd - dotR, dotR * 2.0f, dotR * 2.0f);
        }

        // 7. Detune meter: dynamic fill bar + numeric readout
        paintDetuneDynamic(g, detuneX, pal, s);
    }

private:
    static bool isBlackKeyPitchClass(int pc) noexcept
    {
        return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
    }

    // Base canvas is 784x346 px (960x600 window); scale s = min(W/784, H/346).
    float uiScale() const noexcept
    {
        return std::min(static_cast<float>(getWidth()) / 784.0f,
                        static_cast<float>(getHeight()) / 346.0f);
    }

    float midiToYPos(float midi) const noexcept
    {
        const float minMidi = viewCenterMidi - static_cast<float>(spanSemitones) * 0.5f;
        return static_cast<float>(getHeight()) - (midi - minMidi) * laneHeightQ;
    }

    struct DetuneGeometry
    {
        float barX = 0.0f, barW = 0.0f;
        float centerY = 0.0f, halfBarH = 0.0f;
        juce::Rectangle<float> meterBox;
        juce::Rectangle<float> readoutRect;
    };

    // Detune column geometry in detune-local coordinates (detune width 48 px base).
    DetuneGeometry getDetuneGeometry(float detuneW, float heightF, float s) const noexcept
    {
        DetuneGeometry geo;
        const float readoutH = 14.0f * s;
        const float bottomPad = 3.0f * s;
        geo.meterBox = juce::Rectangle<float>(0.0f, 20.0f * s, detuneW,
                                              heightF - 20.0f * s - readoutH - bottomPad);
        geo.barW = 14.0f * s;
        geo.barX = 22.0f * s;
        geo.centerY = geo.meterBox.getCentreY();
        geo.halfBarH = geo.meterBox.getHeight() * 0.5f;
        geo.readoutRect = juce::Rectangle<float>(0.0f, heightF - readoutH - bottomPad,
                                                 detuneW, readoutH);
        return geo;
    }

    static bool paletteEquals(const ColorPalette& a, const ColorPalette& b) noexcept
    {
        return a.baseBg == b.baseBg && a.sidebarBg == b.sidebarBg
            && a.mainAccent == b.mainAccent && a.subDecor == b.subDecor
            && a.textMain == b.textMain && a.textInverted == b.textInverted
            && a.headerBandBg == b.headerBandBg && a.borderLine == b.borderLine;
    }

    void ensureBackgroundCache()
    {
        const float s = uiScale();
        const float pianoW  = 52.0f * s;
        const float detuneW = 48.0f * s;
        const float scopeW  = std::max(40.0f, static_cast<float>(getWidth()) - pianoW - detuneW);
        const int heightI   = getHeight();
        const int tileW     = juce::roundToInt(pianoW + scopeW);
        const int tileH     = juce::roundToInt(12.0f * static_cast<float>(heightI)
                                               / static_cast<float>(spanSemitones));
        const int detuneWI  = juce::roundToInt(detuneW);
        const auto& pal     = lookAndFeel.getCurrentPalette();

        if (tileW < 8 || tileH < 8 || detuneWI < 8 || heightI < 20)
        {
            laneTile = {};
            detuneImage = {};
            return;
        }

        if (laneTile.isValid() && detuneImage.isValid()
            && cacheTileW == tileW && cacheTileH == tileH
            && cacheDetuneW == detuneWI && cacheHeight == heightI
            && cacheSpan == spanSemitones && cacheScaleMask == scaleMask
            && paletteEquals(cachePalette, pal))
        {
            return;
        }

        tileHeightPx = tileH;
        laneHeightQ = static_cast<float>(tileH) / 12.0f;
        cacheTileW = tileW;
        cacheTileH = tileH;
        cacheDetuneW = detuneWI;
        cacheHeight = heightI;
        cacheSpan = spanSemitones;
        cacheScaleMask = scaleMask;
        cachePalette = pal;

        rebuildBackgroundCache(pianoW, scopeW, detuneW, s);
    }

    // Renders the octave tile and the detune static image. The tile covers midi
    // [12k, 12k+12) for any k; row i (top) is pitch class 11-i. Lane fills span
    // [i+0.5, i+1.5) * laneHeightQ, boundary lines sit at (i+0.5) * laneHeightQ,
    // 0-cent dotted lines at j * laneHeightQ. All colours are pre-blended to opaque.
    void rebuildBackgroundCache(float pianoW, float scopeW, float detuneW, float s)
    {
        const auto& pal = cachePalette;
        const float laneHq = laneHeightQ;
        const int tileW = cacheTileW;
        const int tileH = cacheTileH;

        laneTile = juce::Image(juce::Image::RGB, tileW, tileH, true);
        {
            juce::Graphics g(laneTile);
            g.fillAll(pal.baseBg);

            const juce::Colour blackLaneFill = pal.baseBg.overlaidWith(pal.borderLine.withAlpha(0.12f));
            const juce::Colour scaleLaneFill = pal.baseBg.overlaidWith(pal.mainAccent.withAlpha(0.06f));

            // i = -1 covers the bottom half of the C lane above the tile (local
            // [0, 0.5) * laneHq); without it the top strip of the visible area
            // would miss that lane's guide fill.
            for (int i = -1; i < 12; ++i)
            {
                const int pc = (11 - i + 12) % 12;
                const bool black = isBlackKeyPitchClass(pc);
                const bool allowed = cacheScaleMask[static_cast<size_t>(pc)];
                const float yTop = std::max(0.0f, (static_cast<float>(i) + 0.5f) * laneHq);
                const float yBot = std::min(static_cast<float>(tileH),
                                            (static_cast<float>(i) + 1.5f) * laneHq);
                if (yBot <= yTop)
                    continue;

                // Mini piano column
                if (black)
                {
                    const float bkW = pianoW * 0.60f;
                    g.setColour(pal.textMain);
                    g.fillRect(0.0f, yTop, bkW, yBot - yTop);
                    g.setColour(pal.baseBg);
                    g.fillRect(bkW, yTop, pianoW - bkW, yBot - yTop);
                }
                else
                {
                    g.setColour(pal.baseBg);
                    g.fillRect(0.0f, yTop, pianoW, yBot - yTop);
                }

                if (allowed)
                {
                    g.setColour(pal.subDecor);
                    g.fillRect(pianoW - 8.0f * s, yTop + 0.5f, 8.0f * s,
                               std::max(1.0f, (yBot - yTop) - 1.0f));
                }

                // Scope column: black-key lane shading / allowed-scale guide band
                if (black)
                {
                    g.setColour(blackLaneFill);
                    g.fillRect(pianoW, yTop, static_cast<float>(tileW) - pianoW, yBot - yTop);
                }
                else if (allowed)
                {
                    g.setColour(scaleLaneFill);
                    g.fillRect(pianoW, yTop, static_cast<float>(tileW) - pianoW, yBot - yTop);
                }
            }

            // Semitone boundary lines: B-C (i=0) and E-F (i=7) are 1.5 px solid,
            // the rest are 1 px. They span piano + scope so both stay aligned.
            for (int i = 0; i < 12; ++i)
            {
                const float y = (static_cast<float>(i) + 0.5f) * laneHq;
                if (i == 0 || i == 7)
                {
                    g.setColour(pal.textMain);
                    g.fillRect(0.0f, std::round(y) - 0.75f, static_cast<float>(tileW), 1.5f);
                }
                else
                {
                    g.setColour(pal.borderLine);
                    g.drawHorizontalLine(static_cast<int>(std::round(y)), 0.0f,
                                         static_cast<float>(tileW));
                }
            }

            // Exact 0-cent center lines (dotted), one per lane, scope column only
            const float dashPattern[2] = { 2.0f, 3.0f };
            g.setColour(pal.subDecor);
            for (int j = 0; j <= 12; ++j)
            {
                const float y = static_cast<float>(j) * laneHq;
                g.drawDashedLine(juce::Line<float>(pianoW, y, static_cast<float>(tileW), y),
                                 dashPattern, 2);
            }

            // Piano/scope divider
            g.setColour(pal.textMain);
            g.fillRect(pianoW - 0.75f, 0.0f, 1.5f, static_cast<float>(tileH));
        }

        detuneImage = juce::Image(juce::Image::RGB, cacheDetuneW, cacheHeight, true);
        {
            juce::Graphics g(detuneImage);
            const float heightF = static_cast<float>(cacheHeight);
            g.fillAll(pal.baseBg);

            // Header pill "DET"
            const float badgeH = 16.0f * s;
            const auto badgeRect = juce::Rectangle<float>(0.0f, 0.0f, detuneW, badgeH);
            g.setColour(pal.headerBandBg);
            g.fillRoundedRectangle(badgeRect, badgeH * 0.5f);
            g.setColour(pal.textInverted);
            g.setFont(lookAndFeel.getNumericFontOptions(11.5f));
            g.drawFittedText("DET", badgeRect.toNearestInt(), juce::Justification::centred, 1, 0.88f);

            const auto geo = getDetuneGeometry(detuneW, heightF, s);

            // Track background + outline
            g.setColour(pal.subDecor);
            g.fillRect(geo.barX, geo.meterBox.getY(), geo.barW, geo.meterBox.getHeight());
            g.setColour(pal.borderLine);
            g.drawRect(geo.barX, geo.meterBox.getY(), geo.barW, geo.meterBox.getHeight(), 1.0f);

            // Side scale labels (+50 / 0 / -50)
            g.setColour(pal.textMain);
            g.setFont(lookAndFeel.getMediumFontOptions(11.5f));
            const float labelW = 20.0f * s;
            g.drawText("+50", juce::Rectangle<float>(0.0f, geo.meterBox.getY() - 3.0f * s,
                                                     labelW, 10.0f * s),
                       juce::Justification::centredRight, false);
            g.drawText("0", juce::Rectangle<float>(0.0f, geo.centerY - 5.0f * s,
                                                   labelW, 10.0f * s),
                       juce::Justification::centredRight, false);
            g.drawText("-50", juce::Rectangle<float>(0.0f, geo.meterBox.getBottom() - 7.0f * s,
                                                     labelW, 10.0f * s),
                       juce::Justification::centredRight, false);

            // Bold 0-cent divider line
            g.setColour(pal.textMain);
            g.fillRect(geo.barX - 2.0f * s, geo.centerY - 0.75f,
                       geo.barW + 4.0f * s, 1.5f);
        }
    }

    void paintTrajectories(juce::Graphics& g, const juce::Rectangle<float>& area,
                           float minMidi, float maxMidi, const ColorPalette& pal, float s)
    {
        juce::Graphics::ScopedSaveState clip(g);
        g.reduceClipRegion(area.toNearestInt());

        inputPath.clear();
        targetPath.clear();
        correctedPath.clear();

        bool prevVoiced = false;
        const float stepX = area.getWidth() / static_cast<float>(kScopePoints - 1);

        for (int i = 0; i < kScopePoints; ++i)
        {
            const int idx = (writeIdx + i) % kScopePoints;
            const auto& pkt = history[static_cast<size_t>(idx)];
            if (pkt.voiced == 0)
            {
                prevVoiced = false;
                continue;
            }

            const float x = area.getX() + static_cast<float>(i) * stepX;
            const float yIn   = midiToYPos(pkt.pitchInMidi);
            const float yTgt  = midiToYPos(pkt.pitchTargetMidi);
            const float yCorr = midiToYPos(pkt.pitchCorrected);

            if (!prevVoiced)
            {
                inputPath.startNewSubPath(x, yIn);
                targetPath.startNewSubPath(x, yTgt);
                correctedPath.startNewSubPath(x, yCorr);
                prevVoiced = true;
            }
            else
            {
                inputPath.lineTo(x, yIn);
                targetPath.lineTo(x, yTgt);
                correctedPath.lineTo(x, yCorr);
            }
        }

        g.setColour(pal.subDecor);
        g.strokePath(targetPath, juce::PathStrokeType(1.1f * s));

        g.setColour(pal.textMain);
        g.strokePath(inputPath, juce::PathStrokeType(1.25f * s));

        g.setColour(pal.mainAccent);
        g.strokePath(correctedPath, juce::PathStrokeType(2.5f * s, juce::PathStrokeType::curved,
                                                         juce::PathStrokeType::rounded));
        juce::ignoreUnused(minMidi, maxMidi);
    }

    void paintDetuneDynamic(juce::Graphics& g, float detuneX, const ColorPalette& pal, float s)
    {
        const float detuneW = 48.0f * s;
        const float heightF = static_cast<float>(getHeight());
        const auto geo = getDetuneGeometry(detuneW, heightF, s);

        if (latestPacket.voiced != 0)
        {
            // POSITIVE = sharp -> UPWARD from center; NEGATIVE = flat -> DOWNWARD
            const float cents = juce::jlimit(-50.0f, 50.0f, latestPacket.detuneCents);
            const float frac  = cents / 50.0f;
            const float magH  = std::abs(frac) * geo.halfBarH;

            if (cents >= 0.0f)
            {
                g.setColour(pal.mainAccent);
                g.fillRect(detuneX + geo.barX + 1.0f, geo.centerY - magH,
                           geo.barW - 2.0f, std::max(1.5f, magH));
            }
            else
            {
                g.setColour(pal.headerBandBg);
                g.fillRect(detuneX + geo.barX + 1.0f, geo.centerY,
                           geo.barW - 2.0f, std::max(1.5f, magH));
            }
        }

        // Numeric cent readout below the bar
        const juce::String centStr = (latestPacket.voiced != 0)
            ? ((latestPacket.detuneCents >= 0.0f ? "+" : "")
               + juce::String(juce::roundToInt(latestPacket.detuneCents)) + "c")
            : "---";
        g.setColour(pal.textMain);
        g.setFont(lookAndFeel.getMediumFontOptions(12.0f));
        g.drawText(centStr,
                   juce::Rectangle<float>(detuneX, geo.readoutRect.getY(),
                                          detuneW, geo.readoutRect.getHeight()),
                   juce::Justification::centred, false);
    }

    SDTuneAudioProcessor& processor;
    RetroLookAndFeel& lookAndFeel;

    std::array<PitchPacket, kScopePoints> history {};
    int writeIdx = 0;
    PitchPacket latestPacket {};
    std::array<bool, 12> scaleMask {
        true, true, true, true, true, true, true, true, true, true, true, true
    };

    float viewCenterMidi       = 60.0f; // C4 centered initially
    float targetViewCenterMidi = 60.0f;
    int spanSemitones = kDefaultSpanSemitones;

    // Static background cache (opaque RGB images) and the keys they were built from
    juce::Image laneTile;
    juce::Image detuneImage;
    int cacheTileW = 0, cacheTileH = 0, cacheDetuneW = 0, cacheHeight = 0;
    int cacheSpan = 0;
    std::array<bool, 12> cacheScaleMask {};
    ColorPalette cachePalette {};

    float laneHeightQ = 24.7f; // px per semitone = tileHeightPx / 12
    int tileHeightPx = 297;

    juce::Path inputPath;
    juce::Path targetPath;
    juce::Path correctedPath;
};

} // namespace sdtune
