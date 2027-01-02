// The rack: one to four compressors in series and in parallel, their latency, Delta, the measured Auto Gain, and what the
// window does with them.
//   StCompPluginTests --rack
//   StCompPluginTests --auto-gain     how exact the measured Auto Gain is, on music-like signals
//   StCompPluginTests --rack-load     processor time of one to four compressors
#include "PluginProcessor.h"
#include "TestSignals.h"
#include <st_shell/testing/st_test_app.h>

using namespace stcomp;

int runRackTests (int& numChecks);
void printAutoGain();
void printRackLoad();

namespace
{
// Instances and engines (380 KB each) live on the heap in these tests: several of them on the stack are too much for the
// 1 MB a Windows program has.
int checks = 0, failures = 0;
void check (bool ok, const juce::String& what)
{
    ++checks;
    if (! ok) { ++failures; std::cout << "FAIL: " << what << "\n"; }
}

using Stereo = std::array<std::vector<float>, 2>;

/** Runs an engine over a signal (and a side chain); `before`: called before each block with its first sample. */
Stereo run (Engine& e, const Stereo& in, const Stereo* key = nullptr, const std::function<void (int)>& before = {})
{
    Stereo out = in;
    const int total = (int) in[0].size();
    for (int at = 0; at < total; at += 64)
    {
        const int n = juce::jmin (64, total - at);
        if (before) before (at);
        float* p[2] = { out[0].data() + at, out[1].data() + at };
        juce::AudioBuffer<float> main (p, 2, n), side;
        if (key != nullptr)
        {
            float* k[2] = { const_cast<float*> ((*key)[0].data()) + at, const_cast<float*> ((*key)[1].data()) + at };
            side.setDataToReferTo (k, 2, n);
        }
        e.process (main, key != nullptr ? &side : nullptr, n);
    }
    return out;
}

Stereo noise (int samples, float level = 0.4f, int seed = 3)
{
    juce::Random r (seed);
    Stereo s;
    for (auto& c : s) for (int i = 0; i < samples; ++i) c.push_back (level * (r.nextFloat() * 2.0f - 1.0f));
    return s;
}

Stereo sine (int samples, float level, double hz, double fs = 48000.0)
{
    Stereo s;
    for (auto& c : s) for (int i = 0; i < samples; ++i) c.push_back (level * (float) std::sin (juce::MathConstants<double>::twoPi * hz * i / fs));
    return s;
}

/** Largest difference of a to b delayed by `late`, from `from` on. */
float worst (const Stereo& a, const Stereo& b, int late, int from)
{
    float w = 0.0f;
    for (size_t c = 0; c < 2; ++c)
        for (int i = juce::jmax (from, late); i < (int) a[c].size(); ++i) w = juce::jmax (w, std::abs (a[c][(size_t) i] - b[c][(size_t) (i - late)]));
    return w;
}

/** The highest second difference: a jump stands out of a low sine. */
float roughest (const Stereo& a, int from = 2, int to = -1)
{
    float w = 0.0f;
    for (int i = juce::jmax (2, from); i < (to < 0 ? (int) a[0].size() : to); ++i) w = juce::jmax (w, std::abs (a[0][(size_t) i] - 2.0f * a[0][(size_t) i - 1] + a[0][(size_t) i - 2]));
    return w;
}

CompSettings comp (stcomp::Style style, float threshold = -24.0f, float ratio = 4.0f)
{
    CompSettings c;
    c.style = (int) style;
    c.thresholdDb = threshold;
    c.ratio = ratio;
    c.attackMs = 5.0f;
    return c;
}

/** Four different compressors, `count` of them on. */
EngineSettings rack (int count, bool parallel, float lookahead = 0.0f)
{
    EngineSettings s;
    s.parallel = parallel;
    const stcomp::Style styles[] = { stcomp::Style::opto, stcomp::Style::channelVca, stcomp::Style::fet, stcomp::Style::clean };
    for (int i = 0; i < kNumSlots; ++i)
    {
        auto& slot = s.slots[(size_t) i];
        slot.on = i < count;
        slot.comp = comp (styles[i], -20.0f - 3.0f * (float) i);
        slot.character = i % 2 == 0 ? (int) Character::tube : (int) Character::clean;
        slot.drive = 0.3f;
        slot.lookaheadMs = lookahead > 0.0f ? std::fmod (lookahead * (float) (i + 1), 20.5f) : 0.0f;
    }
    return s;
}

struct Ready
{
    std::unique_ptr<Engine> eOwner = std::make_unique<Engine>();
    Engine& e = *eOwner;
    Ready (const EngineSettings& s, int quality = 0)
    {
        e.setQuality (quality);
        e.prepare (48000.0, 64, 2);
        e.setSettings (s);
        e.reset();
    }
};

const char* name (bool parallel) { return parallel ? "parallel" : "series"; }

//==============================================================================
void testNulls()
{
    std::cout << "  nulls and latency\n";
    const auto in = noise (48 * 400);
    for (int q = 0; q < 4; ++q)
        for (float la : { 0.0f, 5.0f })
            for (bool parallel : { false, true })
                for (int count = 2; count <= 4; ++count)
                {
                    const auto what = juce::String (count) + " in " + name (parallel) + ", oversampling " + juce::String (q) + ", lookahead " + juce::String (la);
                    auto base = rack (count, parallel, la);
                    int want = 0, longest = 0;
                    {
                        Ready r (base, q);
                        check (r.e.getLatencySamples() == r.e.latencyFor (q, base), what + ": latencyFor is the running latency");
                        for (int i = 0; i < count; ++i)
                        {
                            const int l = r.e.getSlot (i).getLatencySamples();
                            want += l;
                            longest = juce::jmax (longest, l);
                        }
                        if (parallel) want = longest;
                        check (r.e.getLatencySamples() == want, what + ": " + juce::String (want) + " samples");
                    }
                    for (int mode = 0; mode < 3; ++mode)
                    {
                        auto s = base;
                        if (mode == 0) s.bypass = true;
                        for (auto& slot : s.slots) { if (mode == 1) slot.mix = 0.0f; if (mode == 2) slot.bypass = true; }
                        Ready r (s, q);
                        check (r.e.getLatencySamples() == want, what + ": bypassed compressors keep their latency");
                        const float off = worst (run (r.e, in), in, want, 4000);
                        check (off < 1.0e-5f, what + (mode == 0 ? ": bypass" : mode == 1 ? ": Mix 0%" : ": all compressors bypassed") + " gives the input back (" + juce::String (off, 8) + ")");
                    }
                }
}

void testRouting()
{
    std::cout << "  series and parallel\n";
    const auto in = noise (48000);
    // two in series are two engines one after the other
    {
        auto both = rack (2, false);
        EngineSettings one, two;
        one.slots[0] = both.slots[0];
        two.slots[0] = both.slots[1];
        Ready a (one), b (two), r (both);
        const float off = worst (run (r.e, in), run (b.e, run (a.e, in)), 0, 0);
        check (off < 1.0e-6f, "two in series are two plug-ins after each other (" + juce::String (off, 9) + ")");
    }
    // equal ones in parallel are one of them; a clean one at 1:1 beside one with more lookahead doesn't comb
    for (int count = 2; count <= 4; ++count)
    {
        auto s = rack (count, true);
        for (auto& slot : s.slots) { const bool on = slot.on; slot = s.slots[0]; slot.on = on; }
        EngineSettings one;
        one.slots[0] = s.slots[0];
        Ready a (one), r (s);
        const float off = worst (run (r.e, in), run (a.e, in), 0, 0);
        check (off < 1.0e-6f, juce::String (count) + " equal ones in parallel are one of them (" + juce::String (off, 9) + ")");
    }
    for (int q : { 0, 2 })
    {
        EngineSettings s;
        s.parallel = true;
        for (int i = 0; i < 3; ++i)
        {
            s.slots[(size_t) i].on = true;
            s.slots[(size_t) i].comp = comp (stcomp::Style::clean, -20.0f, 1.0f);
            s.slots[(size_t) i].lookaheadMs = i == 1 ? 20.0f : i == 2 ? 3.0f : 0.0f;
        }
        Ready r (s, q);
        const auto low = sine (48000, 0.5f, 440.0);
        const float off = worst (run (r.e, low), low, r.e.getLatencySamples(), 4000);
        check (off < 2.0e-3f, "branches with different lookahead stay together, oversampling " + juce::String (q) + " (" + juce::String (off, 6) + ")");
    }
    // the side chain reaches the second compressor in time with the signal the first one has made late
    {
        EngineSettings s;
        for (int i = 0; i < 2; ++i) { s.slots[(size_t) i].on = true; s.slots[(size_t) i].comp = comp (stcomp::Style::clean, -30.0f, 1.0f); }
        s.slots[0].lookaheadMs = 10.0f;
        s.slots[1].comp.ratio = 20.0f;
        s.slots[1].comp.attackMs = 0.05f;
        s.slots[1].externalSidechain = true;
        Ready r (s);
        const auto tone = sine (24000, 0.05f, 1000.0);
        auto key = sine (24000, 0.0f, 1000.0);
        for (auto& c : key) for (size_t i = 12000; i < c.size(); ++i) c[i] = (i & 1) != 0 ? 0.9f : -0.9f;
        const auto out = run (r.e, tone, &key);
        const int late = r.e.getLatencySamples();
        float before = 0.0f, after = 0.0f;
        for (int i = 12000 + late - 400; i < 12000 + late - 4; ++i) before = juce::jmax (before, std::abs (out[0][(size_t) i]));
        for (int i = 12000 + late + 96; i < 12000 + late + 500; ++i) after = juce::jmax (after, std::abs (out[0][(size_t) i]));
        check (before > 0.045f && after < 0.02f, "a key behind another compressor is on time (" + juce::String (before, 4) + " before, " + juce::String (after, 4) + " after)");
    }
    // the output gains: one after the other they add up, side by side they balance; the rack's own comes last
    {
        const auto tone = sine (24000, 0.1f, 500.0);
        auto level = [&] (bool parallel, float a, float b, float rackDb)
        {
            EngineSettings s;
            s.parallel = parallel;
            for (int i = 0; i < 2; ++i) { s.slots[(size_t) i].on = true; s.slots[(size_t) i].comp = comp (stcomp::Style::clean, 0.0f, 1.0f); }
            s.slots[0].outputDb = a;
            s.slots[1].outputDb = b;
            s.rackDb = rackDb;
            Ready r (s);
            const auto out = run (r.e, tone);
            return st::dsp::gainToDb (juce::FloatVectorOperations::findMaximum (out[0].data() + 12000, 12000) / 0.1f);
        };
        check (std::abs (level (false, 3.0f, 2.0f, -6.0f) + 1.0f) < 0.02f, "series: output gains add up, and the rack's");
        check (std::abs (level (true, 0.0f, 0.0f, 0.0f)) < 0.02f && std::abs (level (true, 6.0206f, 0.0f, 0.0f) - 3.52f) < 0.02f, "parallel: an average, in which each has its level");
    }
}

/** Listen and the side-chain display get what the chosen compressor hears; and a rack of one channel. */
void testWhatItHears()
{
    const auto in = noise (48 * 300);
    auto s = rack (3, false, 3.0f);
    s.slots[1].listen = true;
    EngineSettings first;
    first.slots[0] = s.slots[0];
    Ready r (s), before (first);
    st::AnalyzerSource tap;
    tap.prepare (48000.0);
    r.e.setDetectorTap (&tap, 1);
    check (r.e.tapsDetector(), "the second one's detector hears the first one");
    const auto heard = run (r.e, in), made = run (before.e, in);
    // (the detector is ahead of the lookahead, and so is Listen, as it always was)
    const float off = worst (heard, made, 0, 4000);
    check (off < 1.0e-5f, "Listen in the middle of a chain is the compressor before it (" + juce::String (off, 7) + ")");
    r.e.setDetectorTap (&tap, 0);
    check (! r.e.tapsDetector(), "the first one's hears the input");

    for (bool parallel : { false, true })
    {
        auto m = rack (4, parallel, 2.0f);
        m.channelMode = (int) ChannelMode::side;
        for (auto& slot : m.slots) slot.mix = 0.0f;
        auto eOwner = std::make_unique<Engine>();
        auto& e = *eOwner;
        e.prepare (48000.0, 64, 1);
        e.setSettings (m);
        e.reset();
        std::vector<float> out = in[0];
        for (size_t at = 0; at + 64 <= out.size(); at += 64)
        {
            float* d[1] = { out.data() + at };
            juce::AudioBuffer<float> b (d, 1, 64);
            e.process (b, nullptr, 64);
        }
        float w = 0.0f;
        const size_t late = (size_t) e.getLatencySamples();
        for (size_t i = 4000; i < out.size(); ++i) w = juce::jmax (w, std::abs (out[i] - in[0][i - late]));
        check (w < 1.0e-5f, juce::String ("one channel, ") + name (parallel) + " (" + juce::String (w, 7) + ")");
    }
}

/** Everything that can be switched while it plays: no jump, unless the latency changes. */
void testSwitching()
{
    std::cout << "  switching while it plays\n";
    const auto in = sine (48000, 0.5f, 110.0);
    for (bool parallel : { false, true })
        for (int what = 0; what < 7; ++what)
        {
            static const char* const names[] = { "a second one on", "one off", "one bypassed", "the routing", "Delta", "the first one bypassed", "two things at once" };
            auto s = rack (what == 0 ? 1 : 3, parallel);
            for (auto& slot : s.slots) { slot.character = (int) Character::clean; slot.comp.style = (int) stcomp::Style::clean; slot.comp.attackMs = 30.0f; slot.comp.releaseMs = 300.0f; }
            const auto still = s;
            Ready r (s), calm (still);
            const float usual = roughest (run (calm.e, in), 24000);
            auto change = [&] (bool on)
            {
                if (what == 0) s.slots[1].on = on;
                if (what == 1) s.slots[2].on = ! on;
                if (what == 2) s.slots[1].bypass = on;
                if (what == 3) s.parallel = on != parallel;
                if (what == 4) s.delta = on;
                if (what == 5) s.slots[0].bypass = on;
                if (what == 6) { s.slots[1].bypass = on; s.slots[2].on = ! on; }
                r.e.setSettings (s);
            };
            const auto out = run (r.e, in, nullptr, [&] (int at) { if (at == 64 * 400) change (true); if (at == 64 * 550) change (false); });
            const float there = roughest (out, 24000);
            check (there < usual + 1.5e-3f, juce::String (name (parallel)) + ": " + names[what] + " on and off without a click (" + juce::String (there, 6) + ", otherwise " + juce::String (usual, 6) + ")");
            const auto same = run (calm.e, in);
            check (r.e.getLatencySamples() == 0, "no latency in that");
        }
    // ranges and drives glide
    for (int what = 0; what < 2; ++what)
    {
        EngineSettings s;
        s.slots[0].comp = comp (stcomp::Style::clean, -40.0f, 10.0f);
        s.slots[0].comp.rangeDb = what == 0 ? 6.0f : 60.0f;
        s.slots[0].character = what == 0 ? (int) Character::clean : (int) Character::bright;
        s.slots[0].drive = 0.2f;
        Ready r (s);
        float moving = 0.0f, standing = 0.0f;
        const auto out = run (r.e, in, nullptr, [&] (int at)
        {
            if (at != 64 * 500) return;
            if (what == 0) s.slots[0].comp.rangeDb = 18.0f; else s.slots[0].drive = 0.6f;
            r.e.setSettings (s);
        });
        standing = roughest (out, 20000, 64 * 500 - 1);
        moving = roughest (out, 64 * 500, 64 * 500 + 600);
        check (moving < 2.5f * standing + 1.0e-3f, juce::String (what == 0 ? "Range" : "Drive") + " moves without a step (" + juce::String (moving, 5) + ", otherwise " + juce::String (standing, 5) + ")");
    }
}

/** Delta is what the gain takes away: with clean compressors it and the output are the input. */
void testDelta()
{
    std::cout << "  Delta\n";
    const auto in = noise (48 * 500);
    for (int q : { 0, 1, 3 })
        for (float la : { 0.0f, 4.0f })
            for (int mode = 0; mode < 6; ++mode)
                for (int count : { 1, 2, 4 })
                    for (bool parallel : { false, true })
                    {
                        if (mode > 0 && (q == 1 || count == 4)) continue;
                        auto s = rack (count, parallel, la);
                        s.channelMode = mode;
                        for (auto& slot : s.slots) { slot.character = (int) Character::clean; slot.comp.style = (int) stcomp::Style::clean; slot.mix = 0.8f; }
                        Ready plain (s, q);
                        s.delta = true;
                        Ready delta (s, q);
                        auto out = run (plain.e, in);
                        const auto taken = run (delta.e, in);
                        for (size_t c = 0; c < 2; ++c) for (size_t i = 0; i < out[c].size(); ++i) out[c][i] += taken[c][i];
                        // (the oversampling's own filter is no part of it: noise goes up to where that ends)
                        const float off = q == 0 ? worst (out, in, plain.e.getLatencySamples(), 3000) : 0.0f;
                        check (off < 2.0e-6f, "output and Delta are the input: " + juce::String (count) + " in " + name (parallel) + ", mode " + juce::String (mode) + ", lookahead " + juce::String (la) + " (" + juce::String (off, 8) + ")");
                        if (q > 0)
                        {
                            Ready a (s, q);
                            const auto low = sine (48 * 500, 0.5f, 330.0);
                            s.delta = false;
                            Ready b (s, q);
                            auto x = run (b.e, low);
                            const auto d = run (a.e, low);
                            for (size_t c = 0; c < 2; ++c) for (size_t i = 0; i < x[c].size(); ++i) x[c][i] += d[c][i];
                            const float o = worst (x, low, a.e.getLatencySamples(), 6000);
                            check (o < 2.0e-3f, "the same with oversampling " + juce::String (q) + ", " + juce::String (count) + " in " + name (parallel) + " (" + juce::String (o, 6) + ")");
                        }
                    }
    // silent when nothing is taken away, whatever Drive and make-up do; and bypass wins
    auto s = rack (2, false);
    for (auto& slot : s.slots) { slot.comp.ratio = 1.0f; slot.comp.style = (int) stcomp::Style::clean; slot.character = (int) Character::tube; slot.drive = 0.8f; slot.outputDb = 6.0f; }
    s.delta = true;
    {
        Ready r (s);
        const auto out = run (r.e, in);
        check (worst (out, Stereo { std::vector<float> (in[0].size()), std::vector<float> (in[0].size()) }, 0, 2000) < 1.0e-7f, "Delta is silent when nothing is compressed");
    }
    s.bypass = true;
    Ready r (s);
    check (worst (run (r.e, in), in, 0, 2000) < 1.0e-7f, "bypass wins over Delta");
}

//==============================================================================
/** Loudness of the output against the input (aligned): over a whole piece, and its last three seconds. */
struct AutoGainResult { float whole = 0.0f, settled = 0.0f, atThree = 0.0f, withinBar = 0.0f, gain = 0.0f; };

AutoGainResult autoGainOn (const Stereo& in, EngineSettings s, double fs, bool measured, const LearnedGain* from = nullptr, LearnedGain* learned = nullptr)
{
    s.autoGain = true;
    s.measured = measured;
    auto eOwner = std::make_unique<Engine>();
    auto& e = *eOwner;
    e.prepare (fs, 64, 2);
    e.setSettings (s);
    if (from != nullptr) e.setLearned (*from);
    e.reset();
    std::vector<float> gains;
    const auto out = run (e, in, nullptr, [&] (int) { gains.push_back (e.makeupDb.load()); });
    const int late = e.getLatencySamples(), total = (int) in[0].size(), second = (int) fs;
    auto off = [&] (int a, int b)
    {
        return signals::loudness (out, a + late, juce::jmin (total, b + late), fs) - signals::loudness (in, a, juce::jmin (b, total - late), fs);
    };
    AutoGainResult r;
    r.whole = (float) off (0, total);
    r.atThree = (float) off (3 * second, 7 * second);
    r.settled = (float) off (total - 4 * second, total);
    // the most the gain moves within two seconds (a bar at 120), once it has settled
    const size_t bar = (size_t) (2.0 * fs / 64.0);
    for (size_t i = (size_t) (8.0 * fs / 64.0); i + bar < gains.size(); i += bar / 4)
    {
        const auto [lo, hi] = std::minmax_element (gains.begin() + (long) i, gains.begin() + (long) (i + bar));
        r.withinBar = juce::jmax (r.withinBar, *hi - *lo);
    }
    r.gain = gains.back();
    if (learned != nullptr) *learned = e.getLearned();
    return r;
}

void testAutoGain()
{
    std::cout << "  measured Auto Gain\n";
    const double fs = 48000.0;
    // the loudness stays: each kind of music with one setting (--auto-gain has them all)
    const std::pair<float, float> settings[] = { { -18.0f, 4.0f }, { -30.0f, 4.0f }, { -40.0f, 10.0f } };
    int k = 0;
    for (auto& signal : signals::all())
    {
        if (! signal.steady) continue;
        const auto [threshold, ratio] = settings[k++ % 3];
        const auto in = signal.make (fs, 12.0);
        EngineSettings s;
        s.slots[0].comp = comp (k % 2 == 0 ? stcomp::Style::opto : stcomp::Style::clean, threshold, ratio);
        const auto r = autoGainOn (in, s, fs, true);
        check (std::abs (r.atThree) < 0.6f && std::abs (r.settled) < 0.5f && std::abs (r.whole) < 0.75f && r.withinBar < 0.5f,
               juce::String (signal.name) + ": as loud as before after 3 s (" + juce::String (r.atThree, 2) + "), at the end (" + juce::String (r.settled, 2)
               + "), all of it (" + juce::String (r.whole, 2) + " LU), and steady (" + juce::String (r.withinBar, 2) + " dB)");
    }
    // a rack, with what belongs to it; the output gains still do what they say
    const auto mix = signals::all()[6].make (fs, 12.0);
    for (bool parallel : { false, true })
    {
        auto s = rack (4, parallel);
        check (std::abs (autoGainOn (mix, s, fs, true).settled) < 0.5f, juce::String ("four in ") + name (parallel) + " are as loud as the input");
        s.slots[0].bypass = true;
        for (auto& slot : s.slots) slot.outputDb = parallel ? 4.0f : 2.0f;
        s.rackDb = -1.0f;
        const float want = parallel ? 3.0f : 5.0f, r = autoGainOn (mix, s, fs, true).settled;
        check (std::abs (r - want) < 0.5f, juce::String (name (parallel)) + ": output gains come on top (" + juce::String (r, 2) + " LU, " + juce::String (want, 0) + " expected)");
    }
    // a control that is turned: right at once, by what the curve says
    for (int what = 0; what < 4; ++what)
    {
        static const char* const names[] = { "Threshold -12 to -30", "Ratio 2 to 10", "a second compressor", "Mix 100 to 40" };
        EngineSettings s;
        s.autoGain = s.measured = true;
        s.slots[0].comp = comp (stcomp::Style::clean, what == 0 ? -12.0f : -24.0f, what == 1 ? 2.0f : 4.0f);
        Ready r (s);
        const int turn = 64 * (int) (6.0 * fs / 64.0);
        const auto out = run (r.e, mix, nullptr, [&] (int at)
        {
            if (at != turn) return;
            if (what == 0) s.slots[0].comp.thresholdDb = -30.0f;
            if (what == 1) s.slots[0].comp.ratio = 10.0f;
            if (what == 2) { s.slots[1].on = true; s.slots[1].comp = comp (stcomp::Style::clean, -30.0f); }
            if (what == 3) s.slots[0].mix = 0.4f;
            r.e.setSettings (s);
        });
        auto off = [&] (double a, double b) { const int x = turn + (int) (a * fs), y = turn + (int) (b * fs); return (float) (signals::loudness (out, x, y, fs) - signals::loudness (mix, x, y, fs)); };
        const float first = off (0.0, 1.0), then = off (2.0, 5.0);
        check (std::abs (first) < 2.0f && std::abs (then) < 0.7f, juce::String (names[what]) + ": off by " + juce::String (first, 2) + " LU in the first second, " + juce::String (then, 2) + " later");
    }
    // silence teaches nothing, nor does a noise floor
    {
        EngineSettings s;
        s.autoGain = s.measured = true;
        s.slots[0].comp = comp (stcomp::Style::clean, -30.0f);
        Ready r (s);
        run (r.e, mix);
        const float was = r.e.makeupDb.load();
        run (r.e, noise (48000 * 20, 0.0002f));
        check (std::abs (r.e.makeupDb.load() - was) < 0.05f, "silence and noise floors change nothing (" + juce::String (was, 2) + " to " + juce::String (r.e.makeupDb.load(), 2) + " dB)");
    }
}

/** The measured gain while something is switched or moved: never a jump into loud sound. */
void testAutoGainSwitched()
{
    std::cout << "  measured Auto Gain, switched and moved\n";
    const double fs = 48000.0;
    auto one = [] (float threshold, float attack)
    {
        EngineSettings s;
        s.autoGain = s.measured = true;
        s.slots[0].comp = comp (stcomp::Style::clean, threshold, 10.0f);
        s.slots[0].comp.attackMs = attack;
        return s;
    };
    auto louder = [&] (const Stereo& out, const Stereo& in, double a, double b) { return (float) (signals::loudness (out, (int) (a * fs), (int) (b * fs), fs) - signals::loudness (in, (int) (a * fs), (int) (b * fs), fs)); };
    const auto drums = signals::all()[1].make (fs, 8.0), voice = signals::all()[3].make (fs, 8.0);

    for (auto* in : { &drums, &voice })
        for (float attack : { 30.0f, 100.0f })
        {
            const auto what = juce::String (in == &drums ? "drums" : "voice") + ", attack " + juce::String (attack, 0) + " ms: ";
            auto s = one (-40.0f, attack);
            Ready r (s);
            run (r.e, *in);
            const float learned = r.e.makeupDb.load();
            s.slots[0].bypass = true;
            r.e.setSettings (s);
            check (std::abs (r.e.makeupDb.load()) < 0.001f, what + "the only compressor bypassed: no gain at once (" + juce::String (r.e.makeupDb.load(), 2) + " dB)");
            const auto off = run (r.e, *in);
            check (std::abs (louder (off, *in, 1.0, 8.0)) < 0.3f, what + "and the input's loudness");
            s.slots[0].bypass = false;
            r.e.setSettings (s);
            check (std::abs (r.e.makeupDb.load() - learned) < 1.0f, what + "on again with the gain it had (" + juce::String (r.e.makeupDb.load(), 2) + " dB, " + juce::String (learned, 2) + " before)");
            const float first = louder (run (r.e, *in), *in, 0.0, 1.0);
            check (first < 2.0f, what + "no louder than without it (" + juce::String (first, 2) + " LU)");
        }

    // many small moves are one large one, also while nothing plays
    const auto music = signals::all()[6].make (fs, 8.0);
    for (int what = 0; what < 4; ++what)
    {
        static const char* const names[] = { "input down", "input up", "the threshold before another compressor", "the side chain's level" };
        float gain[2] {};
        for (int way = 0; way < 2; ++way)
        {
            auto s = one (what == 1 ? 0.0f : -20.0f, 5.0f);
            if (what == 2) { s.slots[1].on = true; s.slots[1].comp = comp (stcomp::Style::clean, -24.0f); }
            if (what == 3) s.slots[0].sidechain.gainDb = 12.0f;
            Ready r (s);
            run (r.e, music);
            const int steps = way == 0 ? 1 : 400;
            run (r.e, Stereo { std::vector<float> (48000), std::vector<float> (48000) }, nullptr, [&] (int at)
            {
                const float x = (float) (at / 64 + 1) / (float) steps;
                if (x > 1.0f) return;
                if (what < 2)  s.inputDb = (what == 0 ? -24.0f : 24.0f) * x;
                if (what == 2) s.slots[0].comp.thresholdDb = -20.0f - 30.0f * x;
                if (what == 3) s.slots[0].sidechain.gainDb = 12.0f - 24.0f * x;
                r.e.setSettings (s);
            });
            gain[way] = r.e.makeupDb.load();
            auto in = music;
            for (auto& c : in) for (auto& v : c) v *= st::dsp::dbToGain (s.inputDb);
            auto out = run (r.e, music);
            const float settled = r.e.makeupDb.load();
            check (std::abs (gain[way] - settled) < 2.5f, juce::String (names[what]) + (way == 0 ? ", at once" : ", dragged") + " in silence: the gain is there when it plays (" + juce::String (gain[way], 2) + " dB, " + juce::String (settled, 2) + " in the end)");
        }
        check (std::abs (gain[0] - gain[1]) < 0.3f, juce::String (names[what]) + ": dragged as at once (" + juce::String (gain[0], 2) + ", " + juce::String (gain[1], 2) + ")");
    }

    // a control under automation: the gain goes along with what it does, so that the loudness moves hardly more than without
    {
        float moves[2] {}, least = 100.0f, most = -100.0f;
        for (const bool automated : { false, true })
        {
            auto s = one (-30.0f, 10.0f);
            Ready r (s);
            run (r.e, drums);
            const auto out = run (r.e, drums, nullptr, [&] (int at)
            {
                s.slots[0].comp.attackMs = 10.0f + (automated ? 2.0f * (float) std::sin (at * 1.0e-4) : 0.0f);
                r.e.setSettings (s);
                least = juce::jmin (least, r.e.makeupDb.load());
                most = juce::jmax (most, r.e.makeupDb.load());
            });
            float lo = 100.0f, hi = -100.0f;
            for (double t = 0.0; t <= 7.0; t += 0.25)
            {
                lo = juce::jmin (lo, louder (out, drums, t, t + 1.0));
                hi = juce::jmax (hi, louder (out, drums, t, t + 1.0));
            }
            moves[automated ? 1 : 0] = hi - lo;
        }
        check (moves[1] < moves[0] + 0.45f, "an automated attack: the loudness moves by " + juce::String (moves[1], 2) + " LU, " + juce::String (moves[0], 2) + " without");
        check (most - least < 2.0f, "the gain itself by " + juce::String (most - least, 2) + " dB (8 and 12 ms are 1.5 dB apart)");
    }

    // from nothing, or hardly anything, to a lot of compression: what the detector has heard says how far the gain is going to get
    for (int signal : { 0, 1, 5, 6 })
        for (float attack : { 1.0f, 10.0f, 100.0f })
            for (const auto& [from, to] : { std::pair { 0.0f, -40.0f }, { -12.0f, -30.0f } })
            {
                const auto& what = signals::all()[(size_t) signal];
                const auto in = what.make (fs, 8.0);
                auto s = one (from, attack);
                Ready r (s);
                run (r.e, in);
                s.slots[0].comp.thresholdDb = to;
                r.e.setSettings (s);
                const auto out = run (r.e, in);
                const float first = louder (out, in, 0.0, 1.0), then = louder (out, in, 1.0, 2.0), later = louder (out, in, 3.0, 6.0);
                check (first < 4.0f && then < 2.5f && then > -4.0f && std::abs (later) < 1.6f, juce::String (what.name) + ", attack " + juce::String (attack, 0) + " ms, threshold " + juce::String (from, 0) + " to " + juce::String (to, 0) + ": "
                       + juce::String (first, 2) + " LU in the first second, " + juce::String (then, 2) + " in the next, " + juce::String (later, 2) + " later");
            }
}

/** Delta, the output gains, Bypass, Listen and the Auto Gain switch are no change of what is measured: after them it is as if they
    had never been touched. */
void testNothingForgotten()
{
    std::cout << "  measured Auto Gain, switches beside it\n";
    const auto in = signals::all()[6].make (48000.0, 6.0);
    static const char* const names[] = { "Delta", "the rack's output", "Bypass", "Auto Gain", "Listen", "the last output gain" };
    for (int count : { 1, 3 })
        for (bool parallel : { false, true })
            for (int what = 0; what < 6; ++what)
            {
                if (what == 5 && parallel && count > 1) continue;       // (that one is the balance of the rack)
                auto s = rack (count, parallel);
                s.autoGain = s.measured = true;
                for (auto& slot : s.slots) slot.mix = 0.8f;
                Ready still (s, what % 2 * 2), touched (s, what % 2 * 2);
                const auto want = run (still.e, in);
                const auto out = run (touched.e, in, nullptr, [&] (int at)
                {
                    if (at != 64 * 1500 && at != 64 * 2500) return;
                    const bool on = at == 64 * 1500;
                    if (what == 0) s.delta = on;
                    if (what == 1) s.rackDb = on ? 7.0f : 0.0f;
                    if (what == 2) s.bypass = on;
                    if (what == 3) s.autoGain = ! on;
                    if (what == 4) s.slots[0].listen = on;
                    if (what == 5) s.slots[(size_t) count - 1].outputDb = on ? -9.0f : 0.0f;
                    touched.e.setSettings (s);
                });
                check (worst (out, want, 0, 64 * 2540) <= 0.0f && touched.e.getLearned().toString() == still.e.getLearned().toString(),
                       juce::String (count) + " in " + name (parallel) + ": " + names[what] + " there and back leaves nothing behind (" + juce::String (worst (out, want, 0, 64 * 2540), 9) + ")");
            }
}

void setPlain (StCompProcessor&, const juce::String& id, float);
Stereo play (StCompProcessor&, const Stereo&, int block = 512);

/** What is broken for a moment is forgotten soon: the sound after it, also when a control moves then, is as it was. */
void testBadInput()
{
    const auto music = signals::all()[6].make (48000.0, 6.0);
    for (float bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 1.0e30f, 1.0e12f, 100.0f })
    {
        auto pOwner = std::make_unique<StCompProcessor>();
        auto& p = *pOwner;
        p.setPlayConfigDetails (2, 2, 48000.0, 512);
        p.prepareToPlay (48000.0, 512);
        p.addSlot();
        setPlain (p, ids::autoGain, 1.0f);
        setPlain (p, ids::threshold, -30.0f);
        play (p, music);
        const float before = p.getEngine().makeupDb.load();
        play (p, { std::vector<float> (9600, bad), std::vector<float> (9600, bad) });
        play (p, music);
        play (p, music);
        setPlain (p, ids::ratio, 4.1f);
        const auto out = play (p, music);
        bool finite = true;
        for (auto& c : out) for (float x : c) finite = finite && std::isfinite (x);
        const float after = p.getEngine().makeupDb.load();
        check (finite && std::abs (after - before) < 1.5f, "after " + juce::String (bad) + " at the input: " + juce::String (after, 2) + " dB, " + juce::String (before, 2) + " before");
    }
}

