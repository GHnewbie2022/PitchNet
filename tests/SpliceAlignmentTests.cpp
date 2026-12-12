// A render that sits near the opposite phase of the recording must not dip
// when crossfaded into it once aligned (SpliceAlignment.h).
#include "TestAssert.h"

#include "../Source/Audio/Synthesis/SpliceAlignment.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kRate = 44100.0;

// A voice-like tone: 590 Hz with falling harmonics, each harmonic at the
// phase `phaseOf(k)`.
template <class Phase>
std::vector<float> voice(int samples, Phase phaseOf, double f0 = 590.0)
{
  std::vector<float> out(static_cast<size_t>(samples));
  for (int i = 0; i < samples; ++i)
  {
    double v = 0.0;
    for (int k = 1; k <= 8; ++k)
      v += std::sin(2 * kPi * f0 * k * i / kRate + phaseOf(k)) / k;
    out[static_cast<size_t>(i)] = static_cast<float>(0.2 * v);
  }
  return out;
}

double minLevelDb(const std::vector<float> &x, int from, int to)
{
  constexpr int w = 64;
  double lowest = 1.0e9;
  for (int i = from; i + w <= to; i += 16)
  {
    double e = 0.0;
    for (int j = i; j < i + w; ++j)
      e += static_cast<double>(x[static_cast<size_t>(j)]) * x[static_cast<size_t>(j)];
    lowest = std::min(lowest, 10.0 * std::log10(e / w + 1e-20));
  }
  return lowest;
}

std::vector<float> crossfade(const std::vector<float> &a,
                             const std::vector<float> &b, int centre, int half)
{
  std::vector<float> out(a.size());
  for (size_t i = 0; i < a.size(); ++i)
  {
    double t = std::clamp((static_cast<double>(i) - (centre - half)) / (2 * half), 0.0, 1.0);
    t = t * t * (3 - 2 * t);
    out[i] = static_cast<float>(a[i] + t * (b[i] - a[i]));
  }
  return out;
}

void antiPhaseSpliceDoesNotDip()
{
  const int samples = 8192, centre = 4096, half = 512;
  const auto recording = voice(samples, [](int) { return 0.0; });
  // The render: opposite phase plus a small delay-like drift per harmonic.
  const auto render = voice(samples, [](int k) { return kPi + 0.15 * k; });

  const double before = minLevelDb(crossfade(recording, render, centre, half),
                                   centre - half, centre + half);

  const auto h = splicealign::hilbert(render);
  const auto a = splicealign::find(recording.data(), render, h, centre, half);
  std::vector<float> aligned(render.size());
  for (int i = 0; i < samples; ++i)
    aligned[static_cast<size_t>(i)] = splicealign::sample(render, h, i, a);
  const double after = minLevelDb(crossfade(recording, aligned, centre, half),
                                  centre - half, centre + half);
  const double level = minLevelDb(recording, centre - half, centre + half);

  std::printf("  lag %.0f angle %.1f deg; dip %.1f dB -> %.1f dB (level %.1f)\n",
              a.lag, a.angle * 180 / kPi, before, after, level);
  CHECK(before < level - 10.0);
  CHECK(after > level - 1.0);
  CHECK(std::abs(a.lag) <= splicealign::kMaxLagSamples);
}

