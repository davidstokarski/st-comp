#pragma once
#include "../PluginProcessor.h"

namespace stcomp
{

/** ST Comp's card in the multiview (st::MultiView via StCompProcessor::createStripView). Small: how much it takes away.
    Otherwise the level of the last seconds with the gain change coming down from the top and the threshold line, to drag
    when the card is open; the chip opens the style menu. Of several compressors the threshold, the style and the knobs are those of
    the selected one (the menu picks another), the levels and the gain change those of all. */
class CompStrip : public st::CardView
{
public:
    explicit CompStrip (StCompProcessor&);

private:
    StCompProcessor& proc;
    st::card::History history;

    static constexpr float rangeDb = 48.0f;
    static float yOf (float db, juce::Rectangle<float> r) { return r.getY() + 30.0f - db / rangeDb * (r.getHeight() - 30.0f); }
    void paintPicture (juce::Graphics&, juce::Rectangle<float>, Mode) override;
    bool advance (double dt) override { return history.update (dt); }
    Heading getHeading() const override;
    std::vector<Handle> getHandles (juce::Rectangle<float>) const override;
    std::vector<KnobSpec> getKnobs() const override;
    void showStyleMenu();
    /** A parameter of the compressor that is selected, by the ID that the first one has. */
    juce::RangedAudioParameter& own (const juce::String& id) const { return proc.param (slotId (proc.getSelectedSlot(), id)); }
};

} // namespace stcomp