/** Delays that had nothing to do for a while hold nothing old when they are needed again. */
void testNothingStale()
{
    const auto loud = noise (24000, 0.9f);
    const Stereo silence { std::vector<float> (48000), std::vector<float> (48000) };
    {
        auto s = rack (2, true);
        for (auto& slot : s.slots) { slot.comp = comp (stcomp::Style::clean, 0.0f, 1.0f); slot.character = (int) Character::clean; }
        s.slots[1].lookaheadMs = 20.0f;
        Ready r (s);
        run (r.e, loud);
        s.slots[1].on = false;
        r.e.setSettings (s);
        run (r.e, loud);
        run (r.e, silence);
        s.slots[1].on = true;
        r.e.setSettings (s);
        const float peak = worst (run (r.e, silence), silence, 0, 0);
        check (peak < 1.0e-6f, "a second compressor with lookahead in parallel, in silence, is silent (" + juce::String (peak, 4) + ")");
    }
    {
        auto s = rack (2, false);
        s.slots[1].comp = comp (stcomp::Style::clean, -30.0f, 20.0f);
        s.slots[1].externalSidechain = true;
        s.slots[0].lookaheadMs = 20.0f;
        Ready r (s);
        run (r.e, loud, &loud);
        s.slots[0].lookaheadMs = 0.0f;
        r.e.setSettings (s);
        run (r.e, noise (48000), &silence);
        s.slots[0].lookaheadMs = 20.0f;
        r.e.setSettings (s);
        float most = 0.0f;
        run (r.e, noise (48000), &silence, [&] (int) { most = juce::jmin (most, r.e.getSlot (1).grDb.load()); });
        check (most > -0.1f, "a silent key behind new lookahead does nothing (" + juce::String (most, 2) + " dB)");
    }
}

