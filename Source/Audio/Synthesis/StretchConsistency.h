#pragma once

#include "../../JuceHeader.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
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
/** Threads a piece's frames are spread over in each round (the user chose
 *  this, 2026-12-07, "做 A3"): a timing edit renders one or two blocks of a
 *  few seconds, which make one to four pieces, so the pieces alone kept two
 *  cores busy. The result is the same bit for bit on any number of them
 *  (StretchConsistencyTests). Past 3 the rounds got no faster (煙幕, 2 s
 *  block: 102 ms on 1, 46 on 3, 37 on 5, 36 on 8). */
inline constexpr int kMostFrameThreads = 4;

/** FFT order for a rate: about 46 ms (2048 at 44.1 and 48 kHz). */
inline int orderFor(double sampleRate) { return sampleRate > 50000.0 ? 12 : 11; }

namespace detail
{
/** Threads kept for one chunk's rounds: forEach(count, body) calls
 *  body(index, thread) once for every index below `count`, spread over them
 *  and the calling thread (thread 0), and returns when all are done. What a
 *  call does to an index must not depend on the thread it runs on. */
class FrameWorkers
{
public:
  explicit FrameWorkers(int threads)
  {
    for (int t = 1; t < threads; ++t)
      pool.emplace_back([this, t]() { loop(t); });
  }
  ~FrameWorkers()
  {
    {
      const std::lock_guard<std::mutex> hold(lock);
      stopping = true;
      ++generation;
    }
    wake.notify_all();
    for (auto &thread : pool)
      thread.join();
  }
  FrameWorkers(const FrameWorkers &) = delete;
  FrameWorkers &operator=(const FrameWorkers &) = delete;

  int threads() const { return static_cast<int>(pool.size()) + 1; }

  template <typename Body> void forEach(int count, Body &&body)
  {
    if (pool.empty())
    {
      for (int i = 0; i < count; ++i)
        body(i, 0);
      return;
    }
    const std::function<void(int, int)> job = std::forward<Body>(body);
    {
      const std::lock_guard<std::mutex> hold(lock);
      task = &job;
      total = count;
      next = 0;
      busy = static_cast<int>(pool.size());
      ++generation;
    }
    wake.notify_all();
    drain(0);
    std::unique_lock<std::mutex> hold(lock);
    finished.wait(hold, [this]() { return busy == 0; });
    task = nullptr;
  }

private:
  void drain(int thread)
  {
    for (int i = next++; i < total; i = next++)
      (*task)(i, thread);
  }
  void loop(int thread)
  {
    std::uint64_t seen = 0;
    for (;;)
    {
      {
        std::unique_lock<std::mutex> hold(lock);
        wake.wait(hold, [&]() { return generation != seen; });
        seen = generation;
        if (stopping)
          return;
      }
      drain(thread);
      const std::lock_guard<std::mutex> hold(lock);
      if (--busy == 0)
        finished.notify_one();
    }
  }

