#include "Panels.h"

namespace stcomp
{

//==============================================================================
BarButton::BarButton (const juce::String& text, const juce::String& tooltip) : juce::Button (text)
{
    setTooltip (tooltip);
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

void BarButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto& t = st::Theme::get();
    const auto r = getLocalBounds().toFloat().reduced (0.5f);
    const bool lit = isLit && isLit();
    st::paint::liftedTab (g, r, 6.4f, highlighted || down, lit ? t.accent : juce::Colour());
    if (lit)
    {
        g.setColour (t.accent);
        g.fillEllipse (juce::Rectangle<float> (4.8f, 4.8f).withCentre ({ r.getX() + 11.2f, r.getCentreY() }));
    }
    g.setFont (st::fonts::semibold (12.4f));
    g.setColour (lit ? t.accent.interpolatedWith (juce::Colours::white, 0.45f) : highlighted ? t.text : t.silkInkQuiet);
    g.drawText (getButtonText(), r.translated (lit ? 4.8f : 0.0f, 0.0f), juce::Justification::centred, false);
}

//==============================================================================
PanelKnob::PanelKnob (juce::RangedAudioParameter& p, juce::UndoManager* um, const juce::String& label, float r)
    : st::Knob (p, um, label), caption (label), radius (r)
{
}

void PanelKnob::place (float centreX, float centreY, int width)
{
    const int top = (int) std::floor (centreY - radius - 3.0f), x = juce::roundToInt (centreX - (float) width * 0.5f);
    centre = { centreX - (float) x, centreY - (float) top };
    setBounds (x, top, width, juce::roundToInt (centre.y + captionDrop + (float) captionHeight * 0.5f));
    repaint();
}

void PanelKnob::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const bool hot = isShowingValue();
    style::paintKnobFace (g, centre, radius, hot ? 0.045f : 0.0f);

