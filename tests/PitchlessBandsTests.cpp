// Where the recording is put back from, moment by moment (PitchlessBands.h):
// the track's crossover comes down while the voice under it has no pitch.
#include "TestAssert.h"

#include "../Source/Audio/Synthesis/HighBandRestore.h"
#include "../Source/Audio/Synthesis/PitchlessBands.h"

#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr int kRate = 44100;
constexpr double kTrack = 6000.0;

// White noise with nothing below `fromHz` (a sinc low-pass taken out).
std::vector<double> noiseFrom(double fromHz, int n, double level, unsigned seed)
{
  std::mt19937 random(seed);
  std::normal_distribution<double> normal(0.0, level);
  std::vector<double> white(static_cast<size_t>(n)), out(static_cast<size_t>(n), 0.0);
  for (auto &v : white)
    v = normal(random);
  if (fromHz <= 0.0)
    return white;
  const int half = 128;
  std::vector<double> kernel(static_cast<size_t>(2 * half + 1));
  const double fc = fromHz / kRate;
  for (int k = -half; k <= half; ++k)
  {
    const double sinc = k == 0 ? 2 * fc : std::sin(2 * kPi * fc * k) / (kPi * k);
    kernel[static_cast<size_t>(k + half)] = sinc * (0.5 + 0.5 * std::cos(kPi * k / half));
  }
  for (int i = half; i < n - half; ++i)
  {
    double low = 0.0;
    for (int k = -half; k <= half; ++k)
      low += kernel[static_cast<size_t>(k + half)] * white[static_cast<size_t>(i - k)];
    out[static_cast<size_t>(i)] = white[static_cast<size_t>(i)] - low;
  }
  return out;
}

// A 220 Hz voice: harmonics up to `topHz(seconds)` at each moment, breath
// noise over everything from 700 Hz.
template <typename Top>
std::vector<float> voice(double seconds, Top &&topHz, bool breath = true)
{
  const int n = static_cast<int>(seconds * kRate);
  auto x = breath ? noiseFrom(700.0, n, 0.004, 11) : std::vector<double>(static_cast<size_t>(n), 0.0);
  const double hz = 220.0;
  for (int h = 1; h * hz < 7000.0; ++h)
    for (int i = 0; i < n; ++i)
    {
      // Each harmonic fades over 20 ms as the top passes it.
      const double gain = std::clamp((topHz(static_cast<double>(i) / kRate) - h * hz) / 50.0, 0.0, 1.0);
      if (gain > 0.0)
        x[static_cast<size_t>(i)] += gain * 0.01 * std::cos(2 * kPi * hz * h * i / kRate + 1.3 * h * h);
    }
  return std::vector<float>(x.begin(), x.end());
}

double at(const std::vector<float> &crossovers, double seconds)
{
  return pitchless::at(crossovers, static_cast<int>(seconds * kRate), kTrack);
}

// Sung out, harmonics to the track's crossover: nothing comes down, from the
// first frame on.
void aVoiceSungOutKeepsTheTracksCrossover()
{
  const auto x = voice(1.0, [](double) { return 7000.0; });
  const auto crossovers = pitchless::crossovers(x, kRate, kTrack);
  CHECK(!crossovers.empty());
  for (double t = 0.0; t < 0.95; t += 0.01)
    CHECK(at(crossovers, t) == kTrack);
}

// A note dying away: from 0.5 s its harmonics above the second are gone and
// the breath goes on. The crossover comes down to 500 Hz there, and is the
// track's while the note is sung out.
void aVoiceDyingAwayBringsItDown()
{
  const auto x = voice(1.0, [](double t) { return t < 0.5 ? 7000.0 : 500.0; });
  const auto crossovers = pitchless::crossovers(x, kRate, kTrack);
  for (double t = 0.05; t < 0.40; t += 0.01)
    CHECK(at(crossovers, t) == kTrack);
  for (double t = 0.60; t < 0.95; t += 0.01)
    CHECK(at(crossovers, t) == 500.0 + highband::kHalfWidthHz); // the transition above the band's edge
  // In between it only falls.
  double before = kTrack;
  for (double t = 0.40; t < 0.60; t += 0.005)
  {
    CHECK(at(crossovers, t) <= before);
    before = at(crossovers, t);
  }
}

// Harmonics to 3 kHz, breath above: down to where the pitch ends, no lower.
void downToWhereThePitchEnds()
{
  const auto x = voice(1.0, [](double) { return 3000.0; });
  const auto crossovers = pitchless::crossovers(x, kRate, kTrack);
  for (double t = 0.05; t < 0.95; t += 0.01)
    CHECK(at(crossovers, t) >= 3000.0 && at(crossovers, t) <= 3500.0 + highband::kHalfWidthHz);
}

