#pragma once

#include "../../JuceHeader.h"

#include <optional>

namespace WindowSizing {

struct Constraints {
  // About half the screen (the user, 2026-12-02: down to half the screen in
  // both directions; 1280 x 700 screen points at 200 %). The toolbar folds
  // to fit it in every language (UiScaleTests); the start screens and
  // Settings shrink to fit; the right panel scrolls. 960 x 600 until the
  // morning of 2026-12-02, then 840 x 600.
  int minWidth = 640;
  int minHeight = 350;
  float initialMaxFraction = 0.92f;
  int initialMargin = 24;
};

constexpr int kDefaultWidth = 1000;
constexpr int kDefaultHeight = 628;

/**
 * The window size a project remembers (uiWidth, uiHeight), to be given to the
 * window when the project is opened - in the standalone only. The plug-in's
 * editor is as large as the host makes it (Cubase's lower zone); a track
 * file saved by the standalone remembers the standalone's window, and taking
 * it there left the rest of the zone black (2026-12-02, the user's L17).
 */
inline std::optional<juce::Point<int>> rememberedSizeToApply(bool pluginMode, int width, int height)
{
  if (pluginMode || width <= 0 || height <= 0)
    return std::nullopt;
  return juce::Point<int>(width, height);
}

/**
 * The same for a track file read as one of a song's tracks (`trackOfSong`:
 * the song has a song file, or other tracks): not given to the window.
 * Each track file remembers the window as it was when that track was last
 * saved, and only the tracks changed are written - so a song's tracks
 * remember different windows, and opening the song resized the window once
 * for each as it was read (2026-12-04, the user: "讀取每一條 track 會讓 UI
 * 界面縮放忽大忽小" - one track remembered 640 x 689, the next 1280 x 689).
 * The window stays as the App has it (config.json's, the size it was left
 * at). A track file opened on its own still brings its window.
 */
inline std::optional<juce::Point<int>> rememberedSizeToApply(bool pluginMode, bool trackOfSong,
                                                             int width, int height)
{
  if (trackOfSong)
    return std::nullopt;
  return rememberedSizeToApply(pluginMode, width, height);
}

/**
 * The start screens' cards are drawn 1.3 times their own size, with 40
 * points around them; smaller only when the window cannot hold that.
 */
constexpr float kStartScreenScale = 1.3f;
constexpr float kStartScreenMargin = 40.0f;

/** The room, in points, a start screen's card needs to be drawn at its full size. */
inline juce::Point<int> startScreenRoom(juce::Point<int> cardSize)
{
  return {static_cast<int>(std::ceil((static_cast<float>(cardSize.x) + kStartScreenMargin) * kStartScreenScale)),
          static_cast<int>(std::ceil((static_cast<float>(cardSize.y) + kStartScreenMargin) * kStartScreenScale))};
}

/**
 * The window grown, around its centre, to hold `room` - never made smaller,
 * never larger than `limit` and moved inside it. A larger interface size
 * chosen on a start screen leaves the window as large on screen as before,
 * so in points it shrank and the card shrank with it: 150 % and 200 % came
 * out the same size (2026-12-05, the user: "150 跟 200 一樣大"). The window
 * now grows instead, as far as the screen allows.
 */
inline juce::Rectangle<int> grownToHold(juce::Rectangle<int> window, juce::Point<int> room,
                                        juce::Rectangle<int> limit)
{
  const int width = juce::jmin(juce::jmax(window.getWidth(), room.x), limit.getWidth());
  const int height = juce::jmin(juce::jmax(window.getHeight(), room.y), limit.getHeight());
  if (width <= window.getWidth() && height <= window.getHeight())
    return window;
  return window.withSizeKeepingCentre(width, height).constrainedWithin(limit);
}

const juce::Displays::Display *getPrimaryDisplay();
const juce::Displays::Display *getDisplayForComponent(
    const juce::Component *component);

/**
 * Get initial window bounds.
 * The desiredWidth/Height are in logical pixels.
 */
juce::Rectangle<int> getInitialBounds(int desiredWidth, int desiredHeight,
                                      const juce::Displays::Display &display,
                                      const Constraints &constraints);

/**
 * Get clamped window size.
 */
juce::Point<int> getClampedSize(int desiredWidth, int desiredHeight,
                                const juce::Displays::Display &display,
                                const Constraints &constraints);

/**
 * Get maximum bounds for a display (the usable area).
 */
juce::Rectangle<int> getMaxBounds(const juce::Displays::Display &display);

} // namespace WindowSizing
