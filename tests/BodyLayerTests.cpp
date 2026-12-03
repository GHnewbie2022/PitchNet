// 2026-12-03 evening (the user, the whole song of four leads in view,
// scrolling slowly: "慢慢捲的時候 FPS 會比較低"): the edited lead's note
// bodies are kept as one picture, a tile at a time, and the lines drawn over
// it (BodyLayer.h). Here: the digest that tells one drawing from another
// without drawing (DrawingDigest.h), the layer's own rules, and the real
// PianoRollComponent on a 4-minute song - every picture with the tiles kept
// the one filled anew at that paint, through scrolling, zooming, edits,
// hovering, an audition and a playhead's strip; and what differs from the
// picture drawn body by body as before (BODY_LAYER_SHOTS=<folder> saves the
// pictures of both).
#include "../Source/Audio/BreathSibilanceAnalysis.h"
#include "../Source/UI/PianoRoll/BodyLayer.h"
#include "../Source/UI/PianoRoll/DrawingDigest.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/UI/Theme.h"
#include "TestAssert.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

namespace
{
using drawingdigest::Context;

bool near(double a, double b, double tolerance = 1.0e-6) { return std::abs(a - b) <= tolerance; }

// ---------------------------------------------------------------- the digest

// A drawing of two shapes, a clip and a hatch, as a note body's.
struct Drawing
{
  juce::Path shape;
  juce::Colour centre{0xff1983e0u}, side{0xff0021e2u};
  float gradientTop = 20.0f, gradientBottom = 60.0f;
  juce::Rectangle<float> kept{130.0f, 10.0f, 12.0f, 60.0f};
  juce::Colour keptColour{0xff60c040u};
  float hatchX = 150.0f;
  juce::Rectangle<float> other{700.0f, 300.0f, 40.0f, 20.0f};
  juce::Colour otherColour{0xffd66cffu};
  bool otherFirst = false;
  bool image = false, text = false;

  Drawing()
  {
    shape.startNewSubPath(100.0f, 40.0f);
    shape.lineTo(140.0f, 22.0f);
    shape.lineTo(200.0f, 30.0f);
    shape.lineTo(200.0f, 50.0f);
    shape.lineTo(140.0f, 58.0f);
    shape.closeSubPath();
  }

