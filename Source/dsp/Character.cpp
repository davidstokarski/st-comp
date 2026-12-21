#include "Character.h"

namespace stcomp
{

namespace
{
    constexpr float kTubeBias = 0.3f;
    const float kTubeOffset = std::tanh (kTubeBias);
    const float kTubeNorm = 1.0f / (1.0f - std::tanh (kTubeBias) * std::tanh (kTubeBias));   // 1 / sech^2(bias)

    /** Asymmetric tube-like curve, unity slope at 0, no DC at 0. */
    inline float tube (float x) noexcept { return (std::tanh (x + kTubeBias) - kTubeOffset) * kTubeNorm; }
    /** Diode bridge: exponential knee, the negative side clips harder (unity slope at 0 on both sides). */
    inline float diode (float x) noexcept { return x >= 0.0f ? 1.0f - std::exp (-x) : -(1.0f - std::exp (1.5f * x)) / 1.5f; }
    inline float tapeCurve (float x) noexcept { return x / std::pow (1.0f + std::pow (std::abs (x), 2.2f), 1.0f / 2.2f); }

    // The same curves for the sample loops (st::dsp::quick...: no calls, four samples at once)
    inline float fastTube (float x, float offset, float norm) noexcept { return (st::dsp::quickTanh (x + kTubeBias) - offset) * norm; }
    inline float fastDiode (float x) noexcept
    {
        const float e = 1.0f - st::dsp::quickExp (x >= 0.0f ? -x : 1.5f * x);
        return x >= 0.0f ? e : -e * (1.0f / 1.5f);
    }
    inline float fastTape (float x) noexcept { return x * st::dsp::quickPow (1.0f + st::dsp::quickPow (std::abs (x), 2.2f), -1.0f / 2.2f); }

    inline st::dsp::Float4 fastTanh4 (st::dsp::Float4 x) noexcept
    {
        using namespace st::dsp;
        const Float4 a = magnitude (x), z = x * x, z2 = z * z;
        const Float4 c0 = four (-3.33332819422e-1f) + z * four (1.33314422036e-1f);
        const Float4 c1 = four (-5.37397155531e-2f) + z * four (2.06390887954e-2f);
        const Float4 p = c0 + z2 * (c1 + z2 * four (-5.70498872745e-3f));
        const Float4 close = x + (x * z) * p;
       #if defined (__aarch64__)
        if (vmaxvq_f32 ((float32x4_t) a) < 0.625f) return close;
       #endif
        const Float4 big = four (1.0f) - four (2.0f) / (quickExp (a + a) + four (1.0f));
        const Float4 wide = ifLarger (four (0.0f), x, -big, big);
        return ifLarger (four (0.625f), a, close, wide);
    }

    inline st::dsp::Float4 tube4Branchless (st::dsp::Float4 x, st::dsp::Float4 offset, st::dsp::Float4 norm) noexcept
    {
        return (st::dsp::quickTanh (x + st::dsp::four (kTubeBias)) - offset) * norm;
    }

    inline st::dsp::Float4 fastTube4 (st::dsp::Float4 x, st::dsp::Float4 offset, st::dsp::Float4 norm) noexcept
    {
        return (fastTanh4 (x + st::dsp::four (kTubeBias)) - offset) * norm;
    }

    inline st::dsp::Float4 fastDiode4 (st::dsp::Float4 x) noexcept
    {
        using namespace st::dsp;
        const Float4 zero = four (0.0f);
        const Float4 arg = ifLarger (zero, x, four (1.5f) * x, -x);
        const Float4 e = four (1.0f) - quickExp (arg);
        return ifLarger (zero, x, e * four (-1.0f / 1.5f), e);
    }

