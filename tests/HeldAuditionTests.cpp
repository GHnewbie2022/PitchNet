// The held note's audition in the plug-in (HeldAudition.h): what a renderer
// does with a block, the fade when the note is let go, and what is counted
// for the log. 2026-12-04, the user in Cubase: "有時正常 有時又會卡卡爆音".
#include "../Source/Plugin/HeldAudition.h"
#include "TestAssert.h"
#include <cmath>
#include <iostream>
#include <vector>

namespace
{
using heldaudition::Step;
using heldaudition::stepFor;

// 1. A renderer with no loop going has nothing to carry on; one with a loop
//    going plays on only while the audition is on, has audio and is its own.
//    Anything else is a fade, and a fade under way is finished whatever
//    happens meanwhile (a new press included).
void whatARendererDoesWithABlock()
{
  for (int bits = 0; bits < 8; ++bits)
  {
    const bool active = (bits & 1) != 0, hasTake = (bits & 2) != 0, mine = (bits & 4) != 0;
    CHECK(stepFor(false, false, active, hasTake, mine) == Step::NotSounding);
    CHECK(stepFor(false, true, active, hasTake, mine) == Step::Fade);
    CHECK(stepFor(true, true, active, hasTake, mine) == Step::Fade);
    CHECK(stepFor(true, false, active, hasTake, mine) ==
          (active && hasTake && mine ? Step::Play : Step::Fade));
  }
}

// One renderer in miniature: a loop of a steady 0.8, put out in blocks.
struct Renderer
{
  heldaudition::Release release;
  bool sounding = false;
  std::vector<float> out;

  void block(int size, bool active, bool hasTake, bool mine, double sampleRate = 48000.0)
  {
    juce::AudioBuffer<float> buffer(2, size);
    buffer.clear();
    switch (stepFor(sounding, release.fading(), active, hasTake, mine))
    {
      case Step::NotSounding:
        if (active && hasTake && mine)
        {
          for (int channel = 0; channel < 2; ++channel)
            juce::FloatVectorOperations::fill(buffer.getWritePointer(channel), 0.8f, size);
          sounding = true;
        }
        break;
      case Step::Play:
        for (int channel = 0; channel < 2; ++channel)
          juce::FloatVectorOperations::fill(buffer.getWritePointer(channel), 0.8f, size);
        break;
      case Step::Fade:
        if (!release.fading())
        {
          release.begin(sampleRate);
          sounding = false;
        }
        for (int channel = 0; channel < 2; ++channel)
          juce::FloatVectorOperations::fill(buffer.getWritePointer(channel), 0.8f, size);
        release.apply(buffer, 0, size);
        break;
    }
    for (int sample = 0; sample < size; ++sample)
    {
      CHECK(buffer.getSample(0, sample) == buffer.getSample(1, sample));
      out.push_back(buffer.getSample(0, sample));
    }
  }

