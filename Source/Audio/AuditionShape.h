#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <limits>

/**
 * The shape of what an audition puts out, the part the standalone's engine,
 * the ARA editor renderer and the plain plug-in share, so that the three
 * sound the same:
 *  - a stretch played once (the headphones on a note) is faded in and out,
 *    and gives way to the host's playback;
 *  - what the standalone plays begins and ends without a click, and so does
 *    what the plug-in plays in a host;
 *  - a loop's join (a held piano key) keeps a steady tone steady;
 *  - the piano key's tone is made to loop without a seam.
 *
 * 2026-12-04, the user in Cubase: the headphone audition began and ended
 * with a hard cut (the plug-in played it with a 1 ms ramp and no fade at its
 * end, and the window stopped it before it had played out); a held piano key
 * was louder and quieter in turns (the join crossfaded the tone's tail into
 * its head at whatever phase the two happened to be, at equal power).
 */
namespace auditionshape
{
//==============================================================================
// A stretch played once.

/** The fade at each end of it. */
constexpr double kOnceFadeSeconds = 0.008;

/** How long the window waits, past the stretch's own length, for the backend
 *  to say it has played out (it starts a little after it was asked to). */
constexpr double kOnceWaitSeconds = 1.0;

inline double onceFadeSamples(double length, double sampleRate)
{
  return std::max(1.0, std::min(kOnceFadeSeconds * sampleRate, length / 4.0));
}

/** The gain `at` samples into a stretch of `length` samples (the middle of a
 *  sample is at its index + 0.5): a smooth step up from its start and down
 *  to its end, 1 between. */
inline float onceWeight(double at, double length, double sampleRate)
{
  const double fade = onceFadeSamples(length, sampleRate);
  const double edge = std::min(at, length - at);
  if (edge >= fade)
    return 1.0f;
  const float t = static_cast<float>(juce::jlimit(0.0, 1.0, edge / fade));
  return t * t * (3.0f - 2.0f * t);
}

/** Fades both ends of a buffer that holds the whole stretch. */
inline void fadeOnce(juce::AudioBuffer<float> &buffer, double sampleRate)
{
  const int length = buffer.getNumSamples();
  const int fade = std::min(
      length, static_cast<int>(std::ceil(onceFadeSamples(length, sampleRate))));
  for (int i = 0; i < fade; ++i)
  {
    const float weight = onceWeight(i + 0.5, length, sampleRate);
    const int mirror = length - 1 - i;
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
    {
      float *data = buffer.getWritePointer(channel);
      data[i] *= weight;
      if (mirror > i)
        data[mirror] *= weight;
    }
  }
}

/** Whether the window may end a stretch played once: its length has passed,
 *  and the backend has played it out (or has had kOnceWaitSeconds to). */
inline bool onceOver(double elapsedSeconds, double durationSeconds, bool backendSounding)
{
  if (elapsedSeconds < durationSeconds)
    return false;
  return !backendSounding || elapsedSeconds >= durationSeconds + kOnceWaitSeconds;
}

//==============================================================================
// A stretch played once in a host, and the host's own playback.
//
// 2026-12-04, the user in Cubase: the space bar while the headphone audition
// sounded did not end it - it played on, on top of the playback. Nothing
// ended it: the renderer goes on with a preview that is asked for though the
// host plays (some hosts say "playing" for a block or two while they are
// stopped), and the window left an audition alone whatever the host did.
// Now the host's playback takes it over: begun while the host was stopped,
// it gives way once the host has played for kHostPlayGraceSeconds. One begun
// while the host plays stays, as it did.
//
// The same day, with the cursor at the project's start: the space bar cut the
// audition with a click, then silence; from the middle of the song it was
// clean. The blocks, as the renderer was given them (RenderTrace.h): Cubase
// begins to play 2560 to 4400 samples before the cursor - from the project's
// start, at -2560 - and nothing a plug-in puts out before 0 is heard. The
// audition, going on for the grace, was cut by the host, came back for the
// 17 to 32 ms of it that lay past 0, and only then faded. So the grace is
// for a host that says "playing" and stays where it is: one whose position
// is not where it stood when stopped has begun to play, and the audition
// fades from that block on - at the project's start, in what is not heard.

constexpr double kHostPlayGraceSeconds = 0.05;

/** A block's place on the host's timeline when the host gives none. */
constexpr juce::int64 kNoHostPosition = std::numeric_limits<juce::int64>::min();

/**
 *  hostPlaying:       the host says it plays;
 *  beganWhilePlaying: it did already when the stretch began;
 *  playingSeconds:    for how long it has, without a break.
 */
inline bool hostTookOver(bool hostPlaying, bool beganWhilePlaying, double playingSeconds)
{
  return hostPlaying && !beganWhilePlaying && playingSeconds >= kHostPlayGraceSeconds;
}

/** The same, followed block by block by the renderer that plays the stretch. */
struct HostTakeover
{
  bool beganWhilePlaying = false;
  double playingSeconds = 0.0;
  bool over = false;
  /** Where the host stood in its last stopped block. */
  juce::int64 stoppedAt = kNoHostPosition;

