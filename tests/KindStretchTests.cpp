// The stretch by what the recording holds (WarpedSource.h): fry by its own
// waveform (OverlapStretch.h), breath by its noise made again
// (NoiseStretch.h), which frame is which (SourceKinds.h), and the three laid
// together by renderWarpedSource.
#include "TestAssert.h"

#include "../Source/Audio/Synthesis/BreathSplice.h"
#include "../Source/Audio/Synthesis/NoiseStretch.h"
#include "../Source/Audio/Synthesis/OverlapStretch.h"
#include "../Source/Audio/Synthesis/SourceKinds.h"
#include "../Source/Audio/Synthesis/WarpedSource.h"
#include "../Source/Audio/WarpMap.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kRate = 44100.0;
constexpr int kHop = 512;

// Uniform in [-1, 1), the same everywhere.
struct Noise
{
  std::uint32_t state = 12345u;
  float next()
  {
    state = state * 1664525u + 1013904223u;
    return static_cast<float>(state >> 8) / 8388608.0f - 1.0f;
  }
};

std::vector<float> voice(int samples, double f0 = 220.0)
{
  std::vector<float> out(static_cast<size_t>(samples));
  for (int i = 0; i < samples; ++i)
  {
    double v = 0.0;
    for (int k = 1; k <= 8; ++k)
      v += std::sin(2 * kPi * f0 * k * i / kRate + 0.7 * k) / k;
    out[static_cast<size_t>(i)] = static_cast<float>(0.2 * v);
  }
  return out;
}

// Pulses 8 to 25 ms apart, each a damped ring; returns where they start.
std::vector<float> fry(int samples, std::vector<int> &starts)
{
  std::vector<float> out(static_cast<size_t>(samples), 0.0f);
  Noise gap;
  for (int at = 400; at + 400 < samples;)
  {
    starts.push_back(at);
    for (int i = 0; i < 300; ++i)
      out[static_cast<size_t>(at + i)] += static_cast<float>(
          0.5 * std::exp(-i / 40.0) * std::sin(2 * kPi * 900.0 * i / kRate));
    at += static_cast<int>(kRate * (0.0165 + 0.0085 * gap.next()));
  }
  return out;
}

double rmsDb(const float *x, int from, int to)
{
  double e = 0.0;
  for (int i = from; i < to; ++i)
    e += static_cast<double>(x[i]) * x[i];
  return 10.0 * std::log10(e / std::max(1, to - from) + 1.0e-20);
}

double correlation(const float *a, const float *b, int length)
{
  double dot = 0.0, ea = 0.0, eb = 0.0;
  for (int i = 0; i < length; ++i)
  {
    dot += static_cast<double>(a[i]) * b[i];
    ea += static_cast<double>(a[i]) * a[i];
    eb += static_cast<double>(b[i]) * b[i];
  }
  return dot / std::sqrt(ea * eb + 1.0e-30);
}

// ---- OverlapStretch ---------------------------------------------------------

void overlapAtUnityIsTheRecording()
{
  std::vector<int> starts;
  auto source = fry(44100, starts);
  const auto tone = voice(44100);
  for (size_t i = 0; i < source.size(); ++i)
    source[i] += tone[i];
  const int first = 8000, last = 30000;
  std::vector<float> out(static_cast<size_t>(last - first));
  warp::OverlapStretchSettings settings;
  warp::overlapStretch(
      source.data(), static_cast<int>(source.size()), [](double t) { return t; }, first,
      last, out.data(), settings);
  double worst = 0.0;
  for (int i = first; i < last; ++i)
    worst = std::max(worst, static_cast<double>(std::abs(
                                out[static_cast<size_t>(i - first)] -
                                source[static_cast<size_t>(i)])));
  std::printf("overlap at 1.00x: largest difference %.2e\n", worst);
  CHECK(worst < 1.0e-5);
}

void overlapKeepsEachPulse()
{
  std::vector<int> starts;
  const auto source = fry(44100, starts);
  const double ratio = 1.33;
  const int first = 4000, last = static_cast<int>(40000 * ratio);
  std::vector<float> out(static_cast<size_t>(last - first));
  warp::OverlapStretchSettings settings;
  const auto render = [&](std::vector<float> &to)
  {
    warp::overlapStretch(
        source.data(), static_cast<int>(source.size()),
        [ratio](double t) { return t / ratio; }, first, last, to.data(), settings);
  };
  render(out);

  // Every strong peak of the output is a recorded pulse, shape and all.
  const int length = 120; // 2.7 ms of the ring
  int strong = 0, kept = 0;
  for (int i = 1; i + length < static_cast<int>(out.size()); ++i)
  {
    const float v = out[static_cast<size_t>(i)];
    // The ring's first crest, 12 samples after a pulse starts.
    if (v < 0.3f || v < out[static_cast<size_t>(i - 1)] || v < out[static_cast<size_t>(i + 1)])
      continue;
    bool first_crest = true;
    for (int back = 1; back <= 30 && i - back >= 0; ++back)
      first_crest = first_crest && out[static_cast<size_t>(i - back)] <= v;
    if (!first_crest || i < 12)
      continue;
    ++strong;
    if (correlation(out.data() + i - 12, source.data() + starts[0], length) > 0.98)
      ++kept;
    i += 200;
  }
  const int inSource = static_cast<int>(std::count_if(
      starts.begin(), starts.end(),
      [&](int s) { return s >= first / ratio && s < last / ratio; }));
  // Where two windows hold pulses at different spacings, a pulse comes out
  // twice at part of its level: count those too.
  int faint = 0;
  for (int i = 31; i + 1 < static_cast<int>(out.size()); ++i)
  {
    const float v = out[static_cast<size_t>(i)];
    if (v < 0.08f || v >= 0.3f)
      continue;
    bool crest = v >= out[static_cast<size_t>(i + 1)];
    for (int back = 1; back <= 30; ++back)
      crest = crest && out[static_cast<size_t>(i - back)] <= v;
    if (!crest)
      continue;
    ++faint;
    i += 200;
  }
  std::printf("overlap at 1.33x: %d pulses in, %d out at full level (%d of them as "
              "recorded), %d fainter\n",
              inSource, strong, kept, faint);
  // None lost, those at full level are the recorded ones, and the fainter
  // doubles stay few per pulse. (These pulses are spaced at random, 8 to 25
  // ms; recorded fry is more regular from one pulse to the next.)
  CHECK(strong >= inSource);
  CHECK(kept >= strong * 9 / 10);
  CHECK(strong + faint < 3 * inSource);

  std::vector<float> again(out.size());
  render(again);
  CHECK(again == out);
}

void overlapStartsInPhaseWithTheOtherRendering()
{
  // The other rendering: the same voice 1.3 ms late, as a stretch that keeps
  // its own phase would have it.
  const auto source = voice(44100);
  const int late = 57;
  std::vector<float> rendering(source.size(), 0.0f);
  for (size_t i = late; i < source.size(); ++i)
    rendering[i] = source[i - late];
  const int first = 12000, last = 20000;
  warp::OverlapStretchSettings settings;
  const auto render = [&](bool aligned)
  {
    std::vector<float> out(static_cast<size_t>(last - first));
    warp::overlapStretch(
        source.data(), static_cast<int>(source.size()), [](double t) { return t; }, first,
        last, out.data(), settings, aligned ? rendering.data() : nullptr, 0,
        static_cast<int>(rendering.size()));
    return correlation(out.data(), rendering.data() + first, 882);
  };
  const double with = render(true), without = render(false);
  std::printf("overlap against a rendering 1.3 ms late: correlation %.3f aligned, %.3f not\n",
              with, without);
  CHECK(with > 0.99);
  CHECK(without < 0.9);
}

// ---- NoiseStretch -----------------------------------------------------------

std::vector<float> whiteNoise(int samples, float level = 0.1f)
{
  Noise noise;
  std::vector<float> out(static_cast<size_t>(samples));
  for (auto &v : out)
    v = level * noise.next();
  return out;
}

void noiseKeepsItsLevel()
{
  const auto source = whiteNoise(88200);
  for (const double ratio : {0.80, 1.10, 1.33})
  {
    const int first = 8000, last = static_cast<int>(70000 * ratio);
    std::vector<float> out(static_cast<size_t>(last - first));
    warp::NoiseStretchSettings settings;
    settings.seed = 7;
    warp::noiseStretch(
        source.data(), static_cast<int>(source.size()),
        [ratio](double t) { return t / ratio; }, first, last, out.data(), settings);
    const double in = rmsDb(source.data(), 8000, 70000);
    const double made = rmsDb(out.data(), 0, last - first);
    std::printf("noise at %.2fx: %.2f dB off the recording\n", ratio, made - in);
    CHECK(std::abs(made - in) < 0.5);
  }
}

// The level of `x` through a one-pole low-pass at `hz`: a crude band.
double lowPassedDb(const std::vector<float> &x, int from, int to, double hz)
{
  const double a = std::exp(-2 * kPi * hz / kRate);
  double state = 0.0, e = 0.0;
  for (int i = from; i < to; ++i)
  {
    state = a * state + (1.0 - a) * x[static_cast<size_t>(i)];
    e += state * state;
  }
  return 10.0 * std::log10(e / (to - from) + 1.0e-20);
}

