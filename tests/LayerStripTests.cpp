// 2026-12-03 (the user's frame-rate test: with four leads and the whole song
// in view, scrolling up and down ran at 45 frames a second, 15.7 ms on the
// main thread a repaint): the other leads' faint notes, and in the plug-in's
// Track mode the edits of the regions not being edited, are cached images
// drawn over an area around the view (LayerStrip.h), and a scroll inside it
// only places them elsewhere. The picture is the one drawn as before, when
// the image held the view alone and was drawn again at every scroll
// position; and the fry the notes keep is searched once for each lead.
// Later the same day (the App's test, after strips: each time the view left
// the area, the whole area was drawn in one repaint, 24 to 26 ms): the other
// leads' layer is drawn a part at a time, what the view needs next, and the
// picture made of the parts is the one drawn in one go.
// Later still (the user, scrolling by hand: stalls the test did not have):
// the frame monitor is told what the layer did in each paint.
// The real PianoRollComponent on a 4-minute song.
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/UI/PianoRoll/FrameMonitor.h"
#include "../Source/UI/PianoRoll/LayerStrip.h"
#include "../Source/UI/PianoRoll/NoteRenderer.h"
#include "../Source/UI/PianoRoll/PaintCulling.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/FryDetector.h"
#include "../Source/Utils/UI/Theme.h"
#include "TestAssert.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <random>
#include <vector>

