#include "Display.h"
#include "PixelLines.h"

namespace stcomp
{

using pixels::clamp01;

namespace
{
    void setParam (StCompProcessor& p, const juce::String& id, float plain)
    {
        auto& prm = p.param (id);
        prm.setValueNotifyingHost (prm.convertTo0to1 (plain));
    }

    void gesture (StCompProcessor& p, const juce::String& id, bool begin)
    {
        if (begin) p.param (id).beginChangeGesture(); else p.param (id).endChangeGesture();
    }

    /** A step of the undo history begins, after what was typed and turned before it. gesture::nameStep ends it. */
    void newStep (StCompProcessor& p)
    {
        st::WheelTurn::endAny();
        st::ValueEntry::closeAny();
        p.undoManager.takeValues();
        p.undoManager.beginNewTransaction();
    }

    /** Types the value of a handle in a field over `area`. */
    void typeValue (st::ValueEntry& entry, juce::Component& over, juce::Rectangle<float> area, StCompProcessor& proc, juce::RangedAudioParameter& p)
    {
        entry.open (over, area.toNearestInt(), p.getCurrentValueAsText(), [&proc, &p] (const juce::String& text)
        {
            if (const auto v = st::params::readValue (p, text)) proc.change (p.paramID, p.convertFrom0to1 (*v));
        });
    }

    float raw (const StCompProcessor& p, const juce::String& id) { return p.apvts.getRawParameterValue (id)->load(); }

    /** Warm white a little lighter: lines and names on the dark display. */
    juce::Colour accentInk (float white) { return st::Theme::get().accent.interpolatedWith (juce::Colours::white, white); }