void alignedRenderMatchesInPhaseRecordingUnchanged()
{
  const auto recording = voice(4096, [](int) { return 0.0; });
  const auto h = splicealign::hilbert(recording);
  const auto a = splicealign::find(recording.data(), recording, h, 2048, 512);
  CHECK(a.lag == 0.0);
  CHECK(std::abs(a.angle) < 0.01);
}
// A low voice (G3, 196 Hz: a period of 225 samples) whose render sits a
// third of a period late, as a vocoder that starts its own phase leaves it:
// beyond kMaxLagSamples, but within the half period the splice searches.
void lowVoiceRenderLateByAThirdOfAPeriodAligns()
{
  const int samples = 8192, centre = 4096, half = 512;
  const double f0 = 196.0, period = kRate / f0;
  const auto recording = voice(samples, [](int) { return 0.0; }, f0);
  const double late = period / 3.0;
  const auto render = voice(samples, [&](int k) { return -2 * kPi * f0 * k * late / kRate; }, f0);
  const auto h = splicealign::hilbert(render);
  const double level = minLevelDb(recording, centre - half, centre + half);
  auto dipWith = [&](const splicealign::Alignment &a) {
    std::vector<float> aligned(render.size());
    for (int i = 0; i < samples; ++i)
      aligned[static_cast<size_t>(i)] = splicealign::sample(render, h, i, a);
    return minLevelDb(crossfade(recording, aligned, centre, half), centre - half, centre + half);
  };
  const auto narrow = splicealign::find(recording.data(), render, h, centre, half);
  const auto wide = splicealign::find(recording.data(), render, h, centre, half,
                                      static_cast<int>(std::ceil(period / 2)));
  std::printf("  low voice: narrow lag %.0f dip %.1f dB, half-period lag %.0f dip %.1f dB (level %.1f)\n",
              narrow.lag, dipWith(narrow), wide.lag, dipWith(wide), level);
  CHECK(std::abs(wide.lag + late) < 2.0);
  CHECK(dipWith(wide) > level - 0.5);
}
// The shift glides between splices, so reads fall between samples. A sine
// read a fraction of a sample late must come out at its own level and at
// the exact later time, high in the band too (linear interpolation took
// 1.5 dB off 8 kHz halfway between samples; docs/spec/vocoder-tone.md).
// The Hilbert half (angle 90 degrees) is read the same way.
void fractionalShiftKeepsLevelAndTime()
{
  const int samples = 4096;
  double worstDb = 0.0, worstError = 0.0;
  for (const double hz : {1000.0, 4000.0, 8000.0, 12000.0, 16000.0, 18000.0})
    for (const double lag : {0.5, 0.25, 0.73, -0.4, 7.5})
      for (const double angle : {0.0, kPi / 2})
      {
        std::vector<float> x(samples), h(samples);
        for (int i = 0; i < samples; ++i)
        {
          x[static_cast<size_t>(i)] = static_cast<float>(std::sin(2 * kPi * hz * i / kRate));
          h[static_cast<size_t>(i)] = static_cast<float>(-std::cos(2 * kPi * hz * i / kRate));
        }
        const splicealign::Alignment a{lag, angle};
        double got = 0.0, want = 0.0, error = 0.0;
        for (int n = 1000; n < 3000; ++n)
        {
          const double t = 2 * kPi * hz * (n - lag) / kRate;
          const double expected = angle == 0.0 ? std::sin(t) : -std::cos(t);
          const double y = splicealign::sample(x, h, n, a);
          got += y * y;
          want += expected * expected;
          error = std::max(error, std::abs(y - expected));
        }
        worstDb = std::max(worstDb, std::abs(10.0 * std::log10(got / want)));
        worstError = std::max(worstError, error);
      }
  std::printf("  fractional reads to 18 kHz: level within %.4f dB, error at most %.5f\n",
              worstDb, worstError);
  CHECK(worstDb < 0.01);
  CHECK(worstError < 0.002);
}

// Every fraction, up to just short of the next sample: a read 0.9996 of a
// sample past one interpolates towards the last row of the table, which
// once held 0 / 0 and turned whole songs into NaN (2026-12-07).
void everyFractionIsFiniteAndExact()
{
  const int samples = 2048;
  const double hz = 9000.0;
  std::vector<float> x(samples), h(samples);
  for (int i = 0; i < samples; ++i)
  {
    x[static_cast<size_t>(i)] = static_cast<float>(std::sin(2 * kPi * hz * i / kRate));
    h[static_cast<size_t>(i)] = static_cast<float>(-std::cos(2 * kPi * hz * i / kRate));
  }
  double worst = 0.0;
  int bad = 0;
  const double fractions[] = {1.0e-9, 1.0e-4, 0.001, 0.999, 0.9996, 0.99999, 1.0 - 1.0e-9};
  std::vector<double> all(std::begin(fractions), std::end(fractions));
  for (int k = 0; k < 4096; ++k)
    all.push_back((k + 0.37) / 4096.0);
  for (const double f : all)
    for (const double angle : {0.0, 1.1})
    {
      const splicealign::Alignment a{-f, angle};
      for (int n = 900; n < 1100; n += 7)
      {
        const double y = splicealign::sample(x, h, n, a);
        if (!std::isfinite(y))
        {
          ++bad;
          continue;
        }
        const double t = 2 * kPi * hz * (n + f) / kRate;
        const double expected = std::sin(t) * std::cos(angle) - std::cos(t) * std::sin(angle);
        worst = std::max(worst, std::abs(y - expected));
      }
    }
  std::printf("  every fraction: %d not finite, error at most %.5f\n", bad, worst);
  CHECK(bad == 0);
  CHECK(worst < 0.002);
}

