// Warp layer: the time map (WarpMap.h) and the recording laid out by it
// (WarpedSource.h). JUCE-free.
#include "TestAssert.h"

#include "../Source/Audio/Synthesis/WarpedSource.h"
#include "../Source/Audio/WarpMap.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kRate = 44100.0;
constexpr int kHop = 512;

bool near(double a, double b, double tolerance = 1.0e-9)
{
  return std::abs(a - b) <= tolerance;
}

void identityMapsEveryPositionToItself()
{
  warp::WarpMap map(100.0);
  CHECK(map.isIdentity());
  CHECK(near(map.destinationAt(37.25), 37.25));
  CHECK(near(map.sourceAt(37.25), 37.25));
  // An anchor that has not moved changes nothing.
  CHECK(map.addAnchorAtDestination(40.0) == 0);
  CHECK(map.isIdentity());
  CHECK(near(map.sourceAt(12.0), 12.0));
}

void draggingAnAnchorStretchesBothNeighboursOppositely()
{
  warp::WarpMap map(100.0);
  const int left = map.addAnchorAtDestination(20.0);
  const int right = map.addAnchorAtDestination(60.0);
  CHECK(left == 0 && right == 1);
  const int middle = map.addAnchorAtDestination(40.0);
  CHECK(middle == 1);
  map.moveAnchor(middle, 50.0);
  // [20, 40) -> [20, 50): 150%, [40, 60) -> [50, 60): 50%.
  CHECK(near(map.ratioAtDestination(30.0), 1.5));
  CHECK(near(map.ratioAtDestination(55.0), 0.5));
  CHECK(near(map.ratioAtDestination(10.0), 1.0));
  CHECK(near(map.ratioAtDestination(80.0), 1.0));
  CHECK(near(map.destinationAt(30.0), 35.0));
  CHECK(near(map.sourceAt(35.0), 30.0));
  CHECK(near(map.sourceAt(55.0), 50.0));
  // Outside the two dragged segments nothing moves.
  CHECK(near(map.destinationAt(10.0), 10.0));
  CHECK(near(map.destinationAt(75.0), 75.0));
  CHECK(map.isValid());

  // Removing the dragged anchor re-stretches [20, 60) evenly.
  CHECK(map.removeAnchor(middle));
  CHECK(map.isIdentity());
}

// The warp tool places an anchor before it is dragged; until then the sound
// must not be laid out again (warp::apply uses this check).
void pinningAnchorsKeepsTheMapping()
{
  warp::WarpMap stretched(100.0);
  stretched.moveAnchor(stretched.addAnchorAtDestination(40.0), 50.0);
  auto pinned = stretched;
  CHECK(pinned.addAnchorAtDestination(25.0) >= 0);
  CHECK(pinned.addAnchorAtDestination(70.0) >= 0);
  CHECK(pinned != stretched);
  CHECK(pinned.sameMappingAs(stretched));
  CHECK(stretched.sameMappingAs(pinned));

  // Deleting a pinned anchor keeps the mapping; deleting the moved one
  // re-stretches its neighbours.
  auto unpinned = pinned;
  CHECK(unpinned.removeAnchor(unpinned.findAnchorAtDestination(25.0)));
  CHECK(unpinned.sameMappingAs(stretched));
  auto removed = pinned;
  CHECK(removed.removeAnchor(removed.findAnchorAtDestination(50.0)));
  CHECK(!removed.sameMappingAs(stretched));

  // Moving a pinned anchor changes it.
  auto moved = pinned;
  moved.moveAnchor(moved.findAnchorAtDestination(70.0), 72.0);
  CHECK(!moved.sameMappingAs(pinned));
  CHECK(!warp::WarpMap(100.0).sameMappingAs(warp::WarpMap(90.0)));
}

