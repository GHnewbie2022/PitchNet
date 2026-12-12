#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

/**
 * Lining a vocoder render up with the audio it is crossfaded into.
 *
 * The vocoder rebuilds phase on its own, so at a splice the render can sit at
 * any phase against the recording - near the opposite phase the crossfade
 * cancels and the level dips (heard as a short notch where an edited note
 * meets an unedited one). Before the crossfade, the render is moved by a
 * small time shift (at most kMaxLagSamples, about 1 ms) and rotated in phase
 * (every frequency turned by the same angle, which moves nothing in time),
 * the pair that matches the recording best across the fade. Shift and
 * rotation together fit the phase difference as a line over frequency, which
 * neither does alone.
 *
 * A span with two splices gets its own pair at each, and between them the
 * shift and the angle glide from one to the other, so the render stays
 * continuous; the glide is slow enough that the pitch change it implies is a
 * few cents at most.
 */
namespace splicealign
{
constexpr int kMaxLagSamples = 40;

/**
 * Taps of the windowed sinc (Kaiser, beta 8) that reads the render between
 * its samples, kSincTaps / 2 on each side. The shift glides between splices,
 * so it is a fraction of a sample almost everywhere; read linearly (as it
 * was until 2026-12-07) a read halfway between two samples took 1.5 dB off
 * 8 kHz and 2.4 dB off 10 kHz, and the whole song came out 0.2-0.4 dB short
 * in 4-12 kHz (docs/spec/vocoder-tone.md). With 32 taps the gain is within
 * 0.01 dB of 1 up to 18 kHz at any fraction (-0.8 dB at 20 kHz).
 */
constexpr int kSincTaps = 32;

struct Alignment
{
  double lag = 0.0;   // render sample n is taken from n - lag
  double angle = 0.0; // radians
};

/**
 * The alignment a run of Rubber Band audio holds from one handover to the
 * recording to the other (IncrementalSynthesizer, the R3 notes): `left`
 * until `from`, `right` from `to`, gliding between. With one handover both
 * are that one and nothing moves; a shift and a rotation that stay put are
 * not heard. The right angle is taken the short way round from the left.
 * Handovers closer than `least` samples hold the left one's throughout: a
 * glide that short is a pitch bend (77 samples and 3.04 rad let go over
 * 2048 samples sang 1.8 semitones sharp for 50 ms, 2026-12-12).
 */
struct SpanAlignment
{
  Alignment left, right;
  int from = 0, to = 0;

  Alignment at(int n) const
  {
    if (to <= from)
      return left;
    const double x = std::min(1.0, std::max(0.0, static_cast<double>(n - from) / (to - from)));
    const double g = x * x * (3.0 - 2.0 * x);
    return {left.lag + g * (right.lag - left.lag), left.angle + g * (right.angle - left.angle)};
  }
};

inline SpanAlignment acrossSpan(const Alignment *left, const Alignment *right, int from, int to,
                                int least)
{
  SpanAlignment span;
  span.left = left != nullptr ? *left : right != nullptr ? *right : Alignment{};
  span.right = right != nullptr ? *right : span.left;
  span.from = from;
  span.to = to;
  if (left == nullptr || right == nullptr || to < from + least)
  {
    span.right = span.left;
    span.to = span.from;
    return span;
  }
  constexpr double kTurn = 6.283185307179586;
  span.right.angle += kTurn * std::round((span.left.angle - span.right.angle) / kTurn);
  return span;
}

/**
 * The Hilbert transform of `x` (the imaginary part of its analytic signal:
 * sin for cos, -cos for sin), each sample from the kHilbertHalf samples on
 * either side of it only: a Kaiser-windowed FIR (beta 8, 2 kHilbertHalf + 1
 * taps), run as overlap-save in blocks of kHilbertBlock samples counted from
 * the start of `x`.
 *
 * Local so the write-back after a render does not depend on how far the
 * render reaches past what it writes: one FFT over the whole range (as it
 * was until 2026-12-07) made every sample depend on every other and on the
 * range's length, so a render ending 16 frames after its commit instead of
 * at the end of the voiced segment wrote audio differing by -46 to -82 dB
 * (the user chose to trim the render, 2026-12-07; docs/spec/warp-layer.md
 * section 7 item 10.8). A sample's result depends only on x up to
 * kHilbertReach samples after it (its block's end plus the taps), and is the
 * same bit for bit for any x that agrees that far.
 *
 * Accuracy (SpliceAlignmentTests): within 0.002 dB and 0.03 degrees of
 * the ideal transform from 30 Hz to 21 kHz; 0.24 dB low at 20 Hz, falling
 * off below (the taps span 93 ms), which only the rotation of rumble at a
 * splice would see. Within kHilbertHalf of either end of `x` it reads zeros
 * past the end.
 */
constexpr int kHilbertHalf = 2048;
constexpr int kHilbertBlock = 4096;
constexpr int kHilbertReach = kHilbertBlock + kHilbertHalf;
std::vector<float> hilbert(const std::vector<float> &x);

/**
 * The shift and rotation of `render` (with `renderHilbert`) that best match
 * `existing` over [centre - fadeHalf, centre + fadeHalf), weighted towards
 * the middle of the fade, where both sides are heard. Identity when the
 * window does not fit or either side is silent.
 */
Alignment find(const float *existing, const std::vector<float> &render,
               const std::vector<float> &renderHilbert, int centre,
               int fadeHalf);

/**
 * As above, the shift searched up to maxLag either way: half a pitch period
 * covers every phase a voiced render can sit at (a shift of a whole period
 * changes nothing in a periodic voice), which kMaxLagSamples does not for a
 * voice below about 550 Hz.
 */
Alignment find(const float *existing, const std::vector<float> &render,
               const std::vector<float> &renderHilbert, int centre,
               int fadeHalf, int maxLag);

/**
 * The rendered sample at `n` shifted and rotated by `alignment`; a shift
 * that falls between samples is read through the windowed sinc above, and a
 * whole-sample one copies the sample. Past either end the end sample
 * repeats.
 */
float sample(const std::vector<float> &render,
             const std::vector<float> &renderHilbert, double n,
             const Alignment &alignment);
} // namespace splicealign
