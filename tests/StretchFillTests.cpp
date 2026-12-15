// What a stretched run is given after it is rendered (StretchFill.h): a
// plosive filled with shaped noise, any other breath split at one join with
// its gap made again, an affricate left spliced, and onsets played from the
// recording instead of smeared.
#include "TestAssert.h"

#include "../Source/Audio/Synthesis/StretchFill.h"
#include "../Source/Audio/Synthesis/WarpedSource.h"
#include "../Source/Audio/WarpMap.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <functional>
#include <vector>

using namespace warp;

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kRate = 48000.0;
constexpr double kStretch = 1.3;

int at(double seconds) { return static_cast<int>(seconds * kRate); }

struct Random
{
  std::uint32_t state = 2463534242u;
  double next() // [0, 1)
  {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state / 4294967296.0;
  }
};

// Noise between two frequencies: 80 sines at random places and phases.
void addBand(std::vector<float> &x, int from, int to, double low, double high, double level,
             const std::function<double(int)> &envelope, std::uint32_t seed)
{
  Random random;
  random.state = seed;
  std::vector<double> f(80), phase(80);
  for (size_t k = 0; k < f.size(); ++k)
  {
    f[k] = low + (high - low) * random.next();
    phase[k] = 2 * kPi * random.next();
  }
  for (int i = from; i < to; ++i)
  {
    double v = 0.0;
    for (size_t k = 0; k < f.size(); ++k)
      v += std::sin(2 * kPi * f[k] * i / kRate + phase[k]);
    x[static_cast<size_t>(i)] += static_cast<float>(level * envelope(i - from) * v / std::sqrt(40.0));
  }
}

void addVowel(std::vector<float> &x, int from, int to, double f0, double level, int attack)
{
  for (int i = from; i < to; ++i)
  {
    double v = 0.0;
    for (int k = 1; k <= 10; ++k)
      v += std::sin(2 * kPi * f0 * k * i / kRate + 0.4 * k) / k;
    const double rise = attack > 0 ? std::min(1.0, (i - from) / static_cast<double>(attack)) : 1.0;
    const double fall = std::min(1.0, (to - i) / (0.005 * kRate));
    x[static_cast<size_t>(i)] += static_cast<float>(level * rise * fall * v);
  }
}

// A room's hiss under everything, far down.
std::vector<float> room(int samples)
{
  std::vector<float> x(static_cast<size_t>(samples));
  Random random;
  for (auto &v : x)
    v = static_cast<float>(2.0e-5 * (random.next() - 0.5));
  return x;
}

double rmsDb(const float *x, int from, int to)
{
  double e = 0.0;
  for (int i = from; i < to; ++i)
    e += static_cast<double>(x[i]) * x[i];
  return 10.0 * std::log10(e / std::max(1, to - from) + 1.0e-20);
}

double highsDb(const float *x, int from, int to)
{
  double e = 0.0;
  for (int i = from; i < to; ++i)
  {
    const double d = static_cast<double>(x[i]) - x[i - 1];
    e += d * d;
  }
  return 10.0 * std::log10(e / std::max(1, to - from) + 1.0e-20);
}

// Over 2 kHz over [from, to) (Hann; a transform of its own length): the
// highs alone, whatever is under them.
double aboveDb(const float *x, int from, int to)
{
  const int n = to - from;
  double e = 0.0;
  for (int k = static_cast<int>(std::ceil(2000.0 * n / kRate)); k <= n / 2; ++k)
  {
    double re = 0.0, im = 0.0;
    for (int i = 0; i < n; ++i)
    {
      const double v = x[from + i] * (0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / n));
      re += v * std::cos(2.0 * kPi * k * i / n);
      im -= v * std::sin(2.0 * kPi * k * i / n);
    }
    e += re * re + im * im;
  }
  return 10.0 * std::log10(e / n / n + 1.0e-20);
}

double largestDifference(const float *a, const float *b, int count)
{
  double most = 0.0;
  for (int i = 0; i < count; ++i)
    most = std::max(most, std::abs(static_cast<double>(a[i]) - b[i]));
  return most;
}

// The highest correlation, at any lag, between x[from, from + length) and
// stretches of y[yFrom, yTo).
double bestCorrelation(const float *x, int from, int length, const float *y, int yFrom, int yTo)
{
  double best = 0.0;
  for (int lag = yFrom; lag + length <= yTo; ++lag)
  {
    double xy = 0.0, xx = 0.0, yy = 0.0;
    for (int i = 0; i < length; ++i)
    {
      xy += static_cast<double>(x[from + i]) * y[lag + i];
      xx += static_cast<double>(x[from + i]) * x[from + i];
      yy += static_cast<double>(y[lag + i]) * y[lag + i];
    }
    if (xx > 0 && yy > 0)
      best = std::max(best, xy / std::sqrt(xx * yy));
  }
  return best;
}

const std::function<double(double)> kInputAt = [](double t) { return t / kStretch; };
const std::function<double(double)> kTimelineAt = [](double s) { return s * kStretch; };

fill::Settings settings()
{
  fill::Settings s;
  s.sampleRate = kRate;
  s.seed = 20261209u;
  // (The runs here are made by hand, most of them silence: rule 35 has its
  // own test.)
  s.checkAgainstTheMap = false;
  return s;
}

// A vowel, a closure, a burst into an aspiration with its colour in `low` to
// `high` Hz, the vowel again. The span is the burst to the vowel.
struct Consonant
{
  std::vector<float> source;
  int spanFrom = 0, spanTo = 0; // in the recording
};

Consonant consonant(double low, double high)
{
  Consonant c;
  c.source = room(at(1.0));
  addVowel(c.source, at(0.10), at(0.40), 200.0, 0.15, 0);
  const int burst = at(0.44);
  addBand(c.source, burst, at(0.52), low, high, 0.08,
          [](int i) { return std::exp(-i / (0.030 * kRate)); }, 7u);
  addVowel(c.source, at(0.52), at(0.90), 200.0, 0.15, at(0.004));
  c.spanFrom = burst - at(0.002);
  c.spanTo = at(0.52);
  return c;
}

// Timeline samples of the stretched recording, the run as if rendered:
// silent, so whatever the fills leave alone shows as silence.
struct Run
{
  std::vector<float> samples;
  fill::Span span;
};

Run runOver(const Consonant &c)
{
  Run run;
  run.samples.assign(static_cast<size_t>(c.source.size() * kStretch) + 10, 0.0f);
  run.span = {static_cast<int>(std::ceil(c.spanFrom * kStretch)),
              static_cast<int>(std::ceil(c.spanTo * kStretch)), 100};
  return run;
}

void aBurstIntoMidNoiseIsAPlosiveAndIntoHissAnAffricate()
{
  // Either side of the 90% between them: about 71% and 95% of the aspiration
  // over 4 kHz.
  const auto k = consonant(2000.0, 9000.0);
  const auto ts = consonant(3600.0, 11000.0);
  // A breath straight after a vowel: no closure before it, whatever its start.
  Consonant breath;
  breath.source = room(at(1.0));
  addVowel(breath.source, at(0.10), at(0.30), 200.0, 0.15, 0);
  addBand(breath.source, at(0.30), at(0.60), 600.0, 9000.0, 0.05,
          [](int i) { return std::min(1.0, i / (0.010 * kRate)); }, 9u);
  // A rise like a burst's, out of a gap of 5 ms in a noise as loud: no
  // closure (the 25 ms before it are not 20 dB under).
  Consonant hard;
  hard.source = room(at(1.0));
  addBand(hard.source, at(0.20), at(0.295), 1200.0, 3200.0, 0.08, [](int) { return 1.0; }, 5u);
  addBand(hard.source, at(0.30), at(0.60), 1200.0, 3200.0, 0.08, [](int) { return 1.0; }, 9u);
  const auto typeOf = [](const Consonant &c, int from, int to) {
    return fill::classify(c.source.data(), static_cast<int>(c.source.size()), from, to, kRate);
  };
  std::printf("a burst into 2 - 9 kHz: %d, into 3.6 - 11 kHz: %d, a breath fading in: %d, out of a "
              "5 ms gap: %d (0 plosive, 1 affricate, 2 other)\n",
              static_cast<int>(typeOf(k, k.spanFrom, k.spanTo)),
              static_cast<int>(typeOf(ts, ts.spanFrom, ts.spanTo)),
              static_cast<int>(typeOf(breath, at(0.30), at(0.60))),
              static_cast<int>(typeOf(hard, at(0.30), at(0.60))));
  CHECK(typeOf(k, k.spanFrom, k.spanTo) == fill::NoiseType::Plosive);
  CHECK(typeOf(ts, ts.spanFrom, ts.spanTo) == fill::NoiseType::Affricate);
  CHECK(typeOf(breath, at(0.30), at(0.60)) == fill::NoiseType::Other);
  CHECK(typeOf(hard, at(0.30), at(0.60)) == fill::NoiseType::Other);
  // A breath that starts as hard as a "k" after a closure, 300 ms long: too
  // long for a plosive's aspiration (煙幕 at 1.40x: 9 such, their ends dark).
  // The same start over 80 ms is the plosive above.
  Consonant inhale;
  inhale.source = room(at(1.0));
  addVowel(inhale.source, at(0.10), at(0.40), 200.0, 0.15, 0);
  addBand(inhale.source, at(0.44), at(0.74), 2000.0, 9000.0, 0.08,
          [](int i) { return std::exp(-i / (0.300 * kRate)); }, 7u);
  const auto longOne = typeOf(inhale, at(0.44) - at(0.002), at(0.74));
  const auto shortOne = typeOf(inhale, at(0.44) - at(0.002), at(0.44) + at(0.110));
  std::printf("a hard start after a closure: over 300 ms %d, over 110 ms %d\n", static_cast<int>(longOne),
              static_cast<int>(shortOne));
  CHECK(longOne == fill::NoiseType::Other);
  CHECK(shortOne == fill::NoiseType::Plosive);
}

void aPlosiveStartsAsRecordedAndEndsInNoiseOfItsColour()
{
  const auto c = consonant(1200.0, 3200.0);
  auto run = runOver(c);
  fill::Report report;
  fill::refineRun(c.source.data(), static_cast<int>(c.source.size()), kInputAt, kTimelineAt, {run.span},
                  run.samples.data(), 0, static_cast<int>(run.samples.size()), 0,
                  static_cast<int>(run.samples.size()), settings(), &report);
  CHECK(report.spans.size() == 1 && report.spans[0].filled &&
        report.spans[0].type == fill::NoiseType::Plosive);
  const int t0 = run.span.start, t1 = run.span.end, F = at(0.005);
  const int s0 = static_cast<int>(std::floor(kInputAt(t0))), s1 = static_cast<int>(std::floor(kInputAt(t1)));
  const int off = t0 - s0;
  const int fa = (s1 - at(0.015)) + off;
  // From the span's start to the noise: the recording at rate 1, sample for sample.
  const double asRecorded = largestDifference(run.samples.data() + t0 + F, c.source.data() + t0 + F - off,
                                              fa - F - (t0 + F));
  // The noise: as loud as the recording's end, and no copy of it.
  const double fillDb = rmsDb(run.samples.data(), fa + F, t1 - F);
  const double endDb = rmsDb(c.source.data(), s1 - at(0.033), s1);
  const double copy = bestCorrelation(run.samples.data(), fa + F, at(0.020), c.source.data(), s0, s1);
  std::printf("plosive: start as recorded within %.2g; noise %.1f dB, the recording's last 33 ms "
              "%.1f dB; most like the recording %.2f\n",
              asRecorded, fillDb, endDb, copy);
  CHECK(asRecorded < 1.0e-6);
  CHECK(std::abs(fillDb - endDb) < 4.0);
  CHECK(copy < 0.5);
}

// A "ts" whose bright band slides down, 11.5 to 7.5 kHz over 80 ms, stretched
// 1.30x: made again in the middle (no stretch of it played twice, heard as a
// short-period flutter: "tsu" 1:00.549 of 少女レイ 1.40x, 2026-12-09), the
// noise there following the band down as one (two colours crossed in power
// were two bands at once, the one fading out and the next in: 0:35.066).
void anAffricateIsMadeAgainAlongItsBand()
{
  Consonant ts;
  ts.source = room(at(1.0));
  addVowel(ts.source, at(0.10), at(0.40), 200.0, 0.15, 0);
  const int burst = at(0.44), end = at(0.52);
  {
    Random random;
    std::vector<double> phase(40), offset(40);
    for (size_t j = 0; j < phase.size(); ++j)
    {
      phase[j] = 2.0 * kPi * random.next();
      offset[j] = -400.0 + 800.0 * (j + 0.5) / phase.size();
    }
    for (int i = burst; i < end; ++i)
    {
      const double centre = 11500.0 - 4000.0 * (i - burst) / static_cast<double>(end - burst);
      double v = 0.0;
      for (size_t j = 0; j < phase.size(); ++j)
      {
        phase[j] += 2.0 * kPi * (centre + offset[j]) / kRate;
        v += std::sin(phase[j]);
      }
      const double rise = std::min(1.0, (i - burst) / (0.0005 * kRate)), fall = std::min(1.0, (end - i) / (0.003 * kRate));
      ts.source[static_cast<size_t>(i)] += static_cast<float>(0.08 / std::sqrt(20.0) * rise * fall * v);
    }
  }
  addVowel(ts.source, end, at(0.90), 200.0, 0.15, at(0.004));
  ts.spanFrom = burst - at(0.002);
  ts.spanTo = end;
  auto run = runOver(ts);
  fill::Report report;
  fill::refineRun(ts.source.data(), static_cast<int>(ts.source.size()), kInputAt, kTimelineAt, {run.span},
                  run.samples.data(), 0, static_cast<int>(run.samples.size()), 0,
                  static_cast<int>(run.samples.size()), settings(), &report);
  CHECK(report.spans.size() == 1);
  if (report.spans.empty())
    return;
  // Every 2.5 ms from 10 ms into the span to 10 ms before its end, how much
  // of the power over 4 kHz lies within 700 Hz of where it peaks (smoothed
  // over 500 Hz): one band 800 Hz wide, most of it; two 1.5 kHz apart, half.
  const int size = 512;
  const auto leastShare = [&](const std::vector<float> &signal, int from, int to) {
  double least = 1.0;
  for (int p = from; p + size < to; p += at(0.0025))
  {
    std::vector<std::complex<double>> x(static_cast<size_t>(size));
    for (int k = 0; k < size; ++k)
      x[static_cast<size_t>(k)] = signal[static_cast<size_t>(p + k)] * (0.5 - 0.5 * std::cos(2.0 * kPi * (k + 0.5) / size));
    std::vector<double> power(static_cast<size_t>(size / 2), 0.0);
    for (int k = 0; k < size / 2; ++k)
    {
      std::complex<double> sum = 0.0;
      for (int i = 0; i < size; ++i)
        sum += x[static_cast<size_t>(i)] * std::polar(1.0, -2.0 * kPi * k * i / size);
      power[static_cast<size_t>(k)] = std::norm(sum);
    }
    const double bin = kRate / size;
    int peak = 0;
    double top = -1.0, total = 0.0;
    for (int k = static_cast<int>(4000.0 / bin); k < size / 2; ++k)
    {
      total += power[static_cast<size_t>(k)];
      double smooth = 0.0;
      for (int d = -2; d <= 2; ++d)
        smooth += power[static_cast<size_t>(std::clamp(k + d, 0, size / 2 - 1))];
      if (smooth > top)
      {
        top = smooth;
        peak = k;
      }
    }
    double near = 0.0;
    for (int k = static_cast<int>(4000.0 / bin); k < size / 2; ++k)
      if (std::abs(k - peak) * bin <= 700.0)
        near += power[static_cast<size_t>(k)];
    least = std::min(least, near / std::max(total, 1.0e-30));
  }
  return least;
  };
  // Following: 0.90 (the recording 0.91); its colour over 20 ms: 0.66; two
  // colours crossed: 0.40.
  const double least = leastShare(run.samples, run.span.start + at(0.010), run.span.end - at(0.010));
  std::printf("a ts sliding down 11.5 to 7.5 kHz at 1.30x: %s, the least share within 700 Hz of its peak %.2f "
              "(the recording %.2f)\n",
              report.spans[0].filled ? "made again" : "as rendered", least,
              leastShare(ts.source, burst + at(0.010), end - at(0.010)));
  CHECK(report.spans[0].type == fill::NoiseType::Affricate && report.spans[0].filled);
  CHECK(least > 0.8);
}

void aShortenedSpanIsLeftAsRendered()
{
  // Shortened: the same plosive, the span on the timeline shorter than in the recording.
  const auto k = consonant(1200.0, 3200.0);
  std::vector<float> shortened(k.source.size(), 0.0f);
  const std::function<double(double)> slow = [](double t) { return t * 1.2; };
  const std::function<double(double)> back = [](double s) { return s / 1.2; };
  const fill::Span span{static_cast<int>(k.spanFrom / 1.2), static_cast<int>(k.spanTo / 1.2), 100};
  fill::Report shortReport;
  fill::refineRun(k.source.data(), static_cast<int>(k.source.size()), slow, back, {span}, shortened.data(), 0,
                  static_cast<int>(shortened.size()), 0, static_cast<int>(shortened.size()), settings(),
                  &shortReport);
  double shortTouched = 0.0;
  for (const auto v : shortened)
    shortTouched = std::max(shortTouched, std::abs(static_cast<double>(v)));
  std::printf("plosive at 0.83x: filled %d, %.2g\n",
              shortReport.spans.empty() ? -1 : static_cast<int>(shortReport.spans[0].filled), shortTouched);
  CHECK(shortReport.spans.size() == 1 && !shortReport.spans[0].filled);
  CHECK(shortTouched == 0.0);
}

void aBreathPlaysBothHalvesAsRecordedWithItsGapMadeAgain()
{
  std::vector<float> source = room(at(1.2));
  addVowel(source, at(0.05), at(0.30), 180.0, 0.12, 0);
  const int from = at(0.30), to = at(0.60);
  addBand(source, from, to, 1500.0, 9000.0, 0.04,
          [](int i) { return std::min(1.0, i / (0.050 * kRate)); }, 11u);
  // The airflow under it, a slow rumble.
  for (int i = from; i < to; ++i)
    source[static_cast<size_t>(i)] += static_cast<float>(0.02 * std::sin(2 * kPi * 90.0 * i / kRate));
  addVowel(source, at(0.60), at(1.0), 180.0, 0.12, 0);
  std::vector<float> run(static_cast<size_t>(source.size() * kStretch) + 10, 0.0f);
  const fill::Span span{static_cast<int>(std::ceil(from * kStretch)), static_cast<int>(std::ceil(to * kStretch)), 7};
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), kInputAt, kTimelineAt, {span}, run.data(), 0,
                  static_cast<int>(run.size()), 0, static_cast<int>(run.size()), settings(), &report);
  CHECK(report.spans.size() == 1 && report.spans[0].filled && report.spans[0].type == fill::NoiseType::Other);
  const int t0 = span.start, t1 = span.end, F = at(0.005);
  const int s0 = static_cast<int>(std::floor(kInputAt(t0))), s1 = static_cast<int>(std::floor(kInputAt(t1)));
  const int extra = (t1 - t0) - (s1 - s0);
  // The join is in the middle half: its first and last 30 ms are the recording.
  const double head = largestDifference(run.data() + t0 + F, source.data() + s0 + F, at(0.030) - F);
  // (Its end, over a rumble, is handed back in each frequency - rule 31 -
  // from half a frame of 1024 before the fade.)
  const double tail = largestDifference(run.data() + t1 - at(0.030), source.data() + t1 - at(0.030) - t0 - extra + s0,
                                        at(0.030) - F - 512);
  // The gap: about where the join can be, the middle of the span.
  const int middle = (t0 + t1) / 2;
  const double gapHighs = highsDb(run.data(), middle - at(0.010), middle + at(0.010));
  const double breathHighs = highsDb(source.data(), (s0 + s1) / 2 - at(0.020), (s0 + s1) / 2 + at(0.020));
  const double gapRumble = rmsDb(run.data(), middle - at(0.020), middle + at(0.020));
  const double breathAll = rmsDb(source.data(), (s0 + s1) / 2 - at(0.020), (s0 + s1) / 2 + at(0.020));
  std::printf("breath: head as recorded within %.2g, tail within %.2g; gap highs %.1f dB, the breath's "
              "%.1f dB; gap %.1f dB, the breath %.1f dB\n",
              head, tail, gapHighs, breathHighs, gapRumble, breathAll);
  CHECK(head < 1.0e-6);
  CHECK(tail < 1.0e-6);
  CHECK(std::abs(gapHighs - breathHighs) < 3.0);
  CHECK(std::abs(gapRumble - breathAll) < 2.0);
}

// Rule 43: the same however far it is stretched. Up to rule 42 a span past
// 1.5x was left as rendered, a breath there the noise made again from end to
// end ("a little phaser", 少女レイ 4:47.378 under a marker, 1.574x, the user,
// 2026-12-14).
void aBreathStretchedFurtherIsFilledTheSame()
{
  for (const double ratio : {1.574, 2.0})
  {
    std::vector<float> source = room(at(1.2));
    addVowel(source, at(0.05), at(0.30), 180.0, 0.12, 0);
    const int from = at(0.30), to = at(0.60);
    addBand(source, from, to, 1500.0, 9000.0, 0.04,
            [](int i) { return std::min(1.0, i / (0.050 * kRate)); }, 11u);
    addVowel(source, at(0.60), at(1.0), 180.0, 0.12, 0);
    const std::function<double(double)> inputAt = [ratio](double t) { return t / ratio; };
    const std::function<double(double)> timelineAt = [ratio](double s) { return s * ratio; };
    std::vector<float> run(static_cast<size_t>(source.size() * ratio) + 10, 0.0f);
    const fill::Span span{static_cast<int>(std::ceil(from * ratio)), static_cast<int>(std::ceil(to * ratio)), 7};
    fill::Report report;
    fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {span}, run.data(), 0,
                    static_cast<int>(run.size()), 0, static_cast<int>(run.size()), settings(), &report);
    CHECK(report.spans.size() == 1 && report.spans[0].filled);
    const int t0 = span.start, t1 = span.end, F = at(0.005);
    const int s0 = static_cast<int>(std::floor(inputAt(t0))), s1 = static_cast<int>(std::floor(inputAt(t1)));
    const int extra = (t1 - t0) - (s1 - s0);
    const double head = largestDifference(run.data() + t0 + F, source.data() + s0 + F, at(0.030) - F);
    const double tail = largestDifference(run.data() + t1 - at(0.030),
                                          source.data() + t1 - at(0.030) - t0 - extra + s0, at(0.030) - F - 512);
    // Of the breath as recorded, how much is played as it is: all of it but a
    // fade each side of what is made again.
    int asRecorded = 0;
    for (int i = t0; i < t1; ++i)
    {
      const float v = run[static_cast<size_t>(i)];
      asRecorded += v == source[static_cast<size_t>(i - t0 + s0)] ||
                    v == source[static_cast<size_t>(i - t0 - extra + s0)];
    }
    std::printf("breath at %.3fx: head as recorded within %.2g, tail within %.2g; %d ms of its %d ms as recorded\n",
                ratio, head, tail, static_cast<int>(asRecorded * 1000.0 / kRate),
                static_cast<int>((s1 - s0) * 1000.0 / kRate));
    CHECK(head < 1.0e-6);
    CHECK(tail < 1.0e-6);
    CHECK(asRecorded > (s1 - s0) * 0.8);
  }
}

