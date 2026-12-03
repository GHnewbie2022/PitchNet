#pragma once

// The edited lead's note bodies, kept as one picture from paint to paint.
//
// 2026-12-03 (the user, the whole song of four leads in view, scrolling
// slowly: "慢慢捲的時候 FPS 會比較低"; his log: a paint took 5.2 ms and 22
// refreshes of the screen a second had no new picture): of the some 215
// notes in view about nine in ten are too narrow for a waveform and were
// filled straight into the window - a rounded rectangle with a gradient,
// the hatch of its noise parts - which macOS draws again on its background
// queue at every paint; the wider ones each had an image of their own
// (BodyImageCache.h), another picture for the system whenever the zoom
// moved. The other leads, one picture for all their notes, cost 0.05 ms a
// paint over the same scroll.
//
// So the bodies - the fill, the kept fry, the hatch - are drawn into
// pictures of the canvas (square tiles, each an image of the system's own
// kind), and a paint draws those. A picture is filled as the window was
// (filledBySystem): the narrow bodies by the system's renderer, at once
// instead of on its queue, and each wide body by JUCE's into an image of
// its own that is drawn into the picture - the same pixels as before. The
// lines over the
// bodies (Rubber Band's outline, the selection's box, the lock) are drawn
// after, as before. (Before, a note's lines were drawn right after its
// body: where two notes overlap, the later body covered the earlier note's
// lines. Now every line is over every body.)
//
// Nothing is assumed about when a body changes. At every paint the bodies
// are "drawn" into a drawingdigest::Context, which draws nothing and gives
// each tile a number of everything that would be filled in it
// (DrawingDigest.h). A tile is drawn again only when its number is another:
// the same calls, the same pixels.
//
// While the bodies change at every paint (the view zooms, every note is
// dragged at once) a tile each would be a dozen pictures a paint for the
// system to take: then one picture of what is shown is made instead (a
// "snapshot"), and stays in use for the part of it still in view until the
// tiles under it differ.
//
// Only on a screen of whole pixels a point (1x, 2x...: a picture is then
// placed pixel on pixel, and tiles meet without a seam); otherwise the
// bodies are drawn one by one as before.
#include "../../JuceHeader.h"
#include "BodyImageCache.h"
#include "DrawingDigest.h"

#include <cmath>
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

namespace bodylayer
{
/** On in the App. Off, the bodies are drawn one by one, each followed by
 *  its lines (tests compare the picture both ways; PITCHNET_NO_BODY_LAYER). */
inline bool &enabled()
{
#if JUCE_MAC
  static bool on = true;
#else
  static bool on = false; // the waiting this is for is macOS's
#endif
  return on;
}

/** On in the App. Off (tests), every paint fills what it shows anew, into
 *  one picture, and keeps nothing: what the pictures kept must look like. */
inline bool &keeping()
{
  static bool on = true;
  return on;
}

/** Off in the App. On (tests, with enabled() off), the bodies are drawn one
 *  by one as without the layer, and the lines after all of them: the
 *  picture without the layer but for that order, to tell what the order
 *  changes from what the pictures kept change. */
inline bool &linesLast()
{
  static bool on = false;
  return on;
}

/** How a picture of the bodies is filled. On (the App, on macOS): through
 *  the system's renderer, each body drawn as it was into the window - the
 *  picture is the one the window had. Off: by JUCE's own renderer, every
 *  body straight into the picture; the narrow bodies' edges and hatch are
 *  then antialiased a little differently from before (tests,
 *  PITCHNET_BODY_LAYER_SOFTWARE). */
inline bool &filledBySystem()
{
#if JUCE_MAC
  static bool on = true;
#else
  static bool on = false;
#endif
  return on;
}

/** On in the App. Off (tests, PITCHNET_BODY_LAYER_DRAGGED_IN), the notes
 *  being dragged stay in the bodies' one picture, as on 2026-12-03 until
 *  the night: what leaving them out is compared with. */
inline bool &liveNotesApart()
{
  static bool on = true;
  return on;
}

/** Whether pictures are placed pixel on pixel at this scale. */
inline bool wholePixels(float scale)
{
  return scale >= 1.0f && std::abs(scale - std::round(scale)) < 1.0e-3f;
}

class Layer
{
public:
  /** What it did since it was made (the frame monitor takes the difference
   *  over a paint). */
  struct Work
  {
    int tilesKept = 0;      // tiles drawn from the picture kept
    int tilesNew = 0;       // tiles filled anew: another picture for the system
    int snapshots = 0;      // pictures of the whole of what is shown, made instead of tiles
    double pixelsNew = 0.0; // device pixels of the tiles and snapshots filled
  };

