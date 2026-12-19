#include "Display.h"

namespace stcomp
{

namespace
{
    void setParam (StCompProcessor& p, const juce::String& id, float plain)
    {
        auto& prm = p.param (id);
        prm.setValueNotifyingHost (prm.convertTo0to1 (plain));
    }

    void gesture (StCompProcessor& p, const juce::String& id, bool begin)
    {
        if (begin) p.param (id).beginChangeGesture(); else p.param (id).endChangeGesture();
    }

    float raw (const StCompProcessor& p, const juce::String& id) { return p.apvts.getRawParameterValue (id)->load(); }

    /** Warm white a little lighter: lines and names on the dark display. */
    juce::Colour accentInk (float white) { return st::Theme::get().accent.interpolatedWith (juce::Colours::white, white); }

    /** Pill handle: dark, outlined and faintly filled in warm white, with a light dash. `lit` 0..1 = pointed at or dragged. */
    void paintPill (juce::Graphics& g, juce::Rectangle<float> r, float lit, float presence = 1.0f)
    {
        const auto& t = st::Theme::get();
        const float rad = r.getHeight() * 0.5f;
        st::paint::softShadow (g, r.translated (0.0f, 2.0f), rad, 5.0f, 0.5f);
        g.setColour (t.bg1.interpolatedWith (t.bg2, 0.6f));
        g.fillRoundedRectangle (r, rad);
        g.setColour (t.accent.withAlpha ((0.24f + 0.14f * lit) * presence));
        g.fillRoundedRectangle (r, rad);
        g.setColour (accentInk (0.4f * lit).withMultipliedAlpha (presence));
        g.drawRoundedRectangle (r, rad, 1.45f);
        g.setColour (t.curve.withMultipliedAlpha (presence));
        g.fillRoundedRectangle (juce::Rectangle<float> (r.getWidth() * 0.36f, 1.6f).withCentre (r.getCentre()), 0.8f);
    }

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

