// The shape of what an audition puts out (AuditionShape.h), shared by the
// standalone's engine, the ARA editor renderer and the plain plug-in.
// 2026-12-04, the user in Cubase: the headphone audition began and ended
// with a hard cut; a held piano key was louder and quieter in turns.
#include "../Source/Audio/AuditionShape.h"
#include "../Source/Plugin/HeldAudition.h"
#include "TestAssert.h"
#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;

// A loop as the three of them read it: over the last `overlap` samples the
// tail gives way to the head, then on from after the head's part of it.
std::vector<float> playLoop(const juce::AudioBuffer<float> &source, int overlap, int count)
{
  std::vector<float> out;
  const int length = source.getNumSamples();
  const int join = std::min(std::max(1, overlap), std::max(1, length / 2));
  const int joinStart = length - join;
  int position = 0;
  for (int i = 0; i < count; ++i)
  {
    float value = source.getSample(0, position);
    if (position >= joinStart)
    {
      const float t = static_cast<float>(position - joinStart) / static_cast<float>(join);
      value = value * auditionshape::joinTail(t) +
              source.getSample(0, position - joinStart) * auditionshape::joinHead(t);
    }
    out.push_back(value);
    if (++position >= length)
      position -= length - join;
  }
  return out;
}

// 1. A held piano key: the tone, looped, is one steady sine for as long as
//    it is held - no swell, no dip, no step at any join.
void aHeldToneStaysSteady()
{
  for (const double rate : {44100.0, 48000.0, 96000.0})
    for (const int midi : {36, 57, 61, 69, 84, 108})
    {
      const double frequency = 440.0 * std::pow(2.0, (midi - 69) / 12.0);
      const int overlap = 8192;
      const auto tone = auditionshape::makeLoopTone(frequency, rate, 1.0, overlap, 0.18f, 256);
      const int repeat = tone.getNumSamples() - overlap;
      CHECK(repeat >= overlap);                         // the loops take the overlap whole
      CHECK(std::abs(repeat - rate) <= rate / frequency); // about a second
      // The pitch is the key's, to a hundredth of a cent or so.
      const double periods = std::round(frequency * repeat / rate);
      const double sounding = periods * rate / repeat;
      CHECK(std::abs(1200.0 * std::log2(sounding / frequency)) < 0.05);

      const int count = repeat * 4 + 1000; // 4 joins
      const auto out = playLoop(tone, overlap, count);
      float worst = 0.0f, largestStep = 0.0f;
      for (int i = 256; i < count; ++i)
      {
        const double wanted = 0.18 * std::sin(2.0 * kPi * periods * (i % repeat) / repeat);
        worst = std::max(worst, std::abs(out[static_cast<size_t>(i)] - static_cast<float>(wanted)));
        if (i > 256) // (the step into sample 256 is the fade-in's last)
          largestStep = std::max(largestStep, std::abs(out[static_cast<size_t>(i)] -
                                                       out[static_cast<size_t>(i - 1)]));
      }
      // All that differs is the fade-in's trace in the head as it comes in:
      // at most fadeIn / (4 x overlap) of the tone, 0.8 % (0.07 dB), for 5 ms.
      CHECK(worst <= 0.18f * 256.0f / (4.0f * 8192.0f) + 1.0e-4f);
      // No step larger than the sine's own steepest.
      CHECK(largestStep <= static_cast<float>(0.18 * 2.0 * kPi * sounding / rate) * 1.01f + 1.0e-4f);
      // It starts from silence, softly.
      CHECK(out[0] == 0.0f && std::abs(out[1]) < 0.001f);
    }

  // An overlap longer than the stretch asked for: the stretch grows to it.
  const auto shortTone = auditionshape::makeLoopTone(440.0, 48000.0, 0.01, 8192, 0.18f, 0);
  CHECK(shortTone.getNumSamples() - 8192 >= 8192);
  // The gains of a join add up to 1 all the way, and begin with the tail alone.
  for (int i = 0; i <= 100; ++i)
  {
    const float t = static_cast<float>(i) / 100.0f;
    CHECK(std::abs(auditionshape::joinTail(t) + auditionshape::joinHead(t) - 1.0f) < 1.0e-6f);
  }
  CHECK(auditionshape::joinTail(0.0f) == 1.0f && auditionshape::joinHead(0.0f) == 0.0f);
}

