#pragma once
#include "../Params.h"

namespace stcomp::style
{

/** ST Comp's identity: the family's near-black graphite in the silk style, warm white (Theme::accent) for everything
    you set, purple (grColour) for gain reduction and blue (Theme::positive) for upward gain.
    Called once from the processor constructor. */
void applyTheme();

/** The whole window behind everything: neutral graphite, lighter at the top, with the header and footer strips. */
void paintBackdrop (juce::Graphics&, juce::Rectangle<float> window, float headerHeight, float footerHeight);

/** Face of a knob on glass: dark, with a thin outline that is open at the bottom. `lift` lightens it (hover, drag). */
void paintKnobFace (juce::Graphics&, juce::Point<float> centre, float radius, float lift = 0.0f);

/** Knob travel: -140..+140 degrees from 12 o'clock. */
constexpr float knobTravel = 140.0f * juce::MathConstants<float>::pi / 180.0f;
inline float knobAngle (float normalised) { return knobTravel * (2.0f * normalised - 1.0f); }
/** An arc with round ends (angles from 12 o'clock); a dot when both ends meet. */
void strokeArc (juce::Graphics&, juce::Point<float> centre, float radius, float from, float to, float width);
/** A short radial mark with round ends. */
void addRadial (juce::Path&, juce::Point<float> centre, float angle, float r0, float r1);

/** Writes one line centred on x, standing on `baseline`. */
void textOn (juce::Graphics&, const juce::String&, const juce::Font&, float centreX, float baseline);

/** The darkest round surface (around the centre dial) and its unlit ticks. */
juce::Colour dialWell();
juce::Colour dialTick();

void paintTray (juce::Graphics&, juce::Rectangle<float> area);
void paintGlass (juce::Graphics&, juce::Rectangle<float> box, float radius = 8.0f, float opacity = 1.0f);

/** Gain-reduction colour (purple), upward gain colour (blue). */
juce::Colour grColour();
juce::Colour upColour();
inline juce::Colour gainColour (float gainDb) { return gainDb > 0.0f ? upColour() : grColour(); }

} // namespace stcomp::style
