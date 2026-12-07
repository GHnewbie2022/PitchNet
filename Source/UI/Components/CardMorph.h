#pragma once

#include "../../JuceHeader.h"
#include "Motion.h"

#include <algorithm>
#include <functional>
#include <memory>

/**
 * A small card growing into a large one, or the large one shrinking back
 * into it (motion.md section 3: the welcome screen's "guided" card opening
 * into the wizard and, cancelled, closing into it again). Laid over its
 * owner, from pictures taken of both ends; it takes no clicks, the screen
 * under it is already the one it goes to.
 *
 * Position 0 is the small card, 1 the large. The card's outline moves and
 * resizes between them on the shared curve; what is on the card it leaves
 * fades out in the first 30 % of the time, what is on the card it goes to
 * fades in over the last half (motion.md section 2, items 1-2). In between
 * the card is its plain surface. Turned round half way, it goes back from
 * where it is.
 */
class CardMorph : public juce::Component
{
public:
    static constexpr float kOpenMs = 420.0f;  // a click (motion.md: cards 300-470 ms)
    static constexpr float kKeyMs = 300.0f;   // a key (shorter)
    static constexpr float kPageMs = 360.0f;  // a page of the same card turned
    static constexpr float kPageSlide = 64.0f; // how far the pages move (points, before the card's scale)
    static constexpr float kLeaveUntil = 0.3f, kArriveFrom = 0.5f;

    /** The two ends, in this component's (its owner's) coordinates. */
    struct Ends
    {
        juce::Image clean;  // the screen with neither card on it
        juce::Image small;  // the screen with the small card (and what holds it)
        juce::Image large;  // the screen with the large card
        juce::Rectangle<float> smallCard, largeCard;
        float smallCorner = 10.0f, largeCorner = 10.0f;
        juce::Colour surface;        // the large card's own colour
        juce::Colour shadow;         // the large card's shadow
        float shadowRadius = 24.0f;  // ... at the large end
        float shadowOffset = 8.0f;
        bool smallShadow = false;    // the small card has the same shadow (a page of the same dialog)
        // A page of the same card turned (the wizard's next page, or the one
        // before): the page left goes this far left and the one arriving
        // comes from this far right (negative: the other way). 0: none.
        float slide = 0.0f;
    };

    std::function<void()> onDone;

    CardMorph(Ends e, float position) : ends(std::move(e)), p(position), a(position <= 0.0f ? 1.0f : 0.0f),
                                        b(position >= 1.0f ? 1.0f : 0.0f)
    {
        setInterceptsMouseClicks(false, false);
        setAlwaysOnTop(true);
    }

    /** Goes to `target` (0 or 1) from where it is now, over `ms` for the
     *  whole way (less when it is part way already). */
    void runTo(float target, float ms)
    {
        from = {p, a, b};
        to = target;
        elapsed = 0.0f;
        total = std::max(1.0f, ms * std::max(0.35f, std::abs(target - p))) * motion::slowedBy();
        finished = false;
        if (frames == nullptr && isOnDesktopOrHasParent())
            startFrames();
    }

