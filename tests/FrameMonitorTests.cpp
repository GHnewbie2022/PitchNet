// 2026-12-03 (the user, before the zoomed-out drawing is made faster: a way
// to watch and record the frame rate, for tests). The frame monitor's
// arithmetic (FrameStats.h), the monitor on the real PianoRollComponent
// (FrameMonitor.h: it counts the roll's paints, whole or a strip, and
// changes nothing of the picture outside its box), and the frame rate test
// (FrameRateScript.h) running its moves through the roll's own mouse calls,
// putting the view back and writing every stretch down.
//
// Later that day (the user, scrolling by hand: 30 to 50 frames a second in
// the box, stalls of 20 to 38 ms the test did not have): a stall said part
// by part - the paints' parts, the layer's work, the wheel's events, the
// rest - and every wheel and pinch event the roll handles written down.
#include "../Source/Audio/BreathSibilanceAnalysis.h"
#include "../Source/UI/Main/FrameRateScript.h"
#include "../Source/UI/PianoRoll/FrameMonitor.h"
#include "../Source/UI/PianoRoll/FrameStats.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/UI/Theme.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <set>
#include <vector>

namespace
{
constexpr double kPeriod = 1000.0 / 60.0;

bool near(double a, double b, double tolerance = 1.0e-6)
{
  return std::abs(a - b) <= tolerance;
}

void everyRefreshHeard()
{
  framestats::Recorder recorder;
  // A second of 60 refreshes, each answered by a paint of 2 ms, every tenth
  // of the whole view.
  for (int i = 0; i < 60; ++i)
  {
    recorder.refresh(i * kPeriod, i * kPeriod + 0.5);
    recorder.paint(i * kPeriod + 1.0, i * kPeriod + 3.0, i % 10 == 0);
  }
  CHECK(near(recorder.refreshPeriodMs(), kPeriod));
  const auto s = recorder.summarise(0.0, 1000.0);
  CHECK(s.frames == 60 && s.wholeViewFrames == 6);
  CHECK(s.refreshes == 60 && s.dropped == 0);
  CHECK(near(s.framesPerSecond(), 60.0));
  CHECK(near(s.longestStallMs, kPeriod));
  CHECK(near(s.paintMedianMs, 2.0) && near(s.paintMaxMs, 2.0));

  // Half of it: only what began in it.
  const auto half = recorder.summarise(500.0, 1000.0);
  CHECK(half.frames == 30 && half.refreshes == 30);
  CHECK(near(half.framesPerSecond(), 60.0));
}

void aBusyMainThreadDropsRefreshes()
{
  framestats::Recorder recorder;
  // Refreshes 0 to 20 heard in time; then a paint of 60 ms: the main thread
  // next hears of refresh 24 (the display link keeps only the latest), at
  // 20 periods + 61 ms. Refreshes 21, 22 and 23 were shown with nothing new.
  for (int i = 0; i <= 20; ++i)
    recorder.refresh(i * kPeriod, i * kPeriod + 0.5);
  recorder.paint(20 * kPeriod + 1.0, 20 * kPeriod + 61.0, true);
  recorder.refresh(24 * kPeriod, 20 * kPeriod + 61.0);
  for (int i = 25; i < 60; ++i)
    recorder.refresh(i * kPeriod, i * kPeriod + 0.5);

  const auto s = recorder.summarise(0.0, 1000.0);
  CHECK(near(recorder.refreshPeriodMs(), kPeriod));
  CHECK(s.dropped == 3);
  CHECK(s.refreshes == 57);
  CHECK(near(s.longestStallMs, 60.5));
  CHECK(s.frames == 1 && s.wholeViewFrames == 1 && near(s.paintMaxMs, 60.0));

  // A stall that began before a stretch and ended in it counts in it.
  const auto after = recorder.summarise(20 * kPeriod + 30.0, 1000.0);
  CHECK(after.dropped == 3);

  // A minute later, none of it is kept.
  recorder.refresh(70000.0, 70000.5);
  CHECK(recorder.summarise(0.0, 1000.0).refreshes == 0);
  CHECK(recorder.summarise(0.0, 1000.0).frames == 0);
}

// 2026-12-03 (the user dragging a note's edge a step now and then; his log:
// two heard refreshes 6.8 ms apart with three missed between them, a paint
// of 4.4 ms in between - the refresh before them had been heard some 25 ms
// late, and nothing said what the main thread was on until then): the time
// on the mouse's presses, drags and releases, and for a stall how long the
// main thread had heard nothing before it and the mouse events from then.
void aStallSaysWhatTheMouseTook()
{
  framestats::Recorder recorder;
  for (int i = 0; i <= 20; ++i)
    recorder.refresh(i * kPeriod, i * kPeriod + 0.5);
  const double t = 20 * kPeriod;
  // A drag of 0.2 ms that changed nothing; then one of 24 ms (a step of the
  // edge). Refresh 21 is heard only then, 27 ms late; a paint of 4 ms; and
  // refresh 24 in time: 22 and 23 were missed.
  recorder.edit({t + 1.0, t + 1.2});
  recorder.edit({t + 2.0, t + 26.0});
  recorder.refresh(21 * kPeriod, 21 * kPeriod + 27.0);
  recorder.paint(21 * kPeriod + 27.5, 21 * kPeriod + 31.5, true);
  recorder.refresh(24 * kPeriod, 24 * kPeriod + 0.5);
  for (int i = 25; i < 60; ++i)
  {
    recorder.edit({i * kPeriod + 1.0, i * kPeriod + 1.1});
    recorder.refresh(i * kPeriod, i * kPeriod + 0.5);
  }

  const auto stalls = recorder.stalls(0.0, 1000.0);
  CHECK(stalls.size() == 1);
  const auto &stall = stalls.front();
  CHECK(stall.missed == 2);
  CHECK(near(stall.fromMs, 21 * kPeriod + 27.0) && near(stall.toMs, 24 * kPeriod + 0.5));
  CHECK(stall.paints == 1 && near(stall.paintMs, 4.0));
  // Heard nothing for a period and 26.5 ms before it; the two drags are in
  // that time, the ones after the stall are not.
  CHECK(near(stall.leadMs, kPeriod + 26.5));
  CHECK(stall.edits == 2 && near(stall.editMs, 24.2));

  const auto s = recorder.summarise(0.0, 1000.0);
  CHECK(s.edits == 37 && near(s.editMs, 24.2 + 35 * 0.1) && near(s.editMaxMs, 24.0));
  // A stretch has the events that began in it.
  const auto late = recorder.summarise(25 * kPeriod, 1000.0);
  CHECK(late.edits == 35 && near(late.editMaxMs, 0.1));
  // The refresh a stall began at heard in time: a period of nothing heard
  // before it, and the mouse event in the stall itself is counted.
  framestats::Recorder first;
  first.refresh(0.0, 0.5);
  first.refresh(kPeriod, kPeriod + 0.5);
  first.edit({kPeriod + 1.0, kPeriod + 20.0});
  first.refresh(4 * kPeriod, 4 * kPeriod + 0.5);
  const auto firstStalls = first.stalls(0.0, 1000.0);
  CHECK(firstStalls.size() == 1 && near(firstStalls.front().leadMs, kPeriod) &&
        firstStalls.front().edits == 1);

  // A minute later, none of it is kept.
  recorder.refresh(70000.0, 70000.5);
  CHECK(recorder.summarise(0.0, 1000.0).edits == 0);
}

void aStallSaysWhereItsTimeWent()
{
  framestats::Recorder recorder;
  using framestats::Part;
  const auto at = [](Part part) { return static_cast<size_t>(part); };
  // Refreshes 0 to 20 heard in time. Then a wheel event of 2 ms (momentum,
  // moving the view 12 points) and a paint of 26 ms - 20 of them the other
  // leads' layer, which drew 2 parts and moved - and refresh 24 heard at
  // 20 periods + 45 ms: 3 missed.
  for (int i = 0; i <= 20; ++i)
    recorder.refresh(i * kPeriod, i * kPeriod + 0.5);
  const double t = 20 * kPeriod;
  framestats::Input flick;
  flick.beganMs = t + 1.0;
  flick.endedMs = t + 3.0;
  flick.inertial = true;
  flick.scrolledPoints = 12.0;
  recorder.input(flick);
  framestats::PartTimes parts{};
  parts[at(Part::Frame)] = 1.0;
  parts[at(Part::Pinned)] = 20.0;
  parts[at(Part::Notes)] = 5.0;
  framestats::LayerWork layer;
  layer.parts = 2;
  layer.pixels = 5000.0;
  layer.moved = 1;
  layer.bodiesKept = 7;
  layer.bodiesNew = 3;
  layer.bodyPixelsNew = 900.0;
  recorder.paint(t + 4.0, t + 30.0, true, parts, layer);
  recorder.refresh(24 * kPeriod, t + 45.0);
  // Then every refresh heard, each after a wheel event of 0.5 ms moving the
  // view 4 points and a paint of 3 ms (no stalls); one a pinch that zoomed.
  for (int i = 25; i < 60; ++i)
  {
    framestats::Input wheel;
    wheel.beganMs = i * kPeriod + 1.0;
    wheel.endedMs = i * kPeriod + 1.5;
    wheel.pinch = i == 40;
    wheel.zoomed = i == 40;
    wheel.scrolledPoints = i == 40 ? 0.0 : 4.0;
    recorder.input(wheel);
    framestats::PartTimes quick{};
    quick[at(Part::Notes)] = 3.0;
    recorder.paint(i * kPeriod + 2.0, i * kPeriod + 5.0, true, quick);
    recorder.refresh(i * kPeriod, i * kPeriod + 6.0);
  }

  const auto stalls = recorder.stalls(0.0, 1000.0);
  CHECK(stalls.size() == 1);
  const auto &stall = stalls.front();
  CHECK(stall.missed == 3);
  CHECK(near(stall.fromMs, t + 0.5) && near(stall.toMs, t + 45.0));
  CHECK(near(stall.gapMs(), 44.5));
  CHECK(stall.paints == 1 && near(stall.paintMs, 26.0));
  CHECK(near(stall.partMs[at(Part::Pinned)], 20.0) && near(stall.partMs[at(Part::Notes)], 5.0));
  CHECK(stall.layer.parts == 2 && near(stall.layer.pixels, 5000.0) && stall.layer.moved == 1);
  CHECK(stall.layer.bodiesKept == 7 && stall.layer.bodiesNew == 3 &&
        near(stall.layer.bodyPixelsNew, 900.0));
  CHECK(stall.inputs == 1 && near(stall.inputMs, 2.0) && near(stall.scrolledPoints, 12.0));
  CHECK(near(stall.otherMs(), 44.5 - 26.0 - 2.0));
  // The refresh after it (heard 6 ms late, none missed) is no stall, and
  // what began after the stall is not in it.
  CHECK(recorder.stalls(t + 46.0, 1000.0).empty());
  // A stretch that holds where the stall ended has it.
  CHECK(recorder.stalls(t + 40.0, t + 50.0).size() == 1);

  const auto s = recorder.summarise(0.0, 1000.0);
  CHECK(s.dropped == 3);
  CHECK(s.inputs == 36 && s.inertialInputs == 1 && s.pinches == 1 && s.zooms == 1);
  CHECK(near(s.scrolledPoints, 12.0 + 34 * 4.0) && near(s.longestScrollPoints, 12.0));
  CHECK(near(s.inputMs, 2.0 + 35 * 0.5) && near(s.inputMaxMs, 2.0));
  CHECK(near(s.partMs[at(Part::Pinned)], 20.0));
  // The bodies of the stall's paint; the 35 paints after drew none.
  CHECK(s.layer.bodiesKept == 7 && s.layer.bodiesNew == 3 && near(s.layer.bodyPixelsNew, 900.0));
  CHECK(near(s.partMs[at(Part::Notes)], 5.0 + 35 * 3.0));
  CHECK(near(s.partMs[at(Part::Frame)], 1.0) && near(s.partMs[at(Part::Rest)], 0.0));
  CHECK(s.layer.parts == 2 && s.layer.moved == 1 && s.layer.remade == 0);

  // Only what began in the stretch.
  const auto later = recorder.summarise(t + 40.0, 1000.0);
  CHECK(later.inputs == 35 && near(later.partMs[at(Part::Pinned)], 0.0));
}

constexpr int kFrames = 5171; // 60 s
// No notes from 25 to 39 s: the song's middle is a break (as the song the
// test first ran on in the App, 2026-12-03: close in at the middle, there
// was nothing to hover).
constexpr int kBreakFirst = 2155;
constexpr int kBreakLast = 3361;

void fillSong(Project &project)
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
  std::mt19937 random(5);
  for (int start = 100; start + 45 < kFrames; start += 60)
  {
    if (start + 45 > kBreakFirst && start < kBreakLast)
      continue;
    const float midi = 57.0f + static_cast<float>(random() % 12);
    project.addNote(Note(start, start + 45, midi));
    for (int frame = start; frame < start + 45; ++frame)
    {
      audio.f0[static_cast<size_t>(frame)] = midiToFreq(midi);
      audio.voicedMask[static_cast<size_t>(frame)] = true;
    }
    const float hz = midiToFreq(midi);
    for (int s = start * HOP_SIZE; s < (start + 45) * HOP_SIZE; ++s)
      samples[s] = 0.5f * std::sin(6.2831853f * hz * static_cast<float>(s) /
                                   static_cast<float>(SAMPLE_RATE));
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

  Fixture()
  {
    fillSong(project);
    roll.setSize(1400, 700);
    roll.setProject(&project);
    roll.setUndoManager(&history);
    roll.setTrackViewMode(false);
    roll.setEditMode(EditMode::Select);
    roll.centerOnPitchRange(55.0f, 70.0f);
  }
};

juce::StringArray logLines(const juce::File &file)
{
  juce::StringArray lines;
  lines.addLines(file.loadFileAsString());
  lines.removeEmptyStrings();
  return lines;
}

void theMonitorCountsTheRollsPaints()
{
  Fixture f;
  auto &roll = f.roll;
  roll.zoomToFullLength();
  const auto before = roll.createComponentSnapshot(roll.getLocalBounds(), true, 1.0f);
  const int childrenBefore = roll.getNumChildComponents();

  roll.setFrameMonitorShown(true);
  auto *monitor = roll.getFrameMonitor();
  CHECK(monitor != nullptr && roll.isFrameMonitorShown());
  // In the view's top right corner, over the notes.
  const auto box = monitor->getBounds();
  CHECK(box.getRight() == roll.getWidth() - APP_SCROLLBAR_THICKNESS - 6);
  CHECK(box.getY() == PianoRollComponent::headerHeight + 6);
  CHECK(box.getWidth() == FrameMonitor::boxWidth && box.getHeight() == FrameMonitor::boxHeight);
  CHECK(monitor->getLogFile().existsAsFile());

  // The whole view, a playhead's strip, and an area under the box (opaque:
  // the roll is not painted there, so the box's own updates are no frames).
  monitor->beginStretch("counting");
  (void)roll.createComponentSnapshot(roll.getLocalBounds(), true, 2.0f);
  (void)roll.createComponentSnapshot({700, 0, 5, roll.getHeight()}, true, 2.0f);
  (void)roll.createComponentSnapshot(box.reduced(4), true, 2.0f);
  const auto counted = monitor->endStretch();
  CHECK(counted.frames == 2);
  CHECK(counted.wholeViewFrames == 1);
  CHECK(counted.paintMaxMs > 0.0);

  // Its line in the log: the stretch's name, its frames, marked a summary.
  const auto lines = logLines(monitor->getLogFile());
  CHECK(lines.size() == 1);
  const auto line = juce::JSON::parse(lines[0]);
  CHECK(line["stretch"].toString() == "counting");
  CHECK(static_cast<int>(line["frames"]) == 2);
  CHECK(static_cast<int>(line["wholeView"]) == 1);
  CHECK(static_cast<bool>(line["summary"]));
  CHECK(static_cast<double>(line["visibleSeconds"]) > 55.0); // the whole song

  // Outside its box the picture is the one drawn without it.
  const auto with = roll.createComponentSnapshot(roll.getLocalBounds(), true, 1.0f);
  int differentOutside = 0;
  int differentInside = 0;
  for (int y = 0; y < with.getHeight(); ++y)
    for (int x = 0; x < with.getWidth(); ++x)
      if (with.getPixelAt(x, y) != before.getPixelAt(x, y))
        ++(box.contains(x, y) ? differentInside : differentOutside);
  CHECK(differentOutside == 0);
  CHECK(differentInside > 0);

  roll.setFrameMonitorShown(false);
  CHECK(roll.getFrameMonitor() == nullptr && roll.getNumChildComponents() == childrenBefore);
}

juce::MouseEvent pointerAt(PianoRollComponent &roll, juce::Point<float> position,
                           juce::ModifierKeys mods = {})
{
  const auto now = juce::Time::getCurrentTime();
  return {juce::Desktop::getInstance().getMainMouseSource(), position, mods,
          juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
          &roll, &roll, now, position, now, 0, false};
}

// The note bodies of a paint (BodyImageCache.h): how many were drawn from the
// images kept, how many were new pictures for the system, and the pixels of
// those - in the stretch's summary and in its line of the log. 2026-12-03:
// the user's slow scroll missed 19 refreshes a second and the log could not
// say whether the bodies were kept.
void theMonitorCountsTheBodies()
{
  // The bodies drawn one by one (a screen of a fraction of a pixel a point;
  // elsewhere they are one picture, counted below).
  bodylayer::enabled() = false;
  Fixture f;
  auto &roll = f.roll;
  roll.setPixelsPerSecond(100.0f); // a note 52 points wide: its body an image
  roll.setScrollX(1000.0);
  roll.setFrameMonitorShown(true);
  auto *monitor = roll.getFrameMonitor();
  const auto paintOnce = [&](const char *name)
  {
    monitor->beginStretch(name);
    (void)roll.createComponentSnapshot(roll.getLocalBounds(), true, 2.0f);
    return monitor->endStretch();
  };
  // The first paint at a zoom keeps nothing (it may be a step of a zoom):
  // every body a new picture.
  const auto first = paintOnce("bodies-first");
  std::printf("bodies: first paint %d new, %d kept, %.0f pixels\n", first.layer.bodiesNew,
              first.layer.bodiesKept, first.layer.bodyPixelsNew);
  CHECK(first.frames == 1);
  CHECK(first.layer.bodiesNew >= 10 && first.layer.bodiesKept == 0);
  // A body 52 points wide and some rows tall, at 2 pixels a point.
  CHECK(first.layer.bodyPixelsNew > first.layer.bodiesNew * 100.0 * 20.0);
  // The paint after, at the same zoom: filled again and kept from here on.
  const auto second = paintOnce("bodies-second");
  CHECK(second.layer.bodiesNew == first.layer.bodiesNew && second.layer.bodiesKept == 0);
  CHECK(near(second.layer.bodyPixelsNew, first.layer.bodyPixelsNew));
  // From then on every one of them is the image kept.
  const auto third = paintOnce("bodies-third");
  CHECK(third.layer.bodiesKept == first.layer.bodiesNew && third.layer.bodiesNew == 0);
  CHECK(near(third.layer.bodyPixelsNew, 0.0));
  // The view 3 points down: the same pictures, kept - but for the bodies the
  // view's top or bottom edge cuts, each another picture at every step (this
  // song's are 253 points tall in a view of 700: 9 of the 21).
  roll.setScrollY(roll.getScrollY() + 3.0);
  const auto scrolled = paintOnce("bodies-scrolled");
  std::printf("bodies: scrolled 3 points, %d new, %d kept\n", scrolled.layer.bodiesNew,
              scrolled.layer.bodiesKept);
  CHECK(scrolled.layer.bodiesKept + scrolled.layer.bodiesNew == first.layer.bodiesNew);
  CHECK(scrolled.layer.bodiesKept >= 10 && scrolled.layer.bodiesNew >= 1);
  CHECK(scrolled.layer.bodyPixelsNew > 0.0 && scrolled.layer.bodyPixelsNew < first.layer.bodyPixelsNew);
  // A step of a zoom: all new again.
  roll.setPixelsPerSecond(110.0f);
  const auto zoomed = paintOnce("bodies-zoomed");
  CHECK(zoomed.layer.bodiesNew >= 10 && zoomed.layer.bodiesKept == 0);

  // The log's lines have them.
  const auto lines = logLines(monitor->getLogFile());
  CHECK(lines.size() == 5);
  const auto firstLine = juce::JSON::parse(lines[0]);
  const auto thirdLine = juce::JSON::parse(lines[2]);
  CHECK(static_cast<int>(firstLine["bodiesNew"]) == first.layer.bodiesNew);
  CHECK(static_cast<int>(firstLine["bodiesKept"]) == 0);
  CHECK(static_cast<int>(firstLine["bodyPixelsNew"]) == juce::roundToInt(first.layer.bodyPixelsNew));
  CHECK(static_cast<int>(thirdLine["bodiesKept"]) == first.layer.bodiesNew);
  CHECK(static_cast<int>(thirdLine["bodiesNew"]) == 0 && static_cast<int>(thirdLine["bodyPixelsNew"]) == 0);
  roll.setFrameMonitorShown(false);
  bodylayer::enabled() = true;
}

// The edited lead's bodies as one picture (BodyLayer.h, 2026-12-03): the
// tiles drawn from those kept, the tiles filled, the pictures of the whole
// view made instead, and the pixels filled - in the stretch's summary and
// in its line of the log.
void theMonitorCountsTheBodiesPicture()
{
  CHECK(bodylayer::enabled());
  Fixture f;
  auto &roll = f.roll;
  roll.setPixelsPerSecond(100.0f);
  roll.setScrollX(1000.0);
  roll.setFrameMonitorShown(true);
  auto *monitor = roll.getFrameMonitor();
  const auto paintOnce = [&](const char *name)
  {
    monitor->beginStretch(name);
    (void)roll.createComponentSnapshot(roll.getLocalBounds(), true, 2.0f);
    return monitor->endStretch();
  };
  // Nothing kept of this place: one picture of the view, 2 pixels a point.
  const auto first = paintOnce("picture-first");
  std::printf("the bodies' picture: first paint %d of the view, %d tiles new, %d kept, %.0f pixels\n",
              first.layer.noteSnapshots, first.layer.noteTilesNew, first.layer.noteTilesKept,
              first.layer.notePixelsNew);
  CHECK(first.layer.noteSnapshots == 1 && first.layer.noteTilesNew == 0 && first.layer.noteTilesKept == 0);
  CHECK(first.layer.notePixelsNew > 1000.0 * 500.0 * 4.0 &&
        first.layer.notePixelsNew <= roll.getWidth() * roll.getHeight() * 4.0);
  // The same again: nothing made, and no body an image of its own.
  const auto second = paintOnce("picture-second");
  CHECK(second.layer.noteSnapshots == 0 && second.layer.noteTilesNew == 0);
  CHECK(near(second.layer.notePixelsNew, 0.0));
  CHECK(second.layer.bodiesNew == 0 && second.layer.bodiesKept == 0);
  // The view 300 points down: tiles where it reaches past the picture,
  // each 512 pixels square; kept at the paint after.
  roll.setScrollY(roll.getScrollY() + 300.0);
  const auto scrolled = paintOnce("picture-scrolled");
  std::printf("the bodies' picture: scrolled 300 points, %d tiles new, %d kept\n",
              scrolled.layer.noteTilesNew, scrolled.layer.noteTilesKept);
  CHECK(scrolled.layer.noteSnapshots == 0 && scrolled.layer.noteTilesNew >= 1);
  CHECK(near(scrolled.layer.notePixelsNew, scrolled.layer.noteTilesNew * 512.0 * 512.0));
  const auto rested = paintOnce("picture-rested");
  CHECK(rested.layer.noteTilesNew == 0 && rested.layer.noteTilesKept == scrolled.layer.noteTilesNew);
  // A step of a zoom: a picture of the view again.
  roll.setPixelsPerSecond(110.0f);
  const auto zoomed = paintOnce("picture-zoomed");
  CHECK(zoomed.layer.noteSnapshots == 1 && zoomed.layer.noteTilesNew == 0);

  // The log's lines have them.
  const auto lines = logLines(monitor->getLogFile());
  CHECK(lines.size() == 5);
  const auto firstLine = juce::JSON::parse(lines[0]);
  const auto scrolledLine = juce::JSON::parse(lines[2]);
  const auto restedLine = juce::JSON::parse(lines[3]);
  CHECK(static_cast<int>(firstLine["noteSnapshots"]) == 1 && static_cast<int>(firstLine["noteTilesNew"]) == 0);
  CHECK(static_cast<int>(firstLine["notePixelsNew"]) == juce::roundToInt(first.layer.notePixelsNew));
  CHECK(static_cast<int>(scrolledLine["noteTilesNew"]) == scrolled.layer.noteTilesNew);
  CHECK(static_cast<int>(scrolledLine["noteSnapshots"]) == 0);
  CHECK(static_cast<int>(restedLine["noteTilesKept"]) == rested.layer.noteTilesKept);
  CHECK(static_cast<int>(restedLine["noteTilesNew"]) == 0 && static_cast<int>(restedLine["notePixelsNew"]) == 0);
  roll.setFrameMonitorShown(false);
}

// The roll's paints timed part by part; its wheel and pinch events counted,
// and each written down as macOS sent it and with what it did to the view.
void theRollRecordsItsInput()
{
  Fixture f;
  auto &roll = f.roll;
  roll.setPixelsPerSecond(100.0f);
  roll.setScrollX(1000.0);

  // Not shown: the events change the view as ever, and nothing is recorded.
  const double y0 = roll.getScrollY();
  const juce::Point<float> middle(700.0f, 400.0f);
  juce::MouseWheelDetails wheel{};
  wheel.deltaY = -0.02f; // the frame rate test's: 4 points down
  wheel.isSmooth = true;
  roll.mouseWheelMove(pointerAt(roll, middle), wheel);
  // The scroll bar at once, the view at the bar's notice.
  CHECK(near(roll.getScrollTarget().y, y0 + 4.0) && near(roll.getScrollY(), y0));
  juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
  CHECK(near(roll.getScrollY(), y0 + 4.0));

  roll.setFrameMonitorShown(true);
  auto *monitor = roll.getFrameMonitor();
  CHECK(monitor != nullptr && !monitor->getInputLogFile().exists());
  monitor->beginStretch("input");
  // 4 steps down, the last 2 macOS's momentum; one sideways; a pinch. The
  // view follows each before the next (as events a message apart).
  const auto follow = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil(5); };
  for (int i = 0; i < 4; ++i)
  {
    wheel.isInertial = i >= 2;
    roll.mouseWheelMove(pointerAt(roll, middle), wheel);
    follow();
  }
  wheel.isInertial = false;
  wheel.deltaY = 0.03f;
  roll.mouseWheelMove(pointerAt(roll, middle, juce::ModifierKeys::shiftModifier), wheel);
  follow();
  CHECK(near(roll.getScrollX(), 994.0) && near(roll.getScrollY(), y0 + 20.0));
  const float ppsBefore = roll.getPixelsPerSecond();
  roll.mouseMagnify(pointerAt(roll, middle), 1.25f);
  CHECK(roll.getPixelsPerSecond() > ppsBefore);
  (void)roll.createComponentSnapshot(roll.getLocalBounds(), true, 2.0f);
  const auto s = monitor->endStretch();