// 2. A stretch played once is faded in and out over 8 ms (a quarter of it
//    when it is shorter than 32 ms), a smooth step, and untouched between.
void aStretchPlayedOnceIsFaded()
{
  using auditionshape::onceWeight;
  CHECK(auditionshape::kOnceFadeSeconds == 0.008);
  const double rate = 48000.0, length = 24000.0; // fade: 384 samples
  CHECK(auditionshape::onceFadeSamples(length, rate) == 384.0);
  CHECK(onceWeight(0.0, length, rate) == 0.0f);
  CHECK(std::abs(onceWeight(192.0, length, rate) - 0.5f) < 1.0e-6f);
  CHECK(onceWeight(96.0, length, rate) < 0.25f); // smooth, not a straight line
  CHECK(onceWeight(384.0, length, rate) == 1.0f);
  CHECK(onceWeight(12000.0, length, rate) == 1.0f);
  CHECK(onceWeight(length - 192.0, length, rate) == onceWeight(192.0, length, rate));
  CHECK(onceWeight(length, length, rate) == 0.0f);
  CHECK(auditionshape::onceFadeSamples(400.0, rate) == 100.0); // a short one: a quarter
  CHECK(auditionshape::onceFadeSamples(2.0, rate) == 1.0);

  // The formula the standalone's engine had of its own, sample for sample.
  for (int i = 0; i < 24000; i += 7)
  {
    const double at = i + 0.5;
    const double fade = std::max(1.0, std::min(0.008 * rate, length / 4.0));
    const double edge = std::min(at, length - at);
    const float t = static_cast<float>(juce::jlimit(0.0, 1.0, edge / fade));
    const float old = edge >= fade ? 1.0f : t * t * (3.0f - 2.0f * t);
    CHECK(onceWeight(at, length, rate) == old);
  }

  for (const int samples : {24000, 400, 5, 1})
  {
    juce::AudioBuffer<float> buffer(2, samples);
    for (int channel = 0; channel < 2; ++channel)
      juce::FloatVectorOperations::fill(buffer.getWritePointer(channel), 0.5f, samples);
    auditionshape::fadeOnce(buffer, rate);
    for (int i = 0; i < samples; ++i)
    {
      const float wanted = 0.5f * onceWeight(i + 0.5, samples, rate);
      CHECK(std::abs(buffer.getSample(0, i) - wanted) < 1.0e-7f);
      CHECK(buffer.getSample(1, i) == buffer.getSample(0, i));
    }
    // It begins and ends next to nothing, with no step in it larger than
    // the fade's own steepest (1.5 / fade a sample).
    const double fade = auditionshape::onceFadeSamples(samples, rate);
    CHECK(buffer.getSample(0, 0) < 0.5f * 0.75f);
    CHECK(buffer.getSample(0, samples - 1) == buffer.getSample(0, 0));
    for (int i = 1; i < samples; ++i)
      CHECK(std::abs(buffer.getSample(0, i) - buffer.getSample(0, i - 1)) <=
            0.5f * static_cast<float>(1.5 / fade) + 1.0e-6f);
    if (samples == 24000)
    {
      CHECK(buffer.getSample(0, 0) < 0.0001f);
      CHECK(buffer.getSample(0, 383) < 0.5f && buffer.getSample(0, 384) == 0.5f);
      CHECK(buffer.getSample(0, 23615) == 0.5f && buffer.getSample(0, 23616) < 0.5f);
    }
  }
}

// 3. The window stops a stretch played once when its length has passed and
//    the backend has played it out - or a second later, if it never says so.
void whenTheWindowStopsIt()
{
  using auditionshape::onceOver;
  CHECK(!onceOver(0.49, 0.5, false) && !onceOver(0.49, 0.5, true));
  CHECK(onceOver(0.5, 0.5, false));
  CHECK(!onceOver(0.5, 0.5, true));  // still sounding: its end is not cut off
  CHECK(!onceOver(1.49, 0.5, true));
  CHECK(onceOver(1.5, 0.5, true));   // a backend that never plays it out
  CHECK(onceOver(9.0, 0.5, false));
}

// 4. What the log says of the previews played once.
void whatTheLogSays()
{
  heldaudition::OnceCounts counts;
  CHECK(!counts.any());
  counts.begun = 5;
  counts.silent = 1;
  counts.playedOut = 3;
  counts.cut = 2;
  heldaudition::OnceCounts::raise(counts.cutLeftMs, 40);
  heldaudition::OnceCounts::raise(counts.cutLeftMs, 12); // the most is kept
  counts.cutPlaying = 1;
  counts.cutHeld = 1;
  counts.hostBlocks = 6;
  CHECK(counts.any());
  CHECK(counts.takeLine() == "begun 5, silent 1, played out 3, cut short 2 (at most 40 ms left; "
                             "1 as the host played, 1 by a held note), host playing 6");
  CHECK(!counts.any());
  CHECK(counts.takeLine() == "begun 0, silent 0, played out 0, cut short 0 (at most 0 ms left; "
                             "0 as the host played, 0 by a held note), host playing 0");
}

