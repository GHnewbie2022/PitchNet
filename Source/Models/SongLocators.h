#pragma once

/**
 * The left and right locators of the song and the cycle between them
 * (multi-lead plan, section 2.10; Cubase's): one pair for every lead, kept
 * in the session file. Each lead's Project keeps a copy as its loop range,
 * which playback and the ruler read as before. Moving them is no step of
 * the history (nor is it in Cubase).
 */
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
