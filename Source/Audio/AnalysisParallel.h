#pragma once

#include <atomic>

/**
 * How many chunks of one recording an analysis model runs at once (the
 * user, 2026-11-29: a WAV took 10 s to analyse). Each chunk is analysed
 * apart from the others and the results are joined in order, so the pitch
 * found is the same value for value (measured on a 4-minute lead); only the
 * time changes. One (the default, and the plug-in's: a host's CPU is
 * shared) runs them one after another; the standalone sets more.
 *
 * Measured 2026-11-29 on a 4-minute lead (14 cores): RMVPE 2 at once took
 * the three pitch models from 5.7-5.9 s to 4.8-5.1 s (3: no better); GAME 4
 * at once took the notes from 3.1-3.3 s to 1.6 s.
 */
namespace analysisparallel
{
inline std::atomic<int> rmvpeChunks{1};
inline std::atomic<int> gameChunks{1};
inline constexpr int kStandaloneRmvpeChunks = 2;
inline constexpr int kStandaloneGameChunks = 4;
} // namespace analysisparallel
