#include "Params.h"

namespace stcomp
{

using namespace st::params;

juce::StringArray getChannelModeNames() { return { "Stereo", "Mid/Side", "Mid", "Side", "Left", "Right" }; }
juce::StringArray getCharacterNames()   { return { "Clean", "Tube", "Diode", "Tape", "Transformer", "Bright" }; }

namespace
{
    const juce::String infinity (juce::CharPointer_UTF8 ("\xe2\x88\x9e"));

    juce::AudioParameterFloatAttributes rangeAttributes()
    {
        return juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction ([] (float v, int) { return v >= limits::rangeUnlimited ? infinity : formatDb (v, 1, true, false); })
            .withValueFromStringFunction ([] (const juce::String& s) { return s.containsIgnoreCase ("inf") ? limits::rangeMax : std::abs (parseDb (s)); })
            .withLabel ("dB");
    }

    juce::AudioParameterFloatAttributes qAttributes()
    {
        return juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction ([] (float v, int) { return juce::String (v, v < 1.0f ? 2 : 1); })
            .withValueFromStringFunction ([] (const juce::String& s) { return plainNumbers (s).getFloatValue(); });
    }

    juce::AudioParameterFloatAttributes offBelow (float offAt)
    {
        return juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction ([offAt] (float v, int) { return v <= offAt ? juce::String ("Off") : formatHz (v); })
            .withValueFromStringFunction ([] (const juce::String& s) { return s.containsIgnoreCase ("off") ? 0.0f : parseHz (s); })
            .withLabel ("Hz");
    }

    juce::AudioParameterFloatAttributes offAbove (float offAt)
    {
        return juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction ([offAt] (float v, int) { return v >= offAt ? juce::String ("Off") : formatHz (v); })
            .withValueFromStringFunction ([] (const juce::String& s) { return s.containsIgnoreCase ("off") ? 20000.0f : parseHz (s); })
            .withLabel ("Hz");
    }

