#pragma once

#include "../../JuceHeader.h"
#include "../../Utils/UI/UiScale.h"
#include "../../Utils/UI/Theme.h"
#include "AppFont.h"
#include "Motion.h"

#include <functional>

/**
 * The interface-size picker: one segment per choice in uiscale::kChoices,
 * all of them on screen, so the choice is one click and needs no menu.
 *
 * The highlight slides to the segment pressed first (the user, 2026-12-05;
 * motion.md: about 200 ms, its leading edge first), and only then is the
 * new size told (onChosen) - the size changes the whole layout, the picker
 * with it, and a slide under that would not be seen. Pressed again on the
 * way, it turns from where it is and tells only where it lands. With
 * Reduce Motion it is told at once.
 */
class UiScaleChoice : public juce::Component
{
public:
    UiScaleChoice() { setMouseCursor(juce::MouseCursor::PointingHandCursor); }

    static constexpr float kSlideMs = 200.0f, kLead = 0.25f;

    /** Shows a choice without telling anyone (the highlight there at once). */
    void setPercent(int percent)
    {
        const int value = uiscale::snapped(percent);
        if (value == chosen && !sliding)
            return;
        chosen = value;
        sliding = false;
        frames.reset();
        land();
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

    /** The highlight as drawn now (tests). */
    juce::Rectangle<float> highlightBounds() const
    {
        return {left, 2.0f, right - left, static_cast<float>(getHeight()) - 4.0f};
    }
    bool isSliding() const { return sliding; }

    void resized() override
    {
        if (!sliding)
            land();
    }

    void paint(juce::Graphics& g) override
    {
        const auto frame = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(glass ? juce::Colours::transparentBlack : theme::grey(0xFF2A2A2Au));
        g.fillRoundedRectangle(frame, 5.0f);

        // The highlight, where it is (sliding, or on the size in use).
        const auto highlight = highlightBounds();
        g.setColour(glass && solidSelection ? juce::Colours::white.withAlpha(0.80f)
                    : glass ? juce::Colours::white.withAlpha(0.20f) : theme::grey(0xFF5A5A5Au));
        g.fillRoundedRectangle(highlight, 4.0f);

        for (int i = 0; i < static_cast<int>(uiscale::kChoices.size()); ++i)
        {
            const auto segment = segmentBounds(i);
            // Lit: the highlight over most of it.
            const auto over = highlight.getIntersection(segment.toFloat());
            const bool selected = over.getWidth() >= static_cast<float>(segment.getWidth()) * 0.5f;
            // Over the welcome screen's glass, as it was; on the panel, in the scheme.
            const juce::uint32 ink = selected ? (glass && solidSelection ? 0xFF15171Cu : 0xFFFFFFFFu)
                                              : (i == hovered ? 0xFFC8C8C8u : 0xFF9B9B9Bu);
            g.setColour(glass ? juce::Colour(ink) : theme::grey(ink));
            g.setFont(AppFont::getFont(14.0f));
            g.drawText(juce::String(uiscale::kChoices[static_cast<size_t>(i)]) + "%", segment,
                       juce::Justification::centred, false);
        }

        g.setColour(glass ? juce::Colours::transparentBlack : theme::grey(0xFF515151u));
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
        choose(uiscale::kChoices[static_cast<size_t>(index)]);
    }

    /** A size pressed: the highlight slides there, then it is told. */
    void choose(int value)
    {
        value = uiscale::snapped(value);
        if (value == chosen)
            return;
        chosen = value;
        if (motion::stillWanted()())
        {
            land();
            repaint();
            if (onChosen)
                onChosen(value);
            return;
        }
        const auto to = segmentBounds(indexOf(value)).toFloat().reduced(2.0f);
        fromLeft = left;
        fromRight = right;
        toLeft = to.getX();
        toRight = to.getRight();
        elapsed = 0.0f;
        sliding = true;
        if (frames == nullptr)
        {
            last = juce::Time::getMillisecondCounterHiRes();
            frames = std::make_unique<juce::VBlankAttachment>(this, [this] {
                const double now = juce::Time::getMillisecondCounterHiRes();
                const double ms = juce::jlimit(0.0, 50.0, now - last);
                last = now;
                advance(ms);
            });
        }
    }

    /** One step of `ms` (the screen's frames; tests). Landed: told. */
    void advance(double ms)
    {
        if (!sliding)
            return;
        elapsed += static_cast<float>(ms);
        const float t = elapsed / kSlideMs;
        const float lead = motion::ease(t / (1.0f - kLead));
        const float trail = motion::ease((t - kLead) / (1.0f - kLead));
        const bool rightward = toLeft >= fromLeft;
        const auto mix = [](float a, float b, float k) { return a + (b - a) * k; };
        right = mix(fromRight, toRight, rightward ? lead : trail);
        left = mix(fromLeft, toLeft, rightward ? trail : lead);
        repaint();
        if (t < 1.0f)
            return;
        land();
        sliding = false;
        // Told after this frame, off the frame's own call: the size it sets
        // changes this picker's layout (and may remove its frames).
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<UiScaleChoice>(this)] {
            if (safe == nullptr)
                return;
            safe->frames.reset();
            if (!safe->sliding && safe->onChosen)
                safe->onChosen(safe->chosen);
        });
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

    static int indexOf(int value)
    {
        for (int i = 0; i < static_cast<int>(uiscale::kChoices.size()); ++i)
            if (uiscale::kChoices[static_cast<size_t>(i)] == value)
                return i;
        return 0;
    }
    void land()
    {
        const auto at = segmentBounds(indexOf(chosen)).toFloat().reduced(2.0f);
        left = at.getX();
        right = at.getRight();
    }

    int chosen = uiscale::kDefault;
    int hovered = -1;
    float left = 0.0f, right = 0.0f; // the highlight's edges now
    float fromLeft = 0.0f, fromRight = 0.0f, toLeft = 0.0f, toRight = 0.0f, elapsed = 0.0f;
    bool sliding = false;
    std::unique_ptr<juce::VBlankAttachment> frames;
    double last = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(UiScaleChoice)
};
