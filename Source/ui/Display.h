#pragma once
#include "../PluginProcessor.h"
#include "HistoryRaster.h"

namespace stcomp
{

using HandleMenu = std::function<void (juce::Component&, juce::RangedAudioParameter&, std::function<void()> reset, const std::function<void (juce::PopupMenu&)>&)>;

/** The main display (level history), see HistoryRaster: input, output and gain change (reduction in purple, upward gain
    in blue) on one dB scale, newest at the right: those of the compressor that is selected, or of the plug-in while it has only
    one. The threshold is a line with the gestures of a knob along its whole length: drag, double-click to type, Cmd / Ctrl / Alt-click to
    reset, wheel, right-click for the menu. The running style is a chip at the top left; click it for the style menu.

    Its background is transparent, and it reaches below the plot, under the panels that float over it. */
class LevelDisplay : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit LevelDisplay (StCompProcessor&);
    ~LevelDisplay() override { letGo(); }       // (the window can close during a drag)

    void tick (double dt);
    /** The compressor whose levels, threshold and style it shows. Not while isHeld(): a drag stays with the one it began on. */
    void setSlot (int);
    bool isHeld() const noexcept { return dragging; }
    /** dB shown from the top (0 dB) to the bottom (-range). */
    void setRangeDb (float r) { rangeDb = r; repaint(); }
    float getRangeDb() const noexcept { return rangeDb; }
    void setSeconds (float s) { seconds = s; repaint(); }

    /** Counts up whenever the levels look different: what lies over them has something new to blur. */
    int getPictureCount() const noexcept { return pictures; }
    /** True while nothing moves in this part of it (the levels are all above). */
    bool isStillIn (juce::Rectangle<int> area) const { return raster.isStillIn (area.toFloat()); }

    void paint (juce::Graphics&) override;
    /** Drops every kept picture: the next painting draws it all anew. */
    void forgetPictures() { raster.forget(); stillScale.clear(); stillThreshold.clear(); stillChip.clear(); }
    /** Only the levels, gain change and grid, softened: the scene behind frosted glass (st::FrostPane). Costs next to
        nothing after paint(), it reuses that picture. */
    void paintScene (juce::Graphics&);

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    /** 0 dB (top) to -range (bottom), up to the live edge. */
    juce::Rectangle<float> getPlot() const;
    juce::Rectangle<float> getStyleChipBounds() const { return chip; }
    /** The threshold's pill handle. */
    juce::Rectangle<float> handleBounds() const;

    /** Opens the menu of a right-click. Only tests replace it. */
    HandleMenu openMenu = st::showParameterMenu;

private:
    StCompProcessor& proc;
    int slot = 0;
    const st::LevelHistory* heard = nullptr;
    std::unique_ptr<st::HistoryReader> reader;
    st::SmoothScroll scroll;
    HistoryRaster raster;
    float rangeDb = 48.0f, seconds = 4.0f;
    bool hoverLine = false, hoverChip = false, dragging = false;
    st::Animated lineLit, chipLit;
    float dragStartDb = 0.0f;
    st::PointerTrail trail;
    st::WheelTurn wheel;
    bool wheelOnLine = false;           // where its turn began
    st::ValueEntry valueEntry;
    float shownThreshold = 0.0f;        // only tick() moves it, and has both places painted: the parameter can change at any time, also in between
    int shownStyle = -1, pictures = 0;
    bool upward = false;                // the colour of the gain change, likewise
    juce::Rectangle<float> chip;
    int chipStyle = -1, chipSlot = -1;  // what the chip was measured for (slot -1: the only one, not written)
    float chipSlotWidth = 0.0f, chipNameWidth = 0.0f, chipAboutWidth = 0.0f;

    juce::String valueText;             // the threshold's value as outlines (it has a dark edge, so it reads on anything)
    juce::Path valueGlyphs, valueEdge;

    // what stands still over the moving levels
    st::StillPicture<std::array<float, 1>> stillScale;
    st::StillPicture<std::array<float, 3>> stillThreshold;
    st::StillPicture<std::array<float, 3>> stillChip;

