#include "SpliceAlignment.h"

#if defined(__APPLE__)
#include <Accelerate/Accelerate.h>
#else
#include "../../JuceHeader.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstring>

namespace splicealign
{
std::vector<float> hilbert(const std::vector<float> &x)
{
  const int n = static_cast<int>(x.size());
  std::vector<float> result(x.size(), 0.0f);
  if (n < 2)
    return result;

  int order = 1;
  while ((1 << order) < n)
    ++order;
#if defined(__APPLE__)
  // vDSP's DFT interface, not juce::dsp::FFT: JUCE sets up the older
  // vDSP_create_fftsetup, which for a whole-song span (2^24 points) took 24 s
  // and 7.5 GB each time; this one takes 0.2 s and a few hundred MB for the
  // same transform (results agree to about -126 dBFS). It needs 8 points or
  // more.
  order = std::max(order, 3);
  const size_t size = static_cast<size_t>(1) << order;
  const vDSP_DFT_Setup forward =
      vDSP_DFT_zop_CreateSetup(nullptr, size, vDSP_DFT_FORWARD);
  const vDSP_DFT_Setup inverse =
      vDSP_DFT_zop_CreateSetup(forward, size, vDSP_DFT_INVERSE);
  if (forward == nullptr || inverse == nullptr)
  {
    if (forward != nullptr)
      vDSP_DFT_DestroySetup(forward);
    if (inverse != nullptr)
      vDSP_DFT_DestroySetup(inverse);
    return result;
  }
  std::vector<float> timeReal(size, 0.0f), timeImag(size, 0.0f),
      spectrumReal(size), spectrumImag(size);
  std::memcpy(timeReal.data(), x.data(), x.size() * sizeof(float));
  vDSP_DFT_Execute(forward, timeReal.data(), timeImag.data(),
                   spectrumReal.data(), spectrumImag.data());

  // Analytic signal: keep DC and Nyquist, double the positive frequencies,
  // drop the negative ones.
  for (size_t k = 1; k < size / 2; ++k)
  {
    spectrumReal[k] *= 2.0f;
    spectrumImag[k] *= 2.0f;
  }
  for (size_t k = size / 2 + 1; k < size; ++k)
    spectrumReal[k] = spectrumImag[k] = 0.0f;
  vDSP_DFT_Execute(inverse, spectrumReal.data(), spectrumImag.data(),
                   timeReal.data(), timeImag.data());
  const float scale = 1.0f / static_cast<float>(size);
  for (int i = 0; i < n; ++i)
    result[static_cast<size_t>(i)] = timeImag[static_cast<size_t>(i)] * scale;
  vDSP_DFT_DestroySetup(forward);
  vDSP_DFT_DestroySetup(inverse);
#else
  const int size = 1 << order;
  juce::dsp::FFT fft(order);
  std::vector<juce::dsp::Complex<float>> time(static_cast<size_t>(size)),
      spectrum(static_cast<size_t>(size));
  for (int i = 0; i < n; ++i)
    time[static_cast<size_t>(i)] = {x[static_cast<size_t>(i)], 0.0f};
  fft.perform(time.data(), spectrum.data(), false);

  // Analytic signal: keep DC and Nyquist, double the positive frequencies,
  // drop the negative ones.
  for (int k = 1; k < size / 2; ++k)
    spectrum[static_cast<size_t>(k)] *= 2.0f;
  for (int k = size / 2 + 1; k < size; ++k)
    spectrum[static_cast<size_t>(k)] = {0.0f, 0.0f};
  fft.perform(spectrum.data(), time.data(), true);
  for (int i = 0; i < n; ++i)
    result[static_cast<size_t>(i)] = time[static_cast<size_t>(i)].imag();
#endif
  return result;
}

namespace
{
constexpr int kPhases = 1024; // table rows per sample, read in between
constexpr double kKaiserBeta = 8.0;

double besselI0(double x)
{
  double sum = 1.0, term = 1.0;
  for (int k = 1; k < 64; ++k)
  {
    term *= (x / (2.0 * k)) * (x / (2.0 * k));
    sum += term;
    if (term < sum * 1.0e-17)
      break;
  }
  return sum;
}

// Row p holds the taps for a read p / kPhases of a sample past `left`: tap j
// weighs sample left - kSincTaps / 2 + 1 + j. Each row sums to 1. Row 0 is
// exactly sample `left` and the last row exactly sample left + 1 (a read just
// short of the next sample interpolates towards it).
struct SincTable
{
  std::vector<float> taps;
  SincTable() : taps(static_cast<size_t>((kPhases + 1) * kSincTaps))
  {
    constexpr double pi = 3.14159265358979323846;
    const double norm = besselI0(kKaiserBeta);
    for (int p = 0; p <= kPhases; ++p)
    {
      const double fraction = static_cast<double>(p) / kPhases;
      double row[kSincTaps];
      double sum = 0.0;
      for (int j = 0; j < kSincTaps; ++j)
      {
        const int k = j - kSincTaps / 2 + 1;
        const double x = k - fraction;
        // At a whole sample the sinc is exactly 1 or 0 (computed, the last
        // row's centre would be 0 / 0).
        const bool whole = p == 0 || p == kPhases;
        const int on = p == 0 ? 0 : 1;
        const double sinc =
            whole ? (k == on ? 1.0 : 0.0) : std::sin(pi * x) / (pi * x);
        const double r = 2.0 * (x + kSincTaps / 2.0) / kSincTaps - 1.0;
        const double window =
            besselI0(kKaiserBeta * std::sqrt(std::max(0.0, 1.0 - r * r))) / norm;
        row[j] = sinc * window;
        sum += row[j];
      }
      for (int j = 0; j < kSincTaps; ++j)
        taps[static_cast<size_t>(p * kSincTaps + j)] = static_cast<float>(row[j] / sum);
    }
  }
};

const SincTable &sincTable()
{
  static const SincTable table;
  return table;
}
} // namespace

float sample(const std::vector<float> &render,
             const std::vector<float> &renderHilbert, double n,
             const Alignment &alignment)
{
  const int count = static_cast<int>(render.size());
  if (count == 0)
    return 0.0f;
  const double position =
      std::clamp(n - alignment.lag, 0.0, static_cast<double>(count - 1));
  const int left = static_cast<int>(position);
  const double fraction = position - left;
  const double c = std::cos(alignment.angle);
  const double s = std::sin(alignment.angle);
  if (fraction == 0.0)
    return static_cast<float>(render[static_cast<size_t>(left)] * c +
                              renderHilbert[static_cast<size_t>(left)] * s);

  const double phase = fraction * kPhases;
  const int row = std::min(kPhases - 1, static_cast<int>(phase));
  const float between = static_cast<float>(phase - row);
  const float *a = sincTable().taps.data() + static_cast<size_t>(row * kSincTaps);
  const float *b = a + kSincTaps;
  const int first = left - kSincTaps / 2 + 1;
  double r = 0.0, h = 0.0;
  if (first >= 0 && first + kSincTaps <= count)
    for (int j = 0; j < kSincTaps; ++j)
    {
      const double w = a[j] + between * (b[j] - a[j]);
      r += w * render[static_cast<size_t>(first + j)];
      h += w * renderHilbert[static_cast<size_t>(first + j)];
    }
  else
    for (int j = 0; j < kSincTaps; ++j) // at the ends: the end sample repeats
    {
      const double w = a[j] + between * (b[j] - a[j]);
      const auto at = static_cast<size_t>(std::clamp(first + j, 0, count - 1));
      r += w * render[at];
      h += w * renderHilbert[at];
    }
  return static_cast<float>(r * c + h * s);
}

Alignment find(const float *existing, const std::vector<float> &render,
               const std::vector<float> &renderHilbert, int centre,
               int fadeHalf)
{
  return find(existing, render, renderHilbert, centre, fadeHalf, kMaxLagSamples);
}

Alignment find(const float *existing, const std::vector<float> &render,
               const std::vector<float> &renderHilbert, int centre,
               int fadeHalf, int maxLag)
{
  Alignment best;
  const int count = static_cast<int>(render.size());
  const int first = centre - fadeHalf;
  const int last = centre + fadeHalf;
  if (existing == nullptr || fadeHalf <= 0 || maxLag < 0 ||
      first - maxLag < 0 || last + maxLag > count)
    return best;

  double existingEnergy = 0.0, renderEnergy = 0.0;
  for (int i = first; i < last; ++i)
  {
    existingEnergy += static_cast<double>(existing[i]) * existing[i];
    renderEnergy += static_cast<double>(render[static_cast<size_t>(i)]) *
                    render[static_cast<size_t>(i)];
  }
  if (existingEnergy < 1.0e-8 || renderEnergy < 1.0e-8)
    return best;

  // For a given shift the best angle has a closed form: with
  // a = sum w*x*e and b = sum w*h*e, x*cos + h*sin matches e best at
  // atan2(b, a), and the match there is hypot(a, b).
  double bestScore = -1.0;
  for (int lag = -maxLag; lag <= maxLag; ++lag)
  {
    double a = 0.0, b = 0.0;
    for (int i = first; i < last; ++i)
    {
      const double t = static_cast<double>(i - first) / (2 * fadeHalf);
      const double blend = t * t * (3.0 - 2.0 * t);
      const double weight = 4.0 * blend * (1.0 - blend);
      const auto source = static_cast<size_t>(i - lag);
      a += weight * render[source] * existing[i];
      b += weight * renderHilbert[source] * existing[i];
    }
    const double score = std::hypot(a, b);
    // Prefer the smaller shift unless a larger one is clearly better.
    if (score > bestScore * 1.001 ||
        (score >= bestScore * 0.999 && std::abs(lag) < std::abs(best.lag)))
    {
      bestScore = std::max(bestScore, score);
      best.lag = lag;
      best.angle = std::atan2(b, a);
    }
  }
  return best;
}
} // namespace splicealign
