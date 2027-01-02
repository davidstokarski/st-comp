// The level history's pictures against a plain version of the same drawing that works out every pixel of every frame (the one
// ST Comp was released with up to 0.3.5): stcomp::HistoryRaster only makes anew what changes, and has to look the same.
#include "PluginEditor.h"
#include <st_shell/testing/st_load.h>
#include <st_shell/testing/st_pictures.h>

using namespace stcomp;

namespace plain
{
namespace
{
    float clamp01 (float v) noexcept { return juce::jmin (1.0f, juce::jmax (0.0f, v)); }

    /** Where a component's top left falls between two device pixels, at `scale` device pixels to a px of its own. */
    juce::Point<float> pixelPhase (const juce::Component& c, float scale)
    {
        auto* top = c.getTopLevelComponent();
        const float own = juce::Component::getApproximateScaleFactorForComponent (&c);
        if (top == nullptr || own <= 0.0f) return {};
        const auto p = top->getLocalPoint (&c, juce::Point<float>()) * (scale / own);
        auto part = [] (float v) { const float f = std::round ((v - std::floor (v)) * 16.0f) / 16.0f; return f >= 1.0f ? 0.0f : f; };
        return { part (p.x), part (p.y) };
    }

    /** An opaque colour laid over a premultiplied pixel with opacity `a` (0..256); two channels at a time. */
    inline void blend (juce::uint32& p, juce::uint32 colour, juce::uint32 a) noexcept
    {
        constexpr juce::uint32 odd = 0x00ff00ffu, half = 0x00800080u;
        const juce::uint32 keep = 256u - a;
        p = ((((colour & odd) * a + (p & odd) * keep + half) >> 8) & odd)
          | (((((colour >> 8) & odd) * a + ((p >> 8) & odd) * keep + half)) & ~odd);
    }

