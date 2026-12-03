#pragma once

// What a piece of drawing would draw, told apart without drawing it.
//
// A juce::Graphics on a drawingdigest::Context draws nothing: every call is
// folded into a number - what is filled (each point of a path, each
// rectangle), with what (the colour, each stop of a gradient), through
// which clip and transform. The canvas is divided into square tiles, and a
// call counts for each tile its bounds touch, in the order drawn. So two
// runs of the same drawing code give a tile the same number exactly when
// they would fill it with the same calls - and the same calls draw the same
// pixels. (BodyLayer.h keeps the note bodies' picture a tile at a time, and
// draws a tile again only when its number is another.)
//
// What it cannot tell apart - an image drawn, text, a clip to an image's
// alpha, a transparency layer - makes the whole digest uncertain()
// (BodyLayer.h then draws everything again, as if it had changed).
//
// The clip it reports is its own: the bounds it was made with, narrowed by
// each clip since to that clip's bounds - never smaller than a real
// context's would be, so code that leaves out what its clip cannot show
// leaves out no more here than when it draws.
#include "../../JuceHeader.h"

#include <cstdint>
#include <cstring>
#include <vector>

namespace drawingdigest
{
inline uint64_t fold(uint64_t h, uint64_t v)
{
  v *= 0xff51afd7ed558ccdull;
  v ^= v >> 33;
  h ^= v;
  h = ((h << 27) | (h >> 37)) * 5ull + 0x52dce729ull;
  return h;
}

inline uint64_t fold(uint64_t h, float v)
{
  uint32_t bits;
  std::memcpy(&bits, &v, sizeof(bits));
  return fold(h, static_cast<uint64_t>(bits));
}

inline uint64_t fold(uint64_t h, double v)
{
  uint64_t bits;
  std::memcpy(&bits, &v, sizeof(bits));
  return fold(h, bits);
}

inline uint64_t fold(uint64_t h, int v) { return fold(h, static_cast<uint64_t>(static_cast<uint32_t>(v))); }

inline uint64_t fold(uint64_t h, const juce::AffineTransform &t)
{
  for (const float v : {t.mat00, t.mat01, t.mat02, t.mat10, t.mat11, t.mat12})
    h = fold(h, v);
  return h;
}

inline uint64_t fold(uint64_t h, const juce::Rectangle<float> &r)
{
  for (const float v : {r.getX(), r.getY(), r.getWidth(), r.getHeight()})
    h = fold(h, v);
  return h;
}

/** Every element of a path: its kind and its points. */
inline uint64_t fold(uint64_t h, const juce::Path &path)
{
  h = fold(h, path.isUsingNonZeroWinding() ? 1 : 2);
  juce::Path::Iterator it(path);
  while (it.next())
  {
    h = fold(h, static_cast<int>(it.elementType));
    switch (it.elementType)
    {
    case juce::Path::Iterator::startNewSubPath:
    case juce::Path::Iterator::lineTo:
      h = fold(fold(h, it.x1), it.y1);
      break;
    case juce::Path::Iterator::quadraticTo:
      h = fold(fold(fold(fold(h, it.x1), it.y1), it.x2), it.y2);
      break;
    case juce::Path::Iterator::cubicTo:
      h = fold(fold(fold(fold(fold(fold(h, it.x1), it.y1), it.x2), it.y2), it.x3), it.y3);
      break;
    case juce::Path::Iterator::closePath:
      break;
    }
  }
  return h;
}

/** A fill: a colour, or every stop of a gradient; false for what cannot be
 *  told apart here (an image). */
inline bool fold(uint64_t &h, const juce::FillType &fill)
{
  h = fold(h, fill.getOpacity());
  h = fold(h, fill.transform);
  if (fill.isColour())
  {
    h = fold(fold(h, 11), static_cast<uint64_t>(fill.colour.getARGB()));
    return true;
  }
  if (fill.isGradient() && fill.gradient != nullptr)
  {
    const auto &gradient = *fill.gradient;
    h = fold(h, gradient.isRadial ? 13 : 12);
    h = fold(fold(fold(fold(h, gradient.point1.x), gradient.point1.y), gradient.point2.x),
             gradient.point2.y);
    h = fold(h, gradient.getNumColours());
    for (int i = 0; i < gradient.getNumColours(); ++i)
      h = fold(fold(h, gradient.getColourPosition(i)),
               static_cast<uint64_t>(gradient.getColour(i).getARGB()));
    return true;
  }
  return false;
}

class Context final : public juce::LowLevelGraphicsContext
{
public:
  /**
   * `tiles`: the tiles to tell apart, as indices (tile (i, j) is the square
   * of `side` canvas points at (i * side, j * side)). `clip`: the clip to
   * report at first (what the drawing code may leave out as out of sight).
   * `physicalScale`: what getPhysicalPixelScaleFactor answers.
   */
  Context(int side, juce::Rectangle<int> tiles, juce::Rectangle<int> clip, float physicalScale)
      : tileSide(std::max(1, side)), tileArea(tiles), scale(physicalScale),
        numbers(static_cast<size_t>(std::max(0, tiles.getWidth() * tiles.getHeight())), 0),
        counts(numbers.size(), 0)
  {
    State first;
    first.clip = clip;
    stack.push_back(first);
  }