// A vowel, a closure, a vowel starting hard: signalsmith rings into the
// closure ahead of the onset.
std::vector<float> closureThenOnset(int &onset)
{
  std::vector<float> source = room(at(1.4));
  addVowel(source, at(0.10), at(0.50), 220.0, 0.15, 0);
  onset = at(0.56);
  addVowel(source, onset, at(1.2), 330.0, 0.2, at(0.001));
  return source;
}

// The level under about 2 kHz (24-sample moving average at 48 kHz).
double lowsDb(const float *x, int from, int to)
{
  double e = 0.0;
  for (int i = from; i < to; ++i)
  {
    double sum = 0.0;
    for (int j = i - 24; j < i; ++j)
      sum += x[j];
    e += (sum / 24.0) * (sum / 24.0);
  }
  return 10.0 * std::log10(e / std::max(1, to - from) + 1.0e-20);
}

std::vector<float> stretched(const std::vector<float> &source, bool refined, double ratio = kStretch)
{
  const double length = source.size() / 512.0, edge = 0.1 * kRate / 512.0;
  WarpMap map(length);
  map.setAnchors({{edge, edge}, {length - edge, edge + (length - 2 * edge) * ratio}});
  std::vector<float> out(static_cast<size_t>(map.destinationAt(length) * 512.0) + 512, 0.0f);
  warp::WarpedSourceSettings s;
  s.sampleRate = kRate;
  s.hopSize = 512.0;
  fill::setEnabled(refined);
  warp::renderWarpedSource(source.data(), static_cast<int>(source.size()), map, out.data(),
                           static_cast<int>(out.size()), s);
  fill::setEnabled(true);
  return out;
}

// A breath, 30 ms of quiet, then the "sh" of the next word, labelled as one
// span of noise: two sounds, each stretched. As one span its one join went
// into the breath and the "sh" played at rate 1 (煙幕 1:11.997 at 1.40x, the
// user, 2026-12-11).
void twoSoundsInOneSpanAreStretchedEachOnItsOwn()
{
  std::vector<float> source = room(at(1.2));
  addVowel(source, at(0.05), at(0.28), 180.0, 0.12, 0);
  const int from = at(0.30), quiet = at(0.55), sh = at(0.58), to = at(0.70);
  addBand(source, from, quiet, 1500.0, 9000.0, 0.02,
          [](int i) { return std::min(1.0, i / (0.050 * kRate)); }, 11u);
  addBand(source, sh, to, 2000.0, 9000.0, 0.15, [](int i) { return std::min(1.0, i / (0.004 * kRate)); }, 13u);
  addVowel(source, to, at(1.1), 180.0, 0.12, 0);
  std::vector<float> run(static_cast<size_t>(source.size() * kStretch) + 10, 0.0f);
  const fill::Span span{static_cast<int>(std::ceil(from * kStretch)), static_cast<int>(std::ceil(to * kStretch)), 7};
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), kInputAt, kTimelineAt, {span}, run.data(), 0,
                  static_cast<int>(run.size()), 0, static_cast<int>(run.size()), settings(), &report);
  CHECK(report.spans.size() == 2);
  if (report.spans.size() != 2)
    return;
  const int tm = report.spans[1].start, sm = static_cast<int>(std::floor(kInputAt(tm)));
  CHECK(report.spans[0].end == tm && report.spans[0].filled && report.spans[1].filled);
  // Cut in the quiet between the two.
  CHECK(sm >= quiet - at(0.005) && sm <= sh - at(0.005));
  // Across the cut the recording plays on: no fade through the run (silent
  // here), and the "sh" starts as recorded from the cut, not from its end.
  const double across = largestDifference(run.data() + tm - at(0.010), source.data() + sm - at(0.010), at(0.045));
  // The "sh" lasts longer than recorded: 120 ms within 6 dB of its loudest.
  const auto loud = [&](const float *x, int a, int b) {
    double most = -200.0;
    std::vector<double> levels;
    for (int k = a; k + at(0.005) <= b; k += at(0.005))
    {
      levels.push_back(rmsDb(x, k, k + at(0.005)));
      most = std::max(most, levels.back());
    }
    int count = 0;
    for (const double l : levels)
      count += l > most - 6.0;
    return count * 5;
  };
  const int recorded = loud(source.data(), sm, to), played = loud(run.data(), tm, span.end);
  std::printf("two sounds in a span: cut %.0f ms into the quiet, across it within %.2g of the recording; the "
              "\"sh\" %d ms recorded, %d ms played\n",
              (sm - quiet) * 1000.0 / kRate, across, recorded, played);
  CHECK(across < 1.0e-6);
  CHECK(played >= recorded * 1.2);
}

// The end of a sound dying into the quiet, then a breath, labelled as one
// span: the dying end is not a sound of its own and is not cut off. Cut off,
// its gap was made again as noise where the recording has none (煙幕
// 2:00.873 and 4:34.668 at 1.40x, the user, 2026-12-11).
void aSoundsDyingEndIsNotCutFromTheBreathAfterIt()
{
  std::vector<float> source = room(at(1.2));
  addVowel(source, at(0.05), at(0.30), 180.0, 0.12, 0);
  const int from = at(0.30), breath = at(0.38), to = at(0.68);
  addBand(source, from, breath, 1500.0, 9000.0, 0.03, [](int i) { return std::exp(-i / (0.006 * kRate)); }, 11u);
  addBand(source, breath, to, 1500.0, 9000.0, 0.02, [](int i) { return std::min(1.0, i / (0.010 * kRate)); }, 13u);
  addVowel(source, to, at(1.1), 180.0, 0.12, 0);
  std::vector<float> run(static_cast<size_t>(source.size() * kStretch) + 10, 0.0f);
  const fill::Span span{static_cast<int>(std::ceil(from * kStretch)), static_cast<int>(std::ceil(to * kStretch)), 7};
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), kInputAt, kTimelineAt, {span}, run.data(), 0,
                  static_cast<int>(run.size()), 0, static_cast<int>(run.size()), settings(), &report);
  std::printf("a dying end before a breath: %d span(s)\n", static_cast<int>(report.spans.size()));
  CHECK(report.spans.size() == 1);
}

void anOnsetIsPlayedAsRecordedNotRungAhead()
{
  int onset = 0;
  const auto source = closureThenOnset(onset);
  const auto plain = stretched(source, false);
  const auto refined = stretched(source, true);
  // Where the map puts the onset.
  const int T = static_cast<int>(0.1 * kRate + (onset - 0.1 * kRate) * kStretch);
  const double recorded = highsDb(source.data(), onset - at(0.015), onset - at(0.001));
  const double rung = highsDb(plain.data(), T - at(0.015), T - at(0.001));
  const double nowDb = highsDb(refined.data(), T - at(0.015), T - at(0.001));
  std::printf("the 15 ms before the onset: recorded %.1f dB, stretched %.1f dB, now %.1f dB\n", recorded,
              rung, nowDb);
  CHECK(rung - recorded > 10.0); // what is to be taken away is there
  CHECK(nowDb - recorded < 3.0);
}

// Rule 43: and past 1.5x, where up to rule 42 the ring was left.
void anOnsetStretchedFurtherIsNotRungAheadEither()
{
  for (const double ratio : {1.574, 2.0})
  {
    int onset = 0;
    const auto source = closureThenOnset(onset);
    const auto plain = stretched(source, false, ratio);
    const auto refined = stretched(source, true, ratio);
    const int T = static_cast<int>(0.1 * kRate + (onset - 0.1 * kRate) * ratio);
    const double recorded = highsDb(source.data(), onset - at(0.015), onset - at(0.001));
    const double rung = highsDb(plain.data(), T - at(0.015), T - at(0.001));
    const double nowDb = highsDb(refined.data(), T - at(0.015), T - at(0.001));
    std::printf("the 15 ms before the onset at %.3fx: recorded %.1f dB, stretched %.1f dB, now %.1f dB\n", ratio,
                recorded, rung, nowDb);
    CHECK(rung - recorded > 10.0);
    CHECK(nowDb - recorded < 3.0);
  }
}

// Stretched further the run rings late as well as ahead: the map's own
// onset is there before the run's. Not taken for a clean run - or the copy
// stopped short of the ring before it ("ka" 1:01.21 of 少女レイ 1.40x, the
// copy 15 ms late: 17 ms of ring left, 7 - 18 dB over; 2026-12-09).
void theMapsOwnOnsetIsNotTakenForACleanRun()
{
  int onset = 0;
  const auto source = closureThenOnset(onset);
  auto run = stretched(source, false);
  const int T = static_cast<int>(0.1 * kRate + (onset - 0.1 * kRate) * kStretch);
  for (int i = T - at(0.005); i < T + at(0.008); ++i) // the run's onset late
    run[static_cast<size_t>(i)] = 0.0f;
  for (int i = T - at(0.025); i < T - at(0.007); ++i) // and ringing ahead
    run[static_cast<size_t>(i)] += static_cast<float>(((i * 7919) % 200 - 100) * 0.00002);
  const auto before = run;
  const std::function<double(double)> inputAt = [](double t) {
    return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / kStretch;
  };
  const std::function<double(double)> timelineAt = [](double s) {
    return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * kStretch;
  };
  fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, run.data(), 0,
                  static_cast<int>(run.size()), at(0.1), at(0.1) + static_cast<int>((source.size() - at(0.2)) * kStretch),
                  settings());
  const double recorded = highsDb(source.data(), onset - at(0.015), onset - at(0.006));
  const double rung = highsDb(before.data(), T - at(0.022), T - at(0.008));
  const double nowDb = highsDb(run.data(), T - at(0.022), T - at(0.008));
  std::printf("the map's onset ahead of the run's: 22 - 8 ms before it recorded %.1f dB, rung %.1f dB, now %.1f dB\n",
              recorded, rung, nowDb);
  CHECK(rung - recorded > 10.0);
  CHECK(nowDb - recorded < 3.0);
}

void anOnsetComesOnceAndHandsBackWhereTheTwoAgree()
{
  int onset = 0;
  const auto source = closureThenOnset(onset);
  auto run = stretched(source, false);
  fill::Report report;
  const std::function<double(double)> inputAt = [](double t) {
    return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / kStretch;
  };
  const std::function<double(double)> timelineAt = [](double s) {
    return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * kStretch;
  };
  fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, run.data(), 0,
                  static_cast<int>(run.size()), at(0.1), at(0.1) + static_cast<int>((source.size() - at(0.2)) * kStretch),
                  settings(), &report);
  CHECK(report.onsets.size() == 1);
  if (report.onsets.size() != 1)
    return;
  const auto &o = report.onsets[0];
  const int F = at(0.005);
  // From 2 ms before its onset to the hand-back the recording at rate 1, its
  // onset at copyAt (before that it takes up how late it is, from where the
  // map is, in steps at rate 1).
  // In a voice it drops back a period or more at a time (rule 28): the
  // recording at rate 1 between the drops, each further behind.
  int shift = o.shift, rateOne = o.copyAt - at(0.002);
  double asRecorded = 0.0;
  for (size_t i = 0; i <= o.periodAt.size(); ++i)
  {
    // (Rule 31: handed back in each frequency, from half a frame of 1024 before.)
    const int to = i < o.periodAt.size() ? o.periodAt[i] : o.handBack - 512;
    if (to > rateOne)
      asRecorded = std::max(asRecorded, largestDifference(run.data() + rateOne, source.data() + rateOne - shift, to - rateOne));
    if (i < o.periodAt.size())
    {
      rateOne = o.periodAt[i] + std::min(F, o.periodBy[i]);
      shift += o.periodBy[i];
    }
  }
  // And where it hands back it is as far behind as the map is there, to
  // within half a period (rule 30: in step with the run, whose phase is its own).
  CHECK(std::abs(shift - (o.handBack - static_cast<int>(std::floor(inputAt(o.handBack))))) <= at(0.007));
  // It covers the run's own onset as well as its own: one onset, not two.
  const int earlier = std::min(o.at, o.copyAt);
  std::printf("onset at %d, the copy's at %d (%+.1f ms), covered from %.1f ms before the earlier, "
              "handed back %.1f ms after it (difference %.0f dB); as recorded within %.2g\n",
              o.at, o.copyAt, (o.copyAt - o.at) * 1000.0 / kRate, (earlier - o.from) * 1000.0 / kRate,
              (o.handBack - o.at) * 1000.0 / kRate, o.differenceDb, asRecorded);
  CHECK(o.from + F <= earlier - at(0.002));
  CHECK(o.handBack >= o.at + at(0.010) && o.handBack < o.at + at(0.060));
  CHECK(asRecorded < 1.0e-6);
}

// A vowel, a closure of only 20 ms, the next vowel: the copy, placed for its
// hand-back some ms late, read at rate 1 all the way back played the first
// vowel on into what the map holds as the closure ("mo~da" 0:52.94 of
// 少女レイ at 1.30x, 2026-12-09). It starts where the map is and takes up
// the difference in the closure, at rate 1 (read slower, the vowel's end
// came out lower, a thump): the vowel ends where the map ends it.
void theVowelBeforeAShortClosureIsNotHeardAgain()
{
  std::vector<float> source = room(at(1.4));
  addVowel(source, at(0.10), at(0.54), 220.0, 0.15, 0);
  const int onset = at(0.56);
  addVowel(source, onset, at(1.2), 330.0, 0.2, at(0.001));
  auto run = stretched(source, true);
  const auto plain = stretched(source, false);
  // The closure on the map: from 2 ms past the vowel's end to 2 ms before the onset.
  const int a = static_cast<int>(0.1 * kRate + (at(0.54) - 0.1 * kRate) * kStretch) + at(0.002);
  const int b = static_cast<int>(0.1 * kRate + (onset - 0.1 * kRate) * kStretch) - at(0.002);
  const double ideal = lowsDb(source.data(), static_cast<int>(0.1 * kRate + (a - 0.1 * kRate) / kStretch),
                              static_cast<int>(0.1 * kRate + (b - 0.1 * kRate) / kStretch));
  const double now = lowsDb(run.data(), a, b), before = lowsDb(plain.data(), a, b);
  std::printf("a 20 ms closure: under 2 kHz %.1f dB now, %.1f dB as stretched, %.1f dB recorded\n", now,
              before, ideal);
  // Under the run as stretched (its ring there, the vowel ended): no vowel
  // brought in. Read at rate 1 all the way back it was 12 dB over.
  CHECK(now < before);
}

// The same with a voiced closure (a hum under the closure, 30 dB under the
// vowel, as a "d" has): the steps the copy takes it up in are spliced where
// the hum is in step, and its fade in from the run, still in the vowel, is
// where the two are in step too - no jump, no dip.
void aVoicedClosureIsSplicedWithoutAJumpOrADip()
{
  std::vector<float> source = room(at(1.4));
  addVowel(source, at(0.10), at(0.54), 220.0, 0.15, 0);
  for (int i = at(0.50); i < at(0.60); ++i)
    source[static_cast<size_t>(i)] += static_cast<float>(0.005 * std::sin(2.0 * kPi * 110.0 * i / kRate));
  const int onset = at(0.56);
  addVowel(source, onset, at(1.2), 330.0, 0.2, at(0.001));
  auto run = stretched(source, false);
  const auto before = run;
  const std::function<double(double)> inputAt = [](double t) {
    return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / kStretch;
  };
  const std::function<double(double)> timelineAt = [](double s) {
    return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * kStretch;
  };
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, run.data(), 0,
                  static_cast<int>(run.size()), at(0.1), at(0.1) + static_cast<int>((source.size() - at(0.2)) * kStretch),
                  settings(), &report);
  CHECK(report.onsets.size() == 1);
  if (report.onsets.size() != 1)
    return;
  const auto &o = report.onsets[0];
  const int F = at(0.005);
  // In the closure (past the vowel's end on the map, 2 ms short of the
  // onset): the largest step from one sample to the next, against the
  // recording's there.
  double most = 0.0, recorded = 0.0;
  const int closureFrom = static_cast<int>(timelineAt(at(0.545))), closureTo = o.copyAt - at(0.002);
  for (int i = closureFrom; i < closureTo; ++i)
    most = std::max(most, std::abs(static_cast<double>(run[static_cast<size_t>(i)]) - run[static_cast<size_t>(i - 1)]));
  for (int i = at(0.545); i < onset - at(0.002); ++i)
    recorded = std::max(recorded, std::abs(static_cast<double>(source[static_cast<size_t>(i)]) - source[static_cast<size_t>(i - 1)]));
  // Over the fade in, against the run as it was: no 2.5 ms quieter by 3 dB.
  double dip = 0.0;
  for (int i = o.from - F; i + at(0.0025) <= o.from + F; i += at(0.00125))
    dip = std::min(dip, rmsDb(run.data(), i, i + at(0.0025)) - rmsDb(before.data(), i, i + at(0.0025)));
  std::printf("a voiced closure: largest step %.4f (the recording's %.4f), deepest dip in the fade in %.1f dB\n",
              most, recorded, dip);
  CHECK(most < 1.5 * recorded);
  CHECK(dip > -3.0);
}

// Until a step to the copy is done, the copy reads the recording further on
// by its lead: near the onset that is the onset itself, heard early - a "d"
// three times, a click before an onset (少女レイ 1.30x, 2026-12-09). Over
// closures of 12 to 30 ms (a voice under them) nothing of the onset is
// heard before the copy plays it. A "d" is soft: a burst of 0.5 ms, over
// 5 ms as loud as the voice under it (so a step may not see it), the vowel
// coming in over 10 ms. Heard early, it is a step from one sample to the
// next a hundred times the voice's. (A closure too short for any step
// keeps the copy from where it starts, as before the steps.)
void theOnsetIsNotHeardBeforeTheCopyPlaysIt()
{
  for (const double closure : {0.016, 0.020, 0.025, 0.030})
  {
    std::vector<float> source = room(at(1.4));
    addVowel(source, at(0.10), at(0.54), 220.0, 0.15, 0);
    for (int i = at(0.50); i < at(0.62); ++i)
      source[static_cast<size_t>(i)] += static_cast<float>(0.005 * std::sin(2.0 * kPi * 220.0 * i / kRate));
    const int onset = at(0.54 + closure);
    for (int i = onset; i < onset + at(0.0005); ++i) // a burst, then the vowel
      source[static_cast<size_t>(i)] += static_cast<float>(((i * 7919) % 200 - 100) * 0.0001);
    addVowel(source, onset + at(0.002), at(1.2), 330.0, 0.2, at(0.010));
    auto run = stretched(source, false);
    const std::function<double(double)> inputAt = [](double t) {
      return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / kStretch;
    };
    const std::function<double(double)> timelineAt = [](double s) {
      return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * kStretch;
    };
    fill::Report report;
    fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, run.data(), 0,
                    static_cast<int>(run.size()), at(0.1),
                    at(0.1) + static_cast<int>((source.size() - at(0.2)) * kStretch), settings(), &report);
    if (report.onsets.size() != 1)
    {
      std::printf("a %.0f ms closure: %d onsets\n", closure * 1000.0, static_cast<int>(report.onsets.size()));
      CHECK(report.onsets.size() == 1);
      continue;
    }
    const auto &o = report.onsets[0];
    double most = 0.0;
    for (int i = static_cast<int>(timelineAt(at(0.545))); i < o.copyAt - at(0.002); ++i)
      most = std::max(most, std::abs(static_cast<double>(run[static_cast<size_t>(i)]) - run[static_cast<size_t>(i - 1)]));
    std::printf("a %.0f ms closure: the largest step before the copy's onset %.5f (the voice's 0.00014)\n",
                closure * 1000.0, most);
    CHECK(most < 0.002);
  }
}

// A vowel going on into a voiced consonant (an "m") and then the onset: the
// map never falls into a closure, so the copy late repeats nothing heard -
// no steps, it plays the recording from where it starts. Spliced at full
// level against itself it thumped (0:54.174 of 少女レイ 1.30x, 2026-12-09).
// There the "m" is 3.8 dB under the vowel before under 2 kHz and level with
// it over 2 kHz (the late copy 0.6 dB under the map there): a voice with
// the vowel's harmonics, 4 and 7 dB down. (A bare sine with nothing over 2
// kHz is no "m": against it the vowel's bright end played on is heard, as
// at "ho~do" 5:40.972 of 1.50x, and is stepped through - rule 20.)
void aVoiceThatGoesOnIsNotSplicedAgainstItself()
{
  double worst = 0.0;
  for (const double hum : {0.06 * 0.631, 0.06 * 0.447})
  {
    std::vector<float> source = room(at(1.4));
    for (int i = at(0.10); i < at(0.575); ++i)
    {
      const double level = i < at(0.54) ? 0.06 : hum + (0.06 - hum) * std::max(0.0, 1.0 - (i - at(0.54)) / (0.005 * kRate));
      double v = 0.0;
      for (int k = 1; k <= 10; ++k)
        v += std::sin(2 * kPi * 220.0 * k * i / kRate + 0.4 * k) / k;
      source[static_cast<size_t>(i)] += static_cast<float>(level * v);
    }
    const int onset = at(0.575);
    addVowel(source, onset, at(1.2), 330.0, 0.3, at(0.001));
    auto run = stretched(source, false);
    const std::function<double(double)> inputAt = [](double t) {
      return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / kStretch;
    };
    const std::function<double(double)> timelineAt = [](double s) {
      return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * kStretch;
    };
    fill::Report report;
    fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, run.data(), 0,
                    static_cast<int>(run.size()), at(0.1),
                    at(0.1) + static_cast<int>((source.size() - at(0.2)) * kStretch), settings(), &report);
    std::printf("a voice going on (%.3f): %d onsets\n", hum, static_cast<int>(report.onsets.size()));
    CHECK(report.onsets.size() == 1);
    if (report.onsets.size() != 1)
      continue;
    const auto &o = report.onsets[0];
    double most = 0.0;
    // (Rule 31: faded in in each frequency, to half a frame of 1024 past the fade.)
    for (int i = o.from + at(0.010) + 512; i < o.copyAt; ++i)
      most = std::max(most, std::abs(static_cast<double>(run[static_cast<size_t>(i)]) - source[static_cast<size_t>(i - o.shift)]));
    std::printf("  from the copy's start to its onset, off the recording by %.6f at most\n", most);
    worst = std::max(worst, most);
  }
  // The erase over 2 kHz under the copy's fade in (rule 27) reaches 2e-5 into
  // it (-94 dB); a splice was 1e-2 and more.
  CHECK(worst < 1.0e-4);
}