namespace
{
constexpr int kFrames = 20685; // 240 s

// A note every `every` frames from `first`, each a tone swelling and fading
// with a wavering pitch line, around `lowest` + 0..11.
void fillSong(Project &project, unsigned seed, int first, int every, float lowest)
{
  auto &audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.melSpectrogram.resize(kFrames);
  audio.f0.assign(kFrames, 0.0f);
  audio.voicedMask.assign(kFrames, false);
  audio.warpMap.setLength(static_cast<double>(kFrames));
  audio.waveform.setSize(1, kFrames * HOP_SIZE);
  audio.waveform.clear();
  auto *samples = audio.waveform.getWritePointer(0);
  std::mt19937 random(seed);
  for (int start = first; start + 45 < kFrames; start += every)
  {
    const float midi = lowest + static_cast<float>(random() % 12);
    project.addNote(Note(start, start + 45, midi));
    for (int frame = start; frame < start + 45; ++frame)
    {
      audio.f0[static_cast<size_t>(frame)] =
          midiToFreq(midi + 0.4f * std::sin(static_cast<float>(frame) * 0.4f));
      audio.voicedMask[static_cast<size_t>(frame)] = true;
    }
    const int from = start * HOP_SIZE;
    const int to = (start + 45) * HOP_SIZE;
    const float hz = midiToFreq(midi);
    const float level = 0.2f + 0.7f * static_cast<float>(random() % 100) / 100.0f;
    for (int s = from; s < to; ++s)
    {
      const float shape = std::sin(3.14159265f * static_cast<float>(s - from) /
                                   static_cast<float>(to - from));
      samples[s] = level * shape *
                   std::sin(6.2831853f * hz * static_cast<float>(s) / static_cast<float>(SAMPLE_RATE));
    }
  }
  audio.rawF0 = audio.f0;
  audio.denseF0 = audio.f0;
  audio.originalWaveform = audio.waveform;
}

juce::Image shot(PianoRollComponent &roll)
{
  return roll.createComponentSnapshot(roll.getLocalBounds(), true, 2.0f); // a Retina screen's
}

// Pixels that differ, and the leftmost and rightmost column they are in.
struct Difference
{
  int pixels = 0;
  int left = 1 << 30, right = -1;
  int most = 0; // the largest difference of a colour channel
  int top = 1 << 30, bottom = -1;
  int x0 = -1, y0 = -1;
};

Difference compare(const juce::Image &a, const juce::Image &b)
{
  Difference d;
  CHECK(a.getWidth() == b.getWidth() && a.getHeight() == b.getHeight());
  for (int y = 0; y < a.getHeight(); ++y)
    for (int x = 0; x < a.getWidth(); ++x)
      if (a.getPixelAt(x, y) != b.getPixelAt(x, y))
      {
        const auto p = a.getPixelAt(x, y), q = b.getPixelAt(x, y);
        d.most = std::max({d.most, std::abs(p.getRed() - q.getRed()),
                           std::abs(p.getGreen() - q.getGreen()),
                           std::abs(p.getBlue() - q.getBlue())});
        if (d.pixels == 0) { d.x0 = x; d.y0 = y; }
        ++d.pixels;
        d.left = std::min(d.left, x);
        d.right = std::max(d.right, x);
        d.top = std::min(d.top, y);
        d.bottom = std::max(d.bottom, y);
      }
  return d;
}

// The picture at the roll's scroll position drawn as before (an image of
// the view alone, drawn for this position), then as now; the layers drawn
// again for each by switching strips off and on.
struct Pair
{
  juce::Image before, now;
};

Pair bothWays(PianoRollComponent &roll)
{
  Pair pair;
  layerstrip::enabled() = false;
  pair.before = shot(roll);
  layerstrip::enabled() = true;
  pair.now = shot(roll);
  return pair;
}

// At whole-pixel scroll positions the two are the same picture inside the
// canvas, but for rounding: a colour a level apart (of 255) here and there,
// where a note crossing the canvas's edge was drawn into a smaller image
// than now. Its edge alone differs more: before, the image ended at the
// edge, and drawn at 2x its outermost pixels were blended with the nothing
// past it - and a faint note ending just left of the view was left out,
// without the outline that reaches in. Now the image goes on past the edge.
struct EdgeOnly
{
  int pixels = 0, most = 0;      // on the edge
  int inside = 0, insideMost = 0; // inside it
};

void sameAtWholePixels(PianoRollComponent &roll, EdgeOnly &edge)
{
  const auto pair = bothWays(roll);
  if (juce::SystemStats::getEnvironmentVariable("LAYERSTRIP_DUMP", {}).isNotEmpty())
  {
    const juce::File folder(juce::SystemStats::getEnvironmentVariable("LAYERSTRIP_DUMP", {}));
    for (const auto &[name, image] : {std::pair{juce::String("before"), pair.before},
                                      std::pair{juce::String("now"), pair.now}})
    {
      juce::FileOutputStream out(folder.getChildFile(name + ".png"));
      out.setPosition(0);
      out.truncate();
      juce::PNGImageFormat().writeImageToStream(image, out);
    }
  }
  // The canvas at 2x, and inside it, four pixels (two points) from its edges.
  const juce::Rectangle<int> canvas(
      2 * PianoRollComponent::pianoKeysWidth, 2 * PianoRollComponent::headerHeight,
      2 * (roll.getWidth() - PianoRollComponent::pianoKeysWidth - APP_SCROLLBAR_THICKNESS),
      2 * (roll.getHeight() - PianoRollComponent::headerHeight - APP_SCROLLBAR_THICKNESS));
  const auto inside = canvas.reduced(4);
  for (int y = 0; y < pair.now.getHeight(); ++y)
    for (int x = 0; x < pair.now.getWidth(); ++x)
    {
      const auto p = pair.before.getPixelAt(x, y), q = pair.now.getPixelAt(x, y);
      if (p == q)
        continue;
      const int by = std::max({std::abs(p.getRed() - q.getRed()),
                               std::abs(p.getGreen() - q.getGreen()),
                               std::abs(p.getBlue() - q.getBlue()),
                               std::abs(p.getAlpha() - q.getAlpha())});
      if (inside.contains(x, y) || !canvas.contains(x, y))
      {
        ++edge.inside;
        edge.insideMost = std::max(edge.insideMost, by);
        continue;
      }
      ++edge.pixels;
      edge.most = std::max(edge.most, by);
    }
  if (edge.insideMost > 1)
    std::printf("  scroll (%.1f, %.1f): inside the canvas a colour %d levels apart\n",
                roll.getScrollX(), roll.getScrollY(), edge.insideMost);
  CHECK(edge.insideMost <= 1);
}

struct Leads
{
  std::vector<std::unique_ptr<Project>> projects;
  MainViewRegionPreviewList previews;
};

// Three other leads, pinned as the standalone shows them.
Leads otherLeads()
{
  Leads leads;
  auto list = std::make_shared<std::vector<MainViewRegionPreview>>();
  const juce::Colour colours[] = {juce::Colours::orange, juce::Colours::cyan,
                                  juce::Colours::magenta};
  for (int i = 0; i < 3; ++i)
  {
    auto project = std::make_unique<Project>();
    fillSong(*project, 11u + static_cast<unsigned>(i), 120 + 17 * i, 70 + 9 * i,
             50.0f + 6.0f * static_cast<float>(i));
    // A third of the first lead's notes on R3 and not edited: outlined in
    // dashes, which start where the outline does.
    if (i == 0)
      for (size_t n = 0; n < project->getNotes().size(); n += 3)
        project->getNotes()[n].setSynthEngine(Note::SynthEngine::RubberBand);
    MainViewRegionPreview preview;
    preview.key = juce::String(i);
    preview.pinned = true;
    preview.hasContent = true;
    preview.startSeconds = 0.0;
    preview.endSeconds = project->getAudioData().getDuration();
    preview.outlineColour = colours[i];
    preview.project = std::shared_ptr<Project>(project.get(), [](Project *) {});
    list->push_back(std::move(preview));
    leads.projects.push_back(std::move(project));
  }
  leads.previews = list;
  return leads;
}

double medianMs(std::vector<double> ms)
{
  std::sort(ms.begin(), ms.end());
  return ms.empty() ? 0.0 : ms[ms.size() / 2];
}

void theOtherLeadsScroll()
{
  Project project;
  fillSong(project, 3u, 100, 60, 57.0f);
  PitchUndoManager history;
  PianoRollComponent roll;
  roll.setSize(1400, 700);
  CoordinateMapper::setMinPixelsPerSecond(1.0f); // the standalone's
  roll.setProject(&project);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(false);
  roll.setEditMode(EditMode::Select);
  auto leads = otherLeads();
  roll.setPinnedPreviewsOutsideTrackView(true);
  roll.setRegionPreviews(leads.previews);
  roll.centerOnPitchRange(50.0f, 75.0f);
  roll.zoomToFullLength();
  CHECK(roll.getPixelsPerSecond() < 6.0f); // every note in view
  {
    // The faint notes are there: the picture without them differs.
    const auto with = shot(roll);
    roll.setRegionPreviews(nullptr);
    const auto without = shot(roll);
    roll.setRegionPreviews(leads.previews);
    const int faint = compare(with, without).pixels;
    std::printf("the faint notes cover %d pixels\n", faint);
    CHECK(faint > 20000);
  }

  // 1. The whole song in view, scrolled up and down a whole pixel at a time
  //    and by steps across the rows: the same picture as before.
  EdgeOnly edge;
  // Centring leaves it between pixels.
  const double top = std::floor(roll.getScrollY());
  for (const double y : {top, top + 1.0, top + 2.0, top + 37.0, top + 120.0, top + 351.0,
                         top + 352.0, top - 80.0, 0.0, 15.0})
  {
    roll.setScrollY(y);
    sameAtWholePixels(roll, edge);
  }

  // 2. Nearer in, scrolled across and up and down: the same, notes coming
  //    in at the left edge included.
  roll.setPixelsPerSecond(120.0f);
  roll.setScrollY(top);
  for (const double x : {3000.0, 3001.0, 3137.0, 3700.0, 4420.0, 2210.0, 9000.0})
  {
    roll.setScrollX(x);
    sameAtWholePixels(roll, edge);
    roll.setScrollY(roll.getScrollY() + 23.0);
    sameAtWholePixels(roll, edge);
  }
  std::printf("the other leads at whole pixels: inside the canvas %d pixels a "
              "level apart; on its edge %d pixels differ, by up to %d levels\n",
              edge.inside, edge.pixels, edge.most);

  // 3. Scrolling as the wheel does, by fractions of a pixel: drawn as now,
  //    the faint notes sit on the whole pixels the active lead's notes are
  //    placed on; before, they were drawn at the fraction and placed on the
  //    whole pixel below, up to a point off. Counted, not compared.
  {
    roll.setScrollX(3000.0);
    roll.setScrollY(top + 0.5);
    const auto pair = bothWays(roll);
    std::printf("at half a pixel down: %d of %d pixels differ\n",
                compare(pair.before, pair.now).pixels,
                pair.now.getWidth() * pair.now.getHeight());
  }

  // 4. A scroll drawn the way the App does it, one repaint after another:
  //    a part of the layer is drawn only when the view comes near its edge
  //    (128 points past the view). Before, all of it for every step.
  roll.zoomToFullLength();
  roll.setScrollY(top);
  (void)shot(roll); // a layer for this zoom: the view alone
  const int before = roll.getLayerDraws();
  std::vector<double> nowMs, beforeMs;
  int steps = 0;
  for (double y = top; y < top + 300.0; y += 4.0, ++steps)
  {
    roll.setScrollY(y);
    const auto began = std::chrono::steady_clock::now();
    (void)shot(roll);
    nowMs.push_back(std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - began).count());
  }
  const int drawn = roll.getLayerDraws() - before;
  std::printf("a scroll of %d steps drew a part of the faint notes %d times\n", steps,
              drawn);
  CHECK(steps == 75);
  CHECK(drawn >= 2 && drawn <= 4);

