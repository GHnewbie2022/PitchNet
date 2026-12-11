#pragma once

#include "../../JuceHeader.h"
#include "../../Models/Project.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

/**
 * Where a singer's voice stops having a pitch: the frequency from which the
 * recording is put back over an edited note (HighBandRestore.h) instead of
 * the vocoder's render.
 *
 * It was 10 kHz for every track, found on one singer (煙幕). The vocoder's
 * render of the noisy part of a voice is heard as a flutter of its own
 * ("麻感"; 少女レイ 3:56.3, 5-9.5 kHz envelope 0.50 recorded and 0.61-0.80
 * rendered, whatever the pitch moved by), and how far down that part
 * reaches depends on the singer: the same edit with the recording back from
 * 6 kHz was heard as the recording (the user, 2026-12-11: above 6 kHz that
 * voice is a texture with no pitch, rendered or recorded; a faint pitch at
 * 4 kHz, perhaps at 5). Put back, the highs are not moved with the edit, so
 * they may only start where nothing in them has a pitch to disagree.
 *
 * Measured as how alike one period of the voice is to the one before it, in
 * each 500 Hz band: over the voiced frames, the band's spectrum against the
 * spectrum one period earlier (|sum X conj(Y)| over the band, by the
 * geometric mean of their energies, summed over frames). Harmonics come
 * back in phase after a period (near 1); noise does not (0.3-0.45 through
 * this window). Lead vocals at their own sample rate, 6 to 9.5 kHz:
 *   少女レイ (REI)        0.46 0.40 0.45 0.40 0.38 0.39 0.36 0.39
 *   煙幕 (hiyori)         0.37 0.46 0.39 0.44 0.41 0.39 0.35 0.36
 *   always remember (Itsuki) 0.70 0.77 0.82 0.80 0.82 0.77 0.68 0.51
 *   error (Itsuki)        0.96 0.94 0.92 0.81 0.83 0.77 0.70 0.80
 * and REI at 4, 4.5, 5, 5.5 kHz: 0.67 0.60 0.46 0.51 - a faint pitch heard
 * at the first, none from 6 kHz.
 *
 * The crossover is the lowest of 6, 6.5 ... 10 kHz from which every band up
 * to 10 kHz is below kPitchless. Never under 6 kHz (the lowest the user has
 * heard to be safe), never over 10 kHz (what it was).
 */
namespace highscrossover
{
constexpr double kLowestHz = 6000.0;
constexpr double kHighestHz = 10000.0;
constexpr double kBandHz = 500.0;
constexpr double kPitchless = 0.6;
constexpr int kFftOrder = 11;
constexpr int kFftSize = 1 << kFftOrder;
constexpr int kMinFrames = 40;        // voiced frames a decision needs
constexpr double kQuietOfPeak = 0.01; // frames under this are not sung
constexpr double kVoicedAlike = 0.75; // low-band autocorrelation at the period

/** How alike a period is to the one before, per 500 Hz band from kLowestHz
 *  to kHighestHz (8 values); empty with fewer than kMinFrames voiced. */
inline std::vector<double> periodLikeness(const float *x, int samples, int sampleRate)
{
  const int bands = static_cast<int>(std::lround((kHighestHz - kLowestHz) / kBandHz));
  if (x == nullptr || sampleRate <= 0 || samples < 4 * kFftSize)
    return {};
  const int bins = kFftSize / 2 + 1;
  const double binHz = static_cast<double>(sampleRate) / kFftSize;
  std::vector<float> window(static_cast<size_t>(kFftSize));
  for (int i = 0; i < kFftSize; ++i)
    window[static_cast<size_t>(i)] = static_cast<float>(
        0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * i / kFftSize));
  float peak = 0.0f;
  for (int i = 0; i < samples; ++i)
    peak = std::max(peak, std::abs(x[i]));
  if (!(peak > 0.0f))
    return {};

