#pragma once

// ============================================================================
// SDCommonUI.h -- shared UI geometry, palette and knob drawing for the
// SD-Series plug-ins (SD-EQ, SD-Tune, SD-Duck, SD-Verb, SD-Blast,
// SD-Voice).
//
// This file is the single source of truth. It is copied into each plug-in
// repository by sync.sh; do not edit the copies. Edit this file and re-run
// the sync instead.
//
// Header-only, no BinaryData dependency: font typefaces stay in each
// plug-in's RetroLookAndFeel. Compiles with JUCE 8.0.6 and 8.0.9.
//
// Drawing rules (shared by all six plug-ins):
//  - One uniform scale sc = min(scaleX, scaleY) for decoration geometry
//    and stroke widths, so 45-degree lines keep dx == dy and hexagons
//    keep their aspect ratio at any window size.
//  - Stroke widths come from the kLineSub / kLineMid / kLineMain
//    hierarchy below (base widths at scale 1), multiplied by sc.
//  - Axis-aligned line centres are pixel-snapped with snapForWidth(),
//    which picks the snap parity from the actual scaled width.
//  - The knob centre is snapped to a physical pixel centre with
//    snapCentreScaled() when the caller passes its render scale to
//    drawKnob(), so the dot ring and pointer stay symmetric at
//    non-integer display scales.
//  - Continuous polylines are built as one juce::Path and stroked with
//    mitered joins and butt caps. This is deliberate: the sharp
//    45-degree joins of the circuit frames and gussets are part of the
//    design, and curved/beveled joins would round them off. JUCE's
//    PathStrokeType has no miter-limit parameter, so the join style is
//    the only control available; jaggedness is addressed through the
//    line-width hierarchy and snapping instead.
// ============================================================================

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <cmath>

