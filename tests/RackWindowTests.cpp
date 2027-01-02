// The window with one to four compressors: what the tiles do, and that every control belongs to the compressor that is shown.
#include "PluginEditor.h"
#include <st_shell/testing/st_gestures.h>
#include <st_shell/testing/st_test_app.h>

using namespace stcomp;
using st::testing::mouseEvent;

int runRackWindowTests (int& numChecks);

namespace
{
int checks = 0, failures = 0;
void check (bool ok, const juce::String& what)
{
    ++checks;
    if (! ok) { ++failures; std::cout << "FAIL: " << what << "\n"; }
}

std::vector<float> valuesOf (StCompProcessor& p)
{
    std::vector<float> v;
    for (auto* q : p.getParameters()) v.push_back (q->getValue());
    return v;
}

/** IDs of the parameters that are not as they were. */
juce::StringArray changedSince (StCompProcessor& p, const std::vector<float>& before)
{
    juce::StringArray ids;
    for (int i = 0; i < p.getParameters().size(); ++i)
        if (! juce::exactlyEqual (p.getParameters()[i]->getValue(), before[(size_t) i])) ids.add (dynamic_cast<juce::AudioProcessorParameterWithID*> (p.getParameters()[i])->paramID);
    return ids;
}

struct Window
{
    Window()
    {
        p.setPlayConfigDetails (2, 2, 48000.0, 512);
        p.prepareToPlay (48000.0, 512);
        open();
    }
    void open()
    {
        ed.reset();
        ed.reset (p.createEditor());
        e = dynamic_cast<StCompEditor*> (ed.get());
        e->driveFramesManually();
        frames();
    }
    void frames (int n = 60) { for (int i = 0; i < n; ++i) e->stepFrame (1.0 / 60.0); }
    float plain (const juce::String& id) { return p.apvts.getRawParameterValue (id)->load(); }
    void set (const juce::String& id, float v) { auto& q = p.param (id); q.setValueNotifyingHost (q.convertTo0to1 (v)); }
    void settle() { st::pumpMessages (0.06); }

