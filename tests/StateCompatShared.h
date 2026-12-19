// What fixtures/capture/capture.mm (hosts the released plug-ins) and StateCompat.cpp (the current code) both do to make the
// reference sound. Changing anything here makes the references in fixtures/ useless.
#pragma once

namespace compat
{

struct RenderSpec
{
    const char* name;
    const char* state;
    double rate;
    int block, channels;
    int sidechain;        // channels on the side-chain input, 0 = not connected
    bool silentKey;       // the side chain is connected, but silent (what a host gives an AU without a key)
    bool automation;      // parameters move while it plays
};

inline const std::vector<RenderSpec>& renderSpecs()
{
    static const std::vector<RenderSpec> specs = []
    {
        std::vector<RenderSpec> v
        {
            { "default",           "default",       48000.0, 512, 2, 0, false, false },
            { "dense",             "dense",         48000.0, 512, 2, 2, false, false },   // bypassed
            { "dense_audible",     "dense_audible", 48000.0, 512, 2, 0, false, false },
            { "dense_44k_333",     "dense_audible", 44100.0, 333, 2, 0, false, false },
            { "dense_96k_1024",    "dense_audible", 96000.0, 1024, 2, 0, false, false },
            { "dense_mono",        "dense_audible", 48000.0, 512, 1, 0, false, false },
            { "automation",        "dense_audible", 48000.0, 512, 2, 0, false, true },
            { "external",          "external",      48000.0, 512, 2, 2, false, false },
            { "external_mono_key", "external",      48000.0, 512, 2, 1, false, false },
            { "external_no_key",   "external",      48000.0, 512, 2, 0, false, false },   // External on, nothing connected
            { "external_silent",   "external",      48000.0, 512, 2, 2, true, false },
            { "listen",            "listen",        48000.0, 512, 2, 2, false, false },
            { "preset_a",          "preset_a",      48000.0, 512, 2, 0, false, false },
            { "preset_b",          "preset_b",      48000.0, 512, 2, 0, false, false },
        };
        static const char* const styles[] = { "style00", "style01", "style02", "style03", "style04", "style05", "style06",
                                              "style07", "style08", "style09", "style10", "style11", "style12" };
        static const char* const mixes[] = { "mix0", "mix1", "mix2", "mix3", "mix4", "mix5" };
        for (auto* s : styles) v.push_back ({ s, s, 48000.0, 512, 2, 0, false, false });
        for (auto* s : mixes)  v.push_back ({ s, s, 48000.0, 512, 2, 0, false, false });
        return v;
    }();
    return specs;
}

constexpr int kRenderBlocks = 128;

/** The pieces kept as samples: the start of two loud blocks, a quiet one and the last one. */
constexpr int kKeptBlocks[] = { 6, 47, 84, 127 };
constexpr int kKeptSamples = 128;

/** Noise in bursts, 8 blocks loud, 8 quiet, left louder than right; the side chain has bursts of its own. */
inline void fillSignal (juce::AudioBuffer<float>& buf, juce::Random& r, int blockIndex, int mainChannels, bool silentKey)
{
    const float main = ((blockIndex / 8) & 1) != 0 ? 0.08f : 1.4f;
    const float key = silentKey ? 0.0f : blockIndex % 5 < 2 ? 1.2f : 0.03f;
    for (int i = 0; i < buf.getNumSamples(); ++i)
        for (int c = 0; c < buf.getNumChannels(); ++c)
        {
            const bool isKey = c >= mainChannels;
            const float level = isKey ? key : main * (c == 0 ? 1.0f : 0.6f);
            buf.setSample (c, i, level * (r.nextFloat() - 0.5f));
        }
}

/** Automation before block `b`: calls set (parameter ID, normalised value). Nothing here makes the plug-in re-prepare. */
template <typename Set>
void automate (int b, Set&& set)
{
    const float t = (float) b / (float) kRenderBlocks;
    set ("threshold", 0.25f + 0.5f * t);
    set ("ratio", 0.75f - 0.5f * t);
    set ("output_gain", 0.5f + 0.1f * (float) (b % 3 - 1));
    if (b % 10 == 0) set ("style", (float) (b / 10 % 13) / 12.0f);
    if (b % 12 == 6) set ("character", (float) (b / 12 % 6) / 5.0f);
    if (b % 14 == 7) set ("channel_mode", (float) (b / 14 % 6) / 5.0f);
    if (b % 16 == 3) set ("lookahead", (float) (b / 16 % 4) / 4.0f);
    if (b == 40) set ("auto_release", 0.0f);
    if (b == 70) set ("auto_release", 1.0f);
    if (b == 90) set ("bypass", 1.0f);
    if (b == 96) set ("bypass", 0.0f);
    if (b == 100) set ("auto_gain", 1.0f);
}

struct Rendered
{
    std::vector<juce::uint32> hashes;   // one per block: FNV-1a of the raw floats, left then right
    std::vector<float> kept;            // kKeptSamples of each kept block, left then right
    float peak = 0.0f;

    void add (const juce::AudioBuffer<float>& b, int index, int channels)
    {
        juce::uint32 h = 2166136261u;
        for (int c = 0; c < channels; ++c)
        {
            const auto* bytes = reinterpret_cast<const juce::uint8*> (b.getReadPointer (c));
            for (size_t i = 0; i < (size_t) b.getNumSamples() * sizeof (float); ++i) h = (h ^ bytes[i]) * 16777619u;
            peak = juce::jmax (peak, b.getMagnitude (c, 0, b.getNumSamples()));
        }
        hashes.push_back (h);
        for (int k : kKeptBlocks)
            if (k == index)
                for (int c = 0; c < channels; ++c) kept.insert (kept.end(), b.getReadPointer (c), b.getReadPointer (c) + kKeptSamples);
    }
};

/** Plays the 128 blocks. `process` gets a buffer with the main channels first, then the side chain. */
template <typename Process, typename Set>
Rendered play (const RenderSpec& spec, Process&& process, Set&& set)
{
    juce::AudioBuffer<float> buf (spec.channels + spec.sidechain, spec.block);
    juce::Random r (7);
    Rendered out;
    for (int b = 0; b < kRenderBlocks; ++b)
    {
        if (spec.automation) automate (b, set);
        fillSignal (buf, r, b, spec.channels, spec.silentKey);
        process (buf, b);
        out.add (buf, b, spec.channels);
    }
    return out;
}

} // namespace compat