  float largestStepFrom(size_t first) const
  {
    float largest = 0.0f;
    for (size_t i = std::max<size_t>(1, first); i < out.size(); ++i)
      largest = std::max(largest, std::abs(out[i] - out[i - 1]));
    return largest;
  }
};

// 2. Let go, the loop fades over 12 ms across the blocks, with no step in it,
//    and is silent after.
void theFadeOfANoteLetGo()
{
  Renderer renderer;
  renderer.block(256, true, true, true);
  renderer.block(256, true, true, true);
  const size_t letGo = renderer.out.size();
  for (int i = 0; i < 4; ++i)
    renderer.block(256, false, false, true);

  const int total = juce::roundToInt(0.012 * 48000.0); // 576 samples
  CHECK(total == 576);
  CHECK(renderer.out[letGo - 1] == 0.8f);
  CHECK(renderer.out[letGo] == 0.8f); // the fade starts from where the loop was
  // No step bigger than the fade's own slope, across the block edges too.
  CHECK(renderer.largestStepFrom(letGo) <= 0.8f / total + 1.0e-6f);
  // Half way it is half as loud; at its end and after, silence.
  CHECK(std::abs(renderer.out[letGo + total / 2] - 0.4f) < 0.002f);
  CHECK(renderer.out[letGo + total - 1] > 0.0f);
  for (size_t i = letGo + total; i < renderer.out.size(); ++i)
    CHECK(renderer.out[i] == 0.0f);
  CHECK(!renderer.release.fading() && !renderer.sounding);
}

// 3. Taken by another renderer, or left without audio: the same fade. And a
//    note pressed again inside the fade does not cut it short.
void theFadeInTheOtherCases()
{
  {
    Renderer renderer;
    renderer.block(256, true, true, true);
    const size_t taken = renderer.out.size();
    for (int i = 0; i < 4; ++i)
      renderer.block(256, true, true, false); // on, with audio, but another's
    CHECK(renderer.largestStepFrom(taken) <= 0.8f / 576 + 1.0e-6f);
    CHECK(renderer.out.back() == 0.0f);
  }
  {
    Renderer renderer;
    renderer.block(256, true, true, true);
    const size_t letGo = renderer.out.size();
    renderer.block(256, false, false, true);
    renderer.block(256, true, true, true); // pressed again 5 ms on
    renderer.block(256, true, true, true);
    renderer.block(256, true, true, true);
    // The fade ran to its end (576 samples) before the new one began.
    for (size_t i = letGo + 1; i < letGo + 576; ++i)
      CHECK(renderer.out[i] < renderer.out[i - 1] &&
            renderer.out[i - 1] - renderer.out[i] <= 0.8f / 576 + 1.0e-6f);
    CHECK(renderer.out[letGo + 575] > 0.0f);
    for (size_t i = letGo + 576; i < letGo + 768; ++i)
      CHECK(renderer.out[i] == 0.0f);
    // And the new one sounds from the block after the fade's last.
    CHECK(renderer.out.back() == 0.8f && renderer.sounding);
  }
  {
    // A renderer that never had the loop puts nothing out when it is let go.
    Renderer renderer;
    renderer.block(256, true, true, false);
    renderer.block(256, false, false, false);
    for (float value : renderer.out)
      CHECK(value == 0.0f);
    CHECK(!renderer.release.fading());
  }
}

// 4. The fade's length follows the sample rate, is never 0 samples, and one
//    block can hold all of it.
void theFadesLength()
{
  heldaudition::Release release;
  release.begin(44100.0);
  CHECK(release.total == 529 && release.fading());
  release.begin(96000.0);
  CHECK(release.total == 1152);
  release.begin(0.0);
  CHECK(release.total == 1 && release.fading());

  release.begin(48000.0);
  juce::AudioBuffer<float> buffer(1, 1024);
  juce::FloatVectorOperations::fill(buffer.getWritePointer(0), 1.0f, 1024);
  CHECK(!release.apply(buffer, 0, 1024));
  CHECK(buffer.getSample(0, 0) == 1.0f);
  CHECK(buffer.getSample(0, 575) > 0.0f && buffer.getSample(0, 576) == 0.0f);
  CHECK(buffer.getSample(0, 1023) == 0.0f);

  // Only the stretch asked for is touched.
  release.begin(48000.0);
  juce::FloatVectorOperations::fill(buffer.getWritePointer(0), 1.0f, 1024);
  CHECK(release.apply(buffer, 100, 200));
  CHECK(buffer.getSample(0, 99) == 1.0f && buffer.getSample(0, 300) == 1.0f);
  CHECK(buffer.getSample(0, 100) == 1.0f && buffer.getSample(0, 299) < 1.0f);
  release.clear();
  CHECK(!release.fading());
}

juce::AudioBuffer<float> blockOf(float first, float last)
{
  juce::AudioBuffer<float> buffer(1, 64);
  buffer.clear();
  buffer.setSample(0, 0, first);
  buffer.setSample(0, 63, last);
  return buffer;
}

// 5. What the log says of one audition: how loud it began after silence and
//    how loud its last sample was when it stopped (a click is one of them far
//    from 0), the loudest of several, and the counts start over once written.
void whatTheLogSays()
{
  heldaudition::Counts counts;
  heldaudition::EdgeMeter meter;
  const auto silent = blockOf(0.0f, 0.0f);

  meter.block(counts, silent, false);
  meter.block(counts, blockOf(0.01f, 0.3f), true);  // begins near 0
  meter.block(counts, blockOf(-0.6f, -0.02f), true); // the middle: not a start
  CHECK(std::abs(counts.startLevel.load() - 0.01f) < 1.0e-6f);
  CHECK(counts.endLevel.load() == 0.0f); // not over yet
  meter.block(counts, silent, false);
  CHECK(std::abs(counts.endLevel.load() - 0.02f) < 1.0e-6f);
  meter.block(counts, silent, false); // silence after silence: nothing new
  CHECK(std::abs(counts.endLevel.load() - 0.02f) < 1.0e-6f);

  // A second stretch that is cut where it stands: the loudest is kept.
  meter.block(counts, blockOf(0.5f, -0.7f), true);
  meter.block(counts, silent, false);
  CHECK(std::abs(counts.startLevel.load() - 0.5f) < 1.0e-6f);
  CHECK(std::abs(counts.endLevel.load() - 0.7f) < 1.0e-6f);
  // A quieter one after it does not lower them.
  meter.block(counts, blockOf(0.1f, 0.1f), true);
  meter.block(counts, silent, false);
  CHECK(std::abs(counts.startLevel.load() - 0.5f) < 1.0e-6f);
  CHECK(std::abs(counts.endLevel.load() - 0.7f) < 1.0e-6f);

  counts.takes = 3;
  counts.blocks = 40;
  counts.unassignedBlocks = 2;
  counts.fades = 1;
  counts.takenOver = 1;
  counts.stoodBack = 9;
  counts.lockedOut = 5;
  counts.afterRegion = 1;
  counts.hostPlaying = 7;
  counts.prepared = 1;
  const juce::String line = counts.takeLine();
  CHECK(line == "takes 3, blocks 40 (unassigned renderer 2), fades 1 (taken over 1), "
                "stood back 9, locked out 5, after a region preview 1, host playing 7, prepared 1, "
                "first sample 0.5000, last sample 0.7000");
  CHECK(counts.takeLine() == "takes 0, blocks 0 (unassigned renderer 0), fades 0 (taken over 0), "
                             "stood back 0, locked out 0, after a region preview 0, host playing 0, prepared 0, "
                             "first sample 0.0000, last sample 0.0000");
}

using heldaudition::Claim;
using heldaudition::claimFor;

// 6. Which renderer plays a preview: the one that has it keeps it; one with
//    regions assigned takes it when it is free or held by one without; one
//    with nothing assigned takes it only when it is free and no assigned
//    renderer is rendering.
void whichRendererPlaysAPreview()
{
  for (int bits = 0; bits < 16; ++bits)
  {
    const bool assigned = (bits & 1) != 0, free = (bits & 2) != 0;
    const bool holderAssigned = (bits & 4) != 0, rendering = (bits & 8) != 0;
    CHECK(claimFor(true, assigned, free, holderAssigned, rendering) == Claim::Mine);
    const Claim claim = claimFor(false, assigned, free, holderAssigned, rendering);
    if (assigned)
      CHECK(claim == (free || !holderAssigned ? Claim::Take : Claim::No));
    else
      CHECK(claim == (free && !rendering ? Claim::TakeIfFree : Claim::No));
  }

  // "Rendering": a block within the last half second, and only once one was
  // seen at all. The millisecond counter wraps; the difference does not.
  using heldaudition::assignedRendering;
  CHECK(!assignedRendering(false, 1000, 1000));
  CHECK(assignedRendering(true, 1000, 1000));
  CHECK(assignedRendering(true, 1500, 1000));
  CHECK(!assignedRendering(true, 1501, 1000));
  CHECK(assignedRendering(true, 100, 0xFFFFFFFFu - 100)); // 201 ms across the wrap
  CHECK(!assignedRendering(true, 400, 0xFFFFFFFFu - 100)); // 501 ms across it
}

// Two renderers and one preview, as a host with two editor renderers runs
// them: each asks for the preview with every block, then puts out its block.
struct Pair
{
  Renderer withRegions, withNothing;
  int holder = 0; // 0 nobody, 1 the one with regions, 2 the one with nothing
  bool holderAssigned = false;
  bool seen = false;
  juce::uint32 seenMs = 0, nowMs = 100000;
  int startsWithRegions = 0, startsWithNothing = 0;