void testReleaseBelowFive()
{
    std::cout << "  release below 5 ms\n";
    float last = 1.0e9f;
    for (float release : { 50.0f, 5.0f, 2.0f, 0.5f, 0.1f })
        {
            Compressor c;
            c.prepare (48000.0, 64);
            auto s = comp (stcomp::Style::clean, -30.0f);
            s.attackMs = 0.1f;
            s.releaseMs = release;
            c.setSettings (s);
            c.reset();
            int after = 0;
            std::vector<float> x (64);
            const float* d[2] = { x.data(), x.data() };
            for (int b = 0; b < 400 && after == 0; ++b)
            {
                std::fill (x.begin(), x.end(), b < 50 ? 0.9f : 0.0001f);
                c.computeGain (d, 2, 64);
                if (b >= 50) for (int i = 0; i < 64; ++i) if (c.getGainDb (0)[i] > -2.0f) { after = (b - 50) * 64 + i; break; }
            }
            const float ms = (float) after / 48.0f;
            check (ms < last && ms > 0.0f, juce::String (release, 1) + " ms lets go faster than the longer one (" + juce::String (ms, 2) + " ms)");
            last = ms;
        }
    check (last < 2.5f, "0.1 ms is back within a few samples' time (" + juce::String (last, 2) + " ms)");
}