    float clamp01 (float v) noexcept { return juce::jmin (1.0f, juce::jmax (0.0f, v)); }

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

//==============================================================================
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
    g.addTransform (juce::AffineTransform::translation ((float) origin.x - phase.x, (float) origin.y - phase.y).scaled (1.0f / scale));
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

//==============================================================================
namespace
{
    // The drawing, in design px from the component's top left (it starts right under the header).
    constexpr float liveX = 910.4f;                              // the live edge
    constexpr float plotTop = 17.8f, plotHeight = 426.24f;         // 0 dB, and the height of the whole dB range
    constexpr float threadFloorY = 501.0f;
    constexpr float levelFadeFrom = 366.5f, levelFadeTo = 508.8f;
    constexpr float bodyTopY = 60.8f, bodyBottomY = 468.8f;
    constexpr float gainFillDepth = 109.0f;
    constexpr float leftFadePx = 77.4f, rightFadePx = 27.2f;
    constexpr float lineUnit = 0.8f;
    constexpr float scaleRight = 942.4f;                         // the dB numbers end here
    constexpr float pillFromEdge = 59.2f, pillWidth = 48.0f, pillHeight = 17.6f, valueBelowPill = 20.0f;
    constexpr float chipX = 17.6f, chipY = 24.2f, chipHeight = 24.0f;
}

LevelDisplay::LevelDisplay (StCompProcessor& p) : proc (p), reader (p.getEngine().history, 4096, 260.0f)
{
    setTooltip ("Level history: input (soft body), output (line) and gain reduction (purple; upward gain in blue). Drag the threshold line; on its handle, double-click to type a value, "
#if JUCE_MAC
                "Cmd-click to reset.");
#else
                "Ctrl-click to reset.");
#endif
}

void LevelDisplay::repaintPlot()
{
    repaint (getLocalBounds().withWidth ((int) std::ceil (liveX) + 1));   // the numbers beside it stay as they are
}

void LevelDisplay::tick (double dt)
{
    reader.update();
    const double before = scroll.getPosition();
    bool changed = std::abs (scroll.update (dt, reader.end(), reader.getFrameRate()) - before) > 1.0e-3 || dragging;

    lineLit.setTarget (hoverLine || dragging ? 1.0f : 0.0f);
    chipLit.setTarget (hoverChip ? 1.0f : 0.0f);
    changed |= lineLit.tick (dt, 18.0f);
    changed |= chipLit.tick (dt, 18.0f);

    const float threshold = raw (proc, ids::threshold);
    const int styleNow = (int) proc.getStyle();
    changed |= ! juce::exactlyEqual (threshold, shownThreshold) || styleNow != shownStyle;
    shownThreshold = threshold;
    shownStyle = styleNow;
    if (changed) repaintPlot();
}

juce::Rectangle<float> LevelDisplay::getPlot() const { return { 0.0f, plotTop, liveX, plotHeight }; }

float LevelDisplay::dbToY (float db) const
{
    return plotTop + plotHeight * juce::jlimit (0.0f, 1.0f, -db / rangeDb);
}

juce::Rectangle<float> LevelDisplay::handleBounds() const
{
    return juce::Rectangle<float> (pillWidth, pillHeight).withCentre ({ liveX - pillFromEdge, dbToY (raw (proc, ids::threshold)) });
}

bool LevelDisplay::overThreshold (juce::Point<float> p) const
{
    if (overHandle (p)) return true;
    return getPlot().expanded (0.0f, 5.0f).contains (p) && std::abs (p.y - dbToY (raw (proc, ids::threshold))) < 5.0f && ! chip.expanded (4.0f).contains (p);
}

void LevelDisplay::updateRaster()
{
    HistoryRaster::Layout l;
    l.area = getLocalBounds().toFloat().withWidth (liveX);
    l.zeroY = plotTop;
    l.pxPerDb = plotHeight / rangeDb;
    l.threadFloor = threadFloorY;
    l.fadeFrom = levelFadeFrom;
    l.fadeTo = levelFadeTo;
    l.bodyTop = bodyTopY;
    l.bodyBottom = bodyBottomY;
    l.gainDepth = gainFillDepth;
    l.leftFade = leftFadePx;
    l.rightFade = rightFadePx;
    l.unit = lineUnit;
    l.columnPx = 3.0f;
    l.gridStepDb = gridStep();
    l.rangeDb = rangeDb;
    l.gain = proc.isUpward() ? style::upColour() : style::grColour();
    raster.set (reader, scroll.getPosition(), juce::jmax (0.05, (double) seconds * reader.getFrameRate() / (double) liveX), l);
}

void LevelDisplay::paintScene (juce::Graphics& g)
{
    updateRaster();
    raster.drawSoft (g, *this);
}

void LevelDisplay::paint (juce::Graphics& g)
{
    updateRaster();
    raster.draw (g, *this);

    // the dB scale beside the live edge
    if (g.getClipBounds().getRight() > (int) liveX + 4)
    {
        g.setFont (st::fonts::medium (11.6f));
        g.setColour (st::Theme::get().textFaint);
        for (float db = -gridStep(); db > -rangeDb + 0.1f; db -= gridStep())
            g.drawText (juce::String ((int) db), juce::Rectangle<float> (liveX, dbToY (db) - 8.0f, scaleRight - liveX, 16.0f), juce::Justification::centredRight, false);
    }
    paintThreshold (g);
    paintChip (g);
}

void LevelDisplay::paintThreshold (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const float th = raw (proc, ids::threshold), y = dbToY (th), lit = lineLit.current;

    const auto ink = accentInk (0.25f).withAlpha (0.75f + 0.25f * lit);
    juce::ColourGradient fade (ink.withAlpha (0.0f), 0.0f, 0.0f, ink.withAlpha (0.0f), liveX, 0.0f, false);
    fade.addColour (leftFadePx / liveX, ink);
    fade.addColour (1.0 - rightFadePx / liveX, ink);
    g.setGradientFill (fade);
    g.fillRect (juce::Rectangle<float> (0.0f, y - 0.6f - 0.15f * lit, liveX, 1.2f + 0.3f * lit));

    const auto pill = handleBounds();
    paintPill (g, pill, lit);

    const auto text = st::params::formatDb (th);
    if (text != valueText)
    {
        valueText = text;
        juce::GlyphArrangement glyphs;
        glyphs.addLineOfText (st::fonts::semibold (12.1f), text, 0.0f, 0.0f);
        valueGlyphs.clear();
        glyphs.createPath (valueGlyphs);
        const auto b = glyphs.getBoundingBox (0, -1, true);
        valueGlyphs.applyTransform (juce::AffineTransform::translation (-b.getCentreX(), 4.2f));
        valueEdge.clear();
        juce::PathStrokeType (3.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded).createStrokedPath (valueEdge, valueGlyphs);
    }
    const auto place = juce::AffineTransform::translation (pill.getCentreX(), pill.getCentreY() + valueBelowPill);
    g.setColour (t.bg1);
    g.fillPath (valueEdge, place);
    g.setColour (t.silkInk.interpolatedWith (juce::Colours::white, 0.6f * lit));
    g.fillPath (valueGlyphs, place);
}

void LevelDisplay::paintChip (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const auto& info = getStyleInfo (proc.getStyle());
    const juce::String name (info.name), about (info.character);
    const auto nameFont = st::fonts::semibold (14.0f), aboutFont = st::fonts::medium (12.6f);
    constexpr float pad = 11.2f, arrow = 7.2f;
    const float nameW = st::fonts::stringWidth (nameFont, name), aboutW = st::fonts::stringWidth (aboutFont, about);
    const float arrowX = chipX + pad + nameW + 6.0f, aboutX = arrowX + arrow + 8.4f;
    chip = { chipX, chipY, aboutX + aboutW + pad - chipX, chipHeight };

    g.setColour (t.bg1.withAlpha (0.86f + 0.08f * chipLit));
    g.fillRoundedRectangle (chip, 8.0f);
    g.setColour (juce::Colours::white.withAlpha (0.09f).interpolatedWith (t.accent.withAlpha (0.5f), chipLit));
    g.drawRoundedRectangle (chip.reduced (0.4f), 7.6f, 0.8f);
    g.setFont (nameFont);
    g.setColour (accentInk (0.2f));
    g.drawText (name, chip.withX (chipX + pad).withWidth (nameW + 4.0f), juce::Justification::centredLeft, false);
    st::paint::menuArrow (g, { arrowX + arrow * 0.5f, chip.getCentreY() }, accentInk (0.2f), arrow);
    g.setFont (aboutFont);
    g.setColour (t.silkInkQuiet);
    g.drawText (about, chip.withX (aboutX).withWidth (aboutW + 4.0f), juce::Justification::centredLeft, false);
}

void LevelDisplay::showStyleMenu()
{
    auto m = buildStyleMenu (proc.getStyle());
    st::showMenu (m, this, [this] (int id)
    {
        if (id <= 0) return;
        proc.undoManager.beginNewTransaction ("Style");
        gesture (proc, ids::style, true);
        setParam (proc, ids::style, (float) (id - 1));
        gesture (proc, ids::style, false);
        repaint();
    });
}

void LevelDisplay::mouseMove (const juce::MouseEvent& e)
{
    const bool line = overThreshold (e.position), c = chip.contains (e.position);
    hoverLine = line;   // tick() eases to it
    hoverChip = c;
    setMouseCursor (line ? juce::MouseCursor::UpDownResizeCursor : (c ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor));
}

void LevelDisplay::mouseExit (const juce::MouseEvent&)
{
    hoverLine = hoverChip = false;
}

void LevelDisplay::mouseDown (const juce::MouseEvent& e)
{
    if (chip.contains (e.position)) { showStyleMenu(); return; }
    if (! overThreshold (e.position)) return;
    if (overHandle (e.position) && (e.mods.isCommandDown() || e.mods.isAltDown()))
    {
        // the knobs' reset
        auto& p = proc.param (ids::threshold);
        proc.undoManager.beginNewTransaction ("Threshold");
        gesture (proc, ids::threshold, true);
        p.setValueNotifyingHost (p.getDefaultValue());
        gesture (proc, ids::threshold, false);
        return;
    }
    dragging = true;
    dragStartDb = raw (proc, ids::threshold);
    dragStartY = e.position.y;
    proc.undoManager.beginNewTransaction ("Threshold");
    gesture (proc, ids::threshold, true);
}

void LevelDisplay::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragging) return;
    const float dbPerPx = rangeDb / getPlot().getHeight() * (e.mods.isShiftDown() ? 0.2f : 1.0f);
    setParam (proc, ids::threshold, juce::jlimit (limits::thresholdMin, limits::thresholdMax, dragStartDb - (e.position.y - dragStartY) * dbPerPx));
    repaintPlot();
}

