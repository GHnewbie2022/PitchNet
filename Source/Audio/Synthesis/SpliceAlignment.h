#pragma once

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

/** The imaginary part of the analytic signal of `x` (an FFT Hilbert transform). */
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