  std::vector<std::thread> pool;
  std::mutex lock;
  std::condition_variable wake, finished;
  const std::function<void(int, int)> *task = nullptr;
  std::atomic<int> next{0};
  int total = 0, busy = 0;
  std::uint64_t generation = 0;
  bool stopping = false;
};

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
 *  with `rounds` rounds; the result for [first, last). Each round's frames
 *  are spread over `threads` threads (the caller's and `fft` among them);
 *  the frames are added up in their order whatever the threads, so the
 *  result is the same bit for bit on any number. */
inline std::vector<float> chunk(const float *rendered, int renderedFirst, int renderedCount,
                                const float *source, int sourceSamples,
                                const std::function<double(double)> &inputAt, int first, int last,
                                int rounds, const Frames &f, juce::dsp::FFT &fft,
                                const std::function<void()> &roundDone = {}, int threads = 1)
{
  const int length = last - first;
  const int frames = length / f.hop + 1;
  const int half = f.size / 2;
  std::vector<float> target(static_cast<size_t>(frames) * f.bins);
  std::vector<std::complex<float>> phase(static_cast<size_t>(frames) * f.bins);
  FrameWorkers workers(std::clamp(threads, 1, frames));
  // Real transforms: the frame's samples in, its bins out interleaved
  // (re, im), in place; a buffer and a transform for each thread.
  std::vector<std::vector<float>> works(static_cast<size_t>(workers.threads()),
                                        std::vector<float>(2 * static_cast<size_t>(f.size)));
  std::vector<std::unique_ptr<juce::dsp::FFT>> ownFfts;
  for (int t = 1; t < workers.threads(); ++t)
    ownFfts.push_back(std::make_unique<juce::dsp::FFT>(f.order));
  const auto fftFor = [&](int thread) -> juce::dsp::FFT & {
    return thread == 0 ? fft : *ownFfts[static_cast<size_t>(thread - 1)];
  };
  const auto unit = [](std::complex<float> v, float a) {
    return a > 0.0f ? v * (1.0f / a) : std::complex<float>(1.0f, 0.0f);
  };
  const auto magnitude = [](std::complex<float> v) {
    return std::sqrt(v.real() * v.real() + v.imag() * v.imag());
  };

  const auto analyse = [&](auto sampleAt, int m, int thread, auto &&use) {
    auto &work = works[static_cast<size_t>(thread)];
    for (int i = 0; i < f.size; ++i)
      work[static_cast<size_t>(i)] = sampleAt(i - half) * f.window[static_cast<size_t>(i)];
    std::fill(work.begin() + f.size, work.end(), 0.0f);
    fftFor(thread).performRealOnlyForwardTransform(work.data(), true);
    for (int k = 0; k < f.bins; ++k)
      use(static_cast<size_t>(m) * f.bins + k,
          std::complex<float>(work[2 * static_cast<size_t>(k)], work[2 * static_cast<size_t>(k) + 1]));
  };

  // Frames wholly where the map plays the recording as it is (ratio 1):
  // their phase is the recording's own, known, and stays.
  std::vector<char> known(static_cast<size_t>(frames), 0);
  workers.forEach(frames, [&](int m, int thread) {
    const int centre = first + m * f.hop;
    const double c = static_cast<double>(centre);
    const double at0 = inputAt(c);
    const long long at = std::llround(at0);
    known[static_cast<size_t>(m)] = isUnity(inputAt, c, half) ? 1 : 0;
    const auto fromSource = [&](int offset) {
      const long long n = at + offset;
      return n >= 0 && n < sourceSamples ? source[static_cast<size_t>(n)] : 0.0f;
    };
    if (known[static_cast<size_t>(m)] != 0)
    {
      analyse(fromSource, m, thread, [&](size_t index, std::complex<float> v) {
        const float a = magnitude(v);
        target[index] = a;
        phase[index] = unit(v, a);
      });
      return;
    }
    analyse(fromSource, m, thread, [&](size_t index, std::complex<float> v) { target[index] = magnitude(v); });
    analyse([&](int offset) {
      const int n = centre + offset - renderedFirst;
      return n >= 0 && n < renderedCount ? rendered[static_cast<size_t>(n)] : 0.0f;
    }, m, thread, [&](size_t index, std::complex<float> v) {
      phase[index] = unit(v, magnitude(v));
    });
  });

  std::vector<float> norm(static_cast<size_t>(length), 0.0f), out(static_cast<size_t>(length));
  for (int m = 0; m < frames; ++m)
    for (int i = 0; i < f.size; ++i)
    {
      const int n = m * f.hop + i - half;
      if (n >= 0 && n < length)
        norm[static_cast<size_t>(n)] += f.window[static_cast<size_t>(i)] * f.window[static_cast<size_t>(i)];
    }
  // Each frame's inverse transform on any thread, then added up in the
  // frames' order on this one.
  std::vector<float> frameAudio(static_cast<size_t>(frames) * f.size);
  const auto synthesise = [&]() {
    workers.forEach(frames, [&](int m, int thread) {
      auto &work = works[static_cast<size_t>(thread)];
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
      fftFor(thread).performRealOnlyInverseTransform(work.data());
      std::copy(work.begin(), work.begin() + f.size,
                frameAudio.begin() + static_cast<std::ptrdiff_t>(m) * f.size);
    });
    std::fill(out.begin(), out.end(), 0.0f);
    for (int m = 0; m < frames; ++m)
    {
      const float *frame = frameAudio.data() + static_cast<size_t>(m) * f.size;
      for (int i = 0; i < f.size; ++i)
      {
        const int n = m * f.hop + i - half;
        if (n >= 0 && n < length)
          out[static_cast<size_t>(n)] += frame[i] * f.window[static_cast<size_t>(i)];
      }
    }
    for (int n = 0; n < length; ++n)
      out[static_cast<size_t>(n)] /= std::max(norm[static_cast<size_t>(n)], 1.0e-3f);
  };
  for (int round = 0; round < rounds; ++round)
  {
    synthesise();
    workers.forEach(frames, [&](int m, int thread) {
      if (known[static_cast<size_t>(m)] != 0)
        return;
      analyse([&](int offset) {
        const int n = m * f.hop + offset;
        return n >= 0 && n < length ? out[static_cast<size_t>(n)] : 0.0f;
      }, m, thread, [&](size_t index, std::complex<float> v) {
        const float a = magnitude(v);
        if (a > 0.0f)
          phase[index] = v * (1.0f / a);
      });
    });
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
  const int cores = std::max(1, static_cast<int>(std::thread::hardware_concurrency()));
  const int workers = std::clamp(cores - 1, 1, std::min(pieces, kMostThreads));
  // The cores the pieces leave, to their frames (kMostFrameThreads).
  const int frameThreads = std::clamp(cores / workers, 1, kMostFrameThreads);
  const auto run = [&](int p) {
    juce::dsp::FFT fft(f.order);
    const auto &piece = plan[static_cast<size_t>(p)];
    const auto computed = detail::chunk(rendered, first, count, source, sourceSamples, inputAt,
                                        piece.from, piece.to, rounds, f, fft, roundDone,
                                        frameThreads);
    auto &out = kept[static_cast<size_t>(p)];
    out.resize(static_cast<size_t>(piece.keepTo - piece.a));
    for (int n = piece.a; n < piece.keepTo; ++n)
      out[static_cast<size_t>(n - piece.a)] = static_cast<float>(
          detail::weightAt(piece, n, overlap) * computed[static_cast<size_t>(n - piece.from)]);
  };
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