void noiseKeepsItsColourAndFollowsItsLoudness()
{
  // Dull noise that turns loud half way.
  auto source = whiteNoise(88200);
  double state = 0.0;
  for (size_t i = 0; i < source.size(); ++i)
  {
    state = 0.9 * state + 0.1 * source[i];
    source[i] = static_cast<float>(state) * (i < 44100 ? 0.05f : 1.0f);
  }
  const double ratio = 1.33;
  const int first = 4000, last = static_cast<int>(84000 * ratio);
  std::vector<float> out(static_cast<size_t>(last - first));
  warp::NoiseStretchSettings settings;
  settings.seed = 7;
  warp::noiseStretch(
      source.data(), static_cast<int>(source.size()),
      [ratio](double t) { return t / ratio; }, first, last, out.data(), settings);

  const int step = static_cast<int>(44100 * ratio) - first;
  const int loudFrom = step + 4410, loudTo = static_cast<int>(out.size()) - 4410;
  for (const double hz : {300.0, 1500.0, 6000.0})
  {
    const double in = lowPassedDb(source, 48000, 84000, hz);
    const double made = lowPassedDb(out, loudFrom, loudTo, hz);
    std::printf("noise below %.0f Hz: %.2f dB off the recording\n", hz, made - in);
    CHECK(std::abs(made - in) < 1.0);
  }
  // Quiet until the step, loud a window after it.
  const double loud = rmsDb(out.data(), loudFrom, loudTo);
  const double before = rmsDb(out.data(), step - 3528, step - 1764);
  const double after = rmsDb(out.data(), step + 1764, step + 3528);
  std::printf("noise around the step: %.1f dB before, %.1f dB after (loud = 0)\n",
              before - loud, after - loud);
  CHECK(before - loud < -20.0);
  CHECK(std::abs(after - loud) < 1.5);
}

void noiseIsTheSameForTheSameSeed()
{
  const auto source = whiteNoise(44100);
  const auto render = [&](std::uint32_t seed)
  {
    std::vector<float> out(20000);
    warp::NoiseStretchSettings settings;
    settings.seed = seed;
    warp::noiseStretch(
        source.data(), static_cast<int>(source.size()), [](double t) { return t / 1.1; },
        5000, 25000, out.data(), settings);
    return out;
  };
  CHECK(render(3) == render(3));
  CHECK(render(3) != render(4));
  CHECK(warp::noiseStretchWindow({44100.0}) == 2048);
  CHECK(warp::noiseStretchWindow({48000.0}) == 2048);
  CHECK(warp::noiseStretchWindow({96000.0}) == 4096);
}

// A vowel starting right after a breath (晚餐歌 2:52.781, 2026-12-14): made
// again from the breath alone, the breath's end is not the vowel ahead of
// itself.
void noiseMadeAgainKeepsToItsSpan()
{
  auto source = whiteNoise(88200, 0.01f);
  const int from = 20000, to = 30000;
  for (int i = to; i < static_cast<int>(source.size()); ++i)
    source[static_cast<size_t>(i)] += static_cast<float>(0.5 * std::sin(2.0 * 3.14159265358979323846 * 300.0 * i / kRate));
  const int first = 40000, count = static_cast<int>((to - from) * 1.4);
  const auto lastOf = [&](bool limited)
  {
    std::vector<float> out(static_cast<size_t>(count));
    warp::NoiseStretchSettings settings;
    if (limited)
    {
      settings.sourceFrom = from;
      settings.sourceTo = to;
    }
    warp::noiseStretch(source.data(), static_cast<int>(source.size()),
                       [&](double t) { return from + (t - first) / 1.4; }, first, first + count,
                       out.data(), settings);
    return std::pair<double, double>(rmsDb(out.data(), count - 441, count), rmsDb(out.data(), count / 2 - 2205, count / 2 + 2205));
  };
  const auto all = lastOf(false), own = lastOf(true);
  const double breath = rmsDb(source.data(), from, to);
  std::printf("noise made again, its last 10 ms: reading past its end %.1f dB, from the span alone %.1f (the breath %.1f; its middle %.1f)\n",
              all.first, own.first, breath, own.second);
  CHECK(all.first > breath + 10.0); // what it is kept from
  CHECK(std::abs(own.first - breath) < 3.0);
  CHECK(std::abs(own.second - breath) < 1.5);
  CHECK(std::abs(all.second - own.second) < 0.01); // its middle is the same noise
}

// A breath that swells 30 dB (煙幕 3:37, 晚餐歌 3:44.389, 2026-12-14): on the
// whole window the swell comes out 20 to 30 ms ahead of itself; near it the noise
// is made on half windows, and where the breath is steady on whole ones.
void noiseMadeAgainIsOnHalfWindowsWhereItChanges()
{
  auto source = whiteNoise(88200, 0.1f);
  const int from = 20000, swell = 30000;
  for (int i = 0; i < swell; ++i)
    source[static_cast<size_t>(i)] *= 0.03f;
  const int first = 40000, count = 28000;
  const auto made = [&](bool halves, int which)
  {
    std::vector<float> out(static_cast<size_t>(count));
    warp::NoiseStretchSettings settings;
    settings.halfWindowsWhereItChanges = halves;
    if (which == 1)
      settings.windowSeconds *= 0.5;
    warp::noiseStretch(source.data(), static_cast<int>(source.size()),
                       [&](double t) { return from + (t - first) / 1.4; }, first, first + count,
                       out.data(), settings);
    return out;
  };
  const auto whole = made(false, 0), halfOnly = made(false, 1), mixed = made(true, 0);
  const int at = static_cast<int>((swell - from) * 1.4); // the swell on the timeline
  // 30 to 16 ms before the swell (within 12 ms of it nothing is told from the map)
  const int a = at - 1323, b = at - 706;
  const double before = rmsDb(source.data(), swell - 4410, swell - 441);
  const double wholeAhead = rmsDb(whole.data(), a, b) - before, halfAhead = rmsDb(halfOnly.data(), a, b) - before,
               mixedAhead = rmsDb(mixed.data(), a, b) - before;
  // Steady, well after it: the whole windows' own samples.
  bool same = true;
  for (int i = at + 8000; i < at + 12000; ++i)
    same = same && mixed[static_cast<size_t>(i)] == whole[static_cast<size_t>(i)];
  std::printf("a breath swelling 30 dB, 30 to 16 ms before the swell over the breath there: whole windows %+.1f dB, "
              "half %+.1f, as made %+.1f; steady after it the whole windows' samples %d\n",
              wholeAhead, halfAhead, mixedAhead, same);
  CHECK(wholeAhead > 8.0); // what it is kept from
  CHECK(wholeAhead - mixedAhead > 8.0);
  CHECK(mixedAhead < 6.0); // under what is told from the map (8 dB)
  CHECK(same);
}

// A narrow resonance through a breath (a line at 1.7 kHz, 煙幕 5:17.676,
// 2026-12-14): made again, its level is drawn anew with every window. On
// windows of 2048 it wavers half as fast as on 1024, where it was heard as
// "phaser 感".
void aLineInABreathWaversSlowlyMadeAgain()
{
  constexpr double kTwoPi = 2.0 * 3.14159265358979323846;
  auto source = whiteNoise(88200, 0.01f);
  for (int i = 0; i < static_cast<int>(source.size()); ++i)
    source[static_cast<size_t>(i)] += static_cast<float>(0.1 * std::sin(kTwoPi * 1700.0 * i / kRate));
  const int first = 20000, count = 44100;
  // The line's level every 5 ms (10 ms of it, at 1700 Hz), and how far it
  // moves from one to the next, in dB.
  const auto wavering = [&](const std::vector<float> &x, int from, int to)
  {
    const int step = static_cast<int>(0.005 * kRate), length = 2 * step;
    double moved = 0.0, last = 0.0;
    int n = 0;
    for (int at = from; at + length <= to; at += step)
    {
      double re = 0.0, im = 0.0;
      for (int i = 0; i < length; ++i)
      {
        const double w = 0.5 - 0.5 * std::cos(kTwoPi * (i + 0.5) / length);
        re += w * x[static_cast<size_t>(at + i)] * std::cos(kTwoPi * 1700.0 * (at + i) / kRate);
        im += w * x[static_cast<size_t>(at + i)] * std::sin(kTwoPi * 1700.0 * (at + i) / kRate);
      }
      const double db = 10.0 * std::log10(re * re + im * im + 1.0e-12);
      if (n > 0)
        moved += std::abs(db - last);
      last = db;
      ++n;
    }
    return moved / std::max(1, n - 1);
  };
  const auto made = [&](double windowSeconds)
  {
    std::vector<float> out(static_cast<size_t>(count));
    warp::NoiseStretchSettings settings;
    if (windowSeconds > 0.0)
      settings.windowSeconds = windowSeconds;
    warp::noiseStretch(source.data(), static_cast<int>(source.size()),
                       [&](double t) { return 10000.0 + (t - first) / 1.4; }, first, first + count,
                       out.data(), settings);
    return wavering(out, 4096, count - 4096);
  };
  const double recorded = wavering(source, 10000, 40000), asItIs = made(0.0), half = made(0.0213),
               twice = made(0.0853);
  std::printf("a line in a breath, its level from one 5 ms to the next: the recording %.2f dB, made again %.2f "
              "(on 1024 %.2f, on 4096 %.2f)\n",
              recorded, asItIs, half, twice);
  CHECK(recorded < 0.2);
  CHECK(asItIs < 0.65 * half);
  CHECK(twice < 0.65 * asItIs);
}

// ---- which frame is which -----------------------------------------------------

