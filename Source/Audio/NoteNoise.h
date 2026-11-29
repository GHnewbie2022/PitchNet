#pragma once

#include <atomic>
#include <cstdint>
#include <random>
#include <vector>

/**
 * The noise GAME's segmenter draws at each of its steps (OnnxGraphEdit.h
 * makes it an input). Fixed (the user, 2026-11-29): the same
 * recording is split into the same notes every time - drawn from the
 * chunk's place in the recording and the step, so neither the order chunks
 * run in nor how many run at once changes it. Fixed by default, in the
 * standalone and the plug-in alike (the user, 2026-11-29: the plug-in too).
 * Not fixed: drawn anew each time, as the model drew it itself. Either way
 * uniform in [0, 1), as the model's own RandomUniformLike.
 */
namespace notenoise
{
inline std::atomic<bool> fixed{true};

/** `noise` filled for the chunk starting at `chunkStart` (model samples),
 *  segmenter step `step`. */
inline void fill(std::vector<float> &noise, int64_t chunkStart, int step, bool fixedNoise)
{
  std::mt19937 generator;
  if (fixedNoise)
  {
    std::seed_seq seed{static_cast<uint32_t>(chunkStart & 0xffffffff), static_cast<uint32_t>(chunkStart >> 32),
                       static_cast<uint32_t>(step), 0x47414d45u};
    generator.seed(seed);
  }
  else
  {
    std::random_device device;
    std::seed_seq seed{device(), device(), device(), device()};
    generator.seed(seed);
  }
  // 24 bits to a float in [0, 1): the same on every platform (the
  // standard's distributions are not).
  for (auto &value : noise)
    value = static_cast<float>(generator() >> 8) * (1.0f / 16777216.0f);
}
} // namespace notenoise