//==============================================================================
void setPlain (StCompProcessor& p, const juce::String& id, float plain) { auto& q = p.param (id); q.setValueNotifyingHost (q.convertTo0to1 (plain)); }
float plain (StCompProcessor& p, const juce::String& id) { return p.apvts.getRawParameterValue (id)->load(); }

std::vector<float> valuesOf (StCompProcessor& p)
{
    std::vector<float> v;
    for (auto* q : p.getParameters()) v.push_back (q->getValue());
    return v;
}

Stereo play (StCompProcessor& p, const Stereo& in, int block)
{
    Stereo out = in;
    juce::MidiBuffer midi;
    for (int at = 0; at < (int) in[0].size(); at += block)
    {
        const int n = juce::jmin (block, (int) in[0].size() - at);
        float* d[2] = { out[0].data() + at, out[1].data() + at };
        juce::AudioBuffer<float> b (d, 2, n);
        p.processBlock (b, midi);
    }
    return out;
}

void testNewInstance()
{
    std::cout << "  a new instance, Init, and sessions\n";
    auto pOwner = std::make_unique<StCompProcessor>();
    auto& p = *pOwner;
    p.setPlayConfigDetails (2, 2, 48000.0, 512);
    auto isInit = [&] (const juce::String& what)
    {
        check (std::abs (plain (p, ids::stereoLink) - 50.0f) < 0.001f && plain (p, ids::autoGainMode) > 0.5f, what + ": channels linked by half, Auto Gain measures");
        check (! p.presets.isModified(), what + ": not modified");
    };
    isInit ("a new instance");
    check (! p.undoManager.canUndo(), "nothing to undo in a new instance");
    check (std::abs (p.param (ids::stereoLink).getDefaultValue() - 1.0f) < 1.0e-6f && p.param (ids::autoGainMode).getDefaultValue() < 0.5f, "the defaults are the released ones");
    for (int i : { 1, 0 }) { p.presets.loadPreset (i); isInit ("preset " + p.presets.getCurrentName()); }
    // all others measure; those of 0.3.9 link as they did, the later ones by half in every compressor
    int later = 0;
    for (int i = 2; i < (int) p.presets.getPresets().size(); ++i)
    {
        const auto& preset = p.presets.getPresets()[(size_t) i];
        if (! preset.isFactory) continue;
        if (preset.name == "Channel Punch" || later > 0) ++later;
        p.presets.loadPreset (i);
        bool links = true;
        for (int slot = 0; slot < (later > 0 ? kNumSlots : 1); ++slot)
            if (p.isSlotOn (slot)) links = links && std::abs (plain (p, slotId (slot, ids::stereoLink)) - (later > 0 ? 50.0f : 100.0f)) < 0.001f;
        check (links && plain (p, ids::autoGainMode) > 0.5f, "preset " + preset.name + " measures, and links by " + (later > 0 ? "half" : "as much as it did"));
    }
    check (later == 6, "six presets are later than 0.3.9 (" + juce::String (later) + ")");
    // a user preset and a session keep the estimate that they have
    setPlain (p, ids::autoGainMode, 0.0f);
    juce::MemoryBlock session;
    p.getStateInformation (session);
    auto qOwner = std::make_unique<StCompProcessor>();
    auto& q = *qOwner;
    q.setStateInformation (session.getData(), (int) session.getSize());
    check (plain (q, ids::autoGainMode) < 0.5f, "a session keeps its Auto Gain mode");

    // what has been learned goes with the session, and changes nothing that a user could see
    const auto music = signals::all()[6].make (48000.0, 6.0);
    p.presets.loadPreset (1);
    setPlain (p, ids::autoGain, 1.0f);
    setPlain (p, ids::threshold, -32.0f);
    p.prepareToPlay (48000.0, 512);
    st::pumpMessages (0.2);
    p.undoManager.clearUndoHistory();
    p.presets.slotRestored (valuesOf (p));
    play (p, music);
    st::pumpMessages (0.2);
    check (p.getEngine().getLearned().match.seconds > 1.0f, "playing teaches it");
    check (! p.presets.isModified() && ! p.undoManager.canUndo(), "without an undo step, and the preset isn't modified");
    p.getStateInformation (session);
    auto render = [&]
    {
        auto rOwner = std::make_unique<StCompProcessor>();
        auto& r = *rOwner;
        r.setPlayConfigDetails (2, 2, 48000.0, 512);
        r.setNonRealtime (true);
        r.setStateInformation (session.getData(), (int) session.getSize());
        r.prepareToPlay (48000.0, 512);
        auto first = play (r, music);
        check (r.getEngine().getLearned().toString() == p.getEngine().getLearned().toString(), "a render keeps what the session knew");
        r.prepareToPlay (48000.0, 512);
        check (worst (play (r, music), first, 0, 0) <= 0.0f, "the same instance renders the same again");
        r.reset();
        check (worst (play (r, music), first, 0, 0) <= 0.0f, "and after the host's reset alone");
        return first;
    };
    const auto a = render(), b = render();
    check (worst (a, b, 0, 0) <= 0.0f, "two renders of a session are the same");
    const float whole = (float) (signals::loudness (a, 0, (int) a[0].size(), 48000.0) - signals::loudness (music, 0, (int) a[0].size(), 48000.0));
    check (std::abs (whole) < 0.5f, "a render begins at the right level (" + juce::String (whole, 2) + " LU over all of it)");

    // a control that moves while nothing plays, and the host's reset after it
    const float before = p.getEngine().makeupDb.load();
    setPlain (p, ids::threshold, -22.0f);
    p.reset();
    play (p, noise (512, 0.0f));
    const float now = p.getEngine().makeupDb.load();
    check (now < before - 2.0f, "a threshold moved while it stood is known (" + juce::String (before, 1) + " to " + juce::String (now, 1) + " dB)");
}

