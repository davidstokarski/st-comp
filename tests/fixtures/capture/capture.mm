// Captures saved states, parameter tables and reference audio from a released ST Comp binary (hosted VST3 + AU).
//   CFFIXED_USER_HOME=<empty folder> capture <vst3> <au> <version> <outdir>
// The bundles are loaded where they are: nothing is installed or registered with the system (the AU's factory function
// is registered inside this process only).
// Presets, A / B and "Save" are clicks in the 0.1.x editor: a later editor needs other coordinates (look at <version>-editor-*.png).
#import <AppKit/AppKit.h>
#include <AudioToolbox/AudioToolbox.h>
#include <dlfcn.h>
#include <objc/runtime.h>
#define JUCE_DONT_DECLARE_PROJECTINFO 1
#include <JuceHeader.h>
#include "../../StateCompatShared.h"
#pragma clang diagnostic ignored "-Wnullable-to-nonnull-conversion"
using namespace juce;

static void pump (int ms) { MessageManager::getInstance()->runDispatchLoopUntil (ms); }
static void die (const String& s) { std::cout << "ERROR " << s << std::endl; _exit (1); }

//==============================================================================
struct Host
{
    std::unique_ptr<AudioPluginInstance> p;
    juce::AudioBuffer<float> buf;
    double rate; int block, main, key;
    Host (const String& path, double sr = 48000.0, int blockSize = 512, int channels = 2, int sidechain = 0) : rate (sr), block (blockSize), main (channels), key (sidechain)
    {
        static VST3PluginFormat fmt;
        OwnedArray<PluginDescription> d;
        fmt.findAllTypesForFile (d, path);
        if (d.isEmpty()) die ("no VST3 in " + path);
        uid = d[0]->createIdentifierString();
        desc = *d[0];
        String err;
        p = fmt.createInstanceFromDescription (*d[0], sr, block, err);
        if (p == nullptr) die (err);
        const auto set = [] (int n) { return n == 0 ? AudioChannelSet::disabled() : AudioChannelSet::canonicalChannelSet (n); };
        AudioProcessor::BusesLayout layout;
        layout.inputBuses.add (set (channels)); layout.inputBuses.add (set (sidechain)); layout.outputBuses.add (set (channels));
        if (! p->setBusesLayout (layout) || p->getTotalNumInputChannels() != channels + sidechain) die ("layout");
        p->prepareToPlay (sr, block);
        buf.setSize (channels + sidechain, block);
        run (2);
    }
    ~Host() { p->releaseResources(); p = nullptr; pump (30); }
    void run (int blocks) { MidiBuffer m; for (int i = 0; i < blocks; ++i) { buf.clear(); p->processBlock (buf, m); } }
    void settle() { run (2); pump (60); run (4); pump (40); run (2); }
    void set (int i, float v) { p->getParameters()[i]->setValue (v); }
    MemoryBlock component()   // the IComponent chunk: what the DAW stores and hands back
    {
        settle();
        MemoryBlock mb; p->getStateInformation (mb);
        auto xml = AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
        if (xml == nullptr) die ("host state");
        for (auto* e : xml->getChildIterator())
            if (e->hasTagName ("IComponent")) { MemoryBlock r; r.fromBase64Encoding (e->getAllSubText()); return r; }
        die ("no IComponent"); return {};
    }
    void load (const MemoryBlock& comp)
    {
        XmlElement root ("VST3PluginState");
        root.createNewChildElement ("IComponent")->addTextElement (comp.toBase64Encoding());
        MemoryBlock mb; AudioProcessor::copyXmlToBinary (root, mb);
        p->setStateInformation (mb.getData(), (int) mb.getSize());
        settle();
    }
    /** Playback from a cold start. */
    compat::Rendered render (const compat::RenderSpec& spec)
    {
        p->releaseResources(); p->prepareToPlay (rate, block);
        MidiBuffer m;
        return compat::play (spec, [&] (juce::AudioBuffer<float>& b, int) { p->processBlock (b, m); },
                             [&] (const char* id, float v)
                             {
                                 const auto hash = String ((uint32) (String (id).hashCode() & 0x7fffffff));
                                 for (auto* q : p->getParameters())
                                     if (dynamic_cast<HostedAudioProcessorParameter*> (q)->getParameterID() == hash) { q->setValue (v); return; }
                                 die ("no parameter " + String (id));
                             });
    }
    std::vector<float> values() { std::vector<float> v; for (auto* q : p->getParameters()) v.push_back (q->getValue()); return v; }
    String uid; PluginDescription desc;
};

