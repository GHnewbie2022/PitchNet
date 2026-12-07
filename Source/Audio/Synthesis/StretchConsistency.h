#pragma once

#include "../../JuceHeader.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

/**
 * The stretched voice's own level back (docs/spec/vocoder-tone.md section 7,
 * item 9, "丙"; the user, 2026-12-07: "想要試試看 32 輪").
 *
 * signalsmith gives every frame the right magnitude, but where a harmonic's
 * pitch moves the phases it predicts for overlapping frames disagree, and
 * adding the frames up cancels some of it: the stretched voice comes out
 * 0.3 - 0.9 dB short above 4 kHz. Here the rendering is taken apart into
 * frames again and every frame's magnitude set to what the stretch asks for
 * - the recording's, at the place the map reads it from - keeping the
 * phases it has, and added up again (Griffin-Lim, started from signalsmith's
 * phases), `rounds` times. Nothing is compared with the result: the target
 * is the stretch's own. Frames where the map plays the recording as it is
 * (ratio 1, the run's margins) take the recording's phase as well and keep
 * it, so there the result is the recording, and the stretched frames' phases
 * settle against it: the hand-over to the copy finds them alike.
 *
 * Python prototype: 試聽工具/伸縮偏暗/proto_c.py (煙幕 1:00 - 1:50 at 0.80 -
 * 1.25x: 4 - 20 kHz within -0.01 to -0.15 dB of the recording at 32 rounds,
 * against -0.16 to -0.93 before).
 */
