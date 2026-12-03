#pragma once

// The world area a cached layer of the piano roll is drawn into: the other
// leads' faint notes (pinned previews) and, in the plug-in's Track mode, the
// edits of the regions not being edited. Each is drawn into an image with
// JUCE's own renderer and then placed on the canvas.
//
// 2026-12-03 (the user's frame-rate test, 07:31: with four leads and the
// whole song in view, scrolling up and down ran at 45 frames a second; the
// main thread spent 15.7 ms on each repaint, 2.6 ms with the pointer moving
// over the notes): the image held the view alone and was keyed to the scroll
// position, so every step of a scroll drew the three other leads' notes
// again - twice, bodies and outlines. Now an image the view scrolled out of
// is drawn over half a view more on each side, and the scrolls after it only
// place it elsewhere.
#include "../../JuceHeader.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace layerstrip
{
/** On in the App. Off, a layer covers the view alone, drawn again whenever
 *  the view moves (tests compare the picture both ways). */
inline bool &enabled()
{
  static bool on = true;
  return on;
}

/** [start, start + length) widened to twice its length (at most `maxSide`),
 *  centred on it, kept inside [low, high) where that has room - never
 *  narrower than [start, start + length). */
inline std::pair<int, int> widened(int start, int length, int low, int high)
{
  constexpr int maxSide = 8192;
  low = std::min(low, start);
  high = std::max(high, start + length);
  int wide = std::max(length, std::min(length * 2, maxSide));
  wide = static_cast<int>(std::min<long long>(wide, static_cast<long long>(high) - low));
  const int first = std::clamp(start - (wide - length) / 2, low, high - wide);
  return {first, wide};
}

/**
 * The area to draw a layer into for `view` (world pixels, as the canvas
 * places its scrolled content): `view` with half of it more on each side,
 * not left of 0 nor past the rows' top or bottom (0 and `contentHeight`)
 * unless the view itself is. The view alone when strips are off.
 */
inline juce::Rectangle<int> around(juce::Rectangle<int> view, int contentHeight)
{
  if (!enabled() || view.isEmpty())
    return view;
  constexpr int unbounded = std::numeric_limits<int>::max() / 4;
  const auto [x, width] = widened(view.getX(), view.getWidth(), 0, unbounded);
  const auto [y, height] = widened(view.getY(), view.getHeight(), 0, contentHeight);
  return {x, y, width, height};
}

/** What the renderers drawing into a layer leave out as off screen (their
 *  scroll position and width): `area` and `margin` more on each side, so a
 *  note just past its left edge still draws the outline that reaches in. */
constexpr double cullMargin = 8.0;

/** Past the view, what a part drawn for a scroll reaches, so that the steps
 *  after it find their pixels drawn (world pixels). */
constexpr int ahead = 128;
/** Past the view, the ring the canvas reads as well: drawn at 2x, its
 *  outermost pixels are blended with the image's next ones. */
constexpr int ring = 2;

/**
 * 2026-12-03 (the App's frame-rate test with four leads, after strips: a
 * scroll repainted in 3.4 ms, but each time the view left the area the whole
 * area - four times the view - was drawn again in one repaint, 24 to 26 ms):
 * a layer drawn a part at a time. `image` covers `area` (world pixels) and
 * `drawn` is what of it holds the layer. Makes the image cover the area
 * around `view` - moving what is drawn along when the view left it - and
 * returns the parts still to draw (world pixels): nothing while the view and
 * its ring are drawn; else the view and its ring, after a zoom or an edit
 * (`drawn` emptied), or the view and `ahead` more on each side.
 */
inline juce::RectangleList<int> partsToDraw(juce::Image &image, juce::Rectangle<int> &area,
                                            juce::RectangleList<int> &drawn,
                                            juce::Rectangle<int> view, int contentHeight)
{
  const auto target = around(view, contentHeight);
  if (target.isEmpty())
    return {};
  if (!image.isValid() || image.getWidth() != target.getWidth() ||
      image.getHeight() != target.getHeight())
  {
    image = juce::Image(juce::Image::ARGB, target.getWidth(), target.getHeight(), true);
    area = target;
    drawn.clear();
  }
  else if (!area.contains(view))
  {
    const auto keep = area.getIntersection(target);
    drawn.clipTo(keep);
    if (!drawn.isEmpty())
      image.moveImageSection(keep.getX() - target.getX(), keep.getY() - target.getY(),
                             keep.getX() - area.getX(), keep.getY() - area.getY(),
                             keep.getWidth(), keep.getHeight());
    area = target;
  }
  const auto needed = view.expanded(ring).getIntersection(area);
  if (drawn.containsRectangle(needed))
    return {};
  juce::RectangleList<int> parts(
      drawn.isEmpty() ? needed : view.expanded(ahead).getIntersection(area));
  parts.subtract(drawn);
  return parts;
}
} // namespace layerstrip
