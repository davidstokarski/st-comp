#pragma once
#include "PluginProcessor.h"
#include "ui/Display.h"
#include "ui/Panels.h"

class StCompEditor : public st::EditorBase
{
public:
    explicit StCompEditor (StCompProcessor&);
    ~StCompEditor() override;

    static constexpr int designWidth = 1040, designHeight = 690;
    static constexpr int displayY = 43, displayW = 960, displayH = 509, panelY = 450, footerHeight = 40, kneeSize = 154;

    void openMultiView() { if (multiView == nullptr) toggleMultiView(); }
    st::MultiView* getMultiView() noexcept { return multiView.get(); }
    void openSidechain() { if (sidechain == nullptr) toggleSidechain(); }
    stcomp::SidechainPopover* getSidechainPopover() noexcept { return sidechain.get(); }
    stcomp::LevelDisplay& getLevelDisplay() noexcept { return display; }
    stcomp::ControlPanel& getControlPanel() noexcept { return panel; }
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
    /** Glass that is painted again and again along with the display, but keeps its picture while nothing behind it moves. */
    struct KeptGlass : public st::FrostPane
    {
        using st::FrostPane::FrostPane;
        void contentChanged() { ++content; repaint(); }
        void paint (juce::Graphics& g) override { still.draw (g, *this, getLocalBounds(), content, [this] (juce::Graphics& p) { st::FrostPane::paint (p); }); }
        int content = 0;
        st::StillPicture<int> still;
    };
    KeptGlass kneeGlass;                             // the display shows through them, blurred
    st::FrostPane leftGlass, rightGlass;
    static constexpr int blurReach = 20;             // px around a pane that its blur takes in
    double glassAge = 0.0;
    int kneePicture = -1, panelPicture = -1;         // LevelDisplay::getPictureCount() they show
    bool kneeMoves = true, leftMoves = true, rightMoves = true;
    stcomp::MeterView meters;
    stcomp::KneeView knee;
    stcomp::ControlPanel panel;
    stcomp::FooterBar footer;
    std::unique_ptr<stcomp::SidechainPopover> sidechain;
    st::Animated sidechainFade;
    std::unique_ptr<st::MultiView> multiView;
    std::unique_ptr<st::FrameClock> clock;
    juce::Image backdrop;
    float backdropScale = 0.0f;

    void layout (juce::Rectangle<int> body) override;
    void paintBackground (juce::Graphics&, juce::Rectangle<int> area) override;
    std::function<void (juce::Graphics&, juce::Rectangle<int>)> backdropBehind();
    void toggleMultiView();
    void toggleSidechain();
    void closeSidechain();
    void placeSidechain();
    bool movesBehind (const st::FrostPane&, bool& moved) const;
    void onFrame (double dt);
};
