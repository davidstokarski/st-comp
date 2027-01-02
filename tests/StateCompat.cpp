// Sessions, presets and automation of released versions must come back unchanged: loads what the real 0.1.0 / 0.1.1
// binaries saved (tests/fixtures, see the README there) and compares every parameter, the editor's state, the latency and
// the sound.
//   StCompPluginTests --state-compat
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "StateFixtures.h"
#include <st_shell/testing/st_test_app.h>
#include "StateCompatShared.h"
#include <set>
#if JUCE_MAC
 #include <AudioToolbox/AudioToolbox.h>
 #include <dlfcn.h>
 #pragma clang diagnostic ignored "-Wnullable-to-nonnull-conversion"   // AudioToolbox C API in tests
#endif

int runStateCompat (int& numChecks);

namespace
{
// The references come from the arm64 half of the released binaries. An optimised arm64 Mac build runs the same
// arithmetic, so there everything but the sound is compared exactly. Other CPUs round differently (libm, fused multiply-add, SIMD width).
#if JUCE_MAC && JUCE_ARM && ! JUCE_DEBUG
constexpr bool sameArithmetic = true;
#else
constexpr bool sameArithmetic = false;
#endif

// Normalised values of a session loaded into a new instance. The table has 9 decimals: 6e-10 is its rounding, i.e. the same float.
// Elsewhere log / skew ranges may differ in the last bits: 1e-6 is a few of those, far below any parameter's smallest step.
constexpr double kValueTolerance = sameArithmetic ? 6.0e-10 : 1.0e-6;
// After a second trip (loaded over another session, saved and loaded again, presets): sessions hold plain values, and plain ->
// normalised -> plain can move the last bit or two (6e-8 each). The released versions do the same; testOldBinaries compares
// that bit for bit.
constexpr double kReloadTolerance = sameArithmetic ? 2.0e-7 : 1.0e-6;
// Plain values after another trip through the normalised float (24 bits), relative to the value (or to the range, around 0).
constexpr double kPlainTolerance = 2.0e-6;
// Sound: RMS of the difference relative to the RMS of the reference, over the kept samples.
// This engine built for arm64 without fused multiply-add (as on other CPUs) is -130 dB off at most.
// The engine has become faster since the references were made and rounds differently, so this counts on every CPU.
constexpr double kSoundToleranceDb = -90.0;
// The colour stage was rebuilt on analog models after 0.1.1 and is meant to sound different: where it runs, a session
// keeps its loudness (dB over the kept samples); where it doesn't, the samples themselves, as ever.
// The test signal is loud white noise: at most 1.9 dB there, about 1 dB with music. Driven tape gives up more of it (4.1 dB): loud
// highs are what a coating holds least, and white noise is nearly all highs.
constexpr double kLoudnessToleranceDb = 2.0, kTapeLoudnessToleranceDb = 5.0;
bool isTape (const juce::String& render) { return render == "style03" || render == "style09"; }
bool uncoloured (const juce::String& render)
{
    static const juce::StringArray names { "default", "dense", "listen", "style00", "style06", "mix3" };
    return names.contains (render);
}

const char* const versions[] = { "0.1.0", "0.1.1" };

// Instances live on the heap here: several of them (380 KB each) on the stack are too much for the 1 MB a Windows program has.
int checks = 0, failures = 0, comparisons = 0;
void check (bool ok, const juce::String& what)
{
    ++checks;
    if (! ok) { ++failures; std::cout << "FAIL: " << what << "\n"; }
}

/** Many comparisons of one kind as one check: reports how many failed and the first few. */
struct Tally
{
    juce::String what;
    int count = 0, bad = 0;
    juce::StringArray examples;
    double worst = 0.0;

    explicit Tally (const juce::String& w) : what (w) {}
    ~Tally()
    {
        comparisons += count;
        check (bad == 0 && count > 0, what + ": " + juce::String (bad) + " of " + juce::String (count) + " wrong. " + examples.joinIntoString ("; "));
    }
    void add (bool ok, const juce::String& example)
    {
        ++count;
        if (! ok) { ++bad; if (examples.size() < 6) examples.add (example); }
    }
    void isNear (double got, double expected, double tolerance, const juce::String& name)
    {
        const double d = std::abs (got - expected);
        worst = juce::jmax (worst, d);
        add (d <= tolerance, name + " = " + juce::String (got, 9) + ", was " + juce::String (expected, 9));
    }
};

//==============================================================================
/** A fixture file (embedded, so the tool runs anywhere). */
juce::MemoryBlock embedded (const juce::String& fileName)
{
    juce::MemoryBlock mb;
    for (int i = 0; i < StateFixtures::namedResourceListSize; ++i)
        if (fileName == StateFixtures::originalFilenames[i])
        {
            int size = 0;
            const char* data = StateFixtures::getNamedResource (StateFixtures::namedResourceList[i], size);
            mb.append (data, (size_t) size);
        }
    check (! mb.isEmpty(), "fixture " + fileName + " is there");
    return mb;
}

/** A released-* table or the samples, unpacked. */
juce::MemoryBlock table (const juce::String& fileName)
{
    const auto packed = embedded ("released-" + fileName + ".gz");
    juce::MemoryInputStream in (packed, false);
    juce::GZIPDecompressorInputStream z (&in, false, juce::GZIPDecompressorInputStream::gzipFormat);
    juce::MemoryBlock mb;
    z.readIntoMemoryBlock (mb);
    return mb;
}

/** A file saved by a released version: "<state>.vst3" / "<state>.au" (what the host stores) or "<name>.stpreset". */
const juce::MemoryBlock& saved (const juce::String& version, const juce::String& fileName)
{
    static std::map<juce::String, std::map<juce::String, juce::MemoryBlock>> all;
    auto& files = all[version];
    if (files.empty())
    {
        const auto packed = embedded ("sessions-" + version + ".zip");
        juce::MemoryInputStream in (packed, false);
        juce::ZipFile zip (in);
        for (int i = 0; i < zip.getNumEntries(); ++i)
            if (const std::unique_ptr<juce::InputStream> s { zip.createStreamForEntry (i) }) s->readIntoMemoryBlock (files[zip.getEntry (i)->filename]);
    }
    check (files.count (fileName) == 1 && ! files[fileName].isEmpty(), version + " fixture " + fileName + " is there");
    return files[fileName];
}
const juce::MemoryBlock& session (const juce::String& version, const juce::String& state) { return saved (version, state + ".vst3"); }

juce::StringArray csvRow (const juce::String& line)
{
    juce::StringArray a;
    juce::String cell;
    bool quoted = false;
    for (auto t = line.getCharPointer(); ! t.isEmpty();)
    {
        const auto c = t.getAndAdvance();
        if (c == '"' && quoted && *t == '"') { cell << '"'; ++t; }
        else if (c == '"') quoted = ! quoted;
        else if (c == ',' && ! quoted) { a.add (cell); cell.clear(); }
        else cell << juce::String::charToString (c);
    }
    a.add (cell);
    return a;
}
juce::StringArray csvLines (const juce::String& file)
{
    auto lines = juce::StringArray::fromLines (table (file).toString());
    lines.removeEmptyStrings();
    return lines;
}

/** What the released plug-in told its host. */
struct Released
{
    struct Param
    {
        juce::String id, name, label, choices;
        juce::uint32 hostId = 0;
        double def = 0.0;
        int steps = 0;
        bool automatable = true;
        std::map<int, juce::String> text;            // percent of the range -> host text
        std::map<int, double> typed;                 // percent -> value when that text is typed in
        std::map<juce::String, double> values;       // state -> normalised value the old plug-in had after loading it
    };
    struct Preset { juce::String name; std::map<juce::String, double> values; };   // plain values that aren't the default
    struct Render { int latency = 0; std::vector<juce::uint32> hashes; };          // one hash per block