  CHECK(s.inputs == 6 && s.inertialInputs == 2 && s.pinches == 1 && s.zooms == 1);
  // 4 steps of 4 points, then shift turned the wheel sideways: 6 points.
  CHECK(near(s.scrolledPoints, 4 * 4.0 + 6.0, 0.01));
  CHECK(near(s.longestScrollPoints, 6.0, 0.01));
  CHECK(s.inputMs > 0.0 && s.inputMaxMs <= s.inputMs);
  // The paint's parts: each drawn part took some time, and together they
  // are the paint's time (bar what comes before the first and after the
  // last, timed by the monitor itself).
  double parts = 0.0;
  for (const double ms : s.partMs)
    parts += ms;
  std::printf("a paint of %.2f ms, its parts %.2f ms\n", s.paintMaxMs, parts);
  CHECK(s.frames == 1);
  CHECK(parts > 0.9 * s.paintMaxMs && parts <= s.paintMaxMs + 1.0e-9);
  using framestats::Part;
  for (const auto part : {Part::Rows, Part::Waveform, Part::Lines, Part::Notes, Part::Rest})
    CHECK(s.partMs[static_cast<size_t>(part)] > 0.0);
  // No other leads here: their layer did nothing.
  CHECK(s.layer.parts == 0 && s.layer.remade == 0);
  // The summary line has them too.
  const auto lines = logLines(monitor->getLogFile());
  const auto summary = juce::JSON::parse(lines[lines.size() - 1]);
  CHECK(static_cast<int>(summary["inputs"]) == 6);
  CHECK(static_cast<double>(summary["partMs"]["notes"]) > 0.0);