void kindsComeFromTheBreathLabelsAndTheFry()
{
  AudioData audio;
  audio.sampleRate = 44100;
  audio.rawF0.assign(100, 0.0f);
  audio.voicedMask.assign(100, false);
  audio.breathSibilance.assign(100, breathsibilance::None);
  CHECK(warp::sourceKinds(audio).empty());

  // A low run of 4 frames an octave and more under the voice it leads into.
  for (int i = 20; i < 24; ++i)
    audio.rawF0[static_cast<size_t>(i)] = 100.0f;
  for (int i = 24; i < 70; ++i)
    audio.rawF0[static_cast<size_t>(i)] = 230.0f;
  for (int i = 20; i < 70; ++i)
    audio.voicedMask[static_cast<size_t>(i)] = true;
  for (int i = 80; i < 90; ++i)
    audio.breathSibilance[static_cast<size_t>(i)] = breathsibilance::Breath;
  // Sibilance is noise where there is no pitch, the voice where there is.
  audio.breathSibilance[75] = breathsibilance::Sibilance;
  audio.breathSibilance[60] = breathsibilance::Sibilance;
  const auto kinds = warp::sourceKinds(audio);
  CHECK(kinds.size() == 100);
  const auto is = [&](int frame, warp::SourceKind kind)
  { return kinds[static_cast<size_t>(frame)] == static_cast<std::uint8_t>(kind); };
  CHECK(is(21, warp::SourceKind::Pulses) && is(23, warp::SourceKind::Pulses));
  CHECK(is(30, warp::SourceKind::Voice) && is(60, warp::SourceKind::Voice));
  CHECK(is(74, warp::SourceKind::Voice) && is(75, warp::SourceKind::Noise) &&
        is(76, warp::SourceKind::Voice));
  CHECK(is(80, warp::SourceKind::Noise) && is(89, warp::SourceKind::Noise));
  CHECK(is(90, warp::SourceKind::Voice));

  // Noise wins where the two meet.
  audio.breathSibilance[22] = breathsibilance::Breath;
  CHECK(warp::sourceKinds(audio)[22] == static_cast<std::uint8_t>(warp::SourceKind::Noise));
}

// ---- BreathSplice -------------------------------------------------------------

// Timeline samples [first, first + length) playing the recording from
// `start` at `ratio` (timeline over recording).
std::vector<float> spliced(const std::vector<float> &source, int first, int length,
                           double start, double ratio, int *splices = nullptr,
                           int bodyFirst = -1, int bodyLast = -1)
{
  std::vector<float> out(static_cast<size_t>(length), 9.0f);
  const auto inputAt = [&](double t) { return start + (t - first) / ratio; };
  warp::BreathSpliceSettings settings;
  settings.bodyFirst = bodyFirst;
  settings.bodyLast = bodyLast;
  const int made = warp::breathSplice(source.data(), static_cast<int>(source.size()), inputAt,
                                      first, first + length, out.data(), settings);
  if (splices != nullptr)
    *splices = made;
  return out;
}

void spliceAtUnityIsTheRecording()
{
  const auto source = whiteNoise(88200);
  int splices = -2;
  const auto out = spliced(source, 30000, 13230, 20000.0, 1.0, &splices);
  CHECK(splices == 0);
  for (int i = 0; i < 13230; ++i)
    CHECK(out[static_cast<size_t>(i)] == source[static_cast<size_t>(20000 + i)]);
}

// Samples of `out` (timeline from `first`) that are the recording at neither
// the start's offset nor the end's, and where the first sample at the end's
// offset is after the last at the start's.
void copiedSides(const std::vector<float> &source, const std::vector<float> &out, int first,
                 long long startOffset, long long endOffset, int &neither, bool &inOrder)
{
  neither = 0;
  int lastStart = -1, firstEnd = static_cast<int>(out.size());
  for (int i = 0; i < static_cast<int>(out.size()); ++i)
  {
    const long long a = first + i + startOffset, b = first + i + endOffset;
    const bool isA = a >= 0 && a < static_cast<long long>(source.size()) &&
                     out[static_cast<size_t>(i)] == source[static_cast<size_t>(a)];
    const bool isB = b >= 0 && b < static_cast<long long>(source.size()) &&
                     out[static_cast<size_t>(i)] == source[static_cast<size_t>(b)];
    if (isA)
      lastStart = i;
    if (isB)
      firstEnd = std::min(firstEnd, i);
    neither += !isA && !isB;
  }
  inOrder = lastStart < firstEnd;
}

void aSqueezedBreathIsTheRecordingSpliced()
{
  // 0.977x, the breath the user heard (2026-12-08): 0.3 s needs 7 ms less,
  // one splice; the rest is the recording, meeting the map at both ends.
  const auto source = whiteNoise(88200);
  const int first = 30000, length = 13230;
  int splices = -2;
  const auto out = spliced(source, first, length, 20000.0, 0.977, &splices);
  const long long startOffset = 20000 - first;
  const long long endOffset = std::llround(20000.0 + length / 0.977) - (first + length);
  int neither = 0;
  bool inOrder = false;
  copiedSides(source, out, first, startOffset, endOffset, neither, inOrder);
  const int fade = static_cast<int>(0.010 * kRate);
  std::printf("splice 0.977x: %d splice, %d of %d samples neither side's copy\n", splices,
              neither, length);
  CHECK(splices == 1);
  CHECK(neither <= fade);
  CHECK(inOrder);
}

void aStretchedBreathKeepsItsLevelAcrossItsSplices()
{
  // 1.33x: 0.3 s needs 74 ms more, two splices of at most 40 ms played again.
  const auto source = whiteNoise(88200);
  const int first = 30000, length = 13230;
  int splices = -2;
  const auto out = spliced(source, first, length, 20000.0, 1.33, &splices);
  const long long startOffset = 20000 - first;
  const long long endOffset = std::llround(20000.0 + length / 1.33) - (first + length);
  int neither = 0;
  bool inOrder = false;
  copiedSides(source, out, first, startOffset, endOffset, neither, inOrder);
  const int window = static_cast<int>(0.010 * kRate);
  double lowest = 1.0e9, highest = -1.0e9, lowestIn = 1.0e9, highestIn = -1.0e9;
  for (int i = 0; i + window <= length; i += window / 4)
  {
    const double db = rmsDb(out.data(), i, i + window);
    lowest = std::min(lowest, db);
    highest = std::max(highest, db);
    const double in = rmsDb(source.data(), 20000 + i, 20000 + i + window);
    lowestIn = std::min(lowestIn, in);
    highestIn = std::max(highestIn, in);
  }
  std::printf("splice 1.33x: %d splices, %d samples in fades; 10 ms levels %.2f to %.2f dB "
              "(the recording %.2f to %.2f)\n",
              splices, neither, lowest, highest, lowestIn, highestIn);
  // The piece between the two splices is the recording at an offset of its
  // own: count as copied what is the recording at any offset in between.
  int copied = 0;
  for (int i = 0; i < length; ++i)
    for (long long o = endOffset; o <= startOffset; ++o)
      if (out[static_cast<size_t>(i)] == source[static_cast<size_t>(first + i + o)])
      {
        ++copied;
        break;
      }
  std::printf("splice 1.33x: %d of %d samples the recording\n", copied, length);
  CHECK(splices == 2);
  CHECK(length - copied <= 2 * window);
  CHECK(lowest > lowestIn - 0.5);
  CHECK(highest < highestIn + 0.5);
}

void aSpliceGoesWhereTheBreathIsQuiet()
{
  // A breath 12 dB quieter for 20 ms in the middle: the one splice it needs
  // goes there, not where it is loud. (30 dB under, it is no longer the
  // breath but a pause in it, and left alone: aSpliceStaysInsideTheBreath.)
  auto source = whiteNoise(88200);
  const int quietFrom = 20000 + 6000, quietTo = quietFrom + 882;
  for (int i = quietFrom; i < quietTo; ++i)
    source[static_cast<size_t>(i)] *= 0.25f;
  const int first = 30000, length = 13230;
  const auto out = spliced(source, first, length, 20000.0, 0.977);
  const long long startOffset = 20000 - first;
  int where = -1;
  for (int i = 0; i < length && where < 0; ++i)
    if (out[static_cast<size_t>(i)] != source[static_cast<size_t>(first + i + startOffset)])
      where = first + i + static_cast<int>(startOffset);
  std::printf("splice: starts at recording sample %d, the quiet part %d to %d\n", where,
              quietFrom, quietTo);
  CHECK(where >= quietFrom - 10 && where + 441 <= quietTo + 10);
}

// A sibilant with a little quiet before it, stretched to 1.22x (as the
// "tsu" in 少女レイ, 2026-12-08: spliced in the quiet before it, it played its
// start, the quiet and its start again - a gap). The splice goes inside the
// sibilant: from where it starts to where it ends it never drops out.
void aSpliceStaysInsideTheBreath()
{
  auto source = whiteNoise(88200);
  const int start = 20000, quiet = 882, loud = 4851, after = 441; // 20, 110, 10 ms
  for (int i = 0; i < static_cast<int>(source.size()); ++i)
    if (i < start + quiet || i >= start + quiet + loud)
      source[static_cast<size_t>(i)] *= 0.001f; // -60 dB
  const int first = 30000, length = static_cast<int>(std::lround((quiet + loud + after) * 1.22));
  int splices = -2;
  const auto out = spliced(source, first, length, static_cast<double>(start), 1.22, &splices);
  const int window = static_cast<int>(0.0025 * kRate);
  const double body = rmsDb(source.data(), start + quiet, start + quiet + loud);
  int onset = -1, end = -1;
  for (int i = 0; i + window <= length; i += window / 2)
    if (rmsDb(out.data(), i, i + window) > body - 6.0)
    {
      if (onset < 0)
        onset = i;
      end = i;
    }
  double lowest = 1.0e9;
  for (int i = onset; i <= end; i += window / 2)
    lowest = std::min(lowest, rmsDb(out.data(), i, i + window));
  std::printf("splice in a sibilant: %d splice(s); %.1f to %.1f ms loud, lowest there %.1f dB "
              "under its level\n",
              splices, 1000.0 * onset / kRate, 1000.0 * (end + window) / kRate, body - lowest);
  CHECK(splices == 1);
  CHECK(onset >= 0 && lowest > body - 7.0);
  // Longer by the stretch: 110 ms at 1.22x.
  CHECK((end + window - onset) > static_cast<int>(1.15 * loud));
}