  /** Draws the bodies into the graphics given - its coordinates the
   *  canvas's - for the notes that reach `area`. */
  using Bodies = std::function<void(juce::Graphics &, juce::Rectangle<int> area)>;

  /** The side of a tile in canvas points: 512 device pixels. */
  static int tileSideFor(float scale)
  {
    return std::max(32, static_cast<int>(std::lround(512.0f / std::max(1.0f, scale))));
  }

  /** More tiles to fill than this, and their bodies changing: a snapshot. */
  static constexpr int snapshotOver = 6;
  static constexpr size_t maxBytes = 128u * 1024u * 1024u;

  /**
   * Draws the bodies over `view` (canvas points, as `g` has them): from the
   * pictures kept where the bodies are the same, filling the others first.
   * Only what `g` is clipped to is looked at.
   */
  void paint(juce::Graphics &g, juce::Rectangle<int> view, const Bodies &bodies)
  {
    const float scale = std::round(g.getInternalContext().getPhysicalPixelScaleFactor());
    const int side = tileSideFor(scale);
    // (A picture filled the other way is another picture.)
    if (scale != keptScale || filledBySystem() != keptBySystem)
    {
      clear();
      keptScale = scale;
      keptBySystem = filledBySystem();
    }
    ++paintNumber;
    const auto shown = view.getIntersection(g.getClipBounds());
    if (shown.isEmpty())
      return;

    if (!keeping())
    {
      clear();
      const auto image = filled(shown, scale, bodies);
      juce::Graphics::ScopedSaveState state(g);
      g.setOpacity(1.0f);
      g.drawImage(image, shown.toFloat());
      return;
    }

    // What the bodies are now, tile by tile. The digest's clip is the rows
    // of these tiles, and unbounded sideways: a body's shape is the whole
    // of it whichever tiles are asked about.
    const auto under = tilesUnder(shown, side);
    const auto area = canvasOf(under, side);
    constexpr int far = 1 << 29;
    drawingdigest::Context digest(side, under, {-far, area.getY(), 2 * far, area.getHeight()}, scale);
    {
      juce::Graphics dg(digest);
      bodies(dg, area);
    }
    Keys now;
    now.tiles = under;
    now.keys.reserve(static_cast<size_t>(under.getWidth() * under.getHeight()));
    for (int y = under.getY(); y < under.getBottom(); ++y)
      for (int x = under.getX(); x < under.getRight(); ++x)
      {
        uint64_t key = 0;
        if (digest.drawn({x, y}) > 0)
        {
          key = digest.of({x, y});
          // What the digest cannot tell apart is another picture every time.
          if (!digest.certain())
            key = drawingdigest::fold(key, paintNumber);
          key |= 1ull; // 0 is the tile nothing is drawn in
        }
        now.keys.push_back(key);
      }

    // How much of what the paint before showed is another picture now.
    int comparable = 0, changed = 0;
    for (int y = under.getY(); y < under.getBottom(); ++y)
      for (int x = under.getX(); x < under.getRight(); ++x)
        if (last.tiles.contains(juce::Point<int>(x, y)))
        {
          const uint64_t before = last.of({x, y}), after = now.of({x, y});
          if (before == 0 && after == 0)
            continue;
          ++comparable;
          changed += before != after ? 1 : 0;
        }
    const bool changing = changed > 0 && changed * 2 > comparable;

    // The snapshot is good where its tiles are still what they were.
    if (snapshot.image.isValid())
    {
      for (int y = under.getY(); y < under.getBottom(); ++y)
        for (int x = under.getX(); x < under.getRight(); ++x)
          if (snapshot.made.tiles.contains(juce::Point<int>(x, y)) &&
              snapshot.made.of({x, y}) != now.of({x, y}))
            snapshot.good.subtract(tileArea({x, y}, side));
      if (!snapshot.good.intersectsRectangle(view))
        snapshot = {};
    }

    // The tiles to show, and those of them to fill.
    std::vector<juce::Point<int>> show, fill;
    int kept = 0, underSnapshot = 0;
    for (int y = under.getY(); y < under.getBottom(); ++y)
      for (int x = under.getX(); x < under.getRight(); ++x)
      {
        const juce::Point<int> tile(x, y);
        const uint64_t key = now.of(tile);
        if (key == 0)
          continue;
        if (snapshot.image.isValid() &&
            snapshot.good.containsRectangle(tileArea(tile, side).getIntersection(shown)))
        {
          ++underSnapshot;
          continue;
        }
        show.push_back(tile);
        const auto found = tiles.find(tile);
        if (found == tiles.end() || found->second.key != key)
          fill.push_back(tile);
        else
          ++kept;
      }

    if (static_cast<int>(fill.size()) > snapshotOver &&
        (changing || (kept == 0 && underSnapshot == 0)))
    {
      // The bodies are another picture all over (a step of a zoom, every
      // note dragged at once), or nothing of this place is kept (the view
      // jumped): one picture of what is shown.
      snapshot.area = shown;
      snapshot.image = filled(shown, scale, bodies);
      snapshot.made = now;
      snapshot.good.clear();
      snapshot.good.add(shown);
      for (const auto &tile : show)
        forget(tile);
      show.clear();
      ++work.snapshots;
      work.pixelsNew += static_cast<double>(snapshot.image.getWidth()) * snapshot.image.getHeight();
    }
    else
    {
      for (const auto &tile : fill)
      {
        forget(tile);
        Tile made;
        made.key = now.of(tile);
        made.image = filled(tileArea(tile, side), scale, bodies);
        bytes += bytesOf(made.image);
        work.pixelsNew += static_cast<double>(made.image.getWidth()) * made.image.getHeight();
        tiles.emplace(tile, std::move(made));
      }
      work.tilesNew += static_cast<int>(fill.size());
      work.tilesKept += kept;
    }
    last = now;

    {
      // drawImage draws at the current fill's opacity.
      juce::Graphics::ScopedSaveState state(g);
      g.setOpacity(1.0f);
      if (snapshot.image.isValid())
      {
        juce::Graphics::ScopedSaveState clipped(g);
        g.reduceClipRegion(snapshot.good);
        g.drawImage(snapshot.image, snapshot.area.toFloat());
      }
      if (!show.empty())
      {
        if (snapshot.image.isValid())
          for (const auto &part : snapshot.good)
            g.excludeClipRegion(part);
        for (const auto &tile : show)
        {
          auto &one = tiles[tile];
          one.paint = paintNumber;
          g.drawImage(one.image, tileArea(tile, side).toFloat());
        }
      }
    }

    if (bytes > maxBytes)
      forgetUnshown();
  }