  // The input log, written as the monitor goes.
  const auto inputFile = monitor->getInputLogFile();
  CHECK(inputFile.getFileName().startsWith("input_"));
  roll.setFrameMonitorShown(false);
  const auto events = logLines(inputFile);
  CHECK(events.size() == 6);
  const auto first = juce::JSON::parse(events[0]);
  CHECK(first["kind"].toString() == "wheel");
  CHECK(near(static_cast<double>(first["dy"]), -0.02, 1.0e-6));
  CHECK(static_cast<bool>(first["smooth"]) && !static_cast<bool>(first["inertial"]));
  CHECK(near(static_cast<double>(first["scrolledY"]), 4.0) &&
        near(static_cast<double>(first["scrolledX"]), 0.0));
  CHECK(static_cast<int>(first["x"]) == 700 && static_cast<int>(first["y"]) == 400);
  CHECK(static_cast<double>(first["t"]) >= 0.0);
  CHECK(static_cast<bool>(juce::JSON::parse(events[2])["inertial"]));
  // The view before each event (a replay puts it back there): the first
  // found it 4 points down from y0 (the wheel before the monitor was shown),
  // the second 4 further; the zoom is the one before the pinch.
  CHECK(near(static_cast<double>(first["scrollX0"]), 1000.0) &&
        near(static_cast<double>(first["scrollY0"]), y0 + 4.0));
  CHECK(near(static_cast<double>(first["pps0"]), 100.0, 1.0e-3) &&
        near(static_cast<double>(first["ppsY0"]), roll.getPixelsPerSemitone(), 1.0e-3));
  CHECK(near(static_cast<double>(juce::JSON::parse(events[1])["scrollY0"]), y0 + 8.0));
  // And how large the view was.
  CHECK(static_cast<int>(first["viewW"]) == roll.getVisibleContentWidth() &&
        static_cast<int>(first["viewH"]) == roll.getVisibleContentHeight() &&
        roll.getVisibleContentWidth() != roll.getVisibleContentHeight());
  const auto sideways = juce::JSON::parse(events[4]);
  CHECK(sideways["mods"].toString() == "shift");
  CHECK(near(static_cast<double>(sideways["scrolledX"]), -6.0) &&
        near(static_cast<double>(sideways["scrolledY"]), 0.0));
  const auto pinch = juce::JSON::parse(events[5]);
  CHECK(pinch["kind"].toString() == "pinch");
  CHECK(near(static_cast<double>(pinch["scale"]), 1.25, 1.0e-6));
  CHECK(near(static_cast<double>(pinch["pps"]), roll.getPixelsPerSecond(), 0.01));
  CHECK(near(static_cast<double>(pinch["pps0"]), ppsBefore, 1.0e-3) &&
        static_cast<double>(pinch["pps"]) > static_cast<double>(pinch["pps0"]));
  CHECK(near(static_cast<double>(pinch["scrollX0"]), 994.0));
  CHECK(static_cast<double>(pinch["handledMs"]) >= 0.0);
}

