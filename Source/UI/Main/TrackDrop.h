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
 *   4. On the row that adds a track, or the room under the list: a new
 *      reference track for each audio file.
 *   5. On a row: that track. Anywhere else: the selected track (the editable
 *      one when none is selected - so a recording dropped on an empty window
 *      is analysed, as it always was).
 *   6. A reference track takes audio only. The editable track takes audio
 *      (analysed as the voice) or a track file (opened); the reference
 *      tracks stay as they are either way.
 *   7. A track that has content is not replaced without asking.
 *
 * On a row, the first file dropped is the one taken.
 */
namespace trackdrop
{
enum class Place
{
    row,      // on a track's row
    addRow,   // on the row that adds a track, or the room under the list
    elsewhere // the canvas, the toolbar
};

struct Input
{
    bool pluginMode = false;
    bool wizardFilesPage = false; // the wizard is asking for its files
    Place place = Place::elsewhere;
    juce::String rowId;              // Place::row
    juce::String selectedId;         // the track selected in the list, if any
    bool editableHasContent = false; // a recording is open on the canvas
};

struct Action
{
    enum class Kind
    {
        none,
        openProject,   // the plug-in: the track file, as Cmd+O
        openSession,   // the session file is opened
        toWizard,      // the audio file is for the wizard's files page
        addReferences, // a new reference track for each file
        setReference,  // the file is the reference track's
        setEditable,   // the file is the editable track's: analysed, or (a track file) opened
        refuse         // not audio, for a reference track
    };

    Kind kind = Kind::none;
    juce::Array<juce::File> files; // what the action takes: one, but for addReferences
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
        action.kind = Action::Kind::toWizard;
        action.files.add(first);
        return action;
    }

    if (input.place == Place::addRow)
    {
        if (audio.isEmpty())
        {
            action.kind = Action::Kind::refuse;
            action.files.add(first);
            return action;
        }
        action.kind = Action::Kind::addReferences;
        action.files = audio;
        return action;
    }

    const auto* track = session.find(input.place == Place::row ? input.rowId : input.selectedId);
    if (track == nullptr)
        track = session.firstEditable();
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
    action.replaces = input.editableHasContent;
    return action;
}
} // namespace trackdrop