// Over a room as loud as a real one (-60 dB), the run rings some 20 ms
// ahead of the onset; before that it holds what an ideal stretch holds
// there, and is left as rendered: the copy stops where the ring does, short
// of as far as it may go (45 ms before its own onset). Taking everything back
// to the closure's start cut the end of a breath (2:42.120 at 1.30x).
void theCopyStopsWhereTheRunStopsRinging()
{
  int onset = 0;
  auto source = closureThenOnset(onset);
  Random random;
  for (auto &v : source)
    v += static_cast<float>(2.0e-3 * (random.next() - 0.5));
  auto run = stretched(source, false);
  const auto plain = run;
  const std::function<double(double)> inputAt = [](double t) {
    return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / kStretch;
  };
  const std::function<double(double)> timelineAt = [](double s) {
    return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * kStretch;
  };
  fill::Report report;
  // The copy alone: the reference erase (point 5) trims the room's noise
  // before it, some cells of it, and has its own tests.
  fill::setEraseEnabled(false);
  fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, run.data(), 0,
                  static_cast<int>(run.size()), at(0.1), at(0.1) + static_cast<int>((source.size() - at(0.2)) * kStretch),
                  settings(), &report);
  fill::setEraseEnabled(true);
  CHECK(report.onsets.size() == 1);
  if (report.onsets.size() != 1)
    return;
  const auto &o = report.onsets[0];
  const double back = (std::min(o.at, o.copyAt) - o.from) * 1000.0 / kRate;
  const double most = (o.copyAt - at(0.045) - o.from) * 1000.0 / kRate;
  const int fade = at(0.005);
  const double before = largestDifference(run.data() + o.from - fade - at(0.020), plain.data() + o.from - fade - at(0.020),
                                          at(0.020));
  std::printf("room at -60 dB: covered %.1f ms before the onset (%.1f ms short of the most it may); "
              "the run before it as rendered within %.2g\n",
              back, -most, before);
  CHECK(back > 2.0 && back < 30.0);
  CHECK(before == 0.0);
}

// The reference erase (point 5): the run holds a noise in the closure, well
// before the onset's copy starts, that the recording's closure does not. It
// is brought down; from the copy's onset on, and before the vowel's end,
// nothing changes.
struct Erased
{
  std::vector<float> kept, erased;
  fill::Report report;
  int noiseFrom = 0, noiseTo = 0, vowelEnd = 0;
  double recordedDb = 0.0;
};

Erased eraseOverAClosure(bool withNoise)
{
  Erased e;
  int onset = 0;
  const auto source = closureThenOnset(onset);
  auto run = stretched(source, false);
  e.vowelEnd = static_cast<int>(0.1 * kRate + (at(0.50) - 0.1 * kRate) * kStretch);
  e.noiseFrom = e.vowelEnd + at(0.010);
  e.noiseTo = e.vowelEnd + at(0.028);
  if (withNoise)
    for (int i = e.noiseFrom; i < e.noiseTo; ++i)
      run[static_cast<size_t>(i)] += static_cast<float>(((i * 7919) % 200 - 100) * 0.00004);
  const std::function<double(double)> inputAt = [](double t) {
    return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / kStretch;
  };
  const std::function<double(double)> timelineAt = [](double s) {
    return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * kStretch;
  };
  const auto refine = [&](std::vector<float> &into, fill::Report *report) {
    into = run;
    fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, into.data(), 0,
                    static_cast<int>(into.size()), at(0.1),
                    at(0.1) + static_cast<int>((source.size() - at(0.2)) * kStretch), settings(), report);
  };
  fill::setEraseEnabled(false);
  refine(e.kept, nullptr);
  fill::setEraseEnabled(true);
  refine(e.erased, &e.report);
  e.recordedDb = highsDb(source.data(), at(0.510), at(0.550));
  return e;
}

void whatTheRunHoldsOverTheClosureIsBroughtDownToIt()
{
  const auto e = eraseOverAClosure(true);
  CHECK(e.report.onsets.size() == 1);
  if (e.report.onsets.size() != 1)
    return;
  const auto &o = e.report.onsets[0];
  const double was = highsDb(e.kept.data(), e.noiseFrom + at(0.002), e.noiseTo - at(0.002));
  const double is = highsDb(e.erased.data(), e.noiseFrom + at(0.002), e.noiseTo - at(0.002));
  std::printf("a noise in the closure, %.1f to %.1f ms before the copy's onset: the closure recorded %.1f dB, "
              "the run %.1f dB, erased %.1f dB (the band %.1f to %.1f ms before, %.1f dB)\n",
              (o.copyAt - e.noiseFrom) * 1000.0 / kRate, (o.copyAt - e.noiseTo) * 1000.0 / kRate, e.recordedDb, was, is,
              (o.copyAt - o.eraseFrom) * 1000.0 / kRate, (o.copyAt - o.eraseTo) * 1000.0 / kRate, o.erasedDb);
  CHECK(e.noiseTo < o.from);          // the noise lies before what the copy covers
  CHECK(was - e.recordedDb > 15.0);   // and is there to take away
  CHECK(is < was - 20.0);
  CHECK(o.erasedDb < 0.0);
}

void theEraseLeavesTheOnsetAndTheVowel()
{
  const auto e = eraseOverAClosure(true);
  CHECK(e.report.onsets.size() == 1);
  if (e.report.onsets.size() != 1)
    return;
  const auto &o = e.report.onsets[0];
  const double after = largestDifference(e.erased.data() + o.copyAt, e.kept.data() + o.copyAt,
                                         static_cast<int>(e.kept.size()) - o.copyAt);
  const int vowelTo = o.eraseFrom - at(0.006);
  const double before = largestDifference(e.erased.data(), e.kept.data(), vowelTo);
  std::printf("the erase: from the onset on off by %.2g, up to 6 ms before its band by %.2g; the band starts "
              "%.1f ms after the vowel's end\n",
              after, before, (o.eraseFrom - e.vowelEnd) * 1000.0 / kRate);
  CHECK(after == 0.0);
  CHECK(before == 0.0);
  CHECK(o.eraseFrom > e.vowelEnd - at(0.010)); // not into the vowel
  CHECK(o.eraseTo <= o.copyAt - at(0.003));
}

// It only takes away: no 4 ms of the band is louder than it was.
void theEraseOnlyTakesAway()
{
  const auto e = eraseOverAClosure(true);
  CHECK(e.report.onsets.size() == 1);
  if (e.report.onsets.size() != 1)
    return;
  const auto &o = e.report.onsets[0];
  double most = -200.0;
  for (int t = o.eraseFrom - at(0.006); t + at(0.004) <= o.copyAt; t += at(0.001))
    most = std::max(most, rmsDb(e.erased.data(), t, t + at(0.004)) - rmsDb(e.kept.data(), t, t + at(0.004)));
  std::printf("the erase: no 4 ms of its band more than %.2f dB over what it was\n", most);
  CHECK(most < 0.5);
}

// The level from 3 to 9 kHz over [from, to): Hann windows of 256, a plain
// transform of those bins.
double overThreeKilohertzDb(const float *x, int from, int to)
{
  double e = 0.0;
  int count = 0;
  for (int c = from; c + 256 <= to; c += 64, ++count)
    for (int bin = 16; bin <= 48; ++bin)
    {
      double re = 0.0, im = 0.0;
      for (int k = 0; k < 256; ++k)
      {
        const double v = x[c + k] * (0.5 - 0.5 * std::cos(2 * kPi * k / 256));
        re += v * std::cos(2 * kPi * bin * k / 256);
        im -= v * std::sin(2 * kPi * bin * k / 256);
      }
      e += re * re + im * im;
    }
  return 10.0 * std::log10(e / std::max(1, count) + 1.0e-20);
}

// A "z" straight out of a vowel that goes on under it: no closure. The run
// rings its noise back over the vowel's end, and the copy is not taken back
// over a voice that goes on, so over 2 kHz the erase takes away what is more
// than the recording holds there; under 2 kHz the vowel is left (煙幕
// 1:01.504 at 1.40x: seen as a fade-in of noise before the "z", the user,
// 2026-12-11).
void aRingOverAVoiceThatGoesOnIsTakenAwayOverTwoKilohertz()
{
  std::vector<float> source = room(at(1.4));
  for (int i = at(0.10); i < at(1.2); ++i)
  {
    double v = 0.0;
    for (int k = 1; k <= 8; ++k)
      v += std::sin(2 * kPi * 220.0 * k * i / kRate + 0.4 * k);
    // The voice drops as the "z" starts: played late, the copy would play it again.
    source[static_cast<size_t>(i)] += static_cast<float>((i < at(0.60) ? 0.1 : 0.02) * v);
  }
  const int onset = at(0.60);
  addBand(source, onset, at(0.66), 3000.0, 9000.0, 0.2, [](int i) { return std::min(1.0, i / (0.001 * kRate)); }, 5u);
  const std::function<double(double)> inputAt = [](double t) {
    return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / kStretch;
  };
  const std::function<double(double)> timelineAt = [](double s) {
    return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * kStretch;
  };
  const auto rendered = stretched(source, false);
  std::vector<float> runs[2];
  int copyAt = 0, onsets = 0;
  for (int on = 0; on < 2; ++on)
  {
    runs[on] = rendered;
    fill::Report report;
    fill::setEraseEnabled(on == 1);
    fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, runs[on].data(), 0,
                    static_cast<int>(runs[on].size()), at(0.1),
                    at(0.1) + static_cast<int>((source.size() - at(0.2)) * kStretch), settings(), &report);
    fill::setEraseEnabled(true);
    onsets = static_cast<int>(report.onsets.size());
    if (onsets == 1)
      copyAt = report.onsets[0].copyAt;
  }
  CHECK(onsets == 1);
  if (onsets != 1)
    return;
  const int T = static_cast<int>(timelineAt(onset));
  const int a = T - at(0.025), b = T - at(0.004);
  const int s = static_cast<int>(inputAt(a));
  const double recorded = overThreeKilohertzDb(source.data(), s, s + static_cast<int>((b - a) / kStretch));
  const double was = overThreeKilohertzDb(runs[0].data(), a, b), is = overThreeKilohertzDb(runs[1].data(), a, b);
  const double lowsWas = lowsDb(runs[0].data(), a, b), lowsIs = lowsDb(runs[1].data(), a, b);
  const double after = largestDifference(runs[0].data() + copyAt, runs[1].data() + copyAt, at(0.100));
  std::printf("a ring over a voice going on: highs %.1f -> %.1f dB (the recording %.1f), lows %.2f -> %.2f dB; from "
              "the onset on changed by %.2g\n",
              was, is, recorded, lowsWas, lowsIs, after);
  CHECK(was > recorded + 6.0);
  // On the map the copy no longer plays the rise a second time (that was 9
  // dB of what there was to take away, rule 27), and faded in in each
  // frequency from 13 ms earlier (rule 31) it takes 9 dB of the ring with
  // it: 8 dB is left to erase, and what stays is 5 dB less than it was
  // (-21.4 dB before rule 31).
  CHECK(is < was - 6.0);
  CHECK(is < recorded + 14.0);
  CHECK(std::abs(lowsIs - lowsWas) < 0.1);
  CHECK(after == 0.0);
}

// A consonant keeps its place and its length: the copy starts where the map
// has the onset and drops back past it to where it hands back. Placed for
// the hand-back all the way it was 12.5 ms late here, the "z" 60 ms long
// played 71 ms where the map has 84, the vowel before it that much longer
// (煙幕 1:01.498 at 1.40x, the copy 14.7 ms late: one of 40 onsets off the
// map; found by comparing the run with the recording along the map,
// 2026-12-11).
void anOnsetIsPlayedWhereTheMapHasItAndTheConsonantKeepsItsLength()
{
  std::vector<float> source = room(at(1.4));
  for (int i = at(0.10); i < at(1.2); ++i)
  {
    double v = 0.0;
    for (int k = 1; k <= 8; ++k)
      v += std::sin(2 * kPi * 220.0 * k * i / kRate + 0.4 * k);
    source[static_cast<size_t>(i)] += static_cast<float>((i < at(0.60) ? 0.1 : 0.02) * v);
  }
  const int onset = at(0.60), ends = at(0.66);
  addBand(source, onset, ends, 3000.0, 9000.0, 0.2, [](int i) { return std::min(1.0, i / (0.001 * kRate)); }, 5u);
  const std::function<double(double)> inputAt = [](double t) {
    return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / kStretch;
  };
  const std::function<double(double)> timelineAt = [](double s) {
    return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * kStretch;
  };
  auto run = stretched(source, false);
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, run.data(), 0,
                  static_cast<int>(run.size()), at(0.1), at(0.1) + static_cast<int>((source.size() - at(0.2)) * kStretch),
                  settings(), &report);
  CHECK(report.onsets.size() == 1);
  if (report.onsets.size() != 1)
    return;
  const int T = static_cast<int>(timelineAt(onset)), end = static_cast<int>(timelineAt(ends));
  // Where the "z" is in the run: within 12 dB of its level over 3 kHz.
  const double level = overThreeKilohertzDb(run.data(), T + at(0.020), T + at(0.040));
  int first = -1, last = -1;
  for (int c = T - at(0.040); c < end + at(0.040); c += at(0.001))
    if (overThreeKilohertzDb(run.data(), c, c + 256) > level - 12.0)
    {
      if (first < 0)
        first = c;
      last = c + 256;
    }
  std::printf("an onset on the map: the copy's %+.1f ms from it; the \"z\" from %+.1f ms to %+.1f ms after its end on "
              "the map, %.1f ms long (the recording's %.1f ms)\n",
              (report.onsets[0].copyAt - T) * 1000.0 / kRate, (first - T) * 1000.0 / kRate, (last - end) * 1000.0 / kRate,
              (last - first) * 1000.0 / kRate, (ends - onset) * 1000.0 / kRate);
  CHECK(std::abs(report.onsets[0].copyAt - T) <= at(0.002)); // the onset is found 1.3 ms before its rise
  CHECK(std::abs(first - T) <= at(0.006));
  CHECK(std::abs(last - end) <= at(0.012)); // the run's own end rings on, and the window is 6 ms
  CHECK(last - first > (ends - onset) * 1.30);
  // Dropped back, the copy is the recording where the map is at the hand-back.
  const auto &o = report.onsets[0];
  const int lag = o.handBack - static_cast<int>(std::llround(inputAt(o.handBack)));
  double off = 0.0;
  // (Past what is made again of the "z" over the voice, rule 42: that is
  // noise, and may end at the hand-back.)
  const int checked = std::max(o.handBack - at(0.003), o.madeTo);
  for (int i = checked; i < o.handBack; ++i)
    off = std::max(off, std::abs(static_cast<double>(run[static_cast<size_t>(i)]) - source[static_cast<size_t>(i - lag)]));
  std::printf("  the %.1f ms before the hand-back: off the recording where the map is by %.2g\n",
              (o.handBack - checked) * 1000.0 / kRate, off);
  CHECK(off < 1.0e-5);
}

// Rule 28: a voice that starts, with nothing steady to play twice. The copy
// was placed for its hand-back, the onset 3 to 17 ms late at 1.40x. Now it
// starts within a period of the map and drops back whole periods of the
// voice, one beat faded into the one before it - the same wave, so each of
// them is the recording still.
void aVoiceThatStartsIsOnTheMapAndDropsBackAPeriodAtATime()
{
  int onset = 0;
  const auto source = closureThenOnset(onset); // a 330 Hz voice from `onset`
  auto run = stretched(source, false);
  fill::Report report;
  const std::function<double(double)> inputAt = [](double t) {
    return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / kStretch;
  };
  const std::function<double(double)> timelineAt = [](double s) {
    return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * kStretch;
  };
  fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, run.data(), 0,
                  static_cast<int>(run.size()), at(0.1), at(0.1) + static_cast<int>((source.size() - at(0.2)) * kStretch),
                  settings(), &report);
  CHECK(report.onsets.size() == 1);
  if (report.onsets.size() != 1)
    return;
  const auto &o = report.onsets[0];
  const double period = kRate / 330.0;
  // (Rule 30: handed back before it is half a period ahead, it drops none.)
  CHECK(!o.periodAt.empty() || std::abs(o.copyAt - o.at) <= period / 2 + 1);
  // Within a period of where the map has it.
  CHECK(std::abs(o.copyAt - o.at) < period);
  int shift = o.shift;
  double seam = 0.0, off = 0.0;
  for (size_t i = 0; i < o.periodAt.size(); ++i)
  {
    // Whole periods, and past the first beat of the voice.
    const double beats = o.periodBy[i] / period;
    off = std::max(off, std::abs(beats - std::round(beats)));
    CHECK(std::round(beats) >= 1.0);
    CHECK(o.periodAt[i] >= o.copyAt + static_cast<int>(period));
    // Over the fade the two are one wave: it is the recording throughout.
    shift += o.periodBy[i];
    const int fade = std::min(at(0.005), o.periodBy[i]);
    seam = std::max(seam, largestDifference(run.data() + o.periodAt[i], source.data() + o.periodAt[i] - shift, fade));
  }
  std::printf("a voice's onset: the copy's %+.1f ms from the map, %d drops, off whole periods by %.3f, "
              "the fades within %.2g of the recording\n",
              (o.copyAt - o.at) * 1000.0 / kRate, static_cast<int>(o.periodAt.size()), off, seam);
  CHECK(off < 0.03);
  // (A period here is 145.45 samples and a drop a whole number of them:
  // 0.36 of a sample off at three periods, 0.025 of the 0.2 the voice is.)
  CHECK(seam < 0.05);
}

// Rule 30: a vowel as it opens, as loud from its first beat and its colour
// moving (a narrow formant from 500 to 1800 Hz in 90 ms). A few beats back it is
// another wave: dropped back all at once the onset was heard twice ("頭變成
// 兩顆", 晚餐歌 at 1.40x). It drops back a period at a time, or stays late.
// Rule 31. The engine's run of a voice is not the recording's wave: each
// harmonic in a phase of its own. Here the run has the vowel's harmonics from
// 1.2 kHz up turned half a period against the recording. Faded sample by
// sample the copy and the run cancel there half way through the hand-back;
// faded in each frequency nothing is lost.
void aVoiceHandedBackToAnotherWaveOfItselfLosesNoHarmonic()
{
  std::vector<float> source = room(at(1.4));
  addVowel(source, at(0.10), at(0.50), 220.0, 0.15, 0);
  const int onset = at(0.56);
  const auto vowel = [&](double i, bool turned) {
    const double seconds = (i - onset) / kRate;
    const double formant = 500.0 + 1300.0 * std::min(1.0, seconds / 0.090);
    double v = 0.0;
    for (int k = 1; k <= 10; ++k)
    {
      const double off = (200.0 * k - formant) / 250.0;
      v += std::sin(2 * kPi * 200.0 * k * i / kRate + 0.4 * k + (turned && k >= 6 ? kPi : 0.0)) / k *
           (0.3 + 6.0 * std::exp(-off * off));
    }
    return 0.1 * std::min(1.0, (i - onset) / (0.001 * kRate)) * std::min(1.0, (at(1.2) - i) / (0.005 * kRate)) * v;
  };
  for (int i = onset; i < at(1.2); ++i)
    source[static_cast<size_t>(i)] += static_cast<float>(vowel(i, false));
  const std::function<double(double)> inputAt = [](double t) {
    return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / kStretch;
  };
  const std::function<double(double)> timelineAt = [](double s) {
    return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * kStretch;
  };
  // The run: the vowel as it is that far into the recording, each harmonic
  // going on at its own frequency (what an engine plays), the upper ones turned.
  auto run = stretched(source, false);
  const int onsetAt = static_cast<int>(std::ceil(timelineAt(onset)));
  for (int t = onsetAt; t < static_cast<int>(run.size()) && inputAt(t) < at(1.2); ++t)
  {
    const double seconds = (inputAt(t) - onset) / kRate;
    const double formant = 500.0 + 1300.0 * std::min(1.0, seconds / 0.090);
    double v = 0.0;
    for (int k = 1; k <= 10; ++k)
    {
      const double off = (200.0 * k - formant) / 250.0;
      v += std::sin(2 * kPi * 200.0 * k * t / kRate + 0.4 * k + (k >= 6 ? kPi : 0.0)) / k * (0.3 + 6.0 * std::exp(-off * off));
    }
    run[static_cast<size_t>(t)] = static_cast<float>(
        0.1 * std::min(1.0, (t - onsetAt) / (0.001 * kRate)) * std::min(1.0, (at(1.2) - inputAt(t)) / (0.005 * kRate)) * v);
  }
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, run.data(), 0,
                  static_cast<int>(run.size()), at(0.1), at(0.1) + static_cast<int>((source.size() - at(0.2)) * kStretch),
                  settings(), &report);
  CHECK(report.onsets.size() == 1);
  if (report.onsets.size() != 1)
    return;
  const auto &o = report.onsets[0];
  // The harmonics from 1.2 to 2 kHz over 10 ms about `centre`.
  const auto upper = [&](int centre) {
    const int n = at(0.010);
    double e = 0.0;
    for (int k = 6; k <= 10; ++k)
    {
      double re = 0.0, im = 0.0;
      for (int i = 0; i < n; ++i)
      {
        const double hann = 0.5 - 0.5 * std::cos(2 * kPi * (i + 0.5) / n);
        const double x = run[static_cast<size_t>(centre - n / 2 + i)] * hann;
        re += x * std::cos(2 * kPi * 200.0 * k * i / kRate);
        im += x * std::sin(2 * kPi * 200.0 * k * i / kRate);
      }
      e += re * re + im * im;
    }
    return 10.0 * std::log10(e + 1.0e-20);
  };
  // Through the hand-back they are never under the way from where they are
  // before it to where they are after it (the vowel is opening: they rise).
  const int length = 1024;
  const int c0 = o.handBack - at(0.012), c1 = o.handBack + length + at(0.017);
  const double before = upper(c0), after = upper(c1);
  double least = 1000.0;
  for (int c = c0; c <= c1; c += at(0.001))
    least = std::min(least, upper(c) - (before + (after - before) * (c - c0) / (c1 - c0)));
  const fill::Report::Seam *handBack = nullptr;
  for (const auto &seam : report.seams)
    if (std::string(seam.kind) == "hand-back")
      handBack = &seam;
  CHECK(handBack != nullptr);
  if (handBack == nullptr)
    return;
  std::printf("a voice handed back to another wave of itself: 1.2 - 2 kHz %.1f dB before, %.1f dB after, at most %.1f dB under "
              "the way between them; the seam %.2f alike, dip %+.1f dB, %s\n",
              before, after, least, handBack->alike, handBack->dipDb, handBack->joined ? "in each frequency" : "sample by sample");
  CHECK(handBack->joined && handBack->at == o.handBack && handBack->length == length);
  // (5 dB: handed back where the fundamental is in step (rule 34), the
  // copy's last beat before it is played twice while the vowel opens -
  // 3 dB under the straight way there, before the join; a harmonic lost in
  // the join was 7 to 10 dB.)
  CHECK(least > -5.0);
  CHECK(handBack->dipDb > -2.0);
  // Before the first frame that is turned the copy is the recording still.
  int behind = o.shift;
  for (const int by : o.periodBy)
    behind += by;
  const int exactFrom = (o.periodAt.empty() ? o.copyAt : o.periodAt.back() + at(0.005)), exactTo = o.handBack - 512;
  if (exactTo > exactFrom)
    CHECK(largestDifference(run.data() + exactFrom, source.data() + exactFrom - behind, exactTo - exactFrom) < 1.0e-6);
}