//==============================================================================
static AudioComponent registerAu (const String& path)
{
    auto* h = dlopen ((path + "/Contents/MacOS/ST Comp").toRawUTF8(), RTLD_NOW | RTLD_LOCAL);
    if (h == nullptr) die (dlerror());
    auto f = (AudioComponentFactoryFunction) dlsym (h, "ST_CompAUFactory");
    if (f == nullptr) die ("no AU factory");
    AudioComponentDescription d { kAudioUnitType_Effect, 'Stcm', 'StAu', 0, 0 };
    return AudioComponentRegister (&d, CFSTR ("Compat: ST Comp"), 0x7fff0000, f);
}
struct Au
{
    AudioUnit u = nullptr;
    juce::AudioBuffer<float> in { 2, 512 }, out { 2, 512 };
    Float64 time = 0;
    Au (AudioComponent c)
    {
        if (AudioComponentInstanceNew (c, &u) != noErr) die ("AU new");
        Float64 sr = 48000.0;
        for (auto scope : { kAudioUnitScope_Input, kAudioUnitScope_Output }) AudioUnitSetProperty (u, kAudioUnitProperty_SampleRate, scope, 0, &sr, sizeof sr);
        UInt32 frames = 512; AudioUnitSetProperty (u, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &frames, sizeof frames);
        AURenderCallbackStruct cb { pull, this };
        AudioUnitSetProperty (u, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof cb);
        AudioUnitInitialize (u);
    }
    ~Au() { AudioUnitUninitialize (u); AudioComponentInstanceDispose (u); pump (30); }
    static OSStatus pull (void* self, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 n, AudioBufferList* l)
    {
        auto& a = *static_cast<Au*> (self);
        for (UInt32 c = 0; c < l->mNumberBuffers; ++c)
        {
            if (l->mBuffers[c].mData == nullptr) l->mBuffers[c].mData = a.in.getWritePointer ((int) c);
            else memcpy (l->mBuffers[c].mData, a.in.getReadPointer ((int) c), n * 4);
        }
        return noErr;
    }
    void process()
    {
        struct { AudioBufferList l; ::AudioBuffer second; } list;
        list.l.mNumberBuffers = 2;
        for (int c = 0; c < 2; ++c) list.l.mBuffers[c] = { 1, 512 * 4, out.getWritePointer (c) };
        AudioTimeStamp ts {}; ts.mSampleTime = time; ts.mFlags = kAudioTimeStampSampleTimeValid; time += 512;
        AudioUnitRenderActionFlags flags = 0;
        if (AudioUnitRender (u, &flags, &ts, 0, 512, &list.l) != noErr) die ("AU render");
        for (int c = 0; c < 2; ++c) if (list.l.mBuffers[c].mData != out.getWritePointer (c)) out.copyFrom (c, 0, (const float*) list.l.mBuffers[c].mData, 512);
    }
    void silence (int blocks) { in.clear(); for (int i = 0; i < blocks; ++i) process(); }
    compat::Rendered render (const compat::RenderSpec& spec)   // (its side chain has no input: the plug-in hears silence there)
    {
        AudioUnitUninitialize (u); AudioUnitInitialize (u);
        return compat::play (spec, [this] (juce::AudioBuffer<float>& b, int)
        {
            for (int c = 0; c < 2; ++c) in.copyFrom (c, 0, b, c, 0, 512);
            process();
            for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, out, c, 0, 512);
        }, [] (const char*, float) {});
    }
    NSMutableDictionary* info()
    {
        CFPropertyListRef pl = nullptr; UInt32 sz = sizeof pl;
        if (AudioUnitGetProperty (u, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &pl, &sz) != noErr) die ("ClassInfo");
        return [(__bridge NSDictionary*) pl mutableCopy];
    }
    MemoryBlock state() { NSData* d = info()[@"jucePluginState"]; return { d.bytes, d.length }; }
    void load (const MemoryBlock& mb)
    {
        auto* i = info(); i[@"jucePluginState"] = [NSData dataWithBytes: mb.getData() length: mb.getSize()];
        CFPropertyListRef pl = (__bridge CFPropertyListRef) i;
        if (AudioUnitSetProperty (u, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &pl, sizeof pl) != noErr) die ("set ClassInfo");
    }
    float get (UInt32 id) { float v = -99; AudioUnitGetParameter (u, id, kAudioUnitScope_Global, 0, &v); return v; }
    double latencySeconds() { Float64 l = -1; UInt32 s = sizeof l; AudioUnitGetProperty (u, kAudioUnitProperty_Latency, kAudioUnitScope_Global, 0, &l, &s); return l; }
    std::vector<AudioUnitParameterID> list()
    {
        UInt32 size = 0; AudioUnitGetPropertyInfo (u, kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0, &size, nullptr);
        std::vector<AudioUnitParameterID> ids (size / 4);
        AudioUnitGetProperty (u, kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0, ids.data(), &size);
        return ids;
    }
};

