#pragma once

#include <algorithm>
#include <utility>
#include <vector>

/**
 * The spans of a pass that go back to the recording (IncrementalSynthesizer's
 * commit): restored notes, and vocal fry kept as recorded. Each span hands
 * over to the render at its own edges, and stops where the next one begins.
 */
namespace resetspans
{
/**
 * What of [first, last) lies outside every span in `taken`, in order. Kept
 * fry at the start of a note being restored lies inside the restore; taken
 * whole, the two overlapped, each stopped where the other began, and the
 * samples between the restore's start and the fry's end were written by
 * neither.
 */
inline std::vector<std::pair<int, int>> outside(int first, int last,
                                                std::vector<std::pair<int, int>> taken)
{
  std::vector<std::pair<int, int>> pieces;
  std::sort(taken.begin(), taken.end());
  int from = first;
  for (const auto &[start, end] : taken)
  {
    if (end <= from)
      continue;
    if (start >= last)
      break;
    if (start > from)
      pieces.emplace_back(from, start);
    from = std::max(from, end);
  }
  if (from < last)
    pieces.emplace_back(from, last);
  return pieces;
}
} // namespace resetspans