    /** Pill handle: dark, outlined and faintly filled in warm white, with a light dash. `lit` 0..1 = pointed at or dragged. */
    void paintPill (juce::Graphics& g, juce::Rectangle<float> r, float lit, float presence = 1.0f)
    {
        const auto& t = st::Theme::get();
        const float rad = r.getHeight() * 0.5f;
        st::paint::softShadow (g, r.translated (0.0f, 2.0f), rad, 5.0f, 0.5f);
        g.setColour (t.bg1.interpolatedWith (t.bg2, 0.6f));
        g.fillRoundedRectangle (r, rad);
        g.setColour (t.accent.withAlpha ((0.24f + 0.14f * lit) * presence));
        g.fillRoundedRectangle (r, rad);
        g.setColour (accentInk (0.4f * lit).withMultipliedAlpha (presence));
        g.drawRoundedRectangle (r, rad, 1.45f);
        g.setColour (t.curve.withMultipliedAlpha (presence));
        g.fillRoundedRectangle (juce::Rectangle<float> (r.getWidth() * 0.36f, 1.6f).withCentre (r.getCentre()), 0.8f);
    }
}

//==============================================================================
namespace
{
    // The drawing, in design px from the component's top left (it starts right under the header).
    constexpr float liveX = 910.4f;                              // the live edge
    constexpr float plotTop = 17.8f, plotHeight = 426.24f;         // 0 dB, and the height of the whole dB range
    constexpr float threadFloorY = 501.0f;
    constexpr float levelFadeFrom = 366.5f, levelFadeTo = 508.8f;
    constexpr float bodyTopY = 60.8f, bodyBottomY = 468.8f;
    constexpr float gainFillDepth = 109.0f;
    constexpr float leftFadePx = 77.4f, rightFadePx = 27.2f;
    constexpr float lineUnit = 0.8f;
    constexpr float scaleRight = 942.4f;                         // the dB numbers end here
    constexpr float pillFromEdge = 59.2f, pillWidth = 48.0f, pillHeight = 17.6f, valueBelowPill = 20.0f;
    constexpr float chipX = 17.6f, chipY = 24.2f, chipHeight = 24.0f;
}

LevelDisplay::LevelDisplay (StCompProcessor& p) : proc (p), slot (p.getSelectedSlot())
{
    listenToHistory();
    setTooltip (juce::String ("Level history: input (soft body), output (line) and gain reduction (purple; upward gain in blue). Drag the threshold line, double-click it to type a value, ")
                + st::platform::kCmdKey + "-click to reset.");
    shownThreshold = raw (proc, id (ids::threshold));
    upward = proc.isUpward (slot);
}

void LevelDisplay::setSlot (int newSlot)
{
    slot = newSlot;
    hoverLine = hoverChip = false;
}

/** All the histories are written in step: going to another one changes the levels, not the place in time. */
void LevelDisplay::listenToHistory()
{
    const auto* now = &proc.getHistory (slot);
    if (now == heard) return;
    heard = now;
    reader = std::make_unique<st::HistoryReader> (*now, 4096, 260.0f);      // (the old one goes after that: the raster tells them by their address)
}

void LevelDisplay::tick (double dt)
{
    listenToHistory();
    reader->update();
    scroll.update (dt, reader->end(), reader->getFrameRate());

    lineLit.setTarget (hoverLine || dragging ? 1.0f : 0.0f);
    chipLit.setTarget (hoverChip ? 1.0f : 0.0f);
    bool line = lineLit.tick (dt, 18.0f), top = chipLit.tick (dt, 18.0f);

    const float threshold = raw (proc, id (ids::threshold));
    const int styleNow = proc.getStyle (slot);
    line |= ! juce::exactlyEqual (threshold, shownThreshold);
    top |= styleNow != shownStyle || slotInChip() != chipSlot;

    // One area for everything: several small ones cost more to paint than the one around them.
    auto changed = line ? thresholdArea() : juce::Rectangle<int>();
    shownThreshold = threshold;
    shownStyle = styleNow;
    upward = proc.isUpward (slot);
    if (line) changed = changed.getUnion (thresholdArea());
    if (top) changed = changed.getUnion (getLocalBounds().withHeight ((int) std::ceil (chipY + chipHeight) + 2).withWidth ((int) liveX));
    if (updateRaster())      // (a history without levels scrolls, but nothing is seen of that)
    {
        ++pictures;
        changed = changed.getUnion (raster.getChangedArea());
    }
    if (! changed.isEmpty()) repaint (changed);
}

/** The line, its handle and value at the threshold that is shown. */
juce::Rectangle<int> LevelDisplay::thresholdArea() const
{
    const int y = juce::roundToInt (dbToY (shownThreshold));
    return { 0, y - 20, (int) std::ceil (liveX) + 1, 52 };
}

juce::Rectangle<float> LevelDisplay::getPlot() const { return { 0.0f, plotTop, liveX, plotHeight }; }

float LevelDisplay::dbToY (float db) const
{
    return plotTop + plotHeight * juce::jlimit (0.0f, 1.0f, -db / rangeDb);
}

juce::Rectangle<float> LevelDisplay::handleBounds() const { return handleAt (raw (proc, id (ids::threshold))); }

juce::Rectangle<float> LevelDisplay::handleAt (float db) const
{
    return juce::Rectangle<float> (pillWidth, pillHeight).withCentre ({ liveX - pillFromEdge, dbToY (db) });
}

bool LevelDisplay::overThreshold (juce::Point<float> p) const
{
    if (overHandle (p)) return true;
    return getPlot().expanded (0.0f, 5.0f).contains (p) && std::abs (p.y - dbToY (raw (proc, id (ids::threshold)))) < 5.0f && ! chip.expanded (4.0f).contains (p);
}

bool LevelDisplay::updateRaster()
{
    HistoryRaster::Layout l;
    l.area = getLocalBounds().toFloat().withWidth (liveX);
    l.zeroY = plotTop;
    l.pxPerDb = plotHeight / rangeDb;
    l.threadFloor = threadFloorY;
    l.fadeFrom = levelFadeFrom;
    l.fadeTo = levelFadeTo;
    l.bodyTop = bodyTopY;
    l.bodyBottom = bodyBottomY;
    l.gainDepth = gainFillDepth;
    l.leftFade = leftFadePx;
    l.rightFade = rightFadePx;
    l.unit = lineUnit;
    l.columnPx = 3.0f;
    l.gridStepDb = gridStep();
    l.rangeDb = rangeDb;
    l.gain = upward ? style::upColour() : style::grColour();
    return raster.set (*reader, scroll.getPosition(), juce::jmax (0.05, (double) seconds * reader->getFrameRate() / (double) liveX), l);
}

void LevelDisplay::paintScene (juce::Graphics& g)
{
    updateRaster();
    raster.drawSoft (g, *this);
}

void LevelDisplay::paint (juce::Graphics& g)
{
    updateRaster();
    raster.draw (g, *this);

    const auto clip = g.getClipBounds();
    const juce::Rectangle<int> scaleArea ((int) liveX, 0, (int) std::ceil (scaleRight - liveX) + 1, getHeight());
    if (clip.intersects (scaleArea)) stillScale.draw (g, *this, scaleArea, { rangeDb }, [this] (juce::Graphics& p) { paintScale (p); });

    if (const auto area = thresholdArea(); clip.intersects (area))
        stillThreshold.draw (g, *this, area, { shownThreshold, rangeDb, lineLit.current }, [this] (juce::Graphics& p) { paintThreshold (p); });

    layoutChip();
    if (const auto area = chip.expanded (1.0f).getSmallestIntegerContainer(); clip.intersects (area))
        stillChip.draw (g, *this, area, { (float) chipStyle, (float) chipSlot, chipLit.current }, [this] (juce::Graphics& p) { paintChip (p); });
}

/** The dB scale beside the live edge. */
void LevelDisplay::paintScale (juce::Graphics& g)
{
    g.setFont (st::fonts::medium (11.6f));
    g.setColour (st::Theme::get().textFaint);
    for (float db = -gridStep(); db > -rangeDb + 0.1f; db -= gridStep())
        g.drawText (juce::String ((int) db), juce::Rectangle<float> (liveX, dbToY (db) - 8.0f, scaleRight - liveX, 16.0f), juce::Justification::centredRight, false);
}

void LevelDisplay::paintThreshold (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const float th = shownThreshold, y = dbToY (th), lit = lineLit.current;

    const auto ink = accentInk (0.25f).withAlpha (0.75f + 0.25f * lit);
    juce::ColourGradient fade (ink.withAlpha (0.0f), 0.0f, 0.0f, ink.withAlpha (0.0f), liveX, 0.0f, false);
    fade.addColour (leftFadePx / liveX, ink);
    fade.addColour (1.0 - rightFadePx / liveX, ink);
    g.setGradientFill (fade);
    g.fillRect (juce::Rectangle<float> (0.0f, y - 0.6f - 0.15f * lit, liveX, 1.2f + 0.3f * lit));

    const auto pill = handleAt (th);
    paintPill (g, pill, lit);

    const auto text = st::params::formatDb (th);
    if (text != valueText)
    {
        valueText = text;
        juce::GlyphArrangement glyphs;
        glyphs.addLineOfText (st::fonts::semibold (12.1f), text, 0.0f, 0.0f);
        valueGlyphs.clear();
        glyphs.createPath (valueGlyphs);
        const auto b = glyphs.getBoundingBox (0, -1, true);
        valueGlyphs.applyTransform (juce::AffineTransform::translation (-b.getCentreX(), 4.2f));
        valueEdge.clear();
        juce::PathStrokeType (3.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded).createStrokedPath (valueEdge, valueGlyphs);
    }
    const auto place = juce::AffineTransform::translation (pill.getCentreX(), pill.getCentreY() + valueBelowPill);
    g.setColour (t.bg1);
    g.fillPath (valueEdge, place);
    g.setColour (t.silkInk.interpolatedWith (juce::Colours::white, 0.6f * lit));
    g.fillPath (valueGlyphs, place);
}

namespace
{
    constexpr float chipPad = 11.2f, chipArrow = 7.2f;
    juce::Font chipNameFont()  { return st::fonts::semibold (14.0f); }
    juce::Font chipAboutFont() { return st::fonts::medium (12.6f); }
}

/** The chip is as wide as the style's name and character, and the compressor's number before them. */
void LevelDisplay::layoutChip()
{
    const int styleNow = proc.getStyle (slot);
    if (styleNow == chipStyle && slotInChip() == chipSlot) return;
    chipStyle = styleNow;
    chipSlot = slotInChip();
    const auto& info = getStyleInfo (styleNow);
    chipSlotWidth = chipSlot < 0 ? 0.0f : st::fonts::stringWidth (chipAboutFont(), slotName (chipSlot)) + 9.0f;
    chipNameWidth = st::fonts::stringWidth (chipNameFont(), info.name);
    chipAboutWidth = st::fonts::stringWidth (chipAboutFont(), info.character);
    chip = { chipX, chipY, chipPad + chipSlotWidth + chipNameWidth + 6.0f + chipArrow + 8.4f + chipAboutWidth + chipPad, chipHeight };
}

void LevelDisplay::paintChip (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const auto& info = getStyleInfo (chipStyle);
    const juce::String name (info.name), about (info.character);
    constexpr float pad = chipPad, arrow = chipArrow;
    const float nameX = chipX + pad + chipSlotWidth, nameW = chipNameWidth, aboutW = chipAboutWidth;
    const float arrowX = nameX + nameW + 6.0f, aboutX = arrowX + arrow + 8.4f;

    g.setColour (t.bg1.withAlpha (0.86f + 0.08f * chipLit));
    g.fillRoundedRectangle (chip, 8.0f);
    g.setColour (juce::Colours::white.withAlpha (0.09f).interpolatedWith (t.accent.withAlpha (0.5f), chipLit));
    g.drawRoundedRectangle (chip.reduced (0.4f), 7.6f, 0.8f);
    if (chipSlot >= 0)
    {
        g.setFont (chipAboutFont());
        g.setColour (t.silkInkQuiet);
        g.drawText (slotName (chipSlot), chip.withX (chipX + pad).withWidth (chipSlotWidth), juce::Justification::centredLeft, false);
    }
    g.setFont (chipNameFont());
    g.setColour (accentInk (0.2f));
    g.drawText (name, chip.withX (nameX).withWidth (nameW + 4.0f), juce::Justification::centredLeft, false);
    st::paint::menuArrow (g, { arrowX + arrow * 0.5f, chip.getCentreY() }, accentInk (0.2f), arrow);
    g.setFont (chipAboutFont());
    g.setColour (t.silkInkQuiet);
    g.drawText (about, chip.withX (aboutX).withWidth (aboutW + 4.0f), juce::Justification::centredLeft, false);
}

void LevelDisplay::showStyleMenu()
{
    auto m = buildStyleMenu (proc.getStyle (slot));
    st::showMenu (m, this, [this, of = slot] (int item)
    {
        if (item <= 0) return;
        proc.setStyle (of, item - 1);
        repaint();
    });
}

void LevelDisplay::mouseMove (const juce::MouseEvent& e)
{
    const bool line = overThreshold (e.position), c = chip.contains (e.position);
    hoverLine = line;   // tick() eases to it
    hoverChip = c;
    setMouseCursor (line ? juce::MouseCursor::UpDownResizeCursor : (c ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor));
}

void LevelDisplay::mouseExit (const juce::MouseEvent&)
{
    hoverLine = hoverChip = false;
}

void LevelDisplay::mouseDown (const juce::MouseEvent& e)
{
    if (chip.contains (e.position)) { showStyleMenu(); return; }
    if (! overThreshold (e.position)) return;
    auto& p = proc.param (id (ids::threshold));
    const auto reset = [this, &p] { proc.change (p.paramID, p.convertFrom0to1 (p.getDefaultValue())); };
    if (e.mods.isPopupMenu()) { openMenu (*this, p, reset, {}); return; }
    if (e.mods.isCommandDown() || e.mods.isAltDown()) { reset(); return; }
    newStep (proc);
    dragging = true;
    dragStartDb = raw (proc, id (ids::threshold));
    trail.begin (e);
    gesture (proc, id (ids::threshold), true);
}

void LevelDisplay::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragging) return;
    setParam (proc, id (ids::threshold), juce::jlimit (limits::thresholdMin, limits::thresholdMax, dragStartDb - trail.move (e).y * rangeDb / getPlot().getHeight()));
}

