#pragma once

#include "../../JuceHeader.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <vector>

/**
 * Tone matching ("丙", docs/spec/vocoder-tone.md section 5): a rendered note
 * comes out darker than the recording (the vocoder itself, more so shifted
 * down), so each frame of the render is given the gain that brings its
 * spectral envelope back to the recording's at the same time.
 *
 * The envelope is the harmonic peaks joined in dB (harmonicEnvelope): the
 * render's at the target pitch, the recording's at its own. Band energies
 * would not do: a shifted harmonic crossing a band edge moves its energy to
 * the next band (a 659 Hz voice's third harmonic, either side of 2 kHz,
 * read as 11 dB in 2-4 kHz).
 *
 * Gain = recording's envelope - render's, smoothed over a fundamental on
 * each side, held to +-6 dB, faded to 0 from 9.5 to 10 kHz (above that the
 * recording is put back, HighBandRestore.h), then smoothed over +-30 ms
 * (triangular). Only the difference is added (X (G - 1), Hann analysis and
 * synthesis, hop a quarter of the window), so a frame given no gain, and a
 * frame where the render is the recording, are left exactly as they were.
 *
 * Matches the Python prototype (試聽工具/頻段平衡/tone_match.py, --limit 6
 * --smooth-ms 30): 煙幕 v17 copy, every band 250 Hz - 8 kHz within 0.15 dB
 * of the recording (2026-12-07).
 */
namespace tonematch
{
constexpr int kFftOrder = 11;
constexpr int kFftSize = 1 << kFftOrder;
constexpr int kBins = kFftSize / 2 + 1;
constexpr int kHop = kFftSize / 4;
constexpr double kLimitDb = 6.0;
constexpr double kSmoothSeconds = 0.030;
constexpr double kTopHz = 10000.0;
constexpr double kTopFadeHz = 100.0; // 9.9 - 10 kHz (the user, 2026-12-07; was 500)
constexpr double kFloorDb = -70.0;
constexpr double kPeakSearch = 0.3;  // of a fundamental, each side of k f0
constexpr double kFreqSmooth = 1.0;  // fundamentals, each side

/**
 * The harmonic peaks of one frame's power spectrum (kBins values) joined
 * in dB: at each k f0 the loudest bin within 0.3 f0, refined by a parabola
 * through it and its neighbours in dB (a harmonic between two bins reads up
 * to 1.4 dB low through a Hann window, and the render's and the recording's
 * harmonics fall differently: a 280 Hz render against a 300 Hz recording
 * was left up to 1.2 dB off), straight lines between, held flat below the
 * first and past the last. False (envelope untouched)
 * with no pitch or fewer than two peaks.
 */
inline bool harmonicEnvelope(const float *power, double f0, double sampleRate,
                             std::vector<float> &envelope)
{
  if (!(f0 > 0.0) || sampleRate <= 0.0)
    return false;
  const double binHz = sampleRate / kFftSize;
  std::vector<double> at;
  std::vector<float> db;
  const auto dbAt = [&](int j) { return 10.0 * std::log10(static_cast<double>(power[j]) + 1.0e-20); };
  for (int k = 1; k * f0 < sampleRate / 2.0; ++k)
  {
    const double centre = k * f0 / binHz;
    const int lo = std::max(0, static_cast<int>(std::floor(centre - kPeakSearch * f0 / binHz)));
    const int hi = std::min(kBins - 1, static_cast<int>(std::ceil(centre + kPeakSearch * f0 / binHz)));
    if (lo >= hi)
      break;
    int best = lo;
    for (int j = lo + 1; j <= hi; ++j)
      if (power[j] > power[best])
        best = j;
    double position = best, peak = dbAt(best);
    if (best > 0 && best < kBins - 1)
    {
      const double a = dbAt(best - 1), b = peak, c = dbAt(best + 1);
      const double curve = a - 2.0 * b + c;
      if (curve < 0.0)
      {
        const double offset = std::clamp(0.5 * (a - c) / curve, -0.5, 0.5);
        position += offset;
        peak = b - 0.25 * (a - c) * offset;
      }
    }
    at.push_back(position);
    db.push_back(static_cast<float>(peak));
  }
  if (at.size() < 2)
    return false;
  envelope.assign(static_cast<size_t>(kBins), 0.0f);
  size_t segment = 0;
  for (int j = 0; j < kBins; ++j)
  {
    if (j <= at.front())
    {
      envelope[static_cast<size_t>(j)] = db.front();
      continue;
    }
    if (j >= at.back())
    {
      envelope[static_cast<size_t>(j)] = db.back();
      continue;
    }
    while (segment + 1 < at.size() && at[segment + 1] < j)
      ++segment;
    // Peaks can repeat a bin (search windows overlap at a low f0): the
    // first of equal positions wins, as numpy.interp does.
    const double a = at[segment], b = at[segment + 1];
    const float t = b > a ? static_cast<float>((j - a) / (b - a)) : 1.0f;
    envelope[static_cast<size_t>(j)] = db[segment] + t * (db[segment + 1] - db[segment]);
  }
  return true;
}

/**
 * Brings `render` to the recording's tone where `weight` (per sample) is
 * above 0, in that share. renderHz and recordedHz are per analysis frame,
 * frame f centred on sample f * hop (hop of the pitch grid, kHop at
 * 44.1 kHz); 0 where there is no pitch. `limitDb` is the most gain either
 * way; `topHz` is where the gain ends (fading out over kTopFadeHz below
 * it): where the recording is put back from. False if cancelled.
 */
inline bool match(std::vector<float> &render, const std::vector<float> &recording,
                  const std::vector<float> &weight, const std::vector<float> &renderHz,
                  const std::vector<float> &recordedHz, int hop, int sampleRate,
                  const std::atomic<bool> *cancel = nullptr, double limitDb = kLimitDb,
                  double topHz = kTopHz)
{
  const int length = static_cast<int>(
      std::min({render.size(), recording.size(), weight.size()}));
  if (length <= 0 || sampleRate <= 0 || hop <= 0)
    return true;
  const int frames = static_cast<int>(std::min(renderHz.size(), recordedHz.size()));
  if (frames <= 0)
    return true;

  std::vector<float> window(static_cast<size_t>(kFftSize));
  for (int i = 0; i < kFftSize; ++i)
    window[static_cast<size_t>(i)] = static_cast<float>(
        0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * i / kFftSize));
  double windowEnergy = 0.0;
  for (const float w : window)
    windowEnergy += static_cast<double>(w) * w;
  const double binHz = static_cast<double>(sampleRate) / kFftSize;

