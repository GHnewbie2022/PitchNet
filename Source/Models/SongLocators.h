#pragma once

/**
 * The left and right locators of the song and the cycle between them
 * (multi-lead plan, section 2.10; Cubase's): one pair for every lead, kept
 * in the session file. Each lead's Project keeps a copy as its loop range,
 * which playback and the ruler read as before. Moving them is no step of
 * the history (nor is it in Cubase).
 */
#include <algorithm>
#include <optional>
#include <utility>

struct SongLocators
{
    bool set = false; // none given yet
    double left = 0.0;  // seconds on the timeline
    double right = 0.0;
    bool cycle = false;

    bool operator==(const SongLocators& other) const
    {
        return set == other.set && left == other.left && right == other.right && cycle == other.cycle;
    }
    bool operator!=(const SongLocators& other) const { return !(*this == other); }
};

namespace locators
{
/**
 * One locator typed (the toolbar, double-clicked): the left and right it
 * makes of `start`, `end` (`set` false: none yet). Never past the other, a
 * `minimum` short of it, as when a triangle is dragged; with none set yet,
 * the other goes `span` seconds away. The right one typed before `minimum`
 * (at 0): both at 0 - the locators cleared, as a new project has none (the
 * user, 2026-11-28: R could not be put back to 0).
 */
inline std::optional<std::pair<double, double>> typed(double start, double end, bool set, bool right,
                                                      double seconds, double minimum, double span = 4.0)
{
    seconds = std::max(0.0, seconds);
    if (right)
    {
        if (seconds < minimum)
            return std::make_pair(0.0, 0.0);
        return std::make_pair(set ? std::max(0.0, std::min(start, seconds - minimum)) : std::max(0.0, seconds - span),
                              seconds);
    }
    return std::make_pair(seconds, set ? std::max(end, seconds + minimum) : seconds + span);
}
} // namespace locators