    std::vector<Param> params;                       // in host order (without the VST3 wrapper's own bypass)
    juce::StringArray states;
    std::map<int, Preset> presets;                   // by index, without the list's first entry (0, Init)
    std::map<juce::String, Render> renders;
    std::map<juce::String, int> latency;             // per state, at 48 kHz
    std::vector<juce::uint32> auList;

    Released()
    {
        const auto lines = csvLines ("params.csv");
        const auto head = csvRow (lines[0]);
        for (int i = head.indexOf ("default", false, head.indexOf ("automatable")); i < head.indexOf ("choices"); ++i) states.add (head[i]);
        for (int l = 1; l < lines.size(); ++l)
        {
            const auto c = csvRow (lines[l]);
            check (c.size() == head.size(), "row " + juce::String (l) + " of the parameter table");
            if (c.size() != head.size()) continue;
            auto at = [&] (const juce::String& column) { return c[head.indexOf (column)]; };
            if (at ("param_id") == "-") continue;
            Param p;
            p.id = at ("param_id");
            p.name = at ("name");
            p.label = at ("label");
            p.choices = at ("choices");
            p.hostId = (juce::uint32) at ("vst3_id").getLargeIntValue();
            p.def = at ("default").getDoubleValue();
            p.steps = at ("steps").getIntValue();
            p.automatable = at ("automatable") == "1";
            for (int i = 0; i < head.size(); ++i)
            {
                if (head[i].startsWith ("text_")) p.text[head[i].substring (5).getIntValue()] = c[i];
                if (head[i].startsWith ("typed_")) p.typed[head[i].substring (6).getIntValue()] = c[i].getDoubleValue();
            }
            // ("default" is there twice: the default column, then the state of that name)
            for (int i = 0; i < states.size(); ++i) p.values[states[i]] = c[head.indexOf ("choices") - states.size() + i].getDoubleValue();
            params.push_back (p);
        }
        for (auto& line : csvLines ("host.csv"))
        {
            const auto c = csvRow (line);
            if (c[0].startsWith ("latency_")) latency[c[0].substring (8)] = c[1].getIntValue();
            if (c[0] == "au_parameter_list") for (int i = 1; i < c.size(); ++i) auList.push_back ((juce::uint32) c[i].getLargeIntValue());
            if (c[0] == "render")
            {
                auto& r = renders[c[1]];
                r.latency = c[2].getIntValue();
                for (int i = 3; i < c.size(); ++i) r.hashes.push_back ((juce::uint32) c[i].getHexValue32());
            }
        }
        const auto presetLines = csvLines ("presets.csv");
        for (int l = 1; l < presetLines.size(); ++l)
        {
            const auto c = csvRow (presetLines[l]);
            auto& p = presets[c[0].getIntValue()];
            p.name = c[1];
            if (c[2].isNotEmpty()) p.values[c[2]] = c[3].getDoubleValue();
        }
        check (params.size() == 28 && auList.size() == 28, "the released table has all 28 parameters");
        check (states.size() == 40 && (int) latency.size() == states.size(), "the released table has all 40 states");
        check (renders.size() == compat::renderSpecs().size(), "all reference renders are there");
        check (presets.size() == 25, "the released table has 25 factory presets after Init");
    }
};

juce::RangedAudioParameter* ranged (juce::AudioProcessorParameter* p) { return dynamic_cast<juce::RangedAudioParameter*> (p); }
int stepsOf (const juce::AudioProcessorParameter& p) { return p.isDiscrete() ? p.getNumSteps() : 0; }   // what hosts are told

/** Host-side ID of a parameter, as the JUCE VST3 and AU wrappers make it. */
juce::uint32 hostIdOf (const juce::String& paramId) { return (juce::uint32) paramId.hashCode() & 0x7fffffffu; }

void load (StCompProcessor& p, const juce::MemoryBlock& mb) { p.setStateInformation (mb.getData(), (int) mb.getSize()); }

juce::MemoryBlock save (StCompProcessor& p)
{
    juce::MemoryBlock mb;
    p.getStateInformation (mb);
    return mb;
}

/** What is in a saved state. */
struct Saved
{
    std::map<juce::String, double> plain;                  // parameters
    std::map<juce::String, juce::String> ui;               // editor state
    juce::String presetName, presetIndex, version, stateXml;