    /** Draws a line given as one y per pixel column (premultiplied ARGB, all in image px). `across` = its opacity per
        column, `down` = per row (or none). */
    void strokeColumns (juce::Image::BitmapData& bd, const std::vector<float>& y, float width, juce::Colour colour, float alpha,
                        const std::vector<float>& across, const std::vector<float>* down = nullptr)
    {
        const int w = bd.width, h = bd.height;
        const float half = 0.5f * width, full = juce::jmin (1.0f, 2.0f * half), beside = juce::jlimit (0.0f, 1.0f, half - 0.5f);
        const juce::uint32 ink = colour.getARGB() | 0xff000000u;
        const int rowStep = bd.lineStride / 4;
        auto at = [&] (int x) { return y[(size_t) juce::jlimit (0, w - 1, x)]; };

        // how far the line runs up or down within a column
        struct Span
        {
            float centre, reach, weight;   // weight: 0 = level, 1 = steep
            float cover (float yy) const noexcept { return weight * clamp01 (reach + 0.5f - std::abs (yy - centre)); }
        };
        auto span = [&] (int x)
        {
            const float y1 = at (x), y0 = 0.5f * (at (x - 1) + y1), y2 = 0.5f * (y1 + at (x + 1));   // halfway to its neighbours
            const float lo = juce::jmin (y0, y1, y2), hi = juce::jmax (y0, y1, y2);
            return Span { 0.5f * (lo + hi), 0.5f * (hi - lo), clamp01 (0.5f * (hi - lo) - 0.5f) };
        };

        Span left = span (0), here = left;
        for (int x = 0; x < w; ++x)
        {
            const auto right = span (x + 1);
            const auto i = (size_t) x;
            const float a = alpha * across[i];
            if (a >= 0.003f)
            {
                const float yc = here.centre, stretch = std::sqrt (1.0f + 4.0f * here.reach * here.reach);
                const float reach = juce::jmin ((half + 0.5f) * stretch, half + 0.5f + here.reach);
                float top = yc - reach, bottom = yc + reach;
                // a steep stretch in the next column is wider than that column: it covers part of this one
                const bool steep = beside > 0.0f && (left.weight > 0.0f || right.weight > 0.0f);
                if (steep)
                    for (const auto& n : { left, right })
                        if (n.weight > 0.0f) { top = juce::jmin (top, n.centre - n.reach - 0.5f); bottom = juce::jmax (bottom, n.centre + n.reach + 0.5f); }

                const int y0 = juce::jlimit (0, h - 1, (int) std::floor (top - 0.5f)), y1 = juce::jmin (h - 1, (int) std::ceil (bottom - 0.5f));
                const float perRow = 1.0f / stretch, strength = 256.0f * a;
                auto* px = reinterpret_cast<juce::uint32*> (bd.getPixelPointer (x, y0));
                for (int row = y0; row <= y1; ++row, px += rowStep)
                {
                    const float yy = (float) row + 0.5f, off = std::abs (yy - yc);
                    float cover = juce::jmin (full, half + 0.5f - off * perRow, reach - off);
                    if (steep) cover = juce::jmax (cover, beside * juce::jmax (left.cover (yy), right.cover (yy)));
                    if (down != nullptr) cover *= (*down)[(size_t) row];
                    if (cover > 0.0f) blend (*px, ink, (juce::uint32) (strength * cover + 0.5f));
                }
            }
            left = here;
            here = right;
        }
    }
}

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

bool HistoryRaster::Layout::operator== (const Layout& o) const noexcept
{
    auto same = [] (float a, float b) { return juce::exactlyEqual (a, b); };
    return area == o.area && same (zeroY, o.zeroY) && same (pxPerDb, o.pxPerDb) && same (threadFloor, o.threadFloor)
        && same (fadeFrom, o.fadeFrom) && same (fadeTo, o.fadeTo) && same (bodyTop, o.bodyTop) && same (bodyBottom, o.bodyBottom)
        && same (gainDepth, o.gainDepth) && same (leftFade, o.leftFade) && same (rightFade, o.rightFade) && same (unit, o.unit)
        && same (columnPx, o.columnPx) && outputThreads == o.outputThreads && gainThreads == o.gainThreads
        && same (gridStepDb, o.gridStepDb) && same (rangeDb, o.rangeDb) && gain == o.gain;
}

void HistoryRaster::set (const st::HistoryReader& r, double pos, double fpp, const Layout& l)
{
    if (reader == &r && juce::exactlyEqual (pos, position) && juce::exactlyEqual (fpp, framesPerPixel) && l == layout) return;
    const bool moved = l.area != layout.area;
    reader = &r;
    position = pos;
    framesPerPixel = fpp;
    layout = l;
    if (moved) image = {};
    dirty = true;
}

void HistoryRaster::prepare (juce::Graphics& g, const juce::Component& owner)
{
    const float wanted = juce::jlimit (1.0f, 2.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    const auto where = pixelPhase (owner, wanted);
    if (image.isNull() || std::abs (wanted - scale) > 0.001f || where != phase)
    {
        scale = wanted;
        phase = where;
        const auto device = (layout.area * scale + phase).getSmallestIntegerContainer();
        origin = device.getPosition();
        const int w = juce::jmax (1, device.getWidth()), h = juce::jmax (1, device.getHeight());
        if (image.isNull() || image.getWidth() != w || image.getHeight() != h) image = juce::Image (juce::Image::ARGB, w, h, false);
        for (auto* v : { &in, &out, &gain, &presence, &edge, &gridEdge, &softIn, &softGain, &line, &glowRow[0], &glowRow[1] })
            v->assign ((size_t) w, 0.0f);
        rowFade.resize ((size_t) h);
        glowCell = 3.5f * layout.unit * scale;   // the glow is blurred by two of these
        glowW = (int) std::ceil ((float) w / glowCell) + 1;
        dirty = true;
    }
    if (dirty) render();
    dirty = false;
}

void HistoryRaster::draw (juce::Graphics& g, const juce::Component& owner)
{
    if (reader == nullptr || layout.area.isEmpty()) return;
    prepare (g, owner);
    juce::Graphics::ScopedSaveState state (g);
    auto corner = juce::Point<float> ((float) origin.x, (float) origin.y) - phase;
   #if ! JUCE_MAC
    // (up to 0.3.5 the picture lay up to 1/32 of a pixel beside the window's pixels; off the Mac it lies exactly on them now)
    const auto p = owner.getTopLevelComponent()->getLocalPoint (&owner, juce::Point<float>()) * (scale / juce::Component::getApproximateScaleFactorForComponent (&owner));
    corner += { std::remainder (phase.x - p.x, 1.0f) + st::paint::pastThePixel, std::remainder (phase.y - p.y, 1.0f) + st::paint::pastThePixel };
   #endif
    g.addTransform (juce::AffineTransform::translation (corner).scaled (1.0f / scale));
    g.setOpacity (1.0f);
    g.drawImageAt (image, 0, 0);
}

void HistoryRaster::drawSoft (juce::Graphics& g, const juce::Component& owner)
{
    if (reader == nullptr || layout.area.isEmpty()) return;
    prepare (g, owner);

    // blocks of about 4 px, only those in the clip
    const int f = juce::jmax (2, juce::roundToInt (4.0f * scale));
    const auto clip = (g.getClipBounds().toFloat() * scale + phase).getSmallestIntegerContainer().translated (-origin.x, -origin.y);
    const int bx0 = juce::jmax (0, clip.getX() / f - 1), by0 = juce::jmax (0, clip.getY() / f - 1);
    const int bx1 = juce::jmin (image.getWidth() / f, clip.getRight() / f + 2), by1 = juce::jmin (image.getHeight() / f, clip.getBottom() / f + 2);
    if (bx1 <= bx0 || by1 <= by0) return;

    juce::Image small (juce::Image::ARGB, bx1 - bx0, by1 - by0, false, juce::SoftwareImageType());
    {
        const juce::Image::BitmapData src (image, juce::Image::BitmapData::readOnly);
        juce::Image::BitmapData dst (small, juce::Image::BitmapData::writeOnly);
        std::vector<juce::uint32> sums ((size_t) (bx1 - bx0) * 4);
        const auto area = (juce::uint32) (f * f);
        for (int by = by0; by < by1; ++by)
        {
            std::fill (sums.begin(), sums.end(), 0u);
            for (int y = by * f; y < (by + 1) * f; ++y)
            {
                const auto* p = src.getPixelPointer (bx0 * f, y);
                for (auto* s = sums.data(); s != sums.data() + sums.size(); s += 4)
                    for (int i = 0; i < f; ++i, p += 4)
                        for (int c = 0; c < 4; ++c) s[c] += p[c];
            }
            auto* d = dst.getLinePointer (by - by0);
            for (size_t i = 0; i < sums.size(); ++i) d[i] = (juce::uint8) (sums[i] / area);
        }
    }
    g.setOpacity (1.0f);
    g.drawImageTransformed (small, juce::AffineTransform::translation ((float) bx0, (float) by0).scaled ((float) f)
                                       .translated ((float) origin.x - phase.x, (float) origin.y - phase.y).scaled (1.0f / scale));
}

bool HistoryRaster::sample()
{
    const int w = image.getWidth();
    const auto& a = layout.area;
    const float lowest = (layout.fadeTo + 4.0f - layout.zeroY) / layout.pxPerDb;   // below the fade, so silence shows nothing
    points.clear();

    // whole frames to a point, and points at multiples of that (absolute index): the shape never shimmers as it scrolls
    const int64_t per = juce::jmax ((int64_t) 1, (int64_t) std::llround (framesPerPixel * (double) layout.columnPx));
    const int64_t newest = juce::jmin ((int64_t) reader->end() - 1, (int64_t) std::floor (position));
    const int64_t oldest = (int64_t) std::floor (position - (double) a.getWidth() * framesPerPixel);
    const int64_t b1 = newest / per;
    const int64_t b0 = juce::jmax (((int64_t) reader->begin() + per - 1) / per, juce::jmax ((int64_t) 0, oldest) / per - 2);
    if (reader->size() >= 2 && newest >= (int64_t) reader->begin())
        for (int64_t b = b0; b <= b1; ++b)
        {
            st::LevelHistory::Frame agg;
            for (int64_t f = b * per; f < (b + 1) * per && f <= newest; ++f)
            {
                const auto& x = reader->at ((uint32_t) f);
                agg.inDb = juce::jmax (agg.inDb, x.inDb);
                agg.outDb = juce::jmax (agg.outDb, x.outDb);
                agg.grDb = st::LevelHistory::strongerGain (agg.grDb, x.grDb);
            }
            auto yOf = [&] (float down) { return toImageY (layout.zeroY + down * layout.pxPerDb); };
            points.push_back ({ yOf (juce::jlimit (0.0f, lowest, -agg.inDb)), yOf (juce::jlimit (0.0f, lowest, -agg.outDb)),
                                yOf (juce::jlimit (0.0f, layout.rangeDb, std::abs (agg.grDb))) });
        }
    const bool any = points.size() >= 2;
    const size_t n = points.size();

    // a soft curve through the points that never overshoots them (monotone cubic)
    slopes.assign (n, {});
    for (size_t i = 1; i + 1 < n; ++i)
        for (auto m : { &Point::in, &Point::out, &Point::gain })
        {
            const float d0 = points[i].*m - points[i - 1].*m, d1 = points[i + 1].*m - points[i].*m;
            slopes[i].*m = d0 * d1 > 0.0f ? 2.0f * d0 * d1 / (d0 + d1) : 0.0f;
        }

    const float right = a.getRight(), pxPerPoint = (float) ((double) per / framesPerPixel);
    const float none = toImageY (layout.zeroY + lowest * layout.pxPerDb), zero = toImageY (layout.zeroY), opens = 3.2f * layout.unit * scale;
    for (int x = 0; x < w; ++x)
    {
        const auto i = (size_t) x;
        const float px = ((float) (origin.x + x) + 0.5f - phase.x) / scale;
        gridEdge[i] = juce::jmin (clamp01 ((px - a.getX()) / layout.leftFade), clamp01 ((right - px) / layout.rightFade));
        if (! any)
        {
            in[i] = out[i] = none;
            gain[i] = zero;
            presence[i] = edge[i] = 0.0f;
            continue;
        }
        const double frame = position - (double) (right - px) * framesPerPixel;
        const float u = (float) (frame / (double) per - 0.5 - (double) b0);
        const float c = juce::jlimit (0.0f, (float) (n - 1), u);
        const size_t k = juce::jmin ((size_t) c, n - 2);
        const float s = c - (float) k, s2 = s * s, s3 = s2 * s;
        const float h0 = 2.0f * s3 - 3.0f * s2 + 1.0f, h1 = s3 - 2.0f * s2 + s, h2 = 1.0f - h0, h3 = s3 - s2;
        auto at = [&] (float Point::* m) { return h0 * points[k].*m + h1 * slopes[k].*m + h2 * points[k + 1].*m + h3 * slopes[k + 1].*m; };
        in[i] = at (&Point::in);
        out[i] = at (&Point::out);
        gain[i] = at (&Point::gain);
        const float p = clamp01 ((gain[i] - zero) / opens);   // no gain change: no line along 0 dB
        presence[i] = p * p * (3.0f - 2.0f * p);
        edge[i] = gridEdge[i] * clamp01 (u * pxPerPoint / 30.0f);   // eases in where a fresh history starts
    }

    // each column shows the stretch of the line halfway to its neighbours: centre it on that, so steep edges end where they should
    for (auto* v : { &in, &out, &gain })
    {
        float before = v->front();
        for (size_t i = 0; i < v->size(); ++i)
        {
            const float here = (*v)[i], after = (*v)[juce::jmin (i + 1, v->size() - 1)];
            (*v)[i] = 0.25f * (before + after) + 0.5f * here;
            before = here;
        }
    }
    return any;
}

float HistoryRaster::levelFade (float imageY) const noexcept
{
    const float y = (imageY - phase.y + (float) origin.y) / scale;
    return clamp01 ((layout.fadeTo - y) / (layout.fadeTo - layout.fadeFrom));
}

void HistoryRaster::renderGlow()
{
    const int w = image.getWidth();
    const float deepest = *std::max_element (gain.begin(), gain.end());
    glowH = juce::jlimit (1, (int) std::ceil ((float) image.getHeight() / glowCell) + 1, (int) std::ceil (deepest / glowCell) + 7);
    const auto cells = (size_t) glowW * (size_t) glowH;
    glow.assign (cells, 0.0f);
    glowScratch.resize (cells);

    // a wide stroke along the line at low resolution ...
    auto column = [&] (int c) { return (size_t) juce::jlimit (0, w - 1, (int) (((float) c + 0.5f) * glowCell)); };
    for (int c = 0; c < glowW; ++c)
    {
        const float yc = gain[column (c)] / glowCell, half0 = 0.5f * (yc + gain[column (c - 1)] / glowCell), half1 = 0.5f * (yc + gain[column (c + 1)] / glowCell);
        const float lo = juce::jmin (yc, half0, half1) - 1.5f, hi = juce::jmax (yc, half0, half1) + 1.5f;   // the stretch of the line in this column
        const float stretch = std::sqrt (1.0f + juce::square (half1 - half0)), strength = 0.3f * presence[column (c)];
        for (int y = juce::jmax (0, (int) (lo - 0.5f)); y <= juce::jmin (glowH - 1, (int) (hi + 0.5f)); ++y)
        {
            const float at = (float) y + 0.5f;
            glow[(size_t) y * (size_t) glowW + (size_t) c] = strength * clamp01 (juce::jmin (1.5f - std::abs (at - yc) / stretch, at - lo, hi - at));
        }
    }

    // ... blurred with two boxes of five cells
    constexpr int r = 2;
    constexpr float share = 1.0f / (float) (2 * r + 1);
    for (int pass = 0; pass < 2; ++pass)
    {
        for (int y = 0; y < glowH; ++y)
        {
            const float* s = &glow[(size_t) y * (size_t) glowW];
            float* d = &glowScratch[(size_t) y * (size_t) glowW];
            for (int x = 0; x < glowW; ++x)
            {
                float sum = 0.0f;
                for (int k = -r; k <= r; ++k) sum += s[juce::jlimit (0, glowW - 1, x + k)];
                d[x] = sum * share;
            }
        }
        std::fill (glow.begin(), glow.end(), 0.0f);
        for (int y = 0; y < glowH; ++y)
            for (int k = juce::jmax (0, y - r); k <= juce::jmin (glowH - 1, y + r); ++k)
            {
                const float* s = &glowScratch[(size_t) k * (size_t) glowW];
                float* d = &glow[(size_t) y * (size_t) glowW];
                for (int x = 0; x < glowW; ++x) d[x] += s[x] * share;
            }
    }
}

void HistoryRaster::render()
{
    const auto& t = st::Theme::get();
    const int w = image.getWidth(), h = image.getHeight();
    const bool any = sample();
    const float zero = toImageY (layout.zeroY);

    // a steep edge crosses several rows within one column: spread it over as many
    auto softness = [w] (const std::vector<float>& y, std::vector<float>& s)
    {
        for (int x = 0; x < w; ++x)
            s[(size_t) x] = 1.0f / juce::jmax (1.0f, 0.5f * std::abs (y[(size_t) juce::jmin (w - 1, x + 1)] - y[(size_t) juce::jmax (0, x - 1)]));
    };
    for (int y = 0; y < h; ++y) rowFade[(size_t) y] = levelFade ((float) y + 0.5f);
    softness (in, softIn);
    softness (gain, softGain);
    glowH = 0;
    if (any) renderGlow();
    const int glowEnd = juce::jmin (h, (int) ((float) glowH * glowCell));

    juce::Image::BitmapData bd (image, juce::Image::BitmapData::writeOnly);
    const auto body = t.textFaint, purple = layout.gain;
    const float br = body.getFloatRed(), bg = body.getFloatGreen(), bb = body.getFloatBlue();
    const float pr = purple.getFloatRed(), pg = purple.getFloatGreen(), pb = purple.getFloatBlue();
    const float bodyTop = toImageY (layout.bodyTop), bodyBottom = toImageY (layout.bodyBottom), depth = layout.gainDepth * scale;
    const float gridHalf = 0.5f * layout.unit * scale;
    int rowHeld[2] = { -1, -1 };

    // one glow row stretched to the full width
    auto stretchRow = [&] (int slot, int row)
    {
        if (rowHeld[slot] == row) return;
        rowHeld[slot] = row;
        const float* s = &glow[(size_t) juce::jlimit (0, glowH - 1, row) * (size_t) glowW];
        float* d = glowRow[slot].data();
        const float step = 1.0f / glowCell;
        for (int x = 0; x < w; ++x)
        {
            const float c = juce::jmax (0.0f, ((float) x + 0.5f) * step - 0.5f);
            const int i = juce::jmin (glowW - 2, (int) c);
            d[x] = s[i] + (s[i + 1] - s[i]) * (c - (float) i);
        }
    };

    for (int y = 0; y < h; ++y)
    {
        const float yy = (float) y + 0.5f;
        float grid = 0.0f;
        if (layout.gridStepDb > 0.0f)
            for (float db = 0.0f; db < layout.rangeDb - 0.1f; db += layout.gridStepDb)
                grid = juce::jmax (grid, (db > 0.0f ? 0.035f : 0.1f) * clamp01 (gridHalf + 0.5f - std::abs (yy - toImageY (layout.zeroY + db * layout.pxPerDb))));
        const float bodyAlpha = rowFade[(size_t) y] * juce::jmap (clamp01 ((yy - bodyTop) / (bodyBottom - bodyTop)), 0.34f, 0.06f);
        const float gainAlpha = juce::jmap (clamp01 ((yy - zero) / depth), 0.30f, 0.05f) * clamp01 (yy - zero + 0.5f);

        auto* px = reinterpret_cast<juce::uint32*> (bd.getLinePointer (y));   // premultiplied 0xAARRGGBB, JUCE's layout on macOS and Windows
        const float *pin = in.data(), *sin = softIn.data(), *e = edge.data(), *ge = gridEdge.data();
        auto pack = [] (float a, float r, float g, float b)
        {
            return ((juce::uint32) (int) (a * 255.0f + 0.5f) << 24) | ((juce::uint32) (int) (r * 255.0f + 0.5f) << 16)
                 | ((juce::uint32) (int) (g * 255.0f + 0.5f) << 8) | (juce::uint32) (int) (b * 255.0f + 0.5f);
        };
        if (y >= glowEnd)
        {
            for (int x = 0; x < w; ++x)
            {
                const float c = clamp01 ((yy - pin[x]) * sin[x] + 0.5f) * bodyAlpha * e[x], l = grid * ge[x] * (1.0f - c);
                px[x] = pack (l + c, l + br * c, l + bg * c, l + bb * c);
            }
            continue;
        }

        const float row = juce::jmax (0.0f, yy / glowCell - 0.5f), mix = row - std::floor (row);
        const int r0 = (int) row;
        stretchRow (r0 & 1, r0);
        stretchRow ((r0 + 1) & 1, r0 + 1);
        const float *g0 = glowRow[r0 & 1].data(), *g1 = glowRow[(r0 + 1) & 1].data(), *pga = gain.data(), *sga = softGain.data(), *pre = presence.data();
        for (int x = 0; x < w; ++x)
        {
            const float c = clamp01 ((yy - pin[x]) * sin[x] + 0.5f) * bodyAlpha * e[x], l = grid * ge[x] * (1.0f - c);
            const float fill = clamp01 ((pga[x] - yy) * sga[x] + 0.5f) * gainAlpha * pre[x], shine = g0[x] + (g1[x] - g0[x]) * mix;
            const float p = (fill + shine - fill * shine) * e[x], k = 1.0f - p;
            px[x] = pack ((l + c) * k + p, (l + br * c) * k + pr * p, (l + bg * c) * k + pg * p, (l + bb * c) * k + pb * p);
        }
    }
    if (! any) return;

    const float fine = layout.unit * scale;
    for (size_t x = 0; x < edge.size(); ++x) presence[x] *= edge[x];
    strokeColumns (bd, in, fine, t.spectrum, 0.26f, edge, &rowFade);

    const float floorY = toImageY (layout.threadFloor);
    static constexpr float outAlpha[] = { 0.5f, 0.2f, 0.15f, 0.11f, 0.08f, 0.05f };
    strokeColumns (bd, out, 1.4f * fine, t.spectrum, outAlpha[0], edge, &rowFade);
    for (int k = 1; k <= layout.outputThreads; ++k)
    {
        const float pos = 5.0f * (float) k / (float) layout.outputThreads, lean = 0.085f * pos;
        for (size_t x = 0; x < out.size(); ++x) line[x] = out[x] + (floorY - out[x]) * lean;
        strokeColumns (bd, line, fine, t.spectrum, outAlpha[juce::jlimit (1, 5, juce::roundToInt (pos))], edge, &rowFade);
    }

    strokeColumns (bd, gain, 1.9f * fine, purple, 1.0f, presence);
    for (int k = 1; k <= layout.gainThreads; ++k)
    {
        const float part = (float) k / (float) (layout.gainThreads + 1);
        for (size_t x = 0; x < gain.size(); ++x) line[x] = gain[x] + (zero - gain[x]) * part;
        strokeColumns (bd, line, fine, purple, 0.42f - 0.315f * part, presence);
    }
}
}

//==============================================================================
namespace
{
/** Levels as a compressor writes them, `kind` = what plays. */
struct Player
{
    st::LevelHistory history;
    juce::Random rng { 7 };
    int kind = 0, n = 0;
    float gain = 0.0f;

