#pragma once

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <vector>

/**
 * Every partial of the render in phase with what it hands over to.
 *
 * Where the render meets another voice (a note rendered by another engine,
 * a burst kept from the recording, the sound already there at the edge of
 * what is rendered again), it is shifted and turned to agree with it
 * (HandoverCheck.h): one shift and one angle. Two numbers put two partials
 * in phase, and a voice has twenty: two engines do not hold the partials of
 * one voice in the same phases to each other, so the shift that agrees best
 * goes to whatever carries the most - the partials at the first formant -
 * and the rest meet as they fall. Through the crossfade each of those slides
 * from the phase of one to the phase of the other, and a slide of phase is a
 * change of pitch: 晚餐歌 1.40x at 35.26 s, the vocoder handing over to a
 * note rendered by Rubber Band in the middle of an "a" - agreement 0.67, the
 * handover passed - with the fundamental 59 degrees apart (the 2nd partial
 * 88, the 7th 145): three periods of the fundamental a semitone under the
 * curve, then back (the user, 2026-12-14: "a 中間抖了一下", and still there
 * once every other handover of that chorus was fixed).
 *
 * So what is left after the shift and the angle is taken up partial by
 * partial: at the handover each frequency of the render is turned by its own
 * angle to what it meets, and going back into the render that turn is let
 * go no faster than the alignment itself may glide (17 cents of that
 * frequency, 4 Hz) - a slide of 60 degrees of the fundamental over 80 ms
 * in place of 10. Weighed by how steadily the two hold that angle across the
 * handover, so noise against noise, which holds none, is left alone.
 */
namespace handoverpartials
{
constexpr double kPeriodsInWindow = 4.0; // partials told apart
constexpr int kLeastOrder = 9;
constexpr int kMostOrder = 12;
constexpr double kPi = 3.14159265358979323846;

/**
 * The partials of one sound: the two have one period. Across the window the
 * fundamentals of two periods `a` and `b` drift apart by kPeriodsInWindow
 * times their difference; a quarter of a turn is as far as an angle between
 * them means anything. The head of a vowel after a burst passes for a voice
 * on both sides with periods of 194 and 488 samples (晚餐歌 1.40x at
 * 1:55.71), and turned "partial by partial" its first periods came out
 * other than they were.
 */
inline bool onePeriod(double a, double b)
{
  return a > 0.0 && b > 0.0 && std::abs(a - b) * kPeriodsInWindow < 0.25 * 0.5 * (a + b);
}

struct Residual
{
  int order = 0;
  double period = 0.0;      // the voice's, samples
  std::vector<float> angle; // per bin up to half the window: what turns the render onto the other
  bool empty() const { return angle.empty(); }
};

inline int orderFor(double period)
{
  int order = kLeastOrder;
  while (order < kMostOrder && (1 << order) < kPeriodsInWindow * period)
    ++order;
  return order;
}

namespace detail
{
using Complex = juce::dsp::Complex<float>;

inline std::vector<float> window(int size)
{
  std::vector<float> w(static_cast<size_t>(size));
  for (int i = 0; i < size; ++i)
    w[static_cast<size_t>(i)] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * i / size));
  return w;
}

inline void frame(const juce::dsp::FFT &fft, const float *x, int length, int start,
                  const std::vector<float> &window, std::vector<Complex> &time, std::vector<Complex> &out,
                  const float *weight = nullptr)
{
  const int size = static_cast<int>(window.size());
  for (int i = 0; i < size; ++i)
  {
    const int n = start + i;
    const float w = n >= 0 && n < length ? window[static_cast<size_t>(i)] * (weight != nullptr ? weight[n] : 1.0f) : 0.0f;
    time[static_cast<size_t>(i)] = {w != 0.0f ? x[n] * w : 0.0f, 0.0f};
  }
  fft.perform(time.data(), out.data(), false);
}
} // namespace detail

/**
 * What is left between the two across [from, to), the render as it is heard
 * (already shifted and turned). Each bin's angle is that of the two summed
 * over the frames centred in the handover and over the bin either side,
 * times the square of how alike those are (1: one angle in all of them - a
 * partial is, across its own width; noise is not, 0.6 or so).
 *
 * A frame is four periods, most handovers less: without `weight` the two are
 * taken as they are around the handover, which tells the partials apart and
 * is right where both go on as they are in it. They need not: a burst next
 * to it, the note before the one met. With `weight` (a factor a sample,
 * nothing outside the handover) only what is mixed is measured, and the
 * angle comes out as smooth across frequency as so little can tell.
 */
inline Residual measure(const float *against, const float *render, int length, int from, int to, double period,
                        const float *weight = nullptr)
{
  Residual residual;
  if (against == nullptr || render == nullptr || to <= from || period <= 0.0)
    return residual;
  residual.order = orderFor(period);
  residual.period = period;
  const int size = 1 << residual.order, hop = size / 8;
  const auto window = detail::window(size);
  juce::dsp::FFT fft(residual.order);
  std::vector<detail::Complex> time(static_cast<size_t>(size)), theirs(time.size()), ours(time.size());
  std::vector<std::complex<double>> sum(static_cast<size_t>(size / 2 + 1));
  std::vector<double> most(sum.size(), 0.0);
  // Centred in the handover only: what the two are either side of it need
  // not be the voices that meet in it.
  const int middle = (from + to) / 2, frames = std::max(0, (to - from) / (2 * hop));
  for (int centre = middle - frames * hop; centre <= middle + frames * hop; centre += hop)
  {
    detail::frame(fft, against, length, centre - size / 2, window, time, theirs, weight);
    detail::frame(fft, render, length, centre - size / 2, window, time, ours, weight);
    for (size_t k = 0; k < sum.size(); ++k)
    {
      const std::complex<double> a(theirs[k].real(), theirs[k].imag()), b(ours[k].real(), ours[k].imag());
      sum[k] += a * std::conj(b);
      most[k] += std::abs(a) * std::abs(b);
    }
  }
  residual.angle.assign(sum.size(), 0.0f);
  for (size_t k = 2; k + 2 < sum.size(); ++k)
  {
    const auto together = sum[k - 1] + sum[k] + sum[k + 1];
    const double all = most[k - 1] + most[k] + most[k + 1];
    if (all <= 1.0e-18)
      continue;
    const double steady = std::abs(together) / all;
    residual.angle[k] = static_cast<float>(std::arg(together) * steady * steady);
  }
  return residual;
}

