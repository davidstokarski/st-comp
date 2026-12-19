#include "Style.h"

namespace stcomp::style
{

void applyTheme()
{
    // The same graphite as ST EQ, ST Sat, ST Split and ST Sample. Two hues only, shared with ST Split: warm white for
    // everything you set, purple for what the compressor does.
    auto& t = st::Theme::get();
    t.style = st::Theme::Style::silk;             // smoked glass, lifted tabs, open knob outlines, sentence case
    t.displayTop  = juce::Colour (0xff27252c);
    t.displayGlow = juce::Colour (0xff3b3a43);
    t.bg0 = juce::Colour (0xff111013);
    t.bg1 = juce::Colour (0xff18171b);
    t.bg2 = juce::Colour (0xff1f1e23);
    t.bg3 = juce::Colour (0xff29282e);
    t.bg4 = juce::Colour (0xff36353c);
    t.stroke = juce::Colour (0xff36353b);
    t.strokeSoft = juce::Colour (0xff201f24);
    t.highlight = juce::Colour (0x12ffffff);
    t.glassPanel = juce::Colour (0xa8292830);
    t.text = juce::Colour (0xffeeedf1);
    t.textDim = juce::Colour (0xffa3a1aa);
    t.textFaint = juce::Colour (0xff8f8d97);
    t.spectrum = juce::Colour (0xffd9d7e0);       // level history and meters
    t.curve = juce::Colour (0xfff4f1f8);          // the knee curve
    t.accent = juce::Colour (0xffe6dccd);         // warm white: knobs, threshold, what is switched on
    t.accent2 = juce::Colour (0xffe6dccd);
    t.danger = juce::Colour (0xffe9857c);         // clipping and destructive states only
    t.positive = juce::Colour (0xff5b9bf0);       // upward gain
    t.warning = juce::Colour (0xffd8d04f);
}

juce::Colour grColour() { return juce::Colour (0xffa873f2); }
juce::Colour upColour() { return st::Theme::get().positive; }

juce::Colour dialWell() { const auto& t = st::Theme::get(); return t.bg0.interpolatedWith (t.bg1, 0.25f); }
juce::Colour dialTick() { const auto& t = st::Theme::get(); return t.silkTick.interpolatedWith (t.bg0, 0.15f); }

void paintBackdrop (juce::Graphics& g, juce::Rectangle<float> r, float headerHeight, float footerHeight)
{
    const auto& t = st::Theme::get();
    const float top = r.getY() + headerHeight, bottom = r.getBottom() - footerHeight;
    juce::ColourGradient base (t.displayTop, 0.0f, top, t.silkWell, 0.0f, bottom, false);
    base.addColour (0.42, t.bg1);
    base.addColour (0.75, t.bg0);
    g.setGradientFill (base);
    g.fillRect (r);

    const auto strip = t.bg0.interpolatedWith (t.bg1, 0.7f);
    g.setGradientFill (juce::ColourGradient (t.bg1.interpolatedWith (t.bg2, 0.4f), 0.0f, r.getY(), strip, 0.0f, top, false));
    g.fillRect (r.withBottom (top));
    g.setColour (juce::Colours::white.withAlpha (0.06f));
    g.fillRect (r.getX(), top, r.getWidth(), 0.8f);

    g.setColour (strip);
    g.fillRect (r.withTop (bottom));
    g.setColour (juce::Colours::white.withAlpha (0.07f));
    g.fillRect (r.getX(), bottom, r.getWidth(), 0.8f);
}

void strokeArc (juce::Graphics& g, juce::Point<float> c, float radius, float from, float to, float width)
{
    if (to < from) std::swap (from, to);
    to = juce::jmax (to, from + 0.35f / radius);
    juce::Path p;
    p.addCentredArc (c.x, c.y, radius, radius, 0.0f, from, to, true);
    g.strokePath (p, juce::PathStrokeType (width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void addRadial (juce::Path& p, juce::Point<float> c, float angle, float r0, float r1)
{
    p.startNewSubPath (c.getPointOnCircumference (r0, angle));
    p.lineTo (c.getPointOnCircumference (r1, angle));
}

void paintKnobFace (juce::Graphics& g, juce::Point<float> c, float radius, float lift)
{
    const auto& t = st::Theme::get();
    const auto light = juce::Colours::white.withAlpha (lift);
    g.setGradientFill (juce::ColourGradient (t.silkFaceTop.withAlpha (0.96f).overlaidWith (light), c.x, c.y - radius,
                                             t.silkFace.withAlpha (0.96f).overlaidWith (light), c.x, c.y + radius, false));
    g.fillEllipse (juce::Rectangle<float> (2.0f * radius, 2.0f * radius).withCentre (c));
    g.setColour (t.silkOutline);
    strokeArc (g, c, radius, -knobTravel - 0.0175f, knobTravel + 0.0175f, 1.04f);
}

void textOn (juce::Graphics& g, const juce::String& text, const juce::Font& font, float centreX, float baseline)
{
    const float w = st::fonts::stringWidth (font, text);
    juce::GlyphArrangement ga;
    ga.addLineOfText (font, text, centreX - w * 0.5f, baseline);
    ga.draw (g);
}

void paintTray (juce::Graphics& g, juce::Rectangle<float> r)
{
    const auto& t = st::Theme::get();
    juce::Path bar;
    bar.addRoundedRectangle (r.getX() + 6.0f, r.getY(), r.getWidth() - 12.0f, r.getHeight() + 20.0f, 16.0f, 16.0f, true, true, false, false);
    g.setGradientFill (juce::ColourGradient (t.bg2.withAlpha (0.92f), 0.0f, r.getY(), t.bg0.withAlpha (0.96f), 0.0f, r.getBottom(), false));
    g.fillPath (bar);
    g.saveState();
    g.reduceClipRegion (bar);
    g.setGradientFill (juce::ColourGradient (t.displayGlow.withAlpha (0.18f), r.getCentreX(), r.getY(),
                                             t.displayGlow.withAlpha (0.0f), r.getCentreX() + r.getWidth() * 0.45f, r.getY(), true));
    g.fillRect (r);
    g.restoreState();
    st::paint::fadedLine (g, { r.getX() + 24.0f, r.getY() + 0.5f }, { r.getRight() - 24.0f, r.getY() + 0.5f },
                          juce::Colours::white.withAlpha (0.10f), 1.0f, 0.18f);
}

void paintGlass (juce::Graphics& g, juce::Rectangle<float> box, float radius, float opacity)
{
    g.setColour (juce::Colours::black.withAlpha (0.32f * opacity));
    g.fillRoundedRectangle (box.translated (0.0f, 3.0f).expanded (2.0f), radius + 1.0f);
    g.setColour (st::Theme::get().glassPanel.withMultipliedAlpha (opacity));
    g.fillRoundedRectangle (box, radius);
    g.setColour (juce::Colours::white.withAlpha (0.035f * opacity));
    g.drawRoundedRectangle (box.reduced (0.5f), radius, 1.0f);
    // the top edge light: brightest in the middle, fading towards the corners
    juce::ColourGradient edge (juce::Colours::white.withAlpha (0.0f), box.getX(), 0.0f, juce::Colours::white.withAlpha (0.0f), box.getRight(), 0.0f, false);
    edge.addColour (0.25, juce::Colours::white.withAlpha (0.12f * opacity));
    edge.addColour (0.75, juce::Colours::white.withAlpha (0.12f * opacity));
    g.setGradientFill (edge);
    g.fillRect (box.getX() + radius, box.getY() + 0.5f, box.getWidth() - 2.0f * radius, 1.0f);
}

} // namespace stcomp::style
