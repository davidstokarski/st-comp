#include "PluginEditor.h"

using namespace stcomp;

StCompEditor::StCompEditor (StCompProcessor& p)
    : EditorBase (p, designWidth, designHeight),
      proc (p), display (p),
      row (p, display, backdropBehind()), leftGlass (display, backdropBehind()), rightGlass (display, backdropBehind()),
      meters (p), panel (p), footer (p), shownSlot (p.getSelectedSlot()), rackShown (p.getNumSlotsOn() > 1)
{
    header.setProductName ("Comp");
    header.setLogoColour (st::Theme::get().silkMark);
    header.setMultiViewCallback ([this] { toggleMultiView(); });

    auto& content = getContent();
    for (juce::Component* c : { (juce::Component*) &display, (juce::Component*) &row, (juce::Component*) &leftGlass,
                                (juce::Component*) &rightGlass, (juce::Component*) &meters, (juce::Component*) &panel, (juce::Component*) &footer })
        content.addAndMakeVisible (c);

    for (auto* glass : { &leftGlass, &rightGlass })
    {
        glass->setBehindPainter ([this] (juce::Graphics& g) { display.paintScene (g); });   // without line, chip and numbers
        glass->setBackdropStandsStill (true);
        glass->setRadius (ControlPanel::glassRadius);
        glass->setBufferedToImage (true);   // only the faint foot of the display is behind it: see onFrame
    }
    footer.setBufferedToImage (true);
    header.setBufferedToImage (true);
    header.toFront (false);

    display.onTypeThreshold = [this] { panel.getKnob (ids::threshold)->showTextEntry(); };
    panel.onSidechain = [this] { toggleSidechain(); };
    row.onSelect = [this] (int slot) { selectSlot (slot); };
    footer.onDisplayChanged = [this] (float r, float s) { setDisplay (r, s); };
    setDisplay ((float) (double) proc.uiState.getProperty ("displayRange", 48.0), (float) (double) proc.uiState.getProperty ("displaySeconds", 4.0));

    clock = std::make_unique<st::FrameClock> (display, [this] (double dt) { onFrame (dt); });
    relayout();
    row.settle();
    proc.apvts.state.addListener (this);
    if ((bool) proc.uiState.getProperty ("sidechainOpen", false)) toggleSidechain();
}

std::function<void (juce::Graphics&, juce::Rectangle<int>)> StCompEditor::backdropBehind()
{
    return [this] (juce::Graphics& g, juce::Rectangle<int>)
    {
        g.setOrigin (0, -displayY);   // the panes paint in the display's coordinates
        paintBackground (g, { 0, 0, designWidth, designHeight });
    };
}

StCompEditor::~StCompEditor()
{
    proc.apvts.state.removeListener (this);
    clock.reset();
    sidechain.reset();
    multiView.reset();
}

void StCompEditor::selectSlot (int slot)
{
    proc.setSelectedSlot (slot);
    followSelection();
}

void StCompEditor::valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier&)
{
    if (! proc.undoManager.isPerformingUndoRedo()) return;
    const auto id = tree["id"].toString();
    for (int slot = 0; slot < kNumSlots; ++slot)
        if (slot == 0 ? getSlotIds().contains (id) || id == slotBypassId (0) : id.startsWith (slotId (slot, {}))) undone |= 1u << slot;
}

/** The window shows the selected compressor, or after undo and redo one that they have changed; never while something of the one
    before is held. */
void StCompEditor::followSelection()
{
    if (const bool now = proc.getNumSlotsOn() > 1; now != std::exchange (rackShown, now)) placeSidechain();
    if (const auto changed = std::exchange (undone, 0u); changed != 0 && (changed & (1u << proc.getSelectedSlot())) == 0)
        for (int slot = 0; slot < kNumSlots; ++slot)
            if ((changed & (1u << slot)) != 0 && proc.isSlotOn (slot)) { proc.setSelectedSlot (slot); break; }

    const int slot = proc.getSelectedSlot();
    if (slot == shownSlot || display.isHeld() || row.isHeld() || panel.isHeld() || (sidechain != nullptr && sidechain->isHeld())) return;
    shownSlot = slot;
    display.setSlot (slot);
    panel.setSlot (slot);
    if (sidechain != nullptr) openSidechainFor (slot);
}

void StCompEditor::onFrame (double dt)
{
    followSelection();
    display.tick (dt);
    row.tick (dt);
    meters.tick (dt);
    panel.tick (dt);

    // the panels' glass follows the levels behind it 20 times a second, and rests when they do, or while they are all above it
    glassAge += dt;
    const int picture = display.getPictureCount();
    if (picture != panelPicture && glassAge >= 0.05)
    {
        glassAge = 0.0;
        panelPicture = picture;
        // (only down to where the blur can reach the display)
        auto refresh = [this] (st::FrostPane& glass)
        {
            glass.repaint (glass.getLocalBounds().reduced (st::FrostPane::margin).withBottom (display.getBottom() + blurReach - glass.getY()));
        };
        if (movesBehind (leftGlass, leftMoves)) refresh (leftGlass);
        if (movesBehind (rightGlass, rightMoves)) refresh (rightGlass);
    }
    if (sidechain != nullptr)
    {
        sidechain->tick (dt);
        if (sidechainFade.tick (dt, 16.0f)) placeSidechain();
    }
}

void StCompEditor::forgetPictures()
{
    display.forgetPictures();
    row.forgetPictures();
    meters.forgetPictures();
    panel.forgetPictures();
    if (sidechain != nullptr) sidechain->forgetPictures();
    for (juce::Component* c : { (juce::Component*) &leftGlass, (juce::Component*) &rightGlass, (juce::Component*) &header, (juce::Component*) &footer }) c->repaint();
    repaint();
}

