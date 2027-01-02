#include "Panels.h"

namespace stcomp
{

/** What a new compressor has, not the parameter's default (that one is for old sessions). */
static float linkReset() { return 50.0f; }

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
    const bool lit = state.isNotEmpty();
    st::paint::liftedTab (g, r, 6.4f, highlighted || down, lit ? t.accent : juce::Colour());
    const auto font = st::fonts::semibold (12.4f);
    g.setFont (font);
    g.setColour (lit ? t.accent.interpolatedWith (juce::Colours::white, 0.45f) : highlighted ? t.text : t.silkInkQuiet);
    if (! lit) { g.drawText (getButtonText(), r, juce::Justification::centred, false); return; }
    // the light, the name and what is on, as one in the middle
    const float w = st::fonts::stringWidth (font, getButtonText()), more = state.isEmpty() ? 0.0f : 6.0f + st::fonts::stringWidth (font, state);
    auto text = r.withSizeKeepingCentre (11.0f + w + more + 1.0f, r.getHeight());
    const auto light = text.removeFromLeft (11.0f);
    g.drawText (getButtonText(), text, juce::Justification::centredLeft, false);
    g.setColour (t.accent);
    g.drawText (state, text, juce::Justification::centredRight, false);
    g.fillEllipse (juce::Rectangle<float> (4.8f, 4.8f).withCentre ({ light.getX() + 2.4f, r.getCentreY() }));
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

    const float r = radius - 4.0f, angle = style::knobAngle (getDialPosition());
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
    style::textOn (g, hot ? getValueText() : caption, st::fonts::semibold (12.4f), centre.x, centre.y + captionDrop + 3.6f);
}

//==============================================================================
ThresholdDial::ThresholdDial (StCompProcessor& p, int s)
    : st::Knob (p.param (slotId (s, ids::threshold)), &p.undoManager, "Threshold"), proc (p), slot (s), live (p.getEngine().getSlot (s).history)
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
    if (const bool up = proc.isUpward (slot); up != upward)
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
ControlPanel::ControlPanel (StCompProcessor& p) : proc (p), slot (p.getSelectedSlot())
{
    addAndMakeVisible (left);
    addAndMakeVisible (right);
    sidechain.onClick = [this] { if (onSidechain) onSidechain(); };
    setInterceptsMouseClicks (false, true);   // between and above the panels the display gets the mouse
    right.addAndMakeVisible (autoGain);
    right.addAndMakeVisible (sidechain);
    addChildComponent (ghost);
    build();
    startTimerHz (10);
}

void ControlPanel::setSlot (int newSlot)
{
    if (newSlot == slot) return;
    st::ValueEntry::closeAny();                         // what was typed belongs to the one before
    if (isShowing() || getWidth() > 0)
    {
        ghost.setVisible (false);
        ghost.picture = createComponentSnapshot (getLocalBounds(), true, juce::jmax (1.0f, 2.0f * juce::Component::getApproximateScaleFactorForComponent (this)));
        ghost.left = 1.0f;
    }
    slot = newSlot;
    build();
    resized();
    ghost.setAlpha (ghost.left);
    ghost.setVisible (ghost.left > 0.0f);
    ghost.toFront (false);
}

void ControlPanel::tick (double dt)
{
    dial->tick (dt);
    if (ghost.left <= 0.0f) return;
    ghost.left -= (float) dt / 0.12f;
    if (ghost.left > 0.0f) { ghost.setAlpha (ghost.left); return; }
    ghost.setVisible (false);
    ghost.picture = {};
}

