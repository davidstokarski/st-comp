#pragma once
#include "../PluginProcessor.h"
#include "HistoryRaster.h"

namespace stcomp
{

/** The main display (level history), see HistoryRaster: input, output and gain change (reduction in purple, upward gain
    in blue) on one dB scale, newest at the right. The threshold is a line you drag (anywhere on it, or by its pill
    handle); on the handle a double-click types a value and Cmd / Ctrl / Alt-click resets, like a knob. The running style is a chip at the top left; click it for the style menu.

    Its background is transparent, and it reaches below the plot, under the panels that float over it. */
class LevelDisplay : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit LevelDisplay (StCompProcessor&);

    void tick (double dt);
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

    /** Double-click on the handle: the owner opens a text field for the threshold (on the centre dial). */
    std::function<void()> onTypeThreshold;

private:
    StCompProcessor& proc;
    st::HistoryReader reader;
    st::SmoothScroll scroll;
    HistoryRaster raster;
    float rangeDb = 48.0f, seconds = 4.0f;
    bool hoverLine = false, hoverChip = false, dragging = false;
    st::Animated lineLit, chipLit;
    float dragStartDb = 0.0f, dragStartY = 0.0f;
    float shownThreshold = 0.0f;        // only tick() moves it, and has both places painted: the parameter can change at any time, also in between
    int shownStyle = -1, pictures = 0;
    bool upward = false;                // the colour of the gain change, likewise
    juce::Rectangle<float> chip;
    int chipStyle = -1;                 // what the chip was measured for
    float chipNameWidth = 0.0f, chipAboutWidth = 0.0f;

    juce::String valueText;             // the threshold's value as outlines (it has a dark edge, so it reads on anything)
    juce::Path valueGlyphs, valueEdge;

    // what stands still over the moving levels
    st::StillPicture<std::array<float, 1>> stillScale;
    st::StillPicture<std::array<float, 3>> stillThreshold;
    st::StillPicture<std::array<float, 2>> stillChip;

    float dbToY (float db) const;
    juce::Rectangle<float> handleAt (float db) const;
    float gridStep() const noexcept { return rangeDb <= 30.0f ? 3.0f : (rangeDb <= 50.0f ? 6.0f : 12.0f); }
    bool overHandle (juce::Point<float> p) const { return handleBounds().expanded (6.0f, 5.0f).contains (p); }
    bool overThreshold (juce::Point<float>) const;
    void showStyleMenu();
    bool updateRaster();
    void layoutChip();
    juce::Rectangle<int> thresholdArea() const;
    void paintScale (juce::Graphics&);
    void paintThreshold (juce::Graphics&);
    void paintChip (juce::Graphics&);
};

//==============================================================================
/** Transfer curve (input dB -> output dB) of the running style, with the live detector level as a dot riding it.
    Drag sideways to move the threshold, up / down to change the ratio. It paints only its contents: the glass it lies
    on is a st::FrostPane of the same size, placed below it by the editor. */
class KneeView : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit KneeView (StCompProcessor&);
    void tick (double dt);
    void forgetPictures() { still.clear(); }
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent&) override { hover = true; }
    void mouseExit (const juce::MouseEvent&) override { hover = false; }

private:
    StCompProcessor& proc;
    st::LiveLevels live;
    float liveDb = -120.0f;
    CompSettings last;
    juce::Path curve;
    juce::Point<float> shownDot;
    st::StillPicture<std::pair<CompSettings, float>> still;     // all but the dot
    bool hover = false, dragging = false;
    st::Animated lit;
    float startThreshold = 0.0f, startRatioNorm = 0.0f;
    static constexpr float lo = -60.0f, hi = 0.0f;
    juce::Rectangle<float> plotArea() const;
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
    warm white and three handles: low cut (drag sideways), bell (drag anywhere, wheel = Q) and high cut. Double-click a handle to turn
    it off. */
class SidechainDisplay : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit SidechainDisplay (StCompProcessor&);
    void tick (double dt);
    void forgetPictures() { under = {}; spectrumScale = 0.0f; stillHandles.clear(); }
    void paint (juce::Graphics&) override;
    void resized() override { forgetPictures(); }
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override { hover = -1; repaint(); }
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    StCompProcessor& proc;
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
        bool operator== (const Handles&) const = default;
    };
    st::StillPicture<Handles> stillHandles;
    int hover = -1, dragging = -1;   // 0 = low cut, 1 = bell, 2 = high cut
    static constexpr float minHz = 20.0f, maxHz = 20000.0f, minDb = -90.0f, maxDb = 0.0f, eqRange = 30.0f;

    void renderLayers (float scale);
    void renderSpectrum (float scale, bool shrunk);
    void paintHandles (juce::Graphics&);
    juce::Rectangle<float> plot() const;
    float hzToX (float hz) const;
    float xToHz (float x) const;
    float eqDbToY (float db) const;
    float yToEqDb (float y) const;
    juce::Rectangle<float> handle (int which) const;
    int handleAt (juce::Point<float>) const;
};

} // namespace stcomp