// A burst, 26 ms of breath after it, then the voice ("da" 0:51.070 of 晚餐歌
// at 1.40x: its voice 27 ms after the burst). Dropped back at once, the copy
// left 13 ms into the voice and landed before it: the voice's start played
// twice, the two -0.17 alike across the drop (the user heard it, 2026-12-
// 12). No drop at once leaves or lands in the voice.
void aCopyIsNotDroppedBackAtOnceOutOfAVoice()
{
  for (const int gap : {at(0.016), at(0.022), at(0.028)})
  {
    std::vector<float> source = room(at(1.4));
    addVowel(source, at(0.10), at(0.50), 220.0, 0.15, 0);
    const int onset = at(0.56), voice = onset + gap;
    Random noise;
    for (int i = onset; i < onset + at(0.003); ++i)
      source[static_cast<size_t>(i)] += static_cast<float>(0.4 * std::exp(-(i - onset) / (0.0008 * kRate)) * (noise.next() - 0.5));
    addBand(source, onset + at(0.002), voice + at(0.010), 150.0, 6000.0, 0.06, [](int) { return 1.0; }, 9u);
    for (int i = voice; i < at(1.2); ++i)
    {
      double v = 0.0;
      for (int k = 1; k <= 10; ++k)
      {
        const double off = (200.0 * k - 900.0) / 300.0;
        v += std::sin(2 * kPi * 200.0 * k * i / kRate + 0.4 * k) / k * (0.3 + 6.0 * std::exp(-off * off));
      }
      source[static_cast<size_t>(i)] += static_cast<float>(
          0.1 * std::min(1.0, (i - voice) / (0.015 * kRate)) * std::min(1.0, (at(1.2) - i) / (0.005 * kRate)) * v);
    }
    auto run = stretched(source, false);
    const std::function<double(double)> inputAt = [](double t) {
      return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / kStretch;
    };
    const std::function<double(double)> timelineAt = [](double s) {
      return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * kStretch;
    };
    fill::Report report;
    fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, run.data(), 0,
                    static_cast<int>(run.size()), at(0.1), at(0.1) + static_cast<int>((source.size() - at(0.2)) * kStretch),
                    settings(), &report);
    CHECK(report.onsets.size() == 1);
    if (report.onsets.size() != 1)
      continue;
    const auto &o = report.onsets[0];
    // Where the voice starts in what is played, were nothing dropped.
    const int voiceAt = voice + o.shift;
    std::printf("a voice %.0f ms after its burst: the copy's onset %+.1f ms from the map; back %.1f ms at once at %+.1f ms from "
                "the voice, or %d beats\n",
                gap * 1000.0 / kRate, (o.copyAt - o.at) * 1000.0 / kRate, o.backAt >= 0 ? o.back * 1000.0 / kRate : 0.0,
                o.backAt >= 0 ? (o.backAt - voiceAt) * 1000.0 / kRate : 0.0, static_cast<int>(o.periodAt.size()));
    // Dropped at once only where all of it is before the voice: what it
    // leaves, the 5 ms it fades over.
    CHECK(o.backAt < 0 || o.backAt <= voiceAt);
    for (const auto &seam : report.seams)
      if (std::string(seam.kind) == "back")
      {
        std::printf("   the drop: %.2f alike, voiced %.2f\n", seam.alike, seam.voiced);
        CHECK(seam.voiced < 0.6);
      }
  }
}

// Rule 39. A "ta": a burst, 45 ms of aspiration whose colour moves, then the
// voice. The copy dropped back in the aspiration played 16.6 ms of it again,
// its bright patch twice (六等星 0:37.090 at 1.40x, the user, 2026-12-12).
// The time the drop makes room for is made again as noise that follows the
// recording; nothing is played twice, and the rest is the recording.
void aDropBackInANoiseIsMadeAgainAndNothingIsPlayedTwice()
{
  // (45 ms of aspiration, and 26: there the drop is next to the burst and
  // the noise steady for less than two colours' reach.)
  for (const double aspiration : {0.045, 0.026})
  {
  std::vector<float> source = room(at(1.4));
  addVowel(source, at(0.10), at(0.50), 220.0, 0.15, 0);
  const int onset = at(0.56), voice = onset + at(aspiration);
  Random noise;
  for (int i = onset; i < onset + at(0.003); ++i)
    source[static_cast<size_t>(i)] += static_cast<float>(0.4 * std::exp(-(i - onset) / (0.0008 * kRate)) * (noise.next() - 0.5));
  // The aspiration: a band that slides down, and a patch at 3 kHz 20 ms in.
  addBand(source, onset + at(0.002), voice + at(0.010), 5000.0, 9000.0, 0.05,
          [&](int i) { return std::max(0.0, 1.0 - i / (0.030 * kRate)); }, 9u);
  addBand(source, onset + at(0.002), voice + at(0.010), 2500.0, 6000.0, 0.05,
          [&](int i) { return std::min(1.0, i / (0.030 * kRate)); }, 10u);
  for (int i = voice; i < at(1.2); ++i)
  {
    double v = 0.0;
    for (int k = 1; k <= 10; ++k)
    {
      const double off = (200.0 * k - 900.0) / 300.0;
      v += std::sin(2 * kPi * 200.0 * k * i / kRate + 0.4 * k) / k * (0.3 + 6.0 * std::exp(-off * off));
    }
    source[static_cast<size_t>(i)] += static_cast<float>(
        0.1 * std::min(1.0, (i - voice) / (0.015 * kRate)) * std::min(1.0, (at(1.2) - i) / (0.005 * kRate)) * v);
  }
  auto run = stretched(source, false);
  const std::function<double(double)> inputAt = [](double t) {
    return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / kStretch;
  };
  const std::function<double(double)> timelineAt = [](double s) {
    return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * kStretch;
  };
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, run.data(), 0,
                  static_cast<int>(run.size()), at(0.1), at(0.1) + static_cast<int>((source.size() - at(0.2)) * kStretch),
                  settings(), &report);
  CHECK(report.onsets.size() == 1);
  if (report.onsets.size() != 1)
    continue;
  const auto &o = report.onsets[0];
  std::printf("a drop back in a noise of %.0f ms: back %.1f ms at %.1f ms after the onset, made again from %.1f to %.1f ms after it\n",
              aspiration * 1000.0, o.back * 1000.0 / kRate, (o.backAt - o.copyAt) * 1000.0 / kRate, (o.madeFrom - o.copyAt) * 1000.0 / kRate,
              (o.madeTo - o.copyAt) * 1000.0 / kRate);
  CHECK(o.backAt >= 0 && o.back >= at(0.005));
  CHECK(o.madeFrom >= o.copyAt + at(0.002) && o.madeTo > o.madeFrom && o.madeTo <= o.handBack);
  // The rest is the recording: on the map before, where it left after.
  double off = 0.0;
  for (int x = o.copyAt; x < o.madeFrom; ++x)
    off = std::max(off, std::abs(static_cast<double>(run[static_cast<size_t>(x)]) - source[static_cast<size_t>(x - o.shift)]));
  // (Up to where the hand-back's own fade starts: in a voice it is made in
  // each frequency, from 8 ms before, rule 31.)
  for (int x = o.madeTo; x < o.handBack - at(0.008); ++x)
    off = std::max(off, std::abs(static_cast<double>(run[static_cast<size_t>(x)]) - source[static_cast<size_t>(x - o.shift - o.back)]));
  // Nothing twice: over 2 kHz, no 8 ms from 3 ms after the onset to the
  // voice is the wave of what is 3 to 40 ms after it (played again as it
  // was, the two were one wave: 1.00; this noise, 80 sines, is 0.62 like
  // itself somewhere as recorded).
  const int from = o.copyAt - 4096, count = 16384;
  std::vector<double> high(static_cast<size_t>(count));
  {
    // The first difference twice: what is under 2 kHz goes down 12 dB an octave.
    for (int i = 0; i < count; ++i)
      high[static_cast<size_t>(i)] = run[static_cast<size_t>(from + i)] - 2.0 * run[static_cast<size_t>(from + i - 1)] +
                                     run[static_cast<size_t>(from + i - 2)];
  }
  double most = 0.0;
  const int W = at(0.008), voiceAt = voice + o.shift + o.back;
  for (int t = o.copyAt + at(0.003); t + W < voiceAt - at(0.040) + at(0.040); t += at(0.001))
    for (int lag = at(0.003); lag < at(0.040) && t + lag + W < voiceAt; lag += 2)
    {
      double ab = 0.0, aa = 1.0e-20, bb = 1.0e-20;
      for (int k = 0; k < W; ++k)
      {
        const double u = high[static_cast<size_t>(t - from + k)], v = high[static_cast<size_t>(t - from + lag + k)];
        ab += u * v;
        aa += u * u;
        bb += v * v;
      }
      most = std::max(most, ab / std::sqrt(aa * bb));
    }
  // The level of what is made: that of the recording it stands between.
  const auto level = [&](const float *x, int a, int b) {
    double e = 1.0e-20;
    for (int i = a; i < b; ++i)
    {
      const double d = x[i] - 2.0 * x[i - 1] + x[i - 2];
      e += d * d;
    }
    return 10.0 * std::log10(e / (b - a));
  };
  const int inFrom = o.madeFrom + at(0.006), inTo = o.madeTo - at(0.006);
  const double made = level(run.data(), inFrom, inTo);
  const double recorded = level(source.data(), o.madeFrom - o.shift - at(0.010), o.madeTo - o.shift - o.back + at(0.010));
  std::printf("  off the recording outside what is made by %.2g; over 2 kHz the most alike two places are %.2f; what is made "
              "%.1f dB, the recording about it %.1f dB\n",
              off, most, made, recorded);
  // Nothing before the burst: the 3 ms before it as quiet as recorded.
  const double quiet = level(run.data(), o.copyAt - at(0.003), o.copyAt) - level(source.data(), onset - at(0.003), onset);
  std::printf("  the 3 ms before the burst %+.1f dB of the recording's\n", quiet);
  CHECK(quiet < 6.0);
  CHECK(off < 1.0e-5);
  CHECK(most < 0.8);
  CHECK(std::abs(made - recorded) < 3.0);
  }
}

// Rule 40. A vowel that opens out of a nasal ("me", "ni" of 六等星 0:37.683
// and 0:37.968 at 1.40x, the user in RX, 2026-12-12): the nasal hums on
// under it, so nothing rises fast enough by the whole band for an onset, and
// the run kept signalsmith's ring of the vowel's highs before it. Over 1 kHz
// what the run holds over the recording's own before the rise is taken away;
// the voice under it and everything from the rise on stay as they were.
void theRingBeforeAVowelOutOfANasalIsTakenAway()
{
  std::vector<float> source = room(at(1.4));
  const int onset = at(0.56);
  for (int i = at(0.15); i < at(1.2); ++i)
  {
    // The nasal: 200 Hz and two more, on through the vowel; the vowel adds
    // what is over 1 kHz from the onset, at once.
    double v = 0.0;
    for (int k = 1; k <= 3; ++k)
      v += std::sin(2 * kPi * 200.0 * k * i / kRate + 0.4 * k) / k;
    double high = 0.0;
    if (i >= onset)
      for (int k = 6; k <= 40; ++k)
        high += std::sin(2 * kPi * 200.0 * k * i / kRate + 1.3 * k * k) / std::sqrt(static_cast<double>(k));
    const double in = std::min(1.0, (i - at(0.15)) / (0.02 * kRate)) * std::min(1.0, (at(1.2) - i) / (0.02 * kRate));
    source[static_cast<size_t>(i)] += static_cast<float>(0.1 * in * (v + 0.5 * std::min(1.0, (i - onset) / (0.001 * kRate)) * high));
  }
  const auto before = stretched(source, false);
  auto run = before;
  const std::function<double(double)> inputAt = [](double t) {
    return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / kStretch;
  };
  const std::function<double(double)> timelineAt = [](double s) {
    return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * kStretch;
  };
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, run.data(), 0,
                  static_cast<int>(run.size()), at(0.1), at(0.1) + static_cast<int>((source.size() - at(0.2)) * kStretch),
                  settings(), &report);
  // No onset by the whole band: nothing is copied.
  CHECK(report.onsets.empty());
  const int T = static_cast<int>(timelineAt(onset));
  // Over 1 kHz or so: the second difference's power.
  const auto highs = [](const float *x, int a, int b) {
    double e = 1.0e-20;
    for (int i = a; i < b; ++i)
    {
      const double d = x[i] - 2.0 * x[i - 1] + x[i - 2];
      e += d * d;
    }
    return 10.0 * std::log10(e / (b - a));
  };
  const double was = highs(before.data(), T - at(0.018), T - at(0.005)), is = highs(run.data(), T - at(0.018), T - at(0.005));
  const double recorded = highs(source.data(), onset - at(0.015), onset - at(0.002));
  double changedAfter = 0.0, changedLow = 0.0, low = 1.0e-20;
  for (int i = T; i < T + at(0.1); ++i)
    changedAfter = std::max(changedAfter, std::abs(static_cast<double>(run[static_cast<size_t>(i)]) - before[static_cast<size_t>(i)]));
  // Under it: a mean over 2.5 ms (200 Hz and 400 Hz stay, what is over 1 kHz goes).
  const int box = at(0.0025);
  for (int c = T - at(0.020); c < T - at(0.004); c += box / 4)
  {
    double a = 0.0, b = 0.0;
    for (int i = c - box / 2; i < c + box / 2; ++i)
    {
      a += before[static_cast<size_t>(i)];
      b += run[static_cast<size_t>(i)];
    }
    changedLow += (a - b) * (a - b);
    low += a * a;
  }
  std::printf("a vowel out of a nasal: the 18 to 5 ms before it hold, over 1 kHz, %.1f dB over the recording as run and %.1f "
              "dB after; under it changed by %.1f dB of itself; from the rise on by %.2g\n",
              was - recorded, is - recorded, 10.0 * std::log10(changedLow / low + 1.0e-20), changedAfter);
  CHECK(was - recorded > 8.0);
  CHECK(is < was - 6.0);
  CHECK(is - recorded > -3.0);
  CHECK(10.0 * std::log10(changedLow / low + 1.0e-20) < -30.0);
  CHECK(changedAfter == 0.0);
}

void aVowelThatOpensIsNotDroppedBackOntoAnotherWave()
{
  std::vector<float> source = room(at(1.4));
  addVowel(source, at(0.10), at(0.50), 220.0, 0.15, 0);
  const int onset = at(0.56);
  for (int i = onset; i < at(1.2); ++i)
  {
    const double seconds = static_cast<double>(i - onset) / kRate;
    const double formant = 500.0 + 1300.0 * std::min(1.0, seconds / 0.090);
    double v = 0.0;
    for (int k = 1; k <= 10; ++k)
    {
      const double off = (200.0 * k - formant) / 250.0;
      v += std::sin(2 * kPi * 200.0 * k * i / kRate + 0.4 * k) / k * (0.3 + 6.0 * std::exp(-off * off));
    }
    const double rise = std::min(1.0, (i - onset) / (0.001 * kRate)), fall = std::min(1.0, (at(1.2) - i) / (0.005 * kRate));
    source[static_cast<size_t>(i)] += static_cast<float>(0.1 * rise * fall * v);
  }
  auto run = stretched(source, false);
  const auto engine = run;
  fill::Report report;
  const std::function<double(double)> inputAt = [](double t) {
    return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / kStretch;
  };
  const std::function<double(double)> timelineAt = [](double s) {
    return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * kStretch;
  };
  fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, run.data(), 0,
                  static_cast<int>(run.size()), at(0.1), at(0.1) + static_cast<int>((source.size() - at(0.2)) * kStretch),
                  settings(), &report);
  CHECK(report.onsets.size() == 1);
  if (report.onsets.size() != 1)
    return;
  const auto &o = report.onsets[0];
  // Where it hands back, the copy and the engine's own run are one wave: in
  // step with the run, not with the map (the engine's phase is its own).
  int behind = o.shift;
  for (const int by : o.periodBy)
    behind += by;
  // In the voice's fundamental (rule 34): each as its mean over half a
  // period of the 200 Hz, which leaves nothing of the even harmonics.
  const int box = kRate / 200 / 2;
  const auto low = [&](const std::vector<float> &wave, int i) {
    double sum = 0.0;
    for (int k = i - box / 2; k < i - box / 2 + box; ++k)
      sum += wave[static_cast<size_t>(k)];
    return sum / box;
  };
  const auto apartAt = [&](int lag) {
    double e = 0.0, s2 = 1.0e-12;
    for (int k = 0; k < at(0.010); ++k)
    {
      const double u = low(engine, o.handBack + k), v = low(source, o.handBack + k - lag);
      e += (u - v) * (u - v);
      s2 += v * v;
    }
    return e / s2;
  };
  const double inStep = apartAt(behind), onMap = apartAt(o.handBack - static_cast<int>(std::floor(inputAt(o.handBack))));
  double best = 1.0e9;
  for (int lag = behind - kRate / 400; lag <= behind + kRate / 400; ++lag)
    best = std::min(best, apartAt(lag));
  std::printf("  the hand-back, in the fundamental: the copy %.3f of the level from the engine's run (the nearest within half a "
              "period %.3f), the recording on the map %.3f\n",
              inStep, best, onMap);
  CHECK(inStep <= best + 0.02);
  CHECK(inStep < 0.5);
  CHECK(inStep < 0.5 * onMap);
  std::printf("a vowel that opens: the copy's %+.1f ms from the map; back %.1f ms at once (%.2f alike) or %d drops\n",
              (o.copyAt - o.at) * 1000.0 / kRate, o.backAt >= 0 ? o.back * 1000.0 / kRate : 0.0, o.backAlike,
              static_cast<int>(o.periodAt.size()));
  // The seams it tells of (Report::Seam): each beat dropped is one wave with
  // the one before it, and the hand-back is told as far apart as measured
  // here (alike = 1 - half of what the two differ by, of their level).
  int beats = 0, handBacks = 0;
  for (const auto &seam : report.seams)
  {
    if (std::string(seam.kind) == "beat")
    {
      ++beats;
      CHECK(seam.alike > 0.8 && seam.voiced > 0.8);
    }
    if (std::string(seam.kind) == "hand-back")
    {
      ++handBacks;
      // (All of the two, as the seam has it: not only the fundamental.)
      double e = 0.0, s2 = 1.0e-12;
      for (int k = 0; k < at(0.010); ++k)
      {
        const double u = engine[static_cast<size_t>(o.handBack + k)], v = source[static_cast<size_t>(o.handBack + k - behind)];
        e += (u - v) * (u - v);
        s2 += v * v;
      }
      std::printf("  the hand-back's seam: %.2f alike (all of the two %.3f of the level apart)\n", seam.alike, e / s2);
      // What is over the fundamental is not in step there: joined in each
      // frequency (rule 31).
      CHECK(seam.at == o.handBack && seam.joined);
    }
  }
  CHECK(beats == static_cast<int>(o.periodAt.size()) && handBacks == 1);
  // Rule 30: never at once, the onset within half a period of the map, and
  // each drop one period of the 200 Hz voice.
  CHECK(o.backAt < 0);
  CHECK(std::abs(o.copyAt - o.at) <= at(0.0025) + 1);
  for (const int by : o.periodBy)
    CHECK(std::abs(by / (kRate / 200.0) - 1.0) < 0.05);
}

// Rule 38: a voice that starts with every other beat the stronger (twice its
// period, as the recording has it for its first beats) and then is itself.
// The period the hand-back is placed by is kept near the one the voice
// started with, so it stays twice the voice's own: a mean over half of that
// is over a whole period of the fundamental and leaves nothing of it to
// place by (晚餐歌 1:15.682 at 1.40x: one beat 4.65 ms among beats of 3.2 ms).
// Placed by the shortest period the recording has there, the copy and the
// run are in step in the fundamental where it hands back.
void aVoiceThatStartsOnEveryOtherBeatHandsBackInStep()
{
  for (const double hz : {200.0, 240.0, 300.0})
  {
    std::vector<float> source = room(at(1.4));
    addVowel(source, at(0.10), at(0.50), 220.0, 0.15, 0);
    const int onset = at(0.56);
    for (int i = onset; i < at(1.2); ++i)
    {
      const double seconds = static_cast<double>(i - onset) / kRate;
      double v = 0.0;
      for (int k = 1; k <= 10; ++k)
      {
        const double off = (hz * k - 900.0) / 300.0;
        v += std::sin(2 * kPi * hz * k * i / kRate + 0.4 * k) / k * (0.3 + 6.0 * std::exp(-off * off));
      }
      // Every other beat the stronger, less of it over the first 40 ms.
      const double other = 0.6 * std::max(0.0, 1.0 - seconds / 0.040);
      v *= 1.0 + other * std::sin(2 * kPi * 0.5 * hz * i / kRate);
      const double rise = std::min(1.0, (i - onset) / (0.001 * kRate)), fall = std::min(1.0, (at(1.2) - i) / (0.005 * kRate));
      source[static_cast<size_t>(i)] += static_cast<float>(0.1 * rise * fall * v);
    }
    auto run = stretched(source, false);
    const auto engine = run;
    fill::Report report;
    const std::function<double(double)> inputAt = [](double t) {
      return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / kStretch;
    };
    const std::function<double(double)> timelineAt = [](double s) {
      return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * kStretch;
    };
    fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, run.data(), 0,
                    static_cast<int>(run.size()), at(0.1), at(0.1) + static_cast<int>((source.size() - at(0.2)) * kStretch),
                    settings(), &report);
    CHECK(report.onsets.size() == 1);
    if (report.onsets.size() != 1)
      continue;
    const auto &o = report.onsets[0];
    int behind = o.shift;
    for (const int by : o.periodBy)
      behind += by;
    const int period = static_cast<int>(kRate / hz), box = period / 2;
    const auto low = [&](const std::vector<float> &wave, int i) {
      double sum = 0.0;
      for (int k = i - box / 2; k < i - box / 2 + box; ++k)
        sum += wave[static_cast<size_t>(k)];
      return sum / box;
    };
    const auto apartAt = [&](int lag) {
      double e = 0.0, s2 = 1.0e-12;
      for (int k = 0; k < at(0.010); ++k)
      {
        const double u = low(engine, o.handBack + k), v = low(source, o.handBack + k - lag);
        e += (u - v) * (u - v);
        s2 += v * v;
      }
      return e / s2;
    };
    double best = 1.0e9;
    int bestLag = behind;
    for (int lag = behind - period / 2; lag <= behind + period / 2; ++lag)
      if (apartAt(lag) < best)
      {
        best = apartAt(lag);
        bestLag = lag;
      }
    std::printf("a %.0f Hz voice that starts on every other beat: handed back %.1f ms in, %d beats dropped; in the fundamental "
                "%.3f of the level apart, %.2f of a period from the nearest (%.3f)\n",
                hz, (o.handBack - o.copyAt) * 1000.0 / kRate, static_cast<int>(o.periodAt.size()), apartAt(behind),
                static_cast<double>(behind - bestLag) / period, best);
    CHECK(o.handBack > 0);
    CHECK(std::abs(behind - bestLag) <= 0.1 * period);
  }
}

