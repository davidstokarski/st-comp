#pragma once
#include "Params.h"
#include "dsp/Engine.h"

class StCompProcessor : public st::ProcessorBase,
                        private juce::AudioProcessorValueTreeState::Listener,
                        private juce::AsyncUpdater
{
public:
    StCompProcessor();
    ~StCompProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;
    bool isBusesLayoutSupported (const BusesLayout&) const override;

    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    /** ST Comp's module in the multiview (st::MultiView). */
    std::unique_ptr<juce::Component> createStripView() override;
    int getStripWidth (int height) const override;
    st::InstanceRegistry::Card getCard() const override;
    double getTailLengthSeconds() const override { return 0.0; }

    stcomp::Engine& getEngine() noexcept { return engine; }
    const stcomp::Engine& getEngine() const noexcept { return engine; }

    // ---- the compressors of the rack, 0..3 (any thread)
    bool isSlotOn (int slot) const noexcept { return slot <= 0 || refs.slots[(size_t) slot].on.getBool(); }
    bool isSlotBypassed (int slot) const noexcept { return refs.slots[(size_t) slot].bypass.getBool(); }
    int getNumSlotsOn() const noexcept;
    bool isParallel() const noexcept { return refs.routing.getInt() == (int) stcomp::Routing::parallel; }
    /** The style that plays: `style`, or one of those that came later. */
    int getStyle (int slot = 0) const noexcept;
    bool isUpward (int slot = 0) const noexcept { return stcomp::getStyleInfo (getStyle (slot)).upward; }
    /** Compressor settings as the parameters say now (knee display, tests). */
    stcomp::CompSettings getCompSettings (int slot = 0) const noexcept;
    stcomp::SidechainSettings getSidechainSettings (int slot = 0) const noexcept;

    /** The levels to show for a compressor: its own, or those of the whole plug-in while it is the only one. */
    const st::LevelHistory& getHistory (int slot) const noexcept { return getNumSlotsOn() > 1 ? engine.getSlot (slot).history : engine.history; }
    /** Whether anything can come in at the side-chain input. */
    bool hasSidechainInput() const { return getBusCount (true) > 1 && getChannelCountOfBus (true, 1) > 0; }

    /** The compressor that the window shows, or the next one that is there. Kept with the session, not part of presets. */
    int getSelectedSlot() const noexcept;
    void setSelectedSlot (int slot);

    // ---- what the window does with them (message thread), each one undo step
    /** One parameter, as a whole gesture. */
    void change (const juce::String& id, float plain);
    /** Switched on, Auto Gain measures: also in a session from when it was an estimate, unless that has been asked for. */
    void setAutoGain (bool on);
    void setAutoGainMode (stcomp::AutoGain);
    /** Side-chain Listen off, but for one compressor (part of the step that is going on). */
    void stopListening (int except);
    void setStyle (int slot, int style);
    /** A new compressor, as Init has it, in the first free place; it is the selected one then. -1 if all are in use. */
    int addSlot();
    /** Takes one out (not the first). The others stay where they are: automation belongs to a place in the rack. */
    void removeSlot (int slot);
    void resetSlot (int slot);
    /** Gives `to` the settings of `from`, and takes it into use. */
    void copySlot (int from, int to);
    /** Two compressors change places: how their order in the chain is changed. */
    void swapSlots (int a, int b);

    double getSampleRateOrDefault() const noexcept { return getSampleRate() > 0.0 ? getSampleRate() : 48000.0; }

    void reset() override { engine.startAgain(); }
    void prepareState (juce::ValueTree& state, const juce::ValueTree& saved, Origin) const override;
    void stateRestored() override;
    void addToSession (juce::ValueTree& window) const override;
    void takeFromSession (const juce::ValueTree& window) override;

    /** What the detector of the selected compressor hears before its side-chain EQ (the main input, the compressor before it, or the
        side-chain input when External is on). */
    st::AnalyzerSource sidechainAnalyzer;

    /** Applies a pending oversampling / lookahead change now (normally done asynchronously on the message thread). */
    void applyPendingChanges();

private:
    stcomp::Engine engine;
    struct Refs
    {
        struct Slot
        {
            st::params::Ref on, bypass, style, extraStyle, threshold, ratio, knee, range, attack, release, releaseFast, autoRelease, hold, lookahead,
                            character, drive, mix, outGain, link, scExt, scListen, scGain, scLowCut, scHighCut, scBellFreq, scBellGain, scBellQ;
        };
        std::array<Slot, stcomp::kNumSlots> slots;       // (the first one's `on` isn't bound: it always is)
        st::params::Ref inGain, autoGain, autoGainMode, channelMode, quality, bypass, delta, routing, rackGain;
        void bind (juce::AudioProcessorValueTreeState&);
    } refs;
    st::params::ChangeWatcher watcher { apvts };
    std::atomic<bool> prepared { false };
    std::atomic<int> selectedSlot { 0 };

    stcomp::EngineSettings readSettings() const noexcept;
    void updateEngineSettings() noexcept;
    static juce::StringArray latencyIds();
    void asOneStep (const juce::String& name, const std::function<void()>& change);
    void set (const juce::String& id, float normalised);
    void setToInit (int slot);
    void parameterChanged (const juce::String&, float) override { triggerAsyncUpdate(); }
    void handleAsyncUpdate() override { applyPendingChanges(); }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StCompProcessor)
};
