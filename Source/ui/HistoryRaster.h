#pragma once
#include "PixelLines.h"

namespace stcomp
{

/** A level history drawn as fine threads: the input as a soft grey body with a faint edge, the output as one clear line
    with fainter lines nested below it, and the gain change hanging from 0 dB as nested threads with a soft fill and
    glow. Everything fades out at the left, at the live (right) edge and towards the bottom; nothing stops abruptly.

    It writes the pixels itself, column by column, into an image at the display's resolution: the whole picture is a
    function of x, so some twenty soft lines, fills and fades cost a fraction of what stroking paths would.

    Most of the picture is the same for every frame: nothing but grid lines above the levels, nothing but the input's body
    below them. Those two are pictures of their own that stay; only the rows between them are made anew, and there only the
    pixels along the lines and in the glow are worked out one by one. */
class HistoryRaster
{
public:
    /** Where things go, in the coordinates of the component that draws it. */
    struct Layout
    {
        juce::Rectangle<float> area;                  // what the picture covers; newest at its right edge
        float zeroY = 0.0f, pxPerDb = 1.0f;           // y of 0 dB; px down per dB
        float threadFloor = 0.0f;                     // the nested output lines lean towards this y
        float fadeFrom = 0.0f, fadeTo = 1.0f;         // the levels fade out between these two y
        float bodyTop = 0.0f, bodyBottom = 1.0f;      // the input body thins out between these two y
        float gainDepth = 1.0f;                       // the fill of the gain change thins out over this many px
        float leftFade = 1.0f, rightFade = 1.0f;      // px
        float unit = 1.0f;                            // width of a fine line (px); glow and outlines follow it
        float columnPx = 3.0f;                        // how many px one point of the lines stands for
        float gridStepDb = 0.0f, rangeDb = 48.0f;     // faint lines every so many dB, and at 0 dB (0 = none)
        juce::Colour gain;

        bool operator== (const Layout&) const noexcept;
    };

    /** The history as it stands at display position `position` (absolute frame index, see st::SmoothScroll), with
        `framesPerPixel` frames to a px. True if that looks different from what was drawn last (a history that scrolls but
        is empty, or the same all along, does not). The pixels are only written when it is drawn, and only once. */
    bool set (const st::HistoryReader&, double position, double framesPerPixel, const Layout&);

    /** What has to be painted again after a set() that returned true (same coordinates as the layout). */
    juce::Rectangle<int> getChangedArea() const;
    /** Works everything out anew at the next drawing. */
    void forget() { tablesReady = false; scale = 0.0f; }

    /** True if nothing that shows through glass moves inside `area` as long as this stays true: the levels are all above it, or
        faded out. */
    bool isStillIn (juce::Rectangle<float> area) const;

    /** `owner` = the component being painted (its place on the pixel grid keeps the fine lines sharp). */
    void draw (juce::Graphics&, const juce::Component& owner);
    /** The same picture averaged down to a few px, only where the graphics' clip is: for what is blurred anyway. */
    void drawSoft (juce::Graphics&, const juce::Component& owner);

private:
    static constexpr int stripWidth = 16;   // columns that are filled together
    enum Body { outside, edge, inside };    // where a stretch of rows lies: above the input's edge, on it, below it
    enum Gain { noGain, filled, glowing, filledGlowing, shaded };   // ... and in the gain change: its even fill, its glow, both, or on its edge

    const st::HistoryReader* reader = nullptr;
    Layout layout;
    double position = 0.0, framesPerPixel = 1.0;
    bool dirty = true;                  // the picture is not the one `image` holds
    uint32_t heardTo = 0, lookedTo = 0; // one past the newest frame that shows, of those looked at so far

    // fixed for a layout and a pixel scale
    bool tablesReady = false;
    float scale = 0.0f;                 // image px per px (0: never drawn yet)
    juce::Point<float> phase;           // where the component starts between two device px, roughly ...
    juce::Point<float> off;             // ... and by how much that is too far
    juce::Point<int> origin;            // device px from the component's corner to the image's
    int width = 0, height = 0;          // of the whole picture, image px
    int columns = 0;                    // width, rounded up to whole strips
    int fadeEnd = 0;                    // no levels from this row on
    struct Row { float grid, body, gain, fade; int cell; float cellPart; };
    std::vector<Row> rows;
    std::vector<float> rowFade;         // Row::fade once more, in a row
    std::array<std::vector<juce::uint32>, 2> filledColours;   // per row, of the even fill: outside and inside
    std::vector<float> gridEdge, cellPart;           // per column
    std::vector<int> cell;
    std::vector<char> evenStrip;
    juce::Image above, below;           // the whole picture if all of it were `outside`, or `inside`
    int glowW = 0, glowH = 0;
    float glowCell = 1.0f;

    // the lines, one value per pixel column
    struct Point { float in, out, gain; };
    std::vector<Point> points, slopes;
    std::vector<float> in, out, gain, presence, edgeFade;
    std::array<std::vector<float>, 5> drawn;         // in, out, gain, edgeFade and presence as the image has them
    bool any = false;
    int starts = 0;                                  // nothing left of this column: the history is younger than that
    int settled = 0, drawnSettled = 0;               // left of this one it eases in: its opacity moves along
    bool silent = false, drawnSilent = false;        // nothing to see but the line of no gain change
    juce::Range<int> band, drawnBand;                // the rows that are neither all outside nor all inside

    pixels::Line inLine, outLine, gainLine;
    std::vector<float> softIn, softGain, lineFade;
    std::vector<float> glow, glowScratch;
    std::vector<juce::Range<int>> strokeRows, glowRows;       // per column of `glow`: where the stroke is, and all of the glow
    juce::Image image;                               // the rows of drawnBand, from the first one on
    juce::Image side;                                // the rows below them, left of drawnSettled
    juce::Image whole;                               // all of it in one, only while it is drawn smaller than it is
    bool wholeIsNew = false;

    bool prepare (juce::Graphics&, const juce::Component&);
    void makeTables();
    juce::Image makeStill (Body) const;
    bool allSilent();
    /** True while the beginning of a fresh history moves through the picture (any other one eases in at the left edge only). */
    bool easesIn (int columnsNotSettled) const noexcept { return columnsNotSettled > (int) std::ceil (30.0f * scale) + stripWidth; }
    float lowestDb() const noexcept { return (layout.fadeTo + 4.0f - layout.zeroY) / layout.pxPerDb; }   // below the fade, so silence shows nothing
    void sample();
    bool looksDifferent() const;
    void findBand();
    void render();
    void renderGlow();
    struct Pixels : pixels::Target { const juce::Image::BitmapData &above, &below; };     // to write to, and the still ones
    void fillStrip (const Pixels&, int x0, int from, int end) const;
    template <int wide> void fill (const Pixels&, int from, int end, int x0, Body, Gain, bool even) const;
    template <int body, int gainKind, bool grid, int wide> void shade (const Pixels&, int from, int end, int x0) const;
    void drawRows (juce::Graphics&, const juce::Image&, int from, int to, int firstRow, int left, int right) const;
    template <typename Function> void forEachPart (juce::Range<int> needed, Function&& part);
    void putTogether();
    bool hasSide() const noexcept { return drawnSettled > 0 && ! drawnBand.isEmpty() && drawnBand.getEnd() < fadeEnd; }
    float toImageY (float y) const noexcept { return y * scale + phase.y - (float) origin.y; }
};

} // namespace stcomp
