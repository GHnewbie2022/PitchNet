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
