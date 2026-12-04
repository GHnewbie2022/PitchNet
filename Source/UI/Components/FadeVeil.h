#pragma once

#include "../../JuceHeader.h"
#include "Motion.h"

#include <functional>
#include <memory>

/**
 * A picture of how a component looked, laid over it and faded out while
 * what it now shows comes through (motion.md): the interface size changed,
 * the whole layout with it (the user, 2026-12-05: slide first, then change;
 * the change itself softened, not animated). It takes no clicks; done, it
 * says so (onDone) and its owner removes it.
 */
class FadeVeil : public juce::Component
{
public:
    static constexpr float kFadeMs = 180.0f, kStillFadeMs = 150.0f; // Reduce Motion: shorter

    std::function<void()> onDone;

    /** How `under` looks now, at its pixels' own scale. */
    explicit FadeVeil(juce::Component& under)
        : picture(under.createComponentSnapshot(under.getLocalBounds(), true,
                                                juce::Component::getApproximateScaleFactorForComponent(&under))),
          total(motion::stillWanted()() ? kStillFadeMs : kFadeMs)
    {
        setInterceptsMouseClicks(false, false);
        setAlwaysOnTop(true);
    }

    /** Starts fading (frames until done). */
    void start()
    {
        last = juce::Time::getMillisecondCounterHiRes();
        frames = std::make_unique<juce::VBlankAttachment>(this, [this] {
            const double now = juce::Time::getMillisecondCounterHiRes();
            advance(juce::jlimit(0.0, 50.0, now - last));
            last = now;
        });
    }

    /** How much of the old picture is still there (1 at first, 0 done). */
    float opacity() const { return 1.0f - motion::ease(elapsed / total); }
    bool done() const { return elapsed >= total; }

    /** One step of `ms` (the screen's frames; tests). */
    void advance(double ms)
    {
        if (done())
            return;
        elapsed += static_cast<float>(ms);
        repaint();
        if (!done())
            return;
        // Said after this frame, off the frame's own call: its owner deletes it.
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<FadeVeil>(this)] {
            if (safe != nullptr)
            {
                safe->frames.reset();
                if (safe->onDone)
                    safe->onDone();
            }
        });
    }

    void paint(juce::Graphics& g) override
    {
        // The old picture stretched over the new bounds: the window holds
        // the same pixels, now as more (or fewer) points.
        g.setOpacity(opacity());
        g.drawImage(picture, getLocalBounds().toFloat());
    }

private:
    juce::Image picture;
    const float total;
    float elapsed = 0.0f;
    std::unique_ptr<juce::VBlankAttachment> frames;
    double last = 0.0;
};
