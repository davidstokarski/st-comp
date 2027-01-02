#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "FactoryPresets.h"
#include "ui/Strip.h"
#include "ui/Style.h"

using namespace stcomp;

namespace
{
    constexpr int kChunk = 64;   // parameter update granularity (samples)
    constexpr float linkOfInit = 0.5f;
    const juce::Identifier selectedSlotId ("selectedSlot"), learnedGainId ("learnedGain"), estimateWantedId ("autoGainByCurve");
}

void StCompProcessor::Refs::bind (juce::AudioProcessorValueTreeState& s)
{
    for (int i = 0; i < kNumSlots; ++i)
    {
        auto& r = slots[(size_t) i];
        if (i > 0) r.on.bind (s, slotOnId (i));
        r.bypass.bind (s, slotBypassId (i));
        auto own = [&s, i] (st::params::Ref& ref, const juce::String& base) { ref.bind (s, slotId (i, base)); };
        own (r.style, ids::style);              own (r.extraStyle, ids::extraStyle);
        own (r.threshold, ids::threshold);      own (r.ratio, ids::ratio);
        own (r.knee, ids::knee);                own (r.range, ids::range);
        own (r.attack, ids::attack);            own (r.release, ids::release);
        own (r.releaseFast, ids::releaseFast);  own (r.autoRelease, ids::autoRelease);
        own (r.hold, ids::hold);                own (r.lookahead, ids::lookahead);
        own (r.character, ids::character);      own (r.drive, ids::drive);
        own (r.mix, ids::mix);                  own (r.outGain, ids::outputGain);
        own (r.link, ids::stereoLink);          own (r.scExt, ids::scExternal);
        own (r.scListen, ids::scListen);        own (r.scGain, ids::scGain);
        own (r.scLowCut, ids::scLowCut);        own (r.scHighCut, ids::scHighCut);
        own (r.scBellFreq, ids::scBellFreq);    own (r.scBellGain, ids::scBellGain);
        own (r.scBellQ, ids::scBellQ);
    }
    inGain.bind (s, ids::inputGain);            autoGain.bind (s, ids::autoGain);
    autoGainMode.bind (s, ids::autoGainMode);   channelMode.bind (s, ids::channelMode);
    quality.bind (s, ids::quality);             bypass.bind (s, ids::bypass);
    delta.bind (s, ids::delta);                 routing.bind (s, ids::routing);
    rackGain.bind (s, ids::rackGain);
}

StCompProcessor::StCompProcessor()
    : ProcessorBase (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                      .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                                      .withInput ("Sidechain", juce::AudioChannelSet::stereo(), false),
                     createParameterLayout())
{
    refs.bind (apvts);
    registerFactoryPresets (presets);
    stcomp::style::applyTheme();                   // graphite, warm white and purple
    st::Knob::setDoubleClickEntersValue (true);    // double-click types a value, Cmd-click resets

    // A new instance measures its Auto Gain and links the channels by half. The defaults are the estimate and all the way, for
    // sessions from before there was a choice. Nobody has changed anything by that: it is no undo step, and Init isn't modified.
    set (ids::autoGainMode, 1.0f);
    set (ids::stereoLink, linkOfInit);
    apvts.copyState();   // (takes the values into the state now, not with the timer)
    undoManager.clearUndoHistory();
    std::vector<float> fresh;
    for (auto* p : getParameters()) fresh.push_back (p->getValue());
    presets.slotRestored (fresh);
    // what is only for listening and comparing: presets and A/B leave it alone (a compressor's own bypass belongs to the rack)
    presets.keepParameters = ab.keepParameters = { ids::delta, ids::bypass };

    for (auto& id : latencyIds()) apvts.addParameterListener (id, this);
}

