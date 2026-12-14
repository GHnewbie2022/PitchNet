#pragma once

#include "../../JuceHeader.h"
#include "HighBandRestore.h"
#include "HighsCrossover.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <vector>

/**
 * How far down a voice has no pitch, moment by moment: where the recording
 * is put back from over an edited note (HighBandRestore.h) comes down from
 * the track's crossover (HighsCrossover.h) for as long as the bands under it
 * are noise.
 *
 * The track's crossover is one frequency for the whole song: where the
 * singer's voice stops having a pitch when it is sung out. A note dying
 * away loses its harmonics from the top down while its breath goes on; in
 * its last 120 ms a voice can be its fundamental and nothing else that has a
 * pitch. The vocoder is told the frame is voiced and renders the breath
 * there as harmonics (煙幕 1.40x lowered 0.1, 4:48.724, an "a" falling
 * away: harmonics 2 to 6 ran on for 120 ms after the recording's had gone;
 * the user: "電感（或說是麻感）", and not in the map; with all above 400 Hz
 * from the map there, "沒有麻感了", 2026-12-14). Band by band the level was
 * the recording's within 2 dB, so nothing that compares levels saw it. It is
 * what the track's crossover is for - "the vocoder's render of the noisy
 * part of a voice is heard as a flutter of its own" - at a moment when the
 * noisy part reaches lower. What has no pitch has nothing for the edit to
 * move: the recording there is the answer.
 *
 * Measured the way the track's crossover is, a frame at a time: each 500 Hz
 * band of the played audio against itself one period earlier (|sum X
 * conj(Y)| by the geometric mean of the energies). A frame's crossover is
 * the lowest band edge from which every band up to the track's is below
 * highscrossover::kPitchless, on the likeness averaged over the voiced
 * frames within kSmoothFrames of it (one frame alone has a band at 0.6 by
 * chance often enough to send the crossover up and down 1.5 kHz in one frame
 * in ten; averaged, that note's tail reads 4000, 2000, 1500, 500 Hz without
 * a step back). A frame without a pitch below 1.5 kHz keeps the track's
 * crossover: it is not a voice dying away, and what plays there is settled
 * elsewhere (BurstKeep.h, the handovers). A pitch is a lag the low band is
 * most like itself at and more than at the lags next to it: the hum under a
 * silence is like itself at every short lag, more the shorter, and read as a
 * voice at 696 Hz for 37 s of 少女レイ.
 *
 * Brought down, the crossover's transition (highband::kHalfWidthHz each
 * side) lies wholly in the lowest band without a pitch: centred on the
 * band's edge it took half of a harmonic just under the edge from the
 * recording, at the pitch it was sung at, and the fundamental's phase
 * stepped (晚餐歌 1.40x 0:18.186, a second harmonic at 462 Hz under a
 * crossover of 500).
 */
namespace pitchless
{
constexpr int kFftOrder = highscrossover::kFftOrder;
constexpr int kFftSize = 1 << kFftOrder;
constexpr int kHop = kFftSize / 4;
constexpr double kBandHz = highscrossover::kBandHz;
constexpr int kSmoothFrames = 2;

/**
 * The crossover of each frame of `x`, frame i centred on sample i * kHop:
 * `trackHz` where the frame has no pitch (or is silent), else the lowest
 * band edge from which all is noise up to `trackHz`, plus the transition's
 * half width. Empty if cancelled.
 */
inline std::vector<float> crossovers(const std::vector<float> &x, int sampleRate, double trackHz,
                                     const std::atomic<bool> *cancel = nullptr)
{
  const int samples = static_cast<int>(x.size());
  const int frames = samples / kHop + 1;
  std::vector<float> out(static_cast<size_t>(frames), static_cast<float>(trackHz));
  if (sampleRate <= 0 || samples < kFftSize || trackHz <= 0.0)
    return out;
  const int bands = static_cast<int>(std::ceil(trackHz / kBandHz - 1.0e-9));
  const int bins = kFftSize / 2 + 1;
  const double binHz = static_cast<double>(sampleRate) / kFftSize;
  std::vector<float> window(static_cast<size_t>(kFftSize));
  for (int i = 0; i < kFftSize; ++i)
    window[static_cast<size_t>(i)] = static_cast<float>(
        0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * i / kFftSize));

  juce::dsp::FFT fft(kFftOrder);
  using Complex = juce::dsp::Complex<float>;
  std::vector<Complex> time(static_cast<size_t>(kFftSize)), now(time.size()), before(time.size()),
      power(time.size()), lags(time.size());
  const int shortest = std::max(2, static_cast<int>(sampleRate / 700.0));
  const int longest = std::min(kFftSize / 2 - 1, static_cast<int>(sampleRate / 90.0));
  const int lowBins = static_cast<int>(1500.0 / binHz);
  // Per frame: how alike each band is to itself a period away; empty = no pitch.
  std::vector<std::vector<float>> alike(static_cast<size_t>(frames));
  const auto at = [&](int n) { return n >= 0 && n < samples ? x[static_cast<size_t>(n)] : 0.0f; };

