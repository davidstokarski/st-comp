// Music-like signals for the tests, and how loud they are (integrated, gated, as ITU-R BS.1770 has it).
#pragma once
#include <st_shell/st_shell.h>

namespace signals
{

using Stereo = std::array<std::vector<float>, 2>;
struct Signal { const char* name; bool steady; std::function<Stereo (double fs, double seconds)> make; };

inline float noteHz (int midi) { return 440.0f * std::exp2 ((float) (midi - 69) / 12.0f); }

/** What an instrument plays, added to `out` at a time. */
struct Player
{
    double fs;
    juce::Random r { 11 };
    void add (Stereo& out, double at, double length, float pan, const std::function<float (double)>& sound)
    {
        const int from = (int) (at * fs), n = juce::jmin ((int) (length * fs), (int) out[0].size() - from);
        for (int i = 0; i < n; ++i)
        {
            const float x = sound (i / fs);
            out[0][(size_t) (from + i)] += x * (1.0f - pan);
            out[1][(size_t) (from + i)] += x * pan;
        }
    }
    float white() { return r.nextFloat() * 2.0f - 1.0f; }

    void drums (Stereo& out, double seconds, float level)
    {
        const double beat = 0.5;
        for (double t = 0.0; t < seconds; t += beat)
        {
            const int n = (int) std::lround (t / beat);
            if (n % 2 == 0) add (out, t, 0.35, 0.5f, [level] (double s) { return 1.6f * level * (float) (std::exp (-s * 11.0) * std::sin (6.2832 * (52.0 * s + 9.0 * (1.0 - std::exp (-s * 30.0))))); });
            else            add (out, t, 0.25, 0.5f, [this, level] (double s) { return level * (float) (std::exp (-s * 18.0) * (0.9 * white() + 0.6 * std::sin (6.2832 * 190.0 * s))); });
            for (int h = 0; h < 2; ++h) add (out, t + 0.25 * h, 0.08, 0.35f, [this, level, h] (double s) { return (h == 0 ? 0.25f : 0.4f) * level * (float) std::exp (-s * 60.0) * white(); });
        }
    }
    void bass (Stereo& out, double seconds, float level)
    {
        const int notes[] = { 33, 33, 36, 31, 33, 40, 38, 36 };
        for (int i = 0; 0.25 * i < seconds; ++i)
        {
            const double hz = noteHz (notes[i % 8]);
            const float strength = level * (i % 4 == 0 ? 1.0f : 0.6f);
            add (out, 0.25 * i, 0.24, 0.5f, [hz, strength] (double s) { float x = 0.0f; for (int k = 1; k < 6; ++k) x += (float) (std::sin (6.2832 * hz * k * s) / k); return strength * x * (float) (std::exp (-s * 5.0) * juce::jmin (1.0, s * 200.0)); });
        }
    }
    void chords (Stereo& out, double seconds, float level)
    {
        const int roots[] = { 57, 53, 60, 55 };
        for (int i = 0; 2.0 * i < seconds; ++i)
            for (int note : { 0, 4, 7, 12 })
            {
                const double hz = noteHz (roots[i % 4] + note);
                add (out, 2.0 * i, 2.0, 0.3f + 0.04f * (float) note, [hz, level] (double s) { float x = 0.0f; for (int k = 1; k < 8; ++k) x += (float) (std::sin (6.2832 * hz * k * s + k) / (k * k)); return 0.4f * level * x * (float) juce::jmin (1.0, s * 20.0, (2.0 - s) * 20.0); });
            }
    }
    /** Words of a few syllables with pauses between them. */
    void voice (Stereo& out, double seconds, float level)
    {
        for (double t = 0.0; t < seconds;)
        {
            const double length = 0.12 + 0.25 * r.nextDouble(), hz = 130.0 * std::exp2 (r.nextDouble() * 0.8), formant = 500.0 + 1200.0 * r.nextDouble();
            const float strength = level * std::exp2 (-1.6f * r.nextFloat());
            add (out, t, length, 0.5f, [=] (double s)
            {
                float x = 0.0f;
                for (int k = 1; k < 24; ++k)
                {
                    const double f = hz * k, d = (f - formant) / 300.0, e = (f - 2600.0) / 500.0;
                    x += (float) ((1.0 / k + 0.8 * std::exp (-d * d) + 0.3 * std::exp (-e * e)) * std::sin (6.2832 * f * s * (1.0 + 0.002 * std::sin (30.0 * s)) + k * k));
                }
                return 0.35f * strength * x * (float) std::sin (3.1416 * s / length);
            });
            if (r.nextInt (3) == 0) add (out, t + length, 0.07, 0.5f, [this, strength] (double) { return 0.15f * strength * white(); });     // a consonant
            t += length + (r.nextInt (6) == 0 ? 0.5 + 0.6 * r.nextDouble() : 0.04);
        }
    }
    void guitar (Stereo& out, double seconds, float level)
    {
        const int notes[] = { 52, 59, 64, 67, 71, 67, 64, 59 };
        for (int i = 0; 0.25 * i < seconds; ++i)
        {
            const double hz = noteHz (notes[i % 8]);
            const float strength = level * (i % 8 == 0 ? 1.0f : 0.45f + 0.3f * r.nextFloat());
            add (out, 0.25 * i, 1.2, 0.35f + 0.3f * (float) (i % 2), [hz, strength] (double s) { float x = 0.0f; for (int k = 1; k < 12; ++k) x += (float) (std::exp (-s * (2.0 + k)) * std::sin (6.2832 * hz * k * s) / k); return 0.6f * strength * x * (float) juce::jmin (1.0, s * 800.0); });
        }
    }
};

inline Stereo empty (double fs, double seconds) { const std::vector<float> c ((size_t) (fs * seconds)); return { c, c }; }

/** Highest peak at `peak`. */
inline Stereo peaksAt (Stereo s, float peak)
{
    float m = 1.0e-9f;
    for (auto& c : s) for (float x : c) m = juce::jmax (m, std::abs (x));
    for (auto& c : s) for (auto& x : c) x *= peak / m;
    return s;
}

inline const std::vector<Signal>& all()
{
    static const std::vector<Signal> list
    {
        { "pink noise", true, [] (double fs, double seconds)
            {
                auto out = empty (fs, seconds);
                juce::Random r (5);
                for (auto& c : out)
                {
                    float b[3] {};
                    for (auto& x : c)
                    {
                        const float w = r.nextFloat() * 2.0f - 1.0f;
                        b[0] = 0.99765f * b[0] + w * 0.0990460f;
                        b[1] = 0.96300f * b[1] + w * 0.2965164f;
                        b[2] = 0.57000f * b[2] + w * 1.0526913f;
                        x = b[0] + b[1] + b[2] + w * 0.1848f;
                    }
                }
                return peaksAt (out, 0.5f);
            } },
        { "drums", true, [] (double fs, double seconds) { auto out = empty (fs, seconds); Player { fs }.drums (out, seconds, 0.5f); return peaksAt (out, 0.89f); } },
        { "bass", true, [] (double fs, double seconds) { auto out = empty (fs, seconds); Player { fs }.bass (out, seconds, 0.5f); return peaksAt (out, 0.5f); } },
        { "voice", true, [] (double fs, double seconds) { auto out = empty (fs, seconds); Player { fs }.voice (out, seconds, 0.5f); return peaksAt (out, 0.6f); } },
        { "guitar", true, [] (double fs, double seconds) { auto out = empty (fs, seconds); Player { fs }.guitar (out, seconds, 0.5f); return peaksAt (out, 0.5f); } },
        { "chords", true, [] (double fs, double seconds) { auto out = empty (fs, seconds); Player { fs }.chords (out, seconds, 0.5f); return peaksAt (out, 0.4f); } },
        { "mix", true, [] (double fs, double seconds)
            {
                auto out = empty (fs, seconds);
                Player p { fs };
                p.drums (out, seconds, 0.5f);
                p.bass (out, seconds, 0.35f);
                p.chords (out, seconds, 0.2f);
                p.voice (out, seconds, 0.4f);
                return peaksAt (out, 0.89f);
            } },
        { "quiet mix", true, [] (double fs, double seconds)
            {
                auto out = empty (fs, seconds);
                Player p { fs };
                p.drums (out, seconds, 0.5f);
                p.chords (out, seconds, 0.4f);
                return peaksAt (out, 0.1f);
            } },
        { "verse, chorus", false, [] (double fs, double seconds)        // the second half 9 dB louder
            {
                auto verse = empty (fs, seconds), chorus = verse;
                Player p { fs };
                p.voice (verse, seconds, 0.4f);
                p.guitar (verse, seconds, 0.3f);
                p.drums (chorus, seconds, 0.5f);
                p.bass (chorus, seconds, 0.4f);
                p.chords (chorus, seconds, 0.3f);
                p.voice (chorus, seconds, 0.4f);
                verse = peaksAt (verse, 0.25f);
                chorus = peaksAt (chorus, 0.89f);
                for (size_t c = 0; c < 2; ++c) std::copy (chorus[c].begin() + (long) chorus[c].size() / 2, chorus[c].end(), verse[c].begin() + (long) verse[c].size() / 2);
                return verse;
            } },
    };
    return list;
}

/** Integrated loudness of a piece in LUFS: blocks of 400 ms, gated at -70 LUFS and 10 LU below the rest. */
inline double loudness (const Stereo& s, int from, int to, double fs)
{
    from = juce::jmax (0, from);
    std::array<std::vector<double>, 2> power;
    for (size_t c = 0; c < 2; ++c)
    {
        // the filters in their usual form, at this rate (independent of st::dsp::LoudnessMatch)
        double b[2][3], a[2][2];
        {
            const double k = std::tan (juce::MathConstants<double>::pi * 1681.974450955533 / fs), q = 0.7071752369554196, vh = std::pow (10.0, 3.999843853973347 / 20.0), vb = std::pow (vh, 0.4996667741545416), n = 1.0 + k / q + k * k;
            b[0][0] = (vh + vb * k / q + k * k) / n; b[0][1] = 2.0 * (k * k - vh) / n; b[0][2] = (vh - vb * k / q + k * k) / n; a[0][0] = 2.0 * (k * k - 1.0) / n; a[0][1] = (1.0 - k / q + k * k) / n;
        }
        {
            const double k = std::tan (juce::MathConstants<double>::pi * 38.13547087602444 / fs), q = 0.5003270373238773, n = 1.0 + k / q + k * k;
            b[1][0] = 1.0; b[1][1] = -2.0; b[1][2] = 1.0; a[1][0] = 2.0 * (k * k - 1.0) / n; a[1][1] = (1.0 - k / q + k * k) / n;
        }
        double z[2][2] {};
        for (int i = juce::jmax (0, from - (int) fs / 2); i < to; ++i)
        {
            double x = s[c][(size_t) i];
            for (int f = 0; f < 2; ++f)
            {
                const double y = b[f][0] * x + z[f][0];
                z[f][0] = b[f][1] * x - a[f][0] * y + z[f][1];
                z[f][1] = b[f][2] * x - a[f][1] * y;
                x = y;
            }
            if (i >= from) power[c].push_back (x * x);
        }
    }
    const size_t block = (size_t) (0.4 * fs), hop = block / 4;
    std::vector<double> blocks;
    for (size_t at = 0; at + block <= power[0].size(); at += hop)
    {
        double sum = 0.0;
        for (auto& p : power) for (size_t i = at; i < at + block; ++i) sum += p[i];
        blocks.push_back (sum / (double) block);
    }
    auto meanAbove = [&blocks] (double floor) { double sum = 0.0; int n = 0; for (double b : blocks) if (b > floor) { sum += b; ++n; } return n > 0 ? sum / n : 1.0e-12; };
    const double first = meanAbove (std::pow (10.0, (-70.0 + 0.691) / 10.0));
    return 10.0 * std::log10 (meanAbove (juce::jmax (std::pow (10.0, (-70.0 + 0.691) / 10.0), 0.1 * first))) - 0.691;
}

} // namespace signals