  /** The tile's number; of no meaning where drawn(tile) is 0. */
  uint64_t of(juce::Point<int> tile) const
  {
    return tileArea.contains(tile) ? numbers[indexOf(tile)] : 0;
  }

  /** How many calls drew into the tile: 0, nothing is drawn there. */
  int drawn(juce::Point<int> tile) const
  {
    return tileArea.contains(tile) ? counts[indexOf(tile)] : 0;
  }

  /** False: something was drawn that this cannot tell apart. */
  bool certain() const { return !uncertain; }

  juce::Rectangle<int> tiles() const { return tileArea; }
  int side() const { return tileSide; }

  //==========================================================================
  bool isVectorDevice() const override { return false; }

  void setOrigin(juce::Point<int> origin) override
  {
    addTransform(juce::AffineTransform::translation(static_cast<float>(origin.x),
                                                    static_cast<float>(origin.y)));
  }

  void addTransform(const juce::AffineTransform &t) override
  {
    state().transform = t.followedBy(state().transform);
  }

  float getPhysicalPixelScaleFactor() const override
  {
    const auto &t = state().transform;
    return scale * std::sqrt(std::abs(t.getDeterminant()));
  }

  bool clipToRectangle(const juce::Rectangle<int> &r) override
  {
    auto &s = state();
    s.clipNumber = fold(fold(fold(s.clipNumber, 21), s.transform), r.toFloat());
    s.clip = s.clip.getIntersection(toDevice(r.toFloat()));
    return !s.clip.isEmpty();
  }

  bool clipToRectangleList(const juce::RectangleList<int> &list) override
  {
    auto &s = state();
    s.clipNumber = fold(fold(s.clipNumber, 22), s.transform);
    for (const auto &r : list)
      s.clipNumber = fold(s.clipNumber, r.toFloat());
    s.clip = s.clip.getIntersection(toDevice(list.getBounds().toFloat()));
    return !s.clip.isEmpty();
  }

  void excludeClipRectangle(const juce::Rectangle<int> &r) override
  {
    auto &s = state();
    s.clipNumber = fold(fold(fold(s.clipNumber, 23), s.transform), r.toFloat());
  }

  void clipToPath(const juce::Path &path, const juce::AffineTransform &t) override
  {
    auto &s = state();
    s.clipNumber = fold(fold(fold(fold(s.clipNumber, 24), s.transform), t), path);
    s.clip = s.clip.getIntersection(toDevice(path.getBoundsTransformed(t)));
  }

  void clipToImageAlpha(const juce::Image &, const juce::AffineTransform &) override
  {
    uncertain = true;
  }

  bool clipRegionIntersects(const juce::Rectangle<int> &r) override
  {
    return state().clip.intersects(toDevice(r.toFloat()));
  }

  juce::Rectangle<int> getClipBounds() const override
  {
    const auto &s = state();
    if (s.clip.isEmpty())
      return {};
    return s.clip.toFloat().transformedBy(s.transform.inverted()).getSmallestIntegerContainer();
  }

  bool isClipEmpty() const override { return state().clip.isEmpty(); }

  void saveState() override { stack.push_back(stack.back()); }

  void restoreState() override
  {
    if (stack.size() > 1)
      stack.pop_back();
  }

  void beginTransparencyLayer(float) override
  {
    uncertain = true;
    saveState();
  }

  void endTransparencyLayer() override { restoreState(); }

  //==========================================================================
  void setFill(const juce::FillType &fill) override
  {
    uint64_t h = 31;
    if (!fold(h, fill))
      uncertain = true;
    state().fillNumber = h;
  }

  void setOpacity(float opacity) override
  {
    state().fillNumber = fold(fold(state().fillNumber, 32), opacity);
  }

  void setImageBlendMode(juce::BlendMode mode) override
  {
    state().otherNumber = fold(fold(state().otherNumber, 33), static_cast<int>(mode));
  }

