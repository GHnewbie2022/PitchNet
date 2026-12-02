#pragma once

#include "../../JuceHeader.h"

namespace snapIcon
{
// The Snap button's icon - a horseshoe magnet, poles down (Cubase's) - in
// a 30 x 30 box at 2x, the size of the other tools' rows. The poles are cut
// off from the arch by a thin gap, as magnets are drawn.
inline void draw(juce::Graphics& g, juce::Colour colour,
                 const juce::AffineTransform& transform = {})
{
    g.setColour(colour);
    juce::Path arch;
    arch.startNewSubPath(5.5f, 21.0f);
    arch.lineTo(5.5f, 14.5f);
    arch.addCentredArc(15.0f, 14.5f, 9.5f, 9.5f, 0.0f,
                       -juce::MathConstants<float>::halfPi,
                       juce::MathConstants<float>::halfPi, false);
    arch.lineTo(24.5f, 21.0f);
    juce::Path stroke;
    juce::PathStrokeType(7.0f, juce::PathStrokeType::curved, juce::PathStrokeType::butt)
        .createStrokedPath(stroke, arch);
    g.fillPath(stroke, transform);

    juce::Path poles;
    poles.addRectangle(2.0f, 22.5f, 7.0f, 6.0f);
    poles.addRectangle(21.0f, 22.5f, 7.0f, 6.0f);
    g.fillPath(poles, transform);
}

// The toolbar sprite: four 30 px rows at 2x (off, off hovered, on, on
// hovered), in the colours of the other tools.
inline juce::Image makeToolbarSprite()
{
    constexpr int width = 30, row = 30;
    juce::Image image(juce::Image::ARGB, width, row * 4, true);
    juce::Graphics g(image);
    const juce::Colour colours[] = { juce::Colour(0xFF9A9A9Au), juce::Colour(0xFFFFFFFFu),
                                     juce::Colour(0xFFFF5600u), juce::Colour(0xFFF9855Du) };
    for (int i = 0; i < 4; ++i)
        draw(g, colours[i],
             juce::AffineTransform::translation(0.0f, static_cast<float>(i * row)));
    return image;
}
} // namespace snapIcon