// A whole-sample shift copies the samples; reads past either end repeat
// the end sample and stay finite.
void wholeShiftCopiesAndEndsHold()
{
  const auto x = voice(2048, [](int) { return 0.0; });
  const auto h = splicealign::hilbert(x);
  for (int n = 0; n < 2048; ++n)
  {
    CHECK(splicealign::sample(x, h, n, {3.0, 0.0}) == x[static_cast<size_t>(std::max(0, n - 3))]);
    CHECK(splicealign::sample(x, h, n, {-2.0, kPi / 2}) ==
          static_cast<float>(h[static_cast<size_t>(std::min(2047, n + 2))] * std::sin(kPi / 2) +
                             x[static_cast<size_t>(std::min(2047, n + 2))] * std::cos(kPi / 2)));
  }
  for (const int n : {0, 1, 5, 2040, 2047})
  {
    const float y = splicealign::sample(x, h, n, {0.5, 0.3});
    CHECK(std::isfinite(y) && std::abs(y) < 1.0f);
  }
  CHECK(splicealign::sample(x, h, 0, {5.5, 0.0}) == x[0]);
}
// The Hilbert transform against the ideal one: a cosine at each frequency
// must come out as the sine, in level and in phase, away from the ends.
void hilbertMatchesTheIdealOverTheVoice()
{
  const int samples = 40000;
  double worstDb = 0.0, worstDegrees = 0.0;
  for (const double hz : {30.0, 40.0, 50.0, 60.0, 80.0, 110.0, 196.0, 590.0, 2000.0, 8000.0, 16000.0, 21000.0})
  {
    std::vector<float> x(samples);
    for (int i = 0; i < samples; ++i)
      x[static_cast<size_t>(i)] = static_cast<float>(std::cos(2 * kPi * hz * i / kRate + 0.3));
    const auto h = splicealign::hilbert(x);
    // Project h on sin and cos over whole periods in the middle.
    const int period = static_cast<int>(std::round(kRate / hz));
    const int from = 10000, count = std::max(period, (20000 / period) * period);
    double s = 0.0, c = 0.0, ws = 0.0;
    for (int i = from; i < from + count; ++i)
    {
      const double t = 2 * kPi * hz * i / kRate + 0.3;
      s += h[static_cast<size_t>(i)] * std::sin(t);
      c += h[static_cast<size_t>(i)] * std::cos(t);
      ws += std::sin(t) * std::sin(t);
    }
    const double gain = std::hypot(s, c) / ws;
    const double degrees = std::atan2(c, s) * 180.0 / kPi;
    worstDb = std::max(worstDb, std::abs(20.0 * std::log10(gain)));
    worstDegrees = std::max(worstDegrees, std::abs(degrees));
    std::printf("  hilbert %6.0f Hz: %+.4f dB, %+.3f deg\n", hz, 20.0 * std::log10(gain), degrees);
  }
  CHECK(worstDb < 0.005);
  CHECK(worstDegrees < 0.1);
}

