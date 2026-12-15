#include "StretchFill.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <complex>
#include <cstdio>
#include <mutex>
#include <random>

namespace warp
{
namespace fill
{
namespace
{
constexpr double kPi = 3.14159265358979323846;
using Complex = std::complex<double>;

std::atomic<bool> gEnabled{true};
std::atomic<bool> gErase{true};
std::mutex gLogLock;
std::function<void(const std::string &)> gLog;

int bitLengthOf(size_t v)
{
  int bits = 0;
  for (; v > 0; v >>= 1)
    ++bits;
  return bits;
}

// In place, radix 2; the inverse divided by the size. Its own, so the noise
// it shapes is the same whichever FFT the platform has.
void fft(std::vector<Complex> &a, bool inverse)
{
  const size_t n = a.size();
  for (size_t i = 1, j = 0; i < n; ++i)
  {
    size_t bit = n >> 1;
    for (; (j & bit) != 0; bit >>= 1)
      j ^= bit;
    j ^= bit;
    if (i < j)
      std::swap(a[i], a[j]);
  }
  // The turns, e^(-2 pi i k / n), worked out once for each size.
  thread_local std::vector<std::vector<Complex>> tables(40);
  auto &roots = tables[static_cast<size_t>(bitLengthOf(n))];
  if (roots.size() != n / 2)
  {
    roots.resize(n / 2);
    for (size_t k = 0; k < n / 2; ++k)
      roots[k] = Complex(std::cos(2.0 * kPi * static_cast<double>(k) / static_cast<double>(n)),
                         -std::sin(2.0 * kPi * static_cast<double>(k) / static_cast<double>(n)));
  }
  for (size_t length = 2; length <= n; length <<= 1)
  {
    const size_t stride = n / length;
    for (size_t i = 0; i < n; i += length)
      for (size_t k = 0; k < length / 2; ++k)
      {
        const Complex turn = inverse ? std::conj(roots[k * stride]) : roots[k * stride];
        const Complex u = a[i + k], v = a[i + k + length / 2] * turn;
        a[i + k] = u + v;
        a[i + k + length / 2] = u - v;
      }
  }
  if (inverse)
    for (auto &x : a)
      x /= static_cast<double>(n);
}

int bitLength(long long v)
{
  int bits = 0;
  for (; v > 0; v >>= 1)
    ++bits;
  return bits;
}

// Samples [first, last) of a signal, silent outside them.
struct Signal
{
  const float *x = nullptr;
  long long first = 0, last = 0;
  double operator()(long long i) const
  {
    return i >= first && i < last ? static_cast<double>(x[i - first]) : 0.0;
  }
};

// The highs: the summed squares of the first difference over [from, to).
template <class S> double highs(const S &s, long long from, long long to)
{
  double energy = 0.0;
  for (long long k = from; k < to; ++k)
  {
    const double d = s(k) - s(k - 1);
    energy += d * d;
  }
  return energy;
}

double decibels(double power) { return 10.0 * std::log10(power + 1.0e-12); }

double rms(const std::vector<double> &a, size_t from, size_t to)
{
  double e = 0.0;
  for (size_t i = from; i < to; ++i)
    e += a[i] * a[i];
  return std::sqrt(e / static_cast<double>(std::max<size_t>(1, to - from))) + 1.0e-12;
}

double rmsOf(const Signal &s, long long from, long long to)
{
  double e = 0.0;
  for (long long i = from; i < to; ++i)
    e += s(i) * s(i);
  return std::sqrt(e / static_cast<double>(std::max<long long>(1, to - from))) + 1.0e-12;
}

// The colour of [from, to): the mean power of `size`-sample Hann windows
// 64 samples apart.
std::vector<double> powerSpectrum(const Signal &s, long long from, long long to, int size)
{
  std::vector<double> sum(static_cast<size_t>(size), 0.0);
  std::vector<Complex> frame(static_cast<size_t>(size));
  int frames = 0;
  for (long long p = from; p < std::max(from + 1, to - size + 1); p += 64)
  {
    for (int k = 0; k < size; ++k)
      frame[static_cast<size_t>(k)] =
          s(p + k) * (0.5 - 0.5 * std::cos(2.0 * kPi * (k + 0.5) / size));
    fft(frame, false);
    for (int k = 0; k < size; ++k)
      sum[static_cast<size_t>(k)] += std::norm(frame[static_cast<size_t>(k)]);
    ++frames;
  }
  for (auto &v : sum)
    v /= std::max(1, frames);
  return sum;
}

// Gaussian, from std::mt19937's raw output (the same on every platform).
struct Gauss
{
  std::mt19937 random;
  explicit Gauss(std::uint32_t seed) : random(seed) {}
  double next()
  {
    const double u = (static_cast<double>(random()) + 0.5) / 4294967296.0;
    const double v = static_cast<double>(random()) / 4294967296.0;
    return std::sqrt(-2.0 * std::log(u)) * std::cos(2.0 * kPi * v);
  }
};

// One long block of white noise filtered to the colour `power` (`size` bins)
// at once, at `level` RMS: at least need + 3000 samples. Not frame by frame:
// frames made again each on their own repeat with their hop (heard as a
// period, 2026-12-09).
std::vector<double> shapedNoise(const std::vector<double> &power, std::uint32_t seed, double level,
                                int need)
{
  const int size = static_cast<int>(power.size());
  const long long length = 1LL << std::max(13, bitLength(need + 3000));
  std::vector<Complex> x(static_cast<size_t>(length));
  Gauss gauss(seed);
  for (auto &v : x)
    v = gauss.next();
  fft(x, false);
  for (long long k = 0; k < length; ++k)
  {
    const long long from = k <= length / 2 ? k : length - k;
    const long long bin = std::min<long long>(
        size - 1, static_cast<long long>(std::nearbyint(static_cast<double>(from) * size / length)));
    x[static_cast<size_t>(k)] *= std::sqrt(power[static_cast<size_t>(bin)]);
  }
  fft(x, true);
  std::vector<double> out(static_cast<size_t>(length));
  for (long long i = 0; i < length; ++i)
    out[static_cast<size_t>(i)] = x[static_cast<size_t>(i)].real();
  const double gain = level / rms(out, 1000, static_cast<size_t>(length - 1000));
  for (auto &v : out)
    v *= gain;
  return out;
}

// Noise whose colour follows the recording: for the output from `from` to
// `to`, the colour of the recording over `span` around `at(x)`, unit power
// throughout. One long block of white noise, filtered frame by frame
// (frames of `size`, a quarter apart, Hann in and out, each frame's colour
// to mean 1): one block, so no frame repeats another (frames made each of
// their own noise were heard as a period, 2026-12-09). Two fixed colours
// crossed in power instead broke a bright band that slides down through a
// "ts" into two, the one fading out and the next in (0:35.066 of 少女レイ).
std::vector<double> followingNoise(const Signal &src, const std::function<double(long long)> &at, long long from,
                                   long long to, int size, int span, std::uint32_t seed)
{
  const int hop = std::max(1, size / 4);
  const long long count = to - from, n = count + 2LL * size;
  Gauss gauss(seed);
  std::vector<double> white(static_cast<size_t>(n));
  for (auto &v : white)
    v = gauss.next();
  std::vector<double> out(static_cast<size_t>(n), 0.0), weight(static_cast<size_t>(n), 0.0);
  std::vector<Complex> frame(static_cast<size_t>(size));
  for (long long p = 0; p + size <= n; p += hop)
  {
    const long long centre = from - size + p + size / 2;
    const long long s = static_cast<long long>(std::llround(at(centre)));
    auto colour = powerSpectrum(src, s - span / 2 - size / 2, s + span / 2 + size / 2, size);
    double mean = 1.0e-30;
    for (const double c : colour)
      mean += c / static_cast<double>(size);
    for (int k = 0; k < size; ++k)
    {
      const double hann = 0.5 - 0.5 * std::cos(2.0 * kPi * (k + 0.5) / size);
      frame[static_cast<size_t>(k)] = white[static_cast<size_t>(p + k)] * hann;
    }
    fft(frame, false);
    for (int k = 0; k < size; ++k)
      frame[static_cast<size_t>(k)] *= std::sqrt(colour[static_cast<size_t>(k)] / mean);
    fft(frame, true);
    for (int k = 0; k < size; ++k)
    {
      const double hann = 0.5 - 0.5 * std::cos(2.0 * kPi * (k + 0.5) / size);
      out[static_cast<size_t>(p + k)] += frame[static_cast<size_t>(k)].real() * hann;
      weight[static_cast<size_t>(p + k)] += hann * hann;
    }
  }
  std::vector<double> result(static_cast<size_t>(count));
  for (long long i = 0; i < count; ++i)
  {
    const size_t j = static_cast<size_t>(i + size);
    result[static_cast<size_t>(i)] = weight[j] > 1.0e-9 ? out[j] / weight[j] : 0.0;
  }
  const double level = rms(result, 0, result.size());
  for (auto &v : result)
    v /= std::max(level, 1.0e-30);
  return result;
}

// What lies under `to` of `seg`: zero phase, all of it to `from`, none from
// `to`, a raised cosine between.
std::vector<double> under(const std::vector<double> &seg, double sampleRate, double from, double to)
{
  const long long count = static_cast<long long>(seg.size());
  const long long n = 1LL << bitLength(count + 2048);
  const long long pad = (n - count) / 2;
  std::vector<Complex> x(static_cast<size_t>(n), 0.0);
  for (long long i = 0; i < count; ++i)
    x[static_cast<size_t>(pad + i)] = seg[static_cast<size_t>(i)];
  fft(x, false);
  for (long long k = 0; k < n; ++k)
  {
    const double f = static_cast<double>(std::min(k, n - k)) * sampleRate / static_cast<double>(n);
    const double keep =
        f <= from ? 1.0 : f >= to ? 0.0 : 0.5 + 0.5 * std::cos(kPi * (f - from) / (to - from));
    x[static_cast<size_t>(k)] *= keep;
  }
  fft(x, true);
  std::vector<double> out(static_cast<size_t>(count));
  for (long long i = 0; i < count; ++i)
    out[static_cast<size_t>(i)] = x[static_cast<size_t>(pad + i)].real();
  return out;
}

// What lies under 1 kHz of `seg`: all of it to 700 Hz, none from 1300 Hz.
std::vector<double> lowBand(const std::vector<double> &seg, double sampleRate)
{
  return under(seg, sampleRate, 700.0, 1300.0);
}

// What lies under 80 Hz (all to 60 Hz, none from 100 Hz).
std::vector<double> airflow(const std::vector<double> &seg, double sampleRate)
{
  return under(seg, sampleRate, 60.0, 100.0);
}

std::vector<double> highBand(const std::vector<double> &seg, double sampleRate)
{
  auto lo = lowBand(seg, sampleRate);
  for (size_t i = 0; i < seg.size(); ++i)
    lo[i] = seg[i] - lo[i];
  return lo;
}

// The window the colours are taken with: about 10.7 ms (512 samples at 44.1
// and 48 kHz).
int colourWindow(double sampleRate)
{
  return 1 << std::clamp(static_cast<int>(std::lround(std::log2(0.0107 * sampleRate))), 6, 14);
}

std::uint32_t seedOf(std::uint32_t seed, int sourceFrame, std::uint32_t which)
{
  return seed ^ (static_cast<std::uint32_t>(sourceFrame) * 2654435761u) ^ (which * 0x9E3779B9u);
}

void say(const std::string &line)
{
  const std::lock_guard<std::mutex> hold(gLogLock);
  if (gLog)
    gLog(line);
}

bool logging()
{
  const std::lock_guard<std::mutex> hold(gLogLock);
  return static_cast<bool>(gLog);
}

std::string clock(double seconds)
{
  char text[32];
  std::snprintf(text, sizeof text, "%d:%06.3f", static_cast<int>(seconds / 60.0),
                std::fmod(seconds, 60.0));
  return text;
}
} // namespace

void setEnabled(bool enabled) { gEnabled = enabled; }
bool enabled() { return gEnabled; }
void setEraseEnabled(bool enabled) { gErase = enabled; }
bool eraseEnabled() { return gErase; }
void setLog(std::function<void(const std::string &)> log)
{
  const std::lock_guard<std::mutex> hold(gLogLock);
  gLog = std::move(log);
}

NoiseType classify(const float *source, int sourceSamples, int from, int to, double sampleRate)
{
  const Signal src{source, 0, sourceSamples};
  const double R = sampleRate;
  const int w = static_cast<int>(0.001 * R), step = std::max(1, w / 4);
  const auto level = [&](long long p) { return decibels(highs(src, p, p + w)); };
  // The burst: the largest 2 ms rise of the highs from 10 ms before the span
  // to 20 ms into it.
  double rise = -99.0;
  long long burst = 0;
  for (long long p = from - static_cast<int>(0.010 * R); p < from + static_cast<int>(0.020 * R);
       p += step)
  {
    const double r = level(p) - level(p - 2 * w);
    if (r > rise)
    {
      rise = r;
      burst = p;
    }
  }
  std::vector<double> before;
  for (long long q = burst - static_cast<int>(0.025 * R); q < burst - 2 * w; q += step)
    before.push_back(level(q));
  double peak = -1.0e9;
  for (long long q = burst; q < burst + static_cast<int>(0.005 * R); q += step)
    peak = std::max(peak, level(q));
  if (before.empty())
    return NoiseType::Other;
  std::sort(before.begin(), before.end());
  const size_t half = before.size() / 2;
  const double closure =
      before.size() % 2 == 1 ? before[half] : 0.5 * (before[half - 1] + before[half]);
  // To a tenth of a dB, as listened to (a closure 20.0 dB under, 4:18.049
  // at 1.30x, is an affricate's).
  const auto tenth = [](double db) { return std::round(db * 10.0) / 10.0; };
  if (tenth(rise) < 20.0 || tenth(closure - peak) > -20.0)
    return NoiseType::Other;
  // From 10 ms after the burst to the span's end: how much lies over 4 kHz.
  constexpr int kSize = 1024;
  std::vector<double> power(kSize / 2, 0.0);
  std::vector<Complex> frame(kSize);
  const long long a = burst + static_cast<int>(0.010 * R);
  for (long long p = a; p < std::max(a + 1, static_cast<long long>(to) - kSize); p += 256)
  {
    for (int k = 0; k < kSize; ++k)
      frame[static_cast<size_t>(k)] = src(p + k) * (0.5 - 0.5 * std::cos(2.0 * kPi * (k + 0.5) / kSize));
    fft(frame, false);
    for (int k = 0; k < kSize / 2; ++k)
      power[static_cast<size_t>(k)] += std::norm(frame[static_cast<size_t>(k)]);
  }
  double total = 1.0e-12, over = 0.0;
  for (int k = 3; k < kSize / 2; ++k)
    total += power[static_cast<size_t>(k)];
  for (int k = 0; k < kSize / 2; ++k)
    if (k * R / kSize > 4000.0)
      over += power[static_cast<size_t>(k)];
  if (over / total >= 0.90)
    return NoiseType::Affricate;
  // A plosive's aspiration is short (34 - 92 ms over 少女レイ): a breath that
  // starts hard after a closure is not one. Taken for one, it played at rate
  // 1 and the time the stretch adds was filled with noise the colour of its
  // quiet end - the breath not a moment longer, a dark tail after it (9
  // breaths of 162 - 441 ms in 煙幕 at 1.40x, the user, 2026-12-11).
  return to - from > static_cast<int>(0.120 * R) ? NoiseType::Other : NoiseType::Plosive;
}

void refineRun(const float *source, int sourceSamples,
               const std::function<double(double)> &inputAt,
               const std::function<double(double)> &timelineAt, const std::vector<Span> &labelled,
               float *rendered, int first, int last, int coreFrom, int coreTo,
               const Settings &settings, Report *report, Memo *memo)
{
  if (!enabled() || source == nullptr || rendered == nullptr || last <= first)
    return;
  const double R = settings.sampleRate;
  const Signal src{source, 0, sourceSamples};
  const int F = std::max(1, static_cast<int>(0.005 * R));
  const auto sourceAt = [&](double timeline) {
    return static_cast<long long>(std::floor(inputAt(timeline)));
  };
  const auto inside = [&](long long from, long long to) { return from >= first + 1 && to <= last; };

  // 0. Two sounds in one span (a breath, then the "sh" of the word after it:
  // the labels tell noise from voice, not one noise from the next) are two
  // spans. Left as one, its one join went into the breath, and the "sh"
  // played at rate 1 (煙幕 1:11.997, 1:36.996, 3:41.777 at 1.40x, the user,
  // 2026-12-11: a consonant is stretched too). Cut where the second starts:
  // the 30 ms after 12 dB or more over the 30 ms before, at the quietest
  // 10 ms of the 40 ms before that; each part 60 ms or longer.
  //
  // Rule 29. And where the first ends, the same the other way round (the 30
  // ms after 12 dB or more under the 30 ms before): an "s" and the 80 ms of
  // room after it in one span had its join in the room, the 20 ms either
  // side most alike there - the "s" at rate 1, over 42 ms before the map has
  // it, and the 74 ms the stretch adds made again as noise after it (晚餐歌
  // 3:00.377 at 1.40x, the user, 2026-12-12: "S 的後半被錯誤補上拉長的噪訊";
  // 4 of 122 spans there with the join 10 dB or more under the span's
  // loudest 20 ms).
  //
  // And a closure before a burst is no part of its noise. A plosive is
  // known by its burst from 10 ms before the span to 20 ms into it
  // (classify): one 20 ms or more in, its closure labelled with it, was
  // taken for other noise and the time the stretch adds made again as noise
  // in the middle of the burst - two bursts (晚餐歌 3:13.774 at 1.40x, "ta
  // 的頭變成兩顆"; 4 of 167 spans there). The span starts 5 ms before the
  // burst.
  constexpr bool kCutWhereItEnds = true, kStartAtTheBurst = true;
  constexpr bool kATickIsNoBurst = true;
  constexpr double kQuietAfter = 20.0;
  constexpr bool kQuietEndsWhereItEnds = true;
  // Rule 36. A sound of 40 ms or more is cut off where it ends, with 30 ms
  // or more after it: with 60 ms asked either side, an "s" or "sh" of 40 to
  // 60 ms with the closure after it stayed one span - its join in the "s",
  // all after it at rate 1, the closure not stretched and the "s" ending 0.4
  // of the closure after the map ends it (晚餐歌 1:08.364, 1:46.415, 2:52.736
  // at 1.40x, 24 to 30 ms, the user in RX, 2026-12-12).
  constexpr bool kCutOffAShortSound = true;
  std::vector<Span> trimmed;
  for (auto span : labelled)
  {
    const long long s0 = sourceAt(span.start), s1 = sourceAt(span.end);
    const int w = static_cast<int>(0.001 * R), step = std::max(1, w / 4);
    const auto level = [&](long long q) { return decibels(highs(src, q, q + w)); };
    const auto rises = [&](long long from, long long to, long long &at) {
      double rise = -99.0;
      for (long long q = from; q < to; q += step)
        if (level(q) - level(q - 2 * w) > rise)
        {
          rise = level(q) - level(q - 2 * w);
          at = q;
        }
      return rise;
    };
    long long burst = -1, inWindow = -1;
    const bool mayTrim = kStartAtTheBurst && span.end - span.start > s1 - s0 && s0 - static_cast<int>(0.040 * R) > 0 &&
                         s1 + w < sourceSamples;
    const auto median = [&](long long from, long long to) {
      std::vector<double> levels;
      for (long long q = from; q < to; q += step)
        levels.push_back(level(q));
      std::sort(levels.begin(), levels.end());
      return levels.empty() ? -1.0e9 : levels[levels.size() / 2];
    };
    // Rule 36. A tick where the span starts is not the burst: the mouth
    // closing, 4 to 12 ms of it, then the closure, then the burst 52 to 68
    // ms in. Taken for the burst, the span played at rate 1 from it and the
    // burst came 0.4 of that early (晚餐歌 0:20.441 at 1.40x, 24 ms, 41 dB
    // over the recording from 2 kHz; 六等星 2:47.166). A tick: from 20 to 40
    // ms after it the highs are 12 dB or more under its loudest ms; the
    // burst after it rises as a burst does, and the 5 to 20 ms after that
    // are 20 dB or more over what follows the tick.
    bool tick = false;
    const bool atStart = mayTrim && rises(s0 - static_cast<int>(0.010 * R), s0 + static_cast<int>(0.020 * R), inWindow) >= 19.95;
    if (kATickIsNoBurst && atStart && inWindow >= 0 && inWindow + static_cast<int>(0.060 * R) < s1)
    {
      double peak = -1.0e9;
      for (long long q = inWindow; q < inWindow + static_cast<int>(0.005 * R); q += step)
        peak = std::max(peak, level(q));
      const double after = median(inWindow + static_cast<int>(0.020 * R), inWindow + static_cast<int>(0.040 * R));
      long long later = -1;
      if (after <= peak - 12.0 &&
          rises(inWindow + static_cast<int>(0.020 * R), s1 - static_cast<int>(0.020 * R), later) >= 19.95 && later >= 0 &&
          median(later + static_cast<int>(0.005 * R), later + static_cast<int>(0.020 * R)) >= after + 20.0)
        tick = true;
    }
    if (mayTrim && (tick || !atStart) &&
        rises(tick ? inWindow + static_cast<int>(0.020 * R) : s0 + static_cast<int>(0.020 * R),
              tick ? s1 - static_cast<int>(0.020 * R)
                   : std::min(s1 - static_cast<int>(0.020 * R), s0 + static_cast<long long>(0.060 * R)),
              burst) >= 19.95 &&
        burst >= 0)
    {
      std::vector<double> before;
      for (long long q = burst - static_cast<int>(0.025 * R); q < burst - 2 * w; q += step)
        before.push_back(level(q));
      std::sort(before.begin(), before.end());
      double peak = -1.0e9;
      for (long long q = burst; q < burst + static_cast<int>(0.005 * R); q += step)
        peak = std::max(peak, level(q));
      if (!before.empty() && before[before.size() / 2] - peak <= -19.95)
      {
        const int start = static_cast<int>(std::llround(timelineAt(static_cast<double>(burst - static_cast<int>(0.005 * R)))));
        if (start > span.start && start < span.end)
        {
          span.sourceFrame += static_cast<int>((sourceAt(start) - s0) / 256);
          span.start = start;
        }
      }
    }
    trimmed.push_back(span);
  }
  std::vector<Span> noise;
  std::vector<Span> quietAfter; // the quiet after a sound, left to the run
  std::vector<char> follows; // follows the part before it without a gap
  {
    const int w30 = static_cast<int>(0.030 * R), w10 = static_cast<int>(0.010 * R);
    const int least = static_cast<int>(0.060 * R), step = std::max(1, static_cast<int>(0.001 * R));
    const auto level = [&](long long from, long long to) {
      double e = 0.0;
      for (long long k = from; k < to; ++k)
        e += static_cast<double>(src(k)) * src(k);
      return 10.0 * std::log10(e / std::max<long long>(1, to - from) + 1.0e-14);
    };
    std::vector<long long> fellAt; // the cuts where a sound ends
    const std::function<void(long long, long long, std::vector<long long> &)> cut =
        [&](long long s0, long long s1, std::vector<long long> &at) {
          double most = 12.0;
          long long rise = -1;
          bool falls = false;
          for (long long c = s0 + std::max(least, w30); c + std::max(least, w30) <= s1; c += step)
          {
            const double d = level(c, c + w30) - level(c - w30, c);
            if (d >= most)
            {
              most = d;
              rise = c;
              falls = false;
            }
            else if (kCutWhereItEnds && -d >= most)
            {
              most = -d;
              rise = c;
              falls = true;
            }
          }
          // (Rule 36: where none is found with 60 ms either side, a sound's end.)
          const long long soundLeast = static_cast<long long>(0.040 * R);
          const bool shortSound = kCutOffAShortSound && rise < 0;
          if (shortSound)
            for (long long c = s0 + soundLeast; c + w30 <= s1; c += step)
            {
              const double d = level(c - w30, c) - level(c, c + w30);
              if (d >= most)
              {
                most = d;
                rise = c;
                falls = true;
              }
            }
          if (rise < 0)
            return;
          long long quiet = rise;
          double low = 1.0e9;
          // (Where the first ends: the quietest 10 ms of the 40 ms after.)
          const long long lookFrom = falls ? std::max(s0 + (shortSound ? soundLeast : least), rise)
                                           : std::max(s0 + least, rise - w30 - w10);
          const long long lookTo = falls ? rise + w30 + w10 : rise;
          for (long long c = lookFrom; c <= lookTo && c + (shortSound ? w30 : least) <= s1; c += step)
          {
            const double l = level(c - w10 / 2, c + w10 / 2);
            if (l < low)
            {
              low = l;
              quiet = c;
            }
          }
          // (Where a sound ends, the first 10 ms within 3 dB of that: what is
          // between its end and the cut plays at rate 1, the end late by
          // 0.29 of it at 1.40x.)
          if (falls)
            for (long long c = lookFrom; c < quiet; c += step)
              if (level(c - w10 / 2, c + w10 / 2) <= low + 3.0)
              {
                quiet = c;
                break;
              }
          // (Rule 36: a short sound is cut off only from the quiet after it,
          // 20 dB or more under its loudest 10 ms - what is left to the run.
          // Cut off from more noise, a breath that was made again on the
          // map came out off it: 煙幕 4:58.509, 晚餐歌 3:09.555.)
          if (shortSound)
          {
            double loudest = -1.0e9;
            for (long long c = s0; c + w10 <= quiet; c += step)
              loudest = std::max(loudest, level(c, c + w10));
            if (level(quiet, quiet + w30) > loudest - kQuietAfter)
              return;
            // (... and the quiet lasts to within 60 ms of the span's end:
            // nothing after it is a span again. 煙幕 5:17.676: 8 ms of
            // quiet, then 249 ms of breath made again off the map.)
            for (long long c = quiet + step; c + w30 <= s1; c += step)
              if (level(c, c + w30) > loudest - kQuietAfter)
              {
                if (s1 - c >= least)
                  return;
                break;
              }
          }
          cut(s0, quiet, at);
          at.push_back(quiet);
          if (falls)
            fellAt.push_back(quiet);
          cut(quiet, s1, at);
        };
    for (const auto &span : trimmed)
    {
      std::vector<long long> at;
      const long long s0 = sourceAt(span.start), s1 = sourceAt(span.end);
      if (span.end - span.start > s1 - s0 && s0 - w30 > 0 && s1 + w30 < sourceSamples)
        cut(s0, s1, at);
      // A part before a cut is a sound of its own if it lasts: 10 ms within
      // 20 dB of its loudest, starting anywhere over 40 ms or more. A vowel's last 60 - 70 ms dying into the quiet is not: cut
      // off, its gap was made again as noise where the recording has none
      // (煙幕 2:00.873 and 4:34.668 at 1.40x, the user, 2026-12-11). It stays
      // with the sound after it.
      {
        std::vector<long long> kept;
        long long before = s0;
        for (const long long q : at)
        {
          double most = -1.0e9;
          std::vector<double> levels;
          for (long long c = before; c + w10 <= q; c += step)
          {
            levels.push_back(level(c, c + w10));
            most = std::max(most, levels.back());
          }
          long long held = 0;
          for (const double l : levels)
            held += l >= most - 20.0 ? step : 0;
          if (held < static_cast<int>(0.040 * R))
            continue;
          kept.push_back(q);
          before = q;
        }
        at = kept;
      }
      // What is left where a sound ended, its first 30 ms 20 dB or more
      // under the sound's loudest 10 ms, is the quiet after the sound and no
      // noise to make again: taken for a span, the closure after an "s" was
      // filled with noise over the recording's (晚餐歌 0:21.694, 1:21.442,
      // 3:57.418 at 1.40x, 2026-12-12), and 37 ms of quiet with the first 30
      // ms of the next word, lows where the recording has none (3:52.740).
      // It is left to the run.
      int from = span.start;
      bool endedBefore = false, leftOut = false;
      double loudest = -1.0e9;
      const auto part = [&](int to) {
        std::vector<double> levels;
        for (long long c = sourceAt(from); c + w10 <= sourceAt(to); c += 5 * step)
          levels.push_back(level(c, c + w10));
        std::sort(levels.begin(), levels.end());
        if (endedBefore && level(sourceAt(from), sourceAt(from) + w30) <= loudest - kQuietAfter)
        {
          // Rule 32. The quiet lasts while it is quiet: a breath 43 ms after
          // an "s", too near its end to be cut off (each part 60 ms or
          // longer), was left to the run with the quiet, its first 25 ms 8
          // to 11 dB under the recording (晚餐歌 1:29.100 at 1.40x, "吸氣被
          // 切一刀", the user, 2026-12-12). From the first 30 ms that are no
          // longer 20 dB under the sound before, what is left is a span
          // again if it is 60 ms or longer: cut at the quietest 10 ms of the
          // 40 ms before the sound in it.
          const long long sFrom = sourceAt(from), sTo = sourceAt(to);
          int until = to;
          if (kQuietEndsWhereItEnds)
            for (long long c = sFrom + step; c + w30 <= sTo; c += step)
              if (level(c, c + w30) > loudest - kQuietAfter)
              {
                long long quiet = c;
                double low = 1.0e9;
                for (long long k = std::max(sFrom + w10 / 2, c - w10); k <= c + w30; k += step)
                  if (level(k - w10 / 2, k + w10 / 2) < low)
                  {
                    low = level(k - w10 / 2, k + w10 / 2);
                    quiet = k;
                  }
                const int t = static_cast<int>(std::llround(timelineAt(static_cast<double>(quiet))));
                if (sTo - quiet >= least && t > from && t < to)
                  until = t;
                break;
              }
          leftOut = true;
          quietAfter.push_back({from, until, span.sourceFrame});
          say("quiet " + clock(from / R) + " to " + clock(until / R) + " after a sound, left to the run");
          if (until < to)
          {
            noise.push_back({until, to, span.sourceFrame + static_cast<int>((sourceAt(until) - s0) / 256)});
            follows.push_back(false);
            leftOut = false;
            levels.clear();
            for (long long c = sourceAt(until); c + w10 <= sTo; c += 5 * step)
              levels.push_back(level(c, c + w10));
            std::sort(levels.begin(), levels.end());
          }
        }
        else
        {
          noise.push_back({from, to, span.sourceFrame + static_cast<int>((sourceAt(from) - s0) / 256)});
          follows.push_back(from != span.start && !leftOut);
          leftOut = false;
        }
        loudest = levels.empty() ? -1.0e9 : levels.back();
      };
      for (const long long q : at)
      {
        const int t = static_cast<int>(std::llround(timelineAt(static_cast<double>(q))));
        if (t - from < w30 || span.end - t < w30)
          continue;
        part(t);
        from = t;
        endedBefore = std::find(fellAt.begin(), fellAt.end(), q) != fellAt.end();
      }
      part(span.end);
    }
  }

  // The run as rendered, where the fills below change it: read back by the
  // fades and the onsets (the run before any of this).
  struct Saved
  {
    long long from = 0;
    std::vector<float> samples;
  };
  std::vector<Saved> saved;
  for (const auto &span : noise)
  {
    const long long from = std::max<long long>(first, span.start - F - static_cast<int>(0.035 * R));
    const long long to = std::min<long long>(last, span.end + F + static_cast<int>(0.120 * R));
    if (to <= from)
      continue;
    if (!saved.empty() && from < saved.back().from + static_cast<long long>(saved.back().samples.size()))
    {
      auto &back = saved.back();
      for (long long t = back.from + static_cast<long long>(back.samples.size()); t < to; ++t)
        back.samples.push_back(rendered[t - first]);
      continue;
    }
    saved.push_back({from, std::vector<float>(rendered + (from - first), rendered + (to - first))});
  }
  const auto asRendered = [&](long long t) -> double {
    if (t < first || t >= last)
      return 0.0;
    auto it = std::upper_bound(saved.begin(), saved.end(), t,
                               [](long long v, const Saved &s) { return v < s.from; });
    if (it != saved.begin())
    {
      --it;
      if (t < it->from + static_cast<long long>(it->samples.size()))
        return it->samples[static_cast<size_t>(t - it->from)];
    }
    return rendered[t - first];
  };
  const auto put = [&](long long t, double v) { rendered[t - first] = static_cast<float>(v); };
  using Wave = std::function<double(long long)>;
  // How periodic `s` is over `n` from `from`: the most it is like itself 1.7
  // to 13 ms on (1 a steady voice, a noise 0.3 to 0.4).
  const auto periodic = [&](const Wave &s, long long from, long long n) {
    double most = 0.0;
    for (int lag = static_cast<int>(R / 600.0); lag < static_cast<int>(R / 75.0); ++lag)
    {
      double e0 = 1.0e-20, e1 = 1.0e-20, c = 0.0;
      for (long long x = from; x < from + n; x += 2)
      {
        const double u = s(x), v = s(x + lag);
        e0 += u * u;
        e1 += v * v;
        c += u * v;
      }
      most = std::max(most, c / std::sqrt(e0 * e1));
    }
    return most;
  };
  // Rule 31. A voice faded into another wave of itself. The run is not the
  // recording's wave: where it is steady the two are 0.5 to 0.75 alike at the
  // best place within a period (晚餐歌 at 1.40x, 7 vowels, every 10 ms of
  // their first 200), each harmonic in a phase of its own. Faded across each
  // other sample by sample, the harmonics out of step cancel half way: at
  // 3:13.812 the two were 0.78 alike and what is over 4.5 kHz dipped 7 to 10
  // dB for 8 ms - the break across the harmonics the user saw in RX (2026-
  // 12-12), at a hand-back that was placed as well as it can be. So in a
  // voice the fade is made in each frequency of a short transform: its level
  // from the one's to the other's, its phase turned from the one's to the
  // other's the short way (each peak with its cells, and on from frame to
  // frame), so nothing cancels. Frames of 20 ms or more, 8 to a frame; what
  // comes out is `a` until half a frame before the fade and `b` from half a
  // frame after it.
  struct Joined
  {
    long long from = 0;
    std::vector<double> samples;
    bool holds(long long x) const { return x >= from && x < from + static_cast<long long>(samples.size()); }
    double at(long long x) const { return samples[static_cast<size_t>(x - from)]; }
  };
  constexpr bool kJoinInEachFrequency = true;
  constexpr bool kHandBackWhereTheRunHasEnded = true;
  constexpr bool kToTheRecordingsOwnQuiet = true;
  constexpr bool kOnlyTheQuietOnTheMap = true;
  constexpr bool kLongOver = true;
  constexpr bool kCheckAgainstTheMap = true;
  constexpr bool kTheJoinsOwnLevel = true;
  constexpr bool kHalveWhatIsOff = true;
  constexpr double kHalvesNearerBy = 0.8; // of how far off the map the run is: kept under this
  constexpr double kHeardBand = -72.0; // dB in a band: under it nothing is told
  constexpr bool kAheadOfTheNextSound = true;
  const int joinSize = 1 << bitLength(static_cast<long long>(0.020 * R) - 1), joinHalf = joinSize / 2;
  // Over one frame's length: every sample of a fade is in frames from all
  // over it when it is shorter, their phases up to all of the turn apart.
  constexpr int kJoinFrames = 1;
  const long long joinLength = static_cast<long long>(kJoinFrames) * joinSize;
  const auto join = [&](long long x0, long long length, const Wave &a, const Wave &b) {
    const int N = joinSize, hop = N / 8, bins = N / 2 + 1;
    Joined joined;
    joined.from = x0 - joinHalf;
    joined.samples.assign(static_cast<size_t>(length + 2 * joinHalf), 0.0);
    std::vector<double> window(static_cast<size_t>(N)), turn(static_cast<size_t>(bins), 0.0), d(static_cast<size_t>(bins)),
        level(static_cast<size_t>(bins));
    for (int k = 0; k < N; ++k)
      window[static_cast<size_t>(k)] = 0.5 - 0.5 * std::cos(2.0 * kPi * k / N); // (its square, 8 to a frame, adds up to 3)
    const auto wrap = [](double x) { return x - 2.0 * kPi * std::floor(x / (2.0 * kPi) + 0.5); };
    bool turned = false;
    std::vector<Complex> A(static_cast<size_t>(N)), B(static_cast<size_t>(N)), Y;
    for (long long c = x0 - N + hop; c < x0 + length + N; c += hop)
    {
      const double v = std::clamp(static_cast<double>(c - x0) / static_cast<double>(length), 0.0, 1.0);
      const long long s = c - joinHalf;
      if (v < 1.0)
      {
        for (int k = 0; k < N; ++k)
          A[static_cast<size_t>(k)] = a(s + k) * window[static_cast<size_t>(k)];
        fft(A, false);
      }
      if (v > 0.0)
      {
        for (int k = 0; k < N; ++k)
          B[static_cast<size_t>(k)] = b(s + k) * window[static_cast<size_t>(k)];
        fft(B, false);
      }
      if (v <= 0.0)
        Y = A;
      else if (v >= 1.0)
        Y = B;
      else
      {
        for (int k = 0; k < bins; ++k)
        {
          const size_t n = static_cast<size_t>(k);
          d[n] = std::arg(B[n] * std::conj(A[n]));
          level[n] = std::abs(A[n]) + std::abs(B[n]);
        }
        // Each peak turns the short way, and on from where it had turned to
        // in the frame before; its cells turn with it, all by as much (each
        // by its own, the skirts of a tone - a phase of their own, 60 dB
        // under it - came out as a hiss: a 220 Hz hum's -95 dB over 2 kHz
        // became -90).
        {
          const std::vector<double> own(d);
          for (int k = 0; k < bins; ++k)
          {
            int peak = k;
            while (peak + 1 < bins && level[static_cast<size_t>(peak + 1)] > level[static_cast<size_t>(peak)])
              ++peak;
            while (peak > 0 && level[static_cast<size_t>(peak - 1)] > level[static_cast<size_t>(peak)])
              --peak;
            const size_t at = static_cast<size_t>(peak);
            d[static_cast<size_t>(k)] = turned ? turn[at] + wrap(own[at] - turn[at]) : own[at];
          }
        }
        turn = d;
        turned = true;
        Y.assign(static_cast<size_t>(N), 0.0);
        for (int k = 1; k < N / 2; ++k)
        {
          const size_t n = static_cast<size_t>(k);
          Y[n] = std::polar((1.0 - v) * std::abs(A[n]) + v * std::abs(B[n]), std::arg(A[n]) + v * d[n]);
          Y[static_cast<size_t>(N - k)] = std::conj(Y[n]);
        }
        Y[0] = (1.0 - v) * A[0] + v * B[0];
        Y[static_cast<size_t>(N / 2)] = (1.0 - v) * A[static_cast<size_t>(N / 2)] + v * B[static_cast<size_t>(N / 2)];
      }
      fft(Y, true);
      for (int k = 0; k < N; ++k)
        if (joined.holds(s + k))
          joined.samples[static_cast<size_t>(s + k - joined.from)] += Y[static_cast<size_t>(k)].real() * window[static_cast<size_t>(k)] / 3.0;
    }
    return joined;
  };
  // Whether a fade over `length` from `x0` is to be made so: a voice there
  // (`voice`), and all it reads inside the run.
  const auto joins = [&](long long x0, long long length, const Wave &voice) {
    return kJoinInEachFrequency && inside(x0 - 3 * joinHalf, x0 + length + 3 * joinHalf) &&
           periodic(voice, x0 + length / 2 - std::max<long long>(length, 2 * F) / 2, std::max<long long>(length, 2 * F)) >= 0.6;
  };
  // A seam (Report::Seam): `a` fades into `b` over `length` from `x0`;
  // `voice` is what is heard there, read for how periodic it is, and `mix`
  // what is played (none: the two faded sample by sample).
  const bool tellSeams = report != nullptr || logging();
  const auto seam = [&](const char *kind, long long x0, long long length, const Wave &a, const Wave &b, const Wave &voice,
                        const Joined *mix = nullptr) {
    if (!tellSeams)
      return;
    const long long n = std::max<long long>(length, 2 * F), from = x0 + length / 2 - n / 2;
    double ea = 1.0e-20, eb = 1.0e-20, ab = 0.0;
    for (long long x = from; x < from + n; ++x)
    {
      const double u = a(x), v = b(x);
      ea += u * u;
      eb += v * v;
      ab += u * v;
    }
    // What the fade loses: band by band, what is played half way against
    // the quieter of the two there (bands within 30 dB of the loudest).
    const int size = 1 << bitLength(n - 1);
    std::vector<Complex> fa(static_cast<size_t>(size), 0.0), fb(fa), fm(fa);
    const bool joined = mix != nullptr && !mix->samples.empty();
    for (long long k = 0; k < n; ++k)
    {
      const double hann = 0.5 - 0.5 * std::cos(2.0 * kPi * (static_cast<double>(k) + 0.5) / static_cast<double>(n));
      const long long x = from + k;
      const double v = std::clamp(static_cast<double>(x - x0) / static_cast<double>(length), 0.0, 1.0);
      fa[static_cast<size_t>(k)] = a(x) * hann;
      fb[static_cast<size_t>(k)] = b(x) * hann;
      fm[static_cast<size_t>(k)] = (joined && mix->holds(x) ? mix->at(x) : (1.0 - v) * a(x) + v * b(x)) * hann;
    }
    fft(fa, false);
    fft(fb, false);
    fft(fm, false);
    const double edges[] = {0.0, 1000.0, 2000.0, 3000.0, 4500.0, 6000.0, 8000.0};
    double least[6], played[6], most = 0.0;
    for (int band = 0; band < 6; ++band)
    {
      double sa = 1.0e-20, sb = 1.0e-20, sm = 1.0e-20;
      for (int k = static_cast<int>(edges[band] * size / R); k < static_cast<int>(edges[band + 1] * size / R) && k <= size / 2; ++k)
      {
        sa += std::norm(fa[static_cast<size_t>(k)]);
        sb += std::norm(fb[static_cast<size_t>(k)]);
        sm += std::norm(fm[static_cast<size_t>(k)]);
      }
      least[band] = std::min(sa, sb);
      played[band] = sm;
      most = std::max(most, least[band]);
    }
    double dip = 120.0;
    for (int band = 0; band < 6; ++band)
      if (least[band] >= 0.001 * most)
        dip = std::min(dip, 10.0 * std::log10(played[band] / least[band]));
    Report::Seam one;
    one.at = static_cast<int>(x0);
    one.length = static_cast<int>(length);
    one.kind = kind;
    one.alike = ab / std::sqrt(ea * eb);
    one.voiced = periodic(voice, from, n);
    one.levelDb = decibels(std::min(ea, eb) / static_cast<double>(n));
    one.dipDb = dip;
    one.joined = joined;
    if (report != nullptr)
      report->seams.push_back(one);
    char text[200];
    std::snprintf(text, sizeof text, "seam %s %s alike %+.2f voiced %.2f level %.0f dB dip %+.1f dB%s", clock(x0 / R).c_str(), kind,
                  one.alike, one.voiced, one.levelDb, one.dipDb, joined ? " joined" : "");
    say(text);
  };

  // 1 and 3: the noise spans. What takes the run's place over a span is
  // made from the recording, by where the span lies on both sides of the map,
  // and nothing else: kept (Memo) and taken again while those stay, so a drag
  // makes again only the spans it moves (making the gap of every breath
  // again took 1.57 s of 少女レイ's 187 s at 1.30x). Only the fades into and
  // out of the run, which read it, are done again every time.
  struct Typed
  {
    Span span;
    long long s0 = 0, s1 = 0;
    NoiseType type = NoiseType::Other;
    bool stretched = false, filled = false;
    long long gapFrom = 0, gapTo = 0; // the gap a breath leaves, made again with its margins
    long long handBack = -1;          // past an onset after the span (3)
    long long handBackLag = 0;
    long long handedBack = 0; // where its fill ends (past the span's end: played on into the quiet, rule 32)
    int handBackBeats = -1;
    std::string note; // (the log)
  };
  std::vector<Typed> typed;
  const int window = colourWindow(R);
  const int halfWindow = window / 2;
  const int kLo = static_cast<int>(std::ceil(560.0 * window / R));
  const int kHi = static_cast<int>(std::floor(18700.0 * window / R));
  const auto logSpectrum = [&](long long a, long long b) {
    const auto p = powerSpectrum(src, a - halfWindow, b + halfWindow, window);
    std::vector<double> out;
    for (int k = kLo; k <= kHi && k < window; ++k)
      out.push_back(decibels(p[static_cast<size_t>(k)]));
    return out;
  };

  // 1. A plosive: the recording at rate 1, then the shaped noise.
  const auto plosive = [&](Memo::Item &item, int sourceFrame) {
    const long long t0 = item.t0, t1 = item.t1, s0 = item.s0, s1 = item.s1;
    if (s0 - static_cast<int>(0.040 * R) < 1 || s1 + window >= sourceSamples)
      return false;
    const long long off = t0 - s0;
    long long fs = s1 - static_cast<int>(0.015 * R);
    // Rule 45. Where the recording is left for the noise it has not started
    // to die away: the 10 ms the fade plays are within 3 dB of the 18 ms the
    // noise is made of, by the highs. A "chi" 86 ms long was dying from 25
    // ms before its end: played at rate 1 to 15 ms before it, the last of
    // that was 8 dB down over 8 kHz, and the noise after it, made of the 18
    // ms before, was up again - a dark line 12 ms wide in the middle of the
    // consonant (晚餐歌 0:30.700 at 1.40x, the user, 2026-12-15: "中間有剪貼
    // 痕跡一條 gap"). Left earlier, at the end of the level it held: the
    // latest place before that with the 18 ms before it at the level of the
    // 18 before those (within 2 dB). An aspiration that dies away all along
    // (5 dB in 18 ms) has no such place and is left where it was.
    if (std::getenv("PITCHNET_PLOSIVE_LEFT_LATE") == nullptr)
    {
      const long long w18 = static_cast<long long>(0.018 * R), step = std::max<long long>(1, static_cast<long long>(0.001 * R));
      const auto holds = [&](long long c) { return 2.0 * highs(src, c - F, c + F) / (2 * F) >= highs(src, c - w18, c) / w18; };
      const auto level = [&](long long c) {
        const double a = highs(src, c - 2 * w18, c - w18), b = highs(src, c - w18, c);
        return a <= 1.58 * b && b <= 1.58 * a;
      };
      if (!holds(fs))
        for (long long c = fs - step; c - 2 * w18 >= s0; c -= step)
          if (holds(c) && level(c))
          {
            say("plosive " + clock(t0 / R) + " left " + std::to_string((fs - c) * 1000 / static_cast<long long>(R)) + " ms earlier");
            fs = c;
            break;
          }
    }
    long long fa = fs + off;
    if (t1 - fa < static_cast<int>(0.010 * R))
      fa = t1 - static_cast<int>(0.010 * R);
    const long long la = fs - static_cast<int>(0.018 * R), lb = fs;
    const long long ra = s1 - static_cast<int>(0.010 * R), rb = s1;
    const int need = static_cast<int>(t1 - t0);
    const auto zl = shapedNoise(powerSpectrum(src, la - halfWindow, lb + halfWindow, window),
                                seedOf(settings.seed, sourceFrame, 1), rmsOf(src, la, lb), need);
    const auto zr = shapedNoise(powerSpectrum(src, ra - halfWindow, rb + halfWindow, window),
                                seedOf(settings.seed, sourceFrame, 2), rmsOf(src, ra, rb), need);
    const long long lead = std::max<long long>(500, F);
    item.target.resize(static_cast<size_t>(t1 - t0 + 2 * F));
    for (long long x = t0 - F; x < t1 + F; ++x)
    {
      const double r = src(x - off);
      double v = r;
      if (x >= t0 + F)
      {
        const double w = std::clamp(static_cast<double>(x - fa) / std::max<long long>(1, t1 - fa), 0.0, 1.0);
        const size_t i = static_cast<size_t>(lead + x - t0);
        const double z = std::sqrt(1.0 - w) * zl[i] + std::sqrt(w) * zr[i];
        if (x >= fa + F)
          v = z;
        else if (x >= fa - F)
        {
          const double u = static_cast<double>(x - (fa - F)) / (2 * F);
          v = std::cos(u * kPi / 2) * r + std::sin(u * kPi / 2) * z;
        }
      }
      item.target[static_cast<size_t>(x - (t0 - F))] = static_cast<float>(v);
    }
    item.equalPowerOut = true; // noise into the run: they add in power
    return true;
  };

  const int lagLow = static_cast<int>(R / 600.0), lagHigh = static_cast<int>(R / 75.0);
  // The period at `q` of the recording and how far apart it and the
  // one before are (0 the same, 1 as two noises), within `near` of
  // `guess` when there is one.
  // The period at `q` of the recording, as a lag: how far on it is
  // like itself, and how far apart the two are (0 the same, 1 as two
  // noises); within 12% of `guess` when there is one.
  const auto periodOf = [&](long long q, int guess, double &apart) {
    int from = lagLow, to = lagHigh;
    if (guess > 0)
    {
      from = std::max(lagLow, static_cast<int>(guess * 0.88));
      to = std::max(from, static_cast<int>(guess * 1.12) + 1);
    }
    // Any wave is like itself a little further on: a period is where
    // it is more like itself than a little before or after, and of
    // those the shortest that is about as near as the nearest (twice
    // the period is as near as the period).
    std::vector<double> far(static_cast<size_t>(to - from + 3), 2.0);
    for (int lag = from - 1; lag <= to + 1; ++lag)
    {
      double ea = 1.0e-12, eb = 1.0e-12, ed = 0.0;
      for (long long k = 0; k < 2 * F; k += 2)
      {
        const double u = src(q + k), v = src(q + k + lag);
        ea += u * u;
        eb += v * v;
        ed += (u - v) * (u - v);
      }
      if (ea <= 3.98 * eb && eb <= 3.98 * ea)
        far[static_cast<size_t>(lag - from + 1)] = ed / (ea + eb);
    }
    double nearest = 2.0;
    for (int lag = from; lag <= to; ++lag)
    {
      const size_t n = static_cast<size_t>(lag - from + 1);
      if (far[n] < far[n - 1] && far[n] <= far[n + 1])
        nearest = std::min(nearest, far[n]);
    }
    apart = 2.0;
    for (int lag = from; lag <= to; ++lag)
    {
      const size_t n = static_cast<size_t>(lag - from + 1);
      if (far[n] < far[n - 1] && far[n] <= far[n + 1] && far[n] <= nearest + 0.05)
      {
        apart = far[n];
        return lag;
      }
    }
    return 0;
  };
  // Where a voice starts in the recording, from `from` to `to`, and its
  // period there (-1: none).
  const auto voiceFrom = [&](long long from, long long to, int &period) -> long long {
    const int half = std::max(2, static_cast<int>(0.0005 * R));
    for (long long q = from; q < to; q += half)
    {
      double apart = 2.0;
      const int lag = periodOf(q, 0, apart);
      if (lag > 0 && apart < 0.15)
      {
        period = lag;
        return q;
      }
    }
    return -1;
  };
  // Rule 30. A copy of the recording at rate 1 that goes on into a voice
  // stays on the map a beat at a time. It runs ahead of the map by 0.29 of
  // what it plays at 1.40x - one period of the voice every 3.4 - and each
  // time it is a period ahead it plays one beat twice, faded into the one
  // before it: two beats next to each other are one wave, where the same 12
  // to 17 ms dropped at once, or two and three periods at a time (rule 28),
  // land on the vowel as it was three beats earlier, of another colour - a
  // seam across every harmonic where the copy dropped (晚餐歌 at 1.40x, the
  // user in RX, 2026-12-12: 0:48.669 dropped 16.9 ms at once, 3:01.977 11.3
  // ms in one), heard as the onset twice. The hand-back is one where the run
  // is the recording's own wave: of the recording within half a period of
  // where the map has it, the place nearest the run there (the run's phase
  // is its own, not the map's: on the map the two were 0.25 to 3.6 of the
  // level apart), and of those hand-backs one that leaves the voice's start
  // on the map after whole periods.
  //
  // The voice starts at `voiceAt` of the recording, of `period`, and is to
  // play `wanted` behind it; hand-backs from `hFrom` to `hTo`, none within
  // 10 ms of `hLimit`, and no drop before `notBefore` or within `lead` of
  // the hand-back (where the copy's fade into the run starts before it).
  // How far off the map a copy is at its furthest: at its onset `T`, before
  // and after each drop.
  const auto farthest = [&](long long T, long long shift, const std::vector<long long> &at, const std::vector<long long> &by) {
    long long behind = shift, most = std::llabs(T - behind - sourceAt(static_cast<double>(T)));
    for (size_t j = 0; j < at.size(); ++j)
    {
      most = std::max(most, std::llabs(at[j] - behind - sourceAt(static_cast<double>(at[j]))));
      behind += by[j];
      most = std::max(most, std::llabs(at[j] - behind - sourceAt(static_cast<double>(at[j]))));
    }
    return most;
  };
  struct Beats
  {
    bool held = false;
    long long h = 0, q = 0, shift = 0; // the hand-back, the recording there, and how far behind the copy starts
    std::vector<long long> at, by;     // the drops: where, and how far each
    double ratio = 0.0;                // how far the two are apart at the hand-back, of the level
    std::string note;                  // (the log: why none held)
  };
  constexpr bool kBeatAtATime = true;
  constexpr bool kAlignTheFundamental = true;
  constexpr bool kTheShortestPeriod = true;
  constexpr double kLateWeighs = 1.0;
  const auto beatAtATime = [&](long long voiceAt, int period, long long wanted, long long hFrom, long long hTo,
                               long long hLimit, long long notBefore, long long lead, int mode = 0) {
    // mode 1: only what is held to the seams' measure; 2: as before rule 45;
    // 3 (rule 46): as 1 and further - every hand-back that has the room is
    // tried, the earliest first, not the 12 nearest; they are looked for as
    // far on as the voice goes (`hTo` the end of the run: until the
    // recording has had no period for 20 ms); the voice's period is
    // followed from one hand-back to the next, not kept within 12% of the
    // one it started with; and a drop goes wherever between its neighbours
    // the two beats are alike, nearest its even place, not only about that
    // place.
    const bool further = mode == 3;
    const bool onlyHeld = mode == 1 || further;
    int tracked = period;
    Beats beats;
    if (!kBeatAtATime)
      return beats;
    const int ms = std::max(4, static_cast<int>(0.001 * R));
    struct Place
    {
      double cost, ratio;
      long long h, q;
      int period;
    };
    std::vector<Place> places;
    int seen = 0, aperiodic = 0, levelsApart = 0, early = 0, noRoom = 0, noJoin = 0, dropsApart = 0, offTheMap = 0;
    const int hStep = std::max(1, static_cast<int>(std::lround(0.0005 * R)));
    long long periodicAt = -1, mostLate = 0;
    for (long long h = std::max(hFrom, voiceAt + wanted + 2 * period); h < hTo; h += hStep)
    {
      if (h + 2 * F >= hLimit || !inside(h - F, h + 2 * F))
        break;
      if (further && h - (periodicAt >= 0 ? periodicAt : hFrom) > static_cast<long long>((periodicAt >= 0 ? 0.020 : 0.060) * R))
        break;
      const long long qq = sourceAt(static_cast<double>(h));
      double far = 2.0;
      int per = periodOf(qq, further ? tracked : period, far);
      // (Mode 3: where the voice has not the period it was found with - the
      // first found at an onset can be a resonance's, 1.7 ms before a voice
      // of 4 - its own, whatever it is.)
      if (further && (per <= 0 || far >= 0.15))
        per = periodOf(qq, 0, far);
      ++seen;
      if (per <= 0 || far >= 0.15)
      {
        ++aperiodic;
        continue;
      }
      tracked = per;
      periodicAt = h;
      // (Rule 34) Nearest in the voice's fundamental: each of the two as its
      // mean over half a period (nothing left of the even harmonics, a third
      // of the third). The run is not one wave of the recording: its
      // fundamental was 1.4 ms behind what it has from 400 Hz up (煙幕
      // 1:00.410 at 1.40x: 80 to 400 Hz most like the recording 1.40 ms
      // late, 0.4 of a period; 400 to 3000 Hz 0.17 ms early), and of all of
      // it the two places were as near (0.67 and 0.60 alike). Handed back at
      // the other, the fundamental turned 0.4 of a period in the 21 ms of
      // the join - one beat 6.1 ms long among beats of 3.75 ms, heard as a
      // catch under 1 kHz with nothing to see in a spectrogram ("中低頻卡了
      // 一下，但頻譜看不出來", the user, 2026-12-12). What is over the
      // fundamental the join turns each by itself, and less of its own
      // period.
      // (Rule 38) The period here may be two or three of the voice's own: it
      // is kept within 12% of the one the voice started with, and a voice
      // can start with every other beat the stronger (晚餐歌 1:15.620 at
      // 1.40x: 6.35 ms where the voice is 3.2 ms from 30 ms in). Half of
      // that is a whole period of the fundamental, and a mean over it leaves
      // nothing of the fundamental to place by: the hand-back went where
      // the two were 0.45 of a period apart (one beat 4.65 ms among beats of
      // 3.2 ms, found by the whole-song scan, catch.py). The mean is over
      // half the shortest period the recording has here.
      int fundamental = per;
      if (kTheShortestPeriod)
        for (const int part : {4, 3, 2})
        {
          double partFar = 2.0;
          const int shorter = periodOf(qq, per / part, partFar);
          if (shorter > 0 && partFar <= far + 0.05)
          {
            fundamental = shorter;
            break;
          }
        }
      const int box = kAlignTheFundamental ? std::max(2, fundamental / 2) : 1;
      std::vector<double> runLow(static_cast<size_t>(2 * F)), recLow(static_cast<size_t>(per + 2 * F + 1));
      {
        double sum = 0.0;
        for (long long k = -box / 2; k < -box / 2 + box; ++k)
          sum += asRendered(h + k);
        for (long long k = 0; k < 2 * F; ++k)
        {
          runLow[static_cast<size_t>(k)] = sum / box;
          sum += asRendered(h + k - box / 2 + box) - asRendered(h + k - box / 2);
        }
        const long long c0 = qq - per / 2;
        sum = 0.0;
        for (long long k = -box / 2; k < -box / 2 + box; ++k)
          sum += src(c0 + k);
        for (size_t k = 0; k < recLow.size(); ++k)
        {
          recLow[k] = sum / box;
          sum += src(c0 + static_cast<long long>(k) - box / 2 + box) - src(c0 + static_cast<long long>(k) - box / 2);
        }
      }
      double nearest = -1.0;
      long long q = qq;
      for (long long c = qq - per / 2; c <= qq + per / 2; ++c)
      {
        double e = 0.0, s2 = 1.0e-12, r2 = 1.0e-12;
        for (long long k = 0; k < 2 * F; k += 4)
        {
          const double u = runLow[static_cast<size_t>(k)], v = recLow[static_cast<size_t>(c - (qq - per / 2) + k)];
          e += (u - v) * (u - v);
          s2 += v * v;
          r2 += u * u;
        }
        if (s2 > 3.98 * r2 || r2 > 3.98 * s2)
          continue;
        if (nearest < 0.0 || e / s2 < nearest)
        {
          nearest = e / s2;
          q = c;
        }
      }
      if (nearest < 0.0)
      {
        ++levelsApart;
        continue;
      }
      // Whole periods dropped, the voice starts within half a period of
      // where it is wanted, and nearer weighs as much as the two all of the
      // level apart (at a quarter of that a vowel at 180 Hz came 4 ms late
      // for a hand-back 0.70 apart, not 0.79).
      const double periods = static_cast<double>((h - q) - wanted) / per;
      if (periods < -0.5)
      {
        ++early;
        continue;
      }
      mostLate = std::max(mostLate, h - q);
      places.push_back({nearest + kLateWeighs * 2.0 * std::abs(periods - std::floor(periods + 0.5)), nearest, h, q, per});
    }
    if (!further)
      std::sort(places.begin(), places.end(), [](const Place &l, const Place &r) { return l.cost < r.cost; });
    // (Mode 3.) Whether the copy may drop a beat where it reads the recording
    // at `sx`: the period there, 0 where the two beats are not alike. Kept
    // by where it reads, every 0.5 ms: the same for every hand-back.
    const long long dropStep = std::max(1, ms / 2);
    std::vector<int> droppable, droppableFor; // by (sx - droppableFrom) / dropStep; -1 not looked at; and the period it was looked at for
    long long droppableFrom = 0;
    // The 12 nearest are tried, as they come. Before that, of all of them
    // the 12 nearest that have room for their drops, and held to what the
    // seams are judged by (0.7 alike over the fade or 10 ms, the user's ear
    // on 晚餐歌, 2026-12-12) at each drop and at a hand-back that is not
    // faded in each frequency: the 12
    // nearest of a "ga" were all hand-backs 35 to 41 ms after its onset
    // with three beats to drop in 6 ms, and none was tried that had the
    // room (晚餐歌 0:30.879 at 1.40x, its onset 8 ms late).
    const auto alike = [&](long long x0, long long length, const std::function<double(long long)> &a,
                           const std::function<double(long long)> &b) {
      const long long n = std::max<long long>(length, 2 * F), from = x0 + length / 2 - n / 2;
      double ea = 1.0e-20, eb = 1.0e-20, ab = 0.0;
      for (long long x = from; x < from + n; ++x)
      {
        const double u = a(x), v = b(x);
        ea += u * u;
        eb += v * v;
        ab += u * v;
      }
      return ab / std::sqrt(ea * eb);
    };
    // Whether the copy may drop a beat where it reads the recording at `a`:
    // how far back it then reads (the period there), 0 where what it read
    // and what it reads then are not alike - as a drop is held, 0.7 over its
    // fade or 10 ms.
    const auto dropBefore = [&](long long a, int guess) {
      const long long n = (a - droppableFrom) / dropStep;
      if (a < droppableFrom || n >= static_cast<long long>(droppable.size()))
        return 0;
      int &known = droppable[static_cast<size_t>(n)], &knownFor = droppableFor[static_cast<size_t>(n)];
      if (known < 0 || std::abs(knownFor - guess) * 16 > guess)
      {
        knownFor = guess;
        double far = 2.0;
        const int found = periodOf(a - guess, guess, far);
        // (A span's fill fades a drop over the 10 ms before it, an onset's
        // copy over the beat after: each by what its own fade crosses.)
        known = found > 0 && far < 0.15 &&
                        alike(lead > 0 ? a - 2 * F : a, lead > 0 ? 2 * F : std::min<long long>(F, found), [&](long long k) { return src(k); },
                              [&](long long k) { return src(k - found); }) >= 0.7
                    ? found
                    : 0;
      }
      return known;
    };
    const bool asBefore = mode == 2 || std::getenv("PITCHNET_BEATS_AS_BEFORE") != nullptr; // rule 44
    for (const bool strict : {true, false})
    {
    if (!strict && onlyHeld)
      break;
    if (strict && asBefore)
      continue;
    int tried = 0;
    for (size_t n = 0; n < places.size() && (strict ? further || tried < 12 : n < 12) && !beats.held; ++n)
    {
      const auto &place = places[n];
      const long long late = place.h - place.q;
      const int drops = static_cast<int>(std::floor(static_cast<double>(late - wanted) / place.period + 0.5));
      const long long from = std::max(voiceAt + wanted + period, notBefore);
      const long long to = place.h - std::min<long long>(F, place.period) - ms - lead;
      const long long gap = place.period + std::min<long long>(F, place.period) + ms;
      if (drops > 0 && (to < from || (drops > 1 && (to - from) / (drops - 1) < gap)))
      {
        noRoom += strict ? 1 : 0;
        continue;
      }
      ++tried;
      // (The hand-back as well, whichever way it is tried: one that is faded in each frequency, or the
      // two alike as they are. 晚餐歌 3:17.040 at 1.40x was neither, 0.47
      // periodic and -0.10 alike at -23 dB.)
      if (!asBefore && !joins(place.h, joinLength, [&](long long x) { return src(x - late); }) &&
          alike(place.h, 2 * F, [&](long long x) { return asRendered(x); }, [&](long long x) { return src(x - late); }) < 0.7)
      {
        ++noJoin;
        continue;
      }
      std::vector<long long> at, by;
      long long behind = late;
      int guess = place.period;
      bool held = true;
      // (Mode 3.) The drops by where the copy reads the recording, from the
      // first on: whether a beat may be dropped at a place is the
      // recording's alone, whatever is dropped before or after, and so is
      // how far back each drop reads. Each as near its even place as a beat
      // may be dropped, its fade clear of the one before and room left for
      // the ones after; as many as bring the voice's start within half a
      // period of where it is wanted. (From the hand-back backwards and each
      // about its even place only, a voice that is not one wave for its
      // first 60 ms left every hand-back: 晚餐歌 3:42.691 at 1.40x, a beat
      // could be dropped at 1243 of 1297 places and 1640 hand-backs were
      // left for one drop.)
      if (further && drops > 0)
      {
        if (droppable.empty())
        {
          droppableFrom = (from - wanted - lagHigh) / dropStep * dropStep;
          droppable.assign(static_cast<size_t>((places.back().q + lagHigh + 4 * F - droppableFrom) / dropStep + 2), -1);
          droppableFor.assign(droppable.size(), 0);
        }
        const auto onGrid = [&](long long a) { return droppableFrom + (a - droppableFrom + dropStep / 2) / dropStep * dropStep; };
        const int p = place.period;
        const long long target = late - wanted, aLow = from - wanted + p / 2 + 1 + dropStep, aHigh = to - late + p;
        held = false;
        int count = drops;
        for (int round = 0; round < 6 && count >= 1 && !held; ++round)
        {
          std::vector<long long> reads;
          std::vector<int> lags;
          long long sum = 0;
          int lagGuess = p;
          bool all = true;
          for (int j = 0; j < count && all; ++j)
          {
            const long long lo = j == 0 ? aLow : reads.back() + gap - lags.back();
            const long long hi = aHigh - static_cast<long long>(count - 1 - j) * (gap - p);
            const long long even =
                onGrid(std::clamp(count > 1 ? aLow + (aHigh - aLow) * j / (count - 1) : (aLow + aHigh) / 2, lo, std::max(lo, hi)));
            int lag = 0;
            long long a = 0;
            for (long long off = 0; lag == 0 && (even - off >= lo || even + off <= hi); off += dropStep)
              for (const long long c : {even - off, even + off})
              {
                if (c < lo || c > hi || lag != 0)
                  continue;
                if (const int known = dropBefore(c, lagGuess); known > 0)
                {
                  lag = known;
                  a = c;
                }
              }
            all = lag > 0;
            if (all)
            {
              reads.push_back(a);
              lags.push_back(lag);
              sum += lag;
              lagGuess = lag;
            }
          }
          if (!all)
            break;
          if (target - sum > p / 2 + 1)
          {
            ++count;
            continue;
          }
          if (sum - target > p / 2 + 1)
          {
            --count;
            continue;
          }
          behind = late - sum;
          long long b = behind;
          for (size_t j = 0; j < reads.size(); ++j)
          {
            at.push_back(reads[j] + b);
            by.push_back(lags[j]);
            b += lags[j];
          }
          held = at.front() >= from && at.back() <= to;
        }
      }
      else
      for (int i = drops - 1; i >= 0 && held; --i)
      {
        // Each drop where the two beats are most alike, about its even place.
        long long first = from, last = to;
        if (drops > 1)
        {
          const long long even = from + (to - from) * i / (drops - 1);
          const long long slack = std::max<long long>(0, ((to - from) / (drops - 1) - gap) / 2);
          first = std::max(from, even - slack);
          last = std::min(to, even + slack);
        }
        long long x = first;
        int lag = 0;
        double apart = 2.0;
        for (long long tryAt = first; tryAt <= last; tryAt += std::max(1, ms / 2))
        {
          double far = 2.0;
          // Before the drop the copy is `lag` less behind than after it.
          const int found = periodOf(tryAt - behind, guess, far);
          if (found > 0 && far < apart)
          {
            apart = far;
            lag = found;
            x = tryAt;
          }
        }
        held = lag > 0 && apart < 0.15;
        if (held && strict)
          held = alike(x, std::min<long long>(F, lag), [&](long long k) { return src(k - (behind - lag)); },
                       [&](long long k) { return src(k - behind); }) >= 0.7;
        at.insert(at.begin(), x);
        by.insert(by.begin(), lag);
        behind -= lag;
        guess = lag > 0 ? lag : guess;
      }
      if (!held || std::llabs(behind - wanted) > place.period / 2 + 1)
      {
        ++(held ? offTheMap : dropsApart);
        continue;
      }
      beats.held = true;
      beats.h = place.h;
      beats.q = place.q;
      beats.shift = behind;
      beats.at = at;
      beats.by = by;
      beats.ratio = place.ratio;
    }
    }
    if (!beats.held && logging())
      beats.note = " (hand-backs " + std::to_string(seen) + ": not periodic " + std::to_string(aperiodic) + ", levels apart " +
                   std::to_string(levelsApart) + ", early " + std::to_string(early) + "; of " + std::to_string(places.size()) +
                   " no room " + std::to_string(noRoom) + ", no join " + std::to_string(noJoin) + ", drops not alike " +
                   std::to_string(dropsApart) + ", off the map " + std::to_string(offTheMap) + "; a beat may be dropped at " +
                   std::to_string(std::count_if(droppable.begin(), droppable.end(), [](int v) { return v > 0; })) + " of " +
                   std::to_string(std::count_if(droppable.begin(), droppable.end(), [](int v) { return v >= 0; })) + " places looked at)";
    return beats;
  };
  // What such a copy plays at `x`: the recording `shift` behind, and past
  // each drop that much further, one beat faded into the one before it.
  const auto playedInBeats = [&](long long x, long long shift, const std::vector<long long> &at,
                                 const std::vector<long long> &by) {
    if (at.empty() || x < at.front())
      return src(x - shift);
    long long behind = shift;
    size_t i = 0;
    while (i + 1 < at.size() && x >= at[i + 1])
      behind += by[i++];
    const double v = std::clamp(static_cast<double>(x - at[i]) / std::min<long long>(F, by[i]), 0.0, 1.0);
    return (1.0 - v) * src(x - behind) + v * src(x - behind - by[i]);
  };

  // 3. Any other noise: two halves at rate 1, the gap between them made again.
  long long nextStart = 0; // where the next span starts (a fill runs on no further)
  const auto breath = [&](Memo::Item &item, int sourceFrame) {
    const long long t0 = item.t0, t1 = item.t1, s0 = item.s0, s1 = item.s1;
    const long long L = s1 - s0;
    long long extra = (t1 - t0) - L;
    // Rule 45. Under 40 ms none was made again, and where the layer had
    // spliced such a span its splice stood: 14 to 17 ms of a "j" played
    // twice, wave for wave (晚餐歌 1:29.790 at 1.40x, the user, 2026-12-15:
    // "j 被重覆貼兩次"; 4 of that song's 12 spans of 34 ms, the other 8 the
    // layer had made again as noise and they are left as they are - made
    // again here, an affricate among them kept its ring before the burst).
    // A span that short is made again where the run plays some of it twice:
    // 8 ms of it, over its first difference, 0.9 or more like what the run
    // played 3 to 40 ms before, where the recording is nowhere 0.6 like
    // itself that far on.
    if (extra <= 0)
      return false;
    if (L < static_cast<int>(0.040 * R))
    {
      const long long W = static_cast<long long>(0.008 * R), least = static_cast<long long>(0.003 * R),
                      most = static_cast<long long>(0.040 * R), hop = std::max<long long>(1, static_cast<long long>(0.002 * R));
      const auto like = [&](const std::function<double(long long)> &wave, long long x, long long lag) {
        double ea = 1.0e-18, eb = 1.0e-18, ab = 0.0;
        for (long long k = 0; k < W; ++k)
        {
          const double u = wave(x + k) - wave(x + k - 1), v = wave(x + k - lag) - wave(x + k - lag - 1);
          ea += u * u;
          eb += v * v;
          ab += u * v;
        }
        return ea > 1.0e-9 * W && eb > 1.0e-9 * W ? ab / std::sqrt(ea * eb) : 0.0;
      };
      const std::function<double(long long)> run = [&](long long x) { return asRendered(x); };
      const std::function<double(long long)> recorded = [&](long long x) { return src(x); };
      bool twice = false;
      if (std::getenv("PITCHNET_SHORT_SPANS_AS_RENDERED") == nullptr)
        for (long long x = t0 + least; x + W <= t1 && !twice; x += hop)
          for (long long lag = least; lag <= most && x - lag >= t0 - F && !twice; ++lag)
          {
            if (like(run, x, lag) < 0.9)
              continue;
            bool own = false;
            for (long long q = s0; q + W <= s1 + lag && !own; q += hop)
              own = like(recorded, q, lag) >= 0.6;
            twice = !own;
          }
      if (!twice)
        return false;
      say("short span " + clock(t0 / R) + " played twice by the run: made again");
    }
    const int W20 = static_cast<int>(0.020 * R);
    // The join: where the 20 ms either side are most alike, in the middle half.
    long long m = s0 + L / 2;
    double best = -1.0;
    for (long long c = s0 + L / 4; c < s0 + 3 * L / 4; c += std::max(1, static_cast<int>(0.0025 * R)))
    {
      if (c - W20 - halfWindow < s0 - static_cast<int>(0.010 * R) ||
          c + W20 + halfWindow > s1 + static_cast<int>(0.010 * R))
        continue;
      const auto a = logSpectrum(c - W20, c), b = logSpectrum(c, c + W20);
      double d = 0.0;
      for (size_t k = 0; k < a.size(); ++k)
        d += (a[k] - b[k]) * (a[k] - b[k]);
      if (best < 0.0 || d < best)
      {
        best = d;
        m = c;
      }
    }
    if (best < 0.0 && L < static_cast<int>(0.040 * R))
      return false;
    // A voice starting right after the span (an "s" into "ei"): signalsmith
    // rings it back over the span's end, where the onsets (4) do not go -
    // within 60 ms of a span, and the highs of the noise hide its rise. The
    // second half then plays on at rate 1 through the onset and is handed
    // back to the run 10 to 60 ms after it, where both play the same moment
    // of the recording and differ least; the time that adds goes into the
    // gap (少女レイ 3:38.012 at 1.50x, "sei": 18 ms before the vowel 7 - 11
    // dB over the recording under 1 kHz, heard as a flam).
    long long te = t1, se = s1;
    std::vector<long long> beatAt, beatBy; // rule 30: the second half's drops in the vowel it plays on into
    {
      const int box = std::max(2, static_cast<int>(std::lround(R / 2000.0)));
      const int n = std::max(4, static_cast<int>(0.0025 * R));
      const auto under2k = [&](const auto &get, long long k, long long count) {
        double sum = 0.0, e = 0.0;
        for (long long j = k - box; j < k; ++j)
          sum += get(j);
        for (long long j = k; j < k + count; ++j)
        {
          sum += get(j) - get(j - box);
          e += (sum / box) * (sum / box);
        }
        return e / static_cast<double>(std::max<long long>(1, count));
      };
      const auto fromSource = [&](long long j) { return src(j); };
      const auto fromRun = [&](long long j) { return asRendered(j); };
      std::vector<double> tail;
      for (long long q = std::max(s0, s1 - static_cast<int>(0.020 * R)); q + n <= s1; q += std::max(1, n / 2))
        tail.push_back(decibels(under2k(fromSource, q, n)));
      long long weak = -1, strong = -1;
      if (!tail.empty() && s1 + static_cast<int>(0.050 * R) < sourceSamples)
      {
        std::sort(tail.begin(), tail.end());
        const double base = tail[tail.size() / 2];
        const int qStep = std::max(1, static_cast<int>(0.00025 * R));
        for (long long q = s1 - static_cast<int>(0.005 * R); q < s1 + static_cast<int>(0.030 * R); q += qStep)
        {
          const double level = decibels(under2k(fromSource, q, n));
          if (weak < 0 && level >= base + 6.0)
            weak = q;
          if (weak >= 0 && level >= base + 18.0)
          {
            strong = q;
            break;
          }
          if (weak >= 0 && q - weak > static_cast<int>(0.020 * R))
            weak = level >= base + 6.0 ? q : -1;
        }
      }
      if (strong > s1)
      {
        const long long T = static_cast<long long>(std::floor(timelineAt(static_cast<double>(strong))));
        const double runLevel = under2k(fromRun, t1, T - t1);
        const double idealLevel = under2k(fromSource, s1, strong - s1);
        if (T - t1 >= static_cast<int>(0.001 * R) && decibels(runLevel) - decibels(idealLevel) >= 3.0)
        {
          double bestRatio = -1.0;
          long long bestH = 0, bestQ = 0;
          const int hStep = std::max(1, static_cast<int>(std::lround(0.0005 * R)));
          for (long long h = T + static_cast<int>(0.010 * R); h < T + static_cast<int>(0.060 * R); h += hStep)
          {
            if (h + 2 * F >= nextStart || !inside(h - F, h + 2 * F))
              break;
            const long long qq = sourceAt(static_cast<double>(h));
            double e = 0.0, s2 = 1.0e-12;
            for (long long k = 0; k < 2 * F; k += 4)
            {
              const double d = asRendered(h + k) - src(qq + k);
              e += d * d;
              s2 += src(qq + k) * src(qq + k);
            }
            if (bestRatio < 0.0 || e / s2 < bestRatio)
            {
              bestRatio = e / s2;
              bestH = h;
              bestQ = qq;
            }
          }
          // (Rule 30) In a voice, the vowel it plays on into is on the map a beat at a time: as
          // it was the vowel came late by all the copy had run ahead at the
          // hand-back, up to 17 ms at 1.40x. No drop within the gap's own
          // fades (its end is not known before the drops are: taken as late
          // as it can be, the hand-back's).
          int period = 0;
          const long long voiceAt = voiceFrom(strong, strong + static_cast<int>(0.015 * R), period);
          Beats beats;
          if (voiceAt >= 0)
          {
            const long long wanted = static_cast<long long>(std::floor(timelineAt(static_cast<double>(voiceAt)))) - voiceAt;
            beats = beatAtATime(voiceAt, period, wanted, T + static_cast<int>(0.010 * R), T + static_cast<int>(0.060 * R),
                                nextStart, 0, F);
            const auto fits = [&](const Beats &b) {
              const long long gapEnd = t0 + (m - s0) + (b.shift - (t0 - s0)) + std::min<long long>(static_cast<int>(0.010 * R), L / 8) + 4 * F;
              return b.held && !(b.shift - (t0 - s0) <= extra || (!b.at.empty() && b.at.front() < gapEnd + F));
            };
            beats.held = fits(beats);
            // Rule 46. No hand-back within 60 ms with the room: the vowel
            // came as late as the copy had run ahead by its hand-back (the
            // "ta" of 六等星 1:31.070 at 1.40x, 16 ms: the furthest from the
            // recording left in the song). Looked for further, as an onset's
            // beats are, and the vowel a part of that late where the first
            // drop is far: of those the one least off the map, where that is
            // less than it was.
            if (!beats.held && std::getenv("PITCHNET_SPAN_NO_FURTHER_BEATS") == nullptr)
            {
              const bool late = bestRatio >= 0.0 && (bestH - t0) - (bestQ - s0) > extra;
              const long long lateBy = late ? std::max<long long>(0, bestH - bestQ - wanted) : 0;
              long long now = 0;
              for (int quarter = 0; quarter < (late ? 4 : 1); ++quarter)
              {
                auto trial = beatAtATime(voiceAt, period, wanted + lateBy * quarter / 4, T + static_cast<int>(0.010 * R), nextStart, nextStart, 0,
                                         F, 3);
                if (!fits(trial))
                  continue;
                const long long off = farthest(T, trial.shift, trial.at, trial.by);
                if ((late && off >= lateBy) || (beats.held && off >= now))
                  continue;
                beats = std::move(trial);
                now = off;
              }
              if (beats.held && logging())
                item.note = " [further: " + std::to_string(now * 1000 / static_cast<long long>(R)) + " ms off at most" +
                            (late ? ", " + std::to_string(lateBy * 1000 / static_cast<long long>(R)) + " late before" : "") + "]";
            }
          }
          if (beats.held)
          {
            te = beats.h;
            se = te - beats.shift;
            extra = (te - t0) - (se - s0);
            beatAt = beats.at;
            beatBy = beats.by;
            item.handBack = beats.h;
            item.handBackAt = sourceAt(static_cast<double>(beats.h));
            item.handBackLag = beats.h - beats.q;
            item.handBackBeats = static_cast<int>(beats.at.size());
            item.beatAt = beats.at;
            item.beatBy = beats.by;
          }
          else if (bestRatio >= 0.0 && (bestH - t0) - (bestQ - s0) > extra)
          {
            te = bestH;
            se = bestQ;
            extra = (te - t0) - (se - s0);
            item.handBack = bestH;
            item.handBackAt = bestQ;
            item.handBackLag = bestH - bestQ;
          }
        }
      }
    }
    item.te = te;
    const long long margin = std::min<long long>(static_cast<int>(0.010 * R), L / 8);
    const long long g0 = t0 + (m - s0), g1 = g0 + extra; // the gap
    const long long r0 = g0 - margin, r1 = g1 + margin;   // made again
    const long long A = r0 - 4 * F, B = r1 + 4 * F;
    if (m - margin - W20 - window < 1 || m + margin + W20 + window >= sourceSamples)
      return false;
    std::vector<double> mixed(static_cast<size_t>(B - A));
    for (long long x = A; x < B; ++x)
    {
      const double w = std::clamp(static_cast<double>(x - r0) / std::max<long long>(1, r1 - r0), 0.0, 1.0);
      mixed[static_cast<size_t>(x - A)] = (1.0 - w) * src(x - t0 + s0) + w * src(x - t0 - extra + s0);
    }
    const auto lo = lowBand(mixed, R);
    const auto highsOf = [&](long long from, long long to) {
      std::vector<double> seg(static_cast<size_t>(to - from));
      for (long long x = from; x < to; ++x)
        seg[static_cast<size_t>(x - from)] = src(x);
      return highBand(seg, R);
    };
    const auto lref = highsOf(m - margin - W20 - window, m - margin + window);
    const auto rref = highsOf(m + margin - window, m + margin + W20 + window);
    bool nearLeft = false, nearRight = false; // (rule 36) the join's own level and colour
    double levelL = rms(lref, static_cast<size_t>(window), static_cast<size_t>(window + W20));
    double levelR = rms(rref, static_cast<size_t>(window), static_cast<size_t>(window + W20));
    // Rule 36. The gap is the join spread out: no louder than the join. With
    // the join in a closure shorter than the 40 ms the levels are taken
    // over, they were the sounds' either side of it - the closure made again
    // as noise 32 dB over it from 1 to 2 kHz (晚餐歌 2:52.107 at 1.40x, "錯誤
    // 填補的子音", the user in RX, 2026-12-12). Where the 10 ms next to the
    // join are 6 dB or more under the 20 ms, the level and the colour are
    // theirs.
    if (kTheJoinsOwnLevel)
    {
      const size_t w5 = static_cast<size_t>(0.010 * R);
      const double nearL = rms(lref, static_cast<size_t>(window + W20) - w5, static_cast<size_t>(window + W20));
      const double nearR = rms(rref, static_cast<size_t>(window), static_cast<size_t>(window) + w5);
      // (Over 10 ms: over 5, the dip between two pulses of a creaky voice
      // was taken for a quiet and came out 12 dB under the recording for 25
      // ms, 六等星 3:06.901.)
      if (nearL < 0.5 * levelL)
      {
        levelL = nearL;
        nearLeft = true;
      }
      if (nearR < 0.5 * levelR)
      {
        levelR = nearR;
        nearRight = true;
      }
      item.ownLevel = nearLeft || nearRight;
    }
    const auto highNoise = [&](const std::vector<double> &power, std::uint32_t seed, double level) {
      const auto z = shapedNoise(power, seed, 1.0, static_cast<int>(B - A + 2000));
      std::vector<double> seg(z.begin() + 1000, z.begin() + 1000 + (B - A));
      auto h = highBand(seg, R);
      const double gain = level / rms(h, 0, h.size());
      for (auto &v : h)
        v *= gain;
      return h;
    };
    // A "ts": over 1 kHz the noise follows the recording as the map would
    // play it, the margins and the gap taken as the recording from `margin`
    // before the join to `margin` after (2026-12-09: the splice played 20 -
    // 31 ms of it again, heard as a short-period flutter from 1.30x, "tsu"
    // 1:00.549 of 少女レイ 1.40x; the user chose noise that follows the band
    // down). Other noise: the two colours either side of the join.
    const bool follow = item.type == NoiseType::Affricate;
    const auto sourceOf = [&](long long x) {
      if (x < r0)
        return static_cast<double>(x - t0 + s0);
      if (x >= r1)
        return static_cast<double>(x - t0 - extra + s0);
      return static_cast<double>(m - margin) + static_cast<double>(x - r0) * (2.0 * margin) / static_cast<double>(r1 - r0);
    };
    std::vector<double> zl, zr, zf;
    if (follow)
    {
      // The colour over 5 ms: over 20 ms the band, moving through it, came
      // out 2 - 3 kHz wide (in a test, 66 % of the power within 700 Hz of
      // where it peaks, where the recording has 91 %; over 5 ms 90 %).
      auto z = followingNoise(src, sourceOf, A - 1000, B + 1000, window, static_cast<int>(0.005 * R),
                              seedOf(settings.seed, sourceFrame, 5));
      auto h = highBand(z, R);
      zf.assign(h.begin() + 1000, h.begin() + 1000 + (B - A));
      const double level = rms(zf, 0, zf.size());
      for (auto &v : zf)
        v /= std::max(level, 1.0e-30);
    }
    else
    {
      const int w5 = static_cast<int>(0.010 * R);
      zl = highNoise(powerSpectrum(src, m - margin - (nearLeft ? w5 : W20) - halfWindow, m - margin + halfWindow, window),
                     seedOf(settings.seed, sourceFrame, 3), levelL);
      zr = highNoise(powerSpectrum(src, m + margin - halfWindow, m + margin + (nearRight ? w5 : W20) + halfWindow, window),
                     seedOf(settings.seed, sourceFrame, 4), levelR);
    }
    // Under 1 kHz the two halves, run on into the gap and crossfaded across
    // it, played there what each plays again in its own place: at 1.50x a
    // breath's lows came again 186 ms on, heard as "X+X" (0:57.255 of
    // 少女レイ, 2026-12-09; at 1.40x too, shorter); in a "ts" whose join lay
    // late, the first half read on into the vowel after it and played it 40
    // ms ahead of itself ("chia" 3:38.649 at 1.50x, 11 - 18 dB over the
    // recording, heard as a flam). From 80 Hz to 1 kHz: noise whose colour follows the recording along the path a
    // "ts" takes over 1 kHz (frames of 21 ms, to tell 80 Hz apart), at the
    // level of the 20 ms either side; under 80 Hz (airflow, coloured into
    // noise a rumble) the recording itself read along that path. The user
    // chose noise that follows the recording ("乙：跟著錄音走"). Its colour
    // and level are the span's own: reaching past it, the vowel before a
    // breath came out as the breath's lows, 12 dB over the recording's
    // (2:33.410 at 1.50x).
    std::vector<double> zLow, slowAir, mixedAir;
    double lowL = 0.0, lowR = 0.0;
    long long airFrom = 0;
    {
      const int lowSize = 2 * window;
      const auto mid = [&](const std::vector<double> &seg) {
        auto lo = lowBand(seg, R);
        const auto air = airflow(seg, R);
        for (size_t i = 0; i < lo.size(); ++i)
          lo[i] -= air[i];
        return lo;
      };
      const Signal own{source + s0, s0, s1};
      auto z = mid(followingNoise(own, sourceOf, A - lowSize, B + lowSize, lowSize, W20,
                                  seedOf(settings.seed, sourceFrame, 6)));
      zLow.assign(z.begin() + lowSize, z.begin() + lowSize + (B - A));
      const double level = rms(zLow, 0, zLow.size());
      for (auto &v : zLow)
        v /= std::max(level, 1.0e-30);
      const auto sourceSeg = [&](const Signal &from, long long a, long long b) {
        std::vector<double> seg(static_cast<size_t>(b - a));
        for (long long x = a; x < b; ++x)
          seg[static_cast<size_t>(x - a)] = from(x);
        return seg;
      };
      const long long lFrom = std::max(s0, m - margin - W20), rTo = std::min(s1, m + margin + W20);
      const auto l = mid(sourceSeg(own, lFrom - lowSize, m - margin + lowSize));
      const auto r = mid(sourceSeg(own, m + margin - lowSize, rTo + lowSize));
      lowL = rms(l, static_cast<size_t>(lowSize), static_cast<size_t>(lowSize + (m - margin - lFrom)));
      lowR = rms(r, static_cast<size_t>(lowSize), static_cast<size_t>(lowSize + (rTo - m - margin)));
      airFrom = m - margin - 4 * lowSize;
      slowAir = airflow(sourceSeg(src, airFrom, m + margin + 4 * lowSize), R);
      mixedAir = airflow(mixed, R);
    }
    item.target.resize(static_cast<size_t>(te - t0 + 2 * F));
    // Past the gap the fill is the recording this far behind, and on past its end.
    item.tailLag = t0 + extra - s0;
    for (const long long by : beatBy)
      item.tailLag += by;
    item.tailKnown = true;
    for (long long x = t0 - F; x < te + F; ++x)
    {
      double v = x < g0 ? src(x - t0 + s0) : playedInBeats(x, t0 + extra - s0, beatAt, beatBy);
      if (x >= t0 + F && x < te - F && x >= r0 - F && x < r1 + F)
      {
        const size_t i = static_cast<size_t>(x - A);
        const double w = std::clamp(static_cast<double>(x - r0) / std::max<long long>(1, r1 - r0), 0.0, 1.0);
        const double z = follow ? std::sqrt((1.0 - w) * levelL * levelL + w * levelR * levelR) * zf[i]
                                : std::sqrt(1.0 - w) * zl[i] + std::sqrt(w) * zr[i];
        const double high = mixed[i] - lo[i];
        double h = z;
        if (x < r0 + F)
        {
          const double u = static_cast<double>(x - (r0 - F)) / (2 * F);
          h = std::cos(u * kPi / 2) * high + std::sin(u * kPi / 2) * z;
        }
        else if (x >= r1 - F)
        {
          const double u = static_cast<double>(x - (r1 - F)) / (2 * F);
          h = std::cos(u * kPi / 2) * z + std::sin(u * kPi / 2) * high;
        }
        double low = lo[i];
        {
          const double actual = lo[i] - mixedAir[i];
          const double made = std::sqrt((1.0 - w) * lowL * lowL + w * lowR * lowR) * zLow[i];
          double between = made;
          if (x < r0 + F)
          {
            const double u = static_cast<double>(x - (r0 - F)) / (2 * F);
            between = std::cos(u * kPi / 2) * actual + std::sin(u * kPi / 2) * made;
          }
          else if (x >= r1 - F)
          {
            const double u = static_cast<double>(x - (r1 - F)) / (2 * F);
            between = std::cos(u * kPi / 2) * made + std::sin(u * kPi / 2) * actual;
          }
          double air = mixedAir[i];
          if (x >= r0 && x < r1)
          {
            const double at = sourceOf(x) - static_cast<double>(airFrom);
            const size_t k = static_cast<size_t>(std::floor(at));
            const double frac = at - std::floor(at);
            air = (1.0 - frac) * slowAir[k] + frac * slowAir[k + 1];
          }
          low = air + between;
        }
        v = low + h;
      }
      item.target[static_cast<size_t>(x - (t0 - F))] = static_cast<float>(v);
    }
    item.equalPowerOut = false; // the recording into the run
    item.gapFrom = r0;
    item.gapTo = r1;
    return true;
  };

  // (Rule 36) How far what is written from `from` to `to` is from the
  // recording where the map has it: every 2 ms, in the five bands of rule
  // 35, the dB over 6 that the two are apart where either is heard, summed.
  // No time is allowed for: a sound 10 ms early counts.
  const auto offTheMap = [&](long long from, long long to, const Wave *of = nullptr) {
    const int hop = std::max(1, static_cast<int>(0.002 * R)), size = 512;
    const double edges[6] = {150.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0};
    const auto bandsOf = [&](const Wave &wave, long long centre) {
      std::vector<Complex> a(static_cast<size_t>(size));
      for (int i = 0; i < size; ++i)
        a[static_cast<size_t>(i)] = wave(centre - size / 2 + i) * (0.5 - 0.5 * std::cos(2 * kPi * i / (size - 1)));
      fft(a, false);
      std::array<double, 5> bands{};
      for (int k = 1; k < size / 2; ++k)
      {
        const double f = k * R / size;
        for (int b = 0; b < 5; ++b)
          if (f >= edges[b] && f < edges[b + 1])
            bands[static_cast<size_t>(b)] += std::norm(a[static_cast<size_t>(k)]);
      }
      for (auto &b : bands)
        b = 10.0 * std::log10(b / size / size * 8.0 / 3.0 + 1.0e-15);
      return bands;
    };
    const Wave written = [&](long long x) { return x >= first && x < last ? static_cast<double>(rendered[x - first]) : 0.0; };
    double sum = 0.0;
    for (long long x = from; x < to && inside(x - size, x + size); x += hop)
    {
      const long long q = sourceAt(static_cast<double>(x));
      const auto o = bandsOf(of != nullptr ? *of : written, x), r = bandsOf([&](long long k) { return src(k - x + q); }, x);
      for (size_t b = 0; b < 5; ++b)
        if (std::max(o[b], r[b]) > kHeardBand)
          sum += std::max(0.0, std::abs(o[b] - r[b]) - 6.0);
    }
    return sum;
  };
  // A span being made again in two halves (rule 36), kept only if the two
  // come out nearer the recording on the map than the run was.
  struct Halved
  {
    bool active = false, failed = false;
    int start = 0, end = 0;
    long long from = 0, to = 0; // what is compared
    double run = 0.0;           // how far off the map the run is there
    bool firstDone = false;
    long long firstFrom = 0;
    std::vector<float> firstWas;
    size_t firstTyped = 0;
  } halved;
  long long flushAt = -1; // where the part before ended, playing the recording to there
  bool noiseBefore = false; // ... or a plosive's noise
  for (size_t index = 0; index < noise.size(); ++index)
  {
    const Span span = noise[index];
    const bool flush = follows[index] && flushAt == span.start && !noiseBefore;
    const bool onto = follows[index] && flushAt == span.start && noiseBefore;
    Typed t;
    t.span = span;
    t.s0 = sourceAt(span.start);
    t.s1 = sourceAt(span.end);
    const double mapLength = inputAt(static_cast<double>(span.end)) - inputAt(static_cast<double>(span.start));
    const double ratio = mapLength > 0.0 ? (span.end - span.start) / mapLength : 0.0;
    t.stretched = ratio > 1.0 + 1.0e-6;
    Memo::Item item;
    item.t0 = span.start;
    item.t1 = span.end;
    item.s0 = t.s0;
    item.s1 = t.s1;
    item.frame = span.sourceFrame;
    const Memo::Item *kept = nullptr;
    if (memo != nullptr)
      for (const auto &old : memo->last)
        if (old.t0 == item.t0 && old.t1 == item.t1 && old.s0 == item.s0 && old.s1 == item.s1 &&
            old.frame == item.frame &&
            (old.handBack < 0 || sourceAt(static_cast<double>(old.handBack)) == old.handBackAt))
        {
          kept = &old;
          break;
        }
    if (kept != nullptr)
    {
      item = *kept;
      ++memo->reused;
    }
    else if (t.stretched)
    {
      nextStart = last;
      for (const auto &other : noise)
        if (other.start > span.start)
        {
          nextStart = std::min<long long>(nextStart, other.start - F);
          break;
        }
      item.type = classify(source, sourceSamples, static_cast<int>(t.s0), static_cast<int>(t.s1), R);
      item.filled = item.type == NoiseType::Plosive ? plosive(item, span.sourceFrame) : breath(item, span.sourceFrame);
    }
    t.type = item.type;
    t.handBack = item.handBack;
    t.handBackLag = item.handBackLag;
    t.handBackBeats = item.handBackBeats;
    t.note = item.note;
    const long long t0 = span.start, made = item.te > t0 ? item.te : span.end; // where the fill made ends
    t.filled = t.stretched && item.filled && inside(t0 - F, made + F);
    const bool part = halved.active && span.start >= halved.start && span.end <= halved.end;
    // Left to the run with its other half: what the first wrote is taken back.
    const auto leaveBoth = [&](const std::string &why) {
      if (halved.firstDone)
      {
        for (size_t k = 0; k < halved.firstWas.size(); ++k)
          put(halved.firstFrom + static_cast<long long>(k), halved.firstWas[k]);
        typed[halved.firstTyped].filled = false;
        halved.firstDone = false;
      }
      halved.failed = true;
      if (report != nullptr)
        report->unfilled.push_back({halved.start, halved.end - halved.start, 0, 0.0});
      say("unfilled " + clock(halved.start / R) + ": " + why + "; left to the run");
    };
    if (part && halved.failed)
      t.filled = false;
    else if (part && !t.filled)
      leaveBoth("in two halves, one cannot be made again");
    // Rule 32. Where a sound ends the run is not quiet yet: it rings the
    // sound on past where the map ends it, and the fill, ending on the map,
    // handed back to that - the "s" ended, then 20 to 30 ms more of it 20 dB
    // over the recording (晚餐歌 3:57.387 and 4:10.400 at 1.40x, "S 尾巴被切
    // 一刀", the user, 2026-12-12; 1:20.754 found by the same measure and
    // seen by the user in RX). So into the quiet after it the fill plays on,
    // the recording as far behind as its end, while the run is not quiet
    // yet - by what made the recording quiet there: 20 dB under the sound's
    // loudest 10 ms - and 3 dB or more over the recording, until 3 ms are
    // not: as an onset's copy is taken back while the run rings ahead of
    // it. (By the 3 dB alone it played on over the run's own floor to the
    // quiet's end, where the recording at rate 1 is already at the next
    // sound: its first ms 22 dB over, 20 ms early, 3:57.449.) Never to
    // where the recording it plays is past the quiet.
    long long t1 = made; // where the fill ends
    if (t.filled && item.tailKnown && kHandBackWhereTheRunHasEnded)
      for (const auto &quiet : quietAfter)
        if (quiet.start == span.end && made == span.end)
        {
          const int ms = std::max(1, static_cast<int>(0.001 * R));
          const Wave ran = [&](long long x) { return asRendered(x); };
          const Wave recorded = [&](long long x) { return src(x - item.tailLag); };
          long long over = -1;
          int clean = 0;
          double loudest = 0.0;
          for (long long q = t.s0; q + 2 * F <= t.s1; q += ms)
          {
            double e = 0.0;
            for (long long k = q; k < q + 2 * F; ++k)
              e += src(k) * src(k);
            loudest = std::max(loudest, e / (2 * F));
          }
          const double heard = loudest * std::pow(10.0, -kQuietAfter / 10.0) * 3 * ms;
          const long long quietTo = sourceAt(static_cast<double>(quiet.end));
          for (long long x = made; x + 3 * ms + 2 * F <= quiet.end && x + 3 * ms + 2 * F - item.tailLag <= quietTo &&
                                   inside(x, x + 3 * ms + 3 * F);
               x += ms)
          {
            // What it plays on is the recording ahead of the map: only
            // while that is the quiet the map has here too (not the next
            // sound, which the recording at rate 1 comes to first).
            double ahead = 1.0e-14, onTheMap = 1.0e-14;
            for (long long k = x; k < x + 3 * ms + 2 * F; ++k)
            {
              const double m = src(sourceAt(static_cast<double>(k)));
              ahead += recorded(k) * recorded(k);
              onTheMap += m * m;
            }
            const Wave mapped = [&](long long k) { return src(sourceAt(static_cast<double>(k))); };
            if (kOnlyTheQuietOnTheMap &&
                (ahead > 4.0 * onTheMap ||
                 highs(recorded, x, x + 3 * ms + 2 * F) > 4.0 * highs(mapped, x, x + 3 * ms + 2 * F) + 1.0e-14))
              break;
            double eRun = 1.0e-14, eRec = 1.0e-14;
            for (long long k = x; k < x + 3 * ms; ++k)
            {
              eRun += ran(k) * ran(k);
              eRec += recorded(k) * recorded(k);
            }
            if (kToTheRecordingsOwnQuiet || eRun > heard) if ((eRun >= 2.0 * eRec || highs(ran, x, x + 3 * ms) >= 2.0 * highs(recorded, x, x + 3 * ms) + 1.0e-14))
            {
              over = x + ms;
              clean = 0;
            }
            else if (++clean >= 3)
              break;
          }
          if (over >= 0)
            t1 = over + F;
        }
    t.handedBack = t1;
    if (t.filled)
    {
      t.gapFrom = item.gapFrom;
      t.gapTo = item.gapTo;
      Joined joinedOut;
      const size_t seamsBefore = report != nullptr ? report->seams.size() : 0;
      {
        const auto fill = [&](long long x) {
          if (x >= t0 - F && x < made + F)
            return static_cast<double>(item.target[static_cast<size_t>(x - (t0 - F))]);
          return x >= made + F && x < t1 + F && item.tailKnown ? src(x - item.tailLag) : 0.0;
        };
        const auto run = [&](long long x) { return inside(x, x + 1) ? asRendered(x) : 0.0; };
        if (!flush && !onto)
          seam("span-in", t0 - F, 2 * F, run, fill, run);
        // (Rule 31) Ending in a voice: handed back in each frequency. Past
        // its end the fill is the recording as far behind still.
        Joined out;
        // (Not after it played on into the quiet: no voice to join there,
        // and past its end the recording that far ahead is the next sound.)
        if (item.tailKnown && t1 == made)
        {
          const auto on = [&](long long x) { return x < made + F ? fill(x) : src(x - item.tailLag); };
          // (Not into the span after this one: its fill is written over it.)
          long long room = last;
          for (const auto &other : noise)
            if (other.start > span.start)
            {
              room = other.start - F;
              break;
            }
          if (t1 - F + joinLength + joinHalf <= room && joins(t1 - F, joinLength, on))
            out = join(t1 - F, joinLength, on, run);
          if (!out.samples.empty())
            seam("span-out", t1 - F, joinLength, on, run, run, &out);
        }
        if (out.samples.empty())
          seam("span-out", t1 - F, 2 * F, fill, run, run);
        joinedOut = std::move(out);
        for (size_t i = 0; i < item.beatAt.size(); ++i)
        {
          const long long by = item.beatBy[i];
          // The 10 ms before the drop against themselves one beat earlier:
          // what the fade crosses (the fill holds each only on its own side).
          const auto earlier = [&](long long x) { return fill(x - by); };
          seam("span-beat", item.beatAt[i] - 2 * F, 2 * F, fill, earlier, fill);
        }
      }
      // What was there (the run, or the part of the span before this one).
      const long long wroteTo = std::max<long long>(t1 + F, joinedOut.from + static_cast<long long>(joinedOut.samples.size()));
      const std::vector<float> was(rendered + (t0 - F - first), rendered + (wroteTo - first));
      for (long long x = t0 - F; x < t1 + F; ++x)
      {
        const double target = x < made + F ? item.target[static_cast<size_t>(x - (t0 - F))] : src(x - item.tailLag);
        if (x < t0 + F)
        {
          // After another part of the same span both play the recording here:
          // no fade through the run between them. After a plosive's noise,
          // from what that left.
          const double w = flush ? 1.0 : static_cast<double>(x - (t0 - F)) / (2 * F);
          put(x, (1.0 - w) * (onto ? rendered[x - first] : asRendered(x)) + w * target);
        }
        else if (x >= t1 - F)
        {
          const double v = static_cast<double>(x - (t1 - F)) / (2 * F);
          put(x, item.equalPowerOut ? std::cos(v * kPi / 2) * target + std::sin(v * kPi / 2) * asRendered(x)
                                    : (1.0 - v) * target + v * asRendered(x));
        }
        else
          put(x, target);
      }
      for (size_t k = 0; k < joinedOut.samples.size(); ++k)
        put(joinedOut.from + static_cast<long long>(k), joinedOut.samples[k]);
      // Rule 35. The fill is looked at as the user looks at it: its
      // spectrogram against the recording's where the map has it. Every 2
      // ms, 10.7 ms of it, in five bands (150 Hz, 1, 2, 4, 8 to 16 kHz): a
      // band 8 dB or more over the loudest the recording is in it within
      // 12 ms on the map, or 8 dB under the quietest, for 12 ms or longer,
      // is not what was recorded there. Where the run as rendered is not
      // off there too, the fill is worse than nothing: the span is left to
      // the run. (晚餐歌 at 1.40x, the user in RX, 2026-12-12: 2:52.107, a
      // closure made again as noise 32 dB over it from 1 to 2 kHz for 44
      // ms, and 2:52.736, a "sh" ending 30 ms after the map ends it, "這麼
      // 明顯的差異不應該繳交上來" - the run was within 4 dB of the recording
      // at both.)
      if (kCheckAgainstTheMap && settings.checkAgainstTheMap)
      {
        const int hop = std::max(1, static_cast<int>(0.002 * R)), size = 512, near = 6, least = 6;
        const long long from = t0 - F, to = wroteTo + static_cast<long long>(0.030 * R);
        std::vector<std::array<double, 5>> out, ran, rec;
        const double edges[6] = {150.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0};
        const auto bandsOf = [&](const Wave &wave, long long centre) {
          std::vector<Complex> a(static_cast<size_t>(size));
          for (int i = 0; i < size; ++i)
            a[static_cast<size_t>(i)] = wave(centre - size / 2 + i) * (0.5 - 0.5 * std::cos(2 * kPi * i / (size - 1)));
          fft(a, false);
          std::array<double, 5> bands{};
          for (int k = 1; k < size / 2; ++k)
          {
            const double f = k * R / size;
            for (int b = 0; b < 5; ++b)
              if (f >= edges[b] && f < edges[b + 1])
                bands[static_cast<size_t>(b)] += std::norm(a[static_cast<size_t>(k)]);
          }
          for (auto &b : bands)
            b = 10.0 * std::log10(b / size / size * 8.0 / 3.0 + 1.0e-15);
          return bands;
        };
        const Wave written = [&](long long x) { return x >= first && x < last ? static_cast<double>(rendered[x - first]) : 0.0; };
        const Wave run = [&](long long x) {
          if (x >= t0 - F && x < wroteTo)
            return static_cast<double>(was[static_cast<size_t>(x - (t0 - F))]);
          return x >= first && x < last ? static_cast<double>(rendered[x - first]) : 0.0;
        };
        for (long long x = from; x < to && inside(x - size, x + size); x += hop)
        {
          const long long q = sourceAt(static_cast<double>(x));
          out.push_back(bandsOf(written, x));
          ran.push_back(bandsOf(run, x));
          rec.push_back(bandsOf([&](long long k) { return src(k - x + q); }, x));
        }
        const int n = static_cast<int>(out.size());
        int worstAt = -1, worstFor = 0, worstBand = 0;
        double worstBy = 0.0;
        for (int b = 0; b < 5 && n > 0; ++b)
          for (int sign = 0; sign < 2; ++sign)
          {
            // How far the fill is off, and the run, in each frame (0: not).
            std::vector<double> off(static_cast<size_t>(n), 0.0), runOff(static_cast<size_t>(n), 0.0);
            for (int i = 0; i < n; ++i)
            {
              double most = -1.0e9, fewest = 1.0e9;
              for (int k = std::max(0, i - near); k <= std::min(n - 1, i + near); ++k)
              {
                most = std::max(most, rec[static_cast<size_t>(k)][static_cast<size_t>(b)]);
                fewest = std::min(fewest, rec[static_cast<size_t>(k)][static_cast<size_t>(b)]);
              }
              const double o = out[static_cast<size_t>(i)][static_cast<size_t>(b)], r = ran[static_cast<size_t>(i)][static_cast<size_t>(b)];
              if (sign == 0)
              {
                off[static_cast<size_t>(i)] = o > kHeardBand && o - most >= 8.0 ? o - most : 0.0;
                runOff[static_cast<size_t>(i)] = r - most;
              }
              else
              {
                off[static_cast<size_t>(i)] = fewest > kHeardBand && fewest - o >= 8.0 ? fewest - o : 0.0;
                runOff[static_cast<size_t>(i)] = fewest - r;
              }
            }
            for (int i = 0; i < n;)
            {
              if (off[static_cast<size_t>(i)] <= 0.0)
              {
                ++i;
                continue;
              }
              int j = i;
              double by = 0.0;
              std::vector<double> runs;
              while (j < n && off[static_cast<size_t>(j)] > 0.0)
              {
                by = std::max(by, off[static_cast<size_t>(j)]);
                runs.push_back(runOff[static_cast<size_t>(j)]);
                ++j;
              }
              std::sort(runs.begin(), runs.end());
              if (j - i >= least && runs[runs.size() / 2] < 6.0 && by > worstBy)
              {
                worstBy = by;
                worstAt = i;
                worstFor = j - i;
                worstBand = sign == 0 ? b : -1 - b;
              }
              i = j;
            }
          }
        // Rule 36. Off the map, a span of noise is made again in two halves,
        // each with a join of its own, where each is 45 ms or longer: with
        // its one join a span plays its first half at rate 1, ahead of the
        // map by 0.29 of the time since it started, and its second as late;
        // in two, half that. The two are kept where they come out nearer the
        // recording on the map than the run is (0.8 of its distance or
        // less); else the span is left to the run. (煙幕 1:48.208 at 1.40x,
        // an "f" dying away 35 ms early with one join; the run there a
        // harmonic cut 15 ms early and the vowel after it 15 ms early, the
        // user in RX, 2026-12-12: "被砍了一刀". In a breath after a vowel the
        // run is the nearer: 煙幕 3:32.204, 4:53.717.)
        // (Rule 36) Made again at the join's own level, a fill is kept where
        // it is nearer the recording on the map than the run: 晚餐歌
        // 2:52.107 came out with its closure clean and the "k" after it 10
        // ms late (played on through the onset at rate 1), the run with the
        // "k" and the vowel 15 ms early - 350 off the map to the run's 249;
        // 4:16.008, 227 to 50.
        bool farther = false;
        if (worstAt < 0 && !part && item.ownLevel)
        {
          const long long to = wroteTo + static_cast<long long>(0.030 * R);
          const double now = offTheMap(t0 - F, to), ran = offTheMap(t0 - F, to, &run);
          char text[200];
          std::snprintf(text, sizeof text, "own level %s: %.0f off the map, the run %.0f", clock(t0 / R).c_str(), now, ran);
          say(text);
          if (now >= kHalvesNearerBy * ran)
          {
            farther = true;
            worstAt = 0;
          }
        }
        const long long half = (t.s1 - t.s0) / 2;
        if (worstAt >= 0 && part)
        {
          for (long long x = t0 - F; x < wroteTo; ++x)
            put(x, was[static_cast<size_t>(x - (t0 - F))]);
          if (report != nullptr)
            report->seams.resize(seamsBefore);
          leaveBoth("in two halves still off the recording on the map");
          t.filled = false;
          t.handedBack = span.end;
          worstAt = -1;
        }
        else if (worstAt < 0 && part && span.end < halved.end)
        {
          halved.firstDone = true;
          halved.firstFrom = t0 - F;
          halved.firstWas = was;
          halved.firstTyped = typed.size();
        }
        else if (worstAt < 0 && part)
        {
          const double now = offTheMap(halved.from, halved.to);
          char text[200];
          std::snprintf(text, sizeof text, "halves %s: %.0f off the map, the run %.0f", clock(halved.start / R).c_str(), now, halved.run);
          say(text);
          if (now >= kHalvesNearerBy * halved.run)
          {
            for (long long x = t0 - F; x < wroteTo; ++x)
              put(x, was[static_cast<size_t>(x - (t0 - F))]);
            if (report != nullptr)
              report->seams.resize(seamsBefore);
            leaveBoth("in two halves no nearer the recording on the map than the run");
            t.filled = false;
            t.handedBack = span.end;
          }
        }
        if (worstAt >= 0 && !part && !farther && kHalveWhatIsOff && t.type != NoiseType::Plosive && half >= static_cast<long long>(0.045 * R))
        {
          const int tm = static_cast<int>(std::llround(timelineAt(static_cast<double>(t.s0 + half))));
          if (tm > span.start + 4 * F && tm < span.end - 4 * F)
          {
            for (long long x = t0 - F; x < wroteTo; ++x)
              put(x, was[static_cast<size_t>(x - (t0 - F))]);
            if (report != nullptr)
              report->seams.resize(seamsBefore);
            say("halved " + clock(t0 / R) + ": off the recording on the map with one join, made again in two halves");
            halved = Halved{};
            halved.active = true;
            halved.start = span.start;
            halved.end = span.end;
            halved.from = t0 - F;
            halved.to = wroteTo + static_cast<long long>(0.030 * R);
            halved.run = offTheMap(halved.from, halved.to);
            const Span first{span.start, tm, span.sourceFrame};
            const Span second{tm, span.end, span.sourceFrame + static_cast<int>(half / 256)};
            noise[index] = first;
            noise.insert(noise.begin() + static_cast<std::ptrdiff_t>(index) + 1, second);
            follows.insert(follows.begin() + static_cast<std::ptrdiff_t>(index) + 1, static_cast<char>(true));
            --index;
            continue;
          }
        }
        if (worstAt >= 0)
        {
          for (long long x = t0 - F; x < wroteTo; ++x)
            put(x, was[static_cast<size_t>(x - (t0 - F))]);
          if (report != nullptr)
          {
            report->seams.resize(seamsBefore);
            report->unfilled.push_back({static_cast<int>(from + static_cast<long long>(worstAt) * hop), worstFor * hop,
                                        worstBand >= 0 ? worstBand : -1 - worstBand, worstBand >= 0 ? worstBy : -worstBy});
          }
          const int band = worstBand >= 0 ? worstBand : -1 - worstBand;
          char text[220];
          if (farther)
            std::snprintf(text, sizeof text, "unfilled %s: at the join's own level no nearer the recording on the map than the run; left to the run", clock(t0 / R).c_str());
          else
            std::snprintf(text, sizeof text, "unfilled %s: %.0f dB %s the recording on the map from %.0f Hz for %d ms at %s, the run is not; left to the run",
                          clock(t0 / R).c_str(), worstBy, worstBand >= 0 ? "over" : "under", edges[band],
                          static_cast<int>(worstFor * hop * 1000.0 / R), clock((from + static_cast<long long>(worstAt) * hop) / R).c_str());
          say(text);
          t.filled = false;
          t.handedBack = span.end;
        }
      }
    }
    if (part && span.end == halved.end)
      halved.active = false;
    flushAt = t.filled && t1 == span.end ? t1 : -1;
    noiseBefore = t.type == NoiseType::Plosive;
    typed.push_back(t);
    if (memo != nullptr)
      memo->now.push_back(std::move(item));
  }
  if (report != nullptr)
    for (const auto &t : typed)
      report->spans.push_back({t.span.start, t.span.end, t.type, t.filled, static_cast<int>(t.handBack),
                               static_cast<int>(t.handBackLag), t.handBackBeats});
  for (const auto &t : typed)
    if (t.stretched)
      say("span " + clock(t.span.start / R) + " " + std::to_string(static_cast<int>((t.s1 - t.s0) * 1000.0 / R)) + " ms " +
          (t.type == NoiseType::Plosive ? "plosive" : t.type == NoiseType::Affricate ? "affricate" : "other") +
          (t.filled ? " filled" : " as rendered") +
          (t.gapTo > t.gapFrom ? " (made again " + clock(t.gapFrom / R) + " to " + clock(t.gapTo / R) + ")" : "") +
          (t.filled && t.handBack >= 0 ? " on through an onset to " + clock(t.handBack / R) +
                                                 (t.handBackBeats >= 0 ? ", " + std::to_string(t.handBackBeats) + " beats" : "") + t.note
                                           : "") +
          (t.filled && t.handedBack > t.span.end && t.handBack < 0 ? " played on into the quiet to " + clock(t.handedBack / R) : ""));

  // What is left to the run is checked against the recording when all is
  // done (Report::Off): the quiet after each sound and the 30 ms after each
  // fill, 5 ms at a time, the run against the recording where the map has
  // it. A rule that leaves a place to the run takes the run to be the
  // recording there; where it is not, 10 dB or more over it or 8 dB or more
  // under what is heard (-45 dB), it is told - the three places of rule 32
  // were heard by the user first, and are found by this.
  struct AtExit
  {
    std::function<void()> run;
    ~AtExit() { run(); }
  } check{[&] {
    if (report == nullptr && !logging())
      return;
    std::vector<std::pair<long long, long long>> ranges;
    for (const auto &quiet : quietAfter)
      ranges.push_back({quiet.start, quiet.end});
    for (const auto &t : typed)
      if (t.filled && t.handBack < 0)
        ranges.push_back({t.handedBack + F, t.handedBack + F + static_cast<long long>(0.030 * R)});
    std::sort(ranges.begin(), ranges.end());
    long long done = 0;
    for (const auto &range : ranges)
    {
      long long at = -1, length = 0, strong = 0; // strong: how much of it by 8 dB
      double worst = 0.0;
      const auto tell = [&] {
        if (at < 0)
          return;
        const long long began = at;
        at = -1;
        // 8 dB off for 4 ms, or 3 dB over for 30 ms (the three the user saw
        // were 39 to 52 ms; 3 dB over for under 30 ms is all over a song).
        const int ms = std::max(1, static_cast<int>(0.001 * R));
        if (strong < 4 * ms && length < 30 * ms)
          return;
        at = began;
        if (report != nullptr)
          report->offs.push_back({static_cast<int>(at), static_cast<int>(length), worst});
        char text[160];
        std::snprintf(text, sizeof text, "off %s %d ms left to the run: %.0f dB %s the recording", clock(at / R).c_str(),
                      static_cast<int>(length * 1000.0 / R), std::abs(worst), worst > 0.0 ? "over" : "under");
        say(text);
        at = -1;
      };
      // 1 ms at a time, 3 ms of it, all of it and its highs (the first
      // check, 5 ms of all of it over -45 dB, did not see what the user saw
      // in RX after 3:57.387: 8 ms of the next sound 10 dB over a quiet at
      // -80 dB). Over: 8 dB over the loudest the recording is within 5 ms
      // of there on the map, for 4 ms or longer. Under: 8 dB under the
      // quietest it is within 5 ms, where that is heard, for 4 ms or longer.
      const int ms = std::max(1, static_cast<int>(0.001 * R)), w = 3 * ms, near = 5 * ms;
      const Wave ran = [&](long long x) { return static_cast<double>(rendered[x - first]); };
      const Wave mapped = [&](long long x) { return src(sourceAt(static_cast<double>(x))); };
      const double least = 1.0e-9 * w, heard = 3.16e-5 * w;
      const long long from = std::max(range.first, done);
      std::vector<double> runAll, runHigh, recAll, recHigh;
      const int lookAhead = kAheadOfTheNextSound ? 20 : 5; // ms
      for (long long x = from - near; x + w <= range.second + lookAhead * ms; x += ms)
      {
        const bool in = inside(x - 1, x + w);
        double a = 0.0, b = 0.0;
        for (long long k = x; in && k < x + w; ++k)
        {
          a += ran(k) * ran(k);
          b += mapped(k) * mapped(k);
        }
        runAll.push_back(a);
        recAll.push_back(b);
        runHigh.push_back(in ? highs(ran, x, x + w) : 0.0);
        recHigh.push_back(in ? highs(mapped, x, x + w) : 0.0);
      }
      const int count = static_cast<int>(runAll.size());
      for (int i = 5; i + lookAhead < count; ++i)
      {
        const long long x = from - near + static_cast<long long>(i) * ms;
        double most = 0.0, mostHigh = 0.0, fewest = 1.0e9;
        // (Over: against the 20 ms after too. The run brings a sound in 10
        // to 20 ms before the map has it - all 7 told in 晚餐歌 at rule 33
        // were that, each seen by the user in RX and fine. That is not
        // something after a sound that should not be there.)
        for (int k = i - 5; k <= i + lookAhead; ++k)
        {
          most = std::max(most, recAll[k]);
          mostHigh = std::max(mostHigh, recHigh[k]);
          if (k <= i + 5)
            fewest = std::min(fewest, recAll[k]);
        }
        const double byAll = 10.0 * std::log10((runAll[i] + 1.0e-14) / (most + 1.0e-14));
        const double byHigh = 10.0 * std::log10((runHigh[i] + 1.0e-14) / (mostHigh + 1.0e-14));
        const double byUnder = 10.0 * std::log10((runAll[i] + 1.0e-14) / (fewest + 1.0e-14));
        // Or 3 dB over it for the 15 ms around: less, but longer (the run
        // 3 to 6 dB over the quiet for 20 ms after 4:10.400 and 1:20.754,
        // "些微殘留", the user).
        double longRun = 0.0, longRec = 0.0, longRunHigh = 0.0, longRecHigh = 0.0;
        for (int k = std::max(0, i - 7); k <= std::min(count - 1, i + 7); ++k)
        {
          longRun += runAll[k];
          longRec += recAll[k];
          longRunHigh += runHigh[k];
          longRecHigh += recHigh[k];
        }
        const bool longOver = kLongOver && ((longRun > 15 * least && longRun >= 2.0 * longRec) ||
                                            (longRunHigh > 15 * 0.05 * least && longRunHigh >= 2.0 * longRecHigh));
        const bool by8 = (runAll[i] > least && byAll >= 8.0) || (runHigh[i] > 0.05 * least && byHigh >= 8.0);
        const bool over = by8 || longOver;
        const bool under = !over && fewest > heard && byUnder <= -8.0;
        const double by = over ? std::max({byAll, byHigh, 3.0}) : byUnder;
        if ((over || under) && at >= 0 && (worst > 0.0) == over && at + length >= x)
        {
          length = x + ms - at;
          strong += by8 || under ? ms : 0;
          worst = over ? std::max(worst, by) : std::min(worst, by);
        }
        else
        {
          tell();
          if (over || under)
          {
            at = x;
            length = ms;
            strong = by8 || under ? ms : 0;
            worst = by;
          }
        }
        done = x + ms;
      }
      tell();
    }
  }};

  // 4. Onsets.
  const Signal run{rendered, first, last}; // the run with its fills
  const int w = std::max(4, static_cast<int>(0.001 * R)), step = w / 4, w3 = 3 * w;
  const long long scanFrom = sourceAt(coreFrom) + static_cast<int>(0.050 * R);
  const long long scanTo = sourceAt(coreTo) - static_cast<int>(0.050 * R);
  if (scanTo - scanFrom < 200 * step)
    return;
  const size_t count = static_cast<size_t>((scanTo - scanFrom + step - 1) / step);
  std::vector<double> part(count + 4, 0.0), level(count, 0.0);
  for (size_t i = 0; i < count + 4; ++i)
  {
    const long long p = scanFrom + static_cast<long long>(i) * step;
    part[i] = highs(src, p, p + step);
  }
  for (size_t i = 0; i < count; ++i)
  {
    const long long p = scanFrom + static_cast<long long>(i) * step;
    level[i] = decibels(4 * step == w ? part[i] + part[i + 1] + part[i + 2] + part[i + 3]
                                      : highs(src, p, p + w));
  }
  struct Fix
  {
    long long a = 0, end = 0, h = -1, shift = 0, copyAt = 0;
    std::string why; // (the log: what kept a late onset late)
    long long highsFrom = -1; // a ring over 2 kHz from here that the copy does not cover
    // Past its onset the copy drops `back` samples behind, over 5 ms from
    // `backAt`: on the map until there, placed for its hand-back after.
    long long backAt = -1, back = 0;
    double backAlike = 1.0; // how alike the two are there: 1 the same, 0 as two noises
    // (Rule 39) Or nothing is played twice: from `gapFrom` the time the drop
    // makes room for is made again as noise (`gap`), and past it the copy
    // goes on from where it left.
    long long gapFrom = -1;
    std::vector<double> gap;
    // Or, in a voice, a period at a time: at each of `periodAt` it drops
    // the `periodBy` there behind, over 5 ms (rule 28).
    std::vector<long long> periodAt, periodBy;
    bool plosive = false;
    // Before the onset the copy is the recording `leads[0]` samples further
    // on - where the map is where the copy starts - and at each of `swaps`,
    // over 5 ms, the next of `leads`, down to the recording for the
    // hand-back (lead 0); all at rate 1.
    std::vector<long long> swaps, leads;
    double again = 0.0; // how much louder the copy late is, at most (dB)
    std::vector<double> base;
    Joined in, out; // (rule 31) the fades into the copy and back into the run, where they are in a voice
  };
  std::vector<Fix> fixes;
  // Rule 39. A drop back in a noise played what was before it again: the
  // aspiration of a "ta", 16.6 ms of it 22 ms after its burst, its bright
  // patch at 3 kHz twice in the spectrogram and heard twice (六等星 0:37.090
  // at 1.40x, the user, 2026-12-12: "重複貼兩次", and the same of every short
  // "t" and "k", more or less). A noise that changes has no part to play
  // twice. So the copy plays on to the drop, the time the drop makes room
  // for is made again as noise - as a "ts" is in its middle (rule 15, 17):
  // over 1 kHz one block of noise whose colour follows the recording from
  // 5 ms before where the copy left to 5 ms after, at the level of the 10
  // ms either side; from 80 Hz to 1 kHz the same in frames of 21 ms; under
  // 80 Hz the recording read along that path - and past it the copy goes on
  // from where it left. Not where the 5 ms either side are no steady noise
  // (a burst), nor where it does not fit before the hand-back or the voice:
  // there as it was.
  constexpr bool kMakeTheDropAgain = true;
  const auto makeTheDrop = [&](Fix &fix, long long T, long long on, long long limit,
                               const std::function<bool(long long, long long)> &steady) {
    // Where: at the drop, or as little before it as lets what is made again
    // end 5 ms before the hand-back and the voice. The noise is the steady
    // one about where the copy leaves (`steady`: the 20 ms before at most,
    // the 15 after), and nothing of it is taken from outside that: with the
    // 10 ms after taken as they came, a vowel rising there coloured the
    // noise and came out 15 ms early, 20 dB over the recording from 8 kHz
    // (煙幕 2:17.107 and 5:35.049 at 1.40x, found by the check against the
    // map). 5 ms of the recording either side of where the copy leaves are
    // made again with it, less where the steady noise is shorter.
    const long long back = fix.back, w1 = static_cast<long long>(0.001 * R);
    long long colour = window; // a colour's window: half where the steady noise is shorter than one
    const long long W10 = static_cast<long long>(0.010 * R);
    // One level, whatever it is: over 1 kHz, every 3 ms of it (1 ms apart)
    // within 12 dB of the others (8 dB left an aspiration that dies away
    // playing twice again: 六等星 4:17.935, 晚餐歌 1:46.031). `steady` passes anything 20 dB under the
    // loudest around, and a closure with the vowel's start 4 ms after the
    // drop was made again as noise rising to that vowel, 29 dB over the
    // quiet that had been played twice and not heard (晚餐歌 0:44.082 at
    // 1.40x, found by comparing each place with what was played twice,
    // 2026-12-13). Over 1 kHz, what is made: under it a voice goes up and
    // down with each period, and from 2 kHz the start of a voiced closure
    // is not seen (that one: -81 to -60 dB over 1 kHz).
    const int flatSize = 1 << bitLength(2 * w3 - 1);
    const int flatFrom = static_cast<int>(std::ceil(1000.0 * flatSize / R));
    const auto flat = [&](long long from, long long to) {
      // (Each one the middle of itself and the two beside it: 3 ms of noise
      // is some dB off its own level by chance, and one such in the middle
      // of an aspiration is no change of level - 晚餐歌 1:46.031, -9 dB for
      // 1 ms. The first and the last stand as they are: where a voice
      // starts is at an end.)
      std::vector<double> each;
      std::vector<Complex> x(static_cast<size_t>(flatSize));
      // (Up to the window about `to`: one that ends at `to` has its taper
      // over the last of it, where the voice starts.)
      for (long long c = from; c + w3 / 2 <= to; c += w1)
      {
        std::fill(x.begin(), x.end(), Complex(0.0, 0.0));
        for (int i = 0; i < w3; ++i)
          x[static_cast<size_t>(i)] = src(c + i) * (0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / w3));
        fft(x, false);
        double e = 1.0e-18;
        for (int b = flatFrom; b <= flatSize / 2; ++b)
          e += std::norm(x[static_cast<size_t>(b)]);
        each.push_back(e);
      }
      double least = 1.0e300, top = 0.0;
      for (size_t n = 0; n < each.size(); ++n)
      {
        double e = each[n];
        if (n > 0 && n + 1 < each.size())
          e = std::max(std::min(each[n - 1], each[n]), std::min(std::max(each[n - 1], each[n]), each[n + 1]));
        least = std::min(least, e);
        top = std::max(top, e);
      }
      return top <= 15.85 * least;
    };
    long long g0 = -1, s1 = 0, mL = 0, mR = 0, eL = 0, eR = 0;
    int noSteady = 0, tooShort = 0, noRoom = 0;
    // Its fades are 5 ms, or 2.5 where that leaves no room (a drop of 5 to
    // 7 ms next to the burst or the hand-back: 六等星 5:16.126 at 1.40x was
    // half a millisecond short and played twice, seen in RX by the user,
    // 2026-12-13).
    long long fade = F;
    for (const long long tryFade : {static_cast<long long>(F), static_cast<long long>(F / 2)})
    for (long long at = fix.backAt; g0 < 0 && at >= T + 2 * w1 + tryFade; at -= w1)
    {
      fade = tryFade;
      const long long s = at - on;
      long long before = std::min<long long>(2 * W10, s - (T - on) - 2 * w1), after = W10 + F;
      while (before >= F && !(steady(s - before, s) && flat(s - before, s)))
        before -= w1;
      if (before < F)
      {
        ++noSteady;
        continue;
      }
      while (after > 0 && !(steady(s - before, s + after) && flat(s - before, s + after)))
        after -= w1;
      // (As long as one colour's window: a steady noise shorter than two
      // colours' reach is one colour, that of its middle. The "t" and "k" of
      // 六等星 at 1.40x left playing twice were steady for the 12 ms they
      // played again and no longer: 0:43.342, 1:46.151, 4:52.329, seen in
      // RX by the user, 2026-12-12.)
      // Shorter still, a window of half the length (5 ms: the replays of 5
      // to 11 ms of 12 more places of 六等星).
      colour = before + after >= window + w1 ? window : window / 2;
      if (before + after < colour + w1)
      {
        ++tooShort;
        continue;
      }
      // Nothing is made before 2 ms after the onset, its fade in neither:
      // with the 5 ms before a drop 7 ms after the onset made again, the
      // fade put noise into the 3 ms of quiet before the burst, 30 dB over
      // it (六等星 0:08.539 at 1.40x, seen in the difference, 2026-12-12).
      const long long left = std::min({static_cast<long long>(F), before, at - T - 2 * w1 - fade});
      const long long right = std::min({static_cast<long long>(F), after, fix.h - fade - back - at, limit - fade - s});
      if (right < 0 || back + left + right < 2 * fade)
      {
        ++noRoom;
        continue;
      }
      g0 = at;
      s1 = s;
      mL = left;
      mR = right;
      eL = before;
      eR = after;
    }
    double voiceUnder = 0.0; // a voice under this (Hz) that is not made again; 0: none
    const auto why = [&](const std::string &text) {
      char line[200];
      std::snprintf(line, sizeof line, "played twice %s: %.1f ms at %.1f ms after, hand-back %.1f ms after, voice %.1f ms after: %s",
                    clock(T / R).c_str(), back * 1000.0 / R, (fix.backAt - T) * 1000.0 / R, (fix.h - T) * 1000.0 / R,
                    (limit - (T - on)) * 1000.0 / R, text.c_str());
      say(line);
      return false;
    };
    if (g0 < 0)
      return why("no place (of the places tried: " + std::to_string(noSteady) + " not 5 ms of steady noise before, " +
                 std::to_string(tooShort) + " steady too short, " + std::to_string(noRoom) + " no room)");
    // No voice under it (a "z"): made again as noise the voice would be
    // gone for as long. Under 1 kHz, the 20 ms about where the copy leaves
    // like themselves a period on, 0.65 or more: as it was. (Of the 48
    // drops of 六等星 at 1.40x that had a place, 9 noises were 0.51 to 0.60
    // like themselves there - 20 ms of what is under 1 kHz is a few waves
    // long - and 6 voices 0.70 to 0.89.)
    {
      const int W = static_cast<int>(0.020 * R), pad = static_cast<int>(R / 75.0) + 1024;
      std::vector<double> seg(static_cast<size_t>(W + 2 * pad));
      for (size_t i = 0; i < seg.size(); ++i)
        seg[i] = src(s1 - W / 2 - pad + static_cast<long long>(i));
      const auto low = lowBand(seg, R);
      double most = 0.0;
      for (int lag = static_cast<int>(R / 600.0); lag <= static_cast<int>(R / 75.0); ++lag)
      {
        double ab = 0.0, aa = 1.0e-18, bb = 1.0e-18;
        for (int k = 0; k < W; ++k)
        {
          const double u = low[static_cast<size_t>(pad + k)], v = low[static_cast<size_t>(pad + k + lag)];
          ab += u * v;
          aa += u * u;
          bb += v * v;
        }
        if (aa <= 3.98 * bb && bb <= 3.98 * aa)
          most = std::max(most, ab / std::sqrt(aa * bb));
      }
      // A voice under it and a noise over it (a voiced consonant, a vowel's
      // end under an aspiration): the noise alone is made again, from the
      // lowest of 1, 2 and 4 kHz over which nothing is like itself a period
      // on (under 0.5); under that the copy drops back as it did, one wave
      // onto the next. Played twice whole, the noise over the voice showed
      // twice (六等星 1:21.275, 2:27.016, 4:07.143 and 煙幕 2:18.959 at
      // 1.40x, the user in RX, 2026-12-13: under 500 Hz 0.90 to 0.94 like
      // themselves, over 2 kHz 0.2 to 0.5). A voice in every band (fry): as
      // it was.
      if (most >= 0.65)
      {
        for (const double hz : {1000.0, 2000.0, 4000.0})
        {
          const auto under_ = under(seg, R, 0.7 * hz, 1.3 * hz);
          double like = 0.0;
          for (int lag = static_cast<int>(R / 600.0); lag <= static_cast<int>(R / 75.0); ++lag)
          {
            double ab = 0.0, aa = 1.0e-18, bb = 1.0e-18;
            for (int k = 0; k < W; ++k)
            {
              const size_t i = static_cast<size_t>(pad + k), j = static_cast<size_t>(pad + k + lag);
              const double u = seg[i] - under_[i], v = seg[j] - under_[j];
              ab += u * v;
              aa += u * u;
              bb += v * v;
            }
            if (aa <= 3.98 * bb && bb <= 3.98 * aa)
              like = std::max(like, ab / std::sqrt(aa * bb));
          }
          if (like < 0.5)
          {
            voiceUnder = hz;
            break;
          }
        }
        if (voiceUnder <= 0.0)
          return why("a voice in every band (" + std::to_string(most) + ")");
      }
    }
    const long long r0 = g0 - mL, r1 = g0 + back + mR; // made again
    const long long A = r0 - 4 * F, B = r1 + 4 * F;
    const int W20 = static_cast<int>(0.020 * R), lowSize = 2 * window;
    if (s1 - F - W20 - 5 * lowSize < 1 || s1 + F + W20 + 5 * lowSize >= sourceSamples)
      return why("at an end of the recording");
    const auto sourceOf = [&](long long x) {
      if (x < r0)
        return static_cast<double>(x - on);
      if (x >= r1)
        return static_cast<double>(x - on - back);
      return static_cast<double>(s1 - mL) + static_cast<double>(x - r0) * static_cast<double>(mL + mR) / static_cast<double>(r1 - r0);
    };
    std::vector<double> mixed(static_cast<size_t>(B - A));
    for (long long x = A; x < B; ++x)
    {
      const double v = std::clamp(static_cast<double>(x - r0) / (r1 - r0), 0.0, 1.0);
      mixed[static_cast<size_t>(x - A)] = (1.0 - v) * src(x - on) + v * src(x - on - back);
    }
    const auto lo = lowBand(mixed, R);
    const auto segment = [&](const Signal &from, long long a, long long b) {
      std::vector<double> seg(static_cast<size_t>(b - a));
      for (long long x = a; x < b; ++x)
        seg[static_cast<size_t>(x - a)] = from(x);
      return seg;
    };
    // The noise's own.
    const Signal own{source + (s1 - eL), s1 - eL, s1 + eR};
    const long long reach = colour / 2 + static_cast<long long>(0.0025 * R); // of a colour, either way
    const double colourFrom = static_cast<double>(s1 - eL + reach), colourTo = static_cast<double>(s1 + eR - reach);
    const auto colourOf = [&](long long x) {
      return colourFrom <= colourTo ? std::clamp(sourceOf(x), colourFrom, colourTo) : 0.5 * (colourFrom + colourTo);
    };
    const auto mid = [&](const std::vector<double> &seg) {
      auto low = lowBand(seg, R);
      const auto air = airflow(seg, R);
      for (size_t i = 0; i < low.size(); ++i)
        low[i] -= air[i];
      return low;
    };
    const auto unit = [](std::vector<double> z) {
      const double level = rms(z, 0, z.size());
      for (auto &v : z)
        v /= std::max(level, 1.0e-30);
      return z;
    };
    const int frame = static_cast<int>((T - on) / 256);
    std::vector<double> zf, zLow;
    {
      const auto z = highBand(followingNoise(src, colourOf, A - 1000, B + 1000, static_cast<int>(colour), static_cast<int>(0.005 * R),
                                             seedOf(settings.seed, frame, 7)),
                              R);
      zf = unit(std::vector<double>(z.begin() + 1000, z.begin() + 1000 + (B - A)));
      const auto l = mid(followingNoise(own, sourceOf, A - lowSize, B + lowSize, lowSize, W20, seedOf(settings.seed, frame, 8)));
      zLow = unit(std::vector<double>(l.begin() + lowSize, l.begin() + lowSize + (B - A)));
    }
    // The levels either side: of the recording next to what is made again,
    // 2.5 ms of it and up to 10 ms as long as each 2.5 ms more is within 6
    // dB of the first. (`steady` lets anything 20 dB under the loudest
    // pass: over 10 ms of it, a closure was made at the level of the burst
    // after it, 20 dB over the quiet it was - 煙幕 1:18.316 at 1.40x, found
    // by comparing each place with what was played twice, 2026-12-12.)
    const auto level = [&](long long from, long long to) {
      const auto h = highBand(segment(src, from - window, to + window), R);
      return rms(h, static_cast<size_t>(window), static_cast<size_t>(window + (to - from)));
    };
    const auto lowLevel = [&](long long from, long long to) {
      const auto l = mid(segment(own, from - lowSize, to + lowSize));
      return rms(l, static_cast<size_t>(lowSize), static_cast<size_t>(lowSize + (to - from)));
    };
    const long long chunk = std::max<long long>(1, W10 / 4);
    const auto span = [&](long long edge, int way, long long most) {
      const double first = level(way < 0 ? edge - chunk : edge, way < 0 ? edge : edge + chunk);
      long long n = 1;
      for (; n < 4 && (n + 1) * chunk <= most; ++n)
      {
        const double next = level(way < 0 ? edge - (n + 1) * chunk : edge + n * chunk, way < 0 ? edge - n * chunk : edge + (n + 1) * chunk);
        if (next > 2.0 * first || first > 2.0 * next)
          break;
      }
      return n * chunk;
    };
    // (Within the steady noise: under 1 kHz the level is of that alone, a
    // voice 20 ms off is in a filter that long.)
    // Where the steady noise ends with what is made again: its last 2.5 ms.
    const long long wL = span(s1 - mL, -1, eL - mL), wR = span(s1 + mR, +1, eR - mR);
    const long long inL = eL - mL >= chunk ? 0 : chunk, inR = eR - mR >= chunk ? 0 : chunk;
    const double levelL = level(s1 - mL - wL + inL, s1 - mL + inL), levelR = level(s1 + mR - inR, s1 + mR + wR - inR);
    const double lowL = lowLevel(s1 - mL - wL + inL, s1 - mL + inL), lowR = lowLevel(s1 + mR - inR, s1 + mR + wR - inR);
    fix.backAt = g0;
    const long long airFrom = s1 - F - 4 * lowSize;
    const auto slowAir = airflow(segment(src, airFrom, s1 + F + 4 * lowSize), R);
    const auto mixedAir = airflow(mixed, R);
    {
      char line[240];
      std::snprintf(line, sizeof line,
                    "made %s: %.1f ms at %.1f ms after; voice under %.0f Hz; fades %.1f ms; %.1f ms before and %.1f after made with it; "
                    "steady %.1f ms before, %.1f after; levels %.0f and %.0f dB over %.1f and %.1f ms",
                    clock(T / R).c_str(), back * 1000.0 / R, (g0 - T) * 1000.0 / R, voiceUnder, fade * 1000.0 / R, mL * 1000.0 / R,
                    mR * 1000.0 / R, eL * 1000.0 / R, eR * 1000.0 / R, decibels(levelL * levelL), decibels(levelR * levelR),
                    wL * 1000.0 / R, wR * 1000.0 / R);
      say(line);
    }
    fix.gapFrom = r0 - fade;
    fix.gap.resize(static_cast<size_t>(r1 + fade - fix.gapFrom));
    // (All of [A, B): outside what is made it is the copy, for the filter
    // that takes the voice out from under it.)
    std::vector<double> all(mixed);
    for (long long x = r0 - fade; x < r1 + fade; ++x)
    {
      const size_t i = static_cast<size_t>(x - A);
      const double v = std::clamp(static_cast<double>(x - r0) / (r1 - r0), 0.0, 1.0);
      // Each made part against the recording's own over the 10 ms about
      // either end of what is made again.
      double in = 1.0;
      if (x < r0 + fade)
        in = static_cast<double>(x - (r0 - fade)) / (2 * fade);
      else if (x >= r1 - fade)
        in = 1.0 - static_cast<double>(x - (r1 - fade)) / (2 * fade);
      const double keep = std::cos(in * kPi / 2), made = std::sin(in * kPi / 2);
      const double high = keep * (mixed[i] - lo[i]) + made * std::sqrt((1.0 - v) * levelL * levelL + v * levelR * levelR) * zf[i];
      const double between =
          keep * (lo[i] - mixedAir[i]) + made * std::sqrt((1.0 - v) * lowL * lowL + v * lowR * lowR) * zLow[i];
      double air = mixedAir[i];
      if (x >= r0 && x < r1)
      {
        const double at = sourceOf(x) - static_cast<double>(airFrom);
        const size_t k = static_cast<size_t>(std::floor(at));
        const double frac = at - std::floor(at);
        air = (1.0 - frac) * slowAir[k] + frac * slowAir[k + 1];
      }
      all[i] = air + between + high;
    }
    if (voiceUnder > 0.0)
    {
      // Under the voice's top the copy as it dropped back, over 5 ms from
      // where it did; over it what is made.
      std::vector<double> dropped(mixed.size());
      for (long long x = A; x < B; ++x)
      {
        const double u = std::clamp(static_cast<double>(x - g0) / F, 0.0, 1.0);
        dropped[static_cast<size_t>(x - A)] = (1.0 - u) * src(x - on) + u * src(x - on - back);
      }
      const auto voice = under(dropped, R, 0.7 * voiceUnder, 1.3 * voiceUnder);
      const auto madeUnder = under(all, R, 0.7 * voiceUnder, 1.3 * voiceUnder);
      const long long edge = std::max<long long>(1, w1);
      for (long long x = r0 - fade; x < r1 + fade; ++x)
      {
        const size_t i = static_cast<size_t>(x - A);
        // (The two filters' ends: into the copy over 1 ms.)
        const double in = std::clamp(static_cast<double>(std::min(x - (r0 - fade), r1 + fade - 1 - x)) / edge, 0.0, 1.0);
        all[i] = in * (voice[i] + all[i] - madeUnder[i]) + (1.0 - in) * mixed[i];
      }
    }
    for (long long x = r0 - fade; x < r1 + fade; ++x)
      fix.gap[static_cast<size_t>(x - fix.gapFrom)] = all[static_cast<size_t>(x - A)];
    return true;
  };
  const auto lvx = [&](const auto &s, long long k) { return decibels(highs(s, k, k + w3) / 3.0); };
  // The summed squares under about 2 kHz (a moving average, its first null
  // there) over 5 ms from k: where a vowel or a voiced closure is.
  const int box = std::max(2, static_cast<int>(std::lround(R / 2000.0)));
  const auto lows = [&](const auto &s, long long k) {
    double sum = 0.0, e = 0.0;
    for (long long j = k - box; j < k; ++j)
      sum += s(j);
    for (long long j = k; j < k + F; ++j)
    {
      sum += s(j) - s(j - box);
      e += (sum / box) * (sum / box);
    }
    return e;
  };
  const auto ideal = [&](long long k) { return lvx(src, sourceAt(static_cast<double>(k))); };
  // The energy over 2 kHz over the 3 ms from k (Hann, a transform twice as
  // long or more): the highs alone, where the first difference (`lvx`)
  // still weighs what is under them.
  const int aboveSize = 1 << bitLength(2 * w3 - 1);
  const int aboveFrom = static_cast<int>(std::ceil(2000.0 * aboveSize / R));
  const auto above = [&](const auto &s, long long k) {
    std::vector<Complex> x(static_cast<size_t>(aboveSize), 0.0);
    for (int i = 0; i < w3; ++i)
      x[static_cast<size_t>(i)] = s(k + i) * (0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / w3));
    fft(x, false);
    double e = 0.0;
    for (int b = aboveFrom; b <= aboveSize / 2; ++b)
      e += std::norm(x[static_cast<size_t>(b)]);
    return decibels(e / w3);
  };
  const auto renderedHighs = [&](long long a, long long b) {
    double e = 0.0;
    for (long long k = a; k < b; ++k)
    {
      const double d = asRendered(k) - asRendered(k - 1);
      e += d * d;
    }
    return e / static_cast<double>(b - a) + 1.0e-15;
  };
  // Where a voice that starts after its onset has its beat: where what is
  // under 2 kHz comes up to within 10 dB of the voice's and stays there.
  // Where the wave first repeats (`voiceFrom`) is later than that - a "ga"
  // had its vowel at full level from its onset and its first clean period
  // 28 ms on, and taken for a burst with its vowel 28 ms after it the onset
  // was played 8 ms late (晚餐歌 0:30.879 at 1.40x; 71 of that song's 160
  // onsets were 6 ms or more late, 2026-12-15).
  const auto beatOf = [&](long long p, long long voiceAt) {
    if (std::getenv("PITCHNET_ONSET_BEAT_AT_VOICE") != nullptr)
      return voiceAt;
    const double voiced = std::max(lows(src, voiceAt), lows(src, voiceAt + F));
    long long beat = voiceAt;
    for (long long q = voiceAt - std::max(1, w / 2); q >= p; q -= std::max(1, w / 2))
    {
      if (lows(src, q) < 0.1 * voiced)
        break;
      beat = q;
    }
    return beat;
  };
  for (size_t i = 60; i + 8 < count;)
  {
    if (level[i] - level[i - 8] < 15.0)
    {
      ++i;
      continue;
    }
    const double peak = *std::max_element(level.begin() + static_cast<long>(i), level.begin() + static_cast<long>(i + 8));
    std::vector<double> before(level.begin() + static_cast<long>(i - 48), level.begin() + static_cast<long>(i - 4));
    std::sort(before.begin(), before.end());
    if (peak - before[before.size() / 2] < 18.0)
    {
      ++i;
      continue;
    }
    const long long p = scanFrom + static_cast<long long>(i) * step;
    i += 160;
    const long long T = static_cast<long long>(std::floor(timelineAt(static_cast<double>(p))));
    if (!inside(T - static_cast<int>(0.060 * R), T + static_cast<int>(0.080 * R)))
      continue;
    const double rate = (inputAt(static_cast<double>(T + w)) - inputAt(static_cast<double>(T - w))) / (2.0 * w);
    if (rate <= 0.0 || 1.0 / rate <= 1.0 + 1.0e-6)
      continue;
    const Typed *plosive = nullptr;
    for (const auto &t : typed)
      if (t.filled && t.type == NoiseType::Plosive && std::llabs(t.span.start - T) < static_cast<int>(0.015 * R))
      {
        plosive = &t;
        break;
      }
    // (The quiet after a sound is no span, but the onset after it is the
    // run's as it was while it was one: covered, 2 of them in 晚餐歌 at
    // 1.40x came out 14 ms late, 0:21.738 and 0:34.716.)
    const auto nearSpan = [&](const Span &s) {
      return s.start - static_cast<int>(0.060 * R) < T && T < s.end + static_cast<int>(0.060 * R);
    };
    const bool afterQuietTry = std::getenv("PITCHNET_ONSET_SKIP_AFTER_QUIET") == nullptr;
    if (plosive == nullptr && (std::any_of(noise.begin(), noise.end(), nearSpan) ||
                               (!afterQuietTry && std::any_of(quietAfter.begin(), quietAfter.end(), nearSpan))))
    {
      if (logging())
        say("skipped onset " + clock(T / R) + (std::any_of(noise.begin(), noise.end(), nearSpan) ? " near a span" : " near a quiet"));
      continue;
    }
    const double excess =
        10.0 * std::log10(renderedHighs(T - static_cast<int>(0.015 * R), T - w) /
                          (highs(src, p - static_cast<int>(0.015 * R), p - w) /
                               static_cast<double>(static_cast<int>(0.015 * R) - w) +
                           1.0e-15));
    if (excess < 3.0)
      continue;
    Fix fix;
    long long copyAt = 0;
    double difference = 0.0;
    if (plosive != nullptr)
    {
      const long long t0 = plosive->span.start;
      fix.shift = t0 - sourceAt(static_cast<double>(t0));
      fix.plosive = true;
      copyAt = p + fix.shift;
    }
    else
    {
      // Hand back where the run and the recording at rate 1 differ least.
      //
      // Placed for its hand-back all the way the copy is late against the
      // map by 0.29 of the way to it at 1.40x, 3 - 17 ms: its onset late and
      // its end where the map has it, a consonant 36 ms long came out 22 ms,
      // the vowel before it that much longer (the "z" of 煙幕 1:01.498 at
      // 1.40x, the copy 14.7 ms late; one of 40 onsets off the map by 6 - 16
      // ms there, 2026-12-11). So the onset is played where the map has it,
      // and past it the copy drops back to where it is placed for the
      // hand-back: over 5 ms, where the recording and itself that much
      // earlier are nearest and within 6 dB of each other (in a noise
      // anywhere, in a voice whole periods apart), what is played twice
      // starting 2 ms or more past the onset. How far it drops is set by
      // where it hands back, so the two are chosen together: in a voice the
      // hand-back that is a whole number of periods late.
      //
      // What is played twice has to be heard once. A vowel 18 ms after its
      // consonant's onset was reached by the copy on the map, 8 ms of it
      // played, and played again 15 ms on once the copy had dropped back -
      // heard as a catch (煙幕 3:30.328 at 1.40x). Kept off the vowel, the
      // copy dropped back inside the consonant instead, whose 10 ms burst
      // over 6 kHz, 7 dB over what follows it, then showed twice (the user,
      // 2026-12-11, both). And a pulse of creak with nothing after it is as
      // well played on the map: what is played twice there is the silence.
      // So of all of it, of what is under 2 kHz and of what is over, 5 ms
      // at a time, each either stays within 6 dB or is 20 dB or more under
      // the most there is of it around the onset. (Not held as well: a voice
      // in what is played twice has the two at the drop one wave, 0.85 alike
      // or more. It sent half the onsets late again and a voiced "z" with
      // them. Without it 煙幕 1:06.783 and 5:21.265 at 1.40x, 0.83 and 0.52
      // alike, show a mark of the vowel twice in the spectrogram; whether
      // that is heard is the user's to say, 2026-12-11.)
      const long long on = T - p; // the shift that has the onset on the map
      const long long grid = std::max(1, F / 2), gridFrom = p - F;
      std::vector<double> levelAt[3];
      double most[3] = {1.0e-12, 1.0e-12, 1.0e-12};
      for (long long k = gridFrom; k < p + static_cast<int>(0.085 * R); k += grid)
      {
        double e = 1.0e-12;
        for (long long i = 0; i < F; ++i)
          e += src(k + i) * src(k + i);
        const double low = lows(src, k) + 1.0e-12;
        const double each[3] = {e, low, std::max(e - low, 1.0e-12)};
        for (int b = 0; b < 3; ++b)
        {
          levelAt[b].push_back(each[b]);
          most[b] = std::max(most[b], each[b]);
        }
      }
      const auto steady = [&](long long from, long long to) {
        const long long a = std::max<long long>(0, (from - gridFrom) / grid);
        const long long z = std::min<long long>(static_cast<long long>(levelAt[0].size()) - 1, (to - gridFrom + grid - 1) / grid);
        if (z < a)
          return false;
        for (int b = 0; b < 3; ++b)
        {
          double least = levelAt[b][static_cast<size_t>(a)], top = least;
          for (long long i = a; i <= z; ++i)
          {
            least = std::min(least, levelAt[b][static_cast<size_t>(i)]);
            top = std::max(top, levelAt[b][static_cast<size_t>(i)]);
          }
          if (top > 3.98 * least && top > 0.01 * most[b])
            return false;
        }
        return true;
      };
      const auto dropBack = [&](long long h, long long shift, long long &at) {
        const long long late = shift - on;
        double nearest = -1.0;
        at = -1;
        for (long long x = T + late + 2 * w; x + 2 * F <= h; x += std::max(1, w / 4))
        {
          // The recording from where the copy lands to where it left.
          if (!steady(x - shift, x - on))
            continue;
          double ea = 1.0e-12, eb = 1.0e-12, ed = 0.0;
          for (long long k = 0; k < F; k += 2)
          {
            const double u = src(x + k - on), v = src(x + k - shift);
            ea += u * u;
            eb += v * v;
            ed += (u - v) * (u - v);
          }
          if (ea > 3.98 * eb || eb > 3.98 * ea)
            continue;
          const double apart = ed / (ea + eb);
          if (nearest < 0.0 || apart < nearest)
          {
            nearest = apart;
            at = x;
          }
        }
        return nearest;
      };
      double bestRatio = -1.0, bestCost = -1.0, bestApart = -1.0;
      long long bestH = 0, bestQ = 0, bestAt = -1;
      const int hStep = std::max(1, static_cast<int>(std::lround(0.0005 * R)));
      for (long long h = T + static_cast<int>(0.010 * R); h < T + static_cast<int>(0.060 * R); h += hStep)
      {
        const long long qq = sourceAt(static_cast<double>(h));
        double e = 0.0, s2 = 1.0e-12;
        for (long long k = 0; k < 2 * F; k += 4)
        {
          const double d = asRendered(h + k) - src(qq + k);
          e += d * d;
          s2 += src(qq + k) * src(qq + k);
        }
        // Both as a share of the level there: the hand-back's difference, and
        // the drop back's (as two noises, 1, where it cannot be made).
        long long at = -1;
        double apart = 0.0;
        if ((h - qq) - on >= static_cast<int>(0.0005 * R))
        {
          apart = dropBack(h, h - qq, at);
          if (at < 0 || apart > 1.0)
          {
            apart = 1.0;
            at = -1;
          }
        }
        const double cost = e / s2 + apart;
        if (bestCost < 0.0 || cost < bestCost)
        {
          bestCost = cost;
          bestRatio = e / s2;
          bestH = h;
          bestQ = qq;
          bestAt = at;
          bestApart = apart;
        }
      }
      fix.h = bestH;
      fix.shift = bestH - bestQ;
      copyAt = bestH - (bestQ - p);
      difference = decibels(bestRatio);
      // Rule 30 (above): in a voice, a beat at a time.
      bool byPeriod = false;
      {
        int period = 0;
        const long long voiceAt = voiceFrom(p + 2 * w, p + static_cast<int>(0.060 * R), period);
        // (Rule 29) Dropped back before the voice, all of it - what it lands
        // on, what it leaves and the fade between them: as it was, at once.
        const bool inNoise = bestAt >= 0 && bestAt - on + F <= voiceAt;
        if (voiceAt >= 0 && !inNoise)
        {
          // The voice's own onset on the map; a voice that starts later, its
          // start on the map (the beat is heard at the vowel), and what is
          // before it late by its length times (1 - 1/ratio).
          long long wanted = on;
          if (logging())
          {
            std::string l = "beat of " + clock(T / R) + " voice " + std::to_string((voiceAt - p) * 1000 / static_cast<long long>(R)) + " ms after, beat " +
                            std::to_string((beatOf(p, voiceAt) - p) * 1000 / static_cast<long long>(R)) + " ms; lows";
            for (long long q = p - 2 * F; q <= voiceAt + F; q += F)
              l += " " + std::to_string(static_cast<int>(std::lround(decibels(lows(src, q) / F))));
            say(l);
          }
          if (const long long beat = beatOf(p, voiceAt); beat - p > F)
            wanted = std::max<long long>(on, static_cast<long long>(std::floor(timelineAt(static_cast<double>(beat)))) - beat);
          auto beats = beatAtATime(voiceAt, period, wanted, T + static_cast<int>(0.010 * R),
                                   T + static_cast<int>(0.060 * R), last + 4 * F, 0, 0, 1);
          // (Never further off than before rule 45: where that holds nothing,
          // what held before it - the voice's start by where its wave first
          // repeats, the 12 nearest as they come. 少女レイ 1:51.854 at 1.40x
          // was 4.4 ms late with three beats dropped, and with nothing held
          // 14 ms late.)
          if (!beats.held)
          {
            long long before = on;
            if (voiceAt - p > F)
              before = std::max<long long>(on, static_cast<long long>(std::floor(timelineAt(static_cast<double>(voiceAt)))) - voiceAt);
            beats = beatAtATime(voiceAt, period, before, T + static_cast<int>(0.010 * R), T + static_cast<int>(0.060 * R),
                                last + 4 * F, 0, 0, 2);
          }
          if (beats.held)
          {
            byPeriod = true;
            bestH = beats.h;
            bestQ = beats.q;
            bestAt = -1;
            fix.h = beats.h;
            fix.shift = beats.shift;
            fix.periodAt = beats.at;
            fix.periodBy = beats.by;
            copyAt = p + beats.shift;
            difference = decibels(beats.ratio);
          }
          // No hand-back to drop a beat at a time to: not at once either,
          // out of step in the voice (9 of the 10 such in 晚餐歌 at 1.40x
          // were -0.17 to 0.21 alike across the drop; 0:51.110, 1:56.729 and
          // 2:02.829 the user heard, 2026-12-12). Rule 28's whole periods,
          // or late by all of it.
          else
            bestAt = -1;
        }
      }
      // Rule 28. No place to drop back at once: the onset late by all of
      // it (3 to 17 ms at 1.40x; 23 of 105 onsets of 煙幕 and 73 of 144 of
      // 少女レイ, 20 and 73 of them with a voice within 60 ms). In a voice
      // the copy drops back a period at a time instead: each time what is
      // played twice is one beat of the voice, like the one before it, so
      // the grain stays (a phase vocoder had it gone: 煙幕 5:18.236, the
      // user, 2026-12-11) and nothing of the vowel as it changes is played
      // over. The voice starts where the map has it - the beat is heard at
      // the vowel - so what is before it, a burst with no steady part to
      // play twice, is late by its own length times (1 - 1/ratio) only.
      // (Where rule 30 found no hand-back to drop a beat at a time to.)
      if (!byPeriod && bestAt < 0 && fix.shift - on >= static_cast<int>(0.0005 * R))
      {
        // Where the voice starts, in the recording.
        long long voiceAt = -1;
        int period = 0;
        for (long long q = p + 2 * w; q < p + static_cast<int>(0.030 * R); q += std::max(1, w / 2))
        {
          double apart = 2.0;
          const int lag = periodOf(q, 0, apart);
          if (lag > 0 && apart < 0.15)
          {
            voiceAt = q;
            period = lag;
            break;
          }
        }
        // Where the run takes over it is the wave of the recording `late`
        // behind, and in a voice the run before that is the same wave still
        // (it plays each beat at the recording's own length and some of
        // them twice). So the copy joins it from any whole number of
        // periods less behind, and no other: the onset is late by what is
        // left of `late` after whole periods, under one period.
        const long long late = fix.shift;
        // Where the copy starts: the voice's own onset on the map; a voice
        // that starts later, its start on the map (the beat is heard at the
        // vowel), and what is before it late by its length times (1 -
        // 1/ratio). (By the voice's beat, and where that holds nothing by
        // where its wave first repeats, as before rule 45.)
        bool placed = false;
        for (const bool asBefore : {false, true})
        {
        if (placed)
          break;
        long long wanted = on;
        if (const long long beat = voiceAt >= 0 ? (asBefore ? voiceAt : beatOf(p, voiceAt)) : p; beat - p > F)
          wanted = std::max<long long>(on, static_cast<long long>(std::floor(timelineAt(static_cast<double>(beat)))) - beat);
        int whole = voiceAt >= 0 ? static_cast<int>(std::floor(static_cast<double>(late - wanted) / period + 0.5)) : 0;
        if (logging() && whole < 1)
          fix.why += voiceAt < 0 ? " [no voice within 30 ms]"
                                 : std::string(asBefore ? " [as before:" : " [") + " under half a period late of where it is wanted, " +
                                       std::to_string((late - wanted) * 1000 / static_cast<long long>(R)) + " ms of " +
                                       std::to_string(period * 1000 / static_cast<int>(R)) + "]";
        if (whole >= 1)
        {
          // The drops: each as many periods as fit under 13 ms, faded over
          // one period or 5 ms, between a period into the voice and the
          // hand-back.
          const int each = std::max(1, lagHigh / period);
          const long long from = voiceAt + wanted + period, to = bestH - std::min<long long>(F, period) - w;
          const int all = whole;
          int drops = (whole + each - 1) / each;
          long long gap = static_cast<long long>(std::min(each, whole)) * period + F + w;
          if (to > from)
            drops = std::min<long long>(drops, (to - from) / gap + 1);
          else
            drops = 0;
          whole = std::min(whole, drops * each);
          std::vector<long long> at, by;
          long long behind = late;
          bool held = false;
          // Two beats many periods apart are less alike than two next to
          // each other: where these drops do not hold, more of them and
          // each of fewer periods, as long as they fit their fades apart.
          for (int tries = 0; drops >= 1 && !held; ++tries)
          {
          if (tries > 0)
          {
            ++drops;
            if (drops > all)
              break;
            whole = all;
            // (A drop fades over its own length or 5 ms.)
            gap = static_cast<long long>((all + drops - 1) / drops) * period +
                  std::min<long long>(F, static_cast<long long>((all + drops - 1) / drops) * period) + w;
            if (to - from < static_cast<long long>(drops - 1) * gap)
              break;
            at.clear();
            by.clear();
            behind = late;
          }
          held = true;
          for (int i = drops - 1; i >= 0 && held; --i)
          {
            const int count = whole / drops + (i < whole % drops ? 1 : 0);
            // Each drop where the two beats are most alike, of the places
            // that leave the drops their fades apart: the whole room for
            // one drop, and for more than one, about its even place by half
            // of what the spacing has over a drop and its fade.
            long long first = from, last = to;
            if (drops > 1)
            {
              const long long even = from + (to - from) * i / (drops - 1);
              const long long slack = std::max<long long>(0, ((to - from) / (drops - 1) - gap) / 2);
              first = std::max(from, even - slack);
              last = std::min(to, even + slack);
            }
            long long x = first;
            int lag = 0;
            double apart = 2.0;
            for (long long tryAt = first; tryAt <= last; tryAt += std::max(1, w / 2))
            {
              double far = 2.0;
              // Before the drop the copy is `lag` less behind than after it.
              const int found = periodOf(tryAt - behind, count * period, far);
              if (found > 0 && far < apart)
              {
                apart = far;
                lag = found;
                x = tryAt;
              }
            }
            held = lag > 0 && apart < 0.15;
            // (By the voice's beat only what the seams' measure holds, as a
            // beat at a time above: 0.7 alike over the fade or 10 ms.)
            if (held && !asBefore)
            {
              const long long length = std::min<long long>(F, lag), n = std::max<long long>(length, 2 * F),
                              from = x + length / 2 - n / 2;
              double ea = 1.0e-20, eb = 1.0e-20, ab = 0.0;
              for (long long k = from; k < from + n; ++k)
              {
                const double u = src(k - (behind - lag)), v = src(k - behind);
                ea += u * u;
                eb += v * v;
                ab += u * v;
              }
              held = ab / std::sqrt(ea * eb) >= 0.7;
            }
            at.insert(at.begin(), x);
            by.insert(by.begin(), lag);
            behind -= lag;
          }
          }
          if (logging() && !(held && behind >= on - period / 2))
            fix.why += std::string(asBefore ? " [as before:" : " [") + (drops < 1 ? " no room for a drop" : !held ? " the beats not alike" : " past the map") +
                       ", " + std::to_string(all) + " periods of " + std::to_string(period * 1000 / static_cast<int>(R)) + " ms in " +
                       std::to_string((to - from) * 1000 / static_cast<long long>(R)) + " ms]";
          if (held && behind >= on - period / 2)
          {
            fix.shift = behind;
            fix.periodAt = at;
            fix.periodBy = by;
            copyAt = p + behind;
            placed = true;
          }
        }
        }
      }
      // Rule 45. A burst with its voice later (a "k", a "t", the "g" of a
      // "ga" whose vowel comes up 18 ms after it) and no place to drop back
      // at once was late by its distance to the voice times (1 - 1/ratio),
      // 5 to 14 ms at 1.40x, the noise between the two that much shorter
      // than the map has it (晚餐歌 at 1.40x: 71 of 160 onsets 6 ms or more
      // late, the six places furthest from the recording in the whole song
      // among them, 2026-12-15). The onset is played where the map has it,
      // and the time the copy is to be behind by the voice is made again as
      // noise before the voice's beat, as rule 39 makes a drop: where there
      // is 5 ms of noise at one level to make it of. Past it the copy is as
      // far behind as it was placed, and its beats are dropped as they were.
      if (bestAt < 0 && !fix.plosive && fix.shift - on >= static_cast<int>(0.0005 * R) && kMakeTheDropAgain &&
          std::getenv("PITCHNET_ONSET_LATE") == nullptr)
      {
        int period = 0;
        const long long voiceAt = voiceFrom(p + 2 * w, p + static_cast<int>(0.060 * R), period);
        const long long beat = voiceAt >= 0 ? beatOf(p, voiceAt) : -1;
        bool onTheMap = false;
        if (beat - p > F)
        {
          Fix trial = fix;
          trial.back = fix.shift - on;
          trial.shift = on;
          trial.backAt = beat + on - F;
          if (makeTheDrop(trial, T, on, beat, steady))
          {
            fix = std::move(trial);
            copyAt = T;
            onTheMap = true;
          }
          // No noise between the two to make it of: the voice is there from
          // the onset (the "g" of that "ga": harmonics from its first
          // millisecond, what is under 2 kHz 18 ms after). Then the onset is
          // the voice's, on the map, and the copy drops a beat at a time as
          // far on as it takes - a hand-back up to 100 ms after, where 60
          // had no room for the three beats.
          else if (std::getenv("PITCHNET_ONSET_NO_LONGER_BEATS") == nullptr)
          {
            const auto beats = beatAtATime(voiceAt, period, on, T + static_cast<int>(0.010 * R),
                                           T + static_cast<int>(0.100 * R), last + 4 * F, 0, 0, 1);
            if (beats.held)
            {
              fix.h = beats.h;
              fix.shift = beats.shift;
              fix.periodAt = beats.at;
              fix.periodBy = beats.by;
              copyAt = p + beats.shift;
              difference = decibels(beats.ratio);
              onTheMap = true;
            }
            else if (logging())
              fix.why += " [no noise to make the drop of, no beat at a time" + beats.note + "]";
          }
        }
        // Rule 46. What that left late (16, 16, 10 and 11 onsets of the four
        // songs at 1.40x, 6 ms and more): the voice's start with a beat at a
        // time looked for further (beatAtATime, mode 3) - as far on as the
        // voice goes before the next sound, with no 100 ms to end it, the
        // drops wherever the beats are alike. Also where the voice's beat
        // is at the onset itself and rule 28's whole periods did not hold.
        if (!onTheMap && voiceAt >= 0 && std::getenv("PITCHNET_ONSET_NO_FURTHER_BEATS") == nullptr)
        {
          // Only where that is nearer the map. A copy on the map at its onset
          // plays ahead of the map from there - at 1.40x 0.29 ms more each
          // ms - until its first drop, and a voice that is not one wave for
          // its first 57 ms was 16 ms ahead by then, where late it had been 3
          // ms off (六等星 3:59.900 at 1.40x: the harmonics off the
          // recording's for 180 ms, seen against the map). So by how far off
          // the map the copy is at its furthest - at its onset, before and
          // after each drop - and the nearer of the two.
          // Nor on the map or as late as it was only: the onset a part of
          // that late, the rest dropped further on, is off the map by less
          // than either where the first place for a drop is far (the "ka" of
          // 六等星 3:45.181 at 1.40x: 14.7 ms late as it was, 17 ms ahead by
          // its first drop on the map). So at each quarter of the way, and
          // the one that is off by the least.
          const long long was = farthest(T, fix.shift, fix.periodAt, fix.periodBy);
          Beats beats;
          long long now = 0;
          for (int quarter = 0; quarter < (std::getenv("PITCHNET_FURTHER_ON_THE_MAP_ONLY") != nullptr ? 1 : 4); ++quarter)
          {
            const auto trial = beatAtATime(voiceAt, period, on + (fix.shift - on) * quarter / 4, T + static_cast<int>(0.010 * R), last + 4 * F,
                                           last + 4 * F, 0, 0, 3);
            if (!trial.held)
            {
              if (quarter == 0)
                beats = trial;
              continue;
            }
            const long long off = farthest(T, trial.shift, trial.at, trial.by);
            if (!beats.held || off < now)
            {
              beats = trial;
              now = off;
            }
          }
          if (beats.held && now >= was && std::getenv("PITCHNET_FURTHER_HOWEVER_FAR") == nullptr)
          {
            if (logging())
              fix.why += " [further: no nearer the map, " + std::to_string(now * 1000 / static_cast<long long>(R)) + " ms off against " +
                         std::to_string(was * 1000 / static_cast<long long>(R)) + "]";
          }
          else if (beats.held)
          {
            fix.h = beats.h;
            fix.shift = beats.shift;
            fix.periodAt = beats.at;
            fix.periodBy = beats.by;
            copyAt = p + beats.shift;
            difference = decibels(beats.ratio);
            onTheMap = true;
            if (logging())
              fix.why += " [further: held, " + std::to_string(now * 1000 / static_cast<long long>(R)) + " ms off at most, " +
                         std::to_string(was * 1000 / static_cast<long long>(R)) + " before]";
          }
          else if (logging())
            fix.why += " [further: none" + beats.note + "]";
        }
        // And an onset with no voice in the 60 ms after it (an "s", an "h",
        // a breath that starts at once): on the map, the time the copy is
        // to be behind made again as noise before its hand-back, as before
        // a voice's beat - where the noise holds one level.
        if (!onTheMap && voiceAt < 0 && fix.h > T && std::getenv("PITCHNET_ONSET_NO_NOISE_DROP") == nullptr)
        {
          Fix trial = fix;
          trial.back = fix.shift - on;
          trial.shift = on;
          trial.backAt = fix.h - trial.back - F;
          if (makeTheDrop(trial, T, on, p + static_cast<int>(0.060 * R), steady))
          {
            fix = std::move(trial);
            copyAt = T;
            onTheMap = true;
            if (logging())
              fix.why += " [no voice: made again]";
          }
          else if (logging())
            fix.why += " [no voice within 60 ms, no noise to make the drop of]";
        }
      }
      if (bestAt >= 0)
      {
        fix.backAt = bestAt;
        fix.back = fix.shift - on;
        fix.backAlike = 1.0 - bestApart;
        fix.shift = on;
        copyAt = T;
        if (kMakeTheDropAgain)
        {
          int period = 0;
          const long long voiceAt = voiceFrom(p + 2 * w, p + static_cast<int>(0.060 * R), period);
          makeTheDrop(fix, T, on, voiceAt >= 0 ? voiceAt : p + static_cast<int>(0.060 * R), steady);
        }
      }
    }
    // Back from the earlier onset while the run is smeared. After a plosive,
    // from where its fill has faded into the recording: past that the run is
    // already what the copy plays, and the quiet of the recording's own
    // closure there, taken for a clean run, stopped the copy short of the
    // ring before the span (少女レイ 2:48.624 at 1.30x: 15 ms of it left,
    // 10 - 18 dB over the recording).
    long long stopT = copyAt - static_cast<int>(0.045 * R);
    for (const auto &s : noise)
      if (s.end <= copyAt && s.end > stopT)
        stopT = s.end;
    // Back while the run is 3 dB or more over the ideal stretch, until 3 ms
    // are not: by the first difference, or (`overTwo`) over 2 kHz.
    const auto walkBack = [&](bool overTwo, bool &smeared) {
      const auto runAt = [&](long long x) { return overTwo ? above(run, x) : lvx(run, x); };
      const auto idealAt = [&](long long x) {
        return overTwo ? above(src, sourceAt(static_cast<double>(x))) : ideal(x);
      };
      long long k = std::min(T, copyAt);
      if (fix.plosive)
        k = std::min<long long>(k, plosive->span.start + F);
      long long q = k;
      smeared = false;
      int clean = 0;
      while (k > stopT)
      {
        k -= w / 2;
        // The map's own onset, not in the run yet (it rings late): neither
        // smeared nor clean. Taken for clean, 3 ms of it stopped the copy
        // short of the ring before it ("ka" 1:01.21 of 少女レイ 1.40x, the
        // copy 15 ms late: 17 ms of ring left, 7 - 18 dB over; 2026-12-09).
        if (idealAt(k) - runAt(k) >= 3.0)
          continue;
        if (runAt(k) - idealAt(k) >= 3.0)
        {
          clean = 0;
          q = k;
          smeared = true;
        }
        else
        {
          clean += w / 2;
          if (clean >= 3 * w)
            break;
        }
      }
      return q;
    };
    bool smeared = false, smearedHighs = false;
    const long long q = walkBack(false, smeared), qHighs = walkBack(true, smearedHighs);
    // Nothing rung ahead of a plosive: its fill's own fade is all there is.
    if (fix.plosive && !smeared)
      continue;
    // Over a voiced closure the first difference is the voice under 1.5 kHz,
    // 35 - 78 % of it: a ring 4 - 17 dB over the recording over 2.5 kHz, 8
    // ms of it, read as clean and stayed ("ho~do" 5:18.27 of 少女レイ 1.40x,
    // 2026-12-09). Over 2 kHz it is found; covered from there only where the
    // copy is stepped through a closure from where the first difference
    // stopped, and every step from the farther start lands past the vowel's
    // end. Elsewhere a voice goes on and the copy is not brought into step:
    // from farther back, up to 18 ms out of step, it played the vowel over
    // the map's (at 1.40x 10 onsets further from the recording, 5:07.08 by 5
    // dB under 1.5 kHz). Nor is the closure looked for again from there: the
    // recording at rate 1 from where the map is reached the onset itself,
    // taken for the vowel, and a voice 16 dB under it for a closure, then
    // spliced against itself. Played at rate 1 from farther back, the
    // vowel's voice ends 1 - 4 ms early, and a larger lead can crowd the
    // steps 5 ms apart (2:36.389: a faint flutter); the user heard both as
    // normal, the ring gone (2026-12-09). Rule 20 (2026-12-10): where the
    // copy late repeats nothing heard it needs no steps, and from the
    // farther start it plays straight on: covered only from where the first
    // difference stopped, a "d"'s burst rung ahead 20 ms over 2 kHz stayed,
    // 17 - 27 dB over the recording, heard as a consonant before it ("da"
    // 5:57.474 of 少女レイ 1.50x; the first difference 1 ms of it).
    const long long startFirst = std::max(stopT, q - 2 * w), startHighs = std::max(stopT, qHighs - 2 * w);
    Fix placed;
    bool stepped = false, replays = false, plainFar = false, ringLeft = false;
    for (int attempt = 0; attempt < 2; ++attempt)
    {
      if (attempt == 1 && !((stepped || !replays) && smearedHighs && startHighs < startFirst))
      {
        // Found over 2 kHz and not to be covered: left to the erase (5).
        ringLeft = smearedHighs && startHighs < startFirst;
        break;
      }
      const long long start = attempt == 0 ? startFirst : startHighs;
      fix.a = start - F;
      fix.swaps.clear();
      fix.leads.clear();
      bool landedPast = false;
      // Placed for its hand-back the copy is up to 13 ms late (or a few ms
      // early) against the map: read at rate 1 all the way back, it played
      // the vowel the map had already ended, heard again before the closure
      // ("mo~da" 0:52.94, "ho~do" 1:43.11 of 少女レイ stretched 1.30x whole,
      // 2026-12-09). So it starts as the recording where the map is, as the
      // run, and swaps to the copy for the hand-back where the two together
      // are quietest - in the closure - reaching it 2 ms before its onset (a
      // plosive's: where its span starts). Read slower to take up the
      // difference instead, the vowel's last ms came out some 11 semitones
      // down: a low thump at each vowel's end (the user, the same day).
      {
        // Where the map is, moved by up to 1.25 ms to where the recording is
        // nearest the run over the fade into the copy (still in the vowel
        // there: out of step the two dipped 5 - 8 dB).
        long long lead = static_cast<long long>(std::llround(inputAt(static_cast<double>(start)))) -
                         (start - fix.shift);
        {
          const int reachIn = std::max(1, static_cast<int>(0.00125 * R));
          double nearest = -1.0;
          long long chosen = lead;
          for (long long d = -reachIn; d <= reachIn; ++d)
          {
            double e = 0.0;
            for (long long x = start - F; x < start + F; x += 2)
            {
              const double diff = run(x) - src(x - fix.shift + lead + d);
              e += diff * diff;
            }
            if (nearest < 0.0 || e < nearest)
            {
              nearest = e;
              chosen = lead + d;
            }
          }
          lead = chosen;
        }
        const long long last = (fix.plosive ? std::min<long long>(copyAt - 2 * w, plosive->span.start)
                                            : copyAt - 2 * w) - F;
        // A swap at x from lead a to lead b, over the 5 ms it fades: how far
        // apart the two are (quiet, or in step where the closure is voiced).
        const auto cost = [&](long long x, long long a, long long b, int every) {
          double e = 0.0;
          for (long long k = 0; k < F; k += every)
          {
            const double d = src(x - fix.shift + a + k) - src(x - fix.shift + b + k);
            e += d * d;
          }
          return e * every;
        };
        // Only where the copy late would play again what the map has ended:
        // in some 5 ms up to where the last step may be, under 2 kHz, the map
        // fallen 10 dB or more under its loudest there (a closure) and the
        // copy late 6 dB or more over it. Through a voice that goes on (a
        // vowel into an "m", 0:54.174 of 少女レイ 1.30x: the map 5.7 dB under
        // its loudest, where the closures that repeated a vowel were 14 - 17)
        // what the late copy repeats is not heard, where steps there spliced
        // the voice at full level against itself 12.8 ms on, a low thump
        // (2026-12-09).
        // Rule 20 (2026-12-10): that missed a vowel's bright end played again
        // over the map's closure - 17 - 22 dB over the recording over 2 kHz,
        // only 5 dB over it under 2 kHz ("ho~do" 5:40.972 of 少女レイ 1.50x),
        // or the closure not seen at all, the vowel gone before the window
        // starts ("tsu~ka" 5:43.011: its loudest 16 dB under the vowel, the
        // copy 28 ms late). The map there, estimated at rate 1 from where it
        // starts, also ran on into the onset. So also: where the map really
        // is (sourceAt), 10 dB or more under the voice in the 100 ms before
        // the onset (a closure; the "m" at 0:54.174 3.8 dB under it), the
        // copy late 6 dB or more over it under 2 kHz, or over 2 kHz where the
        // copy is heard (within 20 dB of the loudest over 2 kHz from 100 ms
        // before the onset to 50 ms after it, as rule 13). From the farther
        // start (below) the lows count only within 10 dB of the voice: a
        // voiced closure's murmur 20 dB under it, 7 dB over the map's, is
        // the smaller error against a ring left before a "d" (5:57.474).
        double again = 0.0;
        {
          const int hop = std::max(1, w / 2);
          if (attempt == 0)
          {
            double loudest = 0.0;
            for (long long x = start; x <= last; x += hop)
              loudest = std::max(loudest, lows(src, x - fix.shift + lead));
            for (long long x = start; x <= last; x += hop)
            {
              const double map = lows(src, x - fix.shift + lead);
              if (map <= loudest / 10.0)
                again = std::max(again, lows(src, x - fix.shift) / (map + 1.0e-12));
            }
          }
          const long long onset = copyAt - fix.shift;
          double voice = 0.0, voiceHighs = -300.0;
          for (long long k = onset - static_cast<long long>(0.100 * R); k < onset + static_cast<long long>(0.050 * R); k += hop)
          {
            if (k < onset)
              voice = std::max(voice, lows(src, k));
            voiceHighs = std::max(voiceHighs, above(src, k));
          }
          for (long long x = start; x <= last; x += hop)
          {
            const long long m = sourceAt(static_cast<double>(x));
            const double map = lows(src, m);
            if (map > voice / 10.0)
              continue;
            const double lateLows = lows(src, x - fix.shift);
            if (attempt == 0 || lateLows > voice / 10.0)
              again = std::max(again, lateLows / (map + 1.0e-12));
            const double late = above(src, x - fix.shift);
            if (late >= voiceHighs - 20.0)
              again = std::max(again, std::pow(10.0, (late - above(src, m)) / 10.0));
          }
        }
        if (attempt == 0)
          replays = again >= 3.98;
        if (again < 3.98 && (attempt == 0 || !stepped))
          lead = 0;
        plainFar = attempt == 1 && lead == 0;
        fix.again = decibels(again);
        // A voice under the closure (a "d", the vowel's ring): its period, 2
        // to 10 ms, where the recording repeats itself over the 15 ms up to
        // where the last step may be (normalised, 0.5 or more); 0 if it does
        // not.
        long long period = 0;
        {
          const int shortest = static_cast<int>(0.002 * R), longest = static_cast<int>(0.010 * R),
                    span = static_cast<int>(0.005 * R);
          const long long from = last + F - fix.shift - span - longest;
          std::vector<double> alike(static_cast<size_t>(longest + 1), 0.0);
          double most = 0.0;
          for (int tau = shortest; tau <= longest; ++tau)
          {
            double xy = 0.0, xx = 0.0, yy = 0.0;
            for (long long k = from; k < from + span; k += 2)
            {
              const double u = src(k), v = src(k + tau);
              xy += u * v;
              xx += u * u;
              yy += v * v;
            }
            alike[static_cast<size_t>(tau)] = xx > 0.0 && yy > 0.0 ? xy / std::sqrt(xx * yy) : 0.0;
            most = std::max(most, alike[static_cast<size_t>(tau)]);
          }
          // The shortest within 10 % of the best: a period, not two.
          if (most >= 0.5)
            for (int tau = shortest + 1; tau < longest; ++tau)
              if (alike[static_cast<size_t>(tau)] >= 0.9 * most && alike[static_cast<size_t>(tau)] >= alike[static_cast<size_t>(tau - 1)] &&
                  alike[static_cast<size_t>(tau)] >= alike[static_cast<size_t>(tau + 1)])
              {
                period = tau;
                break;
              }
        }
        // In 1 to 4 steps, each found near its aim, chosen together for the
        // farthest apart of them (then all of them); the fewest steps unless
        // more are 1 dB nearer. Over a voice each step skips whole periods
        // and an equal share of what is left over: one splice half a period
        // out cancels the voice for a moment, a knock ("mo~da" 0:52.94 of
        // 少女レイ 1.30x, 2026-12-09), where four an eighth out each dip it
        // under 1 dB. Elsewhere the steps share the lead equally.
        // Under 2 kHz over 5 ms from any point near here, as `lows`, from a
        // running sum.
        const long long p0 = std::min(start - fix.shift - std::max<long long>(0, -lead) - period,
                                      sourceAt(static_cast<double>(start))) - F;
        const long long p1 = std::max(copyAt - fix.shift + std::max<long long>(0, lead) + period,
                                      sourceAt(static_cast<double>(copyAt))) + 2 * F;
        std::vector<double> under(static_cast<size_t>(p1 - p0 + 1), 0.0);
        {
          double sum = 0.0;
          for (long long j = p0 - box; j < p0; ++j)
            sum += src(j);
          for (long long j = p0; j < p1; ++j)
          {
            sum += src(j) - src(j - box);
            under[static_cast<size_t>(j - p0 + 1)] = under[static_cast<size_t>(j - p0)] + (sum / box) * (sum / box);
          }
        }
        const auto lowsAt = [&](long long k) {
          return k >= p0 && k + F <= p1 ? under[static_cast<size_t>(k + F - p0)] - under[static_cast<size_t>(k - p0)]
                                        : lows(src, k);
        };
        // Whether the copy at lead b from x0 to x1 swells again: falls 4 dB
        // or more under where it was and rises 4 dB or more again, there 6 dB
        // or more over where the map is and heard (all under 2 kHz, over 5
        // ms every 1.25). Landed in a vowel that dips and comes back before
        // a closure shorter than the lead, the copy plays the vowel's last
        // swell again after the map has ended it ("ho~do" 5:18.27 of 少女レイ
        // 1.40x: a closure of 5 - 7 ms, the lead 22, one step 32 ms before;
        // 7 dB down and up to -27 dB, 8 - 10 dB over the map, the tail heard
        // twice). A copy that only fades, or starts low and holds, is heard
        // as the vowel ending a little later: 2 dB or less at every other
        // step of the whole song at 1.30x and 1.40x (2026-12-09). Heard:
        // within 20 dB of the loudest in the recording from 100 ms before
        // the onset to 50 ms after; under that a closure's own murmur rises
        // and falls as much (in a test's silence, a breath of noise).
        double heard = 0.0;
        for (long long k = copyAt - fix.shift - static_cast<long long>(0.100 * R);
             k < copyAt - fix.shift + static_cast<long long>(0.050 * R); k += std::max(1, w / 2))
          heard = std::max(heard, lows(src, k) / 100.0);
        const auto swells = [&](long long x0, long long x1, long long b) {
          std::vector<double> copy;
          std::vector<char> over;
          for (long long x = x0; x < x1; x += std::max(1, w / 2))
          {
            copy.push_back(lowsAt(x - fix.shift + b));
            over.push_back(copy.back() >= heard && copy.back() >= 3.98 * lowsAt(sourceAt(static_cast<double>(x))) ? 1 : 0);
          }
          double top = 0.0;
          for (size_t m = 0; m < copy.size(); ++m)
          {
            top = std::max(top, copy[m]);
            if (top < 2.51 * copy[m])
              continue;
            for (size_t k = m + 1; k < copy.size(); ++k)
              if (over[k] != 0 && copy[k] >= 2.51 * copy[m])
                return true;
          }
          return false;
        };
        // Where the vowel before the closure ends: past the last 3 ms within
        // 15 dB of the loudest (over 2 kHz, the closure's voice bar under
        // it) in the recording from as far back as the copy may read to the
        // onset. A step that lands before it plays the vowel's end again after
        // the map has ended it ("ho~do" 5:18.27 of 少女レイ 1.40x: in a closure
        // of 15 ms the last step 24.7 ms before the copy's onset, the vowel's
        // last 10 ms again, 5 - 22 dB over the recording over 1.7 kHz; the
        // user, 2026-12-09: the tail wants to come out, not clean before the
        // "d"). So the steps are first sought among those that land past it,
        // and only where none fit (a closure shorter than the steps need,
        // as at most onsets) as they were, nearest wherever they land.
        long long ended = 0;
        bool closes = false;
        {
          const int hop = std::max(1, w / 2);
          const long long m0 = std::min(start - fix.shift, sourceAt(static_cast<double>(start))),
                          m1 = sourceAt(static_cast<double>(T - w)) - w3;
          double loudest = 0.0;
          for (long long m = m0; m < m1; m += hop)
            loudest = std::max(loudest, highs(src, m, m + w3));
          long long after = -1;
          for (long long m = m0; m < m1; m += hop)
            if (highs(src, m, m + w3) * 31.6 >= loudest)
              after = m;
          if (after >= 0 && after + hop < m1)
          {
            closes = true;
            ended = after + hop;
          }
        }
        // A click ahead of the onset in the closure (a "k"'s first, faint
        // release): in the 20 ms before the onset, once over 2 kHz within 6
        // dB of the closure's quietest, rising 10 dB or more over it and
        // falling 6 dB or more under its peak again before the onset. The steps hold the copy near
        // the closure's far end, each going back about as far as it went on:
        // a step back over a click the copy has read played it once a step -
        // four times 5 ms apart before "ki" (3:10.981 of 少女レイ 1.30x, rule
        // 20 candidate; 13 dB over the closure, 7.5 ms before the burst; the
        // user, 2026-12-10). Only a click heard: within 30 dB of the loudest
        // over 2 kHz from 100 ms before the onset to 50 ms after (that one
        // 29.2 dB under it; avoided too, those 34 - 36 dB under made the
        // steps land in the vowel, 10 dB over the recording under 2 kHz at
        // 4:17.836, 1:06.995 of 1.30x). The steps are first sought among those that do
        // not step back over a click the copy has read (as rule 14's past
        // the vowel's end), and only where none fit as they were: with none,
        // the copy late played the vowel's end again under 2 kHz, 8 - 13 dB
        // over the recording (1:06.960, 2:45.017 of 1.30x).
        long long clickFrom = -1, clickTo = -1;
        {
          const int hop = std::max(1, w / 2);
          const long long onsetAt = copyAt - fix.shift;
          long long quietest = -1;
          double floor = 0.0;
          for (long long m = onsetAt - static_cast<long long>(0.020 * R); m + w3 <= onsetAt; m += hop)
          {
            const double e = above(src, m);
            if (quietest < 0 || e < floor)
            {
              floor = e;
              quietest = m;
            }
          }
          long long rise = -1;
          double peak = -300.0;
          bool quiet = false; // once within 6 dB of the quietest: in the closure
          for (long long m = onsetAt - static_cast<long long>(0.020 * R); quietest >= 0 && m + w3 <= onsetAt; m += hop)
          {
            const double e = above(src, m);
            quiet = quiet || e <= floor + 6.0;
            if (!quiet)
              continue;
            if (rise < 0 && e >= floor + 10.0)
              rise = m;
            if (rise < 0)
              continue;
            peak = std::max(peak, e);
            if (e <= peak - 6.0)
            {
              double loudest = -300.0;
              for (long long k = onsetAt - static_cast<long long>(0.100 * R); k < onsetAt + static_cast<long long>(0.050 * R); k += hop)
                loudest = std::max(loudest, above(src, k));
              if (peak >= loudest - 30.0)
              {
                clickFrom = rise;
                clickTo = m + w3;
              }
              break;
            }
          }
        }
        // Whether a step at x from lead a to b plays a click again.
        const auto repeatsClick = [&](long long x, long long a, long long b) {
          return clickFrom >= 0 && x - fix.shift + a + F > clickFrom && x - fix.shift + b < clickTo;
        };
        struct Path
        {
          double worst = 0.0, total = 0.0;
          std::vector<long long> at, through;
          long long now = 0, from = 0;
        };
        const int stride = std::max(1, w / 2);
        const long long reach = period > 0 ? std::max<long long>(4, period / 8) : std::max(1, static_cast<int>(0.00125 * R));
        double best = -1.0;
        for (int pass = closes ? 0 : 2; pass < 4 && fix.swaps.empty(); ++pass)
        for (int n = 1; n <= 4 && lead != 0; ++n)
        {
          const bool past = pass < 2, clean = pass % 2 == 0;
          // Where each step aims, the lead left after it.
          std::vector<long long> aims(static_cast<size_t>(n), 0);
          {
            const long long whole = period > 0 ? static_cast<long long>(std::llround(static_cast<double>(lead) / period)) : 0;
            const long long over = lead - whole * period;
            long long left = lead;
            for (int i = 0; i < n; ++i)
            {
              const long long periods = whole * (i + 1) / n - whole * i / n;
              const long long share = over * (i + 1) / n - over * i / n;
              left -= periods * period + share;
              aims[static_cast<size_t>(i)] = left;
            }
          }
          std::vector<Path> beam{Path{0.0, 0.0, {}, {}, lead, start + F}};
          for (int i = 0; i < n && !beam.empty(); ++i)
          {
            const bool final = i + 1 == n;
            const long long aim = aims[static_cast<size_t>(i)];
            const long long to = last - static_cast<long long>(n - 1 - i) * F;
            struct Step
            {
              double worst, total;
              size_t path;
              long long x, b;
            };
            const auto before = [](const Step &l, const Step &r) {
              return l.worst != r.worst ? l.worst < r.worst : l.total < r.total;
            };
            std::vector<Step> steps;
            for (size_t p = 0; p < beam.size(); ++p)
            {
              const auto &path = beam[p];
              // Between the lead now and 0 - over a voice give or take a
              // period, a step may go back a little where its share is.
              const long long lo = final ? 0 : std::max(std::min<long long>(0, path.now) + 1 - period, aim - reach);
              const long long hi = final ? 0 : std::min(std::max<long long>(0, path.now) - 1 + period, aim + reach);
              // Until a step is done the copy still reads its lead further on:
              // that must not reach the onset (as the last step may not). It
              // did at 71 of 111 onsets, the onset heard early - a "d" three
              // times (0:52.969), a click before an onset (0:55.274 of 少女レイ
              // 1.30x, 2026-12-09).
              // Nor may the copy swell again, up to this step from the one
              // before or, after the last, up to where the last step may be
              // (above; past it the onset's own rise).
              for (long long x = path.from; x <= to && x + std::max<long long>(0, path.now) <= last; x += stride)
              {
                if ((!path.at.empty() && swells(path.from - F, x, path.now)) || (final && swells(x, last + 1, 0)))
                  continue;
                for (long long b = lo; b <= hi; b += final ? 1 : 2)
                {
                  if ((past && x - fix.shift + b < ended) || (clean && repeatsClick(x, path.now, b)))
                    continue;
                  const double e = cost(x, path.now, b, 4);
                  steps.push_back({std::max(path.worst, e), path.total + e, p, x, b});
                }
              }
            }
            // The nearest for each lead it leaves: which the steps after it
            // find nearest depends on that, not on this step alone.
            std::sort(steps.begin(), steps.end(), [&](const Step &l, const Step &r) {
              return l.b != r.b ? l.b < r.b : before(l, r);
            });
            if (!past)
              steps.erase(std::unique(steps.begin(), steps.end(), [](const Step &l, const Step &r) { return l.b == r.b; }),
                          steps.end());
            else
            {
              // Landing past the vowel's end, a step that leaves the steps
              // after it more room (sooner) is kept too: the nearest alone
              // came latest, and the next could not land past it in time.
              std::vector<Step> kept;
              for (size_t k = 0; k < steps.size(); ++k)
                if (k == 0 || steps[k].b != steps[k - 1].b || steps[k].x < kept.back().x)
                  kept.push_back(steps[k]);
              steps = std::move(kept);
            }
            const size_t keep = steps.size();
            std::vector<Path> next;
            for (size_t k = 0; k < keep; ++k)
            {
              auto s = steps[k];
              const auto &path = beam[s.path];
              // Fine: to the sample, then measured over every sample.
              double nearest = -1.0;
              long long b = s.b;
              for (long long c = s.b - (final ? 0 : 3); c <= s.b + (final ? 0 : 3); ++c)
              {
                if (!final && (c <= std::min<long long>(0, path.now) - period || c >= std::max<long long>(0, path.now) + period))
                  continue;
                if ((past && s.x - fix.shift + c < ended) || (clean && repeatsClick(s.x, path.now, c)))
                  continue;
                const double e = cost(s.x, path.now, c, 1);
                if (nearest < 0.0 || e < nearest)
                {
                  nearest = e;
                  b = c;
                }
              }
              Path grown = path;
              grown.worst = std::max(path.worst, nearest);
              grown.total = path.total + nearest;
              grown.at.push_back(s.x);
              grown.through.push_back(path.now);
              grown.now = b;
              grown.from = s.x + F;
              next.push_back(std::move(grown));
            }
            beam = std::move(next);
          }
          // None in n steps may still fit in more, shorter ones: a step that
          // lands where the copy swells again is left out (below), and more
          // steps land later. Stopping here, a closure shorter than the lead
          // never got more than one (5:18.27 of 少女レイ 1.40x, 2026-12-09).
          if (beam.empty())
            continue;
          const auto chosen = std::min_element(beam.begin(), beam.end(), [](const Path &l, const Path &r) {
            return l.worst != r.worst ? l.worst < r.worst : l.total < r.total;
          });
          if (best < 0.0 || chosen->worst < best / 1.26)
          {
            best = chosen->worst;
            fix.swaps = chosen->at;
            fix.leads = chosen->through;
            landedPast = past;
          }
        }
      }
      if (attempt == 0)
      {
        stepped = !fix.swaps.empty();
        placed = fix;
      }
      else if (!landedPast && !plainFar)
        fix = placed;
    }
    const long long start = fix.a + F;
    fix.end = fix.plosive ? plosive->span.start + F : fix.h + 2 * F;
    // After a plosive the fill already plays the recording from the span's
    // start: what is left to cover can be shorter than the fade, which then
    // stops part way, into the same recording.
    if (!inside(fix.a, fix.end) || fix.end <= fix.a)
      continue;
    fix.copyAt = copyAt;
    // A ring found over 2 kHz that the copy was not taken back over (a voice
    // goes on under it): left to the erase (5).
    // Covered from there instead, the ring is still under the copy's fade
    // in, 10 ms of it: erased as well.
    if (!fix.plosive && smearedHighs && startHighs < startFirst && startHighs - F <= fix.a)
      fix.highsFrom = startHighs - F;
    fixes.push_back(std::move(fix));
    if (report != nullptr)
      report->onsets.push_back({static_cast<int>(T), static_cast<int>(copyAt), static_cast<int>(start),
                                static_cast<int>(fixes.back().h), static_cast<int>(fixes.back().shift),
                                excess, difference});
    if (report != nullptr)
    {
      report->onsets.back().backAt = static_cast<int>(fixes.back().backAt);
      report->onsets.back().back = static_cast<int>(fixes.back().back);
      report->onsets.back().backAlike = fixes.back().backAlike;
      if (!fixes.back().gap.empty())
      {
        report->onsets.back().madeFrom = static_cast<int>(fixes.back().gapFrom);
        report->onsets.back().madeTo = static_cast<int>(fixes.back().gapFrom + static_cast<long long>(fixes.back().gap.size()));
      }
    }
    if (report != nullptr)
      for (size_t i = 0; i < fixes.back().periodAt.size(); ++i)
      {
        report->onsets.back().periodAt.push_back(static_cast<int>(fixes.back().periodAt[i]));
        report->onsets.back().periodBy.push_back(static_cast<int>(fixes.back().periodBy[i]));
      }
    char text[160];
    std::snprintf(text, sizeof text, "onset %s excess %+.0f dB covered %.0f ms late %+.1f ms %s",
                  clock(T / R).c_str(), excess, (copyAt - start) * 1000.0 / R, (copyAt - T) * 1000.0 / R,
                  fixes.back().plosive ? "into the plosive" : "handed back");
    std::string steps;
    for (size_t i = 0; i < fixes.back().swaps.size(); ++i)
    {
      // The two over the fade, and how far apart (dB, root mean square).
      const auto &f = fixes.back();
      const long long x0 = f.swaps[i], la = f.leads[i], lb = i + 1 < f.leads.size() ? f.leads[i + 1] : 0;
      double ea = 0.0, eb = 0.0, ed = 0.0;
      for (long long k = 0; k < F; ++k)
      {
        const double u = src(x0 + k - f.shift + la), v = src(x0 + k - f.shift + lb);
        ea += u * u;
        eb += v * v;
        ed += (u - v) * (u - v);
      }
      char one[128];
      std::snprintf(one, sizeof one, " | %+.2f ms at %.1f ms before (%.0f/%.0f dB, apart %.0f dB)", la * 1000.0 / R,
                    (copyAt - x0) * 1000.0 / R, decibels(ea / F), decibels(eb / F), decibels(ed / F));
      steps += one;
    }
    char more[96];
    if (!fixes.back().periodAt.empty())
    {
      long long all = 0;
      for (const long long by : fixes.back().periodBy)
        all += by;
      std::snprintf(more, sizeof more, " (late %+.0f dB) %d periods, %.1f ms, from %.1f ms after", fixes.back().again,
                    static_cast<int>(fixes.back().periodAt.size()), all * 1000.0 / R,
                    (fixes.back().periodAt.front() - copyAt) * 1000.0 / R);
    }
    else if (fixes.back().backAt >= 0)
      std::snprintf(more, sizeof more,
                    fixes.back().gap.empty() ? " (late %+.0f dB) back %.1f ms at %.1f ms after (alike %.2f)"
                                             : " (late %+.0f dB) made again %.1f ms at %.1f ms after (alike %.2f)",
                    fixes.back().again, fixes.back().back * 1000.0 / R, (fixes.back().backAt - copyAt) * 1000.0 / R,
                    fixes.back().backAlike);
    else
      std::snprintf(more, sizeof more, " (late %+.0f dB)", fixes.back().again);
    say(std::string(text) + more + steps + fixes.back().why);
  }
  // Every fix fades from the run as it stood before any of them.
  for (auto &fix : fixes)
    for (long long x = fix.a; x < fix.end; ++x)
      fix.base.push_back(rendered[x - first]);
  // What a fix's copy plays at `x`.
  const auto copyOf = [&](const Fix &fix, long long x) {
    // (Rule 45: past what is made again the copy is `back` further behind,
    // and its beats are dropped from there.)
    const long long base = fix.shift + (!fix.gap.empty() && x >= fix.gapFrom ? fix.back : 0);
    double r = src(x - base);
    if (!fix.periodAt.empty() && x >= fix.periodAt.front())
    {
      // One beat of a voice faded into the one before it: the same wave.
      long long behind = base;
      size_t i = 0;
      while (i + 1 < fix.periodAt.size() && x >= fix.periodAt[i + 1])
        behind += fix.periodBy[i++];
      const double v = std::clamp(static_cast<double>(x - fix.periodAt[i]) / std::min<long long>(F, fix.periodBy[i]), 0.0, 1.0);
      r = (1.0 - v) * src(x - behind) + v * src(x - behind - fix.periodBy[i]);
    }
    if (!fix.gap.empty())
    {
      if (x >= fix.gapFrom && x < fix.gapFrom + static_cast<long long>(fix.gap.size()))
        r = fix.gap[static_cast<size_t>(x - fix.gapFrom)];
    }
    else if (fix.backAt >= 0 && x >= fix.backAt)
    {
      // Two noises faded across each other dip 3 dB half way: made up by
      // how unlike the two are, so the level holds.
      const double v = std::clamp(static_cast<double>(x - fix.backAt) / F, 0.0, 1.0);
      r = ((1.0 - v) * r + v * src(x - fix.shift - fix.back)) /
          std::sqrt((1.0 - v) * (1.0 - v) + v * v + 2.0 * v * (1.0 - v) * fix.backAlike);
    }
    if (!fix.swaps.empty() && x < fix.swaps.back() + F)
    {
      size_t i = 0;
      while (i + 1 < fix.swaps.size() && x >= fix.swaps[i] + F)
        ++i;
      const long long a = fix.leads[i], b = i + 1 < fix.leads.size() ? fix.leads[i + 1] : 0;
      const double v = std::clamp(static_cast<double>(x - fix.swaps[i]) / F, 0.0, 1.0);
      r = (1.0 - v) * src(x - fix.shift + a) + v * src(x - fix.shift + b);
    }
    return r;
  };
  // (Rule 31) In a voice both fades are made in each frequency, from the run
  // as it stood: not where what it writes reaches another fix (the one
  // would be written over the other), and into the copy only where its onset
  // is past every frame that is turned (turned, a burst is spread over its
  // frame). The fade in ends where it does sample by sample and starts
  // earlier; the fade out starts where it does.
  const Wave stood = [&](long long x) { return x >= first && x < last ? static_cast<double>(rendered[x - first]) : 0.0; };
  std::vector<std::pair<long long, long long>> written;
  for (const auto &fix : fixes)
    written.push_back({fix.a, fix.end});
  for (size_t n = 0; n < fixes.size(); ++n)
  {
    auto &fix = fixes[n];
    const auto clear = [&](long long from, long long to) {
      for (size_t m = 0; m < written.size(); ++m)
        if (m != n && written[m].first < to && from < written[m].second)
          return false;
      return true;
    };
    const Wave copy = [&](long long x) { return copyOf(fix, x); };
    const long long in = fix.a + 2 * F - joinLength;
    if (fix.copyAt - (fix.a + 2 * F) >= joinHalf && clear(in - joinHalf, fix.a) && joins(in, joinLength, stood))
    {
      fix.in = join(in, joinLength, stood, copy);
      written.push_back({in - joinHalf, fix.a});
    }
    if (logging() && !fix.plosive && !fix.periodAt.empty() &&
        !(clear(fix.end, fix.h + joinLength + joinHalf) && joins(fix.h, joinLength, copy)))
      say("hand-back " + clock(fix.h / R) + " not joined: " + (!clear(fix.end, fix.h + joinLength + joinHalf) ? "another fix there" : "") +
          (!inside(fix.h - 3 * joinHalf, fix.h + joinLength + 3 * joinHalf) ? " outside the run" : "") + " periodic " +
          std::to_string(periodic(copy, fix.h + joinLength / 2 - std::max<long long>(joinLength, 2 * F) / 2, std::max<long long>(joinLength, 2 * F))));
    if (!fix.plosive && clear(fix.end, fix.h + joinLength + joinHalf) && joins(fix.h, joinLength, copy))
    {
      fix.out = join(fix.h, joinLength, copy, stood);
      written.push_back({fix.end, fix.h + joinLength + joinHalf});
    }
  }
  if (tellSeams)
    for (const auto &fix : fixes)
    {
      const auto base = [&](long long x) {
        return x >= fix.a && x < fix.end ? fix.base[static_cast<size_t>(x - fix.a)] : 0.0;
      };
      const auto at = [&](long long behind) { return [&src, behind](long long x) { return src(x - behind); }; };
      // What the copy is at each end of itself.
      const long long lead = fix.leads.empty() ? 0 : fix.leads.front();
      long long last = fix.shift + fix.back;
      for (const long long by : fix.periodBy)
        last += by;
      if (!fix.in.samples.empty())
        seam("into", fix.a + 2 * F - joinLength, joinLength, stood, at(fix.shift - lead), stood, &fix.in);
      else
        seam("into", fix.a, 2 * F, base, at(fix.shift - lead), base);
      for (size_t i = 0; i < fix.swaps.size(); ++i)
        seam("step", fix.swaps[i], F, at(fix.shift - fix.leads[i]),
             at(fix.shift - (i + 1 < fix.leads.size() ? fix.leads[i + 1] : 0)), at(fix.shift - fix.leads[i]));
      if (fix.backAt >= 0 && fix.gap.empty())
        seam("back", fix.backAt, F, at(fix.shift), at(fix.shift + fix.back), at(fix.shift));
      long long behind = fix.shift + (fix.gap.empty() ? 0 : fix.back);
      for (size_t i = 0; i < fix.periodAt.size(); ++i)
      {
        seam("beat", fix.periodAt[i], std::min<long long>(F, fix.periodBy[i]), at(behind), at(behind + fix.periodBy[i]), at(behind));
        behind += fix.periodBy[i];
      }
      if (!fix.plosive && !fix.out.samples.empty())
        seam("hand-back", fix.h, joinLength, at(last), stood, at(last), &fix.out);
      else if (!fix.plosive)
        seam("hand-back", fix.h, 2 * F, at(last), base, at(last));
    }
  for (const auto &fix : fixes)
  {
    for (long long x = fix.a; x < fix.end; ++x)
    {
      const double b = fix.base[static_cast<size_t>(x - fix.a)];
      const double r = copyOf(fix, x);
      if (x < fix.a + 2 * F)
      {
        const double v = static_cast<double>(x - fix.a) / (2 * F);
        put(x, (1.0 - v) * b + v * r);
      }
      else if (fix.plosive || x < fix.h)
        put(x, r);
      else
      {
        const double v = static_cast<double>(x - fix.h) / (2 * F);
        put(x, (1.0 - v) * r + v * b);
      }
    }
    for (const Joined *joined : {&fix.in, &fix.out})
      for (size_t k = 0; k < joined->samples.size(); ++k)
        put(joined->from + static_cast<long long>(k), joined->samples[k]);
  }

