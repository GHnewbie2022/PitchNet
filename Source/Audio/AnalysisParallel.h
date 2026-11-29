#pragma once

#include <atomic>

/**
 * How many chunks of one recording an analysis model runs at once (the
 * user, 2026-11-29: a WAV took 10 s to analyse). Each chunk is analysed
 * apart from the others and the results are joined in order, so the pitch
 * found is the same value for value (measured on a 4-minute lead); only the
 * time changes. The standalone and the plug-in alike (the user,
 * 2026-11-29: the plug-in too); one runs them one after another.
 *
 * Measured 2026-11-29 on a 4-minute lead (14 cores): RMVPE 2 at once took
 * the three pitch models from 5.7-5.9 s to 4.8-5.1 s; GAME 4 at once took
 * the notes from 3.1-3.3 s to 1.6 s. With the models' threads no longer
 * spinning (OrtThreads.h) and the notes found beside the pitch, the whole
 * analysis: RMVPE 2 at once 5.6-5.7 s, 3 at once 5.4-5.5 s (4: no better),
 * the notes after the pitch instead 5.8-5.9 s.
 */
namespace analysisparallel
{
inline constexpr int kRmvpeChunks = 3;
inline constexpr int kGameChunks = 4;
inline std::atomic<int> rmvpeChunks{kRmvpeChunks};
inline std::atomic<int> gameChunks{kGameChunks};
/** GAME's notes found while the pitch is (EditorController::analyzeAudio):
 *  it needs the audio alone. Off: after the pitch, as before 2026-11-29. */
inline std::atomic<bool> notesWithPitch{true};
} // namespace analysisparallel
