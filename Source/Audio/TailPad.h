#pragma once

#include "../Models/Project.h"

#include <vector>

/**
 * A lead longer than its recording (multi-lead plan, section 2.10): the
 * recording held in memory with silence after its end, up to the project's
 * length, so that its end is an ordinary place a warp anchor can be dragged
 * past. The warp and synthesis code is not changed: to them it is a longer
 * recording that ends in silence.
 *
 *   - Only the data is padded: every per-frame array (mel: a silent frame as
 *     the mel of silence gives it; pitch 0; masks false), the 44.1 kHz copies
 *     and the recording at its own rate. The recording's file is untouched;
 *     its fingerprint is of what it holds.
 *   - Before the length changes, an anchor pins where the recording's end
 *     plays now, so nothing already there moves; it is the handle the user
 *     drags to lengthen the last phrase.
 *   - The padded length is the warp map's length, saved as it always was
 *     ("length"); a linked project is padded to it again as it is opened
 *     (recordingchange::hydrate).
 *
 * Off unless setEnabled(true) (the standalone; the offline tool when asked):
 * the plug-in opens a project at its recording's length, as before.
 */
namespace tailpad
{
void setEnabled(bool enabled);
bool isEnabled();

/** The recording's own frames, without what was padded. */
int recordedFrames(const AudioData& audioData);

/** The shortest the project can be: where the recording's end plays now
 *  (rounded up). */
int minimumFrames(const Project& project);

/** The mel of a frame of silence (computed once). */
const std::vector<float>& silentMelFrame();

/**
 * Pads (or takes back padding) to `frames` on the timeline; never shorter
 * than minimumFrames. Returns whether anything changed: the same length is
 * left alone. Works whether or not the switch is on; the switch is for the
 * load path.
 */
bool setTimelineFrames(Project& project, int frames);

/** For recordingchange::hydrate, right after the mel is computed from the
 *  recording: padded to the length the warp map was saved with, when that
 *  is longer and the switch is on. */
void padToSavedLength(Project& project);
} // namespace tailpad