void LevelDisplay::mouseUp (const juce::MouseEvent&)
{
    if (! dragging) return;
    dragging = false;
    gesture (proc, ids::threshold, false);
    repaintPlot();
}

void LevelDisplay::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu() || e.mods.isCommandDown() || e.mods.isAltDown() || ! overHandle (e.position)) return;
    if (onTypeThreshold) onTypeThreshold();
}

void LevelDisplay::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (! overThreshold (e.position)) return;
    gesture (proc, ids::threshold, true);
    setParam (proc, ids::threshold, juce::jlimit (limits::thresholdMin, limits::thresholdMax, raw (proc, ids::threshold) + (w.deltaY > 0 ? 0.5f : -0.5f)));
    gesture (proc, ids::threshold, false);
}

//==============================================================================
KneeView::KneeView (StCompProcessor& p) : proc (p), live (p.getEngine().history)
{
    setTooltip ("Transfer curve of the running style; the dot is what the detector hears now. Drag sideways for threshold, up / down for ratio.");
    setMouseCursor (juce::MouseCursor::CrosshairCursor);
}

juce::Rectangle<float> KneeView::plotArea() const
{
    return getLocalBounds().toFloat().withTrimmedTop (32.0f).withTrimmedBottom (13.0f).reduced (12.8f, 0.0f);
}

void KneeView::tick (double dt)
{
    const auto s = proc.getCompSettings();
    auto differs = [] (float a, float b) { return std::abs (a - b) > 1.0e-4f; };
    const bool changed = s.style != last.style || differs (s.thresholdDb, last.thresholdDb) || differs (s.ratio, last.ratio)
                         || differs (s.kneeDb, last.kneeDb) || differs (s.rangeDb, last.rangeDb);
    if (changed) { last = s; curve.clear(); }
    const bool moved = live.update (dt, 0.25f);
    liveDb = live.detDb;
    lit.setTarget (hover || dragging ? 1.0f : 0.0f);
    const bool easing = lit.tick (dt, 18.0f);
    if (changed || moved || easing) repaint();
}

void KneeView::rebuild (juce::Rectangle<float> a)
{
    curve.clear();
    for (int i = 0; i <= 160; ++i)
    {
        const float in = lo + (hi - lo) * (float) i / 160.0f;
        const float out = in + Compressor::staticGainDb (in, last);
        const float x = juce::jmap (in, lo, hi, a.getX(), a.getRight());
        const float y = juce::jmap (juce::jlimit (lo - 6.0f, hi + 6.0f, out), lo, hi, a.getBottom(), a.getY());
        if (i == 0) curve.startNewSubPath (x, y); else curve.lineTo (x, y);
    }
}

