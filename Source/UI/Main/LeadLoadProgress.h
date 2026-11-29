#pragma once

#include <algorithm>

/**
 * One bar for a session's leads opened one after another (the user,
 * 2026-11-29: a bar that went back to 0 % for every track flashed and said
 * nothing): 0 to 100 % is all of them, each track an equal share, filled as
 * the track's own steps go.
 */
namespace leadload
{
/** A track's steps and the share of its part of the bar each takes: a
 *  track file read (quick), then its recording linked; a recording
 *  analysed takes the whole. */
struct Phase
{
  double from = 0.0, to = 1.0;
};
inline constexpr Phase kReadTrackFile{0.0, 0.05};
inline constexpr Phase kLinkRecording{0.05, 1.0};
inline constexpr Phase kWhole{0.0, 1.0};

/** The bar, 0 to 1: `finished` tracks done of `total`, the one being opened
 *  in `phase` at `done` (0 to 1) of it. */
inline double bar(int finished, int total, Phase phase, double done)
{
  if (total <= 0)
    return std::clamp(done, 0.0, 1.0);
  const double within = phase.from + (phase.to - phase.from) * std::clamp(done, 0.0, 1.0);
  return std::clamp((static_cast<double>(finished) + within) / static_cast<double>(total), 0.0, 1.0);
}
} // namespace leadload