    explicit Saved (const juce::MemoryBlock& mb)
    {
        const auto xml = juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
        if (xml == nullptr) return;
        version = xml->getStringAttribute ("version");
        if (auto* s = xml->getChildByName ("STATE"))
        {
            stateXml = s->toString();
            presetName = s->getStringAttribute ("stPresetName");
            presetIndex = s->getStringAttribute ("stPresetIndex");
            for (auto* e : s->getChildWithTagNameIterator ("PARAM")) plain[e->getStringAttribute ("id")] = e->getDoubleAttribute ("value");
        }
        if (auto* u = xml->getChildByName ("UI"))
            for (int i = 0; i < u->getNumAttributes(); ++i) ui[u->getAttributeName (i)] = u->getAttributeValue (i);
    }
};

/** Everything the old version saved about its window is still there (new versions may add to it). */
void expectUi (const juce::ValueTree& ui, const Saved& old, const juce::String& what)
{
    Tally t (what + ": editor state");
    t.add (true, {});   // "default" has none
    for (auto& [name, value] : old.ui)
    {
        const auto now = ui.getProperty (name).toString();
        // the window snaps to whole points; the rest are round numbers
        const double tolerance = name == "scale" ? 1.0e-3 : 1.0e-6;
        t.add (ui.hasProperty (name) && std::abs (now.getDoubleValue() - value.getDoubleValue()) < tolerance, name + " = " + now + ", was " + value);
    }
}

void expectValues (StCompProcessor& p, const Released& rel, const juce::String& state, const juce::String& what,
                   double tolerance = kReloadTolerance, const juce::StringArray& except = {})
{
    Tally t (what);
    for (auto& r : rel.params)
    {
        if (except.contains (r.id)) continue;
        if (auto* q = p.apvts.getParameter (r.id)) t.isNear (q->getValue(), r.values.at (state), tolerance, r.id);
        else t.add (false, r.id + " is gone");
    }
}

/** The values of a preset, over a session that was bypassed: Bypass stays as it was, which is the one thing that isn't as released. */
void expectPreset (StCompProcessor& p, const Released& rel, const juce::String& state, const juce::String& what)
{
    expectValues (p, rel, state, what, kReloadTolerance, { stcomp::ids::bypass });
    check (p.param (stcomp::ids::bypass).getValue() > 0.5f, what + ": Bypass stays on");
}

/** What has come since is at its default: one compressor, its Auto Gain as it was. */
void expectNothingNew (StCompProcessor& p, const Released& rel, const juce::String& what)
{
    Tally t (what + ": parameters added since the release are at their default");
    for (int i = (int) rel.params.size(); i < p.getParameters().size(); ++i)
        if (auto* q = ranged (p.getParameters()[i])) t.add (std::abs (q->getValue() - q->getDefaultValue()) < 1.0e-6f, q->paramID);
    check (p.getNumSlotsOn() == 1 && ! p.isParallel(), what + ": one compressor");
}

double plainTolerance (double value, const juce::RangedAudioParameter& q)
{
    const auto& range = q.getNormalisableRange();
    const bool aroundZero = range.start <= 0.0f;
    return kPlainTolerance * juce::jmax (std::abs (value), aroundZero ? (double) (range.end - range.start) : 0.0);
}

/** Opens the editor the way a host does (at the session's size), draws it, lets it run, draws it again. Nothing may change:
    not the saved parameters (to the last digit), not the undo history. Then it closes again. */
void openEditor (StCompProcessor& p, const juce::String& what)
{
    const auto before = Saved (save (p));
    const bool undoBefore = p.undoManager.canUndo();
    {
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        juce::Image img (juce::Image::ARGB, juce::jlimit (1, 4000, ed->getWidth()), juce::jlimit (1, 4000, ed->getHeight()), true);
        for (int i = 0; i < 2; ++i)
        {
            { juce::Graphics g (img); ed->paintEntireComponent (g, true); }
            st::pumpMessages (0.03);
        }
        const auto it = before.ui.find ("sidechainOpen");
        const bool open = it != before.ui.end() && it->second.getIntValue() != 0;
        auto* e = dynamic_cast<StCompEditor*> (ed.get());
        check (e != nullptr && (e->getSidechainPopover() != nullptr) == open, what + ": the side-chain panel is " + (open ? "open" : "closed") + " as in the session");
    }
    check (Saved (save (p)).stateXml == before.stateXml, what + ": opening the editor leaves the saved parameters as they are");
    check (p.undoManager.canUndo() == undoBefore, what + ": opening the editor adds nothing to undo");
}

juce::AudioChannelSet channelSet (int n) { return n == 0 ? juce::AudioChannelSet::disabled() : juce::AudioChannelSet::canonicalChannelSet (n); }

void prepare (StCompProcessor& p, double rate = 48000.0, int block = 512, int channels = 2, int sidechain = 0)
{
    juce::AudioProcessor::BusesLayout layout;
    layout.inputBuses.add (channelSet (channels));
    layout.inputBuses.add (channelSet (sidechain));
    layout.outputBuses.add (channelSet (channels));
    check (p.setBusesLayout (layout) && p.getTotalNumInputChannels() == channels + sidechain, "channels " + juce::String (channels) + " + " + juce::String (sidechain));
    p.setRateAndBufferSizeDetails (rate, block);
    p.prepareToPlay (rate, block);
}

//==============================================================================
/** What hosts key automation on: IDs, order, names, steps, defaults, texts. */
void testParameters (const Released& rel)
{
    std::cout << "  parameters\n";
    check (JucePlugin_ManufacturerCode == 0x53744175 && JucePlugin_PluginCode == 0x5374636d && JucePlugin_IsSynth == 0,
           "plug-in identity ('Stcm' 'StAu', an effect): hosts find the plug-in of an old session by it");
    check (juce::String (JucePlugin_Name) == "ST Comp" && juce::String (JucePlugin_Manufacturer) == "Stokarski Studios", "plug-in and company name (also the preset folder)");

    auto pOwner = std::make_unique<StCompProcessor>();
    auto& p = *pOwner;
    check (p.getBusCount (true) == 2 && p.getBusCount (false) == 1 && p.getBus (true, 1)->getName() == "Sidechain" && ! p.getBus (true, 1)->isEnabledByDefault(),
           "a main input and output and a side chain that is off by default");
    const auto& params = p.getParameters();
    check (params.size() >= (int) rel.params.size(), "the 28 released parameters and what came after them, now " + juce::String (params.size()));
    Tally order ("same parameters at the same index"), names ("parameter names"), steps ("number of steps"), defaults ("defaults"),
          text ("text at fixed points of the range"), typed ("text typed in"), choices ("choices"), hostIds ("host IDs (VST3 / AU automation)"),
          labels ("units"), automatable ("automatable");
    for (size_t i = 0; i < rel.params.size(); ++i)
    {
        const auto& r = rel.params[i];
        auto* q = (int) i < params.size() ? ranged (params[(int) i]) : nullptr;
        order.add (q != nullptr && q->paramID == r.id, r.id + " -> " + (q != nullptr ? q->paramID : juce::String ("nothing")));
        q = p.apvts.getParameter (r.id);   // the rest by ID, so that one moved parameter isn't 200 errors
        hostIds.add (q != nullptr && hostIdOf (q->paramID) == r.hostId, r.id);
        if (q == nullptr) continue;
        names.add (q->getName (200) == r.name, r.id + " \"" + q->getName (200) + "\", was \"" + r.name + "\"");
        labels.add (q->getLabel() == r.label, r.id);
        automatable.add (q->isAutomatable() == r.automatable, r.id);
        steps.add (stepsOf (*q) == r.steps, r.id + " has " + juce::String (stepsOf (*q)) + ", had " + juce::String (r.steps));
        defaults.isNear (q->getDefaultValue(), r.def, kValueTolerance, r.id);
        for (auto& [percent, t] : r.text)
        {
            text.add (q->getText ((float) percent * 0.01f, 200) == t, r.id + " at " + juce::String (percent) + "%: " + q->getText ((float) percent * 0.01f, 200) + ", was " + t);
            typed.isNear (q->getValueForText (t), r.typed.at (percent), kValueTolerance, r.id + " \"" + t + "\"");
        }
        if (r.steps > 0)
        {
            juce::StringArray c;
            for (int k = 0; k < stepsOf (*q); ++k) c.add (q->getText ((float) k / (float) juce::jmax (1, stepsOf (*q) - 1), 200));
            choices.add (c.joinIntoString ("|") == r.choices, r.id + ": " + c.joinIntoString ("|"));
        }
    }

    // Logic's parameter list is sorted by version hint, then ID
    struct Entry { juce::uint32 id; int hint; };
    std::vector<Entry> au;
    for (auto* q : params) au.push_back ({ hostIdOf (ranged (q)->paramID), q->getVersionHint() });
    std::sort (au.begin(), au.end(), [] (auto a, auto b) { return a.hint != b.hint ? a.hint < b.hint : a.id < b.id; });
    Tally list ("the AU's parameter list is the released one");
    for (size_t i = 0; i < rel.auList.size(); ++i)
        list.add (i < au.size() && au[i].id == rel.auList[i], "position " + juce::String ((int) i));
}

/** Normalised -> plain over the whole range: the sweep states hold the plain value of every parameter at each point. */
void testRanges (const Released& rel)
{
    std::cout << "  ranges\n";
    auto pOwner = std::make_unique<StCompProcessor>();
    auto& p = *pOwner;
    for (auto* v : versions)
    {
        Tally t (juce::String ("plain values across the range as in ") + v);
        for (int percent : { 0, 10, 25, 50, 75, 90, 100 })
        {
            const auto old = Saved (session (v, "sweep" + juce::String (percent).paddedLeft ('0', 3))).plain;
            for (auto& r : rel.params)
            {
                auto* q = p.apvts.getParameter (r.id);
                const auto it = old.find (r.id);
                if (q == nullptr || it == old.end()) { t.add (false, r.id + " missing"); continue; }
                t.isNear (q->convertFrom0to1 ((float) percent * 0.01f), it->second, plainTolerance (it->second, *q), r.id + " at " + juce::String (percent) + "%");
            }
        }
        std::cout << "    " << v << ": " << t.count << " points, largest difference " << t.worst << "\n";
    }
}

/** Every saved state, the way hosts restore it: into a running instance or before playback is set up; then the editor opens. */
void testStates (const Released& rel)
{
    std::cout << "  states\n";
    double worstPlain = 0.0;
    auto expectPlain = [&worstPlain] (StCompProcessor& p, const Saved& old, const juce::String& what)
    {
        Tally t (what);
        for (auto& [id, plain] : old.plain)
            if (auto* q = p.apvts.getParameter (id)) t.isNear (q->convertFrom0to1 (q->getValue()), plain, plainTolerance (plain, *q), id);
        worstPlain = juce::jmax (worstPlain, t.worst);
    };

    for (auto* v : versions)
        for (auto& s : rel.states)
        {
            const auto name = juce::String (v) + " " + s;
            const auto& blob = session (v, s);
            const Saved old (blob);
            check (old.version == v && old.plain.size() == rel.params.size(), name + " is a session of that version");

            auto pOwner = std::make_unique<StCompProcessor>();
            auto& p = *pOwner;
            prepare (p);
            load (p, blob);
            expectValues (p, rel, s, name + " loads with the old values", kValueTolerance);
            expectUi (p.uiState, old, name);
            st::pumpMessages (0.02);   // stateRestored, the oversampling and latency change
            check (p.getLatencySamples() == rel.latency.at (s), name + " latency " + juce::String (p.getLatencySamples()) + ", was " + juce::String (rel.latency.at (s)));
            expectPlain (p, old, name + " plain values");
            expectNothingNew (p, rel, name);

            // opening the editor must not touch any of it
            openEditor (p, name);
            expectValues (p, rel, s, name + " unchanged after the editor was open", kValueTolerance);
            expectUi (p.uiState, old, name + " after the editor was open");
            check (p.getLatencySamples() == rel.latency.at (s), name + " latency after the editor was open");

            // save -> load -> save
            const auto again = save (p);
            const Saved a (again);
            auto qOwner = std::make_unique<StCompProcessor>();
            auto& q = *qOwner;
            load (q, again);   // before prepareToPlay this time
            prepare (q);
            st::pumpMessages (0.01);
            expectValues (q, rel, s, name + " after another save and load");
            expectUi (q.uiState, old, name + " after another save and load");
            expectPlain (q, old, name + " plain values after another save and load");
            check (q.getLatencySamples() == rel.latency.at (s), name + " latency when loaded before playback");
            check (a.plain.size() >= rel.params.size() && std::all_of (rel.params.begin(), rel.params.end(), [&a] (auto& r) { return a.plain.count (r.id) == 1; }), name + " saves every parameter");
            check (a.presetName == old.presetName && a.presetIndex == old.presetIndex, name + " keeps its preset");

            // what the AU saved
            auto auOwner = std::make_unique<StCompProcessor>();
            auto& au = *auOwner;
            const auto& auBlob = saved (v, s + ".au");
            load (au, auBlob);
            check (Saved (auBlob).version == v, name + " (AU) is a session of that version");
            expectValues (au, rel, s, name + " (AU) loads with the old values");
            expectUi (au.uiState, old, name + " (AU)");
            st::pumpMessages (0.005);
        }
    std::cout << "    largest plain difference to the session files " << worstPlain << "\n";

    // one instance, one session after another: nothing of the previous one stays
    {
        auto pOwner = std::make_unique<StCompProcessor>();
        auto& p = *pOwner;
        prepare (p);
        for (auto* s : { "dense", "default", "sweep100", "external", "dense_audible", "default", "style06", "preset_b" })
        {
            load (p, session ("0.1.1", s));
            st::pumpMessages (0.02);
            expectValues (p, rel, s, juce::String (s) + " loaded over another session");
            check (p.getLatencySamples() == rel.latency.at (s), juce::String (s) + " loaded over another session: latency");
        }
    }

    // the fixtures have what they stand for
    for (auto* v : versions)
    {
        const auto isDefault = [&] (const Released::Param& r, const char* state) { return std::abs (r.values.at (state) - r.def) < 1.0e-4; };
        check (std::none_of (rel.params.begin(), rel.params.end(), [&] (auto& r) { return isDefault (r, "dense"); }), "the dense session leaves nothing at its default");
        std::set<int> styles, characters, modes, qualities;
        for (auto& s : rel.states)
            if (s.startsWith ("style") || s.startsWith ("mix"))
            {
                auto plain = Saved (session (v, s)).plain;
                styles.insert ((int) plain["style"]);
                characters.insert ((int) plain["character"]);
                modes.insert ((int) plain["channel_mode"]);
                qualities.insert ((int) plain["oversampling"]);
            }
        check (styles.size() == 13 && characters.size() == 6 && modes.size() == 6 && qualities.size() == 4, "every style, character, channel mode and quality has a session");
        const auto ui = Saved (session (v, "ui_24_2")).ui;
        check (ui.at ("sidechainOpen") == "1" && ui.at ("displayRange") == "24.0" && ui.at ("displaySeconds") == "2.0", "a session has the side chain open and its own display range and time");
    }
}

/** The preset of a session, user presets saved by the old versions, factory presets. */
void testPresets (const Released& rel)
{
    std::cout << "  presets\n";
    for (auto* v : versions)
    {
        auto pOwner = std::make_unique<StCompProcessor>();
        auto& p = *pOwner;
        load (p, session (v, "preset_b"));
        st::pumpMessages (0.02);
        check (p.presets.getCurrentName() == "Vocal Opto Smooth", juce::String (v) + " session keeps its preset name");
        const int i = p.presets.getCurrentIndex();
        check (juce::isPositiveAndBelow (i, (int) p.presets.getPresets().size()) && p.presets.getPresets()[(size_t) i].name == "Vocal Opto Smooth",
               juce::String (v) + " session finds its factory preset again");

        for (auto [file, state, name] : { std::array { "user", "preset_saved", "Vocal Opto Smooth" }, std::array { "user_full", "ui_60_16", "My Comp" } })
        {
            const auto what = juce::String (v) + " user preset \"" + name + "\"";
            juce::TemporaryFile temp (".stpreset");
            const auto& preset = saved (v, juce::String (file) + ".stpreset");
            temp.getFile().replaceWithData (preset.getData(), preset.getSize());
            auto qOwner = std::make_unique<StCompProcessor>();
            auto& q = *qOwner;
            load (q, session (v, "ui_24_2"));   // what was there before must not shine through
            st::pumpMessages (0.01);
            q.param (stcomp::ids::bypass).setValueNotifyingHost (1.0f);
            check (q.presets.loadPresetFile (temp.getFile()), what + " loads");
            expectPreset (q, rel, state, what + " has the old values");
            expectNothingNew (q, rel, what);
            expectUi (q.uiState, Saved (session (v, "ui_24_2")), what + " leaves the window alone");
            check (q.presets.getCurrentName() == name, what + " name");
        }
        st::pumpMessages (0.01);
    }

    // factory presets: same place, same name, same values
    auto pOwner = std::make_unique<StCompProcessor>();
    auto& p = *pOwner;
    check (p.presets.getPresets().size() >= rel.presets.size() + 1, "no factory preset is missing");
    for (auto& [index, preset] : rel.presets)
    {
        load (p, session ("0.1.1", "dense"));
        st::pumpMessages (0.005);
        p.param (stcomp::ids::bypass).setValueNotifyingHost (1.0f);
        const auto& list = p.presets.getPresets();
        const bool there = index < (int) list.size() && list[(size_t) index].isFactory && list[(size_t) index].name == preset.name;
        check (there, "factory preset " + juce::String (index) + " is " + preset.name);
        if (! there || ! p.presets.loadPreset (index)) continue;
        Tally t ("factory preset " + preset.name);
        for (auto& r : rel.params)
        {
            auto* q = p.apvts.getParameter (r.id);
            const auto it = preset.values.find (r.id);
            if (q == nullptr) t.add (false, r.id + " is gone");
            // what isn't as released: Bypass stays as it is, and Init begins with the channels linked by half, as a new instance does
            else if (r.id == stcomp::ids::bypass) t.add (q->getValue() > 0.5f, "Bypass doesn't stay on");
            else if (preset.name == "Init" && r.id == "stereo_link") t.isNear (q->convertFrom0to1 (q->getValue()), 50.0, 1.0e-4, r.id);
            else if (it == preset.values.end()) t.isNear (q->getValue(), r.def, kReloadTolerance, r.id);
            else t.isNear (q->convertFrom0to1 (q->getValue()), it->second, plainTolerance (it->second, *q), r.id);
        }
    }
}

/** User presets of the old versions turn up in the list. Writes to the home folder, so it only runs in a spare one:
    CFFIXED_USER_HOME=<empty folder>. */
void testPresetFolder (const Released& rel)
{
   #if JUCE_MAC
    const auto presetRoot = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Audio/Presets");
    if (juce::SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty() || presetRoot.exists())
    {
        std::cout << "  preset folder: skipped (set CFFIXED_USER_HOME to an empty folder)\n";
        return;
    }
    std::cout << "  preset folder\n";
    const auto& preset = saved ("0.1.0", "user_full.stpreset");
    const auto folder = presetRoot.getChildFile ("Stokarski Studios/ST Comp");   // where 0.1.0 and 0.1.1 saved it
    folder.createDirectory();
    folder.getChildFile ("My Comp.stpreset").replaceWithData (preset.getData(), preset.getSize());
    {
        auto pOwner = std::make_unique<StCompProcessor>();
        auto& p = *pOwner;
        load (p, session ("0.1.0", "ui_60_16"));   // refers to that preset
        st::pumpMessages (0.02);
        const int i = p.presets.getCurrentIndex();
        const bool found = juce::isPositiveAndBelow (i, (int) p.presets.getPresets().size()) && p.presets.getPresets()[(size_t) i].name == "My Comp";
        check (found, "a session finds its user preset in the old versions' folder");
        load (p, session ("0.1.0", "dense"));
        p.param (stcomp::ids::bypass).setValueNotifyingHost (1.0f);
        check (found && p.presets.loadPreset (i), "it loads from the list");
        expectPreset (p, rel, "ui_60_16", "user preset from the old versions' folder");
    }
    presetRoot.deleteRecursively();   // the one made above, in the spare home
   #else
    juce::ignoreUnused (rel);
   #endif
}

/** Missing, unknown and broken parts of a state. */
void testOddStates (const Released& rel)
{
    std::cout << "  incomplete and odd states\n";
    const juce::String state ("ui_24_2");
    const auto& source = session ("0.1.1", state);
    auto edited = [&source] (const std::function<void (juce::XmlElement&)>& edit)
    {
        auto xml = juce::AudioProcessor::getXmlFromBinary (source.getData(), (int) source.getSize());
        if (xml != nullptr) edit (*xml);
        juce::MemoryBlock mb;
        if (xml != nullptr) juce::AudioProcessor::copyXmlToBinary (*xml, mb);
        return mb;
    };
    auto expectIntact = [&] (const juce::String& what, const std::function<void (juce::XmlElement&)>& edit)
    {
        auto pOwner = std::make_unique<StCompProcessor>();
        auto& p = *pOwner;
        load (p, edited (edit));
        st::pumpMessages (0.01);
        openEditor (p, what);
        expectValues (p, rel, state, what, kValueTolerance);
    };

    expectIntact ("no UI state", [] (juce::XmlElement& x) { x.deleteAllChildElementsWithTagName ("UI"); });
    expectIntact ("empty UI state", [] (juce::XmlElement& x) { x.getChildByName ("UI")->removeAllAttributes(); });
    expectIntact ("no version", [] (juce::XmlElement& x) { x.removeAttribute ("version"); });
    expectIntact ("unknown UI properties, children and parameters", [] (juce::XmlElement& x)
    {
        auto* ui = x.getChildByName ("UI");
        ui->setAttribute ("fromTheFuture", "yes");
        ui->createNewChildElement ("Panel")->setAttribute ("open", 1);
        auto* p = x.getChildByName ("STATE")->createNewChildElement ("PARAM");
        p->setAttribute ("id", "unknown");
        p->setAttribute ("value", 0.5);
        x.getChildByName ("STATE")->createNewChildElement ("SOMETHING");
        x.createNewChildElement ("ELSE");
    });
    // the display settings with every choice of the footer's menus
    for (auto* range : { "24.0", "36.0", "48.0", "60.0" })
        for (auto* seconds : { "2.0", "4.0", "8.0", "16.0" })
        {
            const auto what = juce::String ("display ") + range + " dB, " + seconds + " s";
            const auto blob = edited ([&] (juce::XmlElement& x)
            {
                x.getChildByName ("UI")->setAttribute ("displayRange", range);
                x.getChildByName ("UI")->setAttribute ("displaySeconds", seconds);
            });
            auto pOwner = std::make_unique<StCompProcessor>();
            auto& p = *pOwner;
            load (p, blob);
            openEditor (p, what);
            expectUi (p.uiState, Saved (blob), what);
        }

    // a parameter the state doesn't have is at its default
    {
        const juce::StringArray missing { "threshold", "style", "sc_low_cut", "oversampling" };
        auto pOwner = std::make_unique<StCompProcessor>();
        auto& p = *pOwner;
        load (p, edited ([&] (juce::XmlElement& x)
        {
            auto* s = x.getChildByName ("STATE");
            for (auto& id : missing) s->removeChildElement (s->getChildByAttribute ("id", id), true);
        }));
        expectValues (p, rel, state, "state with missing parameters: the others", kValueTolerance, missing);
        Tally t ("missing parameters are at their default in a new instance");
        for (auto& id : missing) t.isNear (p.param (id).getValue(), p.param (id).getDefaultValue(), kValueTolerance, id);
    }

    // garbage changes nothing
    {
        auto pOwner = std::make_unique<StCompProcessor>();
        auto& p = *pOwner;
        load (p, source);
        juce::MemoryBlock half (source.getData(), source.getSize() / 2), zeros (256, true);
        load (p, half);
        load (p, zeros);
        load (p, {});
        expectValues (p, rel, state, "a broken state leaves the instance as it was", kValueTolerance);
    }
    st::pumpMessages (0.02);
}

//==============================================================================
/** Loads a session into a running, new instance, starts playback again and plays the reference signal. */
compat::Rendered render (const compat::RenderSpec& spec, const juce::MemoryBlock& state, bool editorOpen, int& latency)
{
    auto pOwner = std::make_unique<StCompProcessor>();
    auto& p = *pOwner;
    juce::AudioBuffer<float> buf (spec.channels + spec.sidechain, spec.block);
    juce::MidiBuffer midi;
    auto silence = [&] (int blocks) { for (int i = 0; i < blocks; ++i) { buf.clear(); p.processBlock (buf, midi); } };
    prepare (p, spec.rate, spec.block, spec.channels, spec.sidechain);
    silence (2);
    load (p, state);
    silence (2);
    st::pumpMessages (0.03);
    silence (2);
    std::unique_ptr<juce::AudioProcessorEditor> ed (editorOpen ? p.createEditor() : nullptr);
    p.releaseResources();
    p.prepareToPlay (spec.rate, spec.block);
    auto out = compat::play (spec, [&] (juce::AudioBuffer<float>& b, int index)
                             {
                                 p.processBlock (b, midi);
                                 if (editorOpen && index % 16 == 0) st::pumpMessages (0.005);
                             },
                             [&p] (const char* id, float v) { p.param (id).setValueNotifyingHost (v); });
    latency = p.getLatencySamples();
    return out;
}

/** The same samples come out as from the released binary: every block on the same CPU type, else the kept pieces closely. */
/** The difference of two renders in dB against the first. */
double difference (const std::vector<float>& a, const std::vector<float>& b)
{
    double sum = 0.0, diff = 0.0;
    for (size_t i = 0; i < juce::jmin (a.size(), b.size()); ++i)
    {
        sum += (double) a[i] * a[i];
        diff += ((double) b[i] - a[i]) * ((double) b[i] - a[i]);
    }
    return a.size() != b.size() ? 999.0 : diff > 0.0 ? 10.0 * std::log10 (diff / juce::jmax (1.0e-20, sum)) : -999.0;
}

void testSound (const Released& rel)
{
    std::cout << "  sound (with a tolerance)\n";
    const auto samples = table ("renders.f32");
    size_t offset = 0;
    int identical = 0, blocks = 0;
    for (auto& spec : compat::renderSpecs())
    {
        const auto it = rel.renders.find (spec.name);
        if (it == rel.renders.end()) continue;   // reported above
        const auto length = (size_t) (spec.channels * compat::kKeptSamples) * std::size (compat::kKeptBlocks);
        const auto* old = static_cast<const float*> (samples.getData()) + offset;
        offset += length;
        const bool enough = offset * sizeof (float) <= samples.getSize();
        check (enough, juce::String (spec.name) + ": samples of the reference");
        if (! enough) continue;

        std::vector<float> other;   // the same session from the other version, window closed
        for (auto* v : versions)
        {
            const bool editorOpen = juce::String (v) == "0.1.1";   // an open window must not change the sound either
            const auto what = juce::String (spec.name) + " from " + v + (editorOpen ? " (editor open)" : "");
            int latency = 0;
            const auto now = render (spec, session (v, spec.state), editorOpen, latency);
            if (! spec.automation)   // there the message thread may still have the last lookahead to report
                check (latency == it->second.latency, what + " latency " + juce::String (latency) + ", was " + juce::String (it->second.latency));
            const bool sameLength = now.kept.size() == length && now.hashes.size() == it->second.hashes.size();
            check (sameLength, what + ": length of the reference");
            if (! sameLength) continue;

            if (! other.empty() && ! spec.automation) check (difference (other, now.kept) < kSoundToleranceDb, what + " sounds the same as from the other version: " + juce::String (difference (other, now.kept), 1) + " dB off");
            other = now.kept;

            double sum = 0.0, diff = 0.0, power = 0.0;
            for (size_t i = 0; i < length; ++i)
            {
                power += (double) now.kept[i] * now.kept[i];
                sum += (double) old[i] * old[i];
                diff += ((double) now.kept[i] - old[i]) * ((double) now.kept[i] - old[i]);
            }
            check (sum > 0.0, what + ": the reference isn't silent");
            const double db = diff > 0.0 ? 10.0 * std::log10 (diff / juce::jmax (1.0e-20, sum)) : -999.0;
            int same = 0, first = -1;
            for (int b = 0; b < compat::kRenderBlocks; ++b)
            {
                if (now.hashes[(size_t) b] == it->second.hashes[(size_t) b]) ++same;
                else if (first < 0) first = b;
            }
            identical += same;
            blocks += compat::kRenderBlocks;
            const auto result = juce::String (same) + " of " + juce::String (compat::kRenderBlocks) + " blocks identical"
                                + (first >= 0 ? ", first difference in block " + juce::String (first) + ", kept samples " + juce::String (db, 1) + " dB off" : juce::String());
            std::cout << "    " << what << ": " << result << ", level " << juce::String (10.0 * std::log10 (juce::jmax (1.0e-20, power) / juce::jmax (1.0e-20, sum)), 2) << " dB\n";
            const double level = 10.0 * std::log10 (juce::jmax (1.0e-20, power) / juce::jmax (1.0e-20, sum));
            if (uncoloured (spec.name)) check (db < kSoundToleranceDb, what + " sounds as before: " + result);
            else                        check (std::abs (level) < (isTape (spec.name) ? kTapeLoudnessToleranceDb : kLoudnessToleranceDb), what + " is as loud as before: " + juce::String (level, 2) + " dB");
        }
    }
    comparisons += blocks;
    check (offset * sizeof (float) == samples.getSize(), "no reference samples left over");
    std::cout << "    " << identical << " of " << blocks << " blocks identical\n";
}

//==============================================================================
#if JUCE_MAC
/** A released AU, loaded from its bundle (not the installed one). */
struct OldAu
{
    AudioUnit unit = nullptr;
    juce::AudioBuffer<float> in { 2, 512 }, out { 2, 512 };
    Float64 time = 0;