    inline st::dsp::Float4 fastTape4 (st::dsp::Float4 x) noexcept
    {
        using namespace st::dsp;
        const Float4 a = magnitude (x);
       #if defined (__aarch64__)
        if (vmaxvq_f32 ((float32x4_t) a) < 1.0e-4f) return x;
       #endif
        const Float4 tiny = four (1.0e-30f), lo = four (-755.0f), hi = four (764.0f);
        const Float4 dbA = larger (smaller (quickGainToDb (larger (a, tiny)) * four (2.2f), hi), lo);
        const Float4 aPow = ifLarger (a, tiny, quickDbToGain (dbA), four (0.0f));
       #if defined (__aarch64__)
        if (vmaxvq_f32 ((float32x4_t) aPow) < 0.08f)
        {
            // (1 + u)^(-5/11) Taylor series, accurate to < 1.5e-8 for u < 0.08 (skips 2nd log+exp on ~80% of samples)
            const Float4 p = four (1.0f) + aPow * (four (-0.454545455f)
                             + aPow * (four (0.330578512f)
                             + aPow * (four (-0.270473328f)
                             + aPow * four (0.233590602f))));
            return x * p;
        }
       #endif
        const Float4 dbD = larger (smaller (quickGainToDb (four (1.0f) + aPow) * four (-1.0f / 2.2f), hi), lo);
        return x * quickDbToGain (dbD);
    }
}

float CharacterStage::shape (int character, float x) noexcept
{
    switch ((Character) character)
    {
        case Character::tube:   return tube (x);
        case Character::diode:  return diode (x);
        case Character::tape:   return tapeCurve (x);
        case Character::clean:  return x;
        case Character::transformer:
        case Character::bright:
        default:                return std::tanh (x);
    }
}

float CharacterStage::harmonicShape (Harmonics h, float x) noexcept
{
    switch (h)
    {
        case Harmonics::even:  return tube (x);
        case Harmonics::odd:   return std::tanh (x);
        case Harmonics::diode: return diode (x);
        case Harmonics::none:
        default:               return x;
    }
}

void CharacterStage::prepare (double sampleRate, int numChannels)
{
    fs = sampleRate > 0.0 ? sampleRate : 48000.0;
    tapeLp.setType (st::dsp::OnePoleType::lowPass);
    tapeLp.prepare (fs, numChannels);
    tapeLp.setCutoff (juce::jmin (20000.0, fs * 0.45));
    lastTapeHz = -1.0f;
    for (auto* f : { &xfmrPre, &xfmrPost })
    {
        f->setType (st::dsp::OnePoleType::lowPass);
        f->prepare (fs, numChannels);
        f->setCutoff (150.0);
    }
    const double brightHz = juce::jmin (3500.0, fs * 0.4);
    brightPre.prepare (numChannels);
    brightPost.prepare (numChannels);
    brightPre.setParameters (st::dsp::BiquadType::highShelf, fs, brightHz, 0.7071, 9.0);
    brightPost.setParameters (st::dsp::BiquadType::highShelf, fs, brightHz, 0.7071, -6.0);
    dc.prepare (fs, numChannels, 8.0);
    reset();
}

void CharacterStage::reset() noexcept
{
    tapeLp.reset();
    xfmrPre.reset();
    xfmrPost.reset();
    brightPre.reset();
    brightPost.reset();
    dc.reset();
}

void CharacterStage::process (float* const* data, int numCh, int n, Harmonics harmonics, float colourFrom, float colourTo,
                              int character, float drive01) noexcept
{
    using namespace st::dsp;
    numCh = juce::jlimit (1, kMaxChannels, numCh);
    if (n <= 0) return;
    drive01 = juce::jlimit (0.0f, 1.0f, drive01);
    const auto ch = (Character) juce::jlimit (0, 5, character);
    const bool driving = ch != Character::clean && drive01 > 0.0005f;
    const bool colouring = harmonics != Harmonics::none && (colourFrom > 1.0e-5f || colourTo > 1.0e-5f);
    if (! driving && ! colouring) return;

    float g = 1.0f, norm = 1.0f, wet = 0.0f;
    if (driving)
    {
        if (! juce::exactlyEqual (drive01, lastDrive) || (int) ch != lastCharacter)
        {
            lastDrive = drive01;
            lastCharacter = (int) ch;
            cachedG = dbToGain (drive01 * 24.0f);
            constexpr float ref = 0.5f;
            cachedNorm = ref / juce::jmax (1.0e-3f, shape ((int) ch, cachedG * ref));
            cachedWet = juce::jmin (1.0f, drive01 * 6.0f);
        }
        g = cachedG; norm = cachedNorm; wet = cachedWet;

        if (ch == Character::tape)
        {
            const float hz = (float) juce::jmin (fs * 0.45, 20000.0 - 12000.0 * (double) drive01);
            if (std::abs (hz - lastTapeHz) > 1.0f) { tapeLp.setCutoff (hz); lastTapeHz = hz; }
        }
    }

    const float step = n > 1 ? (colourTo - colourFrom) / (float) n : 0.0f;
    const float offset = kTubeOffset, unity = kTubeNorm;
    const Float4 vOff = four (offset), vUnity = four (unity);
    const Float4 vG = four (g), vNorm = four (norm), vWet = four (wet);

    auto filter = [numCh] (auto& f, float* const* x, int len) noexcept
    {
        if (numCh > 1) f.process (x[0], x[1], len);
        else           f.process (x[0], len, 0);
    };

    // 1. style colour (SIMD over the full block)
    if (colouring)
    {
        const bool steady = juce::exactlyEqual (step, 0.0f);
        auto runColour = [&] (auto&& fn4, auto&& fn1) noexcept
        {
            for (int c = 0; c < numCh; ++c)
            {
                float* x = data[c];
                int i = 0;
                if (steady)
                {
                    const Float4 vc = four (colourFrom);
                    for (; i + 4 <= n; i += 4)
                    {
                        const Float4 vx = load4 (x + i);
                        store4 (x + i, vx + vc * (fn4 (vx) - vx));
                    }
                }
                else
                {
                    const Float4 vStep4 = four (4.0f * step);
                    alignas (16) const float cInit[4] = { colourFrom, colourFrom + step, colourFrom + 2.0f * step, colourFrom + 3.0f * step };
                    Float4 vc = load4 (cInit);
                    for (; i + 4 <= n; i += 4, vc += vStep4)
                    {
                        const Float4 vx = load4 (x + i);
                        store4 (x + i, vx + vc * (fn4 (vx) - vx));
                    }
                }
                for (; i < n; ++i) x[i] += (colourFrom + step * (float) i) * (fn1 (x[i]) - x[i]);
            }
        };
        if (harmonics == Harmonics::even)
            runColour ([vOff, vUnity] (Float4 x) noexcept { return fastTube4 (x, vOff, vUnity); },
                       [offset, unity] (float x) noexcept { return fastTube (x, offset, unity); });
        else if (harmonics == Harmonics::odd)
            runColour ([] (Float4 x) noexcept { return fastTanh4 (x); },
                       [] (float x) noexcept { return quickTanh (x); });
        else
            runColour ([] (Float4 x) noexcept { return fastDiode4 (x); },
                       [] (float x) noexcept { return fastDiode (x); });
    }

    // 2. character drive (in-place when wet >= 1.0f; chunked only when stack scratch is needed)
    if (driving)
    {
        auto applyMemoryless = [&] (auto&& fn4, auto&& fn1) noexcept
        {
            if (wet >= 1.0f)
            {
                for (int c = 0; c < numCh; ++c)
                {
                    float* x = data[c];
                    int i = 0;
                    for (; i + 4 <= n; i += 4) store4 (x + i, fn4 (vG * load4 (x + i)) * vNorm);
                    for (; i < n; ++i) x[i] = fn1 (g * x[i]) * norm;
                }
            }
            else
            {
                for (int c = 0; c < numCh; ++c)
                {
                    float* x = data[c];
                    int i = 0;
                    for (; i + 4 <= n; i += 4)
                    {
                        const Float4 vx = load4 (x + i);
                        const Float4 vy = fn4 (vG * vx) * vNorm;
                        store4 (x + i, vx + vWet * (vy - vx));
                    }
                    for (; i < n; ++i) x[i] += wet * (fn1 (g * x[i]) * norm - x[i]);
                }
            }
        };

        switch (ch)
        {
            case Character::tube:
                if (g < 1.5f)
                    applyMemoryless ([vOff, vUnity] (Float4 x) noexcept { return fastTube4 (x, vOff, vUnity); },
                                     [offset, unity] (float x) noexcept { return fastTube (x, offset, unity); });
                else
                    applyMemoryless ([vOff, vUnity] (Float4 x) noexcept { return tube4Branchless (x, vOff, vUnity); },
                                     [offset, unity] (float x) noexcept { return fastTube (x, offset, unity); });
                break;

            case Character::diode:
                applyMemoryless ([] (Float4 x) noexcept { return fastDiode4 (x); },
                                 [] (float x) noexcept { return fastDiode (x); });
                break;

            case Character::tape:
                if (wet >= 1.0f)
                {
                    for (int c = 0; c < numCh; ++c)
                    {
                        float* x = data[c];
                        int i = 0;
                        for (; i + 4 <= n; i += 4) store4 (x + i, fastTape4 (vG * load4 (x + i)) * vNorm);
                        for (; i < n; ++i) x[i] = fastTape (g * x[i]) * norm;
                    }
                    filter (tapeLp, data, n);
                }
                else
                {
                    alignas (16) float work[2][kPiece];
                    for (int start = 0; start < n; start += kPiece)
                    {
                        const int len = juce::jmin (kPiece, n - start);
                        float* y[2] = { work[0], work[1] };
                        for (int c = 0; c < numCh; ++c)
                        {
                            const float* x = data[c] + start;
                            int i = 0;
                            for (; i + 4 <= len; i += 4) store4 (y[c] + i, fastTape4 (vG * load4 (x + i)) * vNorm);
                            for (; i < len; ++i) y[c][i] = fastTape (g * x[i]) * norm;
                        }
                        filter (tapeLp, y, len);
                        for (int c = 0; c < numCh; ++c)
                        {
                            float* x = data[c] + start;
                            int i = 0;
                            for (; i + 4 <= len; i += 4)
                            {
                                const Float4 vx = load4 (x + i);
                                store4 (x + i, vx + vWet * (load4 (y[c] + i) - vx));
                            }
                            for (; i < len; ++i) x[i] += wet * (y[c][i] - x[i]);
                        }
                    }
                }
                break;

            case Character::transformer:
            {
                alignas (16) float low[2][kPiece];
                const Float4 vHalf = four (0.5f);
                for (int start = 0; start < n; start += kPiece)
                {
                    const int len = juce::jmin (kPiece, n - start);
                    float* lows[2] = { low[0], low[1] };
                    for (int c = 0; c < numCh; ++c) std::memcpy (lows[c], data[c] + start, (size_t) len * sizeof (float));
                    filter (xfmrPre, lows, len);
                    if (wet >= 1.0f)
                    {
                        for (int c = 0; c < numCh; ++c)
                        {
                            float* x = data[c] + start;
                            float* lo = lows[c];
                            int i = 0;
                            for (; i + 4 <= len; i += 4)
                            {
                                const Float4 vy = quickTanh (vG * (load4 (x + i) + load4 (lo + i))) * vNorm;
                                store4 (x + i, vy);
                                store4 (lo + i, vy);
                            }
                            for (; i < len; ++i) lo[i] = x[i] = quickTanh (g * (x[i] + lo[i])) * norm;
                        }
                        filter (xfmrPost, lows, len);
                        for (int c = 0; c < numCh; ++c)
                        {
                            float* x = data[c] + start;
                            const float* lo = lows[c];
                            int i = 0;
                            for (; i + 4 <= len; i += 4) store4 (x + i, load4 (x + i) - vHalf * load4 (lo + i));
                            for (; i < len; ++i) x[i] -= 0.5f * lo[i];
                        }
                    }
                    else
                    {
                        alignas (16) float work[2][kPiece];
                        for (int c = 0; c < numCh; ++c)
                        {
                            const float* x = data[c] + start;
                            float* lo = lows[c];
                            float* y = work[c];
                            int i = 0;
                            for (; i + 4 <= len; i += 4)
                            {
                                const Float4 vy = quickTanh (vG * (load4 (x + i) + load4 (lo + i))) * vNorm;
                                store4 (y + i, vy);
                                store4 (lo + i, vy);
                            }
                            for (; i < len; ++i) lo[i] = y[i] = quickTanh (g * (x[i] + lo[i])) * norm;
                        }
                        filter (xfmrPost, lows, len);
                        for (int c = 0; c < numCh; ++c)
                        {
                            float* x = data[c] + start;
                            const float* lo = lows[c];
                            const float* y = work[c];
                            int i = 0;
                            for (; i + 4 <= len; i += 4)
                            {
                                const Float4 vx = load4 (x + i);
                                const Float4 vy = load4 (y + i) - vHalf * load4 (lo + i);
                                store4 (x + i, vx + vWet * (vy - vx));
                            }
                            for (; i < len; ++i) x[i] += wet * ((y[i] - 0.5f * lo[i]) - x[i]);
                        }
                    }
                }
                break;
            }

            case Character::bright:
                if (wet >= 1.0f)
                {
                    filter (brightPre, data, n);
                    for (int c = 0; c < numCh; ++c)
                    {
                        float* x = data[c];
                        int i = 0;
                        for (; i + 4 <= n; i += 4) store4 (x + i, quickTanh (vG * load4 (x + i)) * vNorm);
                        for (; i < n; ++i) x[i] = quickTanh (g * x[i]) * norm;
                    }
                    filter (brightPost, data, n);
                }
                else
                {
                    alignas (16) float work[2][kPiece];
                    for (int start = 0; start < n; start += kPiece)
                    {
                        const int len = juce::jmin (kPiece, n - start);
                        float* y[2] = { work[0], work[1] };
                        for (int c = 0; c < numCh; ++c) std::memcpy (y[c], data[c] + start, (size_t) len * sizeof (float));
                        filter (brightPre, y, len);
                        for (int c = 0; c < numCh; ++c)
                        {
                            int i = 0;
                            for (; i + 4 <= len; i += 4) store4 (y[c] + i, quickTanh (vG * load4 (y[c] + i)) * vNorm);
                            for (; i < len; ++i) y[c][i] = quickTanh (g * y[c][i]) * norm;
                        }
                        filter (brightPost, y, len);
                        for (int c = 0; c < numCh; ++c)
                        {
                            float* x = data[c] + start;
                            int i = 0;
                            for (; i + 4 <= len; i += 4)
                            {
                                const Float4 vx = load4 (x + i);
                                store4 (x + i, vx + vWet * (load4 (y[c] + i) - vx));
                            }
                            for (; i < len; ++i) x[i] += wet * (y[c][i] - x[i]);
                        }
                    }
                }
                break;

            case Character::clean:
            default: break;
        }
    }

    filter (dc, data, n);
}

} // namespace stcomp
