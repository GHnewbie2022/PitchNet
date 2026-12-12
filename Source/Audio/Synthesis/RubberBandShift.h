#pragma once

#include <atomic>
#include <vector>

/**
 * Spec Q12: a note the user chose to render with Rubber Band's R3 engine
 * instead of the vocoder. The vocoder rebuilds the voice from its spectrum
 * and pitch, and a voice with a fine buzz in it (a slight rasp, heard as
 * "麻感") comes out loose and electronic; R3 shifts the recording itself and
 * keeps that texture (listening test on 煙幕 02:48.124, 2026-11-21: R3 kept
 * it best, ahead of PSOLA and Signalsmith Stretch).
 *
 * Rubber Band Library (third_party/rubberband) is GPL v2 or later; PitchNet
 * is AGPL v3, which may combine with it. A closed-source build would need
 * its commercial licence.
 */
namespace rubberbandshift
{
/**
 * `source` (mono, `sampleRate`) with its pitch multiplied by `ratio` (one
 * frequency ratio per sample, as long as `source`), R3 engine. With
 * `preserveFormant` the spectral envelope stays where it was recorded
 * (OptionFormantPreserved); without it the formants move with the pitch.
 * `sourceHz` (optional, one value per sample, 0 where unvoiced) is the
 * recorded pitch: with it the formant envelope is smoothed across the
 * voice's own harmonics (Rubber Band's fixed envelope assumes a voice
 * under about 450 Hz and pulls higher notes down).
 * A change of the ratio is heard where it is asked for, within 4 ms: R3
 * applies the pitch scale to what comes out next, which is the input of
 * one start delay earlier, so the ratio is read where the output has got
 * to. (Read where the input had, until 2026-12-12, every change came 82 to
 * 90 ms early, 105 ms at 1.40x: a tilt was sung before its note and let go
 * before the end.)
 * Time is unchanged: the result has the same length and lines up with
 * `source` sample for sample (the stretcher's delay is removed). Empty if
 * cancelled or the input is unusable.
 */
std::vector<float> shift(const std::vector<float> &source, const std::vector<float> &ratio,
                         int sampleRate, const std::atomic<bool> *cancel = nullptr,
                         bool preserveFormant = false,
                         const std::vector<float> *sourceHz = nullptr);

/**
 * Spec Q12, a note on a stretched part of the track: the stretch and the
 * pitch change in one R3 pass, straight from the recording. Shifting what
 * Signalsmith had already stretched left a quiver from 1.33x up (the 煙幕
 * phrase at 165.65 s, 2026-11-22; in one pass 1.5x was nearly usable).
 * `recording` is the unstretched recording (or a slice of it);
 * `sourceAtFrame[i]` is the position in it, in samples, heard at output
 * sample `i * hop` (one entry per `hop` output samples, one past the end
 * included, rising). `ratio` and `sourceHz` are per output sample, as in
 * shift(). The result is as long as `ratio` and laid out on the output
 * timeline (within a few ms: R3 runs in real-time mode, steered by the time
 * ratio alone).
 */
std::vector<float> warpShift(const float *recording, int recordingSamples,
                             const std::vector<double> &sourceAtFrame, int hop,
                             const std::vector<float> &ratio, int sampleRate,
                             const std::atomic<bool> *cancel = nullptr,
                             bool preserveFormant = false,
                             const std::vector<float> *sourceHz = nullptr);
} // namespace rubberbandshift
