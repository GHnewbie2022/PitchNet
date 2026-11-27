// What files dropped on the window do (spec section 15, the track list;
// Main/TrackDrop.h): every case of the rule, asked of the one function the
// App's window asks.
#include "../Source/UI/Main/TrackDrop.h"
#include "TestAssert.h"

#include <cstdio>

namespace
{
using Kind = trackdrop::Action::Kind;
using Place = trackdrop::Place;

const char* const kAudio = "/tmp/pitchnet drop/take 2.wav";
const char* const kOther = "/tmp/pitchnet drop/other.flac";
const char* const kTrackFile = "/tmp/pitchnet drop/lead.pitchnet";
const char* const kSessionFile = "/tmp/pitchnet drop/song.pitchnetproj";

juce::String lastVoice; // the lead of the last Tracks made: "has content" means it

// A session with the editable track, a reference track that has a file and one that has none.
struct Tracks
{
    Session session;
    juce::String voice, full, empty;

    Tracks()
    {
        voice = session.addTrack(SessionTrack::Kind::editable);
        full = session.addTrack(SessionTrack::Kind::reference, juce::File("/tmp/pitchnet drop/band.wav"));
        empty = session.addTrack(SessionTrack::Kind::reference);
        lastVoice = voice;
    }
};

trackdrop::Input at(Place place, const juce::String& rowId = {}, const juce::String& selectedId = {},
                    bool editableHasContent = false)
{
    trackdrop::Input input;
    input.place = place;
    input.rowId = rowId;
    input.selectedId = selectedId;
    if (editableHasContent)
        input.editableWithContent = {lastVoice};
    return input;
}

bool takes(const trackdrop::Action& action, Kind kind, const char* file, const juce::String& trackId = {},
           bool replaces = false)
{
    return action.kind == kind && action.files.size() == 1 && action.files[0] == juce::File(file) &&
           action.trackId == trackId && action.replaces == replaces;
}

// 1. On a row: that track, by what the track is and what is dropped.
void onARow()
{
    Tracks t;
    // A reference track with no file takes the audio; one with a file is asked about first.
    CHECK(takes(trackdrop::decide(at(Place::row, t.empty), t.session, {kAudio}), Kind::setReference, kAudio, t.empty));
    CHECK(takes(trackdrop::decide(at(Place::row, t.full), t.session, {kAudio}), Kind::setReference, kAudio, t.full,
                true));
    // Whatever is selected, the row dropped on is the one.
    CHECK(takes(trackdrop::decide(at(Place::row, t.empty, t.voice, true), t.session, {kAudio}), Kind::setReference,
                kAudio, t.empty));
    // A track file is not audio: a reference track does not take it.
    CHECK(takes(trackdrop::decide(at(Place::row, t.empty), t.session, {kTrackFile}), Kind::refuse, kTrackFile,
                t.empty));
    CHECK(takes(trackdrop::decide(at(Place::row, t.full), t.session, {kTrackFile}), Kind::refuse, kTrackFile, t.full));

    // The editable track takes a recording or a track file; asked first when one is open.
    CHECK(takes(trackdrop::decide(at(Place::row, t.voice), t.session, {kAudio}), Kind::setEditable, kAudio, t.voice));
    CHECK(takes(trackdrop::decide(at(Place::row, t.voice), t.session, {kTrackFile}), Kind::setEditable, kTrackFile,
                t.voice));
    CHECK(takes(trackdrop::decide(at(Place::row, t.voice, {}, true), t.session, {kAudio}), Kind::setEditable, kAudio,
                t.voice, true));
    CHECK(takes(trackdrop::decide(at(Place::row, t.voice, {}, true), t.session, {kTrackFile}), Kind::setEditable,
                kTrackFile, t.voice, true));

    // Of several files on a row, the first is the one taken; what is no file of ours is passed over.
    CHECK(takes(trackdrop::decide(at(Place::row, t.empty), t.session, {"/tmp/notes.txt", kOther, kAudio}),
                Kind::setReference, kOther, t.empty));
    // A row that is gone: the editable track, as anywhere else with nothing selected.
    CHECK(takes(trackdrop::decide(at(Place::row, "gone"), t.session, {kAudio}), Kind::setEditable, kAudio, t.voice));
}

// 2. On the row that adds a track, or the room under the list: a new track for each audio file.
void onTheRowThatAdds()
{
    Tracks t;
    auto action = trackdrop::decide(at(Place::addRow, {}, t.full, true), t.session, {kAudio});
    CHECK(action.kind == Kind::addReferences && action.files.size() == 1 && action.files[0] == juce::File(kAudio));
    CHECK(!action.replaces && action.trackId.isEmpty());

    // Three at once: three tracks, in the order dropped. What is not audio is left out.
    action = trackdrop::decide(at(Place::addRow), t.session,
                               {"/tmp/1.wav", "/tmp/notes.txt", "/tmp/2.mp3", kTrackFile, "/tmp/3.aiff"});
    CHECK(action.kind == Kind::addReferences && action.files.size() == 3);
    CHECK(action.files[0] == juce::File("/tmp/1.wav") && action.files[1] == juce::File("/tmp/2.mp3") &&
          action.files[2] == juce::File("/tmp/3.aiff"));

    // No audio among them: a reference track takes nothing else.
    CHECK(takes(trackdrop::decide(at(Place::addRow), t.session, {kTrackFile}), Kind::refuse, kTrackFile));
}

// 3. Anywhere else: the selected track; with none selected, the editable one.
void anywhereElse()
{
    Tracks t;
    CHECK(takes(trackdrop::decide(at(Place::elsewhere, {}, t.empty), t.session, {kAudio}), Kind::setReference, kAudio,
                t.empty));
    CHECK(takes(trackdrop::decide(at(Place::elsewhere, {}, t.full), t.session, {kAudio}), Kind::setReference, kAudio,
                t.full, true));
    CHECK(takes(trackdrop::decide(at(Place::elsewhere, {}, t.full), t.session, {kTrackFile}), Kind::refuse,
                kTrackFile, t.full));
    CHECK(takes(trackdrop::decide(at(Place::elsewhere, {}, t.voice), t.session, {kAudio}), Kind::setEditable, kAudio,
                t.voice));
    CHECK(takes(trackdrop::decide(at(Place::elsewhere, {}, t.voice, true), t.session, {kTrackFile}),
                Kind::setEditable, kTrackFile, t.voice, true));
    // Nothing selected (or what was selected is gone): the editable track - a
    // recording dropped on an empty window is analysed, as it always was.
    CHECK(takes(trackdrop::decide(at(Place::elsewhere), t.session, {kAudio}), Kind::setEditable, kAudio, t.voice));
    CHECK(takes(trackdrop::decide(at(Place::elsewhere, {}, "gone", true), t.session, {kAudio}), Kind::setEditable,
                kAudio, t.voice, true));
    Session one;
    const auto voice = one.addTrack(SessionTrack::Kind::editable);
    CHECK(takes(trackdrop::decide(at(Place::elsewhere, {}, voice), one, {kAudio}), Kind::setEditable, kAudio, voice));
    // No track at all, nothing we know, nothing dropped: nothing done.
    CHECK(trackdrop::decide(at(Place::elsewhere), Session(), {kAudio}).kind == Kind::none);
    CHECK(trackdrop::decide(at(Place::elsewhere, {}, t.voice), t.session, {"/tmp/notes.txt"}).kind == Kind::none);
    CHECK(trackdrop::decide(at(Place::row, t.full), t.session, {}).kind == Kind::none);
}

// 4. A session file is opened, wherever it lands and whatever comes with it.
void aSessionFile()
{
    Tracks t;
    for (const auto place : {Place::row, Place::addRow, Place::elsewhere})
    {
        CHECK(takes(trackdrop::decide(at(place, t.full, t.full, true), t.session, {kSessionFile}), Kind::openSession,
                    kSessionFile));
        CHECK(takes(trackdrop::decide(at(place, t.empty), t.session, {kAudio, kSessionFile, kTrackFile}),
                    Kind::openSession, kSessionFile));
    }
    auto wizard = at(Place::elsewhere, {}, t.voice);
    wizard.wizardFilesPage = true;
    CHECK(takes(trackdrop::decide(wizard, t.session, {kSessionFile}), Kind::openSession, kSessionFile));
}

// 5. While the wizard asks for its files, an audio file is the wizard's.
void whileTheWizardAsks()
{
    Tracks t;
    for (const auto place : {Place::row, Place::addRow, Place::elsewhere})
    {
        auto input = at(place, t.full, t.full, true);
        input.wizardFilesPage = true;
        CHECK(takes(trackdrop::decide(input, t.session, {kAudio}), Kind::toWizard, kAudio));
        // Several: every recording, for the wizard to sort (a track file left out).
        const auto many = trackdrop::decide(input, t.session, {kAudio, kOther, kTrackFile});
        CHECK(many.kind == Kind::toWizard && many.files.size() == 2 && many.files[0] == juce::File(kAudio) &&
              many.files[1] == juce::File(kOther));
    }
    // A track file is not: it goes where it would have gone.
    auto input = at(Place::elsewhere, {}, t.voice, true);
    input.wizardFilesPage = true;
    CHECK(takes(trackdrop::decide(input, t.session, {kTrackFile}), Kind::setEditable, kTrackFile, t.voice, true));
}

// 6. The plug-in takes its audio from the host: a track file alone, opened as Cmd+O does.
void inThePlugIn()
{
    Tracks t;
    for (const auto place : {Place::row, Place::addRow, Place::elsewhere})
    {
        auto input = at(place, t.full, t.full, true);
        input.pluginMode = true;
        CHECK(takes(trackdrop::decide(input, t.session, {kTrackFile}), Kind::openProject, kTrackFile));
        CHECK(takes(trackdrop::decide(input, t.session, {kAudio, kTrackFile}), Kind::openProject, kTrackFile));
        CHECK(trackdrop::decide(input, t.session, {kAudio}).kind == Kind::none);
        CHECK(trackdrop::decide(input, t.session, {kSessionFile}).kind == Kind::none);
        CHECK(trackdrop::decide(input, t.session, {}).kind == Kind::none);
        input.wizardFilesPage = true;
        CHECK(trackdrop::decide(input, t.session, {kAudio}).kind == Kind::none);
    }
}

// 8. Several leads (multi-lead plan, stage 7).
void severalLeads()
{
    Tracks t;
    const auto second = t.session.addTrack(SessionTrack::Kind::editable, {}, "B");
    // On the second lead's row: that lead; asked first only when it holds something.
    auto input = at(Place::row, second);
    input.editableWithContent = {t.voice};
    CHECK(takes(trackdrop::decide(input, t.session, {kAudio}), Kind::setEditable, kAudio, second, false));
    input.editableWithContent = {second};
    CHECK(takes(trackdrop::decide(input, t.session, {kAudio}), Kind::setEditable, kAudio, second, true));
    // Elsewhere: the selected reference track; nothing selected: the lead on the canvas.
    auto elsewhere = at(Place::elsewhere, {}, t.empty);
    elsewhere.activeId = second;
    CHECK(takes(trackdrop::decide(elsewhere, t.session, {kAudio}), Kind::setReference, kAudio, t.empty));
    elsewhere.selectedId = {};
    CHECK(takes(trackdrop::decide(elsewhere, t.session, {kAudio}), Kind::setEditable, kAudio, second));
    // On "+ Lead": a new lead for each recording or track file.
    const auto leads = trackdrop::decide(at(Place::addLeadRow), t.session, {kAudio, kOther, kTrackFile});
    CHECK(leads.kind == Kind::addLeads && leads.files.size() == 3);
    // The plug-in: still a track file opened, wherever it lands.
    auto plugin = at(Place::addLeadRow);
    plugin.pluginMode = true;
    CHECK(trackdrop::decide(plugin, t.session, {kTrackFile}).kind == Kind::openProject);
    CHECK(trackdrop::decide(plugin, t.session, {kAudio}).kind == Kind::none);
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    onARow();
    onTheRowThatAdds();
    anywhereElse();
    aSessionFile();
    whileTheWizardAsks();
    inThePlugIn();
    severalLeads();
    std::printf("TrackDropTests: all passed\n");
    return 0;
}
