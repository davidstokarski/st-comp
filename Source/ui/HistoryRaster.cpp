#include "HistoryRaster.h"

namespace stcomp
{

using namespace st::dsp;
using pixels::clamp01;

namespace
{
    // how it looks: opacities, and line widths in units of a fine line
    constexpr float gridZero = 0.1f, gridLine = 0.035f;
    constexpr float bodyFrom = 0.34f, bodyTo = 0.06f, fillFrom = 0.30f, fillTo = 0.05f, glowStrength = 0.3f;
    constexpr float inputLine = 0.26f, outputWidth = 1.4f, gainWidth = 1.9f;
    constexpr float outputLine = 0.5f, threadLines[] = { 0.2f, 0.15f, 0.11f, 0.08f, 0.05f }, threadLean = 0.085f;
    constexpr int gainThreads = 8;
    constexpr float gainThreadFrom = 0.42f, gainThreadBy = -0.315f;
    constexpr float glowCellUnits = 3.5f;       // the glow is blurred by two of these
    constexpr bool gainRestsOnZero = false;     // no gain change: no line along 0 dB
    constexpr float hiddenByGlass = 0.4f;         // with less than this much of the levels left, nothing of them comes through glass (1/255 at most)

    /** Where a component's top left falls between two device pixels, at `scale` device pixels to a px of its own. */
    juce::Point<float> pixelPhase (const juce::Component& c, float scale)
    {
        auto* top = c.getTopLevelComponent();
        const float own = juce::Component::getApproximateScaleFactorForComponent (&c);
        if (top == nullptr || own <= 0.0f) return {};
        const auto p = top->getLocalPoint (&c, juce::Point<float>()) * (scale / own);
        return { p.x - std::floor (p.x), p.y - std::floor (p.y) };
    }

    /** In steps of a sixteenth: good enough to be sharp, and the same after tiny errors. */
    float roughly (float phase) { const float f = std::round (phase * 16.0f) / 16.0f; return f >= 1.0f ? 0.0f : f; }

    juce::uint32 pack (float a, float r, float g, float b) noexcept
    {
        return ((juce::uint32) (int) (a * 255.0f + 0.5f) << 24) | ((juce::uint32) (int) (r * 255.0f + 0.5f) << 16)
             | ((juce::uint32) (int) (g * 255.0f + 0.5f) << 8) | (juce::uint32) (int) (b * 255.0f + 0.5f);
    }