    void push (int frames)
    {
        for (; frames > 0; --frames, ++n)
        {
            float in = -120.0f, gr = 0.0f;
            const int beat = n % 125;
            const float wobble = rng.nextFloat() * 3.0f;
            switch (kind)
            {
                case 0: in = -3.0f - 0.25f * (float) beat - wobble; gr = juce::jmin (0.0f, 0.5f * (-18.0f - in)); break;                        // music with a beat
                case 1: in = beat < 40 ? -0.5f - 1.4f * (float) beat : -120.0f; gr = beat < 60 ? -14.0f * std::exp (-(float) beat * 0.05f) : 0.0f; break;  // drums with gaps
                case 2: break;                                                                                                                    // silence
                case 3: in = -14.0f; gr = -5.0f; break;                                                                                           // a steady tone
                case 4: in = -30.0f + 8.0f * std::sin ((float) n * 0.03f) - wobble; gr = 9.0f * (0.5f + 0.5f * std::sin ((float) n * 0.021f)); break;   // upward
                case 5: in = rng.nextFloat() < 0.5f ? 2.0f : -60.0f * rng.nextFloat(); gr = -40.0f * rng.nextFloat(); break;                       // anything goes
                case 6: in = -50.0f - wobble; gr = -0.02f * rng.nextFloat(); break;                                                               // next to nothing
                default: in = n % 500 < 250 ? -9.0f - wobble : -120.0f; gr = n % 500 < 250 ? -3.0f - wobble : 0.0f; break;                          // starts and stops
            }
            gain += (gr - gain) * 0.4f;
            history.push ({ in, juce::jmax (-120.0f, in + gain), gain, in });
        }
    }
};

/** A component at a place of its own in a window that is drawn at some scale. */
struct Place
{
    juce::Component window, owner;
    explicit Place (juce::Point<int> at, float windowScale)
    {
        window.setSize (1200, 800);
        window.addAndMakeVisible (owner);
        owner.setBounds (at.x, at.y, 960, 509);
        owner.setTransform (juce::AffineTransform::scale (windowScale));
    }
};

struct Pictures { juce::Image sharp, soft; };

template <typename Raster>
Pictures paint (Raster& raster, const juce::Component& owner, float scale)
{
    Pictures p { juce::Image (juce::Image::ARGB, (int) (960.0f * scale), (int) (509.0f * scale), true), juce::Image (juce::Image::ARGB, 60, 60, true, juce::SoftwareImageType()) };
    {
        juce::Graphics g (p.sharp);
        auto part = [scale] (int v) { const float at = (float) v * scale; return at - std::floor (at); };   // as it falls on the screen's pixels
        g.addTransform (juce::AffineTransform::scale (scale).translated (part (owner.getX()), part (owner.getY())));
        raster.draw (g, owner);
    }
    return p;
}

/** Has it work out its pixels without drawing any. */
template <typename Raster>
void bringUpToDate (Raster& raster, const juce::Component& owner, float scale)
{
    juce::Image im (juce::Image::ARGB, 1, 1, true, juce::SoftwareImageType());
    juce::Graphics g (im);
    g.addTransform (juce::AffineTransform::translation (-5000.0f, 0.0f).scaled (scale));
    raster.drawSoft (g, owner);
}

int largestDifference (const juce::Image& a, const juce::Image& b, int& visible, const juce::RectangleList<int>& without = {})
{
    const juce::Image::BitmapData x (a, juce::Image::BitmapData::readOnly), y (b, juce::Image::BitmapData::readOnly);
    int most = 0;
    for (int row = 0; row < x.height; ++row)
    {
        const auto *p = x.getLinePointer (row), *q = y.getLinePointer (row);
        if (std::memcmp (p, q, (size_t) x.width * 4) == 0) continue;
        for (int i = 0; i < x.width * 4; ++i)
            if (const int d = std::abs ((int) p[i] - (int) q[i]); d > 0 && ! without.containsPoint (i / 4, row)) { most = juce::jmax (most, d); if (d > 2) ++visible; }
    }
    return most;
}
}

int runPictureTests (int& numChecks);
int runWindowTests (int& numChecks);

int runPictureTests (int& numChecks)
{
    std::cout << "Level history pictures against the plain drawing\n";
    int failures = 0;
    auto check = [&] (bool ok, const juce::String& what) { ++numChecks; if (! ok) { ++failures; std::cout << "FAIL: " << what << "\n"; } };

    const char* names[] = { "music", "drums", "silence", "a tone", "upward", "anything", "next to nothing", "starting and stopping" };
    struct Case { float scale, windowScale, rangeDb, seconds; juce::Point<int> at; };
    const Case cases[] = { { 2.0f, 1.0f, 48.0f, 4.0f, { 0, 43 } }, { 1.0f, 1.0f, 24.0f, 2.0f, { 0, 43 } }, { 1.5f, 0.75f, 36.0f, 8.0f, { 0, 43 } },
                           { 1.24f, 1.24f, 60.0f, 16.0f, { 3, 41 } }, { 2.0f, 1.0f, 60.0f, 16.0f, { 0, 43 } },
                           { 0.75f, 0.75f, 48.0f, 4.0f, { 0, 43 } } };       // (smaller than its pixels)
    int most = 0, frames = 0, still = 0;
    double plainWork = 0.0, work = 0.0;
    for (const auto& c : cases)
        for (int kind = 0; kind < 8; ++kind)
        {
            Player player;
            player.kind = kind;
            const Place place (c.at, c.windowScale);
            st::HistoryReader reader (player.history, 4096, 260.0f);
            HistoryRaster raster;
            plain::HistoryRaster reference;
            HistoryRaster::Layout l;
            l.area = { 0.0f, 0.0f, 910.4f, 509.0f };
            l.zeroY = 17.8f;
            l.pxPerDb = 426.24f / c.rangeDb;
            l.threadFloor = 501.0f;
            l.fadeFrom = 366.5f;
            l.fadeTo = 508.8f;
            l.bodyTop = 60.8f;
            l.bodyBottom = 468.8f;
            l.gainDepth = 109.0f;
            l.leftFade = 77.4f;
            l.rightFade = 27.2f;
            l.unit = 0.8f;
            l.gridStepDb = 6.0f;
            l.rangeDb = c.rangeDb;
            l.gain = kind == 4 ? style::upColour() : style::grColour();
            plain::HistoryRaster::Layout o;
            o.area = l.area; o.zeroY = l.zeroY; o.pxPerDb = l.pxPerDb; o.threadFloor = l.threadFloor; o.fadeFrom = l.fadeFrom; o.fadeTo = l.fadeTo;
            o.bodyTop = l.bodyTop; o.bodyBottom = l.bodyBottom; o.gainDepth = l.gainDepth; o.leftFade = l.leftFade; o.rightFade = l.rightFade;
            o.unit = l.unit; o.gridStepDb = l.gridStepDb; o.rangeDb = l.rangeDb; o.gain = l.gain;

            // from the first sound on, then somewhere in the middle, a frame of the display at a time
            const double perPixel = (double) c.seconds * 250.0 / 910.4;
            juce::Image before;
            for (int frame = 0; frame < 14; ++frame)
            {
                player.push (frame == 0 ? 1 : (frame < 5 ? 90 : (frame == 5 ? 4200 : (frame == 11 ? 260 : 2))));
                if (kind == 7 && frame == 11) player.kind = 2;     // it stops
                reader.update();
                const double position = juce::jmax (0.0, (double) reader.end() - 2.37 + 0.083 * (double) (frame % 7));
                const juce::String where = juce::String (names[kind]) + ", " + juce::String (c.scale, 2) + "x, " + juce::String (c.rangeDb, 0) + " dB, frame " + juce::String (frame);

                const double w0 = st::cputime::instructions();
                reference.set (reader, position, perPixel, o);
                bringUpToDate (reference, place.owner, c.scale);
                const double w1 = st::cputime::instructions();
                const auto wanted = paint (reference, place.owner, c.scale);
                const double w2 = st::cputime::instructions();
                const bool changed = raster.set (reader, position, perPixel, l);
                juce::RectangleList<int> area;
                if (changed) area.add ((raster.getChangedArea().toFloat() * c.scale).expanded (1.0f).getSmallestIntegerContainer());
                bringUpToDate (raster, place.owner, c.scale);
                const double w3 = st::cputime::instructions();
                const auto got = paint (raster, place.owner, c.scale);
                if (kind < 2 && frame > 5 && c.scale >= 2.0f && c.seconds < 5.0f) { plainWork += (w1 - w0) * 1.0e-6 / 16.0; work += (w3 - w2) * 1.0e-6 / 16.0; }

                int visible = 0, outsideArea = 0;
                most = juce::jmax (most, largestDifference (wanted.sharp, got.sharp, visible));
                check (visible == 0, where + ": " + juce::String (visible) + " values differ visibly from the plain drawing");
                if (! before.isNull()) largestDifference (before, got.sharp, outsideArea, area);
                check (outsideArea == 0, where + ": " + juce::String (outsideArea) + " values changed outside the area that is painted again");
                before = got.sharp;
                ++frames;
                if (! changed) ++still;

                // the soft copy for the glass
                for (auto spot : { juce::Point<int> (10, 335), juce::Point<int> (430, 460), juce::Point<int> (300, 10) })
                {
                    auto soft = [&] (auto& r)
                    {
                        juce::Image im (juce::Image::ARGB, 60, 60, true, juce::SoftwareImageType());
                        juce::Graphics g (im);
                        g.addTransform (juce::AffineTransform::translation ((float) -spot.x, (float) -spot.y).scaled (c.scale));
                        r.drawSoft (g, place.owner);
                        return im;
                    };
                    int softVisible = 0;
                    most = juce::jmax (most, largestDifference (soft (reference), soft (raster), softVisible));
                    check (softVisible == 0, where + ": " + juce::String (softVisible) + " values of the soft copy differ visibly");
                }
            }
        }
    std::cout << "   " << frames << " pictures, " << still << " of them the same as the one before; largest difference " << most << " / 255; "
              << juce::String (work, 2) << " M instructions for one at 2x, the plain drawing " << juce::String (plainWork, 2) << " M\n";
    check (still > 20, "silence and steady tones are not drawn again");
    return failures;
}

//==============================================================================
namespace
{
/** Shows an editor as a window does: what asked to be repainted is painted, the rest stays as it was. */
struct ShownWindow : juce::CachedComponentImage
{
    ShownWindow (StCompEditor& e, float pixels) : editor (e), scale (pixels)
    {
        editor.setCachedComponentImage (this);      // (the editor owns it from here on)
    }
    void paint (juce::Graphics&) override {}
    bool invalidateAll() override { changed.add (editor.getLocalBounds()); return true; }
    bool invalidate (const juce::Rectangle<int>& area) override { changed.add (area.getIntersection (editor.getLocalBounds())); return true; }
    void releaseResources() override {}

