#pragma once
#include "Display.h"

namespace stcomp
{

/** The compressors of the rack as a row of tiles over the left panel, each a KneeView on glass: the selected one large, the others
    small, and a "+" after them while there is room. From two on a line above them shows how they are connected, one after the other
    or side by side, with a button in it that changes that. Tiles grow, move and come in with easing.

    With one compressor it is the knee display that ST Comp has always had, and the "+". */
class SlotRow : public juce::Component
{
public:
    /** `backdrop` paints what is behind the levels, in the display's coordinates. */
    SlotRow (StCompProcessor&, LevelDisplay&, std::function<void (juce::Graphics&, juce::Rectangle<int>)> backdrop);

    static constexpr int left = 22, bottom = 501, gap = 8;      // in the window
    static juce::Rectangle<int> getArea() { return { 0, 305, 512, 222 }; }

    /** Call every frame. */
    void tick (double dt);
    /** Everything where it belongs at once (a window that opens). */
    void settle();
    /** The levels behind it have changed in a way no frame of them tells (range, time). */
    void levelsReplaced() { for (auto& t : tiles) t.glass.contentChanged(); }
    void forgetPictures();
    bool isHeld() const noexcept { return std::any_of (tiles.begin(), tiles.end(), [] (auto& t) { return t.view.isHeld(); }); }

    KneeView& getTile (int slot) noexcept { return tiles[(size_t) slot].view; }
    juce::Button& getAddButton() noexcept { return add; }
    juce::Button& getRoutingButton() noexcept { return routing; }

    std::function<void (int slot)> onSelect;

    void paint (juce::Graphics&) override;

private:
    /** Glass that is painted again and again along with the display, but keeps its picture while nothing behind it moves. */
    struct KeptGlass : public st::FrostPane
    {
        using st::FrostPane::FrostPane;
        void contentChanged() { ++content; repaint(); }
        void paint (juce::Graphics& g) override { still.draw (g, *this, getLocalBounds(), content, [this] (juce::Graphics& p) { st::FrostPane::paint (p); }); }
        int content = 0;
        st::StillPicture<int> still;
    };
    struct Tile
    {
        Tile (SlotRow&, int slot);
        KeptGlass glass;
        KneeView view;
        st::Animated grown, there;      // how large (0..1), and how much of it is there
        int picture = -1;               // LevelDisplay::getPictureCount() that the glass shows
        bool moves = true;
        float centre = 0.0f, top = 0.0f;
    };
    /** A dark chip like the style's: text or a plus. */
    struct Chip : public juce::Button
    {
        Chip (const juce::String& text, const juce::String& tooltip);
        void paintButton (juce::Graphics&, bool highlighted, bool down) override;
    };

    StCompProcessor& proc;
    LevelDisplay& display;
    std::function<void (juce::Graphics&, juce::Rectangle<int>)> backdrop;
    std::array<Tile, kNumSlots> tiles;
    Chip add { "+", "Add a compressor: up to four, one after the other or side by side" }, routing { "Series", {} };
    st::Animated several, parallel, room;           // how much there is of the line, of its parallel form, and of the "+"
    double glassAge = 0.0;
    int shownParallel = -1;

    struct Line
    {
        std::array<float, 2 * kNumSlots> at;        // x and top of each tile; x < 0: not there
        std::array<float, 2> shown;                 // several, parallel
        bool operator== (const Line&) const = default;
    } line {};
    st::StillPicture<Line> stillLine;

    bool isThere (int slot) const { return proc.isSlotOn (slot); }
    void aim();
    void place();
    void paintLine (juce::Graphics&) const;
    juce::Rectangle<int> lineArea() const { return getLocalBounds().withHeight (getHeight() - 40); }
    void showMenu (int slot);
};

} // namespace stcomp