void KneeView::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const auto r = getLocalBounds().toFloat();
    if (lit > 0.01f)
    {
        g.setColour (t.accent.withAlpha (0.4f * lit));
        g.drawRoundedRectangle (r.reduced (0.5f), 12.3f, 1.0f);
    }

    const auto a = plotArea();
    g.setColour (juce::Colours::white.withAlpha (0.05f));
    for (int i = 1; i < 4; ++i)
    {
        g.fillRect (juce::Rectangle<float> (a.getX() + a.getWidth() * (float) i * 0.25f - 0.4f, a.getY(), 0.8f, a.getHeight()));
        g.fillRect (juce::Rectangle<float> (a.getX(), a.getY() + a.getHeight() * (float) i * 0.25f - 0.4f, a.getWidth(), 0.8f));
    }
    g.setColour (juce::Colours::white.withAlpha (0.16f));
    g.drawLine (a.getX(), a.getBottom(), a.getRight(), a.getY(), 0.8f);

    if (curve.isEmpty()) rebuild (a);
    const float tx = juce::jmap (juce::jlimit (lo, hi, last.thresholdDb), lo, hi, a.getX(), a.getRight());
    st::paint::fadedLine (g, { tx, a.getY() }, { tx, a.getBottom() }, t.accent.withAlpha (0.5f + 0.3f * lit), 1.0f, 0.08f);

    g.saveState();
    g.reduceClipRegion (a.expanded (2.0f).toNearestInt());
    g.setColour (t.curve);
    g.strokePath (curve, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.restoreState();

    if (liveDb > lo)
    {
        const float out = liveDb + Compressor::staticGainDb (liveDb, last);
        const juce::Point<float> p (juce::jmap (juce::jmin (liveDb, hi), lo, hi, a.getX(), a.getRight()),
                                    juce::jmap (juce::jlimit (lo, hi, out), lo, hi, a.getBottom(), a.getY()));
        g.setColour (t.accent.withAlpha (0.22f));
        g.fillEllipse (juce::Rectangle<float> (12.8f, 12.8f).withCentre (p));
        g.setColour (t.accent);
        g.fillEllipse (juce::Rectangle<float> (5.8f, 5.8f).withCentre (p));
    }

    const auto head = r.withHeight (33.0f).reduced (12.8f, 0.0f);
    g.setFont (st::fonts::semibold (12.4f));
    g.setColour (t.silkInk);
    g.drawText ("Knee", head, juce::Justification::centredLeft, false);
    g.setColour (t.text);
    g.drawText (st::params::formatRatio (last.ratio), head, juce::Justification::centredRight, false);
}

void KneeView::mouseDown (const juce::MouseEvent&)
{
    dragging = true;
    startThreshold = raw (proc, ids::threshold);
    startRatioNorm = proc.param (ids::ratio).getValue();
    proc.undoManager.beginNewTransaction ("Knee display");
    gesture (proc, ids::threshold, true);
    gesture (proc, ids::ratio, true);
}

void KneeView::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragging) return;
    const float fine = e.mods.isShiftDown() ? 0.2f : 1.0f;
    const auto d = e.getOffsetFromDragStart().toFloat();
    const float dbPerPx = (hi - lo) / plotArea().getWidth() * fine;
    setParam (proc, ids::threshold, juce::jlimit (limits::thresholdMin, limits::thresholdMax, startThreshold + d.x * dbPerPx));
    auto& ratio = proc.param (ids::ratio);
    ratio.setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, startRatioNorm - d.y * 0.006f * fine));
    repaint();
}

void KneeView::mouseUp (const juce::MouseEvent&)
{
    if (! dragging) return;
    dragging = false;
    gesture (proc, ids::threshold, false);
    gesture (proc, ids::ratio, false);
    repaint();
}

//==============================================================================
MeterView::MeterView (StCompProcessor& p) : proc (p), live (p.getEngine().history)
{
    setTooltip ("Input, gain change and output (peak). Click to reset the hold values.");
}

void MeterView::mouseDown (const juce::MouseEvent&)
{
    inHold = outHold = -120.0f;
    grHold = 0.0f;
    repaint();
}