    struct Rgb { float r, g, b; explicit Rgb (juce::Colour c) : r (c.getFloatRed()), g (c.getFloatGreen()), b (c.getFloatBlue()) {} };
}

//==============================================================================
bool HistoryRaster::Layout::operator== (const Layout& o) const noexcept
{
    auto same = [] (float a, float b) { return juce::exactlyEqual (a, b); };
    return area == o.area && same (zeroY, o.zeroY) && same (pxPerDb, o.pxPerDb) && same (threadFloor, o.threadFloor)
        && same (fadeFrom, o.fadeFrom) && same (fadeTo, o.fadeTo) && same (bodyTop, o.bodyTop) && same (bodyBottom, o.bodyBottom)
        && same (gainDepth, o.gainDepth) && same (leftFade, o.leftFade) && same (rightFade, o.rightFade) && same (unit, o.unit)
        && same (columnPx, o.columnPx) && same (gridStepDb, o.gridStepDb) && same (rangeDb, o.rangeDb) && gain == o.gain;
}

bool HistoryRaster::set (const st::HistoryReader& r, double pos, double fpp, const Layout& l)
{
    const bool otherLayout = ! (l == layout), otherReader = reader != &r;
    if (! otherReader && juce::exactlyEqual (pos, position) && juce::exactlyEqual (fpp, framesPerPixel) && ! otherLayout) return dirty;
    reader = &r;
    position = pos;
    framesPerPixel = fpp;
    layout = l;
    if (otherLayout)
        tablesReady = false;
    if (otherLayout || otherReader) heardTo = lookedTo = 0;
    if (scale <= 0.0f || layout.area.isEmpty()) return dirty = true;     // the first drawing finds out about the pixels
    if (! tablesReady) makeTables();
    silent = allSilent();
    if (silent && ! dirty && ((band.isEmpty() && drawnBand.isEmpty()) || (drawnSilent && ! easesIn (drawnSettled)))) return false;
    sample();
    return dirty = dirty || looksDifferent();
}

/** True if no frame within the picture shows anything. Looks at each frame once only. */
bool HistoryRaster::allSilent()
{
    const uint32_t end = reader->end();
    if (end < lookedTo) heardTo = lookedTo = 0;          // another history
    const float lowest = lowestDb();
    for (uint32_t f = juce::jmax (lookedTo, reader->begin()); f < end; ++f)
    {
        const auto& x = reader->at (f);
        if (-x.inDb < lowest || -x.outDb < lowest || std::abs (x.grDb) * layout.pxPerDb > 0.01f) heardTo = f + 1;
    }
    lookedTo = end;
    const double per = juce::jmax (1.0, std::round (framesPerPixel * (double) layout.columnPx));
    return position - (double) layout.area.getWidth() * framesPerPixel - 3.0 * per > (double) heardTo;
}

juce::Rectangle<int> HistoryRaster::getChangedArea() const
{
    const auto all = layout.area.getSmallestIntegerContainer();
    if (scale <= 0.0f || ! tablesReady || drawn[0].empty()) return all;
    auto changed = band.getUnionWith (drawnBand);     // (an empty one is where the picture ends: the rows in between change sides)
    if (changed.isEmpty()) return {};
    if (juce::jmax (settled, drawnSettled) > 0) changed = changed.getUnionWith ({ changed.getStart(), fadeEnd });
    if (! whole.isNull()) changed = { changed.getStart() - 2, changed.getEnd() + 2 };       // (shrinking mixes neighbours)
    auto toY = [this] (int row) { return ((float) (row + origin.y) - phase.y) / scale; };
    return all.getIntersection (juce::Rectangle<int>::leftTopRightBottom (all.getX(), (int) std::floor (toY (changed.getStart()) - 0.01f),
                                                                         all.getRight(), (int) std::ceil (toY (changed.getEnd()) + 0.01f)));
}

bool HistoryRaster::isStillIn (juce::Rectangle<float> area) const
{
    if (scale <= 0.0f || ! tablesReady || ! any) return tablesReady && ! any;
    auto column = [&] (float x) { return juce::jlimit (0, width - 1, (int) (x * scale + phase.x) - origin.x); };
    const float top = toImageY (area.getY()) - 0.5f * outputWidth * layout.unit * scale - 2.0f;
    const bool levels = area.getY() < layout.fadeTo - hiddenByGlass * (layout.fadeTo - layout.fadeFrom);
    if (levels && easesIn (settled)) return false;
    const float lean = threadLean * 5.0f, threadsTo = toImageY (layout.threadFloor) * lean, zero = toImageY (layout.zeroY);
    for (auto x = (size_t) column (area.getX()), end = (size_t) column (area.getRight()); x <= end; ++x)
    {
        const float change = gain[x] > zero + 0.01f ? gain[x] + 8.0f * glowCell : 0.0f;
        if (change > top || (levels && juce::jmax (in[x] + 0.5f / softIn[x], out[x] * (1.0f - lean) + threadsTo) > top)) return false;
    }
    return true;
}

/** Brings the pixels up to date; false if there is nothing to draw. */
bool HistoryRaster::prepare (juce::Graphics& g, const juce::Component& owner)
{
    if (reader == nullptr || layout.area.isEmpty()) return false;
    const float wanted = juce::jlimit (1.0f, 2.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    const auto exact = pixelPhase (owner, wanted);
    const juce::Point<float> where { roughly (exact.x), roughly (exact.y) };
    off = { std::remainder (where.x - exact.x, 1.0f), std::remainder (where.y - exact.y, 1.0f) };
    if (! tablesReady || std::abs (wanted - scale) > 0.001f || where != phase)
    {
        scale = wanted;
        phase = where;
        makeTables();
        sample();
        dirty = true;
    }
    if (dirty) render();
    dirty = false;
    return true;
}

/** What only depends on the row or on the column. */
void HistoryRaster::makeTables()
{
    const auto device = (layout.area * scale + phase).getSmallestIntegerContainer();
    origin = device.getPosition();
    width = juce::jmax (1, device.getWidth());
    height = juce::jmax (1, device.getHeight());
    columns = (width + stripWidth - 1) / stripWidth * stripWidth;
    const auto n = (size_t) columns;
    for (auto* v : { &in, &out, &gain, &presence, &edgeFade, &softIn, &softGain, &lineFade }) v->assign (n, 0.0f);
    for (auto& v : drawn) v.clear();
    drawnBand = {};
    image = side = above = below = whole = {};
    settled = drawnSettled = 0;
    dirty = tablesReady = true;

    glowCell = glowCellUnits * layout.unit * scale;
    glowW = (int) std::ceil ((float) width / glowCell) + 1;
    gridEdge.assign (n, 0.0f);          // (the columns that only fill up the last strip stay empty)
    cell.assign (n, 0);
    cellPart.assign (n, 0.0f);
    evenStrip.assign (n / stripWidth, 0);
    const float left = layout.area.getX(), right = layout.area.getRight();
    for (size_t x = 0; x < n; ++x)
    {
        const float px = ((float) (origin.x + (int) x) + 0.5f - phase.x) / scale;
        if ((int) x < width) gridEdge[x] = juce::jmin (clamp01 ((px - left) / layout.leftFade), clamp01 ((right - px) / layout.rightFade));
        const float c = juce::jmax (0.0f, ((float) x + 0.5f) * (1.0f / glowCell) - 0.5f);
        cell[x] = juce::jmin (glowW - 2, (int) c);
        cellPart[x] = c - (float) cell[x];
    }
    for (size_t s = 0; s < evenStrip.size(); ++s)
        evenStrip[s] = *std::min_element (gridEdge.begin() + (int) s * stripWidth, gridEdge.begin() + (int) (s + 1) * stripWidth) >= 1.0f;

    rows.resize ((size_t) height);
    rowFade.resize ((size_t) height);
    for (auto& v : filledColours) v.resize ((size_t) height);
    const float zero = toImageY (layout.zeroY), bodyTop = toImageY (layout.bodyTop), bodyBottom = toImageY (layout.bodyBottom);
    const float depth = layout.gainDepth * scale, gridHalf = 0.5f * layout.unit * scale;
    const Rgb body (st::Theme::get().textFaint), ink (layout.gain);
    fadeEnd = 0;
    for (int y = 0; y < height; ++y)
    {
        auto& row = rows[(size_t) y];
        const float yy = (float) y + 0.5f;
        row.grid = 0.0f;
        if (layout.gridStepDb > 0.0f)
            for (float db = 0.0f; db < layout.rangeDb - 0.1f; db += layout.gridStepDb)
                row.grid = juce::jmax (row.grid, (db > 0.0f ? gridLine : gridZero) * clamp01 (gridHalf + 0.5f - std::abs (yy - toImageY (layout.zeroY + db * layout.pxPerDb))));
        row.fade = rowFade[(size_t) y] = clamp01 ((layout.fadeTo - (yy - phase.y + (float) origin.y) / scale) / (layout.fadeTo - layout.fadeFrom));
        row.body = row.fade * juce::jmap (clamp01 ((yy - bodyTop) / (bodyBottom - bodyTop)), bodyFrom, bodyTo);
        row.gain = juce::jmap (clamp01 ((yy - zero) / depth), fillFrom, fillTo) * clamp01 (yy - zero + 0.5f);
        const float c = juce::jmax (0.0f, yy / glowCell - 0.5f);
        row.cell = (int) c;
        row.cellPart = c - (float) row.cell;
        if (row.fade > 0.0f) fadeEnd = y + 1;

        // in the even fill of the gain change, where the columns are not faded
        for (const bool under : { false, true })
        {
            const float b = under ? row.body : 0.0f, l = row.grid * (1.0f - b), p = row.gain, k = 1.0f - p;
            filledColours[under ? 1 : 0][(size_t) y] = pack ((l + b) * k + p, (l + body.r * b) * k + ink.r * p, (l + body.g * b) * k + ink.g * p, (l + body.b * b) * k + ink.b * p);
        }
    }
}

/** The whole picture if every column lay outside (or inside) all the way down. */
juce::Image HistoryRaster::makeStill (Body kind) const
{
    const Rgb body (st::Theme::get().textFaint);
    juce::Image still (juce::Image::ARGB, columns, height, false);
    const juce::Image::BitmapData bd (still, juce::Image::BitmapData::writeOnly);
    for (int y = 0; y < height; ++y)
    {
        const auto& row = rows[(size_t) y];
        auto* px = reinterpret_cast<juce::uint32*> (bd.getLinePointer (y));
        for (int x = 0; x < columns; ++x)
        {
            const float e = gridEdge[(size_t) x], c = kind == inside ? row.body * e : 0.0f, l = row.grid * e * (1.0f - c);
            px[x] = pack (l + c, l + body.r * c, l + body.g * c, l + body.b * c);
        }
    }
    return still;
}

//==============================================================================
void HistoryRaster::drawRows (juce::Graphics& g, const juce::Image& from, int first, int end, int firstRow, int left, int right) const
{
    if (first >= end || left >= right) return;
   #if JUCE_MAC
    // (a part of an image would be a new image to the system each time, copied to the graphics card once more)
    juce::Graphics::ScopedSaveState state (g);
    if (! g.reduceClipRegion (left, first, right - left, end - first)) return;
    if (! off.isOrigin()) g.addTransform (juce::AffineTransform::translation (-off));
    g.drawImageAt (from, 0, firstRow);
   #else
    g.drawImageAt (from.getClippedImage ({ left, first - firstRow, right - left, end - first }), left, first);
   #endif
}

/** Which part of the picture is in which image: `part (image, its rows from, to, the first row the image holds, columns from, to)`. */
template <typename Function>
void HistoryRaster::forEachPart (juce::Range<int> needed, Function&& part)
{
    if (needed.getStart() < drawnBand.getStart())
    {
        if (above.isNull()) above = makeStill (outside);
        part (above, 0, drawnBand.getStart(), 0, 0, columns);
    }
    if (! drawnBand.isEmpty()) part (image, drawnBand.getStart(), drawnBand.getEnd(), drawnBand.getStart(), 0, columns);
    if (needed.getEnd() > drawnBand.getEnd() && drawnBand.getEnd() < height)
    {
        if (below.isNull()) below = makeStill (inside);
        const int beside = hasSide() ? drawnSettled : 0;
        part (below, drawnBand.getEnd(), fadeEnd, 0, beside, columns);
        part (below, juce::jmax (fadeEnd, drawnBand.getEnd()), height, 0, 0, columns);
        if (beside > 0) part (side, drawnBand.getEnd(), fadeEnd, drawnBand.getEnd(), 0, beside);
    }
}

void HistoryRaster::draw (juce::Graphics& g, const juce::Component& owner)
{
    if (! prepare (g, owner)) return;
    juce::Graphics::ScopedSaveState state (g);
    g.setOpacity (1.0f);

    // A small window on a coarse screen has fewer pixels than the picture. The system shrinks each image by itself, so all of
    // it has to be in one then, or the lines look different.
    if (g.getInternalContext().getPhysicalPixelScaleFactor() < 0.999f)
    {
        if (whole.isNull() || ! wholeIsNew) putTogether();
        g.addTransform (juce::AffineTransform::translation ((float) origin.x - phase.x, (float) origin.y - phase.y).scaled (1.0f / scale));
        g.drawImageAt (whole, 0, 0);
        return;
    }
    whole = {};

    // whole device pixels, so that the edges between the parts are sharp
    g.addTransform (juce::AffineTransform::translation ((float) origin.x - phase.x + off.x + st::paint::pastThePixel,
                                                        (float) origin.y - phase.y + off.y + st::paint::pastThePixel).scaled (1.0f / scale));
    forEachPart (g.getClipBounds().getVerticalRange(), [&] (const juce::Image& from, int first, int end, int firstRow, int left, int right)
    {
        drawRows (g, from, first, end, firstRow, left, right);
    });
}

void HistoryRaster::putTogether()
{
    if (whole.isNull()) whole = juce::Image (juce::Image::ARGB, width, height, false);
    const juce::Image::BitmapData to (whole, juce::Image::BitmapData::writeOnly);
    forEachPart ({ 0, height }, [&] (const juce::Image& source, int first, int end, int firstRow, int left, int right)
    {
        right = juce::jmin (right, width);
        if (first >= end || left >= right) return;
        const juce::Image::BitmapData from (source, juce::Image::BitmapData::readOnly);
        for (int y = first; y < end; ++y) std::memcpy (to.getPixelPointer (left, y), from.getPixelPointer (left, y - firstRow), (size_t) (right - left) * 4);
    });
    wholeIsNew = true;
}

void HistoryRaster::drawSoft (juce::Graphics& g, const juce::Component& owner)
{
    if (! prepare (g, owner)) return;

    // blocks of about 4 px, only those in the clip
    const int f = juce::jmax (2, juce::roundToInt (4.0f * scale));
    const auto clip = (g.getClipBounds().toFloat() * scale + phase).getSmallestIntegerContainer().translated (-origin.x, -origin.y);
    const int bx0 = juce::jmax (0, clip.getX() / f - 1), by0 = juce::jmax (0, clip.getY() / f - 1);
    const int bx1 = juce::jmin (width / f, clip.getRight() / f + 2), by1 = juce::jmin (height / f, clip.getBottom() / f + 2);
    if (bx1 <= bx0 || by1 <= by0) return;
    if (by0 * f < drawnBand.getStart() && above.isNull()) above = makeStill (outside);
    if (by1 * f > drawnBand.getEnd() && below.isNull()) below = makeStill (inside);

    juce::Image small (juce::Image::ARGB, bx1 - bx0, by1 - by0, false, juce::SoftwareImageType());
    {
        const juce::Image::BitmapData dst (small, juce::Image::BitmapData::writeOnly);
        std::unique_ptr<juce::Image::BitmapData> parts[3], beside;
        if (! above.isNull()) parts[0] = std::make_unique<juce::Image::BitmapData> (above, juce::Image::BitmapData::readOnly);
        if (! drawnBand.isEmpty()) parts[1] = std::make_unique<juce::Image::BitmapData> (image, juce::Image::BitmapData::readOnly);
        if (! below.isNull()) parts[2] = std::make_unique<juce::Image::BitmapData> (below, juce::Image::BitmapData::readOnly);
        if (hasSide()) beside = std::make_unique<juce::Image::BitmapData> (side, juce::Image::BitmapData::readOnly);
        const auto bytes = (size_t) ((bx1 - bx0) * f) * 4, sideBytes = beside != nullptr ? juce::jmin (bytes, (size_t) juce::jmax (0, drawnSettled - bx0 * f) * 4) : 0;
        std::vector<juce::uint16> sums (bytes);      // (16 rows of bytes at most)
        auto add = [&sums] (size_t from, size_t to, const juce::uint8* p)
        {
            auto* s = sums.data() + from;
            const int n = (int) to - (int) from;
            for (int i = 0; i < n; ++i) s[i] = (juce::uint16) (s[i] + p[i]);
        };
        const auto area = (juce::uint32) (f * f);
        for (int by = by0; by < by1; ++by)
        {
            std::fill (sums.begin(), sums.end(), (juce::uint16) 0);
            for (int y = by * f; y < (by + 1) * f; ++y)
            {
                const auto* p = y < drawnBand.getStart() ? parts[0]->getPixelPointer (bx0 * f, y)
                              : y < drawnBand.getEnd()   ? parts[1]->getPixelPointer (bx0 * f, y - drawnBand.getStart())
                                                         : parts[2]->getPixelPointer (bx0 * f, y);
                const bool besideHere = sideBytes > 0 && y >= drawnBand.getEnd() && y < fadeEnd;
                if (besideHere) add (0, sideBytes, beside->getPixelPointer (bx0 * f, y - drawnBand.getEnd()));
                const size_t rest = besideHere ? sideBytes : 0;
                add (rest, bytes, p + rest);
            }
            auto* d = dst.getLinePointer (by - by0);
            const auto* s = sums.data();
            for (int bx = bx0; bx < bx1; ++bx, d += 4)
            {
                juce::uint32 total[4] {};
                for (int i = 0; i < f; ++i, s += 4)
                    for (int c = 0; c < 4; ++c) total[c] += s[c];
                for (int c = 0; c < 4; ++c) d[c] = (juce::uint8) (total[c] / area);
            }
        }
    }
    g.setOpacity (1.0f);
    g.drawImageTransformed (small, juce::AffineTransform::translation ((float) bx0, (float) by0).scaled ((float) f)
                                       .translated ((float) origin.x - phase.x, (float) origin.y - phase.y).scaled (1.0f / scale));
}

//==============================================================================
/** The lines at every pixel column, and which rows they touch. */
void HistoryRaster::sample()
{
    const auto& a = layout.area;
    const float lowest = lowestDb();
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
    any = points.size() >= 2;
    settled = starts = 0;
    if (! any)
    {
        std::fill (in.begin(), in.end(), toImageY (layout.zeroY + lowest * layout.pxPerDb));
        out = in;
        std::fill (gain.begin(), gain.end(), toImageY (layout.zeroY));
        std::fill (edgeFade.begin(), edgeFade.end(), 0.0f);
        std::fill (presence.begin(), presence.end(), 0.0f);
        findBand();
        return;
    }

    // a soft curve through the points that never overshoots them (monotone cubic)
    const size_t n = points.size();
    slopes.assign (n, {});
    for (size_t i = 1; i + 1 < n; ++i)
        for (auto m : { &Point::in, &Point::out, &Point::gain })
        {
            const float d0 = points[i].*m - points[i - 1].*m, d1 = points[i + 1].*m - points[i].*m;
            slopes[i].*m = d0 * d1 > 0.0f ? 2.0f * d0 * d1 / (d0 + d1) : 0.0f;
        }

    const float right = a.getRight(), pxPerPoint = (float) ((double) per / framesPerPixel);
    const float zero = toImageY (layout.zeroY), opens = 3.2f * layout.unit * scale;
    for (int x = 0; x < width; ++x)
    {
        const auto i = (size_t) x;
        const float px = ((float) (origin.x + x) + 0.5f - phase.x) / scale;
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
        const float p = clamp01 ((gain[i] - zero) / opens);    // no gain change: no glow and no threads (and no line along 0 dB)
        presence[i] = p * p * (3.0f - 2.0f * p);
        const float ease = clamp01 (u * pxPerPoint / 30.0f);   // eases in where a fresh history starts
        if (ease < 1.0f) settled = x + 1;
        if (ease <= 0.0f) starts = x + 1;
        edgeFade[i] = gridEdge[i] * ease;
    }

    settled = juce::jmin (columns, (settled + stripWidth - 1) / stripWidth * stripWidth);
    starts = starts / stripWidth * stripWidth;

    // each column shows the stretch of the line halfway to its neighbours: centre it on that, so steep edges end where they should
    for (auto* v : { &in, &out, &gain })
    {
        float before = v->front();
        for (size_t i = 0; i < (size_t) width; ++i)
        {
            const float here = (*v)[i], after = (*v)[juce::jmin (i + 1, (size_t) width - 1)];
            (*v)[i] = 0.25f * (before + after) + 0.5f * here;
            before = here;
        }
        std::fill (v->begin() + width, v->end(), (*v)[(size_t) width - 1]);
    }
    findBand();
}

/** Compared with the lines as they were drawn, so that slow movements add up until they are seen. */
bool HistoryRaster::looksDifferent() const
{
    if (band.isEmpty() && drawnBand.isEmpty() && ! drawn[0].empty()) return false;
    const std::vector<float>* now[] = { &in, &out, &gain, &edgeFade, &presence };
    for (size_t k = 0; k < 5; ++k)
    {
        const auto &v = *now[k], &w = drawn[k];
        if (v.size() != w.size()) return true;
        const float visible = k >= 3 ? 0.001f : 0.004f;                        // a part of an opacity, and of a pixel
        const float hidden = k < 2 ? (float) fadeEnd + 1.0f : 1.0e9f;          // the levels move unseen down there
        Float4 most = four (0.0f);
        for (size_t x = 0; x < v.size(); x += 4)
            most = larger (most, magnitude (smaller (load4 (&v[x]), four (hidden)) - smaller (load4 (&w[x]), four (hidden))));
        if (largest (most) > visible) return true;
    }
    return false;
}

void HistoryRaster::findBand()
{
    band = {};
    const float zero = toImageY (layout.zeroY), fine = layout.unit * scale;
    band = { height, height };
    if (! any) return;

    // a steep edge crosses several rows within one column: spread it over as many
    float bodyEnd = 0.0f, bodyStart = 1.0e9f, gainEnd = 0.0f;
    auto soften = [this] (const std::vector<float>& y, std::vector<float>& s, float& start, float& end)
    {
        const auto last = (size_t) width - 1;
        for (size_t x = 0; x < (size_t) width; ++x)
        {
            const float spread = juce::jmax (1.0f, 0.5f * std::abs (y[x < last ? x + 1 : last] - y[x > 0 ? x - 1 : 0]));
            s[x] = 1.0f / spread;
            start = juce::jmin (start, y[x] - 0.5f * spread);
            end = juce::jmax (end, y[x] + 0.5f * spread);
        }
        std::fill (s.begin() + width, s.end(), 1.0f);
    };
    float gainStart = 1.0e9f;
    soften (in, softIn, bodyStart, bodyEnd);
    soften (gain, softGain, gainStart, gainEnd);

    const float beside = 0.5f * juce::jmax (1.0f, outputWidth, gainWidth) * fine + 1.5f;       // what a line covers around its middle
    const auto [outLeast, outMost] = std::minmax_element (out.begin(), out.end());
    const float highest = juce::jmin (bodyStart, bodyStart - beside, *outLeast - beside);
    const float lowestThread = *outMost + (toImageY (layout.threadFloor) - *outMost) * threadLean * 5.0f;
    const float deepest = juce::jmax (bodyEnd + beside, *outMost + beside, lowestThread + beside);
    int from = juce::jmin (fadeEnd, (int) std::floor (highest)), to = juce::jmin (fadeEnd, (int) std::ceil (deepest) + 1);

    // the gain change is not faded towards the bottom
    const float most = *std::max_element (gain.begin(), gain.end());
    const bool changes = *std::max_element (presence.begin(), presence.end()) > 0.0f;
    if (changes || gainRestsOnZero)
    {
        const float around = changes ? 8.0f * glowCell : beside;
        from = juce::jmin (from, (int) std::floor (zero - around));
        to = juce::jmax (to, (int) std::ceil (juce::jmax (gainEnd, most + around)) + 1);
    }
    from = juce::jlimit (0, height, from);
    band = { from, juce::jlimit (from, height, to) };
    if (band.isEmpty()) band = { height, height };
}

//==============================================================================
void HistoryRaster::renderGlow()
{
    const float deepest = *std::max_element (gain.begin(), gain.end());
    glowH = juce::jlimit (1, (int) std::ceil ((float) height / glowCell) + 1, (int) std::ceil (deepest / glowCell) + 7);
    const auto cells = (size_t) glowW * (size_t) glowH;
    glow.assign (cells, 0.0f);
    glowScratch.resize (cells);
    glowRows.resize ((size_t) glowW);
    strokeRows.assign ((size_t) glowW, {});

    // a wide stroke along the line at low resolution ...
    auto column = [&] (int c) { return (size_t) juce::jlimit (0, width - 1, (int) (((float) c + 0.5f) * glowCell)); };
    for (int c = 0; c < glowW; ++c)
    {
        const float strength = glowStrength * presence[column (c)];
        if (strength <= 0.0f) continue;
        const float yc = gain[column (c)] / glowCell, half0 = 0.5f * (yc + gain[column (c - 1)] / glowCell), half1 = 0.5f * (yc + gain[column (c + 1)] / glowCell);
        const float lo = juce::jmin (yc, half0, half1) - 1.5f, hi = juce::jmax (yc, half0, half1) + 1.5f;   // the stretch of the line in this column
        const float stretch = std::sqrt (1.0f + juce::square (half1 - half0));
        const int first = juce::jmax (0, (int) (lo - 0.5f)), last = juce::jmin (glowH - 1, (int) (hi + 0.5f));
        strokeRows[(size_t) c] = { first, juce::jmax (first, last + 1) };
        for (int y = first; y <= last; ++y)
        {
            const float at = (float) y + 0.5f;
            glow[(size_t) y * (size_t) glowW + (size_t) c] = strength * clamp01 (juce::jmin (1.5f - std::abs (at - yc) / stretch, at - lo, hi - at));
        }
    }

    // ... blurred with two boxes of five cells
    constexpr int r = 2;
    constexpr float share = 1.0f / (float) (2 * r + 1);
    std::vector<float> wide ((size_t) (glowW + 2 * r));
    for (int pass = 0; pass < 2; ++pass)
    {
        for (int y = 0; y < glowH; ++y)
        {
            const float* s = &glow[(size_t) y * (size_t) glowW];
            float* d = &glowScratch[(size_t) y * (size_t) glowW];
            std::copy (s, s + glowW, wide.begin() + r);
            for (int k = 0; k < r; ++k) { wide[(size_t) k] = s[0]; wide[(size_t) (glowW + r + k)] = s[glowW - 1]; }
            const float* p = wide.data();
            for (int x = 0; x < glowW; ++x) d[x] = (p[x] + p[x + 1] + p[x + 2] + p[x + 3] + p[x + 4]) * share;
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

    // where there is anything of it to be seen
    constexpr float unseen = 0.3f / 255.0f;
    for (int c = 0; c < glowW; ++c)
    {
        int first = glowH, last = 0;
        for (int k = juce::jmax (0, c - 2 * r); k <= juce::jmin (glowW - 1, c + 2 * r); ++k)
            if (const auto s = strokeRows[(size_t) k]; ! s.isEmpty()) { first = juce::jmin (first, s.getStart() - 2 * r); last = juce::jmax (last, s.getEnd() + 2 * r); }
        first = juce::jmax (0, first);
        last = juce::jmin (glowH, last);
        auto at = [&] (int y) { return glow[(size_t) y * (size_t) glowW + (size_t) c]; };
        while (first < last && at (first) < unseen) ++first;
        while (first < last && at (last - 1) < unseen) --last;
        glowRows[(size_t) c] = { juce::jmin (first, last), last };
    }
}

/** Pixels whose colours are worked out one by one: at the sides, on an edge or in the glow. */
template <int body, int gainKind, bool grid, int wide>
void HistoryRaster::shade (const Pixels& to, int from, int end, int x0) const
{
    const Rgb grey (st::Theme::get().textFaint), ink (layout.gain);
    const float *pin = &in[(size_t) x0], *sin = &softIn[(size_t) x0], *e = &edgeFade[(size_t) x0], *ge = &gridEdge[(size_t) x0];
    const float *pga = &gain[(size_t) x0], *sga = &softGain[(size_t) x0], *pre = &presence[(size_t) x0];
    const Float4 none = four (0.0f), one = four (1.0f), half = four (0.5f), full = four (255.0f);
    const Float4 br = four (grey.r), bg = four (grey.g), bb = four (grey.b), pr = four (ink.r * 255.0f), pg = four (ink.g * 255.0f), pb = four (ink.b * 255.0f);
    constexpr bool glows = gainKind >= glowing;
    float upper[wide], lower[wide], step[wide];     // the glow at these columns, in the two rows of cells around y
    int held = -2;                      // (none, and none that the first row follows)

    auto* px = to.at (x0, from);
    for (int y = from; y < end; ++y, px += to.stride)
    {
        const auto& row = rows[(size_t) y];
        const Float4 yy = four ((float) y + 0.5f), bodyAlpha = four (row.body), gridAlpha = four (row.grid), gainAlpha = four (row.gain), mix = four (row.cellPart);
        if constexpr (glows)
            if (row.cell != held)
            {
                auto spread = [&] (float* d, int line)
                {
                    const float* s = &glow[(size_t) juce::jmin (glowH - 1, line) * (size_t) glowW];
                    for (int i = 0; i < wide; ++i)
                    {
                        const float* at = s + cell[(size_t) (x0 + i)];
                        d[i] = at[0] + (at[1] - at[0]) * cellPart[(size_t) (x0 + i)];
                    }
                };
                if (row.cell == held + 1) std::copy (lower, lower + wide, upper);
                else spread (upper, row.cell);
                spread (lower, row.cell + 1);
                for (int i = 0; i < wide; ++i) step[i] = lower[i] - upper[i];
                held = row.cell;
            }

        for (int i = 0; i < wide; i += 4)
        {
            Float4 p = none;
            if constexpr (gainKind != noGain)
            {
                if constexpr (gainKind != glowing) p = gainAlpha * load4 (pre + i);
                if constexpr (gainKind == shaded)  p = clamp01 ((load4 (pga + i) - yy) * load4 (sga + i) + half) * p;
                if constexpr (glows)
                {
                    const Float4 shine = load4 (upper + i) + load4 (step + i) * mix;
                    if constexpr (gainKind == glowing) p = shine;
                    else p = p + shine - p * shine;
                }
                p = p * load4 (e + i);
                if constexpr (body == outside && ! grid)
                {
                    pixels::write (px + i, p * full + half, p * pr + half, p * pg + half, p * pb + half);
                    continue;
                }
            }

            Float4 a = none, r = none, g = none, b = none;      // 0..255 from here on
            if constexpr (body != outside)
            {
                Float4 c = bodyAlpha * load4 (e + i);
                if constexpr (body == edge) c = clamp01 ((yy - load4 (pin + i)) * load4 (sin + i) + half) * c;
                const Float4 l = grid ? gridAlpha * load4 (ge + i) * (one - c) * full : none;
                c = c * full;
                a = l + c;
                r = l + br * c;
                g = l + bg * c;
                b = l + bb * c;
            }
            else if constexpr (grid) a = r = g = b = gridAlpha * load4 (ge + i) * full;

            const Float4 k = one - p;
            pixels::write (px + i, a * k + p * full + half, r * k + p * pr + half, g * k + p * pg + half, b * k + p * pb + half);
        }
    }
}

/** The rows from..end of `wide` columns that all lie in the same kind of stretch. */
template <int wide>
void HistoryRaster::fill (const Pixels& to, int from, int end, int x0, Body body, Gain gainKind, bool even) const
{
    if (from >= end) return;
    auto* px = to.at (x0, from);
    if (gainKind == noGain && body != edge && (body == outside || x0 >= settled))
    {
        const auto& still = body == outside ? to.above : to.below;
        const auto* s = reinterpret_cast<const juce::uint32*> (still.getLinePointer (from)) + x0;
        for (int y = from; y < end; ++y, px += to.stride, s += still.lineStride / 4) std::memcpy (px, s, (size_t) wide * 4);
        return;
    }
    if (gainKind == filled && even && body != edge && x0 >= settled && evenStrip[(size_t) (x0 / stripWidth)] != 0)
    {
        const auto* colours = filledColours[body == inside ? 1 : 0].data();
        for (int y = from; y < end; ++y, px += to.stride) std::fill (px, px + wide, colours[y]);
        return;
    }

    for (int y = from; y < end;)
    {
        const bool grid = rows[(size_t) y].grid > 0.0f;     // a few rows with a grid line, many without
        int next = y + 1;
        while (next < end && (rows[(size_t) next].grid > 0.0f) == grid) ++next;
        auto withGain = [&] (auto b, auto k)
        {
            constexpr int bodyKind = decltype (b)::value, kind = decltype (k)::value;
            if (grid) shade<bodyKind, kind, true, wide> (to, y, next, x0);
            else      shade<bodyKind, kind, false, wide> (to, y, next, x0);
        };
        auto withBody = [&] (auto b)
        {
            if (gainKind == noGain)             withGain (b, std::integral_constant<int, noGain>());
            else if (gainKind == filled)        withGain (b, std::integral_constant<int, filled>());
            else if (gainKind == glowing)       withGain (b, std::integral_constant<int, glowing>());
            else if (gainKind == filledGlowing) withGain (b, std::integral_constant<int, filledGlowing>());
            else                                withGain (b, std::integral_constant<int, shaded>());
        };
        if (body == outside)   withBody (std::integral_constant<int, outside>());
        else if (body == edge) withBody (std::integral_constant<int, edge>());
        else                   withBody (std::integral_constant<int, inside>());
        y = next;
    }
}

/** Everything but the lines, in the rows from..end of one strip. */
void HistoryRaster::fillStrip (const Pixels& to, int x0, int from, int end) const
{
    if (x0 < starts) { fill<stripWidth> (to, from, end, x0, outside, noGain, false); return; }

    // which rows lie on the input's edge, for every four columns and for all of them; and where the gain change ends
    constexpr int groups = stripWidth / 4;
    int edgeFrom[groups], insideFrom[groups];
    const Float4 half = four (0.5f), one = four (1.0f);
    Float4 gainFrom = four (1.0e9f), gainTo = four (0.0f), least = one, most = four (0.0f);
    for (int k = 0; k < groups; ++k)
    {
        const auto x = (size_t) (x0 + 4 * k);
        const Float4 y = load4 (&in[x]), spread = half / load4 (&softIn[x]) + half, g = load4 (&gain[x]), spreadG = half / load4 (&softGain[x]) + half, p = load4 (&presence[x]);
        edgeFrom[k] = (int) std::floor (-largest (spread - y));
        insideFrom[k] = (int) std::ceil (largest (y + spread));
        gainFrom = smaller (gainFrom, g - spreadG);
        gainTo = larger (gainTo, g + spreadG);
        least = smaller (least, p);
        most = larger (most, p);
    }
    const int firstEdge = *std::min_element (edgeFrom, edgeFrom + groups), lastEdge = *std::max_element (insideFrom, insideFrom + groups);
    const int fillEnd = largest (most) > 0.0f ? (int) std::ceil (largest (gainTo)) : 0;         // nothing of the fill from here down
    const int fillEdge = juce::jmin (fillEnd, (int) std::floor (-largest (-gainFrom)));         // all of it down to here ...
    const bool even = -largest (-least) >= 1.0f;                                                // ... and equally strong in all columns

    int shineFrom = height, shineTo = 0;
    if (glowH > 0)
        for (int c = cell[(size_t) x0]; c <= cell[(size_t) (x0 + stripWidth - 1)] + 1; ++c)
            if (const auto r = glowRows[(size_t) c]; ! r.isEmpty())
            {
                shineFrom = juce::jmin (shineFrom, (int) std::floor (((float) r.getStart() - 0.5f) * glowCell));
                shineTo = juce::jmax (shineTo, (int) std::ceil (((float) r.getEnd() + 0.5f) * glowCell));
            }

    for (int y = from; y < end;)
    {
        int next = end;
        for (int row : { firstEdge, lastEdge, shineFrom, shineTo, fillEdge, fillEnd })
            if (row > y) next = juce::jmin (next, row);
        const bool shines = y >= shineFrom && y < shineTo;
        const auto gainKind = y >= fillEnd ? (shines ? glowing : noGain) : (y >= fillEdge ? shaded : (shines ? filledGlowing : filled));
        if (y < firstEdge || y >= lastEdge)
            fill<stripWidth> (to, y, next, x0, y < firstEdge ? outside : inside, gainKind, even);
        else
            for (int k = 0; k < groups; ++k)
            {
                const int a = juce::jlimit (y, next, edgeFrom[k]), b = juce::jlimit (a, next, insideFrom[k]);
                fill<4> (to, y, a, x0 + 4 * k, outside, gainKind, even);
                fill<4> (to, a, b, x0 + 4 * k, edge, gainKind, even);
                fill<4> (to, b, next, x0 + 4 * k, inside, gainKind, even);
            }
        y = next;
    }
}

void HistoryRaster::render()
{
    wholeIsNew = false;
    drawnBand = band;
    drawnSettled = settled;
    drawnSilent = silent;
    drawn[0] = in;
    drawn[1] = out;
    drawn[2] = gain;
    drawn[3] = edgeFade;
    drawn[4] = presence;
    if (drawnBand.isEmpty()) return;

    // as large as needed, in steps, so that they are rarely made anew
    auto makeRoom = [this] (juce::Image& im, int w, int needed)
    {
        if (im.isNull() || im.getWidth() != w || im.getHeight() < needed || im.getHeight() > needed + 192)
            im = juce::Image (juce::Image::ARGB, w, juce::jmax (4, juce::jmin (height, (needed + 32 + 63) / 64 * 64)), false);
    };
    // the row below the last one is drawn as well, a trace of it, where the picture lies between the screen's pixels
    auto repeatLast = [] (const juce::Image::BitmapData& to, int used)
    {
        if (used > 0 && used < to.height) std::memcpy (to.getLinePointer (used), to.getLinePointer (used - 1), (size_t) to.width * 4);
    };
    makeRoom (image, columns, drawnBand.getLength());

    const float zero = toImageY (layout.zeroY), fine = layout.unit * scale;
    glowH = 0;
    if (*std::max_element (presence.begin(), presence.end()) > 0.0f) renderGlow();

    if (above.isNull()) above = makeStill (outside);
    if (below.isNull()) below = makeStill (inside);
    const juce::Image::BitmapData stillAbove (above, juce::Image::BitmapData::readOnly), stillBelow (below, juce::Image::BitmapData::readOnly);
    const juce::Image::BitmapData bd (image, juce::Image::BitmapData::writeOnly);
    const Pixels rowsOfBand { pixels::Target (bd, drawnBand.getStart()), stillAbove, stillBelow };
    for (int x0 = 0; x0 < columns; x0 += stripWidth) fillStrip (rowsOfBand, x0, drawnBand.getStart(), drawnBand.getEnd());
    if (hasSide())
    {
        makeRoom (side, drawnSettled, fadeEnd - drawnBand.getEnd());
        const juce::Image::BitmapData sideBd (side, juce::Image::BitmapData::writeOnly);
        for (int x0 = 0; x0 < drawnSettled; x0 += stripWidth) fillStrip ({ pixels::Target (sideBd, drawnBand.getEnd()), stillAbove, stillBelow }, x0, drawnBand.getEnd(), fadeEnd);
        repeatLast (sideBd, fadeEnd - drawnBand.getEnd());
    }

    const auto spectrum = st::Theme::get().spectrum;
    pixels::Target target (bd, drawnBand.getStart());
    target.columns = width;
    target.endRow = drawnBand.getEnd();
    inLine.follow (in, width);
    outLine.follow (out, width);
    gainLine.follow (gain, width);
    for (size_t x = 0; x < lineFade.size(); ++x) lineFade[x] = presence[x] * edgeFade[x];

    pixels::stroke (target, inLine, 0.0f, 0.0f, fine, spectrum, inputLine, edgeFade, &rowFade);
    pixels::stroke (target, outLine, 0.0f, 0.0f, outputWidth * fine, spectrum, outputLine, edgeFade, &rowFade);
    const float floorY = toImageY (layout.threadFloor);
    for (int k = 0; k < 5; ++k)
        pixels::stroke (target, outLine, floorY, threadLean * (float) (k + 1), fine, spectrum, threadLines[k], edgeFade, &rowFade);

    pixels::stroke (target, gainLine, 0.0f, 0.0f, gainWidth * fine, layout.gain, 1.0f, gainRestsOnZero ? edgeFade : lineFade);
    for (int k = 1; k <= gainThreads; ++k)
    {
        const float part = (float) k / (float) (gainThreads + 1);
        pixels::stroke (target, gainLine, zero, part, fine, layout.gain, gainThreadFrom + gainThreadBy * part, lineFade);
    }
    repeatLast (bd, drawnBand.getLength());
}

} // namespace stcomp