  juce::dsp::FFT fft(kFftOrder);
  std::vector<juce::dsp::Complex<float>> timeX(static_cast<size_t>(kFftSize)),
      specX(static_cast<size_t>(kFftSize)), timeR(static_cast<size_t>(kFftSize)),
      specR(static_cast<size_t>(kFftSize));
  std::vector<float> powerX(static_cast<size_t>(kBins)), powerR(static_cast<size_t>(kBins));
  std::vector<float> envX, envR, raw(static_cast<size_t>(kBins)), padded;

  // Gain in dB per frame and bin; frames given none stay empty.
  std::vector<std::vector<float>> gainDb(static_cast<size_t>(frames));
  const auto frameStart = [&](int f) { return f * hop - kFftSize / 2; };

  for (int f = 0; f < frames; ++f)
  {
    if (cancel != nullptr && cancel->load())
      return false;
    const int centre = f * hop;
    if (centre < 0 || centre >= length || weight[static_cast<size_t>(centre)] <= 0.0f)
      continue;
    const double fx = renderHz[static_cast<size_t>(f)];
    const double fr = recordedHz[static_cast<size_t>(f)];
    if (!(fx > 0.0) || !(fr > 0.0))
      continue;
    const int start = frameStart(f);
    bool same = true;
    double energyX = 0.0, energyR = 0.0;
    for (int i = 0; i < kFftSize; ++i)
    {
      const int n = start + i;
      const float x = n >= 0 && n < length ? render[static_cast<size_t>(n)] : 0.0f;
      const float r = n >= 0 && n < length ? recording[static_cast<size_t>(n)] : 0.0f;
      same = same && x == r;
      const float w = window[static_cast<size_t>(i)];
      timeX[static_cast<size_t>(i)] = {x * w, 0.0f};
      timeR[static_cast<size_t>(i)] = {r * w, 0.0f};
      energyX += static_cast<double>(x * w) * (x * w);
      energyR += static_cast<double>(r * w) * (r * w);
    }
    if (same)
      continue;
    if (10.0 * std::log10(energyX / windowEnergy + 1.0e-30) < kFloorDb ||
        10.0 * std::log10(energyR / windowEnergy + 1.0e-30) < kFloorDb)
      continue;
    fft.perform(timeX.data(), specX.data(), false);
    fft.perform(timeR.data(), specR.data(), false);
    for (int k = 0; k < kBins; ++k)
    {
      powerX[static_cast<size_t>(k)] = std::norm(specX[static_cast<size_t>(k)]);
      powerR[static_cast<size_t>(k)] = std::norm(specR[static_cast<size_t>(k)]);
    }
    if (!harmonicEnvelope(powerX.data(), fx, sampleRate, envX) ||
        !harmonicEnvelope(powerR.data(), fr, sampleRate, envR))
      continue;
    for (int k = 0; k < kBins; ++k)
      raw[static_cast<size_t>(k)] = envR[static_cast<size_t>(k)] - envX[static_cast<size_t>(k)];
    // Moving average over +-half bins, the ends held.
    const int half = std::max(1, static_cast<int>(std::lround(kFreqSmooth * std::max(fx, fr) / binHz)));
    padded.assign(static_cast<size_t>(kBins + 2 * half), 0.0f);
    for (int k = 0; k < kBins + 2 * half; ++k)
      padded[static_cast<size_t>(k)] = raw[static_cast<size_t>(std::clamp(k - half, 0, kBins - 1))];
    auto &gain = gainDb[static_cast<size_t>(f)];
    gain.assign(static_cast<size_t>(kBins), 0.0f);
    double running = 0.0;
    for (int k = 0; k < 2 * half + 1; ++k)
      running += padded[static_cast<size_t>(k)];
    const float share = std::clamp(weight[static_cast<size_t>(centre)], 0.0f, 1.0f);
    for (int k = 0; k < kBins; ++k)
    {
      if (k > 0)
        running += padded[static_cast<size_t>(k + 2 * half)] - padded[static_cast<size_t>(k - 1)];
      const double hz = k * binHz;
      const double top = std::clamp((topHz - hz) / kTopFadeHz, 0.0, 1.0);
      const double g = std::clamp(running / (2 * half + 1), -limitDb, limitDb);
      gain[static_cast<size_t>(k)] = static_cast<float>(g * top * share);
    }
  }