// 5. The host's playback takes a stretch played once over (2026-12-04, the
// user in Cubase: the space bar did not end the headphone audition).
void theHostsPlaybackTakesItOver()
{
  using auditionshape::hostTookOver;
  using auditionshape::kHostPlayGraceSeconds;

  // Stopped: never. Playing, for long enough: yes - unless the stretch began
  // while the host played already (the headphones during playback).
  CHECK(!hostTookOver(false, false, 10.0));
  CHECK(!hostTookOver(true, false, 0.0));
  CHECK(!hostTookOver(true, false, kHostPlayGraceSeconds * 0.9));
  CHECK(hostTookOver(true, false, kHostPlayGraceSeconds));
  CHECK(hostTookOver(true, false, 3.0));
  CHECK(!hostTookOver(true, true, 3.0));
  // Short: what is heard of both together. Not nothing: a host that says
  // "playing" for a block or two while it is stopped must not end it.
  CHECK(kHostPlayGraceSeconds >= 0.02 && kHostPlayGraceSeconds <= 0.1);

  // Block by block, as the renderer follows it: 512 samples at 48 kHz.
  const double rate = 48000.0;
  const int block = 512;
  const auto blocks = [&](auditionshape::HostTakeover &host, bool playing, int count) {
    int own = 0; // the blocks the stretch still wrote
    for (int i = 0; i < count; ++i)
      if (!host.block(playing, block, rate))
        ++own;
    return own;
  };

  // The host stopped, the stretch sounds; then the host plays: the stretch
  // goes on for the grace (50 ms: 5 blocks of 10.7 ms) and no further.
  {
    auditionshape::HostTakeover host;
    host.begin(false);
    CHECK(blocks(host, false, 100) == 100);
    CHECK(!host.over);
    const int own = blocks(host, true, 100);
    CHECK(own == 5);
    CHECK(own * block / rate >= kHostPlayGraceSeconds);
    CHECK((own - 1) * block / rate < kHostPlayGraceSeconds);
    CHECK(host.over);
    // The host stops: its blocks are the preview's again (silence: it was
    // cut); plays once more: the host's at once - the stretch stays over.
    CHECK(blocks(host, false, 3) == 3);
    CHECK(blocks(host, true, 3) == 0);
    // A new stretch begins: over no more.
    host.begin(false);
    CHECK(!host.over);
    CHECK(blocks(host, false, 3) == 3);
  }

  // "Playing" for a block or two while stopped, again and again: never
  // enough in one go, and the goes do not add up.
  {
    auditionshape::HostTakeover host;
    host.begin(false);
    for (int i = 0; i < 50; ++i)
    {
      CHECK(blocks(host, true, 2) == 2);
      CHECK(blocks(host, false, 1) == 1);
    }
    CHECK(!host.over);
  }

  // Begun while the host played: it stays, however long the host plays.
  {
    auditionshape::HostTakeover host;
    host.begin(true);
    CHECK(blocks(host, true, 1000) == 1000);
    CHECK(!host.over);
    // The host stops and plays again: now it gives way.
    CHECK(blocks(host, false, 1) == 1);
    CHECK(blocks(host, true, 100) == 5);
    CHECK(host.over);
  }

  // One large block (a host that renders ahead): over from the next.
  {
    auditionshape::HostTakeover host;
    host.begin(false);
    CHECK(!host.block(true, 8192, rate));
    CHECK(host.block(true, 8192, rate));
  }
}
} // namespace

