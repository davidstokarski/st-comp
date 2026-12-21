#include "SidechainEq.h"

namespace stcomp
{

namespace
{
    constexpr double kButterworthQ[2] = { 0.54119610, 1.30656296 };   // 4th-order Butterworth sections
}

void SidechainEq::design (const SidechainSettings& s, double sr, st::dsp::BiquadCoeffs (&lc)[2], st::dsp::BiquadCoeffs& b,
                          st::dsp::BiquadCoeffs& hc) noexcept
{
    using st::dsp::BiquadCoeffs;
    using st::dsp::BiquadType;
    const double nyq = sr * 0.45;
    for (int i = 0; i < 2; ++i)
        lc[i] = BiquadCoeffs::design (BiquadType::highPass, sr, juce::jlimit (10.0, nyq, (double) s.lowCutHz), kButterworthQ[i]);
    b = BiquadCoeffs::design (BiquadType::peak, sr, juce::jlimit (10.0, nyq, (double) s.bellHz), juce::jlimit (0.1, 20.0, (double) s.bellQ), s.bellGainDb);
    hc = BiquadCoeffs::design (BiquadType::lowPass, sr, juce::jlimit (100.0, nyq, (double) s.highCutHz), 0.7071);
}

void SidechainEq::prepare (double sampleRate, int /*numChannels*/)
{
    fs = sampleRate > 0.0 ? sampleRate : 48000.0;
    dirty = true;
    setSettings (settings);
    reset();
}

void SidechainEq::reset() noexcept
{
    s1.fill (st::dsp::pair (0.0));
    s2.fill (st::dsp::pair (0.0));
}

bool SidechainEq::isActive() const noexcept
{
    return lowCutOn (settings) || highCutOn (settings) || bellOn (settings) || std::abs (gain - 1.0f) > 1.0e-6f;
}

void SidechainEq::setSettings (const SidechainSettings& s) noexcept
{
    settings = s;
    gain = st::dsp::dbToGain (s.gainDb);
    const bool changed = dirty || std::abs (s.lowCutHz - applied.lowCutHz) > 1.0e-3f || std::abs (s.highCutHz - applied.highCutHz) > 1.0e-2f
                         || std::abs (s.bellHz - applied.bellHz) > 1.0e-3f || std::abs (s.bellGainDb - applied.bellGainDb) > 1.0e-4f
                         || std::abs (s.bellQ - applied.bellQ) > 1.0e-5f;
    if (! changed) return;
    st::dsp::BiquadCoeffs lc[2], b, hc;
    design (s, fs, lc, b, hc);
    plans[0] = st::dsp::BlockSectionPlan::fromBiquad (lc[0].b0, lc[0].b1, lc[0].b2, lc[0].a1, lc[0].a2);
    plans[1] = st::dsp::BlockSectionPlan::fromBiquad (lc[1].b0, lc[1].b1, lc[1].b2, lc[1].a1, lc[1].a2);
    plans[2] = st::dsp::BlockSectionPlan::fromBiquad (b.b0, b.b1, b.b2, b.a1, b.a2);
    plans[3] = st::dsp::BlockSectionPlan::fromBiquad (hc.b0, hc.b1, hc.b2, hc.a1, hc.a2);
    applied = s;
    dirty = false;
}

void SidechainEq::process (float* const* data, int numCh, int n) noexcept
{
    using namespace st::dsp;
    numCh = juce::jlimit (1, kMaxChannels, numCh);
    const bool lc = lowCutOn (settings), hc = highCutOn (settings), pk = bellOn (settings);
    const bool level = std::abs (gain - 1.0f) > 1.0e-6f;
    if (! lc && ! hc && ! pk && ! level) return;

    if (! lc && ! hc && ! pk)
    {
        const Float4 vg = four (gain);
        for (int c = 0; c < numCh; ++c)
        {
            float* d = data[c];
            int i = 0;
            for (; i + 4 <= n; i += 4) store4 (d + i, load4 (d + i) * vg);
            for (; i < n; ++i) d[i] *= gain;
        }
        return;
    }

    int active[4];
    int nActive = 0;
    if (lc) { active[nActive++] = 0; active[nActive++] = 1; }
    if (pk) active[nActive++] = 2;
    if (hc) active[nActive++] = 3;

    if (numCh > 1)
    {
        const Float4 vg = four (gain);
        alignas (16) Double2 tile[64];
        for (int start = 0; start < n; start += 64)
        {
            const int len = juce::jmin (64, n - start);
            float* l = data[0] + start;
            float* r = data[1] + start;
            int i = 0;
            if (level)
            {
                for (; i + 4 <= len; i += 4)
                {
                    Double2 l01, l23, r01, r23;
                    widen (load4 (l + i) * vg, l01, l23);
                    widen (load4 (r + i) * vg, r01, r23);
                    tile[i]     = zipLow  (l01, r01);
                    tile[i + 1] = zipHigh (l01, r01);
                    tile[i + 2] = zipLow  (l23, r23);
                    tile[i + 3] = zipHigh (l23, r23);
                }
                for (; i < len; ++i) tile[i] = pair ((double) (l[i] * gain), (double) (r[i] * gain));
            }
            else
            {
                for (; i + 4 <= len; i += 4)
                {
                    Double2 l01, l23, r01, r23;
                    widen (load4 (l + i), l01, l23);
                    widen (load4 (r + i), r01, r23);
                    tile[i]     = zipLow  (l01, r01);
                    tile[i + 1] = zipHigh (l01, r01);
                    tile[i + 2] = zipLow  (l23, r23);
                    tile[i + 3] = zipHigh (l23, r23);
                }
                for (; i < len; ++i) tile[i] = pair ((double) l[i], (double) r[i]);
            }
            for (int k = 0; k < nActive; ++k)
            {
                const auto idx = (size_t) active[k];
                plans[idx].processDouble2 (s1[idx], s2[idx], tile, len);
                if (k + 1 < nActive)
                    for (int j = 0; j < len; ++j) tile[j] = roundToFloat (tile[j]);
            }
            i = 0;
            for (; i + 4 <= len; i += 4)
            {
                store4 (l + i, narrow (zipLow  (tile[i], tile[i + 1]), zipLow  (tile[i + 2], tile[i + 3])));
                store4 (r + i, narrow (zipHigh (tile[i], tile[i + 1]), zipHigh (tile[i + 2], tile[i + 3])));
            }
            for (; i < len; ++i) { l[i] = (float) first (tile[i]); r[i] = (float) second (tile[i]); }
        }
        for (int k = 0; k < nActive; ++k)
        {
            const auto idx = (size_t) active[k];
            s1[idx] = pair (flushDenormal (first (s1[idx])), flushDenormal (second (s1[idx])));
            s2[idx] = pair (flushDenormal (first (s2[idx])), flushDenormal (second (s2[idx])));
        }
    }
    else
    {
        float* d = data[0];
        if (level)
        {
            const Float4 vg = four (gain);
            int i = 0;
            for (; i + 4 <= n; i += 4) store4 (d + i, load4 (d + i) * vg);
            for (; i < n; ++i) d[i] *= gain;
        }
        for (int k = 0; k < nActive; ++k)
        {
            const auto idx = (size_t) active[k];
            double z1 = first (s1[idx]), z2 = first (s2[idx]);
            plans[idx].processMono (z1, z2, d, n);
            s1[idx] = pair (z1, 0.0);
            s2[idx] = pair (z2, 0.0);
        }
    }
}

float SidechainEq::magnitudeDb (float hz, const SidechainSettings& s, double sr) noexcept
{
    st::dsp::BiquadCoeffs lc[2], b, hc;
    design (s, sr, lc, b, hc);
    double mag = st::dsp::dbToGain (s.gainDb);
    if (lowCutOn (s)) mag *= lc[0].magnitude (hz, sr) * lc[1].magnitude (hz, sr);
    if (bellOn (s)) mag *= b.magnitude (hz, sr);
    if (highCutOn (s)) mag *= hc.magnitude (hz, sr);
    return st::dsp::gainToDb ((float) mag, -120.0f);
}

} // namespace stcomp
