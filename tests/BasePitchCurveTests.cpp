// 2026-12-03 (the user: an edge of a note dragged with the main tool moves in
// jumps, and the frames drop; measured on his 4 minute song, 11 frames a
// second - every step of the pointer worked out the whole song's base curve
// four times, 10 ms each): BasePitchCurve::generateForNotes keeps the curves
// it worked out last, and for notes that differ from a kept list along a
// short stretch works out that stretch alone. The curve is the same to the
// bit as with all of it worked out, whatever came before: an edge moved step
// by step, a note's pitch changed, a note cut in two, notes removed, the last
// note made longer (the curve itself longer), lists far apart in turn (the
// notes as edited, the notes at their unedited pitch), calls from two
// threads at once. And a step is cheaper for it.
// The same night the notes' step function, written a millisecond at a time
// with a comparison at each, came to be written a note's run at a time: the
// curve is the same to the bit as the one worked out the way it was before
// (asItWas, the loops as they were), for songs and for lists no song has
// (notes of no length, notes over one another, many on one frame, out of
// order, before the start).
#include "../Source/Utils/BasePitchCurve.h"
#include "../Source/Utils/Constants.h"
#include "TestAssert.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <thread>
#include <vector>

namespace
{
using Notes = std::vector<BasePitchCurve::NoteSegment>;

// A song: notes 0.1 to 0.8 s long, some touching the next, some after a rest.
Notes song(int count, unsigned seed)
{
  std::mt19937 random(seed);
  std::uniform_int_distribution<int> length(9, 70), rest(0, 30), pitch(48, 76);
  std::uniform_int_distribution<int> touching(0, 2);
  Notes notes;
  int frame = 20;
  for (int i = 0; i < count; ++i)
  {
    const int frames = length(random);
    notes.push_back({frame, frame + frames, static_cast<float>(pitch(random)) + 0.01f * static_cast<float>(i % 37)});
    frame += frames + (touching(random) == 0 ? 0 : rest(random));
  }
  return notes;
}

int framesOf(const Notes &notes) { return notes.back().endFrame + 40; }

std::vector<float> whole(const Notes &notes, int totalFrames)
{
  BasePitchCurve::keepCurves(false);
  auto curve = BasePitchCurve::generateForNotes(notes, totalFrames);
  BasePitchCurve::keepCurves(true);
  return curve;
}

bool sameBits(const std::vector<float> &a, const std::vector<float> &b)
{
  return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

// The curve as generateForNotes worked it out before 2026-12-03: the step
// function a millisecond at a time, all of it convolved, read at each frame.
std::vector<float> asItWas(const Notes &notes, int totalFrames)
{
  if (notes.empty() || totalFrames <= 0)
    return {};
  auto sortedNotes = notes;
  std::sort(sortedNotes.begin(), sortedNotes.end(),
            [](const BasePitchCurve::NoteSegment &a, const BasePitchCurve::NoteSegment &b) {
              if (a.startFrame != b.startFrame)
                return a.startFrame < b.startFrame;
              return a.endFrame < b.endFrame;
            });
  double msPerFrame = 1000.0 * HOP_SIZE / SAMPLE_RATE;
  int lastEndFrame = 0;
  for (const auto &n : sortedNotes)
    lastEndFrame = std::max(lastEndFrame, n.endFrame);
  double lastNoteEndSec = lastEndFrame * msPerFrame / 1000.0;
  int totalMs = static_cast<int>(std::round(1000.0 * (lastNoteEndSec + BasePitchCurve::smoothWindowSec()))) + 1;
  std::vector<double> initValues(totalMs, 0.0);
  struct NoteInSeconds
  {
    double start;
    double end;
    float midiNote;
  };
  std::vector<NoteInSeconds> noteArray;
  for (const auto &note : sortedNotes)
  {
    double startSec = note.startFrame * msPerFrame / 1000.0;
    double endSec = note.endFrame * msPerFrame / 1000.0;
    noteArray.push_back({startSec, endSec, note.midiNote});
  }
  int noteIndex = 0;
  for (int i = 0; i < totalMs; ++i)
  {
    const double time = 0.001 * i;
    initValues[i] = noteArray[noteIndex].midiNote;
    if (noteIndex < static_cast<int>(noteArray.size()) - 1 &&
        time > 0.5 * (noteArray[noteIndex].end + noteArray[noteIndex + 1].start))
    {
      noteIndex++;
    }
  }
  const auto &kernel = BasePitchCurve::getCosineKernel();
  const int kernelSize = static_cast<int>(kernel.size());
  std::vector<double> smoothedMs(static_cast<size_t>(totalMs), 0.0);
  for (int i = 0; i < totalMs; ++i)
  {
    double sum = 0.0;
    for (int j = 0; j < kernelSize; ++j)
    {
      int srcIdx = std::max(0, std::min(i - kernelSize / 2 + j, totalMs - 1));
      sum += initValues[static_cast<size_t>(srcIdx)] * kernel[static_cast<size_t>(j)];
    }
    smoothedMs[static_cast<size_t>(i)] = sum;
  }
  std::vector<float> result(totalFrames);
  for (int frame = 0; frame < totalFrames; ++frame)
  {
    double ms = frame * msPerFrame;
    int msIdx = static_cast<int>(ms);
    double frac = ms - msIdx;
    if (msIdx + 1 < totalMs)
      result[frame] = static_cast<float>(smoothedMs[msIdx] * (1.0 - frac) + smoothedMs[msIdx + 1] * frac);
    else if (msIdx < totalMs)
      result[frame] = static_cast<float>(smoothedMs[msIdx]);
    else
      result[frame] = static_cast<float>(smoothedMs.back());
  }
  return result;
}

// The step function written a run at a time gives the curve it gave written
// a millisecond at a time.
void theCurveIsTheOneItWas()
{
  std::vector<Notes> lists;
  for (unsigned seed = 1; seed <= 6; ++seed)
    lists.push_back(song(40 + 90 * static_cast<int>(seed), seed));
  // No song has these: where a run ends is found by the comparison alone.
  std::mt19937 random(5);
  for (int round = 0; round < 60; ++round)
  {
    std::uniform_int_distribution<int> count(1, 60), start(-30, 900), length(-3, 60), pitch(40, 80);
    std::uniform_int_distribution<int> kind(0, 3);
    Notes notes;
    const int n = count(random);
    const int piledAt = start(random);
    for (int i = 0; i < n; ++i)
    {
      int from = start(random), frames = length(random);
      switch (kind(random))
      {
      case 0: // many on one frame, no length: a note a millisecond at the most
        from = piledAt;
        frames = 0;
        break;
      case 1: // one frame apart
        from = piledAt + i;
        frames = 1;
        break;
      default:
        break;
      }
      notes.push_back({from, from + frames, static_cast<float>(pitch(random)) + 0.5f * static_cast<float>(i % 2)});
    }
    lists.push_back(notes);
  }
  lists.push_back({{0, 0, 60.0f}});
  lists.push_back({{5, 5, 60.0f}, {5, 5, 62.0f}, {5, 5, 64.0f}});
  lists.push_back({{100, 200, 60.0f}, {0, 50, 70.0f}, {40, 120, 65.0f}});
  int wrongWhole = 0, wrongKept = 0;
  for (const auto &notes : lists)
  {
    int frames = 40;
    for (const auto &note : notes)
      frames = std::max(frames, note.endFrame + 40);
    for (const int totalFrames : {frames, frames / 2 + 1, frames + 500})
    {
      const auto was = asItWas(notes, totalFrames);
      if (!sameBits(whole(notes, totalFrames), was))
        ++wrongWhole;
      if (!sameBits(BasePitchCurve::generateForNotes(notes, totalFrames), was))
        ++wrongKept;
    }
  }
  if (wrongWhole != 0 || wrongKept != 0)
    std::fprintf(stderr, "the curve differs from the one it was: %d whole, %d kept, of %d lists\n", wrongWhole, wrongKept,
                 static_cast<int>(lists.size()));
  CHECK(wrongWhole == 0);
  CHECK(wrongKept == 0);
}

// A sequence of lists, each worked out with the curves kept from those
// before it, against each worked out whole on its own.
void sameAsWhole(const std::vector<Notes> &lists, int totalFrames, const char *what)
{
  std::vector<std::vector<float>> alone;
  for (const auto &notes : lists)
    alone.push_back(whole(notes, totalFrames));
  BasePitchCurve::keepCurves(true); // nothing kept
  for (size_t i = 0; i < lists.size(); ++i)
  {
    const auto kept = BasePitchCurve::generateForNotes(lists[i], totalFrames);
    if (!sameBits(kept, alone[i]))
    {
      std::fprintf(stderr, "%s: list %d differs from the curve worked out whole\n", what, static_cast<int>(i));
      CHECK(sameBits(kept, alone[i]));
    }
  }
}

void theKeptCurveIsTheWholeOne()
{
  const auto notes = song(600, 7);
  const int totalFrames = framesOf(notes);

  // An edge dragged: a note's end in and out a frame at a time, the notes as
  // they were worked out between the steps (as a drag restores them).
  {
    std::vector<Notes> lists;
    for (const int at : {0, 1, 299, 598, 599})
      for (int step = 1; step <= 6; ++step)
      {
        lists.push_back(notes);
        auto moved = notes;
        moved[static_cast<size_t>(at)].endFrame -= std::min(step, moved[static_cast<size_t>(at)].endFrame - moved[static_cast<size_t>(at)].startFrame - 1);
        lists.push_back(moved);
        auto begun = notes;
        begun[static_cast<size_t>(at)].startFrame += std::min(step, 5);
        lists.push_back(begun);
      }
    sameAsWhole(lists, totalFrames, "an edge dragged");
  }
  // The last note longer and shorter: the curve's own length changes.
  {
    std::vector<Notes> lists;
    for (const int more : {0, 3, 9, 30, 9, 0, -4, 0})
    {
      auto moved = notes;
      moved.back().endFrame += more;
      lists.push_back(moved);
    }
    sameAsWhole(lists, totalFrames + 40, "the last note's end");
  }
  // Pitches changed, notes cut in two, notes removed, at random; and every
  // few steps the same notes at other pitches throughout (the unedited
  // base), then back.
  {
    std::mt19937 random(11);
    std::uniform_int_distribution<int> which(0, 599), what(0, 3), by(-7, 7);
    std::vector<Notes> lists;
    auto now = notes;
    for (int step = 0; step < 120; ++step)
    {
      const auto at = static_cast<size_t>(which(random)) % now.size();
      switch (what(random))
      {
      case 0:
        now[at].midiNote += 0.25f * static_cast<float>(by(random));
        break;
      case 1:
        if (now[at].endFrame - now[at].startFrame > 8)
        {
          const int middle = (now[at].startFrame + now[at].endFrame) / 2;
          auto second = now[at];
          second.startFrame = middle;
          second.midiNote += 1.0f;
          now[at].endFrame = middle;
          now.insert(now.begin() + static_cast<long>(at) + 1, second);
        }
        break;
      case 2:
        if (now.size() > 300 && at + 1 < now.size())
          now.erase(now.begin() + static_cast<long>(at));
        break;
      default:
        now[at].startFrame += now[at].endFrame - now[at].startFrame > 6 ? 2 : 0;
        break;
      }
      lists.push_back(now);
      if (step % 5 == 0)
      {
        auto unedited = now;
        for (size_t i = 0; i < unedited.size(); ++i)
          unedited[i].midiNote = std::round(unedited[i].midiNote) + (i % 3 == 0 ? 0.3f : 0.0f);
        lists.push_back(unedited);
        lists.push_back(now);
      }
    }
    sameAsWhole(lists, totalFrames, "edits at random");
  }
  // More lists far apart than are kept, in turn.
  {
    std::vector<Notes> lists;
    for (int round = 0; round < 3; ++round)
      for (unsigned seed = 21; seed < 28; ++seed)
        lists.push_back(song(600, seed));
    int frames = 0;
    for (const auto &list : lists)
      frames = std::max(frames, framesOf(list));
    sameAsWhole(lists, frames, "lists far apart");
  }
  // One note, and a song of one note moved.
  {
    std::vector<Notes> lists;
    for (int start = 0; start < 12; ++start)
      lists.push_back({{start * 3, 200, 60.0f}});
    sameAsWhole(lists, 260, "one note");
  }
}

// Two threads working curves out at once: each its own, the same as alone.
void twoThreadsAtOnce()
{
  const auto notes = song(300, 3);
  const int totalFrames = framesOf(notes);
  std::vector<Notes> lists;
  for (int step = 0; step < 40; ++step)
  {
    auto moved = notes;
    moved[static_cast<size_t>(step * 7)].endFrame -= 1 + step % 3;
    lists.push_back(moved);
  }
  std::vector<std::vector<float>> alone;
  for (const auto &list : lists)
    alone.push_back(whole(list, totalFrames));
  BasePitchCurve::keepCurves(true);
  int wrong[2] = {0, 0};
  const auto work = [&](int thread)
  {
    for (int round = 0; round < 4; ++round)
      for (size_t i = static_cast<size_t>(thread); i < lists.size(); i += 2)
        if (!sameBits(BasePitchCurve::generateForNotes(lists[i], totalFrames), alone[i]))
          ++wrong[thread];
  };
  std::thread other(work, 1);
  work(0);
  other.join();
  CHECK(wrong[0] == 0 && wrong[1] == 0);
}

// A step of a drag on a 4 minute song: the notes as they were, then with an
// edge moved, as SelectHandler and NoteSplitter::previewResizeNote ask.
void aStepIsCheaper()
{
  auto notes = song(520, 5);
  // 4 minutes: 20672 frames.
  const int totalFrames = std::max(20672, framesOf(notes));
  const auto time = [&](bool keep)
  {
    BasePitchCurve::keepCurves(keep);
    (void)BasePitchCurve::generateForNotes(notes, totalFrames);
    const auto start = std::chrono::steady_clock::now();
    for (int step = 0; step < 20; ++step)
    {
      auto moved = notes;
      moved[260].endFrame -= 1 + step % 8;
      (void)BasePitchCurve::generateForNotes(notes, totalFrames);
      (void)BasePitchCurve::generateForNotes(moved, totalFrames);
    }
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 40.0;
  };
  const double wholeMs = time(false), keptMs = time(true);
  std::printf("a curve of a 4 minute song, an edge moved a step: whole %.2f ms, kept %.2f ms\n", wholeMs, keptMs);
  CHECK(keptMs * 3.0 < wholeMs);
}

// 2026-12-03: an edge may be between two frames (Note::getStartOffset). The
// base pitch passes from a note to the next where their edges are: an edge
// a whole frame past its frame is the edge on the next frame, to the bit;
// one half a frame past is between the two; none, the curve as it was.
void anEdgeBetweenTwoFrames()
{
  const int totalFrames = 400;
  const Notes onFrames = {{20, 100, 60.0f}, {100, 180, 64.0f}, {200, 260, 59.0f}};
  for (const bool kept : {false, true})
  {
    BasePitchCurve::keepCurves(kept);
    const auto with = [&](float first, float second, float third)
    {
      Notes notes = onFrames;
      notes[0].endOffset = first;
      notes[1].startOffset = first;
      notes[1].endOffset = second;
      notes[2].startOffset = third;
      return BasePitchCurve::generateForNotes(notes, totalFrames);
    };
    const auto plain = BasePitchCurve::generateForNotes(onFrames, totalFrames);
    CHECK(with(0.0f, 0.0f, 0.0f) == plain);

    Notes aFrameOn = onFrames;
    aFrameOn[0].endFrame = 101;
    aFrameOn[1].startFrame = 101;
    aFrameOn[1].endFrame = 179;
    aFrameOn[2].startFrame = 201;
    const auto whole = BasePitchCurve::generateForNotes(aFrameOn, totalFrames);
    CHECK(with(1.0f, -1.0f, 1.0f) == whole);
    CHECK(whole != plain);

    // Half a frame: at every frame between the curve with the edge on its
    // frame and the one with it on the next, and neither of them.
    const auto half = with(0.5f, 0.0f, 0.0f);
    const auto next = with(1.0f, 0.0f, 0.0f);
    float fromPlain = 0.0f, fromNext = 0.0f;
    for (int i = 0; i < totalFrames; ++i)
    {
      const auto at = static_cast<size_t>(i);
      CHECK(half[at] >= std::min(plain[at], next[at]) - 1.0e-4f &&
            half[at] <= std::max(plain[at], next[at]) + 1.0e-4f);
      fromPlain = std::max(fromPlain, std::abs(half[at] - plain[at]));
      fromNext = std::max(fromNext, std::abs(half[at] - next[at]));
    }
    CHECK(fromPlain > 0.05f && fromNext > 0.05f);
    // (far from the edge, nothing)
    for (int i = 0; i < 60; ++i)
      CHECK(half[static_cast<size_t>(i)] == plain[static_cast<size_t>(i)]);
  }
  BasePitchCurve::keepCurves(true);
}
} // namespace

int main()
{
  theCurveIsTheOneItWas();
  anEdgeBetweenTwoFrames();
  theKeptCurveIsTheWholeOne();
  twoThreadsAtOnce();
  aStepIsCheaper();
  BasePitchCurve::keepCurves(true);
  std::printf("BasePitchCurveTests: all passed\n");
  return 0;
}
