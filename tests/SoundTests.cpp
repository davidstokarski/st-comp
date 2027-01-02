// The sound of 0.3.9, block for block: 286 sessions as that version saved them (every style, character, channel mode, quality,
// random values for the rest, and its factory presets), played with parameters that move on the way.
//   StCompPluginTests --sound            compares with fixtures/sound-0.3.9.csv.gz
//   StCompPluginTests --record-sound     prints that table (made once, by 0.3.9 itself: see fixtures/README.md)
#include "PluginProcessor.h"
#include "StateFixtures.h"
#include <st_shell/testing/st_test_app.h>

using namespace stcomp;

namespace
{
#if JUCE_MAC && JUCE_ARM && ! JUCE_DEBUG
constexpr bool sameArithmetic = true;
#else
constexpr bool sameArithmetic = false;
#endif

constexpr int kSettings = 260, kPresets = 26, kBlocks = 48, kBlocksPerHash = 8;

/** The parameters of 0.3.9. */
const juce::StringArray& releasedIds()
{
    static const juce::StringArray a { "style", "threshold", "ratio", "knee", "range", "attack", "release", "auto_release", "hold", "lookahead",
                                       "stereo_link", "channel_mode", "sc_external", "sc_listen", "sc_gain", "sc_low_cut", "sc_high_cut", "sc_bell_freq",
                                       "sc_bell_gain", "sc_bell_q", "input_gain", "character", "drive", "mix", "output_gain", "auto_gain", "oversampling", "bypass" };
    return a;
}

using Values = std::map<juce::String, float>;

/** A session that knows nothing newer than 0.3.9. */
juce::MemoryBlock sessionOf (const Values& values)
{
    juce::XmlElement root ("STPluginState");
    root.setAttribute ("version", "0.3.9");
    auto* state = root.createNewChildElement ("STATE");
    for (auto& [id, v] : values)
    {
        auto* x = state->createNewChildElement ("PARAM");
        x->setAttribute ("id", id);
        x->setAttribute ("value", v);
    }
    juce::MemoryBlock mb;
    juce::AudioProcessor::copyXmlToBinary (root, mb);
    return mb;
}

struct Spec
{
    juce::String name;
    Values values;
    double rate = 48000.0;
    int block = 512, channels = 2, sidechain = 0;
    bool moves = false;
};

Spec specFor (StCompProcessor& p, int index)
{
    Spec s;
    if (index >= kSettings)
    {
        const auto& preset = p.presets.getPresets()[(size_t) (index - kSettings)];
        s.name = "preset " + preset.name;
        for (const auto& child : preset.state)
            if (const auto id = child["id"].toString(); releasedIds().contains (id)) s.values[id] = (float) child["value"];
        return s;
    }
    juce::Random r (9000 + index);
    s.name = "setting " + juce::String (index);
    for (auto& id : releasedIds())
    {
        auto& q = p.param (id);
        const bool away = r.nextInt (3) != 0;
        const float value = r.nextFloat();
        s.values[id] = q.convertFrom0to1 (away ? value : q.getDefaultValue());
    }
    s.values["style"] = (float) (index % 13);
    s.values["character"] = (float) (index % 2 == 0 ? 0 : 1 + index / 2 % 5);
    s.values["threshold"] = -45.0f + 35.0f * r.nextFloat();
    s.values["oversampling"] = (float) (index / 13 % 4);
    s.values["lookahead"] = index % 3 == 0 ? 20.0f * r.nextFloat() : 0.0f;
    s.values["hold"] = index % 4 == 1 ? 100.0f * r.nextFloat() : 0.0f;
    s.values["bypass"] = index % 37 == 36 ? 1.0f : 0.0f;
    s.values["sc_listen"] = index % 29 == 28 ? 1.0f : 0.0f;
    s.sidechain = index % 7 == 3 ? 1 + index % 2 : 0;
    s.values["sc_external"] = s.sidechain > 0 ? 1.0f : 0.0f;
    s.channels = index % 11 == 5 ? 1 : 2;
    s.rate = index % 17 == 4 ? 96000.0 : index % 5 == 2 ? 44100.0 : 48000.0;
    s.block = index % 5 == 2 ? 333 : 512;
    s.moves = index % 3 == 1;
    return s;
}

struct Result { int latency = 0; std::vector<juce::uint32> hashes; double levelDb = 0.0; };

Result play (const Spec& spec)
{
    auto pOwner = std::make_unique<StCompProcessor>();
    auto& p = *pOwner;
    juce::AudioProcessor::BusesLayout layout;
    layout.inputBuses.add (juce::AudioChannelSet::canonicalChannelSet (spec.channels));
    layout.inputBuses.add (spec.sidechain > 0 ? juce::AudioChannelSet::canonicalChannelSet (spec.sidechain) : juce::AudioChannelSet::disabled());
    layout.outputBuses.add (juce::AudioChannelSet::canonicalChannelSet (spec.channels));
    p.setBusesLayout (layout);
    const auto blob = sessionOf (spec.values);
    p.setStateInformation (blob.getData(), (int) blob.getSize());
    p.setRateAndBufferSizeDetails (spec.rate, spec.block);
    p.prepareToPlay (spec.rate, spec.block);

    Result out;
    out.latency = p.getLatencySamples();
    juce::AudioBuffer<float> buf (spec.channels + spec.sidechain, spec.block);
    juce::MidiBuffer midi;
    juce::Random r (7);
    double sum = 0.0;
    juce::uint32 h = 2166136261u;
    for (int b = 0; b < kBlocks; ++b)
    {
        auto set = [&p] (const char* id, float normalised) { p.param (id).setValueNotifyingHost (normalised); };
        if (spec.moves)     // everything but Range and Drive, which have been smoothed since while they move
        {
            set ("threshold", 0.3f + 0.01f * (float) b);
            if (b % 5 == 0) set ("ratio", 0.2f + 0.015f * (float) b);
            if (b % 6 == 1) set ("knee", 0.02f * (float) b);
            if (b % 7 == 2) { set ("attack", 0.02f * (float) b); set ("release", 1.0f - 0.02f * (float) b); }
            if (b % 9 == 3) { set ("mix", 1.0f - 0.01f * (float) b); set ("output_gain", 0.5f + 0.002f * (float) b); }
            if (b == 11) set ("input_gain", 0.6f);
            if (b == 14) set ("style", 7.0f / 12.0f);
            if (b == 17) set ("auto_gain", 1.0f);
            if (b == 20) set ("channel_mode", 0.2f);
            if (b == 22) set ("lookahead", 0.35f);
            if (b == 25) set ("auto_release", 1.0f);
            if (b == 28) set ("sc_low_cut", 0.4f);
            if (b == 31) set ("stereo_link", 0.3f);
            if (b == 34) set ("bypass", 1.0f);
            if (b == 36) set ("bypass", 0.0f);
            if (b == 38) set ("style", 0.0f);
            if (b == 41) set ("character", 0.6f);
            if (b == 44) set ("hold", 0.4f);
        }
        const float main = ((b / 6) & 1) != 0 ? 0.06f : 1.2f, key = b % 5 < 2 ? 1.2f : 0.03f;
        for (int i = 0; i < spec.block; ++i)
        {
            const float tone = 0.4f * std::sin (0.021f * (float) (b * spec.block + i));
            for (int c = 0; c < buf.getNumChannels(); ++c)
                buf.setSample (c, i, c >= spec.channels ? key * (r.nextFloat() - 0.5f) : main * (c == 0 ? 1.0f : 0.6f) * (r.nextFloat() - 0.5f + tone));
        }
        p.processBlock (buf, midi);
        for (int c = 0; c < spec.channels; ++c)
        {
            const auto* bytes = reinterpret_cast<const juce::uint8*> (buf.getReadPointer (c));
            for (size_t i = 0; i < (size_t) spec.block * sizeof (float); ++i) h = (h ^ bytes[i]) * 16777619u;
            for (int i = 0; i < spec.block; ++i) sum += (double) buf.getSample (c, i) * buf.getSample (c, i);
        }
        if (b % kBlocksPerHash == kBlocksPerHash - 1) out.hashes.push_back (h);
    }
    out.levelDb = 10.0 * std::log10 (juce::jmax (1.0e-12, sum / (double) (kBlocks * spec.block * spec.channels)));
    return out;
}

juce::String row (const Spec& s, const Result& r)
{
    juce::String line = s.name + "," + juce::String (r.latency) + "," + juce::String (r.levelDb, 4);
    for (auto h : r.hashes) line << "," << juce::String::toHexString ((int) h);
    return line;
}
}