// A breath starting late in its span (60 ms of quiet first), stretched
// 1.3x: both its splices go into the breath, and the breath is played
// longer by both.
void aBreathStartingLateIsSplicedWhereItIs()
{
  auto source = whiteNoise(88200);
  const int start = 20000, quiet = 2646, loud = 6174, after = 441; // 60, 140, 10 ms
  for (int i = 0; i < static_cast<int>(source.size()); ++i)
    if (i < start + quiet || i >= start + quiet + loud)
      source[static_cast<size_t>(i)] *= 0.001f;
  const int first = 30000, length = static_cast<int>(std::lround((quiet + loud + after) * 1.3));
  int splices = -2;
  const auto out = spliced(source, first, length, static_cast<double>(start), 1.3, &splices);
  const int window = static_cast<int>(0.0025 * kRate);
  const double body = rmsDb(source.data(), start + quiet, start + quiet + loud);
  int onset = -1, end = -1;
  for (int i = 0; i + window <= length; i += window / 2)
    if (rmsDb(out.data(), i, i + window) > body - 6.0)
    {
      if (onset < 0)
        onset = i;
      end = i + window;
    }
  std::printf("breath starting late: %d splice(s), the breath %.1f ms (the recording %.1f)\n",
              splices, 1000.0 * (end - onset) / kRate, 1000.0 * loud / kRate);
  CHECK(splices == 2);
  // Both splices' 63 ms in the breath, not in the quiet before it.
  CHECK(end - onset > static_cast<int>(1.4 * loud));
}

// The span reaches back into the end of the vowel before the sibilant
// (its fade-in), 10 dB under it and repeating itself - here exactly once
// per jump, so it lines up with itself across one, the least difference
// there is. It is not the breath as labelled, so no splice takes it up: the
// sibilant starts where the copy has it, not a jump later (少女レイ "tsu",
// 2026-12-08).
void aSpliceKeepsToTheBreathAsLabelled()
{
  const int start = 20000, tail = 1764, loud = 4851; // 40 ms of vowel, 110 ms of sibilant
  const int first = 30000, length = static_cast<int>(std::lround((tail + loud) * 1.22));
  const double ratio = 1.22;
  const long long jump = (std::llround(start + length / ratio) - (first + length)) - (start - first);
  auto source = whiteNoise(88200);
  for (int i = 0; i < static_cast<int>(source.size()); ++i)
  {
    if (i >= start + tail && i < start + tail + loud)
      continue;
    source[static_cast<size_t>(i)] =
        i < start + tail
            ? static_cast<float>(0.18 * std::sin(2.0 * kPi * i / static_cast<double>(std::llabs(jump))))
            : 0.0f;
  }
  const int labelFirst = first + static_cast<int>(std::lround(tail * ratio));
  int splices = -2;
  const auto out = spliced(source, first, length, static_cast<double>(start), ratio, &splices,
                           labelFirst, first + length);
  // Where the sibilant starts in the output: the first sample past the
  // vowel's end that is the sibilant's.
  int starts = -1;
  for (int i = 0; i < length && starts < 0; ++i)
    for (long long o = jump; o <= 0 && starts < 0; ++o)
    {
      const long long at = first + i + (start - first) + o;
      if (at >= start + tail && at < start + tail + 4 &&
          out[static_cast<size_t>(i)] == source[static_cast<size_t>(at)])
        starts = i;
    }
  // The copy plays the vowel's end as recorded up to it (40 ms in), not
  // again: a splice there put it 33 ms later.
  std::printf("splice before a labelled sibilant: %d splice(s), jump %lld, the sibilant starts "
              "%.1f ms in (as recorded %.1f)\n",
              splices, jump, 1000.0 * starts / kRate, 1000.0 * tail / kRate);
  CHECK(splices == 1);
  CHECK(starts >= 0 && std::abs(starts - tail) < static_cast<int>(0.002 * kRate));
}

void aSpanTooShortForItsSplicesIsLeftAlone()
{
  const auto source = whiteNoise(88200);
  int splices = 0;
  const auto out = spliced(source, 30000, 800, 20000.0, 1.4, &splices);
  CHECK(splices == -1);
  CHECK(std::all_of(out.begin(), out.end(), [](float v) { return v == 9.0f; }));
}

// ---- the three together -------------------------------------------------------

struct Layout
{
  warp::WarpMap map;
  double second = kRate / kHop;
};

// Seconds 1..2 stretched to 1.3 s, seconds 2..3 squeezed to 0.7 s.
Layout stretchedInTheMiddle(int samples)
{
  Layout layout{warp::WarpMap(static_cast<double>(samples) / kHop)};
  layout.map.addAnchorAtSource(1.0 * layout.second);
  const int k = layout.map.addAnchorAtSource(2.0 * layout.second);
  layout.map.addAnchorAtSource(3.0 * layout.second);
  layout.map.moveAnchor(k, 2.3 * layout.second);
  return layout;
}

std::vector<std::uint8_t> kindsBetween(int samples, double from, double to,
                                       warp::SourceKind kind,
                                       std::vector<std::uint8_t> kinds = {})
{
  kinds.resize(static_cast<size_t>(samples / kHop + 1),
               static_cast<std::uint8_t>(warp::SourceKind::Voice));
  for (int frame = static_cast<int>(std::ceil(from * kRate / kHop));
       frame < static_cast<int>(to * kRate / kHop); ++frame)
    kinds[static_cast<size_t>(frame)] = static_cast<std::uint8_t>(kind);
  return kinds;
}

std::vector<float> render(const std::vector<float> &source, const warp::WarpMap &map,
                          const std::vector<std::uint8_t> *kinds,
                          double breathSpliceMostRatio = warp::WarpedSourceSettings{}.breathSpliceMostRatio)
{
  std::vector<float> out(source.size());
  warp::WarpedSourceSettings settings;
  settings.kinds = kinds;
  settings.breathSpliceMostRatio = breathSpliceMostRatio;
  warp::renderWarpedSource(source.data(), static_cast<int>(source.size()), map, out.data(),
                           static_cast<int>(out.size()), settings);
  return out;
}

// The lowest level of `x` over [from, to), two periods of 220 Hz at a time.
double lowestDb(const std::vector<float> &x, int from, int to)
{
  constexpr int window = 401;
  double lowest = 1.0e9;
  for (int i = from; i + window <= to; i += 50)
    lowest = std::min(lowest, rmsDb(x.data(), i, i + window));
  return lowest;
}

void eachKindIsLaidOverItsOwnFramesOnly()
{
  const int samples = 5 * 44100;
  auto source = voice(samples);
  // Breath from 1.40 to 1.60 s of the recording, fry from 2.30 to 2.55 s.
  Noise noise;
  for (int i = static_cast<int>(1.38 * kRate); i < static_cast<int>(1.62 * kRate); ++i)
    source[static_cast<size_t>(i)] = 0.05f * noise.next();
  std::vector<int> starts;
  const auto pulses = fry(samples, starts);
  for (int i = static_cast<int>(2.28 * kRate); i < static_cast<int>(2.57 * kRate); ++i)
    source[static_cast<size_t>(i)] = pulses[static_cast<size_t>(i)];

  const auto layout = stretchedInTheMiddle(samples);
  const auto kinds = kindsBetween(
      samples, 2.30, 2.55, warp::SourceKind::Pulses,
      kindsBetween(samples, 1.40, 1.60, warp::SourceKind::Noise));
  const auto plain = render(source, layout.map, nullptr);
  const auto laid = render(source, layout.map, &kinds);
  CHECK(render(source, layout.map, &kinds) == laid); // same edit, same audio

  const auto at = [&](double sourceSeconds)
  {
    return static_cast<int>(layout.map.destinationAt(sourceSeconds * layout.second) * kHop);
  };
  // 30 ms clear of the breath, and of the fry with its 40 ms of reach, the
  // rendering is signalsmith's, sample for sample.
  const int margin = static_cast<int>(0.030 * kRate), reach = static_cast<int>(0.040 * kRate);
  int same = 0, changed = 0;
  for (int i = 0; i < samples; ++i)
  {
    const bool nearBreath = i > at(1.40) - margin && i < at(1.60) + margin;
    const bool nearFry = i > at(2.30) - margin && i < at(2.55) + margin + reach;
    if (nearBreath || nearFry)
    {
      changed += plain[static_cast<size_t>(i)] != laid[static_cast<size_t>(i)];
      continue;
    }
    CHECK(plain[static_cast<size_t>(i)] == laid[static_cast<size_t>(i)]);
    ++same;
  }
  std::printf("kinds: %d samples as signalsmith left them, %d laid over\n", same, changed);
  CHECK(changed > static_cast<int>(0.3 * kRate));

  // The breath keeps its level; the fry is the recorded pulses.
  const double breath = rmsDb(laid.data(), at(1.45), at(1.55));
  std::printf("kinds: breath %.2f dB off the recording\n",
              breath - rmsDb(source.data(), static_cast<int>(1.45 * kRate),
                             static_cast<int>(1.55 * kRate)));
  CHECK(std::abs(breath - rmsDb(source.data(), static_cast<int>(1.45 * kRate),
                                static_cast<int>(1.55 * kRate))) < 1.0);
  double best = 0.0;
  const int length = 120;
  const int pulse = *std::find_if(starts.begin(), starts.end(), [](int s)
                                  { return s > static_cast<int>(2.35 * kRate); });
  for (int i = at(2.33); i + length < at(2.52); ++i)
    best = std::max(best, correlation(laid.data() + i, source.data() + pulse, length));
  std::printf("kinds: a recorded pulse found in the fry at correlation %.3f\n", best);
  CHECK(best > 0.98);

  // The same again: nothing is kept from one rendering to the next.
  CHECK(render(source, layout.map, &kinds) == laid);
}

