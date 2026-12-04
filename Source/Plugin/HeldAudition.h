#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <atomic>
#include <cmath>

/**
 * The held note's audition in the plug-in (a note held down loops; let go, it
 * fades out), the part the ARA editor renderer and the plain plug-in share:
 * what a renderer does with one block, and the fade when the note is let go.
 * As the standalone's engine does it (AudioEngine::endAuditionLoop).
 *
 * 2026-12-04, the user in Cubase: "有時正常 有時又會卡卡爆音", when the note
 * is pressed and when it is let go. Whether the loop sounds or fades must not
 * hang on anything but the audition itself: not on a lock another thread
 * holds for a moment, nor on which preview the host's flow happens to show.
 */
namespace heldaudition
{
constexpr double kReleaseSeconds = 0.012;

enum class Step
{
  NotSounding, // this renderer has no loop of its own going: nothing to carry on
  Play,        // the next stretch of the loop
  Fade         // let go, or taken from this renderer: fade what it goes on to
};

/**
 * What a renderer does with this block.
 *  sounding: it put the loop out in the block before;
 *  fading:   it is in the middle of a fade;
 *  active, hasTake: the audition is on, and there is audio for it;
 *  mine:     this renderer is the one that plays it.
 */
inline Step stepFor(bool sounding, bool fading, bool active, bool hasTake, bool mine)
{
  if (fading)
    return Step::Fade;
  if (!sounding)
    return Step::NotSounding;
  return active && hasTake && mine ? Step::Play : Step::Fade;
}

/**
 * Which editor renderer plays a preview. A host can run several at once
 * (Cubase runs two); the one it assigned regions to is the one to play it.
 *
 * 2026-12-04, the user in Cubase: the note's beginning loud for a moment, at
 * times, and Cubase crashed in a preview. The log: in 15 presses of 26 the
 * renderer with nothing assigned took the audition for a block before the
 * assigned one took it over and began it again - one press, begun twice, by
 * two renderers on two threads with one buffer. So: a renderer with nothing
 * assigned takes a preview only while no assigned renderer is rendering
 * (a host that previews before it assigns anything: REAPER).
 */
constexpr juce::uint32 kAssignedAliveMs = 500;

/** Whether a renderer with regions assigned rendered a block lately. The
 *  counter wraps (49 days); the difference does not care. */
inline bool assignedRendering(bool seen, juce::uint32 nowMs, juce::uint32 seenMs)
{
  return seen && nowMs - seenMs <= kAssignedAliveMs;
}

enum class Claim
{
  Mine,       // this renderer has it already
  Take,       // take it, from whoever has it
  TakeIfFree, // take it if no renderer got there first
  No
};

/**
 *  mine:              this renderer has the preview;
 *  assigned:          the host assigned this renderer regions;
 *  free:              no renderer has it;
 *  holderAssigned:    the one that has it has regions assigned;
 *  assignedRendering: some renderer with regions assigned is rendering.
 */
inline Claim claimFor(bool mine, bool assigned, bool free, bool holderAssigned,
                      bool assignedRendering)
{
  if (mine)
    return Claim::Mine;
  if (assigned)
    return free || !holderAssigned ? Claim::Take : Claim::No;
  return free && !assignedRendering ? Claim::TakeIfFree : Claim::No;
}

/** The fade of a loop let go: linear, over kReleaseSeconds, silence after. */
struct Release
{
  int remaining = 0;
  int total = 0;

  void begin(double sampleRate)
  {
    total = std::max(1, juce::roundToInt(kReleaseSeconds * sampleRate));
    remaining = total;
  }
  void clear() { remaining = 0; }
  bool fading() const { return remaining > 0; }

  /** Fades `count` samples of the buffer from `start`, carrying on from the
   *  block before. True while there is more of it for the next block. */
  bool apply(juce::AudioBuffer<float> &buffer, int start, int count)
  {
    for (int sample = start; sample < start + count; ++sample)
    {
      const float gain = total > 0 ? static_cast<float>(remaining) / static_cast<float>(total)
                                   : 0.0f;
      for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        buffer.setSample(channel, sample, buffer.getSample(channel, sample) * gain);
      remaining = std::max(0, remaining - 1);
    }
    return remaining > 0;
  }
};

/**
 * What the renderers did with one held audition, counted on the render
 * threads and written to the log when the note is let go: with it a click
 * heard in a host can be told from the log, which is the only place a
 * renderer inside a host can be watched.
 */
struct Counts
{
  std::atomic<int> takes{0};          // audio handed over (1, and 1 more a drag step)
  std::atomic<int> blocks{0};         // blocks of the loop put out
  std::atomic<int> unassignedBlocks{0}; // of them, by a renderer the host assigned nothing
  std::atomic<int> fades{0};          // fades begun
  std::atomic<int> takenOver{0};      // fades begun because another renderer took it
  std::atomic<int> stoodBack{0};      // blocks a renderer with nothing assigned left it alone
  std::atomic<int> lockedOut{0};      // blocks with the audition on that a lock kept from it
  std::atomic<int> afterRegion{0};    // takes that began over a region's preview
  std::atomic<int> hostPlaying{0};    // blocks of it while the host said "playing"
  std::atomic<int> prepared{0};       // prepareToPlay while it was on
  std::atomic<float> startLevel{0.0f}; // the loudest first sample after silence
  std::atomic<float> endLevel{0.0f};   // the loudest last sample before silence

