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
 * Top-Right Pitch Visualizer (Y2K high-contrast opaque vector style):
 *  - Left strip:  Auto-scrolling mini piano keyboard highlighting allowed scale pitch classes
 *  - Center area: 160-point lock-free Pitch Trajectory Scope (1.28 s)
 *                 Thin input curve vs 2.5 px bold corrected curve
 *  - Right meter: Vertical Detune Meter (-50c .. +50c, + = sharp/upward, - = flat/downward)
 */
class PitchVisualizer : public juce::Component
{
public:
    static constexpr int kScopePoints = 160;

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

        const float scale = std::clamp(bounds.getHeight() / 144.0f, 0.75f, 2.5f);

        const float pianoW  = 38.0f * scale;
        const float detuneW = 58.0f * scale;
        const float scopeW  = std::max(40.0f, bounds.getWidth() - pianoW - detuneW);

        const auto pianoArea  = juce::Rectangle<float>(bounds.getX(), bounds.getY(), pianoW, bounds.getHeight()).reduced(4.0f * scale, 4.0f * scale);
        const auto scopeArea  = juce::Rectangle<float>(bounds.getX() + pianoW, bounds.getY(), scopeW, bounds.getHeight()).reduced(6.0f * scale, 4.0f * scale);
        const auto detuneArea = juce::Rectangle<float>(bounds.getRight() - detuneW, bounds.getY(), detuneW, bounds.getHeight()).reduced(5.0f * scale, 4.0f * scale);

        // Crisp vertical dividers
        g.setColour(pal.textMain);
        g.fillRect(bounds.getX() + pianoW - 0.75f, bounds.getY(), 1.5f, bounds.getHeight());
        g.fillRect(bounds.getRight() - detuneW - 0.75f, bounds.getY(), 1.5f, bounds.getHeight());

        constexpr float kHalfSpanSemitones = 6.0f; // 12 semitones (1 octave) visible
        const float minMidi = viewCenterMidi - kHalfSpanSemitones;
        const float maxMidi = viewCenterMidi + kHalfSpanSemitones;

        paintMiniPiano(g, pianoArea, minMidi, maxMidi, pal, scale);
        paintPitchScope(g, scopeArea, minMidi, maxMidi, pal, scale);
        paintDetuneMeter(g, detuneArea, pal, scale);
    }

