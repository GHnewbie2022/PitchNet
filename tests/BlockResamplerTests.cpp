// A long buffer converted block by block, unchanged blocks taken from the
// last time (BlockResampler.h).
#include "TestAssert.h"

#include "../Source/Utils/AudioResampler.h"
#include "../Source/Utils/BlockResampler.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace
{
constexpr double kPi = 3.14159265358979323846;

// A voice-like tone gliding in pitch, with noise, `seconds` long.
juce::AudioBuffer<float> song(int rate, double seconds, int channels = 2, unsigned seed = 7)
{
  const int n = static_cast<int>(seconds * rate);
  juce::AudioBuffer<float> b(channels, n);
  unsigned state = seed;
  for (int c = 0; c < channels; ++c)
  {
    double phase = 0.0;
    for (int i = 0; i < n; ++i)
    {
      const double f0 = 180.0 + 120.0 * std::sin(2 * kPi * 0.3 * i / rate + c);
      phase += 2 * kPi * f0 / rate;
      double v = 0.0;
      for (int k = 1; k <= 30; ++k)
        if (k * f0 < rate / 2.0)
          v += std::sin(k * phase) / k;
      state = state * 1664525u + 1013904223u;
      const double noise = (static_cast<int>(state >> 9) % 2001 - 1000) * 1.0e-5;
      b.setSample(c, i, static_cast<float>(0.25 * v + noise));
    }
  }
  return b;
}

bool same(const juce::AudioBuffer<float> &a, const juce::AudioBuffer<float> &b)
{
  if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples())
    return false;
  for (int c = 0; c < a.getNumChannels(); ++c)
    if (std::memcmp(a.getReadPointer(c), b.getReadPointer(c),
                    static_cast<size_t>(a.getNumSamples()) * sizeof(float)) != 0)
      return false;
  return true;
}

// Within float rounding of a conversion of the whole, at the usual rates.
void matchesTheWholeConversion()
{
  for (const auto &[from, to] : {std::pair{48000, 44100}, {44100, 48000}, {44100, 96000}, {96000, 44100}})
  {
    const auto input = song(from, 7.3);
    const auto whole = AudioResampler::resample(input, from, to);
    BlockResampler blocks;
    const auto out = blocks.convert(input, from, to);
    CHECK(out.getNumSamples() == whole.getNumSamples());
    // The first samples of a conversion of the whole are r8brain's stream
    // starting (two samples off by up to -51 dBFS at 48 -> 44.1 kHz); a
    // block reads zeros before the start, as the song is silent there.
    constexpr int kStart = 16;
    double err = 0.0, sig = 0.0, worst = 0.0;
    for (int c = 0; c < out.getNumChannels(); ++c)
      for (int i = kStart; i < out.getNumSamples(); ++i)
      {
        const double d = out.getSample(c, i) - whole.getSample(c, i);
        err += d * d;
        sig += static_cast<double>(whole.getSample(c, i)) * whole.getSample(c, i);
        worst = std::max(worst, std::abs(d));
      }
    const double db = 10.0 * std::log10(err / sig + 1e-30);
    std::printf("  %d -> %d: %d blocks, difference %.1f dB, largest %.1f dBFS\n", from, to,
                blocks.lastConverted(), db, 20.0 * std::log10(worst + 1e-30));
    CHECK(db < -200.0);
    CHECK(worst < 1.0e-7);
  }
}

// An edit in the middle: only the blocks that read it are converted again,
// and the result is bit for bit a conversion from nothing.
void unchangedBlocksAreTakenAsTheyWere()
{
  const int from = 48000, to = 44100;
  auto input = song(from, 12.0);
  BlockResampler blocks;
  blocks.convert(input, from, to);
  const int all = blocks.lastConverted();
  for (int i = 5 * from; i < 5 * from + from / 10; ++i)
    for (int c = 0; c < 2; ++c)
      input.setSample(c, i, input.getSample(c, i) * 0.5f);
  const auto again = blocks.convert(input, from, to);
  std::printf("  edit of 0.1 s: %d of %d blocks converted again, %d taken\n",
              blocks.lastConverted(), all, blocks.lastReused());
  CHECK(blocks.lastConverted() >= 1 && blocks.lastConverted() <= 3);
  CHECK(blocks.lastReused() == all - blocks.lastConverted());
  BlockResampler fresh;
  CHECK(same(again, fresh.convert(input, from, to)));
}

// The input grows or shrinks (a stretch edit changes the length): the blocks
// that read where it ends are converted again, the rest taken; the result is
// a conversion from nothing.
void aLengthChangeConvertsTheEnd()
{
  const int from = 48000, to = 44100;
  const auto longer = song(from, 10.0);
  juce::AudioBuffer<float> shorter(2, static_cast<int>(8.6 * from));
  for (int c = 0; c < 2; ++c)
    shorter.copyFrom(c, 0, longer, c, 0, shorter.getNumSamples());
  const juce::AudioBuffer<float> *pairs[] = {&longer, &shorter};
  for (const auto *pair : pairs)
  {
    BlockResampler blocks;
    blocks.convert(*pair, from, to);
    const auto &next = pair == &longer ? shorter : longer;
    const auto out = blocks.convert(next, from, to);
    std::printf("  length %.1f s -> %.1f s: %d converted, %d taken\n",
                pair->getNumSamples() / double(from), next.getNumSamples() / double(from),
                blocks.lastConverted(), blocks.lastReused());
    CHECK(blocks.lastReused() >= 7);
    BlockResampler fresh;
    CHECK(same(out, fresh.convert(next, from, to)));
  }
}

// Another rate: everything converted again.
void aRateChangeConvertsAll()
{
  const auto input = song(48000, 4.0);
  BlockResampler blocks;
  blocks.convert(input, 48000, 44100);
  blocks.convert(input, 48000, 96000);
  CHECK(blocks.lastReused() == 0);
}
// How long a 4-minute stereo song takes, whole and after an edit (printed;
// the App logs the same per edit).
void timeASong()
{
  const int from = 48000, to = 44100;
  juce::AudioBuffer<float> input(2, 240 * from);
  unsigned state = 3;
  for (int c = 0; c < 2; ++c)
    for (int i = 0; i < input.getNumSamples(); ++i)
    {
      state = state * 1664525u + 1013904223u;
      input.setSample(c, i, (static_cast<int>(state >> 9) % 2001 - 1000) * 1.0e-4f);
    }
  BlockResampler blocks;
  auto t = juce::Time::getMillisecondCounterHiRes();
  blocks.convert(input, from, to);
  const double first = juce::Time::getMillisecondCounterHiRes() - t;
  t = juce::Time::getMillisecondCounterHiRes();
  AudioResampler::resample(input, from, to);
  const double whole = juce::Time::getMillisecondCounterHiRes() - t;
  for (int i = 100 * from; i < 102 * from; ++i)
    input.setSample(0, i, 0.0f);
  t = juce::Time::getMillisecondCounterHiRes();
  blocks.convert(input, from, to);
  const double edit = juce::Time::getMillisecondCounterHiRes() - t;
  std::printf("  4 min stereo 48 -> 44.1 kHz: whole %.0f ms; blocks %.0f ms; after a 2 s edit %.0f ms (%d converted)\n",
              whole, first, edit, blocks.lastConverted());
}
} // namespace

int main()
{
  timeASong();
  matchesTheWholeConversion();
  unchangedBlocksAreTakenAsTheyWere();
  aLengthChangeConvertsTheEnd();
  aRateChangeConvertsAll();
  std::printf("BlockResamplerTests passed\n");
  return 0;
}