  static void raise(std::atomic<float> &level, float value)
  {
    float seen = level.load();
    while (value > seen && !level.compare_exchange_weak(seen, value))
    {
    }
  }

  /** One line for the log; the counts start over. */
  juce::String takeLine()
  {
    juce::String line;
    line << "takes " << takes.exchange(0) << ", blocks " << blocks.exchange(0)
         << " (unassigned renderer " << unassignedBlocks.exchange(0) << ")"
         << ", fades " << fades.exchange(0) << " (taken over " << takenOver.exchange(0) << ")"
         << ", stood back " << stoodBack.exchange(0)
         << ", locked out " << lockedOut.exchange(0)
         << ", after a region preview " << afterRegion.exchange(0)
         << ", host playing " << hostPlaying.exchange(0)
         << ", prepared " << prepared.exchange(0)
         << ", first sample " << juce::String(startLevel.exchange(0.0f), 4)
         << ", last sample " << juce::String(endLevel.exchange(0.0f), 4);
    return line;
  }
};

/**
 * What the renderer did with the previews played once (the headphones on a
 * note), written to the log when one is stopped. 2026-12-04, the user in
 * Cubase: it began and ended with a hard cut - and the log had nothing on it.
 * (And, the same day: the space bar did not end it; a note held right after
 * it sounded together with it.)
 */
enum class OnceCut
{
  Stopped,     // stopped, or asked for again
  HostPlaying, // the host plays
  HeldNote     // a held note's loop begins
};

struct OnceCounts
{
  std::atomic<int> begun{0};     // renders that gave audio
  std::atomic<int> silent{0};    // renders that gave none
  std::atomic<int> playedOut{0}; // played to their end
  std::atomic<int> cut{0};       // stopped, or begun again, before their end
  std::atomic<int> cutLeftMs{0}; // the most that was left of one that was cut
  std::atomic<int> cutPlaying{0}; // of the cut ones: as the host played
  std::atomic<int> cutHeld{0};    // of the cut ones: by a note held down
  std::atomic<int> hostBlocks{0}; // blocks of one put out while the host played

  static void raise(std::atomic<int> &most, int value)
  {
    int seen = most.load();
    while (value > seen && !most.compare_exchange_weak(seen, value))
    {
    }
  }

  bool any() const { return begun.load() + silent.load() + playedOut.load() + cut.load() > 0; }

  /** One line for the log; the counts start over. */
  juce::String takeLine()
  {
    juce::String line;
    line << "begun " << begun.exchange(0) << ", silent " << silent.exchange(0)
         << ", played out " << playedOut.exchange(0) << ", cut short " << cut.exchange(0)
         << " (at most " << cutLeftMs.exchange(0) << " ms left; "
         << cutPlaying.exchange(0) << " as the host played, " << cutHeld.exchange(0)
         << " by a held note), host playing " << hostBlocks.exchange(0);
    return line;
  }
};

/** Follows one renderer's output for Counts: how loud it begins after
 *  silence and how loud its last sample is when it stops. A start or an end
 *  that is not near 0 is a click. */
struct EdgeMeter
{
  bool wrotePrevious = false;
  float lastSample = 0.0f;

  void block(Counts &counts, const juce::AudioBuffer<float> &buffer, bool wrote)
  {
    if (wrote && buffer.getNumSamples() > 0 && buffer.getNumChannels() > 0)
    {
      if (!wrotePrevious)
        Counts::raise(counts.startLevel, std::abs(buffer.getSample(0, 0)));
      lastSample = std::abs(buffer.getSample(0, buffer.getNumSamples() - 1));
    }
    else if (wrotePrevious)
    {
      Counts::raise(counts.endLevel, lastSample);
      lastSample = 0.0f;
    }
    wrotePrevious = wrote && buffer.getNumSamples() > 0;
  }
};
} // namespace heldaudition
