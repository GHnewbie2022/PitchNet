#pragma once

#include "../../JuceHeader.h"

namespace moreIcon
{
// The toolbar's "more" button: three dots in a 34 x 34 box at 2x, the size of
// the undo and quantize icons. Three rows (normal, hovered, pressed or
// disabled) in their colours, the Button class's sprite.
inline juce::Image makeToolbarSprite()
{
    constexpr int size = 34;
    juce::Image image(juce::Image::ARGB, size, size * 3, true);
    juce::Graphics g(image);
    const juce::Colour colours[] = { juce::Colour(0xFF9A9A9Au), juce::Colour(0xFFFFFFFFu),
                                     juce::Colour(0xFF3E3E3Eu) };
    constexpr float dot = 5.0f, gap = 4.5f;
    const float left = (size - (dot * 3.0f + gap * 2.0f)) * 0.5f;
    for (int row = 0; row < 3; ++row)
    {
        g.setColour(colours[row]);
        const float y = row * size + (size - dot) * 0.5f;
        for (int i = 0; i < 3; ++i)
            g.fillEllipse(left + i * (dot + gap), y, dot, dot);
    }
    return image;
}
} // namespace moreIcon