  const Work &workInAll() const { return work; }
  size_t keptBytes() const { return bytes; }
  size_t keptTiles() const { return tiles.size(); }
  bool hasSnapshot() const { return snapshot.image.isValid(); }

  void clear()
  {
    tiles.clear();
    bytes = 0;
    snapshot = {};
    last = {};
  }

private:
  struct PointHash
  {
    size_t operator()(const juce::Point<int> &p) const
    {
      return static_cast<size_t>(
          drawingdigest::fold(drawingdigest::fold(1469598103934665603ull, p.x), p.y));
    }
  };
  struct Tile
  {
    uint64_t key = 0;
    juce::Image image;
    uint64_t paint = 0; // the last paint that drew it
  };
  // What the bodies were over some tiles: 0 for a tile nothing is drawn in.
  struct Keys
  {
    juce::Rectangle<int> tiles;
    std::vector<uint64_t> keys;
    uint64_t of(juce::Point<int> tile) const
    {
      return keys[static_cast<size_t>(tile.y - tiles.getY()) * static_cast<size_t>(tiles.getWidth()) +
                  static_cast<size_t>(tile.x - tiles.getX())];
    }
  };
  struct Snapshot
  {
    juce::Image image;
    juce::Rectangle<int> area;      // canvas points
    Keys made;                      // what the bodies were when it was made
    juce::RectangleList<int> good;  // where it is still the bodies' picture
  };

