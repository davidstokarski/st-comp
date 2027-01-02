#pragma once
#include "PluginProcessor.h"
#include "ui/Display.h"
#include "ui/Panels.h"
#include "ui/SlotRow.h"

class StCompEditor : public st::EditorBase, private juce::ValueTree::Listener
{
public:
    explicit StCompEditor (StCompProcessor&);
    ~StCompEditor() override;

    static constexpr int designWidth = 1040, designHeight = 690;
    static constexpr int displayY = 43, displayW = 960, displayH = 509, panelY = 450, footerHeight = 40, sidechainOverTiles = 408;

    void openMultiView() { if (multiView == nullptr) toggleMultiView(); }
    st::MultiView* getMultiView() noexcept { return multiView.get(); }
    void openSidechain() { if (sidechain == nullptr) toggleSidechain(); }
    stcomp::SidechainPopover* getSidechainPopover() noexcept { return sidechain.get(); }
    stcomp::LevelDisplay& getLevelDisplay() noexcept { return display; }
    stcomp::ControlPanel& getControlPanel() noexcept { return panel; }
    stcomp::SlotRow& getSlotRow() noexcept { return row; }
    stcomp::FooterBar& getFooter() noexcept { return footer; }
    /** Shows the controls of a compressor (0..3). */
    void selectSlot (int slot);
    /** Range and time of the level display (also in the footer's menus). */
    void setDisplay (float rangeDb, float seconds);
    /** Recording / tests: stops the display clock; frames are then advanced with stepFrame (deterministic). */
    void driveFramesManually() { clock.reset(); }
    void stepFrame (double dt) { onFrame (dt); }
    /** Tests: drops every kept picture, so that the next painting draws all of the window anew. */
    void forgetPictures();

private:
    StCompProcessor& proc;
    stcomp::LevelDisplay display;
    stcomp::SlotRow row;
    st::FrostPane leftGlass, rightGlass;             // the display shows through them, blurred
    static constexpr int blurReach = 20;             // px around a pane that its blur takes in
    double glassAge = 0.0;
    int panelPicture = -1;                           // LevelDisplay::getPictureCount() they show
    bool leftMoves = true, rightMoves = true;
    stcomp::MeterView meters;
    stcomp::ControlPanel panel;
    stcomp::FooterBar footer;
    std::unique_ptr<stcomp::SidechainPopover> sidechain;
    st::Animated sidechainFade;
    std::unique_ptr<st::MultiView> multiView;
    std::unique_ptr<st::FrameClock> clock;
    int shownSlot = 0;
    bool rackShown = false;                          // more than one compressor
    unsigned undone = 0;                             // the compressors that undo or redo has changed, one bit each
    juce::Image backdrop;
    float backdropScale = 0.0f;

    void layout (juce::Rectangle<int> body) override;
    void paintBackground (juce::Graphics&, juce::Rectangle<int> area) override;
    std::function<void (juce::Graphics&, juce::Rectangle<int>)> backdropBehind();
    void toggleMultiView();
    void toggleSidechain();
    void closeSidechain();
    void openSidechainFor (int slot);
    void followSelection();
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void placeSidechain();
    bool movesBehind (const st::FrostPane&, bool& moved) const;
    void onFrame (double dt);
};
