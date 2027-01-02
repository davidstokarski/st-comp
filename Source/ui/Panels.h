#pragma once
#include "Display.h"

namespace stcomp
{

/** A lifted tab for the panels (not bound to a parameter), lit in warm white with a dot while it has a state.
    Opens things (the side-chain popover). */
class BarButton : public juce::Button
{
public:
    BarButton (const juce::String& text, const juce::String& tooltip);
    /** What is on, written after the name ("EQ"). */
    void setState (const juce::String& s) { if (state != s) { state = s; repaint(); } }
    const juce::String& getState() const noexcept { return state; }
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    juce::String state;
};

//==============================================================================
/** The knob of the glass panels: st::Knob with every gesture, drawn as a dark face in a thin open outline with a warm
    white value arc (a dot at the minimum). The caption turns into the value while the knob is hovered or dragged. */
class PanelKnob : public st::Knob
{
public:
    PanelKnob (juce::RangedAudioParameter&, juce::UndoManager*, const juce::String& label, float radius);
    /** The arc starts at the centre (gains), where a short mark stands for zero. */
    void setFromCentre (bool b) { fromCentre = b; repaint(); }
    /** Puts the middle of the face here (parent coordinates); the caption follows below. */
    void place (float centreX, float centreY, int width);
    void paint (juce::Graphics&) override;

private:
    const juce::String caption;
    const float radius;
    juce::Point<float> centre;
    bool fromCentre = false;
    static constexpr int captionHeight = 20;   // where st::Knob opens its text field
    static constexpr float captionDrop = 38.0f;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PanelKnob)
};

//==============================================================================
/** The large Threshold dial between the panels: an st::Knob in every gesture, with the value written in the middle.
    The 73 ticks around it are a meter (0..24 dB): lit by the live gain reduction in purple, by upward gain in blue,
    and written in the open bottom. Only the ticks and the text that change are repainted. */
class ThresholdDial : public st::Knob
{
public:
    explicit ThresholdDial (StCompProcessor&, int slot = 0);
    static constexpr int size = 200;
    static constexpr float centreY = 105.2f, outerRadius = 75.2f;

    void tick (double dt);
    void forgetPictures() { still.clear(); stillText.clear(); }
    void paint (juce::Graphics&) override;
    bool hitTest (int x, int y) override;
    void childBoundsChanged (juce::Component*) override;

private:
    StCompProcessor& proc;
    const int slot;
    st::LiveLevels live;
    static constexpr int numTicks = 73;
    static constexpr float fullScaleDb = 24.0f;
    float lit = 0.0f;                // ticks lit, with a fraction for the one that is fading in
    bool upward = false;
    juce::String liveText;
    double sinceText = 1.0;
    juce::Image base;                // shadow, disc, unlit ticks and face for one pixel scale
    float baseScale = 0.0f;
    st::StillPicture<std::tuple<juce::String, float, bool, bool>> still;      // all but what follows the gain change
    st::StillPicture<std::pair<juce::String, bool>> stillText;

    juce::Point<float> middle() const { return { (float) size * 0.5f, centreY }; }
    void renderBase (float scale);
    void paintStill (juce::Graphics&, const juce::String& value);
    juce::Rectangle<int> textArea() const { return juce::Rectangle<int> (80, 20).withCentre ({ size / 2, juce::roundToInt (centreY + 50.8f) }); }
    void addTick (juce::Path&, int index) const;
    juce::Rectangle<int> tickArea (int first, int last) const;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ThresholdDial)
};

//==============================================================================
/** The compressor controls at the bottom of the window: what sits on the two glass panels (style and timing left,
    colour, output and side chain right) and the Threshold dial between them, all of the compressor that is selected. The frosted
    glass itself belongs to the editor (getGlassBounds), which also calls tick() every frame. */
class ControlPanel : public juce::Component, private juce::Timer
{
public:
    explicit ControlPanel (StCompProcessor&);
    ~ControlPanel() override { stopTimer(); }
    static constexpr int height = 200;
    static constexpr float glassRadius = 16.0f;

    void tick (double dt);
    /** Binds the controls to another compressor; the ones before fade out over them. Not while one of them isHeld(). */
    void setSlot (int);
    bool isHeld() const { return isMouseButtonDown (true); }
    void forgetPictures() { dial->forgetPictures(); left.repaint(); right.repaint(); }
    void resized() override;