void MeterView::tick (double dt)
{
    const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const float fall = (float) dt * 26.0f;
    auto rin = proc.inputMeter.read(), rout = proc.outputMeter.read();
    for (int c = 0; c < 2; ++c)
    {
        const int ci = juce::jmin (c, rin.numChannels - 1), co = juce::jmin (c, rout.numChannels - 1);
        in[(size_t) c] = juce::jmax (st::dsp::gainToDb (rin.peak[(size_t) ci]), in[(size_t) c] - fall);
        out[(size_t) c] = juce::jmax (st::dsp::gainToDb (rout.peak[(size_t) co]), out[(size_t) c] - fall);
    }
    live.update (dt, 0.12f);
    gr = live.grDb;
    const float i = juce::jmax (in[0], in[1]), o = juce::jmax (out[0], out[1]);
    if (i >= inHold || now - inHoldT > 2.0) { inHold = i; inHoldT = now; }
    if (o >= outHold || now - outHoldT > 2.0) { outHold = o; outHoldT = now; }
    if (std::abs (gr) >= std::abs (grHold) || now - grHoldT > 2.0) { grHold = gr; grHoldT = now; }

    // meters that stand still cost nothing
    const auto v = visible();
    const bool same = v.level == shown.level && v.text == shown.text && v.upward == shown.upward
                      && juce::exactlyEqual (v.gr, shown.gr) && juce::exactlyEqual (v.grHold, shown.grHold);
    if (! same) repaint();
}

juce::Rectangle<float> MeterView::barArea() const { return getLocalBounds().toFloat().withTrimmedTop (22.6f).withTrimmedBottom (24.0f); }

/** What the picture depends on: bar ends in quarter px, numbers as they are written. */
MeterView::Shown MeterView::visible() const
{
    const auto b = barArea();
    auto snap = [] (float px) { return std::round (px * 4.0f) * 0.25f; };
    auto level = [&] (float db) { return snap (juce::jmap (juce::jlimit (-60.0f, 6.0f, db), -60.0f, 6.0f, 0.0f, b.getHeight())) * (db > 0.0f ? -1.0f : 1.0f); };   // negative = over
    auto change = [&] (float db) { return snap (b.getHeight() * juce::jlimit (-1.0f, 1.0f, db / 24.0f)); };
    auto number = [] (float v) { return v > -99.0f ? juce::roundToInt (v * 10.0f) : -10000; };
    Shown s;
    s.level = { level (in[0]), level (in[1]), level (out[0]), level (out[1]) };
    s.gr = change (gr);
    s.grHold = change (grHold);
    s.text = { number (inHold), number (grHold), number (outHold) };
    s.upward = proc.isUpward();
    return s;
}

void MeterView::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const auto b = barArea();
    const float cx = b.getCentreX();
    shown = visible();

    auto track = [&] (juce::Rectangle<float> r)
    {
        g.setColour (juce::Colours::black.withAlpha (0.4f));
        g.fillRoundedRectangle (r, r.getWidth() * 0.5f);
    };
    auto write = [&] (const juce::String& s, float x, float y, float size, juce::Colour c)
    {
        g.setFont (st::fonts::semibold (size));
        g.setColour (c);
        g.drawText (s, juce::Rectangle<float> (40.0f, 16.0f).withCentre ({ x, y }), juce::Justification::centred, false);
    };
    const float numberY = b.getY() - 13.4f, nameY = b.getBottom() + 14.0f;

    // input and output: two slim grey bars each, coral when over 0 dB
    const juce::ColourGradient grey (t.spectrum.withAlpha (0.92f), 0.0f, b.getY(), t.textFaint.withAlpha (0.45f), 0.0f, b.getBottom(), false);
    constexpr float barX[] = { -31.2f, -24.0f, 19.2f, 26.4f };
    for (size_t i = 0; i < 4; ++i)
    {
        const auto slot = juce::Rectangle<float> (cx + barX[i], b.getY(), 4.8f, b.getHeight());
        track (slot);
        const float height = std::abs (shown.level[i]);
        if (height < 0.5f) continue;
        g.setGradientFill (grey);
        if (shown.level[i] < 0.0f) g.setColour (t.danger);
        g.fillRoundedRectangle (slot.withTop (slot.getBottom() - height), juce::jmin (2.4f, height * 0.5f));
    }
    auto level = [&] (float v, int text, float x)
    {
        write (text > -10000 ? juce::String (v, 1) : juce::String ("-inf"), cx + x, numberY, 11.1f, v > 0.0f ? t.danger : t.silkInk);
    };
    level (inHold, shown.text[0], -28.8f);
    level (outHold, shown.text[2], 28.8f);
    write ("In", cx - 24.8f, nameY, 11.6f, t.textFaint);
    write ("Out", cx + 25.6f, nameY, 11.6f, t.textFaint);

    // gain change: one bar from the top, 0..24 dB, with a hold mark
    const auto slot = juce::Rectangle<float> (9.6f, b.getHeight()).withCentre (b.getCentre());
    track (slot);
    const float depth = std::abs (shown.gr), hold = std::abs (shown.grHold);
    if (depth >= 0.5f)
    {
        g.setColour (style::gainColour (gr));
        g.fillRoundedRectangle (slot.withHeight (depth), juce::jmin (4.8f, depth * 0.5f));
    }
    if (hold >= 1.0f)
    {
        g.setColour (style::gainColour (grHold));
        g.fillRoundedRectangle (juce::Rectangle<float> (11.2f, 1.6f).withCentre ({ cx, juce::jmin (slot.getBottom() - 0.8f, slot.getY() + hold) }), 0.8f);
    }
    write (std::abs (grHold) < 0.05f ? juce::String ("0.0") : (grHold > 0.0f ? "+" : "") + juce::String (grHold, 1), cx, numberY, 11.1f, std::abs (grHold) > 0.05f ? style::gainColour (grHold) : t.silkInk);
    write (shown.upward ? "Gain" : "GR", cx, nameY, 11.6f, t.textFaint);
}

