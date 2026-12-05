/*
  ==============================================================================

    Buttons.h
    Created: 23 Jun 2025 10:21:52am
    Author:  200gaga

  ==============================================================================
*/

#pragma once
#include "../JuceHeader.h"

class Button : public juce::TextButton
{
public:
    Button(juce::Image img = juce::Image());
    void paintButton (juce::Graphics &g, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;
    void setEnabled (bool shouldBeEnabled);
    void setImage(juce::Image img);
    void setTextPosition(int x, int y);
private:
    juce::Image image;
    int textX, textY;
};

class ToggleButton : public juce::ToggleButton, private juce::Value::Listener
{
public:
    ToggleButton();
    ~ToggleButton();
    void paintButton (juce::Graphics &g, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;
    void setEnabled (bool shouldBeEnabled);
    void setImage(juce::Image img);

    // How far a pressed button's glow reaches past its bounds, in points.
    static constexpr int kGlowReach = 16;
    // Paints, behind the parent's pressed icon buttons, a glow in the
    // scheme's accent: the parent calls this from its paint() before the
    // buttons draw. Nothing is drawn in the default scheme.
    static void paintGlows(juce::Graphics& g, juce::Component& parent);
private:
    void valueChanged(juce::Value&) override;
    void paintGlow(juce::Graphics& g) const;
    juce::Image glowImage() const;
    juce::Rectangle<int> iconArea() const;

    juce::Image image;
    // The glow, kept until the image or the scheme changes.
    mutable juce::Image glowCache;
    mutable juce::uint32 glowGeneration = 0;
};
