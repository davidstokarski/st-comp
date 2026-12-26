#pragma once
#include "Style.h"

namespace stcomp
{

/*  Lines given as one y per pixel column, drawn straight into the pixels of an image (premultiplied ARGB). For pictures that are
    made anew in every frame: a path would have to be stroked, and every line here is a function of x anyway. */
namespace pixels
{
    using st::dsp::Float4;

    inline float clamp01 (float v) noexcept { return juce::jmin (1.0f, juce::jmax (0.0f, v)); }
    inline Float4 clamp01 (Float4 v) noexcept { return st::dsp::smaller (st::dsp::four (1.0f), st::dsp::larger (st::dsp::four (0.0f), v)); }

    /** Four pixels next to each other from their channels, 0..255 with the 0.5 for rounding already added. */
    void write (juce::uint32* px, Float4 a, Float4 r, Float4 g, Float4 b) noexcept;

    /** The stretch of a line that belongs to each pixel column: from halfway to the column before it to halfway to the next. */
    struct Line
    {
        /** One y per column; the line goes on level at both ends. */
        void follow (const std::vector<float>& y, int columns);

        static constexpr int padding = 4;   // so that four columns can be read at once
        std::vector<float> centre, reach;   // [column + 1]: there is one more at both ends
    };

    /** What the pixels of an image stand for: row 0 is `firstRow` of the picture. */
    struct Target
    {
        juce::uint32* data = nullptr;
        int stride = 0, columns = 0, firstRow = 0, endRow = 0;

        Target() = default;
        Target (const juce::Image::BitmapData&, int firstRow = 0);
        juce::uint32* at (int column, int row) const noexcept { return data + column + (row - firstRow) * stride; }
    };

    /** Draws a line, or one between it and the level `towards` (`part` of the way there). `across` = its opacity per column,
        filled up with zeros to a multiple of four; `down` = per row of the picture, falling (or none). */
    void stroke (const Target&, const Line&, float towards, float part, float width, juce::Colour, float alpha,
                 const std::vector<float>& across, const std::vector<float>* down = nullptr);

    /** Columns that fillBody() works on together: images for it are as many columns wide as a multiple of this. */
    constexpr int stripWidth = 16;
    constexpr int paddedWidth (int columns) noexcept { return (columns + stripWidth - 1) / stripWidth * stripWidth; }

    /** Overwrites the image with the soft body below a line, and the band between `top` and the line below it (which can be the
        same one: then there is no band). One value per column, filled up to paddedWidth() (with zeros in `across`, their opacity);
        `strength` = the body's opacity per row of the picture, `bandStrength` = the band's. */
    void fillBody (const Target&, const std::vector<float>& top, const std::vector<float>& line, const std::vector<float>& across,
                   const std::vector<float>& strength, juce::Colour body, juce::Colour band = {}, float bandStrength = 0.0f);
}

} // namespace stcomp