// Rule 29: an "s" and the quiet after it labelled as one span. Its one join
// went into the quiet - the "s" at rate 1, its end 0.29 of its length before
// the map has it, and the time the stretch adds made again as noise after it
// (晚餐歌 3:00.377 at 1.40x). Cut where the "s" ends: the join is in the "s",
// its end is on the map, and the quiet is left to the run.
void aSoundAndTheQuietAfterItAreNotOneNoise()
{
  std::vector<float> source = room(at(1.0));
  addVowel(source, at(0.05), at(0.25), 180.0, 0.12, 0);
  const int from = at(0.30), ends = at(0.42), to = at(0.52);
  const int length = ends - from;
  addBand(source, from, ends, 4000.0, 9000.0, 0.05,
          [length](int i) { return std::min({1.0, i / (0.005 * kRate), (length - i) / (0.005 * kRate)}); }, 21u);
  addVowel(source, to, at(0.9), 180.0, 0.12, 0);
  std::vector<float> run(static_cast<size_t>(source.size() * kStretch) + 10, 0.0f);
  const fill::Span span{static_cast<int>(std::ceil(from * kStretch)), static_cast<int>(std::ceil(to * kStretch)), 7};
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), kInputAt, kTimelineAt, {span}, run.data(), 0,
                  static_cast<int>(run.size()), 0, static_cast<int>(run.size()), settings(), &report);
  CHECK(report.spans.size() == 1);
  if (report.spans.size() != 1)
    return;
  const int onTheMap = static_cast<int>(ends * kStretch);
  // Where the "s" ends in the run: the last 5 ms within 12 dB of it.
  const double level = highsDb(source.data(), from + at(0.020), ends - at(0.020));
  int last = span.start;
  for (int c = span.start; c < span.end; c += at(0.001))
    if (highsDb(run.data(), c, c + at(0.005)) > level - 12.0)
      last = c + at(0.005);
  const double after = highsDb(run.data(), onTheMap + at(0.020), span.end - at(0.010));
  std::printf("an \"s\" and its quiet: the span ends %+.1f ms from the end of the \"s\" on the map, the \"s\" itself "
              "%+.1f ms; the quiet after it %.1f dB (the \"s\" %.1f dB)\n",
              (report.spans[0].end - onTheMap) * 1000.0 / kRate, (last - onTheMap) * 1000.0 / kRate, after, level);
  CHECK(report.spans[0].filled);
  CHECK(std::abs(report.spans[0].end - onTheMap) <= at(0.012));
  CHECK(std::abs(last - onTheMap) <= at(0.012));
  CHECK(after < level - 40.0);
}

// Rule 32: the run rings an "s" on past where the map ends it. The fill,
// ending on the map, handed back to that: the "s" ended and 25 ms more of
// it came after (晚餐歌 3:57.387 and 4:10.400 at 1.40x). The fill plays on
// into the quiet until the run is quiet too. And what is left to the run
// and is not the recording is told (Report::Off): a blip of the run 45 ms
// into the quiet, which nothing covers.
void theRunsRingAfterASoundIsNotHeardAgain()
{
  for (const bool blip : {false, true})
  {
    std::vector<float> source = room(at(1.0));
    addVowel(source, at(0.05), at(0.25), 180.0, 0.12, 0);
    const int from = at(0.30), ends = at(0.42), to = at(0.52);
    const int length = ends - from;
    addBand(source, from, ends, 4000.0, 9000.0, 0.05,
            [length](int i) { return std::min({1.0, i / (0.005 * kRate), (length - i) / (0.005 * kRate)}); }, 21u);
    addVowel(source, to, at(0.9), 180.0, 0.12, 0);
    std::vector<float> run(static_cast<size_t>(source.size() * kStretch) + 10, 0.0f);
    const int onTheMap = static_cast<int>(ends * kStretch);
    // The run: its "s" goes on 25 ms past the map's end.
    const int ring = at(0.055);
    addBand(run, onTheMap - at(0.030), onTheMap + at(0.025), 4000.0, 9000.0, 0.05,
            [ring](int i) { return std::min(1.0, (ring - i) / (0.003 * kRate)); }, 33u);
    if (blip)
      addBand(run, onTheMap + at(0.045), onTheMap + at(0.060), 4000.0, 9000.0, 0.05, [](int) { return 1.0; }, 35u);
    const auto rung = run;
    const fill::Span span{static_cast<int>(std::ceil(from * kStretch)), static_cast<int>(std::ceil(to * kStretch)), 7};
    fill::Report report;
    fill::refineRun(source.data(), static_cast<int>(source.size()), kInputAt, kTimelineAt, {span}, run.data(), 0,
                    static_cast<int>(run.size()), 0, static_cast<int>(run.size()), settings(), &report);
    CHECK(report.spans.size() == 1 && report.spans[0].filled);
    const double level = highsDb(source.data(), from + at(0.020), ends - at(0.020));
    const double was = highsDb(rung.data(), onTheMap + at(0.008), onTheMap + at(0.022));
    const double now = highsDb(run.data(), onTheMap + at(0.008), onTheMap + at(0.022));
    std::printf("the run's ring after an \"s\"%s: 8 to 22 ms past its end on the map %.1f dB as rendered, %.1f dB now (the "
                "\"s\" %.1f dB); %d places told as off the recording\n",
                blip ? ", and a blip in the quiet" : "", was, now, level, static_cast<int>(report.offs.size()));
    CHECK(was > level - 6.0); // what is to be covered is there
    CHECK(now < level - 30.0);
    // And up to the next sound nothing of it early: what it plays on is the
    // recording ahead of the map (rule 32, seen by the user in RX after
    // 3:57.387: 8 ms of the next sound, 10 dB over the quiet).
    const int next = static_cast<int>(to * kStretch);
    double early = -200.0;
    for (int c = onTheMap + at(0.030); c + at(0.003) <= next - at(0.010); c += at(0.001))
      if (!blip || c + at(0.003) <= onTheMap + at(0.040))
        early = std::max(early, highsDb(run.data(), c, c + at(0.003)));
    std::printf("  the loudest 3 ms from 30 ms past its end to 10 ms before the next sound: %.1f dB\n", early);
    CHECK(early < level - 30.0);
    if (!blip)
      CHECK(report.offs.empty());
    else
    {
      CHECK(report.offs.size() == 1);
      if (report.offs.size() == 1)
      {
        std::printf("  told: %.1f ms into the quiet, %.1f ms, %+.1f dB\n", (report.offs[0].at - onTheMap) * 1000.0 / kRate,
                    report.offs[0].length * 1000.0 / kRate, report.offs[0].db);
        CHECK(report.offs[0].db > 10.0 && report.offs[0].at <= onTheMap + at(0.047) &&
              report.offs[0].at >= onTheMap + at(0.035) && report.offs[0].at + report.offs[0].length >= onTheMap + at(0.058) &&
              report.offs[0].length <= at(0.035));
      }
    }
  }
}

// Rule 32: an "s", 43 ms of quiet, a breath, labelled as one span. Too near
// the end of the "s" to be cut off, the breath was left to the run with the
// quiet (晚餐歌 1:29.100 at 1.40x). The quiet ends where the breath starts:
// the breath is a span of its own.
void aBreathSoonAfterASoundIsNotLeftToTheRun()
{
  std::vector<float> source = room(at(1.2));
  addVowel(source, at(0.05), at(0.25), 180.0, 0.12, 0);
  const int from = at(0.30), ends = at(0.42), breath = at(0.463), to = at(0.70);
  const int length = ends - from;
  addBand(source, from, ends, 4000.0, 9000.0, 0.05,
          [length](int i) { return std::min({1.0, i / (0.005 * kRate), (length - i) / (0.005 * kRate)}); }, 21u);
  addBand(source, breath, to, 1500.0, 9000.0, 0.03, [](int i) { return std::min(1.0, i / (0.010 * kRate)); }, 23u);
  addVowel(source, to + at(0.02), at(1.1), 180.0, 0.12, 0);
  std::vector<float> run(static_cast<size_t>(source.size() * kStretch) + 10, 0.0f);
  const fill::Span span{static_cast<int>(std::ceil(from * kStretch)), static_cast<int>(std::ceil(to * kStretch)), 7};
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), kInputAt, kTimelineAt, {span}, run.data(), 0,
                  static_cast<int>(run.size()), 0, static_cast<int>(run.size()), settings(), &report);
  const int onTheMap = static_cast<int>(breath * kStretch);
  const double recorded = highsDb(source.data(), breath + at(0.020), breath + at(0.060));
  const double played = highsDb(run.data(), onTheMap + at(0.030), onTheMap + at(0.080));
  std::printf("a breath 43 ms after an \"s\": %d spans, the second from %+.1f ms of the breath on the map; the breath %.1f dB "
              "(recorded %.1f dB)\n",
              static_cast<int>(report.spans.size()),
              report.spans.size() == 2 ? (report.spans[1].start - onTheMap) * 1000.0 / kRate : 0.0, played, recorded);
  CHECK(report.spans.size() == 2);
  if (report.spans.size() != 2)
    return;
  CHECK(report.spans[0].filled && report.spans[1].filled);
  CHECK(report.spans[1].start <= onTheMap + at(0.005) && report.spans[1].start >= onTheMap - at(0.045));
  CHECK(std::abs(played - recorded) < 3.0);
}

// Rule 35: an "s" with 45 ms of closure in the middle of it, labelled as one
// span (too short either side to be cut in two). Its one join lies in the
// closure, made again as noise of the colour and level of the 20 ms either
// side - the "s", not the closure (晚餐歌 2:52.107 at 1.40x: 32 dB over the
// recording from 1 to 2 kHz for 44 ms, the user in RX). The run there is
// what was recorded: the span is left to it. The same "s" with no closure in
// it, whose fill is the "s", is kept.
void aFillThatIsNotTheRecordingOnTheMapIsLeftToTheRun()
{
  for (const bool closure : {true, false})
  {
    std::vector<float> source = room(at(1.2));
    addVowel(source, at(0.05), at(0.25), 180.0, 0.12, 0);
    const int from = at(0.30), to = at(0.42), c0 = at(0.3375), c1 = at(0.3825);
    const auto shape = [=](int length, bool held) {
      return [=](int i) {
        const double edge = std::min({1.0, i / (0.004 * kRate), (length - i) / (0.004 * kRate)});
        const double middle = i * (to - from) / length + from; // where in the recording
        return held && middle >= c0 && middle < c1 ? 0.0 : edge;
      };
    };
    addBand(source, from, to, 3000.0, 9000.0, 0.05, shape(to - from, closure), 21u);
    addVowel(source, to + at(0.08), at(1.1), 180.0, 0.12, 0);
    // The run: the same sound where the map has it (another noise of the same colour).
    std::vector<float> run(static_cast<size_t>(source.size() * kStretch) + 10, 0.0f);
    const int r0 = static_cast<int>(from * kStretch), r1 = static_cast<int>(to * kStretch);
    addBand(run, r0, r1, 3000.0, 9000.0, 0.05, shape(r1 - r0, closure), 31u);
    const auto engine = run;
    const fill::Span span{static_cast<int>(std::ceil(from * kStretch)), static_cast<int>(std::ceil(to * kStretch)), 7};
    auto checked = settings();
    checked.checkAgainstTheMap = true;
    fill::Report report;
    fill::refineRun(source.data(), static_cast<int>(source.size()), kInputAt, kTimelineAt, {span}, run.data(), 0,
                    static_cast<int>(run.size()), 0, static_cast<int>(run.size()), checked, &report);
    int filled = 0;
    for (const auto &one : report.spans)
      filled += one.filled ? 1 : 0;
    double changed = 0.0;
    for (size_t i = 0; i < run.size(); ++i)
      changed = std::max(changed, static_cast<double>(std::abs(run[i] - engine[i])));
    std::printf("%s: %d spans, %d filled, %d left to the run", closure ? "an \"s\" with a closure in it" : "an \"s\"",
                static_cast<int>(report.spans.size()), filled, static_cast<int>(report.unfilled.size()));
    if (!report.unfilled.empty())
      std::printf(" (%+.0f dB in band %d for %.0f ms, %.0f ms into the span)", report.unfilled[0].db, report.unfilled[0].band,
                  report.unfilled[0].length * 1000.0 / kRate, (report.unfilled[0].at - span.start) * 1000.0 / kRate);
    std::printf("; the run changed by at most %.2g\n", changed);
    if (closure)
    {
      CHECK(report.spans.size() == 1 && report.unfilled.size() == 1 && filled == 0);
      CHECK(changed == 0.0);
      if (report.unfilled.size() == 1)
        CHECK(report.unfilled[0].db > 8.0 && report.unfilled[0].at >= static_cast<int>(c0 * kStretch) - at(0.012) &&
              report.unfilled[0].at < static_cast<int>(c1 * kStretch));
    }
    else
    {
      CHECK(report.unfilled.empty() && filled == 1);
      CHECK(changed > 0.001);
    }
  }
}

// Rule 36: an "s" of 50 ms and the 45 ms of closure after it, labelled as one
// span - too short to be cut with 60 ms either side. Its join was in the
// "s" and all after it at rate 1: the "s" ended 0.4 of the closure after the
// map ends it (晚餐歌 2:52.736 at 1.40x, 30 ms). Cut off where it ends, the
// "s" ends on the map and the closure is left to the run.
void aShortSoundIsCutOffFromTheQuietAfterIt()
{
  std::vector<float> source = room(at(1.2));
  addVowel(source, at(0.05), at(0.25), 180.0, 0.12, 0);
  const int from = at(0.30), ends = at(0.35), to = at(0.395);
  const int length = ends - from;
  addBand(source, from, ends, 3000.0, 9000.0, 0.05,
          [length](int i) { return std::min({1.0, i / (0.004 * kRate), (length - i) / (0.004 * kRate)}); }, 41u);
  addVowel(source, to, at(1.1), 180.0, 0.12, 0);
  std::vector<float> run(static_cast<size_t>(source.size() * kStretch) + 10, 0.0f);
  const fill::Span span{static_cast<int>(std::ceil(from * kStretch)), static_cast<int>(std::ceil(to * kStretch)), 7};
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), kInputAt, kTimelineAt, {span}, run.data(), 0,
                  static_cast<int>(run.size()), 0, static_cast<int>(run.size()), settings(), &report);
  const int endsAt = static_cast<int>(ends * kStretch);
  const double inIt = highsDb(run.data(), endsAt - at(0.020), endsAt - at(0.008));
  const double after = highsDb(run.data(), endsAt + at(0.008), endsAt + at(0.020));
  std::printf("an \"s\" of 50 ms with 45 ms of closure: %d span(s), the first to %+.1f ms of the \"s\"'s end on the map; "
              "the \"s\" %.1f dB before its end on the map, %.1f dB after\n",
              static_cast<int>(report.spans.size()), report.spans.empty() ? 0.0 : (report.spans[0].end - endsAt) * 1000.0 / kRate,
              inIt, after);
  CHECK(report.spans.size() == 1 && report.spans[0].filled);
  if (report.spans.size() == 1)
    CHECK(std::abs(report.spans[0].end - endsAt) <= at(0.012));
  CHECK(inIt > -45.0);
  CHECK(after < inIt - 15.0);
}

// Rule 36: a tick where the span starts (the mouth closing), 55 ms of
// closure, then the burst and its noise. The tick was taken for the burst
// and the span played at rate 1 from it: the burst 0.4 of 59 ms early (晚餐歌
// 0:20.441 at 1.40x). The span starts 5 ms before the burst.
void aTickBeforeTheClosureIsNotTheBurst()
{
  std::vector<float> source = room(at(1.2));
  addVowel(source, at(0.05), at(0.25), 180.0, 0.12, 0);
  const int from = at(0.30), tick = at(0.302), burst = at(0.361), to = at(0.42);
  addBand(source, tick, tick + at(0.004), 3000.0, 9000.0, 0.05, [](int) { return 1.0; }, 51u);
  addBand(source, burst, to, 3000.0, 9000.0, 0.15, [](int i) { return i < 0.004 * kRate ? 1.0 : 0.5; }, 53u);
  addVowel(source, to, at(1.1), 180.0, 0.12, 0);
  std::vector<float> run(static_cast<size_t>(source.size() * kStretch) + 10, 0.0f);
  const fill::Span span{static_cast<int>(std::ceil(from * kStretch)), static_cast<int>(std::ceil(to * kStretch)), 7};
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), kInputAt, kTimelineAt, {span}, run.data(), 0,
                  static_cast<int>(run.size()), 0, static_cast<int>(run.size()), settings(), &report);
  const int burstAt = static_cast<int>(burst * kStretch);
  const double before = highsDb(run.data(), burstAt - at(0.020), burstAt - at(0.008));
  const double at5 = highsDb(run.data(), burstAt + at(0.001), burstAt + at(0.004));
  std::printf("a tick, 55 ms of closure, a burst: %d span(s), the first from %+.1f ms of the burst on the map; "
              "%.1f dB from 20 to 8 ms before the burst on the map, %.1f dB in its first ms\n",
              static_cast<int>(report.spans.size()), report.spans.empty() ? 0.0 : (report.spans[0].start - burstAt) * 1000.0 / kRate,
              before, at5);
  CHECK(report.spans.size() == 1 && report.spans[0].filled && report.spans[0].type == fill::NoiseType::Plosive);
  if (report.spans.size() == 1)
    CHECK(std::abs(report.spans[0].start - (burstAt - at(0.005) * kStretch)) <= at(0.004));
  CHECK(before < -60.0);
  CHECK(at5 > -40.0);
}

// Rule 29: a plosive labelled with 25 ms of its closure. Its burst outside
// the 20 ms it is looked for in, it was taken for other noise and the time
// the stretch adds made again in the middle of the burst (晚餐歌 3:13.774 at
// 1.40x, two bursts). The span starts 5 ms before the burst.
void aClosureBeforeTheBurstIsNoPartOfItsNoise()
{
  std::vector<float> source = room(at(1.0));
  addVowel(source, at(0.05), at(0.25), 180.0, 0.12, 0);
  const int from = at(0.30), burst = at(0.325), to = at(0.375);
  addBand(source, burst, to, 1500.0, 7000.0, 0.1,
          [](int i) { return std::min(1.0, i / (0.0005 * kRate)) * std::exp(-i / (0.015 * kRate)); }, 23u);
  addVowel(source, to, at(0.9), 180.0, 0.12, at(0.005));
  std::vector<float> run(static_cast<size_t>(source.size() * kStretch) + 10, 0.0f);
  const fill::Span span{static_cast<int>(std::ceil(from * kStretch)), static_cast<int>(std::ceil(to * kStretch)), 7};
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), kInputAt, kTimelineAt, {span}, run.data(), 0,
                  static_cast<int>(run.size()), 0, static_cast<int>(run.size()), settings(), &report);
  CHECK(report.spans.size() == 1);
  if (report.spans.size() != 1)
    return;
  const int wanted = static_cast<int>((burst - at(0.005)) * kStretch);
  std::printf("a closure before the burst: the span starts %+.1f ms from 5 ms before the burst on the map, %s\n",
              (report.spans[0].start - wanted) * 1000.0 / kRate,
              report.spans[0].type == fill::NoiseType::Other ? "other noise" : "a plosive or an affricate");
  CHECK(std::abs(report.spans[0].start - wanted) <= at(0.003));
  CHECK(report.spans[0].type != fill::NoiseType::Other);
  // The burst once: as the recording plays it, from the span's start.
  const int s0 = static_cast<int>(std::floor(kInputAt(report.spans[0].start)));
  CHECK(largestDifference(run.data() + report.spans[0].start + at(0.005), source.data() + s0 + at(0.005), at(0.010)) < 1.0e-6);
}

void offIsTheRunAsRendered()
{
  const auto c = consonant(1200.0, 3200.0);
  auto run = runOver(c);
  for (size_t i = 0; i < run.samples.size(); ++i)
    run.samples[i] = static_cast<float>(0.01 * std::sin(0.01 * static_cast<double>(i)));
  const auto before = run.samples;
  fill::setEnabled(false);
  fill::refineRun(c.source.data(), static_cast<int>(c.source.size()), kInputAt, kTimelineAt, {run.span},
                  run.samples.data(), 0, static_cast<int>(run.samples.size()), 0,
                  static_cast<int>(run.samples.size()), settings());
  fill::setEnabled(true);
  CHECK(run.samples == before);
}
// A plosive labelled from 12 ms before its burst, so its span starts with the
// recording's own quiet closure, and the run rung ahead of the burst from
// before the span: the copy takes the ring away there too. The fill plays
// the recording from the span's start; taken for a clean run, its closure
// stopped the copy inside the span (少女レイ 2:48.624 at 1.30x, 2026-12-09).
void aRingBeforeAPlosiveIsTakenAwayPastItsOwnClosure()
{
  auto c = consonant(1200.0, 3200.0);
  c.spanFrom = at(0.44) - at(0.012);
  auto run = runOver(c);
  const int t0 = run.span.start;
  Random random;
  for (int i = t0 - at(0.015); i < t0 + at(0.012); ++i)
    run.samples[static_cast<size_t>(i)] = static_cast<float>(0.01 * (random.next() - 0.5));
  const int from = t0 - at(0.012), to = t0 - at(0.002);
  const double rung = highsDb(run.samples.data(), from, to);
  fill::Report report;
  fill::refineRun(c.source.data(), static_cast<int>(c.source.size()), kInputAt, kTimelineAt, {run.span},
                  run.samples.data(), 0, static_cast<int>(run.samples.size()), 0,
                  static_cast<int>(run.samples.size()), settings(), &report);
  const double ideal = highsDb(c.source.data(), static_cast<int>(kInputAt(from)), static_cast<int>(kInputAt(to)));
  const double now = highsDb(run.samples.data(), from, to);
  std::printf("ring before a plosive: %.1f dB rung, %.1f dB now, the recording there %.1f dB (%zu onsets)\n",
              rung, now, ideal, report.onsets.size());
  CHECK(report.spans.size() == 1 && report.spans[0].type == fill::NoiseType::Plosive);
  CHECK(report.onsets.size() == 1);
  CHECK(rung - ideal > 20.0);
  CHECK(now - ideal < 3.0);
}

// The same plosive, the run rung ahead of its burst only inside the span,
// where the fill plays the recording anyway: nothing is copied, the run
// before the span stays as it is, and the fill fades in as it does.
void aCleanRunBeforeAPlosiveIsLeftToItsFill()
{
  auto c = consonant(1200.0, 3200.0);
  c.spanFrom = at(0.44) - at(0.012);
  auto run = runOver(c);
  const int t0 = run.span.start, F = at(0.005);
  Random random;
  for (int i = t0 - at(0.030); i < t0 + at(0.012); ++i)
    run.samples[static_cast<size_t>(i)] =
        static_cast<float>((i < t0 + F ? 1.0e-5 : 0.01) * (random.next() - 0.5));
  const auto before = run.samples;
  fill::Report report;
  // The fill alone: the reference erase (point 5) trims some cells of the
  // noise before the span, and has its own tests.
  fill::setEraseEnabled(false);
  fill::refineRun(c.source.data(), static_cast<int>(c.source.size()), kInputAt, kTimelineAt, {run.span},
                  run.samples.data(), 0, static_cast<int>(run.samples.size()), 0,
                  static_cast<int>(run.samples.size()), settings(), &report);
  fill::setEraseEnabled(true);
  bool same = true;
  for (int i = 0; i < t0 - F; ++i)
    same = same && run.samples[static_cast<size_t>(i)] == before[static_cast<size_t>(i)];
  std::printf("clean before a plosive: %zu onsets copied, the run before the span %s\n", report.onsets.size(),
              same ? "as it was" : "changed");
  CHECK(report.onsets.empty());
  CHECK(same);
}