// The piano roll draws audio laid out for one map where another puts it.
void relayoutMapsOneTimelineOntoAnother()
{
  warp::WarpMap laidOut(100.0);
  laidOut.moveAnchor(laidOut.addAnchorAtDestination(40.0), 50.0);
  warp::WarpMap shown(100.0);
  shown.moveAnchor(shown.addAnchorAtDestination(60.0), 70.0);

  const auto breaks = warp::WarpMap::relayout(laidOut, shown);
  auto at = [&](double shownFrame)
  {
    for (size_t i = 0; i + 1 < breaks.size(); ++i)
      if (shownFrame <= breaks[i + 1].destination)
        return breaks[i].source + (shownFrame - breaks[i].destination) *
                                      (breaks[i + 1].source - breaks[i].source) /
                                      (breaks[i + 1].destination - breaks[i].destination);
    return shownFrame;
  };
  CHECK(near(breaks.front().destination, 0.0) && near(breaks.back().destination, 100.0));
  // Every shown position reads the laid-out audio of the same recorded frame.
  for (double frame = 0.0; frame <= 100.0; frame += 2.5)
    CHECK(near(laidOut.sourceAt(at(frame)), shown.sourceAt(frame), 1.0e-9));

  // Same map: the identity.
  for (const auto &b : warp::WarpMap::relayout(shown, shown))
    CHECK(near(b.source, b.destination));
}

void dragIsLimitedToTheHardLimits()
{
  warp::WarpMap map(1000.0);
  map.addAnchorAtDestination(100.0);
  const int index = map.addAnchorAtDestination(200.0);
  map.addAnchorAtDestination(300.0);
  // Left segment [100, 200) may grow to 800% but the right one may only
  // shrink to 12.5% of 100 frames: 300 - 12.5 = 287.5.
  CHECK(near(map.moveAnchor(index, 10000.0), 287.5));
  // Squeezing the left segment stops at 12.5% as well.
  CHECK(near(map.moveAnchor(index, -10000.0), 112.5));
  CHECK(map.isValid());

  // Short segments stop at one frame.
  warp::WarpMap shortMap(100.0);
  shortMap.addAnchorAtDestination(10.0);
  const int k = shortMap.addAnchorAtDestination(14.0);
  shortMap.addAnchorAtDestination(50.0);
  CHECK(near(shortMap.moveAnchor(k, 0.0), 11.0));
  CHECK(shortMap.isValid());

  // Anchors closer than a frame are refused, and the ends cannot be pinned.
  CHECK(shortMap.addAnchorAtDestination(11.5) == -1);
  CHECK(shortMap.addAnchorAtDestination(0.0) == -1);
  CHECK(shortMap.addAnchorAtDestination(100.0) == -1);
}

std::vector<float> tones(const std::vector<double> &frequencies,
                         int samplesEach)
{
  std::vector<float> signal;
  double phase = 0.0;
  for (double f : frequencies)
    for (int i = 0; i < samplesEach; ++i)
    {
      signal.push_back(static_cast<float>(0.5 * std::sin(phase)));
      phase += 2.0 * kPi * f / kRate;
    }
  return signal;
}

// Dominant frequency (Goertzel scan, 10 Hz steps) of a window.
double dominantFrequency(const std::vector<float> &signal, int start,
                         int length)
{
  double best = 0.0, bestPower = -1.0;
  for (double f = 100.0; f <= 2000.0; f += 10.0)
  {
    const double w = 2.0 * kPi * f / kRate;
    double s1 = 0.0, s2 = 0.0;
    for (int i = 0; i < length; ++i)
    {
      const double s = signal[static_cast<size_t>(start + i)] +
                       2.0 * std::cos(w) * s1 - s2;
      s2 = s1;
      s1 = s;
    }
    const double power = s1 * s1 + s2 * s2 - 2.0 * std::cos(w) * s1 * s2;
    if (power > bestPower)
    {
      bestPower = power;
      best = f;
    }
  }
  return best;
}

void identityRenderIsTheRecording()
{
  const auto source = tones({300.0, 600.0, 900.0}, 44100);
  warp::WarpMap map(static_cast<double>(source.size()) / kHop);
  map.addAnchorAtDestination(50.0);
  std::vector<float> out(source.size());
  const auto runs = warp::renderWarpedSource(
      source.data(), static_cast<int>(source.size()), map, out.data(),
      static_cast<int>(out.size()));
  CHECK(runs.empty());
  for (size_t i = 0; i < source.size(); ++i)
    CHECK(out[i] == source[i]);
}