private:
    static bool isBlackKeyPitchClass(int pc) noexcept
    {
        return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
    }

    static float midiToYPos(float midi, float minMidi, float maxMidi, const juce::Rectangle<float>& plotRect) noexcept
    {
        const float norm = (midi - minMidi) / std::max(1.0f, maxMidi - minMidi);
        return plotRect.getBottom() - norm * plotRect.getHeight();
    }

    void paintMiniPiano(juce::Graphics& g, const juce::Rectangle<float>& area,
                        float minMidi, float maxMidi, const ColorPalette& pal, float scale) const
    {
        const int noteLo = static_cast<int>(std::floor(minMidi));
        const int noteHi = static_cast<int>(std::ceil(maxMidi));

        juce::Graphics::ScopedSaveState clip(g);
        g.reduceClipRegion(area.toNearestInt());

        const int activeTarget = (latestPacket.voiced != 0)
            ? static_cast<int>(std::round(latestPacket.pitchTargetMidi))
            : -1;

        for (int note = noteLo; note <= noteHi; ++note)
        {
            const float yTop = midiToYPos(static_cast<float>(note) + 0.5f, minMidi, maxMidi, area);
            const float yBot = midiToYPos(static_cast<float>(note) - 0.5f, minMidi, maxMidi, area);
            const auto rowRect = juce::Rectangle<float>(area.getX(), yTop, area.getWidth(), yBot - yTop);

            const int pc = ((note % 12) + 12) % 12;
            const bool black = isBlackKeyPitchClass(pc);
            const bool allowed = scaleMask[static_cast<size_t>(pc)];

            g.setColour(black ? pal.textMain : pal.baseBg);
            if (black)
            {
                // Black key: left 60% dark, right 40% light (piano silhouette)
                const float bkW = rowRect.getWidth() * 0.60f;
                g.fillRect(rowRect.getX(), rowRect.getY(), bkW, rowRect.getHeight());
                g.setColour(pal.baseBg);
                g.fillRect(rowRect.getX() + bkW, rowRect.getY(), rowRect.getWidth() - bkW, rowRect.getHeight());
            }
            else
            {
                g.fillRect(rowRect);
            }

            if (allowed)
            {
                g.setColour(pal.subDecor);
                g.fillRect(rowRect.getRight() - 8.0f * scale, rowRect.getY() + 0.5f, 8.0f * scale, std::max(1.0f, rowRect.getHeight() - 1.0f));
            }

            if (note == activeTarget)
            {
                g.setColour(pal.mainAccent);
                g.fillRect(rowRect.getX() + 1.0f, rowRect.getY() + 0.5f, rowRect.getWidth() - 2.0f, std::max(2.0f, rowRect.getHeight() - 1.0f));
            }

            g.setColour(pal.borderLine);
            g.drawHorizontalLine(static_cast<int>(yBot), area.getX(), area.getRight());

            if (pc == 0) // Mark C notes cleanly
            {
                g.setColour((note == activeTarget) ? pal.textInverted : pal.textMain);
                g.setFont(lookAndFeel.getNumericFontOptions(7.5f * scale));
                g.drawText(formatMidiNoteName(note),
                           juce::Rectangle<float>(area.getX() + 2.0f, yTop - 1.0f, area.getWidth() - 10.0f * scale, rowRect.getHeight() + 2.0f),
                           juce::Justification::centredLeft, false);
            }
        }
    }

    void paintPitchScope(juce::Graphics& g, const juce::Rectangle<float>& area,
                         float minMidi, float maxMidi, const ColorPalette& pal, float scale)
    {
        // Header badge + micro-spec label
        const float badgeH = 14.0f * scale;
        const float badgeW = juce::jmin(156.0f * scale, area.getWidth());
        const auto badgeRect = juce::Rectangle<float>(area.getX(), area.getY(), badgeW, badgeH);
        g.setColour(pal.mainAccent);
        g.fillRoundedRectangle(badgeRect, badgeH * 0.5f);

        g.setColour(pal.textInverted);
        g.setFont(lookAndFeel.getHeavyFontOptions(8.8f * scale));
        g.drawFittedText("PITCH SCOPE (1.28s)", badgeRect.reduced(5.0f * scale, 0.0f).toNearestInt(),
                         juce::Justification::centred, 1, 0.80f);

        if (area.getWidth() > 210.0f * scale)
        {
            g.setColour(pal.textMain);
            g.setFont(lookAndFeel.getNumericFontOptions(8.2f * scale));
            g.drawText("YIN 2ms // EPOCH OLA",
                       juce::Rectangle<float>(badgeRect.getRight() + 4.0f * scale, area.getY(),
                                              area.getRight() - badgeRect.getRight() - 4.0f * scale, badgeH),
                       juce::Justification::centredRight, false);
        }

        const auto plotArea = area.withTrimmedTop(16.0f * scale);
        if (plotArea.getWidth() <= 8.0f || plotArea.getHeight() <= 8.0f)
            return;

        juce::Graphics::ScopedSaveState clip(g);
        g.reduceClipRegion(plotArea.toNearestInt());

        const int noteLo = static_cast<int>(std::floor(minMidi));
        const int noteHi = static_cast<int>(std::ceil(maxMidi));

        // Lane background fills (black key / scale note shading)
        for (int n = noteLo; n <= noteHi; ++n)
        {
            const float yTop = midiToYPos(static_cast<float>(n) + 0.5f, minMidi, maxMidi, plotArea);
            const float yBot = midiToYPos(static_cast<float>(n) - 0.5f, minMidi, maxMidi, plotArea);
            const int pc = ((n % 12) + 12) % 12;

            if (isBlackKeyPitchClass(pc))
            {
                g.setColour(pal.borderLine.withAlpha(0.12f));
                g.fillRect(plotArea.getX(), yTop, plotArea.getWidth(), yBot - yTop);
            }
            else if (scaleMask[static_cast<size_t>(pc)])
            {
                g.setColour(pal.mainAccent.withAlpha(0.06f));
                g.fillRect(plotArea.getX(), yTop, plotArea.getWidth(), yBot - yTop);
            }
        }

        // Semitone & octave grid lines
        for (int n = noteLo; n <= noteHi; ++n)
        {
            const float y = midiToYPos(static_cast<float>(n), minMidi, maxMidi, plotArea);
            const int pc = ((n % 12) + 12) % 12;
            const bool isOctaveC = (pc == 0);
            const bool inScale = scaleMask[static_cast<size_t>(pc)];

            if (isOctaveC)
                g.setColour(pal.textMain);
            else if (inScale)
                g.setColour(pal.subDecor);
            else
                g.setColour(pal.borderLine);

            g.drawHorizontalLine(static_cast<int>(y), plotArea.getX(), plotArea.getRight());
        }

        // Rebuild trajectories into member Path buffers
        inputPath.clear();
        targetPath.clear();
        correctedPath.clear();

        bool prevVoiced = false;
        const float stepX = plotArea.getWidth() / static_cast<float>(kScopePoints - 1);

        for (int i = 0; i < kScopePoints; ++i)
        {
            const int idx = (writeIdx + i) % kScopePoints;
            const auto& pkt = history[static_cast<size_t>(idx)];
            if (pkt.voiced == 0)
            {
                prevVoiced = false;
                continue;
            }

            const float x = plotArea.getX() + static_cast<float>(i) * stepX;
            const float yIn   = midiToYPos(pkt.pitchInMidi,     minMidi, maxMidi, plotArea);
            const float yTgt  = midiToYPos(pkt.pitchTargetMidi, minMidi, maxMidi, plotArea);
            const float yCorr = midiToYPos(pkt.pitchCorrected,  minMidi, maxMidi, plotArea);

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
        g.strokePath(targetPath, juce::PathStrokeType(1.1f * scale));

        g.setColour(pal.textMain);
        g.strokePath(inputPath, juce::PathStrokeType(1.25f * scale));

        g.setColour(pal.mainAccent);
        g.strokePath(correctedPath, juce::PathStrokeType(2.5f * scale, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        if (latestPacket.voiced != 0)
        {
            const float xEnd = plotArea.getRight();
            const float dotR = 3.5f * scale;

            const float yInEnd = midiToYPos(latestPacket.pitchInMidi, minMidi, maxMidi, plotArea);
            g.setColour(pal.textMain);
            g.fillEllipse(xEnd - dotR, yInEnd - dotR, dotR * 2.0f, dotR * 2.0f);

            const float yCorrEnd = midiToYPos(latestPacket.pitchCorrected, minMidi, maxMidi, plotArea);
            g.setColour(pal.mainAccent);
            g.fillEllipse(xEnd - dotR, yCorrEnd - dotR, dotR * 2.0f, dotR * 2.0f);
        }
    }

    void paintDetuneMeter(juce::Graphics& g, const juce::Rectangle<float>& area, const ColorPalette& pal, float scale) const
    {
        // Top header pill
        const float badgeH = 16.0f * scale;
        const auto badgeRect = juce::Rectangle<float>(area.getX(), area.getY(), area.getWidth(), badgeH);
        g.setColour(pal.headerBandBg);
        g.fillRoundedRectangle(badgeRect, badgeH * 0.5f);

        g.setColour(pal.textInverted);
        g.setFont(lookAndFeel.getHeavyFontOptions(8.2f * scale));
        g.drawFittedText("DETUNE", badgeRect.toNearestInt(), juce::Justification::centred, 1);

        const float readoutH = 14.0f * scale;
        const float bottomPad = 3.0f * scale;
        const auto meterBox = area.withTrimmedTop(20.0f * scale).withTrimmedBottom(readoutH + bottomPad);
        const float barW = 14.0f * scale;
        const float barX = meterBox.getCentreX() - barW * 0.5f;
        const float centerY = meterBox.getCentreY();
        const float halfBarH = meterBox.getHeight() * 0.5f;

        // Track background & 0c centerline
        g.setColour(pal.subDecor);
        g.fillRect(barX, meterBox.getY(), barW, meterBox.getHeight());
        g.setColour(pal.borderLine);
        g.drawRect(barX, meterBox.getY(), barW, meterBox.getHeight(), 1.0f);

        // Side scale labels (+50 / 0 / -50)
        g.setColour(pal.textMain);
        g.setFont(lookAndFeel.getNumericFontOptions(7.5f * scale));
        g.drawText("+50", juce::Rectangle<float>(area.getX(), meterBox.getY() - 3.0f * scale, barX - area.getX() - 2.0f * scale, 10.0f * scale),
                   juce::Justification::centredRight, false);
        g.drawText("0", juce::Rectangle<float>(area.getX(), centerY - 5.0f * scale, barX - area.getX() - 2.0f * scale, 10.0f * scale),
                   juce::Justification::centredRight, false);
        g.drawText("-50", juce::Rectangle<float>(area.getX(), meterBox.getBottom() - 7.0f * scale, barX - area.getX() - 2.0f * scale, 10.0f * scale),
                   juce::Justification::centredRight, false);

        if (latestPacket.voiced != 0)
        {
            // POSITIVE = sharp -> UPWARD from center; NEGATIVE = flat -> DOWNWARD from center (spec 4.2)
            const float cents = juce::jlimit(-50.0f, 50.0f, latestPacket.detuneCents);
            const float frac  = cents / 50.0f;
            const float magH  = std::abs(frac) * halfBarH;

            if (cents >= 0.0f)
            {
                g.setColour(pal.mainAccent);
                g.fillRect(barX + 1.0f, centerY - magH, barW - 2.0f, std::max(1.5f, magH));
            }
            else
            {
                g.setColour(pal.headerBandBg);
                g.fillRect(barX + 1.0f, centerY, barW - 2.0f, std::max(1.5f, magH));
            }
        }

        // Bold 0 cent divider line
        g.setColour(pal.textMain);
        g.fillRect(barX - 2.0f, centerY - 0.75f, barW + 4.0f, 1.5f);

        // Numeric cent readout below bar
        const juce::String centStr = (latestPacket.voiced != 0)
            ? ((latestPacket.detuneCents >= 0.0f ? "+" : "") + juce::String(juce::roundToInt(latestPacket.detuneCents)) + "c")
            : "---";
        g.setColour(pal.textMain);
        g.setFont(lookAndFeel.getHeavyFontOptions(9.5f * scale));
        g.drawText(centStr, juce::Rectangle<float>(area.getX(), area.getBottom() - readoutH - bottomPad, area.getWidth(), readoutH),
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

    juce::Path inputPath;
    juce::Path targetPath;
    juce::Path correctedPath;
};

} // namespace sdtune
