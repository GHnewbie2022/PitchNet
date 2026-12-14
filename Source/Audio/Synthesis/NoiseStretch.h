#pragma once

#include <cstdint>
#include <functional>

/**
 * Breath and unvoiced sibilance stretched by making their noise again -
 * where they are stretched further than BreathSplice.h is used for
 * (WarpedSourceSettings::breathSpliceMostRatio): made again, a breath keeps
 * its colour but not its texture, heard even at 1.00x (2026-12-08).
 *
 * Noise has no phase to keep, and every stretch that tries to keep one
 * leaves a mark in it: signalsmith with a 35 ms window was heard as plainly
 * phasey on an inhale, with 120 ms as slightly so, and windows of the
 * recording laid over each other comb (OverlapStretch.h). So only the shape
 * of the recording's spectrum is taken, where the map says each moment
 * plays, and the phases are drawn at random. The colour and the loudness of
 * the breath follow the recording; its waveform does not. Anything pitched
 * in it - a trace of voice, a click - comes out as noise too.
 *
 * STFT, Hann analysis and synthesis, hop a quarter of the window. The
 * window is the power of two nearest to windowSeconds (2048 samples at 44.1
 * and 48 kHz: 46 and 43 ms). At half that (1024, until rule 44) a breath
 * with a narrow resonance through it - a line at 1.7 kHz in the spectrogram
 * - was heard with "phaser 感" made again whole (煙幕 5:17.676 at 1.40x, 471
 * ms; the user, 2026-12-14): a window too short to tell the line from the
 * noise around it draws its level anew every 5 ms. At 2048 and at 4096 the
 * user heard it "不錯", 2048 "最好" (4096 smears where a breath swells). Windows with unrelated phases add in power, not amplitude:
 * overlapped N / hop times and divided by the summed squared windows, the
 * output carries hop / N of the input's power whatever the window's shape,
 * so it is scaled by sqrt(N / hop) = 2.
 *
 * The phases come from std::mt19937's raw output (the same on every
 * platform; the standard's distributions are not), seeded by the caller:
 * the same stretch always renders the same audio.
 */
namespace warp
{
struct NoiseStretchSettings
{
  double sampleRate = 44100.0;
  double windowSeconds = 0.0427;
  std::uint32_t seed = 0;
  // The recording's samples the noise is taken from, [sourceFrom, sourceTo);
  // sourceTo < 0: all of it. A window reaching past either end reads the
  // span again, mirrored there, not what lies beyond: a window of 2048
  // reaches 23 ms past the breath, and the vowel starting after it came out
  // as noise that much ahead of itself (晚餐歌 2:52.781 at 1.40x and 8 more
  // in three songs, 13 to 32 dB over the map for 12 to 24 ms, 2026-12-14).
  long long sourceFrom = 0, sourceTo = -1;
  // A window draws what it holds over its whole length. Where that puts
  // the noise 3 dB or more over the loudest the recording is within 12 ms
  // (its power every 4 ms under the window's own weight, plain or of its
  // highs; -72 dB counted as heard everywhere), the noise is made on windows
  // of half the length: a breath swelling, or a vowel starting
  // in the breath's last labelled frame, came out 20 ms ahead of itself on
  // 2048 (晚餐歌 3:44.389, 六等星 2:44.561 at 1.40x: 15 to 29 dB over the
  // map for 12 to 16 ms, 2026-12-14). Steady, it is on the whole window. The
  // two are unrelated noises, faded into each other in power over 10 ms.
  bool halfWindowsWhereItChanges = true;
};

/** The window, in samples, at this rate. */
int noiseStretchWindow(const NoiseStretchSettings &settings);

/**
 * Timeline samples [first, last) of `source` into `output` (last - first
 * samples). `inputAt(timeline sample)` is the recording's sample that plays
 * there.
 */
void noiseStretch(const float *source, int sourceSamples,
                  const std::function<double(double)> &inputAt, int first,
                  int last, float *output, const NoiseStretchSettings &settings);
} // namespace warp