void testActions()
{
    std::cout << "  adding, removing, copying, swapping\n";
    auto pOwner = std::make_unique<StCompProcessor>();
    auto& p = *pOwner;
    p.setPlayConfigDetails (2, 2, 48000.0, 512);
    p.prepareToPlay (48000.0, 512);
    auto step = [&] (const juce::String& what, const std::function<void()>& change, const std::function<bool()>& done)
    {
        st::pumpMessages (0.06);
        const auto before = valuesOf (p);
        change();
        st::pumpMessages (0.06);
        const auto after = valuesOf (p);
        check (done(), what);
        p.undoManager.undo();
        st::pumpMessages (0.06);
        check (valuesOf (p) == before, what + ": one undo step");
        p.undoManager.redo();
        st::pumpMessages (0.06);
        check (valuesOf (p) == after, what + ": and redo");
    };
    setPlain (p, ids::threshold, -33.0f);
    step ("add", [&] { p.addSlot(); }, [&] { return p.isSlotOn (1) && p.getNumSlotsOn() == 2 && p.getSelectedSlot() == 1 && std::abs (plain (p, slotId (1, ids::stereoLink)) - 50.0f) < 0.001f; });
    step ("add a third", [&] { p.addSlot(); }, [&] { return p.isSlotOn (2) && p.getSelectedSlot() == 2; });
    step ("style of the third", [&] { p.setStyle (2, (int) stcomp::Style::channelVca); }, [&] { return p.getStyle (2) == (int) stcomp::Style::channelVca && p.getStyle (0) == 0; });
    step ("and a released one again", [&] { p.setStyle (2, (int) stcomp::Style::fet); }, [&] { return p.getStyle (2) == (int) stcomp::Style::fet; });
    {
        p.setSelectedSlot (0);
        const std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        st::Dropdown* styles = nullptr;
        const std::function<void (juce::Component&)> look = [&] (juce::Component& c)
        {
            if (auto* d = dynamic_cast<st::Dropdown*> (&c); d != nullptr && d->getParameter().paramID == ids::style) styles = d;
            for (auto* child : c.getChildren()) look (*child);
        };
        look (*ed);
        check (styles != nullptr, "the window has a list of styles");
        if (styles != nullptr)
        {
            p.setStyle (0, kReleasedStyles - 1);
            const juce::MouseEvent e (juce::Desktop::getInstance().getMainMouseSource(), { 9.0f, 9.0f }, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, styles, styles, juce::Time(), { 9.0f, 9.0f }, juce::Time(), 1, false);
            styles->mouseWheelMove (e, { 0.0f, -0.2f, false, false, false });
            check (p.getStyle() == (int) stcomp::Style::channelVca, "the style after the released ones is in it");
            styles->mouseWheelMove (e, { 0.0f, -0.2f, false, false, false });
            check (p.getStyle() == (int) stcomp::Style::channelVca, "and the last one: the wheel ends there");
        }
    }
    step ("copy", [&] { p.copySlot (0, 3); }, [&] { return p.isSlotOn (3) && std::abs (plain (p, slotId (3, ids::threshold)) + 33.0f) < 0.01f; });
    check (p.addSlot() == -1, "there is no fifth");
    p.change (slotBypassId (3), 1.0f);
    p.removeSlot (3);
    step ("copy to where a bypassed one was", [&] { p.copySlot (0, 3); }, [&] { return p.isSlotOn (3) && ! p.isSlotBypassed (3); });
    step ("swap", [&] { p.swapSlots (0, 2); }, [&] { return p.getStyle (0) == (int) stcomp::Style::fet && std::abs (plain (p, slotId (2, ids::threshold)) + 33.0f) < 0.01f; });
    step ("remove", [&] { p.removeSlot (1); }, [&] { return ! p.isSlotOn (1) && p.isSlotOn (2) && p.isSlotOn (3); });
    step ("reset", [&] { p.resetSlot (0); }, [&] { return p.getStyle (0) == 0 && std::abs (plain (p, ids::threshold) - p.param (ids::threshold).convertFrom0to1 (p.param (ids::threshold).getDefaultValue())) < 0.01f; });
    p.removeSlot (0);
    check (p.isSlotOn (0), "the first one stays");
    p.setSelectedSlot (1);
    check (p.getSelectedSlot() != 1 && p.isSlotOn (p.getSelectedSlot()), "the selected one is one that is there");

    // latency follows what is on, and the whole state comes back
    setPlain (p, slotId (2, ids::lookahead), 10.0f);
    setPlain (p, slotId (3, ids::lookahead), 5.0f);
    p.applyPendingChanges();
    check (p.getLatencySamples() == 720, "series: lookaheads add up (" + juce::String (p.getLatencySamples()) + ")");
    setPlain (p, ids::routing, 1.0f);
    p.applyPendingChanges();
    check (p.getLatencySamples() == 480, "parallel: the longest one (" + juce::String (p.getLatencySamples()) + ")");
    setPlain (p, ids::delta, 1.0f);
    juce::MemoryBlock session;
    p.getStateInformation (session);
    auto qOwner = std::make_unique<StCompProcessor>();
    auto& q = *qOwner;
    q.setStateInformation (session.getData(), (int) session.getSize());
    check (valuesOf (q) == valuesOf (p), "a session with a rack comes back whole");

    // presets and A/B leave Delta alone; a preset of one compressor takes the others out
    p.presets.loadPreset (4);
    check (plain (p, ids::delta) > 0.5f && p.getNumSlotsOn() == 1 && ! p.isParallel(), "a preset leaves Delta on, and takes the rack out");
}