  layerstrip::enabled() = false;
  const int offBefore = roll.getLayerDraws();
  for (double y = top; y < top + 300.0; y += 4.0)
  {
    roll.setScrollY(y);
    const auto began = std::chrono::steady_clock::now();
    (void)shot(roll);
    beforeMs.push_back(std::chrono::duration<double, std::milli>(
                           std::chrono::steady_clock::now() - began).count());
  }
  CHECK(roll.getLayerDraws() - offBefore == steps);
  layerstrip::enabled() = true;
  std::printf("a repaint while scrolling: %.2f ms before, %.2f ms now; the slowest "
              "%.2f ms before, %.2f ms now (all of it, at 2x)\n",
              medianMs(beforeMs), medianMs(nowMs),
              *std::max_element(beforeMs.begin(), beforeMs.end()),
              *std::max_element(nowMs.begin(), nowMs.end()));

  // 5. Zooming: drawn again at every step, over the view alone (an area
  //    around it would cost more on every step); the first scroll after it
  //    draws the parts around it, and the next finds them drawn.
  {
    const int start = roll.getLayerDraws();
    for (const float pps : {7.0f, 9.5f, 13.0f, 17.0f})
    {
      roll.setPixelsPerSecond(pps);
      (void)shot(roll);
    }
    CHECK(roll.getLayerDraws() - start == 4);
    roll.setScrollY(roll.getScrollY() + 3.0);
    (void)shot(roll);
    CHECK(roll.getLayerDraws() - start == 5);
    roll.setScrollY(roll.getScrollY() + 3.0);
    (void)shot(roll);
    CHECK(roll.getLayerDraws() - start == 5);
  }