  juce::dsp::FFT fft(kFftOrder);
  using Complex = juce::dsp::Complex<float>;
  std::vector<Complex> time(static_cast<size_t>(kFftSize)), now(time.size()), before(time.size()),
      power(time.size()), lags(time.size());
  const int shortest = std::max(2, static_cast<int>(sampleRate / 700.0));
  const int longest = std::min(kFftSize / 2 - 1, static_cast<int>(sampleRate / 90.0));
  const int lowBins = static_cast<int>(1500.0 / binHz);
  std::vector<double> alike(static_cast<size_t>(bands), 0.0), energy(alike.size(), 0.0);
  int voiced = 0;

  for (int start = longest + 8; start + kFftSize <= samples; start += kFftSize)
  {
    double square = 0.0;
    for (int i = 0; i < kFftSize; ++i)
    {
      const float v = x[start + i];
      square += static_cast<double>(v) * v;
      time[static_cast<size_t>(i)] = {v * window[static_cast<size_t>(i)], 0.0f};
    }
    if (std::sqrt(square / kFftSize) < kQuietOfPeak * peak)
      continue;
    fft.perform(time.data(), now.data(), false);
    // The period: the lag at which the voice below 1.5 kHz is most like itself.
    for (int k = 0; k < kFftSize; ++k)
    {
      const int bin = std::min(k, kFftSize - k);
      power[static_cast<size_t>(k)] = {bin < lowBins ? std::norm(now[static_cast<size_t>(k)]) : 0.0f, 0.0f};
    }
    fft.perform(power.data(), lags.data(), true);
    int period = shortest;
    for (int lag = shortest + 1; lag < longest; ++lag)
      if (lags[static_cast<size_t>(lag)].real() > lags[static_cast<size_t>(period)].real())
        period = lag;
    const float whole = lags[0].real();
    if (!(whole > 0.0f) || lags[static_cast<size_t>(period)].real() < kVoicedAlike * whole)
      continue;
    // Twice the period is as alike as the period: take the shorter.
    if (period / 2 >= shortest &&
        lags[static_cast<size_t>(period / 2)].real() > 0.9f * lags[static_cast<size_t>(period)].real())
      period /= 2;
    for (int i = 0; i < kFftSize; ++i)
      time[static_cast<size_t>(i)] = {x[start - period + i] * window[static_cast<size_t>(i)], 0.0f};
    fft.perform(time.data(), before.data(), false);
    for (int b = 0; b < bands; ++b)
    {
      const int from = static_cast<int>(std::ceil((kLowestHz + b * kBandHz) / binHz));
      const int to = std::min(bins, static_cast<int>(std::ceil((kLowestHz + (b + 1) * kBandHz) / binHz)));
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
      alike[static_cast<size_t>(b)] += std::abs(sum);
      energy[static_cast<size_t>(b)] += std::sqrt(a * c);
    }
    ++voiced;
  }
  if (voiced < kMinFrames)
    return {};
  for (size_t b = 0; b < alike.size(); ++b)
    alike[b] = energy[b] > 0.0 ? alike[b] / energy[b] : 0.0;
  return alike;
}

/** The crossover those bands give: the lowest from which every band is
 *  pitchless; kHighestHz when the top one is not, or there are none. */
inline double fromLikeness(const std::vector<double> &alike)
{
  if (alike.empty())
    return kHighestHz;
  int lowest = static_cast<int>(alike.size());
  while (lowest > 0 && alike[static_cast<size_t>(lowest - 1)] < kPitchless)
    --lowest;
  return kLowestHz + lowest * kBandHz;
}

/** The crossover for a recording (mono, any sample rate above 20 kHz). */
inline double detect(const float *x, int samples, int sampleRate)
{
  return fromLikeness(periodLikeness(x, samples, sampleRate));
}

/** Looks for the track's crossover once, when it has a recording, and keeps
 *  it with the project (the menu that names it and the render both ask). */
inline void ensureFound(Project &project)
{
  const auto &audio = project.getAudioData();
  if (project.getHighsCrossoverFound() > 0.0 || audio.originalWaveform.getNumSamples() <= 0)
    return;
  project.setHighsCrossoverFound(detect(audio.originalWaveform.getReadPointer(0),
                                        audio.originalWaveform.getNumSamples(), audio.sampleRate));
}
} // namespace highscrossover
