#pragma once
#include "Compressor.h"
#include "Character.h"
#include "SidechainEq.h"

namespace stcomp
{

/** What belongs to one compressor of the rack. */
struct SlotSettings
{
    CompSettings comp;
    float outputDb = 0.0f;
    int character = (int) Character::clean;
    float drive = 0.0f;          // 0..1
    float mix = 1.0f;            // 0..1
    float lookaheadMs = 0.0f;
    SidechainSettings sidechain;
    bool externalSidechain = false;
    bool listen = false;         // output what the detector hears
    bool on = false;             // it is there at all
    bool bypass = false;         // there, but silenced

    ST_EQUAL_IF_ALL_MEMBERS_ARE (SlotSettings)
};

/** One compressor of the rack with everything around it:

      [M/S encode] -> detector: its own input or the side chain -> side-chain level / EQ -> Compressor gain
      -> lookahead delay -> gain -> [M/S decode] -> oversample -> style colour + character drive -> downsample     (compress)
      -> make-up -> Mix with its latency-aligned input -> output gain -> its share of the rack                     (process)

    With a single compressor Engine does the second line itself, in one pass with the rest. Audio thread after prepare(). */
class CompSlot
{
public:
    void prepare (double sampleRate, int maxBlockSize, int numChannels, int quality);
    void reset() noexcept;
    /** Re-prepares the oversampled part: message thread, processing suspended. */
    void setQuality (int index);
    void setSettings (const SlotSettings&) noexcept;
    const SlotSettings& getSettings() const noexcept { return settings; }

    int lookaheadFor (float ms) const noexcept { return juce::jlimit (0, maxLookahead, (int) std::lround ((double) juce::jmax (0.0f, ms) * 0.001 * fs)); }
    int oversamplingLatency (int qualityIndex) const noexcept { return oversampler.getLatencySamples (juce::jlimit (0, 3, qualityIndex)); }
    int getLatencySamples() const noexcept { return lookaheadSamples + oversamplingLatency (quality); }
    /** The longest a compressor can have at this rate. */
    int getMaxLatency() const noexcept { return maxLatency; }

    /** Where it stands in the rack: how much later than the input its own input is, and how much longer the others take. */
    void setPlace (int samplesBefore, int samplesToWait) noexcept;
    /** Empties delays that haven't been in use, for when they begin to be: those of the routing, those of Delta. */
    void clearPlace() noexcept { keyDelay.reset(); waitDelay.reset(); clearDelta(); }
    void clearDelta() noexcept { deltaBefore.reset(); deltaAfter.reset(); }

    /** What a compressor is given with every block. */
    struct Block
    {
        int numCh = 2, n = 0;
        ChannelMode mode = ChannelMode::stereo;
        const juce::AudioBuffer<float>* key = nullptr;       // the side-chain input, if there is one
        bool listening = false;                              // keep what the detector hears (getListen)
        st::AnalyzerSource* tap = nullptr;                   // gets it before the side-chain EQ
        bool output = true;                                  // false: Engine puts the output gain on, behind its measurement
    };

    /** Detector to colour, in place. `taken`: gets what the gain takes away (x - gain x), or null. */
    void compress (float* const* d, const Block&, float* const* taken = nullptr) noexcept;

    /** All of it, in place. In series the result is the chain's signal; in parallel (`sum` given) it is added there. `delta` is what the
        compressors before it have taken away, and gets its own (null: nobody wants to know). */
    void process (float* const* x, const Block&, float* const* sum, float* const* delta) noexcept;

    /** Keeps the delayed input warm while Engine does without it. */
    void feedDry (float* const* x, int numCh, int n) noexcept
    {
        for (int c = 0; c < numCh; ++c) dryDelay.feedChannel (c, x[c], n);
        dryDelay.advance (n);
        waitRuns = false;
    }

    const float* getListen (int ch) const noexcept { return listenBuf.getReadPointer (ch); }
    const Compressor& getCompressor() const noexcept { return comp; }
    /** The gain change of the last block on average. */
    float getMeanGainDb() const noexcept { return meanGain; }

    st::dsp::LinearSmoother outGain, makeup, mixAmount;
    st::dsp::LinearSmoother share;           // of the rack: 0 or 1 in series, one of as many as there are in parallel
    bool active = false;                     // being processed
    st::dsp::LevelSpread levels;             // what its detector hears while it is loud

    // Meters (any thread)
    std::atomic<float> grDb { 0.0f };          // strongest gain change of the last block (< 0 reduction, > 0 upward)
    std::atomic<float> detectorDb { -120.0f }; // detector peak of the last block
    st::LevelHistory history;                  // its own input, output and gain change

    /** One block for the history, and a frame of it. */
    void meter (float inPeak, float outPeak, float gr, float det) noexcept;
    void pushFrame() noexcept;
    void clearFrame() noexcept { frameIn = frameOut = frameGr = 0.0f; frameDet = -120.0f; }

private:
    SlotSettings settings;
    Compressor comp;
    CharacterStage character;
    SidechainEq scEq;
    st::dsp::Oversampler oversampler;
    st::dsp::DelayLine lookahead, dryDelay, keyDelay, waitDelay;
    st::dsp::DelayLine deltaBefore, deltaAfter;  // around the gain: past the lookahead, past the oversampling (and the wait)
    juce::AudioBuffer<float> detector, listenBuf, keyBuf, dry, takenBuf;
    std::vector<float> mixRamp, shareRamp;
    double fs = 48000.0;
    int maxBlock = 64, channels = 2, quality = 0, lookaheadSamples = 0, maxLookahead = 0, maxLatency = 0, wait = 0;
    bool waitRuns = false;                       // waitDelay holds what was heard last
    float lastColour = 0.0f, meanGain = 0.0f;
    float frameIn = 0.0f, frameOut = 0.0f, frameGr = 0.0f, frameDet = -120.0f;

    void placeDelays() noexcept;
};

} // namespace stcomp