//==============================================================================
namespace
{
    st::SpectrumAnalyzer::Options sidechainSpectrum()
    {
        st::SpectrumAnalyzer::Options o;
        o.fftOrder = 12;
        o.hopSize = 0;   // a fresh FFT every display frame (in step with the monitor)
        o.numDisplayPoints = 240;
        o.minHz = 20.0f;
        o.maxHz = 20000.0f;
        o.slopeDbPerOct = 4.5f;
        o.releaseDbPerSec = 36.0f;
        o.nonConsuming = true;
        return o;
    }
    constexpr float eqLo = -36.0f, eqHi = 24.0f;
}

SidechainDisplay::SidechainDisplay (StCompProcessor& p) : proc (p), analyzer (p.sidechainAnalyzer, sidechainSpectrum())
{
    setTooltip ("What the detector hears, and the side-chain filter. Drag the handles; wheel on the bell changes its width; double-click turns a handle off.");
}

juce::Rectangle<float> SidechainDisplay::plot() const
{
    return getLocalBounds().toFloat().withTrimmedBottom (16.0f);
}

float SidechainDisplay::hzToX (float hz) const
{
    const auto r = plot();
    return r.getX() + r.getWidth() * std::log (juce::jlimit (minHz, maxHz, hz) / minHz) / std::log (maxHz / minHz);
}

float SidechainDisplay::xToHz (float x) const
{
    const auto r = plot();
    return minHz * std::pow (maxHz / minHz, juce::jlimit (0.0f, 1.0f, (x - r.getX()) / r.getWidth()));
}

float SidechainDisplay::eqDbToY (float db) const
{
    const auto r = plot().reduced (0.0f, 8.0f);
    return juce::jmap (juce::jlimit (eqLo, eqHi, db), eqLo, eqHi, r.getBottom(), r.getY());
}

float SidechainDisplay::yToEqDb (float y) const
{
    const auto r = plot().reduced (0.0f, 8.0f);
    return juce::jmap (y, r.getBottom(), r.getY(), eqLo, eqHi);
}

juce::Rectangle<float> SidechainDisplay::handle (int which) const
{
    const auto s = proc.getSidechainSettings();
    const juce::Rectangle<float> pill (34.0f, 14.0f);
    switch (which)
    {
        case 0:  return pill.withCentre ({ juce::jmax (hzToX (s.lowCutHz), plot().getX() + 18.0f), eqDbToY (SidechainEq::lowCutOn (s) ? -6.0f : 0.0f) });
        case 1:  return pill.withCentre ({ hzToX (s.bellHz), eqDbToY (s.bellGainDb) });
        default: return pill.withCentre ({ juce::jmin (hzToX (s.highCutHz), plot().getRight() - 18.0f), eqDbToY (SidechainEq::highCutOn (s) ? -6.0f : 0.0f) });
    }
}

int SidechainDisplay::handleAt (juce::Point<float> p) const
{
    for (int i : { 1, 0, 2 })
        if (handle (i).expanded (5.0f).contains (p)) return i;
    return -1;
}

void SidechainDisplay::tick (double dt)
{
    bool changed = analyzer.update (dt);
    const auto s = proc.getSidechainSettings();
    if (std::memcmp (&s, &last, sizeof (s)) != 0) { last = s; response.clear(); changed = true; }
    if (changed) repaint();
}

/** What stands still: the well with its grid and numbers (below the spectrum), and the filter's response (above it).
    Drawn once per change and pixel scale. */
