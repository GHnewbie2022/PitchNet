#pragma once

#include "../../JuceHeader.h"

#include <limits>
#include <utility>

/**
 * What a layer of the piano roll works out for a repaint of part of the view
 * (the user, 2026-12-03: with the whole song in view, playback and the
 * pointer stuttered - "ZOOM OUT 到最大 顯示所有音符的時候…卡卡的"). The playhead
 * repaints a strip a few points wide on every frame of playback; each layer
 * still worked out every note in view for it - their waveform shapes from
 * every sample of the song, the whole pitch curve - and drew it all into
 * that strip. Now a note, a stretch of the pitch curve or a breath that lies
 * wholly left or right of the area being repainted is passed over: it would
 * draw nothing there.
 */
namespace paintculling
{
/** On in the App. Off, every layer works out all it did before (tests and
 *  WarpRender compare the picture both ways). */
inline bool &enabled()
{
  static bool on = true;
  return on;
}

/** The x range, in the graphics' own coordinates, that drawing can still
 *  reach: its clip, `margin` wider on each side for what a shape draws past
 *  its own span (an outline, a label). Unbounded when culling is off. */
inline std::pair<float, float> reachableSpan(const juce::Graphics &g, float margin)
{
  constexpr float unbounded = std::numeric_limits<float>::max();
  if (!enabled())
    return {-unbounded, unbounded};
  const auto clip = g.getClipBounds();
  return {static_cast<float>(clip.getX()) - margin,
          static_cast<float>(clip.getRight()) + margin};
}

/** The y range the same way (2026-12-03: a cached layer drawn a band at a
 *  time as the view scrolls up or down - LayerStrip.h - worked out every
 *  note of the song for a band of a few rows). */
inline std::pair<float, float> reachableRows(const juce::Graphics &g, float margin)
{
  constexpr float unbounded = std::numeric_limits<float>::max();
  if (!enabled())
    return {-unbounded, unbounded};
  const auto clip = g.getClipBounds();
  return {static_cast<float>(clip.getY()) - margin,
          static_cast<float>(clip.getBottom()) + margin};
}
} // namespace paintculling
