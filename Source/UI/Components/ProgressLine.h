#pragma once

#include "../../JuceHeader.h"

#include <algorithm>
#include <cmath>

/**
 * The thin line under the tools that shows a wait (ToolbarComponent).
 *
 * A known amount (0 to 1) is drawn filled from the left to exactly that
 * point, as soon as it is given. juce::ProgressBar, which this replaces,
 * eases every rise at 0.8 of the bar per second, so a render of 0.3 s was
 * drawn to a quarter before it went; the user, 2026-12-07, asked for a bar
 * that fills from 0 to 100% in place of a moving stretch.
 *
 * Below 0: a wait of unknown length (saving, an export), drawn as before - a
 * stretch of the line moving across.
 *
 * setTarget(): a render's bar (RenderProgress.h). It never goes back; where
 * it is told to be is reached smoothly (a 40 ms ease, redrawn every 16 ms,
 * so a step of the render that ends early does not jump it), and a step that
 * cannot say how far it has come is crossed at one pace over the time it is
 * expected to take, waiting at its end if it takes longer. fill(): the wait
 * is over, full at once. fullShownAt():
 * when the bar was first drawn full, so it is seen full before it goes (the
 * user, 2026-12-07, saw it stop at 95% and vanish: it was hidden before the
 * full bar was ever drawn).
 */
class ProgressLine final : public juce::Component, private juce::Timer
{
public:
    ProgressLine() { setInterceptsMouseClicks(false, false); }

    void setValue(double next)
    {
        value = next < 0.0 ? -1.0 : std::clamp(next, 0.0, 1.0);
        target = glideTo = std::max(0.0, value);
        glideMs = 0.0;
        fullAt = 0.0;
        updateTimer();
        repaint();
    }
    /** Smoothly to `next`, and on at one pace to `then` over `ms` (0: stay at
     *  `next`). Never back. */
    void setTarget(double next, double then = -1.0, double ms = 0.0)
    {
        if (value < 0.0)
            value = 0.0;
        target = std::max(goal(), std::clamp(next, 0.0, 1.0));
        glideTo = std::max(target, std::clamp(then, 0.0, 1.0));
        glideMs = ms > 0.0 ? ms : 0.0;
        glideStart = now();
        updateTimer();
    }
    /** The wait is over: full, drawn as such at the next paint. The ease
     *  is for the steps of a render; on from the 85-95% a render ends at it
     *  took 65-100 ms to arrive (slower the nearer it came), the sound long
     *  updated (the user chose full at once, 2026-12-08, "甲：下一格就滿"). */
    void fill()
    {
        value = target = glideTo = 1.0;
        glideMs = 0.0;
        updateTimer();
        repaint();
    }
    double getValue() const { return value; }
    /** Where the bar is heading now (getValue() eases towards it). */
    double getAim() const { return value < 0.0 ? value : goal(); }
    /** Milliseconds (Time::getMillisecondCounterHiRes) when the bar was first
     *  drawn full; 0 until then. */
    double fullShownAt() const { return fullAt; }

    void setColours(juce::Colour fill, juce::Colour track)
    {
        fillColour = fill;
        trackColour = track;
        repaint();
    }

    void paint(juce::Graphics &g) override
    {
        const auto bounds = getLocalBounds().toFloat();
        const float corner = bounds.getHeight() * 0.5f;
        g.setColour(trackColour);
        g.fillRoundedRectangle(bounds, corner);
        g.setColour(fillColour);
        if (value >= 0.0)
        {
            if (value > 0.0)
                g.fillRoundedRectangle(bounds.withWidth(bounds.getWidth() * static_cast<float>(value)),
                                       corner);
            if (value >= 1.0 && fullAt <= 0.0)
                fullAt = now();
            return;
        }
        const auto time = juce::Time::getMillisecondCounter();
        const float position = static_cast<float>(time % 1200) / 1200.0f;
        const float width = bounds.getWidth() * 0.3f;
        const float x = bounds.getX() + (bounds.getWidth() + width) * position - width;
        g.saveState();
        g.reduceClipRegion(getLocalBounds());
        g.fillRoundedRectangle(x, bounds.getY(), width, bounds.getHeight(), corner);
        g.restoreState();
    }

    void visibilityChanged() override { updateTimer(); }

private:
    static double now() { return juce::Time::getMillisecondCounterHiRes(); }
    // Where the bar should be now: the target, and on along a glide.
    double goal() const { return goalAt(now()); }
    double goalAt(double at) const
    {
        if (glideMs <= 0.0)
            return target;
        const double done = std::clamp((at - glideStart) / glideMs, 0.0, 1.0);
        return target + (glideTo - target) * done;
    }
    // The ease's time: a jump is crossed over about this long.
    static constexpr double kEaseMs = 40.0;
    static constexpr double kArrive = 0.02; // of the bar: kArrive / kEaseMs its slowest
    bool moving() const { return value >= 0.0 && (value < goal() || (glideMs > 0.0 && goal() < glideTo)); }
    // A timer already running at its pace is left alone: startTimer() starts
    // its count again, and a render tells the bar every millisecond or so,
    // so the line stood still while it was told and jumped when it stopped
    // being told (the user, 2026-12-07: 70%, then 95%). The ease counts from
    // its last tick, which only a timer that starts sets.
    void runTimer(int ms)
    {
        if (isTimerRunning() && getTimerInterval() == ms)
            return;
        lastTick = now();
        startTimer(ms);
    }
    void updateTimer()
    {
        if (isVisible() && value < 0.0)
            runTimer(30);
        else if (isVisible() && moving())
            runTimer(16);
        else
            stopTimer();
    }
    void timerCallback() override
    {
        if (value >= 0.0)
        {
            // Eased towards where the glide will be an ease's time from now:
            // eased towards where it is, the line stayed that far behind it
            // (40 ms, a tenth of the bar on the last step), and was at 90%
            // when the render was done (the user, 2026-12-07). Along a glide
            // it is then where the glide is; it never passes the glide's end.
            // Eased towards kArrive past it, and stopped there: an ease alone
            // slows down as it comes near and is never there (the last 2% of
            // the bar took 100 ms or more); this one is there at half the
            // bar a second at the slowest.
            const double t = now(), aim = goalAt(t + kEaseMs);
            const double step = 1.0 - std::exp(-(t - lastTick) / kEaseMs);
            lastTick = t;
            if (aim > value)
                value = std::min(aim, value + (aim + kArrive - value) * step);
            if (value < 1.0)
                fullAt = 0.0;
            if (!moving())
                updateTimer();
        }
        repaint();
    }

    double value = -1.0;
    double target = 0.0, glideTo = 0.0, glideMs = 0.0, glideStart = 0.0, lastTick = 0.0;
    double fullAt = 0.0;
    juce::Colour fillColour = juce::Colours::white;
    juce::Colour trackColour = juce::Colours::transparentBlack;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ProgressLine)
};