    explicit OldAu (const juce::File& component)
    {
        auto* lib = dlopen (component.getChildFile ("Contents/MacOS/ST Comp").getFullPathName().toRawUTF8(), RTLD_NOW | RTLD_LOCAL);
        if (lib == nullptr) return;
        const auto factory = (AudioComponentFactoryFunction) dlsym (lib, "ST_CompAUFactory");
        if (factory == nullptr) return;
        const AudioComponentDescription d { kAudioUnitType_Effect, 'Stcm', 'StAu', 0, 0 };
        static UInt32 version = 1;   // one registration (in this process only) per name and version
        CFStringRef name = ("Released: ST Comp " + juce::String (version)).toCFString();
        const auto c = AudioComponentRegister (&d, name, version++, factory);
        CFRelease (name);
        if (c == nullptr || AudioComponentInstanceNew (c, &unit) != noErr) return;
        const Float64 rate = 48000.0;
        for (auto scope : { kAudioUnitScope_Input, kAudioUnitScope_Output }) AudioUnitSetProperty (unit, kAudioUnitProperty_SampleRate, scope, 0, &rate, sizeof (rate));
        const UInt32 frames = 512;
        AudioUnitSetProperty (unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &frames, sizeof (frames));
        const AURenderCallbackStruct cb { pull, this };
        AudioUnitSetProperty (unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof (cb));
        AudioUnitInitialize (unit);
    }
    ~OldAu() { if (unit != nullptr) { AudioUnitUninitialize (unit); AudioComponentInstanceDispose (unit); } }