void recordSound();
int runSoundTests (int& numChecks);

void recordSound()
{
    auto pOwner = std::make_unique<StCompProcessor>();
    auto& p = *pOwner;
    for (int i = 0; i < kSettings + kPresets; ++i)
    {
        const auto s = specFor (p, i);
        std::cout << row (s, play (s)) << "\n";
    }
}

int runSoundTests (int& numChecks)
{
    std::cout << "Sound of 0.3.9\n";
    juce::MemoryBlock mb;
    for (int i = 0; i < StateFixtures::namedResourceListSize; ++i)
        if (juce::String (StateFixtures::originalFilenames[i]) == "sound-0.3.9.csv.gz")
        {
            int size = 0;
            const char* data = StateFixtures::getNamedResource (StateFixtures::namedResourceList[i], size);
            juce::MemoryInputStream in (data, (size_t) size, false);
            juce::GZIPDecompressorInputStream z (&in, false, juce::GZIPDecompressorInputStream::gzipFormat);
            z.readIntoMemoryBlock (mb);
        }
    auto lines = juce::StringArray::fromLines (mb.toString());
    lines.removeEmptyStrings();
    int failures = 0, same = 0;
    auto check = [&] (bool ok, const juce::String& what) { ++numChecks; if (! ok) { ++failures; std::cout << "FAIL: " << what << "\n"; } };
    check (lines.size() == kSettings + kPresets, "the table of 0.3.9 has all " + juce::String (kSettings + kPresets) + " renders");

    auto pOwner = std::make_unique<StCompProcessor>();
    auto& p = *pOwner;
    for (int i = 0; i < lines.size(); ++i)
    {
        const auto was = juce::StringArray::fromTokens (lines[i], ",", {});
        const auto s = specFor (p, i);
        const auto now = play (s);
        check (now.latency == was[1].getIntValue(), s.name + ": latency " + juce::String (now.latency) + ", was " + was[1]);
        const double off = now.levelDb - was[2].getDoubleValue();
        const auto expected = juce::StringArray::fromTokens (lines[i].fromFirstOccurrenceOf (",", false, false), ",", {});
        int first = -1;
        for (int k = 0; k < (int) now.hashes.size(); ++k)
            if (juce::String::toHexString ((int) now.hashes[(size_t) k]) != expected[2 + k]) { first = k; break; }
        if (first < 0) ++same;
        // (other processors round differently: there it is as loud)
        check (sameArithmetic ? first < 0 : std::abs (off) < 0.2, s.name + ": the same samples as from 0.3.9 (different from block "
               + juce::String (first * kBlocksPerHash) + " on, level " + juce::String (off, 3) + " dB off)");
    }
    std::cout << "  " << same << " of " << lines.size() << " renders identical to the last bit\n";
    return failures;
}