    juce::String id (const juce::String& base) const { return slotId (slot, base); }
    void listenToHistory();
    int slotInChip() const noexcept { return proc.getNumSlotsOn() > 1 ? slot : -1; }
    float dbToY (float db) const;
    juce::Rectangle<float> handleAt (float db) const;
    float gridStep() const noexcept { return rangeDb <= 30.0f ? 3.0f : (rangeDb <= 50.0f ? 6.0f : 12.0f); }
    bool overHandle (juce::Point<float> p) const { return handleBounds().expanded (6.0f, 5.0f).contains (p); }
    bool overThreshold (juce::Point<float>) const;
    void showStyleMenu();
    void letGo();
    bool updateRaster();
    void layoutChip();
    juce::Rectangle<int> thresholdArea() const;
    void paintScale (juce::Graphics&);
    void paintThreshold (juce::Graphics&);
    void paintChip (juce::Graphics&);
};

//==============================================================================
/** One compressor as a tile: the transfer curve (input dB -> output dB) of its style.

    Large, for the selected one: the live detector level is a dot riding the curve; drag sideways to move the threshold, up / down to
    change the ratio. Small, for the others: a bar at the foot shows the gain change, and a click selects it. In between it eases.
    With more than one compressor it has a number, a power button that bypasses it and a menu (right-click).
    It paints only its contents: the glass it lies on is a st::FrostPane of the same size (see SlotRow). */
class KneeView : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit KneeView (StCompProcessor&, int slot = 0);
    ~KneeView() override { letGo(); }
    static constexpr int largeSize = 154, smallSize = 87;

    /** 0 = small, 1 = large; its bounds follow that (SlotRow). */
    void setGrown (float g) { if (! juce::exactlyEqual (grown, g)) { grown = g; curve.clear(); repaint(); } }
    /** The only compressor: it has no number, and looks like ST Comp did when it had one. */
    void setAlone (bool b) { if (alone != b) { alone = b; updateHelp(); repaint(); } }
    bool isHeld() const noexcept { return dragging; }
    /** The radius of the glass that it lies on. */
    float getCorner() const noexcept { return between (10.0f, 12.8f); }
    /** The power button (empty while it is the only one). */
    juce::Rectangle<float> getPowerBounds() const;
    std::function<void()> onSelect, onMenu;

    void tick (double dt);
    void forgetPictures() { still.clear(); }
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent& e) override { hover = true; mouseMove (e); }
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override { hover = overPower = false; }

private:
    StCompProcessor& proc;
    const int slot;
    st::LiveLevels live;
    float liveDb = -120.0f, grown = 1.0f, shownChange = 0.0f;
    bool alone = true, bypassed = false, overPower = false;
    CompSettings last;
    juce::Path curve;
    juce::Point<float> shownDot;
    struct Look
    {
        CompSettings settings;
        std::array<float, 2> easing;        // lit, grown
        bool alone, bypassed, overPower;
        bool operator== (const Look&) const = default;
    };
    st::StillPicture<Look> still;       // all but the dot and the bar
    bool hover = false;
    st::Animated lit;
    bool dragging = false;
    st::HeldPointer pointer;
    st::PointerTrail trail;
    juce::Point<float> trailSoFar;
    float threshold = 0.0f, ratio = 0.0f;       // 0..1, not rounded
    static constexpr float lo = -60.0f, hi = 0.0f;
    float between (float small, float large) const noexcept { return small + (large - small) * grown; }
    float headHeight() const noexcept { return between (26.0f, 33.0f); }
    juce::Rectangle<float> plotArea() const;
    juce::Rectangle<float> barArea() const;
    bool isLarge() const noexcept { return grown > 0.5f; }
    void updateHelp();
    void letGo();
    juce::Point<float> dot() const;
    void paintStill (juce::Graphics&);
    void rebuild (juce::Rectangle<float>);
};

//==============================================================================
/** Input, gain change and output meters: slim peak bars with their held values above. The gain change hangs from the
    top (0..24 dB) with a hold mark. Click to reset the held values. */
class MeterView : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit MeterView (StCompProcessor&);
    void tick (double dt);
    void forgetPictures() { still.clear(); }
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    StCompProcessor& proc;
    st::LiveLevels live;
    std::array<float, 2> in { -120.0f, -120.0f }, out { -120.0f, -120.0f };
    float gr = 0.0f, inHold = -120.0f, outHold = -120.0f, grHold = 0.0f;
    double inHoldT = 0.0, outHoldT = 0.0, grHoldT = 0.0;

    struct Shown { std::array<float, 4> level {}; float gr = 0.0f, grHold = 0.0f; std::array<int, 3> text {}; bool upward = false; } shown;
    struct Look { std::array<int, 3> text, sign; bool upward; bool operator== (const Look&) const = default; };
    st::StillPicture<Look> still;       // slots, names and numbers
    juce::Rectangle<float> barArea() const;
    Shown visible() const;
    void paintStill (juce::Graphics&, const Look&);
};