/** True if a pane has to be blurred again; `moved` = the same question at the last time. */
bool StCompEditor::movesBehind (const st::FrostPane& glass, bool& moved) const
{
    const bool moves = ! display.isStillIn ((glass.getGlassBounds() - display.getPosition()).expanded (blurReach)), before = moved;
    moved = moves;
    return moves || before;
}

void StCompEditor::setDisplay (float rangeDb, float seconds)
{
    proc.uiState.setProperty ("displayRange", rangeDb, nullptr);
    proc.uiState.setProperty ("displaySeconds", seconds, nullptr);
    display.setRangeDb (rangeDb);
    display.setSeconds (seconds);
    row.levelsReplaced();
    leftGlass.repaint();
    rightGlass.repaint();
    footer.setDisplay (rangeDb, seconds);
}

void StCompEditor::toggleMultiView()
{
    if (multiView != nullptr) { multiView.reset(); return; }
    st::MultiView::Options o;
    o.leftmostKind = "ST Comp";
    multiView = std::make_unique<st::MultiView> (proc, o);
    multiView->onClose = [this]
    {
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<StCompEditor> (this)]
        {
            if (safe != nullptr && safe->multiView != nullptr) safe->toggleMultiView();
        });
    };
    getContent().addAndMakeVisible (*multiView);
    multiView->setBounds (getContent().getLocalBounds());
    multiView->toFront (true);
}

void StCompEditor::closeSidechain()
{
    sidechain.reset();
    proc.uiState.setProperty ("sidechainOpen", false, nullptr);
}

void StCompEditor::toggleSidechain()
{
    if (sidechain != nullptr) { closeSidechain(); return; }
    openSidechainFor (shownSlot);
    proc.uiState.setProperty ("sidechainOpen", true, nullptr);
    sidechainFade.snap (0.0f);
    sidechainFade.setTarget (1.0f);
    placeSidechain();
}

/** Its controls are bound to one compressor: for another one it is made anew, in the same place. */
void StCompEditor::openSidechainFor (int slot)
{
    sidechain = std::make_unique<SidechainPopover> (proc, slot);
    sidechain->onClose = [this]
    {
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<StCompEditor> (this)]
        {
            if (safe != nullptr) safe->closeSidechain();
        });
    };
    getContent().addAndMakeVisible (*sidechain);
    sidechain->toFront (true);
    if (multiView != nullptr) multiView->toFront (false);
    placeSidechain();
}

void StCompEditor::placeSidechain()
{
    if (sidechain == nullptr) return;
    // above the glass and the centre dial, whose live ring stays in view, and above the small tiles of a rack; fades + slides up
    const auto size = st::Popover::totalSize (SidechainPopover::panelWidth, SidechainPopover::panelHeight);
    const auto anchor = panel.getSidechainAnchor() + panel.getPosition();
    const int m = st::Popover::margin;
    const int x = juce::jlimit (-m + 8, meters.getX() - 24 - size.x + m, anchor.getCentreX() - size.x / 2);   // clear of the dB scale
    const int y = (rackShown ? sidechainOverTiles : panelY + 24) - size.y + m + juce::roundToInt ((1.0f - sidechainFade.current) * 10.0f);
    sidechain->setBounds (x, y, size.x, size.y);
    sidechain->setAlpha (sidechainFade.current);
}

void StCompEditor::layout (juce::Rectangle<int>)
{
    const auto all = getContent().getLocalBounds();
    display.setBounds (0, displayY, displayW, displayH);
    meters.setBounds (944, 51, 88, 453);
    row.setBounds (SlotRow::getArea());
    panel.setBounds (0, panelY, designWidth, ControlPanel::height);
    leftGlass.setGlassBounds (ControlPanel::getGlassBounds (0) + panel.getPosition());
    rightGlass.setGlassBounds (ControlPanel::getGlassBounds (1) + panel.getPosition());
    footer.setBounds (all.withTop (designHeight - footerHeight));
    placeSidechain();
    if (multiView != nullptr) multiView->setBounds (all);
}

void StCompEditor::paintBackground (juce::Graphics& g, juce::Rectangle<int> area)
{
    // static: render once per physical scale, blit afterwards (it sits behind everything that animates)
    const float pixelScale = juce::jmax (1.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    const auto full = getContent().getLocalBounds();
    if (backdrop.isNull() || std::abs (pixelScale - backdropScale) > 0.01f)
    {
        backdropScale = pixelScale;
        backdrop = juce::Image (juce::Image::RGB, juce::roundToInt ((float) full.getWidth() * pixelScale),
                                juce::roundToInt ((float) full.getHeight() * pixelScale), true);   // (its last row may be half covered)
        {
            juce::Graphics bg (backdrop);
            bg.addTransform (juce::AffineTransform::scale (pixelScale));
            style::paintBackdrop (bg, full.toFloat(), (float) headerHeight - 0.8f, (float) footerHeight);
        }
        // a trace of noise, so the long dark gradient shows no bands
        juce::Random rng (0x5717);
        juce::Image::BitmapData bd (backdrop, juce::Image::BitmapData::readWrite);
        for (int y = 0; y < bd.height; ++y)
            for (int x = 0; x < bd.width; ++x)
            {
                auto* p = bd.getPixelPointer (x, y);
                const float n = rng.nextFloat() + rng.nextFloat() - 0.5f;
                for (int c = 0; c < 3; ++c) p[c] = (juce::uint8) juce::jlimit (0, 255, (int) std::floor ((float) p[c] + n));
            }
    }
    g.setOpacity (1.0f);
    g.drawImage (backdrop, area.toFloat(), juce::RectanglePlacement::stretchToFit);
}
