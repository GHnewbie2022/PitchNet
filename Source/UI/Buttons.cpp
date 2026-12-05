/*
  ==============================================================================

    Buttons.cpp
    Created: 23 Jun 2025 10:21:52am
    Author:  200gaga

  ==============================================================================
*/

#include "Buttons.h"
#include "../Utils/UI/Theme.h"
#include <array>
#include <cmath>
#include <vector>

Button::Button(juce::Image img)
:image(img), textX(0), textY(0)
{
    if (img.isValid())
        setSize((img.getWidth() + 1) / 2, (img.getHeight() + 1) / 3 / 2);
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
}

void Button::paintButton (juce::Graphics &g, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown)
{
    if (image.isValid())
        g.drawImage(theme::picture(image), (getWidth() - image.getWidth() / 2) / 2, (getHeight() - image.getHeight() / 3 / 2) / 2, image.getWidth() / 2, image.getHeight() / 3 / 2, 0, image.getHeight() * (shouldDrawButtonAsDown || !isEnabled() ? 2 : (shouldDrawButtonAsHighlighted ? 1 : 0)) / 3, image.getWidth(), image.getHeight() / 3);
    else
    {
        auto baseColour = findColour(juce::TextButton::buttonColourId).withMultipliedSaturation (hasKeyboardFocus (true) ? 1.3f : 0.9f).withMultipliedAlpha (isEnabled() ? 1.0f : 0.5f);
        if ((shouldDrawButtonAsDown || shouldDrawButtonAsHighlighted))
            baseColour = baseColour.contrasting (shouldDrawButtonAsDown ? 0.2f : 0.05f);
        g.setColour(shouldDrawButtonAsDown ? findColour(juce::TextButton::buttonOnColourId) : baseColour);
        g.fillRoundedRectangle(0, 0, getWidth(), getHeight(), getWidth() > 40 ? 13.f : 3.5f);
    }
    g.setFont(getLookAndFeel().getTextButtonFont(*this, getHeight()));
    g.setColour(isEnabled() ? findColour(shouldDrawButtonAsHighlighted ? juce::TextButton::textColourOnId : juce::TextButton::textColourOffId) : theme::grey(0xFF3E3E3Eu));
    g.drawText(getButtonText(), getLocalBounds().withX(textX).withY(textY), juce::Justification::centred);
}

