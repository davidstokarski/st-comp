#pragma once
#include "../PluginProcessor.h"
#include "Style.h"

namespace stcomp
{

/** A level history drawn as fine threads: the input as a soft grey body with a faint edge, the output as one clear line
    with fainter lines nested below it, and the gain change hanging from 0 dB as nested threads with a soft fill and
    glow. Everything fades out at the left, at the live (right) edge and towards the bottom; nothing stops abruptly.

    It writes the pixels itself, column by column, into one image at the display's resolution: the whole picture is a
    function of x, so some twenty soft lines, fills and fades cost a fraction of what stroking paths would. */
class HistoryRaster
{
public:
    /** Where things go, in the coordinates of the component that draws it. */
    struct Layout
    {
        juce::Rectangle<float> area;                  // what the image covers; newest at its right edge
        float zeroY = 0.0f, pxPerDb = 1.0f;           // y of 0 dB; px down per dB
        float threadFloor = 0.0f;                     // the nested output lines lean towards this y
        float fadeFrom = 0.0f, fadeTo = 1.0f;         // the levels fade out between these two y
        float bodyTop = 0.0f, bodyBottom = 1.0f;      // the input body thins out between these two y
        float gainDepth = 1.0f;                       // the fill of the gain change thins out over this many px
        float leftFade = 1.0f, rightFade = 1.0f;      // px
        float unit = 1.0f;                            // width of a fine line (px); glow and outlines follow it
        float columnPx = 3.0f;                        // how many px one point of the lines stands for
        int outputThreads = 5, gainThreads = 8;       // nested lines besides the main one
        float gridStepDb = 0.0f, rangeDb = 48.0f;     // faint lines every so many dB, and at 0 dB (0 = none)
        juce::Colour gain;

        bool operator== (const Layout&) const noexcept;
    };

    /** The history as it stands at display position `position` (absolute frame index, see st::SmoothScroll), with
        `framesPerPixel` frames to a px. Cheap: the pixels are only written when it is drawn, and only once. */
    void set (const st::HistoryReader&, double position, double framesPerPixel, const Layout&);

    /** `owner` = the component being painted (its place on the pixel grid keeps the fine lines sharp). */
    void draw (juce::Graphics&, const juce::Component& owner);
    /** The same picture averaged down to a few px, only where the graphics' clip is: for what is blurred anyway. */
    void drawSoft (juce::Graphics&, const juce::Component& owner);

private:
    const st::HistoryReader* reader = nullptr;
    Layout layout;
    double position = 0.0, framesPerPixel = 1.0;
    bool dirty = true;

    juce::Image image;
    float scale = 0.0f;                 // image px per px
    juce::Point<float> phase;           // where the component starts between two device px
    juce::Point<int> origin;            // device px from the component's corner to the image's

    struct Point { float in, out, gain; };
    std::vector<Point> points, slopes;
    std::vector<float> in, out, gain, presence, edge, gridEdge, softIn, softGain, line;   // one per pixel column
    std::vector<float> glow, glowScratch, glowRow[2], rowFade;
    int glowW = 0, glowH = 0;
    float glowCell = 1.0f;

    void prepare (juce::Graphics&, const juce::Component&);
    bool sample();
    void render();
    void renderGlow();
    float toImageY (float y) const noexcept { return y * scale + phase.y - (float) origin.y; }
    float levelFade (float imageY) const noexcept;
};

//==============================================================================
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

    void paint (juce::Graphics&) override;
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
    float shownThreshold = 0.0f;
    int shownStyle = -1;
    juce::Rectangle<float> chip;

    juce::String valueText;             // the threshold's value as outlines (it has a dark edge, so it reads on anything)
    juce::Path valueGlyphs, valueEdge;

    float dbToY (float db) const;
    float gridStep() const noexcept { return rangeDb <= 30.0f ? 3.0f : (rangeDb <= 50.0f ? 6.0f : 12.0f); }
    bool overHandle (juce::Point<float> p) const { return handleBounds().expanded (6.0f, 5.0f).contains (p); }
    bool overThreshold (juce::Point<float>) const;
    void showStyleMenu();
    void updateRaster();
    void layoutChip();
    void repaintPlot();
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
    bool hover = false, dragging = false;
    st::Animated lit;
    float startThreshold = 0.0f, startRatioNorm = 0.0f;
    static constexpr float lo = -60.0f, hi = 0.0f;
    juce::Rectangle<float> plotArea() const;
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
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    StCompProcessor& proc;
    st::LiveLevels live;
    std::array<float, 2> in { -120.0f, -120.0f }, out { -120.0f, -120.0f };
    float gr = 0.0f, inHold = -120.0f, outHold = -120.0f, grHold = 0.0f;
    double inHoldT = 0.0, outHoldT = 0.0, grHoldT = 0.0;

    struct Shown { std::array<float, 4> level {}; float gr = 0.0f, grHold = 0.0f; std::array<int, 3> text {}; bool upward = false; } shown;
    juce::Rectangle<float> barArea() const;
    Shown visible() const;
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
    void paint (juce::Graphics&) override;
    void resized() override { under = {}; }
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
    int hover = -1, dragging = -1;   // 0 = low cut, 1 = bell, 2 = high cut
    static constexpr float minHz = 20.0f, maxHz = 20000.0f, minDb = -90.0f, maxDb = 0.0f, eqRange = 30.0f;

    void renderLayers (float scale);
    void renderSpectrum (float scale);
    juce::Rectangle<float> plot() const;
    float hzToX (float hz) const;
    float xToHz (float x) const;
    float eqDbToY (float db) const;
    float yToEqDb (float y) const;
    juce::Rectangle<float> handle (int which) const;
    int handleAt (juce::Point<float>) const;
};

} // namespace stcomp
