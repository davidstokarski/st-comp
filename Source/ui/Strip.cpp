#include "Strip.h"
#include "Style.h"

namespace stcomp
{

CompStrip::CompStrip (StCompProcessor& p) : CardView (p), proc (p), history (p.getEngine().history) {}

void CompStrip::paintPicture (juce::Graphics& g, juce::Rectangle<float> r, Mode mode)
{
    const auto& t = st::Theme::get();
    const float change = history.gainDb();
    const auto live = proc.isUpward() ? style::upColour() : style::grColour();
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

    const float threshold = proc.param (ids::threshold).convertFrom0to1 (proc.param (ids::threshold).getValue());
    const float y = juce::jmin (r.getBottom() - 8.0f, yOf (threshold, r));
    st::paint::fadedLine (g, { r.getX(), y }, { r.getRight(), y }, t.accent.withAlpha (0.75f), 1.2f, 0.12f);
    st::card::pill (g, { r.getRight() - (open ? 52.0f : 26.0f), y }, t.accent, open, open, activeHandle() == 0);

    const auto foot = r.withTop (r.getBottom() - 26.0f);
    g.setGradientFill (juce::ColourGradient (t.bg1.withAlpha (0.0f), 0.0f, foot.getY(), t.bg1.withAlpha (0.9f), 0.0f, foot.getY() + 16.0f, false));
    g.fillRect (foot);
    if (! open) st::card::text (g, getStyleInfo (proc.getStyle()).name, r.getX() + 12.0f, r.getBottom() - 9.0f, 12.0f, t.text);
    st::card::text (g, amount + " dB", r.getRight() - (open ? 34.0f : 12.0f), r.getBottom() - 9.0f, 12.0f, live.interpolatedWith (juce::Colours::white, 0.35f), juce::Justification::right);
}

st::CardView::Heading CompStrip::getHeading() const
{
    const auto& info = getStyleInfo (proc.getStyle());
    return { info.name, info.family == Family::vintage ? "Vintage" : "Modern", st::Theme::get().accent, [self = const_cast<CompStrip*> (this)] { self->showStyleMenu(); } };
}

std::vector<st::CardView::Handle> CompStrip::getHandles (juce::Rectangle<float> r) const
{
    auto& p = proc.param (ids::threshold);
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
    return { { &proc.param (ids::threshold), "Threshold", {}, false, db }, { &proc.param (ids::ratio), "Ratio" }, { &proc.param (ids::attack), "Attack" },
             { &proc.param (ids::release), "Release" }, { &proc.param (ids::mix), "Mix" }, { &proc.param (ids::outputGain), "Output", {}, true, db } };
}

void CompStrip::showStyleMenu()
{
    auto m = buildStyleMenu (proc.getStyle());
    st::showMenu (m, this, [safe = juce::Component::SafePointer<CompStrip> (this)] (int id)
    {
        if (safe == nullptr || id <= 0) return;
        safe->proc.undoManager.beginNewTransaction ("Style");
        safe->setValue (safe->proc.param (ids::style), (float) (id - 1));
        safe->tick (0.0);
    }, true);
}

} // namespace stcomp