  // 5. The reference erase (對照擦除): between a vowel's end and the onset
  // the copy plays, what the run holds over the recording's closure is
  // brought down to it, cell by cell of a short transform; never raised, its
  // phase kept. From where the copy is the recording itself (after its last
  // step) nothing changes.
  if (!eraseEnabled())
    return;
  int wholeSize = 512;
  while (wholeSize < 0.008 * R)
    wholeSize *= 2;
  const double margin = std::pow(10.0, 3.0 / 20.0);
  const int ms = std::max(1, static_cast<int>(0.001 * R));
  // Where the recording starts playing as it is: an onset's copy, from
  // `exact` (after its last step); a plosive or an affricate that was
  // filled, from its start (no onset is copied there: "ko" 4:36.497 of
  // 少女レイ 1.40x, 15 dB over 2 kHz left before it).
  struct Edge
  {
    long long copyAt = 0, exact = 0, shift = 0;
    int fix = -1;
    long long highsFrom = -1; // over 2 kHz only, against the recording where the map has it
    double over = 2000.0;     // or over this (Hz)
    bool mapped = false;      // against the recording where the map has it, all the way
    double under = 1.0e9;     // and under this only (Hz)
  };
  std::vector<Edge> edges;
  for (size_t n = 0; n < fixes.size(); ++n)
  {
    const auto &f = fixes[n];
    edges.push_back({f.copyAt,
                     std::min(f.copyAt, std::max(f.a + 2 * F, f.swaps.empty() ? f.a + 2 * F : f.swaps.back() + F)),
                     f.shift, static_cast<int>(n)});
    // An onset straight out of a voice (the "z" of 煙幕 1:01.504 at 1.40x):
    // signalsmith rings its noise back over the vowel's end, 30 ms of it up
    // to 12 dB over the recording over 3 kHz, seen as a fade-in of noise
    // that is not in the recording (the user, 2026-12-11). No closure, so
    // the copy cannot be stepped back over it (it would play the vowel
    // again) and there is no dark band; over 2 kHz what is more than the
    // recording holds there is taken away, the voice under it left.
    if (f.highsFrom >= 0)
      edges.push_back({f.copyAt, edges.back().exact, f.shift, -1, f.highsFrom});
  }
  for (const auto &t : typed)
  {
    if (!t.filled || t.type == NoiseType::Other)
      continue;
    // Not where an onset's copy already leads into it.
    bool led = false;
    for (const auto &f : fixes)
      led = led || std::llabs(f.copyAt - t.span.start) < static_cast<int>(0.030 * R) ||
            (f.plosive && std::llabs(f.end - F - t.span.start) <= 1);
    if (!led)
      // The fill fades into the recording over F from the span's start.
      edges.push_back({t.span.start + F + 3 * ms, t.span.start + F, t.span.start - t.s0, -1});
  }
  // Rule 40. A vowel that opens out of a nasal ("me", "ni"): under the
  // highs the nasal hums on, so by the whole band nothing rises fast enough
  // for an onset (六等星 26.938 and 27.136 s: 7 and 10 dB in 2 ms where an
  // onset is 15; over 2 kHz 14 and 24 dB in 3 ms), no copy is made, and the
  // run keeps signalsmith's ring - the vowel's highs from 15 ms before it,
  // the transient spread out (0:37.683 and 0:37.968 at 1.40x, the user in
  // RX, 2026-12-12). No closure to step a copy back over and a voice on
  // both sides: as out of a voice (above), what the run holds over 2 kHz
  // over the recording's own highs before the rise is taken away, the voice
  // under it left. Where the highs before it are steady only (within 6 dB
  // for 30 ms): what else moves there the run plays at another time than
  // the recording at rate 1.
  constexpr bool kEraseBeforeARise = true;
  if (kEraseBeforeARise)
  {
    // Rule 46. Under the highs as well: a vowel that opens out of a noise
    // ("chi", "ta") rises under 1 kHz while the highs stay as they are, and
    // the run starts it early too - 15 dB over the recording at 150 Hz - 1
    // kHz for the 15 ms before it (晚餐歌 1:45.284 and 3:45.616 at 1.40x). A
    // voice's level moves with its waves, so by 6 ms of it.
    const int lowW = 2 * w3, lowSize = 1 << bitLength(2 * lowW - 1);
    const int lowFrom = std::max(1, static_cast<int>(std::ceil(150.0 * lowSize / R))), lowTo = static_cast<int>(1000.0 * lowSize / R);
    const auto under = [&](long long k) {
      std::vector<Complex> x(static_cast<size_t>(lowSize), 0.0);
      for (int i = 0; i < lowW; ++i)
        x[static_cast<size_t>(i)] = src(k + i) * (0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / lowW));
      fft(x, false);
      double e = 0.0;
      for (int b = lowFrom; b <= lowTo; ++b)
        e += std::norm(x[static_cast<size_t>(b)]);
      return decibels(e / lowW);
    };
    const bool steadyOnly = std::getenv("PITCHNET_RISE_STEADY_ONLY") != nullptr;
    const long long from = scanFrom;
    std::vector<long long> taken;
    for (int band = 0; band < (std::getenv("PITCHNET_NO_LOW_RISES") != nullptr ? 1 : 2); ++band)
    {
    const bool low = band == 1;
    const int width = low ? lowW : w3, over = low ? 6 : 3;
    std::vector<double> highs;
    for (long long q = from; q + width < scanTo; q += ms)
      highs.push_back(low ? under(q) : above(src, q));
    for (size_t k = 31; k + 10 + static_cast<size_t>(over) < highs.size(); ++k)
    {
      if (highs[k + static_cast<size_t>(over)] - highs[k] < 12.0)
        continue;
      std::vector<double> before(highs.begin() + static_cast<long>(k) - 30, highs.begin() + static_cast<long>(k));
      std::sort(before.begin(), before.end());
      const double usual = before[before.size() / 2];
      const double after = *std::max_element(highs.begin() + static_cast<long>(k) + over, highs.begin() + static_cast<long>(k) + over + 7);
      const auto why = [&](const char *reason) {
        if (std::getenv("PITCHNET_RISE_LOG") != nullptr)
        {
          char text[200];
          std::snprintf(text, sizeof text, "rise %s %s%s (before: usual %.0f dB, most %.0f; after: %.0f)",
                        clock(timelineAt(static_cast<double>(from + static_cast<long long>(k) * ms)) / R).c_str(), low ? "under 1 kHz " : "", reason,
                        usual, before.back(), after);
          say(text);
        }
      };
      // Rule 46. Steady or not: the run is held against the recording where
      // the map has it (below), so what moves before the rise is compared
      // where the run plays it. Steady within 6 dB only, the "ch" of 晚餐歌
      // 2:47.810 at 1.40x kept signalsmith's ring - 25 ms of it, up to 35 dB
      // over the recording over 2 kHz - for 9 dB of movement 54 dB under it.
      if ((steadyOnly && before.back() - usual > 6.0) || after - usual < 15.0)
      {
        why("not out of a steady level");
        continue;
      }
      // The rise: the first 3 ms that hold 6 dB more than before it, near their end.
      size_t r = k;
      while (r < k + static_cast<size_t>(over) && highs[r] < usual + 6.0)
        ++r;
      const long long rise = from + static_cast<long long>(r) * ms + width - ms;
      k += 30;
      const long long T = static_cast<long long>(std::floor(timelineAt(static_cast<double>(rise))));
      if (!inside(T - static_cast<int>(0.060 * R), T + static_cast<int>(0.080 * R)))
        continue;
      const double rate = (inputAt(static_cast<double>(T + ms)) - inputAt(static_cast<double>(T - ms))) / (2.0 * ms);
      if (rate <= 0.0 || 1.0 / rate <= 1.0 + 1.0e-6)
        continue;
      // (The highs' rise there has the whole band already.)
      if (low && std::any_of(taken.begin(), taken.end(), [&](long long t) { return std::llabs(t - T) < 10 * ms; }))
        continue;
      // In the run only: not where a copy or a fill plays. Rule 46: a fill's
      // own rise is the run's before it and the recording from its start
      // (the "ch" that opens a phrase, 晚餐歌 1:02.040 at 1.40x: no vowel
      // before it for the erase above to start from, and the ring stayed, 30
      // dB over the recording for 25 ms).
      // And after a copy or a fill, from where it has faded into the run:
      // 30 ms clear of an onset's copy and 10 of a span only, the vowel that
      // rises 45 ms after a "k" kept the run's start of it, 30 dB over the
      // recording under 1 kHz for the 20 ms before (六等星 4:41.978 at 1.40x).
      long long T0 = T - 25 * ms;
      const bool ownRise = !steadyOnly && std::getenv("PITCHNET_NO_SPAN_RISES") == nullptr;
      const bool fromItsEnd = !steadyOnly && std::getenv("PITCHNET_RISE_CLEAR_OF_FILLS") == nullptr;
      bool run = true;
      for (const auto &f : fixes)
      {
        const long long end = std::max(f.end, f.h);
        if (T + 30 * ms <= std::min(f.a, f.copyAt) || T0 >= end + 30 * ms)
          continue;
        if (fromItsEnd && end + 6 * ms <= T - 3 * ms)
          T0 = std::max(T0, end);
        else
          run = false;
      }
      for (const auto &s : typed)
      {
        if (!s.filled || T + 10 * ms <= s.span.start || (ownRise && T >= s.span.start - 10 * ms && T <= s.span.start + 12 * ms))
          continue;
        const long long end = fromItsEnd ? std::max<long long>(s.span.end, std::max<long long>(s.handBack, s.handedBack)) : s.span.end;
        if (T0 >= end + 10 * ms)
          continue;
        if (fromItsEnd && end + 6 * ms <= T - 3 * ms)
          T0 = std::max(T0, end);
        else
          run = false;
      }
      if (!run)
      {
        why("a copy or a fill there");
        continue;
      }
      why("taken");
      taken.push_back(T);
      // From 1 kHz: the nasal is dark from there, and the ring of "me" was
      // strongest at 1 - 2 kHz. (Under the highs each cell against the
      // recording's largest: `over` says from where the cells are noise.)
      // A rise under 1 kHz says nothing of the highs: a noise that goes on
      // over it is the run's to play (and one cell in seven of a noise is 3
      // dB over the recording's largest about it). Under 2 kHz there.
      edges.push_back({T, T, T - rise, -1, T0, low ? 1.0e9 : 1000.0, !steadyOnly, low ? 2000.0 : 1.0e9});
    }
    }
  }
  for (const auto &edge : edges)
  {
    // Rule 46. Before a rise under 1 kHz, by a transform half as long: by 11
    // ms of it the 8 ms before the vowel were held against the vowel itself
    // and kept the run's early start (六等星 5:02.295 at 1.40x). Its cells
    // are twice as wide, and under a vowel's rise there is nothing between
    // its harmonics to keep.
    const bool shortOnes = edge.over > 20000.0 && std::getenv("PITCHNET_LOW_RISE_AS_LONG") == nullptr;
    const int size = shortOnes ? wholeSize / 2 : wholeSize;
    const int hop = size / 8, bins = size / 2 + 1;
    std::vector<double> hann(static_cast<size_t>(size));
    for (int k = 0; k < size; ++k)
      hann[static_cast<size_t>(k)] = 0.5 - 0.5 * std::cos(2.0 * kPi * k / size);
    const long long copyAt = edge.copyAt, on = copyAt - edge.shift;
    const bool highsOnly = edge.highsFrom >= 0;
    long long vowelEnd = 0;
    if (!highsOnly)
    {
    // The vowel's end: the last millisecond of the 150 before the onset
    // within 15 dB of the loudest, over 2 kHz (a voiced closure hums under
    // it: by the whole band "ho~do" 5:18 of 少女レイ 1.40x had no closure).
    std::vector<double> lev;
    for (long long c = on - 150 * ms; c < on - 3 * ms; c += ms)
      lev.push_back(above(src, c - w3 / 2));
    if (lev.empty())
      continue;
    const double most = *std::max_element(lev.begin(), lev.end());
    size_t lastLoud = 0;
    for (size_t i = 0; i < lev.size(); ++i)
      if (lev[i] >= most - 15.0)
        lastLoud = i;
    vowelEnd = on - 150 * ms + static_cast<long long>(lastLoud) * ms;
    if (on - vowelEnd < 8 * ms || lastLoud + 1 >= lev.size() ||
        *std::min_element(lev.begin() + static_cast<long>(lastLoud) + 1, lev.end()) > most - 18.0)
      continue;
    }
    // From `exact` the copy is the recording's sample t - shift; before it
    // the run, or the copy in steps, plays the closure spread out.
    const long long exact = edge.exact;
    const long long exactSource = exact - edge.shift;
    const long long T0 = highsOnly ? edge.highsFrom
                                   : static_cast<long long>(std::floor(timelineAt(static_cast<double>(vowelEnd))));
    const long long T1 = std::min(exact, copyAt - (shortOnes ? 3 * ms / 2 : 3 * ms));
    if ((!highsOnly && exactSource <= vowelEnd) || exact <= T0 || T1 - T0 < 6 * ms)
      continue;
    const long long A = T0 - size, B = copyAt + size;
    if (A - size / 2 < first + 1 || B + size / 2 > last)
      continue;
    const size_t frames = static_cast<size_t>((B - A + hop - 1) / hop);
    const auto reference = [&](long long t) -> long long {
      // Over a voice: what the copy will play, late as it is. Against the
      // recording where the map has it, the rise into the "z" (the 16 ms
      // from a click to it) was allowed to stay in the run, and the copy,
      // 14.7 ms late, then played it again: a fade-in of 36 ms, a dip, the
      // rise again, the "z" (煙幕 1:01.504 at 1.40x, the user, 2026-12-11).
      if (edge.mapped)
        return sourceAt(static_cast<double>(t));
      if (highsOnly)
        return t - edge.shift;
      if (t <= T0)
        return sourceAt(static_cast<double>(t));
      if (t >= exact)
        return t - edge.shift;
      return vowelEnd + static_cast<long long>(std::llround(static_cast<double>(t - T0) * static_cast<double>(exactSource - vowelEnd) /
                                                           static_cast<double>(exact - T0)));
    };
    std::vector<std::vector<Complex>> Y(frames, std::vector<Complex>(static_cast<size_t>(size)));
    std::vector<std::vector<double>> held(frames, std::vector<double>(static_cast<size_t>(bins)));
    std::vector<Complex> one(static_cast<size_t>(size));
    for (size_t j = 0; j < frames; ++j)
    {
      const long long c = A + static_cast<long long>(j) * hop;
      for (int k = 0; k < size; ++k)
        Y[j][static_cast<size_t>(k)] = hann[static_cast<size_t>(k)] * rendered[c - size / 2 + k - first];
      fft(Y[j], false);
      const long long r = reference(c) - size / 2;
      for (int k = 0; k < size; ++k)
        one[static_cast<size_t>(k)] = hann[static_cast<size_t>(k)] * src(r + k);
      fft(one, false);
      for (int b = 0; b < bins; ++b)
        held[j][static_cast<size_t>(b)] = std::abs(one[static_cast<size_t>(b)]);
      // Against the map, and against the recording as it comes to the rise
      // at its own speed: a run that keeps the rise as sharp as it was
      // recorded is not over the recording for that (a 4 ms fade-in the run
      // plays in 4 ms, where the map has it in 5.6: taken down, it changed
      // a run that was the recording's own, in the tests). What is over
      // both is the run's.
      if (edge.mapped)
      {
        const long long r1 = c - edge.shift - size / 2;
        for (int k = 0; k < size; ++k)
          one[static_cast<size_t>(k)] = hann[static_cast<size_t>(k)] * src(r1 + k);
        fft(one, false);
        for (int b = 0; b < bins; ++b)
          held[j][static_cast<size_t>(b)] = std::max(held[j][static_cast<size_t>(b)], std::abs(one[static_cast<size_t>(b)]));
      }
    }
    // Each cell may hold what the recording does within 2 frames and 1 bin
    // of it, and 3 dB more.
    // Rule 46. Against the map, under the highs as well: the vowel that
    // rises there the run starts early too, 15 dB over the recording at 150
    // Hz - 1 kHz for the 15 ms before it (晚餐歌 1:45.284 and 3:16.116 at
    // 1.40x), and the map has it where the run should. A voice is no noise:
    // each cell against the recording's largest around it, as before a copy.
    const int overBin = static_cast<int>(std::ceil(std::min(edge.over, R / 2.0 + 1.0) * size / R));
    const int underBin = edge.under > R ? bins : static_cast<int>(std::floor(edge.under * size / R)) + 1;
    const bool wholeBand = edge.mapped && std::getenv("PITCHNET_RISE_HIGHS_ONLY") == nullptr;
    const int ramp = 3 * ms, rampOut = std::max(1, 3 * ms / 2);
    std::vector<double> change(static_cast<size_t>(B - A + size), 0.0), weight(change.size(), 0.0);
    bool any = false;
    for (size_t j = 0; j < frames; ++j)
    {
      const long long c = A + static_cast<long long>(j) * hop;
      const double in = std::clamp(std::min(static_cast<double>(c - T0) / ramp, static_cast<double>(T1 - c) / rampOut), 0.0, 1.0);
      std::fill(one.begin(), one.end(), Complex(0.0, 0.0));
      if (in > 0.0)
        for (int b = highsOnly && !wholeBand ? overBin : 1; b < std::min(bins, underBin); ++b)
        {
          // Over a voice there is no quiet to compare with, and the ring is
          // noise 8 - 13 dB over the recording's own: against the largest of
          // 15 cells of noise (5 dB over their mean) 3 dB more left most of
          // it. There the cells' mean power.
          double allowed = 0.0, sum = 0.0;
          int cells = 0;
          for (size_t i = j >= 2 ? j - 2 : 0; i <= std::min(frames - 1, j + 2); ++i)
            for (int d = std::max(0, b - 1); d <= std::min(bins - 1, b + 1); ++d)
            {
              allowed = std::max(allowed, held[i][static_cast<size_t>(d)]);
              sum += held[i][static_cast<size_t>(d)] * held[i][static_cast<size_t>(d)];
              ++cells;
            }
          if (highsOnly && b >= overBin)
            allowed = std::sqrt(sum / cells);
          const double level = std::abs(Y[j][static_cast<size_t>(b)]) + 1.0e-12;
          const double gain = 1.0 - in * (1.0 - std::min(1.0, margin * allowed / level));
          if (gain >= 0.999)
            continue;
          any = true;
          one[static_cast<size_t>(b)] = Y[j][static_cast<size_t>(b)] * (gain - 1.0);
          if (b < size / 2)
            one[static_cast<size_t>(size - b)] = std::conj(one[static_cast<size_t>(b)]);
        }
      fft(one, true);
      const size_t at = static_cast<size_t>(j) * static_cast<size_t>(hop);
      for (int k = 0; k < size; ++k)
      {
        change[at + static_cast<size_t>(k)] += one[static_cast<size_t>(k)].real() * hann[static_cast<size_t>(k)];
        weight[at + static_cast<size_t>(k)] += hann[static_cast<size_t>(k)] * hann[static_cast<size_t>(k)];
      }
    }
    if (!any)
      continue;
    // Nothing from the onset on: the last 2 ms before it fade the change out.
    double was = 0.0, is = 0.0;
    const long long base = A - size / 2;
    for (size_t i = 0; i < change.size(); ++i)
    {
      const long long t = base + static_cast<long long>(i);
      if (t >= copyAt)
        break;
      const double keep = std::clamp(static_cast<double>(copyAt - t) / (2 * ms), 0.0, 1.0);
      const double before = rendered[t - first];
      const double after = before + keep * change[i] / std::max(weight[i], 1.0e-3);
      if (t >= T0 && t < T1)
      {
        was += before * before;
        is += after * after;
      }
      put(t, after);
    }
    const double erased = decibels(is) - decibels(was);
    if (report != nullptr && edge.fix >= 0 && report->onsets.size() >= fixes.size())
    {
      auto &told = report->onsets[report->onsets.size() - fixes.size() + static_cast<size_t>(edge.fix)];
      told.eraseFrom = static_cast<int>(T0);
      told.eraseTo = static_cast<int>(T1);
      told.erasedDb = erased;
    }
    char text[160];
    std::snprintf(text, sizeof text, highsOnly ? (edge.over > 20000.0 ? "erase before a low rise %s from %.1f ms before to %.1f ms before, %+.1f dB"
                                               : edge.over < 2000.0 ? "erase before a rise %s from %.1f ms before to %.1f ms before, %+.1f dB"
                                                                  : "erase over 2 kHz %s from %.1f ms before to %.1f ms before, %+.1f dB")
                                               : "erase %s from %.1f ms before to %.1f ms before, %+.1f dB", clock(copyAt / R).c_str(),
                  (copyAt - T0) * 1000.0 / R, (copyAt - T1) * 1000.0 / R, erased);
    say(text);
  }
}
} // namespace fill
} // namespace warp
