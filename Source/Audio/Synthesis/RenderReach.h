#pragma once

#include "BreathSibilanceProtection.h"
#include "HighBandRestore.h"
#include "SpliceAlignment.h"
#include "ToneMatch.h"

#include <algorithm>
#include <cmath>

/**
 * How far past the last frame a pass writes its render has to reach, so
 * that what it writes is the same, bit for bit, as from a render that went
 * on to the end of the voiced segment (the user chose to trim it,
 * 2026-12-07, "OK 改 Hilbert ＋ 裁右邊"; docs/spec/warp-layer.md section 7
 * item 10.8).
 *
 * The render used to run on to the end of the voiced segment and whatever
 * edited notes were joined to it, and only the edited notes were written
 * back: a drag that moved 327 frames rendered 933, one that moved 349
 * rendered 1234. What is past the written frames is never written; it is
 * there only for what the written frames read of it. That is:
 *  - the vocoder: a frame's audio depends on the mel and F0 of the frames
 *    around it; with 16 frames after it, it is the same bit for bit as with
 *    any more (4 places in 煙幕, -182 to -215 dB; 12 frames: -70 to -86 dB;
 *    WarpRender --vocoder-phase-test with PITCHNET_RIGHT_CONTEXT);
 *  - then the write-back, each step reading the render (or what the step
 *    before made of it) some way past the sample it writes. Its steps'
 *    reaches add up, the R3 handover's carrying the commit itself on.
 *
 * Changing a reach in IncrementalSynthesizer.cpp past what is counted here
 * fails to compile there (static_assert).
 */
namespace renderreach
{
/** The vocoder (pc_nsf_hifigan): frames of render past a frame for it to
 *  come out as from a longer render. */
constexpr int kVocoderContextFrames = 16;

/** An R3 note's outer handover: searched up to kOuterSearchOut into the
 *  neighbour, crossfaded over kOuterHalf either side, and the commit carried
 *  on to cover that with its own fade's reach (kCommitReach); rounded up to
 *  a frame (counted in framesPastCommit). */
constexpr int kR3HandoverSamples = 4096 + 256 + 640;

/** The commit's splice at its end: the centre searched up to 128 samples
 *  on, a fade of 512 either side, the render shifted up to 320 samples (half
 *  the period of a 70 Hz voice) and read through the sinc's taps. */
constexpr int kCommitSpliceSamples = 128 + 512 + 320 + splicealign::kSincTaps / 2;

/** Frames of render a pass needs past the last frame it writes. */
inline int framesPastCommit(int hop, int sampleRate)
{
  if (hop <= 0)
    return kVocoderContextFrames;
  // Tone matching: a 2048 window either side of each frame, the gains
  // smoothed over +-30 ms of frames (the last frame repeats at the end).
  const int toneSmoothing =
      (static_cast<int>(std::lround(tonematch::kSmoothSeconds * std::max(0, sampleRate) / hop)) + 1) * hop;
  const long long samples = static_cast<long long>(kR3HandoverSamples) + hop + kCommitSpliceSamples +
                            splicealign::kHilbertReach +           // what the shift and rotation read
                            tonematch::kFftSize + toneSmoothing +  // tone matching
                            highband::kFftSize;                    // the recorded highs put back
  return kVocoderContextFrames + static_cast<int>((samples + hop - 1) / hop) +
         breathsibilance::kVoiceTailReachFrames; // a vowel's tail under a sibilant
}

/** The end of the render for a pass whose last written frame ends at
 *  `lastCommitEnd`: never further than it was (`rangeEnd`). */
inline int renderEnd(int rangeEnd, int lastCommitEnd, int hop, int sampleRate)
{
  return std::min(rangeEnd, lastCommitEnd + framesPastCommit(hop, sampleRate));
}
} // namespace renderreach