  roll.setRegionPreviews(nullptr);
  CoordinateMapper::setMinPixelsPerSecond(MIN_PIXELS_PER_SECOND);
}

// The plug-in's Track mode: the regions not being edited, the same way.
void theInactiveRegionsScroll()
{
  Project active;
  fillSong(active, 5u, 100, 60, 57.0f);
  Project second, third;
  fillSong(second, 6u, 90, 55, 55.0f);
  fillSong(third, 7u, 110, 65, 60.0f);
  PitchUndoManager history;
  PianoRollComponent roll;
  roll.setSize(1400, 700);
  CoordinateMapper::setMinPixelsPerSecond(1.0f);
  roll.setProject(&active);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(true);
  roll.setEditMode(EditMode::Select);
  auto regions = std::make_shared<std::vector<MainViewRegionPreview>>();
  MainViewRegionPreview first;
  first.key = "a";
  first.active = true;
  first.hasContent = true;
  first.sourceProject = &active;
  first.startSeconds = 0.0;
  first.endSeconds = 80.0;
  regions->push_back(first);
  MainViewRegionPreview later;
  later.key = "b";
  later.hasContent = true;
  later.project = std::shared_ptr<Project>(&second, [](Project *) {});
  later.startSeconds = 80.0;
  later.endSeconds = 160.0;
  later.projectHostOffsetSeconds = 80.0 - 12.345; // a window into its take
  regions->push_back(later);
  MainViewRegionPreview last = later;
  last.key = "c";
  last.project = std::shared_ptr<Project>(&third, [](Project *) {});
  last.startSeconds = 160.0;
  last.endSeconds = 230.0;
  last.projectHostOffsetSeconds = 160.0 - 3.21;
  regions->push_back(last);
  roll.setRegionPreviews(regions);
  roll.centerOnPitchRange(50.0f, 75.0f);
  roll.setPixelsPerSecond(20.0f);
  const double top = std::floor(roll.getScrollY());
  roll.setScrollY(top);

  EdgeOnly edge;
  const int start = roll.getLayerDraws();
  for (const double x : {1500.0, 1501.0, 1612.0, 1999.0, 2400.0, 3300.0})
  {
    roll.setScrollX(x);
    sameAtWholePixels(roll, edge);
    roll.setScrollY(top + 31.0);
    sameAtWholePixels(roll, edge);
    roll.setScrollY(top);
  }
  std::printf("the inactive regions at whole pixels: inside the canvas %d pixels "
              "a level apart; on its edge %d pixels differ, by up to %d levels\n",
              edge.inside, edge.pixels, edge.most);
  CHECK(roll.getLayerDraws() > start);

  // A scroll inside the area places the layer; it is not drawn again.
  roll.setScrollX(2000.0);
  (void)shot(roll);
  const int placed = roll.getLayerDraws();
  for (double x = 2000.0; x < 2200.0; x += 5.0)
  {
    roll.setScrollX(x);
    (void)shot(roll);
  }
  CHECK(roll.getLayerDraws() - placed <= 1);

  roll.setRegionPreviews(nullptr);
  CoordinateMapper::setMinPixelsPerSecond(MIN_PIXELS_PER_SECOND);
}