    static OSStatus pull (void* self, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 n, AudioBufferList* l)
    {
        auto& a = *static_cast<OldAu*> (self);
        for (UInt32 c = 0; c < l->mNumberBuffers; ++c)
        {
            if (l->mBuffers[c].mData == nullptr) l->mBuffers[c].mData = a.in.getWritePointer ((int) c);
            else memcpy (l->mBuffers[c].mData, a.in.getReadPointer ((int) c), n * sizeof (float));
        }
        return noErr;
    }
    void process()
    {
        struct { AudioBufferList l; ::AudioBuffer second; } list;
        list.l.mNumberBuffers = 2;
        for (int c = 0; c < 2; ++c) list.l.mBuffers[c] = { 1, 512 * sizeof (float), out.getWritePointer (c) };
        AudioTimeStamp ts {};
        ts.mSampleTime = time;
        ts.mFlags = kAudioTimeStampSampleTimeValid;
        time += 512;
        AudioUnitRenderActionFlags flags = 0;
        if (AudioUnitRender (unit, &flags, &ts, 0, 512, &list.l) != noErr) { out.clear(); return; }
        for (int c = 0; c < 2; ++c)
            if (list.l.mBuffers[c].mData != out.getWritePointer (c)) out.copyFrom (c, 0, static_cast<const float*> (list.l.mBuffers[c].mData), 512);
    }
    compat::Rendered render (const compat::RenderSpec& spec)
    {
        AudioUnitUninitialize (unit);
        AudioUnitInitialize (unit);
        return compat::play (spec, [this] (juce::AudioBuffer<float>& b, int)
        {
            for (int c = 0; c < 2; ++c) in.copyFrom (c, 0, b, c, 0, 512);
            process();
            for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, out, c, 0, 512);
        }, [] (const char*, float) {});
    }