  void operator()(juce::Graphics &g) const
  {
    const auto second = [&]
    {
      g.setColour(otherColour);
      g.fillRoundedRectangle(other, 2.0f);
    };
    if (otherFirst)
      second();
    juce::ColourGradient gradient(side, 150.0f, gradientTop, side, 150.0f, gradientBottom, false);
    gradient.addColour(0.5, centre);
    g.setGradientFill(gradient);
    g.fillPath(shape);
    {
      juce::Graphics::ScopedSaveState state(g);
      g.reduceClipRegion(shape);
      g.setColour(keptColour);
      g.fillRect(kept);
      g.setColour(juce::Colours::black.withAlpha(0.32f));
      g.drawLine(hatchX, 60.0f, hatchX + 40.0f, 20.0f, 1.0f);
    }
    if (!otherFirst)
      second();
    if (image)
      g.drawImageAt(juce::Image(juce::Image::ARGB, 4, 4, true), 10, 10);
    if (text)
    {
      g.setFont(juce::Font(juce::FontOptions(12.0f)));
      g.drawText("a", 0, 0, 20, 20, juce::Justification::centred);
    }
  }
};

// The tiles of 256 points under (0, 0) - (1024, 512): 4 across, 2 down.
const juce::Rectangle<int> kTiles(0, 0, 4, 2);

std::vector<uint64_t> numbersOf(const Drawing &drawing, juce::Point<int> origin = {},
                                std::vector<int> *counts = nullptr, bool *certain = nullptr)
{
  Context digest(256, kTiles, {-100000, 0, 200000, 512}, 2.0f);
  {
    juce::Graphics g(digest);
    g.setOrigin(origin);
    drawing(g);
  }
  std::vector<uint64_t> numbers;
  for (int y = 0; y < 2; ++y)
    for (int x = 0; x < 4; ++x)
    {
      numbers.push_back(digest.of({x, y}));
      if (counts != nullptr)
        counts->push_back(digest.drawn({x, y}));
    }
  if (certain != nullptr)
    *certain = digest.certain();
  return numbers;
}

void theDigestTellsOneDrawingFromAnother()
{
  const Drawing plain;
  std::vector<int> counts;
  bool certain = false;
  const auto first = numbersOf(plain, {}, &counts, &certain);
  CHECK(certain);
  // The body is in the first tile alone (x 100 to 200, y 20 to 60), the
  // other shape in the tile at (2, 1); nothing is drawn in the rest.
  CHECK(counts[0] == 3 && counts[6] == 1);
  for (const int i : {1, 2, 3, 4, 5, 7})
    CHECK(counts[static_cast<size_t>(i)] == 0);
  // The same drawing again: the same numbers.
  CHECK(numbersOf(plain) == first);

  // Anything of the body another: the first tile's number is another, the
  // other tile's is not.
  const auto bodyAlone = [&](const Drawing &changed, const char *what)
  {
    const auto numbers = numbersOf(changed);
    if (numbers[0] == first[0] || numbers[6] != first[6])
      std::printf("not told apart: %s\n", what);
    CHECK(numbers[0] != first[0]);
    CHECK(numbers[6] == first[6]);
  };
  {
    Drawing d;
    d.shape.clear();
    d.shape.startNewSubPath(100.0f, 40.0f);
    d.shape.lineTo(140.0f, 22.0f);
    d.shape.lineTo(200.0f, 30.0f);
    d.shape.lineTo(200.0f, 50.0f);
    d.shape.lineTo(140.0f, 58.001f); // one point, a thousandth
    d.shape.closeSubPath();
    bodyAlone(d, "a point of the path");
  }
  {
    Drawing d;
    d.centre = juce::Colour(0xff1983e1u);
    bodyAlone(d, "the gradient's middle colour");
  }
  {
    Drawing d;
    d.side = juce::Colour(0xfe0021e2u);
    bodyAlone(d, "the gradient's end colour");
  }
  {
    Drawing d;
    d.gradientBottom = 60.5f;
    bodyAlone(d, "where the gradient ends");
  }
  {
    Drawing d;
    d.kept = d.kept.translated(0.25f, 0.0f);
    bodyAlone(d, "the rectangle filled through the clip");
  }
  {
    Drawing d;
    d.keptColour = juce::Colour(0xff60c041u);
    bodyAlone(d, "its colour");
  }
  {
    Drawing d;
    d.hatchX = 150.5f;
    bodyAlone(d, "the hatch line");
  }
  // And of the other shape: its tile alone.
  {
    Drawing d;
    d.otherColour = juce::Colour(0xffd66cfeu);
    const auto numbers = numbersOf(d);
    CHECK(numbers[0] == first[0] && numbers[6] != first[6]);
  }
  // Moved onto the edge of the next tile: neither tile is what it was.
  {
    Drawing d;
    d.other = d.other.translated(50.0f, 0.0f);
    std::vector<int> moved;
    auto numbers = numbersOf(d, {}, &moved);
    CHECK(numbers[0] == first[0] && numbers[6] != first[6] && numbers[7] != first[7]);
    CHECK(moved[6] == 1 && moved[7] == 1); // x 750 to 790, the tiles meet at 768: both
    // Wholly into the next: nothing is drawn in the one it left.
    moved.clear();
    d.other = d.other.translated(50.0f, 0.0f);
    numbers = numbersOf(d, {}, &moved);
    CHECK(moved[6] == 0 && moved[7] == 1 && numbers[7] != first[7]);
    // Up to the pixel before a tile's edge counts for that tile too (the
    // antialiasing's reach).
    moved.clear();
    d.other = {727.5f, 300.0f, 40.0f, 20.0f}; // to 767.5
    (void)numbersOf(d, {}, &moved);
    CHECK(moved[6] == 1 && moved[7] == 1);
    moved.clear();
    d.other = {720.0f, 300.0f, 40.0f, 20.0f}; // to 760
    (void)numbersOf(d, {}, &moved);
    CHECK(moved[6] == 1 && moved[7] == 0);
  }
  // Drawn in another order: tiles with one of the two are as they were.
  {
    Drawing d;
    d.otherFirst = true;
    CHECK(numbersOf(d) == first);
    // ... and where both are, the order shows.
    d.other = {180.0f, 30.0f, 40.0f, 20.0f};
    Drawing e;
    e.other = d.other;
    CHECK(numbersOf(d)[0] != numbersOf(e)[0]);
  }
  // The whole drawing elsewhere on the canvas is another picture.
  CHECK(numbersOf(plain, {1, 0})[0] != first[0]);
  CHECK(numbersOf(plain, {0, 1})[6] != first[6]);

  // What it cannot tell apart: uncertain.
  {
    Drawing d;
    d.image = true;
    (void)numbersOf(d, {}, nullptr, &certain);
    CHECK(!certain);
    Drawing t;
    t.text = true;
    (void)numbersOf(t, {}, nullptr, &certain);
    CHECK(!certain);
  }

  // The clip it reports is never smaller than a real one's: the bounds it
  // was given, each clip since narrowing it to that clip's bounds.
  {
    Context digest(256, kTiles, {-100000, 0, 200000, 512}, 2.0f);
    juce::Graphics g(digest);
    CHECK(g.getClipBounds() == juce::Rectangle<int>(-100000, 0, 200000, 512));
    CHECK(juce::approximatelyEqual(g.getInternalContext().getPhysicalPixelScaleFactor(), 2.0f));
    {
      juce::Graphics::ScopedSaveState state(g);
      g.setOrigin(10, 20);
      CHECK(g.getClipBounds() == juce::Rectangle<int>(-100010, -20, 200000, 512));
      g.reduceClipRegion(plain.shape);
      CHECK(g.getClipBounds() == juce::Rectangle<int>(100, 22, 100, 36));
      g.reduceClipRegion(juce::Rectangle<int>(0, 0, 150, 30));
      CHECK(g.getClipBounds() == juce::Rectangle<int>(100, 22, 50, 8));
      // A rectangle filled through it counts for the tiles of the clip alone.
      g.setColour(juce::Colours::red);
      g.fillRect(juce::Rectangle<float>(0.0f, 0.0f, 2000.0f, 2000.0f));
      g.reduceClipRegion(juce::Rectangle<int>(500, 500, 10, 10));
      CHECK(g.isClipEmpty());
      g.fillRect(juce::Rectangle<float>(0.0f, 0.0f, 2000.0f, 2000.0f));
    }
    CHECK(g.getClipBounds() == juce::Rectangle<int>(-100000, 0, 200000, 512));
    CHECK(digest.drawn({0, 0}) == 1);
    for (int y = 0; y < 2; ++y)
      for (int x = 0; x < 4; ++x)
        CHECK(digest.drawn({x, y}) == (x == 0 && y == 0 ? 1 : 0));
    CHECK(digest.certain());
  }
}

// ------------------------------------------------------- the layer's own rules

int differentPixels(const juce::Image &a, const juce::Image &b, int *most = nullptr)
{
  CHECK(a.getWidth() == b.getWidth() && a.getHeight() == b.getHeight());
  int different = 0;
  for (int y = 0; y < a.getHeight(); ++y)
    for (int x = 0; x < a.getWidth(); ++x)
    {
      const auto pa = a.getPixelAt(x, y), pb = b.getPixelAt(x, y);
      if (pa == pb)
        continue;
      ++different;
      if (most != nullptr)
        for (const int d : {std::abs(pa.getRed() - pb.getRed()), std::abs(pa.getGreen() - pb.getGreen()),
                            std::abs(pa.getBlue() - pb.getBlue()), std::abs(pa.getAlpha() - pb.getAlpha())})
          *most = std::max(*most, d);
    }
  return different;
}

// A body filled into two pictures placed at other whole pixels is the same
// drawing moved by a whole number of pixels, worked out in single precision:
// an edge can fall a 256th of a pixel to the other side, a gradient's row
// take the next entry of its table - a level of difference (of 255). And
// where a slanted edge crosses the top or bottom row of a picture, JUCE's
// renderer samples it from that row on: a few levels in that one pixel
// (the same of a body's own image cut by the view's edge, before). Nothing
// of this can be seen; more than `kSmall` levels anywhere, or more than a
// pixel in 10,000 by more than one, is another picture.
constexpr int kSmall = 8;
struct Close
{
  int byOne = 0, bySmall = 0, byMore = 0;
};

Close compare(const juce::Image &a, const juce::Image &b)
{
  CHECK(a.getWidth() == b.getWidth() && a.getHeight() == b.getHeight());
  Close c;
  const juce::Image::BitmapData da(a, juce::Image::BitmapData::readOnly);
  const juce::Image::BitmapData db(b, juce::Image::BitmapData::readOnly);
  CHECK(da.pixelStride == db.pixelStride);
  for (int y = 0; y < a.getHeight(); ++y)
  {
    const auto *pa = da.getLinePointer(y), *pb = db.getLinePointer(y);
    for (int x = 0; x < a.getWidth(); ++x, pa += da.pixelStride, pb += db.pixelStride)
    {
      int most = 0;
      for (int k = 0; k < da.pixelStride; ++k)
        most = std::max(most, std::abs(static_cast<int>(pa[k]) - static_cast<int>(pb[k])));
      c.byOne += most == 1 ? 1 : 0;
      c.bySmall += most > 1 && most <= kSmall ? 1 : 0;
      c.byMore += most > kSmall ? 1 : 0;
      if (most > kSmall && c.byMore <= 5)
        std::printf("  at %d, %d: %02x%02x%02x%02x against %02x%02x%02x%02x\n", x, y, pa[3], pa[2], pa[1], pa[0],
                    pb[3], pb[2], pb[1], pb[0]);
    }
  }
  return c;
}

int totalByOne = 0, totalBySmall = 0, comparisons = 0;

void checkClose(const juce::Image &a, const juce::Image &b, const char *what)
{
  const auto c = compare(a, b);
  ++comparisons;
  totalByOne += c.byOne;
  totalBySmall += c.bySmall;
  const int allowed = a.getWidth() * a.getHeight() / 10000;
  if (c.byMore != 0 || c.bySmall > allowed)
    std::printf("%s: %d pixels differ by more than %d levels, %d by 2 to %d (%d allowed), %d by one\n", what,
                c.byMore, kSmall, c.bySmall, kSmall, allowed, c.byOne);
  if (c.byMore != 0 || c.bySmall > allowed)
  {
    // BODY_LAYER_SHOTS=<folder>: the two pictures that differ.
    const auto folder = juce::SystemStats::getEnvironmentVariable("BODY_LAYER_SHOTS", {});
    if (folder.isNotEmpty())
      for (const auto &[image, name] : {std::pair{a, "failed_a.png"}, std::pair{b, "failed_b.png"}})
      {
        const auto file = juce::File(folder).getChildFile(name);
        file.deleteFile();
        juce::FileOutputStream stream(file);
        if (stream.openedOk())
          juce::PNGImageFormat().writeImageToStream(image, stream);
      }
  }
  CHECK(c.byMore == 0);
  CHECK(c.bySmall <= allowed);
}

struct Box
{
  juce::Rectangle<float> area;
  juce::Colour colour;
};

// Boxes on a canvas, drawn through a layer and straight.
struct Boxes
{
  std::vector<Box> boxes;
  int calls = 0;
  std::vector<juce::Rectangle<int>> asked;

  bodylayer::Layer::Bodies bodies()
  {
    return [this](juce::Graphics &g, juce::Rectangle<int> area)
    {
      ++calls;
      asked.push_back(area);
      for (const auto &box : boxes)
        if (box.area.intersects(area.toFloat().expanded(8.0f)))
        {
          g.setColour(box.colour);
          g.fillRoundedRectangle(box.area, 3.0f);
        }
    };
  }