// 6. The host's position tells a transport that runs from one that only
//    says so (2026-12-04, Cubase, the cursor at the project's start).
void aHostThatMovedHasBegunToPlay()
{
  using auditionshape::HostTakeover;
  using auditionshape::kNoHostPosition;
  const double rate = 48000.0;
  const int block = 2048; // as Cubase gave them

  // The blocks of preview_trace_20261204_072234: stopped at 0; playing from
  // -2560. The first playing block is the host's already.
  {
    HostTakeover host;
    host.begin(false);
    for (int i = 0; i < 8; ++i)
      CHECK(!host.block(false, block, rate, 0));
    CHECK(host.block(true, block, rate, -2560));
    CHECK(host.over);
    CHECK(host.block(true, block, rate, -512));
    CHECK(host.block(true, block, rate, 1536));
  }
  // From the middle of the song (072313): stopped at 357915, playing from 353977.
  {
    HostTakeover host;
    host.begin(false);
    CHECK(!host.block(false, block, rate, 357915));
    CHECK(host.block(true, block, rate, 353977));
  }
  // "Playing" where it stood: the grace, as before (2 blocks of 42.7 ms
  // are under way when 50 ms have passed).
  {
    HostTakeover host;
    host.begin(false);
    CHECK(!host.block(false, block, rate, 1000));
    CHECK(!host.block(true, block, rate, 1000));
    CHECK(!host.block(true, block, rate, 1000));
    CHECK(host.block(true, block, rate, 1000));
  }
  // ... and for a block, then stopped again: it goes on.
  {
    HostTakeover host;
    host.begin(false);
    for (int i = 0; i < 20; ++i)
    {
      CHECK(!host.block(false, block, rate, 1000));
      CHECK(!host.block(true, block, rate, 1000));
    }
    CHECK(!host.over);
  }
  // A host that begins exactly where it stood: its second block has moved.
  {
    HostTakeover host;
    host.begin(false);
    CHECK(!host.block(false, 512, rate, 1000));
    CHECK(!host.block(true, 512, rate, 1000));
    CHECK(host.block(true, 512, rate, 1512));
  }
  // The cursor moved while the host is stopped: nothing. It is where the
  // host stood last that counts.
  {
    HostTakeover host;
    host.begin(false);
    CHECK(!host.block(false, block, rate, 0));
    CHECK(!host.block(false, block, rate, 96000));
    CHECK(!host.over);
    CHECK(!host.block(true, block, rate, 96000));
    CHECK(host.block(true, block, rate, 98048));
  }
  // No position from the host, when stopped or when playing: the grace.
  {
    HostTakeover host;
    host.begin(false);
    CHECK(!host.block(false, block, rate));
    CHECK(!host.block(true, block, rate, 5000));
    HostTakeover other;
    other.begin(false);
    CHECK(!other.block(false, block, rate, 5000));
    CHECK(!other.block(true, block, rate));
    CHECK(!other.block(true, block, rate, kNoHostPosition));
    CHECK(other.block(true, block, rate));
  }
  // A new stretch does not go by where the host stood before it.
  {
    HostTakeover host;
    host.begin(false);
    CHECK(!host.block(false, block, rate, 0));
    host.begin(false);
    CHECK(!host.block(true, block, rate, 4096));
  }
  // Begun while the host plays: stays, wherever the host is.
  {
    HostTakeover host;
    host.begin(true);
    CHECK(!host.block(true, block, rate, 0));
    CHECK(!host.block(true, block, rate, 2048));
    CHECK(!host.over);
  }
}