// 2026-12-03 (the user's log of scrolling with a Magic Mouse: 58 to 119
// events a second, 2 to 5 of them in one message at times): wheel events that
// come before the view has followed the one before them add up. They were
// counted from the view, so each replaced the one before it: at 3.669 s three
// came at once, to scroll 9.77, 6.64 and 6.64 points, and scrolled 7.81,
// -3.13 and 0.
void wheelEventsBeforeTheViewFollowsAddUp()
{
  Fixture f;
  auto &roll = f.roll;
  roll.setPixelsPerSecond(100.0f);
  roll.setScrollX(1000.0);
  const auto follow = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil(20); };
  follow();
  const double y0 = roll.getScrollY();
  const juce::Point<float> middle(700.0f, 400.0f);
  const auto wheelOf = [](float dx, float dy)
  {
    juce::MouseWheelDetails wheel{};
    wheel.deltaX = dx;
    wheel.deltaY = dy;
    wheel.isSmooth = true;
    return wheel;
  };

  // The log's three, no message between them: each scrolls its own amount
  // further, none of them back; the view has all of it a message later.
  double before = roll.getScrollTarget().y;
  double sum = 0.0;
  for (const float dy : {-0.048828125f, -0.033203125f, -0.033203125f})
  {
    roll.mouseWheelMove(pointerAt(roll, middle), wheelOf(0.0f, dy));
    const double now = roll.getScrollTarget().y;
    CHECK(near(now - before, -dy * 200.0));
    before = now;
    sum += -dy * 200.0;
  }
  CHECK(near(sum, 23.046875));
  CHECK(near(roll.getScrollY(), y0)); // not yet
  follow();
  CHECK(near(roll.getScrollY(), y0 + sum));

  // A turn back within one message: down 10, up 4.
  roll.mouseWheelMove(pointerAt(roll, middle), wheelOf(0.0f, -0.05f));
  roll.mouseWheelMove(pointerAt(roll, middle), wheelOf(0.0f, 0.02f));
  follow();
  CHECK(near(roll.getScrollY(), y0 + sum + 6.0, 1.0e-4));

  // Sideways the same: the wheel's own sideways delta, and shift turning
  // the wheel sideways.
  roll.mouseWheelMove(pointerAt(roll, middle), wheelOf(-0.02f, 0.0f));
  roll.mouseWheelMove(pointerAt(roll, middle), wheelOf(-0.03f, 0.0f));
  CHECK(near(roll.getScrollTarget().x, 1010.0, 1.0e-4) && near(roll.getScrollX(), 1000.0));
  follow();
  CHECK(near(roll.getScrollX(), 1010.0, 1.0e-4));
  const auto shift = juce::ModifierKeys(juce::ModifierKeys::shiftModifier);
  roll.mouseWheelMove(pointerAt(roll, middle, shift), wheelOf(0.0f, 0.02f));
  roll.mouseWheelMove(pointerAt(roll, middle, shift), wheelOf(0.0f, 0.03f));
  follow();
  CHECK(near(roll.getScrollX(), 1000.0, 1.0e-4));

  // Stopped at the top: what did not fit is not owed. Up by more than there
  // is, then down 4 points, at once: 4 points from the top.
  roll.mouseWheelMove(pointerAt(roll, middle), wheelOf(0.0f, 1000.0f));
  roll.mouseWheelMove(pointerAt(roll, middle), wheelOf(0.0f, -0.02f));
  follow();
  CHECK(near(roll.getScrollY(), 4.0, 1.0e-4));

  // A zoom right after a scroll the view has not followed: the scroll
  // stays, and the zoom keeps the time under the pointer of the scrolled
  // view (it counted from the unscrolled one, and put the bars back there).
  const double yBefore = roll.getScrollY();
  roll.mouseWheelMove(pointerAt(roll, middle), wheelOf(-0.03f, -0.02f)); // 6 right, 4 down
  const float mouseX = middle.x - PianoRollComponent::pianoKeysWidth;
  const double timeUnderPointer = (mouseX + 1006.0) / 100.0;
  const auto command = juce::ModifierKeys(juce::ModifierKeys::commandModifier);
  roll.mouseWheelMove(pointerAt(roll, middle, command), wheelOf(0.0f, 0.5f));
  CHECK(roll.getPixelsPerSecond() > 110.0f);
  CHECK(near((mouseX + roll.getScrollX()) / roll.getPixelsPerSecond(), timeUnderPointer, 1.0e-3));
  CHECK(near(roll.getScrollY(), yBefore + 4.0, 1.0e-4));
  follow();
  CHECK(near((mouseX + roll.getScrollX()) / roll.getPixelsPerSecond(), timeUnderPointer, 1.0e-3));
  CHECK(near(roll.getScrollY(), yBefore + 4.0, 1.0e-4));

  // A pinch the same.
  const double xScrolled = roll.getScrollX() + 6.0;
  const double timeAfterScroll = (mouseX + xScrolled) / roll.getPixelsPerSecond();
  roll.mouseWheelMove(pointerAt(roll, middle), wheelOf(-0.03f, -0.02f));
  roll.mouseMagnify(pointerAt(roll, middle), 1.25f);
  follow();
  CHECK(near((mouseX + roll.getScrollX()) / roll.getPixelsPerSecond(), timeAfterScroll, 1.0e-3));
  CHECK(near(roll.getScrollY(), yBefore + 8.0, 1.0e-4));
}