void fryMeetsTheVoiceWithoutADip()
{
  // A held voice with a stretch of it called fry: whatever the join costs
  // shows as a dip in an otherwise level tone. Once inside one stretched
  // segment, once across the anchor between two of different ratios.
  const int samples = 5 * 44100;
  const auto source = voice(samples);
  const auto layout = stretchedInTheMiddle(samples);
  const auto plain = render(source, layout.map, nullptr);
  struct Case
  {
    const char *name;
    double from, to;
  };
  for (const Case &c : {Case{"inside one segment", 1.40, 1.70},
                        Case{"across an anchor", 1.80, 2.20}})
  {
    const auto kinds = kindsBetween(samples, c.from, c.to, warp::SourceKind::Pulses);
    const auto laid = render(source, layout.map, &kinds);
    const int from = static_cast<int>(layout.map.destinationAt(c.from * layout.second) * kHop) -
                     static_cast<int>(0.05 * kRate);
    const int to = static_cast<int>(layout.map.destinationAt(c.to * layout.second) * kHop) +
                   static_cast<int>(0.10 * kRate);
    const double before = lowestDb(plain, from, to), after = lowestDb(laid, from, to);
    float jump = 0.0f, plainJump = 0.0f;
    for (int i = from + 1; i < to; ++i)
    {
      jump = std::max(jump, std::abs(laid[static_cast<size_t>(i)] -
                                     laid[static_cast<size_t>(i - 1)]));
      plainJump = std::max(plainJump, std::abs(plain[static_cast<size_t>(i)] -
                                               plain[static_cast<size_t>(i - 1)]));
    }
    // It is another rendering there, not signalsmith's again.
    int changed = 0;
    for (int i = from; i < to; ++i)
      changed += std::abs(laid[static_cast<size_t>(i)] - plain[static_cast<size_t>(i)]) > 1.0e-3f;
    std::printf("fry %s: lowest level %.2f dB (signalsmith alone %.2f dB), "
                "largest step %.4f (%.4f), %d samples differ\n",
                c.name, after, before, jump, plainJump, changed);
    CHECK(changed > static_cast<int>(0.05 * kRate));
    CHECK(after > before - 1.0);
    CHECK(jump < 1.5f * plainJump);
  }
}

void fryHandsBackToTheVoiceInPhase()
{
  // Pulses, then a voice that starts while the frames are still called fry
  // (the start of a "bo"): where the fry hands back, the voice's fundamental
  // keeps its phase - it does not move part of a period within the fade
  // (heard as a catch, not seen in a spectrogram).
  const int samples = 5 * 44100;
  const double f0 = 180.0;
  for (const double voiceFrom : {1.52, 1.55, 1.58})
  {
    std::vector<int> starts;
    const auto pulses = fry(samples, starts);
    const auto held = voice(samples, f0);
    std::vector<float> source(static_cast<size_t>(samples), 0.0f);
    const int pulsesFrom = static_cast<int>(1.25 * kRate), voiceStart = static_cast<int>(voiceFrom * kRate);
    const int rise = static_cast<int>(0.02 * kRate);
    for (int i = pulsesFrom; i < samples; ++i)
    {
      const double in = std::clamp((i - voiceStart) / static_cast<double>(rise), 0.0, 1.0);
      source[static_cast<size_t>(i)] = static_cast<float>(
          (1.0 - in) * 0.4 * pulses[static_cast<size_t>(i)] + in * held[static_cast<size_t>(i)]);
    }
    const auto layout = stretchedInTheMiddle(samples);
    const auto kinds = kindsBetween(samples, 1.40, 1.70, warp::SourceKind::Pulses);
    const auto laid = render(source, layout.map, &kinds);
    // The phase of the fundamental, against a clock at f0, every 2 ms.
    const auto phase = [&](int centre)
    {
      const int half = static_cast<int>(1.5 * kRate / f0);
      double re = 0.0, im = 0.0;
      for (int i = centre - half; i < centre + half; ++i)
      {
        const double w = 0.5 + 0.5 * std::cos(kPi * (i - centre) / half);
        re += w * laid[static_cast<size_t>(i)] * std::cos(2 * kPi * f0 * i / kRate);
        im -= w * laid[static_cast<size_t>(i)] * std::sin(2 * kPi * f0 * i / kRate);
      }
      return std::atan2(im, re) / (2 * kPi);
    };
    const int from = static_cast<int>(layout.map.destinationAt((voiceFrom + 0.05) * layout.second) * kHop);
    const int to = static_cast<int>(layout.map.destinationAt(1.70 * layout.second) * kHop) +
                   static_cast<int>(0.10 * kRate);
    double moved = 0.0, last = phase(from), turned = 0.0;
    const double first = last;
    for (int at = from; at < to; at += static_cast<int>(0.002 * kRate))
    {
      double step = phase(at) - last;
      step -= std::round(step);
      turned += step;
      last += step;
      moved = std::max(moved, std::abs(last - first));
    }
    std::printf("fry handed back, voice from %.2f s: the fundamental moves %.2f of a period\n",
                voiceFrom, moved);
    CHECK(moved < 0.2);
  }
}

void aBreathCutByAnAnchorKeepsItsLevel()
{
  // A breath with the anchor at 1 s in the middle of it, stretched further
  // than it is spliced: the recording up to the anchor, its noise made again
  // past it. Two noises that have nothing to do with each other meet there,
  // and a plain crossfade between them sags by 3 dB (heard as a flutter in
  // the breath).
  const int samples = 5 * 44100;
  auto source = voice(samples);
  Noise noise;
  for (int i = static_cast<int>(0.58 * kRate); i < static_cast<int>(1.42 * kRate); ++i)
    source[static_cast<size_t>(i)] = 0.05f * noise.next();
  const auto layout = stretchedInTheMiddle(samples);
  const auto kinds = kindsBetween(samples, 0.60, 1.40, warp::SourceKind::Noise);
  // Splices off (0.0) and the fills off: up to rule 42 the same number put
  // both off, and this is about the noise made again.
  warp::fill::setEnabled(false);
  const auto laid = render(source, layout.map, &kinds, 0.0);
  warp::fill::setEnabled(true);

  const int anchor = static_cast<int>(1.0 * kRate), window = static_cast<int>(0.010 * kRate);
  const double level = rmsDb(source.data(), static_cast<int>(0.7 * kRate),
                             static_cast<int>(0.9 * kRate));
  double lowest = 1.0e9, highest = -1.0e9;
  for (int i = anchor - static_cast<int>(0.06 * kRate);
       i + window <= anchor + static_cast<int>(0.06 * kRate); i += window / 4)
  {
    const double db = rmsDb(laid.data(), i, i + window) - level;
    lowest = std::min(lowest, db);
    highest = std::max(highest, db);
  }
  // What the noise made again does by itself, well past the anchor.
  double lowestAway = 1.0e9, highestAway = -1.0e9;
  for (int i = anchor + static_cast<int>(0.10 * kRate);
       i + window <= anchor + static_cast<int>(0.40 * kRate); i += window / 4)
  {
    const double db = rmsDb(laid.data(), i, i + window) - level;
    lowestAway = std::min(lowestAway, db);
    highestAway = std::max(highestAway, db);
  }
  int changed = 0;
  for (int i = anchor; i < anchor + static_cast<int>(0.05 * kRate); ++i)
    changed += laid[static_cast<size_t>(i)] != source[static_cast<size_t>(i)];
  std::printf("breath across an anchor: 10 ms levels from %.2f to %.2f dB off the breath "
              "(%.2f to %.2f well past it)\n",
              lowest, highest, lowestAway, highestAway);
  CHECK(changed > static_cast<int>(0.04 * kRate)); // made again past the anchor
  // No further off than the noise made again is by itself (it was 3 to 4 dB
  // down with a plain crossfade at the anchor).
  CHECK(lowest > lowestAway - 0.5);
  CHECK(highest < highestAway + 0.5);
}