    std::function<void()> onSidechain;
    /** Where the side-chain popover should point (local coordinates of this panel). */
    juce::Rectangle<int> getSidechainAnchor() const { return sidechain.getBounds() + right.getPosition(); }
    /** The two sheets of glass, 0 = left, 1 = right (local coordinates of this panel). */
    static juce::Rectangle<int> getGlassBounds (int side) { return { side == 0 ? 16 : 576, 71, 448, 119 }; }
    /** The knob of the compressor that is shown, by the ID that the first one's parameter has. */
    st::Knob* getKnob (const juce::String& paramId) const;
    int getNumKnobs() const noexcept { return (int) knobs.size(); }

private:
    /** The controls of one sheet of glass, cached as an image: the live dial next to them never redraws them. */
    struct Side : public juce::Component
    {
        Side() { setBufferedToImage (true); }
        float divider = 0.0f;
        void paint (juce::Graphics&) override;
    };

    /** Auto Gain belongs to the whole rack. A click goes through StCompProcessor::setAutoGain. */
    struct AutoGainChip : public st::ToggleChip
    {
        explicit AutoGainChip (StCompProcessor&);
        void mouseUp (const juce::MouseEvent&) override;
        void showGain();
        StCompProcessor& proc;
        int shown = -10000;
    };
    /** The panel as it was before another compressor was selected. */
    struct Ghost : public juce::Component
    {
        Ghost() { setInterceptsMouseClicks (false, false); }
        void paint (juce::Graphics& g) override { g.drawImage (picture, getLocalBounds().toFloat()); }
        juce::Image picture;
        float left = 0.0f;
    };

    StCompProcessor& proc;
    int slot = 0;
    Side left, right;
    std::vector<std::unique_ptr<st::Knob>> knobs;
    ThresholdDial* dial = nullptr;   // one of the knobs
    std::unique_ptr<st::Dropdown> styleBox, character;
    std::unique_ptr<st::ToggleChip> autoRelease;
    AutoGainChip autoGain { proc };
    Ghost ghost;
    BarButton sidechain { "Side Chain", "What the detector hears: an external input, filters, listen and stereo link" };
    bool driveDimmed = false;
    int shownStyle = -1;

    void build();
    void placeSidechain();
    juce::String sidechainState() const;
    PanelKnob& knob (Side&, const juce::String& id, const char* label, float radius, const char* tip);
    void timerCallback() override;
};

//==============================================================================
/** Bottom strip: oversampling, channel mode, display range / time, input and rack output gain, Delta, bypass. */
class FooterBar : public juce::Component
{
public:
    explicit FooterBar (StCompProcessor&);
    std::function<void (float rangeDb, float seconds)> onDisplayChanged;
    void setDisplay (float rangeDb, float seconds);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    st::Dropdown quality, channels;
    st::FlatButton range { "", "Level display range" }, speed { "", "How much time the level display shows" };
    st::NumberBox input, output;
    /** Plain text; a small light comes on in front of it. */
    struct LightChip : public st::ToggleChip
    {
        LightChip (juce::RangedAudioParameter&, juce::UndoManager*, const juce::String& text);
        void paint (juce::Graphics&) override;
        const juce::String name;
    } delta, bypass;
    float rangeDb = 48.0f, seconds = 4.0f;
    void refreshText();
};

//==============================================================================
/** Side-chain detail: what the detector hears and its filter (SidechainDisplay), side-chain level, filter knobs,
    stereo link, External input and Listen.

    The popover itself is cached as an image and the live spectrum lies on top of it as a neighbour, not a child: a
    cached component that contains something moving is drawn again as a whole in every frame. */
class SidechainPopover : public juce::Component
{
public:
    explicit SidechainPopover (StCompProcessor&, int slot = 0);
    static constexpr int panelWidth = 620, panelHeight = 316;

    /** Called on the close button and Esc. The owner should delete the popover (asynchronously). */
    std::function<void()> onClose;
    void tick (double dt) { display.tick (dt); }
    bool isHeld() const { return display.isHeld() || isMouseButtonDown (true); }
    SidechainDisplay& getDisplay() noexcept { return display; }
    void forgetPictures() { display.forgetPictures(); frame.repaint(); }

    void resized() override;
    bool keyPressed (const juce::KeyPress& k) override { return frame.keyPressed (k); }

private:
    struct Frame : public st::Popover
    {
        Frame (StCompProcessor&, int slot);
        static constexpr int spectrumHeight = 172;
        std::vector<std::unique_ptr<PanelKnob>> knobs;
        st::ToggleChip external;
        /** Only one compressor is listened to. */
        struct ListenChip : public st::ToggleChip
        {
            ListenChip (StCompProcessor&, int slot);
            void mouseDown (const juce::MouseEvent&) override;
            StCompProcessor& proc;
            const int slot;
        } listen;
        void layoutContent (juce::Rectangle<int>) override;
    };
    Frame frame;
    SidechainDisplay display;
};

} // namespace stcomp