void setUp(PianoRollComponent &roll, Project &project, PitchUndoManager &history,
           const Leads &leads)
{
  roll.setSize(1400, 700);
  roll.setProject(&project);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(false);
  roll.setEditMode(EditMode::Select);
  roll.setPinnedPreviewsOutsideTrackView(true);
  roll.setRegionPreviews(leads.previews);
}

// The other leads' layer drawn a part at a time as the view scrolls on, the
// image moved along when the view leaves its area: at every place the same
// picture as a layer drawn in one go there (a second roll, its layer new).
void thePartsMeet()
{
  CoordinateMapper::setMinPixelsPerSecond(1.0f);
  Project project;
  fillSong(project, 3u, 100, 60, 57.0f);
  PitchUndoManager history, freshHistory;
  auto leads = otherLeads();
  PianoRollComponent roll, fresh;
  setUp(roll, project, history, leads);
  setUp(fresh, project, freshHistory, leads);

  int compared = 0, differing = 0, most = 0;
  const auto sameAsInOneGo = [&]
  {
    // The recording's waveform behind the notes is a cached strip of its own,
    // drawn where the scroll had taken it: drawn again in both, here.
    fresh.setPixelsPerSecond(roll.getPixelsPerSecond());
    fresh.setScrollX(roll.getScrollX());
    fresh.setScrollY(roll.getScrollY());
    roll.invalidateWaveformCache();
    fresh.invalidateWaveformCache();
    const auto assembled = shot(roll);
    layerstrip::enabled() = false; // its layer drawn again when switched back
    (void)shot(fresh);
    layerstrip::enabled() = true;
    const auto d = compare(assembled, shot(fresh));
    ++compared;
    differing += d.pixels;
    most = std::max(most, d.most);
    if (d.most > 1)
    {
      std::printf("  at (%.1f, %.1f): %d pixels differ, by up to %d levels, in x %d..%d "
                  "y %d..%d\n",
                  roll.getScrollX(), roll.getScrollY(), d.pixels, d.most, d.left, d.right,
                  d.top, d.bottom);
      const auto dump = juce::SystemStats::getEnvironmentVariable("LAYERSTRIP_DUMP", {});
      if (dump.isNotEmpty())
        for (const auto &[name, image] : {std::pair{juce::String("assembled"), assembled},
                                          std::pair{juce::String("inonego"), shot(fresh)}})
        {
          juce::FileOutputStream out(juce::File(dump).getChildFile(name + ".png"));
          out.setPosition(0);
          out.truncate();
          juce::PNGImageFormat().writeImageToStream(image, out);
        }
    }
    CHECK(d.most <= 1);
  };

  // 1. The whole song in view, down the rows and back up, by steps of a few
  //    points (some between pixels), past the area more than once.
  roll.centerOnPitchRange(50.0f, 75.0f);
  roll.zoomToFullLength();
  roll.setScrollY(0.0);
  (void)shot(roll);
  const int start = roll.getLayerDraws();
  double y = 0.0;
  for (int k = 0; k < 120; ++k)
  {
    y += k < 80 ? 7.5 : -11.0;
    roll.setScrollY(y);
    (void)shot(roll);
    if (k % 20 == 19)
      sameAsInOneGo();
  }
  std::printf("down and up the rows: %d repaints drew a part %d times\n", 120,
              roll.getLayerDraws() - start);

  // 2. Nearer in: across, and across and up and down at once.
  roll.setPixelsPerSecond(120.0f);
  roll.setScrollY(std::floor(roll.getScrollY()));
  double x = 3000.0;
  roll.setScrollX(x);
  (void)shot(roll);
  for (int k = 0; k < 150; ++k)
  {
    x += k < 100 ? 13.0 : -9.0;
    roll.setScrollX(x);
    if (k >= 60)
      roll.setScrollY(roll.getScrollY() + (k % 2 == 0 ? 6.0 : -4.0));
    (void)shot(roll);
    if (k % 25 == 24)
      sameAsInOneGo();
  }
  std::printf("the picture made of parts at %d places: %d pixels differ from the one "
              "drawn in one go, by up to %d levels\n",
              compared, differing, most);
  CHECK(compared == 12);

  roll.setRegionPreviews(nullptr);
  fresh.setRegionPreviews(nullptr);
  CoordinateMapper::setMinPixelsPerSecond(MIN_PIXELS_PER_SECOND);
}