void LevelDisplay::mouseUp (const juce::MouseEvent&) { letGo(); }

void LevelDisplay::letGo()
{
    if (! dragging) return;
    dragging = false;
    gesture (proc, id (ids::threshold), false);
    st::gesture::nameStep (proc.param (id (ids::threshold)), &proc.undoManager);
}

void LevelDisplay::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu() || e.mods.isAnyModifierKeyDown() || chip.contains (e.position) || ! overThreshold (e.position)) return;
    typeValue (valueEntry, *this, handleBounds().translated (0.0f, valueBelowPill).withSizeKeepingCentre (72.0f, 20.0f), proc, proc.param (id (ids::threshold)));
}

void LevelDisplay::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (! wheel.goesOn (e) || ! wheelOnLine) wheelOnLine = overThreshold (e.position);
    if (! dragging && wheelOnLine) wheel.turn (proc.param (id (ids::threshold)), &proc.undoManager, e, w);
}

//==============================================================================
KneeView::KneeView (StCompProcessor& p, int s) : proc (p), slot (s), live (p.getEngine().getSlot (s).history)
{
    updateHelp();
}

void KneeView::updateHelp()
{
    const juce::String menu = alone ? "" : " Right-click to copy, move, reset or remove it.";
    setTooltip (overPower ? "Bypasses this compressor, to hear what it does"
                : isLarge() ? "Transfer curve of the running style; the dot is what the detector hears now. Drag sideways for threshold, up / down for ratio." + menu
                            : slotName (slot) + ": " + getStyleInfo (proc.getStyle (slot)).name + ". Click to show its controls." + menu);
    setMouseCursor (overPower || ! isLarge() ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::CrosshairCursor);
}

juce::Rectangle<float> KneeView::plotArea() const
{
    return getLocalBounds().toFloat().withTrimmedTop (between (26.0f, 32.0f)).withTrimmedBottom (between (14.0f, 13.0f)).reduced (between (9.0f, 12.8f), 0.0f);
}

juce::Rectangle<float> KneeView::getPowerBounds() const
{
    return alone ? juce::Rectangle<float>() : juce::Rectangle<float> (between (10.0f, 11.0f), between (10.0f, 11.0f)).withCentre ({ between (14.0f, 18.0f), 0.5f * headHeight() });
}

juce::Rectangle<float> KneeView::barArea() const
{
    const auto r = getLocalBounds().toFloat();
    return { 9.0f, r.getBottom() - 8.6f, r.getWidth() - 18.0f, 2.6f };
}

void KneeView::tick (double dt)
{
    const auto s = proc.getCompSettings (slot);
    const bool silenced = ! alone && proc.isSlotBypassed (slot);
    auto differs = [] (float a, float b) { return std::abs (a - b) > 1.0e-4f; };
    const bool changed = s.style != last.style || differs (s.thresholdDb, last.thresholdDb) || differs (s.ratio, last.ratio)
                         || differs (s.kneeDb, last.kneeDb) || differs (s.rangeDb, last.rangeDb) || silenced != bypassed;
    if (changed)
    {
        last = s;
        bypassed = silenced;
        curve.clear();
        updateHelp();
    }
    live.update (dt, isLarge() ? 0.25f : 0.12f);
    liveDb = silenced || ! isLarge() ? -120.0f : live.detDb;
    lit.setTarget (hover || dragging ? 1.0f : 0.0f);
    const bool easing = lit.tick (dt, 18.0f);
    if (changed || easing || dot().getDistanceFrom (shownDot) > 0.04f) repaint();
    // of a small one only the bar moves, in steps of a quarter px
    const float change = isLarge() ? 0.0f : std::round (barArea().getWidth() * 4.0f * juce::jlimit (-1.0f, 1.0f, live.grDb / 24.0f)) * 0.25f;
    if (! juce::exactlyEqual (std::exchange (shownChange, change), change)) repaint (barArea().expanded (1.0f).getSmallestIntegerContainer());
}

/** Where the detector is on the curve; far outside while it hears nothing the plot reaches down to. */
juce::Point<float> KneeView::dot() const
{
    if (liveDb <= lo) return { -1000.0f, -1000.0f };
    const auto a = plotArea();
    const float out = liveDb + Compressor::staticGainDb (liveDb, last);
    return { juce::jmap (juce::jmin (liveDb, hi), lo, hi, a.getX(), a.getRight()), juce::jmap (juce::jlimit (lo, hi, out), lo, hi, a.getBottom(), a.getY()) };
}