void stretchedSegmentsPlayTheRightRecordingAtTheRightTime()
{
  // Five one-second tones; frames are 512 samples.
  const auto source = tones({300.0, 500.0, 700.0, 900.0, 1100.0}, 44100);
  const double second = kRate / kHop;
  warp::WarpMap map(static_cast<double>(source.size()) / kHop);
  map.addAnchorAtSource(1.0 * second);
  const int k = map.addAnchorAtSource(2.0 * second);
  map.addAnchorAtSource(3.0 * second);
  // Tone 2 (500 Hz) stretched to 1.5 s, tone 3 (700 Hz) squeezed to 0.5 s.
  map.moveAnchor(k, 2.5 * second);
  CHECK(near(map.ratioAtDestination(1.2 * second), 1.5));
  CHECK(near(map.ratioAtDestination(2.7 * second), 0.5));

  std::vector<float> out(source.size());
  const auto runs = warp::renderWarpedSource(
      source.data(), static_cast<int>(source.size()), map, out.data(),
      static_cast<int>(out.size()));
  CHECK(runs.size() == 1);

  const int window = 4096;
  auto at = [&](double seconds)
  {
    return dominantFrequency(out, static_cast<int>(seconds * kRate) - window / 2,
                             window);
  };
  CHECK(near(at(0.5), 300.0, 10.0));
  CHECK(near(at(1.3), 500.0, 10.0));
  CHECK(near(at(2.2), 500.0, 10.0));  // still tone 2: it now ends at 2.5 s
  CHECK(near(at(2.75), 700.0, 10.0)); // tone 3 squeezed into 2.5 .. 3.0 s
  CHECK(near(at(3.5), 900.0, 10.0));
  CHECK(near(at(4.5), 1100.0, 10.0));

  // Away from the run the recording is copied sample for sample.
  for (int i = 0; i < static_cast<int>(0.8 * kRate); ++i)
    CHECK(out[static_cast<size_t>(i)] == source[static_cast<size_t>(i)]);
  for (int i = static_cast<int>(3.2 * kRate);
       i < static_cast<int>(source.size()); ++i)
    CHECK(out[static_cast<size_t>(i)] == source[static_cast<size_t>(i)]);

  // The stretched audio keeps its level (no fade dip, no doubling).
  double rms = 0.0;
  const int from = static_cast<int>(1.2 * kRate), to = static_cast<int>(2.3 * kRate);
  for (int i = from; i < to; ++i)
    rms += out[static_cast<size_t>(i)] * out[static_cast<size_t>(i)];
  rms = std::sqrt(rms / (to - from));
  CHECK(near(rms, 0.5 / std::sqrt(2.0), 0.05));

  // Same edit, same audio.
  std::vector<float> again(source.size());
  warp::renderWarpedSource(source.data(), static_cast<int>(source.size()), map,
                           again.data(), static_cast<int>(again.size()));
  CHECK(again == out);
}

void handOverIsAlignedWithTheCopy()
{
  // Around the hand-over the stretch runs at rate 1, so it must line up with
  // the copied recording or the crossfade would comb.
  const auto source = tones({440.0, 440.0, 440.0, 440.0}, 44100);
  const double second = kRate / kHop;
  warp::WarpMap map(static_cast<double>(source.size()) / kHop);
  map.addAnchorAtSource(1.5 * second);
  const int k = map.addAnchorAtSource(2.0 * second);
  map.addAnchorAtSource(2.5 * second);
  map.moveAnchor(k, 2.1 * second);
  std::vector<float> out(source.size());
  warp::renderWarpedSource(source.data(), static_cast<int>(source.size()), map,
                           out.data(), static_cast<int>(out.size()));
  double error = 0.0, energy = 0.0;
  const int from = static_cast<int>((1.5 - 0.05) * kRate);
  const int to = static_cast<int>((1.5 - 0.01) * kRate);
  for (int i = from; i < to; ++i)
  {
    const double d = out[static_cast<size_t>(i)] - source[static_cast<size_t>(i)];
    error += d * d;
    energy += source[static_cast<size_t>(i)] * source[static_cast<size_t>(i)];
  }
  std::printf("hand-over residual %.1f dB\n", 10.0 * std::log10(error / energy));
  CHECK(error / energy < 0.01); // better than -20 dB
}
} // namespace


