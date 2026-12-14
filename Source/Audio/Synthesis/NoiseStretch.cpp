#include "NoiseStretch.h"

#include "../../JuceHeader.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

namespace warp
{
namespace
{
int orderOf(const NoiseStretchSettings &settings)
{
  const double samples = std::max(16.0, settings.windowSeconds * settings.sampleRate);
  return std::clamp(static_cast<int>(std::lround(std::log2(samples))), 4, 16);
}
} // namespace

int noiseStretchWindow(const NoiseStretchSettings &settings)
{
  return 1 << orderOf(settings);
}

namespace
{
void onWindows(int order, std::uint32_t seed, const float *source, int sourceSamples,
               const std::function<double(double)> &inputAt, int first,
               int last, float *output, const NoiseStretchSettings &settings);

// How much of the noise is made on half windows at each timeline sample of
// [first, last): 0 to 1. Empty: none of it.
std::vector<float> halfWindowShare(int size, const float *source, int sourceSamples,
                                   const std::function<double(double)> &inputAt, int first, int last,
                                   const NoiseStretchSettings &settings)
{
  // A window draws what it holds over its whole length: where that puts 3
  // dB or more over the loudest the recording is within 12 ms (what is told
  // from the map, OnTheMap / rule 35: 8 dB over it for 12 ms), half windows.
  constexpr double kOverDb = 3.0, kHeardDb = -72.0;
  const int step = std::max(1, static_cast<int>(0.004 * settings.sampleRate)), near = 3;
  const long long lowest = std::max<long long>(0, settings.sourceFrom);
  const long long highest = settings.sourceTo >= 0 ? std::min<long long>(sourceSamples, settings.sourceTo)
                                                    : sourceSamples;
  if (highest - lowest < 2 * step)
    return {};
  // The recording's power every 4 ms, plain and of its highs.
  const int count = static_cast<int>((highest - lowest) / step);
  const double heard = std::pow(10.0, kHeardDb / 10.0);
  std::vector<double> plain(static_cast<size_t>(count)), highs(static_cast<size_t>(count));
  for (int k = 0; k < count; ++k)
  {
    double p = 0.0, h = 0.0;
    for (long long i = lowest + static_cast<long long>(k) * step; i < lowest + static_cast<long long>(k + 1) * step; ++i)
    {
      const double x = source[i], d = i > 0 ? x - source[i - 1] : 0.0;
      p += x * x;
      h += d * d;
    }
    plain[static_cast<size_t>(k)] = p / step + heard;
    highs[static_cast<size_t>(k)] = h / step + heard;
  }
  // The window's weight on each 4 ms of what it holds (its square: power).
  const int reach = std::max(1, size / 2 / step);
  std::vector<double> weight(static_cast<size_t>(2 * reach + 1));
  double total = 0.0;
  for (int j = -reach; j <= reach; ++j)
  {
    const double w = 0.5 + 0.5 * std::cos(3.14159265358979323846 * j * step / (0.5 * size));
    weight[static_cast<size_t>(j + reach)] = w * w;
    total += w * w;
  }
  const double over = std::pow(10.0, kOverDb / 10.0);
  // past either end the span again, mirrored (as the windows read it)
  const auto folded = [count](int k)
  {
    k = k < 0 ? -1 - k : k >= count ? 2 * count - 1 - k : k;
    return std::clamp(k, 0, count - 1);
  };
  // Every 4 ms of the timeline, from a window's reach before `first` to one
  // after `last`: where in the recording it plays, and what a window
  // centred there holds.
  const int points = (last - first) / step + 1;
  std::vector<int> centre(static_cast<size_t>(points + 2 * reach));
  for (int i = 0; i < points + 2 * reach; ++i)
    centre[static_cast<size_t>(i)] = static_cast<int>(
        std::floor((inputAt(static_cast<double>(first) + static_cast<double>(i - reach) * step) - lowest) / step));
  const auto smears = [&](const std::vector<double> &level, std::vector<char> &out)
  {
    std::vector<double> held(centre.size());
    for (size_t i = 0; i < centre.size(); ++i)
    {
      double sum = 0.0;
      for (int j = -reach; j <= reach; ++j)
        sum += weight[static_cast<size_t>(j + reach)] * level[static_cast<size_t>(folded(centre[i] + j))];
      held[i] = sum / total;
    }
    // What the windows around a moment draw there, each by its weight.
    for (int i = 0; i < points; ++i)
    {
      double drawn = 0.0, sum = 0.0, most = 0.0;
      for (int m = -reach; m <= reach; ++m)
      {
        const double w = weight[static_cast<size_t>(m + reach)];
        drawn += w * held[static_cast<size_t>(i + reach + m)];
        sum += w;
        if (std::abs(m) <= near)
          most = std::max(most, level[static_cast<size_t>(folded(centre[static_cast<size_t>(i + reach + m)]))]);
      }
      if (drawn / sum >= over * most)
        out[static_cast<size_t>(i)] = 1;
    }
  };
  std::vector<char> half(static_cast<size_t>(points), 0);
  smears(plain, half);
  smears(highs, half);
  std::vector<float> share(static_cast<size_t>(last - first), 0.0f);
  bool any = false;
  for (int t = first; t < last; ++t)
  {
    const bool h = half[static_cast<size_t>((t - first) / step)] != 0;
    share[static_cast<size_t>(t - first)] = h ? 1.0f : 0.0f;
    any = any || h;
  }
  if (!any)
    return {};
  // Over 10 ms from one to the other.
  const int ramp = std::max(1, static_cast<int>(0.010 * settings.sampleRate));
  std::vector<double> sums(share.size() + 1, 0.0);
  for (size_t i = 0; i < share.size(); ++i)
    sums[i + 1] = sums[i] + share[i];
  std::vector<float> smooth(share.size());
  const int n = static_cast<int>(share.size());
  for (int i = 0; i < n; ++i)
  {
    const int a = std::max(0, i - ramp / 2), b = std::min(n, i + ramp / 2 + 1);
    smooth[static_cast<size_t>(i)] = static_cast<float>((sums[static_cast<size_t>(b)] - sums[static_cast<size_t>(a)]) / (b - a));
  }
  return smooth;
}
} // namespace

void noiseStretch(const float *source, int sourceSamples,
                  const std::function<double(double)> &inputAt, int first,
                  int last, float *output, const NoiseStretchSettings &settings)
{
  const int order = orderOf(settings);
  onWindows(order, settings.seed, source, sourceSamples, inputAt, first, last, output, settings);
  if (!settings.halfWindowsWhereItChanges || order <= 4 || last <= first || output == nullptr ||
      source == nullptr || sourceSamples <= 0)
    return;
  const auto share = halfWindowShare(1 << order, source, sourceSamples, inputAt, first, last, settings);
  if (share.empty())
    return;
  std::vector<float> half(static_cast<size_t>(last - first));
  onWindows(order - 1, settings.seed ^ 0x9e3779b9u, source, sourceSamples, inputAt, first, last, half.data(), settings);
  for (int i = 0; i < last - first; ++i)
  {
    const double v = 1.5707963267948966 * share[static_cast<size_t>(i)];
    output[i] = static_cast<float>(std::cos(v) * output[i] + std::sin(v) * half[static_cast<size_t>(i)]);
  }
}

namespace
{
void onWindows(int order, std::uint32_t seed, const float *source, int sourceSamples,
               const std::function<double(double)> &inputAt, int first,
               int last, float *output, const NoiseStretchSettings &settings)
{
  const int count = last - first;
  if (count <= 0 || output == nullptr)
    return;
  std::fill(output, output + count, 0.0f);
  if (source == nullptr || sourceSamples <= 0)
    return;

  const int size = 1 << order;
  const int hop = size / 4;
  const int bins = size / 2;
  constexpr double kTwoPi = 2.0 * 3.14159265358979323846;

  std::vector<float> shape(static_cast<size_t>(size));
  for (int i = 0; i < size; ++i)
    shape[static_cast<size_t>(i)] =
        static_cast<float>(0.5 - 0.5 * std::cos(kTwoPi * i / size));

  juce::dsp::FFT fft(order);
  std::vector<juce::dsp::Complex<float>> time(static_cast<size_t>(size)),
      spectrum(static_cast<size_t>(size));
  std::vector<float> sum(static_cast<size_t>(count), 0.0f);
  std::vector<float> norm(static_cast<size_t>(count), 0.0f);
  std::mt19937 random(seed);
  const auto turn = [&random]()
  { return kTwoPi * (static_cast<double>(random()) / 4294967296.0); };

  const long long lowest = std::max<long long>(0, settings.sourceFrom);
  const long long length = std::min<long long>(sourceSamples, settings.sourceTo) - lowest;
  const bool limited = settings.sourceTo >= 0 && length > 0;

  for (int start = first - size; start < last; start += hop)
  {
    const long long from =
        std::llround(inputAt(static_cast<double>(start) + 0.5 * size)) - size / 2;
    for (int i = 0; i < size; ++i)
    {
      long long position = from + i;
      if (limited)
      {
        // folded back and forth between the two ends
        long long k = (position - lowest) % (2 * length);
        if (k < 0)
          k += 2 * length;
        position = lowest + (k < length ? k : 2 * length - 1 - k);
      }
      const float sample = position >= 0 && position < sourceSamples
                               ? source[static_cast<size_t>(position)]
                               : 0.0f;
      time[static_cast<size_t>(i)] = {sample * shape[static_cast<size_t>(i)], 0.0f};
    }
    fft.perform(time.data(), spectrum.data(), false);

    // The same magnitudes on new phases. Every window draws all its phases,
    // silent or not, so what one window holds never moves another's.
    for (int k = 1; k < bins; ++k)
    {
      const double magnitude = std::abs(spectrum[static_cast<size_t>(k)]);
      const double angle = turn();
      const juce::dsp::Complex<float> value(
          static_cast<float>(magnitude * std::cos(angle)),
          static_cast<float>(magnitude * std::sin(angle)));
      spectrum[static_cast<size_t>(k)] = value;
      spectrum[static_cast<size_t>(size - k)] = std::conj(value);
    }
    spectrum[0] = {0.0f, 0.0f}; // no offset in a breath
    const float top = std::abs(spectrum[static_cast<size_t>(bins)]);
    spectrum[static_cast<size_t>(bins)] = {turn() < 0.5 * kTwoPi ? top : -top, 0.0f};
    fft.perform(spectrum.data(), time.data(), true);

    for (int i = 0; i < size; ++i)
    {
      const int at = start + i - first;
      if (at < 0 || at >= count)
        continue;
      const float w = shape[static_cast<size_t>(i)];
      sum[static_cast<size_t>(at)] += w * time[static_cast<size_t>(i)].real();
      norm[static_cast<size_t>(at)] += w * w;
    }
  }

  const float gain = static_cast<float>(std::sqrt(static_cast<double>(size) / hop));
  for (int i = 0; i < count; ++i)
    output[i] = gain * sum[static_cast<size_t>(i)] /
                std::max(norm[static_cast<size_t>(i)], 1.0e-6f);
}
} // namespace
} // namespace warp