// 2026-12-03, for the zoom: the outline pass takes the envelopes the body
// pass worked out (NoteRenderer::keepEnvelopes) and fills nothing (its clip
// is empty), and a band a few rows tall leaves out the notes above and below
// it (PaintCulling.h reachableRows): the same pixels as working each one out.
void theSamePixelsWithLessWork()
{
  Project project;
  fillSong(project, 7u, 100, 60, 57.0f);
  for (size_t n = 0; n < project.getNotes().size(); n += 3)
    project.getNotes()[n].setSynthEngine(Note::SynthEngine::RubberBand);
  CoordinateMapper mapper;
  NoteRenderer renderer;
  renderer.setCoordinateMapper(&mapper);
  renderer.setProject(&project);
  const double top = mapper.midiToY(71.0f);

  struct Pictures
  {
    juce::Image bodies, outlines;
  };
  const auto draw = [&](float pps, double left, juce::Rectangle<int> clip, bool lessWork,
                        bool letGo = true)
  {
    mapper.setPixelsPerSecond(pps);
    mapper.setScrollX(left);
    paintculling::enabled() = lessWork;
    renderer.keepEnvelopes(lessWork);
    Pictures pictures{juce::Image(juce::Image::ARGB, 1400, 700, true),
                      juce::Image(juce::Image::ARGB, 1400, 700, true)};
    for (const bool outline : {false, true})
    {
      juce::Graphics g(outline ? pictures.outlines : pictures.bodies);
      g.reduceClipRegion(clip);
      g.addTransform(juce::AffineTransform::translation(static_cast<float>(-left),
                                                        static_cast<float>(-top)));
      renderer.setFillBodies(!outline);
      renderer.setOutlineColour(outline ? std::optional<juce::Colour>(juce::Colours::orange)
                                        : std::nullopt);
      renderer.draw(g, NoteRenderer::Pass::Body, false, 1400 + 16);
    }
    if (letGo)
      renderer.keepEnvelopes(false);
    paintculling::enabled() = true;
    return pictures;
  };

  int cases = 0, drawn = 0;
  for (const auto &[pps, left] : {std::pair{120.0f, 3000.0}, std::pair{5.0f, 0.0},
                                  std::pair{40.0f, 1234.0}})
    for (const auto &clip : {juce::Rectangle<int>(0, 0, 1400, 700),
                             juce::Rectangle<int>(0, 300, 1400, 40),
                             juce::Rectangle<int>(0, 0, 1400, 6),
                             juce::Rectangle<int>(700, 0, 60, 700)})
    {
      const auto everything = draw(pps, left, clip, false);
      const auto less = draw(pps, left, clip, true);
      const auto b = compare(everything.bodies, less.bodies);
      const auto o = compare(everything.outlines, less.outlines);
      if (b.pixels + o.pixels > 0)
        std::printf("  pps %.0f clip (%d, %d, %d, %d): bodies %d pixels differ, outlines %d\n",
                    pps, clip.getX(), clip.getY(), clip.getWidth(), clip.getHeight(),
                    b.pixels, o.pixels);
      CHECK(b.pixels == 0 && o.pixels == 0);
      ++cases;
      drawn += compare(everything.bodies, juce::Image(juce::Image::ARGB, 1400, 700, true)).pixels;
    }
  std::printf("%d pictures of the bodies and outlines the same with less work (%d pixels "
              "drawn)\n",
              cases, drawn);
  CHECK(cases == 12 && drawn > 50000);

  // Envelopes still kept when the zoom changes (the layer lets them go after
  // each part): those of another zoom are worked out again.
  const juce::Rectangle<int> whole(0, 0, 1400, 700);
  (void)draw(120.0f, 3000.0, whole, true, false);
  const auto after = draw(40.0f, 1234.0, whole, true);
  const auto anew = draw(40.0f, 1234.0, whole, false);
  CHECK(compare(after.bodies, anew.bodies).pixels == 0 &&
        compare(after.outlines, anew.outlines).pixels == 0);
}

