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
namespace
{
constexpr int kHilbertFftOrder = 13;
constexpr int kHilbertFft = 1 << kHilbertFftOrder; // a block and the taps either side
static_assert(kHilbertBlock + 2 * kHilbertHalf <= kHilbertFft,
              "a block and its taps must fit one transform, or it wraps");

double hilbertBesselI0(double x)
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

/** One complex transform of kHilbertFft points, forward or back (back
 *  unscaled), on separate real and imaginary arrays. */
class HilbertFft
{
public:
  HilbertFft()
  {
#if defined(__APPLE__)
    forward = vDSP_DFT_zop_CreateSetup(nullptr, kHilbertFft, vDSP_DFT_FORWARD);
    inverse = vDSP_DFT_zop_CreateSetup(forward, kHilbertFft, vDSP_DFT_INVERSE);
#endif
  }
  ~HilbertFft()
  {
#if defined(__APPLE__)
    if (inverse != nullptr)
      vDSP_DFT_DestroySetup(inverse);
    if (forward != nullptr)
      vDSP_DFT_DestroySetup(forward);
#endif
  }
  bool ready() const
  {
#if defined(__APPLE__)
    return forward != nullptr && inverse != nullptr;
#else
    return true;
#endif
  }
  void run(bool back, const float *inReal, const float *inImag, float *outReal, float *outImag) const
  {
#if defined(__APPLE__)
    vDSP_DFT_Execute(back ? inverse : forward, inReal, inImag, outReal, outImag);
#else
    std::vector<juce::dsp::Complex<float>> in(static_cast<size_t>(kHilbertFft)), out(in.size());
    for (size_t i = 0; i < in.size(); ++i)
      in[i] = {inReal[i], inImag[i]};
    fft.perform(in.data(), out.data(), back);
    // juce scales the inverse by 1/N; undo it, so both paths are unscaled.
    const float scale = back ? static_cast<float>(kHilbertFft) : 1.0f;
    for (size_t i = 0; i < out.size(); ++i)
    {
      outReal[i] = out[i].real() * scale;
      outImag[i] = out[i].imag() * scale;
    }
#endif
  }

private:
#if defined(__APPLE__)
  vDSP_DFT_Setup forward = nullptr, inverse = nullptr;
#else
  juce::dsp::FFT fft{kHilbertFftOrder};
#endif
};

/** The transform and the FIR's spectrum, scaled by 1 / kHilbertFft so a
 *  forward and an unscaled back transform give the convolution. Built once;
 *  read-only after, so any thread may use it. */
struct HilbertKernel
{
  HilbertFft fft;
  std::vector<float> real, imag;
  HilbertKernel() : real(static_cast<size_t>(kHilbertFft), 0.0f), imag(real.size(), 0.0f)
  {
    constexpr double pi = 3.14159265358979323846;
    std::vector<float> taps(real.size(), 0.0f), zeros(real.size(), 0.0f);
    const double norm = hilbertBesselI0(8.0);
    // h[m] = 2 / (pi m) for odd m, 0 for even; tap m at (m mod N).
    for (int m = -kHilbertHalf; m <= kHilbertHalf; ++m)
    {
      if ((m & 1) == 0)
        continue;
      const double r = static_cast<double>(m) / kHilbertHalf;
      const double window = hilbertBesselI0(8.0 * std::sqrt(std::max(0.0, 1.0 - r * r))) / norm;
      taps[static_cast<size_t>((m + kHilbertFft) % kHilbertFft)] =
          static_cast<float>(2.0 / (pi * m) * window / kHilbertFft);
    }
    if (fft.ready())
      fft.run(false, taps.data(), zeros.data(), real.data(), imag.data());
  }
};

const HilbertKernel &hilbertKernel()
{
  static const HilbertKernel kernel;
  return kernel;
}
} // namespace

std::vector<float> hilbert(const std::vector<float> &x)
{
  const int n = static_cast<int>(x.size());
  std::vector<float> result(x.size(), 0.0f);
  const auto &kernel = hilbertKernel();
  if (n < 2 || !kernel.fft.ready())
    return result;

  const auto size = static_cast<size_t>(kHilbertFft);
  std::vector<float> timeReal(size), timeImag(size), spectrumReal(size), spectrumImag(size);
  // Block b writes samples [b L, b L + L) from x over [b L - K, b L + L + K):
  // buffer index t holds x[b L - K + t], and output t = K .. K + L - 1 is
  // sample b L + t - K, untouched by the circular wrap (the taps reach K
  // either way). Each block is computed from its own inputs alone.
  for (int blockStart = 0; blockStart < n; blockStart += kHilbertBlock)
  {
    const int from = blockStart - kHilbertHalf;
    for (int t = 0; t < kHilbertFft; ++t)
    {
      const int at = from + t;
      timeReal[static_cast<size_t>(t)] = at >= 0 && at < n ? x[static_cast<size_t>(at)] : 0.0f;
      timeImag[static_cast<size_t>(t)] = 0.0f;
    }
    kernel.fft.run(false, timeReal.data(), timeImag.data(), spectrumReal.data(), spectrumImag.data());
    for (size_t k = 0; k < size; ++k)
    {
      const float re = spectrumReal[k] * kernel.real[k] - spectrumImag[k] * kernel.imag[k];
      const float im = spectrumReal[k] * kernel.imag[k] + spectrumImag[k] * kernel.real[k];
      spectrumReal[k] = re;
      spectrumImag[k] = im;
    }
    kernel.fft.run(true, spectrumReal.data(), spectrumImag.data(), timeReal.data(), timeImag.data());
    const int count = std::min(kHilbertBlock, n - blockStart);
    for (int j = 0; j < count; ++j)
      result[static_cast<size_t>(blockStart + j)] = timeReal[static_cast<size_t>(kHilbertHalf + j)];
  }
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
