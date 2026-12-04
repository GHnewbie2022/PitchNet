// What files dropped on the window do (spec section 15, the track list;
// Main/TrackDrop.h): every case of the rule, asked of the one function the
// App's window asks.
#include "../Source/UI/Main/TrackDrop.h"
#include "../Source/UI/Main/TrackKind.h"
#include "TestAssert.h"

#include <cmath>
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

// 2. On "+ Add track", or the room under the list: a new track for each
// audio file or track file, as dropped; what kind each is the window tells
// from the file (TrackKind.h; the user, 2026-11-29: one button for both).
void onTheRowThatAdds()
{
    Tracks t;
    auto action = trackdrop::decide(at(Place::addRow, {}, t.full, true), t.session, {kAudio});
    CHECK(action.kind == Kind::addTracks && action.files.size() == 1 && action.files[0] == juce::File(kAudio));
    CHECK(!action.replaces && action.trackId.isEmpty());

    // Several at once, recordings and track files, in the order dropped;
    // what is no file of ours is left out.
    action = trackdrop::decide(at(Place::addRow), t.session,
                               {"/tmp/1.wav", "/tmp/notes.txt", "/tmp/2.mp3", kTrackFile, "/tmp/3.aiff"});
    CHECK(action.kind == Kind::addTracks && action.files.size() == 4);
    CHECK(action.files[0] == juce::File("/tmp/1.wav") && action.files[1] == juce::File("/tmp/2.mp3") &&
          action.files[2] == juce::File(kTrackFile) && action.files[3] == juce::File("/tmp/3.aiff"));
    // A track file alone: a track too (a vocal track, opened).
    action = trackdrop::decide(at(Place::addRow), t.session, {kTrackFile});
    CHECK(action.kind == Kind::addTracks && action.files.size() == 1);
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
    // The plug-in: still a track file opened, wherever it lands.
    auto plugin = at(Place::addRow);
    plugin.pluginMode = true;
    CHECK(trackdrop::decide(plugin, t.session, {kTrackFile}).kind == Kind::openProject);
    CHECK(trackdrop::decide(plugin, t.session, {kAudio}).kind == Kind::none);
}

// 8. Recordings dropped on the canvas are told apart first (the user,
// 2026-12-05), whatever is selected: every recording, to be read; a track
// file, a row and the plug-in are as before.
void toldApartFirst()
{
    Tracks t;
    auto canvas = at(Place::elsewhere, {}, t.voice);
    canvas.tellAccompaniment = true;
    auto action = trackdrop::decide(canvas, t.session, {kAudio, kTrackFile, kOther});
    CHECK(action.kind == Kind::sortFirst && action.files.size() == 2 && action.files[0] == juce::File(kAudio) &&
          action.files[1] == juce::File(kOther));
    canvas.selectedId = {};
    CHECK(trackdrop::decide(canvas, t.session, {kAudio}).kind == Kind::sortFirst);
    // A track file first: opened, as before.
    CHECK(takes(trackdrop::decide(canvas, t.session, {kTrackFile}), Kind::setEditable, kTrackFile, t.voice));
    // A reference track selected (the accompaniment just added is): told
    // apart all the same, not put on that track.
    canvas.selectedId = t.empty;
    CHECK(trackdrop::decide(canvas, t.session, {kAudio}).kind == Kind::sortFirst);
    canvas.selectedId = t.full;
    CHECK(trackdrop::decide(canvas, t.session, {kAudio}).kind == Kind::sortFirst);
    // No lead at all: a reference track selected takes it, as before.
    Session refsOnly;
    const auto band = refsOnly.addTrack(SessionTrack::Kind::reference);
    auto noLead = at(Place::elsewhere, {}, band);
    noLead.tellAccompaniment = true;
    CHECK(takes(trackdrop::decide(noLead, refsOnly, {kAudio}), Kind::setReference, kAudio, band));
    // On the lead's row: that lead, as before.
    auto row = at(Place::row, t.voice);
    row.tellAccompaniment = true;
    CHECK(takes(trackdrop::decide(row, t.session, {kAudio}), Kind::setEditable, kAudio, t.voice));
    // The plug-in: nothing for a recording.
    auto plugin = canvas;
    plugin.pluginMode = true;
    CHECK(trackdrop::decide(plugin, t.session, {kAudio}).kind == Kind::none);
    // Asked again with the voices alone: the lead's.
    canvas.selectedId = t.voice;
    canvas.tellAccompaniment = false;
    CHECK(takes(trackdrop::decide(canvas, t.session, {kAudio}), Kind::setEditable, kAudio, t.voice));
}
} // namespace