// One fry search for each recording, however the repaints take turns.
void eachLeadsFryOnce()
{
  Project a, b;
  fillSong(a, 21u, 100, 60, 57.0f);
  fillSong(b, 22u, 130, 66, 52.0f);
  fry::Caches caches;
  for (int k = 0; k < 10; ++k)
  {
    (void)caches.of(a.getAudioData()).of(a.getAudioData());
    (void)caches.of(b.getAudioData()).of(b.getAudioData());
  }
  CHECK(caches.of(a.getAudioData()).finds() == 1);
  CHECK(caches.of(b.getAudioData()).finds() == 1);
  // Its pitch line changed: searched again.
  a.getAudioData().rawF0[500] += 3.0f;
  (void)caches.of(a.getAudioData()).of(a.getAudioData());
  CHECK(caches.of(a.getAudioData()).finds() == 2);
  // The same as one Cache finds.
  fry::Cache single;
  const auto &alone = single.of(b.getAudioData());
  const auto &kept = caches.of(b.getAudioData()).of(b.getAudioData());
  CHECK(alone.ends == kept.ends && alone.onsets == kept.onsets);

  // Eight are kept, the one used longest ago let go first.
  std::vector<std::unique_ptr<AudioData>> more;
  for (int i = 0; i < 8; ++i)
  {
    more.push_back(std::make_unique<AudioData>());
    more.back()->sampleRate = SAMPLE_RATE;
    more.back()->rawF0.assign(300, 200.0f + static_cast<float>(i));
    (void)caches.of(*more.back()).of(*more.back());
  }
  CHECK(caches.of(*more.front()).finds() == 1);         // still kept
  CHECK(caches.of(a.getAudioData()).finds() == 0);      // let go: a new one
}
} // namespace