// Each sample's Hilbert value depends on the samples up to kHilbertReach
// after it and no further, bit for bit: a render that stops sooner, or
// goes on differently, leaves everything before that unchanged.
void hilbertIsLocal()
{
  const int samples = 30000;
  std::vector<float> x(samples);
  unsigned state = 12345u;
  for (auto &v : x)
  {
    state = state * 1664525u + 1013904223u;
    v = static_cast<float>(static_cast<int>(state >> 8) % 20001 - 10000) * 1.0e-4f;
  }
  const auto whole = splicealign::hilbert(x);
  int failures = 0;
  for (const int cut : {9000, 12288, 17001, 25000})
  {
    // Shorter: x ends at `cut`.
    const std::vector<float> shorter(x.begin(), x.begin() + cut);
    const auto a = splicealign::hilbert(shorter);
    // Different after `cut`.
    auto changed = x;
    for (int i = cut; i < samples; ++i)
      changed[static_cast<size_t>(i)] = -changed[static_cast<size_t>(i)] * 0.5f + 0.1f;
    const auto b = splicealign::hilbert(changed);
    for (int i = 0; i < cut - splicealign::kHilbertReach; ++i)
      if (a[static_cast<size_t>(i)] != whole[static_cast<size_t>(i)] ||
          b[static_cast<size_t>(i)] != whole[static_cast<size_t>(i)])
        ++failures;
    // And the change does reach back within the taps (the check above is
    // not passing for want of any effect).
    double moved = 0.0;
    for (int i = cut - splicealign::kHilbertHalf / 2; i < cut; ++i)
      moved = std::max(moved, static_cast<double>(std::abs(b[static_cast<size_t>(i)] - whole[static_cast<size_t>(i)])));
    CHECK(moved > 1.0e-3);
  }
  std::printf("  hilbert locality: %d samples differ before the reach\n", failures);
  CHECK(failures == 0);
}
} // namespace

// A run of R3 audio keeps its handover's alignment; with two, it goes from
// one to the other over everything between, never faster.
void aRunHoldsItsHandoversAlignment()
{
  const splicealign::Alignment left{77.0, 3.04}, right{47.0, -3.10};
  // One handover: the same everywhere.
  for (const auto *only : {&left, &right})
  {
    const auto span = splicealign::acrossSpan(only == &left ? only : nullptr,
                                              only == &right ? only : nullptr, 1000, 30000, 512);
    for (int n = 0; n < 40000; n += 997)
    {
      CHECK(span.at(n).lag == only->lag);
      CHECK(span.at(n).angle == only->angle);
    }
  }
  // Two: each its own at its end, the angle the short way round
  // (3.04 to -3.10 is 0.14 rad on through pi, not 6.14 back).
  const auto span = splicealign::acrossSpan(&left, &right, 1000, 30000, 512);
  CHECK(span.at(0).lag == 77.0 && span.at(1000).angle == 3.04);
  CHECK(span.at(30000).lag == 47.0 && span.at(40000).lag == 47.0);
  CHECK(std::abs(span.at(30000).angle - (-3.10 + 6.283185307179586)) < 1.0e-9);
  double steepestLag = 0.0, steepestAngle = 0.0;
  for (int n = 1; n <= 31000; ++n)
  {
    steepestLag = std::max(steepestLag, std::abs(span.at(n).lag - span.at(n - 1).lag));
    steepestAngle = std::max(steepestAngle, std::abs(span.at(n).angle - span.at(n - 1).angle));
  }
  // 30 samples over 29000: 0.16 % at the steepest; 0.14 rad: 0.05 Hz.
  CHECK(steepestLag < 0.002);
  CHECK(steepestAngle * 44100.0 / 6.283185307179586 < 0.1);
  // Handovers closer than a crossfade: the left one's throughout.
  const auto close = splicealign::acrossSpan(&left, &right, 1000, 1400, 512);
  CHECK(close.at(0).lag == 77.0 && close.at(1200).lag == 77.0 && close.at(5000).lag == 77.0);
  CHECK(close.at(5000).angle == 3.04);
}

int main()
{
  aRunHoldsItsHandoversAlignment();
  hilbertMatchesTheIdealOverTheVoice();
  hilbertIsLocal();
  fractionalShiftKeepsLevelAndTime();
  everyFractionIsFiniteAndExact();
  wholeShiftCopiesAndEndsHold();
  antiPhaseSpliceDoesNotDip();
  alignedRenderMatchesInPhaseRecordingUnchanged();
  lowVoiceRenderLateByAThirdOfAPeriodAligns();
  std::printf("SpliceAlignmentTests passed\n");
  return 0;
}
