#pragma once

#include "../JuceHeader.h"
#include "Project.h"
#include "Session.h"

#include <vector>

/**
 * What saving writes, and where (spec section 15, the track list, and the
 * multi-lead plan, section 2.3).
 *
 * Each lead (an editable track) is a Project in its own track file
 * (.pitchnet, the file the plug-in opens); the session file strings the
 * tracks together.
 *
 *   - With one lead and nothing else, its track file is the whole of it: no
 *     session file is written, as before the track list.
 *   - Once there is a reference track, a second lead, or the session has a
 *     file of its own already, the session file is written too - last, so
 *     that it never names a track file not written yet.
 *   - Which track files are written: every one when saved as another;
 *     otherwise a lead with no file yet, one with changes, and the lead
 *     being edited (Save keeps its view and playhead, as it always did).
 *     A lead put aside with nothing changed is not written again.
 *   - A track file with no place yet goes beside the session file as
 *     "<session> - <track name>.pitchnet", made unique - with one lead too
 *     (until 2026-12-02 that one took the session's name). Reference audio
 *     is linked, never copied.
 *   - One track file failing does not stop the others; the session file is
 *     then not written, and the result names what failed.
 *
 * The window asks the user for a name and puts its questions; what is
 * decided and written is here, so that it is tested with the calls the App
 * makes.
 */
namespace sessionsave
{
/** The session's tracks, levels and key as text: compared with what was
 *  saved last to tell whether anything changed. Where it is saved, and
 *  which lead was edited last, are not in it. */
juce::String snapshot(const Session& session);

/** A lead's content as text, compared the same way: what its track file
 *  holds but the window's size, the view and the playhead. */
juce::String trackSnapshot(const Project& project);

/** Whether the project holds anything to write: audio, or notes. */
bool hasContent(const Project& project);

bool needsSessionFile(const Session& session);

/** A lead to save. `id` is its track's in the session (empty where there
 *  is no session, as in the plug-in). */
struct TrackToSave
{
    juce::String id;
    Project* project = nullptr;
    bool dirty = false;  // changed since it was opened or last saved
    bool active = false; // the one on the canvas
};
using Tracks = std::vector<TrackToSave>;

/** Whether the user has to name a file first: nothing is saved yet where it
 *  would go, or it is saved as another. */
bool needsName(const Session& session, const Tracks& tracks, bool saveAs);

/** The extension of the file the user names: the session's, or the track
 *  file's when it alone is written. Without the dot. */
juce::String nameExtension(const Session& session);

/** What to offer in the Save panel: where it was saved last; else, for a
 *  session file, the song's name (`songTitle`, the wizard's songTitle: the
 *  user, 2026-11-28) beside the recording; else beside the recording under
 *  the recording's name; else in Documents. */
juce::File suggestedName(const Session& session, const Tracks& tracks, const juce::String& songTitle = {});

/** A lead's track file beside the session file: "<session> - <track>",
 *  without the session's name twice when the track's begins with it
 *  ("error - Harmo Itsuki" in "error": "error - Harmo Itsuki"; the user,
 *  2026-11-28). Before it is made a legal file name and unique. */
juce::String trackFileBase(const juce::String& sessionStem, const juce::String& trackName);

struct TrackTarget
{
    juce::String id;
    juce::File file;    // where the lead's track file is (or goes)
    bool write = false; // whether this save writes it
};

struct Target
{
    std::vector<TrackTarget> tracks; // in the list's order; a lead with nothing in it has none
    juce::File sessionFile;          // none: no session file is written

    const TrackTarget* find(const juce::String& id) const
    {
        for (const auto& track : tracks)
            if (track.id == id)
                return &track;
        return nullptr;
    }
};

/** Where a save goes. `named` is the file the user named, when one was
 *  needed (needsName); it takes the extension its kind has. */
Target target(const Session& session, const Tracks& tracks, bool saveAs, const juce::File& named);

/** A track file this save writes would go where another file is: one that
 *  exists and is not that lead's own. The first such file, or none. The
 *  window asks before that. */
juce::File anotherFileOverwritten(const Target& target, const Tracks& tracks);
bool wouldOverwriteAnotherTrackFile(const Target& target, const Tracks& tracks);

struct WriteResult
{
    bool ok = false;
    std::vector<juce::String> written; // the ids of the leads written
    std::vector<juce::String> failed;  // and of those that could not be
    bool sessionWritten = false;
};

/** Writes each lead's track file the target says to, in order, then the
 *  session file - not when any track file failed. What was written
 *  remembers where it is; the session remembers the active lead. */
WriteResult write(Session& session, const Tracks& tracks, const Target& target);
} // namespace sessionsave
