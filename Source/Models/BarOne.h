#pragma once

#include <algorithm>
#include <cmath>

// The first bar's place (Project::getTimelineBarOneSeconds; the standalone,
// spec editing-ui.md "第 1 小節位置"): the bars counted from it, and the
// command that puts bar N on the playhead - as Cubase's "move the audio,
// then P", with the grid moved instead of the audio.
namespace barone {

// One bar, in seconds, as the ruler counts it (tempo held to 20-300 BPM,
// a beat a 1/denominator note).
inline double barSeconds(double bpm, int numerator, int denominator) {
  const double held = std::clamp(bpm, 20.0, 300.0);
  return (60.0 / held) * (4.0 / std::max(1, denominator)) * std::max(1, numerator);
}

// The bar whose start is nearest `seconds` (bar 1 starts at barOne).
inline int nearestBar(double seconds, double barOne, double bar) {
  if (!(bar > 0.0))
    return 1;
  return static_cast<int>(std::floor((seconds - barOne) / bar + 0.5)) + 1;
}

// Where bar 1 must be for bar `number` (1 or later: nothing is counted
// before bar 1) to start at `seconds`.
inline double barOneFor(double seconds, int number, double bar) {
  return seconds - static_cast<double>(std::max(1, number) - 1) * bar;
}

} // namespace barone
