#include "SlotRow.h"

namespace stcomp
{

namespace
{
    constexpr float lineY = 21.0f;                  // of the connection, from the row's top
    constexpr float corner = 6.0f;
    constexpr int addSize = 28, routingHeight = 22;
    constexpr int blurReach = 20;                   // px around a pane that its blur takes in
    constexpr double smallGlassStep = 0.05;         // the small tiles' blur follows 20 times a second, as the panels' does
}

SlotRow::Chip::Chip (const juce::String& text, const juce::String& tooltip) : juce::Button (text)
{
    setTooltip (tooltip);
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

void SlotRow::Chip::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto& t = st::Theme::get();
    const auto r = getLocalBounds().toFloat();
    const bool lit = highlighted || down;
    g.setColour (t.bg1.withAlpha (lit ? 0.94f : 0.86f));
    g.fillRoundedRectangle (r, 8.0f);
    g.setColour (lit ? t.accent.withAlpha (0.5f) : juce::Colours::white.withAlpha (0.11f));
    g.drawRoundedRectangle (r.reduced (0.4f), 7.6f, 0.8f);
    const auto ink = lit ? t.accent.interpolatedWith (juce::Colours::white, 0.3f) : t.silkInk;
    if (getButtonText() == "+") { st::icons::draw (g, st::icons::Icon::plus, r.reduced (6.0f), ink, 1.5f); return; }
    g.setFont (st::fonts::semibold (12.4f));
    g.setColour (ink);
    g.drawText (getButtonText(), r, juce::Justification::centred, false);
}

SlotRow::Tile::Tile (SlotRow& row, int slot) : glass (row.display, row.backdrop), view (row.proc, slot)
{
    glass.setBehindPainter ([&d = row.display] (juce::Graphics& g) { d.paintScene (g); });      // without line, chip and numbers
    glass.setBackdropStandsStill (true);
    view.onSelect = [&row, slot] { if (row.onSelect) row.onSelect (slot); };
    view.onMenu = [&row, slot] { row.showMenu (slot); };
}

SlotRow::SlotRow (StCompProcessor& p, LevelDisplay& d, std::function<void (juce::Graphics&, juce::Rectangle<int>)> b)
    : proc (p), display (d), backdrop (std::move (b)), tiles { { { *this, 0 }, { *this, 1 }, { *this, 2 }, { *this, 3 } } }
{
    static_assert (kNumSlots == 4);
    setInterceptsMouseClicks (false, true);
    for (auto& t : tiles)
    {
        addChildComponent (t.glass);
        addChildComponent (t.view);
    }
    add.onClick = [this] { if (const int slot = proc.addSlot(); slot >= 0 && onSelect) onSelect (slot); };
    routing.onClick = [this] { proc.change (ids::routing, proc.isParallel() ? 0.0f : 1.0f); };
    addChildComponent (add);
    addChildComponent (routing);
}

/** Where everything is going. */
void SlotRow::aim()
{
    const int selected = proc.getSelectedSlot(), on = proc.getNumSlotsOn();
    for (int i = 0; i < kNumSlots; ++i)
    {
        auto& t = tiles[(size_t) i];
        t.there.setTarget (isThere (i) ? 1.0f : 0.0f);
        t.grown.setTarget (i == selected ? 1.0f : 0.0f);
        if (isThere (i)) t.view.setAlone (on == 1 && ! proc.isSlotBypassed (i));
    }
    several.setTarget (on > 1 ? 1.0f : 0.0f);
    parallel.setTarget (proc.isParallel() ? 1.0f : 0.0f);
    room.setTarget (on < kNumSlots ? 1.0f : 0.0f);
    if (const int now = proc.isParallel() ? 1 : 0; now != shownParallel)
    {
        shownParallel = now;
        routing.setButtonText (now ? "Parallel" : "Series");
        routing.setTooltip (now ? "Parallel: every compressor hears the input, and the output is their average. Click for one after the other."
                                : "Series: one compressor into the next. Click for side by side.");
    }
}

void SlotRow::settle()
{
    aim();
    for (auto& t : tiles) { t.there.snap (t.there.target); t.grown.snap (t.grown.target); }
    for (auto* a : { &several, &parallel, &room }) a->snap (a->target);
    place();
}

void SlotRow::tick (double dt)
{
    aim();
    bool moving = false;
    for (auto& t : tiles)
    {
        moving |= t.there.tick (dt, 16.0f);
        moving |= t.grown.tick (dt, 16.0f);
    }
    for (auto* a : { &several, &parallel, &room }) moving |= a->tick (dt, 16.0f);
    if (moving) place();

    // the glass follows the levels behind it: the large one's in every frame, the small ones' blur less often. All of it rests when
    // they do, or while they are all above it
    glassAge += dt;
    const int picture = display.getPictureCount();
    const bool smallToo = glassAge >= smallGlassStep;
    if (smallToo) glassAge = 0.0;
    for (auto& t : tiles)
    {
        if (! t.view.isVisible()) continue;
        t.view.tick (dt);
        if (picture == t.picture || (t.grown < 0.5f && ! smallToo)) continue;
        t.picture = picture;
        const bool moves = ! display.isStillIn (display.getLocalArea (this, t.glass.getGlassBounds()).expanded (blurReach));
        if (moves || t.moves) t.glass.contentChanged();
        t.moves = moves;
    }
}

void SlotRow::place()
{
    float x = (float) (left - getX());
    const int floor = bottom - getY();
    for (auto& t : tiles)
    {
        const float there = t.there;
        const bool visible = there > 0.004f;
        t.glass.setVisible (visible);
        t.view.setVisible (visible);
        const float size = (float) KneeView::smallSize + (float) (KneeView::largeSize - KneeView::smallSize) * t.grown;
        const int px = juce::roundToInt (size);
        t.view.setGrown (t.grown);
        if (visible)
        {
            const juce::Rectangle<int> r (juce::roundToInt (x), floor - px, px, px);
            if (r != t.view.getBounds())
            {
                t.glass.setGlassBounds (r);
                t.glass.setRadius (t.view.getCorner());
                t.glass.contentChanged();
                t.view.setBounds (r);
            }
            t.glass.setAlpha (there);
            t.view.setAlpha (there);
        }
        t.centre = x + 0.5f * size;
        t.top = (float) (floor - px);
        x += there * (size + (float) gap);
    }
    add.setVisible (room > 0.01f);
    add.setAlpha (room);
    add.setBounds (juce::roundToInt (x), floor - addSize, addSize, addSize);

    line.shown = { several.current, parallel.current };
    for (int i = 0; i < kNumSlots; ++i)
    {
        line.at[(size_t) (2 * i)] = tiles[(size_t) i].there > 0.5f ? tiles[(size_t) i].centre : -1.0f;
        line.at[(size_t) (2 * i + 1)] = tiles[(size_t) i].top;
    }
    float first = -1.0f, last = -1.0f;
    for (size_t i = 0; i < line.at.size(); i += 2)
        if (line.at[i] >= 0.0f) { if (first < 0.0f) first = line.at[i]; last = line.at[i]; }
    const int width = juce::roundToInt (st::fonts::stringWidth (st::fonts::semibold (12.4f), routing.getButtonText())) + 20;
    routing.setVisible (several > 0.01f && last > first);
    routing.setAlpha (several);
    routing.setBounds (juce::roundToInt (0.5f * (first + last)) - width / 2, juce::roundToInt (lineY) - routingHeight / 2, width, routingHeight);
    repaint();
}

void SlotRow::paint (juce::Graphics& g)
{
    if (several > 0.01f && g.getClipBounds().intersects (lineArea()))
        stillLine.draw (g, *this, lineArea(), line, [this] (juce::Graphics& p) { paintLine (p); });
}

/** The connection: in series from the first tile to the last, with arrows; in parallel with a branch to each. */
void SlotRow::paintLine (juce::Graphics& g) const
{
    struct Stop { float x, top; };
    std::vector<Stop> stops;
    for (size_t i = 0; i < line.at.size(); i += 2) if (line.at[i] >= 0.0f) stops.push_back ({ line.at[i], line.at[i + 1] });
    if (stops.size() < 2) return;
    const auto ink = st::Theme::get().silkInkQuiet.withAlpha (0.62f * several);
    const juce::PathStrokeType stroke (1.1f, juce::PathStrokeType::curved, juce::PathStrokeType::butt);
    const float x0 = stops.front().x, x1 = stops.back().x;

    auto triangle = [&] (juce::Point<float> tip, bool down, float alpha)
    {
        juce::Path p;
        if (down) p.addTriangle (tip.x - 3.4f, tip.y - 5.6f, tip.x + 3.4f, tip.y - 5.6f, tip.x, tip.y);
        else      p.addTriangle (tip.x - 5.6f, tip.y - 3.4f, tip.x - 5.6f, tip.y + 3.4f, tip.x, tip.y);
        g.setColour (ink.withMultipliedAlpha (1.4f * alpha));
        g.fillPath (p);
    };
    const auto button = routing.getBounds().toFloat().expanded (5.0f, 0.0f);
    {
        const juce::Graphics::ScopedSaveState s (g);
        g.excludeClipRegion (button.getSmallestIntegerContainer());
        juce::Path rail;
        rail.startNewSubPath (x0, lineY + corner);
        rail.quadraticTo (x0, lineY, x0 + corner, lineY);
        rail.lineTo (x1 - corner, lineY);
        rail.quadraticTo (x1, lineY, x1, lineY + corner);
        g.setColour (ink);
        g.strokePath (rail, stroke);
        for (const float x : { 0.5f * (x0 + button.getX()), 0.5f * (x1 + button.getRight()) }) triangle ({ x + 2.8f, lineY }, false, 1.0f - parallel);
    }
    // down to the tiles, fading towards them
    for (size_t i = 0; i < stops.size(); ++i)
    {
        const bool end = i == 0 || i + 1 == stops.size();
        const float from = end ? lineY + corner : lineY, to = stops[i].top - 4.0f, strength = end ? 1.0f : parallel;
        if (strength < 0.01f || (! end && button.getHorizontalRange().contains (stops[i].x) && to < button.getBottom())) continue;
        const float start = end || ! button.getHorizontalRange().contains (stops[i].x) ? from : button.getBottom();
        g.setGradientFill (juce::ColourGradient (ink.withMultipliedAlpha (strength), 0.0f, lineY, ink.withMultipliedAlpha (0.3f * strength), 0.0f, to, false));
        juce::Path leg;
        leg.startNewSubPath (stops[i].x, start);
        leg.lineTo (stops[i].x, to);
        g.strokePath (leg, stroke);
        if (i + 1 == stops.size()) triangle ({ stops[i].x, to + 2.0f }, true, 1.0f - parallel);
    }
}

void SlotRow::forgetPictures()
{
    stillLine.clear();
    for (auto& t : tiles)
    {
        t.view.forgetPictures();
        t.glass.still.clear();
    }
    repaint();
}

void SlotRow::showMenu (int slot)
{
    const int on = proc.getNumSlotsOn();
    auto next = [this, slot] (int step)
    {
        for (int i = slot + step; i >= 0 && i < kNumSlots; i += step) if (isThere (i)) return i;
        return -1;
    };
    juce::PopupMenu m, copy;
    m.addSectionHeader (slotName (slot) + "  " + getStyleInfo (proc.getStyle (slot)).name);
    auto item = [] (const juce::String& text, bool enabled, std::function<void()> action) { return juce::PopupMenu::Item (text).setEnabled (enabled).setAction (std::move (action)); };
    if (on > 1 || proc.isSlotBypassed (slot)) m.addItem (item ("Bypass", true, [this, slot] { proc.change (slotBypassId (slot), proc.isSlotBypassed (slot) ? 0.0f : 1.0f); }).setTicked (proc.isSlotBypassed (slot)));
    for (int i = 0; i < kNumSlots; ++i)
        if (i != slot) copy.addItem (item (slotName (i) + (isThere (i) ? "" : " (new)"), true, [this, slot, i] { proc.copySlot (slot, i); }));
    m.addSubMenu ("Copy to", copy);
    if (on > 1)
        for (const int step : { -1, 1 })
            m.addItem (item (step < 0 ? "Move Left" : "Move Right", next (step) >= 0, [this, slot, to = next (step)]
            {
                proc.swapSlots (slot, to);
                if (onSelect) onSelect (to);
            }));
    m.addSeparator();
    m.addItem (item ("Reset", true, [this, slot] { proc.resetSlot (slot); }));
    if (on > 1) m.addItem (item ("Remove", slot > 0, [this, slot] { proc.removeSlot (slot); }));
    st::showMenu (m, this, {}, true);
}

} // namespace stcomp
