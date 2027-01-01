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
 *  - Center: 852 px pitch scope, 14 semitone lanes by default (22.9 px/lane),
 *    24 semitone wide range on request. Sub-pixel input (1.25 px) and
 *    corrected (2.5 px) trajectories, unvoiced gap breaks, smooth 1st-order auto-follow.
 *  - Right meter: 56 px vertical detune meter (-50c .. +50c).
 *  - The static background (keyboard, lane bands, grid, 0-cent dotted lines) is
 *    prerendered into opaque RGB images once and blitted with drawImage; it is
 *    rebuilt only on resize, theme change, scale-mask change, range change or
 *    render-scale change. The images are rendered at physical pixels
 *    (logical size x the component's render scale factor) so the background
 *    stays crisp when the host applies a content scale factor (e.g. 125%).
 *  - The scope keeps a 30 s history ring (3750 packets at 8 ms). The display
 *    window is the newest 160 packets; in review mode the window freezes and
 *    the user scrolls through the history by dragging horizontally.
 *    The lane pattern repeats every 12 semitones, so one cached octave tile covers
 *    any view position by integer-pixel tiling. No parallax, shadows, blur,
 *    real-time gradients or multi-layer alpha.
 */
class PitchVisualizer : public juce::Component
{
public:
    static constexpr int kScopePoints = 160;
    static constexpr int kHistoryPoints = 3750; // 30 s of packets at 8 ms/packet
    static constexpr int kDefaultSpanSemitones = 14;
    static constexpr int kWideSpanSemitones = 24;
    // Scope scroll direction (single switch): -1 = drag right moves toward
    // older data (the trace follows the mouse); +1 restores the former
    // drag-right-for-newer direction.
    static constexpr int kScopeDragDirection = -1;

    PitchVisualizer(SDTuneAudioProcessor& proc, RetroLookAndFeel& laf)
        : processor(proc), lookAndFeel(laf)
    {
        history.fill({});
        const uint32_t now = juce::Time::getMillisecondCounter();
        lastPacketMs = now;
        lastVoicedPacketMs = now;
        setOpaque(true);
    }

    void setScaleMask(const std::array<bool, 12>& mask) noexcept
    {
        if (scaleMask == mask)
            return;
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
        bool drainedAny = false;
        bool drainedVoiced = false;
        processor.getPitchFifo().drain([this, &drainedAny, &drainedVoiced](const PitchPacket& pkt)
        {
            history[static_cast<size_t>(totalWritten % kHistoryPoints)] = pkt;
            ++totalWritten;
            drainedAny = true;
            if (pkt.voiced != 0)
                drainedVoiced = true;

            // In review mode the ring keeps recording, but the displayed window,
            // the view range and the latest packet stay frozen.
            if (! reviewMode)
            {
                windowEnd = totalWritten;
                latestPacket = pkt;

                if (pkt.voiced != 0)
                {
                    const float centerTarget = 0.5f * (pkt.pitchInMidi + pkt.pitchCorrected);
                    // Smooth auto-follow center note cleanly inside valid vocal range [36..96]
                    targetViewCenterMidi = juce::jlimit(36.0f, 96.0f, centerTarget);
                }
            }
        });

        if (drainedAny)
        {
            const uint32_t now = juce::Time::getMillisecondCounter();
            lastPacketMs = now;
            if (drainedVoiced)
            {
                lastVoicedPacketMs = now;
                // Fresh voiced data re-arms automatic review entry after a manual exit
                reviewAutoEntrySuppressed = false;
            }
        }

        bool receivedAny = false;
        const uint32_t nowMs = juce::Time::getMillisecondCounter();
        const float dtSec = (lastGlideMs == 0) ? (1.0f / 60.0f)
            : juce::jlimit(0.001f, 0.25f, static_cast<float>(nowMs - lastGlideMs) * 0.001f);
        lastGlideMs = nowMs;

        if (! reviewMode)
        {
            // Frame-rate-independent exponential glide toward active voice octave (tau ~80 ms)
            const float viewDiff = targetViewCenterMidi - viewCenterMidi;
            if (std::abs(viewDiff) > 0.02f)
            {
                const float alpha = 1.0f - std::exp(-dtSec / 0.08f);
                viewCenterMidi += viewDiff * alpha;
                receivedAny = true;
            }
            if (drainedAny)
                receivedAny = true;
        }

        if (receivedAny)
            repaint();

        return receivedAny;
    }

    const PitchPacket& getLatestPacket() const noexcept { return latestPacket; }

    int getHistoryCount() const noexcept
    {
        return static_cast<int>(std::min<int64_t>(totalWritten, kHistoryPoints));
    }

    uint32_t getLastPacketArrivalMs() const noexcept { return lastPacketMs; }
    uint32_t getLastVoicedPacketMs() const noexcept { return lastVoicedPacketMs; }
    bool isReviewMode() const noexcept { return reviewMode; }
    bool isReviewAutoEntrySuppressed() const noexcept { return reviewAutoEntrySuppressed; }

    void enterReviewMode()
    {
        if (reviewMode)
            return;
        reviewMode = true;
        windowEnd = totalWritten;
        syncLatestPacketToWindowEnd();
        repaint();
    }

    void exitReviewMode()
    {
        if (! reviewMode)
            return;
        reviewMode = false;
        reviewAutoEntrySuppressed = true;
        windowEnd = totalWritten;
        syncLatestPacketToWindowEnd();
        repaint();
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        dragLastX = e.position.x;
        dragRemainder = 0.0f;
        dragDistancePx = 0.0f;
        reviewBadgePressed = reviewMode && getReviewBadgeRect().contains(e.position);
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        const float dx = e.position.x - dragLastX;
        dragLastX = e.position.x;
        dragDistancePx += std::abs(dx);

        if (reviewBadgePressed && dragDistancePx > 4.0f)
            reviewBadgePressed = false;

        // Scroll sensitivity: 1 packet per on-screen packet width, so 1 px
        // of drag moves the picture by 1 px on screen (was 1 px ~= 1 packet,
        // about 4.3x too fast at the old width). scopeW uses the same
        // formula as paint(), so the sensitivity tracks resizes.
        const float s = uiScale();
        const float scopeW = std::max(40.0f, static_cast<float>(getWidth()) - 52.0f * s - 56.0f * s);
        const float pxPerPacket = scopeW / static_cast<float>(kScopePoints - 1);
        dragRemainder += dx / pxPerPacket;
        const int steps = juce::roundToInt(dragRemainder);
        if (steps == 0)
            return;
        dragRemainder -= static_cast<float>(steps);

        // Horizontal drag enters review mode (there must be older data to scroll to)
        if (! reviewMode)
        {
            if (getHistoryCount() <= kScopePoints)
                return;
            enterReviewMode();
        }

        // Drag right -> older data (the trace follows the mouse); drag left ->
        // newer data. The sign lives in kScopeDragDirection (see above).
        const int64_t lo = getMinWindowEnd();
        const int64_t hi = totalWritten;
        if (lo > hi)
            return;
        const int64_t newEnd = juce::jlimit<int64_t>(lo, hi, windowEnd + static_cast<int64_t>(kScopeDragDirection) * static_cast<int64_t>(steps));
        if (newEnd != windowEnd)
        {
            windowEnd = newEnd;
            syncLatestPacketToWindowEnd();
            repaint();
        }
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (reviewBadgePressed && getReviewBadgeRect().contains(e.position))
            exitReviewMode();
        reviewBadgePressed = false;
    }

    void mouseDoubleClick(const juce::MouseEvent&) override
    {
        if (reviewMode)
            exitReviewMode();
    }

    void resized() override
    {
        rebuildCornerDecor();
    }

    // Zone D corner chamfers, cached on resize (see paint step 3b).
    // Each scope corner gets a double 45-degree line: main kLineMain
    // chamfer (leg 14 px, inset 2 px) and an auxiliary kLineSub chamfer
    // offset 3.5 px inward. The inner leg shrinks by
    // off * (1 - tan(22.5 deg)) so the perpendicular spacing stays exact.
    // Right corners sit on the scope / detune divider (not the outer
    // frame) so they never cross the DETUNE badge. The insets that
    // position the segments' endpoints are pixel-snapped per line width;
    // the leg length is unchanged, so every segment keeps dx == dy.
    void rebuildCornerDecor()
    {
        cornerStrokePath.clear();
        cornerInnerStrokePath.clear();
        cornerViaPath.clear();

        const float w = static_cast<float>(getWidth());
        const float h = static_cast<float>(getHeight());
        if (w < 40.0f || h < 20.0f)
            return;

        const float s = uiScale();
        const float m = 2.0f * s;     // inset from the outer frame
        const float leg = 14.0f * s;  // main chamfer leg
        const float off = 3.5f * s;   // parallel spacing
        const float innerM = m + off;
        const float innerLeg = leg - off * (1.0f - sd::ui::kTan22_5);
        const float viaR = 1.5f * s;  // 3.0 px dia via, centred on the main chamfer
        const float rightX = w - 56.0f * s; // scope / detune divider

        // Snapped insets per side (right/bottom measured back from the
        // snapped endpoint coordinate).
        const float mainW = sd::ui::strokeWidth(sd::ui::kLineMain, s);
        const float subW = sd::ui::strokeWidth(sd::ui::kLineSub, s);
        const float mL = sd::ui::snapForWidth(m, mainW);
        const float mT = sd::ui::snapForWidth(m, mainW);
        const float mR = rightX - sd::ui::snapForWidth(rightX - m, mainW);
        const float mB = h - sd::ui::snapForWidth(h - m, mainW);
        const float iL = sd::ui::snapForWidth(innerM, subW);
        const float iT = sd::ui::snapForWidth(innerM, subW);
        const float iR = rightX - sd::ui::snapForWidth(rightX - innerM, subW);
        const float iB = h - sd::ui::snapForWidth(h - innerM, subW);

        auto addCorner = [](float cornerX, float cornerY, float sx, float sy,
                            float insetX, float insetY, float chamferLeg, juce::Path& path) {
            path.startNewSubPath(cornerX + sx * insetX, cornerY + sy * (insetY + chamferLeg));
            path.lineTo(cornerX + sx * (insetX + chamferLeg), cornerY + sy * insetY);
        };

        // Top-left / top-right / bottom-left / bottom-right (main + inner)
        addCorner(0.0f, 0.0f, 1.0f, 1.0f, mL, mT, leg, cornerStrokePath);
        addCorner(rightX, 0.0f, -1.0f, 1.0f, mR, mT, leg, cornerStrokePath);
        addCorner(0.0f, h, 1.0f, -1.0f, mL, mB, leg, cornerStrokePath);
        addCorner(rightX, h, -1.0f, -1.0f, mR, mB, leg, cornerStrokePath);
        addCorner(0.0f, 0.0f, 1.0f, 1.0f, iL, iT, innerLeg, cornerInnerStrokePath);
        addCorner(rightX, 0.0f, -1.0f, 1.0f, iR, iT, innerLeg, cornerInnerStrokePath);
        addCorner(0.0f, h, 1.0f, -1.0f, iL, iB, innerLeg, cornerInnerStrokePath);
        addCorner(rightX, h, -1.0f, -1.0f, iR, iB, innerLeg, cornerInnerStrokePath);

        cornerViaPath.addEllipse(mL + leg * 0.5f - viaR, mT + leg * 0.5f - viaR, viaR * 2.0f, viaR * 2.0f);
        cornerViaPath.addEllipse(rightX - mR - leg * 0.5f - viaR, mT + leg * 0.5f - viaR, viaR * 2.0f, viaR * 2.0f);
        cornerViaPath.addEllipse(mL + leg * 0.5f - viaR, h - mB - leg * 0.5f - viaR, viaR * 2.0f, viaR * 2.0f);
        cornerViaPath.addEllipse(rightX - mR - leg * 0.5f - viaR, h - mB - leg * 0.5f - viaR, viaR * 2.0f, viaR * 2.0f);
    }

    void paint(juce::Graphics& g) override
    {
        const auto& pal = lookAndFeel.getCurrentPalette();
        const auto bounds = getLocalBounds().toFloat();

        if (bounds.getWidth() < 40.0f || bounds.getHeight() < 20.0f)
        {
            // Opaque component: paint the background even on the early
            // return so no stale content shows through.
            g.fillAll(pal.baseBg);
            return;
        }

        ensureBackgroundCache();
        if (! laneTile.isValid() || ! detuneImage.isValid())
        {
            g.fillAll(pal.baseBg);
            return;
        }

        const float s = uiScale();
        const float pianoW  = 52.0f * s;
        const float detuneW = 56.0f * s;
        const float scopeW  = std::max(40.0f, bounds.getWidth() - pianoW - detuneW);
        const float scopeX  = pianoW;
        const float detuneX = bounds.getWidth() - detuneW;
        const float heightF = bounds.getHeight();

        const float minMidi = viewCenterMidi - static_cast<float>(spanSemitones) * 0.5f;
        const float maxMidi = viewCenterMidi + static_cast<float>(spanSemitones) * 0.5f;

        // 1. Static background: one cached octave tile, stacked by integer pixels.
        //    The tile covers midi [12k, 12k+12); its top edge is midi 12k+12.
        //    The cached images are rendered at physical pixels, so they are drawn
        //    into their logical rectangles (drawImage) instead of 1:1 (drawImageAt).
        const int safeTileH = std::max(1, tileHeightPx);
        const int octaveBase = 12 * static_cast<int>(std::floor(minMidi / 12.0f));
        const float tileTopY = midiToYPos(static_cast<float>(octaveBase + 12));
        int yStart = juce::roundToInt(tileTopY);
        while (yStart > 0)
            yStart -= safeTileH;
        for (int y = yStart; y < static_cast<int>(heightF); y += safeTileH)
            g.drawImage(laneTile, juce::Rectangle<float>(0.0f, static_cast<float>(y),
                                                          static_cast<float>(cacheTileW),
                                                          static_cast<float>(safeTileH)));

        // 2. Static detune meter background
        g.drawImage(detuneImage, juce::Rectangle<float>(detuneX, 0.0f,
                                                         static_cast<float>(cacheDetuneW),
                                                         static_cast<float>(cacheHeight)));

        // 3. Divider between scope and detune meter (piano/scope divider is
        // in the tile). kLineMid thick, centre snapped for its width.
        const float divW = sd::ui::kLineMid * s;
        g.setColour(pal.textMain);
        g.fillRect(sd::ui::snapForWidth(detuneX, divW) - divW * 0.5f, 0.0f, divW, heightF);

        // 3b. Zone D corner decor: double 45-degree chamfer lines (main
        // kLineMain + inner kLineSub) + a 3.0 px via at each scope corner,
        // cached in resized(). Drawn after the static background but before
        // the C-note labels, trajectories and detune readout, so the decor
        // never covers waveform or numeric content.
        if (cornerStrokePath.isEmpty())
            rebuildCornerDecor();
        g.setColour(pal.borderLine);
        g.strokePath(cornerInnerStrokePath, sd::ui::strokeType(sd::ui::kLineSub, s));
        g.strokePath(cornerStrokePath, sd::ui::strokeType(sd::ui::kLineMain, s));
        g.setColour(pal.mainAccent);
        g.fillPath(cornerViaPath);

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

            // Highlight frame at the right end of the target lane. The
            // rect edges are snapped onto pixel boundaries: drawRect draws
            // its stroke inside the rect, so boundary-snapped edges keep
            // the full stroke width inside the frame instead of centring
            // it on a fractional edge.
            const float frameW = 48.0f * s;
            const float fx0 = std::round(scopeX + scopeW - frameW);
            const float fx1 = std::round(scopeX + scopeW);
            const float fy0 = std::round(yTgt - laneHeightQ * 0.5f);
            const float fy1 = std::round(yTgt + laneHeightQ * 0.5f);
            g.drawRect(fx0, fy0, fx1 - fx0, fy1 - fy0,
                       sd::ui::strokeWidth(sd::ui::kLineMain, s));
        }

        for (int note = noteLo; note <= noteHi; ++note)
        {
            const int pc = ((note % 12) + 12) % 12;
            if (pc != 0)
                continue;

            const float y = midiToYPos(static_cast<float>(note));
            // Priority 19: the active-target label sits on the
            // mainAccent highlight fill, so it is textMain like the
            // other labels (white on #FF8C00 is only 2.33:1).
            g.setColour(pal.textMain);
            g.setFont(lookAndFeel.monoFont(12.0f));
            g.drawText(formatMidiNoteName(note),
                       juce::Rectangle<float>(2.0f * s, y - laneHeightQ * 0.5f,
                                              pianoW - 10.0f * s, laneHeightQ),
                       juce::Justification::centredLeft, false);
        }

        // 5. Pitch trajectories (sub-pixel, unvoiced gaps break the lines)
        paintTrajectories(g, juce::Rectangle<float>(scopeX, 0.0f, scopeW, heightF),
                          pal, s);

        // 6. Right-end current lock markers: hollow circle = input, filled = corrected (7 px)
        // The circles sit fully inside the scope: their centre is shifted
        // left so the right edge (including half the stroke width) stays
        // 1 px clear of the scope / detune divider.
        if (latestPacket.voiced != 0)
        {
            const float xEnd = scopeX + scopeW;
            const float dotR = 3.5f * s;
            const float strokeW = sd::ui::strokeWidth(sd::ui::kLineMid, s);
            const float cx = xEnd - dotR - strokeW * 0.5f - 1.0f * s;

            const float yInEnd = midiToYPos(latestPacket.pitchInMidi);
            g.setColour(pal.textMain);
            g.drawEllipse(cx - dotR, yInEnd - dotR, dotR * 2.0f, dotR * 2.0f, strokeW);

            const float yCorrEnd = midiToYPos(latestPacket.pitchCorrected);
            g.setColour(pal.mainAccent);
            g.fillEllipse(cx - dotR, yCorrEnd - dotR, dotR * 2.0f, dotR * 2.0f);
        }

        // 7. Detune meter: dynamic fill bar + numeric readout
        paintDetuneDynamic(g, detuneX, pal, s);

        // 8. REVIEW badge (review mode only): click it, or double-click the scope,
        //    to return to the live view
        if (reviewMode)
        {
            const auto badgeRect = getReviewBadgeRect();
            g.setColour(pal.headerBandBg);
            g.fillRoundedRectangle(badgeRect, badgeRect.getHeight() * 0.5f);
            g.setColour(pal.textInverted);
            g.setFont(lookAndFeel.monoFont(11.5f));
            g.drawFittedText("REVIEW", badgeRect.toNearestInt(), juce::Justification::centred, 1, 0.88f);
        }
    }

private:
    static bool isBlackKeyPitchClass(int pc) noexcept
    {
        return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
    }

    // Base canvas is 960x320 px (960x600 window); scale s = min(W/960, H/320).
    float uiScale() const noexcept
    {
        return std::min(static_cast<float>(getWidth()) / 960.0f,
                        static_cast<float>(getHeight()) / 320.0f);
    }

    float midiToYPos(float midi) const noexcept
    {
        const float minMidi = viewCenterMidi - static_cast<float>(spanSemitones) * 0.5f;
        return static_cast<float>(getHeight()) - (midi - minMidi) * laneHeightQ;
    }

    // Oldest allowed window end (exclusive): the window must stay inside the
    // recorded history, i.e. windowEnd - kScopePoints >= oldest absolute index.
    int64_t getMinWindowEnd() const noexcept
    {
        return (totalWritten - static_cast<int64_t>(getHistoryCount())) + kScopePoints;
    }

    void syncLatestPacketToWindowEnd() noexcept
    {
        if (windowEnd > 0 && windowEnd <= totalWritten)
            latestPacket = history[static_cast<size_t>((windowEnd - 1) % kHistoryPoints)];
    }

    // REVIEW badge rect (top-right of the scope area, just below the header bar)
    juce::Rectangle<float> getReviewBadgeRect() const noexcept
    {
        const float s = uiScale();
        const float pianoW = 52.0f * s;
        const float detuneW = 56.0f * s;
        const float scopeW = std::max(40.0f, static_cast<float>(getWidth()) - pianoW - detuneW);
        const float badgeW = 72.0f * s;
        // Priority 4: the badge height carries a 14 px floor so the
        // floored 10.5 px font keeps its padding at the minimum size.
        const float badgeH = juce::jmax(16.0f * s, 14.0f);
        return { pianoW + scopeW - badgeW - 4.0f * s, 4.0f * s, badgeW, badgeH };
    }

    struct DetuneGeometry
    {
        float barX = 0.0f, barW = 0.0f;
        float centerY = 0.0f, halfBarH = 0.0f;
        juce::Rectangle<float> meterBox;
        juce::Rectangle<float> readoutRect;
    };

    // Detune column geometry in detune-local coordinates (detune width 56 px base).
    DetuneGeometry getDetuneGeometry(float detuneW, float heightF, float s) const noexcept
    {
        DetuneGeometry geo;
        // Priority 22 (T3): the readout strip is 16 px at base size
        // (was 14) so the 12 px readout font is not cramped against
        // the bottom edge. The 8 px bottom pad below it is
        // unchanged, so the gap to the control deck is preserved;
        // the meter box absorbs the 2 px.
        const float readoutH = 16.0f * s;
        const float bottomPad = 8.0f * s;
        geo.meterBox = juce::Rectangle<float>(0.0f, 26.0f * s, detuneW,
                                              heightF - 26.0f * s - readoutH - bottomPad);
        geo.barW = 14.0f * s;
        geo.barX = 32.0f * s; // 4 px gap between the side labels (right edge 28*s) and the bar
        geo.centerY = geo.meterBox.getCentreY();
        geo.halfBarH = geo.meterBox.getHeight() * 0.5f;
        geo.readoutRect = juce::Rectangle<float>(0.0f, heightF - readoutH - bottomPad,
                                                 detuneW, readoutH);
        return geo;
    }

    static bool paletteEquals(const sd::ui::ThemePalette& a, const sd::ui::ThemePalette& b) noexcept
    {
        return a.baseBg == b.baseBg && a.sidebarBg == b.sidebarBg
            && a.mainAccent == b.mainAccent && a.subDecor == b.subDecor
            && a.textMain == b.textMain && a.textInverted == b.textInverted
            && a.headerBandBg == b.headerBandBg && a.borderLine == b.borderLine
            && a.textDisabled == b.textDisabled && a.postFill == b.postFill
            && a.grMid == b.grMid && a.grHigh == b.grHigh;
    }

    void ensureBackgroundCache()
    {
        const float s = uiScale();
        const float pianoW  = 52.0f * s;
        const float detuneW = 56.0f * s;
        const float scopeW  = std::max(40.0f, static_cast<float>(getWidth()) - pianoW - detuneW);
        const int heightI   = getHeight();
        const int tileW     = juce::roundToInt(pianoW + scopeW);
        const int tileH     = juce::roundToInt(12.0f * static_cast<float>(heightI)
                                               / static_cast<float>(spanSemitones));
        const int detuneWI  = juce::roundToInt(detuneW);
        // Render scale: the host content scale factor arrives as an affine
        // transform on the editor (AudioProcessorEditor::setScaleFactor), not
        // via the global desktop scale factor (which is 1.0 in plug-ins), so
        // read the effective scale from the transform chain instead.
        const float renderScale = juce::jlimit(1.0f, 4.0f,
            juce::Component::getApproximateScaleFactorForComponent(this));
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
            && std::abs(cacheRenderScale - renderScale) < 1e-6f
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
        cacheRenderScale = renderScale;

        rebuildBackgroundCache(pianoW, scopeW, detuneW, s);
    }

    // Renders the octave tile and the detune static image. The tile covers midi
    // [12k, 12k+12) for any k; row i (top) is pitch class 11-i. Lane fills span
    // [i+0.5, i+1.5) * laneHeightQ, boundary lines sit at (i+0.5) * laneHeightQ,
    // 0-cent dotted lines at j * laneHeightQ. All colours are pre-blended to opaque.
    // Renders the octave tile and the detune static image at physical pixels:
    // all geometry is the logical geometry multiplied by the render scale
    // (cacheRenderScale), so a 125% host scale factor renders the cache 1:1
    // instead of upscaling a logical-resolution bitmap. laneHeightQ stays
    // logical; the physical lane height is laneHq below.
    void rebuildBackgroundCache(float pianoW, float scopeW, float detuneW, float s)
    {
        const auto& pal = cachePalette;
        const float rs = cacheRenderScale;
        const float laneHq = laneHeightQ * rs;
        const float pPianoW = pianoW * rs;
        const float pDetuneW = detuneW * rs;
        const float ps = s * rs;
        const int tileW = juce::roundToInt(static_cast<float>(cacheTileW) * rs);
        const int tileH = juce::roundToInt(static_cast<float>(cacheTileH) * rs);
        const int detuneWI = juce::roundToInt(static_cast<float>(cacheDetuneW) * rs);
        const int heightI = juce::roundToInt(static_cast<float>(cacheHeight) * rs);
        juce::ignoreUnused(scopeW);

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

                // Mini piano column: black keys are 55% of the column width with a
                // 1 px bright edge on the right so they read as keys, not stripes
                if (black)
                {
                    const float bkW = pPianoW * 0.55f;
                    g.setColour(pal.textMain);
                    g.fillRect(0.0f, yTop, bkW, yBot - yTop);
                    g.setColour(pal.textInverted);
                    g.fillRect(bkW - rs, yTop, rs, yBot - yTop);
                    g.setColour(pal.baseBg);
                    g.fillRect(bkW, yTop, pPianoW - bkW, yBot - yTop);
                }
                else
                {
                    g.setColour(pal.baseBg);
                    g.fillRect(0.0f, yTop, pPianoW, yBot - yTop);
                }

                if (allowed)
                {
                    g.setColour(pal.subDecor);
                    g.fillRect(pPianoW - 8.0f * ps, yTop + 0.5f * rs, 8.0f * ps,
                               std::max(1.0f * rs, (yBot - yTop) - 1.0f * rs));
                }

                // Scope column: black-key lane shading, then the
                // allowed-scale guide band on top of it (a black key that
                // the scale allows shows both).
                if (black)
                {
                    g.setColour(blackLaneFill);
                    g.fillRect(pPianoW, yTop, static_cast<float>(tileW) - pPianoW, yBot - yTop);
                }
                if (allowed)
                {
                    g.setColour(scaleLaneFill);
                    g.fillRect(pPianoW, yTop, static_cast<float>(tileW) - pPianoW, yBot - yTop);
                }
            }

            // Semitone boundary lines: B-C (i=0) and E-F (i=7) are 1.5 px
            // solid emphasis lines, the rest are hairlines. They span piano
            // + scope so both stay aligned. Grid hairlines are not raised
            // to the line-width hierarchy: they are drawn as exactly one
            // physical pixel (snapForWidthScaled with a 1/rs logical width
            // puts the centre on a physical pixel centre, drawLine
            // thickness 1.0 in this physical-pixel space). The emphasis
            // lines keep their 1.5 logical px, centre snapped onto a
            // physical pixel boundary.
            const float wStrong = sd::ui::kLineMid * rs;
            for (int i = 0; i < 12; ++i)
            {
                const float yLogical = (static_cast<float>(i) + 0.5f) * laneHeightQ;
                if (i == 0 || i == 7)
                {
                    const float cy = sd::ui::snapForWidthScaled(yLogical, 1.5f, rs) * rs;
                    g.setColour(pal.textMain);
                    g.drawLine(0.0f, cy, static_cast<float>(tileW), cy, 1.5f * rs);
                }
                else
                {
                    const float cy = sd::ui::snapForWidthScaled(yLogical, 1.0f / rs, rs) * rs;
                    g.setColour(pal.borderLine);
                    g.drawLine(0.0f, cy, static_cast<float>(tileW), cy, 1.0f);
                }
            }

            // Exact 0-cent center lines (dotted), one per lane, scope column only.
            // In the 24-semitone view the dotted grid is dense, so the dots are
            // drawn at half alpha there; the 14-semitone view is unchanged.
            // Hairlines: one physical pixel, centres snapped like the weak
            // boundary lines above.
            const float dashPattern[2] = { 2.0f * rs, 3.0f * rs };
            g.setColour(cacheSpan == kWideSpanSemitones ? pal.subDecor.withAlpha(0.5f) : pal.subDecor);
            for (int j = 0; j <= 12; ++j)
            {
                const float yLogical = static_cast<float>(j) * laneHeightQ;
                const float y = sd::ui::snapForWidthScaled(yLogical, 1.0f / rs, rs) * rs;
                g.drawDashedLine(juce::Line<float>(pPianoW, y, static_cast<float>(tileW), y),
                                 dashPattern, 2, 1.0f);
            }

            // Piano/scope divider (kLineMid, centre snapped in physical pixels)
            const float divX = sd::ui::snapForWidthScaled(pianoW, sd::ui::kLineMid, rs) * rs;
            g.setColour(pal.textMain);
            g.fillRect(divX - wStrong * 0.5f, 0.0f, wStrong, static_cast<float>(tileH));
        }

        detuneImage = juce::Image(juce::Image::RGB, detuneWI, heightI, true);
        {
            juce::Graphics g(detuneImage);
            const float heightF = static_cast<float>(heightI);
            g.fillAll(pal.baseBg);

            // Header pill "DETUNE" across the 56 px meter column. The font
            // scales with ps (UI scale x render scale) like the geometry,
            // so the text fits at every editor size. ps is a physical
            // pixel scale, hence the physical font getter. Priority 4:
            // the physical size carries a 10.5 px floor times the
            // render scale (so the displayed size stays at or above
            // 10.5 px), and the pill height carries a matching floor.
            const float badgeH = juce::jmax(16.0f * ps, 14.0f * rs);
            const auto badgeRect = juce::Rectangle<float>(0.0f, 0.0f, pDetuneW, badgeH);
            g.setColour(pal.headerBandBg);
            g.fillRoundedRectangle(badgeRect, badgeH * 0.5f);
            g.setColour(pal.textInverted);
            g.setFont(lookAndFeel.monoFontPhysical(juce::jmax(10.5f * rs, 11.5f * ps)));
            g.drawFittedText("DETUNE", badgeRect.toNearestInt(), juce::Justification::centred, 1, 0.88f);

            const auto geo = getDetuneGeometry(pDetuneW, heightF, ps);

            // Track background + outline. The rect edges are snapped onto
            // physical pixel boundaries (drawRect draws its stroke inside
            // the rect, so snapped edges keep the full stroke width
            // inside); the fill uses the same snapped rect so it cannot
            // peek past the outline. The dynamic fill in
            // paintDetuneDynamic insets by kLineSub logical px from the
            // unsnapped geometry, so it can differ from this outline by
            // at most half a physical pixel.
            const float tx0 = std::round(geo.barX);
            const float tx1 = std::round(geo.barX + geo.barW);
            const float ty0 = std::round(geo.meterBox.getY());
            const float ty1 = std::round(geo.meterBox.getBottom());
            g.setColour(pal.subDecor);
            g.fillRect(tx0, ty0, tx1 - tx0, ty1 - ty0);
            g.setColour(pal.borderLine);
            g.drawRect(tx0, ty0, tx1 - tx0, ty1 - ty0,
                       sd::ui::kLineSub * rs);

            // Side scale labels (+50 / 0 / -50). The labels end 4 px left of
            // the bar (label width 28 px, bar starts at 32 px).
            // Priority 4: same 10.5 px physical floor as the badge;
            // the label rects carry a 12 px (times render scale)
            // height floor and keep their former centres (meter top
            // + 2, centre, meter bottom - 2, all times ps).
            g.setColour(pal.textMain);
            g.setFont(lookAndFeel.monoFontPhysical(juce::jmax(10.5f * rs, 11.5f * ps)));
            const float labelW = 28.0f * ps;
            const float labelH = juce::jmax(10.0f * ps, 12.0f * rs);
            g.drawText("+50", juce::Rectangle<float>(0.0f, geo.meterBox.getY() + 2.0f * ps - labelH * 0.5f,
                                                     labelW, labelH),
                       juce::Justification::centredRight, false);
            g.drawText("0", juce::Rectangle<float>(0.0f, geo.centerY - labelH * 0.5f,
                                                   labelW, labelH),
                       juce::Justification::centredRight, false);
            g.drawText("-50", juce::Rectangle<float>(0.0f, geo.meterBox.getBottom() - 2.0f * ps - labelH * 0.5f,
                                                     labelW, labelH),
                       juce::Justification::centredRight, false);

            // Bold 0-cent divider line (kLineMid, centre snapped in
            // physical pixels)
            const float divCy = sd::ui::snapForWidthScaled(geo.centerY / rs, sd::ui::kLineMid, rs) * rs;
            g.setColour(pal.textMain);
            g.fillRect(geo.barX - 2.0f * ps, divCy - sd::ui::kLineMid * rs * 0.5f,
                       geo.barW + 4.0f * ps, sd::ui::kLineMid * rs);
        }
    }

    void paintTrajectories(juce::Graphics& g, const juce::Rectangle<float>& area,
                           const sd::ui::ThemePalette& pal, float s)
    {
        juce::Graphics::ScopedSaveState clip(g);
        g.reduceClipRegion(area.toNearestInt());

        inputPath.clear();
        targetPath.clear();
        correctedPath.clear();

        bool prevVoiced = false;
        const float stepX = area.getWidth() / static_cast<float>(kScopePoints - 1);

        // The window shows 160 packets ending at windowEnd (live: the newest
        // packets; review: the frozen window). Indices before any recorded
        // packet are unvoiced gaps.
        for (int i = 0; i < kScopePoints; ++i)
        {
            const int64_t absIdx = windowEnd - kScopePoints + i;
            if (absIdx < 0 || absIdx >= totalWritten)
            {
                prevVoiced = false;
                continue;
            }
            const auto& pkt = history[static_cast<size_t>(absIdx % kHistoryPoints)];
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
    }

    void paintDetuneDynamic(juce::Graphics& g, float detuneX, const sd::ui::ThemePalette& pal, float s)
    {
        const float detuneW = 56.0f * s;
        const float heightF = static_cast<float>(getHeight());
        const auto geo = getDetuneGeometry(detuneW, heightF, s);

        // Bar and numeric readout share one clamped value (the meter's
        // display range is -50c .. +50c), so they can never disagree.
        const float centsClamped = juce::jlimit(-50.0f, 50.0f, latestPacket.detuneCents);

        if (latestPacket.voiced != 0)
        {
            // POSITIVE = sharp -> UPWARD from center; NEGATIVE = flat -> DOWNWARD
            const float cents = centsClamped;
            const float frac  = cents / 50.0f;
            const float magH  = std::abs(frac) * geo.halfBarH;

            // The fill sits inside the cached track outline, so its inset
            // matches the outline width (kLineSub, logical px).
            if (cents >= 0.0f)
            {
                g.setColour(pal.mainAccent);
                g.fillRect(detuneX + geo.barX + sd::ui::kLineSub, geo.centerY - magH,
                           geo.barW - 2.0f * sd::ui::kLineSub, std::max(sd::ui::kLineMid * s, magH));
            }
            else
            {
                g.setColour(pal.headerBandBg);
                g.fillRect(detuneX + geo.barX + sd::ui::kLineSub, geo.centerY,
                           geo.barW - 2.0f * sd::ui::kLineSub, std::max(sd::ui::kLineMid * s, magH));
            }
        }

        // Numeric cent readout below the bar
        const juce::String centStr = (latestPacket.voiced != 0)
            ? ((centsClamped >= 0.0f ? "+" : "")
               + juce::String(juce::roundToInt(centsClamped)) + "c")
            : "---";
        g.setColour(pal.textMain);
        g.setFont(lookAndFeel.monoFont(12.0f));
        g.drawText(centStr,
                   juce::Rectangle<float>(detuneX, geo.readoutRect.getY(),
                                          detuneW, geo.readoutRect.getHeight()),
                   juce::Justification::centred, false);
    }

    SDTuneAudioProcessor& processor;
    RetroLookAndFeel& lookAndFeel;

    // 30 s history ring (3750 packets at 8 ms). totalWritten counts every packet
    // ever drained; ring slot = absolute index % kHistoryPoints. The displayed
    // window is 160 packets ending at windowEnd (exclusive): live mode follows
    // totalWritten, review mode freezes windowEnd.
    std::array<PitchPacket, kHistoryPoints> history {};
    int64_t totalWritten = 0;
    int64_t windowEnd = 0;
    PitchPacket latestPacket {};

    // Review mode: entered when packets stop (500 ms), when no voiced packet
    // arrives for 2000 ms, or when the user drags the scope. Exited by clicking
    // the REVIEW badge or double-clicking the scope. A manual exit suppresses
    // automatic re-entry until the next voiced packet arrives.
    bool reviewMode = false;
    bool reviewAutoEntrySuppressed = false;
    uint32_t lastPacketMs = 0;
    uint32_t lastVoicedPacketMs = 0;
    uint32_t lastGlideMs = 0;

    // Scope drag state (review scroll: remainder in packets, not px)
    float dragLastX = 0.0f;
    float dragRemainder = 0.0f;
    float dragDistancePx = 0.0f;
    bool reviewBadgePressed = false;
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
    float cacheRenderScale = 1.0f;
    int cacheSpan = 0;
    std::array<bool, 12> cacheScaleMask {};
    sd::ui::ThemePalette cachePalette {};

    float laneHeightQ = 22.9f; // px per semitone = tileHeightPx / 12
    int tileHeightPx = 274;

    juce::Path inputPath;
    juce::Path targetPath;
    juce::Path correctedPath;

    // Zone D corner decor cache (rebuilt in resized()): main kLineMain
    // chamfers, inner kLineSub chamfers, and the corner vias
    juce::Path cornerStrokePath;
    juce::Path cornerInnerStrokePath;
    juce::Path cornerViaPath;
};

} // namespace sdtune