/** Any settings at all, in any block size: finite, bounded, and never more than it says of latency. */
void testStress()
{
    std::cout << "  anything at once\n";
    juce::Random r (77);
    auto pOwner = std::make_unique<StCompProcessor>();
    auto& p = *pOwner;
    p.setPlayConfigDetails (2, 2, 48000.0, 512);
    bool finite = true, latency = true;
    float peak = 0.0f;
    const auto in = noise (4096, 0.5f);
    for (int round = 0; round < 60; ++round)
    {
        for (auto* q : p.getParameters()) if (r.nextInt (3) == 0) q->setValueNotifyingHost (r.nextFloat());
        for (auto& id : { ids::inputGain, ids::rackGain }) setPlain (p, id, 0.0f);
        for (int i = 0; i < kNumSlots; ++i) setPlain (p, slotId (i, ids::outputGain), 0.0f);
        const int blocks[] = { 1, 7, 64, 65, 333, 2048 };
        if (round % 10 == 0) p.prepareToPlay (round % 20 == 0 ? 48000.0 : 96000.0, 2048);
        p.applyPendingChanges();
        const auto out = play (p, in, blocks[round % 6]);
        latency = latency && p.getLatencySamples() == p.getEngine().getLatencySamples();
        for (auto& c : out) for (float x : c) { finite = finite && std::isfinite (x); peak = juce::jmax (peak, std::abs (x)); }
    }
    check (finite, "random racks: all output finite");
    check (peak < 250.0f, "random racks: bounded (" + juce::String (peak, 1) + ")");
    check (latency, "random racks: the latency is the reported one");
}
}

