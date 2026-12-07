#pragma once

#include "../../JuceHeader.h"
#include "../../Utils/PlatformUtils.h"

#include <cmath>
#include <functional>

/**
 * What the interface's motion shares (docs/spec/motion.md): the easing
 * curve, cubic-bezier(0.32, 0.72, 0, 1) - quick away, a long soft landing -
 * and whether to keep still (the system's Reduce Motion; tests set it).
 */
namespace motion
{
/** Whether to keep still: Reduce Motion on (tests replace it). */
inline std::function<bool()>& stillWanted()
{
    static std::function<bool()> wanted = [] { return PlatformUtils::prefersReducedMotion(); };
    return wanted;
}

/** PITCHNET_MOTION_SLOW=<factor>: the start screens' card motion
 *  (CardMorph, CardDrop) that many times slower, to look at its frames (a
 *  test switch; 1 when unset, 50 at most). */
inline float slowedBy()
{
    static const float factor = [] {
        const float value = juce::SystemStats::getEnvironmentVariable("PITCHNET_MOTION_SLOW", {}).getFloatValue();
        return value >= 1.0f ? juce::jmin(value, 50.0f) : 1.0f;
    }();
    return factor;
}

/** cubic-bezier(0.32, 0.72, 0, 1) at `t` (0..1): how far along. */
inline float ease(float t)
{
    t = juce::jlimit(0.0f, 1.0f, t);
    if (t <= 0.0f || t >= 1.0f)
        return t;
    // The curve's x(s) and y(s) for its control points (0.32, 0.72), (0, 1).
    constexpr float x1 = 0.32f, y1 = 0.72f, x2 = 0.0f, y2 = 1.0f;
    const auto bez = [](float s, float p1, float p2) {
        const float u = 1.0f - s;
        return 3.0f * u * u * s * p1 + 3.0f * u * s * s * p2 + s * s * s;
    };
    const auto slope = [](float s, float p1, float p2) {
        const float u = 1.0f - s;
        return 3.0f * u * u * p1 + 6.0f * u * s * (p2 - p1) + 3.0f * s * s * (1.0f - p2);
    };
    // s for this t: Newton from t, then halving if it strays.
    float s = t;
    for (int i = 0; i < 8; ++i)
    {
        const float d = slope(s, x1, x2);
        if (std::abs(d) < 1.0e-5f)
            break;
        s = juce::jlimit(0.0f, 1.0f, s - (bez(s, x1, x2) - t) / d);
    }
    if (std::abs(bez(s, x1, x2) - t) > 1.0e-4f)
    {
        float lo = 0.0f, hi = 1.0f;
        for (int i = 0; i < 30; ++i)
        {
            s = 0.5f * (lo + hi);
            (bez(s, x1, x2) < t ? lo : hi) = s;
        }
    }
    return bez(s, y1, y2);
}
} // namespace motion
