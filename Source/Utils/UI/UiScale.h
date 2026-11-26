#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>

/**
 * The interface size the user picks (100 %, 150 % or 200 %): the whole
 * standalone window - every panel, dialog and menu - drawn that much larger.
 * Pure arithmetic; MainComponent applies it through juce::Desktop.
 */
namespace uiscale
{
constexpr std::array<int, 3> kChoices{100, 150, 200};
constexpr int kDefault = 100;

/** The choice nearest to any stored or typed value. */
inline int snapped(double percent)
{
    int best = kChoices.front();
    for (const int choice : kChoices)
        if (std::abs(static_cast<double>(choice) - percent) < std::abs(static_cast<double>(best) - percent))
            best = choice;
    return best;
}

inline float factor(int percent) { return static_cast<float>(snapped(percent)) / 100.0f; }

/**
 * The largest choice, no larger than the one wanted, at which the smallest
 * window still fits the screen. The screen is given in points at 100 %.
 * 100 % always comes back when nothing fits.
 */
inline int fitting(int wanted, int screenWidth, int screenHeight, int minWindowWidth, int minWindowHeight)
{
    const int limit = snapped(wanted);
    int best = kChoices.front();
    for (const int choice : kChoices)
    {
        if (choice > limit)
            continue;
        const double scale = static_cast<double>(choice) / 100.0;
        if (std::floor(static_cast<double>(screenWidth) / scale) >= static_cast<double>(minWindowWidth) &&
            std::floor(static_cast<double>(screenHeight) / scale) >= static_cast<double>(minWindowHeight))
            best = std::max(best, choice);
    }
    return best;
}
} // namespace uiscale
