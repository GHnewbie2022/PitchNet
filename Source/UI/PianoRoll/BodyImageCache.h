#pragma once

// The images of the note bodies, kept from one paint of the piano roll to
// the next.
//
// A note's body is filled by JUCE's own renderer into an image of its
// visible part, and the image is drawn (NoteRenderer.cpp, fillBodyAsImage).
// That image was made anew for every note at every paint, and macOS took
// each as a new picture: on its background queue (CA::CG::Queue) it read
// every one of them again and sent it to the graphics card, and the main
// thread waited for that before its next paint.
//
// 2026-12-03 (the user, scrolling a song of four leads by hand with the
// whole song in view: under 60 frames a second, and about one paint in
// eight waited 10 ms more after its 2.4 ms; sampled while his wheel's log
// was played again, the main thread stood in CABackingStoreGetFrontTexture
// for 28 % of the time, and half of the background queue's work was
// drawing images - reading their pixels and waiting for the graphics card):
// with the whole song in view some 350 bodies are drawn, and while the view
// only scrolls each of them is the same picture as the paint before.
//
// So a body's image is drawn from here when it is the very same: the image
// just filled is compared, pixel by pixel, with the one kept for the same
// place (the note's area in the canvas's own coordinates, which do not move
// when the view scrolls), and if they are the same the kept one is drawn -
// one macOS has already. Nothing is assumed about what a body looks like or
// when it changes: a body that differs in any pixel is drawn as it was
// filled. What is on screen is the same either way.
//
// The image a body is filled into is of the system's own kind (newImage),
// filled by JUCE's own renderer as before: such an image holds on to the
// picture the system made of it for as long as its pixels are not written
// to, so the one kept here is the filled image itself - nothing is copied.
// (Two earlier ways, both measured in the App the same day: a copy of every
// filled image made the zoom 5 frames a second slower, each body another
// picture at every step; a copy only of a picture seen twice left one body
// a paint drawn from JUCE's own kind of image while the pointer moved from
// note to note, and the paints the screen missed stayed - 30 in 5 s, as
// without the cache, against 0 or 1.)
//
// While the view zooms every body is another picture at every step, and an
// image of the system's own kind costs more to make than JUCE's (measured
// the same day: the zoom 5 frames a second slower, 79 against 84, a paint
// 6.6 ms against 6.1). A paint at another zoom than the paint before keeps
// nothing and fills the bodies as without the cache (beginPaint, keeping).
#include "../../JuceHeader.h"

#include <cstdint>
#include <cstring>
#include <unordered_map>

namespace bodyimage
{
/** On in the App. Off, every body is drawn from the image just filled
 *  (tests compare the picture both ways; PITCHNET_NO_BODY_CACHE). */
inline bool &enabled()
{
#if JUCE_MAC
  static bool on = true;
#else
  static bool on = false; // the waiting this is for is macOS's
#endif
  return on;
}

/** The image a body is filled into when the bodies are kept: clear, and of
 *  the system's own kind. Fill it with a LowLevelGraphicsSoftwareRenderer
 *  (what a Graphics on a SoftwareImageType image is). */
inline juce::Image newImage(int width, int height)
{
  return juce::Image(juce::Image::ARGB, width, height, true, juce::NativeImageType());
}

inline bool ofTheSystemsKind(const juce::Image &image)
{
  if (auto *pixels = image.getPixelData().get())
    if (const auto type = pixels->createType())
      return type->getTypeID() == juce::NativeImageType().getTypeID();
  return false;
}

inline bool samePixels(const juce::Image &a, const juce::Image &b)
{
  if (a.getWidth() != b.getWidth() || a.getHeight() != b.getHeight() ||
      a.getFormat() != b.getFormat())
    return false;
  const juce::Image::BitmapData da(a, juce::Image::BitmapData::readOnly);
  const juce::Image::BitmapData db(b, juce::Image::BitmapData::readOnly);
  const size_t rowBytes = static_cast<size_t>(a.getWidth()) * static_cast<size_t>(da.pixelStride);
  for (int y = 0; y < a.getHeight(); ++y)
    if (std::memcmp(da.getLinePointer(y), db.getLinePointer(y), rowBytes) != 0)
      return false;
  return true;
}

class Cache
{
public:
  /** What the cache did since the last time this was asked. */
  struct Work
  {
    int reused = 0;   // drawn from the image kept
    int fresh = 0;    // drawn as filled, and kept
    int software = 0; // of those, not of the system's own kind (none, in the App)
    int wasted = 0;   // of the system's own kind at a paint that keeps none (none, in the App)
    double freshPixels = 0.0; // the pixels of those drawn as filled
  };

