#include "PixelLines.h"

namespace stcomp::pixels
{

using namespace st::dsp;

// Four pixels at once, wherever they come from: NEON, SSE2 or plain code, all with the same result.
namespace
{
   #if defined (__ARM_NEON) || defined (__aarch64__)
    using Pixels = uint32x4_t;
    Pixels load (const juce::uint32* px) noexcept { return vld1q_u32 (px); }
    void store (juce::uint32* px, Pixels p) noexcept { vst1q_u32 (px, p); }
    Pixels loadDown (const juce::uint32* px, int stride) noexcept
    {
        Pixels p = vld1q_dup_u32 (px);
        p = vld1q_lane_u32 (px += stride, p, 1);
        p = vld1q_lane_u32 (px += stride, p, 2);
        return vld1q_lane_u32 (px + stride, p, 3);
    }
    void storeDown (juce::uint32* px, int stride, Pixels p) noexcept
    {
        vst1q_lane_u32 (px, p, 0);
        vst1q_lane_u32 (px += stride, p, 1);
        vst1q_lane_u32 (px += stride, p, 2);
        vst1q_lane_u32 (px + stride, p, 3);
    }

    /** An opaque colour laid over premultiplied pixels with opacity `a` (0..256, with the 0.5 for rounding already added). */
    struct Ink
    {
        uint8x8_t colour;
        explicit Ink (juce::uint32 argb) noexcept : colour (vreinterpret_u8_u32 (vdup_n_u32 (argb))) {}
        Pixels over (Pixels old, Float4 a) const noexcept
        {
            const uint16x4_t opacity = vmovn_u32 (vcvtq_u32_f32 ((float32x4_t) a));
            const uint16x4_t a01 = vzip1_u16 (opacity, opacity), a23 = vzip2_u16 (opacity, opacity);       // 0 0 1 1, 2 2 3 3
            const uint16x8_t low = vcombine_u16 (vzip1_u16 (a01, a01), vzip2_u16 (a01, a01)), high = vcombine_u16 (vzip1_u16 (a23, a23), vzip2_u16 (a23, a23));
            const uint16x8_t whole = vdupq_n_u16 (256), ink = vmovl_u8 (colour);
            const uint8x16_t p = vreinterpretq_u8_u32 (old);
            const uint16x8_t first = vmlaq_u16 (vmulq_u16 (vmovl_u8 (vget_low_u8 (p)), vsubq_u16 (whole, low)), ink, low);
            const uint16x8_t last = vmlaq_u16 (vmulq_u16 (vmovl_u8 (vget_high_u8 (p)), vsubq_u16 (whole, high)), ink, high);
            return vreinterpretq_u32_u8 (vcombine_u8 (vrshrn_n_u16 (first, 8), vrshrn_n_u16 (last, 8)));
        }
    };
   #elif defined (__SSE2__) || defined (_M_X64) || defined (_M_AMD64)
    using Pixels = __m128i;
    Pixels load (const juce::uint32* px) noexcept { return _mm_loadu_si128 (reinterpret_cast<const __m128i*> (px)); }
    void store (juce::uint32* px, Pixels p) noexcept { _mm_storeu_si128 (reinterpret_cast<__m128i*> (px), p); }
    Pixels loadDown (const juce::uint32* px, int stride) noexcept
    {
        return _mm_set_epi32 ((int) px[3 * stride], (int) px[2 * stride], (int) px[stride], (int) px[0]);
    }
    void storeDown (juce::uint32* px, int stride, Pixels p) noexcept
    {
        alignas (16) juce::uint32 all[4];
        _mm_store_si128 (reinterpret_cast<__m128i*> (all), p);
        for (int i = 0; i < 4; ++i) px[i * stride] = all[i];
    }