void KneeView::rebuild (juce::Rectangle<float> a)
{
    curve.clear();
    for (int i = 0; i <= 160; ++i)
    {
        const float in = lo + (hi - lo) * (float) i / 160.0f;
        const float out = in + Compressor::staticGainDb (in, last);
        const float x = juce::jmap (in, lo, hi, a.getX(), a.getRight());
        const float y = juce::jmap (juce::jlimit (lo - 6.0f, hi + 6.0f, out), lo, hi, a.getBottom(), a.getY());
        if (i == 0) curve.startNewSubPath (x, y); else curve.lineTo (x, y);
    }
}

void KneeView::paint (juce::Graphics& g)
{
    still.draw (g, *this, getLocalBounds(), { last, { lit.current, grown }, alone, bypassed, overPower }, [this] (juce::Graphics& p) { paintStill (p); });

    const auto& t = st::Theme::get();
    if (const float length = std::abs (shownChange); ! isLarge() && length >= 0.5f)
    {
        const auto bar = barArea();
        g.setColour (style::gainColour (shownChange));
        g.fillRoundedRectangle (shownChange > 0.0f ? bar.withWidth (length) : bar.withLeft (bar.getRight() - length), juce::jmin (1.3f, 0.5f * length));
    }
    shownDot = dot();
    if (liveDb <= lo) return;
    g.setColour (t.accent.withAlpha (0.22f));
    g.fillEllipse (juce::Rectangle<float> (12.8f, 12.8f).withCentre (shownDot));
    g.setColour (t.accent);
    g.fillEllipse (juce::Rectangle<float> (5.8f, 5.8f).withCentre (shownDot));
}

/** All but the dot and the bar, which touch neither the frame nor the text. */
void KneeView::paintStill (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const auto r = getLocalBounds().toFloat();
    if (lit > 0.01f)
    {
        g.setColour (t.accent.withAlpha (0.4f * lit));
        g.drawRoundedRectangle (r.reduced (0.5f), getCorner() - 0.5f, 1.0f);
    }
    const float there = bypassed ? 0.42f : 1.0f;

    const auto a = plotArea();
    g.setColour (juce::Colours::white.withAlpha (0.05f * grown));
    if (grown > 0.01f)
        for (int i = 1; i < 4; ++i)
        {
            g.fillRect (juce::Rectangle<float> (a.getX() + a.getWidth() * (float) i * 0.25f - 0.4f, a.getY(), 0.8f, a.getHeight()));
            g.fillRect (juce::Rectangle<float> (a.getX(), a.getY() + a.getHeight() * (float) i * 0.25f - 0.4f, a.getWidth(), 0.8f));
        }
    g.setColour (juce::Colours::white.withAlpha (0.16f));
    g.drawLine (a.getX(), a.getBottom(), a.getRight(), a.getY(), 0.8f);

    if (curve.isEmpty()) rebuild (a);
    const float tx = juce::jmap (juce::jlimit (lo, hi, last.thresholdDb), lo, hi, a.getX(), a.getRight());
    st::paint::fadedLine (g, { tx, a.getY() }, { tx, a.getBottom() }, t.accent.withAlpha ((0.5f + 0.3f * lit) * there), 1.0f, 0.08f);

    g.saveState();
    g.reduceClipRegion (a.expanded (2.0f).toNearestInt());
    g.setColour (t.curve.withMultipliedAlpha (there));
    g.strokePath (curve, juce::PathStrokeType (between (1.4f, 1.6f), juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.restoreState();

    if (grown < 1.0f)
    {
        g.setColour (juce::Colours::black.withAlpha (0.4f * (1.0f - grown)));
        g.fillRoundedRectangle (barArea(), 1.3f);
    }

    auto head = r.withHeight (headHeight()).reduced (between (9.0f, 12.8f), 0.0f);
    g.setFont (st::fonts::semibold (between (11.2f, 12.4f)));
    g.setColour (t.text.withMultipliedAlpha (there));
    g.drawText (st::params::formatRatio (last.ratio), head, juce::Justification::centredRight, false);
    if (! alone)
    {
        const auto power = getPowerBounds();
        st::icons::draw (g, st::icons::Icon::power, power, bypassed ? t.textFaint.interpolatedWith (t.text, overPower ? 0.5f : 0.0f) : t.accent.interpolatedWith (juce::Colours::white, overPower ? 0.5f : 0.0f), 1.3f);
        head.setLeft (power.getRight() + 5.0f);
    }
    g.setColour (t.silkInk.withMultipliedAlpha (there));
    g.drawText (alone ? juce::String ("Knee") : isLarge() ? slotName (slot) : juce::String (slot + 1), head, juce::Justification::centredLeft, false);
}

void KneeView::mouseMove (const juce::MouseEvent& e)
{
    const bool power = getPowerBounds().expanded (7.0f).contains (e.position) && ! alone;
    if (power == overPower) return;
    overPower = power;
    updateHelp();
    repaint();
}

void KneeView::mouseDown (const juce::MouseEvent& e)
{
    st::ValueEntry::closeAny();
    if (e.mods.isPopupMenu()) { if (onMenu) onMenu(); return; }
    mouseMove (e);
    if (overPower) { proc.change (slotBypassId (slot), proc.isSlotBypassed (slot) ? 0.0f : 1.0f); return; }
    if (! isLarge()) { if (onSelect) onSelect(); return; }
    newStep (proc);
    dragging = true;
    threshold = proc.param (slotId (slot, ids::threshold)).getValue();
    ratio = proc.param (slotId (slot, ids::ratio)).getValue();
    trail.begin (e);
    trailSoFar = {};
    pointer.begin (*this, e);
    gesture (proc, slotId (slot, ids::threshold), true);
    gesture (proc, slotId (slot, ids::ratio), true);
}

void KneeView::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragging) return;
    auto& th = proc.param (slotId (slot, ids::threshold));
    auto& ra = proc.param (slotId (slot, ids::ratio));
    const auto now = trail.move (e), by = now - std::exchange (trailSoFar, now);
    threshold = juce::jlimit (0.0f, 1.0f, threshold + by.x / st::feel::pixelsFor (th));
    ratio = juce::jlimit (0.0f, 1.0f, ratio - by.y / st::feel::pixelsFor (ra));
    th.setValueNotifyingHost (threshold);
    ra.setValueNotifyingHost (ratio);
    repaint();
}

void KneeView::mouseUp (const juce::MouseEvent& e)
{
    if (! dragging) return;
    letGo();
    pointer.end (e);
    repaint();
}

void KneeView::letGo()
{
    if (! dragging) return;
    dragging = false;
    gesture (proc, slotId (slot, ids::threshold), false);
    gesture (proc, slotId (slot, ids::ratio), false);
    st::gesture::nameStep (proc.param (slotId (slot, std::abs (trailSoFar.x) > std::abs (trailSoFar.y) ? ids::threshold : ids::ratio)), &proc.undoManager);
}

//==============================================================================
namespace
{
    constexpr float barX[] = { -31.2f, -24.0f, 19.2f, 26.4f }, barWidth = 4.8f, gainBarWidth = 9.6f;     // from the middle; in, in, out, out
}