//==============================================================================
static std::unique_ptr<XmlElement> xmlOf (const MemoryBlock& mb) { return AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize()); }
static String innerXml (const MemoryBlock& mb) { auto x = xmlOf (mb); return x != nullptr ? x->toString() : String(); }
static MemoryBlock edited (const MemoryBlock& mb, std::function<void (XmlElement&)> edit)
{
    auto x = xmlOf (mb); if (x == nullptr) die ("state xml");
    edit (*x); MemoryBlock r; AudioProcessor::copyXmlToBinary (*x, r); return r;
}
static std::map<String, String> plainValues (const MemoryBlock& mb)
{
    std::map<String, String> m; auto x = xmlOf (mb);
    for (auto* e : x->getChildByName ("STATE")->getChildWithTagNameIterator ("PARAM")) m[e->getStringAttribute ("id")] = e->getStringAttribute ("value");
    return m;
}
static void write (const File& f, const void* data, size_t size)
{
    f.deleteFile(); FileOutputStream o (f); GZIPCompressorOutputStream z (o, 9, GZIPCompressorOutputStream::windowBitsGZIP); z.write (data, size); z.flush();
}
static void write (const File& f, const MemoryBlock& mb) { write (f, mb.getData(), mb.getSize()); }
static void write (const File& f, const String& s) { write (f, s.toRawUTF8(), s.getNumBytesAsUTF8()); }
static String csv (const String& s) { return "\"" + s.replace ("\"", "\"\"") + "\""; }

//==============================================================================
static NSView* pluginView (NSView* v)   // deepest JUCE view inside the host window
{
    NSView* best = nil;
    for (NSView* s in v.subviews) if (NSView* r = pluginView (s)) best = r;
    if (best != nil) return best;
    return [NSStringFromClass ([v class]) hasPrefix: @"JUCEView"] ? v : nil;
}
// the editor window stays off screen: tell JUCE's hit test that it is the one under the pointer
static NSInteger theWindow = 0;
static NSInteger windowAtPoint (id, SEL, NSPoint, NSInteger) { return theWindow; }
static void click (NSView* v, float x, float y)
{
    NSPoint p = NSMakePoint (x, y);
    if (! v.isFlipped) p.y = v.bounds.size.height - p.y;
    p = [v convertPoint: p toView: nil];
    auto ev = [&] (NSEventType t, int n) { return [NSEvent mouseEventWithType: t location: p modifierFlags: 0 timestamp: [[NSProcessInfo processInfo] systemUptime]
                                                  windowNumber: v.window.windowNumber context: nil eventNumber: 0 clickCount: n pressure: 1.0f]; };
    [v mouseMoved: ev (NSEventTypeMouseMoved, 0)]; pump (60);
    [v mouseDown: ev (NSEventTypeLeftMouseDown, 1)];   // nothing in between: the real pointer could take over
    [v mouseUp: ev (NSEventTypeLeftMouseUp, 1)]; pump (250);
}
static void picture (NSView* v, const File& f)
{
    if (auto* rep = [v bitmapImageRepForCachingDisplayInRect: v.bounds])
    {
        [v cacheDisplayInRect: v.bounds toBitmapImageRep: rep];
        [[rep representationUsingType: NSBitmapImageFileTypePNG properties: @{}] writeToFile: [NSString stringWithUTF8String: f.getFullPathName().toRawUTF8()] atomically: YES];
    }
}