void SidechainDisplay::renderLayers (float scale)
{
    const auto& t = st::Theme::get();
    const auto r = plot();
    const float zeroY = eqDbToY (0.0f);
    layerScale = scale;
    auto blank = [&] { return juce::Image (juce::Image::ARGB, juce::jmax (1, juce::roundToInt ((float) getWidth() * scale)), juce::jmax (1, juce::roundToInt ((float) getHeight() * scale)), true); };

    if (under.isNull())
    {
        under = blank();
        juce::Graphics g (under);
        g.addTransform (juce::AffineTransform::scale (scale));
        g.setColour (t.silkWell.withAlpha (0.55f));
        g.fillRoundedRectangle (r, 8.0f);
        g.setFont (st::fonts::medium (11.0f));
        for (float hz : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
        {
            const float x = hzToX (hz);
            st::paint::fadedLine (g, { x, r.getY() + 4.0f }, { x, r.getBottom() - 2.0f }, juce::Colours::white.withAlpha (0.05f), 0.8f, 0.25f);
            g.setColour (t.textFaint);
            g.drawText (hz >= 1000.0f ? juce::String ((int) (hz / 1000.0f)) + "k" : juce::String ((int) hz),
                        juce::Rectangle<float> (x - 20.0f, r.getBottom() + 2.0f, 40.0f, 14.0f), juce::Justification::centred, false);
        }
        st::paint::fadedLine (g, { r.getX() + 6.0f, zeroY }, { r.getRight() - 6.0f, zeroY }, juce::Colours::white.withAlpha (0.1f), 0.8f, 0.1f);
    }

    // the filter response (level excluded: that's the Level knob)
    auto s = last;
    s.gainDb = 0.0f;
    const double fs = proc.getSampleRateOrDefault();
    const int steps = juce::jmax (2, (int) (r.getWidth() / 2.0f));
    response.clear();
    for (int i = 0; i <= steps; ++i)
    {
        const float x = r.getX() + r.getWidth() * (float) i / (float) steps;
        const float y = eqDbToY (SidechainEq::magnitudeDb (xToHz (x), s, fs));
        if (i == 0) response.startNewSubPath (x, y); else response.lineTo (x, y);
    }
    juce::Path fill (response), rounded;
    fill.lineTo (r.getRight(), zeroY);
    fill.lineTo (r.getX(), zeroY);
    fill.closeSubPath();
    rounded.addRoundedRectangle (r, 8.0f);
    over = blank();
    juce::Graphics g (over);
    g.addTransform (juce::AffineTransform::scale (scale));
    g.reduceClipRegion (rounded);
    g.setColour (t.accent.withAlpha (0.07f));
    g.fillPath (fill);
    g.setColour (t.accent);
    g.strokePath (response, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved));
}

void SidechainDisplay::renderSpectrum (float scale)
{
    const auto& t = st::Theme::get();
    const auto r = plot();
    const int w = juce::jmax (1, juce::roundToInt (r.getWidth() * scale)), h = juce::jmax (1, juce::roundToInt (r.getHeight() * scale));
    if (spectrum.getWidth() != w || spectrum.getHeight() != h) spectrum = juce::Image (juce::Image::ARGB, w, h, true);
    std::vector<float> edge ((size_t) w, (float) h), line ((size_t) w), across ((size_t) w), soft ((size_t) w);

    // the analyser's soft line, read off at every pixel column
    const juce::Rectangle<float> box (0.0f, 6.0f * scale, (float) w, (float) h - 6.0f * scale);
    const auto path = analyzer.createPath (box, -90.0f, 0.0f, minHz, maxHz, false);
    for (juce::PathFlatteningIterator i (path, {}, 0.3f); i.next();)
        for (int x = juce::jmax (0, (int) std::ceil (i.x1 - 0.5f)); x < w && (float) x + 0.5f <= i.x2; ++x)
            edge[(size_t) x] = juce::jmap ((float) x + 0.5f, i.x1, i.x2, i.y1, i.y2);
    for (int x = 0; x < w; ++x)
    {
        const auto i = (size_t) x;
        const float part = ((float) x + 0.5f) / (float) w;
        across[i] = clamp01 (juce::jmin (part, 1.0f - part) / 0.08f);
        soft[i] = 1.0f / juce::jmax (1.0f, 0.5f * std::abs (edge[juce::jmin (i + 1, edge.size() - 1)] - edge[i > 0 ? i - 1 : 0]));
    }

    juce::Image::BitmapData bd (spectrum, juce::Image::BitmapData::writeOnly);
    const auto body = t.textFaint;
    const float br = body.getFloatRed(), bg = body.getFloatGreen(), bb = body.getFloatBlue();
    for (int y = 0; y < h; ++y)
    {
        const float strength = 255.0f * 0.34f * (1.0f - clamp01 (((float) y - box.getY()) / box.getHeight()));
        auto* px = reinterpret_cast<juce::uint32*> (bd.getLinePointer (y));
        for (size_t x = 0; x < (size_t) w; ++x)
        {
            const float a = strength * across[x] * clamp01 (((float) y + 0.5f - edge[x]) * soft[x] + 0.5f);
            px[x] = ((juce::uint32) (int) (a + 0.5f) << 24) | ((juce::uint32) (int) (a * br + 0.5f) << 16)
                  | ((juce::uint32) (int) (a * bg + 0.5f) << 8) | (juce::uint32) (int) (a * bb + 0.5f);
        }
    }
    static constexpr float alphas[] = { 0.4f, 0.17f, 0.12f, 0.08f, 0.05f };
    for (int k = 0; k < 5; ++k)
    {
        for (size_t x = 0; x < line.size(); ++x) line[x] = edge[x] + ((float) h - edge[x]) * 0.1f * (float) k;
        strokeColumns (bd, line, (k == 0 ? 1.1f : 0.8f) * scale, t.spectrum, alphas[k], across);
    }
}