MeterView::MeterView (StCompProcessor& p) : proc (p), live (p.getEngine().history)
{
    setTooltip ("Input, gain change and output (peak). Click to reset the hold values.");
}

void MeterView::mouseDown (const juce::MouseEvent&)
{
    inHold = outHold = -120.0f;
    grHold = 0.0f;
    repaint();
}

void MeterView::tick (double dt)
{
    const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const float fall = (float) dt * 26.0f;
    auto rin = proc.inputMeter.read(), rout = proc.outputMeter.read();
    for (int c = 0; c < 2; ++c)
    {
        const int ci = juce::jmin (c, rin.numChannels - 1), co = juce::jmin (c, rout.numChannels - 1);
        in[(size_t) c] = juce::jmax (st::dsp::gainToDb (rin.peak[(size_t) ci]), in[(size_t) c] - fall);
        out[(size_t) c] = juce::jmax (st::dsp::gainToDb (rout.peak[(size_t) co]), out[(size_t) c] - fall);
    }
    live.update (dt, 0.12f);
    gr = live.grDb;
    const float i = juce::jmax (in[0], in[1]), o = juce::jmax (out[0], out[1]);
    if (i >= inHold || now - inHoldT > 2.0) { inHold = i; inHoldT = now; }
    if (o >= outHold || now - outHoldT > 2.0) { outHold = o; outHoldT = now; }
    if (std::abs (gr) >= std::abs (grHold) || now - grHoldT > 2.0) { grHold = gr; grHoldT = now; }

    // meters that stand still cost nothing
    const auto v = visible();
    const bool same = v.level == shown.level && v.text == shown.text && v.upward == shown.upward
                      && juce::exactlyEqual (v.gr, shown.gr) && juce::exactlyEqual (v.grHold, shown.grHold);
    if (! same) repaint();
}

juce::Rectangle<float> MeterView::barArea() const { return getLocalBounds().toFloat().withTrimmedTop (22.6f).withTrimmedBottom (24.0f); }

/** What the picture depends on: bar ends in quarter px, numbers as they are written. */
MeterView::Shown MeterView::visible() const
{
    const auto b = barArea();
    auto snap = [] (float px) { return std::round (px * 4.0f) * 0.25f; };
    auto level = [&] (float db) { return snap (juce::jmap (juce::jlimit (-60.0f, 6.0f, db), -60.0f, 6.0f, 0.0f, b.getHeight())) * (db > 0.0f ? -1.0f : 1.0f); };   // negative = over
    auto change = [&] (float db) { return snap (b.getHeight() * juce::jlimit (-1.0f, 1.0f, db / 24.0f)); };
    auto number = [] (float v) { return v > -99.0f ? juce::roundToInt (v * 10.0f) : -10000; };
    Shown s;
    s.level = { level (in[0]), level (in[1]), level (out[0]), level (out[1]) };
    s.gr = change (gr);
    s.grHold = change (grHold);
    s.text = { number (inHold), number (grHold), number (outHold) };
    s.upward = proc.getNumSlotsOn() == 1 && proc.isUpward();
    return s;
}

void MeterView::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const auto b = barArea();
    const float cx = b.getCentreX();
    shown = visible();
    const Look look { shown.text, { inHold > 0.0f ? 1 : 0, std::abs (grHold) > 0.05f ? (grHold > 0.0f ? 1 : -1) : 0, outHold > 0.0f ? 1 : 0 }, shown.upward };
    still.draw (g, *this, getLocalBounds(), look, [&] (juce::Graphics& p) { paintStill (p, look); });

    // input and output: two slim grey bars each, coral when over 0 dB
    const juce::ColourGradient grey (t.spectrum.withAlpha (0.92f), 0.0f, b.getY(), t.textFaint.withAlpha (0.45f), 0.0f, b.getBottom(), false);
    for (size_t i = 0; i < 4; ++i)
    {
        const auto slot = juce::Rectangle<float> (cx + barX[i], b.getY(), barWidth, b.getHeight());
        const float height = std::abs (shown.level[i]);
        if (height < 0.5f) continue;
        g.setGradientFill (grey);
        if (shown.level[i] < 0.0f) g.setColour (t.danger);
        g.fillRoundedRectangle (slot.withTop (slot.getBottom() - height), juce::jmin (2.4f, height * 0.5f));
    }

    // gain change: one bar from the top, 0..24 dB, with a hold mark
    const auto slot = juce::Rectangle<float> (gainBarWidth, b.getHeight()).withCentre (b.getCentre());
    const float depth = std::abs (shown.gr), hold = std::abs (shown.grHold);
    if (depth >= 0.5f)
    {
        g.setColour (style::gainColour (gr));
        g.fillRoundedRectangle (slot.withHeight (depth), juce::jmin (4.8f, depth * 0.5f));
    }
    if (hold >= 1.0f)
    {
        g.setColour (style::gainColour (grHold));
        g.fillRoundedRectangle (juce::Rectangle<float> (11.2f, 1.6f).withCentre ({ cx, juce::jmin (slot.getBottom() - 0.8f, slot.getY() + hold) }), 0.8f);
    }
}

/** The empty slots, their names and the held values. */
void MeterView::paintStill (juce::Graphics& g, const Look& look)
{
    const auto& t = st::Theme::get();
    const auto b = barArea();
    const float cx = b.getCentreX();

    auto track = [&] (juce::Rectangle<float> r)
    {
        g.setColour (juce::Colours::black.withAlpha (0.4f));
        g.fillRoundedRectangle (r, r.getWidth() * 0.5f);
    };
    auto write = [&] (const juce::String& s, float x, float y, float size, juce::Colour c)
    {
        g.setFont (st::fonts::semibold (size));
        g.setColour (c);
        g.drawText (s, juce::Rectangle<float> (40.0f, 16.0f).withCentre ({ x, y }), juce::Justification::centred, false);
    };
    const float numberY = b.getY() - 13.4f, nameY = b.getBottom() + 14.0f;

    for (const float x : barX) track ({ cx + x, b.getY(), barWidth, b.getHeight() });
    track (juce::Rectangle<float> (gainBarWidth, b.getHeight()).withCentre (b.getCentre()));

    auto number = [] (int tenths) { return juce::String ((float) tenths * 0.1f, 1); };
    auto level = [&] (size_t i, float x) { write (look.text[i] > -10000 ? number (look.text[i]) : juce::String ("-inf"), cx + x, numberY, 11.1f, look.sign[i] > 0 ? t.danger : t.silkInk); };
    level (0, -28.8f);
    level (2, 28.8f);
    write (look.sign[1] == 0 ? juce::String ("0.0") : (look.sign[1] > 0 ? "+" : "") + number (look.text[1]), cx, numberY, 11.1f,
           look.sign[1] != 0 ? style::gainColour ((float) look.sign[1]) : t.silkInk);
    write ("In", cx - 24.8f, nameY, 11.6f, t.textFaint);
    write ("Out", cx + 25.6f, nameY, 11.6f, t.textFaint);
    write (look.upward ? "Gain" : "GR", cx, nameY, 11.6f, t.textFaint);
}