    /** The state it would give Logic to save. */
    juce::MemoryBlock save() const
    {
        juce::MemoryBlock mb;
        CFPropertyListRef info = nullptr;
        UInt32 size = sizeof (info);
        if (AudioUnitGetProperty (unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &info, &size) != noErr) return mb;
        if (const auto own = (CFDataRef) CFDictionaryGetValue ((CFDictionaryRef) info, CFSTR ("jucePluginState")))
            mb.append (CFDataGetBytePtr (own), (size_t) CFDataGetLength (own));
        CFRelease (info);
        return mb;
    }
    bool load (const juce::MemoryBlock& mb) const
    {
        CFPropertyListRef info = nullptr;
        UInt32 size = sizeof (info);
        if (AudioUnitGetProperty (unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &info, &size) != noErr) return false;
        CFMutableDictionaryRef d = CFDictionaryCreateMutableCopy (nullptr, 0, (CFDictionaryRef) info);
        CFDataRef data = CFDataCreate (nullptr, static_cast<const UInt8*> (mb.getData()), (CFIndex) mb.getSize());
        CFDictionarySetValue (d, CFSTR ("jucePluginState"), data);
        CFPropertyListRef edited = d;
        const auto result = AudioUnitSetProperty (unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &edited, sizeof (edited));
        CFRelease (data);
        CFRelease (d);
        CFRelease (info);
        return result == noErr;
    }
    double get (const Released::Param& r) const   // normalised; a choice comes back as a step number
    {
        AudioUnitParameterValue v = -1.0f;
        AudioUnitGetParameter (unit, r.hostId, kAudioUnitScope_Global, 0, &v);
        return r.steps > 1 ? v / (float) (r.steps - 1) : v;
    }
    int latency() const
    {
        Float64 seconds = -1.0;
        UInt32 size = sizeof (seconds);
        AudioUnitGetProperty (unit, kAudioUnitProperty_Latency, kAudioUnitScope_Global, 0, &seconds, &size);
        return juce::roundToInt (seconds * 48000.0);
    }
};