  for (int frame = 0; frame < frames; ++frame)
  {
    if (cancel != nullptr && cancel->load())
      return {};
    const int start = frame * kHop - kFftSize / 2;
    double square = 0.0;
    for (int i = 0; i < kFftSize; ++i)
    {
      const float v = at(start + i);
      square += static_cast<double>(v) * v;
      time[static_cast<size_t>(i)] = {v * window[static_cast<size_t>(i)], 0.0f};
    }
    if (!(square > 0.0))
      continue;
    fft.perform(time.data(), now.data(), false);
    for (int k = 0; k < kFftSize; ++k)
    {
      const int bin = std::min(k, kFftSize - k);
      power[static_cast<size_t>(k)] = {bin < lowBins ? std::norm(now[static_cast<size_t>(k)]) : 0.0f, 0.0f};
    }
    fft.perform(power.data(), lags.data(), true);
    int period = shortest + 1;
    for (int lag = shortest + 2; lag < longest; ++lag)
      if (lags[static_cast<size_t>(lag)].real() > lags[static_cast<size_t>(period)].real())
        period = lag;
    const float whole = lags[0].real();
    if (!(whole > 0.0f) ||
        lags[static_cast<size_t>(period)].real() < static_cast<float>(highscrossover::kVoicedAlike) * whole)
      continue;
    if (!(lags[static_cast<size_t>(period)].real() > lags[static_cast<size_t>(period - 1)].real() &&
          lags[static_cast<size_t>(period)].real() >= lags[static_cast<size_t>(period + 1)].real()))
      continue;
    if (period / 2 >= shortest &&
        lags[static_cast<size_t>(period / 2)].real() > 0.9f * lags[static_cast<size_t>(period)].real())
      period /= 2;
    const int other = start - period; // past either end of the span reads as silence
    for (int i = 0; i < kFftSize; ++i)
      time[static_cast<size_t>(i)] = {at(other + i) * window[static_cast<size_t>(i)], 0.0f};
    fft.perform(time.data(), before.data(), false);
    auto &row = alike[static_cast<size_t>(frame)];
    row.assign(static_cast<size_t>(bands), 0.0f);
    for (int b = 0; b < bands; ++b)
    {
      const int from = std::max(1, static_cast<int>(std::ceil(b * kBandHz / binHz)));
      const int to = std::min(bins, static_cast<int>(std::ceil((b + 1) * kBandHz / binHz)));
      std::complex<double> sum = 0.0;
      double a = 0.0, c = 0.0;
      for (int k = from; k < to; ++k)
      {
        const std::complex<double> p(now[static_cast<size_t>(k)].real(), now[static_cast<size_t>(k)].imag());
        const std::complex<double> q(before[static_cast<size_t>(k)].real(), before[static_cast<size_t>(k)].imag());
        sum += p * std::conj(q);
        a += std::norm(p);
        c += std::norm(q);
      }
      row[static_cast<size_t>(b)] = a * c > 0.0 ? static_cast<float>(std::abs(sum) / std::sqrt(a * c)) : 0.0f;
    }
  }

  std::vector<double> mean(static_cast<size_t>(bands));
  for (int frame = 0; frame < frames; ++frame)
  {
    if (alike[static_cast<size_t>(frame)].empty())
      continue;
    std::fill(mean.begin(), mean.end(), 0.0);
    int count = 0;
    for (int f = std::max(0, frame - kSmoothFrames); f <= std::min(frames - 1, frame + kSmoothFrames); ++f)
    {
      const auto &row = alike[static_cast<size_t>(f)];
      if (row.empty())
        continue;
      for (int b = 0; b < bands; ++b)
        mean[static_cast<size_t>(b)] += row[static_cast<size_t>(b)];
      ++count;
    }
    int lowest = bands;
    while (lowest > 0 && mean[static_cast<size_t>(lowest - 1)] / count < highscrossover::kPitchless)
      --lowest;
    if (lowest * kBandHz < trackHz)
      out[static_cast<size_t>(frame)] =
          static_cast<float>(std::min(trackHz, lowest * kBandHz + highband::kHalfWidthHz));
  }
  return out;
}

/** The crossover at a sample: its nearest frame's. */
inline double at(const std::vector<float> &crossovers, int sample, double trackHz)
{
  if (crossovers.empty())
    return trackHz;
  const int frame = std::clamp((sample + kHop / 2) / kHop, 0, static_cast<int>(crossovers.size()) - 1);
  return crossovers[static_cast<size_t>(frame)];
}
} // namespace pitchless