//==============================================================================
namespace
{
    st::SpectrumAnalyzer::Options sidechainSpectrum()
    {
        st::SpectrumAnalyzer::Options o;
        o.fftOrder = 12;
        o.hopSize = 0;   // a fresh FFT every display frame (in step with the monitor)
        o.numDisplayPoints = 240;
        o.minHz = 20.0f;
        o.maxHz = 20000.0f;
        o.slopeDbPerOct = 4.5f;
        o.releaseDbPerSec = 36.0f;
        o.nonConsuming = true;
        o.lowestShownDb = -90.0f;
        return o;
    }
    constexpr float eqLo = -36.0f, eqHi = 24.0f;
    juce::Font labelFont() { return st::fonts::semibold (11.5f); }
}

SidechainDisplay::SidechainDisplay (StCompProcessor& p, int s) : proc (p), slot (s), analyzer (p.sidechainAnalyzer, sidechainSpectrum())
{
    setTooltip (juce::String ("What the detector hears, and the side-chain filter. Drag the handles, with ") + st::platform::kAltKey + " to hear it while you do; the wheel moves a cut and sets the width of the bell; double-click types the frequency; "
                + st::platform::kCmdKey + "-click turns a handle off.");
}

bool SidechainDisplay::isOn (int which) const
{
    return which == 0 ? SidechainEq::lowCutOn (last) : which == 1 ? SidechainEq::bellOn (last) : SidechainEq::highCutOn (last);
}

juce::Rectangle<float> SidechainDisplay::plot() const
{
    return getLocalBounds().toFloat().withTrimmedBottom (16.0f);
}

float SidechainDisplay::hzToX (float hz) const
{
    const auto r = plot();
    return r.getX() + r.getWidth() * std::log (juce::jlimit (minHz, maxHz, hz) / minHz) / std::log (maxHz / minHz);
}

float SidechainDisplay::xToHz (float x) const
{
    const auto r = plot();
    return minHz * std::pow (maxHz / minHz, juce::jlimit (0.0f, 1.0f, (x - r.getX()) / r.getWidth()));
}

float SidechainDisplay::eqDbToY (float db) const
{
    const auto r = plot().reduced (0.0f, 8.0f);
    return juce::jmap (juce::jlimit (eqLo, eqHi, db), eqLo, eqHi, r.getBottom(), r.getY());
}

float SidechainDisplay::yToEqDb (float y) const
{
    const auto r = plot().reduced (0.0f, 8.0f);
    return juce::jmap (y, r.getBottom(), r.getY(), eqLo, eqHi);
}

juce::Rectangle<float> SidechainDisplay::handle (int which) const
{
    const auto s = proc.getSidechainSettings (slot);
    const juce::Rectangle<float> pill (34.0f, 14.0f);
    switch (which)
    {
        case 0:  return pill.withCentre ({ juce::jmax (hzToX (s.lowCutHz), plot().getX() + 18.0f), eqDbToY (SidechainEq::lowCutOn (s) ? -6.0f : 0.0f) });
        case 1:  return pill.withCentre ({ hzToX (s.bellHz), eqDbToY (s.bellGainDb) });
        default: return pill.withCentre ({ juce::jmin (hzToX (s.highCutHz), plot().getRight() - 18.0f), eqDbToY (SidechainEq::highCutOn (s) ? -6.0f : 0.0f) });
    }
}

int SidechainDisplay::handleAt (juce::Point<float> p) const
{
    for (int i : { 1, 0, 2 })
        if (handle (i).expanded (5.0f).contains (p)) return i;
    if (hover >= 0 && label (hover).area.expanded (4.0f).contains (p)) return hover;      // its value stays while the pointer is on that
    return -1;
}

void SidechainDisplay::tick (double dt)
{
    bool changed = analyzer.update (dt);
    if (changed) spectrumScale = 0.0f;
    const auto s = proc.getSidechainSettings (slot);
    if (std::memcmp (&s, &last, sizeof (s)) != 0) { last = s; response.clear(); changed = true; }
    const bool listens = raw (proc, id (ids::scListen)) > 0.5f, nothing = raw (proc, id (ids::scExternal)) > 0.5f && ! proc.hasSidechainInput();
    changed |= listens != std::exchange (listening, listens);
    changed |= nothing != std::exchange (noKey, nothing);
    if (altSince > 0.0 && juce::Time::getMillisecondCounterHiRes() - altSince > 350.0) take();
    if (changed) repaint();
}

/** What stands still: the well with its grid and numbers (below the spectrum), and the filter's response (above it).
    Drawn once per change and pixel scale. */
void SidechainDisplay::renderLayers (float scale)
{
    const auto& t = st::Theme::get();
    const auto r = plot();
    const float zeroY = eqDbToY (0.0f);
    layerScale = scale;
    auto blank = [&] { return juce::Image (juce::Image::ARGB, juce::jmax (1, juce::roundToInt ((float) getWidth() * scale)), juce::jmax (1, juce::roundToInt ((float) getHeight() * scale)), true); };

    if (under.isNull())
    {
        under = blank();
        juce::Graphics g (under);
        g.addTransform (juce::AffineTransform::scale (scale));
        g.setColour (t.silkWell.withAlpha (0.55f));
        g.fillRoundedRectangle (r, 8.0f);
        g.setFont (st::fonts::medium (11.0f));
        for (float hz : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
        {
            const float x = hzToX (hz);
            st::paint::fadedLine (g, { x, r.getY() + 4.0f }, { x, r.getBottom() - 2.0f }, juce::Colours::white.withAlpha (0.05f), 0.8f, 0.25f);
            g.setColour (t.textFaint);
            g.drawText (hz >= 1000.0f ? juce::String ((int) (hz / 1000.0f)) + "k" : juce::String ((int) hz),
                        juce::Rectangle<float> (x - 20.0f, r.getBottom() + 2.0f, 40.0f, 14.0f), juce::Justification::centred, false);
        }
        st::paint::fadedLine (g, { r.getX() + 6.0f, zeroY }, { r.getRight() - 6.0f, zeroY }, juce::Colours::white.withAlpha (0.1f), 0.8f, 0.1f);
    }

    // the filter response (level excluded: that's the Level knob)
    auto s = last;
    s.gainDb = 0.0f;
    const double fs = proc.getSampleRateOrDefault();
    const int steps = juce::jmax (2, (int) (r.getWidth() / 2.0f));
    response.clear();
    for (int i = 0; i <= steps; ++i)
    {
        const float x = r.getX() + r.getWidth() * (float) i / (float) steps;
        const float y = eqDbToY (SidechainEq::magnitudeDb (xToHz (x), s, fs));
        if (i == 0) response.startNewSubPath (x, y); else response.lineTo (x, y);
    }
    juce::Path fill (response), rounded;
    fill.lineTo (r.getRight(), zeroY);
    fill.lineTo (r.getX(), zeroY);
    fill.closeSubPath();
    rounded.addRoundedRectangle (r, 8.0f);
    over = blank();
    juce::Graphics g (over);
    g.addTransform (juce::AffineTransform::scale (scale));
    g.reduceClipRegion (rounded);
    g.setColour (t.accent.withAlpha (0.07f));
    g.fillPath (fill);
    g.setColour (t.accent);
    g.strokePath (response, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved));
}

