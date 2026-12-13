#pragma once

#include "../../Utils/MelSpectrogram.h"

#include <algorithm>
#include <vector>

/**
 * The vocoder's input where the recording is warped: the mel of what the warp
 * layer plays, frame for frame.
 *
 * Reading the recording's own mel through the warp map instead (each timeline
 * frame taking the mel where the map says its audio was recorded, between two
 * frames) describes a sound the layer does not play. The layer keeps a
 * plosive's burst, an onset, a breath at the recording's own speed and puts
 * it where its rules say (StretchFill.h), up to tens of ms from where the map
 * alone would; the mel read through the map stretched that burst like a vowel
 * and left it at the map's place. The vocoder then rendered a burst 1.4 times
 * as long and up to 20 ms early below the crossover, under the recording's
 * own burst above it (the user, 2026-12-13, 少女レイ at 1.40x with every note
 * moved 0.1 semitone: t, k, b, d "抹開" below 7 kHz across the whole song; 75
 * of 149 sharp onsets came more than 4 ms early). What plays is the one thing
 * a render can be held against, so it is also what the vocoder is given.
 */
namespace playedmel
{
/** Frames a slice starts before the first one asked for: the analysis window
 *  of that frame then begins inside the slice, so the slice's own edges (where
 *  the analysis mirrors the audio) never reach a frame that is used. */
inline int leadFrames(int fftSize, int hopSize)
{
  return hopSize > 0 ? (fftSize / 2 + hopSize - 1) / hopSize : 0;
}

/**
 * Mel frames [startFrame, endFrame) of `played` (`total` samples; frame k is
 * centred on sample k * hopSize, as MelSpectrogram::compute analyses a whole
 * recording), written over `frames` where `played` reaches. Each frame equals
 * the one a whole-track analysis of `played` gives.
 */
inline void read(MelSpectrogram &mel, const float *played, int total, int startFrame,
                 int endFrame, int hopSize, int fftSize,
                 std::vector<std::vector<float>> &frames)
{
  if (played == nullptr || total <= 0 || hopSize <= 0 || endFrame <= startFrame)
    return;
  const int lead = leadFrames(fftSize, hopSize);
  const int from = std::max(0, startFrame - lead);
  const int fromSample = from * hopSize;
  const int untilSample =
      static_cast<int>(std::min<long long>(total, static_cast<long long>(endFrame + lead) * hopSize));
  if (untilSample <= fromSample)
    return;
  const auto slice = mel.compute(played + fromSample, untilSample - fromSample);
  // With the lead on both sides every frame asked for has its whole window
  // inside the slice, or runs past an end the track itself has.
  for (int frame = startFrame; frame < endFrame; ++frame)
  {
    const int at = frame - from;
    const size_t to = static_cast<size_t>(frame - startFrame);
    if (at >= 0 && at < static_cast<int>(slice.size()) && to < frames.size())
      frames[to] = slice[static_cast<size_t>(at)];
  }
}
} // namespace playedmel