  static int floorDiv(int value, int by)
  {
    return value >= 0 ? value / by : -((-value + by - 1) / by);
  }

  // The tiles (indices) that `area` touches.
  static juce::Rectangle<int> tilesUnder(juce::Rectangle<int> area, int side)
  {
    const int x0 = floorDiv(area.getX(), side), y0 = floorDiv(area.getY(), side);
    const int x1 = floorDiv(area.getRight() - 1, side), y1 = floorDiv(area.getBottom() - 1, side);
    return {x0, y0, x1 - x0 + 1, y1 - y0 + 1};
  }

  static juce::Rectangle<int> tileArea(juce::Point<int> tile, int side)
  {
    return {tile.x * side, tile.y * side, side, side};
  }

  static juce::Rectangle<int> canvasOf(juce::Rectangle<int> tileIndices, int side)
  {
    return {tileIndices.getX() * side, tileIndices.getY() * side, tileIndices.getWidth() * side,
            tileIndices.getHeight() * side};
  }

  // The bodies over `area`, filled by JUCE's own renderer into a new image
  // of the system's own kind (BodyImageCache.h: one it holds on to for as
  // long as its pixels are not written to).
  static juce::Image filled(juce::Rectangle<int> area, float scale, const Bodies &bodies)
  {
    auto image = bodyimage::newImage(static_cast<int>(std::lround(area.getWidth() * scale)),
                                     static_cast<int>(std::lround(area.getHeight() * scale)));
    const auto fill = [&](juce::Graphics &ig)
    {
      ig.addTransform(juce::AffineTransform::translation(static_cast<float>(-area.getX()),
                                                         static_cast<float>(-area.getY()))
                          .scaled(scale));
      ig.reduceClipRegion(area);
      bodies(ig, area);
    };
    if (filledBySystem())
    {
      juce::Graphics ig(image); // the system's renderer, as the image is its kind
      fill(ig);
    }
    else
    {
      juce::LowLevelGraphicsSoftwareRenderer renderer(image);
      juce::Graphics ig(renderer);
      fill(ig);
    }
    return image;
  }

  static size_t bytesOf(const juce::Image &image)
  {
    return static_cast<size_t>(image.getWidth()) * static_cast<size_t>(image.getHeight()) * 4u;
  }

  void forget(juce::Point<int> tile)
  {
    const auto found = tiles.find(tile);
    if (found == tiles.end())
      return;
    bytes -= bytesOf(found->second.image);
    tiles.erase(found);
  }

  // Too much kept: the tiles this paint did not draw go.
  void forgetUnshown()
  {
    for (auto it = tiles.begin(); it != tiles.end();)
    {
      if (it->second.paint != paintNumber)
      {
        bytes -= bytesOf(it->second.image);
        it = tiles.erase(it);
      }
      else
      {
        ++it;
      }
    }
  }

  std::unordered_map<juce::Point<int>, Tile, PointHash> tiles;
  Snapshot snapshot;
  Keys last; // of the paint before
  float keptScale = 0.0f;
  bool keptBySystem = false;
  uint64_t paintNumber = 0;
  size_t bytes = 0;
  Work work;
};
} // namespace bodylayer