    /** Starts the screen's frames (after being added to its owner). */
    void startFrames()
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
        if (finished)
            return;
        elapsed += ms;
        const float f = juce::jlimit(0.0f, 1.0f, elapsed / total);
        p = from.p + (to - from.p) * motion::ease(f);
        const float leave = 1.0f - ramp(f, 0.0f, kLeaveUntil);
        const float arrive = ramp(f, kArriveFrom, 1.0f);
        // Each page moves while it is seen, in step with its fading: the
        // one left as it goes, the one arriving as it shows (on the shared
        // curve most of the way is done before it can be seen).
        const float leaving = 1.0f - leave;
        const float arriving = arrive;
        // (The small card's page sits to the left of the large card's.)
        smallShift = -ends.slide * (to >= 1.0f ? leaving : 1.0f - arriving);
        largeShift = ends.slide * (to >= 1.0f ? 1.0f - arriving : leaving);
        if (to >= 1.0f)
        {
            a = from.a * leave;
            b = from.b + (1.0f - from.b) * arrive;
        }
        else
        {
            b = from.b * leave;
            a = from.a + (1.0f - from.a) * arrive;
        }
        repaint();
        if (f < 1.0f)
            return;
        p = to; // the end exactly (motion.md section 2 item 8)
        a = to <= 0.0f ? 1.0f : 0.0f;
        b = to >= 1.0f ? 1.0f : 0.0f;
        finished = true;
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<CardMorph>(this)] {
            if (safe != nullptr && safe->finished) // (not turned round since)
            {
                safe->frames.reset();
                if (safe->onDone)
                    safe->onDone();
            }
        });
    }

    float position() const { return p; }
    float smallShown() const { return a; } // what is on the small card, 0..1
    float largeShown() const { return b; } // what is on the large card
    float target() const { return to; }
    float smallOffset() const { return smallShift; } // the small card's page, moved across (points)
    float largeOffset() const { return largeShift; }
    bool done() const { return finished; }

    /** Where the card is now, in this component's coordinates. */
    juce::Rectangle<float> cardNow() const
    {
        const auto& s = ends.smallCard;
        const auto& l = ends.largeCard;
        return {s.getX() + (l.getX() - s.getX()) * p, s.getY() + (l.getY() - s.getY()) * p,
                s.getWidth() + (l.getWidth() - s.getWidth()) * p, s.getHeight() + (l.getHeight() - s.getHeight()) * p};
    }

    void paint(juce::Graphics& g) override
    {
        const auto whole = getLocalBounds().toFloat();
        // At the ends, the screen as it is (no seam where the picture stops).
        if (p <= 0.0f && a >= 1.0f && b <= 0.0f)
        {
            g.drawImage(ends.small, whole);
            return;
        }
        if (p >= 1.0f && b >= 1.0f && a <= 0.0f)
        {
            g.drawImage(ends.large, whole);
            return;
        }
        g.drawImage(ends.clean, whole);

        // What held the small card, without it (it is the card that moves).
        if (a > 0.0f)
        {
            juce::Graphics::ScopedSaveState keep(g);
            juce::Path outside;
            outside.addRectangle(whole);
            outside.addRoundedRectangle(ends.smallCard, ends.smallCorner);
            outside.setUsingNonZeroWinding(false);
            g.reduceClipRegion(outside);
            g.setOpacity(a);
            g.drawImage(ends.small, whole);
        }

        const auto card = cardNow();
        const float corner = ends.smallCorner + (ends.largeCorner - ends.smallCorner) * p;
        // The card's own colour comes as the small card's things go; a page
        // of the same card has it all along (nothing darker shows where a
        // page has moved off).
        const float surface = ends.smallShadow ? 1.0f : 1.0f - a;
        if (surface > 0.0f)
        {
            juce::Path shape;
            shape.addRoundedRectangle(card, corner);
            const float grown = ends.smallShadow ? 1.0f : p;
            juce::DropShadow(ends.shadow.withMultipliedAlpha(surface),
                             juce::jmax(1, juce::roundToInt(ends.shadowRadius * grown)),
                             {0, juce::roundToInt(ends.shadowOffset * grown)})
                .drawForPath(g, shape);
        }
        juce::Graphics::ScopedSaveState keep(g);
        juce::Path shape;
        shape.addRoundedRectangle(card, corner);
        g.reduceClipRegion(shape);
        if (surface > 0.0f)
        {
            g.setColour(ends.surface.withMultipliedAlpha(surface));
            g.fillRect(card);
        }
        if (a > 0.0f)
            drawPart(g, ends.small, ends.smallCard, ends.smallCorner, card.translated(smallShift, 0.0f), a);
        if (b > 0.0f)
            drawPart(g, ends.large, ends.largeCard, ends.largeCorner, card.translated(largeShift, 0.0f), b);
    }

private:
    static float ramp(float f, float start, float end)
    {
        const float x = juce::jlimit(0.0f, 1.0f, (f - start) / (end - start));
        return x * x * (3.0f - 2.0f * x);
    }

    // `part` of `image` (in this component's points) at its own size,
    // centred on `into` (cut by the card's outline): not stretched, so the
    // writing on it keeps its shape as the card changes.
    // Cut by its own card's outline too: what lay outside the card's
    // corners in the picture is not carried onto the card.
    void drawPart(juce::Graphics& g, const juce::Image& image, juce::Rectangle<float> part, float corner,
                  juce::Rectangle<float> into, float opacity) const
    {
        if (!image.isValid() || getWidth() <= 0 || part.isEmpty())
            return;
        const float sx = static_cast<float>(image.getWidth()) / static_cast<float>(getWidth());
        const float sy = static_cast<float>(image.getHeight()) / static_cast<float>(getHeight());
        const auto src = juce::Rectangle<float>(part.getX() * sx, part.getY() * sy, part.getWidth() * sx,
                                                part.getHeight() * sy)
                             .getSmallestIntegerContainer()
                             .getIntersection(image.getBounds());
        if (src.isEmpty())
            return;
        g.setOpacity(opacity);
        // (src was rounded out to whole pixels: its centre kept where it was.)
        const auto srcCentre = src.toFloat().getCentre();
        const juce::Point<float> drift(srcCentre.x / sx - part.getCentreX(), srcCentre.y / sy - part.getCentreY());
        const auto placed = juce::Rectangle<float>(static_cast<float>(src.getWidth()) / sx,
                                                   static_cast<float>(src.getHeight()) / sy)
                                .withCentre(into.getCentre() + drift);
        juce::Graphics::ScopedSaveState keep(g);
        juce::Path own;
        own.addRoundedRectangle(part.withCentre(into.getCentre()), corner);
        g.reduceClipRegion(own);
        g.drawImage(image.getClippedImage(src), placed, juce::RectanglePlacement::stretchToFit);
    }

    bool isOnDesktopOrHasParent() const { return getParentComponent() != nullptr || isOnDesktop(); }

    struct State { float p = 0.0f, a = 1.0f, b = 0.0f; };
    Ends ends;
    float p, a, b;
    float smallShift = 0.0f, largeShift = 0.0f;
    State from;
    float to = 1.0f, elapsed = 0.0f, total = 1.0f;
    bool finished = true;
    std::unique_ptr<juce::VBlankAttachment> frames;
    double last = 0.0;
};
