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

CharacterStage::DriveLevels CharacterStage::levelsFor (Character ch, float drive01) noexcept
{
    DriveLevels l;
    l.in = st::dsp::dbToGain (drive01 * 24.0f);
    l.out = Colour::levelAfter (kindOf (ch), l.in);
    l.wet = juce::jmin (1.0f, drive01 * 6.0f);
    return l;
}

float CharacterStage::expectedGainDb (int character, float drive01, float levelDb) noexcept
{
    const auto ch = (Character) character;
    if (ch == Character::clean || drive01 <= 0.0005f) return 0.0f;
    const auto l = levelsFor (ch, drive01);
    // music is spread about like noise: a few points of that, both ways, because the curves aren't even
    constexpr float at[] = { 0.5f, 1.2f, 2.1f }, often[] = { 0.55f, 0.35f, 0.1f };
    const float rms = st::dsp::dbToGain (levelDb);
    float before = 0.0f, after = 0.0f, mean = 0.0f;
    for (int i = 0; i < 3; ++i)
        for (float sign : { -1.0f, 1.0f })
        {
            const float x = sign * at[i] * rms, y = x + l.wet * (l.out * Colour::shape (kindOf (ch), l.in * x) - x);
            before += often[i] * x * x;
            after += often[i] * y * y;
            mean += 0.5f * often[i] * y;
        }
    return st::dsp::powerToDb (juce::jmax (1.0e-12f, after - mean * mean) / juce::jmax (1.0e-12f, before));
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
    drive.prepare (fs, 20.0);
    reset();
}

void CharacterStage::reset() noexcept
{
    styleHarmonics = Harmonics::none;   // both start at rest when they are next needed
    driveRuns = false;
    fresh = true;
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
    if (fresh || (int) ch != lastCharacter) drive.setCurrentAndTarget (drive01);
    else                                    drive.setTarget (drive01);
    fresh = false;
    const bool driveMoves = drive.isSmoothing();
    const bool driving = ch != Character::clean && (driveMoves || drive01 > 0.0005f);
    const bool colouring = harmonics != Harmonics::none && (colourFrom > 1.0e-5f || colourTo > 1.0e-5f);

    auto from = driven;
    if (driving)
    {
        if (! driveRuns || (int) ch != lastCharacter)
        {
            for (auto& c : driveColour) c.reset (kindOf (ch));
            tapeLp.reset();
            brightPre.reset();
            brightPost.reset();
        }
        const float atStart = driveMoves ? drive.getCurrent() : drive01, atEnd = driveMoves ? drive.skip (n) : drive01;
        if (! juce::exactlyEqual (atStart, lastDrive) || (int) ch != lastCharacter) driven = levelsFor (ch, atStart);
        from = driven;
        if (driveMoves) driven = levelsFor (ch, atEnd);
        drive01 = lastDrive = atEnd;
        if (ch == Character::tape)
        {
            const float hz = (float) juce::jmin (fs * 0.45, 20000.0 - 7000.0 * (double) drive01);
            if (std::abs (hz - lastTapeHz) > 1.0f) { tapeLp.setCutoff (hz); lastTapeHz = hz; }
        }
    }
    driveRuns = driving;
    lastCharacter = (int) ch;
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
                const float first = colourFrom + step * (float) start;
                for (int i = 0; i < len; ++i) x[i] += (first + step * (float) i) * (y[c][i] - x[i]);
            }

        // 2. character drive
        if (driving)
        {
            for (int c = 0; c < numCh; ++c) std::copy_n (data[c] + start, len, y[c]);
            if (ch == Character::bright) filter (brightPre, y, len);
            auto level = [&] (float* x, float DriveLevels::* which) noexcept
            {
                const float a = from.*which, rise = driveMoves ? (driven.*which - a) / (float) n : 0.0f;
                if (rise == 0.0f) for (int i = 0; i < len; ++i) x[i] *= a;
                else              for (int i = 0; i < len; ++i) x[i] *= a + rise * (float) (start + i);
            };
            for (int c = 0; c < numCh; ++c)
            {
                level (y[c], &DriveLevels::in);
                driveColour[(size_t) c].process (kindOf (ch), y[c], len);
                level (y[c], &DriveLevels::out);
            }
            if (ch == Character::bright)    filter (brightPost, y, len);
            else if (ch == Character::tape) filter (tapeLp, y, len);
            for (int c = 0; c < numCh; ++c)
            {
                float* x = data[c] + start;
                const float rise = driveMoves ? (driven.wet - from.wet) / (float) n : 0.0f;
                if (rise == 0.0f) for (int i = 0; i < len; ++i) x[i] += from.wet * (y[c][i] - x[i]);
                else              for (int i = 0; i < len; ++i) x[i] += (from.wet + rise * (float) (start + i)) * (y[c][i] - x[i]);
            }
        }
    }

    filter (dc, data, n);
}

} // namespace stcomp