/** Side by side with the released versions: the same files saved, sessions of this build open there as they were (going back),
    and random settings are as loud in both. Needs dist/. */
void testOldBinaries (const Released& rel)
{
    for (auto* v : versions)
    {
        juce::File au;
        for (auto dir = juce::File (__FILE__).getParentDirectory(); dir != dir.getParentDirectory() && ! au.exists(); dir = dir.getParentDirectory())
            if (const auto f = dir.getChildFile ("dist/ST Comp " + juce::String (v) + "/ST Comp.component"); f.isDirectory()) au = f;
        if (! au.exists()) { std::cout << "  side by side with " << v << ": skipped (no dist/ST Comp " << v << ")\n"; continue; }

        std::cout << "  side by side with " << v << " (" << au.getFullPathName() << ")\n";
        OldAu old (au);
        check (old.unit != nullptr, juce::String (v) + " AU loads");
        if (old.unit == nullptr) continue;
        check (Saved (old.save()).version == v, juce::String (v) + " AU is that version");

        // the same sessions one after another into one old and one new instance: the same file comes out, to the last digit
        {
            auto pOwner = std::make_unique<StCompProcessor>();
            auto& p = *pOwner;
            Tally t (juce::String (v) + " and this build save the same numbers");
            auto both = [&] (const juce::String& step, const juce::MemoryBlock& toOld, const juce::MemoryBlock& toNew)
            {
                check (old.load (toOld), juce::String (v) + " loads " + step);
                load (p, toNew);
                st::pumpMessages (0.01);
                const auto a = old.save(), b = save (p);
                const Saved was (a), now (b);
                for (auto& [id, value] : was.plain)
                {
                    auto* q = p.apvts.getParameter (id);
                    const auto it = now.plain.find (id);
                    if (q == nullptr || it == now.plain.end()) t.add (false, step + " " + id + " is gone");
                    else t.isNear (it->second, value, sameArithmetic ? 0.0 : plainTolerance (value, *q), step + " " + id);
                }
                return std::pair { a, b };
            };
            for (auto& s : rel.states)
            {
                const auto& blob = session (v, s);
                const auto [a, b] = both (s, blob, blob);
                both ("default", session (v, "default"), session (v, "default"));
                both (s + " saved again", a, b);
            }
        }

        for (auto& s : rel.states)
        {
            const auto what = juce::String (v) + " with the new " + s + " session";
            auto pOwner = std::make_unique<StCompProcessor>();
            auto& p = *pOwner;
            load (p, session ("0.1.1", s));
            st::pumpMessages (0.005);
            openEditor (p, what);   // adds this build's own editor state
            const auto blob = save (p);
            const Saved now (blob);
            check (old.load (blob), what + " takes it");
            st::pumpMessages (0.02);
            {
                Tally t (what + " has the same values");
                for (auto& r : rel.params)
                    if (auto* q = p.apvts.getParameter (r.id)) t.isNear (old.get (r), q->getValue(), kReloadTolerance, r.id);
            }
            const Saved back (old.save());
            check (back.presetName == now.presetName, what + " shows the same preset name");
            {
                Tally t (what + " has the same editor state");
                t.add (true, {});
                for (auto& [name, value] : now.ui) t.add (back.ui.count (name) > 0 && back.ui.at (name) == value, name);
            }
            check (old.latency() == rel.latency.at (s), what + " latency " + juce::String (old.latency()) + ", was " + juce::String (rel.latency.at (s)));
        }

        // random settings of everything but Bypass and Listen, the same session in both. The AU always has a side chain, silent here.
        const compat::RenderSpec spec { "random", "", 48000.0, 512, 2, 2, true, false };
        juce::Random random (4711);
        Tally sound (juce::String (v) + " and this build are as loud with random settings"), latencies (juce::String (v) + " and this build report the same latency with random settings");
        int silent = 0;
        for (int i = 0; i < 40; ++i)
        {
            auto pOwner = std::make_unique<StCompProcessor>();
            auto& p = *pOwner;
            for (auto& r : rel.params) p.param (r.id).setValueNotifyingHost (random.nextFloat());
            p.param ("auto_gain_mode").setValueNotifyingHost (0.0f);       // (a new instance measures; the released one can't)
            p.param ("style").setValueNotifyingHost ((float) (i % 13) / 12.0f);
            for (auto* id : { "bypass", "sc_listen" }) p.param (id).setValueNotifyingHost (0.0f);
            p.param ("sc_external").setValueNotifyingHost (i % 8 == 7 ? 1.0f : 0.0f);
            const auto blob = save (p);
            old.load (blob);
            st::pumpMessages (0.02);
            int latency = 0;
            const auto now = render (spec, blob, false, latency);
            const auto was = old.render (spec);
            const auto name = "setting " + juce::String (i);
            latencies.isNear (latency, old.latency(), 0.0, name);
            if (was.peak < 1.0e-4f) ++silent;
            // most styles have a colour of their own: loudness, as in testSound
            auto loudness = [] (const std::vector<float>& x) { double sum = 1.0e-12; for (auto y : x) sum += (double) y * y; return 10.0 * std::log10 (sum); };
            const bool tape = (stcomp::Character) juce::roundToInt (p.apvts.getRawParameterValue ("character")->load()) == stcomp::Character::tape;
            sound.isNear (loudness (now.kept), loudness (was.kept), tape ? kTapeLoudnessToleranceDb : kLoudnessToleranceDb, name);
        }
        check (silent == 0, "the random settings can be heard");
    }
}
#endif
} // namespace

/** Returns the number of failures; adds the number of checks to `numChecks`. Needs a ScopedJuceInitialiser_GUI. */
int runStateCompat (int& numChecks)
{
    std::cout << std::unitbuf << "State compatibility with released versions\n";   // shown up to the end even if something crashes
    checks = failures = comparisons = 0;
    const Released released;
    testParameters (released);
    testRanges (released);
    testStates (released);
    testPresets (released);
    testPresetFolder (released);
    testOddStates (released);
    testSound (released);
   #if JUCE_MAC
    testOldBinaries (released);
   #endif
    std::cout << "  " << checks << " checks (" << comparisons << " single comparisons), " << failures << " failures\n";
    numChecks += checks;
    return failures;
}