// 8. What "+ Add track" makes of each file (TrackKind.h; the user,
// 2026-11-29): a voice - melody or harmony - or a track file a vocal track;
// an accompaniment (by its name, else seldom quiet over the song) a
// reference track. In the order given.
juce::File written(const juce::String& name, double seconds, double onFor, double offFor)
{
    const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("TrackKindTests").getChildFile(name);
    file.getParentDirectory().createDirectory();
    file.deleteFile();
    constexpr int rate = 8000;
    juce::AudioBuffer<float> audio(1, static_cast<int>(seconds * rate));
    juce::Random noise(7);
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const double t = static_cast<double>(i) / rate;
        const bool on = offFor <= 0.0 || std::fmod(t, onFor + offFor) < onFor;
        audio.setSample(0, i, on ? 0.3f * (noise.nextFloat() * 2.0f - 1.0f) : 0.0f);
    }
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer(
        wav.createWriterFor(new juce::FileOutputStream(file), rate, 1, 16, {}, 0));
    writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples());
    return file;
}

void whatEachFileBecomes()
{
    const auto band = written("song.wav", 60.0, 1.0, 0.0);              // never quiet: an accompaniment
    const auto sung = written("take.wav", 60.0, 1.0, 0.5);              // quiet a third of the time: a voice
    const auto named = written("Song Inst.wav", 60.0, 1.0, 0.5);        // quiet as a voice, named an instrumental
    const auto leadName = written("Lead vocal.wav", 60.0, 1.0, 0.0);    // never quiet, named a voice
    const auto adlib = written("adlib.wav", 5.0, 1.0, 0.0);             // never quiet, but 5 s of a 60 s song
    const juce::File trackFile("/tmp/harmony.pitchnet");                // not read: a vocal track
    std::vector<wizard::DroppedFile> given;
    for (const auto& file : {sung, band, trackFile, named, leadName, adlib})
        given.push_back(file.hasFileExtension("pitchnet") ? wizard::DroppedFile{file, 0.0, false, {}, {}}
                                                          : wizard::measure(file));
    const auto sorted = trackkind::sort(given, 0);
    CHECK(sorted.vocals.size() == 4 && sorted.accompaniments.size() == 2);
    CHECK(sorted.vocals[0] == sung && sorted.vocals[1] == trackFile && sorted.vocals[2] == leadName &&
          sorted.vocals[3] == adlib);
    CHECK(sorted.accompaniments[0] == band && sorted.accompaniments[1] == named);

    // A short take never quiet, given alone: by the song's length (already
    // open) a voice; with no song yet, nothing to tell it by - an accompaniment.
    const std::vector<wizard::DroppedFile> alone{wizard::measure(adlib)};
    CHECK(trackkind::sort(alone, 120).vocals.size() == 1);
    CHECK(trackkind::sort(alone, 0).accompaniments.size() == 1);
    // A file that cannot be read is a vocal track (its sound unknown).
    const std::vector<wizard::DroppedFile> unreadable{wizard::measure(juce::File("/tmp/none.wav"))};
    CHECK(trackkind::sort(unreadable, 0).vocals.size() == 1);
    band.getParentDirectory().deleteRecursively();
}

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
    whatEachFileBecomes();
    toldApartFirst();
    std::printf("TrackDropTests: all passed\n");
    return 0;
}