    StCompProcessor p;
    std::unique_ptr<juce::AudioProcessorEditor> ed;
    StCompEditor* e = nullptr;
};

void drag (juce::Component& c, juce::Point<float> from, juce::Point<float> by, int mods = 0, const std::function<void()>& halfway = {})
{
    c.mouseDown (mouseEvent (c, from, 1, mods));
    for (int i = 1; i <= 10; ++i)
    {
        if (i == 6 && halfway) halfway();
        c.mouseDrag (mouseEvent (c, from + by * (0.1f * (float) i), 1, mods));
    }
    c.mouseUp (mouseEvent (c, from + by, 1, mods));
}

void testTiles()
{
    std::cout << "  tiles\n";
    Window w;
    auto& row = w.e->getSlotRow();
    const juce::Rectangle<int> knee (SlotRow::left, SlotRow::bottom - KneeView::largeSize, KneeView::largeSize, KneeView::largeSize);
    auto inWindow = [&] (juce::Component& c) { return c.getBounds() + row.getPosition(); };
    check (inWindow (row.getTile (0)) == knee, "one compressor: the knee display is where it always was");
    check (row.getTile (0).getPowerBounds().isEmpty() && row.getAddButton().isVisible() && ! row.getRoutingButton().isVisible(), "and there is a + beside it, no line");

    for (int n = 2; n <= kNumSlots; ++n)
    {
        row.getAddButton().onClick();
        w.frames();
        const auto what = juce::String (n) + " compressors: ";
        check (w.p.getNumSlotsOn() == n && w.p.getSelectedSlot() == n - 1, what + "the new one is selected");
        check (row.getRoutingButton().isVisible() && row.getAddButton().isVisible() == (n < kNumSlots), what + "the line, and a + while there is room");
        int right = 0;
        for (int i = 0; i < n; ++i)
        {
            const auto b = inWindow (row.getTile (i));
            check (b.getBottom() == SlotRow::bottom && b.getWidth() == (i == n - 1 ? KneeView::largeSize : KneeView::smallSize) && b.getX() == (i == 0 ? SlotRow::left : right + SlotRow::gap), what + "tile " + juce::String (i + 1));
            right = b.getRight();
        }
        auto& dial = *w.e->getControlPanel().getKnob (ids::threshold);
        const auto disc = dial.getBounds().toFloat() + w.e->getControlPanel().getPosition().toFloat();
        check ((float) right < disc.getCentreX() - std::sqrt (juce::square (ThresholdDial::outerRadius) - juce::square (disc.getY() + ThresholdDial::centreY - (float) SlotRow::bottom)), what + "clear of the dial");
    }

    // a click selects, and changes nothing of the sound; the power button bypasses without selecting
    auto before = valuesOf (w.p);
    st::testing::click (row.getTile (1), { 40.0f, 50.0f });
    w.frames();
    check (w.p.getSelectedSlot() == 1 && row.getTile (1).getWidth() == KneeView::largeSize && changedSince (w.p, before).isEmpty(), "a click on a small tile selects it");
    st::testing::click (row.getTile (2), row.getTile (2).getPowerBounds().getCentre());
    check (w.p.isSlotBypassed (2) && w.p.getSelectedSlot() == 1 && changedSince (w.p, before) == juce::StringArray (slotBypassId (2)), "its power button bypasses it");
    w.settle();
    w.p.undoLastStep();
    check (! w.p.isSlotBypassed (2), "one undo step");
    row.getRoutingButton().onClick();
    w.frames();
    check (w.p.isParallel() && row.getRoutingButton().getButtonText() == "Parallel", "the button in the line goes to parallel");
    row.getRoutingButton().onClick();

    // the large one is dragged as slowly as a knob
    w.e->selectSlot (1);
    w.frames();
    before = valuesOf (w.p);
    drag (row.getTile (1), { 70.0f, 90.0f }, { 60.0f, 0.0f });
    check (std::abs (w.plain (slotId (1, ids::threshold)) + 12.0f) < 0.02f, "60 px sideways are 6 dB (" + juce::String (w.plain (slotId (1, ids::threshold)), 2) + ")");
    drag (row.getTile (1), { 70.0f, 90.0f }, { 0.0f, -48.0f });
    check (changedSince (w.p, before) == juce::StringArray (slotId (1, ids::threshold), slotId (1, ids::ratio)), "and up and down is the ratio, of this one only");

    w.p.removeSlot (3);
    w.p.removeSlot (1);
    w.frames();
    check (w.p.getSelectedSlot() != 1 && ! row.getTile (1).isVisible() && inWindow (row.getTile (2)).getX() < 190, "a tile goes, the others move up, and keep their numbers");
    w.p.change (slotBypassId (0), 1.0f);
    w.p.removeSlot (2);
    w.frames();
    check (! row.getTile (0).getPowerBounds().isEmpty(), "a single one that is bypassed can be switched on again");
}

/** Every control of the window moves the shown compressor, or something of the whole rack, and nothing else. */
void testWhoseControls()
{
    std::cout << "  each compressor's controls\n";
    Window w;
    w.set (ids::threshold, -31.0f);
    for (int i = 1; i < kNumSlots; ++i) w.p.addSlot();
    w.e->openSidechain();
    for (int slot = 0; slot < kNumSlots; ++slot)
    {
        w.e->selectSlot (slot);
        w.frames();
        const auto name = slotName (slot) + ": ";
        auto& panel = w.e->getControlPanel();
        check (panel.getNumKnobs() == 12, name + "twelve knobs");
        for (auto& base : { ids::threshold, ids::ratio, ids::knee, ids::range, ids::attack, ids::release, ids::hold, ids::lookahead, ids::drive, ids::mix, ids::outputGain, ids::stereoLink })
        {
            auto* k = panel.getKnob (base);
            check (k != nullptr && k->getParameter().paramID == slotId (slot, base), name + base);
            if (k == nullptr) continue;
            const auto before = valuesOf (w.p);
            const float way = k->getParameter().getValue() > 0.5f ? 40.0f : -40.0f;
            drag (*k, k->getDialBounds().getCentre(), { 0.0f, way });
            check (changedSince (w.p, before) == juce::StringArray (slotId (slot, base)), name + "dragging " + base + " changes " + changedSince (w.p, before).joinIntoString (", "));
        }
        check (st::testing::checkGestures (*w.ed, [&] (bool ok, const juce::String& what) { if (! ok) check (false, name + what); }) > 20, name + "the knobs' gestures, also in the side chain");

        // the threshold line, by mouse and wheel
        auto& d = w.e->getLevelDisplay();
        auto before = valuesOf (w.p);
        const float from = w.plain (slotId (slot, ids::threshold));
        const auto at = d.handleBounds().getCentre();
        d.mouseWheelMove (mouseEvent (d, at), { 0.0f, 0.2f, false, false, false });
        check (std::abs (w.plain (slotId (slot, ids::threshold)) - from - 0.2f) < 0.011f, name + "a notch of the wheel on the line is 0.2 dB");
        drag (d, d.handleBounds().getCentre(), { 0.0f, 20.0f });
        drag (d, d.handleBounds().getCentre(), { 0.0f, -20.0f }, juce::ModifierKeys::shiftModifier);
        check (changedSince (w.p, before) == juce::StringArray (slotId (slot, ids::threshold)), name + "the line is its threshold");
        const float perPx = d.getRangeDb() / d.getPlot().getHeight();
        check (std::abs (w.plain (slotId (slot, ids::threshold)) - (from + 0.2f - 16.0f * perPx)) < 0.05f, name + "it stays under the pointer, and is fine with Shift");

        // the side chain's handles, and listening to them
        auto& side = w.e->getSidechainPopover()->getDisplay();
        side.tick (0.01);
        before = valuesOf (w.p);
        const auto listens = slotId (slot, ids::scListen);
        bool heard = false;
        drag (side, side.getHandleBounds (1).getCentre(), { 30.0f, -12.0f }, juce::ModifierKeys::altModifier, [&] { heard = w.plain (listens) > 0.5f; });
        check (heard && w.plain (listens) < 0.5f, name + "a handle dragged with Alt is listened to, until it is let go");
        auto moved = changedSince (w.p, before);
        for (int i = 0; i < slot; ++i) moved.removeString (slotId (i, ids::scListen));
        check (moved == juce::StringArray (slotId (slot, ids::scBellFreq), slotId (slot, ids::scBellGain)), name + "the bell's handle");
        side.tick (0.01);
        side.mouseMove (mouseEvent (side, side.getHandleBounds (0).getCentre()));
        const auto phones = side.getListenBounds (0).getCentre();
        side.mouseMove (mouseEvent (side, phones));
        side.mouseDown (mouseEvent (side, phones));
        check (w.plain (listens) > 0.5f, name + "the headphones listen");
        side.mouseUp (mouseEvent (side, phones));
        check (w.plain (listens) > 0.5f, name + "a click keeps them on");
        int listening = 0;
        for (int i = 0; i < kNumSlots; ++i) listening += w.plain (slotId (i, ids::scListen)) > 0.5f ? 1 : 0;
        check (listening == 1, name + "only one compressor is listened to");
    }
}

void testSelection()
{
    std::cout << "  selection, undo, A/B\n";
    Window w;
    w.p.addSlot();
    w.p.addSlot();
    w.e->selectSlot (2);
    w.settle();
    w.p.change (slotId (2, ids::ratio), 9.0f);
    w.e->selectSlot (0);
    w.frames();
    w.settle();
    w.p.undoLastStep();
    w.frames();
    check (w.p.getSelectedSlot() == 2 && w.e->getControlPanel().getKnob (ids::ratio)->getParameter().paramID == "c3_ratio", "undo shows the compressor it has changed");
    w.e->selectSlot (1);
    w.p.redoLastStep();
    w.frames();
    check (w.p.getSelectedSlot() == 2, "redo too");

    // what is held stays with the compressor it began on
    w.e->selectSlot (0);
    w.frames();
    auto before = valuesOf (w.p);
    auto& d = w.e->getLevelDisplay();
    drag (d, d.handleBounds().getCentre(), { 0.0f, 40.0f }, 0, [&] { w.p.setSelectedSlot (1); w.frames (3); });
    check (changedSince (w.p, before) == juce::StringArray (ids::threshold), "a drag goes on when another compressor is selected");
    w.frames();
    check (w.e->getControlPanel().getKnob (ids::threshold)->getParameter().paramID == "c2_threshold", "which is shown after that");

    // a text that is being typed
    w.e->selectSlot (0);
    w.frames();
    before = valuesOf (w.p);
    auto* k = w.e->getControlPanel().getKnob (ids::ratio);
    k->showTextEntry();
    if (auto* field = st::testing::openField (*k)) field->setText ("7.5", false);
    w.e->selectSlot (1);
    check (changedSince (w.p, before) == juce::StringArray (ids::ratio) && std::abs (w.plain (ids::ratio) - 7.5f) < 0.01f, "a typed value goes to the compressor it was typed for");

    // A/B with another number of compressors, Delta stays as it is
    w.settle();
    w.p.ab.copyActiveToOther();
    w.p.removeSlot (1);
    w.p.removeSlot (2);
    w.set (ids::delta, 1.0f);
    w.settle();
    w.p.ab.toggle();
    w.frames();
    check (w.p.getNumSlotsOn() == 3 && w.plain (ids::delta) > 0.5f, "A/B goes to another number of compressors, and leaves Delta on");
    w.p.ab.toggle();
    w.frames();
    check (w.p.getNumSlotsOn() == 1 && w.p.getSelectedSlot() == 0 && w.e->getControlPanel().getKnob (ids::mix)->getParameter().paramID == ids::mix, "and back to one");

    // a window on a rack writes nothing
    w.p.addSlot();
    w.settle();
    w.p.undoManager.clearUndoHistory();
    before = valuesOf (w.p);
    w.open();
    w.settle();
    check (changedSince (w.p, before).isEmpty() && ! w.p.undoManager.canUndo(), "opening the window changes nothing");
    check (w.e->getControlPanel().getKnob (ids::mix)->getParameter().paramID == "c2_mix", "and shows the compressor that was selected");
}

st::ToggleChip* chip (juce::Component& root, const juce::String& id)
{
    if (auto* c = dynamic_cast<st::ToggleChip*> (&root); c != nullptr && c->getParameter().paramID == id) return c;
    for (auto* child : root.getChildren()) if (auto* c = chip (*child, id)) return c;
    return nullptr;
}

void testSwitches()
{
    std::cout << "  Auto Gain, Delta, Release, the side chain's button\n";
    Window w;
    auto press = [] (juce::Component& c) { st::testing::click (c, c.getLocalBounds().toFloat().getCentre()); };
    auto* autoGain = chip (*w.ed, ids::autoGain);
    auto* delta = chip (*w.ed, ids::delta);
    check (autoGain != nullptr && delta != nullptr, "Auto Gain and Delta are in the window");
    if (autoGain == nullptr || delta == nullptr) return;

    // a session from before there was a choice
    w.set (ids::autoGainMode, 0.0f);
    w.settle();
    const auto before = valuesOf (w.p);
    press (*autoGain);
    check (w.plain (ids::autoGain) > 0.5f && w.plain (ids::autoGainMode) > 0.5f, "Auto Gain switched on measures");
    w.settle();
    w.p.undoLastStep();
    w.settle();
    check (changedSince (w.p, before).isEmpty(), "in one undo step");
    w.p.setAutoGainMode (AutoGain::curve);
    press (*autoGain);
    press (*autoGain);
    press (*autoGain);
    check (w.plain (ids::autoGain) > 0.5f && w.plain (ids::autoGainMode) < 0.5f, "unless the estimate was asked for");

    press (*delta);
    check (w.plain (ids::delta) > 0.5f, "a click switches Delta on");
    press (*delta);
    check (w.plain (ids::delta) < 0.5f, "and off");
    const auto at = mouseEvent (*delta, delta->getLocalBounds().toFloat().getCentre());
    delta->mouseDown (at);
    juce::Thread::sleep (400);
    check (w.plain (ids::delta) > 0.5f, "held down it is on");
    delta->mouseUp (at);
    check (w.plain (ids::delta) < 0.5f, "until it is let go");

    auto* release = w.e->getControlPanel().getKnob (ids::release);
    drag (*release, release->getDialBounds().getCentre(), { 0.0f, 420.0f });
    const auto ms = w.p.getCompSettings().releaseMs;
    check (std::abs (w.plain (ids::release) - 5.0f) < 0.01f && ms < 4.9f && std::abs (release->getPlainValue() - ms) < 0.01f, "the Release knob goes on below 5 ms (" + juce::String (ms, 2) + " ms, \"" + release->getValueText() + "\")");

    const std::function<BarButton* (juce::Component&)> find = [&] (juce::Component& c) -> BarButton*
    {
        if (auto* b = dynamic_cast<BarButton*> (&c)) return b;
        for (auto* child : c.getChildren()) if (auto* b = find (*child)) return b;
        return nullptr;
    };
    auto* side = find (*w.ed);
    auto says = [&] (const juce::String& text) { st::pumpMessages (0.15); check (side != nullptr && side->getState() == text, "the side chain's button says \"" + text + "\""); };
    says ("");
    w.set (ids::scLowCut, 120.0f);      says ("EQ");
    w.set (ids::scExternal, 1.0f);      says ("Ext+EQ");
    w.set (ids::scLowCut, 20.0f);       says ("Ext");
    w.set (ids::scListen, 1.0f);        says ("Listen");
}

/** The window closes while something is held: every gesture ends, and what was only listened to is off again. */
void testClosedWhileHeld()
{
    std::cout << "  closed while something is held\n";
    struct Gestures : juce::AudioProcessorParameter::Listener
    {
        int open = 0;
        void parameterValueChanged (int, float) override {}
        void parameterGestureChanged (int, bool begins) override { open += begins ? 1 : -1; }
    };
    static const char* const names[] = { "a knob", "Delta", "the threshold line", "the knee", "Listen", "the side chain's bell" };
    for (int what = 0; what < 6; ++what)
    {
        Window w;
        w.p.addSlot();
        w.e->openSidechain();
        w.frames();
        Gestures g;
        for (auto* q : w.p.getParameters()) q->addListener (&g);
        juce::Component* c = nullptr;
        juce::Point<float> at;
        if (what == 0) c = w.e->getControlPanel().getKnob (ids::ratio);
        if (what == 1) c = chip (*w.ed, ids::delta);
        if (what == 2) { c = &w.e->getLevelDisplay(); at = w.e->getLevelDisplay().handleBounds().getCentre(); }
        if (what == 3) { c = &w.e->getSlotRow().getTile (1); at = { 70.0f, 90.0f }; }
        if (what == 4) c = chip (*w.ed, slotId (1, ids::scListen));
        if (what == 5) { auto& side = w.e->getSidechainPopover()->getDisplay(); side.tick (0.01); c = &side; at = side.getHandleBounds (1).getCentre(); }
        if (at.isOrigin()) at = c->getLocalBounds().toFloat().getCentre();
        c->mouseDown (mouseEvent (*c, at));
        const int held = g.open;
        w.ed.reset();
        check (held > 0 && g.open == 0, juce::String (names[what]) + ": " + juce::String (held) + " gestures while held, " + juce::String (g.open) + " afterwards");
        check (w.plain (ids::delta) < 0.5f && w.plain (slotId (1, ids::scListen)) < 0.5f, juce::String (names[what]) + ": nothing is left listening");
        for (auto* q : w.p.getParameters()) q->removeListener (&g);
    }
}

/** The wheel as it comes from the system: a handle stays in hand while it moves away from under the resting mouse. */
void testWheel()
{
    std::cout << "  the wheel under a resting mouse\n";
    Window w;
    w.p.addSlot();
    w.ed->setVisible (true);
    w.ed->addToDesktop (juce::ComponentPeer::windowIsTemporary);
    w.settle();
    w.frames();
    auto turn = [&w] (juce::Component& c, juce::Point<float> at, int notches, int mods = 0) { st::testing::turnWheel (c, at, notches, [&w] { st::pumpMessages (0.005); w.frames (2); }, mods); };
    const auto shift = (int) juce::ModifierKeys::shiftModifier;
    auto near = [] (float a, float b, float e) { return std::abs (a - b) < e; };
    const auto threshold = slotId (1, ids::threshold), low = slotId (1, ids::scLowCut), high = slotId (1, ids::scHighCut), q = slotId (1, ids::scBellQ);

    auto& level = w.e->getLevelDisplay();
    for (const int mods : { 0, shift })
    {
        w.set (threshold, -30.0f);
        w.frames();
        const auto before = valuesOf (w.p);
        turn (level, level.handleBounds().getCentre(), 60, mods);
        const float want = mods == 0 ? 12.0f : 3.0f;
        check (near (w.plain (threshold), want - 30.0f, 0.03f) && changedSince (w.p, before).size() == 1, "60 notches on the threshold are " + juce::String (want, 0) + " dB: " + juce::String (w.plain (threshold) + 30.0f, 2));
    }
    const float there = w.plain (threshold);
    turn (level, { 200.0f, 30.0f }, 5);
    check (juce::exactlyEqual (w.plain (threshold), there), "elsewhere the wheel has let go of it");

    // the side chain: each handle its own value, the next one at once
    w.e->openSidechain();
    w.frames();
    auto& side = w.e->getSidechainPopover()->getDisplay();
    for (const int mods : { 0, shift })
    {
        w.set (low, 100.0f);
        w.set (high, 6000.0f);
        w.set (slotId (1, ids::scBellFreq), 800.0f);
        w.set (slotId (1, ids::scBellGain), 6.0f);
        w.set (q, 0.5f);
        w.frames();
        const juce::String ids[] { low, q, high };
        for (const int h : { 0, 1, 2, 0 })
        {
            const auto before = valuesOf (w.p);
            auto& p = w.p.param (ids[h]);
            const float from = p.getValue();
            const int notches = h == 2 ? 20 : 60;
            turn (side, side.getHandleBounds (h).getCentre(), notches, mods);
            const float want = juce::jmin (1.0f, from + 0.005f * (float) notches * (mods == 0 ? 1.0f : 0.25f));
            const auto changed = changedSince (w.p, before);
            check (near (p.getValue(), want, 0.004f) && changed.size() == 1 && changed[0] == ids[h],
                   "handle " + juce::String (h) + ": " + juce::String (notches) + " notches turn it from " + juce::String (from, 3) + " to " + juce::String (p.getValue(), 3) + " and nothing else (" + changed.joinIntoString (", ") + ")");
        }
    }

    // the curves in the tiles have no handle for it
    const auto before = valuesOf (w.p);
    turn (w.e->getSlotRow().getTile (1), { 70.0f, 90.0f }, 5);
    check (changedSince (w.p, before).isEmpty(), "over a tile the wheel changes nothing (" + changedSince (w.p, before).joinIntoString (", ") + ")");
    w.ed->removeFromDesktop();
}

/** A text field that is only looked at, or emptied. */
void testUntouchedFields()
{
    std::cout << "  text fields left as they are\n";
    Window w;
    w.p.addSlot();
    w.e->openSidechain();
    w.frames();
    const int tried = st::testing::checkUntouchedFields (*w.ed, check);
    check (tried > 20, juce::String (tried) + " values have a text field");
}

/** The card in the multiview has the selected compressor's controls. */
void testCard()
{
    std::cout << "  the card\n";
    Window w;
    w.p.addSlot();
    w.p.addSlot();
    const auto strip = w.p.createStripView();
    auto& card = dynamic_cast<st::CardView&> (*strip);
    card.setSize (720, st::CardView::openHeight);
    for (const int slot : { 2, 0, 1 })
    {
        w.p.setSelectedSlot (slot);
        card.tick (0.02);
        int own = 0, i = 0;
        for (auto& base : { ids::threshold, ids::ratio, ids::attack, ids::release, ids::mix, ids::outputGain })
            if (auto* k = card.getKnob (i++); k != nullptr && k->getParameter().paramID == slotId (slot, base)) ++own;
        const auto handles = card.getHandlesNow();
        check (own == 6 && handles.size() == 1 && handles[0].y->paramID == slotId (slot, ids::threshold), slotName (slot) + "'s knobs and threshold");
    }
}
}

int runRackWindowTests (int& numChecks)
{
    std::cout << "The rack's window\n";
    checks = failures = 0;
    testTiles();
    testWhoseControls();
    testSelection();
    testSwitches();
    testClosedWhileHeld();
    testWheel();
    testUntouchedFields();
    testCard();
    std::cout << "  " << checks << " checks, " << failures << " failures\n";
    numChecks += checks;
    return failures;
}