  /** A paint of the view begins; `sameZoom`: at the zoom of the paint
   *  before. At another zoom what is kept is of no use any more and goes,
   *  and nothing is kept at this paint. */
  void beginPaint(bool sameZoom = true)
  {
    ++paint;
    keepingNow = sameZoom;
    if (!sameZoom)
      clear();
    else if (bytes > maxBytes || places.size() > maxPlaces)
      forget();
  }

  /** Whether the bodies of this paint are kept: fill them into newImage. */
  bool keeping() const { return enabled() && keepingNow; }

  /**
   * The image to draw at `area` for the body just filled, `fresh`: `fresh`
   * itself, or the image kept for this place when its pixels are the same.
   * `fresh` is kept as it is (shared, not copied) for the paints after. An
   * area that changes at every paint (a body cut by the view's edge while
   * the view scrolls, the playhead's strip) is a place of its own each
   * time; those go when there are too many (beginPaint).
   */
  juce::Image imageToDraw(const juce::Image &fresh, juce::Rectangle<int> area)
  {
    if (!keeping())
    {
      if (enabled() && ofTheSystemsKind(fresh))
      {
        ++work.wasted;
        ++all.wasted;
      }
      // Drawn as filled: another picture for the system, as a fresh one.
      ++all.fresh;
      all.freshPixels += static_cast<double>(fresh.getWidth()) * fresh.getHeight();
      return fresh;
    }
    const Place place{area.getX(), area.getY(), area.getWidth(), area.getHeight(),
                      fresh.getWidth(), fresh.getHeight()};
    auto found = places.find(place);
    if (found == places.end())
    {
      places.emplace(place, Kept{fresh, paint});
      bytes += bytesOf(fresh);
      countFresh(fresh);
      return fresh;
    }
    auto &kept = found->second;
    kept.paint = paint;
    if (samePixels(kept.image, fresh))
    {
      ++work.reused;
      ++all.reused;
      return kept.image;
    }
    // Another picture now (the note edited, hovered, dragged; the view
    // zoomed).
    bytes -= bytesOf(kept.image);
    kept.image = fresh;
    bytes += bytesOf(fresh);
    countFresh(fresh);
    return fresh;
  }

  Work takeWork()
  {
    const auto done = work;
    work = {};
    return done;
  }

  /** What the cache did since it was made, the paints that keep none
   *  counted too (their bodies are fresh ones): for the frame monitor,
   *  which takes the difference over a paint. takeWork() does not reset it. */
  const Work &workInAll() const { return all; }

  size_t keptBytes() const { return bytes; }
  size_t keptPlaces() const { return places.size(); }

  void clear()
  {
    places.clear();
    bytes = 0;
  }

  static constexpr size_t maxBytes = 192u * 1024u * 1024u;
  static constexpr size_t maxPlaces = 4096;

private:
  struct Place
  {
    int x, y, width, height, pixelWidth, pixelHeight;
    bool operator==(const Place &o) const
    {
      return x == o.x && y == o.y && width == o.width && height == o.height &&
             pixelWidth == o.pixelWidth && pixelHeight == o.pixelHeight;
    }
  };
  struct PlaceHash
  {
    size_t operator()(const Place &p) const
    {
      uint64_t h = 1469598103934665603ull;
      for (const int v : {p.x, p.y, p.width, p.height, p.pixelWidth, p.pixelHeight})
        h = (h ^ static_cast<uint32_t>(v)) * 1099511628211ull;
      return static_cast<size_t>(h);
    }
  };
  struct Kept
  {
    juce::Image image;  // the image last filled here
    uint64_t paint = 0; // the last paint that drew this place
  };

  void countFresh(const juce::Image &fresh)
  {
    const double pixels = static_cast<double>(fresh.getWidth()) * fresh.getHeight();
    ++work.fresh;
    work.freshPixels += pixels;
    ++all.fresh;
    all.freshPixels += pixels;
    if (!ofTheSystemsKind(fresh))
    {
      ++work.software;
      ++all.software;
    }
  }

  static size_t bytesOf(const juce::Image &image)
  {
    return static_cast<size_t>(image.getWidth()) * static_cast<size_t>(image.getHeight()) * 4u;
  }

  // Too much kept: what the last two paints did not draw goes.
  void forget()
  {
    for (auto it = places.begin(); it != places.end();)
    {
      if (it->second.paint + 2 <= paint)
      {
        bytes -= bytesOf(it->second.image);
        it = places.erase(it);
      }
      else
      {
        ++it;
      }
    }
  }

  std::unordered_map<Place, Kept, PlaceHash> places;
  uint64_t paint = 0;
  bool keepingNow = true;
  size_t bytes = 0;
  Work work;
  Work all;
};
} // namespace bodyimage
