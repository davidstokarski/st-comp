#include "Strip.h"

namespace stcomp
{

namespace
{
    constexpr int styleWidth = 104;
}

CompStrip::CompStrip (StCompProcessor& p) : proc (p), reader (p.getEngine().history, 1024, 260.0f)
{
    const auto& t = st::Theme::get();
    auto make = [&] (const juce::String& id, const char* label)
    {
        auto k = std::make_unique<st::Knob> (proc.param (id), &proc.undoManager, label);
        k->setSize (st::Knob::Size::small);
        k->setColour (t.accent);
        addAndMakeVisible (*k);
        knobs.push_back (std::move (k));
    };
    make (ids::threshold, "Thresh");
    make (ids::ratio, "Ratio");
    make (ids::attack, "Attack");
    make (ids::release, "Release");
    make (ids::mix, "Mix");
    make (ids::outputGain, "Out");
    startTimerHz (30);
}

CompStrip::~CompStrip() { stopTimer(); }

int CompStrip::knobWidth (int h) { return juce::jlimit (52, 64, juce::roundToInt ((float) h * 0.38f)); }
int CompStrip::historyWidth (int h) { return juce::jlimit (100, 220, juce::roundToInt ((float) h * 1.1f)); }

int CompStrip::widthFor (int height)
{
    return styleWidth + historyWidth (height) + 12 + 6 * knobWidth (height) + 14;
}

void CompStrip::resized()
{
    auto r = getLocalBounds();
    styleArea = r.removeFromLeft (styleWidth);
    powerArea = juce::Rectangle<int> (styleArea.getX() + 4, styleArea.getY() + 4, 20, 20);
    historyArea = r.removeFromLeft (historyWidth (getHeight())).reduced (0, 6);
    r.removeFromLeft (12);
    const int kw = knobWidth (getHeight());
    const int kh = juce::jmin (r.getHeight() - 8, kw + 18);
    auto row = r.withSizeKeepingCentre (kw * (int) knobs.size(), kh).withX (r.getX());
    for (auto& k : knobs) k->setBounds (row.removeFromLeft (kw));
}

void CompStrip::timerCallback()
{
    // strongest gain change since the last tick, held then released smoothly (readable at 30 fps)
    const auto peak = reader.peakOfNewest (reader.update());
    scroll.update (1.0 / 30.0, reader.end(), reader.getFrameRate());
    gr = std::abs (peak.grDb) > std::abs (gr) ? peak.grDb : gr + 0.25f * (peak.grDb - gr);
    repaint (historyArea.expanded (2));
    repaint (styleArea);
}

void CompStrip::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    g.setColour (t.bg1);
    g.fillRect (getLocalBounds());

    const bool bypassed = proc.apvts.getRawParameterValue (ids::bypass)->load() > 0.5f;
    st::icons::draw (g, st::icons::Icon::power, powerArea.toFloat().reduced (3.0f), bypassed ? t.warning : t.silkInkQuiet, 1.4f);

    // style + live gain change
    const auto& info = getStyleInfo (proc.getStyle());
    auto sa = styleArea.toFloat().reduced (8.0f, 8.0f).withTrimmedTop (18.0f);
    {
        const auto row = sa.removeFromTop (20.0f);
        const auto font = st::fonts::semibold (14.0f);
        const auto ink = t.accent.interpolatedWith (juce::Colours::white, 0.2f);
        const float w = st::fonts::stringWidth (font, info.name), x = row.getCentreX() - 0.5f * (w + 13.0f);
        g.setFont (font);
        g.setColour (ink);
        g.drawText (info.name, row.withX (x).withWidth (w + 4.0f), juce::Justification::centredLeft, false);
        st::paint::menuArrow (g, { x + w + 9.5f, row.getCentreY() }, ink, 7.0f);
    }
    g.setFont (st::fonts::medium (11.0f));
    g.setColour (t.textFaint);
    g.drawText (info.family == Family::vintage ? "Vintage" : "Modern", sa.removeFromTop (14.0f), juce::Justification::centred, false);
    if (sa.getHeight() >= 16.0f)
    {
        g.setFont (st::fonts::semibold (12.0f));
        g.setColour (std::abs (gr) > 0.05f ? style::gainColour (gr) : t.textFaint);
        g.drawText ((gr > 0.05f ? "+" : "") + st::params::formatDb (gr, 1, true, false), sa.removeFromTop (18.0f).translated (0.0f, 2.0f), juce::Justification::centred, false);
    }

    // history: the window's display in small, 3 seconds and 48 dB
    const auto h = historyArea.toFloat();
    HistoryRaster::Layout l;
    l.area = h;
    l.rangeDb = 48.0f;
    l.zeroY = h.getY() + 4.0f;
    l.pxPerDb = (h.getHeight() - 8.0f) / l.rangeDb;
    l.threadFloor = h.getBottom();
    l.fadeFrom = h.getY() + h.getHeight() * 0.6f;
    l.fadeTo = h.getBottom();
    l.bodyTop = h.getY();
    l.bodyBottom = h.getBottom();
    l.gainDepth = h.getHeight() * 0.3f;
    l.leftFade = h.getWidth() * 0.12f;
    l.rightFade = h.getWidth() * 0.06f;
    l.unit = 0.7f;
    l.columnPx = 2.0f;
    l.outputThreads = 3;
    l.gainThreads = 4;
    l.gridStepDb = 12.0f;
    l.gain = proc.isUpward() ? style::upColour() : style::grColour();
    raster.set (reader, scroll.getPosition(), 3.0 * reader.getFrameRate() / (double) juce::jmax (1.0f, h.getWidth()), l);
    raster.draw (g, *this);

    const float ty = l.zeroY + l.pxPerDb * juce::jlimit (0.0f, l.rangeDb, -proc.apvts.getRawParameterValue (ids::threshold)->load());
    st::paint::fadedLine (g, { h.getX(), ty }, { h.getRight(), ty }, t.accent.withAlpha (0.8f), 1.1f, 0.12f);
}

void CompStrip::mouseMove (const juce::MouseEvent& e)
{
    setMouseCursor (styleArea.contains (e.getPosition()) ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

void CompStrip::mouseDown (const juce::MouseEvent& e)
{
    if (powerArea.expanded (2).contains (e.getPosition()))
    {
        auto& p = proc.param (ids::bypass);
        p.beginChangeGesture();
        p.setValueNotifyingHost (p.getValue() > 0.5f ? 0.0f : 1.0f);
        p.endChangeGesture();
        repaint();
        return;
    }
    if (! styleArea.contains (e.getPosition())) return;

    // native menu at the mouse (works for remote views too)
    auto m = buildStyleMenu (proc.getStyle());
    st::showMenu (m, this, [safe = juce::Component::SafePointer<CompStrip> (this)] (int id)
    {
        if (safe == nullptr || id <= 0) return;
        auto& p = safe->proc.param (ids::style);
        safe->proc.undoManager.beginNewTransaction ("Style");
        p.beginChangeGesture();
        p.setValueNotifyingHost (p.convertTo0to1 ((float) (id - 1)));
        p.endChangeGesture();
        safe->repaint();
    }, true);
}

} // namespace stcomp