namespace stretchconsistency
{
inline constexpr int kRounds = 32;
inline constexpr double kChunkSeconds = 1.5; // done a piece at a time: memory stays bounded, and pieces run in parallel
inline constexpr int kMostThreads = 8;

/** FFT order for a rate: about 46 ms (2048 at 44.1 and 48 kHz). */
inline int orderFor(double sampleRate) { return sampleRate > 50000.0 ? 12 : 11; }

namespace detail
{
struct Frames
{
  int order = 11, size = 2048, hop = 256, bins = 1025;
  std::vector<float> window;
  explicit Frames(int fftOrder)
      : order(fftOrder), size(1 << fftOrder), hop((1 << fftOrder) / 8), bins((1 << fftOrder) / 2 + 1),
        window(static_cast<size_t>(1 << fftOrder))
  {
    for (int i = 0; i < size; ++i)
      window[static_cast<size_t>(i)] =
          static_cast<float>(0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * i / size));
  }
};

/** Whether the map reads the recording at ratio 1 across the whole frame
 *  centred on timeline sample `centre` (`half` samples each side). The map
 *  is straight between anchors, so both ends and the middle tell. */
inline bool isUnity(const std::function<double(double)> &inputAt, double centre, int half)
{
  constexpr double kTolerance = 0.5; // samples, over the frame
  const double a = inputAt(centre - half), m = inputAt(centre), b = inputAt(centre + half);
  return std::abs(m - a - half) < kTolerance && std::abs(b - m - half) < kTolerance;
}

/** Samples [first, last) of `rendered` (timeline samples from `renderedFirst`)
 *  with `rounds` rounds; the result for [first, last). */
inline std::vector<float> chunk(const float *rendered, int renderedFirst, int renderedCount,
                                const float *source, int sourceSamples,
                                const std::function<double(double)> &inputAt, int first, int last,
                                int rounds, const Frames &f, juce::dsp::FFT &fft,
                                const std::function<void()> &roundDone = {})
{
  const int length = last - first;
  const int frames = length / f.hop + 1;
  const int half = f.size / 2;
  std::vector<float> target(static_cast<size_t>(frames) * f.bins);
  std::vector<std::complex<float>> phase(static_cast<size_t>(frames) * f.bins);
  // Real transforms: the frame's samples in, its bins out interleaved
  // (re, im), in place.
  std::vector<float> work(2 * static_cast<size_t>(f.size));
  const auto unit = [](std::complex<float> v, float a) {
    return a > 0.0f ? v * (1.0f / a) : std::complex<float>(1.0f, 0.0f);
  };
  const auto magnitude = [](std::complex<float> v) {
    return std::sqrt(v.real() * v.real() + v.imag() * v.imag());
  };

  const auto analyse = [&](auto sampleAt, int m, auto &&use) {
    for (int i = 0; i < f.size; ++i)
      work[static_cast<size_t>(i)] = sampleAt(i - half) * f.window[static_cast<size_t>(i)];
    std::fill(work.begin() + f.size, work.end(), 0.0f);
    fft.performRealOnlyForwardTransform(work.data(), true);
    for (int k = 0; k < f.bins; ++k)
      use(static_cast<size_t>(m) * f.bins + k,
          std::complex<float>(work[2 * static_cast<size_t>(k)], work[2 * static_cast<size_t>(k) + 1]));
  };

  // Frames wholly where the map plays the recording as it is (ratio 1):
  // their phase is the recording's own, known, and stays.
  std::vector<char> known(static_cast<size_t>(frames), 0);
  for (int m = 0; m < frames; ++m)
  {
    const int centre = first + m * f.hop;
    const double c = static_cast<double>(centre);
    const double at0 = inputAt(c);
    const long long at = std::llround(at0);
    known[static_cast<size_t>(m)] = isUnity(inputAt, c, half) ? 1 : 0;
    if (known[static_cast<size_t>(m)] != 0)
    {
      analyse([&](int offset) {
        const long long n = at + offset;
        return n >= 0 && n < sourceSamples ? source[static_cast<size_t>(n)] : 0.0f;
      }, m, [&](size_t index, std::complex<float> v) {
        const float a = magnitude(v);
        target[index] = a;
        phase[index] = unit(v, a);
      });
      continue;
    }
    analyse([&](int offset) {
      const long long n = at + offset;
      return n >= 0 && n < sourceSamples ? source[static_cast<size_t>(n)] : 0.0f;
    }, m, [&](size_t index, std::complex<float> v) { target[index] = magnitude(v); });
    analyse([&](int offset) {
      const int n = centre + offset - renderedFirst;
      return n >= 0 && n < renderedCount ? rendered[static_cast<size_t>(n)] : 0.0f;
    }, m, [&](size_t index, std::complex<float> v) {
      phase[index] = unit(v, magnitude(v));
    });
  }

  std::vector<float> norm(static_cast<size_t>(length), 0.0f), out(static_cast<size_t>(length));
  for (int m = 0; m < frames; ++m)
    for (int i = 0; i < f.size; ++i)
    {
      const int n = m * f.hop + i - half;
      if (n >= 0 && n < length)
        norm[static_cast<size_t>(n)] += f.window[static_cast<size_t>(i)] * f.window[static_cast<size_t>(i)];
    }
  const auto synthesise = [&]() {
    std::fill(out.begin(), out.end(), 0.0f);
    for (int m = 0; m < frames; ++m)
    {
      for (int k = 0; k < f.bins; ++k)
      {
        const size_t index = static_cast<size_t>(m) * f.bins + k;
        const auto v = target[index] * phase[index];
        work[2 * static_cast<size_t>(k)] = v.real();
        work[2 * static_cast<size_t>(k) + 1] = v.imag();
        if (k > 0 && k < f.size - k) // the mirror, for engines that read it
        {
          work[2 * static_cast<size_t>(f.size - k)] = v.real();
          work[2 * static_cast<size_t>(f.size - k) + 1] = -v.imag();
        }
      }
      fft.performRealOnlyInverseTransform(work.data());
      for (int i = 0; i < f.size; ++i)
      {
        const int n = m * f.hop + i - half;
        if (n >= 0 && n < length)
          out[static_cast<size_t>(n)] += work[static_cast<size_t>(i)] * f.window[static_cast<size_t>(i)];
      }
    }
    for (int n = 0; n < length; ++n)
      out[static_cast<size_t>(n)] /= std::max(norm[static_cast<size_t>(n)], 1.0e-3f);
  };
  for (int round = 0; round < rounds; ++round)
  {
    synthesise();
    for (int m = 0; m < frames; ++m)
    {
      if (known[static_cast<size_t>(m)] != 0)
        continue;
      analyse([&](int offset) {
        const int n = m * f.hop + offset;
        return n >= 0 && n < length ? out[static_cast<size_t>(n)] : 0.0f;
      }, m, [&](size_t index, std::complex<float> v) {
        const float a = magnitude(v);
        if (a > 0.0f)
          phase[index] = v * (1.0f / a);
      });
    }
    if (roundDone)
      roundDone();
  }
  synthesise();
  return out;
}
/** One piece of restore(): computed over [from, to), keeping [a, keepTo),
 *  faded in over [a, a + overlap) unless `firstPiece`, out over
 *  [b, keepTo) unless `lastPiece`. Timeline samples. */
struct Piece
{
  int a = 0, b = 0, from = 0, to = 0, keepTo = 0;
  bool firstPiece = false, lastPiece = false;
};

/** restore()'s pieces over [first, first + count): `step` apart, crossing
 *  over `overlap`, each computed `margin` past what it keeps. */
inline std::vector<Piece> pieces(int first, int count, int step, int overlap, int margin)
{
  std::vector<Piece> out;
  const int last = first + count;
  const int n = (count + step - 1) / step;
  for (int p = 0; p < n; ++p)
  {
    Piece piece;
    piece.a = first + p * step;
    piece.firstPiece = p == 0;
    piece.b = std::min(last, piece.a + step);
    piece.lastPiece = piece.b == last;
    piece.from = std::max(first, piece.a - margin);
    piece.to = std::min(last, piece.b + overlap + margin);
    // Never past the end: a last piece shorter than the overlap leaves the
    // one before it less to cross over, and reaching on past `last` wrote
    // beyond the result and read beyond the piece (two blocks restored side
    // by side then took each other's memory: 2 runs in 10 came out
    // different, 2026-12-07). The weights still add up to 1 there.
    piece.keepTo = piece.lastPiece ? last : std::min(last, piece.b + overlap);
    out.push_back(piece);
  }
  return out;
}

/** A piece's weight at timeline sample n (in [a, keepTo)). */
inline double weightAt(const Piece &piece, int n, int overlap)
{
  const auto rise = [](double x) {
    return 0.5 - 0.5 * std::cos(juce::MathConstants<double>::pi * std::clamp(x, 0.0, 1.0));
  };
  double weight = 1.0;
  if (!piece.firstPiece && n < piece.a + overlap)
    weight = rise((n - piece.a + 0.5) / overlap);
  if (!piece.lastPiece && n >= piece.b)
    weight = 1.0 - rise((n - piece.b + 0.5) / overlap);
  return weight;
}
} // namespace detail