// The frame monitor told, paint by paint, what the other leads' layer did
// (FrameStats.h): made the first time, drawn a part at a time as the view
// scrolls on, moved along when the view leaves its area, nothing while the
// view stays.
void theMonitorSeesTheLayersWork()
{
  CoordinateMapper::setMinPixelsPerSecond(1.0f);
  Project project;
  fillSong(project, 3u, 100, 60, 57.0f);
  PitchUndoManager history;
  auto leads = otherLeads();
  PianoRollComponent roll;
  setUp(roll, project, history, leads);
  roll.setPixelsPerSecond(120.0f);
  roll.setScrollX(3000.0);
  roll.centerOnPitchRange(50.0f, 75.0f);
  roll.setFrameMonitorShown(true);
  auto *monitor = roll.getFrameMonitor();
  CHECK(monitor != nullptr);
  const auto paintAfter = [&](double scrollX)
  {
    roll.setScrollX(scrollX);
    monitor->beginStretch("layer");
    (void)shot(roll);
    const auto s = monitor->endStretch();
    CHECK(s.frames == 1);
    std::printf("at %.0f: %d parts, %.0f pixels, moved %d, made %d; the layer %.2f ms\n",
                scrollX, s.layer.parts, s.layer.pixels, s.layer.moved, s.layer.remade,
                s.partMs[static_cast<size_t>(framestats::Part::Pinned)]);
    return s.layer;
  };

  const auto first = paintAfter(3000.0);
  CHECK(first.remade == 1 && first.moved == 0 && first.parts == 1 && first.pixels > 0.0);
  const auto still = paintAfter(3000.0);
  CHECK(still.parts == 0 && still.moved == 0 && still.remade == 0 && still.pixels == 0.0);
  const auto step = paintAfter(3010.0);
  CHECK(step.parts >= 1 && step.moved == 0 && step.remade == 0);
  CHECK(step.pixels > 0.0 && step.pixels < first.pixels);
  const auto away = paintAfter(3010.0 + 2.0 * roll.getWidth());
  CHECK(away.parts >= 1 && away.moved == 1 && away.remade == 0);
  roll.setFrameMonitorShown(false);
  CoordinateMapper::setMinPixelsPerSecond(MIN_PIXELS_PER_SECOND);
}

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getChildFile("LayerStripTests")
                          .getNonexistentSibling();
  CHECK(folder.createDirectory());
  setenv("PITCHNET_FRAMES_DIR", folder.getFullPathName().toRawUTF8(), 1);
  eachLeadsFryOnce();
  theSamePixelsWithLessWork();
  theOtherLeadsScroll();
  thePartsMeet();
  theMonitorSeesTheLayersWork();
  theInactiveRegionsScroll();
  std::printf("LayerStripTests: all passed\n");
  return 0;
}
