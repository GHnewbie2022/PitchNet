// 2026-12-03 (the user: with the whole song in view, playback and the
// pointer stuttered - "ZOOM OUT 到最大 顯示所有音符的時候…卡卡的"): a repaint
// of part of the view works out only the notes, the stretch of pitch curve
// and the breaths that reach it (PaintCulling.h). The picture is the one
// drawn with everything worked out, a strip as the playhead repaints it and
// the whole view alike; and a strip costs a fraction of what it did. The
// real PianoRollComponent on a 4-minute song.
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/UI/PianoRoll/BodyLayer.h"
#include "../Source/UI/PianoRoll/PaintCulling.h"
#include "../Source/UI/PianoRoll/VisualWaveformEnvelope.h"
#include "../Source/Audio/BreathNotes.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/UI/Theme.h"
#include "TestAssert.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

namespace
{
constexpr int kFrames = 20685; // 240 s

// A note every 60 frames (0.7 s), 45 frames long, each a tone swelling and
// fading with a wavering pitch line; a breath before every sixth.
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
  std::mt19937 random(3);
  int index = 0;
  for (int start = 100; start + 45 < kFrames; start += 60, ++index)
  {
    const float midi = 57.0f + static_cast<float>(random() % 12);
    project.addNote(Note(start, start + 45, midi));
    for (int frame = start; frame < start + 45; ++frame)
    {
      audio.f0[static_cast<size_t>(frame)] =
          midiToFreq(midi + 0.4f * std::sin(static_cast<float>(frame) * 0.4f));
      audio.voicedMask[static_cast<size_t>(frame)] = true;
    }
    if (index % 6 == 0)
    {
      for (int frame = start - 12; frame < start - 4; ++frame)
        audio.breathSibilance[static_cast<size_t>(frame)] = breathsibilance::Breath;
      for (int s = (start - 12) * HOP_SIZE; s < (start - 4) * HOP_SIZE; ++s)
        samples[s] = 0.05f * (static_cast<float>(random() % 2001) / 1000.0f - 1.0f);
    }
    const int first = start * HOP_SIZE;
    const int last = (start + 45) * HOP_SIZE;
    const float hz = midiToFreq(midi);
    const float level = 0.2f + 0.7f * static_cast<float>(random() % 100) / 100.0f;
    for (int s = first; s < last; ++s)
    {
      const float shape = std::sin(3.14159265f * static_cast<float>(s - first) /
                                   static_cast<float>(last - first));
      samples[s] = level * shape *
                   std::sin(6.2831853f * hz * static_cast<float>(s) / static_cast<float>(SAMPLE_RATE));
    }
  }
  audio.rawF0 = audio.f0;
  audio.denseF0 = audio.f0;
  audio.originalWaveform = audio.waveform;
}

juce::Image shot(PianoRollComponent &roll, juce::Rectangle<int> area)
{
  return roll.createComponentSnapshot(area, true, 2.0f); // a Retina screen's
}

bool sameImage(const juce::Image &a, const juce::Image &b)
{
  if (a.getWidth() != b.getWidth() || a.getHeight() != b.getHeight())
    return false;
  for (int y = 0; y < a.getHeight(); ++y)
    for (int x = 0; x < a.getWidth(); ++x)
      if (a.getPixelAt(x, y) != b.getPixelAt(x, y))
        return false;
  return true;
}

// `area` drawn with every layer culled to it, and with nothing culled.
bool drawnAlike(PianoRollComponent &roll, juce::Rectangle<int> area)
{
  paintculling::enabled() = true;
  const auto culled = shot(roll, area);
  paintculling::enabled() = false;
  const auto whole = shot(roll, area);
  paintculling::enabled() = true;
  return sameImage(culled, whole);
}

// The playhead's strip (PianoRollComponent::setCursorTime: 5 points wide)
// at `x`, the median of 9 repaints in milliseconds.
double stripMs(PianoRollComponent &roll, int x)
{
  std::vector<double> ms;
  for (int k = 0; k < 9; ++k)
  {
    const auto began = std::chrono::steady_clock::now();
    (void)shot(roll, {x, 0, 5, roll.getHeight()});
    ms.push_back(std::chrono::duration<double, std::milli>(
                     std::chrono::steady_clock::now() - began).count());
  }
  std::sort(ms.begin(), ms.end());
  return ms[ms.size() / 2];
}

void theWholeSongInView()
{
  Project project;
  fillSong(project);
  PitchUndoManager history;
  PianoRollComponent roll;
  roll.setSize(1400, 700);
  CoordinateMapper::setMinPixelsPerSecond(1.0f); // the standalone's
  roll.setProject(&project);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(false);
  roll.setEditMode(EditMode::Select);
  roll.centerOnPitchRange(55.0f, 70.0f);
  roll.zoomToFullLength();
  CHECK(roll.getPixelsPerSecond() < 6.0f); // every note in view
  CHECK(breathnotes::place(project).size() == 58); // a breath before every sixth note
  const int left = PianoRollComponent::pianoKeysWidth;
  const int right = roll.getWidth() - APP_SCROLLBAR_THICKNESS;

  // Strips across the view, at its edges and between: the same picture.
  for (const int x : {left, left + 1, left + 137, 700, 701, 1033, right - 5})
    CHECK(drawnAlike(roll, {x, 0, 5, roll.getHeight()}));
  // Wider areas (a note's hover, a box being dragged) and the whole view.
  CHECK(drawnAlike(roll, {400, 0, 90, roll.getHeight()}));
  CHECK(drawnAlike(roll, {left, 200, 300, 250}));
  CHECK(drawnAlike(roll, roll.getLocalBounds()));

  // A strip works out a few notes, not 345: many times quicker. Measured
  // with every note summing its own stretch of the recording, as when this
  // was written, and with the sums shared (2026-12-03), where working a
  // note out costs a fifth of that and leaving it out saves less.
  // (The bodies drawn one by one, as when this was written. From their one
  // picture - BodyLayer.h, 2026-12-03 - a strip asks the digest about the
  // whole column of tiles under it, 256 points wide: more notes worked out
  // than the strip's own, fewer than all.)
  for (const bool layered : {false, true})
    for (const bool shared : {false, true})
    {
      bodylayer::enabled() = layered;
      VisualWaveformEnvelope::sharing() = shared;
      paintculling::enabled() = false;
      const double before = stripMs(roll, 700);
      paintculling::enabled() = true;
      const double now = stripMs(roll, 700);
      std::printf("whole song in view, a playhead strip, %s, %s: %.2f ms with every "
                  "note worked out, %.2f ms now\n",
                  layered ? "the bodies from their picture" : "the bodies one by one",
                  shared ? "sums shared" : "each note its own sums", before, now);
      if (layered)
        CHECK(now < before);
      else
        CHECK(now * (shared ? 2.0 : 3.0) < before);
    }
  bodylayer::enabled() = true;

  // Nearer in: the same picture too.
  roll.setPixelsPerSecond(300.0f);
  roll.setScrollX(120.0 * 300.0);
  for (const int x : {left, 512, 700, right - 5})
    CHECK(drawnAlike(roll, {x, 0, 5, roll.getHeight()}));
  CHECK(drawnAlike(roll, roll.getLocalBounds()));

  CoordinateMapper::setMinPixelsPerSecond(MIN_PIXELS_PER_SECOND);
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  theWholeSongInView();
  std::printf("PaintCullingTests: all passed\n");
  return 0;
}