/**
 * `rendered` holds timeline samples [first, first + count): the stretch of
 * `source` read at inputAt(timeline sample). Replaced by the same with
 * every frame at the stretch's own magnitude, `rounds` rounds; within one
 * frame (about 46 ms) of either end it fades back to the stretch as it was,
 * where frames reach past what was rendered. `progress` is told how many of
 * the rounds of all the pieces are done, 0 to 1, one call at a time, from
 * the threads the pieces run on.
 */
inline void restore(float *rendered, int first, int count, const float *source, int sourceSamples,
                    const std::function<double(double)> &inputAt, double sampleRate,
                    int rounds = kRounds, const std::function<void(double)> &progress = {})
{
  if (rendered == nullptr || source == nullptr || rounds <= 0)
    return;
  const detail::Frames f(orderFor(sampleRate));
  if (count < 4 * f.size)
    return;
  const int last = first + count;
  const int margin = 2 * f.size;  // computed on each side of a piece, not kept
  const int overlap = f.size;     // pieces cross over this
  // Whole hops (as the margin is), so every piece puts its frames where the
  // others do: on one grid the pieces settle on the same phases, and the
  // crossfades join the same signal.
  const int step = (std::max(4 * f.size, static_cast<int>(kChunkSeconds * sampleRate)) / f.hop) * f.hop;
  const auto plan = detail::pieces(first, count, step, overlap, margin);
  const int pieces = static_cast<int>(plan.size());
  const auto rise = [](double x) {
    return 0.5 - 0.5 * std::cos(juce::MathConstants<double>::pi * std::clamp(x, 0.0, 1.0));
  };
  // Every piece on its own, in parallel (the user waits for this after
  // every timing edit); each keeps [a, keepTo), weighted for its joins.
  std::vector<std::vector<float>> kept(static_cast<size_t>(pieces));
  std::mutex progressLock;
  int roundsDone = 0;
  const std::function<void()> roundDone = [&]() {
    if (!progress)
      return;
    const std::lock_guard<std::mutex> hold(progressLock);
    ++roundsDone;
    progress(static_cast<double>(roundsDone) / (static_cast<double>(pieces) * rounds));
  };
  const auto run = [&](int p) {
    juce::dsp::FFT fft(f.order);
    const auto &piece = plan[static_cast<size_t>(p)];
    const auto computed = detail::chunk(rendered, first, count, source, sourceSamples, inputAt,
                                        piece.from, piece.to, rounds, f, fft, roundDone);
    auto &out = kept[static_cast<size_t>(p)];
    out.resize(static_cast<size_t>(piece.keepTo - piece.a));
    for (int n = piece.a; n < piece.keepTo; ++n)
      out[static_cast<size_t>(n - piece.a)] = static_cast<float>(
          detail::weightAt(piece, n, overlap) * computed[static_cast<size_t>(n - piece.from)]);
  };
  const int workers = std::clamp(static_cast<int>(std::thread::hardware_concurrency()) - 1, 1,
                                 std::min(pieces, kMostThreads));
  std::atomic<int> next{0};
  const auto work = [&]() {
    for (int p = next++; p < pieces; p = next++)
      run(p);
  };
  std::vector<std::thread> threads;
  for (int t = 1; t < workers; ++t)
    threads.emplace_back(work);
  work();
  for (auto &thread : threads)
    thread.join();

  std::vector<float> result(static_cast<size_t>(count), 0.0f);
  for (int p = 0; p < pieces; ++p)
  {
    const int a = plan[static_cast<size_t>(p)].a - first;
    const auto &out = kept[static_cast<size_t>(p)];
    for (size_t i = 0; i < out.size(); ++i)
      result[static_cast<size_t>(a) + i] += out[i];
  }
  // Within a frame of either end the frames reached past what was rendered:
  // back to the stretch as it was there.
  for (int i = 0; i < count; ++i)
  {
    const int edge = std::min(i, count - 1 - i);
    const double weight = rise((edge - f.size / 2) / static_cast<double>(f.size / 2));
    rendered[i] = static_cast<float>(rendered[i] + weight * (result[static_cast<size_t>(i)] - rendered[i]));
  }
}
} // namespace stretchconsistency
