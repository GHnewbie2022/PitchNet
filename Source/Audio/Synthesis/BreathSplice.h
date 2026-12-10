#pragma once

#include <functional>

/**
 * Breath and unvoiced sibilance stretched by keeping the recording's own
 * waveform: copied as it is, with a few splices where a little of it is
 * skipped (shorter) or played again (longer).
 *
 * Why: the noise made again (NoiseStretch.h) keeps the colour of a breath
 * but not its texture - an inhale shortened to 0.977x was heard with "a
 * little phasiness", and the same inhale made again at 1.00x, nothing
 * stretched, was heard to sound off as well (the user, 2026-12-08, error -
 * Lead_Itsuki at 29.09 s). A copy is the recording; only the splices are
 * not.
 *
 * The copy starts where the map puts timeline sample `first` and ends where
 * it puts `last`; what lies between is taken up by splices, each skipping or
 * repeating at most longestJumpSeconds, as few as that allows. A splice goes
 * where the map has moved on by its share of the whole (the n-th of n
 * splices where it has by n - 1/2 of n), moved within its share of the
 * span to where the audio before and after the jump differ least across the
 * fade - a quiet spot, or one where the two happen to line up. Its fade is a
 * raised cosine, raised by how unlike the two sides are (as the hand-overs in
 * WarpedSource.h: two unrelated noises add in power, 3 dB short halfway).
 *
 * Between splices the breath is off the map by up to its jumps; it meets the
 * map at both ends.
 *
 * What a splice plays again or leaves out is the breath: from one side of
 * its jump to the other, with its fade, it lies where the breath is
 * labelled (bodyFirst..bodyLast) and no 10 ms of it is more than 20 dB under
 * the breath's middle level (its median); and the 10 ms on its two sides
 * are within 3 dB of each other. Levels are of the highs (the first
 * difference): the rumble under an inhale's end kept its whole level while
 * its noise faded, and a splice played the fading end again, the inhale
 * heard in two pieces (少女レイ 44.7 s, 2026-12-09). What one splice plays
 * again, no later one plays again (the same 33 ms came three times over).
 * And it holds nothing that starts or stands out, which 10 ms windows
 * average away: its highs neither rise nor fall 20 dB from one 1 ms to the
 * next (from 2 ms before it to 2 ms after), no 1 ms of them is 9 dB over
 * their median, and no 2.5 ms of its lows (under about 800 Hz) is 9 dB over
 * theirs - a splice played a "k" twice and a low pop at the end of an "s"
 * twice, "clicking" (少女レイ 45.665 and 44.930 s, 2026-12-09). (By level alone the end of the vowel before
 * the "tsu", 5 - 15 dB under it, passed for it.) Spliced across the quiet before a sibilant, it
 * played its start, the quiet again and its start once more - "a gap" in a
 * "tsu" and an inhale stretched to 1.22x (the user, 2026-12-08, 少女レイ in
 * Cubase): played again, the quiet only put the start off the map. Across a
 * breath's end the fade dipped 12 dB: it is raised for two unlike sides of
 * one level, not for one side fading out. A quieter stretch inside a breath,
 * long enough to hold the jump, is still where a splice goes best. A span
 * with no such place for its splices is left to the noise made again (-1).
 */
namespace warp
{
struct BreathSpliceSettings
{
  double sampleRate = 44100.0;
  double fadeSeconds = 0.010;
  double longestJumpSeconds = 0.040;
  // Timeline samples of the breath as labelled (within [first, last): the
  // rest is what the span is faded in and out over); -1: all of it.
  int bodyFirst = -1, bodyLast = -1;
};

/**
 * Timeline samples [first, last) of `source` into `output` (last - first
 * samples). `inputAt(timeline sample)` is the recording's sample that plays
 * there. Returns the splices made, or -1 (and leaves `output` alone) when
 * the span is too short to hold the ones it needs, each its fade apart, or
 * has no place for one of them.
 */
int breathSplice(const float *source, int sourceSamples,
                 const std::function<double(double)> &inputAt, int first, int last,
                 float *output, const BreathSpliceSettings &settings);
} // namespace warp
