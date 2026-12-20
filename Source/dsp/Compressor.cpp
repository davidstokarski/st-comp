#include "Compressor.h"

namespace stcomp
{

namespace
{
    inline float smoothstep01 (float x) noexcept
    {
        x = juce::jlimit (0.0f, 1.0f, x);
        return x * x * (3.0f - 2.0f * x);
    }

    /** Polynomial smooth minimum (exactly min() further than k away from the crossover). */
    inline float smoothMin (float a, float b, float k) noexcept
    {
        const float h = juce::jlimit (0.0f, 1.0f, 0.5f + 0.5f * (b - a) / k);
        return b + (a - b) * h - k * h * (1.0f - h);
    }

    /** Overshoot through a quadratic soft knee of width `knee` (dB, >= 0). */
    inline float kneeOver (float over, float knee) noexcept
    {
        if (knee <= 0.01f) return juce::jmax (0.0f, over);
        const float h = knee * 0.5f;
        if (over <= -h) return 0.0f;
        if (over >= h) return over;
        const float t = over + h;
        return t * t / (2.0f * knee);
    }

    /** Gain change for a knee-shaped overshoot `o` and slope `b` with the stage's curve shape. */
    inline float shape (const StageCurve& c, float o, float b) noexcept
    {
        switch (c.curve)
        {
            case Curve::rising:    return b * o * (c.floor + (1.0f - c.floor) * smoothstep01 (o / c.width));
            case Curve::overshoot: return b * (1.18f * juce::jmin (o, 15.0f) + juce::jmax (0.0f, o - 15.0f));
            case Curve::linear:
            default:               return b * o;
        }
    }

    /** A StageCurve with everything that doesn't depend on the level worked out. */
    struct BlockCurve
    {
        float threshold, knee, half, slope, floor, width;
        bool soft;

        explicit BlockCurve (const StageCurve& c) noexcept
            : threshold (c.threshold), knee (c.knee), half (c.knee * 0.5f), slope (c.slope), floor (c.floor), width (c.width), soft (c.knee > 0.01f)
        {
            if (c.feedback) { const float b = juce::jmax (-0.96f, slope); slope = b / (1.0f + b); }   // see StageCurve::target()
        }
    };

    enum class CurveKind { linear, rising, overshoot, upward };

    /** StageCurve::target() without branches on the level: a loop over a block runs four samples at once. */
    template <CurveKind kind>
    inline float targetFor (float levelDb, const BlockCurve& c) noexcept
    {
        const float over = kind == CurveKind::upward ? c.threshold - levelDb : levelDb - c.threshold;
        const float t = over + c.half;
        const float bend = t * t / (2.0f * c.knee);
        const float below = over <= -c.half ? 0.0f : bend;
        const float hard = over > 0.0f ? over : 0.0f;
        const float o = c.soft ? (over >= c.half ? over : below) : hard;
        if constexpr (kind == CurveKind::upward)         return -c.slope * o * smoothstep01 ((levelDb + 92.0f) / 22.0f);
        else if constexpr (kind == CurveKind::rising)    return c.slope * o * (c.floor + (1.0f - c.floor) * smoothstep01 (o / c.width));
        else if constexpr (kind == CurveKind::overshoot) return c.slope * (1.18f * juce::jmin (o, 15.0f) + juce::jmax (0.0f, o - 15.0f));
        else                                             return c.slope * o;
    }

    /** Runs f (std::integral_constant<CurveKind, k>) for the curve in use. */
    template <typename F>
    inline void withCurve (const StageCurve& c, F&& f)
    {
        if (c.upward)                          f (std::integral_constant<CurveKind, CurveKind::upward>());
        else if (c.curve == Curve::rising)     f (std::integral_constant<CurveKind, CurveKind::rising>());
        else if (c.curve == Curve::overshoot)  f (std::integral_constant<CurveKind, CurveKind::overshoot>());
        else                                   f (std::integral_constant<CurveKind, CurveKind::linear>());
    }

