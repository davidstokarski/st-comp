#pragma once
#include "CompSlot.h"

namespace stcomp
{

struct EngineSettings
{
    EngineSettings() { slots[0].on = true; }

    std::array<SlotSettings, kNumSlots> slots;
    bool parallel = false;
    float inputDb = 0.0f, rackDb = 0.0f;
    bool autoGain = false;
    bool measured = false;       // Auto Gain goes by the loudness it measures, not by the curves
    int channelMode = (int) ChannelMode::stereo;
    bool delta = false;          // output what the compressors take away
    bool bypass = false;

    ST_EQUAL_IF_ALL_MEMBERS_ARE (EngineSettings)
};

/** What the measured Auto Gain has learned, kept with the session so that a render begins where playback was. */
struct LearnedGain
{
    st::dsp::LoudnessMatch::Learned match;
    std::array<st::dsp::LevelSpread, kNumSlots> levels;
    static constexpr int size = 3 + 6 * kNumSlots;      // numbers

    bool isEmpty() const noexcept { return match.seconds <= 0.0f; }
    juce::String toString() const;
    static LearnedGain fromString (const juce::String&);
};

/** ST Comp's whole signal path, independent of AudioProcessor (offline testable):

      input gain -> one to four compressors (CompSlot), in series or in parallel (their average)
      -> measured Auto Gain -> rack output gain -> Delta -> side-chain listen -> bypass cross-fade

    A single compressor without any of what came with the rack is what ST Comp was up to 0.3.9, and runs exactly as it did then:
    input gain -> CompSlot::compress -> estimated make-up -> Mix -> output gain -> listen -> bypass in one pass.

    Latency = lookahead + oversampling of each compressor, added up in series, the longest in parallel. prepare() / setQuality()
    on the message thread; process() in chunks of <= maxBlock on the audio thread (all settings but the quality may change there:
    the delays are sized for the maximum). */
class Engine
{
public:
    void prepare (double sampleRate, int maxBlockSize, int numChannels);
    void reset() noexcept;

    /** 0 = off, 1 = 2x, 2 = 4x, 3 = 8x. Re-prepares: message thread, processing suspended. */
    void setQuality (int index);
    int getQuality() const noexcept { return quality; }
    int getLatencySamples() const noexcept { return latency; }
    /** The latency that settings have with a quality at the prepared sample rate (any thread). */
    int latencyFor (int qualityIndex, const EngineSettings&) const noexcept;

    void setSettings (const EngineSettings&) noexcept;
    const EngineSettings& getSettings() const noexcept { return settings; }

    /** Processes `main` in place (n <= maxBlockSize). `sidechain` may be null or have 0 channels. */
    void process (juce::AudioBuffer<float>& main, const juce::AudioBuffer<float>* sidechain, int n) noexcept;

    /** One compressor: its meters and its own history. */
    const CompSlot& getSlot (int index) const noexcept { return slots[(size_t) juce::jlimit (0, kNumSlots - 1, index)]; }

    /** `source` gets what the detector of `slot` hears before its filter, where that is another compressor's output. Otherwise
        (false from tapsDetector) it is the input or the side chain, as the processor has them. */
    void setDetectorTap (st::AnalyzerSource* source, int slot) noexcept { tap.store (source); tapSlot.store (slot); }
    bool tapsDetector() const noexcept;

    /** Measured Auto Gain: what it knows (any thread), and a way to begin from it, with the next block. A render goes on learning,
        but what it learns isn't kept: every one begins from the same point. */
    LearnedGain getLearned() const noexcept;
    void setLearned (const LearnedGain&) noexcept;
    void setOffline (bool) noexcept;
    /** The host's reset (any thread): with the next block everything begins from silence and what is kept, so that a render is
        repeatable. Only when the gain is measured: otherwise a reset does nothing, as up to 0.3.9. */
    void startAgain() noexcept { fromSilence = true; }

    // Meters of the whole rack (any thread)
    std::atomic<float> grDb { 0.0f };          // strongest gain change of the last block (< 0 reduction, > 0 upward)
    std::atomic<float> detectorDb { -120.0f }; // detector peak of the last block (the first compressor's)
    std::atomic<float> makeupDb { 0.0f };      // current make-up gain (auto)
    st::LevelHistory history;

private:
    EngineSettings settings;
    std::array<CompSlot, kNumSlots> slots;
    st::dsp::DelayLine rawDelay;
    st::dsp::LinearSmoother inGain, bypassAmount, listenAmount, deltaAmount, rackGain, matchGain;
    st::dsp::LinearSmoother untouched;         // parallel: the input's share, while every compressor is bypassed
    st::dsp::LinearSmoother passage;           // 1; down to 0 and back where the routing changes

    juce::AudioBuffer<float> raw, sum, branch, deltaBuf;
    std::vector<float> inGainRamp;
    static constexpr double fadeMs = 20.0;
    double fs = 48000.0;
    int maxBlock = 64, channels = 2, quality = 0, latency = 0;
    bool prepared = false, parallel = false;
    int listenSlot = 0;
    bool deltaRuns = false;
    int deltaWarmUp = 0;                       // samples until its delays are full

    st::dsp::LoudnessMatch match;
    bool offline = false;
    std::atomic<bool> newStart { false };      // begin from what is kept
    std::atomic<bool> newlyGiven { false };    // ...which has come with setLearned(), for the settings as they are then
    std::atomic<bool> fromSilence { false };
    EngineSettings keptFor;                    // otherwise for these
    std::uint32_t heardSince = 0;              // the first frame of the histories that belongs to it
    struct Guess { float reach = 0.0f; std::uint32_t at = 0; };
    std::array<Guess, kNumSlots> guesses;      // how far each gets along its curve, and the frame that was worked out in
    using Numbers = std::array<std::atomic<float>, LearnedGain::size>;
    Numbers kept {}, given {};                 // the audio thread's own, and what setLearned() brings: neither overwrites the other

    std::atomic<st::AnalyzerSource*> tap { nullptr };
    std::atomic<int> tapSlot { 0 };

    // history frame accumulation
    int frameLength = 192, frameCount = 0;
    float frameIn = 0.0f, frameOut = 0.0f, frameGr = 0.0f, frameDet = -120.0f;

    void applySettings() noexcept;
    void arrange (bool atOnce) noexcept;
    bool isPlainSingle() const noexcept;
    void processSingle (float* const* d, CompSlot::Block, bool inGainMoves, float inGainNow, bool anySmoothing) noexcept;
    void processRack (float* const* d, CompSlot::Block, float inGainNow) noexcept;
    float blockGain = 0.0f, blockDetector = -120.0f, blockPeak = 0.0f;   // of the block just processed

    void beginFromLearned() noexcept;
    void keepLearned() noexcept;
    static void store (Numbers&, const LearnedGain&) noexcept;
    void follow (const EngineSettings& was, const EngineSettings& now) noexcept;
    /** What a change does to the level, how unsure that is, and the slowest attack and release on the way there. */
    struct Expected { float changeDb = 0.0f, doubt = 0.0f, attackMs = 0.0f, releaseMs = 0.0f; };
    Expected expectChange (const EngineSettings& was, const EngineSettings& now) noexcept;
};

} // namespace stcomp
