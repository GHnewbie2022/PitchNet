#pragma once

// What the accompaniment's lane draws in each column of pixels (2026-12-05,
// the user: zoomed in, the waveform was a row of bars, "能否做到像是 RX 那樣").
// Two envelopes come with the clip: the loudest |sample| of each 1/200 s
// (referenceaudio::peaksOf, enough when a column covers 5 ms or more) and the
// lowest and highest sample of each 1/2000 s (referenceaudio::detailOf).
// Zoomed in, a column is the lowest to the highest sample it covers, above
// and below the middle each as it is, joined to the column before it so the
// line has no gaps; the 200-a-second peaks were 10 points wide each there.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace lanewave
{
struct Column
{
  float low = 0.0f, high = 0.0f; // -1 ... 1, before the clip's own scale
};

// The detail is used while a column covers no more than this many of its pairs.
constexpr double kMostPairsAColumn = 10.0;

/**
 * `count` columns from column `firstColumn` of the view, the clip starting at
 * `clipLeft` (both in pixels; a column's time worked out as the lane always
 * did, so zoomed out it draws what it drew), each `secondsPerPixel` wide. `peaks`: |sample| at `peaksPerSecond`; `detail`:
 * lowest, highest, lowest, highest ... at `detailPerSecond`. A column past
 * the clip's end is {0, 0}.
 */
inline std::vector<Column> columns(const std::vector<float> &peaks, double peaksPerSecond,
                                   const std::vector<float> &detail, double detailPerSecond,
                                   int firstColumn, float clipLeft, double secondsPerPixel, int count)
{
  std::vector<Column> out(static_cast<size_t>(std::max(0, count)));
  if (count <= 0 || !(secondsPerPixel > 0.0))
    return out;
  const size_t pairs = detail.size() / 2;
  const bool useDetail = pairs > 0 && detailPerSecond > 0.0 &&
                         secondsPerPixel * detailPerSecond <= kMostPairsAColumn;
  const double rate = useDetail ? detailPerSecond : peaksPerSecond;
  const size_t size = useDetail ? pairs : peaks.size();
  if (size == 0 || !(rate > 0.0))
    return out;
  bool joined = false;
  Column before;
  for (int x = 0; x < count; ++x)
  {
    const double t0 = (static_cast<float>(firstColumn + x) - clipLeft) * secondsPerPixel;
    const auto i0 = static_cast<size_t>(std::max(0.0, std::floor(t0 * rate)));
    if (i0 >= size)
      break;
    const auto i1 = std::min(size, std::max(i0 + 1, static_cast<size_t>(std::ceil((t0 + secondsPerPixel) * rate))));
    Column c;
    if (useDetail)
    {
      c.low = detail[2 * i0];
      c.high = detail[2 * i0 + 1];
      for (size_t i = i0 + 1; i < i1; ++i)
      {
        c.low = std::min(c.low, detail[2 * i]);
        c.high = std::max(c.high, detail[2 * i + 1]);
      }
      if (joined) // no gap to the column before
      {
        const Column own = c;
        c.low = std::min(c.low, before.high);
        c.high = std::max(c.high, before.low);
        before = own;
      }
      else
        before = c;
      joined = true;
    }
    else
    {
      float peak = 0.0f;
      for (size_t i = i0; i < i1; ++i)
        peak = std::max(peak, peaks[i]);
      c.low = -peak;
      c.high = peak;
    }
    out[static_cast<size_t>(x)] = c;
  }
  return out;
}
} // namespace lanewave
