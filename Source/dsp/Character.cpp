#include "Character.h"

namespace stcomp
{

namespace
{
    using Kind = st::dsp::analog::Colour::Kind;
    constexpr Kind kindOf (Character c) noexcept
    {
        switch (c)
        {
            case Character::tube:        return Kind::tube;
            case Character::diode:       return Kind::diode;
            case Character::tape:        return Kind::tape;
            case Character::transformer: return Kind::transformer;
            case Character::clean:
            case Character::bright:
            default:                     return Kind::soft;
        }
    }
    constexpr Kind kindOf (Harmonics h) noexcept { return h == Harmonics::even ? Kind::tube : h == Harmonics::diode ? Kind::diode : Kind::soft; }
}

float CharacterStage::shape (int character, float x) noexcept
{
    const auto c = (Character) character;
    return c == Character::clean ? x : Colour::shape (kindOf (c), x);
}

float CharacterStage::harmonicShape (Harmonics h, float x) noexcept
{
    return h == Harmonics::none ? x : Colour::shape (kindOf (h), x);
}

void CharacterStage::prepare (double sampleRate, int numChannels)
{
    fs = sampleRate > 0.0 ? sampleRate : 48000.0;
    for (auto* set : { &styleColour, &driveColour }) for (auto& c : *set) c.prepare (fs);
    tapeLp.setType (st::dsp::OnePoleType::lowPass);
    tapeLp.prepare (fs, numChannels);
    tapeLp.setCutoff (juce::jmin (20000.0, fs * 0.45));
    lastTapeHz = -1.0f;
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
    styleHarmonics = Harmonics::none;   // both start at rest when they are next needed
    driveRuns = false;
    tapeLp.reset();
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

    if (driving)
    {
        if (! driveRuns || (int) ch != lastCharacter)
        {
            for (auto& c : driveColour) c.reset (kindOf (ch));
            tapeLp.reset();
            brightPre.reset();
            brightPost.reset();
        }
        if (! juce::exactlyEqual (drive01, lastDrive) || (int) ch != lastCharacter)
        {
            lastDrive = drive01;
            lastCharacter = (int) ch;
            cachedG = dbToGain (drive01 * 24.0f);
            cachedNorm = Colour::levelAfter (kindOf (ch), cachedG);
            cachedWet = juce::jmin (1.0f, drive01 * 6.0f);
        }
        if (ch == Character::tape)
        {
            const float hz = (float) juce::jmin (fs * 0.45, 20000.0 - 7000.0 * (double) drive01);
            if (std::abs (hz - lastTapeHz) > 1.0f) { tapeLp.setCutoff (hz); lastTapeHz = hz; }
        }
    }
    driveRuns = driving;
    if (colouring && styleHarmonics != harmonics)
        for (auto& c : styleColour) c.reset (kindOf (harmonics));
    styleHarmonics = colouring ? harmonics : Harmonics::none;
    if (! driving && ! colouring) return;

    auto filter = [numCh] (auto& f, float* const* x, int len) noexcept
    {
        if (numCh > 1) f.process (x[0], x[1], len);
        else           f.process (x[0], len, 0);
    };

    const float step = n > 1 ? (colourTo - colourFrom) / (float) n : 0.0f;
    alignas (16) float work[2][kPiece];
    float* y[2] = { work[0], work[1] };
    for (int start = 0; start < n; start += kPiece)
    {
        const int len = juce::jmin (kPiece, n - start);

        // 1. style colour
        if (colouring)
            for (int c = 0; c < numCh; ++c)
            {
                float* x = data[c] + start;
                std::copy_n (x, len, y[c]);
                styleColour[(size_t) c].process (kindOf (harmonics), y[c], len);
                const float from = colourFrom + step * (float) start;
                for (int i = 0; i < len; ++i) x[i] += (from + step * (float) i) * (y[c][i] - x[i]);
            }

        // 2. character drive
        if (driving)
        {
            for (int c = 0; c < numCh; ++c) std::copy_n (data[c] + start, len, y[c]);
            if (ch == Character::bright) filter (brightPre, y, len);
            for (int c = 0; c < numCh; ++c)
            {
                for (int i = 0; i < len; ++i) y[c][i] *= cachedG;
                driveColour[(size_t) c].process (kindOf (ch), y[c], len);
                for (int i = 0; i < len; ++i) y[c][i] *= cachedNorm;
            }
            if (ch == Character::bright)    filter (brightPost, y, len);
            else if (ch == Character::tape) filter (tapeLp, y, len);
            for (int c = 0; c < numCh; ++c)
            {
                float* x = data[c] + start;
                for (int i = 0; i < len; ++i) x[i] += cachedWet * (y[c][i] - x[i]);
            }
        }
    }

    filter (dc, data, n);
}

} // namespace stcomp