// Breaths on either side of an anchor that is moved: rendered again with
// the run cache, the one that did not move is taken from the last render,
// the other made again, and both as a render from nothing makes them.
void aMovedBreathIsMadeAgainAndAnotherTaken()
{
  std::vector<float> source = room(at(2.6));
  addVowel(source, at(0.20), at(0.60), 220.0, 0.15, at(0.01));
  addVowel(source, at(0.80), at(1.60), 260.0, 0.15, at(0.01));
  addVowel(source, at(1.80), at(2.40), 240.0, 0.15, at(0.01));
  const auto rampIn = [](int i) { return std::min(1.0, i / (0.030 * kRate)); };
  addBand(source, at(0.60), at(0.80), 400.0, 7000.0, 0.03, rampIn, 21u);
  addBand(source, at(1.60), at(1.80), 400.0, 7000.0, 0.03, rampIn, 22u);
  const double hop = 512.0, length = source.size() / hop;
  std::vector<std::uint8_t> kinds(static_cast<size_t>(length) + 1,
                                  static_cast<std::uint8_t>(SourceKind::Voice));
  for (const double from : {0.60, 1.60})
    for (int f = static_cast<int>(std::ceil(from * kRate / hop)); f < static_cast<int>((from + 0.2) * kRate / hop); ++f)
      kinds[static_cast<size_t>(f)] = static_cast<std::uint8_t>(SourceKind::Noise);
  const auto mapWith = [&](double third) {
    WarpMap map(length);
    const double s = kRate / hop;
    map.setAnchors({{0.1 * s, 0.1 * s},
                    {1.1 * s, (0.1 + 1.0 * kStretch) * s},
                    {1.3 * s, (0.1 + 1.0 * kStretch) * s + third * s},
                    {length - 0.1 * s, (0.1 + 1.0 * kStretch) * s + third * s + (length / s - 1.4) * kStretch * s}});
    return map;
  };
  const auto render = [&](const WarpMap &map, RunCache *cache) {
    std::vector<float> out(static_cast<size_t>(map.destinationAt(length) * hop) + 512, 0.0f);
    WarpedSourceSettings s;
    s.sampleRate = kRate;
    s.hopSize = hop;
    s.kinds = &kinds;
    s.cache = cache;
    renderWarpedSource(source.data(), static_cast<int>(source.size()), map, out.data(),
                       static_cast<int>(out.size()), s);
    return out;
  };
  RunCache cache;
  const auto before = render(mapWith(0.2 * kStretch), &cache);
  const int madeFirst = static_cast<int>(cache.fills.now.size());
  int filledFirst = 0;
  for (const auto &item : cache.fills.now)
    filledFirst += item.filled;
  const auto again = render(mapWith(0.2 * kStretch), &cache);
  const int reusedAgain = cache.fills.reused;
  const auto moved = render(mapWith(0.2 * 1.4), &cache);
  const int reusedMoved = cache.fills.reused;
  RunCache none;
  const auto movedFresh = render(mapWith(0.2 * 1.4), &none);
  int differ = 0;
  for (size_t i = 0; i < std::min(moved.size(), movedFresh.size()); ++i)
    differ += moved[i] != movedFresh[i];
  std::printf("a moved breath: %d spans, %d filled; the same again %d taken; one moved %d taken, "
              "%d samples off a render from nothing\n",
              madeFirst, filledFirst, reusedAgain, reusedMoved, differ);
  CHECK(filledFirst == 2);
  CHECK(again == before);
  CHECK(reusedAgain == 2);
  CHECK(reusedMoved == 1);
  CHECK(moved.size() == movedFresh.size());
  CHECK(differ == 0);
}
} // namespace

// A vowel that dips and swells again 8 ms before a voiced closure of 15 ms,
// then the onset, at 1.40x: the run rings ahead and its onset comes late,
// so the copy is 11 ms late and 19 ms behind the map where it starts. One
// step back to its late place lands before the dip, and the copy plays the
// swell again after the map has ended it ("ho~do" 5:18.27 of 少女レイ 1.40x:
// the tail heard twice, 2026-12-09). In two steps it stays in the closure.
void theLastSwellOfAVowelComesOnce()
{
  constexpr double ratio = 1.4;
  std::vector<float> source = room(at(1.4));
  const double v = 0.537;
  addVowel(source, at(0.10), at(v - 0.010), 110.0, 0.15, 0);
  addVowel(source, at(v - 0.008), at(v), 110.0, 0.15, at(0.002));
  const int onset = at(v + 0.015);
  for (int i = at(v - 0.03); i < onset + at(0.01); ++i) // the voice under the closure
    source[static_cast<size_t>(i)] += static_cast<float>(0.005 * std::sin(2.0 * kPi * 110.0 * i / kRate));
  for (int i = onset; i < onset + at(0.0005); ++i)
    source[static_cast<size_t>(i)] += static_cast<float>(((i * 7919) % 200 - 100) * 0.0001);
  addVowel(source, onset + at(0.002), at(1.2), 330.0, 0.2, at(0.010));
  auto run = stretched(source, false, ratio);
  const int T = static_cast<int>(0.1 * kRate + (onset - 0.1 * kRate) * ratio);
  for (int i = T - at(0.005); i < T + at(0.032); ++i) // the run's onset late
    run[static_cast<size_t>(i)] = 0.0f;
  for (int i = T - at(0.035); i < T - at(0.007); ++i) // and ringing ahead
    run[static_cast<size_t>(i)] += static_cast<float>(((i * 7919) % 200 - 100) * 0.00002);
  const std::function<double(double)> inputAt = [](double t) {
    return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / ratio;
  };
  const std::function<double(double)> timelineAt = [](double s) {
    return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * ratio;
  };
  const auto before = run;
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, run.data(), 0,
                  static_cast<int>(run.size()), at(0.1), at(0.1) + static_cast<int>((source.size() - at(0.2)) * ratio),
                  settings(), &report);
  // The closure on the map: from 2 ms past the swell's end to 2 ms before
  // the onset. Under 2 kHz the voice under it, quieter than as rendered (the
  // vowel's ring): 10.4 dB under in two steps, 5.2 dB over in one.
  const int a = static_cast<int>(timelineAt(at(v))) + at(0.002), b = T - at(0.002);
  const double now = lowsDb(run.data(), a, b), rendered = lowsDb(before.data(), a, b);
  std::printf("a swell 8 ms before a 15 ms closure at 1.40x: the closure under 2 kHz %.1f dB now, %.1f dB as "
              "rendered (%zu onsets)\n",
              now, rendered, report.onsets.size());
  CHECK(report.onsets.size() == 1);
  CHECK(now < rendered - 5.0);
}

// A vowel that fades over 2 ms into a voiced closure of 17 ms, its voice
// growing towards the onset, at 1.40x, the copy 14 ms late: the step to the
// recording nearest at its splice came where the copy still played the
// vowel's end, after the map had ended it ("ho~do" 5:18.27 of 少女レイ
// 1.40x, the tail again and the closure not clean before the "d";
// 2026-12-09). Steps that land past the vowel's end fit, in more of them.
void theStepsLandPastTheVowelsEnd()
{
  constexpr double ratio = 1.4, f0 = 331.0;
  std::vector<float> source = room(at(1.4));
  const double v = 0.537;
  addVowel(source, at(0.10), at(v), f0, 0.15, 0);
  const int onset = at(v + 0.017);
  Random noise;
  for (int i = at(v - 0.03); i < onset + at(0.01); ++i)
  {
    const double grow = i < at(v) ? 0.004 : 0.004 + 0.006 * (i - at(v)) / static_cast<double>(onset - at(v));
    double tail = 0.0;
    if (i >= at(v))
      for (int k = 1; k <= 10; ++k)
        tail += 0.15 * std::exp(-(i - at(v)) / (0.002 * kRate)) * std::sin(2 * kPi * f0 * k * i / kRate + 0.4 * k) / k;
    source[static_cast<size_t>(i)] +=
        static_cast<float>(grow * std::sin(2.0 * kPi * f0 * i / kRate) + tail + 0.0005 * (noise.next() - 0.5));
  }
  for (int i = onset; i < onset + at(0.0005); ++i)
    source[static_cast<size_t>(i)] += static_cast<float>(((i * 7919) % 200 - 100) * 0.0001);
  addVowel(source, onset + at(0.002), at(1.2), 330.0, 0.2, at(0.010));
  auto run = stretched(source, false, ratio);
  const int T = static_cast<int>(0.1 * kRate + (onset - 0.1 * kRate) * ratio);
  for (int i = T - at(0.005); i < T + at(0.046); ++i) // the run's onset late
    run[static_cast<size_t>(i)] = 0.0f;
  for (int i = T - at(0.037); i < T - at(0.007); ++i) // and ringing ahead
    run[static_cast<size_t>(i)] += static_cast<float>(((i * 7919) % 200 - 100) * 0.00002);
  const std::function<double(double)> inputAt = [](double t) {
    return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / ratio;
  };
  const std::function<double(double)> timelineAt = [](double s) {
    return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * ratio;
  };
  const auto before = run;
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, run.data(), 0,
                  static_cast<int>(run.size()), at(0.1), at(0.1) + static_cast<int>((source.size() - at(0.2)) * ratio),
                  settings(), &report);
  CHECK(report.onsets.size() == 1);
  if (report.onsets.empty())
    return;
  // The closure from 4 ms past the vowel's end on the map to 3 ms before
  // the copy's onset, over its whole length and its loudest 2 ms: past the
  // vowel's end -61.1 and -50.7 dB (-51.0 as rendered, the recording's
  // closure -66.2); landing in it -43.0 and -34.4.
  const int a = static_cast<int>(timelineAt(at(v))) + at(0.004), b = report.onsets[0].copyAt - at(0.003);
  const double now = highsDb(run.data(), a, b), rendered = highsDb(before.data(), a, b);
  double loudest = -200.0;
  for (int k = a; k + at(0.002) <= b; k += at(0.0005))
    loudest = std::max(loudest, highsDb(run.data(), k, k + at(0.002)));
  std::printf("a vowel fading into a 17 ms voiced closure at 1.40x: the closure's highs %.1f dB now, loudest 2 ms "
              "%.1f, %.1f as rendered, %.1f in the recording\n",
              now, loudest, rendered, highsDb(source.data(), at(v) + at(0.004), onset - at(0.003)));
  CHECK(now < rendered - 5.0);
  CHECK(loudest < rendered + 3.0);
}

// A vowel whose highs end 12 ms before its voice does, into a 17 ms voiced
// closure, at 1.40x, the copy late. The run rings ahead broadband in the
// closure, and over 2 kHz only across the vowel's last 5 ms on the map:
// there the first difference is mostly the voice, only 1.5 dB over the
// recording's, and the run was taken for clean ("ho~do" 5:18.27 of 少女レイ
// 1.40x: 8 ms of ring left, 4 - 17 dB over the recording over 2.5 kHz;
// 2026-12-09). Found over 2 kHz, it is covered too. Played at rate 1 from
// farther back the voice after it ends some 3 ms early (in the song 1 - 4
// ms, heard as normal; the same day).
void aRingOverAVowelsDarkEndIsFoundOverTwoKilohertz()
{
  constexpr double ratio = 1.4, f0 = 331.0;
  std::vector<float> source = room(at(1.4));
  const double v = 0.537;
  const int end = at(v), onset = at(v + 0.017);
  Random noise;
  for (int i = at(0.10); i < onset + at(0.01); ++i)
  {
    // under 1.5 kHz on to the vowel's end, then dying in 2 ms; over 2 kHz
    // gone 12 ms before it; a voice bar growing towards the onset
    const double voice = i < end ? 1.0 : std::exp(-(i - end) / (0.002 * kRate));
    const double dark = std::clamp((end - at(0.012) - i) / (0.008 * kRate), 0.0, 1.0);
    double x = 0.0;
    for (int k = 1; k <= 10; ++k)
      x += (k <= 4 ? voice : dark) * std::sin(2 * kPi * f0 * k * i / kRate + 0.4 * k) / k;
    const double grow = i < end ? 0.004 : 0.004 + 0.006 * (i - end) / static_cast<double>(onset - end);
    source[static_cast<size_t>(i)] += static_cast<float>(
        0.15 * x + (i >= end - at(0.03) ? grow * std::sin(2.0 * kPi * f0 * i / kRate) + 0.0005 * (noise.next() - 0.5) : 0.0));
  }
  for (int i = onset; i < onset + at(0.0005); ++i)
    source[static_cast<size_t>(i)] += static_cast<float>(((i * 7919) % 200 - 100) * 0.0001);
  addVowel(source, onset + at(0.002), at(1.2), 330.0, 0.2, at(0.010));
  auto run = stretched(source, false, ratio);
  const int T = static_cast<int>(0.1 * kRate + (onset - 0.1 * kRate) * ratio);
  for (int i = T - at(0.005); i < T + at(0.046); ++i) // the run's onset late
    run[static_cast<size_t>(i)] = 0.0f;
  for (int i = T - at(0.017); i < T - at(0.007); ++i) // rung ahead in the closure
    run[static_cast<size_t>(i)] += static_cast<float>(((i * 7919) % 200 - 100) * 0.00002);
  // and over 2 kHz only across the vowel's last 5 ms
  addBand(run, T - at(0.031), T - at(0.023), 4000.0, 12000.0, 0.002, [](int) { return 1.0; }, 7);
  const std::function<double(double)> inputAt = [](double t) {
    return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / ratio;
  };
  const std::function<double(double)> timelineAt = [](double s) {
    return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * ratio;
  };
  const auto before = run;
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {}, run.data(), 0,
                  static_cast<int>(run.size()), at(0.1), at(0.1) + static_cast<int>((source.size() - at(0.2)) * ratio),
                  settings(), &report);
  CHECK(report.onsets.size() == 1);
  if (report.onsets.empty())
    return;
  // Over 2 kHz from 30 to 25 ms before the map's onset (the vowel's end
  // 24 ms before it): -72.0 dB now, -60.3 found by the first difference
  // alone (-58.4 as rendered, -81.5 recorded). The voice from 25 to 20 ms
  // before it -30.3 dB under 1.5 kHz (-21.9 before, -21.5 recorded).
  const int a = T - at(0.030), b = T - at(0.025), c = T - at(0.020);
  const auto inSource = [&](int k) { return static_cast<int>(inputAt(k)); };
  const double now = aboveDb(run.data(), a, b), rendered = aboveDb(before.data(), a, b);
  std::printf("a ring over 2 kHz across a vowel's dark end at 1.40x: %.1f dB now, %.1f as rendered, %.1f recorded "
              "(first difference %.1f as rendered, %.1f recorded); the voice after it under 1.5 kHz %.1f dB now, "
              "%.1f recorded\n",
              now, rendered, aboveDb(source.data(), inSource(a), inSource(b)), highsDb(before.data(), a, b),
              highsDb(source.data(), inSource(a), inSource(b)), lowsDb(run.data(), b, c),
              lowsDb(source.data(), inSource(b), inSource(c)));
  CHECK(now < rendered - 8.0);
}

// A bright vowel, a voiced closure 10 dB under it under 2 kHz, the next
// vowel, all at 1.50x. The copy, late for its hand-back, plays the vowel's
// bright end again over the map's closure, 17 - 22 dB over the recording
// over 2 kHz, while under 2 kHz it is only a few dB over the closure's voice
// ("ho~do" 5:40.972, "tsu~ka" 5:43.011 of 少女レイ 1.50x, 2026-12-10).
// Judged only under 2 kHz, and the closure only against its own loudest
// (the vowel already gone there), it was played straight: here 20 dB over
// the recording. Over 2 kHz too, against the vowel before and where the map
// really is, it is stepped through the closure.
void aBrightVowelsEndIsNotPlayedAgainInTheClosure()
{
  constexpr double ratio = 1.5;
  std::vector<float> source = room(at(1.4));
  const int end = at(0.54), onset = at(0.562);
  // The vowel: under 2 kHz down by 10 dB 25 ms before its end, to the
  // closure's voice bar, as far back as the copy late reaches - there under
  // 2 kHz it plays no more than the closure's voice (at 5:40.972 +4.8 dB: the
  // vowel 6 - 9 dB down over its last 12 ms, as in the closure); over 2 kHz
  // bright to its end, 25 - 30 dB down after it. The next vowel starts at
  // its burst: the map estimated at rate 1 (rule 19) ran on into the onset,
  // and a dip there, the 2 ms between a burst and a vowel, was taken for a
  // closure the copy is loud over.
  const int lowsDown = end - at(0.025);
  for (int i = at(0.10); i < onset; ++i)
  {
    const double low = 0.316 + 0.684 * std::clamp((lowsDown - i) / (0.003 * kRate), 0.0, 1.0);
    double v = 0.0;
    for (int k = 1; k <= 9; ++k)
      v += low * std::sin(2 * kPi * 220.0 * k * i / kRate + 0.4 * k) / k;
    source[static_cast<size_t>(i)] += static_cast<float>(0.15 * v);
  }
  addBand(source, at(0.10), end, 3000.0, 9000.0, 0.03,
          [&](int i) { return std::clamp((end - at(0.10) - i) / (0.003 * kRate), 0.0, 1.0); }, 11);
  Random noise;
  for (int i = onset; i < onset + at(0.002); ++i)
    source[static_cast<size_t>(i)] += static_cast<float>(0.2 * std::exp(-(i - onset) / (0.0004 * kRate)) * (noise.next() - 0.5));
  addVowel(source, onset, at(1.2), 330.0, 0.3, at(0.001));
  const auto plain = stretched(source, false, ratio);
  const auto run = stretched(source, true, ratio);
  const auto onMap = [&](int s) { return static_cast<int>(0.1 * kRate + (s - 0.1 * kRate) * ratio); };
  const int a = onMap(end) + at(0.003), b = onMap(onset) - at(0.003);
  const double now = aboveDb(run.data(), a, b), rendered = aboveDb(plain.data(), a, b);
  const double recorded = aboveDb(source.data(), end + at(0.002), onset - at(0.002));
  const double vowel = aboveDb(source.data(), end - at(0.030), end - at(0.005));
  std::printf("a bright vowel's end before a closure at 1.50x: over 2 kHz in the closure %.1f dB now, %.1f as "
              "rendered, %.1f recorded (the vowel %.1f)\n", now, rendered, recorded, vowel);
  CHECK(now < recorded + 6.0);
}

// A vowel, a voiced closure 45 ms long whose voice dies slowly, a "d": the
// run rings the burst ahead over 2 kHz, farther back than the first
// difference (the closure's voice) finds it. The copy late plays the
// closure's voice, not the vowel, so it needs no steps - and from farther
// back the copy was taken only when it was stepped: covered only as far as
// the first difference went, the ring before stayed, heard as a consonant
// before the "d" ("da" 5:57.474 of 少女レイ 1.50x, 2026-12-10: over 2 kHz
// 17 - 27 dB over the recording, 20 ms of it, the first difference 1 ms).
// Where it repeats nothing heard the copy plays from where the ring starts
// over 2 kHz. From 38 to 30 ms before the onset here, only that far back:
// rule 19 -96.5 dB, the recording -110.4.
void aRingBeforeAVoicedClosuresBurstIsCoveredWithoutSteps()
{
  constexpr double ratio = 1.5;
  std::vector<float> source = room(at(1.4));
  const int end = at(0.50), onset = at(0.545);
  addVowel(source, at(0.10), end, 220.0, 0.15, 0);
  for (int i = end - at(0.005); i < onset; ++i)
    source[static_cast<size_t>(i)] += static_cast<float>(
        0.03 * std::exp(-(i - end) / (0.060 * kRate)) * std::sin(2.0 * kPi * 220.0 * i / kRate));
  Random noise;
  for (int i = onset; i < onset + at(0.002); ++i)
    source[static_cast<size_t>(i)] += static_cast<float>(0.3 * std::exp(-(i - onset) / (0.0004 * kRate)) * (noise.next() - 0.5));
  addVowel(source, onset + at(0.002), at(1.2), 330.0, 0.2, at(0.004));
  const auto plain = stretched(source, false, ratio);
  const auto run = stretched(source, true, ratio);
  const int T = static_cast<int>(0.1 * kRate + (onset - 0.1 * kRate) * ratio);
  const int a = T - at(0.038), b = T - at(0.030);
  const double now = aboveDb(run.data(), a, b), rendered = aboveDb(plain.data(), a, b);
  const double recorded = aboveDb(source.data(), onset - at(0.025), onset - at(0.020));
  std::printf("a ring before a voiced closure's burst at 1.50x: over 2 kHz 38 - 30 ms before it %.1f dB now, %.1f "
              "as rendered, %.1f recorded\n", now, rendered, recorded);
  // (Rule 31: the fade in, in each frequency, holds a trace of the run for
  // half a frame past its end, 12 ms: -103.2 dB here.)
  CHECK(now < recorded + 8.0);
}

// A mono 24-bit PCM recording from tests/data, as floats.
std::vector<float> recording(const char *name)
{
  std::vector<float> x;
  FILE *f = std::fopen((std::string(PITCHNET_TEST_DATA) + "/" + name).c_str(), "rb");
  CHECK(f != nullptr);
  if (f == nullptr)
    return x;
  std::vector<unsigned char> b;
  unsigned char buffer[65536];
  for (size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;)
    b.insert(b.end(), buffer, buffer + n);
  std::fclose(f);
  const auto u32 = [&](size_t i) { return b[i] | b[i + 1] << 8 | b[i + 2] << 16 | static_cast<unsigned>(b[i + 3]) << 24; };
  for (size_t i = 12; i + 8 <= b.size();)
  {
    const size_t size = u32(i + 4);
    if (std::memcmp(&b[i], "fmt ", 4) == 0)
      CHECK((b[i + 8] | b[i + 9] << 8) == 1 && (b[i + 10] | b[i + 11] << 8) == 1 && u32(i + 12) == 48000 &&
            (b[i + 22] | b[i + 23] << 8) == 24);
    if (std::memcmp(&b[i], "data", 4) == 0)
      for (size_t k = i + 8; k + 3 <= i + 8 + size && k + 3 <= b.size(); k += 3)
      {
        const int v = static_cast<int>(static_cast<unsigned>(b[k] | b[k + 1] << 8 | b[k + 2] << 16) << 8) >> 8;
        x.push_back(static_cast<float>(v / 8388608.0));
      }
    i += 8 + size + (size & 1);
  }
  return x;
}

// 少女レイ (the lead vocal) from 146.25 to 147.68 s, cut where it is
// quietest between two consonants, 5 ms faded at each end: the "ki" at
// 146.908 s, a click of the "k"'s first release 7.5 ms before its burst
// (over 2 kHz 13 dB over the closure). Stretched 1.30x the steps through
// the closure each went back about as far as they went on and played the
// click once a step, four times 5 - 5.5 ms apart (3:10.981 of the song at
// 1.30x, the rule 20 candidate; the user, 2026-12-10: dense "k" clicks
// before the "k"). It is heard once, as recorded. A synthetic
// click would not do: loud enough to clear the closure's voice it was taken
// for the onset, and under a breath's hiss the onset was left as rendered.
void aClickInTheClosureOfTheRecordingIsHeardOnce()
{
  const auto source = recording("rei_ki_click_146250-147680.wav");
  CHECK(source.size() == 68640);
  if (source.size() != 68640)
    return;
  const auto run = stretched(source, true, 1.3);
  const int onset = at(0.658);
  const int T = static_cast<int>(0.1 * kRate + (onset - 0.1 * kRate) * 1.3);
  // The click as recorded: the loudest 3 ms over 2 kHz from 15 to 3 ms
  // before the onset.
  double click = -300.0;
  for (int k = onset - at(0.015); k < onset - at(0.006); k += at(0.0005))
    click = std::max(click, aboveDb(source.data(), k, k + at(0.003)));
  // How often the run rises within 6 dB of it from 40 ms before the map's
  // onset to 20 ms after. The burst is where the map has it (rule 27; late,
  // the copy played it 5 ms and more after): the 3 ms from 1 ms before it
  // already hold it, 6 dB over the click.
  int rises = 0;
  bool up = false;
  for (int k = T - at(0.040); k < T + at(0.020); k += at(0.0005))
  {
    const double e = aboveDb(run.data(), k, k + at(0.003));
    if (k > T - at(0.004) && e > click + 3.0)
      break; // the burst
    rises += e >= click - 6.0 && !up ? 1 : 0;
    up = e >= click - 6.0;
  }
  std::printf("the click before \"ki\" (146.908 s) at 1.30x: heard %d times (%.1f dB as recorded)\n", rises, click);
  CHECK(rises == 1);
}