/** All that belongs to one compressor: a shell control is bound to its parameter for life. */
void ControlPanel::build()
{
    const auto& t = st::Theme::get();
    auto* um = &proc.undoManager;
    constexpr float small = 19.2f, medium = 21.6f;
    dial = nullptr;
    knobs.clear();
    {
        auto d = std::make_unique<ThresholdDial> (proc, slot);
        dial = d.get();
        dial->setTooltip ("Threshold: level where compression starts (also draggable in the display). The ring shows the live gain change.");
        addAndMakeVisible (*dial);
        knobs.push_back (std::move (d));
    }
    knob (left, ids::ratio, "Ratio", small, "How hard levels past the threshold are pushed back (Upward: how far quiet parts come up)");
    knob (left, ids::knee, "Knee", small, "Width of the soft transition around the threshold");
    knob (left, ids::range, "Range", small, "Most gain change the compressor may apply");
    knob (left, ids::attack, "Attack", small, "How fast gain reduction starts. Longer lets more of each transient through.");
    knob (left, ids::release, "Release", small, "How fast gain reduction recovers. Below about 5 ms it follows single cycles of the lows and distorts: Hold helps.")
        .setLowerRange (&proc.param (slotId (slot, ids::releaseFast)));
    knob (left, ids::hold, "Hold", small, "How long gain reduction waits before it starts to release");
    knob (left, ids::lookahead, "Lookahead", small, "Delays the audio so the detector sees peaks coming (adds latency)");
    knob (right, ids::drive, "Drive", medium, "Saturation after compression (pick the character above)");
    knob (right, ids::mix, "Mix", small, "Parallel compression: blend of dry and compressed signal (latency aligned)");
    knob (right, ids::outputGain, "Output", medium, "Output gain (make-up)").setFromCentre (true);
    knob (right, ids::stereoLink, "Link", small, "Stereo link: 100% = one gain for both channels").getResetValue = linkReset;

    styleBox = std::make_unique<st::Dropdown> (proc.param (slotId (slot, ids::style)), um);
    styleBox->setGreyStyle (true);
    styleBox->setTooltip ("Style: the compressor design (modern, vintage or upward). Each has its own detector, curve, timing and colour.");
    styleBox->buildMenu = [] (int current) { return buildStyleMenu (current); };
    styleBox->setList ({ kNumStyles, [this, of = slot] { return proc.getStyle (of); }, [] (int i) { return juce::String (getStyleInfo (i).name); }, [this, of = slot] (int i) { proc.setStyle (of, i); } });
    left.addAndMakeVisible (*styleBox);

    character = std::make_unique<st::Dropdown> (proc.param (slotId (slot, ids::character)), um);
    character->setGreyStyle (true);
    character->setTooltip ("Saturation after the compressor: Tube (even), Diode (gritty), Tape (soft, darker), Transformer (thick lows), Bright (airy highs)");
    right.addAndMakeVisible (*character);

    autoRelease = std::make_unique<st::ToggleChip> (proc.param (slotId (slot, ids::autoRelease)), um, "Auto", t.accent2);
    autoRelease->setGreyStyle (true);
    autoRelease->setTooltip ("Programme-dependent release: short peaks recover fast, sustained compression slowly");
    left.addAndMakeVisible (*autoRelease);

    driveDimmed = false;
    shownStyle = -1;
    timerCallback();
}

PanelKnob& ControlPanel::knob (Side& side, const juce::String& id, const char* label, float radius, const char* tip)
{
    auto k = std::make_unique<PanelKnob> (proc.param (slotId (slot, id)), &proc.undoManager, label, radius);
    auto& ref = *k;
    ref.setTooltip (tip);
    side.addAndMakeVisible (ref);
    knobs.push_back (std::move (k));
    return ref;
}

st::Knob* ControlPanel::getKnob (const juce::String& id) const
{
    for (auto& k : knobs)
        if (k->getParameter().getParameterID() == slotId (slot, id)) return k.get();
    return nullptr;
}

/** What the side chain does, in a word or two for its button. */
juce::String ControlPanel::sidechainState() const
{
    const auto s = proc.getSidechainSettings (slot);
    auto on = [this] (const juce::String& id) { return proc.apvts.getRawParameterValue (slotId (slot, id))->load() > 0.5f; };
    if (on (ids::scListen)) return "Listen";
    const bool ext = on (ids::scExternal), eq = SidechainEq::lowCutOn (s) || SidechainEq::highCutOn (s) || SidechainEq::bellOn (s) || std::abs (s.gainDb) > 0.05f;
    return ext && eq ? "Ext+EQ" : ext ? "Ext" : eq ? "EQ" : "";
}