    struct Ink
    {
        __m128i colour;
        explicit Ink (juce::uint32 argb) noexcept : colour (_mm_unpacklo_epi8 (_mm_set1_epi32 ((int) argb), _mm_setzero_si128())) {}
        Pixels over (Pixels old, Float4 a) const noexcept
        {
            alignas (16) float opacity[4];
            store4 (opacity, a);
            const __m128i each = _mm_cvttps_epi32 (_mm_load_ps (opacity)), twice = _mm_or_si128 (each, _mm_slli_epi32 (each, 16));
            const __m128i low = _mm_unpacklo_epi32 (twice, twice), high = _mm_unpackhi_epi32 (twice, twice);
            const __m128i whole = _mm_set1_epi16 (256), half = _mm_set1_epi16 (128), none = _mm_setzero_si128();
            auto mix = [&] (__m128i p, __m128i k)
            {
                const __m128i sum = _mm_add_epi16 (_mm_mullo_epi16 (p, _mm_sub_epi16 (whole, k)), _mm_mullo_epi16 (colour, k));
                return _mm_srli_epi16 (_mm_add_epi16 (sum, half), 8);
            };
            return _mm_packus_epi16 (mix (_mm_unpacklo_epi8 (old, none), low), mix (_mm_unpackhi_epi8 (old, none), high));
        }
    };
   #else
    struct Pixels { juce::uint32 px[4]; };
    Pixels load (const juce::uint32* px) noexcept { return { { px[0], px[1], px[2], px[3] } }; }
    void store (juce::uint32* px, Pixels p) noexcept { for (int i = 0; i < 4; ++i) px[i] = p.px[i]; }
    Pixels loadDown (const juce::uint32* px, int stride) noexcept { return { { px[0], px[stride], px[2 * stride], px[3 * stride] } }; }
    void storeDown (juce::uint32* px, int stride, Pixels p) noexcept { for (int i = 0; i < 4; ++i) px[i * stride] = p.px[i]; }

    struct Ink
    {
        juce::uint32 colour;
        explicit Ink (juce::uint32 argb) noexcept : colour (argb) {}
        Pixels over (Pixels old, Float4 opacity) const noexcept
        {
            constexpr juce::uint32 odd = 0x00ff00ffu, half = 0x00800080u;     // two channels at a time
            for (int i = 0; i < 4; ++i)
            {
                auto& p = old.px[i];
                const auto a = (juce::uint32) lane (opacity, i), keep = 256u - a;
                p = ((((colour & odd) * a + (p & odd) * keep + half) >> 8) & odd)
                  | (((((colour >> 8) & odd) * a + ((p >> 8) & odd) * keep + half)) & ~odd);
            }
            return old;
        }
    };
   #endif
}

void write (juce::uint32* px, Float4 a, Float4 r, Float4 g, Float4 b) noexcept
{
   #if defined (__ARM_NEON) || defined (__aarch64__)
    uint32x4_t p = vcvtq_u32_f32 ((float32x4_t) b);
    p = vsliq_n_u32 (p, vcvtq_u32_f32 ((float32x4_t) g), 8);
    p = vsliq_n_u32 (p, vcvtq_u32_f32 ((float32x4_t) r), 16);
    vst1q_u32 (px, vsliq_n_u32 (p, vcvtq_u32_f32 ((float32x4_t) a), 24));
   #else
    alignas (16) float c[4][4];
    store4 (c[0], a);
    store4 (c[1], r);
    store4 (c[2], g);
    store4 (c[3], b);
    for (int i = 0; i < 4; ++i)
        px[i] = ((juce::uint32) (int) c[0][i] << 24) | ((juce::uint32) (int) c[1][i] << 16) | ((juce::uint32) (int) c[2][i] << 8) | (juce::uint32) (int) c[3][i];
   #endif
}

Target::Target (const juce::Image::BitmapData& bd, int first)
    : data (reinterpret_cast<juce::uint32*> (bd.data)), stride (bd.lineStride / 4), columns (bd.width), firstRow (first), endRow (first + bd.height)
{
}

void Line::follow (const std::vector<float>& y, int columns)
{
    const auto n = (size_t) columns;
    centre.resize (n + 2 + padding);
    reach.resize (n + 2 + padding);
    float before = y[0];                        // halfway to the column before
    for (size_t x = 0; x < n; ++x)
    {
        const float here = y[x], after = 0.5f * (here + y[x + 1 < n ? x + 1 : n - 1]);
        const float lo = juce::jmin (before, here, after), hi = juce::jmax (before, here, after);
        centre[x + 1] = 0.5f * (lo + hi);
        reach[x + 1] = 0.5f * (hi - lo);
        before = after;
    }
    centre[0] = centre[1];
    reach[0] = reach[1];
    std::fill (centre.begin() + columns + 1, centre.end(), before);
    std::fill (reach.begin() + columns + 1, reach.end(), 0.0f);
}

namespace
{
    /** The line where it crosses four columns. */
    struct Crossing { Float4 centre, reach, perRow, strength; };
    /** A column beside one in which the line runs far up or down: that is as wide as the line, and covers part of this one. */
    struct Beside
    {
        Float4 centre {}, reach {}, weight {};
        Float4 cover (Float4 yy) const noexcept { return smaller (weight, weight * (reach - magnitude (yy - centre))); }   // (below 0: none)
    };