void SidechainDisplay::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const auto r = plot();
    const float scale = juce::jmax (1.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    if (std::abs (scale - layerScale) > 0.001f) under = {};
    if (under.isNull() || response.isEmpty()) renderLayers (scale);
    g.setOpacity (1.0f);
    g.drawImage (under, getLocalBounds().toFloat(), juce::RectanglePlacement::stretchToFit);

    // the detector's spectrum (before the filter): a soft grey body with fine threads under its edge, fading at both sides
    if (analyzer.getNumPoints() > 1)
    {
        renderSpectrum (juce::jmin (2.0f, scale));
        g.drawImage (spectrum, r, juce::RectanglePlacement::stretchToFit);
    }

    g.setOpacity (1.0f);
    g.drawImage (over, getLocalBounds().toFloat(), juce::RectanglePlacement::stretchToFit);

    // handles + the hovered / dragged handle's value
    const char* names[] = { "Low cut", "Bell", "High cut" };
    for (int i = 0; i < 3; ++i)
    {
        const auto hb = handle (i);
        const bool on = i == 0 ? SidechainEq::lowCutOn (last) : (i == 1 ? SidechainEq::bellOn (last) : SidechainEq::highCutOn (last));
        const bool active = hover == i || dragging == i;
        paintPill (g, hb, active ? 1.0f : 0.0f, on || active ? 1.0f : 0.5f);
        if (! active) continue;
        juce::String text = names[i];
        if (i == 0) text << "  " << (on ? st::params::formatHz (last.lowCutHz) : juce::String ("Off"));
        if (i == 2) text << "  " << (on ? st::params::formatHz (last.highCutHz) : juce::String ("Off"));
        if (i == 1) text << "  " << st::params::formatHz (last.bellHz) << "  " << st::params::formatDb (last.bellGainDb) << "  Q " << juce::String (last.bellQ, 2);
        g.setFont (st::fonts::semibold (11.5f));
        const float w = st::fonts::stringWidth (g.getCurrentFont(), text) + 16.0f;
        auto lr = juce::Rectangle<float> (w, 20.0f).withCentre ({ hb.getCentreX(), hb.getY() - 15.0f });
        if (lr.getY() < r.getY() + 2.0f) lr.setY (hb.getBottom() + 5.0f);   // no room above: below the handle
        lr.setX (juce::jlimit (r.getX() + 2.0f, r.getRight() - w - 2.0f, lr.getX()));
        g.setColour (t.bg1.withAlpha (0.92f));
        g.fillRoundedRectangle (lr, 6.0f);
        g.setColour (juce::Colours::white.withAlpha (0.12f));
        g.drawRoundedRectangle (lr.reduced (0.4f), 5.6f, 0.8f);
        g.setColour (t.text);
        g.drawText (text, lr, juce::Justification::centred, false);
    }
}

void SidechainDisplay::mouseMove (const juce::MouseEvent& e)
{
    const int h = handleAt (e.position);
    if (h != hover) { hover = h; repaint(); }
    setMouseCursor (h == 1 ? juce::MouseCursor::DraggingHandCursor : (h >= 0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor));
}

void SidechainDisplay::mouseDown (const juce::MouseEvent& e)
{
    dragging = handleAt (e.position);
    if (dragging < 0) return;
    proc.undoManager.beginNewTransaction ("Side-chain filter");
    if (dragging == 0) gesture (proc, ids::scLowCut, true);
    if (dragging == 2) gesture (proc, ids::scHighCut, true);
    if (dragging == 1) { gesture (proc, ids::scBellFreq, true); gesture (proc, ids::scBellGain, true); }
}

void SidechainDisplay::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging < 0) return;
    const float hz = xToHz (e.position.x);
    if (dragging == 0) setParam (proc, ids::scLowCut, juce::jlimit (20.0f, 2000.0f, hz));
    if (dragging == 2) setParam (proc, ids::scHighCut, juce::jlimit (1000.0f, 20000.0f, hz));
    if (dragging == 1)
    {
        setParam (proc, ids::scBellFreq, juce::jlimit (40.0f, 16000.0f, hz));
        setParam (proc, ids::scBellGain, juce::jlimit (-24.0f, 24.0f, yToEqDb (e.position.y)));
    }
    repaint();
}

void SidechainDisplay::mouseUp (const juce::MouseEvent&)
{
    if (dragging == 0) gesture (proc, ids::scLowCut, false);
    if (dragging == 2) gesture (proc, ids::scHighCut, false);
    if (dragging == 1) { gesture (proc, ids::scBellFreq, false); gesture (proc, ids::scBellGain, false); }
    dragging = -1;
    repaint();
}

void SidechainDisplay::mouseDoubleClick (const juce::MouseEvent& e)
{
    const int h = handleAt (e.position);
    if (h < 0) return;
    const juce::String id = h == 0 ? ids::scLowCut : (h == 1 ? ids::scBellGain : ids::scHighCut);
    const float off = h == 0 ? 20.0f : (h == 1 ? 0.0f : 20000.0f);
    gesture (proc, id, true);
    setParam (proc, id, off);
    gesture (proc, id, false);
}

void SidechainDisplay::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (handleAt (e.position) != 1) return;
    const float q = raw (proc, ids::scBellQ) * std::exp (w.deltaY * 0.8f);
    gesture (proc, ids::scBellQ, true);
    setParam (proc, ids::scBellQ, juce::jlimit (0.2f, 8.0f, q));
    gesture (proc, ids::scBellQ, false);
}

} // namespace stcomp