/** The spectrum's pixels, from the first row that shows anything (spectrumTop) down. */
void SidechainDisplay::renderSpectrum (float scale, bool shrunk)
{
    spectrumScale = scale;
    spectrumShrunk = shrunk;
    const auto& t = st::Theme::get();
    const auto r = plot();
    const int w = juce::jmax (1, juce::roundToInt (r.getWidth() * scale)), h = juce::jmax (1, juce::roundToInt (r.getHeight() * scale)), columns = pixels::paddedWidth (w);
    edge.assign ((size_t) columns, (float) h);
    across.assign ((size_t) columns, 0.0f);
    strength.resize ((size_t) h);

    // the analyser's soft line, read off at every pixel column
    const juce::Rectangle<float> box (0.0f, 6.0f * scale, (float) w, (float) h - 6.0f * scale);
    const auto path = analyzer.createPath (box, minDb, maxDb, minHz, maxHz, false);
    for (juce::PathFlatteningIterator i (path, {}, 0.3f); i.next();)
        for (int x = juce::jmax (0, (int) std::ceil (i.x1 - 0.5f)); x < w && (float) x + 0.5f <= i.x2; ++x)
            edge[(size_t) x] = juce::jmap ((float) x + 0.5f, i.x1, i.x2, i.y1, i.y2);
    std::fill (edge.begin() + w, edge.end(), edge[(size_t) w - 1]);
    for (int x = 0; x < w; ++x)
    {
        const float part = ((float) x + 0.5f) / (float) w;
        across[(size_t) x] = clamp01 (juce::jmin (part, 1.0f - part) / 0.08f);
    }
    for (int y = 0; y < h; ++y) strength[(size_t) y] = 0.34f * (1.0f - clamp01 (((float) y - box.getY()) / box.getHeight()));

    // as many rows as needed, in steps (all of them if the system has to shrink the image: a part would come out differently)
    constexpr int step = 32;
    spectrumTop = shrunk ? 0 : juce::jlimit (0, h - 1, ((int) *std::min_element (edge.begin(), edge.end()) - 4) / step * step);
    if (spectrum.getWidth() != columns || spectrum.getHeight() != h - spectrumTop) spectrum = juce::Image (juce::Image::ARGB, columns, h - spectrumTop, false);

    const juce::Image::BitmapData bd (spectrum, juce::Image::BitmapData::writeOnly);
    pixels::Target target (bd, spectrumTop);
    pixels::fillBody (target, edge, edge, across, strength, t.textFaint);
    static constexpr float alphas[] = { 0.4f, 0.17f, 0.12f, 0.08f, 0.05f };
    target.columns = w;
    pixels::Line line;
    line.follow (edge, w);
    for (int k = 0; k < 5; ++k)
        pixels::stroke (target, line, (float) h, 0.1f * (float) k, (k == 0 ? 1.1f : 0.8f) * scale, t.spectrum, alphas[k], across);
}