//==============================================================================
/** The side-chain filter: the detector's spectrum (before the filter, grey threads) with the filter response on top in
    warm white and three handles: low cut (drag sideways), bell (drag anywhere, wheel = Q) and high cut. The wheel moves a cut, too.
    Double-click a handle to type its frequency, Cmd / Ctrl / Alt-click to turn it off, right-click for the menu. Alt-drag one, or press
    the headphones beside its value, to hear what the detector hears. */
class SidechainDisplay : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit SidechainDisplay (StCompProcessor&, int slot = 0);
    ~SidechainDisplay() override { listenedAt = 0.0; letGo(); }     // (closed while it listens)
    void tick (double dt);
    bool isHeld() const noexcept { return dragging >= 0 || pressedListen; }
    /** The handle of the low cut (0), the bell (1) or the high cut (2), and the headphones beside its value while it is pointed at. */
    juce::Rectangle<float> getHandleBounds (int which) const { return handle (which); }
    juce::Rectangle<float> getListenBounds (int which) const { return label (which).listen; }
    void forgetPictures() { under = {}; spectrumScale = 0.0f; stillHandles.clear(); }
    void paint (juce::Graphics&) override;
    void resized() override { forgetPictures(); }
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override { hover = -1; overListen = false; repaint(); }
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    HandleMenu openMenu = st::showParameterMenu;        // (as in LevelDisplay)

private:
    StCompProcessor& proc;
    const int slot;
    st::SpectrumAnalyzer analyzer;
    SidechainSettings last;
    juce::Path response;
    juce::Image under, over, spectrum;   // see renderLayers, renderSpectrum
    float layerScale = 0.0f;
    int spectrumTop = 0;                 // the image's first row
    float spectrumScale = 0.0f;          // it was made for; 0 = there is a new one to draw
    bool spectrumShrunk = false;         // it is drawn smaller than it is
    std::vector<float> edge, across, strength;
    struct Handles
    {
        SidechainSettings settings;
        int hover, dragging;
        bool listening, overListen, noKey;
        bool operator== (const Handles&) const = default;
    };
    st::StillPicture<Handles> stillHandles;
    int hover = -1, dragging = -1;   // 0 = low cut, 1 = bell, 2 = high cut
    bool listening = false, noKey = false, overListen = false;      // as shown; noKey: External is on and nothing comes in
    bool pressedListen = false, wasListening = false, holdsListen = false;
    double listenedAt = 0.0;
    double altSince = 0.0;           // pressed with Alt, and neither moved nor held for long yet: a click resets. 0 = not
    juce::Point<float> dragStart, pressedAt;
    st::PointerTrail trail;
    st::WheelTurn wheel;
    int wheelOn = -1;                // the handle its turn began on
    st::ValueEntry valueEntry;
    struct Label { juce::String text; juce::Rectangle<float> area, listen; };
    static constexpr float minHz = 20.0f, maxHz = 20000.0f, minDb = -90.0f, maxDb = 0.0f, eqRange = 30.0f;

    void renderLayers (float scale);
    void renderSpectrum (float scale, bool shrunk);
    void paintHandles (juce::Graphics&);
    juce::Rectangle<float> plot() const;
    float hzToX (float hz) const;
    float xToHz (float x) const;
    float eqDbToY (float db) const;
    float yToEqDb (float y) const;
    juce::String id (const juce::String& base) const { return slotId (slot, base); }
    bool isOn (int which) const;
    juce::RangedAudioParameter& frequencyOf (int which) const { return proc.param (id (which == 0 ? ids::scLowCut : which == 1 ? ids::scBellFreq : ids::scHighCut)); }
    void take();
    void reset (int which);
    Label label (int which) const;
    void listen (bool);
    void letGo();
    juce::Rectangle<float> handle (int which) const;
    int handleAt (juce::Point<float>) const;
    int turnedHandle (const juce::MouseEvent&);
};

} // namespace stcomp
