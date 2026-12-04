#pragma once

#include "../../JuceHeader.h"
#include "../../Utils/UI/UiScale.h"
#include "AppFont.h"

#include <functional>

/**
 * The interface-size picker: one segment per choice in uiscale::kChoices,
 * all of them on screen, so the choice is one click and needs no menu.
 */
class UiScaleChoice : public juce::Component
{
public:
    UiScaleChoice() { setMouseCursor(juce::MouseCursor::PointingHandCursor); }

    /** Shows a choice without telling anyone. */
    void setPercent(int percent)
    {
        const int value = uiscale::snapped(percent);
        if (value == chosen)
            return;
        chosen = value;
        repaint();
    }

    int getPercent() const { return chosen; }

    /** The segment a choice is drawn in. */
    juce::Rectangle<int> segmentBounds(int index) const
    {
        const int count = static_cast<int>(uiscale::kChoices.size());
        const int left = getWidth() * index / count;
        const int right = getWidth() * (index + 1) / count;
        return {left, 0, right - left, getHeight()};
    }

    void paint(juce::Graphics& g) override
    {
        const auto frame = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(glass ? juce::Colours::transparentBlack : juce::Colour(0xFF2A2A2Au));
        g.fillRoundedRectangle(frame, 5.0f);

        for (int i = 0; i < static_cast<int>(uiscale::kChoices.size()); ++i)
        {
            const auto segment = segmentBounds(i);
            const bool selected = uiscale::kChoices[static_cast<size_t>(i)] == chosen;
            if (selected)
            {
                g.setColour(glass && solidSelection ? juce::Colours::white.withAlpha(0.80f)
                            : glass ? juce::Colours::white.withAlpha(0.20f) : juce::Colour(0xFF5A5A5Au));
                g.fillRoundedRectangle(segment.toFloat().reduced(2.0f), 4.0f);
            }
            g.setColour(juce::Colour(selected ? (glass && solidSelection ? 0xFF15171Cu : 0xFFFFFFFFu)
                                              : (i == hovered ? 0xFFC8C8C8u : 0xFF9B9B9Bu)));
            g.setFont(AppFont::getFont(14.0f));
            g.drawText(juce::String(uiscale::kChoices[static_cast<size_t>(i)]) + "%", segment,
                       juce::Justification::centred, false);
        }

        g.setColour(glass ? juce::Colours::transparentBlack : juce::Colour(0xFF515151u));
        g.drawRoundedRectangle(frame, 5.0f, 1.0f);
    }

    /** Over a backdrop: see-through (the welcome screen's). */
    void setGlass(bool on, bool solidChosen = false)
    {
        glass = on;
        solidSelection = solidChosen;
        repaint();
    }

    void mouseMove(const juce::MouseEvent& event) override { setHovered(indexAt(event.getPosition())); }
    void mouseExit(const juce::MouseEvent&) override { setHovered(-1); }

    void mouseUp(const juce::MouseEvent& event) override
    {
        const int index = indexAt(event.getPosition());
        if (index < 0 || !isEnabled())
            return;
        const int value = uiscale::kChoices[static_cast<size_t>(index)];
        if (value == chosen)
            return;
        chosen = value;
        repaint();
        if (onChosen)
            onChosen(value);
    }

    /** The user picked another size. */
    std::function<void(int percent)> onChosen;

private:
    bool glass = false, solidSelection = false;
    int indexAt(juce::Point<int> point) const
    {
        if (!getLocalBounds().contains(point))
            return -1;
        for (int i = 0; i < static_cast<int>(uiscale::kChoices.size()); ++i)
            if (segmentBounds(i).contains(point))
                return i;
        return -1;
    }

    void setHovered(int index)
    {
        if (index == hovered)
            return;
        hovered = index;
        repaint();
    }

    int chosen = uiscale::kDefault;
    int hovered = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(UiScaleChoice)
};
