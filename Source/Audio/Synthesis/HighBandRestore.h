#pragma once

#include "../../JuceHeader.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>
#include <vector>

/**
 * Spec Q12, the third way to render an edited note ("vocoder + recorded
 * highs"): the vocoder's render below 10 kHz, the recording above it.
 *
 * The vocoder turns the harmonics above about 10 kHz that follow the glottal
 * cycle into noise, and a voice with that fine rasp in it ("麻感") comes out
 * loose and electronic (煙幕 02:48.124: the coherent part of 10.5-15 kHz
 * down 10.2 dB). Put back from the recording, unshifted, the texture is
 * there again and the pitch edit is not heard to disagree with it up to 3
 * semitones (listening tests 2026-11-21 and 22, also on stretched notes,
 * where the recording is the one the warp layer laid out).
 *
 * The split is a complementary STFT mask (Hann analysis and synthesis, hop
 * a quarter of the window), as in the listening tests' bandmix.py: with a
 * weight of 1 the result is the render below the crossover and the
 * recording above it, and the two always sum back.
 */
namespace highband
{
constexpr double kCrossoverHz = 10000.0;
constexpr double kHalfWidthHz = 100.0; // raised-cosine transition, each side
constexpr int kFftOrder = 11;
constexpr int kFftSize = 1 << kFftOrder;
constexpr int kHop = kFftSize / 4;

/**
 * How much of the recording's highs each sample of a span takes: 1 over the
 * given frame ranges, faded in and out over `rampSamples` centred on their
 * edges. Ranges that touch or overlap are joined first: faded one by one,
 * two notes back to back each came down to 0.5 where they meet, and every
 * such join had the vocoder's highs at half for 10 ms (煙幕 v17 copy: 95% of
 * what did not cancel against the recording above 10.2 kHz, outside the
 * notes set to R3, lay within 5 ms of a join, at -16 to -21 dB; 2026-12-07).
 * Frame f of the ranges starts at sample (f - startFrame) * hop.
 */
inline std::vector<float> share(std::vector<std::pair<int, int>> ranges, int startFrame,
                                int samples, int hop, int rampSamples)
{
  std::vector<float> weight(static_cast<size_t>(std::max(0, samples)), 0.0f);
  if (ranges.empty() || samples <= 0 || hop <= 0)
    return weight;
  std::sort(ranges.begin(), ranges.end());
  std::vector<std::pair<int, int>> joined;
  for (const auto &range : ranges)
  {
    if (range.second <= range.first)
      continue;
    if (!joined.empty() && range.first <= joined.back().second)
      joined.back().second = std::max(joined.back().second, range.second);
    else
      joined.push_back(range);
  }
  const int ramp = std::max(1, rampSamples);
  for (const auto &[from, to] : joined)
  {
    const int first = (from - startFrame) * hop;
    const int last = (to - startFrame) * hop;
    for (int i = std::max(0, first - ramp / 2); i < std::min(samples, last + ramp / 2); ++i)
    {
      const float in = static_cast<float>(i - (first - ramp / 2)) / ramp;
      const float out = static_cast<float>((last + ramp / 2) - i) / ramp;
      weight[static_cast<size_t>(i)] = std::max(weight[static_cast<size_t>(i)],
                                                std::clamp(std::min(in, out), 0.0f, 1.0f));
    }
  }
  return weight;
}

/**
 * The complement of share(): 1 everywhere except over the given ranges,
 * faded out and back in over `rampSamples` centred on their edges.
 */
inline std::vector<float> outside(std::vector<std::pair<int, int>> ranges, int startFrame,
                                  int samples, int hop, int rampSamples)
{
  auto weight = share(std::move(ranges), startFrame, samples, hop, rampSamples);
  for (auto &w : weight)
    w = 1.0f - w;
  return weight;
}

/**
 * `render` takes the recording's band above the crossover where `weight` is
 * 1 (in between, that share of it): render += weight * highpass(recording -
 * render). All three are per sample and cover the same span. False if
 * cancelled. The crossover is asked for frame by frame, by the sample the
 * frame is centred on: it comes down while the voice under the track's own
 * has no pitch (PitchlessBands.h).
 */
template <typename CrossoverAt>
inline bool restoreFrom(std::vector<float> &render, const std::vector<float> &recording,
                        const std::vector<float> &weight, int sampleRate,
                        const std::atomic<bool> *cancel, CrossoverAt &&crossoverAt,
                        double halfWidthHz = kHalfWidthHz)
{
  const int length = static_cast<int>(
      std::min({render.size(), recording.size(), weight.size()}));
  if (length <= 0 || sampleRate <= 0)
    return true;
  int first = -1, last = -1;
  for (int i = 0; i < length; ++i)
    if (weight[static_cast<size_t>(i)] > 0.0f)
    {
      if (first < 0)
        first = i;
      last = i;
    }
  if (first < 0)
    return true;

  std::vector<float> window(static_cast<size_t>(kFftSize));
  for (int i = 0; i < kFftSize; ++i)
    window[static_cast<size_t>(i)] = static_cast<float>(
        0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * i / kFftSize));
  // The share of each bin that comes from the recording, for the crossover
  // of the frame at hand (centred on the sample asked about).
  std::vector<float> high(static_cast<size_t>(kFftSize), 0.0f);
  double highFor = -1.0;
  const auto setHigh = [&](double crossoverHz) {
    if (crossoverHz == highFor)
      return;
    highFor = crossoverHz;
    for (int k = 0; k < kFftSize; ++k)
    {
      const double hz = static_cast<double>(std::min(k, kFftSize - k)) * sampleRate / kFftSize;
      const double x = std::clamp((hz - (crossoverHz - halfWidthHz)) / (2.0 * halfWidthHz),
                                  0.0, 1.0);
      const double s = std::sin(x * juce::MathConstants<double>::halfPi);
      high[static_cast<size_t>(k)] = static_cast<float>(s * s);
    }
  };

