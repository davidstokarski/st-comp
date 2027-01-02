#pragma once
#include "Styles.h"

namespace stcomp
{

/** Parameter IDs. Permanent: never rename them after a release (sessions and presets depend on them). */
namespace ids
{
    inline const juce::String style         = "style";
    inline const juce::String inputGain     = "input_gain";
    inline const juce::String threshold     = "threshold";
    inline const juce::String ratio         = "ratio";
    inline const juce::String knee          = "knee";
    inline const juce::String range         = "range";
    inline const juce::String attack        = "attack";
    inline const juce::String release       = "release";
    inline const juce::String autoRelease   = "auto_release";
    inline const juce::String hold          = "hold";
    inline const juce::String lookahead     = "lookahead";
    inline const juce::String character     = "character";
    inline const juce::String drive         = "drive";
    inline const juce::String mix           = "mix";
    inline const juce::String outputGain    = "output_gain";
    inline const juce::String autoGain      = "auto_gain";
    inline const juce::String stereoLink    = "stereo_link";
    inline const juce::String channelMode   = "channel_mode";
    inline const juce::String scExternal    = "sc_external";
    inline const juce::String scListen      = "sc_listen";
    inline const juce::String scGain        = "sc_gain";
    inline const juce::String scLowCut      = "sc_low_cut";
    inline const juce::String scHighCut     = "sc_high_cut";
    inline const juce::String scBellFreq    = "sc_bell_freq";
    inline const juce::String scBellGain    = "sc_bell_gain";
    inline const juce::String scBellQ       = "sc_bell_q";
    inline const juce::String quality       = "oversampling";
    inline const juce::String bypass        = "bypass";

    // since 0.4.0
    inline const juce::String autoGainMode  = "auto_gain_mode";   // see AutoGain
    inline const juce::String extraStyle    = "extra_style";      // per compressor: the styles after the first thirteen, 0 = `style` counts
    inline const juce::String releaseFast   = "release_fast";     // per compressor: the release while `release` is at its lowest
    inline const juce::String delta         = "delta";
    inline const juce::String routing       = "routing";          // see Routing
    inline const juce::String rackGain      = "rack_gain";
}

/** Up to four compressors, in series or parallel. The first is always there and has the IDs from before there were more; the others have
    the same ones after "c2_", "c3_" and "c4_". */
constexpr int kNumSlots = 4;
/** The ID of a compressor's own parameter (getSlotIds), slot 0..3. */
juce::String slotId (int slot, const juce::String& base);
/** "Comp 2" */
juce::String slotName (int slot);
/** Whether a compressor is there (slot 1..3). */
juce::String slotOnId (int slot);
/** Silences one compressor to hear what it does; its latency stays. */
juce::String slotBypassId (int slot);
/** What every compressor has of its own, as IDs of the first one. Everything else is the whole rack's. */
const juce::StringArray& getSlotIds();

/** Limits shared by the DSP, the UI and the tests. */
namespace limits
{
    constexpr float thresholdMin = -60.0f, thresholdMax = 0.0f;
    constexpr float ratioInfinite = 99.5f;        // ratio >= this = infinity
    constexpr float rangeMax = 60.0f;
    constexpr float rangeUnlimited = 59.5f;       // range >= this = no limit
    constexpr float lookaheadMaxMs = 20.0f;
    constexpr float lowCutOff = 20.5f;            // side-chain low cut <= this = off
    constexpr float highCutOff = 19500.0f;        // side-chain high cut >= this = off
    constexpr float releaseMin = 5.0f;            // `release` at this: `release_fast` counts, which goes on below it
}

/** Channel processing modes (`channel_mode`). Order is permanent. */
enum class ChannelMode { stereo, midSide, mid, side, left, right };
juce::StringArray getChannelModeNames();

/** Character choices (`character`). Order is permanent. */
enum class Character { clean, tube, diode, tape, transformer, bright };
juce::StringArray getCharacterNames();

/** What Auto Gain goes by (`auto_gain_mode`): an estimate from the curve, as up to 0.3.9 and in every session from then, or the measured
    loudness. New instances and factory presets measure. */
enum class AutoGain { curve, measured };
/** How the compressors are connected (`routing`): one after the other, or side by side and averaged. */
enum class Routing { series, parallel };

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

} // namespace stcomp