// 煙幕 (the lead vocal) from 149.9 to 151.0 s, 5 ms faded in and 20 ms out:
// a consonant at 150.212 s and its vowel 18 ms after. At 1.40x, on the map,
// the copy reaches the vowel 7 ms before the map has it; dropped back 14.9
// ms after that it played the vowel's first 8 ms, a gap, and the vowel
// again - heard as a catch (3:30.328 of the song at 1.40x; the user,
// 2026-12-11). Nothing may start in what is played twice: the vowel is
// heard to start once. Cut out of the song the run differs and the copy
// drops back inside the vowel (15.5 ms at 43.7 ms after the onset) with or
// without the rule, so this holds the outcome and does not catch the rule
// taken out; that is checked on the whole song (along.py, 2026-12-11).
void aVowelRightAfterItsConsonantStartsOnce()
{
  const auto source = recording("enmaku_vowel_after_consonant_149900-151000.wav");
  CHECK(source.size() == 52800);
  if (source.size() != 52800)
    return;
  const auto run = stretched(source, true, 1.4);
  const int onset = at(0.312);
  const int T = static_cast<int>(0.1 * kRate + (onset - 0.1 * kRate) * 1.4);
  // How often the level under 2 kHz rises to within 12 dB of the vowel's,
  // from 10 ms after the consonant's onset.
  const double level = lowsDb(run.data(), T + at(0.080), T + at(0.100));
  int rises = 0;
  bool up = false;
  for (int k = T + at(0.010); k < T + at(0.080); k += at(0.0005))
  {
    const bool now = lowsDb(run.data(), k, k + at(0.003)) > level - 12.0;
    rises += now && !up ? 1 : 0;
    up = now;
  }
  std::printf("the vowel 18 ms after its consonant (150.212 s) at 1.40x: heard to start %d times\n", rises);
  CHECK(rises == 1);
}

// Under 1 kHz: two 48-sample means one after the other (nothing left at 1,
// 2, 3 ... kHz, 30 dB and more down from 4 kHz up), 47 samples late.
std::vector<double> underOneKilohertz(const float *x, int from, int to)
{
  std::vector<double> once(static_cast<size_t>(to - from)), twice(static_cast<size_t>(to - from));
  for (int i = from; i < to; ++i)
  {
    double sum = 0.0;
    for (int j = i - 47; j <= i; ++j)
      sum += x[j];
    once[static_cast<size_t>(i - from)] = sum / 48.0;
  }
  for (size_t i = 0; i < once.size(); ++i)
  {
    double sum = 0.0;
    for (size_t j = i >= 47 ? i - 47 : 0; j <= i; ++j)
      sum += once[j];
    twice[i] = sum / 48.0;
  }
  return twice;
}

// Lows of a breath, as random as noise is: white noise under 1 kHz with
// what lies under about 300 Hz taken out, at `level` RMS.
void addLows(std::vector<float> &x, int from, int to, double level, std::uint32_t seed)
{
  Random random;
  random.state = seed;
  std::vector<float> white(static_cast<size_t>(to - from + 400));
  for (auto &v : white)
    v = static_cast<float>(random.next() - 0.5);
  const auto under = underOneKilohertz(white.data(), 300, static_cast<int>(white.size()));
  std::vector<double> band(under.size());
  for (size_t i = 0; i < under.size(); ++i)
  {
    double sum = 0.0;
    for (size_t j = i >= 159 ? i - 159 : 0; j <= i; ++j)
      sum += under[j];
    band[i] = under[i] - sum / 160.0;
  }
  double e = 0.0;
  for (size_t i = 100; i < band.size(); ++i)
    e += band[i] * band[i];
  const double gain = level / std::sqrt(e / static_cast<double>(band.size() - 100));
  for (int i = from; i < to; ++i)
    x[static_cast<size_t>(i)] += static_cast<float>(gain * band[static_cast<size_t>(i - from + 100)]);
}

double meanSquareDb(const std::vector<double> &x, size_t from, size_t to)
{
  double e = 0.0;
  for (size_t i = from; i < to; ++i)
    e += x[i] * x[i];
  return 10.0 * std::log10(e / std::max<size_t>(1, to - from) + 1.0e-20);
}

// The most any 30 ms of x[from, to) is like another stretch of x 30 to 400
// ms from it (over 10 ms lows of noise came out alike by chance, as much as
// 0.96; over 30 ms 0.6).
double mostAlikeElsewhere(const std::vector<double> &x, size_t from, size_t to)
{
  const size_t n = static_cast<size_t>(at(0.030)), near = static_cast<size_t>(at(0.030)),
               far = static_cast<size_t>(at(0.400));
  double best = 0.0;
  for (size_t c = from; c + n <= to; c += n)
    for (size_t u = c >= far ? c - far : 0; u + n <= x.size() && u <= c + far; u += 2)
    {
      if (u + near > c && u < c + near)
        continue;
      double xy = 0.0, xx = 0.0, yy = 0.0;
      for (size_t i = 0; i < n; ++i)
      {
        xy += x[c + i] * x[u + i];
        xx += x[c + i] * x[c + i];
        yy += x[u + i] * x[u + i];
      }
      if (xx > 0 && yy > 0)
        best = std::max(best, xy / std::sqrt(xx * yy));
    }
  return best;
}

// A breath with lows of its own (300 Hz - 1 kHz) under its hiss, at 1.50x,
// the span placed so that its ends, rounded down to samples, read 1.50003.
// Run on into the gap from both halves and crossfaded, the lows played 186
// ms of the breath again ("X+X", 0:57.255 of 少女レイ at 1.50x, 2026-12-09;
// at 1.40x too, shorter): under 1 kHz they are made again, following the
// recording. Measured from the rounded ends, the span was over 1.5 and left
// as rendered (at 1.50x 61 of 210 spans; that breath a whole noise made
// again, heard as phasey).
void aBreathsLowsAreNotPlayedTwiceInItsGap()
{
  constexpr double ratio = 1.5;
  std::vector<float> source = room(at(1.4));
  addVowel(source, at(0.05), at(0.30), 180.0, 0.12, 0);
  const int from = at(0.30), to = at(0.67);
  addBand(source, from, to, 4000.0, 12000.0, 0.03, [](int i) { return std::min(1.0, i / (0.030 * kRate)); }, 11u);
  addLows(source, from, to, 0.01, 12u);
  addVowel(source, at(0.67), at(1.2), 180.0, 0.12, 0);
  const std::function<double(double)> inputAt = [](double t) { return t / ratio; };
  const std::function<double(double)> timelineAt = [](double s) { return s * ratio; };
  int start = static_cast<int>(from * ratio), end = static_cast<int>(to * ratio);
  const auto rounded = [](int a, int b) {
    return (b - a) / static_cast<double>(static_cast<long long>(std::floor(b / ratio)) -
                                         static_cast<long long>(std::floor(a / ratio)));
  };
  while (rounded(start, end) <= ratio)
    ++end;
  std::vector<float> run(static_cast<size_t>(source.size() * ratio) + 10, 0.0f);
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {{start, end, 9}}, run.data(),
                  0, static_cast<int>(run.size()), 0, static_cast<int>(run.size()), settings(), &report);
  const bool filled = report.spans.size() == 1 && report.spans[0].filled;
  const int pad = at(0.45);
  const auto lows = underOneKilohertz(run.data(), start - pad, end + pad);
  const auto recorded = underOneKilohertz(source.data(), from - pad, to + pad);
  const size_t inFrom = static_cast<size_t>(pad + at(0.010)), inTo = static_cast<size_t>(pad + (end - start) - at(0.010));
  const double now = mostAlikeElsewhere(lows, inFrom, inTo);
  const double own = mostAlikeElsewhere(recorded, static_cast<size_t>(pad + at(0.010)),
                                        static_cast<size_t>(pad + (to - from) - at(0.010)));
  const double level = meanSquareDb(lows, inFrom, inTo);
  const double recordedLevel = meanSquareDb(recorded, static_cast<size_t>(pad + at(0.030)),
                                            static_cast<size_t>(pad + (to - from) - at(0.010)));
  std::printf("a breath's lows at 1.50x (rounded ends %.5f): filled %d; 30 ms of them most like another part 30 - "
              "400 ms away %.2f (the recording %.2f); %.1f dB (the recording %.1f)\n",
              rounded(start, end), filled ? 1 : 0, now, own, level, recordedLevel);
  CHECK(filled);
  CHECK(now < 0.9);
  CHECK(std::abs(level - recordedLevel) < 3.0);
}

// A short breath after a vowel, its join near its start: the lows of the gap
// are coloured and levelled by the breath alone, within 4 dB of its own
// (now 1.0 - 2.4 dB over). Reaching past it, the vowel's lows came out as
// the breath's, 12 dB over the recording's (2:33.410 of 少女レイ at 1.50x,
// 2026-12-09); here, coloured by the vowel, 7.6 - 9.1 dB under.
void theLowsOfAGapAreTheBreathsOwn()
{
  constexpr double ratio = 1.5;
  for (const double length : {0.044, 0.050, 0.056, 0.062})
  {
    std::vector<float> source = room(at(1.0));
    const int from = at(0.30), to = at(0.30 + length);
    // A vowel dark enough (180, 360 and 540 Hz) that the join, chosen over
    // 560 Hz, does not keep away from it.
    for (int i = at(0.05); i < from; ++i)
    {
      const double fall = std::min(1.0, (from - i) / (0.005 * kRate));
      source[static_cast<size_t>(i)] += static_cast<float>(
          0.1 * fall * (std::sin(2 * kPi * 180.0 * i / kRate) + 0.5 * std::sin(2 * kPi * 360.0 * i / kRate) +
                        0.3 * std::sin(2 * kPi * 540.0 * i / kRate)));
    }
    // A breath (no "ts"), coming in over 10 ms (no burst after the dark vowel).
    addBand(source, from, to, 1500.0, 9000.0, 0.03, [](int i) { return std::min(1.0, i / (0.010 * kRate)); }, 11u);
    addLows(source, from, to, 0.0015, 12u);
    addVowel(source, to, at(0.9), 180.0, 0.15, 0);
    const std::function<double(double)> inputAt = [](double t) { return t / ratio; };
    const std::function<double(double)> timelineAt = [](double s) { return s * ratio; };
    const int start = static_cast<int>(from * ratio), end = static_cast<int>(to * ratio);
    std::vector<float> run(static_cast<size_t>(source.size() * ratio) + 10, 0.0f);
    fill::Report report;
    fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {{start, end, 9}},
                    run.data(), 0, static_cast<int>(run.size()), 0, static_cast<int>(run.size()), settings(), &report);
    CHECK(report.spans.size() == 1 && report.spans[0].filled && report.spans[0].type == fill::NoiseType::Other);
    const int pad = at(0.05);
    const auto lows = underOneKilohertz(run.data(), start - pad, end + pad);
    const auto recorded = underOneKilohertz(source.data(), from - pad, to + pad);
    // The span's middle third, where the gap is, against the breath's own.
    const size_t third = static_cast<size_t>((end - start) / 3);
    const double gap = meanSquareDb(lows, static_cast<size_t>(pad) + third, static_cast<size_t>(pad) + 2 * third);
    const double breath = meanSquareDb(recorded, static_cast<size_t>(pad + at(0.005)),
                                       static_cast<size_t>(pad + (to - from) - at(0.005)));
    std::printf("a %.0f ms breath after a vowel at 1.50x: lows in its gap %.1f dB, the breath's %.1f\n",
                length * 1000, gap, breath);
    CHECK(std::abs(gap - breath) < 4.0);
  }
}

// A "ts" into a dark vowel at 1.50x, for spans of 60 - 90 ms: the lows of
// its gap are made from the span alone. Run on from both halves into the
// gap and crossfaded, the first half read on past the span's end into the
// vowel where the join lies late, and played it there ahead of itself:
// "chia" 3:38.649 of 少女レイ at 1.50x, 2026-12-09, 11 - 18 dB over the
// recording ~40 ms before the vowel, heard as a flam.
void anAffricatesGapDoesNotPlayTheVowelAfterIt()
{
  constexpr double ratio = 1.5;
  double worst = -200.0, vowel = 0.0;
  for (const double length : {0.060, 0.070, 0.080, 0.090})
  {
    std::vector<float> source = room(at(1.0));
    const int from = at(0.30), to = at(0.30 + length);
    addVowel(source, at(0.05), at(0.28), 200.0, 0.15, 0);
    {
      Random random;
      std::vector<double> phase(40), offset(40);
      for (size_t j = 0; j < phase.size(); ++j)
      {
        phase[j] = 2.0 * kPi * random.next();
        offset[j] = -400.0 + 800.0 * (j + 0.5) / phase.size();
      }
      for (int i = from; i < to; ++i)
      {
        const double centre = 11500.0 - 4000.0 * (i - from) / static_cast<double>(to - from);
        double v = 0.0;
        for (size_t j = 0; j < phase.size(); ++j)
        {
          phase[j] += 2.0 * kPi * (centre + offset[j]) / kRate;
          v += std::sin(phase[j]);
        }
        const double rise = std::min(1.0, (i - from) / (0.0005 * kRate)),
                     fall = std::min(1.0, (to - i) / (0.003 * kRate));
        source[static_cast<size_t>(i)] += static_cast<float>(0.08 / std::sqrt(20.0) * rise * fall * v);
      }
    }
    for (int i = to; i < at(0.9); ++i)
    {
      const double rise = std::min(1.0, (i - to) / (0.002 * kRate));
      source[static_cast<size_t>(i)] += static_cast<float>(
          0.1 * rise * (std::sin(2 * kPi * 180.0 * i / kRate) + 0.5 * std::sin(2 * kPi * 360.0 * i / kRate) +
                        0.3 * std::sin(2 * kPi * 540.0 * i / kRate)));
    }
    const std::function<double(double)> inputAt = [](double t) { return t / ratio; };
    const std::function<double(double)> timelineAt = [](double s) { return s * ratio; };
    const int start = static_cast<int>(std::ceil((from - at(0.002)) * ratio)), end = static_cast<int>(std::ceil(to * ratio));
    std::vector<float> run(static_cast<size_t>(source.size() * ratio) + 10, 0.0f);
    fill::Report report;
    fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {{start, end, 9}},
                    run.data(), 0, static_cast<int>(run.size()), 0, static_cast<int>(run.size()), settings(), &report);
    CHECK(report.spans.size() == 1 && report.spans[0].filled && report.spans[0].type == fill::NoiseType::Affricate);
    const int pad = at(0.05);
    const auto lows = underOneKilohertz(run.data(), start - pad, end + pad);
    double most = -200.0;
    for (int c = pad + at(0.005); c + at(0.004) <= pad + (end - start) - at(0.006); c += at(0.001))
      most = std::max(most, meanSquareDb(lows, static_cast<size_t>(c), static_cast<size_t>(c + at(0.004))));
    const auto recorded = underOneKilohertz(source.data(), to, to + at(0.050));
    vowel = meanSquareDb(recorded, static_cast<size_t>(at(0.010)), recorded.size());
    std::printf("a %.0f ms \"ts\" into a vowel at 1.50x: the loudest 4 ms of lows in it %.1f dB, the vowel's %.1f\n",
                length * 1000, most, vowel);
    worst = std::max(worst, most);
  }
  std::printf("the loudest against the vowel: %.1f dB (run on into the gap: -14.3)\n", worst - vowel);
  CHECK(worst < vowel - 25.0);
}

// An "s" straight into a vowel, stretched 1.50x by signalsmith: it rings
// the vowel back over the end of the span, where the onsets (4) do not go
// (少女レイ 3:38.012, "sei": 18 ms before the vowel 7 - 11 dB over the
// recording under 1 kHz, heard as a flam, 2026-12-09). The second half now
// plays on at rate 1 through the onset.
void aVowelRightAfterAnSIsNotRungAhead()
{
  constexpr double ratio = 1.5;
  std::vector<float> source = room(at(1.2));
  addVowel(source, at(0.05), at(0.30), 180.0, 0.12, 0);
  const int from = at(0.30), to = at(0.45);
  addBand(source, from, to, 1500.0, 9000.0, 0.03, [](int i) { return std::min(1.0, i / (0.010 * kRate)); }, 11u);
  addVowel(source, to, at(1.1), 180.0, 0.15, at(0.002));
  auto run = stretched(source, false, ratio);
  const auto plain = run;
  const std::function<double(double)> inputAt = [](double t) {
    return t < 0.1 * kRate ? t : 0.1 * kRate + (t - 0.1 * kRate) / ratio;
  };
  const std::function<double(double)> timelineAt = [](double s) {
    return s < 0.1 * kRate ? s : 0.1 * kRate + (s - 0.1 * kRate) * ratio;
  };
  // The span ends 10 ms before the vowel, as found in the recording (4 - 33
  // ms in 少女レイ): between the two the run is signalsmith's.
  const int start = static_cast<int>(std::ceil(timelineAt(from))),
            end = static_cast<int>(std::ceil(timelineAt(to - at(0.010))));
  fill::Report report;
  fill::refineRun(source.data(), static_cast<int>(source.size()), inputAt, timelineAt, {{start, end, 9}}, run.data(), 0,
                  static_cast<int>(run.size()), at(0.1), at(0.1) + static_cast<int>((source.size() - at(0.2)) * ratio),
                  settings(), &report);
  CHECK(report.spans.size() == 1 && report.spans[0].filled && report.spans[0].type == fill::NoiseType::Other);
  const int T = static_cast<int>(timelineAt(to));
  const auto lowsOf = [](const float *x, int a, int b) {
    const auto l = underOneKilohertz(x, a, b);
    return meanSquareDb(l, 0, l.size());
  };
  // The "s" as recorded, over its last 30 ms (the copy plays them, a few ms late).
  const double recorded = lowsOf(source.data(), to - at(0.030), to - at(0.002));
  const double rung = lowsOf(plain.data(), T - at(0.018), T - at(0.005));
  const double now = lowsOf(run.data(), T - at(0.018), T - at(0.005));
  // Played on at rate 1, the vowel comes late, never early: the time that
  // adds goes into the gap (left out, the copy read the vowel 5 ms ahead of
  // the map and was handed back where the two played different moments).
  const double early = lowsOf(run.data(), T - at(0.006), T - at(0.002));
  const double after = lowsOf(run.data(), T + at(0.080), T + at(0.120));
  const double vowel = lowsOf(plain.data(), T + at(0.080), T + at(0.120));
  std::printf("an \"s\" into a vowel at 1.50x: lows before the onset recorded %.1f dB, stretched %.1f, now %.1f; "
              "the vowel after it %.1f (stretched %.1f)\n",
              recorded, rung, now, after, vowel);
  CHECK(rung - recorded > 10.0); // what is to be taken away is there
  CHECK(now - recorded < 3.0);
  // (Rule 30: the vowel starts on the map to within a millisecond - a beat
  // at a time it is never more than a period ahead - so from 6 to 2 ms
  // before the onset, against the recording's own.)
  const double before = lowsOf(source.data(), to - at(0.006), to - at(0.002));
  std::printf("   6 to 2 ms before the map's onset: %.1f dB (the recording's before its own %.1f dB)\n", early, before);
  CHECK(early - before < 6.0);
  CHECK(std::abs(after - vowel) < 1.0); // handed back to the run
  // Rule 30: handed back in step with the run, whose phase is its own, not
  // where the map has the recording.
  const auto &span = report.spans[0];
  CHECK(span.handBack >= 0 && span.handBackBeats >= 0);
  if (span.handBack < 0)
    return;
  const auto apartAt = [&](int lag) {
    double e = 0.0, s2 = 1.0e-12;
    for (int k = 0; k < at(0.010); ++k)
    {
      // (In the fundamental, rule 34: each its mean over half a period of the 180 Hz.)
      const int box = kRate / 180 / 2;
      double u = 0.0, v = 0.0;
      for (int j = -box / 2; j < -box / 2 + box; ++j)
      {
        u += plain[static_cast<size_t>(span.handBack + k + j)];
        v += source[static_cast<size_t>(span.handBack + k + j - lag)];
      }
      e += (u - v) * (u - v);
      s2 += v * v;
    }
    return e / s2;
  };
  const double inStep = apartAt(span.handBackLag), onMap = apartAt(span.handBack - static_cast<int>(std::floor(inputAt(span.handBack))));
  std::printf("   the hand-back %.1f ms after the onset: the fill %.3f of the level from the run, the recording on the map %.3f\n",
              (span.handBack - T) * 1000.0 / kRate, inStep, onMap);
  CHECK(inStep <= onMap);
  // And the vowel starts where the map has it, not late by what the copy
  // had run ahead at the hand-back (4 ms and more at 1.50x).
  const double starts = lowsOf(run.data(), T, T + at(0.004)), asRecorded = lowsOf(source.data(), to, to + at(0.004));
  std::printf("   the vowel's first 4 ms on the map: %.1f dB (the recording's %.1f dB), %d beats dropped\n", starts, asRecorded,
              span.handBackBeats);
  CHECK(std::abs(starts - asRecorded) < 6.0); // half a millisecond early as it fades in is 3 dB
  // Past its drops it is the recording as far behind as it hands back.
  // (Rule 31: it fades into the run in each frequency, from half a frame of
  // 1024 before the fade; that far before, it may be a beat less behind still.)
  double off = 1.0;
  for (int less = 0; less <= at(0.007); ++less)
  {
    double most = 0.0;
    for (int x = span.handBack - at(0.006) - 512 + 2; x < span.handBack - at(0.005) - 512; ++x)
      most = std::max(most, std::abs(static_cast<double>(run[static_cast<size_t>(x)]) -
                                     source[static_cast<size_t>(x - span.handBackLag + less)]));
    off = std::min(off, most);
  }
  std::printf("   the millisecond before the first frame that fades into the run: off the recording that far behind by %.2g\n", off);
  CHECK(off < 1.0e-4);
}