  // What is on a 2x screen showing `view`, `clip` of it repainted.
  juce::Image through(bodylayer::Layer &layer, juce::Rectangle<int> view, juce::Rectangle<int> clip)
  {
    juce::Image screen(juce::Image::ARGB, view.getWidth() * 2, view.getHeight() * 2, true);
    juce::Graphics g(screen);
    g.addTransform(juce::AffineTransform::scale(2.0f));
    g.setOrigin(-view.getPosition());
    g.reduceClipRegion(clip);
    layer.paint(g, view, bodies());
    return screen;
  }

  juce::Image straight(juce::Rectangle<int> view, juce::Rectangle<int> clip)
  {
    // By the renderer the layer fills its pictures with.
    juce::Image screen(juce::Image::ARGB, view.getWidth() * 2, view.getHeight() * 2, true);
    const auto draw = [&](juce::Graphics &g)
    {
      g.addTransform(juce::AffineTransform::scale(2.0f));
      g.setOrigin(-view.getPosition());
      g.reduceClipRegion(clip);
      const int before = calls;
      bodies()(g, clip);
      calls = before;
      asked.pop_back();
    };
    if (bodylayer::filledBySystem())
    {
      juce::Graphics g(screen);
      draw(g);
    }
    else
    {
      juce::LowLevelGraphicsSoftwareRenderer renderer(screen);
      juce::Graphics g(renderer);
      draw(g);
    }
    return screen;
  }
};

void theLayerKeepsWhatIsTheSame()
{
  CHECK(bodylayer::Layer::tileSideFor(1.0f) == 512 && bodylayer::Layer::tileSideFor(2.0f) == 256 &&
        bodylayer::Layer::tileSideFor(3.0f) == 171 && bodylayer::Layer::tileSideFor(4.0f) == 128);
  CHECK(bodylayer::wholePixels(1.0f) && bodylayer::wholePixels(2.0f) && bodylayer::wholePixels(3.0f));
  CHECK(!bodylayer::wholePixels(1.5f) && !bodylayer::wholePixels(2.5f) && !bodylayer::wholePixels(0.5f));

  Boxes b;
  std::mt19937 random(5);
  // A box in every 200 points across and 90 down of a 3000 x 1500 canvas:
  // every tile of 256 has some.
  for (int y = 0; y < 1500; y += 90)
    for (int x = 0; x < 3000; x += 200)
      b.boxes.push_back({{static_cast<float>(x) + 0.37f * static_cast<float>(random() % 100),
                          static_cast<float>(y) + 0.21f * static_cast<float>(random() % 100), 120.0f, 40.0f},
                         juce::Colour(0xff000000u | static_cast<juce::uint32>(random()))});
  bodylayer::Layer layer;
  auto view = juce::Rectangle<int>(300, 200, 1000, 520);
  const auto same = [&](const char *what, juce::Rectangle<int> clip = {})
  {
    if (clip.isEmpty())
      clip = view;
    checkClose(b.through(layer, view, clip), b.straight(view, clip), what);
  };
  const auto work = [&] { return layer.workInAll(); };

  // The first paint of a place: one picture of the view (20 tiles under it
  // would be 20 pictures). Asked for twice: the digest, the picture.
  same("the first paint");
  CHECK(work().snapshots == 1 && work().tilesNew == 0 && layer.hasSnapshot() && layer.keptTiles() == 0);
  CHECK(near(work().pixelsNew, 2000.0 * 1040.0));
  CHECK(b.calls == 2);
  // The digest is asked about the tiles under the view, whole: 256 to 1536
  // across, 0 to 768 down.
  CHECK(b.asked[0] == juce::Rectangle<int>(256, 0, 1280, 768));
  CHECK(b.asked[1] == view);
  // The same again: nothing filled, the digest alone.
  for (int i = 0; i < 3; ++i)
    same("the same again");
  CHECK(work().snapshots == 1 && work().tilesNew == 0 && b.calls == 5);

  // Scrolled a little: the picture stays for what it shows; the tiles that
  // reach past it are filled - those under the new edge, each whole.
  view = view.translated(0, 7);
  same("scrolled down 7");
  CHECK(work().snapshots == 1 && layer.hasSnapshot());
  // The bottom row of tiles under the view (y 512 to 768 held the old
  // bottom edge 720, and the new one 727): 5 across.
  CHECK(work().tilesNew == 5 && layer.keptTiles() == 5);
  const double pixelsAfterEdge = work().pixelsNew;
  CHECK(near(pixelsAfterEdge, 2000.0 * 1040.0 + 5.0 * 512.0 * 512.0));
  for (int step = 0; step < 5; ++step)
  {
    view = view.translated(0, 6);
    same("scrolled on");
  }
  CHECK(work().tilesNew == 5 && near(work().pixelsNew, pixelsAfterEdge));
  CHECK(work().tilesKept >= 25);
  // On into the next row of tiles (the bottom edge past 768): 5 more.
  view = view.translated(0, 20);
  same("into the next row");
  CHECK(work().tilesNew == 10 && layer.keptTiles() == 10 && work().snapshots == 1);
  // Sideways into the next column: its 4 tiles that reach past the picture
  // (the picture still covers rows 200 to 720 of the old columns).
  view = view.translated(250, 0);
  same("sideways");
  CHECK(work().snapshots == 1 && layer.hasSnapshot());
  const int afterSideways = work().tilesNew;
  CHECK(afterSideways >= 13 && afterSideways <= 16);
  // Back where it began: all there.
  view = {300, 200, 1000, 520};
  same("back");
  CHECK(work().tilesNew == afterSideways && work().snapshots == 1);

  // One box another colour: the tiles it touches, where the picture showed
  // it, are filled - nothing else - and the picture is let go there alone.
  const int callsBefore = b.calls;
  // (15 boxes a row: this one is the fourth of the fourth row, from about
  // (600, 270): in the view, under the picture.)
  const size_t one = 3 * 15 + 3;
  b.boxes[one].colour = juce::Colours::white;
  CHECK(view.contains(b.boxes[one].area.getSmallestIntegerContainer()));
  same("one box recoloured");
  const int forOne = work().tilesNew - afterSideways;
  CHECK(forOne >= 1 && forOne <= 4 && work().snapshots == 1 && layer.hasSnapshot());
  CHECK(b.calls == callsBefore + 1 + forOne);
  same("one box recoloured, again");
  CHECK(work().tilesNew == afterSideways + forOne);
  // Moved: where it was and where it is.
  b.boxes[one].area = b.boxes[one].area.translated(3.0f, 2.0f);
  same("one box moved");
  CHECK(work().tilesNew - afterSideways - forOne >= 1 && work().snapshots == 1);
  same("one box moved, again");
  // Gone: its tiles again, and nothing of it left.
  b.boxes[one].area = b.boxes[one].area.translated(0.0f, 20000.0f);
  same("one box gone");
  same("one box gone, again");
  CHECK(work().snapshots == 1);

  // Every box another shade at every paint (a zoom's steps): a picture of
  // the view each time, no tiles.
  const int tilesBefore = work().tilesNew;
  for (int step = 0; step < 4; ++step)
  {
    for (auto &box : b.boxes)
      box.colour = box.colour.withRotatedHue(0.01f);
    same("every box another shade");
    CHECK(work().snapshots == 2 + step && work().tilesNew == tilesBefore);
  }
  same("the shades stay");
  CHECK(work().snapshots == 5 && work().tilesNew == tilesBefore);
  // The tiles under the view were of the old shades: gone with the picture.
  CHECK(layer.keptTiles() <= 10);

  // A strip of the view repainted (the playhead's): from the picture, the
  // digest asked about that column of tiles alone.
  b.asked.clear();
  same("a strip", {700, 200, 5, 520});
  CHECK(work().snapshots == 5 && work().tilesNew == tilesBefore);
  CHECK(b.asked.size() == 1 && b.asked[0] == juce::Rectangle<int>(512, 0, 256, 768));
  // A strip where a box changed: that strip's tiles (3 down at most).
  b.boxes[one + 1].colour = juce::Colours::yellow; // the next in its row, from about (800, 270)
  const auto stripAt = static_cast<int>(b.boxes[one + 1].area.getCentreX());
  same("a strip over a changed box", {stripAt, 200, 5, 520});
  CHECK(work().snapshots == 5 && work().tilesNew - tilesBefore >= 0 && work().tilesNew - tilesBefore <= 3);
  same("the view after the strips");
  same("the view after the strips, again");
  CHECK(work().snapshots == 5);

  // The view jumps where nothing is kept: one picture again.
  view = {1900, 800, 1000, 520};
  same("jumped");
  CHECK(work().snapshots == 6);
  same("jumped, again");
  CHECK(work().snapshots == 6);

  // A small view (6 tiles or fewer under it): tiles, even when all change.
  bodylayer::Layer small;
  view = {300, 200, 400, 200};
  const auto smallSame = [&](const char *what)
  {
    checkClose(b.through(small, view, view), b.straight(view, view), what);
  };
  smallSame("small");
  CHECK(small.workInAll().snapshots == 0 && small.workInAll().tilesNew == 4 && small.keptTiles() == 4);
  for (auto &box : b.boxes)
    box.colour = box.colour.withRotatedHue(0.01f);
  smallSame("small, another shade");
  CHECK(small.workInAll().snapshots == 0 && small.workInAll().tilesNew == 8 && small.keptTiles() == 4);
  smallSame("small, again");
  CHECK(small.workInAll().tilesNew == 8 && small.workInAll().tilesKept == 4);
  CHECK(small.keptBytes() == 4u * 512u * 512u * 4u);

  // Nothing drawn in a tile: no picture of it.
  Boxes sparse;
  sparse.boxes.push_back({{310.0f, 210.0f, 30.0f, 20.0f}, juce::Colours::red});
  bodylayer::Layer few;
  view = {300, 200, 1000, 520};
  checkClose(sparse.through(few, view, view), sparse.straight(view, view), "one box");
  CHECK(few.keptTiles() == 1 && few.workInAll().snapshots == 0);
  sparse.boxes.clear();
  CHECK(differentPixels(sparse.through(few, view, view), sparse.straight(view, view)) == 0);
  CHECK(few.workInAll().tilesNew == 1);

  // What the digest cannot tell apart is filled at every paint.
  Boxes unsure;
  unsure.boxes = sparse.boxes;
  bodylayer::Layer always;
  const bodylayer::Layer::Bodies withImage = [](juce::Graphics &g, juce::Rectangle<int>)
  {
    g.setColour(juce::Colours::red);
    g.fillRect(310, 210, 30, 20);
    g.drawImageAt(juce::Image(juce::Image::ARGB, 4, 4, true), 320, 215);
  };
  for (int i = 0; i < 3; ++i)
  {
    juce::Image screen(juce::Image::ARGB, 2000, 1040, true);
    juce::Graphics g(screen);
    g.addTransform(juce::AffineTransform::scale(2.0f));
    g.setOrigin(-300, -200);
    always.paint(g, view, withImage);
  }
  CHECK(always.workInAll().tilesNew == 3);

  // Kept off (the tests' reference): a picture each paint, nothing kept.
  bodylayer::keeping() = false;
  bodylayer::Layer none;
  for (int i = 0; i < 2; ++i)
    checkClose(b.through(none, view, view), b.straight(view, view), "nothing kept");
  CHECK(none.keptTiles() == 0 && !none.hasSnapshot() && none.workInAll().snapshots == 0);
  bodylayer::keeping() = true;
}

// Too much kept: the tiles the paint did not draw are let go.
void theLayerLetsGoOfWhatItDoesNotShow()
{
  Boxes b;
  for (int y = 0; y < 40000; y += 100)
    b.boxes.push_back({{20.0f, static_cast<float>(y), 200.0f, 60.0f}, juce::Colours::orange});
  bodylayer::Layer layer;
  // One column of tiles a megabyte each, scrolled down past 128 of them.
  const size_t tile = 512u * 512u * 4u;
  size_t most = 0, before = 0;
  int letGo = 0;
  for (int y = 0; y < 256 * 140; y += 250)
  {
    const juce::Rectangle<int> view(0, y, 250, 500);
    (void)b.through(layer, view, view);
    most = std::max(most, layer.keptBytes());
    CHECK(layer.keptBytes() == layer.keptTiles() * tile);
    // Over the limit: only the tiles of this paint stay (3 under the view).
    if (layer.keptBytes() < before)
    {
      ++letGo;
      CHECK(before > bodylayer::Layer::maxBytes - 2 * tile && layer.keptTiles() <= 3);
    }
    before = layer.keptBytes();
  }
  CHECK(letGo == 1);
  CHECK(most > bodylayer::Layer::maxBytes - 2 * tile && most <= bodylayer::Layer::maxBytes + 3 * tile);
  CHECK(bodylayer::Layer::maxBytes >= 96u * 1024u * 1024u); // a 5K screen's view, twice over
}

// ------------------------------------------------- the real piano roll

constexpr int kFrames = 20685; // 240 s

struct Song
{
  bool shortNotes = true; // every fourth note a tenth of a second
  bool overlaps = true;   // every tenth with another over its end
  bool lines = true;      // some rendered with Rubber Band, some selected, some locked
};

// A note a second, each a tone swelling and fading; some with a sibilant in
// them (hatched in the body).
void fillSong(Project &project, const Song &song)
{
  auto &audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.melSpectrogram.resize(kFrames);
  audio.f0.assign(kFrames, 0.0f);
  audio.voicedMask.assign(kFrames, false);
  audio.breathSibilance.assign(kFrames, breathsibilance::None);
  audio.warpMap.setLength(static_cast<double>(kFrames));
  audio.waveform.setSize(1, kFrames * HOP_SIZE);
  audio.waveform.clear();
  auto *samples = audio.waveform.getWritePointer(0);
  std::mt19937 random(11);
  const auto tone = [&](int start, int length, float midi)
  {
    for (int frame = start; frame < start + length; ++frame)
    {
      audio.f0[static_cast<size_t>(frame)] =
          midiToFreq(midi + 0.4f * std::sin(static_cast<float>(frame) * 0.4f));
      audio.voicedMask[static_cast<size_t>(frame)] = true;
    }
    const int from = start * HOP_SIZE;
    const int to = (start + length) * HOP_SIZE;
    const float hz = midiToFreq(midi);
    const float level = 0.2f + 0.7f * static_cast<float>(random() % 100) / 100.0f;
    for (int s = from; s < to; ++s)
    {
      const float shape = std::sin(3.14159265f * static_cast<float>(s - from) /
                                   static_cast<float>(to - from));
      samples[s] += level * shape *
                    std::sin(6.2831853f * hz * static_cast<float>(s) / static_cast<float>(SAMPLE_RATE));
    }
  };
  int index = 0;
  for (int start = 100; start + 80 < kFrames; start += 60, ++index)
  {
    const float midi = 55.0f + static_cast<float>(random() % 14) +
                       0.01f * static_cast<float>(random() % 50);
    const bool isShort = song.shortNotes && index % 4 == 1;
    const int length = isShort ? 10 : 45;
    Note note(start, start + length, midi);
    if (song.lines)
    {
      if (index % 7 == 2)
        note.setSynthEngine(Note::SynthEngine::RubberBand);
      if (index % 14 == 9)
        note.setPitchOffset(0.3f); // edited: Rubber Band's outline is solid
      note.setSelected(index % 9 == 4);
      note.setLocked(index % 11 == 5);
    }
    project.addNote(note);
    tone(start, length, midi);
    if (index % 6 == 0 && !isShort)
      for (int frame = start + 30; frame < start + 40; ++frame)
        audio.breathSibilance[static_cast<size_t>(frame)] = breathsibilance::Sibilance;
    if (index % 8 == 1 && isShort)
      for (int frame = start + 2; frame < start + 9; ++frame)
        audio.breathSibilance[static_cast<size_t>(frame)] = breathsibilance::Sibilance;
    if (song.overlaps && index % 10 == 3)
    {
      // Another over this one's end, a little higher: their bodies overlap.
      Note over(start + 33, start + 58, midi + 0.6f);
      if (song.lines && index % 20 == 3)
        over.setSelected(true);
      project.addNote(over);
      tone(start + 33, 25, midi + 0.6f);
    }
  }
  audio.rawF0 = audio.f0;
  audio.denseF0 = audio.f0;
  audio.originalWaveform = audio.waveform;
}

struct Fixture
{
  Project project;
  PitchUndoManager history;
  PianoRollComponent roll;