    /** Upward compression stops raising the level as the detector approaches silence (no noise pumped up). */
    inline float upwardFloor (float levelDb) noexcept { return smoothstep01 ((levelDb + 92.0f) / 22.0f); }
}

//==============================================================================
StageCurve StageCurve::resolve (const StageSpec& s, const CompSettings& c, bool upward) noexcept
{
    StageCurve r;
    r.feedback = s.feedback && ! upward;
    r.upward = upward;
    r.threshold = c.thresholdDb + s.thresholdOffsetDb;
    r.knee = juce::jmax (0.0f, c.kneeDb * s.kneeScale + s.kneeAdd);
    r.curve = s.curve;
    r.floor = s.curveFloor;
    r.width = juce::jmax (1.0f, s.curveWidth);

    const bool infinite = c.ratio >= limits::ratioInfinite && s.ratioPower >= 0.999f && s.ratioMax >= limits::ratioInfinite;
    const float ratio = juce::jlimit (s.ratioMin, juce::jmin (s.ratioMax, 100.0f), std::pow (juce::jmax (1.0f, c.ratio), s.ratioPower));
    r.slope = infinite ? -1.0f : 1.0f / juce::jmax (1.0f, ratio) - 1.0f;
    return r;
}

float StageCurve::target (float levelDb) const noexcept
{
    if (upward)
        return -slope * kneeOver (threshold - levelDb, knee) * upwardFloor (levelDb);

    if (! feedback)
        return shape (*this, kneeOver (levelDb - threshold, knee), slope);

    // Feedback stages detect their own output y. With a slope b' = b / (1 + b) on y, the steady state
    // (gr = b' (x + gr - T)) has the slope b on the input, i.e. the ratio the knob says. Feedback can't reach
    // infinity: the ratio is capped (~25:1), like the hardware.
    const float b = juce::jmax (-0.96f, slope);
    return shape (*this, kneeOver (levelDb - threshold, knee), b / (1.0f + b));
}

float StageCurve::steadyState (float inDb) const noexcept
{
    if (! feedback) return target (inDb);

    // h = target (x + h). q(h) = h - target (x + h) increases monotonically (target' <= 0): bisection finds it.
    float lo = -100.0f, hi = 0.0f;
    for (int i = 0; i < 28; ++i)
    {
        const float mid = 0.5f * (lo + hi);
        if (mid - target (inDb + mid) > 0.0f) hi = mid; else lo = mid;
    }
    return 0.5f * (lo + hi);
}

//==============================================================================
float Compressor::limitRange (float gr, float rangeDb) noexcept
{
    if (rangeDb >= limits::rangeUnlimited) return gr;
    const float r = juce::jmax (0.0f, rangeDb);
    if (r <= 0.0f) return 0.0f;
    return gr >= 0.0f ? smoothMin (gr, r, 1.5f) : -smoothMin (-gr, r, 1.5f);
}

float Compressor::staticGainDb (float inDb, const CompSettings& s) noexcept
{
    const auto& info = getStyleInfo (s.style);
    float total = 0.0f, x = inDb;
    for (const auto& spec : info.stages)
    {
        if (! spec.active) continue;
        const float g = StageCurve::resolve (spec, s, info.upward).steadyState (x);
        total += g;
        x += g;   // the next stage hears this one's output
    }
    return limitRange (total, s.rangeDb);
}

float Compressor::autoMakeupDb (const CompSettings& s) noexcept
{
    // Downward: half the reduction a loud passage (-6 dBFS detector) would get, close to the loudness lost on
    // typical material without chasing the programme. Upward: take back half of what a quiet passage gains.
    if (getStyleInfo (s.style).upward)
        return juce::jlimit (-24.0f, 0.0f, -0.5f * staticGainDb (-30.0f, s));
    return juce::jlimit (0.0f, 24.0f, -0.5f * staticGainDb (-6.0f, s));
}

float Compressor::colourAmount (int style, float grDb) noexcept
{
    const auto& i = getStyleInfo (style);
    if (i.harmonics == Harmonics::none) return 0.0f;
    return juce::jmin (i.colourMax, i.colourBase + i.colourPerDb * std::abs (grDb));
}

//==============================================================================
void Compressor::prepare (double sampleRate, int maxBlockSize)
{
    fs = sampleRate > 0.0 ? sampleRate : 48000.0;
    for (auto* a : { &gains, &factors, &inputs, &levels })
        for (auto& g : *a) g.assign ((size_t) juce::jmax (1, maxBlockSize), 0.0f);
    for (auto& stage : traces)
        for (auto& t : stage) t.assign ((size_t) juce::jmax (1, maxBlockSize), 0.0f);
    silence.assign ((size_t) juce::jmax (1, maxBlockSize), 0.0f);
    rows.assign ((size_t) (4 * (juce::jmax (1, maxBlockSize) + 1)), 0.0f);
    setSettings (settings);
    reset();
}

void Compressor::reset() noexcept
{
    for (auto& s : state) s = StageState {};
    detectorDb = -120.0f;
}

float Compressor::coeff (float ms) const noexcept
{
    return ms <= 0.0f ? 1.0f : (float) (1.0 - std::exp (-1.0 / ((double) ms * 0.001 * fs)));
}

void Compressor::setSettings (const CompSettings& s) noexcept
{
    const bool styleChanged = s.style != settings.style;
    settings = s;
    const auto& info = getStyleInfo (s.style);
    numStages = 0;
    for (int i = 0; i < kMaxStages; ++i)
    {
        const auto& spec = info.stages[(size_t) i];
        if (! spec.active) break;
        curves[(size_t) i] = StageCurve::resolve (spec, s, info.upward);

        const float attack = spec.fixedAttackMs >= 0.0f ? spec.fixedAttackMs : juce::jmax (spec.minAttackMs, s.attackMs);
        const float release = (spec.fixedReleaseMs >= 0.0f ? spec.fixedReleaseMs : s.releaseMs) * spec.releaseScale;
        auto& c = coeffs[(size_t) i];
        c.att = coeff (attack);
        c.attLog = juce::jmax (-200.0, std::log2 ((double) (1.0f - c.att)));
        const volatile float least = 0.5f, most = 4.0f;       // volatile: pow() itself, not a square root, which rounds differently
        c.attSmall = 1.0f - std::pow (1.0f - c.att, (float) least);
        c.attBig = 1.0f - std::pow (1.0f - c.att, (float) most);
        c.rel = coeff (release);
        c.rms = coeff (spec.rmsMs);
        c.releaseMs = release;
        // programme-dependent release: a fast stage recovers short peaks, a slow stage holds sustained compression
        c.fastRel = coeff (juce::jmax (10.0f, release * 0.35f));
        c.slowAtt = coeff (juce::jlimit (150.0f, 1500.0f, release * 10.0f));
        c.slowRel = coeff (release * 3.0f);
        // opto: fast part of the release (about half the reduction) and the slower attack of the slow part
        c.optoFastRel = coeff (juce::jlimit (40.0f, 90.0f, release * 0.06f));
        c.optoSlowAtt = coeff (attack * 3.0f);
        c.smooth = coeff (spec.gainSmoothMs);
        // linear release: `release` = time to recover 10 dB
        c.ratePerSample = (float) (10.0 / ((double) juce::jmax (1.0f, release) * 0.001 * fs));
        ++numStages;
    }
    holdSamples = (int) std::lround ((double) juce::jmax (0.0f, s.holdMs) * 0.001 * fs);

    // a different style has different state meanings (feedback gains, opto memory): start clean, no jump in level
    // matters less than a stuck feedback loop
    if (styleChanged)
        for (auto& st : state) { st.prevGain.fill (1.0f); st.optoMemory = 0.0f; }
}

/** A fast and a slow release at work at once: the style's own, or Auto Release. */
bool Compressor::isDual (const StageSpec& spec) const noexcept
{
    return spec.release == Release::dual || (settings.autoRelease && (spec.release == Release::classic || spec.release == Release::linear));
}

/** One step of a stage's hold / attack / release; returns its gain change (dB). */
inline float Compressor::ballistics (const StageSpec& spec, const StageCoeffs& k, StageState& st, int channel, float t, float optoSlowRel) const noexcept
{
    const auto ci = (size_t) channel;
    float& g = st.g[ci];
    const bool attacking = t < g;

    // ---- hold: after gain moves down, wait before letting it come back up
    if (attacking) st.hold[ci] = holdSamples;
    else if (st.hold[ci] > 0)
    {
        --st.hold[ci];
        return st.out[ci];
    }

    float out;
    const bool dual = isDual (spec);
    if (spec.release == Release::opto)
    {
        g += (attacking ? k.att : k.optoFastRel) * (t - g);
        float& o = st.opto[ci];
        o += (t < o ? k.optoSlowAtt : optoSlowRel) * (t - o);
        out = 0.5f * (g + o);
    }
    else
    {
        if (attacking)
        {
            if (spec.programmeAttack)
            {
                // 1 - (1 - att)^jump, jump 0.5 .. 4
                const float jump = (g - t) / 10.0f;
                g += (jump <= 0.5f ? k.attSmall : jump >= 4.0f ? k.attBig : 1.0f - (float) st::dsp::quickExp2 (jump * k.attLog)) * (t - g);
            }
            else g += k.att * (t - g);
        }
        else if (dual)                             g += k.fastRel * (t - g);
        else if (spec.release == Release::linear) g = juce::jmin (t, g + k.ratePerSample);
        else if (spec.release == Release::pump)
        {
            // accelerating release: slow while deep, fast near 0 dB
            const float speed = juce::jlimit (0.3f, 4.0f, 3.0f / (std::abs (g) + 0.75f));
            g += juce::jmin (1.0f, k.rel * speed) * (t - g);
        }
        else g += k.rel * (t - g);

        out = g;
        if (dual)
        {
            float& sl = st.slow[ci];
            sl += (t < sl ? k.slowAtt : k.slowRel) * (t - sl);
            out = juce::jmin (g, sl);
        }
    }

    if (k.smooth < 1.0f)
    {
        float& sm = st.smooth[ci];
        sm += k.smooth * (out - sm);
        out = sm;
    }
    if (std::abs (out) < 1.0e-6f) out = 0.0f;
    st.out[ci] = out;
    return out;
}

/** With the channels fully linked both hear the same level: once their states agree too, one is enough. */
bool Compressor::StageState::channelsAgree() const noexcept
{
    auto same = [] (const auto& a) { return juce::exactlyEqual (a[0], a[1]); };
    return same (g) && same (slow) && same (opto) && same (smooth) && same (out) && same (prevGain) && hold[0] == hold[1];
}

void Compressor::StageState::copyFirstChannel() noexcept
{
    for (auto* a : { &g, &slow, &opto, &smooth, &out, &prevGain }) (*a)[1] = (*a)[0];
    hold[1] = hold[0];
}

/** A stage whose detector hears its input: level, target, ballistics and gain one after the other, each over the whole
    block. Leaves the stage's gain change in levels[] and its factor in factors[]. */
void Compressor::runForward (int stage, int numCh, int n) noexcept
{
    const auto& spec = getStyleInfo (settings.style).stages[(size_t) stage];
    const auto& k = coeffs[(size_t) stage];
    auto& st = state[(size_t) stage];
    const BlockCurve curve (curves[(size_t) stage]);
    const float link = juce::jlimit (0.0f, 1.0f, settings.stereoLink);
    const float rms = k.rms, blend = spec.rmsBlend;

    for (int c = 0; c < numCh; ++c)
    {
        const float* x = inputs[(size_t) c].data();
        float* l = levels[(size_t) c].data();
        float m = st.meanSq[(size_t) c];
        for (int i = 0; i < n; ++i)
        {
            m += rms * (x[i] * x[i] - m);
            if (m < 1.0e-20f) m = 0.0f;
            l[i] = m;
        }
        st.meanSq[(size_t) c] = m;
        if (blend > 0.0f)
            for (int i = 0; i < n; ++i) { const float a = std::abs (x[i]); l[i] = a + blend * (std::sqrt (l[i]) - a); }
        else
            for (int i = 0; i < n; ++i) l[i] = std::abs (x[i]);
    }

    int todo = numCh;
    if (numCh == 2)
    {
        float* a = levels[0].data();
        float* b = levels[1].data();
        if (link >= 1.0f)
        {
            for (int i = 0; i < n; ++i) a[i] = a[i] > b[i] ? a[i] : b[i];
            if (st.channelsAgree()) todo = 1;
            else std::copy (a, a + n, b);
        }
        else
            for (int i = 0; i < n; ++i)
            {
                const float loudest = a[i] > b[i] ? a[i] : b[i];
                a[i] = a[i] + link * (loudest - a[i]);
                b[i] = b[i] + link * (loudest - b[i]);
            }
    }

    withCurve (curves[(size_t) stage], [&] (auto kind)
    {
        for (int c = 0; c < todo; ++c)
        {
            float* l = levels[(size_t) c].data();
            for (int i = 0; i < n; ++i) l[i] = targetFor<decltype (kind)::value> (st::dsp::quickGainToDb (l[i]), curve);
        }
    });
    for (int c = 0; c < todo; ++c)
    {
        float* l = levels[(size_t) c].data();
        for (int i = 0; i < n; ++i) l[i] = ballistics (spec, k, st, c, l[i], 1.0f);
        st::dsp::dbToGain (l, factors[(size_t) c].data(), n);
        st.prevGain[(size_t) c] = factors[(size_t) c][(size_t) n - 1];
    }
    if (todo < numCh)
    {
        st.copyFirstChannel();
        std::copy (levels[0].begin(), levels[0].begin() + n, levels[1].begin());
        std::copy (factors[0].begin(), factors[0].begin() + n, factors[1].begin());
    }
}

/** A fast attack around a steep feedback curve overshoots from sample to sample: the loop then rings by itself, and the
    last digit of every step ends up in the sound. (Below 1, whatever is a little off dies away at once.) */
bool Compressor::loopIsTouchy (int stage) const noexcept
{
    const float b = juce::jmax (-0.96f, curves[(size_t) stage].slope);
    constexpr float steepest = 1.7f;   // of the curve shapes, relative to the slope
    return coeffs[(size_t) stage].att * (1.0f - steepest * b / (1.0f + b)) >= 1.0f;
}

namespace
{
    using namespace st::dsp;

