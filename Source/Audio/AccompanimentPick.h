#pragma once

#include <cmath>
#include <vector>

/**
 * Which of the reference tracks added together is the accompaniment, when
 * the project has none yet (multi-lead plan, section 2.6): the longest; of
 * those within 2% of it, the fullest (the whole file's RMS). Only one
 * accompaniment: tracks added once there is one are plain references.
 */
namespace accompaniment
{
struct Candidate
{
    double seconds = 0.0;
    double rms = 0.0;
};

/** The index of the one picked; -1 with none to pick from. */
inline int pick(const std::vector<Candidate>& candidates)
{
    double longest = 0.0;
    for (const auto& candidate : candidates)
        longest = std::max(longest, candidate.seconds);
    int best = -1;
    for (int i = 0; i < static_cast<int>(candidates.size()); ++i)
    {
        const auto& candidate = candidates[static_cast<size_t>(i)];
        if (candidate.seconds < longest * 0.98)
            continue;
        if (best < 0 || candidate.rms > candidates[static_cast<size_t>(best)].rms)
            best = i;
    }
    return best;
}
} // namespace accompaniment