/** What changes the latency. */
juce::StringArray StCompProcessor::latencyIds()
{
    juce::StringArray a { ids::quality, ids::routing };
    for (int i = 0; i < kNumSlots; ++i)
    {
        a.add (slotId (i, ids::lookahead));
        if (i > 0) a.add (slotOnId (i));
    }
    return a;
}

StCompProcessor::~StCompProcessor()
{
    unregisterInstance();   // first: views of this instance (elsewhere) still use its members
    for (auto& id : latencyIds()) apvts.removeParameterListener (id, this);
    cancelPendingUpdate();
}

bool StCompProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet();
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    if (in != out) return false;
    if (layouts.inputBuses.size() > 1)
    {
        const auto sc = layouts.getChannelSet (true, 1);
        if (! sc.isDisabled() && sc != juce::AudioChannelSet::mono() && sc != juce::AudioChannelSet::stereo())
            return false;
    }
    return true;
}

void StCompProcessor::applyPendingChanges()
{
    if (! prepared.load (std::memory_order_acquire)) return;
    const int q = juce::jlimit (0, 3, refs.quality.getInt());
    if (q != engine.getQuality())
    {
        // re-preparing the colour stage allocates: never on the audio thread
        suspendProcessing (true);
        engine.setQuality (q);
        suspendProcessing (false);
    }
    setLatencySamples (engine.latencyFor (q, readSettings()));
}

int StCompProcessor::getNumSlotsOn() const noexcept
{
    int n = 0;
    for (int i = 0; i < kNumSlots; ++i) n += isSlotOn (i) ? 1 : 0;
    return n;
}

int StCompProcessor::getStyle (int slot) const noexcept
{
    const auto& r = refs.slots[(size_t) slot];
    return styleOf (r.style.getInt(), r.extraStyle.getInt());
}

stcomp::CompSettings StCompProcessor::getCompSettings (int slot) const noexcept
{
    const auto& r = refs.slots[(size_t) slot];
    CompSettings c;
    c.style = getStyle (slot);
    c.thresholdDb = r.threshold.get();
    c.ratio = r.ratio.get();
    c.kneeDb = r.knee.get();
    c.rangeDb = r.range.get();
    c.attackMs = r.attack.get();
    c.releaseMs = r.release.get();
    if (c.releaseMs < limits::releaseMin + 0.005f) c.releaseMs = r.releaseFast.get();
    c.holdMs = r.hold.get();
    c.autoRelease = r.autoRelease.getBool();
    c.stereoLink = r.link.get() * 0.01f;
    return c;
}

stcomp::SidechainSettings StCompProcessor::getSidechainSettings (int slot) const noexcept
{
    const auto& r = refs.slots[(size_t) slot];
    SidechainSettings s;
    s.gainDb = r.scGain.get();
    s.lowCutHz = r.scLowCut.get();
    s.highCutHz = r.scHighCut.get();
    s.bellHz = r.scBellFreq.get();
    s.bellGainDb = r.scBellGain.get();
    s.bellQ = r.scBellQ.get();
    return s;
}

stcomp::EngineSettings StCompProcessor::readSettings() const noexcept
{
    EngineSettings s;
    for (int i = 0; i < kNumSlots; ++i)
    {
        const auto& r = refs.slots[(size_t) i];
        auto& slot = s.slots[(size_t) i];
        slot.on = isSlotOn (i);
        slot.bypass = r.bypass.getBool();
        slot.comp = getCompSettings (i);
        slot.outputDb = r.outGain.get();
        slot.character = juce::jlimit (0, 5, r.character.getInt());
        slot.drive = r.drive.get() * 0.01f;
        slot.mix = r.mix.get() * 0.01f;
        slot.lookaheadMs = r.lookahead.get();
        slot.sidechain = getSidechainSettings (i);
        slot.externalSidechain = r.scExt.getBool();
        slot.listen = r.scListen.getBool();
    }
    s.parallel = isParallel();
    s.inputDb = refs.inGain.get();
    s.rackDb = refs.rackGain.get();
    if (std::abs (s.rackDb) < 0.005f) s.rackDb = 0.0f;       // (half a step: 0 dB comes back from 0..1 as -5e-7)
    s.autoGain = refs.autoGain.getBool();
    s.measured = refs.autoGainMode.getInt() == (int) AutoGain::measured;
    s.channelMode = juce::jlimit (0, 5, refs.channelMode.getInt());
    s.delta = refs.delta.getBool();
    s.bypass = refs.bypass.getBool();
    return s;
}