  bool ask(int who, bool assigned)
  {
    switch (claimFor(holder == who, assigned, holder == 0, holderAssigned,
                     heldaudition::assignedRendering(seen, nowMs, seenMs)))
    {
      case Claim::Mine:
        return true;
      case Claim::Take:
      case Claim::TakeIfFree:
        holder = who;
        holderAssigned = assigned;
        return true;
      case Claim::No:
        break;
    }
    return false;
  }

  void press() { holder = 0; }

  // One block of each, the one with nothing first (the worse order: it gets
  // to ask while the preview is still free). `regionsRenders`: whether the
  // host runs the renderer with regions at all.
  void block(bool active, bool regionsRenders)
  {
    nowMs += 10;
    {
      const bool mine = active && (withNothing.sounding ? holder == 2 : ask(2, false));
      const bool was = withNothing.sounding;
      withNothing.block(256, active, active, mine);
      startsWithNothing += !was && withNothing.sounding;
    }
    if (regionsRenders)
    {
      seen = true;
      seenMs = nowMs;
      const bool mine = active && (withRegions.sounding ? holder == 1 : ask(1, true));
      const bool was = withRegions.sounding;
      withRegions.block(256, active, active, mine);
      startsWithRegions += !was && withRegions.sounding;
    }
  }
};

// 7. With a renderer that has regions rendering, the one with nothing never
//    sounds a press: every press begins once, in the one with regions. The
//    user, Cubase, 2026-12-04: the beginning loud for a moment, at times -
//    15 presses of 26 were begun by both.
void aPressBeginsOnce()
{
  Pair pair;
  for (int i = 0; i < 5; ++i)
    pair.block(false, true); // the host is running both, nothing pressed
  for (int press = 0; press < 10; ++press)
  {
    pair.press();
    for (int i = 0; i < 20; ++i)
      pair.block(true, true);
    for (int i = 0; i < 4 + press; ++i) // let go, for a shorter or longer while
      pair.block(false, true);
  }
  CHECK(pair.startsWithRegions == 10);
  CHECK(pair.startsWithNothing == 0);
  for (float value : pair.withNothing.out)
    CHECK(value == 0.0f);

  // No renderer with regions rendering (a host that previews before it
  // assigns anything): the one with nothing plays it.
  Pair alone;
  alone.press();
  for (int i = 0; i < 20; ++i)
    alone.block(true, false);
  CHECK(alone.startsWithNothing == 1 && alone.withNothing.sounding);

  // One with regions that stopped rendering more than half a second ago does
  // not keep the other from it.
  Pair stopped;
  for (int i = 0; i < 5; ++i)
    stopped.block(false, true);
  for (int i = 0; i < 51; ++i) // 510 ms with only the other running
    stopped.block(false, false);
  stopped.press();
  stopped.block(true, false);
  CHECK(stopped.startsWithNothing == 1);
  // ...and when it renders again it takes the preview over; the other fades.
  for (int i = 0; i < 6; ++i)
    stopped.block(true, true);
  CHECK(stopped.startsWithRegions == 1 && stopped.withRegions.sounding);
  CHECK(!stopped.withNothing.sounding && stopped.withNothing.out.back() == 0.0f);
}
} // namespace

int main()
{
  whatARendererDoesWithABlock();
  theFadeOfANoteLetGo();
  theFadeInTheOtherCases();
  theFadesLength();
  whatTheLogSays();
  whichRendererPlaysAPreview();
  aPressBeginsOnce();
  std::printf("HeldAuditionTests passed\n");
  return 0;
}