void theTestRunsItsMoves()
{
  Fixture f;
  auto &roll = f.roll;
  roll.setPixelsPerSecond(100.0f);
  roll.setScrollX(1000.0);
  const double scrollY = roll.getScrollY();

  double playhead = 12.5;
  std::vector<bool> playing;
  std::vector<bool> silenced;
  bool finished = false;
  FrameRateScript::Hooks hooks;
  hooks.playhead = [&] { return playhead; };
  hooks.setPlayhead = [&](double time) { playhead = time; };
  hooks.setPlaying = [&](bool on) { playing.push_back(on); };
  hooks.silence = [&](bool on) { silenced.push_back(on); };
  hooks.finished = [&] { finished = true; };

  FrameRateScript script(roll, hooks);
  script.setDurationScale(0.08); // 120 ms to settle, 400 ms a move
  script.start();
  CHECK(script.isRunning() && roll.isFrameMonitorShown());

  std::set<const Note *> fullHovered, closeHovered;
  std::set<double> scrollYs;
  std::set<float> zooms;
  const auto began = juce::Time::getMillisecondCounterHiRes();
  while (!finished && juce::Time::getMillisecondCounterHiRes() - began < 20000.0)
  {
    juce::MessageManager::getInstance()->runDispatchLoopUntil(4);
    zooms.insert(roll.getPixelsPerSecond());
    if (const auto *note = roll.getHoveredNote())
      (roll.getPixelsPerSecond() < 50.0f ? fullHovered : closeHovered).insert(note);
    scrollYs.insert(roll.getScrollY());
  }
  CHECK(finished && !script.isRunning());

  // Both zooms; the hovered note changed again and again in each; the view
  // scrolled up and down; the song played twice, silenced; then zoomed in
  // and out by the wheel, step by step (each step a zoom of its own).
  const float full = 1400.0f / 60.0f;
  CHECK(std::any_of(zooms.begin(), zooms.end(), [&](float z) { return z < full; }));
  const auto close = static_cast<float>(roll.getVisibleContentWidth() /
                                        FrameRateScript::closeViewSeconds);
  CHECK(std::any_of(zooms.begin(), zooms.end(),
                    [&](float z) { return std::abs(z - close) < 0.5f; }));
  std::printf("hovered notes: %d with the whole song in view, %d close in; %d scroll "
              "positions\n",
              static_cast<int>(fullHovered.size()), static_cast<int>(closeHovered.size()),
              static_cast<int>(scrollYs.size()));
  CHECK(fullHovered.size() >= 20);
  CHECK(closeHovered.size() >= 5);
  // At this scale a way lasts 80 ms, about 10 ticks, and a tick that finds
  // the view not yet moved (the scroll bar's notice is a message later)
  // turns back at once: 9 to 11 positions, run to run (2026-12-03: >= 10
  // failed 1 run in 5). Enough to say the view scrolled.
  CHECK(scrollYs.size() >= 6);
  std::printf("%d zooms\n", static_cast<int>(zooms.size()));
  CHECK(zooms.size() >= 20);
  CHECK((playing == std::vector<bool>{true, false, true, false}));
  CHECK(silenced.size() == 5 && silenced[0] && !silenced[1] && silenced[2] && !silenced[3] &&
        !silenced[4]);

  // The view and the playhead as they were; the pointer gone.
  CHECK(roll.getPixelsPerSecond() == 100.0f);
  CHECK(roll.getScrollX() == 1000.0);
  CHECK(roll.getScrollY() == scrollY);
  CHECK(playhead == 12.5);
  CHECK(roll.getHoveredNote() == nullptr);

  // Every move written down, beside the monitor's log.
  const auto result = juce::JSON::parse(script.getResultFile());
  CHECK(static_cast<bool>(result["completed"]));
  CHECK(script.getResultFile().getParentDirectory() ==
        roll.getFrameMonitor()->getLogFile().getParentDirectory());
  const auto *stretches = result["stretches"].getArray();
  CHECK(stretches != nullptr && stretches->size() == 7);
  const char *names[] = {"full-hover", "full-scroll", "full-play",
                         "close-hover", "close-scroll", "close-play", "zoom"};
  for (int i = 0; i < 7; ++i)
  {
    const auto &stretch = (*stretches)[i];
    CHECK(stretch["stretch"].toString() == names[i]);
    CHECK(near(static_cast<double>(stretch["seconds"]), 0.4, 0.15));
  }
  CHECK(static_cast<double>((*stretches)[0]["visibleSeconds"]) > 55.0);
  CHECK(near(static_cast<double>((*stretches)[3]["visibleSeconds"]), 8.0, 0.05));

  // The monitor's log has the same stretches, among its seconds.
  int summaries = 0;
  for (const auto &text : logLines(roll.getFrameMonitor()->getLogFile()))
    if (static_cast<bool>(juce::JSON::parse(text)["summary"]))
      ++summaries;
  CHECK(summaries == 7);

  // Closing the monitor while it runs stops it where it is.
  finished = false;
  playing.clear();
  FrameRateScript again(roll, hooks);
  again.setDurationScale(0.08);
  again.start();
  juce::MessageManager::getInstance()->runDispatchLoopUntil(200);
  roll.setFrameMonitorShown(false);
  const auto stoppedAt = juce::Time::getMillisecondCounterHiRes();
  while (!finished && juce::Time::getMillisecondCounterHiRes() - stoppedAt < 2000.0)
    juce::MessageManager::getInstance()->runDispatchLoopUntil(4);
  CHECK(finished && !again.isRunning());
  CHECK(roll.getPixelsPerSecond() == 100.0f && roll.getScrollX() == 1000.0);
}
// 2026-12-03 (the user, watching the test run: much of its scrolling was
// over rows with no notes, so its frame rates read high. Measured: close in,
// the notes took 1.2 to 1.4 ms a frame scrolling and 2.6 to 2.8 hovering in
// the same view; and the zoom, about the view's middle, ended in the song's
// break): the scroll turns back a quarter of the view's height from where
// the notes' rows are centred, and the zoom is about the densest notes.
void theTestStaysOnTheNotes()
{
  Fixture f;
  auto &roll = f.roll;
  roll.setSize(1400, 240); // a way of the scroll is longer than a quarter of this
  const double reach = 0.25 * (roll.getHeight() - PianoRollComponent::headerHeight);

  std::vector<bool> playing;
  bool finished = false;
  FrameRateScript::Hooks hooks;
  hooks.setPlaying = [&](bool on) { playing.push_back(on); };
  hooks.finished = [&] { finished = true; };
  FrameRateScript script(roll, hooks);
  script.setDurationScale(0.2); // a way of the scroll: 0.2 s, 96 points
  CHECK(96.0 > reach + 16.0);
  script.start();

  // The scroll target at each zoom of the two views: where it settled (the
  // notes' rows centred), and how far it went from there.
  struct View
  {
    bool seen = false;
    double home = 0.0, furthest = 0.0;
  } whole, close;
  float deepest = 0.0f;
  int notesAtDeepest = -1;
  const auto began = juce::Time::getMillisecondCounterHiRes();
  while (!finished && juce::Time::getMillisecondCounterHiRes() - began < 30000.0)
  {
    juce::MessageManager::getInstance()->runDispatchLoopUntil(2);
    const double y = roll.getScrollTarget().y;
    if (playing.size() < 4)
    {
      // The whole song's view until its play ended, the close one after.
      auto &view = playing.size() < 2 ? whole : close;
      if (playing.size() == 2 && roll.getPixelsPerSecond() < 50.0f)
        continue; // between the two
      if (!view.seen)
        view.home = y;
      view.seen = true;
      view.furthest = std::max(view.furthest, std::abs(y - view.home));
    }
    else if (roll.getPixelsPerSecond() > deepest)
    {
      // The zoom, after the second play: its deepest view.
      deepest = roll.getPixelsPerSecond();
      notesAtDeepest = static_cast<int>(roll.noteCentresInView().size());
    }
  }
  CHECK(finished);
  std::printf("the test's scroll: %.0f and %.0f points from the notes' rows at the most (a quarter of the "
              "view is %.0f); its zoom's deepest view, %.1f points a second, has %d notes\n",
              whole.furthest, close.furthest, reach, static_cast<double>(deepest), notesAtDeepest);
  for (const auto &view : {whole, close})
  {
    CHECK(view.seen);
    CHECK(view.furthest <= reach + 8.0); // a tick or two past it
    CHECK(view.furthest >= reach - 8.0); // and it does scroll that far
  }
  // The song's middle is a break (25 to 39 s): 8 s about it have no note.
  CHECK(deepest > 100.0f);
  CHECK(notesAtDeepest >= 3);
  roll.setFrameMonitorShown(false);
}