void StCompProcessor::updateEngineSettings() noexcept
{
    engine.setSettings (readSettings());
    engine.setDetectorTap (&sidechainAnalyzer, getSelectedSlot());
}

//==============================================================================
int StCompProcessor::getSelectedSlot() const noexcept
{
    const int wanted = juce::jlimit (0, kNumSlots - 1, selectedSlot.load());
    for (int away = 0; away < kNumSlots; ++away)
        for (int i : { wanted - away, wanted + away })
            if (i >= 0 && i < kNumSlots && isSlotOn (i)) return i;
    return 0;
}

void StCompProcessor::setSelectedSlot (int slot)
{
    selectedSlot = juce::jlimit (0, kNumSlots - 1, slot);
    uiState.setProperty (selectedSlotId, selectedSlot.load(), nullptr);
    watcher.mark();
}

void StCompProcessor::asOneStep (const juce::String& name, const std::function<void()>& change)
{
    undoManager.takeValues();                    // what changed until now belongs to the step before
    undoManager.beginNewTransaction (name);
    change();
    undoManager.takeValues();
    undoManager.beginNewTransaction();
}

void StCompProcessor::set (const juce::String& id, float normalised)
{
    auto& p = param (id);
    if (juce::exactlyEqual (p.getValue(), normalised)) return;
    p.beginChangeGesture();
    p.setValueNotifyingHost (normalised);
    p.endChangeGesture();
}

void StCompProcessor::change (const juce::String& id, float plain)
{
    auto& p = param (id);
    st::ValueEntry::closeAny();                  // what was typed comes before this
    st::WheelTurn::endAny();
    undoManager.takeValues();
    undoManager.beginNewTransaction();
    set (id, p.convertTo0to1 (plain));
    st::gesture::nameStep (p, &undoManager);
}

void StCompProcessor::setAutoGain (bool on)
{
    asOneStep (on ? "Auto Gain  On" : "Auto Gain  Off", [&]
    {
        if (on && ! (bool) uiState.getProperty (estimateWantedId, false)) set (ids::autoGainMode, 1.0f);
        set (ids::autoGain, on ? 1.0f : 0.0f);
    });
}

void StCompProcessor::setAutoGainMode (AutoGain mode)
{
    uiState.setProperty (estimateWantedId, mode == AutoGain::curve, nullptr);
    change (ids::autoGainMode, (float) mode);
}

void StCompProcessor::stopListening (int except)
{
    for (int slot = 0; slot < kNumSlots; ++slot)
        if (slot != except) set (slotId (slot, ids::scListen), 0.0f);
}

void StCompProcessor::setStyle (int slot, int style)
{
    asOneStep ("Style  " + juce::String (getStyleInfo (style).name), [&]
    {
        auto& extra = param (slotId (slot, ids::extraStyle));
        auto& released = param (slotId (slot, ids::style));
        if (style < kReleasedStyles) set (released.paramID, released.convertTo0to1 ((float) style));
        set (extra.paramID, extra.convertTo0to1 ((float) juce::jmax (0, style - kReleasedStyles + 1)));
    });
}

void StCompProcessor::setToInit (int slot)
{
    for (auto& base : getSlotIds())
    {
        const auto id = slotId (slot, base);
        set (id, base == ids::stereoLink ? linkOfInit : param (id).getDefaultValue());
    }
    set (slotBypassId (slot), 0.0f);
}