/**
 * How fast what is at `hz` may turn, radians a sample: as the partial it
 * belongs to (the bins a partial is spread over turn together, and under the
 * fundamental there is nothing lower to go by).
 */
inline double turnPerSample(double hz, double period, double sampleRate, double mostGlide, double mostTurnHz)
{
  const double fundamental = sampleRate / period;
  const double partial = std::max(1.0, std::round(hz / fundamental));
  return 2.0 * kPi * std::min(mostTurnHz, mostGlide * partial * fundamental) / sampleRate;
}

/**
 * Turns `render` by the residual: whole from `edge` on towards the handover
 * (direction -1: the render lies before the edge and the handover after it;
 * +1 the other way round), let go into the render at each bin's own rate,
 * and all of it within `room` samples of the edge - a bin that needs longer
 * is turned by what the room allows. Writes [edge - reach, far) or
 * [far, edge + reach], `far` being the end of the handover, and returns that
 * reach (0: nothing turned), never more than the room. True in `cancelled`
 * when stopped.
 */
inline int apply(std::vector<float> &render, const Residual &residual, int edge, int far, int direction,
                 int room, double sampleRate, double mostGlide, double mostTurnHz,
                 const std::atomic<bool> *cancel = nullptr, bool *cancelled = nullptr)
{
  if (cancelled != nullptr)
    *cancelled = false;
  if (residual.empty() || residual.period <= 0.0 || direction == 0)
    return 0;
  const int length = static_cast<int>(render.size());
  const int size = 1 << residual.order, hop = size / 8, half = size / 2;
  // A frame reaches half its length past where it is centred.
  room -= half;
  if (room <= 0)
    return 0;
  std::vector<float> angle(residual.angle.size(), 0.0f), span(angle.size(), 0.0f);
  double longest = 0.0;
  for (size_t k = 1; k + 1 < angle.size(); ++k)
  {
    const double rate = turnPerSample(static_cast<double>(k) * sampleRate / size, residual.period, sampleRate,
                                      mostGlide, mostTurnHz);
    const double most = rate * room;
    angle[k] = static_cast<float>(std::clamp(static_cast<double>(residual.angle[k]), -most, most));
    span[k] = static_cast<float>(rate > 0.0 ? std::abs(angle[k]) / rate : 0.0);
    longest = std::max(longest, static_cast<double>(span[k]));
  }
  if (longest <= 0.0)
    return 0;
  const int reach = static_cast<int>(std::ceil(longest)) + half;
  const int low = std::max(0, direction < 0 ? edge - reach : std::min(edge, far));
  const int high = std::min(length, direction < 0 ? std::max(edge, far) : edge + reach); // exclusive
  if (high <= low)
    return 0;
  const auto window = detail::window(size);
  juce::dsp::FFT fft(residual.order);
  std::vector<detail::Complex> time(static_cast<size_t>(size)), spectrum(time.size());
  std::vector<float> sum(static_cast<size_t>(high - low + 2 * size), 0.0f), norm(sum.size(), 0.0f);
  for (int start = low - size; start < high; start += hop)
  {
    if (cancel != nullptr && cancel->load())
    {
      if (cancelled != nullptr)
        *cancelled = true;
      return 0;
    }
    detail::frame(fft, render.data(), length, start, window, time, spectrum);
    const int centre = start + half;
    const double into = std::max(0, direction < 0 ? edge - centre : centre - edge); // how far into the render
    for (size_t k = 1; k + 1 < angle.size(); ++k)
    {
      if (angle[k] == 0.0f)
        continue;
      const double by = angle[k] * std::clamp(1.0 - into / std::max(1.0f, span[k]), 0.0, 1.0);
      if (by == 0.0)
        continue;
      const detail::Complex turn(static_cast<float>(std::cos(by)), static_cast<float>(std::sin(by)));
      spectrum[k] *= turn;
      spectrum[static_cast<size_t>(size) - k] *= std::conj(turn);
    }
    fft.perform(spectrum.data(), time.data(), true);
    for (int i = 0; i < size; ++i)
    {
      const auto at = static_cast<size_t>(start - (low - size) + i);
      sum[at] += time[static_cast<size_t>(i)].real() * window[static_cast<size_t>(i)];
      norm[at] += window[static_cast<size_t>(i)] * window[static_cast<size_t>(i)];
    }
  }
  for (int i = low; i < high; ++i)
  {
    const auto at = static_cast<size_t>(i - (low - size));
    if (norm[at] > 1.0e-6f)
      render[static_cast<size_t>(i)] = sum[at] / norm[at];
  }
  return reach;
}
} // namespace handoverpartials