// A cut of a song stretched as the song was: the map one straight line from
// its start, a map frame 512 samples at 44.1 kHz, each frame what the
// analysis took it for (runs of {kind, frames}; PITCHNET_KINDS_DUMP).
std::vector<float> stretchedAsInTheSong(const std::vector<float> &cut, const std::vector<std::pair<int, int>> &kindRuns,
                                        double ratio)
{
  // (A map is as long as its recording, so there is silence after the cut
  // for it to be stretched into, as a song's recording is padded.)
  const double hop = 512.0 * kRate / 44100.0, length = cut.size() / hop;
  std::vector<float> source = cut;
  source.resize(static_cast<size_t>((std::ceil(length * ratio) + 2.0) * hop), 0.0f);
  const double padded = source.size() / hop;
  std::vector<std::uint8_t> kinds;
  for (const auto &r : kindRuns)
    kinds.insert(kinds.end(), static_cast<size_t>(r.second), static_cast<std::uint8_t>(r.first));
  kinds.resize(static_cast<size_t>(std::ceil(padded)), static_cast<std::uint8_t>(0));
  WarpMap map(padded);
  map.setAnchors({{length, length * ratio}});
  std::vector<float> out(static_cast<size_t>(length * ratio * hop) + 512, 0.0f);
  WarpedSourceSettings s;
  s.sampleRate = kRate;
  s.hopSize = hop;
  s.kinds = &kinds;
  renderWarpedSource(source.data(), static_cast<int>(source.size()), map, out.data(), static_cast<int>(out.size()), s);
  return out;
}

// The level of the top of the band (the second difference: 12 dB an octave
// up, nothing at 0 Hz).
double brightDb(const float *x, int from, int to)
{
  double e = 0.0;
  for (int i = from; i < to; ++i)
  {
    const double d = x[i] - 2.0 * x[i - 1] + x[i - 2];
    e += d * d;
  }
  return 10.0 * std::log10(e / std::max(1, to - from) + 1.0e-20);
}

// How like the 8 ms from `x` are to the 8 ms `lag` before them, at their
// most alike over lags of 3 to 40 ms (by the first difference, as the fill
// finds what a run played twice).
double mostLikeBefore(const float *x, int from, int to)
{
  double most = 0.0;
  const int W = at(0.008);
  for (int p = from; p + W <= to; p += at(0.001))
    for (int lag = at(0.003); lag <= at(0.040); ++lag)
    {
      double ea = 1.0e-18, eb = 1.0e-18, ab = 0.0;
      for (int k = 0; k < W; ++k)
      {
        const double u = x[p + k] - x[p + k - 1], v = x[p + k - lag] - x[p + k - lag - 1];
        ea += u * u;
        eb += v * v;
        ab += u * v;
      }
      most = std::max(most, ab / std::sqrt(ea * eb));
    }
  return most;
}

// How many ms after the map has it the run plays the onset the recording
// has at `sourceAt`: the first 3 ms of the run, from 10 ms before the map's
// place, as loud over 2 kHz as the onset's own first 3 ms less 6 dB.
double onsetLateMs(const std::vector<float> &source, const std::vector<float> &run, double sourceAt, double ratio)
{
  const int x = at(sourceAt), T = static_cast<int>(x * ratio), w = at(0.003);
  const double level = aboveDb(source.data(), x, x + w) - 6.0;
  for (int lag = -at(0.010); lag <= at(0.040); lag += at(0.0005))
    if (aboveDb(run.data(), T + lag, T + lag + w) >= level)
      return lag * 1000.0 / kRate;
  return 40.0;
}

// Rule 45, on cuts of 晚餐歌 (the lead vocal; each from a rest to a rest on
// the map's frames, 5 ms faded in and 20 ms out), stretched 1.40x as the
// song was. Each holds what the user heard on 2026-12-15 and that the rule
// is what holds it: with the rule's switch set the fault is there again.
const std::vector<std::pair<int, int>> kChiGa = {{0, 231}, {1, 13}, {0, 145}, {1, 5}, {0, 5}};
const std::vector<std::pair<int, int>> kJyo = {{0, 49}, {1, 25}, {2, 8}, {0, 20}, {1, 3}, {0, 159}};
const std::vector<std::pair<int, int>> kOnsets = {{0, 144}, {1, 4}, {0, 203}};

std::vector<float> without(const char *rule, const std::vector<float> &source, const std::vector<std::pair<int, int>> &kinds)
{
  // (One switch, or several with commas between.)
  std::vector<std::string> rules;
  for (const char *c = rule, *from = rule;; ++c)
    if (*c == ',' || *c == 0)
    {
      rules.emplace_back(from, c);
      from = c + 1;
      if (*c == 0)
        break;
    }
  for (const auto &r : rules)
    setenv(r.c_str(), "1", 1);
  auto run = stretchedAsInTheSong(source, kinds, 1.4);
  for (const auto &r : rules)
    unsetenv(r.c_str());
  return run;
}

// 19.203 to 23.835 s: the "chi" at 21.926 s, 86 ms long and dying from 25 ms
// before its end. Left for its noise 15 ms before the end, the last the
// recording played was down and the noise after it up again: a dark line
// in the middle of the consonant (0:30.700 of the song at 1.40x: "中間有剪貼
// 痕跡一條 gap"). The top of the band holds its level through it.
void aConsonantIsLeftForItsNoiseWhileItHoldsItsLevel()
{
  const auto source = recording("bansanka_chi_ga_19203-23835.wav");
  CHECK(source.size() == 222354);
  if (source.size() != 222354)
    return;
  const auto now = stretchedAsInTheSong(source, kChiGa, 1.4), was = without("PITCHNET_PLOSIVE_LEFT_LATE", source, kChiGa);
  // The darkest 3 ms from 24 to 8 ms before 2.740 s of the cut, where the
  // recording holds its level.
  const auto darkest = [](const std::vector<float> &x, double ratio) {
    double least = 0.0;
    for (int ms = -24; ms <= -8; ++ms)
    {
      const int c = static_cast<int>(at(2.740 + ms / 1000.0) * ratio);
      least = std::min(least, brightDb(x.data(), c, c + at(0.003)));
    }
    return least;
  };
  const double recorded = darkest(source, 1.0), held = darkest(now, 1.4), dipped = darkest(was, 1.4);
  std::printf("the \"chi\" (21.926 s of 晚餐歌) at 1.40x: its darkest 3 ms recorded %.1f dB, now %.1f, left late %.1f\n", recorded, held,
              dipped);
  CHECK(held > recorded - 4.0);
  CHECK(dipped < recorded - 6.0);
}

// The same cut: the "ga" at 22.055 s, right after the quiet that follows the
// "chi". An onset next to a quiet after a sound was skipped as one next to a
// span of noise is, and the run rang it ahead: the "g" heard twice (0:30.877
// of the song at 1.40x: "ga 前方多貼一次 g"). Over 2 kHz the 12 ms before it
// are as quiet as recorded.
void anOnsetAfterTheQuietThatFollowsASoundIsNotRungAhead()
{
  const auto source = recording("bansanka_chi_ga_19203-23835.wav");
  if (source.size() != 222354)
    return;
  const auto now = stretchedAsInTheSong(source, kChiGa, 1.4), was = without("PITCHNET_ONSET_SKIP_AFTER_QUIET,PITCHNET_RISE_STEADY_ONLY", source, kChiGa);
  const auto loudest = [](const std::vector<float> &x, double ratio) {
    double most = -300.0;
    for (int ms = 0; ms <= 12; ++ms)
    {
      const int c = static_cast<int>(at(2.837 + ms / 1000.0) * ratio);
      most = std::max(most, aboveDb(x.data(), c, c + at(0.003)));
    }
    return most;
  };
  const double recorded = loudest(source, 1.0), quiet = loudest(now, 1.4), rung = loudest(was, 1.4);
  std::printf("the 12 ms before the \"ga\" (22.055 s): over 2 kHz recorded %.1f dB, now %.1f, skipped %.1f\n", recorded, quiet, rung);
  CHECK(quiet < recorded + 6.0);
  CHECK(rung > recorded + 20.0);
}

// 62.938 to 66.003 s: the "j" of "jyo" at 64.136 s, a span of 34 ms. Under
// 40 ms no span was made again and the layer's own splice stood: 14 ms of
// the "j" twice, wave for wave (1:29.790 of the song at 1.40x: "j 被重覆貼兩
// 次"). No 8 ms of it are the 8 ms some 3 to 40 ms before.
void aShortNoiseTheRunPlayedTwiceIsMadeAgain()
{
  const auto source = recording("bansanka_jyo_62938-66003.wav");
  CHECK(source.size() == 147122);
  if (source.size() != 147122)
    return;
  const auto now = stretchedAsInTheSong(source, kJyo, 1.4), was = without("PITCHNET_SHORT_SPANS_AS_RENDERED", source, kJyo);
  const double recorded = mostLikeBefore(source.data(), at(1.180), at(1.215)),
               once = mostLikeBefore(now.data(), at(1.180 * 1.4), at(1.215 * 1.4)),
               twice = mostLikeBefore(was.data(), at(1.180 * 1.4), at(1.215 * 1.4));
  std::printf("the \"j\" (64.136 s): most like what came 3 to 40 ms before: recorded %.2f, now %.2f, as rendered %.2f\n", recorded, once,
              twice);
  CHECK(once < 0.6);
  CHECK(twice > 0.9);
}

// 31.475 to 35.550 s, and the "ga" above: onsets are played where the map
// has them. Covered by the recording as late as the run was, they came 8 to
// 17 ms late (71 of 晚餐歌's at 1.40x 6 ms and more; 0:47.358 of the song the
// one at 33.823 s here), and with the beat taken where the wave first
// repeats instead of at the vowel's, the one at 31.824 s 8 ms.
void anOnsetIsPlayedWhereTheMapHasItByTheVowelsBeat()
{
  const auto source = recording("bansanka_onset_31475-35550.wav"), ga = recording("bansanka_chi_ga_19203-23835.wav");
  CHECK(source.size() == 195605);
  if (source.size() != 195605 || ga.size() != 222354)
    return;
  const auto now = stretchedAsInTheSong(source, kOnsets, 1.4), gaNow = stretchedAsInTheSong(ga, kChiGa, 1.4);
  struct Case
  {
    const char *rule;
    const std::vector<float> &source, &now;
    const std::vector<std::pair<int, int>> &kinds;
    double at;
  };
  for (const Case &c : {Case{"PITCHNET_ONSET_LATE", source, now, kOnsets, 2.348}, Case{"PITCHNET_ONSET_LATE", ga, gaNow, kChiGa, 2.855},
                        Case{"PITCHNET_BEATS_AS_BEFORE", ga, gaNow, kChiGa, 2.855},
                        Case{"PITCHNET_ONSET_BEAT_AT_VOICE,PITCHNET_ONSET_NO_FURTHER_BEATS", source, now, kOnsets, 0.349}})
  {
    const double late = onsetLateMs(c.source, c.now, c.at, 1.4), was = onsetLateMs(c.source, without(c.rule, c.source, c.kinds), c.at, 1.4);
    std::printf("the onset at %.3f s of its cut: %.1f ms after the map has it, %.1f with %s\n", c.at, late, was, c.rule);
    CHECK(std::abs(late) <= 3.0);
    CHECK(was >= late + 3.0);
  }
}

// Rule 46. 晚餐歌 109.215 to 112.431 s: the onset at 109.865 s, a burst with
// its voice 30 ms after and no steady noise between the two. No hand-back
// within 100 ms had room for its beats, and it stayed 12 ms late (2:33.811
// of the song at 1.40x). Looked for as far on as the voice goes, it is on
// the map.
void aLateOnsetIsOnTheMapWithItsBeatsDroppedFurtherOn()
{
  const auto source = recording("bansanka_late_onset_109215-112431.wav");
  CHECK(source.size() == 154366);
  if (source.size() != 154366)
    return;
  const std::vector<std::pair<int, int>> kinds = {{0, 277}};
  const auto now = stretchedAsInTheSong(source, kinds, 1.4), was = without("PITCHNET_ONSET_NO_FURTHER_BEATS", source, kinds);
  const double late = onsetLateMs(source, now, 0.650, 1.4), before = onsetLateMs(source, was, 0.650, 1.4);
  std::printf("the onset at 109.865 s of 晚餐歌 at 1.40x: %.1f ms after the map has it, %.1f looked for within 100 ms only\n", late, before);
  // (A part of that late where it is nearer the map so: 5.5 ms.)
  CHECK(std::abs(late) <= 6.0);
  CHECK(before >= late + 5.0);
}

// 六等星 2.752 to 5.596 s: the "h" at 3.705 s, no voice in the 60 ms after it.
// Such an onset was left late (7 ms: 0:05.187 of the song at 1.40x); it is on
// the map, the time the copy is behind made again as noise.
void anOnsetWithNoVoiceAfterItIsOnTheMap()
{
  const auto source = recording("rokutousei_h_2752-5596.wav");
  CHECK(source.size() == 136533);
  if (source.size() != 136533)
    return;
  const std::vector<std::pair<int, int>> kinds = {{0, 113}, {1, 5}, {0, 127}};
  const auto now = stretchedAsInTheSong(source, kinds, 1.4), was = without("PITCHNET_ONSET_NO_NOISE_DROP", source, kinds);
  const double late = onsetLateMs(source, now, 0.955, 1.4), before = onsetLateMs(source, was, 0.955, 1.4);
  std::printf("the \"h\" at 3.707 s of 六等星 at 1.40x: %.1f ms after the map has it, %.1f left as it was\n", late, before);
  CHECK(std::abs(late) <= 3.0);
  CHECK(before >= late + 5.0);
}

// As onsetLateMs, for a vowel's start under 2 kHz.
double vowelLateMs(const std::vector<float> &source, const std::vector<float> &run, double sourceAt, double ratio)
{
  const int x = at(sourceAt), T = static_cast<int>(x * ratio), w = at(0.004);
  const double level = lowsDb(source.data(), x, x + w) - 6.0;
  for (int lag = -at(0.012); lag <= at(0.040); lag += at(0.0005))
    if (lowsDb(run.data(), T + lag, T + lag + w) >= level)
      return lag * 1000.0 / kRate;
  return 40.0;
}

// Rule 46, the erase before a rise and the beats looked for further, on
// cuts of 晚餐歌 and 六等星 at 1.40x; each with its switch set has the fault
// again.

// 晚餐歌 119.142 to 121.115 s: the "ch" at 119.864 s. signalsmith rings it 25
// ms ahead, 35 dB over the recording over 2 kHz, and the erase before a rise
// left it for 9 dB of movement far under it (2:47.810 of the song).
const std::vector<std::pair<int, int>> kCh = {{0, 62}, {1, 3}, {0, 59}, {1, 4}, {0, 27}, {1, 14}, {0, 1}};
void aSharpNoiseIsNotRungAheadWhateverMovesBeforeIt()
{
  const auto source = recording("bansanka_ch_119142-121115.wav");
  CHECK(source.size() == 94737);
  if (source.size() != 94737)
    return;
  const auto now = stretchedAsInTheSong(source, kCh, 1.4), was = without("PITCHNET_RISE_STEADY_ONLY", source, kCh);
  const int x = at(0.722), T = static_cast<int>(x * 1.4);
  const double recorded = brightDb(source.data(), x - at(0.013), x - at(0.004));
  const double held = brightDb(now.data(), T - at(0.018), T - at(0.006)), rung = brightDb(was.data(), T - at(0.018), T - at(0.006));
  std::printf("the 18 to 6 ms before the \"ch\" (119.864 s of 晚餐歌) at 1.40x: recorded %.1f dB, now %.1f, where steady only %.1f\n", recorded,
              held, rung);
  CHECK(held <= recorded + 8.0);
  CHECK(rung >= held + 20.0);
}

// The same cut, the vowel after that "ch" (120.636 s): no hand-back within
// 60 ms had the room for its beats, and it came late by what the copy had
// run ahead (2:48.892 of the song, 16 ms).
void aVowelAfterANoiseHasItsBeatsLookedForFurther()
{
  const auto source = recording("bansanka_ch_119142-121115.wav");
  if (source.size() != 94737)
    return;
  const auto now = stretchedAsInTheSong(source, kCh, 1.4), was = without("PITCHNET_SPAN_NO_FURTHER_BEATS", source, kCh);
  const double late = vowelLateMs(source, now, 1.490, 1.4), before = vowelLateMs(source, was, 1.490, 1.4);
  std::printf("the vowel after it (120.636 s): %.1f ms after the map has it, %.1f looked for within 60 ms only\n", late, before);
  CHECK(std::abs(late) <= 2.0);
  CHECK(before >= late + 2.5);
}

// 六等星 213.403 to 216.781 s: the vowel at 215.925 s, 45 ms after a "k". The
// run starts it early under 1 kHz, 20 dB over the recording for the 15 ms
// before it (5:02.295 of the song), where the highs do not rise at all.
void aVowelIsNotStartedEarlyUnderTheHighs()
{
  const auto source = recording("rokutousei_vowel_213403-216781.wav");
  CHECK(source.size() == 162168);
  if (source.size() != 162168)
    return;
  const std::vector<std::pair<int, int>> kinds = {{0, 77}, {1, 9}, {0, 109}, {1, 9}, {0, 8}, {1, 5}, {0, 74}};
  const auto now = stretchedAsInTheSong(source, kinds, 1.4);
  const int x = at(2.522), T = static_cast<int>(x * 1.4);
  const double recorded = lowsDb(source.data(), x - at(0.013), x - at(0.004)), held = lowsDb(now.data(), T - at(0.018), T - at(0.006));
  std::printf("the 18 to 6 ms before a vowel (215.925 s of 六等星) at 1.40x, under 2 kHz: recorded %.1f dB, now %.1f", recorded, held);
  CHECK(held <= recorded + 8.0);
  for (const char *rule : {"PITCHNET_NO_LOW_RISES", "PITCHNET_RISE_CLEAR_OF_FILLS", "PITCHNET_LOW_RISE_AS_LONG"})
  {
    const auto was = without(rule, source, kinds);
    const double early = lowsDb(was.data(), T - at(0.018), T - at(0.006));
    std::printf("; %s %.1f", rule, early);
    if (std::string(rule) == "PITCHNET_NO_LOW_RISES")
      CHECK(early >= held + 10.0);
  }
  std::printf("\n");
}

// 六等星 159.904 to 162.342 s: the "ka" at 160.840 s. Its first place for a
// drop is 60 ms on: on the map it would be 17 ms ahead by then, and it was
// left 14.7 ms late (3:45.181 of the song). A part of that late, the rest
// dropped further on.
void anOnsetIsAPartLateWhereTheFirstDropIsFar()
{
  const auto source = recording("rokutousei_ka_159904-162342.wav");
  CHECK(source.size() == 117029);
  if (source.size() != 117029)
    return;
  const std::vector<std::pair<int, int>> kinds = {{0, 63}, {1, 12}, {0, 31}, {1, 5}, {0, 69}, {1, 13}, {0, 17}};
  const auto now = stretchedAsInTheSong(source, kinds, 1.4), was = without("PITCHNET_FURTHER_ON_THE_MAP_ONLY", source, kinds);
  const double late = onsetLateMs(source, now, 0.936, 1.4), before = onsetLateMs(source, was, 0.936, 1.4);
  std::printf("the \"ka\" at 160.840 s of 六等星 at 1.40x: %.1f ms after the map has it, %.1f on the map or late only\n", late, before);
  CHECK(late <= before - 4.0);
}

int main()
{

  aBurstIntoMidNoiseIsAPlosiveAndIntoHissAnAffricate();
  aPlosiveStartsAsRecordedAndEndsInNoiseOfItsColour();
  anAffricateIsMadeAgainAlongItsBand();
  aShortenedSpanIsLeftAsRendered();
  aBreathPlaysBothHalvesAsRecordedWithItsGapMadeAgain();
  aBreathStretchedFurtherIsFilledTheSame();
  anOnsetIsPlayedAsRecordedNotRungAhead();
  anOnsetStretchedFurtherIsNotRungAheadEither();
  theMapsOwnOnsetIsNotTakenForACleanRun();
  anOnsetComesOnceAndHandsBackWhereTheTwoAgree();
  theCopyStopsWhereTheRunStopsRinging();
  whatTheRunHoldsOverTheClosureIsBroughtDownToIt();
  theEraseLeavesTheOnsetAndTheVowel();
  theEraseOnlyTakesAway();
  aRingOverAVoiceThatGoesOnIsTakenAwayOverTwoKilohertz();
  anOnsetIsPlayedWhereTheMapHasItAndTheConsonantKeepsItsLength();
  aVowelRightAfterItsConsonantStartsOnce();
  aVoiceThatStartsIsOnTheMapAndDropsBackAPeriodAtATime();
  aVowelThatOpensIsNotDroppedBackOntoAnotherWave();
  aCopyIsNotDroppedBackAtOnceOutOfAVoice();
  aDropBackInANoiseIsMadeAgainAndNothingIsPlayedTwice();
  theRingBeforeAVowelOutOfANasalIsTakenAway();
  aVoiceHandedBackToAnotherWaveOfItselfLosesNoHarmonic();
  aVoiceThatStartsOnEveryOtherBeatHandsBackInStep();
  aSoundAndTheQuietAfterItAreNotOneNoise();
  theRunsRingAfterASoundIsNotHeardAgain();
  aFillThatIsNotTheRecordingOnTheMapIsLeftToTheRun();
  aShortSoundIsCutOffFromTheQuietAfterIt();
  aTickBeforeTheClosureIsNotTheBurst();
  aBreathSoonAfterASoundIsNotLeftToTheRun();
  aClosureBeforeTheBurstIsNoPartOfItsNoise();
  offIsTheRunAsRendered();
  theVowelBeforeAShortClosureIsNotHeardAgain();
  aVoicedClosureIsSplicedWithoutAJumpOrADip();
  theOnsetIsNotHeardBeforeTheCopyPlaysIt();
  aVoiceThatGoesOnIsNotSplicedAgainstItself();
  aRingBeforeAPlosiveIsTakenAwayPastItsOwnClosure();
  aCleanRunBeforeAPlosiveIsLeftToItsFill();
  aMovedBreathIsMadeAgainAndAnotherTaken();
  theLastSwellOfAVowelComesOnce();
  theStepsLandPastTheVowelsEnd();
  aRingOverAVowelsDarkEndIsFoundOverTwoKilohertz();
  aBrightVowelsEndIsNotPlayedAgainInTheClosure();
  aRingBeforeAVoicedClosuresBurstIsCoveredWithoutSteps();
  aClickInTheClosureOfTheRecordingIsHeardOnce();
  twoSoundsInOneSpanAreStretchedEachOnItsOwn();
  aSoundsDyingEndIsNotCutFromTheBreathAfterIt();
  aBreathsLowsAreNotPlayedTwiceInItsGap();
  theLowsOfAGapAreTheBreathsOwn();
  anAffricatesGapDoesNotPlayTheVowelAfterIt();
  aVowelRightAfterAnSIsNotRungAhead();
  aConsonantIsLeftForItsNoiseWhileItHoldsItsLevel();
  anOnsetAfterTheQuietThatFollowsASoundIsNotRungAhead();
  aShortNoiseTheRunPlayedTwiceIsMadeAgain();
  anOnsetIsPlayedWhereTheMapHasItByTheVowelsBeat();
  aLateOnsetIsOnTheMapWithItsBeatsDroppedFurtherOn();
  anOnsetWithNoVoiceAfterItIsOnTheMap();
  aSharpNoiseIsNotRungAheadWhateverMovesBeforeIt();
  aVowelAfterANoiseHasItsBeatsLookedForFurther();
  aVowelIsNotStartedEarlyUnderTheHighs();
  anOnsetIsAPartLateWhereTheFirstDropIsFar();
  std::printf("StretchFillTests passed\n");
  return 0;
}