//==============================================================================
int main (int argc, char** argv)
{
    if (argc < 5) die ("usage");
    ScopedJuceInitialiser_GUI gui;
    Process::setDockIconVisible (false);
    const String vst3 (argv[1]), au (argv[2]), ver (argv[3]);
    const File out { String (argv[4]) };
    out.createDirectory();
    if (SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty()) die ("set CFFIXED_USER_HOME to an empty folder (this tool saves a user preset)");

    auto h = std::make_unique<Host> (vst3);
    auto params = h->p->getParameters();
    const int n = params.size();   // the last one is the VST3 wrapper's own Bypass
    const auto defaults = h->values();
    std::cout << h->uid << " v" << h->desc.version << " params " << n << " latency " << h->p->getLatencySamples()
              << " in/out " << h->p->getTotalNumInputChannels() << "/" << h->p->getTotalNumOutputChannels() << std::endl;
    if (h->desc.version != ver) die ("this is version " + h->desc.version);

    StringArray names; for (auto* q : params) names.add (q->getName (200));
    auto idx = [&] (const String& nm) { const int i = names.indexOf (nm); if (i < 0) die ("no param " + nm); return i; };
    if (names[n - 1] != "Bypass") die ("last parameter is " + names[n - 1]);

    ZipFile::Builder sessions;
    auto pack = [&] (const String& name, const MemoryBlock& mb) { sessions.addEntry (new MemoryInputStream (mb, true), 9, name, Time (2026, 10, 28, 12, 0)); };
    const float pts[] = { 0.0f, 0.1f, 0.25f, 0.5f, 0.75f, 0.9f, 1.0f };
    std::vector<std::pair<String, MemoryBlock>> states;
    states.push_back ({ "default", h->component() });
    const auto defaultPlain = plainValues (states[0].second);
    if ((int) defaultPlain.size() != n - 1) die ("parameters in the state");
    const auto state = [&] (const String& name) -> const MemoryBlock& { for (auto& s : states) if (s.first == name) return s.second; die ("no state " + name); return states[0].second; };
    const auto fresh = [&] { h = nullptr; h = std::make_unique<Host> (vst3); params = h->p->getParameters(); };

    auto steps = [&] (int i) { return params[i]->getNumSteps() < 1000 ? params[i]->getNumSteps() : 0; };
    auto setText = [&] (const String& nm, const String& t) { const int i = idx (nm); h->set (i, params[i]->getValueForText (t)); };
    auto setStep = [&] (const String& nm, int k) { const int i = idx (nm); if (steps (i) < 2 || k >= steps (i)) die ("step of " + nm); h->set (i, (float) k / (float) (steps (i) - 1)); };

    // ---- every parameter away from its default
    auto dense = [&] (int seed)
    {
        Random r (seed);
        for (int i = 0; i < n - 1; ++i)
        {
            const int s = steps (i);
            float v;
            if (s > 1)
            {
                const int def = roundToInt (defaults[(size_t) i] * (float) (s - 1));
                int k = r.nextInt (s - 1); if (k >= def) ++k;      // any step but the default
                v = (float) k / (float) (s - 1);
            }
            else
                do v = r.nextFloat(); while (std::abs (v - defaults[(size_t) i]) < 0.02f);
            h->set (i, v);
        }
    };
    dense (20261);
    states.push_back ({ "dense", h->component() });
    {
        const auto plain = plainValues (state ("dense"));
        for (auto& [id, value] : defaultPlain) if (plain.at (id) == value) die ("dense leaves " + id + " at its default");
    }
    dense (20262);   // the same idea worth hearing
    setText ("Threshold", "-27.35"); setText ("Ratio", "5.4"); setText ("Knee", "8.2"); setText ("Range", "31.5"); setText ("Attack", "3.71"); setText ("Release", "137.2");
    setText ("Hold", "6.4"); setText ("Lookahead", "3.3"); setStep ("Style", 1); setStep ("Character", 2); setText ("Drive", "41"); setText ("Mix", "83"); setText ("Stereo Link", "64");
    setStep ("Channels", 1); setStep ("External Side Chain", 0); setStep ("Side-Chain Listen", 0); setText ("Side-Chain Gain", "4.2"); setText ("Side-Chain Low Cut", "140"); setText ("Side-Chain High Cut", "9200");
    setText ("Side-Chain Bell Freq", "3100"); setText ("Side-Chain Bell Gain", "7.5"); setText ("Side-Chain Bell Q", "1.9"); setText ("Input Gain", "2.5"); setText ("Output Gain", "-3.25");
    setStep ("Oversampling", 2); setStep ("Bypass", 0);
    states.push_back ({ "dense_audible", h->component() });

    // ---- the side chain: an external key, and what it sounds like (Listen)
    fresh();
    setStep ("Style", 5); setText ("Threshold", "-31"); setText ("Ratio", "9"); setText ("Attack", "0.8"); setText ("Release", "160"); setText ("Range", "24");
    setStep ("External Side Chain", 1); setText ("Side-Chain Gain", "-2.5"); setText ("Side-Chain Low Cut", "75"); setText ("Side-Chain Bell Gain", "-6"); setText ("Stereo Link", "35");
    states.push_back ({ "external", h->component() });
    setStep ("Side-Chain Listen", 1); setText ("Side-Chain High Cut", "6500"); setText ("Side-Chain Bell Gain", "11"); setStep ("Channels", 2);
    states.push_back ({ "listen", h->component() });

    // ---- all 13 styles, each with other settings; then every character and channel mode in other company
    auto styled = [&] (int k, int style, int character, int mode)
    {
        fresh();
        setStep ("Style", style); setStep ("Character", character); setStep ("Channels", mode); setStep ("Oversampling", k % 4);
        setText ("Threshold", String (-18 - (k * 5) % 17)); setText ("Ratio", k % 6 == 5 ? "100" : String (1.5 + (k * 7) % 11)); setText ("Knee", String ((k * 5) % 19));
        if (k % 3 == 1) setText ("Range", String (8 + k)); setText ("Attack", String (0.05 * std::pow (1.9, k % 12))); setText ("Release", String (25 + (k * 173) % 700));
        setStep ("Auto Release", k % 2); if (k % 3 == 0) setText ("Hold", String (3 + k * 4)); if (k % 4 == 1) setText ("Lookahead", String (0.4 + k * 0.7));
        setText ("Drive", String (15 + (k * 23) % 80)); setText ("Mix", k % 4 == 3 ? "55" : "100"); setText ("Output Gain", String ((k * 3) % 9 - 4)); setText ("Input Gain", String ((k * 5) % 7 - 3));
        setStep ("Auto Gain", k % 3 != 0); setText ("Stereo Link", String ((k * 37) % 101));
        if (k % 2 == 0) { setText ("Side-Chain Low Cut", String (40 + k * 25)); setText ("Side-Chain Gain", String (k - 5)); }
        if (k % 3 == 2) { setText ("Side-Chain Bell Freq", String (400 + k * 450)); setText ("Side-Chain Bell Gain", String (12 - 2 * k)); setText ("Side-Chain Bell Q", String (0.4 + 0.5 * k)); }
        if (k % 5 == 3) setText ("Side-Chain High Cut", String (4000 + k * 700));
        return h->component();
    };
    if (steps (idx ("Style")) != 13 || steps (idx ("Character")) != 6 || steps (idx ("Channels")) != 6) die ("choices");
    for (int k = 0; k < 13; ++k) states.push_back ({ "style" + String (k).paddedLeft ('0', 2), styled (k, k, k % 6, (k * 5 + 2) % 6) });
    for (int k = 0; k < 6; ++k)  states.push_back ({ "mix" + String (k), styled (k + 13, (k * 4 + 1) % 13, (k + 3) % 6, k) });

    // ---- the real editor: display range / time, side chain open, window size, presets, A / B, "Save" (clicks)
    auto stateAttr = [&] (const MemoryBlock& mb, const char* name) { return xmlOf (mb)->getChildByName ("STATE")->getStringAttribute (name); };
    auto uiText = [&] (const MemoryBlock& mb) { auto x = xmlOf (mb); auto* u = x->getChildByName ("UI"); return u == nullptr ? String ("no UI") : u->toString (XmlElement::TextFormat().singleLine().withoutHeader()); };
    std::unique_ptr<AudioProcessorEditor> ed; NSView* v = nil; float k = 1.0f;
    auto open = [&]
    {
        ed.reset (h->p->createEditorIfNeeded());
        ed->setTopLeftPosition (-4000, 100);
        ed->addToDesktop (ComponentPeer::windowIsTemporary);
        ed->setVisible (true);
        pump (800);
        v = pluginView ((__bridge NSView*) ed->getPeer()->getNativeHandle());
        if (v == nil) die ("no editor view");
        theWindow = v.window.windowNumber;
        k = (float) v.bounds.size.width / 1040.0f;   // all coordinates are for the window at 100 %
        std::cout << "editor " << v.bounds.size.width << "x" << v.bounds.size.height << " " << NSStringFromClass ([v class]).UTF8String << std::endl;
    };
    method_setImplementation (class_getClassMethod ([NSWindow class], @selector (windowNumberAtPoint:belowWindowWithWindowNumber:)), (IMP) windowAtPoint);
    auto tap = [&] (float x, float y) { click (v, x * k, y * k); };
    // a synthetic click is sometimes lost (the window is off screen): repeat it until it did something
    auto tapUntil = [&] (float x, float y, const String& what, std::function<bool (const MemoryBlock&)> done)
    {
        for (int i = 0; i < 6; ++i) { tap (x, y); auto s = h->component(); if (done (s)) return s; std::cout << "    again: " << what << " " << uiText (s) << std::endl; }
        picture (v, out.getChildFile (ver + "-failed.png"));
        die ("no reaction to a click: " + what); return MemoryBlock();
    };
    const float sideChainX = 960.0f, sideChainY = 525.0f, closeX = 919.0f, closeY = 228.0f;
    const float y = 22.0f, left = 520.0f - 300.0f;
    const float abX = left + 30 + 6 + 30 + 24 + 19, copyX = left + 90 + 38 + 6 + 22, saveX = left + 600 - 22, nextX = left + 600 - 44 - 10 - 12;
    const float promptX = 520.0f + 180 - 20 - 48, promptY = 345.0f - 82 + 20 + 34 + 36 + 18 + 15;
    auto takePreset = [&] (const String& fileName)   // the one .stpreset it saved
    {
        auto saved = File::getSpecialLocation (File::userHomeDirectory).findChildFiles (File::findFiles, true, "*.stpreset");
        if (saved.size() != 1) { picture (v, out.getChildFile (ver + "-failed.png")); die (String (saved.size()) + " saved presets"); }
        std::cout << "  saved " << saved[0].getFullPathName() << std::endl;
        MemoryBlock mb; saved[0].loadFileAsData (mb); pack (fileName + ".stpreset", mb); saved[0].deleteFile();
    };
    auto savePreset = [&] (const String& fileName)
    {
        auto saved = [] { return File::getSpecialLocation (File::userHomeDirectory).findChildFiles (File::findFiles, true, "*.stpreset").size() > 0; };
        for (int i = 0; i < 12 && ! saved(); ++i)
        {
            if (i % 4 == 0) { tap (60.0f, 15.0f); tap (saveX, y); pump (300); picture (v, out.getChildFile (ver + "-editor-" + fileName + ".png")); }
            tap (promptX, promptY); pump (300);
        }
        takePreset (fileName);
    };

    // side chain open and closed again by its button; the old editor writes all of it
    fresh(); open();
    states.push_back ({ "ui_default", h->component() });
    states.push_back ({ "ui_sidechain", tapUntil (sideChainX, sideChainY, "Side Chain", [&] (auto& s) { return uiText (s).contains ("sidechainOpen=\"1\""); }) });
    pump (300); picture (v, out.getChildFile (ver + "-editor-sidechain.png"));
    states.push_back ({ "ui_closed", tapUntil (closeX, closeY, "close", [&] (auto& s) { return uiText (s).contains ("sidechainOpen=\"0\""); }) });
    ed = nullptr;

    // display range and time (the footer's menus are native, so the settings go in as the editor writes them), other window
    // sizes; then the editor is open once and the plug-in saves what it has made of them
    struct Ui { const char* name; double range, seconds, scale; bool open; const char* values; };
    for (const Ui& u : { Ui { "ui_24_2", 24.0, 2.0, 1.25, true, "dense" }, Ui { "ui_60_16", 60.0, 16.0, 0.75, false, "style07" }, Ui { "ui_36_8", 36.0, 8.0, 1.0, true, "dense_audible" } })
    {
        fresh();
        h->load (edited (state (u.values), [&] (XmlElement& x)
        {
            auto* s = x.getChildByName ("STATE");
            s->setAttribute ("stPresetName", "My Comp"); s->setAttribute ("stPresetIndex", 27);   // a user preset this machine doesn't have
            auto* ui = x.getChildByName ("UI"); if (ui == nullptr) ui = x.createNewChildElement ("UI");
            ui->setAttribute ("displayRange", u.range); ui->setAttribute ("displaySeconds", u.seconds); ui->setAttribute ("scale", u.scale); ui->setAttribute ("sidechainOpen", u.open ? 1 : 0);
        }));
        open();
        states.push_back ({ u.name, h->component() });
        picture (v, out.getChildFile (ver + "-editor-" + u.name + ".png"));
        std::cout << "  " << u.name << " " << uiText (states.back().second) << std::endl;
        if (String (u.name) == "ui_60_16") savePreset ("user_full");   // a user preset with most parameters changed
        ed = nullptr;
    }

    String presetTable ("index,name,param_id,value\n");
    fresh(); open();
    {
        auto next = [&] (int index) { return tapUntil (nextX, y, "next preset", [&] (auto& s) { return stateAttr (s, "stPresetIndex") == String (index); }); };

        // every factory preset, until the list starts again: what differs from the defaults
        if (stateAttr (next (0), "stPresetName") != "Init") die ("first preset");
        int numPresets = 1;
        for (;; ++numPresets)
        {
            const auto before = stateAttr (h->component(), "stPresetIndex");
            const auto now = tapUntil (nextX, y, "next preset", [&] (auto& s) { return stateAttr (s, "stPresetIndex") != before; });
            const auto name = stateAttr (now, "stPresetName");
            if (stateAttr (now, "stPresetIndex") == "0") break;
            if (stateAttr (now, "stPresetIndex") != String (numPresets)) die ("preset index of " + name);
            int changed = 0;
            presetTable << numPresets << "," << csv (name) << ",,\n";
            for (auto& [id, value] : plainValues (now))
                if (value != defaultPlain.at (id)) { presetTable << numPresets << "," << csv (name) << "," << id << "," << value << "\n"; ++changed; }
            std::cout << "   " << numPresets << " " << name << ": " << changed << " values" << std::endl;
        }
        std::cout << "  " << numPresets << " factory presets" << std::endl;

        for (int i = 1; i <= 9; ++i) next (i);
        std::cout << "  now " << stateAttr (h->component(), "stPresetName") << std::endl;
        const int ratio = idx ("Ratio"); const float ratioA = h->p->getParameters()[ratio]->getValue();
        auto ratioIs = [&] (float l) { return [&, l] (const MemoryBlock&) { return std::abs (h->p->getParameters()[ratio]->getValue() - l) < 1.0e-4f; }; };
        tap (copyX, y);                      // A -> B
        tap (abX, y);                        // B
        h->set (ratio, 0.61f); h->set (idx ("Mix"), 0.77f); h->set (idx ("Character"), 1.0f); h->settle();
        const auto aState = tapUntil (abX, y, "A", ratioIs (ratioA));
        const auto bState = tapUntil (abX, y, "B", ratioIs (0.61f));
        std::cout << "  A/B differ: " << (aState != bState) << std::endl;
        states.push_back ({ "preset_a", aState });
        states.push_back ({ "preset_b", bState });
        savePreset ("user");   // the name is the preset's
        ed->setSize (1248, 828); pump (300);      // the window a little larger: the size is part of the session
        states.push_back ({ "preset_saved", h->component() });
        std::cout << "  " << uiText (states.back().second) << std::endl;
        ed = nullptr;
    }
    write (out.getChildFile (ver + "-presets.csv.gz"), presetTable);

    // ---- the whole range: every parameter at fixed normalised points
    fresh();
    for (float pt : pts)
    {
        for (int i = 0; i < n - 1; ++i) h->set (i, pt);
        states.push_back ({ "sweep" + String (roundToInt (pt * 100.0f)).paddedLeft ('0', 3), h->component() });
    }

    // ---- AU: what the same version exposes to Logic
    auto comp = registerAu (au);
    std::vector<AudioUnitParameterID> auList; { Au a (comp); auList = a.list(); }
    std::map<String, String> idOfHash;
    for (auto& [id, value] : defaultPlain) idOfHash[String ((uint32) (id.hashCode() & 0x7fffffff))] = id;
    std::cout << "AU params " << auList.size() << ", ids in state " << idOfHash.size() << std::endl;
    StringArray hostIds; for (auto* q : params) hostIds.add (dynamic_cast<HostedAudioProcessorParameter*> (q)->getParameterID());

    // ---- what the old plug-in itself reads back from each state, in a fresh instance (VST3 and AU must agree)
    std::vector<std::vector<float>> reload; std::vector<int> latency;
    for (auto& [name, mb] : states)
    {
        Host f (vst3); f.load (mb);
        reload.push_back (f.values()); latency.push_back (f.p->getLatencySamples());
        Au g (comp); g.load (mb); pump (60);
        int bad = 0; double worst = 0;
        for (int i = 0; i < n - 1; ++i)
        {
            const int s = steps (i);
            const float av = g.get ((UInt32) hostIds[i].getLargeIntValue()) / (s > 1 ? (float) (s - 1) : 1.0f);
            const double d = std::abs (av - reload.back()[(size_t) i]); worst = jmax (worst, d); if (d > 1.0e-6) ++bad;
        }
        const auto auState = g.state();
        std::cout << "  " << name << ": " << mb.getSize() << " bytes, latency " << latency.back() << " (AU " << roundToInt (g.latencySeconds() * 48000.0) << "), AU vs VST3 " << bad << " differ (max " << worst
                  << "), re-saved identical " << (innerXml (f.component()) == innerXml (mb)) << ", AU chunk = VST3 chunk " << (innerXml (auState) == innerXml (f.component())) << std::endl;
        pack (name + ".vst3", mb);
        pack (name + ".au", auState);
    }
    {
        const auto f = out.getChildFile (ver + ".zip"); f.deleteFile();
        FileOutputStream o (f); if (! sessions.writeToStream (o, nullptr)) die ("zip");
    }

    // ---- table
    String t;
    t << "index,vst3_id,param_id,name,default,steps,label,automatable";
    for (float pt : pts) t << ",text_" << String (roundToInt (pt * 100.0f));
    for (float pt : pts) t << ",typed_" << String (roundToInt (pt * 100.0f));
    for (auto& s : states) t << "," << s.first;
    t << ",choices\n";
    for (int i = 0; i < n; ++i)
    {
        auto* q = params[i];
        t << i << "," << hostIds[i] << "," << (idOfHash.count (hostIds[i]) ? idOfHash[hostIds[i]] : String ("-")) << "," << csv (q->getName (200)) << "," << String (q->getDefaultValue(), 9) << "," << steps (i)
          << "," << csv (q->getLabel()) << "," << (q->isAutomatable() ? 1 : 0);
        for (float pt : pts) t << "," << csv (q->getText (pt, 200));
        for (float pt : pts) t << "," << String (q->getValueForText (q->getText (pt, 200)), 9);   // the text typed back in
        for (auto& r : reload) t << "," << String (r[(size_t) i], 9);
        StringArray choices;
        for (int c = 0; c < steps (i); ++c) choices.add (q->getText ((float) c / (float) (steps (i) - 1), 200));
        t << "," << csv (choices.joinIntoString ("|")) << "\n";
    }
    write (out.getChildFile (ver + "-params.csv.gz"), t);

    // ---- reference audio: each in an instance of its own, twice, and through the AU
    String m;
    m << "uid," << h->uid << "\nname," << csv (h->desc.name) << "\nmanufacturer," << csv (h->desc.manufacturerName) << "\n";
    for (size_t i = 0; i < states.size(); ++i) m << "latency_" << states[i].first << "," << latency[i] << "\n";
    m << "au_parameter_list"; for (auto id : auList) m << "," << String ((uint32) id); m << "\n";
    MemoryOutputStream samples;
    for (auto& s : compat::renderSpecs())
    {
        const auto& mb = state (s.state);
        compat::Rendered r[3]; int lat = 0;
        for (int i = 0; i < 2; ++i)
        {
            Host f (vst3, s.rate, s.block, s.channels, s.sidechain); f.load (mb);
            r[i] = f.render (s); lat = f.p->getLatencySamples();
            if (i == 1) { f.load (mb); r[2] = f.render (s); }
        }
        std::cout << "  render " << s.name << ": two instances identical " << (r[0].hashes == r[1].hashes) << ", played again in one instance identical " << (r[1].hashes == r[2].hashes) << ", peak " << r[0].peak << ", latency " << lat;
        if (! s.automation && s.channels == 2 && (s.sidechain == 0 || s.silentKey) && s.block == 512 && s.rate == 48000.0)
        {
            Au g (comp); g.silence (2); g.load (mb); g.silence (2); pump (60); g.silence (4); pump (40); g.silence (2);
            std::cout << ", AU identical " << (g.render (s).hashes == r[0].hashes);
        }
        std::cout << std::endl;
        m << "render," << s.name << "," << lat;
        for (auto x : r[0].hashes) m << "," << String::toHexString ((int) x);
        m << "\n";
        samples.write (r[0].kept.data(), r[0].kept.size() * 4);
    }
    write (out.getChildFile (ver + "-renders.f32.gz"), samples.getMemoryBlock());
    write (out.getChildFile (ver + "-host.csv.gz"), m);
    std::cout << "done" << std::endl;
    h = nullptr;
    _exit (0);
}
