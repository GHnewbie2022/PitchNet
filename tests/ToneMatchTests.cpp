// Tone matching ("丙", ToneMatch.h, docs/spec/vocoder-tone.md section 5).
#include "TestAssert.h"

#include "../Source/Audio/Synthesis/ToneMatch.h"

#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <functional>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr int kRate = 44100;
constexpr int kHop = 512;
constexpr int kSamples = kRate;

// A harmonic voice at f0 whose harmonic k has level envelopeDb(k f0).
std::vector<float> voice(double f0, const std::function<double(double)> &envelopeDb)
{
  std::vector<float> x(static_cast<size_t>(kSamples), 0.0f);
  for (int k = 1; k * f0 < 16000.0; ++k)
  {
    const double a = 0.05 * std::pow(10.0, envelopeDb(k * f0) / 20.0);
    const double phase = 0.7 * k * k;
    for (int i = 0; i < kSamples; ++i)
      x[static_cast<size_t>(i)] += static_cast<float>(a * std::sin(2 * kPi * k * f0 * i / kRate + phase));
  }
  return x;
}

double levelDb(const std::vector<float> &x, double hz)
{
  const int from = kSamples / 4, to = kSamples * 3 / 4;
  double re = 0.0, im = 0.0, weight = 0.0;
  for (int i = from; i < to; ++i)
  {
    const double w = 0.5 - 0.5 * std::cos(2 * kPi * (i - from) / (to - from));
    weight += w;
    re += w * x[static_cast<size_t>(i)] * std::cos(2 * kPi * hz * i / kRate);
    im += w * x[static_cast<size_t>(i)] * std::sin(2 * kPi * hz * i / kRate);
  }
  return 20.0 * std::log10(2.0 * std::sqrt(re * re + im * im) / weight / 0.05);
}

std::vector<float> perFrame(double hz)
{
  return std::vector<float>(static_cast<size_t>(kSamples / kHop + 1), static_cast<float>(hz));
}

double recordedEnvelope(double hz) { return -6.0 * std::log2(hz / 300.0); }

// A render shifted down (280 Hz against 300) and darker above 1 kHz (up to
// 2.5 dB at 6 kHz) comes back to the recording's envelope at its own
// harmonics; above 10 kHz it is left alone.
void bringsTheEnvelopeBack()
{
  const auto darker = [](double hz) {
    return recordedEnvelope(hz) - 2.5 * std::clamp((hz - 1000.0) / 5000.0, 0.0, 1.0);
  };
  const auto recording = voice(300.0, recordedEnvelope);
  const auto render = voice(280.0, darker);
  auto out = render;
  CHECK(tonematch::match(out, recording, std::vector<float>(kSamples, 1.0f), perFrame(280.0),
                         perFrame(300.0), kHop, kRate));
  double worst = 0.0, worstBefore = 0.0;
  for (int k = 2; k * 280.0 < 9000.0; ++k)
  {
    const double hz = k * 280.0;
    worst = std::max(worst, std::abs(levelDb(out, hz) - recordedEnvelope(hz)));
    if (std::getenv("TM_DEBUG")) std::printf("    %.0f Hz %+.2f\n", hz, levelDb(out, hz) - recordedEnvelope(hz));
    worstBefore = std::max(worstBefore, std::abs(levelDb(render, hz) - recordedEnvelope(hz)));
  }
  const double high = levelDb(out, 38 * 280.0) - levelDb(render, 38 * 280.0); // 10.64 kHz
  std::printf("  harmonics 560 Hz - 9 kHz off the recording's envelope: before %.2f dB, "
              "after %.2f dB; 10.6 kHz moved %.3f dB\n",
              worstBefore, worst, high);
  CHECK(worstBefore > 2.3);
  CHECK(worst < 0.35); // 0.28 left: the parabola reads a Hann peak a little high
  CHECK(std::abs(high) < 0.05);
}

// Where the render is the recording, or the weight is 0, or there is no
// pitch, nothing moves at all.
void leavesTheRestAlone()
{
  const auto recording = voice(300.0, recordedEnvelope);
  auto same = recording;
  CHECK(tonematch::match(same, recording, std::vector<float>(kSamples, 1.0f), perFrame(300.0),
                         perFrame(300.0), kHop, kRate));
  CHECK(same == recording);

  const auto render = voice(280.0, [](double hz) { return recordedEnvelope(hz) - 3.0; });
  auto unweighted = render;
  CHECK(tonematch::match(unweighted, recording, std::vector<float>(kSamples, 0.0f),
                         perFrame(280.0), perFrame(300.0), kHop, kRate));
  CHECK(unweighted == render);

  auto unpitched = render;
  CHECK(tonematch::match(unpitched, recording, std::vector<float>(kSamples, 1.0f), perFrame(0.0),
                         perFrame(300.0), kHop, kRate));
  CHECK(unpitched == render);
}

// A render 10 dB down is raised by the limit, 6 dB, and no more.
void holdsToTheLimit()
{
  const auto recording = voice(300.0, recordedEnvelope);
  const auto render = voice(300.0, [](double hz) { return recordedEnvelope(hz) - 10.0; });
  auto out = render;
  CHECK(tonematch::match(out, recording, std::vector<float>(kSamples, 1.0f), perFrame(300.0),
                         perFrame(300.0), kHop, kRate));
  double low = 99.0, high = -99.0;
  for (int k = 1; k * 300.0 < 9000.0; ++k)
  {
    const double raised = levelDb(out, k * 300.0) - levelDb(render, k * 300.0);
    low = std::min(low, raised);
    high = std::max(high, raised);
  }
  std::printf("  raised by %.2f - %.2f dB\n", low, high);
  CHECK(low > 5.7);
  CHECK(high < 6.1);
}

// The envelope joins the peaks found near each k f0 in dB.
void joinsThePeaks()
{
  std::vector<float> power(static_cast<size_t>(tonematch::kBins), 1.0e-6f);
  const double binHz = static_cast<double>(kRate) / tonematch::kFftSize;
  const int first = static_cast<int>(std::lround(400.0 / binHz));
  const int second = static_cast<int>(std::lround(800.0 / binHz));
  power[static_cast<size_t>(first)] = 1.0f;     // 0 dB
  power[static_cast<size_t>(second)] = 0.01f;   // -20 dB
  power[static_cast<size_t>(second + 3)] = 0.5f; // -3 dB, inside the search window (0.3 f0 is 5.6 bins)
  std::vector<float> envelope;
  CHECK(tonematch::harmonicEnvelope(power.data(), 400.0, kRate, envelope));
  const int mid = (first + second) / 2;
  std::printf("  below the first %.2f dB, at the second %.2f dB\n", envelope[0],
              envelope[static_cast<size_t>(second + 3)]);
  CHECK(std::abs(envelope[0] - 0.0f) < 1.0e-4f);
  // The second harmonic's peak is the louder bin 3 above 800 Hz.
  CHECK(std::abs(envelope[static_cast<size_t>(second + 3)] - 10.0f * std::log10(0.5f)) < 1.0e-3f);
  CHECK(envelope[static_cast<size_t>(mid)] < 0.0f &&
        envelope[static_cast<size_t>(mid)] > 10.0f * std::log10(0.5f));
  CHECK(!tonematch::harmonicEnvelope(power.data(), 0.0, kRate, envelope));
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI juce;
  bringsTheEnvelopeBack();
  leavesTheRestAlone();
  holdsToTheLimit();
  joinsThePeaks();
  std::printf("ToneMatchTests passed\n");
  return 0;
}
