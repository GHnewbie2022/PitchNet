#pragma once

#include "../JuceHeader.h"

#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

namespace sourceaudio
{
/**
 * The edited ranges the last build converted to the recording's rate
 * (SourceAudio.h, B), kept so the next build converts again only the ranges
 * whose 44.1 kHz audio changed. Every build converted every edited range of
 * the whole song: in the simulated project, 2026-12-07, 194 s of its 249 s,
 * 165 ms on the message thread after each drag, the bar standing at 90%
 * meanwhile. A range is taken from here only when it is converted from the
 * same audio (a hash of every sample and how many there were), padded to the
 * same length, to the same rate; the conversion is deterministic and depends
 * on nothing else (where it goes is the caller's), so it is, bit for bit, the
 * range converted again. Holds the ranges of the last build only. Shared by
 * copies of the AudioData; any thread.
 */
struct ConvertedPieces
{
  struct Entry
  {
    int length = 0, rate = 0; // 44.1 kHz samples converted, zeros past the audio
    std::uint64_t input = 0;  // hashOf the audio
    std::shared_ptr<const juce::AudioBuffer<float>> converted;
  };

  std::shared_ptr<const juce::AudioBuffer<float>> find(int length, int rate, std::uint64_t input)
  {
    const std::lock_guard<std::mutex> hold(lock);
    for (const auto &entry : entries)
      if (entry.input == input && entry.length == length && entry.rate == rate)
        return entry.converted;
    return nullptr;
  }
  /** What the build that ends now used, in place of what there was. */
  void keep(std::vector<Entry> used, int reusedNow, int convertedNow)
  {
    const std::lock_guard<std::mutex> hold(lock);
    entries = std::move(used);
    reused = reusedNow;
    converted = convertedNow;
  }
  /** The last build: ranges taken from here, and converted. */
  int lastReused()
  {
    const std::lock_guard<std::mutex> hold(lock);
    return reused;
  }
  int lastConverted()
  {
    const std::lock_guard<std::mutex> hold(lock);
    return converted;
  }

  /** FNV-1a over the samples' bits, and how many there were. */
  static std::uint64_t hashOf(const float *samples, int count)
  {
    std::uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < count; ++i)
    {
      std::uint32_t bits = 0;
      std::memcpy(&bits, samples + i, sizeof(bits));
      h = (h ^ bits) * 1099511628211ull;
    }
    return (h ^ static_cast<std::uint64_t>(count)) * 1099511628211ull;
  }

private:
  std::mutex lock;
  std::vector<Entry> entries;
  int reused = 0;
  int converted = 0;
};
} // namespace sourceaudio