// A quiet sibilant between two loud vowels, a little silence before it,
// stretched 1.3x: it is played longer and does not drop out once it has
// started, and none of it plays twice (少女レイ
// "tsu", 2026-12-08). Labelled from where it starts, as an affricate is
// told by its burst there (StretchFill.h): labelled with the silence, it
// would be a breath, its gap made again.
void aSibilantBetweenVowelsIsSplicedWithinItself()
{
  const int samples = 5 * 44100;
  auto source = voice(samples);
  Noise noise;
  const int quietFrom = static_cast<int>(1.40 * kRate), from = static_cast<int>(1.42 * kRate),
            to = static_cast<int>(1.52 * kRate);
  // A hiss, as a "ts" is (99 - 100% of it over 4 kHz, StretchFill.h): the
  // second difference of white noise. White noise itself after the quiet
  // would be a plosive's aspiration, filled instead of spliced.
  float last = 0.0f, beforeLast = 0.0f;
  for (int i = quietFrom; i < to; ++i)
  {
    const float n = noise.next();
    source[static_cast<size_t>(i)] =
        i < from ? 0.0002f * n : 0.004f * (n - 2.0f * last + beforeLast);
    beforeLast = last;
    last = n;
  }
  const auto layout = stretchedInTheMiddle(samples);
  const auto kinds = kindsBetween(samples, 1.42, 1.52, warp::SourceKind::Noise);
  const auto laid = render(source, layout.map, &kinds);
  const double body = rmsDb(source.data(), from, to);
  const int window = static_cast<int>(0.0025 * kRate);
  // From where the sibilant starts (past the silence before it, as recorded).
  const int lookFrom = static_cast<int>(layout.map.destinationAt(1.42 * layout.second) * kHop);
  const int lookTo = static_cast<int>(layout.map.destinationAt(1.52 * layout.second) * kHop);
  int onset = -1, end = -1;
  for (int i = lookFrom; i + window <= lookTo; i += window / 2)
    if (std::abs(rmsDb(laid.data(), i, i + window) - body) < 6.0)
    {
      if (onset < 0)
        onset = i;
      end = i + window;
    }
  double lowest = 1.0e9;
  for (int i = onset; i + window <= end; i += window / 2)
    lowest = std::min(lowest, rmsDb(laid.data(), i, i + window) - body);
  // And no stretch of it plays twice: every 5 ms of it against the 8 to 40
  // ms before it. Spliced, a piece of a "ts" came again 20 - 31 ms on, heard
  // as a short-period flutter ("tsu" 1:00.549 of 少女レイ 1.40x, 2026-12-09):
  // its middle is made again since (StretchFill), as the user chose.
  double again = 0.0;
  const int piece = static_cast<int>(0.005 * kRate);
  for (int i = onset + static_cast<int>(0.040 * kRate); i + piece <= end; i += piece / 4)
    for (int lag = static_cast<int>(0.008 * kRate); lag <= static_cast<int>(0.040 * kRate); ++lag)
    {
      double xy = 0.0, xx = 0.0, yy = 0.0;
      for (int k = 0; k < piece; ++k)
      {
        const double u = laid[static_cast<size_t>(i + k)], v = laid[static_cast<size_t>(i + k - lag)];
        xy += u * v;
        xx += u * u;
        yy += v * v;
      }
      if (xx > 0.0 && yy > 0.0)
        again = std::max(again, xy / std::sqrt(xx * yy));
    }
  std::printf("sibilant between vowels at 1.3x: %.1f ms long (the recording %.1f), lowest "
              "%.1f dB, most like itself 8 - 40 ms before %.2f\n",
              1000.0 * (end - onset) / kRate, 1000.0 * (to - from) / kRate, lowest, again);
  CHECK(again < 0.9);
  CHECK(onset >= 0);
  CHECK(end - onset > static_cast<int>(1.2 * (to - from)));
  CHECK(lowest > -6.0);
}

// As the "tsu" in 少女レイ (2026-12-08): the vowel before it dies away
// into it, 10 dB under the sibilant - by level, the breath's own quieter
// part - and on under its start; the sibilant is labelled from where it
// starts. Played again, that end of the
// vowel put the sibilant's start off the map, twice: the splice keeps to
// the labelled sibilant.
void aSibilantAfterAFadingVowelIsSplicedWithinItsLabel()
{
  const int samples = 5 * 44100;
  auto source = voice(samples);
  Noise noise;
  const int tailFrom = static_cast<int>(1.38 * kRate), from = static_cast<int>(1.42 * kRate),
            to = static_cast<int>(1.52 * kRate);
  // The vowel's end, 10 dB under the sibilant, goes on under its first
  // 20 ms, fading out, as the sibilant comes in over 20 ms.
  const int tailTo = from + static_cast<int>(0.020 * kRate), rise = static_cast<int>(0.020 * kRate);
  for (int i = tailFrom; i < to; ++i)
  {
    const float tail = i < from ? 0.02f
                       : i < tailTo ? 0.02f * static_cast<float>(tailTo - i) / (tailTo - from)
                                    : 0.0f;
    const float hiss = i < from ? 0.0f : 0.02f * std::min(1.0f, static_cast<float>(i - from) / rise);
    source[static_cast<size_t>(i)] = tail * source[static_cast<size_t>(i)] + hiss * noise.next();
  }
  const auto layout = stretchedInTheMiddle(samples);
  const auto kinds = kindsBetween(samples, 1.42, 1.52, warp::SourceKind::Noise);
  const auto laid = render(source, layout.map, &kinds);
  // The sibilant's high band (first difference), 2.5 ms windows, from where
  // it starts on the map: it never drops out once started.
  const auto bright = [&](const std::vector<float> &x, int at, int n) {
    double e = 0.0;
    for (int i = at; i < at + n; ++i)
    {
      const double d = static_cast<double>(x[static_cast<size_t>(i)]) - x[static_cast<size_t>(i - 1)];
      e += d * d;
    }
    return 10.0 * std::log10(e / n + 1.0e-20);
  };
  const int window = static_cast<int>(0.0025 * kRate);
  const double body = bright(source, from, to - from);
  const int lookFrom = static_cast<int>(layout.map.destinationAt(1.42 * layout.second) * kHop);
  const int lookTo = static_cast<int>(layout.map.destinationAt(1.52 * layout.second) * kHop);
  int onset = -1, end = -1;
  for (int i = lookFrom - window; i + window <= lookTo; i += window / 2)
    if (bright(laid, i, window) > body - 6.0)
    {
      if (onset < 0)
        onset = i;
      end = i + window;
    }
  double lowest = 1.0e9;
  for (int i = onset; i + window <= end; i += window / 2)
    lowest = std::min(lowest, bright(laid, i, window) - body);
  std::printf("sibilant after a fading vowel at 1.3x: starts %.1f ms off the map, %.1f ms long "
              "(the recording %.1f), lowest %.1f dB\n",
              1000.0 * (onset - lookFrom) / kRate, 1000.0 * (end - onset) / kRate,
              1000.0 * (to - from) / kRate, lowest);
  CHECK(onset >= 0 && std::abs(onset - lookFrom) < static_cast<int>(0.010 * kRate));
  CHECK(lowest > -10.0);
  CHECK(end - onset > static_cast<int>(1.2 * (to - from)));
}

void aSplicedBreathGoesOnPastTheAnchorAsRecorded()
{
  // The same breath, spliced: past the anchor it is the recording going on,
  // up to its first splice, and its level stays the recording's throughout.
  const int samples = 5 * 44100;
  auto source = voice(samples);
  Noise noise;
  for (int i = static_cast<int>(0.58 * kRate); i < static_cast<int>(1.42 * kRate); ++i)
    source[static_cast<size_t>(i)] = 0.05f * noise.next();
  const auto layout = stretchedInTheMiddle(samples);
  const auto kinds = kindsBetween(samples, 0.60, 1.40, warp::SourceKind::Noise);
  const auto laid = render(source, layout.map, &kinds);
  const int anchor = static_cast<int>(1.0 * kRate), window = static_cast<int>(0.010 * kRate);
  int same = 0;
  for (int i = anchor - static_cast<int>(0.03 * kRate); i < anchor + static_cast<int>(0.03 * kRate); ++i)
    // (Within float rounding: the mix takes sample + 1 * (copy - sample).)
    same += std::abs(laid[static_cast<size_t>(i)] - source[static_cast<size_t>(i)]) < 1.0e-7f;
  const double level = rmsDb(source.data(), static_cast<int>(0.7 * kRate),
                             static_cast<int>(0.9 * kRate));
  double lowest = 1.0e9, highest = -1.0e9;
  const int end = static_cast<int>(layout.map.destinationAt(1.38 * layout.second) * kHop);
  for (int i = static_cast<int>(0.7 * kRate); i + window <= end; i += window / 4)
  {
    const double db = rmsDb(laid.data(), i, i + window) - level;
    lowest = std::min(lowest, db);
    highest = std::max(highest, db);
  }
  double lowestIn = 1.0e9, highestIn = -1.0e9;
  for (int i = static_cast<int>(0.7 * kRate); i + window <= static_cast<int>(1.38 * kRate);
       i += window / 4)
  {
    const double db = rmsDb(source.data(), i, i + window) - level;
    lowestIn = std::min(lowestIn, db);
    highestIn = std::max(highestIn, db);
  }
  std::printf("spliced breath across an anchor: %d of %d samples around it the recording; "
              "10 ms levels %.2f to %.2f dB (the recording %.2f to %.2f)\n",
              same, static_cast<int>(0.06 * kRate), lowest, highest, lowestIn, highestIn);
  CHECK(same == static_cast<int>(0.06 * kRate));
  CHECK(lowest > lowestIn - 0.5);
  CHECK(highest < highestIn + 0.5);
}

void aBreathIsTheSameNoiseWhateverElseMoves()
{
  const int samples = 6 * 44100;
  auto source = voice(samples);
  Noise noise;
  for (int i = static_cast<int>(1.38 * kRate); i < static_cast<int>(1.62 * kRate); ++i)
    source[static_cast<size_t>(i)] = 0.05f * noise.next();
  const auto kinds = kindsBetween(samples, 1.40, 1.60, warp::SourceKind::Noise);

  auto layout = stretchedInTheMiddle(samples);
  const auto one = render(source, layout.map, &kinds);
  // Another stretch four seconds on: a run of its own.
  layout.map.addAnchorAtSource(4.5 * layout.second);
  const int k = layout.map.addAnchorAtSource(5.0 * layout.second);
  layout.map.addAnchorAtSource(5.5 * layout.second);
  layout.map.moveAnchor(k, 5.1 * layout.second);
  const auto two = render(source, layout.map, &kinds);
  for (int i = 0; i < static_cast<int>(3.5 * kRate); ++i)
    CHECK(one[static_cast<size_t>(i)] == two[static_cast<size_t>(i)]);
  bool differsLater = false;
  for (int i = static_cast<int>(4.6 * kRate); i < static_cast<int>(5.4 * kRate); ++i)
    differsLater = differsLater || one[static_cast<size_t>(i)] != two[static_cast<size_t>(i)];
  CHECK(differsLater);
}