// 2026-12-03: a log of the wheel by hand (the frame monitor's input_*.jsonl)
// played again by the frame rate test - each event with its deltas, pointer
// and held keys, in the log's parts (a pause of a second or more between
// them), the view zoomed as the log says it was before each part.
void theTestReplaysARecordedWheel()
{
  Fixture f;
  auto &roll = f.roll;
  roll.setPixelsPerSecond(100.0f);
  roll.setScrollX(1000.0);
  const double scrollY = roll.getScrollY();
  const float semitone = roll.getPixelsPerSemitone();

  // The log: scrolling with the whole song in view (2 of its events at one
  // time), then Cmd and the wheel zooming in, then - zoomed further by
  // something the log does not have - scrolling close in.
  const auto folder = juce::File(juce::SystemStats::getEnvironmentVariable("PITCHNET_FRAMES_DIR", {}));
  const auto log = folder.getChildFile("recorded_input.jsonl");
  const char *recorded[] = {
      R"({"kind":"wheel","dx":0.0,"dy":-0.02,"smooth":true,"inertial":false,"reversed":false,"x":640,"y":300,"mods":"","pps":10.0,"ppsY":30.0,"t":3.000})",
      R"({"kind":"wheel","dx":0.0,"dy":-0.03,"smooth":true,"inertial":false,"reversed":false,"x":640,"y":300,"mods":"","pps":10.0,"ppsY":30.0,"t":3.050})",
      R"({"kind":"wheel","dx":0.0,"dy":-0.01,"smooth":true,"inertial":true,"reversed":false,"x":640,"y":300,"mods":"","pps":10.0,"ppsY":30.0,"t":3.050})",
      R"({"kind":"wheel","dx":0.0,"dy":0.015,"smooth":true,"inertial":true,"reversed":false,"x":640,"y":300,"mods":"","pps":10.0,"ppsY":30.0,"t":3.100})",
      R"({"kind":"wheel","dx":0.0,"dy":0.5,"smooth":true,"inertial":false,"reversed":false,"x":500,"y":320,"mods":"cmd","pps":11.5,"ppsY":30.0,"t":4.600})",
      R"({"kind":"wheel","dx":0.0,"dy":0.5,"smooth":true,"inertial":false,"reversed":false,"x":500,"y":320,"mods":"cmd","pps":13.2,"ppsY":30.0,"t":4.650})",
      R"({"kind":"wheel","dx":-0.05,"dy":0.0,"smooth":true,"inertial":false,"reversed":false,"x":450,"y":230,"mods":"","pps":150.0,"ppsY":40.0,"t":6.000})",
      R"({"kind":"wheel","dx":0.0,"dy":0.04,"smooth":true,"inertial":false,"reversed":false,"x":450,"y":230,"mods":"shift","pps":150.0,"ppsY":40.0,"t":6.100})",
      R"({"kind":"pinch","scale":1.0,"x":450,"y":230,"mods":"","pps":150.0,"ppsY":40.0,"t":8.000})",
  };
  juce::String text;
  for (const char *line : recorded)
    text << line << "\n";
  CHECK(log.replaceWithText(text));

  auto events = FrameRateScript::readReplay(log);
  CHECK(events.size() == 9);
  CHECK(near(events[1].seconds, 3.05) && near(events[1].deltaY, -0.03, 1.0e-6));
  CHECK(events[2].inertial && !events[1].inertial && events[2].smooth);
  CHECK(events[4].mods.isCommandDown() && !events[4].mods.isShiftDown());
  CHECK(events[7].mods.isShiftDown() && !events[7].mods.isCommandDown());
  CHECK(events[6].position == juce::Point<float>(450.0f, 230.0f));
  CHECK(near(events[6].pixelsPerSecond, 150.0) && near(events[6].pixelsPerSemitone, 40.0));
  CHECK(events[8].pinch && !events[7].pinch);

  bool finished = false;
  FrameRateScript::Hooks hooks;
  hooks.finished = [&] { finished = true; };
  FrameRateScript script(roll, hooks);
  script.setReplay(events, true);
  script.setDurationScale(0.5);
  script.start();
  const auto began = juce::Time::getMillisecondCounterHiRes();
  while (!finished && juce::Time::getMillisecondCounterHiRes() - began < 20000.0)
    juce::MessageManager::getInstance()->runDispatchLoopUntil(4);
  CHECK(finished);

  // The log's 4 parts, alone (none of the test's own moves), each as long
  // as its events took.
  const auto result = juce::JSON::parse(script.getResultFile());
  CHECK(static_cast<bool>(result["completed"]));
  const auto *stretches = result["stretches"].getArray();
  CHECK(stretches != nullptr && stretches->size() == 4);
  const char *names[] = {"replay-1-scroll", "replay-2-zoom", "replay-3-scroll", "replay-4-zoom"};
  const int inputs[] = {4, 2, 2, 1};
  const double seconds[] = {0.5 * 0.35, 0.5 * 0.3, 0.5 * 0.35, 0.5 * 0.25};
  for (int i = 0; i < 4; ++i)
  {
    const auto &stretch = (*stretches)[i];
    CHECK(stretch["stretch"].toString() == names[i]);
    CHECK(static_cast<int>(stretch["inputs"]) == inputs[i]);
    CHECK(near(static_cast<double>(stretch["seconds"]), seconds[i], 0.06));
  }
  // The whole song in view for the first part (a zoom further out than
  // there is), the log's zoom for the third.
  CHECK(static_cast<double>((*stretches)[0]["visibleSeconds"]) > 55.0);
  CHECK(near(static_cast<double>((*stretches)[2]["visibleSeconds"]),
             roll.getVisibleContentWidth() / 150.0, 0.05));

  // What the roll was sent, by its own record of it: the log's events in
  // order, each scrolling its own amount (the 2 at one time too).
  // (Written out as the monitor is closed.)
  const auto sentFile = roll.getFrameMonitor()->getInputLogFile();
  roll.setFrameMonitorShown(false);
  const auto sent = logLines(sentFile);
  CHECK(sent.size() == 9);
  const auto at = [&](int i) { return juce::JSON::parse(sent[i]); };
  const float whole = static_cast<float>(roll.getVisibleContentWidth() / 60.0);
  for (int i = 0; i < 4; ++i)
  {
    CHECK(near(static_cast<double>(at(i)["dy"]), events[static_cast<size_t>(i)].deltaY, 1.0e-6));
    CHECK(near(static_cast<double>(at(i)["scrolledY"]),
               -200.0 * events[static_cast<size_t>(i)].deltaY, 0.011));
    CHECK(near(static_cast<double>(at(i)["pps"]), whole, 0.02));
    CHECK(near(static_cast<double>(at(i)["ppsY"]), 30.0, 0.01));
    CHECK(static_cast<int>(at(i)["x"]) == 640 && static_cast<int>(at(i)["y"]) == 300);
  }
  CHECK(static_cast<bool>(at(2)["inertial"]) && !static_cast<bool>(at(1)["inertial"]));
  // The 2 the log has at one time went out together.
  CHECK(script.mostReplayedAtOnce() >= 2);
  // The zoom began where the first part left the view, and zoomed in twice.
  CHECK(at(4)["mods"].toString() == "cmd" && at(5)["mods"].toString() == "cmd");
  CHECK(static_cast<double>(at(4)["pps"]) > whole + 1.0);
  CHECK(static_cast<double>(at(5)["pps"]) > static_cast<double>(at(4)["pps"]) + 1.0);
  CHECK(near(static_cast<double>(at(5)["ppsY"]), 30.0, 0.01));
  // Close in as the log: sideways by the wheel's own delta, then by shift.
  CHECK(near(static_cast<double>(at(6)["pps"]), 150.0, 0.01) &&
        near(static_cast<double>(at(6)["ppsY"]), 40.0, 0.01));
  CHECK(near(static_cast<double>(at(6)["scrolledX"]), 10.0, 0.011) &&
        near(static_cast<double>(at(6)["scrolledY"]), 0.0));
  CHECK(at(7)["mods"].toString() == "shift");
  CHECK(near(static_cast<double>(at(7)["scrolledX"]), -8.0, 0.011));
  CHECK(at(8)["kind"].toString() == "pinch");
  CHECK(near(static_cast<double>(at(8)["pps"]), 150.0, 0.01)); // left as the third part's

  // The view as it was.
  CHECK(roll.getPixelsPerSecond() == 100.0f && roll.getPixelsPerSemitone() == semitone);
  CHECK(roll.getScrollX() == 1000.0 && roll.getScrollY() == scrollY);

  // After the test's own moves otherwise: 7 stretches and the log's 4.
  finished = false;
  FrameRateScript both(roll, hooks);
  both.setReplay(events);
  both.setDurationScale(0.04);
  both.start();
  const auto bothBegan = juce::Time::getMillisecondCounterHiRes();
  while (!finished && juce::Time::getMillisecondCounterHiRes() - bothBegan < 20000.0)
    juce::MessageManager::getInstance()->runDispatchLoopUntil(4);
  CHECK(finished);
  const auto bothResult = juce::JSON::parse(both.getResultFile());
  const auto *all = bothResult["stretches"].getArray();
  CHECK(all != nullptr && all->size() == 11);
  CHECK((*all)[6]["stretch"].toString() == "zoom");
  CHECK((*all)[7]["stretch"].toString() == "replay-1-scroll");
  CHECK(roll.getPixelsPerSecond() == 100.0f && roll.getPixelsPerSemitone() == semitone);
  roll.setFrameMonitorShown(false);

  // A log that says where the view was before each event (since 2026-12-03:
  // the replay of one that did not began each part where the part before
  // had left the view, and zoomed in to half a second of no notes where the
  // user had 8 s of them): each part begins there. Without the scroll down
  // the rows (a log worked out from an older one), on the notes' rows.
  const char *placed[] = {
      R"({"kind":"wheel","dx":0.0,"dy":-0.02,"smooth":true,"inertial":false,"reversed":false,"x":640,"y":300,"mods":"","pps":40.0,"ppsY":25.0,"pps0":40.0,"ppsY0":25.0,"scrollX0":600.0,"scrollY0":120.0,"t":1.000})",
      R"({"kind":"wheel","dx":0.0,"dy":-0.02,"smooth":true,"inertial":false,"reversed":false,"x":640,"y":300,"mods":"","pps":40.0,"ppsY":25.0,"pps0":40.0,"ppsY0":25.0,"scrollX0":600.0,"scrollY0":124.0,"t":1.050})",
      R"({"kind":"wheel","dx":0.0,"dy":0.5,"smooth":true,"inertial":false,"reversed":false,"x":500,"y":320,"mods":"cmd","pps":103.5,"ppsY":25.0,"pps0":90.0,"scrollX0":2000.0,"t":3.000})",
      R"({"kind":"wheel","dx":0.0,"dy":0.5,"smooth":true,"inertial":false,"reversed":false,"x":500,"y":320,"mods":"cmd","pps":119.0,"ppsY":25.0,"pps0":103.5,"scrollX0":2100.0,"t":3.050})",
      R"({"kind":"wheel","dx":0.0,"dy":-0.02,"smooth":true,"inertial":false,"reversed":false,"x":640,"y":300,"mods":"","pps":90.0,"ppsY":150.0,"pps0":90.0,"ppsY0":150.0,"scrollX0":450.0,"t":5.000})",
      R"({"kind":"wheel","dx":0.0,"dy":-0.02,"smooth":true,"inertial":false,"reversed":false,"x":640,"y":300,"mods":"","pps":90.0,"ppsY":150.0,"pps0":90.0,"ppsY0":150.0,"scrollX0":450.0,"t":5.050})",
  };
  // And how large the view was: the first part's as it is here, the
  // second's another.
  const juce::String sameView = ",\"viewW\":" + juce::String(roll.getVisibleContentWidth()) +
                                ",\"viewH\":" + juce::String(roll.getVisibleContentHeight()) + "}";
  text.clear();
  for (int i = 0; i < 6; ++i)
    text << juce::String(placed[i]).dropLastCharacters(1)
         << (i < 2 ? sameView : juce::String(",\"viewW\":5000,\"viewH\":100}")) << "\n";
  CHECK(log.replaceWithText(text));
  events = FrameRateScript::readReplay(log);
  CHECK(events.size() == 6);
  CHECK(events[0].viewWidth == roll.getVisibleContentWidth() &&
        events[0].viewHeight == roll.getVisibleContentHeight());
  CHECK(events[2].viewWidth == 5000 && events[2].viewHeight == 100);
  CHECK(near(events[0].pixelsPerSecondBefore, 40.0) && near(events[0].scrollXBefore, 600.0) &&
        near(events[0].scrollYBefore, 120.0) && near(events[0].pixelsPerSemitoneBefore, 25.0));
  CHECK(near(events[2].pixelsPerSecondBefore, 90.0) && events[2].scrollYBefore < 0.0 &&
        events[2].pixelsPerSemitoneBefore < 0.0);
  finished = false;
  FrameRateScript there(roll, hooks);
  there.setReplay(events, true);
  there.setDurationScale(0.5);
  there.start();
  const auto thereBegan = juce::Time::getMillisecondCounterHiRes();
  while (!finished && juce::Time::getMillisecondCounterHiRes() - thereBegan < 20000.0)
    juce::MessageManager::getInstance()->runDispatchLoopUntil(4);
  CHECK(finished);
  const auto placedFile = roll.getFrameMonitor()->getInputLogFile();
  roll.setFrameMonitorShown(false);
  const auto went = logLines(placedFile);
  CHECK(went.size() == 6);
  const auto was = [&](int i, const char *what) { return static_cast<double>(juce::JSON::parse(went[i])[what]); };
  // The first part: the log's zoom, both ways, and its scroll, both ways.
  CHECK(near(was(0, "pps0"), 40.0, 1.0e-3) && near(was(0, "ppsY0"), 25.0, 1.0e-3));
  CHECK(near(was(0, "scrollX0"), 600.0, 1.0e-3) && near(was(0, "scrollY0"), 120.0, 1.0e-3));
  CHECK(near(was(1, "scrollY0"), 124.0, 1.0e-3)); // the first event's 4 points on
  // The second: its zoom and its place along the song; down the rows, where
  // the most notes of that stretch of the song are in view (2026-12-03: the
  // middle of the song's lowest and highest note until then - with rows 52
  // points high, as the user had them, two or three are in view and the
  // notes were mostly not on those).
  CHECK(near(was(2, "pps0"), 90.0, 1.0e-3) && near(was(2, "scrollX0"), 2000.0, 1.0e-3));
  CHECK(near(was(2, "ppsY0"), 25.0, 1.0e-3));
  CHECK(was(2, "pps") > 90.0 + 1.0); // and zoomed in from there
  // The third, with rows 150 points high: the same.
  CHECK(near(was(4, "pps0"), 90.0, 1.0e-3) && near(was(4, "ppsY0"), 150.0, 1.0e-3) &&
        near(was(4, "scrollX0"), 450.0, 1.0e-3));
  const auto notesInViewAt = [&](double scrollY)
  {
    roll.setScrollY(scrollY);
    roll.followScrollBarsNow();
    return static_cast<int>(roll.noteCentresInView().size());
  };
  for (const int part : {2, 4})
  {
    roll.setPixelsPerSemitone(static_cast<float>(was(part, "ppsY0")));
    roll.setPixelsPerSecond(90.0f);
    roll.setScrollX(was(part, "scrollX0"));
    int most = 0;
    for (double y = 0.0; y < 128.0 * was(part, "ppsY0"); y += 2.0)
      most = std::max(most, notesInViewAt(y));
    const int there = notesInViewAt(was(part, "scrollY0"));
    roll.setScrollY(0.0);
    CHECK(roll.centerOnCurrentPitchRange());
    roll.followScrollBarsNow();
    const int atTheMiddleOfTheRange = static_cast<int>(roll.noteCentresInView().size());
    std::printf("a replayed part with rows %.0f points high: %d notes in view where it was put, %d at "
                "the most anywhere down the rows, %d at the middle of the song's range\n",
                was(part, "ppsY0"), there, most, atTheMiddleOfTheRange);
    CHECK(most > 0 && there >= most - 1);
    if (part == 4)
      CHECK(atTheMiddleOfTheRange < there); // which is why
  }
  // The result says which part was recorded in a view of another size.
  const auto placedResult = juce::JSON::parse(there.getResultFile());
  const auto *placedParts = placedResult["stretches"].getArray();
  CHECK(placedParts != nullptr && placedParts->size() == 3);
  if (placedParts != nullptr && placedParts->size() == 3)
  {
    CHECK(!(*placedParts)[0].hasProperty("viewRecorded") && !(*placedParts)[0].hasProperty("viewNow"));
    CHECK((*placedParts)[1]["viewRecorded"].toString() == "5000 x 100");
    CHECK((*placedParts)[1]["viewNow"].toString() ==
          juce::String(roll.getVisibleContentWidth()) + " x " + juce::String(roll.getVisibleContentHeight()));
  }
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getChildFile("FrameMonitorTests")
                          .getNonexistentSibling();
  CHECK(folder.createDirectory());
  setenv("PITCHNET_FRAMES_DIR", folder.getFullPathName().toRawUTF8(), 1);
  CoordinateMapper::setMinPixelsPerSecond(1.0f); // the standalone's

  everyRefreshHeard();
  aBusyMainThreadDropsRefreshes();
  aStallSaysWhereItsTimeWent();
  aStallSaysWhatTheMouseTook();
  theMonitorCountsTheRollsPaints();
  theMonitorCountsTheBodies();
  theMonitorCountsTheBodiesPicture();
  theRollRecordsItsInput();
  wheelEventsBeforeTheViewFollowsAddUp();
  theTestRunsItsMoves();
  theTestStaysOnTheNotes();
  theTestReplaysARecordedWheel();

  CoordinateMapper::setMinPixelsPerSecond(MIN_PIXELS_PER_SECOND);
  std::printf("FrameMonitorTests: all passed\n");
  return 0;
}