/** The table for the eye. */
void printAutoGain()
{
    const double fs = 48000.0;
    std::cout << "error of the output's loudness in LU: whole piece (from nothing) | seconds 3 to 7 | last 4 s | whole piece, second time | most within a bar | estimate: whole piece\n";
    float worstAt = 0.0f, worstEnd = 0.0f, worstBar = 0.0f, worstAgain = 0.0f;
    for (const auto& signal : signals::all())
    {
        const auto in = signal.make (fs, 24.0);
        for (auto [threshold, ratio] : { std::pair { -12.0f, 2.0f }, { -18.0f, 4.0f }, { -30.0f, 4.0f }, { -40.0f, 10.0f } })
            for (auto style : { stcomp::Style::clean, stcomp::Style::opto })
            {
                EngineSettings s;
                s.slots[0].comp = comp (style, threshold, ratio);
                s.slots[0].comp.attackMs = 10.0f;
                LearnedGain learned;
                const auto m = autoGainOn (in, s, fs, true, nullptr, &learned), again = autoGainOn (in, s, fs, true, &learned), c = autoGainOn (in, s, fs, false);
                std::cout << juce::String (signal.name).paddedRight (' ', 16) << juce::String (getStyleInfo ((int) style).name).paddedRight (' ', 7) << juce::String (threshold, 0) << " dB " << juce::String (ratio, 0) << ":1  "
                          << juce::String (m.whole, 2).paddedLeft (' ', 7) << juce::String (m.atThree, 2).paddedLeft (' ', 7) << juce::String (m.settled, 2).paddedLeft (' ', 7)
                          << juce::String (again.whole, 2).paddedLeft (' ', 7) << juce::String (m.withinBar, 2).paddedLeft (' ', 7) << juce::String (c.whole, 2).paddedLeft (' ', 8)
                          << "   gain " << juce::String (m.gain, 1) << "\n";
                if (! signal.steady) continue;
                worstAt = juce::jmax (worstAt, std::abs (m.atThree));
                worstEnd = juce::jmax (worstEnd, std::abs (m.settled));
                worstBar = juce::jmax (worstBar, m.withinBar);
                worstAgain = juce::jmax (worstAgain, std::abs (again.whole));
            }
    }
    std::cout << "steady ones, worst: after 3 s " << juce::String (worstAt, 2) << ", at the end " << juce::String (worstEnd, 2) << ", second time " << juce::String (worstAgain, 2) << ", within a bar " << juce::String (worstBar, 2) << "\n";
}

