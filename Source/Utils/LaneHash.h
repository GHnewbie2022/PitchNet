#pragma once

#include <cstdint>
#include <cstring>

/**
 * A hash of a run of samples' bits, to tell whether audio is the same as
 * before: eight FNV-1a lanes, each over every eighth sample, folded into one
 * with the count. The lanes do not wait on each other, so they run side by
 * side: one lane over a 4 minute recording took 12 ms, and over the edited
 * ranges of a song 9 ms, after every drag (the user chose to make these
 * cheaper, 2026-12-07 and 2026-12-08). Only ever compared with itself.
 */
namespace lanehash
{
inline std::uint64_t of(const float *samples, int count)
{
  constexpr std::uint64_t kBasis = 1469598103934665603ull, kPrime = 1099511628211ull;
  constexpr int kLanes = 8;
  std::uint64_t lanes[kLanes];
  for (int l = 0; l < kLanes; ++l)
    lanes[l] = kBasis ^ static_cast<std::uint64_t>(l);
  int i = 0;
  for (; i + kLanes <= count; i += kLanes)
    for (int l = 0; l < kLanes; ++l)
    {
      std::uint32_t bits;
      std::memcpy(&bits, samples + i + l, sizeof bits);
      lanes[l] = (lanes[l] ^ bits) * kPrime;
    }
  for (int l = 0; i < count; ++i, ++l)
  {
    std::uint32_t bits;
    std::memcpy(&bits, samples + i, sizeof bits);
    lanes[l] = (lanes[l] ^ bits) * kPrime;
  }
  std::uint64_t h = kBasis ^ static_cast<std::uint64_t>(count < 0 ? 0 : count);
  for (int l = 0; l < kLanes; ++l)
    h = (h ^ lanes[l]) * kPrime;
  return h;
}
} // namespace lanehash