void Button::setEnabled (bool shouldBeEnabled)
{
    juce::TextButton::setEnabled(shouldBeEnabled);
    setMouseCursor(shouldBeEnabled ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

void Button::setImage(juce::Image img)
{
    image = img;
    setSize((img.getWidth() + 1) / 2, (img.getHeight() + 1) / 3 / 2);
    repaint();
}

void Button::setTextPosition(int x, int y)
{
    textX = x;
    textY = y;
}

ToggleButton::ToggleButton()
{
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
    getToggleStateValue().addListener(this);
}

ToggleButton::~ToggleButton()
{
    getToggleStateValue().removeListener(this);
}

void ToggleButton::valueChanged(juce::Value&)
{
    // The glow is drawn by the parent and reaches past this button.
    if (auto* parent = getParentComponent())
        parent->repaint(getBounds().expanded(kGlowReach));
}

juce::Rectangle<int> ToggleButton::iconArea() const
{
    const int w = (image.getWidth() + 1) / 2;
    const int h = (image.getHeight() / 4 + 1) / 2;
    return { getX() + (getWidth() - w) / 2, getY() + (getHeight() - h) / 2, w, h };
}

juce::Image ToggleButton::glowImage() const
{
    if (glowCache.isValid() && glowGeneration == theme::generation())
        return glowCache;
    // Sprite pixels, two to a point. The pressed icon is stamped around a
    // ring so its thin strokes get a little body, then blurred and brightened:
    // the glow keeps the icon's shape and fades out over kGlowReach points.
    const int w = image.getWidth();
    const int rowH = image.getHeight() / 4;
    const int pad = 2 * kGlowReach;
    const auto pressed = theme::picture(image).getClippedImage({ 0, 2 * rowH, w, rowH });
    juce::Image shape(juce::Image::SingleChannel, w + 2 * pad, rowH + 2 * pad, true);
    {
        juce::Graphics c(shape);
        constexpr int kStamps = 16;
        constexpr float kThicken = 2.0f;
        for (int i = 0; i < kStamps; ++i)
        {
            const float a = juce::MathConstants<float>::twoPi * static_cast<float>(i) / kStamps;
            c.drawImageAt(pressed, pad + juce::roundToInt(kThicken * std::cos(a)),
                          pad + juce::roundToInt(kThicken * std::sin(a)));
        }
        c.drawImageAt(pressed, pad, pad);
    }
    // A Gaussian blur in floats: JUCE's box blur rounds to 8 bits on each of
    // its many passes, which cuts the faint tail off. Sigma 6 sprite pixels.
    const int sw = shape.getWidth();
    const int sh = shape.getHeight();
    std::vector<float> level(static_cast<size_t>(sw * sh));
    {
        const juce::Image::BitmapData from(shape, juce::Image::BitmapData::readOnly);
        for (int y = 0; y < sh; ++y)
            for (int x = 0; x < sw; ++x)
                level[static_cast<size_t>(y * sw + x)] = static_cast<float>(*from.getPixelPointer(x, y)) / 255.0f;
    }
    constexpr float kSigma = 6.0f;
    constexpr int kTaps = 24;
    std::array<float, 2 * kTaps + 1> kernel {};
    {
        float sum = 0.0f;
        for (int i = -kTaps; i <= kTaps; ++i)
            sum += kernel[static_cast<size_t>(i + kTaps)] = std::exp(-0.5f * static_cast<float>(i * i) / (kSigma * kSigma));
        for (auto& k : kernel)
            k /= sum;
    }
    const auto blur = [&](int count, int stride, int lines, int lineStride)
    {
        std::vector<float> line(static_cast<size_t>(count));
        for (int l = 0; l < lines; ++l)
        {
            float* at = level.data() + l * lineStride;
            for (int i = 0; i < count; ++i)
            {
                float v = 0.0f;
                for (int t = -kTaps; t <= kTaps; ++t)
                {
                    const int j = i + t;
                    if (j >= 0 && j < count)
                        v += kernel[static_cast<size_t>(t + kTaps)] * at[j * stride];
                }
                line[static_cast<size_t>(i)] = v;
            }
            for (int i = 0; i < count; ++i)
                at[i * stride] = line[static_cast<size_t>(i)];
        }
    };
    blur(sw, 1, sh, sw);
    blur(sh, sw, sw, 1);
    juce::Image glow(juce::Image::ARGB, sw, sh, true);
    {
        const auto accent = theme::palette().accent;
        juce::Image::BitmapData to(glow, juce::Image::BitmapData::writeOnly);
        constexpr float kGain = 1.5f;
        constexpr float kStrength = 0.5f;
        for (int y = 0; y < sh; ++y)
            for (int x = 0; x < sw; ++x)
                to.setPixelColour(x, y, accent.withAlpha(kStrength
                                                         * juce::jmin(1.0f, kGain * level[static_cast<size_t>(y * sw + x)])));
    }
    glowCache = glow;
    glowGeneration = theme::generation();
    return glowCache;
}

void ToggleButton::paintGlow(juce::Graphics& g) const
{
    const auto area = iconArea();
    const auto glow = glowImage();
    // Drawn at half size, like the sprite, centred on the icon.
    g.drawImage(glow, juce::Rectangle<int>(glow.getWidth() / 2, glow.getHeight() / 2)
                          .withCentre(area.getCentre())
                          .toFloat());
}

void ToggleButton::paintGlows(juce::Graphics& g, juce::Component& parent)
{
    if (theme::isDefault())
        return;
    for (auto* child : parent.getChildren())
    {
        auto* button = dynamic_cast<ToggleButton*>(child);
        if (button == nullptr || !button->isVisible() || !button->isEnabled() || !button->getToggleState()
            || !button->image.isValid())
            continue;
        if (!g.clipRegionIntersects(button->getBounds().expanded(2 * kGlowReach)))
            continue;
        button->paintGlow(g);
    }
}

void ToggleButton::setEnabled (bool shouldBeEnabled)
{
    juce::ToggleButton::setEnabled(shouldBeEnabled);
    setMouseCursor(shouldBeEnabled ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

void ToggleButton::setImage(juce::Image img)
{
    image = img;
    glowCache = {};
    setSize((img.getWidth() + 1) / 2, (img.getHeight() + 1) / 4 / 2);
    repaint();
}

void ToggleButton::paintButton (juce::Graphics &g, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown)
{
    setAlpha(isEnabled() ? 1.f : 0.3f);
    if (image.isValid())
    {
        g.drawImage(theme::picture(image), (getWidth() - (image.getWidth() + 1) / 2) / 2, (getHeight() - (image.getHeight() / 4 + 1) / 2) / 2, (image.getWidth() + 1) / 2, (image.getHeight() / 4  + 1) / 2, 0, ((shouldDrawButtonAsHighlighted ? 1 : 0) + (getToggleState() ? 2 : 0)) * image.getHeight() / 4 , image.getWidth(), image.getHeight() / 4);
    }
    else
    {
        g.setColour(theme::grey(shouldDrawButtonAsHighlighted ? 0xFF727272u : 0xFF565656u));
        g.fillRoundedRectangle(0, 0, getWidth(), getHeight(), getWidth() > 40 ? 13.f : 3.5f);
    }
    g.setFont(juce::Font("Montserrat", "Medium", 14.f).withPointHeight(14.f));
    g.setColour(theme::grey(getToggleState() ? 0xFFE6E6E6u : 0xFF9B9B9Bu));
    g.drawText(getButtonText(), getLocalBounds(), juce::Justification::centred);
}