  /** A new stretch begins. */
  void begin(bool hostPlaying)
  {
    beganWhilePlaying = hostPlaying;
    playingSeconds = 0.0;
    over = false;
    stoppedAt = kNoHostPosition;
  }

  /** True for a block that is the host's: the stretch is over and puts
   *  nothing into it. The host stopped: one begun while it played gives way
   *  the next time it plays. `position`: the block's place on the host's
   *  timeline, in samples. */
  bool block(bool hostPlaying, int numSamples, double sampleRate,
             juce::int64 position = kNoHostPosition)
  {
    if (!hostPlaying)
    {
      beganWhilePlaying = false;
      playingSeconds = 0.0;
      stoppedAt = position;
      return false;
    }
    if (!over)
    {
      // Not where it stood: its transport runs, and there is nothing to
      // wait for.
      // (One begun while the host plays has not seen it stopped.)
      const bool moved = stoppedAt != kNoHostPosition &&
                         position != kNoHostPosition && position != stoppedAt;
      over = moved || hostTookOver(true, beganWhilePlaying, playingSeconds);
      playingSeconds += static_cast<double>(numSamples) / std::max(1.0, sampleRate);
    }
    return over;
  }
};

//==============================================================================
// The edges of what the standalone's engine plays (the transport, and a
// stretch played once): where it begins it is faded in; where it stops, jumps
// or gives way to something else, what it would have gone on to is faded out.
//
// 2026-12-04, the user: "被空白鍵打斷開始播放時都有 clicking 硬切，連單純空白鍵
// 自己開始結束也會有硬切，這是最差的 UX，希望要有 fade 處理".

constexpr double kStartFadeSeconds = 0.008;
constexpr double kStopFadeSeconds = 0.012;

/** The gain of sample `done` of a fade-in `length` samples long: a smooth
 *  step from 0 to 1, and 1 after it. */
inline float startWeight(int done, int length)
{
  if (done >= length || length <= 0)
    return 1.0f;
  const float t = (static_cast<float>(std::max(0, done)) + 0.5f) / static_cast<float>(length);
  return t * t * (3.0f - 2.0f * t);
}

/** The gain of sample `done` of a fade-out `length` samples long: the same
 *  step down from 1 to 0, and 0 after it. */
inline float stopWeight(int done, int length)
{
  return 1.0f - startWeight(done, length);
}

//==============================================================================
// The same edges for a renderer a host plays (the ARA playback renderer):
// the block where the host begins to play is faded in; the block after the
// last one it played carries what would have come next, faded out.
//
// 2026-12-04, the user: Cubase itself clicks where it starts and stops (it
// begins and ends at the cursor, wherever the waveform is), and asked for the
// fades on PitchNet's own track. The host gives no notice of a stop: the
// first block that is not played is where the renderer learns of it, so the
// fade-out is the audio that would have followed, put into that block.
// Only what the host plays in real time: an export is left as it is.

struct HostEdges
{
  bool playing = false;  // the last block was one the host played
  juce::int64 next = 0;  // where that one ended on the timeline
  double lastMs = 0.0;   // when it came
  int fadeLength = 0;
  int fadeDone = 0;

  /** How long after a block the next may come and still follow it: one that
   *  comes later is not its continuation (the host called nothing between). */
  static double followsWithinMs(int numSamples, double sampleRate)
  {
    return 10.0 + 1500.0 * static_cast<double>(numSamples) / std::max(1.0, sampleRate);
  }