void nothingStretchedIsStillTheRecording()
{
  const int samples = 3 * 44100;
  const auto source = voice(samples);
  warp::WarpMap map(static_cast<double>(samples) / kHop);
  map.addAnchorAtDestination(50.0);
  const auto kinds = kindsBetween(samples, 0.5, 1.5, warp::SourceKind::Noise);
  CHECK(render(source, map, &kinds) == source);
}
} // namespace

// The level of the first difference of `x` over [from, to): its highs.
double highsDb(const std::vector<float> &x, int from, int to)
{
  double sum = 0.0;
  for (int i = std::max(1, from); i < to; ++i)
  {
    const double d = static_cast<double>(x[static_cast<size_t>(i)]) - x[static_cast<size_t>(i - 1)];
    sum += d * d;
  }
  return 10.0 * std::log10(sum / std::max(1, to - from) + 1.0e-20);
}

// As the "ki" in 少女レイ (2026-12-08, 1.23x): a low thump, quiet in its
// highs, then the burst of a "k" 7 ms into its label and its aspiration.
// signalsmith smeared the burst 20 ms ahead of itself into the thump (its
// highs 10 - 13 dB over the recording's); the recording takes over through
// the quiet before the label instead, and meets the map where the label
// starts, so the burst stays where the map puts it.
void aBurstIsNotHeardAheadOfItself()
{
  const int samples = 5 * 44100;
  auto source = voice(samples);
  Noise noise;
  const int thumpFrom = static_cast<int>(1.30 * kRate), burst = static_cast<int>(1.452 * kRate),
            to = static_cast<int>(1.55 * kRate);
  for (int i = thumpFrom; i < to; ++i)
  {
    if (i < burst)
      source[static_cast<size_t>(i)] =
          static_cast<float>(0.01 * std::sin(2 * kPi * 30.0 * (i - thumpFrom) / kRate));
    else
      source[static_cast<size_t>(i)] = static_cast<float>(
          (0.008 + 0.15 * std::exp(-(i - burst) / (0.002 * kRate))) * noise.next());
  }
  const auto layout = stretchedInTheMiddle(samples);
  const auto kinds = kindsBetween(samples, 1.445, 1.55, warp::SourceKind::Noise);
  const auto laid = render(source, layout.map, &kinds);

  const int burstAt = static_cast<int>(
      std::lround(layout.map.destinationAt(1.452 * layout.second) * kHop));
  const int ahead = static_cast<int>(0.025 * kRate), gap = static_cast<int>(0.002 * kRate);
  const double heard = highsDb(laid, burstAt - ahead, burstAt - gap);
  const double recorded = highsDb(source, burst - ahead, burst - gap);
  // Where the burst comes: the first sample at half its peak. A splice's
  // copy runs at rate 1 from where the label starts on the map (a frame
  // sits on its centre), as the recording has it.
  const double labelFrame = std::ceil(1.445 * kRate / kHop) - 0.5;
  const int expected = static_cast<int>(
      std::lround(layout.map.destinationAt(labelFrame) * kHop + (burst - labelFrame * kHop)));
  int onset = -1;
  for (int i = burstAt - ahead; i < burstAt + ahead && onset < 0; ++i)
    if (std::abs(laid[static_cast<size_t>(i)]) > 0.075f)
      onset = i;
  std::printf("burst at 1.3x: highs before it %.1f dB (the recording %.1f), it comes %.2f ms "
              "off the label's start on the map plus its place in the label\n",
              heard, recorded, 1000.0 * (onset - expected) / kRate);
  CHECK(heard < recorded + 3.0);
  CHECK(onset >= 0);
  CHECK(std::abs(onset - expected) <= static_cast<int>(0.0005 * kRate));
}


// As "back" in 少女レイ (1.50x, 5:12.536, 2026-12-10): a vowel, a closure,
// then a weak "k" 7 ms into a noise label. The lead-in plays the recording at
// rate 1 and meets the map where the label starts, so it plays from further
// back than the map is where it starts: at 1.5x a third of it again. It was
// found quiet by the recording where the map was, its first 8 ms never
// looked at, and it played the vowel's end there once more (the user: the
// "a" pasted again). Quiet now by what it plays.
void aLeadInDoesNotPlayTheVowelAgain()
{
  const int samples = 5 * 44100;
  auto source = voice(samples);
  Noise noise;
  const int vowelEnd = static_cast<int>(1.406 * kRate), burst = static_cast<int>(1.452 * kRate),
            to = static_cast<int>(1.75 * kRate), fall = static_cast<int>(0.003 * kRate);
  for (int i = vowelEnd - fall; i < to; ++i)
  {
    double v = 0.0;
    if (i < vowelEnd)
      v = source[static_cast<size_t>(i)] * 0.5 * (1.0 + std::cos(kPi * (i - vowelEnd + fall) / fall));
    else if (i >= burst)
      v = (0.008 + 0.15 * std::exp(-(i - burst) / (0.002 * kRate))) * noise.next();
    source[static_cast<size_t>(i)] = static_cast<float>(v);
  }
  // Seconds 1..2 stretched to 1.48 s (a lead-in is the splice's, to 1.5x).
  warp::WarpMap map(static_cast<double>(samples) / kHop);
  const double second = kRate / kHop;
  map.addAnchorAtSource(1.0 * second);
  const int k = map.addAnchorAtSource(2.0 * second);
  map.addAnchorAtSource(4.0 * second);
  map.moveAnchor(k, 2.48 * second);
  const auto kinds = kindsBetween(samples, 1.445, 1.75, warp::SourceKind::Noise);
  const auto laid = render(source, map, &kinds);

  const int endAt = static_cast<int>(std::lround(map.destinationAt(1.406 * second) * kHop));
  const int burstAt = static_cast<int>(std::lround(map.destinationAt(1.452 * second) * kHop));
  // Once the vowel has ended on the map, its highs only fall: the most they
  // rise again over the lowest they fell to (3 ms at a time, every 1 ms),
  // up to 25 ms before the burst.
  const int w = static_cast<int>(0.003 * kRate);
  double lowest = 0.0, again = 0.0;
  for (int i = endAt; i + w <= burstAt - static_cast<int>(0.025 * kRate); i += w / 3)
  {
    // Not under -90 dB: the reference erase (StretchFill.h, point 5) takes the
    // closure of this recording, which is silent, down to -100 dB and under,
    // where a rise of 10 dB is nothing heard.
    const double level = std::max(-90.0, highsDb(laid, i, i + w));
    lowest = std::min(lowest, level);
    again = std::max(again, level - lowest);
  }
  std::printf("lead-in at 1.48x: after the vowel ends its highs rise again by %.1f dB\n", again);
  CHECK(again < 8.0);
}

// An inhale whose noise fades out over its last 40 ms while a low rumble
// under it goes on as loud, then 50 ms of the rumble alone, then a
// sibilant, all one span stretched to 1.23x (少女レイ 44.5 - 44.94 s,
// 2026-12-09). By its whole level the fading end passed for the breath, and
// a splice played it again: the inhale, nothing, a little of it once more -
// "two pieces". Measured by its highs the splices keep to the inhale's body
// and to the sibilant: the inhale ends once, the quiet after it is as long
// as recorded, and no piece of the recording is heard three times.
void anInhalesFadingEndIsNotPlayedAgain()
{
  const int start = 20000;
  const int body = 8379, fading = 1764, gap = 2205, sibilant = 7938; // 190, 40, 50, 180 ms
  const int breathEnd = start + body + fading, sibilantFrom = breathEnd + gap;
  const int recorded = body + fading + gap + sibilant;
  auto source = whiteNoise(88200);
  for (int i = 0; i < static_cast<int>(source.size()); ++i)
  {
    double gain = 0.0;
    if (i >= start && i < start + body)
      gain = 0.1;
    else if (i >= start + body && i < breathEnd)
      gain = 0.1 * std::pow(10.0, -40.0 * (i - start - body) / fading / 20.0);
    else if (i >= sibilantFrom && i < sibilantFrom + sibilant)
      gain = 0.3;
    // The rumble, 12 dB under the inhale.
    const double rumble = 0.025 * std::sqrt(2.0) * std::sin(2.0 * kPi * 61.3 * i / kRate);
    source[static_cast<size_t>(i)] = static_cast<float>(gain * source[static_cast<size_t>(i)] * 10.0 + rumble);
  }
  const double ratio = 1.23;
  const int first = 30000, length = static_cast<int>(std::lround(recorded * ratio));
  int splices = -2;
  const auto out = spliced(source, first, length, static_cast<double>(start), ratio, &splices);

  // The highs, 2.5 ms at a time.
  const int window = static_cast<int>(0.0025 * kRate);
  const auto highs = [&](const float *x, int from)
  {
    double e = 0.0;
    for (int i = from; i < from + window; ++i)
    {
      const double d = static_cast<double>(x[i]) - x[i - 1];
      e += d * d;
    }
    return 10.0 * std::log10(e / window + 1.0e-20);
  };
  const double breathLevel = highs(source.data(), start + body / 2);
  const double sibilantLevel = highs(source.data(), sibilantFrom + sibilant / 2);
  // Where the inhale is heard (within 10 dB of its body), where it starts
  // again after it stopped, and where the sibilant starts.
  int ends = 0, onset = -1, lastBreath = -1;
  bool heard = false;
  for (int i = 1; i + window <= length; i += window)
  {
    const double h = highs(out.data(), i);
    if (h > sibilantLevel - 6.0)
    {
      onset = i;
      break;
    }
    const bool now = h > breathLevel - 10.0;
    if (heard && !now)
      ++ends;
    if (now)
      lastBreath = i + window;
    heard = now;
  }
  int recordedOnset = -1, recordedLast = -1;
  for (int i = start; i + window <= start + recorded; i += window)
  {
    const double h = highs(source.data(), i);
    if (h > sibilantLevel - 6.0)
    {
      recordedOnset = i - start;
      break;
    }
    if (h > breathLevel - 10.0)
      recordedLast = i - start + window;
  }
  // How many times each recording sample is heard: each output sample is
  // the recording at one offset or, in a fade, at none.
  std::vector<int> times(source.size(), 0);
  const long long startOffset = start - first;
  const long long endOffset = std::llround(start + length / ratio) - (first + length);
  for (int i = 0; i < length; ++i)
    for (long long o = endOffset; o <= startOffset; ++o)
      if (out[static_cast<size_t>(i)] == source[static_cast<size_t>(first + i + o)])
      {
        ++times[static_cast<size_t>(first + i + o)];
        break;
      }
  const int most = *std::max_element(times.begin(), times.end());
  const double quiet = 1000.0 * (onset - lastBreath) / kRate;
  const double quietRecorded = 1000.0 * (recordedOnset - recordedLast) / kRate;
  std::printf("an inhale's fading end: %d splices, the inhale ends %d time(s), %.1f ms before "
              "the sibilant (recorded %.1f), a sample heard at most %d times\n",
              splices, ends, quiet, quietRecorded, most);
  CHECK(splices == 3);
  CHECK(ends == 1);
  CHECK(std::abs(quiet - quietRecorded) < 4.0);
  CHECK(most <= 2);
}