    /** Feedback stages side by side: lanes 0 and 1 are the two channels of the first stage, 2 and 3 those of the second one,
        which is one sample behind (it hears what the first one made of that sample). */
    struct Lanes
    {
        // settings
        Float4 rms, peak, average, link, threshold, half, bend, attack, release, slowAttack, slowRelease, smooth, holdFor;
        Float4 width, slope, first, third, fourth;      // the curve: first o + third o^3 + fourth o^4 up to width, then slope o
        Float4 both;                        // 1: the mean of the two releases (opto), 0: the lower one
        // state
        Float4 m, g, slow, smoothed, out, hold, gain;
    };

    inline Float4 set (float first, float second) noexcept { const float v[4] { first, first, second, second }; return load4 (v); }
    inline Float4 sides (float left, float right) noexcept { const float v[4] { left, right, left, right }; return load4 (v); }

    /** Detector level (dB) -> the gain change the stages aim for. `overshoot`: the curve that bends back (one stage only). */
    template <bool overshoot>
    inline Float4 aim (const Lanes& k, Float4 level) noexcept
    {
        const Float4 zero = four (0.0f), over = level - k.threshold, t = larger (over + k.half, zero);
        const Float4 o = ifLarger (k.half, over, t * t * k.bend, over);
        if constexpr (overshoot) return k.slope * (four (1.18f) * smaller (o, four (15.0f)) + larger (zero, o - four (15.0f)));
        const Float4 o2 = o * o;
        return ifLarger (k.width, o, o * (k.first + o2 * (k.third + o * k.fourth)), k.slope * o);
    }