  void setInterpolationQuality(juce::Graphics::ResamplingQuality quality) override
  {
    state().otherNumber = fold(fold(state().otherNumber, 34), static_cast<int>(quality));
  }

  //==========================================================================
  void fillRect(const juce::Rectangle<int> &r, bool replaceExistingContents) override
  {
    draw(fold(fold(fold(began(41), r.toFloat()), replaceExistingContents ? 1 : 0), 0), r.toFloat());
  }

  void fillRect(const juce::Rectangle<float> &r) override { draw(fold(began(42), r), r); }

  void fillRectList(const juce::RectangleList<float> &list) override
  {
    uint64_t h = began(43);
    for (const auto &r : list)
      h = fold(h, r);
    draw(h, list.getBounds());
  }

  void fillPath(const juce::Path &path, const juce::AffineTransform &t) override
  {
    draw(fold(fold(began(44), t), path), path.getBoundsTransformed(t));
  }

  void drawImage(const juce::Image &, const juce::AffineTransform &) override { uncertain = true; }

  void drawLine(const juce::Line<float> &line) override
  {
    uint64_t h = began(45);
    for (const float v : {line.getStartX(), line.getStartY(), line.getEndX(), line.getEndY()})
      h = fold(h, v);
    draw(h, juce::Rectangle<float>(line.getStart(), line.getEnd()).expanded(1.0f));
  }

  void setFont(const juce::Font &newFont) override { font = newFont; }
  const juce::Font &getFont() override { return font; }

  void drawGlyphs(juce::Span<const uint16_t>, juce::Span<const juce::Point<float>>,
                  const juce::AffineTransform &) override
  {
    uncertain = true;
  }

  std::unique_ptr<juce::ImageType> getPreferredImageTypeForTemporaryImages() const override
  {
    return std::make_unique<juce::SoftwareImageType>();
  }

  uint64_t getFrameId() const override { return 0; }

private:
  struct State
  {
    juce::AffineTransform transform;
    juce::Rectangle<int> clip; // canvas points; never smaller than the real clip's bounds
    uint64_t clipNumber = 1;
    uint64_t fillNumber = 2;
    uint64_t otherNumber = 3;
  };

  State &state() { return stack.back(); }
  const State &state() const { return stack.back(); }

  size_t indexOf(juce::Point<int> tile) const
  {
    return static_cast<size_t>(tile.y - tileArea.getY()) * static_cast<size_t>(tileArea.getWidth()) +
           static_cast<size_t>(tile.x - tileArea.getX());
  }

  juce::Rectangle<int> toDevice(const juce::Rectangle<float> &r) const
  {
    return r.transformedBy(state().transform).getSmallestIntegerContainer();
  }

  // A call of this kind, in the state it is drawn in.
  uint64_t began(int kind) const
  {
    const auto &s = state();
    return fold(fold(fold(fold(fold(0x9e3779b97f4a7c15ull, kind), s.transform), s.clipNumber),
                     s.fillNumber),
                s.otherNumber);
  }

  // The call counts for every tile its bounds (and the pixel around them
  // that antialiasing reaches) touch, inside the clip.
  void draw(uint64_t call, const juce::Rectangle<float> &bounds)
  {
    const auto area = toDevice(bounds).expanded(1).getIntersection(state().clip);
    if (area.isEmpty())
      return;
    const auto floorDiv = [this](int v)
    { return v >= 0 ? v / tileSide : -((-v + tileSide - 1) / tileSide); };
    const int x0 = std::max(floorDiv(area.getX()), tileArea.getX());
    const int x1 = std::min(floorDiv(area.getRight() - 1), tileArea.getRight() - 1);
    const int y0 = std::max(floorDiv(area.getY()), tileArea.getY());
    const int y1 = std::min(floorDiv(area.getBottom() - 1), tileArea.getBottom() - 1);
    for (int y = y0; y <= y1; ++y)
      for (int x = x0; x <= x1; ++x)
      {
        const size_t i = indexOf({x, y});
        numbers[i] = fold(numbers[i], call);
        ++counts[i];
      }
  }

  const int tileSide;
  const juce::Rectangle<int> tileArea;
  const float scale;
  std::vector<uint64_t> numbers;
  std::vector<int> counts;
  std::vector<State> stack;
  juce::Font font{juce::FontOptions()};
  bool uncertain = false;
};
/** Whether `g` draws into a Context: nothing is drawn, the calls are
 *  counted. */
inline bool counting(juce::Graphics &g)
{
  return dynamic_cast<Context *>(&g.getInternalContext()) != nullptr;
}
} // namespace drawingdigest