// A breath where a long run is cut into blocks (WarpedSource.h: no block
// longer than 5 s of the recording, cut where it is quietest - a breath).
// Each block spliced the part of the breath it had, in places of its own,
// and where they crossed over two copies a few ms apart were heard at once
// (少女レイ 108.3 s, 2026-12-09). Made whole, the breath is the recording
// everywhere but the gap its one join leaves, made again (StretchFill.h).
void aBreathWhereTheBlocksMeetIsOneBreath()
{
  const int samples = 12 * 44100;
  auto source = voice(samples);
  Noise noise;
  const double from = 3.85, to = 4.15; // where a cut is looked for (4 s: 12 s in three)
  for (int i = static_cast<int>(from * kRate); i < static_cast<int>(to * kRate); ++i)
    source[static_cast<size_t>(i)] = 0.03f * noise.next();
  Layout layout{warp::WarpMap(static_cast<double>(samples) / kHop)};
  layout.map.addAnchorAtSource(0.5 * layout.second);
  const int k = layout.map.addAnchorAtSource(6.5 * layout.second);
  layout.map.addAnchorAtSource(11.5 * layout.second);
  layout.map.moveAnchor(k, 6.5 * layout.second + 0.23 * 6.0 * layout.second);
  const auto kinds = kindsBetween(samples, from, to, warp::SourceKind::Noise);
  warp::RunCache cache;
  warp::WarpedSourceSettings settings;
  settings.kinds = &kinds;
  settings.cache = &cache;
  std::vector<float> out(static_cast<size_t>(samples) * 2);
  warp::renderWarpedSource(source.data(), samples, layout.map, out.data(),
                           static_cast<int>(out.size()), settings);

  // The breath on the timeline, inside the fades into and out of it.
  const int fade = static_cast<int>(settings.kindFadeSeconds * kRate);
  const int first = static_cast<int>(layout.map.destinationAt(std::ceil(from * kRate / kHop)) * kHop) + fade;
  const int last = static_cast<int>(layout.map.destinationAt(std::floor(to * kRate / kHop)) * kHop) - fade;
  int notCopied = 0, offset = 0;
  const int reach = static_cast<int>(0.07 * kRate);
  for (int i = first; i < last; ++i)
  {
    const int at = static_cast<int>(std::lround(layout.map.sourceAt(i / static_cast<double>(kHop)) * kHop));
    const auto is = [&](int d)
    {
      const int j = at + d;
      return j >= 0 && j < samples &&
             std::abs(out[static_cast<size_t>(i)] - source[static_cast<size_t>(j)]) < 1.0e-7f;
    };
    if (is(offset))
      continue;
    bool found = false;
    for (int d = -reach; d <= reach && !found; ++d)
      if (is(d))
      {
        offset = d;
        found = true;
      }
    notCopied += !found;
  }
  // 300 ms at 1.23x: 69 ms more, the gap, made again with 10 ms of each half
  // and a 5 ms fade either side of that.
  const int extra = static_cast<int>(0.23 * (to - from) * kRate);
  const int madeAgain = extra + 2 * static_cast<int>(0.010 * kRate) + 2 * static_cast<int>(0.005 * kRate);
  std::printf("a breath where the blocks meet: %d blocks, %d of %d samples not the recording "
              "(its gap made again: %d)\n",
              cache.rendered, notCopied, last - first, madeAgain);
  CHECK(cache.rendered >= 2);
  // Within 1 ms of it. (Until rule 22 this breath, starting hard out of the
  // voice, was taken for a plosive and passed on that path, 3198 samples; as
  // the breath it is, 4391: the ends of the fades are not the recording to
  // 1e-7 for 27 samples more.)
  CHECK(notCopied <= madeAgain + static_cast<int>(0.001 * kRate));
}

// A breath labelled just long enough to hold one jump and its fade (1.5x:
// 20 ms played again, a 10 ms fade), so its only splice takes whatever is
// in it:
//   Start  the breath starts in it, the quiet before it labelled too (the
//          "k" at 少女レイ 45.665 s: a splice played it again, "twice as
//          many", the user, 2026-12-09);
//   Pop    a low pop 2 ms long in its middle, nothing in the highs (the
//          "clicking" at the end of an "s", 44.930 s), the breath going on
//          past the label;
//   Click  1 ms of highs 15 dB over the breath's in its middle, nothing in
//          the lows.
// No splice is made: the span is left to the noise made again.
enum class InTheBreath { Start, Pop, Click };
int splicesTaking(InTheBreath what)
{
  auto source = whiteNoise(88200);
  const int start = 20000, quiet = 441, breath = 1323 + 8; // 10 ms, 30 ms
  const int middle = start + quiet + 600;
  for (int i = 0; i < static_cast<int>(source.size()); ++i)
  {
    const bool inBreath = what == InTheBreath::Start
                              ? i >= start + quiet && i < start + quiet + breath
                              : i >= start - 4000 && i < start + quiet + breath + 4000;
    double v = (inBreath ? 2.0 : 0.01) * source[static_cast<size_t>(i)];
    if (what == InTheBreath::Pop && i >= middle && i < middle + 88)
      v += 0.1 * std::sin(kPi * (i - middle) / 88.0); // about 12 dB over the lows
    if (what == InTheBreath::Click && i >= middle && i < middle + 44)
      v += (i % 2 == 0 ? 0.46 : -0.46); // at the top of the band: nothing in the lows
    source[static_cast<size_t>(i)] = static_cast<float>(v);
  }
  const int first = 30000, length = static_cast<int>(std::lround((quiet + breath) * 1.5));
  int splices = -2;
  // As labelled: with the quiet when the breath starts; past it, from where
  // the breath would have started.
  const int bodyFirst = what == InTheBreath::Start ? first : first + static_cast<int>(std::lround(quiet * 1.5));
  spliced(source, first, length, static_cast<double>(start), 1.5, &splices, bodyFirst,
          first + length);
  return splices;
}

void aSpliceTakesNoStartNoPopAndNoClick()
{
  const int start = splicesTaking(InTheBreath::Start), pop = splicesTaking(InTheBreath::Pop),
            click = splicesTaking(InTheBreath::Click);
  std::printf("a breath that holds one jump only across its start: %d splice(s); across a "
              "pop: %d; across a click: %d\n",
              start, pop, click);
  CHECK(start == -1);
  CHECK(pop == -1);
  CHECK(click == -1);
}

int main()
{
  overlapAtUnityIsTheRecording();
  overlapKeepsEachPulse();
  overlapStartsInPhaseWithTheOtherRendering();
  noiseKeepsItsLevel();
  noiseKeepsItsColourAndFollowsItsLoudness();
  noiseIsTheSameForTheSameSeed();
  aLineInABreathWaversSlowlyMadeAgain();
  noiseMadeAgainKeepsToItsSpan();
  noiseMadeAgainIsOnHalfWindowsWhereItChanges();
  spliceAtUnityIsTheRecording();
  aSqueezedBreathIsTheRecordingSpliced();
  aStretchedBreathKeepsItsLevelAcrossItsSplices();
  aSpliceGoesWhereTheBreathIsQuiet();
  aSpliceStaysInsideTheBreath();
  aBreathStartingLateIsSplicedWhereItIs();
  aSpliceKeepsToTheBreathAsLabelled();
  aSpanTooShortForItsSplicesIsLeftAlone();
  kindsComeFromTheBreathLabelsAndTheFry();
  eachKindIsLaidOverItsOwnFramesOnly();
  fryMeetsTheVoiceWithoutADip();
  fryHandsBackToTheVoiceInPhase();
  aBreathCutByAnAnchorKeepsItsLevel();
  aSplicedBreathGoesOnPastTheAnchorAsRecorded();
  aSibilantAfterAFadingVowelIsSplicedWithinItsLabel();
  aSibilantBetweenVowelsIsSplicedWithinItself();
  aBurstIsNotHeardAheadOfItself();
  aLeadInDoesNotPlayTheVowelAgain();
  aBreathIsTheSameNoiseWhateverElseMoves();
  nothingStretchedIsStillTheRecording();
  anInhalesFadingEndIsNotPlayedAgain();
  aBreathWhereTheBlocksMeetIsOneBreath();
  aSpliceTakesNoStartNoPopAndNoClick();
  std::printf("KindStretchTests passed\n");
  return 0;
}