    /** One step of hold, attack and release; leaves the gain change in k.out. */
    template <bool holds, bool smooths>
    inline void follow (Lanes& k, Float4 target) noexcept
    {
        const Float4 g = k.g + ifLarger (k.g, target, k.attack, k.release) * (target - k.g);
        const Float4 slow = k.slow + ifLarger (k.slow, target, k.slowAttack, k.slowRelease) * (target - k.slow);
        Float4 out = ifLarger (k.both, four (0.0f), four (0.5f) * (g + slow), smaller (g, slow));
        Float4 smoothed = k.smoothed;
        if constexpr (smooths) out = smoothed = smoothed + k.smooth * (out - smoothed);
        if constexpr (holds)
        {
            // after the gain moved down it waits before it comes back up: everything stands still
            const Float4 one = four (1.0f), zero = four (0.0f);
            const Float4 waits = ifLarger (k.g, target, zero, k.hold);
            k.hold = ifLarger (k.g, target, k.holdFor, larger (zero, k.hold - one));
            k.g = ifLarger (waits, zero, k.g, g);
            k.slow = ifLarger (waits, zero, k.slow, slow);
            k.smoothed = ifLarger (waits, zero, k.smoothed, smoothed);
            k.out = ifLarger (waits, zero, k.out, out);
        }
        else
        {
            k.g = g;
            k.slow = slow;
            k.smoothed = smoothed;
            k.out = out;
        }
    }
}

/** Feedback stages: the detector hears the stage's own output, so one sample has to wait for the last one. Both stages and
    both channels are worked out side by side. Leaves every stage's gain change in trace[stage][channel] and the factor of
    the last one in factors[]; detects the signal in inputs[]. */
void Compressor::runFeedback (int numCh, int n) noexcept
{
    const auto& info = getStyleInfo (settings.style);
    const bool two = numStages == 2, stereo = numCh == 2;
    constexpr float never = 1.0e30f;

    Lanes k;
    {
        constexpr int num = 18;
        float v[num][kMaxStages] {};
        for (int s = 0; s < kMaxStages; ++s)
        {
            const auto i = (size_t) juce::jmin (s, numStages - 1);
            const auto& spec = info.stages[i];
            const auto& c = coeffs[i];
            const BlockCurve curve (curves[i]);
            const bool opto = spec.release == Release::opto, dual = isDual (spec);
            const float rise = curves[i].curve == Curve::rising ? 1.0f - curve.floor : 0.0f, w = curve.width;
            // opto tails lengthen with how long / hard the cell has been lit (memory, per block)
            const float tail = opto ? coeff (c.releaseMs * (1.0f + state[i].optoMemory * (settings.autoRelease ? 2.0f : 1.0f))) : c.slowRel;
            const float values[num] { c.rms, 1.0f - spec.rmsBlend, spec.rmsBlend, curve.threshold,
                                      curve.soft ? curve.half : 0.0f, curve.soft ? 1.0f / (2.0f * curve.knee) : 0.0f,
                                      c.att, opto ? c.optoFastRel : dual ? c.fastRel : c.rel,
                                      opto ? c.optoSlowAtt : dual ? c.slowAtt : 0.0f, opto || dual ? tail : 0.0f, c.smooth, opto ? 1.0f : 0.0f,
                                      w, curve.slope, curve.slope * (1.0f - rise), curve.slope * rise * 3.0f / (w * w), -2.0f * curve.slope * rise / (w * w * w), 0.0f };
            for (int j = 0; j < num; ++j) v[j][s] = values[j];
        }
        Float4* const to[num] { &k.rms, &k.peak, &k.average, &k.threshold, &k.half, &k.bend, &k.attack, &k.release, &k.slowAttack, &k.slowRelease,
                                &k.smooth, &k.both, &k.width, &k.slope, &k.first, &k.third, &k.fourth, &k.holdFor };
        for (int j = 0; j < num; ++j) *to[j] = set (v[j][0], v[j][1]);
        k.link = four (juce::jlimit (0.0f, 1.0f, settings.stereoLink));
        k.holdFor = four ((float) holdSamples);
    }
    auto gather = [&] (auto&& value)
    {
        float v[4] {};
        for (int s = 0; s < numStages; ++s)
            for (int c = 0; c < numCh; ++c) v[2 * s + c] = value (state[(size_t) s], info.stages[(size_t) s], (size_t) c);
        return load4 (v);
    };
    auto second = [&] (StageState& st, const StageSpec& spec) -> std::array<float, kMaxChannels>* { return spec.release == Release::opto ? &st.opto : isDual (spec) ? &st.slow : nullptr; };
    k.m = gather ([] (auto& st, auto&, size_t c) { return st.meanSq[c]; });
    k.g = gather ([] (auto& st, auto&, size_t c) { return st.g[c]; });
    k.slow = gather ([&] (auto& st, auto& spec, size_t c) { auto* x = second (st, spec); return x != nullptr ? (*x)[c] : never; });
    k.smoothed = gather ([] (auto& st, auto&, size_t c) { return st.smooth[c]; });
    k.out = gather ([] (auto& st, auto&, size_t c) { return st.out[c]; });
    k.hold = gather ([] (auto& st, auto&, size_t c) { return (float) st.hold[c]; });
    k.gain = gather ([] (auto& st, auto&, size_t c) { return st.prevGain[c]; });

    const Float4 gainBefore = k.gain;
    const bool holds = holdSamples > 0 || std::any_of (state.begin(), state.begin() + numStages, [] (auto& st) { return st.hold[0] > 0 || st.hold[1] > 0; });
    const bool smooths = coeffs[0].smooth < 1.0f;
    const bool linked = settings.stereoLink >= 1.0f || ! stereo;
    const bool peaks = ! two && info.stages[0].rmsBlend <= 0.0f && linked;
    const bool average = linked && ! peaks && (! two || info.stages[1].rmsBlend <= 0.0f);
    const float* const x0 = inputs[0].data();
    const float* const x1 = stereo ? inputs[1].data() : silence.data();
    float* const trace = rows.data();                        // four lanes per sample

    auto run = [&] (auto overshoot, auto holding, auto smoothing)
    {
        constexpr bool bends = decltype (overshoot)::value, h = decltype (holding)::value, sm = decltype (smoothing)::value;
        Lanes q = k;                                          // in registers
        if (peaks)
        {
            // the level is the input's plus the gain, all in dB: no detour through factors
            float* const l0 = levels[0].data();
            float* const l1 = levels[1].data();
            for (int i = 0; i < n; ++i) l0[i] = std::abs (x0[i]);
            st::dsp::gainToDb (l0, l0, n, -600.0f);
            if (stereo)
            {
                for (int i = 0; i < n; ++i) l1[i] = std::abs (x1[i]);
                st::dsp::gainToDb (l1, l1, n, -600.0f);
            }
            else std::fill_n (l1, n, -600.0f);
            for (int i = 0; i < n; ++i)
            {
                const Float4 own = sides (l0[i], l1[i]) + q.out;
                follow<h, sm> (q, aim<bends> (q, larger (larger (own, swapPairs (own)), four (-120.0f))));
                store4 (trace + 4 * i, q.out);
            }
        }
        else if (average)
        {
            /*  The detector's mean square m hears the gain of every sample, so log, root and exponential would all lie between
                one sample and the next. Instead it is kept in units of the input: M = m / gain^2. Then the level is, in dB,

                    gain + dB ((1 - b) |x| + b sqrt (M)),    M = r x^2 + (1 - r) M' exp (z),    z = -2 (the gain's last step in nepers)

                and everything except z is known a sample early. The gain moves by hundredths of a dB per sample, so z is tiny and
                a third-order series around 0 is exact to the last digit; a bigger step takes the long way. */
            const Float4 one = four (1.0f), tiny = four (1.0e-30f), keep1 = one - q.rms;
            const Float4 toNepers = four (-0.23025850929940458f), toDb = four (8.685889638065035f);
            float* const loud0 = levels[0].data();
            float* const loud1 = levels[1].data();
            if (two)                                         // the second stage hears peaks: its level needs no root, and its logarithm can be had in advance
            {
                for (int i = 0; i < n; ++i) { loud0[i] = std::abs (x0[i]); loud1[i] = std::abs (x1[i]); }
                st::dsp::gainToDb (loud0, loud0, n, -600.0f);
                st::dsp::gainToDb (loud1, loud1, n, -600.0f);
            }
            const int last = two ? n : n - 1;
            Lanes before = q;
            Float4 square = q.m / (q.gain * q.gain), applied = q.out, appliedBefore = applied;
            for (int i = 0; i <= last; ++i)
            {
                const int now = juce::jmin (i, n - 1), past = juce::jmax (0, i - 1);
                const Float4 x = sides (x0[now], x1[now]), power = q.rms * (x * x);
                const Float4 kept = keep1 * square, guess = power + kept + tiny, root = squareRoot (guess);
                const Float4 heard = larger (k.peak * magnitude (x) + k.average * root, tiny);
                const Float4 u = q.out, step = toNepers * (u - applied), z = two ? firstPairs (step, four (0.0f)) : step;
                const Float4 handedOn = sides (loud0[past], loud1[past]) + u;       // lanes 0 and 1: the second stage's input
                Float4 level;
                if (largest (magnitude (z)) < 0.02f)
                {
                    const Float4 f = kept / guess, b = k.average * root / heard;
                    const Float4 h1 = four (0.5f) * f * b, f2 = f * f;
                    const Float4 h2 = b * (four (0.25f) * f - four (0.125f) * f2), h3 = b * (four (1.0f / 12.0f) * f - four (0.125f) * f2 + four (0.0625f) * f2 * f);
                    const Float4 c1 = toDb * h1, c2 = toDb * (h2 - four (0.5f) * h1 * h1), c3 = toDb * (h3 - h1 * h2 + four (1.0f / 3.0f) * h1 * h1 * h1);
                    level = (quickGainToDb (heard) + u) + z * (c1 + z * (c2 + z * c3));
                    square = guess + kept * (z * (one + z * (four (0.5f) + z * (four (1.0f / 6.0f) + z * four (1.0f / 24.0f)))));
                }
                else
                {
                    square = power + kept * quickDbToGain (toDb * z);
                    level = quickGainToDb (larger (k.peak * magnitude (x) + k.average * squareRoot (square), tiny)) + u;
                }
                if (two) level = firstPairs (level, handedOn + swapHalves (u));
                appliedBefore = applied;
                applied = u;
                follow<h, sm> (q, aim<bends> (q, larger (larger (level, swapPairs (level)), four (-120.0f))));
                store4 (trace + 4 * i, q.out);
                if (two && (i == 0 || i == last))
                {
                    auto keep = [i] (Float4& value, Float4 old) { value = i == 0 ? joinPairs (value, old) : joinPairs (old, value); };
                    keep (q.g, before.g); keep (q.slow, before.slow); keep (q.smoothed, before.smoothed); keep (q.out, before.out); keep (q.hold, before.hold);
                    if (i == last) { square = before.m; applied = appliedBefore; }
                }
                if (i == last - 1) { before = q; before.m = square; }
            }
            const Float4 gain = quickDbToGain (applied);
            q.m = square * (gain * gain);
        }
        else
        {
            const Float4 one = four (1.0f), tiny = four (1.0e-30f);
            const int last = two ? n : n - 1;
            Lanes before = q;
            for (int i = 0; i <= last; ++i)
            {
                // the second stage's input: the last sample after the first stage
                const int now = juce::jmin (i, n - 1), past = juce::jmax (0, i - 1);
                const Float4 in = firstPairs (sides (x0[now], x1[now]), sides (x0[past], x1[past]));
                const Float4 x = in * firstPairs (one, q.gain) * q.gain;
                q.m += q.rms * (x * x - q.m);
                const Float4 own = k.peak * magnitude (x) + k.average * squareRoot (q.m);
                const Float4 loudest = larger (own, swapPairs (own));
                const Float4 heard = linked ? loudest : own + q.link * (loudest - own);
                follow<h, sm> (q, aim<bends> (q, larger (quickGainToDb (larger (heard, tiny)), four (-120.0f))));
                q.gain = quickDbToGain (q.out);
                store4 (trace + 4 * i, q.out);
                if (two && (i == 0 || i == last))
                {
                    // the second stage starts a sample late, the first one is done a sample earlier
                    auto keep = [i] (Float4& value, Float4 old) { value = i == 0 ? joinPairs (value, old) : joinPairs (old, value); };
                    keep (q.m, before.m); keep (q.g, before.g); keep (q.slow, before.slow); keep (q.smoothed, before.smoothed);
                    keep (q.out, before.out); keep (q.hold, before.hold); keep (q.gain, before.gain);
                }
                if (i == last - 1) before = q;
            }
        }
        k = q;
    };
    auto withSmoothing = [&] (auto overshoot, auto holding) { if (smooths) run (overshoot, holding, std::true_type()); else run (overshoot, holding, std::false_type()); };
    auto withHold = [&] (auto overshoot) { if (holds) withSmoothing (overshoot, std::true_type()); else withSmoothing (overshoot, std::false_type()); };
    if (curves[0].curve == Curve::overshoot) withHold (std::true_type()); else withHold (std::false_type());

    // ---- one row per stage and channel
    for (int s = 0; s < numStages; ++s)
        for (int c = 0; c < numCh; ++c)
        {
            const float* from = trace + 4 * s + 2 * s + c;    // the second stage is one sample late
            float* to = traces[(size_t) s][(size_t) c].data();
            for (int i = 0; i < n; ++i) to[i] = std::abs (from[4 * i]) < 1.0e-6f ? 0.0f : from[4 * i];
        }

    // ---- back to the stages
    auto scatter = [&] (Float4 value, auto&& put)
    {
        for (int s = 0; s < numStages; ++s)
            for (int c = 0; c < numCh; ++c) put (state[(size_t) s], info.stages[(size_t) s], (size_t) c, lane (value, 2 * s + c));
    };
    scatter (k.g, [] (auto& st, auto&, size_t c, float v) { st.g[c] = v; });
    scatter (k.slow, [&] (auto& st, auto& spec, size_t c, float v) { if (auto* x = second (st, spec)) (*x)[c] = v; });
    scatter (k.smoothed, [] (auto& st, auto&, size_t c, float v) { st.smooth[c] = v; });
    scatter (k.out, [] (auto& st, auto&, size_t c, float v) { st.out[c] = std::abs (v) < 1.0e-6f ? 0.0f : v; });
    scatter (k.hold, [] (auto& st, auto&, size_t c, float v) { st.hold[c] = (int) v; });
    for (int s = 0; s < numStages; ++s)
    {
        auto& st = state[(size_t) s];
        for (int c = 0; c < numCh; ++c) st.prevGain[(size_t) c] = quickDbToGain (st.out[(size_t) c]);
        if (info.stages[(size_t) s].release == Release::opto) lightCell (s, numCh, n);
    }
    // ---- the averages of stages that don't listen to them go on, for a change to a style that does
    auto keepAverage = [&] (int s, int c, const float* x, const float* f, float gain)
    {
        const auto ci = (size_t) c;
        float* const power = levels[ci].data();
        const float first = x[0] * gain;
        power[0] = first * first;
        for (int i = 1; i < n; ++i) { const float y = x[i] * f[i - 1]; power[i] = y * y; }
        double m = state[(size_t) s].meanSq[ci];
        const double r = coeffs[(size_t) s].rms;
        BlockPole { 1.0 - r, r, 1.0, 0.0 }.process (m, power, n);
        state[(size_t) s].meanSq[ci] = m < 1.0e-20 ? 0.0f : (float) m;
    };
    if (! peaks)
        for (int s = 0; s < (average ? 1 : numStages); ++s)
            for (int c = 0; c < numCh; ++c)
            {
                const float m = lane (k.m, 2 * s + c);
                state[(size_t) s].meanSq[(size_t) c] = m < 1.0e-20f ? 0.0f : m;
            }
    for (int c = 0; c < numCh; ++c)
    {
        const auto ci = (size_t) c;
        float* const f = factors[ci].data();
        st::dsp::dbToGain (traces[0][ci].data(), f, n);
        if (peaks) keepAverage (0, c, inputs[ci].data(), f, lane (gainBefore, c));
        if (two && average)
        {
            float* const x = inputs[ci].data();
            for (int i = 0; i < n; ++i) x[i] *= f[i];
            st::dsp::dbToGain (traces[1][ci].data(), f, n);
            keepAverage (1, c, x, f, lane (gainBefore, 2 + c));
        }
    }
}

/** The opto cell remembers how long and how hard it has been lit. */
void Compressor::lightCell (int stage, int numCh, int n) noexcept
{
    const float* a = traces[(size_t) stage][0].data();
    const float* b = traces[(size_t) stage][(size_t) (numCh - 1)].data();
    const float dt = (float) (1.0 / fs);
    float memory = state[(size_t) stage].optoMemory;
    for (int i = 0; i < n; ++i)
    {
        const float depth = juce::jmax (std::abs (a[i]), std::abs (b[i]));
        memory += dt * (depth > 2.0f ? depth / 12.0f : 0.0f) - dt * memory / 4.0f;
        memory = juce::jlimit (0.0f, 3.0f, memory);
    }
    state[(size_t) stage].optoMemory = memory;
}

/** runFeedback() for loops that are touchy: with the library's logarithm and exponential, step by step. */
void Compressor::runTouchyFeedback (int numCh, int n) noexcept
{
    const auto& info = getStyleInfo (settings.style);
    const float link = juce::jlimit (0.0f, 1.0f, settings.stereoLink);
    std::array<float, kMaxStages> optoSlowRel {};
    for (int s = 0; s < numStages; ++s)
        optoSlowRel[(size_t) s] = coeff (coeffs[(size_t) s].releaseMs * (1.0f + state[(size_t) s].optoMemory * (settings.autoRelease ? 2.0f : 1.0f)));

    auto states = state;                                      // of its own, so that it can stay in registers
    for (int i = 0; i < n; ++i)
    {
        float in[kMaxChannels] { inputs[0][(size_t) i], inputs[1][(size_t) i] };
        for (int s = 0; s < numStages; ++s)
        {
            const auto& spec = info.stages[(size_t) s];
            const auto& k = coeffs[(size_t) s];
            auto& st = states[(size_t) s];
            float lin[kMaxChannels] {}, maxLin = 0.0f;
            for (int c = 0; c < numCh; ++c)
            {
                const float x = in[c] * st.prevGain[(size_t) c], a = std::abs (x);
                float& m = st.meanSq[(size_t) c];
                m += k.rms * (x * x - m);
                if (m < 1.0e-20f) m = 0.0f;
                lin[c] = spec.rmsBlend > 0.0f ? a + spec.rmsBlend * (std::sqrt (m) - a) : a;
                maxLin = juce::jmax (maxLin, lin[c]);
            }
            for (int c = 0; c < numCh; ++c)
            {
                const float l = lin[c] + link * (maxLin - lin[c]);
                const float out = ballistics (spec, k, st, c, curves[(size_t) s].target (st::dsp::gainToDb (l, -120.0f)), optoSlowRel[(size_t) s]);
                traces[(size_t) s][(size_t) c][(size_t) i] = out;
                st.prevGain[(size_t) c] = st::dsp::dbToGain (out);
                in[c] *= st.prevGain[(size_t) c];
            }
        }
    }
    state = states;
    if (numStages == 1) for (int c = 0; c < numCh; ++c) st::dsp::dbToGain (traces[0][(size_t) c].data(), factors[(size_t) c].data(), n);
    for (int s = 0; s < numStages; ++s)
        if (info.stages[(size_t) s].release == Release::opto) lightCell (s, numCh, n);
}

void Compressor::computeGain (const float* const* detector, int numCh, int n) noexcept
{
    numCh = juce::jlimit (1, kMaxChannels, numCh);
    n = juce::jmin (n, (int) gains[0].size());
    if (n <= 0) return;

    float peakIn = 0.0f;
    for (int c = 0; c < numCh; ++c)
    {
        std::copy (detector[c], detector[c] + n, inputs[(size_t) c].begin());
        std::fill_n (gains[(size_t) c].begin(), n, 0.0f);
        peakIn = juce::jmax (peakIn, st::dsp::peakOf (detector[c], n));
    }

    if (curves[0].feedback)
    {
        if (loopIsTouchy (0) || (numStages == 2 && loopIsTouchy (1))) runTouchyFeedback (numCh, n);
        else                                                          runFeedback (numCh, n);
        for (int c = 0; c < numCh; ++c)
        {
            float* total = gains[(size_t) c].data();
            for (int s = 0; s < numStages; ++s)
            {
                const float* t = traces[(size_t) s][(size_t) c].data();
                if (s == 0) std::copy (t, t + n, total);
                else for (int i = 0; i < n; ++i) total[i] += t[i];
            }
        }
    }
    else
        for (int s = 0; s < numStages; ++s)
        {
            runForward (s, numCh, n);
            for (int c = 0; c < numCh; ++c)
            {
                float* total = gains[(size_t) c].data();
                const float* l = levels[(size_t) c].data();
                for (int i = 0; i < n; ++i) total[i] += l[i];
                if (s + 1 < numStages)   // the next stage hears this stage's output
                {
                    float* x = inputs[(size_t) c].data();
                    const float* f = factors[(size_t) c].data();
                    for (int i = 0; i < n; ++i) x[i] *= f[i];
                }
            }
        }

    if (settings.rangeDb < limits::rangeUnlimited)
        for (int c = 0; c < numCh; ++c)
            for (int i = 0; i < n; ++i) gains[(size_t) c][(size_t) i] = limitRange (gains[(size_t) c][(size_t) i], settings.rangeDb);
    if (settings.rangeDb < limits::rangeUnlimited || numStages != 1)
        for (int c = 0; c < numCh; ++c) st::dsp::dbToGain (gains[(size_t) c].data(), factors[(size_t) c].data(), n);

    for (int c = numCh; c < kMaxChannels; ++c)
    {
        std::copy (gains[0].begin(), gains[0].begin() + n, gains[(size_t) c].begin());
        std::copy (factors[0].begin(), factors[0].begin() + n, factors[(size_t) c].begin());
    }
    detectorDb = st::dsp::gainToDb (peakIn, -120.0f);
}

} // namespace stcomp