namespace sd::ui
{

// ---------------------------------------------------------------------------
// Palette (fixed Light / Orange; identical values in all six plug-ins).
// postFill / grMid / grHigh are visualizer-only meaning colours used by
// SD-Duck and SD-Blast; they are part of the shared palette so every
// plug-in sees the same values.
// ---------------------------------------------------------------------------
struct ThemePalette
{
    juce::Colour baseBg;        // #FFFFFF
    juce::Colour sidebarBg;     // #FF9800
    juce::Colour mainAccent;    // #FF8C00
    juce::Colour subDecor;      // #FFCC80
    juce::Colour textMain;      // #3B2E25
    juce::Colour textInverted;  // #FFFFFF
    juce::Colour headerBandBg;  // #3B2E25 (same value as textMain)
    juce::Colour borderLine;    // #D6D6D6
    juce::Colour textDisabled;  // #7A6A5E
    juce::Colour postFill;      // #EF6C00 (visualizer post fill)
    juce::Colour grMid;         // #D99B26 (visualizer gain-reduction mid)
    juce::Colour grHigh;        // #D9483B (visualizer gain-reduction high)
};

inline const ThemePalette kPalette = {
    juce::Colour(0xFFFFFFFF), // baseBg
    juce::Colour(0xFFFF9800), // sidebarBg
    juce::Colour(0xFFFF8C00), // mainAccent
    juce::Colour(0xFFFFCC80), // subDecor
    juce::Colour(0xFF3B2E25), // textMain
    juce::Colour(0xFFFFFFFF), // textInverted
    juce::Colour(0xFF3B2E25), // headerBandBg
    juce::Colour(0xFFD6D6D6), // borderLine
    juce::Colour(0xFF7A6A5E), // textDisabled
    juce::Colour(0xFFEF6C00), // postFill
    juce::Colour(0xFFD99B26), // grMid
    juce::Colour(0xFFD9483B)  // grHigh
};

// ---------------------------------------------------------------------------
// Design constants (base-resolution pixels at scale 1 unless noted).
// ---------------------------------------------------------------------------

// Vertex shift for a parallel trace turning through 45 degrees: keeping
// the perpendicular distance at off needs tan(22.5 deg) = sqrt(2) - 1,
// not 0.5.
inline constexpr float kTan22_5 = 0.41421356f;

// Stroke-width hierarchy. Raised from the former 1.0 / 1.5 / 2.0 px:
// sub-1.5 px lines alias badly at non-integer scales, so the thinnest
// decoration line is now 1.4 px at scale 1.
inline constexpr float kLineSub  = 1.4f; // auxiliary / inner lines
inline constexpr float kLineMid  = 1.8f; // standard outlines, frames
inline constexpr float kLineMain = 2.2f; // main circuit traces

inline constexpr float kFrameGap = 3.5f;   // parallel-frame line spacing
inline constexpr float kViaOuter = 6.5f;   // fade-via outer diameter
inline constexpr std::array<float, 4> kViaAlphas = { 1.00f, 0.72f, 0.45f, 0.22f };

inline constexpr float kSidebarW    = 164.0f; // sidebar width
inline constexpr float kChamfer     = 6.0f;   // header-band 45-degree cut
inline constexpr float kHeaderBandH = 18.0f;  // section header band height
inline constexpr float kFrameLine   = 1.4f;   // button / combo outline width

// Scaled stroke width for a hierarchy base width; never thinner than 1 px.
inline float strokeWidth(float base, float sc) noexcept
{
    return juce::jmax(1.0f, base * sc);
}

// The one stroke style used for decoration paths: mitered joins keep the
// 45-degree corners sharp, butt caps keep trace ends square (see the
// header comment for why this is not changed to curved/beveled).
inline juce::PathStrokeType decorStroke(float width) noexcept
{
    return juce::PathStrokeType(width, juce::PathStrokeType::mitered,
                                juce::PathStrokeType::butt);
}

inline juce::PathStrokeType strokeType(float base, float sc) noexcept
{
    return decorStroke(strokeWidth(base, sc));
}

// ---------------------------------------------------------------------------
// Pixel snapping for axis-aligned lines.
//
// A thin line is crisp when its centre sits on a pixel centre (n + 0.5);
// a thicker line when its centre sits on a pixel boundary (integer).
// snapOdd is idempotent: a coordinate already on a pixel centre is not
// moved. (Three divergent snapOdd implementations existed across the
// plug-ins; this nearest-centre form is the canonical one.)
// ---------------------------------------------------------------------------
inline float snapOdd(float v) noexcept  { return std::round(v - 0.5f) + 0.5f; }
inline float snapEven(float v) noexcept { return std::round(v); }

// Snap parity chosen from the actual scaled width: below 1.5 px the line
// behaves as a 1 px line (pixel centre), at 1.5 px and above as a 2 px
// line (pixel boundary). Choosing from the scaled width keeps the parity
// correct at non-integer scales, where a fixed odd/even choice drifts.
inline float snapForWidth(float v, float scaledWidth) noexcept
{
    return scaledWidth < 1.5f ? snapOdd(v) : snapEven(v);
}

// Physical-pixel variant for drawing into a render-scaled image cache
// (Graphics with an AffineTransform::scale(renderScale) applied): snap
// in physical pixel space, then convert back to logical coordinates.
// renderScale is the display scale factor (e.g. from
// Component::getApproximateScaleFactorForComponent).
inline float snapForWidthScaled(float v, float scaledWidth, float renderScale) noexcept
{
    if (renderScale <= 0.0f)
        return snapForWidth(v, scaledWidth);

    const float physical = v * renderScale;
    const float physicalWidth = scaledWidth * renderScale;
    const float snapped = physicalWidth < 1.5f ? snapOdd(physical) : snapEven(physical);
    return snapped / renderScale;
}

// Centre snap for radially symmetric drawing (the knob centre): the
// centre goes on a physical pixel centre, so geometry mirrored about
// the centre (dot ticks, arcs, pointer) rasterises symmetrically even
// at non-integer display scales. This is snapForWidthScaled() with a
// 1-physical-pixel width, which selects the pixel-centre (odd) parity
// in physical space. renderScale <= 0 falls back to the logical
// snapOdd() used before physical snapping existed.
inline float snapCentreScaled(float v, float renderScale) noexcept
{
    if (!(renderScale > 0.0f))
        return snapOdd(v);

    return snapForWidthScaled(v, 1.0f / renderScale, renderScale);
}

// Suppress a negative zero in one-decimal readouts ("-0.0 dB" -> "+0.0 dB").
inline float zeroRounded(float v) noexcept { return std::abs(v) < 0.05f ? 0.0f : v; }

// ---------------------------------------------------------------------------
// Hexagons and honeycomb rosettes.
// ---------------------------------------------------------------------------

// Flat-top regular hexagon (vertex at startAngle, then every 60 degrees),
// appended to path as a closed sub-path.
inline void addHexagon(juce::Path& path, float cx, float cy, float radius,
                       float startAngle = 0.0f)
{
    for (int i = 0; i < 6; ++i)
    {
        const float a = startAngle + static_cast<float>(i) * juce::MathConstants<float>::pi / 3.0f;
        const float x = cx + std::cos(a) * radius;
        const float y = cy + std::sin(a) * radius;
        if (i == 0) path.startNewSubPath(x, y);
        else        path.lineTo(x, y);
    }
    path.closeSubPath();
}

inline juce::Path hexagonPath(float cx, float cy, float r, float startAngle = 0.0f)
{
    juce::Path hex;
    addHexagon(hex, cx, cy, r, startAngle);
    return hex;
}

inline void drawHexagon(juce::Graphics& g, float cx, float cy, float r, bool filled,
                        float strokeW = kLineMid, float startAngle = 0.0f)
{
    const auto hex = hexagonPath(cx, cy, r, startAngle);
    if (filled) g.fillPath(hex);
    else        g.strokePath(hex, decorStroke(strokeW));
}

// Centre-to-centre distance of adjacent cells in a dense honeycomb
// rosette: two flat-top hexagons of circumradius R separated by a
// gap-wide groove. d = sqrt(3) * R + gap.
inline float hexCellDistance(float radius, float gap) noexcept
{
    return std::sqrt(3.0f) * radius + gap;
}

// Centre of cell (col, row) of a dense rosette whose (0, 0) cell centre
// is origin. Columns run diagonally: each next column is shifted by
// (+0.8660254 d, +0.5 d); rows inside a column are spaced by d
// vertically. Every cell is adjacent to its vertical and diagonal
// neighbours with the same gap-wide groove.
inline juce::Point<float> hexCellCenter(juce::Point<float> origin, int col, int row,
                                        float radius, float gap) noexcept
{
    const float d = hexCellDistance(radius, gap);
    return { origin.x + static_cast<float>(col) * 0.8660254f * d,
             origin.y + (static_cast<float>(row) + 0.5f * static_cast<float>(col)) * d };
}

// Dense 7-cell rosette: one centre cell plus six neighbours on the exact
// hex lattice. The same hexagons are added to the fill path and the
// outline path.
inline void addRosette7(juce::Path& fillPath, juce::Path& strokePath,
                        float cx, float cy, float radius, float gap)
{
    const float d = hexCellDistance(radius, gap);
    const float dx = d * 0.8660254f;
    const float dy = d * 0.5f;
    const float offsets[7][2] = {
        { 0.0f, 0.0f }, { 0.0f, -d }, { 0.0f, d },
        { dx, -dy }, { dx, dy }, { -dx, -dy }, { -dx, dy }
    };
    for (const auto& o : offsets)
    {
        addHexagon(fillPath, cx + o[0], cy + o[1], radius);
        addHexagon(strokePath, cx + o[0], cy + o[1], radius);
    }
}

// One cell of a close-packed honeycomb rosette: solid fill, an outline,
// and an optional inner second frame (double frame). innerGap and
// innerW are scaled values supplied by the caller (innerGap is the
// radial inset of the inner frame, typically 3.0f * sc; innerW is its
// stroke width, typically kLineSub * sc). Rosette cells should be
// drawn through drawHoneycombCellStandard() below so the colour policy
// stays identical across plug-ins; this raw form remains for cells
// that genuinely need other colours.
inline void drawHoneycombCell(juce::Graphics& g, float cx, float cy, float r,
                              juce::Colour fill, juce::Colour outline, float outlineW,
                              bool doubleFrame = false, juce::Colour innerOutline = {},
                              float innerGap = 3.0f, float innerW = kLineSub)
{
    const auto hex = hexagonPath(cx, cy, r);
    g.setColour(fill);
    g.fillPath(hex);
    g.setColour(outline);
    g.strokePath(hex, decorStroke(outlineW));
    if (doubleFrame && r > innerGap + 1.0f)
    {
        g.setColour(innerOutline);
        g.strokePath(hexagonPath(cx, cy, r - innerGap), decorStroke(innerW));
    }
}

// Standard rosette cell colours (shared policy, no dark fills):
// accent cells are filled subDecor, every other cell is filled
// textInverted (white); the outline is textInverted and the inner
// second frame is mainAccent in both cases. Callers only choose which
// cells are accent cells and supply the scaled widths.
inline void drawHoneycombCellStandard(juce::Graphics& g, float cx, float cy, float r,
                                      bool accentCell, float outlineW,
                                      float innerGap = 3.0f, float innerW = kLineSub)
{
    drawHoneycombCell(g, cx, cy, r,
                      accentCell ? kPalette.subDecor : kPalette.textInverted,
                      kPalette.textInverted, outlineW,
                      true, kPalette.mainAccent, innerGap, innerW);
}

// ---------------------------------------------------------------------------
// Polylines and parallel 45-degree traces.
// ---------------------------------------------------------------------------

// One continuous polyline (no repeated drawLine calls), mitered corners.
inline void strokePolyline(juce::Graphics& g, std::initializer_list<juce::Point<float>> pts,
                           juce::Colour colour, float width)
{
    juce::Path path;
    bool first = true;
    for (const auto& pt : pts)
    {
        if (first) { path.startNewSubPath(pt); first = false; }
        else       path.lineTo(pt);
    }
    g.setColour(colour);
    g.strokePath(path, decorStroke(width));
}

// Offset copy of a polyline (points in order), shifted by dist along the
// left-hand normal of travel direction. Miter joins keep the
// perpendicular spacing exact through 45-degree bends (the miter factor
// is 1/cos(half bend angle), which is where tan(22.5 deg) enters for a
// 45-degree bend). Used to build the second line of a double parallel
// trace.
inline void addOffsetPolyline(juce::Path& path, const juce::Point<float>* points,
                              int numPoints, float dist)
{
    if (numPoints < 2)
        return;

    auto normalOf = [](juce::Point<float> a, juce::Point<float> b) {
        const auto d = b - a;
        const float len = std::max(1.0e-6f, d.getDistanceFromOrigin());
        return juce::Point<float>(-d.y / len, d.x / len); // left-hand normal
    };

    for (int i = 0; i < numPoints; ++i)
    {
        juce::Point<float> offset;
        if (i == 0)
        {
            offset = normalOf(points[0], points[1]) * dist;
        }
        else if (i == numPoints - 1)
        {
            offset = normalOf(points[numPoints - 2], points[numPoints - 1]) * dist;
        }
        else
        {
            const auto n1 = normalOf(points[i - 1], points[i]);
            const auto n2 = normalOf(points[i], points[i + 1]);
            const auto miter = n1 + n2;
            const float denom = std::max(0.2f, miter.x * n1.x + miter.y * n1.y);
            offset = miter * (dist / denom);
        }

        const auto p = points[i] + offset;
        if (i == 0)
            path.startNewSubPath(p);
        else
            path.lineTo(p);
    }
}

// One line of a parallel 45-degree bracket frame (horizontal run,
// 45-degree bend, horizontal run, 45-degree bend, horizontal run).
// off is the perpendicular spacing from the reference line; bend
// vertices shift by kTan22_5 * off so the spacing stays exact on the
// diagonal runs. downward selects the offset direction (bottom frame
// offsets down, top frame offsets up). The horizontal runs are snapped
// with snapForWidth() using scaledWidth (the stroke width this path
// will be drawn with, scale included); yOuter and yInner shift by the
// same snap delta so the 45-degree runs keep dx == dy.
inline void addBracket(juce::Path& path, float x0, float x1,
                       float bendL0, float bendL1, float bendR0, float bendR1,
                       float yOuter, float yInner, float off,
                       bool downward, float scaledWidth)
{
    const float s = downward ? 1.0f : -1.0f;
    const float yO = yOuter + s * off;
    const float snapped = snapForWidth(yO, scaledWidth);
    const float delta = snapped - yO;
    const float shift = kTan22_5 * off;
    path.startNewSubPath(x0, snapped);
    path.lineTo(bendL0 + shift, snapped);
    path.lineTo(bendL1 + shift, yInner + s * off + delta);
    path.lineTo(bendR0 - shift, yInner + s * off + delta);
    path.lineTo(bendR1 - shift, snapped);
    path.lineTo(x1, snapped);
}

// ---------------------------------------------------------------------------
// Chamfered rectangles (Y2K header shape and circuit frames).
// ---------------------------------------------------------------------------

// Chamfered rectangle outline (top-right corner cut at 45 degrees)
// appended as a closed sub-path. Used for the outer line of a parallel
// circuit frame.
inline void addChamferedRectOutline(juce::Path& path, float x, float y,
                                    float w, float h, float chamfer)
{
    path.startNewSubPath(x, y);
    path.lineTo(x + w - chamfer, y);
    path.lineTo(x + w, y + chamfer);
    path.lineTo(x + w, y + h);
    path.lineTo(x, y + h);
    path.closeSubPath();
}

// Inner line of a chamfered-rectangle parallel frame, offset inward by
// off (perpendicular distance). The chamfer shrinks by
// off * (1 - tan(22.5 deg)) so the 45-degree segment keeps the exact
// same spacing as the straight segments.
inline void addChamferedRectInnerOutline(juce::Path& path, float x, float y,
                                         float w, float h, float chamfer, float off)
{
    const float innerChamfer = chamfer - off * (1.0f - kTan22_5);
    addChamferedRectOutline(path, x + off, y + off, w - 2.0f * off, h - 2.0f * off,
                            std::max(0.0f, innerChamfer));
}

inline juce::Path chamferedRectPath(juce::Rectangle<float> rect, float chamfer)
{
    juce::Path p;
    addChamferedRectOutline(p, rect.getX(), rect.getY(),
                            rect.getWidth(), rect.getHeight(), chamfer);
    return p;
}

// Filled chamfered rectangle (section header band). The caller sets the
// colour first.
inline void drawChamferedRect(juce::Graphics& g, juce::Rectangle<float> rect, float chamfer)
{
    g.fillPath(chamferedRectPath(rect, chamfer));
}

// Chamfered rectangle with all four corners cut at 45 degrees, as a
// closed sub-path (circuit frame). The rect edges are the stroke
// centreline; snap them with snapForWidth() before calling, per stroke
// width.
inline void addChamferedFrame(juce::Path& path, juce::Rectangle<float> rect, float chamfer)
{
    const float x = rect.getX(), y = rect.getY();
    const float r = rect.getRight(), b = rect.getBottom();
    const float c = juce::jmin(chamfer, juce::jmin(rect.getWidth(), rect.getHeight()) * 0.5f);
    path.startNewSubPath(x + c, y);
    path.lineTo(r - c, y);
    path.lineTo(r, y + c);
    path.lineTo(r, b - c);
    path.lineTo(r - c, b);
    path.lineTo(x + c, b);
    path.lineTo(x, b - c);
    path.lineTo(x, y + c);
    path.closeSubPath();
}

// Chamfer for a frame parallel-offset inward by off from a frame with
// chamfer chamfer: the offset chamfer edge meets the offset top/side
// edges kTan22_5 * off before the outer chamfer endpoints, which works
// out to chamfer - (2 - sqrt(2)) * off.
inline float offsetChamfer(float chamfer, float off) noexcept
{
    return juce::jmax(0.0f, chamfer - (2.0f - std::sqrt(2.0f)) * off);
}

// ---------------------------------------------------------------------------
// Corner gussets and vias.
// ---------------------------------------------------------------------------

// Corner gusset: right triangle with a 45-degree hypotenuse in the
// pocket outside a chamfered corner, appended as a closed sub-path.
// (x, y) is the right-angle corner; sx/sy give the leg directions
// (+1 / -1); leg is the leg length. With doubleFrame, a second similar
// triangle is appended whose hypotenuse sits innerOffset (perpendicular
// distance, scaled) inside the outer one: its corner shifts by
// innerOffset along both legs and its leg shrinks by
// innerOffset * (1 + sqrt(2)).
inline void addCornerGusset(juce::Path& path, float x, float y, float sx, float sy,
                            float leg, bool doubleFrame = false, float innerOffset = 3.0f)
{
    path.startNewSubPath(x, y);
    path.lineTo(x + sx * leg, y);
    path.lineTo(x, y + sy * leg);
    path.closeSubPath();

    if (doubleFrame)
    {
        const float innerLeg = leg - innerOffset * (1.0f + std::sqrt(2.0f));
        if (innerLeg > 1.0f)
        {
            path.startNewSubPath(x + sx * innerOffset, y + sy * innerOffset);
            path.lineTo(x + sx * (innerOffset + innerLeg), y + sy * innerOffset);
            path.lineTo(x + sx * innerOffset, y + sy * (innerOffset + innerLeg));
            path.closeSubPath();
        }
    }
}

// Drawn form of the corner gusset. innerW is the inner triangle's stroke
// width (scaled; typically kLineSub * sc).
inline void drawCornerGusset(juce::Graphics& g, juce::Point<float> corner, float leg,
                             float dirX, float dirY, juce::Colour colour, float width,
                             bool doubleFrame = false, float innerOffset = 3.0f,
                             float innerW = kLineSub)
{
    juce::Path outer;
    addCornerGusset(outer, corner.x, corner.y, dirX, dirY, leg);
    g.setColour(colour);
    g.strokePath(outer, decorStroke(width));

    if (doubleFrame)
    {
        const float innerLeg = leg - innerOffset * (1.0f + std::sqrt(2.0f));
        if (innerLeg > 1.0f)
        {
            juce::Path inner;
            addCornerGusset(inner, corner.x + innerOffset * dirX,
                            corner.y + innerOffset * dirY, dirX, dirY, innerLeg);
            g.strokePath(inner, decorStroke(innerW));
        }
    }
}

// Small filled via (circular land).
inline void drawVia(juce::Graphics& g, float cx, float cy, float diameter, juce::Colour colour)
{
    g.setColour(colour);
    g.fillEllipse(cx - diameter * 0.5f, cy - diameter * 0.5f, diameter, diameter);
}

inline void addViaToPath(juce::Path& path, float cx, float cy, float dia)
{
    path.addEllipse(cx - dia * 0.5f, cy - dia * 0.5f, dia, dia);
}

// Centre Y of fade via i (0 = first) in a vertical column.
inline float fadeViaCentreY(float firstCy, int i, float spacing, float sc) noexcept
{
    return firstCy + static_cast<float>(i) * spacing * sc;
}

// Stepped fade via array: 4 ring vias in a vertical column, outer
// diameter kViaOuter, alpha stepping down kViaAlphas from the first
// via. spacing is the centre spacing in base pixels (10 or 11 in the
// current plug-ins); firstCy is the centre of the first via. Drawn
// directly because each via has its own alpha.
inline void drawFadeVias(juce::Graphics& g, float cx, float firstCy, float spacing,
                         float sc, juce::Colour colour)
{
    const float radius = kViaOuter * 0.5f * sc;
    for (int i = 0; i < 4; ++i)
    {
        const float cy = fadeViaCentreY(firstCy, i, spacing, sc);
        g.setColour(colour.withAlpha(kViaAlphas[static_cast<size_t>(i)]));
        g.drawEllipse(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f,
                      strokeWidth(kLineMid, sc));
    }
}

// ---------------------------------------------------------------------------
// Capsule heading badge.
// ---------------------------------------------------------------------------

inline juce::Path capsuleBadgePath(juce::Rectangle<float> bounds)
{
    juce::Path p;
    p.addRoundedRectangle(bounds, bounds.getHeight() * 0.5f);
    return p;
}

// Capsule heading badge: filled pill with inverted text. The font is
// supplied by the caller (typefaces stay in each plug-in).
inline void drawCapsuleBadge(juce::Graphics& g, juce::Rectangle<float> bounds,
                             juce::Colour fill, juce::Colour textColour,
                             const juce::String& text, const juce::Font& font, float textInset)
{
    g.setColour(fill);
    g.fillPath(capsuleBadgePath(bounds));
    g.setColour(textColour);
    g.setFont(font);
    g.drawText(text, bounds.withTrimmedLeft(textInset), juce::Justification::centredLeft);
}

// ---------------------------------------------------------------------------
// Rotary knob drawing.
//
// One canonical knob for all five plug-ins: 9 outer dot ticks, a
// butt-capped track/value arc, an opaque centre cap with a pivot dot
// and a straight pointer. All small dimensions scale with unit, derived
// from the limiting knob dimension (reference knob: 44 px square), so
// the proportions hold at any editor size and in non-square cells.
//
// The sweep is fixed at 270 degrees (kKnobStartAngle..kKnobEndAngle);
// each plug-in's sliders must use the same range via
// setRotaryParameters(kKnobStartAngle, kKnobEndAngle, true) so the
// host-reported position matches the drawn angle. The value text box
// is not drawn here; it stays with each plug-in's editor.
// ---------------------------------------------------------------------------
inline constexpr float kKnobStartAngle = juce::MathConstants<float>::pi * 1.25f;
inline constexpr float kKnobEndAngle   = juce::MathConstants<float>::pi * 2.75f;

inline constexpr float kKnobUnitDivisor     = 44.0f; // unit = min(w, h) / 44
inline constexpr float kKnobArcRadiusFactor = 0.36f; // arc radius = min(w, h) * 0.36
inline constexpr int   kKnobDotCount        = 9;
inline constexpr float kKnobDotRadius       = 1.5f;  // x unit
inline constexpr float kKnobDotRingOffset   = 4.8f;  // dot ring = r + 4.8 * unit ...
inline constexpr float kKnobDotRingMargin   = 2.5f;  // ... capped at min * 0.5 - 2.5 * unit
inline constexpr float kKnobArcWidth        = 2.8f;  // x unit
inline constexpr float kKnobInnerInset      = 3.6f;  // inner radius = r - 3.6 * unit
inline constexpr float kKnobInnerRingWidth  = 1.5f;  // x unit
inline constexpr float kKnobCentreDotRadius = 1.8f;  // x unit
inline constexpr float kKnobPointerWidth    = 1.6f;  // x unit
inline constexpr float kKnobPointerInset    = 1.5f;  // pointer ends at ir - 1.5 * unit
// Dot lit tolerance, split by unit (review 4.4-(c)): the unipolar
// comparison is in radians, the bipolar comparison in normalised
// position (0..1). Both keep the former shared value 0.01f, so the
// lit boundaries are unchanged; only the unit mix is removed.
inline constexpr float kKnobLitThresholdRad = 0.01f; // radians (unipolar)
inline constexpr float kKnobLitThresholdPos = 0.01f; // normalised position (bipolar)
inline constexpr float kKnobArcThreshold    = 0.005f; // min |pos - origin| to draw the value arc
// Bipolar centre marker: a radial tick at the bipolarCenter angle,
// running from just outside the arc (arc radius + 1.8 * unit; the arc
// outer edge is at +1.4 * unit) to just beyond the dot ring (dot ring
// radius + 2.6 * unit; the dots end at +1.5 * unit). A tick is used
// instead of an enlarged dot because bipolarCenter need not sit on
// the 9-dot grid (e.g. 0.667): the tick marks the exact angle without
// overlapping the neighbouring dot or reading as a lit dot.
inline constexpr float kKnobBipolarMarkerInnerOffset = 1.8f; // x unit, from arc radius
inline constexpr float kKnobBipolarMarkerOuterOffset = 2.6f; // x unit, beyond dot ring
inline constexpr float kKnobBipolarMarkerWidth       = 1.8f; // x unit

// Draws the knob inside bounds. sliderPosProportional is the normalised
// value (0..1). isMouseOver / isMouseDown drive the centre-cap accent
// (pass Slider::isMouseOverOrDragging() split, or isMouseOver() /
// isMouseButtonDown()). For bipolar knobs the dots and value arc light
// from bipolarCenter (normalised position of the zero value, default
// 0.5) instead of the left end, and a tick marks the bipolarCenter
// angle as the zero reference. renderScale is the display scale
// factor the graphics will be rasterised at (e.g. from
// Component::getApproximateScaleFactorForComponent, clamped the same
// way the caller clamps it elsewhere); the centre is snapped to a
// physical pixel centre at that scale so the dot ring, arcs and
// pointer stay symmetric about the physical centre. The default 0
// keeps the former logical snapOdd() centre, so callers that do not
// pass a scale yet draw exactly as before.
inline void drawKnob(juce::Graphics& g, juce::Rectangle<float> bounds,
                     float sliderPosProportional, bool isMouseOver, bool isMouseDown,
                     bool enabled = true, bool bipolar = false, float bipolarCenter = 0.5f,
                     float renderScale = 0.0f)
{
    const auto& p = kPalette;
    const float w = bounds.getWidth();
    const float h = bounds.getHeight();
    const float minDim = std::min(w, h);

    // Snap the centre to a pixel centre on both axes so the arcs and
    // dot ring rasterise symmetrically instead of straddling pixels.
    // With a render scale the snap happens in physical pixel space
    // (snapCentreScaled); without one it is the logical snapOdd().
    // Every radial element below is positioned from (cx, cy), so the
    // dot ring and pointer inherit the physical centre symmetry.
    const float cx = snapCentreScaled(bounds.getCentreX(), renderScale);
    const float cy = snapCentreScaled(bounds.getCentreY(), renderScale);

    const float r = minDim * kKnobArcRadiusFactor;
    const float unit = minDim / kKnobUnitDivisor;
    const float dotR = std::min(r + kKnobDotRingOffset * unit,
                                minDim * 0.5f - kKnobDotRingMargin * unit);
    const float dotRad = kKnobDotRadius * unit;

    const float sweep = kKnobEndAngle - kKnobStartAngle;
    const float ang = kKnobStartAngle + sliderPosProportional * sweep;
    const float center = juce::jlimit(0.0f, 1.0f, bipolarCenter);
    const float midAngle = kKnobStartAngle + center * sweep;

    // 9 dot ticks around the arc.
    for (int i = 0; i < kKnobDotCount; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(kKnobDotCount - 1);
        const float dotAngle = kKnobStartAngle + t * sweep;
        const float dx = cx + std::sin(dotAngle) * dotR;
        const float dy = cy - std::cos(dotAngle) * dotR;

        bool reached = false;
        if (bipolar)
        {
            const float lo = std::min(center, sliderPosProportional) - kKnobLitThresholdPos;
            const float hi = std::max(center, sliderPosProportional) + kKnobLitThresholdPos;
            reached = (t >= lo && t <= hi);
        }
        else
        {
            reached = dotAngle <= ang + kKnobLitThresholdRad;
        }

        g.setColour(enabled && reached ? p.mainAccent : p.borderLine);
        g.fillEllipse(dx - dotRad, dy - dotRad, dotRad * 2.0f, dotRad * 2.0f);
    }

    // Track arc, then the value arc over it. When disabled the value
    // arc is drawn in borderLine, i.e. invisible against the track.
    juce::Path bgArc;
    bgArc.addCentredArc(cx, cy, r, r, 0.0f, kKnobStartAngle, kKnobEndAngle, true);
    g.setColour(p.borderLine);
    g.strokePath(bgArc, decorStroke(kKnobArcWidth * unit));

    const float arcOrigin = bipolar ? center : 0.0f;
    if (std::abs(sliderPosProportional - arcOrigin) > kKnobArcThreshold)
    {
        juce::Path valArc;
        const float fromAngle = bipolar ? std::min(midAngle, ang) : kKnobStartAngle;
        const float toAngle   = bipolar ? std::max(midAngle, ang) : ang;
        valArc.addCentredArc(cx, cy, r, r, 0.0f, fromAngle, toAngle, true);
        g.setColour(enabled ? p.mainAccent : p.borderLine);
        g.strokePath(valArc, decorStroke(kKnobArcWidth * unit));
    }

    // Bipolar centre marker: a radial tick at the bipolarCenter angle
    // (midAngle), drawn over the dot ring so the zero position stays
    // readable at any value. textMain keeps it distinct from lit
    // (mainAccent) and unlit (borderLine) dots; the lit logic above
    // is unchanged. Drawn as a one-segment path so it gets the same
    // butt caps as the arcs.
    if (bipolar)
    {
        const float sinMid = std::sin(midAngle);
        const float cosMid = std::cos(midAngle);
        const float rIn  = r + kKnobBipolarMarkerInnerOffset * unit;
        // Cap the marker tip at the draw bounds (review 2.5): without
        // the cap, rOut = dotR + 2.6 * unit = 22.1 px on a 44 px knob
        // overruns the 22.0 px boundary radius by 0.1 px (visible only
        // at 125% display scale, where the snapped centre sits at
        // exactly 22.0). The stroke is butt-capped, so ending the
        // centreline at the boundary keeps the tip inside.
        const float rOut = std::min(dotR + kKnobBipolarMarkerOuterOffset * unit,
                                    minDim * 0.5f);
        juce::Path marker;
        marker.startNewSubPath(cx + sinMid * rIn, cy - cosMid * rIn);
        marker.lineTo(cx + sinMid * rOut, cy - cosMid * rOut);
        g.setColour(enabled ? p.textMain : p.borderLine);
        g.strokePath(marker, decorStroke(kKnobBipolarMarkerWidth * unit));
    }

    // Opaque centre cap with pivot dot and pointer.
    const float ir = r - kKnobInnerInset * unit;
    g.setColour(p.baseBg);
    g.fillEllipse(cx - ir, cy - ir, ir * 2.0f, ir * 2.0f);
    g.setColour(enabled ? ((isMouseOver || isMouseDown) ? p.mainAccent : p.textMain)
                        : p.borderLine);
    g.drawEllipse(cx - ir, cy - ir, ir * 2.0f, ir * 2.0f, kKnobInnerRingWidth * unit);
    g.fillEllipse(cx - kKnobCentreDotRadius * unit, cy - kKnobCentreDotRadius * unit,
                  kKnobCentreDotRadius * 2.0f * unit, kKnobCentreDotRadius * 2.0f * unit);

    const float px = cx + std::sin(ang) * (ir - kKnobPointerInset * unit);
    const float py = cy - std::cos(ang) * (ir - kKnobPointerInset * unit);
    g.drawLine(cx, cy, px, py, kKnobPointerWidth * unit);
}

} // namespace sd::ui