void ControlPanel::timerCallback()
{
    if (const auto state = sidechainState(); state != sidechain.getState() || sidechain.getWidth() == 0)
    {
        sidechain.setState (state);
        placeSidechain();
    }
    autoGain.showGain();
    if (const int now = proc.getStyle (slot); now != shownStyle) { shownStyle = now; styleBox->repaint(); }
    // Drive does nothing with the Clean character: say so by dimming it
    const bool clean = proc.apvts.getRawParameterValue (slotId (slot, ids::character))->load() < 0.5f;
    if (auto* d = getKnob (ids::drive); d != nullptr && clean != driveDimmed)
    {
        driveDimmed = clean;
        d->setAlpha (clean ? 0.42f : 1.0f);
        d->setTooltip (clean ? "Drive: pick a character above (Tube, Diode, Tape, Transformer, Bright) to use it"
                             : "Saturation after compression, in the character picked above");
    }
}

/** Over the Link knob, wider while it says what is on. */
void ControlPanel::placeSidechain()
{
    const int width = sidechain.getState().isEmpty() ? 97 : 127;
    sidechain.setBounds (365 - width / 2, 10, width, 22);
    right.repaint();
}

ControlPanel::AutoGainChip::AutoGainChip (StCompProcessor& p) : st::ToggleChip (p.param (ids::autoGain), &p.undoManager, "Auto Gain", st::Theme::get().accent2), proc (p)
{
    setGreyStyle (true);
    extendContextMenu = [this] (juce::PopupMenu& m)
    {
        const int mode = juce::roundToInt (proc.apvts.getRawParameterValue (ids::autoGainMode)->load());
        for (const auto& [value, text] : { std::pair<AutoGain, const char*> { AutoGain::measured, "Measure the loudness" }, { AutoGain::curve, "Estimate from the curve" } })
            m.addItem (juce::PopupMenu::Item (text).setTicked (mode == (int) value).setAction ([this, v = value] { proc.setAutoGainMode (v); }));
        m.addSeparator();
    };
}

void ControlPanel::AutoGainChip::mouseUp (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu()) { st::ToggleChip::mouseUp (e); return; }
    if (! getLocalBounds().contains (e.getPosition())) return;
    st::ValueEntry::closeAny();
    proc.setAutoGain (! isOn());
}

/** The make-up gain it adds right now, in its tooltip. */
void ControlPanel::AutoGainChip::showGain()
{
    const bool measured = proc.apvts.getRawParameterValue (ids::autoGainMode)->load() > 0.5f;
    const int tenths = isOn() && (measured || proc.getNumSlotsOn() == 1) ? juce::roundToInt (proc.getEngine().makeupDb.load() * 10.0f) : 9999;
    if (const int now = 2 * tenths + (measured ? 1 : 0); now == std::exchange (shown, now)) return;
    setTooltip (juce::String (measured ? "Make-up gain by measured loudness: as loud as the input, to compare honestly. At the start and after a large change it needs a few seconds." : "Make-up gain estimated from the curve and the drive. Right-click to measure it instead.")
                + (tenths != 9999 ? " Now " + st::card::signedText ((float) tenths * 0.1f) + " dB." : juce::String()));
}