    void update()
    {
        const int w = (int) std::ceil ((float) editor.getWidth() * scale), h = (int) std::ceil ((float) editor.getHeight() * scale);
        if (image.getWidth() != w || image.getHeight() != h) { image = juce::Image (juce::Image::ARGB, w, h, true); changed.add (editor.getLocalBounds()); }
        if (changed.isEmpty()) return;
        ++paints;
        const auto area = changed;
        changed.clear();
        juce::Graphics g (image);
        juce::RectangleList<int> pixels;            // whole ones, as windows do it
        for (const auto& r : area) pixels.add ((r.toFloat() * scale).getSmallestIntegerContainer());
        g.reduceClipRegion (pixels);
        g.addTransform (juce::AffineTransform::scale (scale));
        editor.paintEntireComponent (g, true);
    }

    StCompEditor& editor;
    float scale;
    juce::Image image;
    juce::RectangleList<int> changed;
    int paints = 0;
};
}

/** What the window keeps (pictures of what stands still, areas nothing asked to repaint) against all of it drawn anew. */
int runWindowTests (int& numChecks)
{
    std::cout << "Kept pictures of the window\n";
    int failures = 0, compared = 0, most = 0;
    auto check = [&] (bool ok, const juce::String& what) { ++numChecks; if (! ok) { ++failures; std::cout << "FAIL: " << what << "\n"; } };

    auto pOwner = std::make_unique<StCompProcessor>();
    auto& p = *pOwner;
    constexpr double rate = 48000.0;
    constexpr int block = 400;                      // a frame of the display
    p.setRateAndBufferSizeDetails (rate, block);
    p.prepareToPlay (rate, block);
    std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
    auto& e = *dynamic_cast<StCompEditor*> (ed.get());
    e.driveFramesManually();
    e.setVisible (true);                            // (a hidden component asks for nothing)
    auto* window = new ShownWindow (e, 2.0f);

    juce::AudioBuffer<float> audio (p.getTotalNumInputChannels(), block);
    juce::MidiBuffer midi;
    juce::Random rng (3);
    double t = 0.0;
    auto play = [&] (int frames, float loud, bool sound = true)
    {
        for (int f = 0; f < frames; ++f)
        {
            if (sound)
            {
                audio.clear();
                for (int i = 0; i < block; ++i, t += 1.0 / rate)
                {
                    const double beat = std::fmod (t, 0.5);
                    const float v = loud * (float) (0.8 * std::exp (-beat * 9.0) * std::sin (6.2831853 * 60.0 * beat) + 0.12 * std::sin (6.2831853 * 220.0 * t)) + loud * 0.05f * (rng.nextFloat() - 0.5f);
                    for (int c = 0; c < audio.getNumChannels(); ++c) audio.setSample (c, i, c == 0 ? v : 0.8f * v);
                }
                p.processBlock (audio, midi);
            }
            e.stepFrame (1.0 / 120.0);
            if (f % 2 == 0 || f > frames - 4) window->update();
        }
    };
    auto compare = [&] (const juce::Image& kept, const juce::Image& anew, bool moving, const juce::String& what)
    {
        const juce::Image::BitmapData a (kept, juce::Image::BitmapData::readOnly), b (anew, juce::Image::BitmapData::readOnly);
        const float px = window->scale * (float) e.getWidth() / (float) StCompEditor::designWidth;
        const juce::Rectangle<int> panels (0, (int) (490.0f * px), a.width, (int) (170.0f * px));
        const auto small = p.getNumSlotsOn() > 1 ? juce::Rectangle<int> (0, (int) (405.0f * px), (int) (490.0f * px), (int) (90.0f * px)) : juce::Rectangle<int>();
        int count = 0, largest = 0;
        juce::Point<int> where;
        for (int y = 0; y < a.height; ++y)
        {
            if (std::memcmp (a.getLinePointer (y), b.getLinePointer (y), (size_t) a.width * 4) == 0) continue;
            if (moving && panels.contains (5, y)) continue;                     // (their blur follows 20 times a second)
            for (int x = moving && small.contains (5, y) ? small.getRight() : 0; x < a.width; ++x)     // (the small tiles', too)
                for (int c = 0; c < 4; ++c)
                {
                    const int d = std::abs ((int) a.getPixelPointer (x, y)[c] - (int) b.getPixelPointer (x, y)[c]);
                    if (d > 4) ++count;
                    if (d > largest) { largest = d; where = { x, y }; }
                }
        }
        ++compared;
        most = juce::jmax (most, largest);
        if (count > 0) st::testing::saveDifference (kept, anew, where, what);
        check (st::testing::onlyRounding (count, kept, anew), what + " (" + juce::String (count) + " values differ, at most by " + juce::String (largest) + " at " + where.toString() + ")");
    };
    auto same = [&] (const juce::String& after, bool moving = false)
    {
        st::pumpMessages (0.02);                    // (the header's name, a closed text field)
        if (! moving) play (30, 0.0f, false);       // nothing arrives any more: the panels' blur catches up
        window->update();
        const auto kept = window->image.createCopy();
        e.forgetPictures();
        window->update();
        const auto anew = window->image.createCopy();
        compare (kept, anew, moving, "the window is up to date after: " + after);

        // every picture is made now, also of what is painted along with the whole window only: at the next change there is
        // an old one that could stay by mistake
        for (int i = 0; i < 2; ++i) { e.repaint(); window->update(); }
        compare (window->image, anew, false, "the pictures show what is drawn without them after: " + after);
    };
    auto set = [&] (const juce::String& id, float plain) { auto& prm = p.param (id); prm.setValueNotifyingHost (prm.convertTo0to1 (plain)); };
    auto raw = [&] (const juce::String& id) { return p.apvts.getRawParameterValue (id)->load(); };
    auto src = juce::Desktop::getInstance().getMainMouseSource();
    auto mouse = [&] (juce::Component& c, juce::Point<float> at, juce::Point<float> from, bool dragged)
    {
        const auto now = juce::Time::getCurrentTime();
        return juce::MouseEvent (src, at, juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &c, &c, now, from, now, 1, dragged);
    };
    auto& display = e.getLevelDisplay();

    same ("opening");
    play (150, 0.5f);                                           same ("the first second of music", true);
    play (31, 0.5f);                                            same ("stopping");
    play (560, 0.5f);                                           same ("music all across", true);
    play (17, 0.5f);                                            same ("a little more of it", true);
    play (90, 2.2f);                                            same ("music over 0 dB", true);
    play (120, 0.01f);                                          same ("a quiet passage", true);
    play (40, 0.4f);
    set (ids::threshold, -37.0f);                               same ("a threshold");
    set (ids::threshold, -11.0f);   play (9, 0.4f);             same ("another threshold while playing", true);
    set (ids::ratio, 9.0f);                                     same ("a ratio");
    set (ids::knee, 20.0f);         play (30, 0.4f);            same ("a knee");
    set (ids::attack, 55.0f);                                   same ("a knob");
    set (ids::character, 2.0f);                                 same ("a character");
    display.mouseMove (mouse (display, display.handleBounds().getCentre(), {}, false));          same ("pointing at the threshold");
    display.mouseMove (mouse (display, display.getStyleChipBounds().getCentre(), {}, false));    same ("pointing at the style");
    display.mouseExit (mouse (display, {}, {}, false));                                          same ("pointing elsewhere");
    {
        const auto from = display.handleBounds().getCentre();
        display.mouseDown (mouse (display, from, from, false));
        for (int i = 1; i <= 12; ++i) { display.mouseDrag (mouse (display, from.translated (0.0f, 9.0f * (float) i), from, true)); play (1, 0.4f); }
        same ("dragging the threshold", true);
        display.mouseUp (mouse (display, from.translated (0.0f, 108.0f), from, true));
        same ("letting it go");
    }
    {
        // the mouse and the host move the threshold whenever they like, also between a frame and its painting
        const auto from = display.handleBounds().getCentre();
        auto frame = [&] (auto&& move) { e.stepFrame (1.0 / 120.0); move(); window->update(); };
        for (const float step : { 7.0f, -11.0f, 60.0f })
        {
            const juce::String by = " by " + juce::String (step, 0) + " px between a frame and its painting";
            display.mouseDown (mouse (display, from, from, false));
            for (int i = 1; i <= 5; ++i) frame ([&] { display.mouseDrag (mouse (display, from.translated (0.0f, step * (float) i * 0.6f), from, true)); });
            same ("dragging the threshold" + by);
            display.mouseUp (mouse (display, from, from, true));
        }
        for (const float db : { -36.0f, -12.0f, -14.0f, -40.0f, -20.0f })
        {
            set (ids::threshold, db - 1.5f);
            frame ([&] { set (ids::threshold, db); });
            same ("a threshold of " + juce::String (db, 0) + " dB between a frame and its painting");
        }
        for (const auto style : { stcomp::Style::upward, (stcomp::Style) 0 })
        {
            set (ids::threshold, raw (ids::threshold) - 1.5f);
            frame ([&] { set (ids::style, (float) (int) style); });
            same ("style " + juce::String ((int) style) + " between a frame and its painting");
        }
    }
    for (int k = 0; k < kNumStyles; k += 3) { p.setStyle (0, k); play (40, 0.4f); same ("style " + juce::String (k), k % 2 == 0); }
    set (ids::style, (float) (int) stcomp::Style::upward);   play (90, 0.1f);     same ("upward gain", true);
    set (ids::style, 0.0f);                                               same ("the first style again");
    e.setDisplay (24.0f, 2.0f);                     play (20, 0.4f);     same ("another range and time", true);
    {
        // the gain change all the way down
        const float before[] = { p.param (ids::threshold).getValue(), p.param (ids::ratio).getValue(), p.param (ids::range).getValue() };
        set (ids::threshold, -60.0f);  set (ids::ratio, 20.0f);  set (ids::range, 60.0f);
        play (300, 1.5f);                                                same ("deep gain reduction");
        set (ids::range, 27.0f);        play (300, 1.5f);                same ("a gain line at the bottom");
        play (70, 0.002f);                                               same ("letting go of it");
        int i = 0;
        for (const auto& id : { ids::threshold, ids::ratio, ids::range }) p.param (id).setValueNotifyingHost (before[i++]);
    }
    e.setDisplay (60.0f, 16.0f);                    play (20, 0.4f);     same ("a long time", true);
    e.setDisplay (48.0f, 4.0f);                                          same ("the usual range and time");
    if (auto* dial = e.getControlPanel().getKnob (ids::threshold))
    {
        dial->showTextEntry();                                            same ("typing a value");
        if (auto* field = dynamic_cast<juce::TextEditor*> (dial->getChildComponent (0))) { field->setText ("-25"); field->onReturnKey(); }
        same ("a typed value");
    }
    for (int k : { 3, 7, 11 }) { p.presets.loadPreset (k);  play (30, 0.4f);  same ("preset " + juce::String (k)); }
    e.openSidechain();                               play (60, 0.4f);     same ("opening the side chain");
    set (ids::scLowCut, 200.0f);                     play (4, 0.4f);      same ("a side-chain filter");
    e.getControlPanel().onSidechain();
    e.repaint();                                                          same ("closing it");      // (JUCE does that for a child that is on screen)
    struct Size { float screen, window; };
    auto sizes = [&] (const juce::String& what)
    {
        for (const auto [screen, s] : { Size { 2.0f, 0.75f }, Size { 2.0f, 1.24f }, Size { 1.0f, 0.75f }, Size { 1.0f, 1.0f }, Size { 1.5f, 1.0f }, Size { 2.0f, 1.0f } })
        {
            window->scale = screen;
            e.setSize (juce::roundToInt ((float) StCompEditor::designWidth * s), juce::roundToInt ((float) StCompEditor::designHeight * s));
            const auto size = juce::String (juce::roundToInt (100.0f * s)) + " % on a screen of " + juce::String (screen, 1) + " pixels a point, " + what;
            play (30, 0.4f);                                              same ("a window at " + size);
            play (7, 0.4f);                                               same ("music in a window at " + size, true);
        }
    };
    sizes ("one compressor");

    // two and four of them
    auto& row = e.getSlotRow();
    auto select = [&] (int slot)
    {
        e.selectSlot (slot);
        play (4, 0.4f);                                                   same ("the tiles on their way to " + slotName (slot), true);
        play (60, 0.4f);                                                  same (slotName (slot));
    };
    row.getAddButton().onClick();
    play (4, 0.4f);                                                       same ("a second compressor on its way", true);
    play (60, 0.4f);                                                      same ("two compressors");
    set (slotId (1, ids::threshold), -34.0f);        play (40, 0.4f);     same ("the second one's threshold");
    select (0);
    row.getRoutingButton().onClick();                play (4, 0.4f);      same ("on the way to parallel", true);
    play (60, 0.4f);                                                      same ("parallel");
    for (int i = 0; i < 2; ++i) { row.getAddButton().onClick();  play (60, 0.4f);  same (juce::String (3 + i) + " compressors"); }
    set (slotBypassId (1), 1.0f);                    play (40, 0.4f);     same ("one of them bypassed");
    set (slotId (2, ids::ratio), 12.0f);             play (40, 0.4f);     same ("a small tile's ratio");
    select (2);
    e.openSidechain();                               play (60, 0.4f);     same ("the side chain of the third");
    select (1);
    e.getControlPanel().onSidechain();
    e.repaint();                                                          same ("closing it again");
    row.getRoutingButton().onClick();                play (60, 0.4f);     same ("four in series");
    sizes ("four compressors");

    // silence: the levels scroll out of the window, then nothing is painted any more
    auto rests = [&] (const juce::String& what)
    {
        play (900, 0.0f);                                                 same ("silence, " + what, true);
        st::pumpMessages (2.1);                                           // (the meters let go of their hold marks after 2 s on the clock)
        play (4, 0.0f);
        const int paints = window->paints;
        check (paints > 500, "the window was painted while things moved (" + juce::String (paints) + " times)");
        play (240, 0.0f);
        check (window->paints == paints, "a silent window rests, " + what + " (" + juce::String (window->paints - paints) + " of 240 frames painted)");
    };
    rests ("four compressors");
    for (int slot = 1; slot < kNumSlots; ++slot) p.removeSlot (slot);
    play (60, 0.4f);                                                      same ("one compressor again");
    rests ("one compressor");
    std::cout << "   " << compared << " times compared, largest difference " << most << " / 255\n";
    return failures;
}