  /** A block the host plays, rendered into `buffer` at `position`. */
  void played(juce::AudioBuffer<float> &buffer, juce::int64 position, double sampleRate,
              double nowMs)
  {
    const int samples = buffer.getNumSamples();
    if (!playing || nowMs - lastMs > followsWithinMs(samples, sampleRate))
    {
      fadeDone = 0;
      fadeLength = std::max(1, juce::roundToInt(kStartFadeSeconds * sampleRate));
    }
    for (int i = 0; i < samples && fadeDone < fadeLength; ++i, ++fadeDone)
    {
      const float weight = startWeight(fadeDone, fadeLength);
      for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        buffer.getWritePointer(channel)[i] *= weight;
    }
    playing = true;
    next = position + samples;
    lastMs = nowMs;
  }

  /** A block the host does not play. True when the block before it was
   *  played: the caller then renders the block that would have come, from
   *  `next`, and hands it to fadeOut. */
  bool stopped(int numSamples, double sampleRate, double nowMs)
  {
    const bool follows = playing && nowMs - lastMs <= followsWithinMs(numSamples, sampleRate);
    playing = false;
    return follows;
  }

  /** The block that would have come: faded out over kStopFadeSeconds (the
   *  whole block, if it is shorter) from the level a fade-in had got to, and
   *  silence after. */
  void fadeOut(juce::AudioBuffer<float> &buffer, double sampleRate)
  {
    const int samples = buffer.getNumSamples();
    const int length =
        std::min(samples, std::max(1, juce::roundToInt(kStopFadeSeconds * sampleRate)));
    const float begun = startWeight(fadeDone, fadeLength);
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
    {
      float *data = buffer.getWritePointer(channel);
      for (int i = 0; i < length; ++i)
        data[i] *= stopWeight(i, length) * begun;
      for (int i = length; i < samples; ++i)
        data[i] = 0.0f;
    }
    fadeDone = fadeLength = 0;
  }

  /** Blocks that are not followed (an export, no regions): nothing carries
   *  over them. */
  void reset() { playing = false; fadeDone = fadeLength = 0; }
};

//==============================================================================
// A loop's join: over the overlap the tail gives way to the head, t from 0
// to 1. The two gains add up to 1, so where the tail and the head are the
// same audio (makeLoopTone) the join is not there at all. With an overlap of
// 1 sample (a note and its silence) t is 0: the tail alone, as it was.

inline float joinTail(float t) { return 1.0f - t; }
inline float joinHead(float t) { return t; }

//==============================================================================
/**
 * A sine that loops without a seam when its last `overlap` samples are
 * crossfaded into its first (joinTail, joinHead): what repeats is the
 * stretch before the overlap, a whole number of periods long, so the tail is
 * the head over again. The pitch gives way by at most half a sample in that
 * stretch (0.02 cent over a second). `fadeIn` softens its very start; in the
 * join the head weighs next to nothing there.
 */
inline juce::AudioBuffer<float> makeLoopTone(double frequency, double sampleRate,
                                             double seconds, int overlap,
                                             float amplitude, int fadeIn)
{
  const int join = std::max(1, overlap);
  frequency = std::max(1.0, frequency);
  sampleRate = std::max(1.0, sampleRate);
  // The loops allow an overlap of half the buffer at most: the stretch that
  // repeats is at least as long as the overlap.
  const double periods =
      std::max({1.0, std::round(frequency * seconds), std::ceil(join * frequency / sampleRate)});
  const int repeat = std::max(2, juce::roundToInt(periods * sampleRate / frequency));
  const int samples = repeat + join;

  juce::AudioBuffer<float> tone(1, samples);
  float *data = tone.getWritePointer(0);
  for (int sample = 0; sample < samples; ++sample)
  {
    const float in = fadeIn > 0 ? std::min(1.0f, static_cast<float>(sample) / fadeIn) : 1.0f;
    const double phase = juce::MathConstants<double>::twoPi * periods *
                         static_cast<double>(sample % repeat) / repeat;
    data[sample] = amplitude * in * static_cast<float>(std::sin(phase));
  }
  return tone;
}
} // namespace auditionshape