  // Whole frames from a window before the first weighted sample to a window
  // past the last, so every weighted sample is covered by four frames.
  const int from = first - kFftSize;
  const int to = last + kFftSize;
  const int span = to - from;
  std::vector<float> sum(static_cast<size_t>(span + kFftSize), 0.0f);
  std::vector<float> norm(sum.size(), 0.0f);
  juce::dsp::FFT fft(kFftOrder);
  std::vector<juce::dsp::Complex<float>> time(static_cast<size_t>(kFftSize)),
      spectrum(static_cast<size_t>(kFftSize));
  for (int start = 0; start < span; start += kHop)
  {
    if (cancel != nullptr && cancel->load())
      return false;
    for (int i = 0; i < kFftSize; ++i)
    {
      const int n = from + start + i;
      const float difference =
          n >= 0 && n < length ? recording[static_cast<size_t>(n)] - render[static_cast<size_t>(n)]
                               : 0.0f;
      time[static_cast<size_t>(i)] = {difference * window[static_cast<size_t>(i)], 0.0f};
    }
    fft.perform(time.data(), spectrum.data(), false);
    setHigh(crossoverAt(from + start + kFftSize / 2));
    for (int k = 0; k < kFftSize; ++k)
      spectrum[static_cast<size_t>(k)] *= high[static_cast<size_t>(k)];
    fft.perform(spectrum.data(), time.data(), true);
    for (int i = 0; i < kFftSize; ++i)
    {
      const auto at = static_cast<size_t>(start + i);
      sum[at] += time[static_cast<size_t>(i)].real() * window[static_cast<size_t>(i)];
      norm[at] += window[static_cast<size_t>(i)] * window[static_cast<size_t>(i)];
    }
  }
  for (int i = first; i <= last; ++i)
  {
    const float w = weight[static_cast<size_t>(i)];
    if (w <= 0.0f)
      continue;
    const auto at = static_cast<size_t>(i - from);
    render[static_cast<size_t>(i)] += w * sum[at] / std::max(norm[at], 1.0e-9f);
  }
  return true;
}

/** restoreFrom() with one crossover for the whole span. */
inline bool restore(std::vector<float> &render, const std::vector<float> &recording,
                    const std::vector<float> &weight, int sampleRate,
                    const std::atomic<bool> *cancel = nullptr,
                    double crossoverHz = kCrossoverHz, double halfWidthHz = kHalfWidthHz)
{
  return restoreFrom(render, recording, weight, sampleRate, cancel,
                     [crossoverHz](int) { return crossoverHz; }, halfWidthHz);
}
} // namespace highband
