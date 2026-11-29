#pragma once

#include <algorithm>

/**
 * Where an analysis' steps sit on its bar, 0 to 1 (EditorController::
 * analyzeAudio). Shares as the time each step took on a 4-minute lead
 * (2026-11-29: the user saw the bar stand at 28 % through the pitch, the
 * longest step, which had 5 % of the bar): the mel and the rest a little,
 * the pitch (three models at once, about 4.8 s) from 20 % to 68 %, said as
 * RMVPE's chunks finish; the notes (about 3 s) from 70 % to the end.
 */
namespace analysisprogress
{
inline constexpr double kMel = 0.175;
inline constexpr double kPitchFrom = 0.20;
inline constexpr double kPitchTo = 0.68;
inline constexpr double kPreparePitch = 0.69;
inline constexpr double kVocoder = 0.70;
inline constexpr double kNotesFrom = 0.70;

/** The bar with the pitch `done` (0 to 1) of the way. */
inline double pitch(double done) { return kPitchFrom + (kPitchTo - kPitchFrom) * std::clamp(done, 0.0, 1.0); }
/** The bar with the notes `done` (0 to 1) of the way. */
inline double notes(double done) { return kNotesFrom + (1.0 - kNotesFrom) * std::clamp(done, 0.0, 1.0); }
} // namespace analysisprogress