void ControlPanel::resized()
{
    dial->setBounds ((getWidth() - ThresholdDial::size) / 2, 0, ThresholdDial::size, ThresholdDial::size);
    left.setBounds (getGlassBounds (0));
    right.setBounds (getGlassBounds (1));
    ghost.setBounds (getLocalBounds());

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
    autoGain.setBounds (190, tabY, 74, tabH);
    at (ids::outputGain, 227.2f, 64);
    right.divider = 289.6f;
    placeSidechain();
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
      output (p.param (ids::rackGain), &p.undoManager, "Out"),
      delta (p.param (ids::delta), &p.undoManager, "Delta"),
      bypass (p.param (ids::bypass), &p.undoManager, "Bypass")
{
    quality.setFlatStyle (true);
    quality.setCaption ("Oversampling");
    quality.setTakesWheel (false);
    quality.setTooltip ("Oversampling for the colour stage (style harmonics, drive): less aliasing, adds latency");
    channels.setFlatStyle (true);
    channels.setCaption ("Channels");
    channels.setTooltip ("Stereo, mid / side, or one channel only (mid, side, left or right): the others pass untouched");
    input.setFlatStyle (true);
    input.setTooltip ("Input gain into the compressor (the Mix dry signal gets it too)");
    output.setFlatStyle (true);
    output.setTooltip ("Output gain of the whole plug-in, after Auto Gain");
    delta.setPressAndHold (true);
    delta.setTooltip ("Delta: hear only what compression takes away (or adds), without Drive and make-up gain. Click to switch it, or press and hold to listen until you let go.");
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
                                (juce::Component*) &speed, (juce::Component*) &input, (juce::Component*) &output,
                                (juce::Component*) &delta, (juce::Component*) &bypass })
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

static constexpr float footerDividers[] = { 177.6f, 342.4f, 481.6f, 606.0f, 845.0f, 928.0f };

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
    input.setBounds (614, 1, 110, h);
    output.setBounds (726, 1, 114, h);
    delta.setBounds (850, 1, 74, h);
    bypass.setBounds (934, 1, 110, h);
}

FooterBar::LightChip::LightChip (juce::RangedAudioParameter& p, juce::UndoManager* um, const juce::String& text)
    : st::ToggleChip (p, um, text, st::Theme::get().accent), name (text)
{
    setFlatStyle (true);
}

void FooterBar::LightChip::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const auto font = st::fonts::semibold (14.0f);
    const float w = st::fonts::stringWidth (font, name), x = (float) getWidth() * 0.5f, y = (float) getHeight() * 0.5f;
    if (isOn())
    {
        g.setColour (t.accent);
        g.fillEllipse (juce::Rectangle<float> (4.8f, 4.8f).withCentre ({ x - w * 0.5f - 9.0f, y + 0.3f }));
    }
    g.setColour (isOn() ? t.accent.interpolatedWith (juce::Colours::white, 0.45f) : isMouseOver() ? t.text : t.silkInkQuiet);
    style::textOn (g, name, font, x, y + 4.2f);
}

//==============================================================================
SidechainPopover::SidechainPopover (StCompProcessor& p, int slot) : frame (p, slot), display (p, slot)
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

SidechainPopover::Frame::ListenChip::ListenChip (StCompProcessor& p, int s)
    : st::ToggleChip (p.param (slotId (s, ids::scListen)), &p.undoManager, "Listen", st::Theme::get().accent2), proc (p), slot (s)
{
    setPressAndHold (true);
}

void SidechainPopover::Frame::ListenChip::mouseDown (const juce::MouseEvent& e)
{
    st::ToggleChip::mouseDown (e);
    if (gestureActive) proc.stopListening (slot);
}

SidechainPopover::Frame::Frame (StCompProcessor& p, int slot)
    : st::Popover ("Side Chain", (p.getNumSlotsOn() > 1 ? slotName (slot) + ": " : juce::String()) + "what the detector hears"),
      external (p.param (slotId (slot, ids::scExternal)), &p.undoManager, "External", st::Theme::get().accent2),
      listen (p, slot)
{
    auto make = [this, &p, slot] (const juce::String& id, const char* label, const char* tip)
    {
        auto k = std::make_unique<PanelKnob> (p.param (slotId (slot, id)), &p.undoManager, label, 19.2f);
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
    knobs.back()->getResetValue = linkReset;

    external.setGreyStyle (true);
    external.setTooltip ("Detect on the side-chain input (ducking, pumping from another track)");
    listen.setGreyStyle (true);
    listen.setTooltip ("Hear what the detector hears (the side chain after its filter). Click to switch it, or press and hold.");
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