  // Over time: a triangle of half-width 30 ms in frames (weights 1..h+1..1).
  const int halfFrames = static_cast<int>(std::lround(kSmoothSeconds * sampleRate / hop));
  std::vector<std::vector<float>> smoothed(static_cast<size_t>(frames));
  double kernelSum = 0.0;
  for (int d = -halfFrames; d <= halfFrames; ++d)
    kernelSum += halfFrames + 1 - std::abs(d);
  for (int f = 0; f < frames; ++f)
  {
    bool any = false;
    for (int d = -halfFrames; d <= halfFrames && !any; ++d)
      any = !gainDb[static_cast<size_t>(std::clamp(f + d, 0, frames - 1))].empty();
    if (!any)
      continue;
    auto &out = smoothed[static_cast<size_t>(f)];
    out.assign(static_cast<size_t>(kBins), 0.0f);
    for (int d = -halfFrames; d <= halfFrames; ++d)
    {
      const auto &g = gainDb[static_cast<size_t>(std::clamp(f + d, 0, frames - 1))];
      if (g.empty())
        continue;
      const float w = static_cast<float>((halfFrames + 1 - std::abs(d)) / kernelSum);
      for (int k = 0; k < kBins; ++k)
        out[static_cast<size_t>(k)] += w * g[static_cast<size_t>(k)];
    }
  }

  // Add X (G - 1) back, overlap-added with the window again. A Hann window
  // at a quarter hop sums its square to 1.5.
  std::vector<float> delta(static_cast<size_t>(length), 0.0f);
  bool changed = false;
  for (int f = 0; f < frames; ++f)
  {
    if (cancel != nullptr && cancel->load())
      return false;
    const auto &g = smoothed[static_cast<size_t>(f)];
    if (g.empty())
      continue;
    bool any = false;
    for (const float v : g)
      any = any || v != 0.0f;
    if (!any)
      continue;
    const int start = frameStart(f);
    for (int i = 0; i < kFftSize; ++i)
    {
      const int n = start + i;
      const float x = n >= 0 && n < length ? render[static_cast<size_t>(n)] : 0.0f;
      timeX[static_cast<size_t>(i)] = {x * window[static_cast<size_t>(i)], 0.0f};
    }
    fft.perform(timeX.data(), specX.data(), false);
    for (int k = 0; k < kFftSize; ++k)
    {
      const int bin = std::min(k, kFftSize - k);
      const float scale = std::pow(10.0f, g[static_cast<size_t>(bin)] / 20.0f) - 1.0f;
      specX[static_cast<size_t>(k)] *= scale;
    }
    fft.perform(specX.data(), timeX.data(), true);
    for (int i = 0; i < kFftSize; ++i)
    {
      const int n = start + i;
      if (n < 0 || n >= length)
        continue;
      delta[static_cast<size_t>(n)] +=
          timeX[static_cast<size_t>(i)].real() * window[static_cast<size_t>(i)] / 1.5f;
      changed = true;
    }
  }
  if (changed)
    for (int n = 0; n < length; ++n)
      render[static_cast<size_t>(n)] += delta[static_cast<size_t>(n)];
  return true;
}
} // namespace tonematch