    /** A compressor's own parameter. The first one's are the released ones; the others begin like it. */
    std::unique_ptr<juce::RangedAudioParameter> slotParameter (int slot, const juce::String& base)
    {
        const bool added = slot > 0 || base == ids::extraStyle || base == ids::releaseFast;
        const juce::ParameterID id { slotId (slot, base), added ? 2 : 1 };
        auto named = [slot] (const char* name) { return slot == 0 ? juce::String (name) : slotName (slot) + " " + name; };
        auto number = [&] (const char* name, juce::NormalisableRange<float> range, float def, juce::AudioParameterFloatAttributes attrs)
        {
            return std::make_unique<juce::AudioParameterFloat> (id, named (name), range, def, attrs);
        };
        auto choice = [&] (const char* name, const juce::StringArray& choices, int def) { return std::make_unique<juce::AudioParameterChoice> (id, named (name), choices, def); };
        auto toggle = [&] (const char* name) { return std::make_unique<juce::AudioParameterBool> (id, named (name), false); };

        if (base == ids::style)       return choice ("Style", getReleasedStyleNames(), (int) Style::clean);
        if (base == ids::threshold)   return number ("Threshold", linear (limits::thresholdMin, limits::thresholdMax, 0.01f), -18.0f, dbAttributes());
        if (base == ids::ratio)       return number ("Ratio", skewed (1.0f, 100.0f, 6.0f, 0.01f), 4.0f, ratioAttributes());
        if (base == ids::knee)        return number ("Knee", linear (0.0f, 36.0f, 0.01f), 6.0f, dbAttributes());
        if (base == ids::range)       return number ("Range", linear (0.0f, limits::rangeMax, 0.01f), limits::rangeMax, rangeAttributes());
        if (base == ids::attack)      return number ("Attack", skewed (0.01f, 250.0f, 5.0f, 0.001f), 10.0f, msAttributes());
        if (base == ids::release)     return number ("Release", skewed (limits::releaseMin, 2500.0f, 150.0f, 0.01f), 100.0f, msAttributes());
        if (base == ids::autoRelease) return toggle ("Auto Release");
        if (base == ids::hold)        return number ("Hold", skewed (0.0f, 500.0f, 40.0f, 0.01f), 0.0f, msAttributes());
        if (base == ids::lookahead)   return number ("Lookahead", linear (0.0f, limits::lookaheadMaxMs, 0.01f), 0.0f, msAttributes());
        if (base == ids::character)   return choice ("Character", getCharacterNames(), (int) Character::clean);
        if (base == ids::drive)       return number ("Drive", linear (0.0f, 100.0f, 0.01f), 30.0f, percentAttributes());
        if (base == ids::mix)         return number ("Mix", linear (0.0f, 100.0f, 0.01f), 100.0f, percentAttributes());
        if (base == ids::outputGain)  return number ("Output Gain", linear (-24.0f, 24.0f, 0.01f), 0.0f, dbAttributes());
        if (base == ids::stereoLink)  return number ("Stereo Link", linear (0.0f, 100.0f, 0.01f), slot == 0 ? 100.0f : 50.0f, percentAttributes());
        if (base == ids::scExternal)  return toggle ("External Side Chain");
        if (base == ids::scListen)    return toggle ("Side-Chain Listen");
        if (base == ids::scGain)      return number ("Side-Chain Gain", linear (-24.0f, 24.0f, 0.01f), 0.0f, dbAttributes());
        if (base == ids::scLowCut)    return number ("Side-Chain Low Cut", logarithmic (20.0f, 2000.0f), 20.0f, offBelow (limits::lowCutOff));
        if (base == ids::scHighCut)   return number ("Side-Chain High Cut", logarithmic (1000.0f, 20000.0f), 20000.0f, offAbove (limits::highCutOff));
        if (base == ids::scBellFreq)  return number ("Side-Chain Bell Freq", logarithmic (40.0f, 16000.0f), 2500.0f, hzAttributes());
        if (base == ids::scBellGain)  return number ("Side-Chain Bell Gain", linear (-24.0f, 24.0f, 0.01f), 0.0f, dbAttributes());
        if (base == ids::scBellQ)     return number ("Side-Chain Bell Q", logarithmic (0.2f, 8.0f), 1.0f, qAttributes());
        if (base == ids::extraStyle)
            // a range with room, so that a style can be added without moving the values that hosts have automated
            return std::make_unique<juce::AudioParameterInt> (id, named ("Extra Style"), 0, 15, 0,
                juce::AudioParameterIntAttributes()
                    .withStringFromValueFunction ([] (int v, int) { return v > 0 && styleOf (0, v) >= kReleasedStyles ? juce::String (getStyleInfo (styleOf (0, v)).name) : juce::String ("Off"); })
                    .withValueFromStringFunction ([] (const juce::String& t)
                    {
                        for (int v = 1; kReleasedStyles - 1 + v < kNumStyles; ++v) if (t.containsIgnoreCase (getStyleInfo (kReleasedStyles - 1 + v).name)) return v;
                        return 0;
                    }));
        jassert (base == ids::releaseFast);
        return number ("Release Below 5 ms", logarithmic (0.1f, limits::releaseMin), limits::releaseMin, msAttributes());
    }
}

juce::String slotId (int slot, const juce::String& base) { return slot <= 0 ? base : "c" + juce::String (slot + 1) + "_" + base; }
juce::String slotName (int slot) { return "Comp " + juce::String (slot + 1); }
juce::String slotOnId (int slot)                         { jassert (slot > 0); return slotId (slot, "on"); }
juce::String slotBypassId (int slot)                     { return "c" + juce::String (slot + 1) + "_bypass"; }

const juce::StringArray& getSlotIds()
{
    static const juce::StringArray a { ids::style, ids::threshold, ids::ratio, ids::knee, ids::range, ids::attack, ids::release, ids::autoRelease, ids::hold, ids::lookahead,
                                       ids::character, ids::drive, ids::mix, ids::outputGain, ids::stereoLink, ids::scExternal, ids::scListen, ids::scGain,
                                       ids::scLowCut, ids::scHighCut, ids::scBellFreq, ids::scBellGain, ids::scBellQ, ids::extraStyle, ids::releaseFast };
    return a;
}

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    auto group = [] (const char* id, const juce::String& name) { return std::make_unique<juce::AudioProcessorParameterGroup> (id, name, " | "); };
    auto addOwn = [] (juce::AudioProcessorParameterGroup& g, std::initializer_list<juce::String> bases) { for (auto& b : bases) g.addChild (slotParameter (0, b)); };
    {
        auto g = group ("comp", "Compressor");
        addOwn (*g, { ids::style, ids::threshold, ids::ratio, ids::knee, ids::range, ids::attack, ids::release, ids::autoRelease, ids::hold, ids::lookahead });
        layout.add (std::move (g));
    }
    {
        auto g = group ("sc", "Side Chain");
        addOwn (*g, { ids::stereoLink });
        g->addChild (makeChoice (ids::channelMode, "Channels", getChannelModeNames(), (int) ChannelMode::stereo));
        addOwn (*g, { ids::scExternal, ids::scListen, ids::scGain, ids::scLowCut, ids::scHighCut, ids::scBellFreq, ids::scBellGain, ids::scBellQ });
        layout.add (std::move (g));
    }
    {
        auto g = group ("output", "Output");
        g->addChild (makeFloat (ids::inputGain, "Input Gain", linear (-24.0f, 24.0f, 0.01f), 0.0f, dbAttributes()));
        addOwn (*g, { ids::character, ids::drive, ids::mix, ids::outputGain });
        g->addChild (makeBool (ids::autoGain, "Auto Gain", false));
        g->addChild (makeChoice (ids::quality, "Oversampling", { "Off", "2x", "4x", "8x" }, 0));
        g->addChild (makeBool (ids::bypass, "Bypass", false));
        layout.add (std::move (g));
    }

    // Added in 0.4.0. Only ever add below, with a higher hint for every release. A session from before doesn't have them: their
    // defaults are its sound.
    {
        auto g = group ("rack", "Rack");
        g->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { ids::autoGainMode, 2 }, "Auto Gain Mode", juce::StringArray { "Curve", "Measured" }, (int) AutoGain::curve));
        addOwn (*g, { ids::extraStyle, ids::releaseFast });
        g->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { ids::delta, 2 }, "Delta", false));
        g->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { ids::routing, 2 }, "Routing", juce::StringArray { "Series", "Parallel" }, (int) Routing::series));
        g->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { ids::rackGain, 2 }, "Rack Output", linear (-24.0f, 24.0f, 0.01f), 0.0f, dbAttributes()));
        g->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { slotBypassId (0), 2 }, "Comp 1 Bypass", false));
        layout.add (std::move (g));
    }
    for (int slot = 1; slot < kNumSlots; ++slot)
    {
        const auto name = slotName (slot);
        auto g = std::make_unique<juce::AudioProcessorParameterGroup> ("comp" + juce::String (slot + 1), name, " | ");
        g->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { slotOnId (slot), 2 }, name + " On", false));
        g->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { slotBypassId (slot), 2 }, name + " Bypass", false));
        for (auto& base : getSlotIds()) g->addChild (slotParameter (slot, base));
        layout.add (std::move (g));
    }
    return layout;
}

} // namespace stcomp