// A warp edit renders again only the runs it changed (RunCache); what it
// takes from the last render is, bit for bit, what rendering it again gives.
void unchangedRunsAreTakenFromTheLastRender()
{
  const auto source = tones({300.0, 500.0, 700.0, 900.0, 1100.0, 1300.0, 1500.0, 1700.0}, 44100);
  const int samples = static_cast<int>(source.size());
  const double second = kRate / kHop;
  warp::WarpMap map(static_cast<double>(samples) / kHop);
  // Two runs far apart: 1 .. 2 s stretched, 5 .. 6 s stretched.
  map.addAnchorAtSource(1.0 * second);
  const int a = map.addAnchorAtSource(2.0 * second);
  map.addAnchorAtSource(3.0 * second);
  map.addAnchorAtSource(5.0 * second);
  const int b = map.addAnchorAtSource(6.0 * second);
  map.addAnchorAtSource(7.0 * second);
  map.moveAnchor(a, 2.3 * second);
  map.moveAnchor(b, 6.2 * second);

  warp::RunCache cache;
  const auto render = [&](const warp::WarpMap &m, const std::vector<float> &from, bool cached)
  {
    warp::WarpedSourceSettings settings;
    settings.consistencyRounds = 4; // the test is about which runs are rendered
    settings.cache = cached ? &cache : nullptr;
    std::vector<float> out(static_cast<size_t>(samples));
    warp::renderWarpedSource(from.data(), samples, m, out.data(), samples, settings);
    return out;
  };

  auto out = render(map, source, true);
  CHECK(cache.rendered == 2 && cache.reused == 0);
  CHECK(out == render(map, source, false));

  // The second run's anchor moves: the first run is taken as it was.
  map.moveAnchor(b, 6.4 * second);
  out = render(map, source, true);
  std::printf("after one edit: %d run(s) taken again, %d rendered\n", cache.reused, cache.rendered);
  CHECK(cache.rendered == 1 && cache.reused == 1);
  CHECK(out == render(map, source, false));

  // Nothing changed: nothing rendered.
  out = render(map, source, true);
  CHECK(cache.rendered == 0 && cache.reused == 2);
  CHECK(out == render(map, source, false));

  // An anchor added inside the first run (the mapping itself the same):
  // its anchors differ, so it is rendered again.
  map.addAnchorAtDestination(1.5 * second);
  out = render(map, source, true);
  CHECK(cache.rendered == 1 && cache.reused == 1);
  CHECK(out == render(map, source, false));

  // The recording changed (one sample): every run rendered again.
  auto changed = source;
  changed[static_cast<size_t>(samples / 2)] += 0.001f;
  out = render(map, changed, true);
  CHECK(cache.rendered == 2 && cache.reused == 0);
  CHECK(out == render(map, changed, false));

  // Other kinds: every run rendered again.
  std::vector<std::uint8_t> kinds(static_cast<size_t>(samples / kHop + 1), 0);
  kinds[static_cast<size_t>(1.5 * second)] = 1;
  {
    warp::WarpedSourceSettings settings;
    settings.consistencyRounds = 4;
    settings.cache = &cache;
    settings.kinds = &kinds;
    std::vector<float> withKinds(static_cast<size_t>(samples));
    warp::renderWarpedSource(changed.data(), samples, map, withKinds.data(), samples, settings);
    CHECK(cache.rendered == 2 && cache.reused == 0);
    warp::renderWarpedSource(changed.data(), samples, map, withKinds.data(), samples, settings);
    CHECK(cache.rendered == 0 && cache.reused == 2);
    kinds[static_cast<size_t>(5.5 * second)] = 2; // one frame now fry
    warp::renderWarpedSource(changed.data(), samples, map, withKinds.data(), samples, settings);
    CHECK(cache.rendered == 2 && cache.reused == 0);
  }
}