// A band of noise under a band with a pitch does not count: harmonics up to
// 1 kHz and again from 4 to 5 kHz, breath between. The crossover stays above
// the upper harmonics.
void neverUnderABandWithAPitch()
{
  const int n = kRate;
  auto x = noiseFrom(700.0, n, 0.004, 5);
  for (int h = 1; h * 220.0 < 6000.0; ++h)
    if (h * 220.0 < 1000.0 || (h * 220.0 > 4000.0 && h * 220.0 < 5000.0))
      for (int i = 0; i < n; ++i)
        x[static_cast<size_t>(i)] += 0.01 * std::cos(2 * kPi * 220.0 * h * i / kRate + 1.3 * h * h);
  const auto crossovers = pitchless::crossovers(std::vector<float>(x.begin(), x.end()), kRate, kTrack);
  for (double t = 0.05; t < 0.95; t += 0.01)
    CHECK(at(crossovers, t) >= 5000.0);
}

// Noise alone, and silence: not a voice dying away. The track's crossover.
void noVoiceNoChange()
{
  const auto noise = noiseFrom(0.0, kRate, 0.01, 3);
  const auto a = pitchless::crossovers(std::vector<float>(noise.begin(), noise.end()), kRate, kTrack);
  const auto b = pitchless::crossovers(std::vector<float>(static_cast<size_t>(kRate), 0.0f), kRate, kTrack);
  CHECK(!a.empty() && !b.empty());
  for (const float v : a)
    CHECK(v == kTrack);
  for (const float v : b)
    CHECK(v == kTrack);
}

// The hum under a silence is like itself at every short lag: not a pitch.
void aHumIsNotAVoice()
{
  const int n = kRate;
  auto x = noiseFrom(0.0, n, 0.0005, 9);
  for (int i = 0; i < n; ++i)
    x[static_cast<size_t>(i)] += 0.01 * std::sin(2 * kPi * 30.0 * i / kRate);
  const auto crossovers = pitchless::crossovers(std::vector<float>(x.begin(), x.end()), kRate, kTrack);
  for (const float v : crossovers)
    CHECK(v == kTrack);
}

// Put back frame by frame: a render with a 3 kHz tone throughout over a
// recording that has none keeps it while the crossover is the track's and
// loses it where the crossover is down at 1 kHz; a 300 Hz tone under both
// stays the render's.
void theRecordingFromEachMomentsCrossover()
{
  const int n = kRate;
  std::vector<float> render(static_cast<size_t>(n)), recording(static_cast<size_t>(n), 0.0f),
      weight(static_cast<size_t>(n), 1.0f);
  for (int i = 0; i < n; ++i)
    render[static_cast<size_t>(i)] = static_cast<float>(0.1 * std::sin(2 * kPi * 3000.0 * i / kRate) +
                                                         0.1 * std::sin(2 * kPi * 300.0 * i / kRate));
  auto out = render;
  CHECK(highband::restoreFrom(out, recording, weight, kRate, nullptr,
                              [&](int centre) { return centre < n / 2 ? kTrack : 1000.0; }));
  const auto tone = [&](const std::vector<float> &x, double hz, int from, int to) {
    double re = 0.0, im = 0.0;
    for (int i = from; i < to; ++i)
    {
      re += x[static_cast<size_t>(i)] * std::cos(2 * kPi * hz * i / kRate);
      im += x[static_cast<size_t>(i)] * std::sin(2 * kPi * hz * i / kRate);
    }
    return 2.0 * std::sqrt(re * re + im * im) / (to - from);
  };
  CHECK(tone(out, 3000.0, n / 10, 4 * n / 10) > 0.099);
  CHECK(tone(out, 3000.0, 6 * n / 10, 9 * n / 10) < 0.001);
  CHECK(tone(out, 300.0, n / 10, 4 * n / 10) > 0.099);
  CHECK(tone(out, 300.0, 6 * n / 10, 9 * n / 10) > 0.099);

  // One crossover throughout is what restore() does.
  auto fixed = render, same = render;
  CHECK(highband::restore(fixed, recording, weight, kRate, nullptr, 2000.0));
  CHECK(highband::restoreFrom(same, recording, weight, kRate, nullptr, [](int) { return 2000.0; }));
  CHECK(fixed == same);
}
} // namespace

int main()
{
  aVoiceSungOutKeepsTheTracksCrossover();
  aVoiceDyingAwayBringsItDown();
  downToWhereThePitchEnds();
  neverUnderABandWithAPitch();
  noVoiceNoChange();
  aHumIsNotAVoice();
  theRecordingFromEachMomentsCrossover();
  std::printf("PitchlessBandsTests passed\n");
  return 0;
}