void SidechainDisplay::paint (juce::Graphics& g)
{
    const auto r = plot();
    const float scale = juce::jmax (1.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    if (std::abs (scale - layerScale) > 0.001f) under = {};
    if (under.isNull() || response.isEmpty()) renderLayers (scale);
    g.setOpacity (1.0f);
    g.drawImage (under, getLocalBounds().toFloat(), juce::RectanglePlacement::stretchToFit);

    // the detector's spectrum (before the filter): a soft grey body with fine threads under its edge, fading at both sides
    if (analyzer.getNumPoints() > 1)
    {
        const float pixels = juce::jmin (2.0f, scale);
        const bool shrunk = g.getInternalContext().getPhysicalPixelScaleFactor() < 0.999f;
        if (! juce::exactlyEqual (pixels, spectrumScale) || shrunk != spectrumShrunk) renderSpectrum (pixels, shrunk);
        const int w = juce::jmax (1, juce::roundToInt (r.getWidth() * pixels)), h = juce::jmax (1, juce::roundToInt (r.getHeight() * pixels));
        g.setOpacity (1.0f);
        g.drawImageTransformed (shrunk ? spectrum.getClippedImage ({ w, h }) : spectrum, juce::AffineTransform::translation (0.0f, (float) spectrumTop).scaled (r.getWidth() / (float) w, r.getHeight() / (float) h).translated (r.getPosition()));
    }

    g.setOpacity (1.0f);
    g.drawImage (over, getLocalBounds().toFloat(), juce::RectanglePlacement::stretchToFit);

    stillHandles.draw (g, *this, getLocalBounds(), { last, hover, dragging, listening, overListen, noKey }, [this] (juce::Graphics& p) { paintHandles (p); });
}

/** The value of a handle, with headphones to press at its end. */
SidechainDisplay::Label SidechainDisplay::label (int which) const
{
    const auto r = plot(), hb = handle (which);
    const bool on = isOn (which);
    Label l;
    if (which == 0) l.text << "Low cut  " << (on ? st::params::formatHz (last.lowCutHz) : juce::String ("Off"));
    if (which == 1) l.text << "Bell  " << st::params::formatHz (last.bellHz) << "  " << st::params::formatDb (last.bellGainDb) << "  Q " << juce::String (last.bellQ, 2);
    if (which == 2) l.text << "High cut  " << (on ? st::params::formatHz (last.highCutHz) : juce::String ("Off"));
    constexpr float room = 22.0f;                   // for the headphones
    const float w = st::fonts::stringWidth (labelFont(), l.text) + 12.0f + room;
    l.area = juce::Rectangle<float> (w, 22.0f).withCentre ({ hb.getCentreX(), hb.getY() - 16.0f });
    if (l.area.getY() < r.getY() + 2.0f) l.area.setY (hb.getBottom() + 5.0f);   // no room above: below the handle
    l.area.setX (juce::jlimit (r.getX() + 2.0f, r.getRight() - w - 2.0f, l.area.getX()));
    l.listen = l.area.withLeft (l.area.getRight() - room - 2.0f);
    return l;
}

/** The handles, and the value of the one that is hovered or dragged. */
void SidechainDisplay::paintHandles (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    for (int i = 0; i < 3; ++i)
    {
        const bool active = hover == i || dragging == i;
        paintPill (g, handle (i), active ? 1.0f : 0.0f, isOn (i) || active ? 1.0f : 0.5f);
        if (! active) continue;
        const auto l = label (i);
        g.setColour (t.bg1.withAlpha (0.92f));
        g.fillRoundedRectangle (l.area, 6.0f);
        g.setColour (juce::Colours::white.withAlpha (0.12f));
        g.drawRoundedRectangle (l.area.reduced (0.4f), 5.6f, 0.8f);
        g.setFont (labelFont());
        g.setColour (t.text);
        g.drawText (l.text, l.area.withTrimmedLeft (8.0f), juce::Justification::centredLeft, false);
        st::icons::draw (g, st::icons::Icon::headphones, juce::Rectangle<float> (13.0f, 13.0f).withCentre (l.listen.getCentre().translated (-0.5f, 0.0f)),
                         listening ? t.accent : overListen ? t.text : t.textDim, 1.4f);
    }
    if (noKey)
    {
        // External, and nothing comes in: say why it doesn't do what was expected
        g.setFont (labelFont());
        g.setColour (t.accent);
        g.drawText ("Nothing comes in at the side-chain input: pick a source for it in your DAW. Until then it hears its own input.",
                    plot().reduced (12.0f, 6.0f).removeFromBottom (16.0f), juce::Justification::centred, true);
    }
}

/** The handle under the pointer; while the wheel turns one, that one, also when it has moved away from there. */
int SidechainDisplay::turnedHandle (const juce::MouseEvent& e)
{
    if (! wheel.goesOn (e) || wheelOn < 0) wheelOn = handleAt (e.position);
    return wheelOn;
}

void SidechainDisplay::mouseMove (const juce::MouseEvent& e)
{
    const int h = turnedHandle (e);
    const bool phones = h >= 0 && h == hover && label (h).listen.contains (e.position);
    if (h != hover || phones != overListen) { hover = h; overListen = phones; repaint(); }
    setMouseCursor (phones ? juce::MouseCursor::PointingHandCursor
                           : h == 1 ? juce::MouseCursor::DraggingHandCursor : (h >= 0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor));
}

void SidechainDisplay::listen (bool on)
{
    if (on) proc.stopListening (slot);
    setParam (proc, id (ids::scListen), on ? 1.0f : 0.0f);
}

void SidechainDisplay::mouseDown (const juce::MouseEvent& e)
{
    mouseMove (e);
    const int h = handleAt (e.position);
    if (h < 0) return;
    if (e.mods.isPopupMenu())
    {
        auto& p = overListen ? proc.param (id (ids::scListen)) : frequencyOf (h);
        openMenu (*this, p, [this, &p] { proc.change (p.paramID, p.convertFrom0to1 (p.getDefaultValue())); }, [this, bell = h == 1 && ! overListen] (juce::PopupMenu& m)
        {
            if (bell) m.addItem ("Turn Off", [this] { reset (1); });
        });
        return;
    }
    if (e.mods.isCommandDown() && ! overListen) { reset (h); return; }
    newStep (proc);
    wasListening = raw (proc, id (ids::scListen)) > 0.5f;
    if (overListen)
    {
        // as the Delta switch: a click turns it on or off, held down it is on until released
        pressedListen = true;
        listenedAt = juce::Time::getMillisecondCounterHiRes();
        gesture (proc, id (ids::scListen), true);
        listen (true);
        return;
    }
    dragging = h;
    dragStart = handle (h).getCentre();
    pressedAt = e.position;
    trail.begin (e);
    holdsListen = e.mods.isAltDown() && ! wasListening;
    if (e.mods.isAltDown()) altSince = juce::Time::getMillisecondCounterHiRes();
    else take();
}

/** The drag begins: at once, or with Alt when it is no click. */
void SidechainDisplay::take()
{
    altSince = 0.0;
    if (holdsListen) { gesture (proc, id (ids::scListen), true); listen (true); }
    if (dragging == 0) gesture (proc, id (ids::scLowCut), true);
    if (dragging == 2) gesture (proc, id (ids::scHighCut), true);
    if (dragging == 1) { gesture (proc, id (ids::scBellFreq), true); gesture (proc, id (ids::scBellGain), true); }
}

void SidechainDisplay::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging < 0) return;
    if (altSince > 0.0)
    {
        if (e.position.getDistanceFrom (pressedAt) < 3.0f) return;
        take();
    }
    const auto at = dragStart + trail.move (e);
    const float hz = xToHz (at.x);
    if (dragging == 0) setParam (proc, id (ids::scLowCut), juce::jlimit (20.0f, 2000.0f, hz));
    if (dragging == 2) setParam (proc, id (ids::scHighCut), juce::jlimit (1000.0f, 20000.0f, hz));
    if (dragging == 1)
    {
        setParam (proc, id (ids::scBellFreq), juce::jlimit (40.0f, 16000.0f, hz));
        setParam (proc, id (ids::scBellGain), juce::jlimit (-24.0f, 24.0f, yToEqDb (at.y)));
    }
    repaint();
}

void SidechainDisplay::mouseUp (const juce::MouseEvent&)
{
    const int clicked = altSince > 0.0 ? dragging : -1;
    letGo();
    if (clicked >= 0) reset (clicked);
}

/** Turns a handle off: a cut goes to its end, the bell to 0 dB. */
void SidechainDisplay::reset (int which)
{
    if (which == 1) proc.change (id (ids::scBellGain), 0.0f);
    else proc.change (frequencyOf (which).paramID, which == 0 ? 20.0f : 20000.0f);
}

void SidechainDisplay::letGo()
{
    if (std::exchange (pressedListen, false))
    {
        listen (juce::Time::getMillisecondCounterHiRes() - listenedAt < 350.0 && ! wasListening);
        gesture (proc, id (ids::scListen), false);
        st::gesture::nameStep (proc.param (id (ids::scListen)), &proc.undoManager);
        repaint();
        return;
    }
    if (dragging < 0) return;
    if (std::exchange (altSince, 0.0) > 0.0) { dragging = -1; holdsListen = false; repaint(); return; }      // nothing has begun
    if (dragging == 0) gesture (proc, id (ids::scLowCut), false);
    if (dragging == 2) gesture (proc, id (ids::scHighCut), false);
    if (dragging == 1) { gesture (proc, id (ids::scBellFreq), false); gesture (proc, id (ids::scBellGain), false); }
    if (std::exchange (holdsListen, false)) { listen (false); gesture (proc, id (ids::scListen), false); }
    st::gesture::nameStep (frequencyOf (dragging), &proc.undoManager);
    dragging = -1;
    repaint();
}

void SidechainDisplay::mouseDoubleClick (const juce::MouseEvent& e)
{
    const int h = handleAt (e.position);
    if (e.mods.isPopupMenu() || e.mods.isAnyModifierKeyDown() || h < 0 || label (h).listen.contains (e.position)) return;
    typeValue (valueEntry, *this, label (h).area, proc, frequencyOf (h));
}

void SidechainDisplay::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    const int h = turnedHandle (e);
    if (! isHeld() && h >= 0) wheel.turn (proc.param (id (h == 0 ? ids::scLowCut : h == 1 ? ids::scBellQ : ids::scHighCut)), &proc.undoManager, e, w);
}

} // namespace stcomp
