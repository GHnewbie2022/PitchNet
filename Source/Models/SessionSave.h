#pragma once

#include "../JuceHeader.h"
#include "Project.h"
#include "Session.h"

/**
 * What saving writes, and where (spec section 15, the track list).
 *
 * A session's editable track is a Project in its own track file (.pitchnet,
 * the file the plug-in opens); the session file strings the tracks together.
 *
 *   - With the one editable track and nothing else, the track file is the
 *     whole of it: no session file is written, as before the track list.
 *   - Once there is a reference track - or the session has a file of its own
 *     already - both are written: the track file, then the session file.
 *   - A track file that has no place yet goes beside the session file under
 *     the session's name. Saved as another, both are written anew under the
 *     new name and what was saved before is left as it was. Reference audio
 *     is linked, never copied.
 *
 * The window asks the user for a name and puts its questions; what is
 * decided and written is here, so that it is tested with the calls the App
 * makes.
 */
namespace sessionsave
{
/** The session's tracks and levels as text: compared with what was saved
 *  last to tell whether anything changed. Where it is saved is not in it. */
juce::String snapshot(const Session& session);

/** Whether the project holds anything to write: audio, or notes. */
bool hasContent(const Project& project);

bool needsSessionFile(const Session& session);

/** Whether the user has to name a file first: nothing is saved yet where it
 *  would go, or it is saved as another. */
bool needsName(const Session& session, const Project& project, bool saveAs);

/** The extension of the file the user names: the session's, or the track
 *  file's when it alone is written. Without the dot. */
juce::String nameExtension(const Session& session);

/** What to offer in the Save panel: where it was saved last, else beside
 *  the recording under the recording's name, else in Documents. */
juce::File suggestedName(const Session& session, const Project& project);

struct Target
{
    juce::File trackFile;   // the editable track's project; none: there is nothing of it to write
    juce::File sessionFile; // none: no session file is written
};

/** Where a save goes. `named` is the file the user named, when one was
 *  needed (needsName); it takes the extension its kind has. */
Target target(const Session& session, const Project& project, bool saveAs, const juce::File& named);

/** The track file would go where another file is: one that exists and is
 *  not this project's own. The window asks before that. */
bool wouldOverwriteAnotherTrackFile(const Target& target, const Project& project);

/** Writes the track file, then the session file. On success the project
 *  and the session remember where they are. */
bool write(Session& session, Project& project, const Target& target);
} // namespace sessionsave