// A stretched run is rendered in blocks that meet in the recording's
// silences (WarpedSource.cpp, quietStretches): moving an anchor renders
// again only the block it is in, and past the next silence the audio is,
// sample for sample, what it was. The silence the blocks cross over in
// keeps its level.
void anEditRendersOnlyTheBlockItIsIn()
{
  // Eight 0.8 s tones, each followed by 0.2 s of quiet noise (-70 dBFS RMS).
  std::vector<float> source;
  std::uint32_t state = 99u;
  const auto noise = [&]() {
    state = state * 1664525u + 1013904223u;
    return (static_cast<float>(state >> 8) / 8388608.0f - 1.0f) * 0.000548f; // uniform: RMS -70 dBFS
  };
  double phase = 0.0;
  for (int t = 0; t < 8; ++t)
  {
    const double f = 300.0 + 100.0 * t;
    for (int i = 0; i < static_cast<int>(0.8 * kRate); ++i)
    {
      source.push_back(static_cast<float>(0.4 * std::sin(phase)));
      phase += 2.0 * kPi * f / kRate;
    }
    for (int i = 0; i < static_cast<int>(0.2 * kRate); ++i)
      source.push_back(noise());
  }
  const int samples = static_cast<int>(source.size());
  const double second = kRate / kHop;
  // Every second stretched or squeezed: one run over the whole recording.
  warp::WarpMap map(static_cast<double>(samples) / kHop);
  std::vector<int> anchors;
  for (int k = 1; k < 8; ++k)
    anchors.push_back(map.addAnchorAtSource((k + 0.4) * second));
  for (size_t k = 0; k < anchors.size(); ++k)
    map.moveAnchor(anchors[k], map.anchors()[static_cast<size_t>(anchors[k])].destination +
                                   (k % 2 == 0 ? 0.08 : -0.08) * second);

  warp::RunCache cache;
  warp::WarpedSourceSettings settings;
  settings.consistencyRounds = 4;
  settings.cache = &cache;
  std::vector<float> before(static_cast<size_t>(samples)), after(before.size());
  warp::renderWarpedSource(source.data(), samples, map, before.data(), samples, settings);
  const int blocks = cache.rendered;
  std::printf("blocks: %d\n", blocks);
  CHECK(blocks >= 6);

  // The anchor in the middle of the fourth tone moves.
  map.moveAnchor(anchors[3], map.anchors()[static_cast<size_t>(anchors[3])].destination + 0.05 * second);
  warp::renderWarpedSource(source.data(), samples, map, after.data(), samples, settings);
  std::printf("after one edit: %d block(s) rendered, %d taken again\n", cache.rendered, cache.reused);
  // The anchor's two segments reach from the third tone's middle to the
  // fifth's: the blocks of those three tones, and no others.
  CHECK(cache.rendered <= 3 && cache.reused >= blocks - 3);
  std::vector<float> uncached(before.size());
  settings.cache = nullptr;
  warp::renderWarpedSource(source.data(), samples, map, uncached.data(), samples, settings);
  CHECK(after == uncached);
  // Before the silence ahead of the third tone's end, and past the one after
  // the fifth tone, nothing changed.
  int firstChange = -1, lastChange = -1;
  for (int i = 0; i < samples; ++i)
    if (after[static_cast<size_t>(i)] != before[static_cast<size_t>(i)])
    {
      if (firstChange < 0)
        firstChange = i;
      lastChange = i;
    }
  std::printf("changed %.2f - %.2f s\n", firstChange / kRate, lastChange / kRate);
  CHECK(firstChange > static_cast<int>(1.7 * kRate) && lastChange < static_cast<int>(6.2 * kRate));

  // Two anchors just past where a block ends (the silence after the second
  // tone ends at 2.0 s), 6 and 23 ms past it: the block before reads the
  // map that far ahead, so the segment between them is part of what it is
  // made from.
  settings.cache = &cache;
  const int justPast = map.addAnchorAtSource(2.0 * second + 0.5);
  const int further = map.addAnchorAtSource(2.0 * second + 2.0);
  CHECK(justPast >= 0 && further >= 0);
  warp::renderWarpedSource(source.data(), samples, map, after.data(), samples, settings);
  map.moveAnchor(further, map.anchors()[static_cast<size_t>(further)].destination + 0.5);
  warp::renderWarpedSource(source.data(), samples, map, after.data(), samples, settings);
  settings.cache = nullptr;
  warp::renderWarpedSource(source.data(), samples, map, uncached.data(), samples, settings);
  CHECK(after == uncached);

  // The silences keep their level where the blocks cross over in them.
  for (int t = 1; t < 7; ++t)
  {
    const double at = map.destinationAt((t + 0.9) * second) * kHop; // middle of the silence
    double e = 0.0;
    const int from = static_cast<int>(at) - 2000, to = static_cast<int>(at) + 2000;
    for (int i = from; i < to; ++i)
      e += static_cast<double>(after[static_cast<size_t>(i)]) * after[static_cast<size_t>(i)];
    const double db = 10.0 * std::log10(e / (to - from) + 1.0e-30);
    std::printf("silence %d: %.1f dBFS\n", t, db);
    CHECK(db > -73.0 && db < -67.0);
  }
}