int StCompProcessor::addSlot()
{
    for (int slot = 1; slot < kNumSlots; ++slot)
        if (! isSlotOn (slot))
        {
            asOneStep ("Add " + slotName (slot), [&] { setToInit (slot); set (slotOnId (slot), 1.0f); });
            setSelectedSlot (slot);
            return slot;
        }
    return -1;
}

void StCompProcessor::removeSlot (int slot)
{
    if (slot > 0 && isSlotOn (slot)) asOneStep ("Remove " + slotName (slot), [&] { set (slotOnId (slot), 0.0f); });
}

void StCompProcessor::resetSlot (int slot)
{
    asOneStep ("Reset " + slotName (slot), [&] { setToInit (slot); });
}

void StCompProcessor::copySlot (int from, int to)
{
    if (from == to) return;
    asOneStep (slotName (from) + " to " + slotName (to), [&]
    {
        for (auto& base : getSlotIds()) set (slotId (to, base), base == ids::scListen ? 0.0f : param (slotId (from, base)).getValue());
        if (isSlotOn (to)) return;
        set (slotBypassId (to), 0.0f);           // (it may have been taken out while it was bypassed)
        set (slotOnId (to), 1.0f);
    });
}

void StCompProcessor::swapSlots (int a, int b)
{
    if (a == b || ! isSlotOn (a) || ! isSlotOn (b)) return;
    asOneStep ("Swap " + slotName (a) + " and " + slotName (b), [&]
    {
        auto swap = [&] (const juce::String& first, const juce::String& second)
        {
            const float was = param (first).getValue();
            set (first, param (second).getValue());
            set (second, was);
        };
        for (auto& base : getSlotIds()) swap (slotId (a, base), slotId (b, base));
        swap (slotBypassId (a), slotBypassId (b));
    });
}

//==============================================================================
void StCompProcessor::prepareState (juce::ValueTree& state, const juce::ValueTree& saved, Origin origin) const
{
    if (origin != Origin::factoryPreset) return;
    auto put = [&state] (const juce::String& id, float plain) { if (auto p = state.getChildWithProperty ("id", id); p.isValid()) p.setProperty ("value", plain, nullptr); };
    put (ids::autoGainMode, (float) AutoGain::measured);
    if (st::PresetManager::getNameIn (saved) == "Init") put (ids::stereoLink, 100.0f * linkOfInit);
}

void StCompProcessor::stateRestored()
{
    selectedSlot = juce::jlimit (0, kNumSlots - 1, (int) uiState.getProperty (selectedSlotId, 0));
    watcher.mark();
}

void StCompProcessor::addToSession (juce::ValueTree& window) const
{
    if (const auto learned = engine.getLearned(); ! learned.isEmpty()) window.setProperty (learnedGainId, learned.toString(), nullptr);
}

void StCompProcessor::takeFromSession (const juce::ValueTree& window)
{
    engine.setLearned (LearnedGain::fromString (window.getProperty (learnedGainId).toString()));
}

void StCompProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    prepareShell (sampleRate);
    sidechainAnalyzer.prepare (sampleRate);
    updateEngineSettings();
    watcher.mark();
    engine.setQuality (juce::jlimit (0, 3, refs.quality.getInt()));
    engine.prepare (sampleRate, kChunk, juce::jlimit (1, 2, getMainBusNumOutputChannels()));
    prepared.store (true, std::memory_order_release);
    setLatencySamples (engine.getLatencySamples());
    juce::ignoreUnused (samplesPerBlock);
}

void StCompProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    st::dsp::FastNoDenormals noDenormals;
    if (! prepared.load (std::memory_order_acquire)) return;
    const int total = buffer.getNumSamples();
    if (total <= 0) return;

    auto main = getBusBuffer (buffer, false, 0);
    for (int c = getMainBusNumInputChannels(); c < main.getNumChannels(); ++c) main.clear (c, 0, total);
    const int channels = juce::jmin (2, main.getNumChannels());
    if (channels == 0) return;

    auto sanitize = [] (float* p, int n) noexcept
    {
        st::dsp::Float4 acc = st::dsp::four (0.0f);
        int i = 0;
        for (; i + 4 <= n; i += 4) acc += st::dsp::load4 (p + i);
        float sum = st::dsp::lane (acc, 0) + st::dsp::lane (acc, 1) + st::dsp::lane (acc, 2) + st::dsp::lane (acc, 3);
        for (; i < n; ++i) sum += p[i];
        if (! std::isfinite (sum))
            for (int k = 0; k < n; ++k)
                if (! std::isfinite (p[k])) p[k] = 0.0f;
    };
    for (int c = 0; c < channels; ++c) sanitize (main.getWritePointer (c), total);

    // (a buffer that refers to the host's channels: no copy, no allocation)
    auto sc = hasSidechainInput() ? getBusBuffer (buffer, true, 1) : juce::AudioBuffer<float>();
    const bool hasSc = sc.getNumChannels() > 0 && sc.getNumSamples() >= total;
    if (hasSc)
    {
        const int scCh = juce::jmin (2, sc.getNumChannels());
        for (int c = 0; c < scCh; ++c) sanitize (sc.getWritePointer (c), total);
    }

    inputMeter.push (main.getArrayOfReadPointers(), channels, total);
    preAnalyzer.push (main.getArrayOfReadPointers(), channels, total);
    if (watcher.take()) updateEngineSettings();
    engine.setOffline (isNonRealtime());

    if (engine.tapsDetector()) {}                // (the compressor before it makes what it hears: the engine has that)
    else if (refs.slots[(size_t) getSelectedSlot()].scExt.getBool() && hasSc)
        sidechainAnalyzer.push (sc.getArrayOfReadPointers(), juce::jmin (2, sc.getNumChannels()), total);
    else
        sidechainAnalyzer.push (main.getArrayOfReadPointers(), channels, total);

    for (int start = 0; start < total; start += kChunk)
    {
        const int n = juce::jmin (kChunk, total - start);
        float* ptrs[2] = { main.getWritePointer (0, start), channels > 1 ? main.getWritePointer (1, start) : nullptr };
        juce::AudioBuffer<float> chunk (ptrs, channels, n);

        juce::AudioBuffer<float> scChunk;
        if (hasSc)
        {
            float* sp[2] = { sc.getWritePointer (0, start), sc.getNumChannels() > 1 ? sc.getWritePointer (1, start) : nullptr };
            scChunk.setDataToReferTo (sp, juce::jmin (2, sc.getNumChannels()), n);
        }

        engine.process (chunk, hasSc ? &scChunk : nullptr, n);
    }

    outputMeter.push (main.getArrayOfReadPointers(), channels, total);
    postAnalyzer.push (main.getArrayOfReadPointers(), channels, total);
}

//==============================================================================
std::unique_ptr<juce::Component> StCompProcessor::createStripView()
{
    return std::make_unique<stcomp::CompStrip> (*this);
}

int StCompProcessor::getStripWidth (int height) const
{
    return st::CardView::widthFor (height, 1.0f, 6);
}

st::InstanceRegistry::Card StCompProcessor::getCard() const
{
    juce::String words ("compressor");
    for (int i = 0; i < kNumSlots; ++i)
        if (isSlotOn (i))
        {
            const auto& info = getStyleInfo (getStyle (i));
            words << " " << info.name << (info.family == Family::vintage ? " vintage" : " modern");
        }
    return { "Comp", "M2.5 15.5L9 8.5C10.2 7.3 12 6.8 15.5 6.3M9 2.5V5M9 12.5V15.5", words };
}

juce::AudioProcessorEditor* StCompProcessor::createEditor()
{
    return new StCompEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new StCompProcessor();
}
