#pragma once

#include "../../JuceHeader.h"
#include "Motion.h"

#include <algorithm>
#include <functional>
#include <memory>

/**
 * A card going down and out, the dim it lay on lifting off what is under
 * it (motion.md section 3: the welcome screen's card when "free mode" is
 * chosen, the editor showing through). Laid over its owner from a picture
 * of the card; the screen under it is already the one it goes to and takes
 * the clicks.
 *
 * The card falls a little on the shared curve and is gone by 35 % of the
 * time (it is there only at the start: motion.md section 2 item 2); the
 * dim lifts over the whole time. Reduce Motion: it does not move, and all
 * of it fades over 150 ms.
 */
class CardDrop : public juce::Component
{
public:
    static constexpr float kMs = 360.0f, kKeyMs = 260.0f, kStillMs = 150.0f;
    static constexpr float kGoneBy = 0.35f;

    struct Picture
    {
        juce::Image screen;          // the window with the card on it
        juce::Rectangle<float> card; // where, in this component's points
        float corner = 10.0f;
        float fall = 40.0f;          // how far down it goes (points)
        juce::Colour dim;            // what the card lay on
        juce::Colour shadow;
        float shadowRadius = 24.0f, shadowOffset = 8.0f;
    };

    std::function<void()> onDone;

    CardDrop(Picture what, float ms, bool still)
        : picture(std::move(what)), total(std::max(1.0f, ms) * motion::slowedBy()), keepStill(still)
    {
        setInterceptsMouseClicks(false, false);
        setAlwaysOnTop(true);
    }

    void start()
    {
        last = juce::Time::getMillisecondCounterHiRes();
        frames = std::make_unique<juce::VBlankAttachment>(this, [this] {
            const double now = juce::Time::getMillisecondCounterHiRes();
            advance(static_cast<float>(juce::jlimit(0.0, 50.0, now - last)));
            last = now;
        });
    }

    /** One step of `ms` (the screen's frames; tests). */
    void advance(float ms)
    {
        if (done())
            return;
        elapsed = std::min(total, elapsed + ms);
        repaint();
        if (!done())
            return;
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<CardDrop>(this)] {
            if (safe != nullptr)
            {
                safe->frames.reset();
                if (safe->onDone)
                    safe->onDone();
            }
        });
    }

    bool done() const { return elapsed >= total; }
    float fraction() const { return elapsed / total; }
    /** How much of the card is left (1 at first, 0 by kGoneBy; Reduce Motion: over all of it). */
    float cardShown() const
    {
        const float f = fraction();
        return keepStill ? 1.0f - f : 1.0f - smooth(f / kGoneBy);
    }
    /** How much of the dim is left. */
    float dimShown() const { return keepStill ? 1.0f - fraction() : 1.0f - motion::ease(fraction()); }
    /** How far down the card is now (points). */
    float fallen() const { return keepStill ? 0.0f : picture.fall * motion::ease(fraction()); }

    void paint(juce::Graphics& g) override
    {
        const auto whole = getLocalBounds().toFloat();
        if (elapsed <= 0.0f) // the first frame: the screen as it was
        {
            g.drawImage(picture.screen, whole);
            return;
        }
        if (done())
            return;
        g.setColour(picture.dim.withMultipliedAlpha(dimShown()));
        g.fillRect(whole);
        const float shown = cardShown();
        if (shown <= 0.0f)
            return;
        const auto card = picture.card.translated(0.0f, fallen());
        juce::Path shape;
        shape.addRoundedRectangle(card, picture.corner);
        juce::DropShadow(picture.shadow.withMultipliedAlpha(shown), juce::roundToInt(picture.shadowRadius),
                         {0, juce::roundToInt(picture.shadowOffset)})
            .drawForPath(g, shape);
        juce::Graphics::ScopedSaveState keep(g);
        g.reduceClipRegion(shape);
        g.setOpacity(shown);
        // The picture moved down with the card: the card's own pixels, at their size.
        g.drawImage(picture.screen, whole.translated(0.0f, fallen()));
    }

private:
    static float smooth(float x)
    {
        x = juce::jlimit(0.0f, 1.0f, x);
        return x * x * (3.0f - 2.0f * x);
    }

    Picture picture;
    const float total;
    const bool keepStill;
    float elapsed = 0.0f;
    std::unique_ptr<juce::VBlankAttachment> frames;
    double last = 0.0;
};