// 7. What a host plays through the plug-in begins and ends as what the
//    standalone plays does (2026-12-04: Cubase starts and stops with a cut).
void whatAHostPlaysBeginsAndEnds()
{
  using auditionshape::HostEdges;
  using auditionshape::startWeight;
  using auditionshape::stopWeight;
  const double rate = 48000.0;
  const int in = juce::roundToInt(auditionshape::kStartFadeSeconds * rate);
  const int out = juce::roundToInt(auditionshape::kStopFadeSeconds * rate);
  CHECK(in == 384 && out == 576);

  // The track: a steady tone, as a renderer would put it into a block.
  const auto tone = [&](juce::int64 at) {
    return 0.5f * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 *
                                              static_cast<double>(at) / rate));
  };
  const auto render = [&](juce::int64 position, int samples) {
    juce::AudioBuffer<float> block(2, samples);
    for (int i = 0; i < samples; ++i)
    {
      block.setSample(0, i, tone(position + i));
      block.setSample(1, i, -tone(position + i));
    }
    return block;
  };
  const float slope = 0.5f * static_cast<float>(2.0 * juce::MathConstants<double>::pi * 220.0 / rate);

  for (const int size : {2048, 256, 64})
  {
    const double blockMs = 1000.0 * size / rate;
    HostEdges edges;
    const juce::int64 from = 24055; // the tone is loud there
    CHECK(std::abs(tone(from)) > 0.4f);
    std::vector<float> heard;
    double now = 1000.0;
    juce::int64 position = from;
    // The host plays: the first samples are faded in, the rest as rendered.
    const int blocks = 4096 / size + 1;
    for (int b = 0; b < blocks; ++b, position += size, now += blockMs)
    {
      auto block = render(position, size);
      edges.played(block, position, rate, now);
      for (int i = 0; i < size; ++i)
      {
        const int done = static_cast<int>(position - from) + i;
        CHECK(std::abs(block.getSample(0, i) - tone(position + i) * startWeight(done, in)) < 1.0e-6f);
        CHECK(block.getSample(1, i) == -block.getSample(0, i));
        heard.push_back(block.getSample(0, i));
      }
    }
    CHECK(std::abs(heard[0]) < 0.001f);
    CHECK(edges.next == position);
    // The host stops: the block that would have come, faded out.
    CHECK(edges.stopped(size, rate, now));
    auto tail = render(edges.next, size);
    edges.fadeOut(tail, rate);
    const int length = std::min(size, out);
    for (int i = 0; i < size; ++i)
    {
      const float expected = i < length ? tone(position + i) * stopWeight(i, length) : 0.0f;
      CHECK(std::abs(tail.getSample(0, i) - expected) < 1.0e-6f);
      CHECK(tail.getSample(1, i) == -tail.getSample(0, i));
      heard.push_back(tail.getSample(0, i));
    }
    CHECK(std::abs(tail.getSample(0, size - 1)) < 0.01f);
    // No step anywhere in what was heard, beyond what a short fade makes.
    float jump = 0.0f;
    for (size_t i = 1; i < heard.size(); ++i)
      jump = std::max(jump, std::abs(heard[i] - heard[i - 1]));
    CHECK(jump < slope * (size == 64 ? 4.0f : 1.6f));
    // Stopped blocks go on: no second tail.
    now += blockMs;
    CHECK(!edges.stopped(size, rate, now));
    // Played again: faded in anew.
    now += blockMs;
    auto again = render(from, size);
    edges.played(again, from, rate, now);
    CHECK(std::abs(again.getSample(0, 0)) < 0.001f);
  }

  // Stopped while still fading in: out from the level it had got to.
  {
    HostEdges edges;
    auto block = render(24055, 128);
    edges.played(block, 24055, rate, 0.0);
    CHECK(edges.stopped(128, rate, 2.7));
    auto tail = render(edges.next, 128);
    edges.fadeOut(tail, rate);
    const float level = startWeight(128, in);
    CHECK(level > 0.2f && level < 0.4f);
    for (int i = 0; i < 128; ++i)
      CHECK(std::abs(tail.getSample(0, i) - tone(24055 + 128 + i) * level * stopWeight(i, 128)) < 1.0e-6f);
    CHECK(std::abs(tail.getSample(0, 0) - block.getSample(0, 127)) < slope * 4.0f);
  }

  // A stopped block that comes long after the last one played is not its
  // continuation (the host called nothing between): no tail out of nowhere.
  {
    HostEdges edges;
    auto block = render(0, 2048);
    edges.played(block, 0, rate, 0.0);
    CHECK(!edges.stopped(2048, rate, 500.0));
    // ... and the one right after (one block of 42.7 ms on) is.
    edges.played(block, 0, rate, 1000.0);
    CHECK(edges.stopped(2048, rate, 1043.0));
    edges.played(block, 0, rate, 2000.0);
    CHECK(!edges.stopped(2048, rate, 2086.0)); // two blocks on: one was missed
  }

  // Playing blocks with a gap between them (a host that calls nothing while
  // it is stopped): the one after the gap begins.
  {
    HostEdges edges;
    auto first = render(24055, 2048);
    edges.played(first, 24055, rate, 0.0);
    auto second = render(24055 + 2048, 2048);
    edges.played(second, 24055 + 2048, rate, 42.7);
    CHECK(second.getSample(0, 0) == tone(24055 + 2048)); // carried on: as rendered
    auto later = render(24055, 2048);
    edges.played(later, 24055, rate, 3000.0);
    CHECK(std::abs(later.getSample(0, 0)) < 0.001f);
  }

  // reset(): nothing carries over (an export, a renderer prepared again).
  {
    HostEdges edges;
    auto block = render(24055, 2048);
    edges.played(block, 24055, rate, 0.0);
    edges.reset();
    CHECK(!edges.stopped(2048, rate, 42.7));
    auto next = render(24055 + 2048, 2048);
    edges.played(next, 24055 + 2048, rate, 42.7);
    CHECK(std::abs(next.getSample(0, 0)) < 0.001f);
  }
}

int main()
{
  aHeldToneStaysSteady();
  aStretchPlayedOnceIsFaded();
  whenTheWindowStopsIt();
  whatTheLogSays();
  theHostsPlaybackTakesItOver();
  aHostThatMovedHasBegunToPlay();
  whatAHostPlaysBeginsAndEnds();
  std::printf("AuditionShapeTests passed\n");
  return 0;
}