  explicit Fixture(const Song &song = {})
  {
    fillSong(project, song);
    roll.setSize(1400, 700);
    roll.setProject(&project);
    roll.setUndoManager(&history);
    roll.setTrackViewMode(false);
    roll.setEditMode(EditMode::Select);
    roll.centerOnPitchRange(53.0f, 71.0f);
  }
};

struct Counted
{
  int tilesNew = 0, tilesKept = 0, snapshots = 0;
};

// The picture of `area` with the bodies' pictures kept, then filled anew at
// that paint: the same. What the layer did for the first is returned.
Counted sameKeptOrNot(PianoRollComponent &roll, juce::Rectangle<int> area, const char *what)
{
  const auto before = roll.bodyLayerWork();
  const auto kept = roll.createComponentSnapshot(area, true, 2.0f); // a Retina screen's
  const auto after = roll.bodyLayerWork();
  bodylayer::keeping() = false;
  const auto anew = roll.createComponentSnapshot(area, true, 2.0f);
  bodylayer::keeping() = true;
  checkClose(kept, anew, what);
  return {after.tilesNew - before.tilesNew, after.tilesKept - before.tilesKept,
          after.snapshots - before.snapshots};
}

juce::MouseEvent pointerAt(PianoRollComponent &roll, juce::Point<float> position)
{
  const auto now = juce::Time::getCurrentTime();
  return {juce::Desktop::getInstance().getMainMouseSource(), position, juce::ModifierKeys(),
          juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
          &roll, &roll, now, position, now, 0, false};
}

void thePictureIsTheOneFilledAnew()
{
  Fixture f;
  auto &roll = f.roll;
  const auto whole = roll.getLocalBounds();
  roll.zoomToFullLength();
  roll.setPixelsPerSemitone(24.0f);
  roll.centerOnPitchRange(53.0f, 71.0f);
  const double y0 = roll.getScrollY();
  CHECK(f.project.getNotes().size() > 370);

  // The whole song in view: a picture of it at the first paint, and that
  // picture from then on.
  auto did = sameKeptOrNot(roll, whole, "the whole song, first");
  CHECK(did.snapshots == 1 && did.tilesNew == 0);
  // (the picture filled anew is another paint: what is kept went with it)
  did = sameKeptOrNot(roll, whole, "the whole song, second");
  CHECK(did.snapshots == 1);
  // Kept from paint to paint when nothing is in between.
  const auto before = roll.bodyLayerWork();
  for (int i = 0; i < 3; ++i)
    (void)roll.createComponentSnapshot(whole, true, 2.0f);
  CHECK(roll.bodyLayerWork().snapshots == before.snapshots + 1 &&
        roll.bodyLayerWork().tilesNew == before.tilesNew);

  // Scrolling up and down as the user's wheel: steps of a few points and of
  // less than one.
  const auto scrollsAndRest = [&](const char *where)
  {
    const double x = roll.getScrollX(), y = roll.getScrollY();
    for (const double dy : {4.0, 4.39, 13.0, 23.83, -6.64, -20.0, 0.39, 9.77, 40.0, -55.0, 300.0, -300.0})
    {
      roll.setScrollY(y + dy);
      (void)sameKeptOrNot(roll, whole, where);
    }
    roll.setScrollY(y);
    for (const double dx : {3.0, 10.39, 100.0, 40.0, 700.0, -30.0})
    {
      roll.setScrollX(x + dx);
      (void)sameKeptOrNot(roll, whole, where);
    }
    roll.setScrollX(x);
    (void)sameKeptOrNot(roll, whole, where);
  };
  scrollsAndRest("the whole song, scrolled");
  // Scrolling alone, nothing in between: no picture of the view again, a
  // tile only where the view reaches past what is kept.
  {
    (void)roll.createComponentSnapshot(whole, true, 2.0f);
    const auto start = roll.bodyLayerWork();
    int paints = 0;
    for (double dy = 0.0; dy <= 120.0; dy += 3.0, ++paints)
    {
      roll.setScrollY(y0 + dy);
      (void)roll.createComponentSnapshot(whole, true, 2.0f);
    }
    for (double dy = 120.0; dy >= 0.0; dy -= 3.0, ++paints)
    {
      roll.setScrollY(y0 + dy);
      (void)roll.createComponentSnapshot(whole, true, 2.0f);
    }
    const auto end = roll.bodyLayerWork();
    std::printf("scrolling the whole song 120 points down and back, %d paints: %d tiles filled, %d pictures of the view\n",
                paints, end.tilesNew - start.tilesNew, end.snapshots - start.snapshots);
    CHECK(end.snapshots == start.snapshots);
    CHECK(end.tilesNew - start.tilesNew <= 12); // two rows of tiles at most
  }
  roll.setScrollY(y0);

  // Other colours, another reference pitch, the noise parts' hatch off and on.
  roll.setNoteColouring(NoteRenderer::Colouring::track, juce::Colour(0xff35c2a1u));
  (void)sameKeptOrNot(roll, whole, "the track's colour");
  roll.setNoteColouring(NoteRenderer::Colouring::accuracy, {});
  (void)sameKeptOrNot(roll, whole, "the accuracy colours back");
  roll.setPitchReferenceHz(446);
  (void)sameKeptOrNot(roll, whole, "another reference pitch");
  roll.setPitchReferenceHz(440);
  roll.setNoiseVisibility(false);
  (void)sameKeptOrNot(roll, whole, "sibilants not shown");
  roll.setNoiseVisibility(true);
  (void)sameKeptOrNot(roll, whole, "sibilants shown");

  // Close in: bodies come and go at the view's sides.
  roll.setPixelsPerSecond(100.0f);
  roll.setScrollX(1000.0);
  (void)sameKeptOrNot(roll, whole, "close in");
  scrollsAndRest("close in, scrolled");

  // A note hovered (its body is drawn again over its shadow), another
  // selected, one edited (retuned, moved in time, its level changed, its
  // lock), an audition running over one.
  const auto centres = roll.noteCentresInView();
  CHECK(centres.size() >= 4);
  roll.mouseMove(pointerAt(roll, centres[1]));
  CHECK(roll.getHoveredNote() != nullptr);
  did = sameKeptOrNot(roll, whole, "a note hovered");
  roll.mouseMove(pointerAt(roll, centres[2]));
  (void)sameKeptOrNot(roll, whole, "another hovered");
  roll.mouseExit(pointerAt(roll, {0.0f, 0.0f}));
  (void)sameKeptOrNot(roll, whole, "none hovered");
  auto &songNotes = f.project.getNotes();
  Note *inView = nullptr;
  for (auto &note : songNotes)
    if (framesToSeconds(note.getStartFrame()) * 100.0 > 1000.0 + 300.0 && note.getDurationFrames() > 40)
    {
      inView = &note;
      break;
    }
  CHECK(inView != nullptr);
  // The pictures kept at this place, then one note changed at a time: only
  // the tiles it touches are filled.
  (void)roll.createComponentSnapshot(whole, true, 2.0f);
  const auto oneNote = [&](const char *what, int atMost)
  {
    const auto start = roll.bodyLayerWork();
    (void)roll.createComponentSnapshot(whole, true, 2.0f);
    const auto end = roll.bodyLayerWork();
    if (end.snapshots != start.snapshots || end.tilesNew - start.tilesNew > atMost)
      std::printf("%s: %d tiles, %d pictures of the view\n", what, end.tilesNew - start.tilesNew,
                  end.snapshots - start.snapshots);
    CHECK(end.snapshots == start.snapshots && end.tilesNew - start.tilesNew <= atMost);
    (void)sameKeptOrNot(roll, whole, what);
    (void)roll.createComponentSnapshot(whole, true, 2.0f); // kept again
    return end.tilesNew - start.tilesNew;
  };
  inView->setSelected(true);
  CHECK(oneNote("a note selected", 0) == 0); // a line, not a body
  const float midi = inView->getMidiNote();
  inView->setMidiNote(midi + 0.3f);
  CHECK(oneNote("a note retuned", 6) >= 1);
  inView->setPitchOffset(0.4f);
  CHECK(oneNote("a note's pitch offset", 6) >= 1);
  inView->setLocked(true);
  CHECK(oneNote("a note locked", 6) >= 1); // grey
  inView->setLocked(false);
  inView->setPitchOffset(0.0f);
  inView->setMidiNote(midi);
  inView->setSelected(false);
  (void)oneNote("the note as it was", 6);
  // The recording under a note rewritten in place (an edit rendered).
  {
    auto *samples = f.project.getAudioData().waveform.getWritePointer(0);
    const int from = inView->getStartFrame() * HOP_SIZE, to = inView->getEndFrame() * HOP_SIZE;
    for (int s = from; s < to; ++s)
      samples[s] *= 0.5f;
    CHECK(oneNote("the recording under a note halved", 6) >= 1);
    for (int s = from; s < to; ++s)
      samples[s] *= 2.0f;
    (void)oneNote("the recording as it was", 6);
  }
  // Its noise parts found (the analysis coming in).
  {
    auto &labels = f.project.getAudioData().breathSibilance;
    const auto saved = labels;
    for (int frame = inView->getStartFrame() + 5; frame < inView->getStartFrame() + 15; ++frame)
      labels[static_cast<size_t>(frame)] = breathsibilance::Sibilance;
    CHECK(oneNote("a sibilant found in a note", 6) >= 1);
    labels = saved;
    (void)oneNote("the labels as they were", 6);
  }
  // An audition over it: its body is drawn with the lines, more of it at
  // every paint; the tiles lose it once, and take it back at the end.
  roll.setPreviewPlaybackState(true, inView->getStartFrame(), inView->getEndFrame());
  roll.setPreviewPlaybackPosition(framesToSeconds(inView->getStartFrame()) + 0.1);
  CHECK(oneNote("an audition begun", 6) >= 1);
  roll.setPreviewPlaybackPosition(framesToSeconds(inView->getStartFrame()) + 0.2);
  CHECK(oneNote("the audition on", 0) == 0);
  roll.setPreviewPlaybackState(false, 0, 0);
  CHECK(oneNote("the audition over", 6) >= 1);

  // A playhead's strip is that part of the whole picture, the bodies drawn
  // one by one (as before the layer) or kept. (2026-12-03: the hatch of a sibilant was placed by
  // the bounds of what the clip left of the body's shape - a strip's hatch
  // did not meet the rest of a body taller outside the strip.)
  for (const bool layered : {false, true})
  {
    bodylayer::enabled() = layered;
    const auto all = roll.createComponentSnapshot(whole, true, 2.0f);
    for (int x = 300; x < 1200; x += 37)
    {
      const juce::Rectangle<int> strip(x, 0, 5, roll.getHeight());
      checkClose(roll.createComponentSnapshot(strip, true, 2.0f),
                 all.getClippedImage(strip * 2),
                 layered ? "a strip of the whole" : "a strip of the whole, body by body");
    }
  }
  bodylayer::enabled() = true;
  // The strip moving on at every paint: kept or filled anew, the same.
  for (int x = 300; x < 1200; x += 37)
    (void)sameKeptOrNot(roll, {x, 0, 5, roll.getHeight()}, "a strip");
  (void)sameKeptOrNot(roll, whole, "after the strips");

  // Zooming, sideways and then up and down, a step a paint; then at rest.
  for (const float pps : {104.0f, 109.0f, 117.0f, 131.0f})
  {
    roll.setPixelsPerSecond(pps);
    (void)sameKeptOrNot(roll, whole, "zooming sideways");
  }
  for (const float ppst : {25.0f, 27.0f, 30.0f})
  {
    roll.setPixelsPerSemitone(ppst);
    (void)sameKeptOrNot(roll, whole, "zooming up and down");
  }
  scrollsAndRest("after the zoom");
  // A zoom's steps with nothing in between: a picture of the view a step,
  // no tiles; then none while it rests.
  {
    (void)roll.createComponentSnapshot(whole, true, 2.0f);
    const auto start = roll.bodyLayerWork();
    for (const float pps : {135.0f, 140.0f, 146.0f, 151.0f, 157.0f})
    {
      roll.setPixelsPerSecond(pps);
      (void)roll.createComponentSnapshot(whole, true, 2.0f);
    }
    const auto zoomed = roll.bodyLayerWork();
    CHECK(zoomed.snapshots == start.snapshots + 5 && zoomed.tilesNew == start.tilesNew);
    for (int i = 0; i < 3; ++i)
      (void)roll.createComponentSnapshot(whole, true, 2.0f);
    CHECK(roll.bodyLayerWork().snapshots == zoomed.snapshots &&
          roll.bodyLayerWork().tilesNew == zoomed.tilesNew);
  }

  // Zoomed far in: a body taller and wider than the view.
  roll.setPixelsPerSecond(1500.0f);
  roll.setPixelsPerSemitone(200.0f);
  roll.setScrollX(framesToSeconds(songNotes[20].getStartFrame()) * 1500.0 - 200.0);
  roll.centerOnPitchRange(songNotes[20].getMidiNote() - 1.0f, songNotes[20].getMidiNote() + 1.0f);
  (void)sameKeptOrNot(roll, whole, "far in");
  scrollsAndRest("far in, scrolled");
}

juce::MouseEvent pressedAt(PianoRollComponent &roll, juce::Point<float> position)
{
  const auto now = juce::Time::getCurrentTime();
  return {juce::Desktop::getInstance().getMainMouseSource(), position,
          juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
          juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
          &roll, &roll, now, position, now, 1, false};
}

// 2026-12-03 (the user, 1.2 s in view, dragging a note's edge a step now and
// then: "拖拉的音符本身 FPS 會掉"; his log: at each step a picture of the
// whole view, 5.4 million pixels, and two or three refreshes missed): a
// note under the pointer's drag is out of the bodies' picture - which then
// stays as it is, step after step - and drawn on its own.
void aDraggedNoteIsNotInThePicture()
{
  Fixture f;
  auto &roll = f.roll;
  const auto whole = roll.getLocalBounds();
  // Far in: the widest note in view is many tiles wide and tall.
  auto &notes = f.project.getNotes();
  roll.setPixelsPerSecond(800.0f);
  roll.setPixelsPerSemitone(120.0f);
  roll.setScrollX(framesToSeconds(notes[20].getStartFrame()) * 800.0 - 300.0);
  roll.centerOnPitchRange(notes[20].getMidiNote() - 2.0f, notes[20].getMidiNote() + 2.0f);
  const auto box = roll.widestNoteBoxInView();
  CHECK(box.getWidth() > 200.0f);
  const float frame = static_cast<float>(HOP_SIZE) / SAMPLE_RATE * 800.0f;

  // What a paint does to the layer, and that its picture is the one filled
  // anew and - but for the order of the lines - the one drawn body by body.
  const auto paintCounted = [&](const char *what)
  {
    const auto start = roll.bodyLayerWork();
    const auto kept = roll.createComponentSnapshot(whole, true, 2.0f);
    const auto end = roll.bodyLayerWork();
    bodylayer::keeping() = false;
    checkClose(kept, roll.createComponentSnapshot(whole, true, 2.0f), what);
    bodylayer::keeping() = true;
    bodylayer::enabled() = false;
    bodylayer::linesLast() = true;
    checkClose(kept, roll.createComponentSnapshot(whole, true, 2.0f), what);
    bodylayer::linesLast() = false;
    bodylayer::enabled() = true;
    (void)roll.createComponentSnapshot(whole, true, 2.0f); // kept again
    return Counted{end.tilesNew - start.tilesNew, end.tilesKept - start.tilesKept,
                   end.snapshots - start.snapshots};
  };
  const auto filled = [](const Counted &did) { return did.tilesNew + did.snapshots; };

  for (const bool apart : {true, false})
  {
    bodylayer::liveNotesApart() = apart;
    (void)paintCounted("far in, at rest");
    CHECK(filled(paintCounted("far in, at rest again")) == 0);

    // Its right edge, in a frame of the recording at a time and back out.
    const juce::Point<float> edge(box.getRight() - 1.0f, box.getCentreY());
    roll.mouseMove(pointerAt(roll, edge));
    roll.mouseDown(pressedAt(roll, edge));
    const auto *resized = &f.project.getNotes()[0];
    int resizeSteps = 0, resizeFilled = 0;
    const int endBefore = [&]
    {
      for (const auto &note : f.project.getNotes())
        if (std::abs(framesToSeconds(note.getEndFrame()) * 800.0f + PianoRollComponent::pianoKeysWidth -
                     static_cast<float>(roll.getScrollX()) - box.getRight()) < 0.5f * frame)
          resized = &note;
      return resized->getEndFrame();
    }();
    // (the press alone takes the note out of the picture, once)
    (void)paintCounted("an edge pressed");
    for (const int in : {1, 2, 3, 4, 3, 2, 1})
    {
      roll.mouseDrag(pressedAt(roll, {edge.x - in * frame, edge.y}));
      const auto did = paintCounted("an edge dragged");
      ++resizeSteps;
      resizeFilled += filled(did);
    }
    // (the edge did move: the note is shorter by a frame)
    int endNow = endBefore;
    for (const auto &note : f.project.getNotes())
      if (note.getStartFrame() == resized->getStartFrame() && !note.isRest())
        endNow = note.getEndFrame();
    CHECK(endNow == endBefore - 1);
    roll.mouseDrag(pressedAt(roll, {box.getRight(), edge.y}));
    roll.mouseUp(pointerAt(roll, {box.getRight(), edge.y}));
    (void)paintCounted("the edge let go");
    CHECK(filled(paintCounted("the edge let go, at rest")) == 0);

    // The note up and down.
    const auto centre = box.getCentre();
    roll.mouseMove(pointerAt(roll, centre));
    roll.mouseDown(pressedAt(roll, centre));
    (void)paintCounted("a note pressed");
    int pitchSteps = 0, pitchFilled = 0;
    for (const float dy : {8.0f, 21.0f, 40.0f, 63.5f, 30.0f, -12.0f, -45.0f})
    {
      roll.mouseDrag(pressedAt(roll, {centre.x, centre.y + dy}));
      const auto did = paintCounted("a note dragged up and down");
      ++pitchSteps;
      pitchFilled += filled(did);
    }
    roll.mouseDrag(pressedAt(roll, centre));
    roll.mouseUp(pointerAt(roll, centre));
    (void)paintCounted("the note let go");
    CHECK(filled(paintCounted("the note let go, at rest")) == 0);

    // Several selected, dragged together by one of them.
    int togetherSteps = 0, togetherFilled = 0;
    {
      // (the one under the pointer and its neighbours, in view or just out)
      std::vector<Note *> chosen;
      for (auto &note : f.project.getNotes())
      {
        const juce::Point<float> at(
            framesToSeconds(note.getStartFrame() + note.getDurationFrames() / 2) * 800.0f +
                PianoRollComponent::pianoKeysWidth - static_cast<float>(roll.getScrollX()),
            centre.y);
        if (!note.isRest() && at.x > -1500.0f && at.x < static_cast<float>(roll.getWidth()) + 1500.0f)
          chosen.push_back(&note);
      }
      CHECK(chosen.size() >= 3);
      for (auto *note : chosen)
        note->setSelected(true);
      const float other = chosen.back()->getMidiNote() + chosen.back()->getPitchOffset();
      roll.mouseMove(pointerAt(roll, centre));
      roll.mouseDown(pressedAt(roll, centre));
      (void)paintCounted("several pressed");
      for (const float dy : {10.0f, 35.0f, 61.0f, 20.0f})
      {
        roll.mouseDrag(pressedAt(roll, {centre.x, centre.y + dy}));
        const auto did = paintCounted("several dragged up and down");
        ++togetherSteps;
        togetherFilled += filled(did);
      }
      // (they do move together)
      CHECK(!near(chosen.back()->getMidiNote() + chosen.back()->getPitchOffset(), other, 0.01));
      roll.mouseDrag(pressedAt(roll, centre));
      roll.mouseUp(pointerAt(roll, centre));
      for (auto &note : f.project.getNotes())
        note.setSelected(false);
      (void)paintCounted("several let go");
      CHECK(filled(paintCounted("several let go, at rest")) == 0);
    }

    std::printf("a note dragged, %s the picture: its edge %d steps, %d tiles or pictures filled; up and down %d steps, %d; several together %d steps, %d\n",
                apart ? "out of" : "in", resizeSteps, resizeFilled, pitchSteps, pitchFilled,
                togetherSteps, togetherFilled);
    if (apart)
    {
      // Nothing of the picture is filled while the note is dragged.
      CHECK(resizeFilled == 0);
      CHECK(pitchFilled == 0);
      CHECK(togetherFilled == 0);
    }
    else
    {
      // (as it was: something at every step)
      CHECK(resizeFilled >= resizeSteps);
      CHECK(pitchFilled >= pitchSteps);
      CHECK(togetherFilled >= togetherSteps);
    }
  }
  bodylayer::liveNotesApart() = true;
}

void save(const juce::Image &image, const juce::String &name)
{
  const auto folder = juce::SystemStats::getEnvironmentVariable("BODY_LAYER_SHOTS", {});
  if (folder.isEmpty())
    return;
  const juce::File file = juce::File(folder).getChildFile(name + ".png");
  file.deleteFile();
  juce::FileOutputStream stream(file);
  if (stream.openedOk())
    juce::PNGImageFormat().writeImageToStream(image, stream);
}

// The picture with the bodies as one picture against the one drawn body by
// body as before, in two steps: `before` (each body, then its lines, note
// after note), `linesLast` (the bodies as before, the lines after them all)
// and `after` (the bodies from their picture, the lines after). What differs
// between the first two is the order's doing; between the last two, the
// picture's.
struct Difference
{
  int pixels = 0, most = 0, overOne = 0;
};

Difference between(const juce::Image &a, const juce::Image &b)
{
  Difference d;
  for (int y = 0; y < a.getHeight(); ++y)
    for (int x = 0; x < a.getWidth(); ++x)
    {
      const auto pa = a.getPixelAt(x, y), pb = b.getPixelAt(x, y);
      if (pa == pb)
        continue;
      const int by = std::max({std::abs(pa.getRed() - pb.getRed()), std::abs(pa.getGreen() - pb.getGreen()),
                               std::abs(pa.getBlue() - pb.getBlue())});
      ++d.pixels;
      d.most = std::max(d.most, by);
      d.overOne += by > 1 ? 1 : 0;
    }
  return d;
}

struct Differences
{
  Difference order, picture;
};

Differences againstBefore(PianoRollComponent &roll, const juce::String &name)
{
  const auto area = roll.getLocalBounds();
  const auto after = roll.createComponentSnapshot(area, true, 2.0f);
  bodylayer::enabled() = false;
  (void)roll.createComponentSnapshot(area, true, 2.0f); // the bodies' own images: kept from the second paint
  const auto before = roll.createComponentSnapshot(area, true, 2.0f);
  bodylayer::linesLast() = true;
  const auto linesLast = roll.createComponentSnapshot(area, true, 2.0f);
  bodylayer::linesLast() = false;
  bodylayer::enabled() = true;
  save(before, name + "_before");
  save(linesLast, name + "_lines_last");
  save(after, name + "_after");
  const Differences d{between(before, linesLast), between(linesLast, after)};
  std::printf("%s: the lines after all the bodies, %d pixels differ (%d by more than 1 level, %d at most); "
              "then the bodies from their picture, %d pixels differ (%d by more than 1 level, %d at most)\n",
              name.toRawUTF8(), d.order.pixels, d.order.overOne, d.order.most,
              d.picture.pixels, d.picture.overOne, d.picture.most);
  return d;
}

void whatDiffersFromBodyByBody()
{
  // Wide notes alone, none starting over another: the bodies are filled by
  // the same renderer as each body's own image was, and the lines are the
  // same calls - the picture differs only where a line lies over a
  // neighbour's body (with the whole song in view a note's box reaches a
  // point past it, over the next note's edge).
  {
    Song song;
    song.shortNotes = false;
    song.overlaps = false;
    Fixture f(song);
    auto &roll = f.roll;
    roll.zoomToFullLength();
    roll.setPixelsPerSemitone(24.0f);
    roll.centerOnPitchRange(53.0f, 71.0f);
    auto d = againstBefore(roll, "wide_whole");
    CHECK(d.picture.overOne == 0 && d.order.pixels > 0);
    roll.setPixelsPerSecond(100.0f);
    roll.setScrollX(1000.0);
    d = againstBefore(roll, "wide_close");
    CHECK(d.picture.overOne == 0 && d.order.pixels == 0);
    roll.setPixelsPerSecond(1500.0f);
    roll.setPixelsPerSemitone(200.0f);
    roll.setScrollX(framesToSeconds(f.project.getNotes()[20].getStartFrame()) * 1500.0 - 200.0);
    roll.centerOnPitchRange(f.project.getNotes()[20].getMidiNote() - 1.0f,
                            f.project.getNotes()[20].getMidiNote() + 1.0f);
    d = againstBefore(roll, "wide_far_in");
    CHECK(d.picture.overOne == 0 && d.order.pixels == 0);
    // An audition running over a note: its body pale, filled from its left
    // as far as it has played - as body by body.
    roll.setPixelsPerSecond(100.0f);
    roll.setPixelsPerSemitone(24.0f);
    roll.centerOnPitchRange(53.0f, 71.0f);
    roll.setScrollX(1000.0);
    const Note *heard = nullptr;
    for (const auto &n : f.project.getNotes())
      if (!n.isRest() && framesToSeconds(n.getStartFrame()) * 100.0 > 1300.0 && heard == nullptr)
        heard = &n;
    CHECK(heard != nullptr);
    if (heard != nullptr)
    {
      const double from = framesToSeconds(heard->getStartFrame());
      const double length = framesToSeconds(heard->getEndFrame()) - from;
      roll.setPreviewPlaybackState(true, heard->getStartFrame(), heard->getEndFrame());
      roll.setPreviewPlaybackPosition(from + length * 0.25);
      const auto early = roll.createComponentSnapshot(roll.getLocalBounds(), true, 2.0f);
      d = againstBefore(roll, "audition_quarter");
      CHECK(d.picture.overOne == 0 && d.order.pixels == 0);
      roll.setPreviewPlaybackPosition(from + length * 0.75);
      const auto late = roll.createComponentSnapshot(roll.getLocalBounds(), true, 2.0f);
      d = againstBefore(roll, "audition_three_quarters");
      CHECK(d.picture.overOne == 0 && d.order.pixels == 0);
      // Further on, more of it is filled.
      const auto moved = between(early, late);
      std::printf("audition: a quarter in against three quarters, %d pixels differ\n", moved.pixels);
      CHECK(moved.pixels > 200);
      roll.setPreviewPlaybackState(false, 0, 0);
    }
  }
  // Narrow notes (with the whole song in view, every fourth is a rounded
  // rectangle 4 points wide), which the system's renderer fills.
  {
    Song song;
    song.overlaps = false;
    Fixture f(song);
    auto &roll = f.roll;
    roll.zoomToFullLength();
    roll.setPixelsPerSemitone(24.0f);
    roll.centerOnPitchRange(53.0f, 71.0f);
    // Filled as the window was: the same picture.
    const auto narrow = againstBefore(roll, "narrow_whole");
    CHECK(narrow.picture.overOne == 0);
    // By JUCE's own renderer: their edges and hatch are antialiased a
    // little differently.
    bodylayer::filledBySystem() = false;
    const auto software = againstBefore(roll, "narrow_whole_software");
    bodylayer::filledBySystem() = true;
    CHECK(software.picture.overOne > 0);
    // Close in they are wide: the same picture again.
    roll.setPixelsPerSecond(100.0f);
    roll.setScrollX(1000.0);
    CHECK(againstBefore(roll, "narrow_close").picture.overOne == 0);
  }
  // A note over another's end: the earlier one's lines are over the later
  // one's body now.
  {
    Song song;
    song.shortNotes = false;
    Fixture f(song);
    auto &roll = f.roll;
    roll.setPixelsPerSecond(100.0f);
    roll.setPixelsPerSemitone(24.0f);
    roll.centerOnPitchRange(53.0f, 71.0f);
    roll.setScrollX(1000.0);
    const auto over = againstBefore(roll, "overlap_close");
    CHECK(over.order.pixels > 0 && over.picture.overOne == 0);
  }
}

// Not slower on the main thread for it: a paint of the whole song at rest
// and scrolling, the bodies kept against drawn one by one. (Into an image
// of JUCE's own kind, so the time is the main thread's alone.)
void thePaintIsNoSlower()
{
  Fixture f;
  auto &roll = f.roll;
  roll.zoomToFullLength();
  roll.setPixelsPerSemitone(24.0f);
  roll.centerOnPitchRange(53.0f, 71.0f);
  const double y0 = roll.getScrollY();
  const auto whole = roll.getLocalBounds();
  const auto time = [&](bool layer)
  {
    bodylayer::enabled() = layer;
    for (int i = 0; i < 3; ++i)
      (void)roll.createComponentSnapshot(whole, true, 2.0f, juce::SoftwareImageType());
    const auto began = std::chrono::steady_clock::now();
    for (int i = 0; i < 24; ++i)
    {
      roll.setScrollY(y0 + 3.0 * (i % 12));
      (void)roll.createComponentSnapshot(whole, true, 2.0f, juce::SoftwareImageType());
    }
    bodylayer::enabled() = true;
    roll.setScrollY(y0);
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count() / 24.0;
  };
  const double without = time(false);
  const double with = time(true);
  const double withoutAgain = time(false);
  const double withAgain = time(true);
  std::printf("a paint of the whole song, scrolling: %.2f / %.2f ms with the bodies' picture, %.2f / %.2f ms body by body\n",
              with, withAgain, without, withoutAgain);
  CHECK(std::min(with, withAgain) < 1.1 * std::max(without, withoutAgain) + 0.3);
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  CoordinateMapper::setMinPixelsPerSecond(1.0f); // the standalone's
  CHECK(bodylayer::enabled() && bodylayer::filledBySystem());
  theDigestTellsOneDrawingFromAnother();
  // The pictures filled as the window was (the App), then by JUCE's own
  // renderer.
  for (const bool system : {true, false})
  {
    bodylayer::filledBySystem() = system;
    const char *how = system ? "filled as the window was" : "filled by JUCE's renderer";
    comparisons = totalByOne = totalBySmall = 0;
    theLayerKeepsWhatIsTheSame();
    theLayerLetsGoOfWhatItDoesNotShow();
    std::printf("boxes, %s: %d pictures compared; in all %d pixels a level apart, %d by 2 to %d levels, none more\n",
                how, comparisons, totalByOne, totalBySmall, kSmall);
    comparisons = totalByOne = totalBySmall = 0;
    thePictureIsTheOneFilledAnew();
    std::printf("the roll, %s: %d pictures compared with the bodies filled anew; in all %d pixels a level apart, %d by 2 to %d levels, none more\n",
                how, comparisons, totalByOne, totalBySmall, kSmall);
  }
  bodylayer::filledBySystem() = true;
  aDraggedNoteIsNotInThePicture();
  whatDiffersFromBodyByBody();
  thePaintIsNoSlower();
  CoordinateMapper::setMinPixelsPerSecond(MIN_PIXELS_PER_SECOND);
  std::printf("BodyLayerTests: all passed\n");
  return 0;
}
