#include "Strip.h"
#include "Style.h"

namespace stcomp
{

CompStrip::CompStrip (StCompProcessor& p) : CardView (p), proc (p), history (p.getEngine().history) {}

void CompStrip::paintPicture (juce::Graphics& g, juce::Rectangle<float> r, Mode mode)
{
    const auto& t = st::Theme::get();
    const float change = history.gainDb();
    const auto live = proc.getNumSlotsOn() > 1 ? style::gainColour (change) : proc.isUpward() ? style::upColour() : style::grColour();
    const auto amount = st::card::signedText (change);

    if (mode == Mode::small)
    {
        const bool tall = r.getHeight() > 80.0f;
        st::card::text (g, amount, r.getCentreX(), tall ? r.getY() + r.getHeight() * 0.64f : r.getBottom() - 15.0f, tall ? 23.0f : 15.0f, t.text, juce::Justification::horizontallyCentred);
        const auto track = juce::Rectangle<float> (r.getX() + 10.0f, r.getBottom() - (tall ? 20.0f : 9.0f), r.getWidth() - 20.0f, tall ? 9.0f : 6.0f);
        const float length = track.getWidth() * juce::jlimit (0.0f, 1.0f, std::abs (change) / 20.0f), round = 0.5f * track.getHeight();
        g.setColour (t.silkWell);
        g.fillRoundedRectangle (track, round);
        if (length > 1.0f)
        {
            g.setColour (live);
            g.fillRoundedRectangle (change > 0.0f ? track.withWidth (length) : track.withLeft (track.getRight() - length), juce::jmin (round, 0.5f * length));
        }
        return;
    }

    const bool open = mode == Mode::open;
    history.draw (g, r, live, [r] (float db) { return juce::jmin (r.getBottom() + 4.0f, yOf (db, r)); },
                  [r] (float db) { return r.getY() + 28.0f + juce::jmin (30.0f, db) / 30.0f * (r.getHeight() - 28.0f); });

    const auto& th = own (ids::threshold);
    const float threshold = th.convertFrom0to1 (th.getValue());
    const float y = juce::jmin (r.getBottom() - 8.0f, yOf (threshold, r));
    st::paint::fadedLine (g, { r.getX(), y }, { r.getRight(), y }, t.accent.withAlpha (0.75f), 1.2f, 0.12f);
    st::card::pill (g, { r.getRight() - (open ? 52.0f : 26.0f), y }, t.accent, open, open, activeHandle() == 0);

    const auto foot = r.withTop (r.getBottom() - 26.0f);
    g.setGradientFill (juce::ColourGradient (t.bg1.withAlpha (0.0f), 0.0f, foot.getY(), t.bg1.withAlpha (0.9f), 0.0f, foot.getY() + 16.0f, false));
    g.fillRect (foot);
    const int on = proc.getNumSlotsOn();
    const auto name = on > 1 ? juce::String (on) + (proc.isParallel() ? " in Parallel" : " in Series") : juce::String (getStyleInfo (proc.getStyle()).name);
    if (! open) st::card::text (g, name, r.getX() + 12.0f, r.getBottom() - 9.0f, 12.0f, t.text);
    st::card::text (g, amount + " dB", r.getRight() - (open ? 34.0f : 12.0f), r.getBottom() - 9.0f, 12.0f, live.interpolatedWith (juce::Colours::white, 0.35f), juce::Justification::right);
}

st::CardView::Heading CompStrip::getHeading() const
{
    const int slot = proc.getSelectedSlot(), on = proc.getNumSlotsOn();
    const auto& info = getStyleInfo (proc.getStyle (slot));
    return { info.name, on > 1 ? slotName (slot) + " of " + juce::String (on) : juce::String (info.family == Family::vintage ? "Vintage" : "Modern"), st::Theme::get().accent, [self = const_cast<CompStrip*> (this)] { self->showStyleMenu(); } };
}

std::vector<st::CardView::Handle> CompStrip::getHandles (juce::Rectangle<float> r) const
{
    auto& p = own (ids::threshold);
    Handle h;
    h.area = juce::Rectangle<float> (42.0f, 22.0f).withCentre ({ r.getRight() - 52.0f, juce::jmin (r.getBottom() - 8.0f, yOf (p.convertFrom0to1 (p.getValue()), r)) });
    h.name = "Threshold";
    h.y = &p;
    h.yValue = [r] (float y) { return (r.getY() + 30.0f - y) / (r.getHeight() - 30.0f) * rangeDb; };
    return { h };
}

std::vector<st::CardView::KnobSpec> CompStrip::getKnobs() const
{
    auto db = [] (float v) { return st::card::signedText (v); };
    return { { &own (ids::threshold), "Threshold", {}, false, db }, { &own (ids::ratio), "Ratio" }, { &own (ids::attack), "Attack" },
             { &own (ids::release), "Release", {}, false, {}, {}, &own (ids::releaseFast) }, { &own (ids::mix), "Mix" }, { &own (ids::outputGain), "Output", {}, true, db } };
}

void CompStrip::showStyleMenu()
{
    // with several compressors, which one the card shows comes first
    constexpr int firstSlotItem = 1000;
    const int slot = proc.getSelectedSlot();
    juce::PopupMenu m;
    if (proc.getNumSlotsOn() > 1)
    {
        m.addSectionHeader ("Compressor");
        for (int i = 0; i < kNumSlots; ++i)
            if (proc.isSlotOn (i)) m.addItem (firstSlotItem + i, slotName (i) + "  " + getStyleInfo (proc.getStyle (i)).name, true, i == slot);
    }
    for (juce::PopupMenu::MenuItemIterator i (buildStyleMenu (proc.getStyle (slot))); i.next();) m.addItem (i.getItem());
    st::showMenu (m, this, [safe = juce::Component::SafePointer<CompStrip> (this), slot] (int id)
    {
        if (safe == nullptr || id <= 0) return;
        if (id >= firstSlotItem) safe->proc.setSelectedSlot (id - firstSlotItem);
        else safe->proc.setStyle (slot, id - 1);
        safe->tick (0.0);
    }, true);
}

} // namespace stcomp