// A run with no silence in it is cut where it is quietest, so no block is
// much longer than kLongestBlockSeconds (WarpedSource.cpp): an edit renders
// again a few seconds, not the whole stretch to the next silence (51 s of
// 少女レイ took 0.9 s after every drag, 2026-12-08). Where the recording is
// not silent the next block takes over in a short fade where the two differ
// least; the level holds across it.
void aLongRunWithNoSilenceIsCutWhereItIsQuietest()
{
  // 30 s of a voiced tone (220 Hz with harmonics, a slow vibrato), never
  // below -30 dBFS, with 100 ms dips to a tenth (-20 dB) at these times.
  const std::vector<double> dips = {4.1, 8.9, 12.6, 17.4, 21.2, 25.9};
  const int samples = static_cast<int>(30.0 * kRate);
  std::vector<float> source(static_cast<size_t>(samples));
  double phase = 0.0;
  for (int i = 0; i < samples; ++i)
  {
    const double t = i / kRate;
    double level = 0.3;
    for (const double d : dips)
    {
      const double x = std::abs(t - d) / 0.05;
      if (x < 1.0)
        level = std::min(level, 0.3 * (0.1 + 0.9 * x * x));
    }
    phase += 2.0 * kPi * 220.0 * (1.0 + 0.01 * std::sin(2.0 * kPi * 5.0 * t)) / kRate;
    source[static_cast<size_t>(i)] = static_cast<float>(
        level * (0.6 * std::sin(phase) + 0.3 * std::sin(2.0 * phase) + 0.1 * std::sin(3.0 * phase)));
  }
  const double second = kRate / kHop;
  // Anchors far apart, as with one left at the song's end.
  warp::WarpMap map(static_cast<double>(samples) / kHop);
  const int left = map.addAnchorAtSource(2.0 * second);
  const int dragged = map.addAnchorAtSource(15.0 * second);
  const int right = map.addAnchorAtSource(29.5 * second);
  CHECK(left >= 0 && right >= 0);
  map.moveAnchor(dragged, map.anchors()[static_cast<size_t>(dragged)].destination + 0.3 * second);

  warp::RunCache cache;
  warp::WarpedSourceSettings settings;
  settings.consistencyRounds = 4;
  settings.cache = &cache;
  std::vector<float> before(static_cast<size_t>(samples)), after(before.size());
  warp::renderWarpedSource(source.data(), samples, map, before.data(), samples, settings);
  const int blocks = cache.rendered;
  std::printf("blocks: %d\n", blocks);
  CHECK(blocks >= 6 && blocks <= 8);

  // An anchor dragged between two near ones (15 and 17 s), far inside the
  // 15 s with no silence: its two segments change, and only the block
  // they are in (between the dips at 12.6 and 17.4 s) is rendered again.
  // (Before, the whole run was one block.)
  const int near = map.addAnchorAtSource(16.0 * second);
  CHECK(near >= 0 && map.addAnchorAtSource(17.0 * second) >= 0);
  warp::renderWarpedSource(source.data(), samples, map, after.data(), samples, settings);
  map.moveAnchor(near, map.anchors()[static_cast<size_t>(near)].destination + 0.02 * second);
  warp::renderWarpedSource(source.data(), samples, map, after.data(), samples, settings);
  std::printf("after one edit: %d block(s) rendered, %d taken again\n", cache.rendered, cache.reused);
  CHECK(cache.rendered == 1 && cache.reused == blocks - 1);
  std::vector<float> uncached(before.size());
  settings.cache = nullptr;
  warp::renderWarpedSource(source.data(), samples, map, uncached.data(), samples, settings);
  CHECK(after == uncached);
  // What changed lies between the dips around the edit (12.6 and 17.4 s
  // of the recording, moved by the drag).
  int firstChange = -1, lastChange = -1;
  {
    warp::WarpMap without = map;
    without.moveAnchor(near, without.anchors()[static_cast<size_t>(near)].destination - 0.02 * second);
    std::vector<float> was(before.size());
    warp::renderWarpedSource(source.data(), samples, without, was.data(), samples, settings);
    for (int i = 0; i < samples; ++i)
      if (was[static_cast<size_t>(i)] != after[static_cast<size_t>(i)])
      {
        if (firstChange < 0)
          firstChange = i;
        lastChange = i;
      }
  }
  const double dipBefore = map.destinationAt(12.6 * second) * kHop / kRate;
  const double dipAfter = map.destinationAt(17.4 * second) * kHop / kRate;
  std::printf("changed %.2f - %.2f s, dips at %.2f and %.2f s\n", firstChange / kRate,
              lastChange / kRate, dipBefore, dipAfter);
  CHECK(firstChange / kRate > dipBefore - 0.1 && lastChange / kRate < dipAfter + 0.1);

  // The level holds through every dip's hand-over: windows of five of the
  // tone's periods against the recording's at the same place (0.88 dB at
  // worst with no cuts, the stretch's own; 1.28 dB cut, 2026-12-08).
  double worst = 0.0;
  for (const double d : dips)
  {
    const double at = map.destinationAt(d * second) * kHop;
    for (int w = -15; w < 15; ++w)
    {
      // Five periods of the tone, so a window holds whole ones.
      const int from = static_cast<int>(at) - 501 + w * 100, to = from + 1002;
      const double sourceFrom = map.sourceAt(from / static_cast<double>(kHop)) * kHop;
      double e = 0.0, r = 0.0;
      for (int i = from; i < to; ++i)
        e += static_cast<double>(after[static_cast<size_t>(i)]) * after[static_cast<size_t>(i)];
      for (int i = 0; i < to - from; ++i)
      {
        const double v = source[static_cast<size_t>(sourceFrom) + static_cast<size_t>(i)];
        r += v * v;
      }
      const double dd = 10.0 * std::log10((e + 1.0e-20) / (r + 1.0e-20));
      worst = std::max(worst, std::abs(dd));
    }
  }
  std::printf("worst level against the recording around the dips: %.2f dB\n", worst);
  CHECK(worst < 1.5);
}

int main()
{
  identityMapsEveryPositionToItself();
  draggingAnAnchorStretchesBothNeighboursOppositely();
  pinningAnchorsKeepsTheMapping();
  relayoutMapsOneTimelineOntoAnother();
  dragIsLimitedToTheHardLimits();
  identityRenderIsTheRecording();
  stretchedSegmentsPlayTheRightRecordingAtTheRightTime();
  handOverIsAlignedWithTheCopy();
  unchangedRunsAreTakenFromTheLastRender();
  anEditRendersOnlyTheBlockItIsIn();
  aLongRunWithNoSilenceIsCutWhereItIsQuietest();
  std::printf("WarpLayerTests passed\n");
  return 0;
}