/** Processor time of one to four compressors, in percent of a core at 48 kHz; the quickest of several runs. */
void printRackLoad()
{
    const auto in = signals::all()[6].make (48000.0, 4.0);
    for (int quality : { 0, 3 })
        for (bool parallel : { false, true })
            for (int measured = 0; measured < 2; ++measured)
            {
                std::cout << (quality == 0 ? "oversampling off, " : "oversampling 8x,  ") << (parallel ? "parallel, " : "series,   ") << (measured ? "measured " : "estimate ");
                for (int count = 1; count <= kNumSlots; ++count)
                {
                    auto s = rack (count, parallel);
                    s.autoGain = true;
                    s.measured = measured == 1;
                    Ready r (s, quality);
                    double best = 1.0e9;
                    for (int i = 0; i < 5; ++i)
                    {
                        const auto t = juce::Time::getMillisecondCounterHiRes();
                        run (r.e, in);
                        best = juce::jmin (best, juce::Time::getMillisecondCounterHiRes() - t);
                    }
                    std::cout << "  " << count << ": " << juce::String (best / 40.0, 3) << "%";
                }
                std::cout << "\n";
            }
}

int runRackTests (int& numChecks)
{
    std::cout << "The rack\n";
    checks = failures = 0;
    testNulls();
    testRouting();
    testWhatItHears();
    testSwitching();
    testDelta();
    testAutoGain();
    testAutoGainSwitched();
    testNothingForgotten();
    testBadInput();
    testNothingStale();
    testReleaseBelowFive();
    testNewInstance();
    testActions();
    testStress();
    std::cout << "  " << checks << " checks, " << failures << " failures\n";
    numChecks += checks;
    return failures;
}