    const float r = radius - 4.0f, angle = style::knobAngle (getNormalised());
    g.setColour (t.accent);
    if (fromCentre && std::abs (angle) < 0.01f)
    {
        juce::Path mark;
        style::addRadial (mark, centre, 0.0f, radius - 5.2f, radius - 2.8f);
        g.strokePath (mark, juce::PathStrokeType (2.24f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    else
        style::strokeArc (g, centre, r, fromCentre ? 0.0f : -style::knobTravel, angle, 2.24f);

    g.setColour (hot ? t.text : t.silkInk);
    style::textOn (g, hot ? getParameter().getCurrentValueAsText() : caption, st::fonts::semibold (12.4f), centre.x, centre.y + captionDrop + 3.6f);
}

//==============================================================================
ThresholdDial::ThresholdDial (StCompProcessor& p)
    : st::Knob (p.param (ids::threshold), &p.undoManager, "Threshold"), proc (p), live (p.getEngine().history)
{
}

bool ThresholdDial::hitTest (int x, int y)
{
    return middle().getDistanceFrom ({ (float) x, (float) y }) <= outerRadius;
}

void ThresholdDial::childBoundsChanged (juce::Component* child)
{
    // the text field for typing a value opens over the number (st::Knob puts it at the bottom edge)
    const auto place = juce::Rectangle<int> (84, 26).withCentre ({ size / 2, juce::roundToInt (centreY - 3.0f) });
    if (child != nullptr && child->getBounds() != place) child->setBounds (place);
}

void ThresholdDial::addTick (juce::Path& p, int i) const
{
    style::addRadial (p, middle(), style::knobAngle ((float) i / (float) (numTicks - 1)), 57.6f, i % 12 == 0 ? 68.0f : 64.0f);
}

juce::Rectangle<int> ThresholdDial::tickArea (int first, int last) const
{
    juce::Path p;
    for (int i = juce::jmax (0, first); i <= juce::jmin (numTicks - 1, last); ++i) addTick (p, i);
    return p.getBounds().expanded (2.0f).getSmallestIntegerContainer();
}

void ThresholdDial::tick (double dt)
{
    live.update (dt, 0.12f);
    const float db = live.grDb;
    if (const bool up = proc.isUpward(); up != upward)
    {
        upward = up;
        sinceText = 1.0;
        repaint();
    }

    // tick i lights at i / 72 of the scale; none at rest
    const float scaled = juce::jlimit (0.0f, 1.0f, std::abs (db) / fullScaleDb) * (float) (numTicks - 1);
    const float now = std::abs (db) < 0.02f ? 0.0f : juce::jmin ((float) numTicks, scaled + juce::jmin (1.0f, scaled));
    if (std::abs (now - lit) > 0.04f || (now <= 0.0f && lit > 0.0f))
    {
        repaint (tickArea ((int) std::floor (juce::jmin (lit, now)), (int) std::ceil (juce::jmax (lit, now))));
        lit = now;
    }

    // the number changes 12 times a second at most, so it can be read
    sinceText += dt;
    if (sinceText < 1.0 / 12.0) return;
    const auto text = (upward ? "Gain " : "GR ") + juce::String (std::abs (db), 1);
    if (text == liveText) return;
    sinceText = 0.0;
    liveText = text;
    repaint (textArea());
}

void ThresholdDial::renderBase (float scale)
{
    baseScale = scale;
    const int px = juce::roundToInt ((float) size * scale);
    base = juce::Image (juce::Image::ARGB, px, px, true);
    juce::Graphics g (base);
    g.addTransform (juce::AffineTransform::scale (scale));

    const auto c = middle();
    const auto disc = juce::Rectangle<float> (2.0f * outerRadius, 2.0f * outerRadius).withCentre (c);
    juce::Path outline;
    outline.addEllipse (disc);
    juce::DropShadow (juce::Colours::black.withAlpha (0.6f), juce::roundToInt (22.0f), { 0, 8 }).drawForPath (g, outline);
    g.setColour (style::dialWell());
    g.fillEllipse (disc);
    g.setColour (juce::Colours::white.withAlpha (0.14f));
    g.drawEllipse (disc, 0.8f);

    juce::Path ticks;
    for (int i = 0; i < numTicks; ++i) addTick (ticks, i);
    g.setColour (style::dialTick());
    g.strokePath (ticks, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    style::paintKnobFace (g, c, 52.8f);
}

void ThresholdDial::paint (juce::Graphics& g)
{
    const auto value = getParameter().getCurrentValueAsText();
    still.draw (g, *this, getLocalBounds(), { value, getNormalised(), isShowingValue(), getNumChildComponents() > 0 }, [&] (juce::Graphics& p) { paintStill (p, value); });

    // the ring
    const juce::PathStrokeType tickStroke (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
    const auto gainColour = upward ? style::upColour() : style::grColour();
    if (const int whole = (int) lit; lit > 0.0f)
    {
        juce::Path on, next;
        for (int i = 0; i < whole; ++i) addTick (on, i);
        g.setColour (gainColour);
        g.strokePath (on, tickStroke);
        if (whole < numTicks)
        {
            addTick (next, whole);
            g.setColour (gainColour.withAlpha (lit - (float) whole));
            g.strokePath (next, tickStroke);
        }
    }
    stillText.draw (g, *this, textArea(), { liveText, upward }, [&] (juce::Graphics& p)
    {
        p.setColour (gainColour);
        style::textOn (p, liveText, st::fonts::semibold (11.6f), middle().x, middle().y + 54.4f);
    });
}

/** The dial itself with its value: the ring and its number touch none of that. */
void ThresholdDial::paintStill (juce::Graphics& g, const juce::String& value)
{
    const auto& t = st::Theme::get();
    const float scale = juce::jmax (1.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    if (base.isNull() || std::abs (scale - baseScale) > 0.01f) renderBase (scale);
    g.drawImage (base, getLocalBounds().toFloat());

    const auto c = middle();
    if (isShowingValue())
    {
        g.setColour (juce::Colours::white.withAlpha (0.03f));
        g.fillEllipse (juce::Rectangle<float> (104.0f, 104.0f).withCentre (c));
    }
    const float angle = style::knobAngle (getNormalised());
    g.setColour (t.accent);
    style::strokeArc (g, c, 45.6f, -style::knobTravel, angle, 3.52f);
    juce::Path mark;
    style::addRadial (mark, c, angle, 41.6f, 49.6f);
    g.setColour (t.silkMark);
    g.strokePath (mark, juce::PathStrokeType (2.08f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    if (getNumChildComponents() > 0) return;    // while a value is being typed
    g.setColour (t.text);
    style::textOn (g, value.upToFirstOccurrenceOf (" ", false, false), st::fonts::semibold (28.1f), c.x, c.y + 4.8f);
    g.setColour (t.textDim);
    style::textOn (g, "dB", st::fonts::medium (11.6f), c.x, c.y + 20.0f);
}

//==============================================================================
ControlPanel::ControlPanel (StCompProcessor& p) : proc (p)
{
    const auto& t = st::Theme::get();
    auto* um = &proc.undoManager;
    constexpr float small = 19.2f, medium = 21.6f;

    addAndMakeVisible (left);
    addAndMakeVisible (right);
    {
        auto d = std::make_unique<ThresholdDial> (proc);
        dial = d.get();
        dial->setTooltip ("Threshold: level where compression starts (also draggable in the display). The ring shows the live gain change.");
        addAndMakeVisible (*dial);
        knobs.push_back (std::move (d));
    }
    knob (left, ids::ratio, "Ratio", small, "How hard levels past the threshold are pushed back (Upward: how far quiet parts come up)");
    knob (left, ids::knee, "Knee", small, "Width of the soft transition around the threshold");
    knob (left, ids::range, "Range", small, "Most gain change the compressor may apply");
    knob (left, ids::attack, "Attack", small, "How fast gain reduction starts. Longer lets more of each transient through.");
    knob (left, ids::release, "Release", small, "How fast gain reduction recovers");
    knob (left, ids::hold, "Hold", small, "How long gain reduction waits before it starts to release");
    knob (left, ids::lookahead, "Lookahead", small, "Delays the audio so the detector sees peaks coming (adds latency)");
    knob (right, ids::drive, "Drive", medium, "Saturation after compression (pick the character above)");
    knob (right, ids::mix, "Mix", small, "Parallel compression: blend of dry and compressed signal (latency aligned)");
    knob (right, ids::outputGain, "Output", medium, "Output gain (make-up)").setFromCentre (true);
    knob (right, ids::stereoLink, "Link", small, "Stereo link: 100% = one gain for both channels");

    styleBox = std::make_unique<st::Dropdown> (proc.param (ids::style), um);
    styleBox->setGreyStyle (true);
    styleBox->setTooltip ("Style: the compressor design (modern or vintage). Each has its own detector, curve, timing and colour.");
    styleBox->buildMenu = [] (int current) { return buildStyleMenu (current); };
    styleBox->setList ({ kNumStyles, [this] { return proc.getStyle(); }, [] (int i) { return juce::String (getStyleInfo (i).name); }, [this] (int i) { proc.setStyle (0, i); } });

    character = std::make_unique<st::Dropdown> (proc.param (ids::character), um);
    character->setGreyStyle (true);
    character->setTooltip ("Saturation after the compressor: Tube (even), Diode (gritty), Tape (soft, darker), Transformer (thick lows), Bright (airy highs)");

    autoRelease = std::make_unique<st::ToggleChip> (proc.param (ids::autoRelease), um, "Auto", t.accent2);
    autoRelease->setGreyStyle (true);
    autoRelease->setTooltip ("Programme-dependent release: short peaks recover fast, sustained compression slowly");
    autoGain = std::make_unique<st::ToggleChip> (proc.param (ids::autoGain), um, "Auto Gain", t.accent2);
    autoGain->setGreyStyle (true);
    autoGain->setTooltip ("Make-up gain: as loud as the input, to compare honestly. Measured, or in older sessions estimated from the curve (and the drive)");

    sidechain.isLit = [this]
    {
        const auto s = proc.getSidechainSettings();
        auto on = [this] (const juce::String& id) { return proc.apvts.getRawParameterValue (id)->load() > 0.5f; };
        return on (ids::scExternal) || on (ids::scListen) || SidechainEq::lowCutOn (s) || SidechainEq::highCutOn (s)
               || SidechainEq::bellOn (s) || std::abs (s.gainDb) > 0.05f;
    };
    sidechain.onClick = [this] { if (onSidechain) onSidechain(); };

    setInterceptsMouseClicks (false, true);   // between and above the panels the display gets the mouse
    left.addAndMakeVisible (*styleBox);
    left.addAndMakeVisible (*autoRelease);
    for (juce::Component* c : { (juce::Component*) character.get(), (juce::Component*) autoGain.get(), (juce::Component*) &sidechain })
        right.addAndMakeVisible (c);
    startTimerHz (10);
}

PanelKnob& ControlPanel::knob (Side& side, const juce::String& id, const char* label, float radius, const char* tip)
{
    auto k = std::make_unique<PanelKnob> (proc.param (id), &proc.undoManager, label, radius);
    auto& ref = *k;
    ref.setTooltip (tip);
    side.addAndMakeVisible (ref);
    knobs.push_back (std::move (k));
    return ref;
}

st::Knob* ControlPanel::getKnob (const juce::String& id) const
{
    for (auto& k : knobs)
        if (k->getParameter().getParameterID() == id) return k.get();
    return nullptr;
}

void ControlPanel::timerCallback()
{
    const bool lit = sidechain.isLit();
    if (lit != lastLit) { lastLit = lit; sidechain.repaint(); }
    if (const int now = proc.getStyle(); now != shownStyle) { shownStyle = now; styleBox->repaint(); }
    // Drive does nothing with the Clean character: say so by dimming it
    const bool clean = proc.apvts.getRawParameterValue (ids::character)->load() < 0.5f;
    if (auto* d = getKnob (ids::drive); d != nullptr && clean != driveDimmed)
    {
        driveDimmed = clean;
        d->setAlpha (clean ? 0.42f : 1.0f);
        d->setTooltip (clean ? "Drive: pick a character above (Tube, Diode, Tape, Transformer, Bright) to use it"
                             : "Saturation after compression, in the character picked above");
    }
}

void ControlPanel::resized()
{
    dial->setBounds ((getWidth() - ThresholdDial::size) / 2, 0, ThresholdDial::size, ThresholdDial::size);
    left.setBounds (getGlassBounds (0));
    right.setBounds (getGlassBounds (1));

    auto at = [this] (const juce::String& id, float x, int width = 53) { static_cast<PanelKnob*> (getKnob (id))->place (x, 65.4f, width); };
    constexpr int tabY = 10, tabH = 22;

    styleBox->setBounds (13, tabY, 146, tabH);
    at (ids::ratio, 32.0f);
    at (ids::knee, 85.6f);
    at (ids::range, 139.2f);
    left.divider = 169.6f;
    autoRelease->setBounds (232, tabY, 45, tabH);
    at (ids::attack, 200.0f);
    at (ids::release, 254.4f);
    at (ids::hold, 308.8f);
    at (ids::lookahead, 368.0f, 64);

    character->setBounds (57, tabY, 91, tabH);
    at (ids::drive, 75.2f, 64);
    at (ids::mix, 152.0f, 64);
    autoGain->setBounds (190, tabY, 74, tabH);
    at (ids::outputGain, 227.2f, 64);
    right.divider = 289.6f;
    sidechain.setBounds (317, tabY, 97, tabH);
    at (ids::stereoLink, 365.6f, 64);
}

void ControlPanel::Side::paint (juce::Graphics& g)
{
    st::paint::fadedLine (g, { divider, 19.0f }, { divider, 99.0f }, juce::Colours::white.withAlpha (0.10f), 0.8f, 0.2f);
}

//==============================================================================
FooterBar::FooterBar (StCompProcessor& p)
    : quality (p.param (ids::quality), &p.undoManager),
      channels (p.param (ids::channelMode), &p.undoManager),
      input (p.param (ids::inputGain), &p.undoManager, "In"),
      bypass (p.param (ids::bypass), &p.undoManager, "Bypass", st::Theme::get().accent)
{
    quality.setFlatStyle (true);
    quality.setCaption ("Oversampling");
    quality.setTooltip ("Oversampling for the colour stage (style harmonics, drive): less aliasing, adds latency");
    channels.setFlatStyle (true);
    channels.setCaption ("Channels");
    channels.setTooltip ("Stereo, mid / side, or one channel only (mid, side, left or right): the others pass untouched");
    input.setFlatStyle (true);
    input.setTooltip ("Input gain into the compressor (the Mix dry signal gets it too)");
    bypass.setFlatStyle (true);
    bypass.setTooltip ("Bypass (latency compensated)");
    range.setDropdownArrow (true);
    speed.setDropdownArrow (true);

    range.onClick = [this]
    {
        juce::PopupMenu m;
        for (float r : { 24.0f, 36.0f, 48.0f, 60.0f })
            m.addItem (juce::PopupMenu::Item (juce::String ((int) r) + " dB").setTicked (std::abs (r - rangeDb) < 0.5f)
                           .setAction ([this, r] { setDisplay (r, seconds); if (onDisplayChanged) onDisplayChanged (rangeDb, seconds); }));
        st::showMenu (m, &range);
    };
    speed.onClick = [this]
    {
        juce::PopupMenu m;
        for (float s : { 2.0f, 4.0f, 8.0f, 16.0f })
            m.addItem (juce::PopupMenu::Item (juce::String ((int) s) + " s").setTicked (std::abs (s - seconds) < 0.1f)
                           .setAction ([this, s] { setDisplay (rangeDb, s); if (onDisplayChanged) onDisplayChanged (rangeDb, seconds); }));
        st::showMenu (m, &speed);
    };

    for (juce::Component* c : { (juce::Component*) &quality, (juce::Component*) &channels, (juce::Component*) &range,
                                (juce::Component*) &speed, (juce::Component*) &input, (juce::Component*) &bypass })
        addAndMakeVisible (c);
    refreshText();
}

void FooterBar::setDisplay (float r, float s)
{
    rangeDb = r;
    seconds = s;
    refreshText();
}

void FooterBar::refreshText()
{
    range.setButtonText (juce::String ((int) rangeDb) + " dB");
    range.setDimmedText ("Range  ");
    speed.setButtonText (juce::String ((int) seconds) + " s");
    speed.setDimmedText ("Time  ");
    repaint();
}

static constexpr float footerDividers[] = { 177.6f, 342.4f, 481.6f, 928.0f };

void FooterBar::paint (juce::Graphics& g)
{
    for (float x : footerDividers)
        st::paint::fadedLine (g, { x, 10.0f }, { x, 31.0f }, juce::Colours::white.withAlpha (0.09f), 0.8f, 0.2f);
}

void FooterBar::resized()
{
    const int h = getHeight() - 1;
    quality.setBounds (18, 1, 158, h);
    channels.setBounds (182, 1, 160, h);
    range.setBounds (347, 1, 135, h);
    speed.setBounds (486, 1, 108, h);
    input.setBounds (793, 1, 130, h);
    bypass.setBounds (934, 1, 110, h);
}

void FooterBar::BypassChip::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const auto font = st::fonts::semibold (14.0f);
    const float w = st::fonts::stringWidth (font, "Bypass"), x = (float) getWidth() * 0.5f, y = (float) getHeight() * 0.5f;
    if (isOn())
    {
        g.setColour (t.accent);
        g.fillEllipse (juce::Rectangle<float> (4.8f, 4.8f).withCentre ({ x - w * 0.5f - 9.0f, y + 0.3f }));
    }
    g.setColour (isOn() ? t.accent.interpolatedWith (juce::Colours::white, 0.45f) : isMouseOver() ? t.text : t.silkInkQuiet);
    style::textOn (g, "Bypass", font, x, y + 4.2f);
}

//==============================================================================
SidechainPopover::SidechainPopover (StCompProcessor& p) : frame (p), display (p)
{
    setInterceptsMouseClicks (false, true);   // the margin around the panel lets clicks through
    setWantsKeyboardFocus (true);
    frame.setBufferedToImage (true);
    frame.onClose = [this] { if (onClose) onClose(); };
    addAndMakeVisible (frame);
    addAndMakeVisible (display);
}

void SidechainPopover::resized()
{
    frame.setBounds (getLocalBounds());
    display.setBounds (frame.getContentBounds().removeFromTop (Frame::spectrumHeight));
}

SidechainPopover::Frame::Frame (StCompProcessor& p)
    : st::Popover ("Side Chain", "what the detector hears"),
      external (p.param (ids::scExternal), &p.undoManager, "External", st::Theme::get().accent2),
      listen (p.param (ids::scListen), &p.undoManager, "Listen", st::Theme::get().accent2)
{
    auto make = [this, &p] (const juce::String& id, const char* label, const char* tip)
    {
        auto k = std::make_unique<PanelKnob> (p.param (id), &p.undoManager, label, 19.2f);
        k->setFromCentre (id == ids::scGain || id == ids::scBellGain);
        k->setTooltip (tip);
        addAndMakeVisible (*k);
        knobs.push_back (std::move (k));
    };
    make (ids::scGain, "Level", "Side-chain level: more = compresses harder at the same threshold");
    make (ids::scLowCut, "Low Cut", "The detector ignores the lows below this (less pumping from bass and kick)");
    make (ids::scBellFreq, "Bell", "Frequency the detector hears more (or less) of: de-essing, focus");
    make (ids::scBellGain, "Bell Gain", "How much more (or less) the detector hears around the bell");
    make (ids::scBellQ, "Q", "Width of the bell (narrower = higher)");
    make (ids::scHighCut, "High Cut", "The detector ignores the highs above this");
    make (ids::stereoLink, "Link", "Stereo link: 100% = one gain for both channels");

    external.setGreyStyle (true);
    external.setTooltip ("Detect on the side-chain input (ducking, pumping from another track)");
    listen.setGreyStyle (true);
    listen.setTooltip ("Hear what the detector hears (the side chain after its filter)");
    addAndMakeVisible (external);
    addAndMakeVisible (listen);
}

void SidechainPopover::Frame::layoutContent (juce::Rectangle<int> c)
{
    c.removeFromTop (spectrumHeight);
    c.removeFromTop (12);
    auto chips = c.removeFromRight (96);
    external.setBounds (chips.removeFromTop (26).reduced (2, 0));
    chips.removeFromTop (8);
    listen.setBounds (chips.removeFromTop (26).reduced (2, 0));
    c.removeFromRight (10);
    const int kw = c.getWidth() / (int) knobs.size();
    for (size_t i = 0; i < knobs.size(); ++i)
        knobs[i]->place ((float) c.getX() + (float) kw * ((float) i + 0.5f), (float) c.getY() + 22.0f, kw);
}

} // namespace stcomp
