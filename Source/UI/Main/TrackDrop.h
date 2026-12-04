#pragma once

#include "../../JuceHeader.h"
#include "../../Models/Session.h"
#include "../../Models/SessionSerializer.h"
#include "../../Utils/AudioFileTypes.h"

/**
 * What files dropped on the window do (spec section 15, the track list):
 * the one place the rules are written. It decides and touches nothing - the
 * window asks what it must ask and does it; the tests ask the same function.
 *
 *   1. The plug-in takes its audio from the host: a track file (.pitchnet)
 *      alone is opened, as Cmd+O does.
 *   2. A session file is opened, wherever it lands.
 *   3. While the wizard's files page shows, an audio file is the wizard's.
 *   4. On "+ Add track", or the room under the list: a new track for each
 *      audio file or track file (addTracks). Which kind the window decides
 *      from each file (TrackKind.h, the user 2026-11-29: a voice and an
 *      instrumental are easy to tell apart): a voice or a track file is a
 *      vocal track, analysed or opened one after another; an instrumental a
 *      reference track.
 *   5. On a row: that track. Anywhere else: the selected track (the lead on
 *      the canvas when none is selected - so a recording dropped on an empty
 *      window is analysed, as it always was).
 *   6. A reference track takes audio only. The editable track takes audio
 *      (analysed as the voice) or a track file (opened); the reference
 *      tracks stay as they are either way.
 *   7. A track that has content is not replaced without asking.
 *   8. Recordings dropped on the canvas (not on a row) are first told
 *      apart, as "+ Add track" does, whichever track is selected (the user,
 *      2026-12-05: an accompaniment dropped on the canvas was analysed as a
 *      voice; a voice dropped after it went to the accompaniment, selected
 *      as it came): an accompaniment becomes a reference track, a voice goes
 *      to the lead (sortFirst; the window reads them and asks again with
 *      tellAccompaniment off, the voices alone and nothing selected).
 *
 * On a row, the first file dropped is the one taken.
 */
namespace trackdrop
{
enum class Place
{
    row,      // on a track's row
    addRow,   // on "+ Add track", or the room under the list
    elsewhere // the canvas, the toolbar
};

struct Input
{
    bool pluginMode = false;
    bool wizardFilesPage = false; // the wizard is asking for its files
    Place place = Place::elsewhere;
    juce::String rowId;              // Place::row
    juce::String selectedId;         // the track selected in the list, if any
    std::vector<juce::String> editableWithContent; // the leads that hold something
    juce::String activeId;                         // the lead on the canvas (none: the first lead)
    bool tellAccompaniment = false; // rule 8: recordings for a lead are told apart first
};

struct Action
{
    enum class Kind
    {
        none,
        openProject,   // the plug-in: the track file, as Cmd+O
        openSession,   // the session file is opened
        toWizard,      // the audio file is for the wizard's files page
        addTracks,     // a new track for each file, of the kind the file is (TrackKind.h)
        setReference,  // the file is the reference track's
        setEditable,   // the file is that lead's: analysed, or (a track file) opened
        sortFirst,     // rule 8: every recording read and told apart, then each placed
        refuse         // not audio, for a reference track
    };

    Kind kind = Kind::none;
    juce::Array<juce::File> files; // what the action takes: one, but for addTracks
    juce::String trackId;          // setReference, setEditable
    bool replaces = false;         // the track has content: asked first
};

inline Action decide(const Input& input, const Session& session, const juce::StringArray& paths)
{
    Action action;
    juce::Array<juce::File> audio, trackFiles, sessionFiles, known;
    for (const auto& path : paths)
    {
        const juce::File file(path);
        if (SessionSerializer::isSessionFile(file))
            sessionFiles.add(file);
        else if (file.hasFileExtension("pitchnet"))
            trackFiles.add(file);
        else if (audiofiles::isAudioFile(file))
            audio.add(file);
        else
            continue;
        if (!SessionSerializer::isSessionFile(file))
            known.add(file);
    }

    if (input.pluginMode)
    {
        if (!trackFiles.isEmpty())
        {
            action.kind = Action::Kind::openProject;
            action.files.add(trackFiles.getFirst());
        }
        return action;
    }

    if (!sessionFiles.isEmpty())
    {
        action.kind = Action::Kind::openSession;
        action.files.add(sessionFiles.getFirst());
        return action;
    }
    if (known.isEmpty())
        return action;

    const juce::File first = known.getFirst();
    const bool firstIsAudio = audiofiles::isAudioFile(first);

    if (input.wizardFilesPage && firstIsAudio)
    {
        // Every recording dropped: several are sorted by the wizard.
        action.kind = Action::Kind::toWizard;
        for (const auto& file : known)
            if (audiofiles::isAudioFile(file))
                action.files.add(file);
        return action;
    }

    if (input.place == Place::addRow)
    {
        action.kind = Action::Kind::addTracks;
        action.files = known; // recordings and track files, as dropped
        return action;
    }

    // Rule 8: on the canvas, whatever track is selected - the accompaniment
    // just added is selected, and a voice dropped next went to it.
    if (input.tellAccompaniment && input.place == Place::elsewhere && firstIsAudio &&
        session.firstEditable() != nullptr)
    {
        action.kind = Action::Kind::sortFirst;
        for (const auto& file : known)
            if (audiofiles::isAudioFile(file))
                action.files.add(file);
        return action;
    }

    const auto* track = session.find(input.place == Place::row ? input.rowId : input.selectedId);
    if (track == nullptr)
        track = session.find(input.activeId);
    if (track == nullptr || !track->isEditable())
        track = track != nullptr && track->isReference() ? track : session.firstEditable();
    if (track == nullptr)
        return action;

    action.trackId = track->id;
    action.files.add(first);
    if (track->isReference())
    {
        if (!firstIsAudio)
        {
            action.kind = Action::Kind::refuse;
            return action;
        }
        action.kind = Action::Kind::setReference;
        action.replaces = track->hasFile();
        return action;
    }
    action.kind = Action::Kind::setEditable;
    // Asked first only when that lead itself holds something.
    action.replaces = std::find(input.editableWithContent.begin(), input.editableWithContent.end(), track->id) !=
                      input.editableWithContent.end();
    return action;
}
} // namespace trackdrop
