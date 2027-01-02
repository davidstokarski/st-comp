#pragma once
#include "Display.h"

namespace stcomp
{

/** A lifted tab for the panels (not bound to a parameter), lit in warm white with a dot when `isLit()` says so.
    Opens things (the side-chain popover). */
class BarButton : public juce::Button
{
public:
    BarButton (const juce::String& text, const juce::String& tooltip);
    std::function<bool()> isLit;
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;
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
    explicit ThresholdDial (StCompProcessor&);
    static constexpr int size = 200;
    static constexpr float centreY = 105.2f, outerRadius = 75.2f;

    void tick (double dt);
    void forgetPictures() { still.clear(); stillText.clear(); }
    void paint (juce::Graphics&) override;
    bool hitTest (int x, int y) override;
    void childBoundsChanged (juce::Component*) override;

private:
    StCompProcessor& proc;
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
    colour, output and side chain right) and the Threshold dial between them. The frosted glass itself belongs to the
    editor (getGlassBounds), which also calls tick() every frame. */
class ControlPanel : public juce::Component, private juce::Timer
{
public:
    explicit ControlPanel (StCompProcessor&);
    ~ControlPanel() override { stopTimer(); }
    static constexpr int height = 200;
    static constexpr float glassRadius = 16.0f;

    void tick (double dt) { dial->tick (dt); }
    void forgetPictures() { dial->forgetPictures(); left.repaint(); right.repaint(); }
    void resized() override;

    std::function<void()> onSidechain;
    /** Where the side-chain popover should point (local coordinates of this panel). */
    juce::Rectangle<int> getSidechainAnchor() const { return sidechain.getBounds() + right.getPosition(); }
    /** The two sheets of glass, 0 = left, 1 = right (local coordinates of this panel). */
    static juce::Rectangle<int> getGlassBounds (int side) { return { side == 0 ? 16 : 576, 71, 448, 119 }; }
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

    StCompProcessor& proc;
    Side left, right;
    std::vector<std::unique_ptr<st::Knob>> knobs;
    ThresholdDial* dial = nullptr;   // one of the knobs
    std::unique_ptr<st::Dropdown> styleBox, character;
    std::unique_ptr<st::ToggleChip> autoRelease, autoGain;
    BarButton sidechain { "Side Chain", "Side-chain filter, external input, listen and stereo link" };
    bool lastLit = false, driveDimmed = false;
    int shownStyle = -1;

    PanelKnob& knob (Side&, const juce::String& id, const char* label, float radius, const char* tip);
    void timerCallback() override;
};

//==============================================================================
/** Bottom strip: oversampling, channel mode, display range / time, input gain, bypass. */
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
    st::NumberBox input;
    /** Plain text; a small light comes on in front of it while bypassed. */
    struct BypassChip : public st::ToggleChip
    {
        using st::ToggleChip::ToggleChip;
        void paint (juce::Graphics&) override;
    } bypass;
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
    explicit SidechainPopover (StCompProcessor&);
    static constexpr int panelWidth = 620, panelHeight = 316;

    /** Called on the close button and Esc. The owner should delete the popover (asynchronously). */
    std::function<void()> onClose;
    void tick (double dt) { display.tick (dt); }
    void forgetPictures() { display.forgetPictures(); frame.repaint(); }

    void resized() override;
    bool keyPressed (const juce::KeyPress& k) override { return frame.keyPressed (k); }

private:
    struct Frame : public st::Popover
    {
        explicit Frame (StCompProcessor&);
        static constexpr int spectrumHeight = 172;
        std::vector<std::unique_ptr<PanelKnob>> knobs;
        st::ToggleChip external, listen;
        void layoutContent (juce::Rectangle<int>) override;
    };
    Frame frame;
    SidechainDisplay display;
};

} // namespace stcomp