    template <bool steep>
    Float4 coverage (Float4 yy, Float4 full, Float4 wide, const Crossing& c, const Beside& left, const Beside& right) noexcept
    {
        const Float4 off = magnitude (yy - c.centre), cover = smaller (full, smaller (wide - off * c.perRow, c.reach - off));
        return steep ? larger (cover, larger (left.cover (yy), right.cover (yy))) : cover;
    }

    /** More or less level: row by row, four columns next to each other. */
    template <bool steep, bool fades>
    void strokeRows (juce::uint32* px, int stride, int first, int last, const float* down, const Ink& ink, Float4 full, Float4 wide, Crossing c, Beside left, Beside right) noexcept
    {
        const Float4 rounding = four (0.5f), one = four (1.0f), nothing = four (0.0f);
        Float4 yy = four ((float) first + 0.5f);
        for (int row = first; row <= last; ++row, px += stride, yy = yy + one)
        {
            Float4 a = coverage<steep> (yy, full, wide, c, left, right) * c.strength;
            if constexpr (fades) a = a * four (down[row]);
            store (px, ink.over (load (px), larger (nothing, a) + rounding));
        }
    }

    /** Far up or down: one column, four rows at a time. The last four end with the picture. */
    template <bool steep, bool fades>
    void strokeColumn (juce::uint32* px, int stride, int first, int last, int endRow, const float* down, const Ink& ink, Float4 full, Float4 wide, Crossing c, Beside left, Beside right) noexcept
    {
        alignas (16) static constexpr float middles[] = { 0.5f, 1.5f, 2.5f, 3.5f };
        const Float4 rounding = four (0.5f), nothing = four (0.0f), middle = load4 (middles);
        for (int row = first; row <= last; row += 4, px += 4 * stride)
        {
            const int back = juce::jmax (0, row + 4 - endRow);
            Float4 a = coverage<steep> (four ((float) (row - back)) + middle, full, wide, c, left, right) * c.strength;
            if constexpr (fades) a = a * load4 (down + (row - back));
            if (back > 0)
            {
                alignas (16) float once[4];         // (without those that were drawn already)
                store4 (once, a);
                std::fill (once, once + back, 0.0f);
                a = load4 (once);
            }
            auto* at = px - back * stride;
            storeDown (at, stride, ink.over (loadDown (at, stride), larger (nothing, a) + rounding));
        }
    }
}

void stroke (const Target& target, const Line& line, float towards, float part, float width, juce::Colour colour, float alpha,
             const std::vector<float>& across, const std::vector<float>* down)
{
    jassert (across.size() >= (size_t) ((target.columns + 3) & ~3) && target.stride >= ((target.columns + 3) & ~3));
    const float half = 0.5f * width, beside = juce::jlimit (0.0f, 1.0f, half - 0.5f), stay = 1.0f - part;
    const Float4 full = four (juce::jmin (1.0f, width)), wide = four (half + 0.5f), one = four (1.0f), nothing = four (0.0f), rounding = four (0.5f);
    const Float4 toPart = four (stay), shift = four (towards * part), strengths = four (256.0f * alpha), weakest = four (256.0f * 0.003f);
    const Ink ink (colour.getARGB() | 0xff000000u);
    const float* fade = down != nullptr ? down->data() : nullptr;
    constexpr int fewRows = 20;

    for (int from = 0; from < target.columns; from += 4)
    {
        const auto x = (size_t) from;
        const Float4 a0 = load4 (across.data() + x) * strengths, a = ifLarger (weakest, a0, nothing, a0);
        if (largest (a) <= 0.0f) continue;
        const Float4 r = load4 (line.reach.data() + x + 1) * toPart, c = load4 (line.centre.data() + x + 1) * toPart + shift;
        const Float4 stretch = squareRoot (one + four (4.0f) * r * r), reach = smaller (wide * stretch, wide + r);
        const Crossing here { c, reach, one / stretch, a };
        Float4 top = c - reach, bottom = c + reach;

        const Float4 rl = load4 (line.reach.data() + x) * toPart, rr = load4 (line.reach.data() + x + 2) * toPart;
        const bool steep = beside > 0.0f && largest (larger (rl, rr)) > 0.5f;
        Beside left, right;
        if (steep)
        {
            left = { load4 (line.centre.data() + x) * toPart + shift, rl + rounding, four (beside) * clamp01 (rl - rounding) };
            right = { load4 (line.centre.data() + x + 2) * toPart + shift, rr + rounding, four (beside) * clamp01 (rr - rounding) };
            for (const auto* n : { &left, &right })
            {
                top = ifLarger (n->weight, nothing, smaller (top, n->centre - n->reach), top);
                bottom = ifLarger (n->weight, nothing, larger (bottom, n->centre + n->reach), bottom);
            }
        }
        top = top - rounding;
        bottom = bottom - rounding;

        const int first = juce::jmax (target.firstRow, (int) std::ceil (-largest (nothing - top)));
        const int last = juce::jmin (target.endRow - 1, (int) std::floor (largest (bottom)));
        if (first > last || (fade != nullptr && fade[first] <= 0.0f)) continue;   // (faded out from here down)

        if (last - first < fewRows)
        {
            const auto draw = steep ? (fade != nullptr ? strokeRows<true, true> : strokeRows<true, false>)
                                    : (fade != nullptr ? strokeRows<false, true> : strokeRows<false, false>);
            draw (target.at (from, first), target.stride, first, last, fade, ink, full, wide, here, left, right);
            continue;
        }
        for (int i = 0; i < 4; ++i)
        {
            if (lane (a, i) <= 0.0f) continue;
            auto only = [i] (Float4 v) { return four (lane (v, i)); };
            const int start = juce::jmax (target.firstRow, juce::jmin (target.endRow - 4, (int) std::ceil (lane (top, i))));
            const int end = juce::jmin (target.endRow - 1, (int) std::floor (lane (bottom, i)));
            const auto draw = steep ? (fade != nullptr ? strokeColumn<true, true> : strokeColumn<true, false>)
                                    : (fade != nullptr ? strokeColumn<false, true> : strokeColumn<false, false>);
            draw (target.at (from + i, start), target.stride, start, end, target.endRow, fade, ink, full, wide,
                  { only (c), only (reach), only (here.perRow), only (a) },
                  { only (left.centre), only (left.reach), only (left.weight) }, { only (right.centre), only (right.reach), only (right.weight) });
        }
    }
}

//==============================================================================
void fillBody (const Target& target, const std::vector<float>& top, const std::vector<float>& line, const std::vector<float>& across,
               const std::vector<float>& strength, juce::Colour body, juce::Colour band, float bandStrength)
{
    const auto columns = (size_t) target.columns;
    jassert (target.columns % stripWidth == 0 && top.size() >= columns && line.size() >= columns && across.size() >= columns);
    const Float4 half = four (0.5f), nothing = four (0.0f), bandAlpha = four (255.0f * bandStrength);
    const float cr[] = { body.getFloatRed(), body.getFloatGreen(), body.getFloatBlue() }, br[] = { band.getFloatRed(), band.getFloatGreen(), band.getFloatBlue() };
    const Float4 r0 = four (cr[0]), g0 = four (cr[1]), b0 = four (cr[2]), r1 = four (br[0]), g1 = four (br[1]), b1 = four (br[2]);

    for (size_t x0 = 0; x0 < columns; x0 += stripWidth)
    {
        // a steep edge crosses several rows within one column: it is spread over as many
        alignas (16) float softTop[stripWidth], softLine[stripWidth];
        float edges[4] = { 1.0e9f, 0.0f, 1.0e9f, 0.0f }, leastAcross = 1.0f, mostAcross = 0.0f;     // where the top's edge begins and ends, and the line's
        for (size_t i = 0; i < (size_t) stripWidth; ++i)
        {
            const size_t x = x0 + i, before = x > 0 ? x - 1 : 0, after = juce::jmin (x + 1, columns - 1);
            const float wideTop = juce::jmax (1.0f, 0.5f * std::abs (top[after] - top[before])), wideLine = juce::jmax (1.0f, 0.5f * std::abs (line[after] - line[before]));
            softTop[i] = 1.0f / wideTop;
            softLine[i] = 1.0f / wideLine;
            edges[0] = juce::jmin (edges[0], top[x] - 0.5f * wideTop);
            edges[1] = juce::jmax (edges[1], top[x] + 0.5f * wideTop);
            edges[2] = juce::jmin (edges[2], line[x] - 0.5f * wideLine);
            edges[3] = juce::jmax (edges[3], line[x] + 0.5f * wideLine);
            leastAcross = juce::jmin (leastAcross, across[x]);
            mostAcross = juce::jmax (mostAcross, across[x]);
        }
        const int begins = mostAcross > 0.0f ? (int) std::floor (edges[0] - 0.5f) : target.endRow, allBody = (int) std::ceil (juce::jmax (edges[1], edges[3]) + 0.5f);

        auto* px = target.at ((int) x0, target.firstRow);
        for (int y = target.firstRow; y < target.endRow; ++y, px += target.stride)
        {
            if (y < begins) { std::fill (px, px + stripWidth, 0u); continue; }
            const float opacity = 255.0f * strength[(size_t) y];
            if (y >= allBody && leastAcross >= 1.0f)
            {
                std::fill (px, px + stripWidth, ((juce::uint32) (int) (opacity + 0.5f) << 24) | ((juce::uint32) (int) (opacity * cr[0] + 0.5f) << 16)
                                                    | ((juce::uint32) (int) (opacity * cr[1] + 0.5f) << 8) | (juce::uint32) (int) (opacity * cr[2] + 0.5f));
                continue;
            }
            const Float4 yy = four ((float) y + 0.5f), bodyAlpha = four (opacity);
            for (size_t i = 0; i < (size_t) stripWidth; i += 4)
            {
                const Float4 a = load4 (&across[x0 + i]);
                const Float4 under = clamp01 ((yy - load4 (&line[x0 + i])) * load4 (softLine + i) + half), all = clamp01 ((yy - load4 (&top[x0 + i])) * load4 (softTop + i) + half);
                const Float4 c = bodyAlpha * under * a, p = bandAlpha * larger (nothing, all - under) * a;
                write (px + i, c + p + half, c * r0 + p * r1 + half, c * g0 + p * g1 + half, c * b0 + p * b1 + half);
            }
        }
    }
}

} // namespace stcomp::pixels
