#pragma once

#include "../../JuceHeader.h"
#include "../../Utils/Constants.h"
#include "../../Utils/UI/Theme.h"

/**
 * A rounded card container component with consistent styling.
 * Used for piano roll, panels, and other content areas.
 */
class RoundedCard : public juce::Component
{
public:
    RoundedCard();
    ~RoundedCard() override = default;

    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;
    void resized() override;

    void setContentComponent(juce::Component* content);
    juce::Component* getContentComponent() const { return contentComponent; }

    void setCornerRadius(float radius) { cornerRadius = radius; repaint(); }
    void setBackgroundColour(juce::Colour colour) { setBackgroundColour([colour] { return colour; }); }
    void setBorderColour(juce::Colour colour) { setBorderColour([colour] { return colour; }); }
    /** A colour read when drawn: one that follows the colour scheme. */
    void setBackgroundColour(std::function<juce::Colour()> colour) { backgroundColour = std::move(colour); repaint(); }
    void setBorderColour(std::function<juce::Colour()> colour) { borderColour = std::move(colour); repaint(); }
    void setPadding(int p) { padding = p; resized(); }

private:
    juce::Component* contentComponent = nullptr;
    float cornerRadius = 8.0f;
    std::function<juce::Colour()> backgroundColour { [] { return APP_COLOR_SURFACE; } };
    std::function<juce::Colour()> borderColour { [] { return APP_COLOR_BORDER; } };
    int padding = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RoundedCard)
};
