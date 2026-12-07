// The song's A4 reference, tempo and time signature (multi-lead plan,
// section 2.11): one for every lead, kept in the session file, each lead
// with a copy - set on the lead on the canvas, the others follow; what stays
// each lead's own does not. The grid, the ruler's mode and the snapping were
// here until 2026-12-03 and are the user's for every project now
// (EditPreferences, EditPreferencesTests). The rig of LeadTracksTests.
#include "../Source/UI/Main/LeadTracks.h"
#include "../Source/Models/SessionSave.h"
#include "../Source/Undo/SongKeyEdits.h"
#include "../Source/Undo/SongSettingsSync.h"
#include "../Source/Models/SessionSerializer.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/Models/BarOne.h"
#include "../Source/Utils/PitchCurveProcessor.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>

namespace
{
using Kind = SessionTrack::Kind;
constexpr int kFrames = 400;
constexpr int kRate = 44100; // the device's: a lead's composite plays without converting

double secondsOf(double frame) { return frame * HOP_SIZE / SAMPLE_RATE; }

struct FakeCanvas : LeadTracks::Canvas
{
    std::unique_ptr<Project> project = std::make_unique<Project>();
    PitchUndoManager* history = nullptr;
    int shows = 0;

    Project* shown() override { return project.get(); }
    std::unique_ptr<Project> take() override { return std::move(project); }
    void show(std::unique_ptr<Project> next, PitchUndoManager& h) override
    {
        project = std::move(next);
        history = &h;
        ++shows;
    }
};

// A lead with something in it: a voice, notes on it, its composite.
std::unique_ptr<Project> lead(double hz, int frames = kFrames)
{
    auto project = std::make_unique<Project>();
    auto& audio = project->getAudioData();
    audio.sampleRate = SAMPLE_RATE;
    audio.melSpectrogram.resize(static_cast<size_t>(frames));
    audio.denseF0.assign(static_cast<size_t>(frames), static_cast<float>(hz));
    audio.f0 = audio.denseF0;
    audio.rawF0 = audio.denseF0;
    audio.voicedMask.assign(static_cast<size_t>(frames), true);
    audio.warpMap.setLength(static_cast<double>(frames));
    audio.waveform.setSize(1, frames * HOP_SIZE);
    for (int i = 0; i < audio.waveform.getNumSamples(); ++i)
        audio.waveform.setSample(0, i, static_cast<float>(0.2 * std::sin(2.0 * 3.14159265358979 * hz * i / SAMPLE_RATE)));
    audio.originalWaveform = audio.waveform;
    project->addNote(Note(20, 60, 65.0f));
    project->addNote(Note(80, 120, 67.0f));
    project->setScaleRootNote(8);
    PitchCurveProcessor::rebuildBaseFromNotes(*project);
    project->setModified(false);
    return project;
}

// An edit as a history step: note 0 to another pitch.
struct NoteTo final : UndoableAction
{
    Project& project;
    float before, after;
    NoteTo(Project& p, float to) : project(p), before(p.getNotes()[0].getMidiNote()), after(to) { redo(); }
    void undo() override { project.getNotes()[0].setMidiNote(before); }
    void redo() override { project.getNotes()[0].setMidiNote(after); }
    juce::String getName() const override { return "note"; }
    bool requiresAudioResynthesis() const override { return false; }
};

void edit(FakeCanvas& canvas, float to)
{
    canvas.history->addAction(std::make_unique<NoteTo>(*canvas.project, to));
}

struct Rig
{
    AudioEngine engine;
    Session session;
    SessionMixer mixer{session};
    FakeCanvas canvas;
    LeadTracks leads{session, mixer, canvas};
    juce::String a, b, band;
    int changes = 0;

    Rig()
    {
        engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
        engine.prepareToPlay(512, kRate);
        a = session.addTrack(Kind::editable, {}, "A");
        b = session.addTrack(Kind::editable, {}, "B");
        band = session.addTrack(Kind::reference, {}, "band");
        mixer.setEngine(&engine);
        mixer.sessionReplaced();
        leads.onChanged = [this] { ++changes; };
        leads.reset(a);
        // A is opened onto the canvas, as the window does.
        canvas.show(lead(220.0), leads.historyOf(a));
        leads.shownProjectReplaced(true);
    }
};


void openB(Rig& rig)
{
    rig.leads.activate(rig.b);
    rig.canvas.show(lead(330.0), rig.leads.historyOf(rig.b));
    rig.leads.shownProjectReplaced(true);
    rig.leads.activate(rig.a);
}

// 1. Set on A: the session and B have them (B in the copy it keeps).
void setOnTheCanvas()
{
    Rig rig;
    openB(rig);
    CHECK(rig.session.getSettings().set);
    auto& a = *rig.canvas.project;
    a.setTimelineTempoBpm(96.5);
    a.setTimelineBeatSignature(6, 8);
    a.setPitchReferenceHz(442);
    a.setTimelineBarOneSeconds(1.234);
    CHECK(rig.leads.syncSettingsFromCanvas());
    const auto& song = rig.session.getSettings();
    CHECK(song.tempoBpm == 96.5 && song.beatNumerator == 6 && song.beatDenominator == 8);
    CHECK(song.pitchReferenceHz == 442);
    const auto* b = rig.leads.projectOf(rig.b);
    CHECK(b->getTimelineTempoBpm() == 96.5 && b->getTimelineBeatNumerator() == 6 && b->getPitchReferenceHz() == 442);
    // The first bar's place is the song's too (2026-12-06).
    CHECK(song.barOneSeconds == 1.234 && b->getTimelineBarOneSeconds() == 1.234);
    // The grid and the ruler's mode are the user's: B has A's without a sync,
    // and the song is not changed by them.
    a.setTimelineGridDivision(TimelineGridDivision::Eighth);
    a.setTimelineDisplayMode(TimelineDisplayMode::Time);
    CHECK(b->getTimelineGridDivision() == TimelineGridDivision::Eighth &&
          b->getTimelineDisplayMode() == TimelineDisplayMode::Time);
    CHECK(!rig.leads.syncSettingsFromCanvas());
    a.setTimelineGridDivision(TimelineGridDivision::Adaptive);
    a.setTimelineDisplayMode(TimelineDisplayMode::Beats);
    CHECK(!rig.leads.syncSettingsFromCanvas()); // nothing new
    // B shown: the same.
    rig.leads.activate(rig.b);
    CHECK(rig.canvas.project->getTimelineTempoBpm() == 96.5);
}

// 2. Given twice: the second time the project is not marked modified.
void twice()
{
    auto project = lead(220.0);
    auto settings = songsettings::fromProject(*project);
    settings.tempoBpm = 100.0;
    CHECK(songsettings::applyTo(settings, *project));
    project->setModified(false);
    CHECK(!songsettings::applyTo(settings, *project));
    CHECK(!project->isModified());
}

// 3. What is each lead's own is not carried: the grid's shading. The
// snapping was each lead's until 2026-12-03; it is the user's now, the same
// for every lead.
void ownStaysOwn()
{
    Rig rig;
    openB(rig);
    const bool bSnap = rig.leads.projectOf(rig.b)->getSnapToSemitones();
    const auto bShading = rig.leads.projectOf(rig.b)->getScaleMode();
    rig.canvas.project->setSnapToSemitones(!bSnap);
    rig.canvas.project->setScaleMode(bShading == ScaleMode::Chromatic ? ScaleMode::Major : ScaleMode::Chromatic);
    rig.canvas.project->setTimelineTempoBpm(140.0);
    rig.leads.syncSettingsFromCanvas();
    CHECK(rig.leads.projectOf(rig.b)->getSnapToSemitones() == !bSnap);
    rig.canvas.project->setSnapToSemitones(bSnap);
    CHECK(rig.leads.projectOf(rig.b)->getScaleMode() == bShading);
    CHECK(rig.leads.projectOf(rig.b)->getTimelineTempoBpm() == 140.0);
}

// 4. The session file there and back; a lead joining a session with them
// takes them; one with none takes the first lead's.
void theFile()
{
    Session session;
    session.addTrack(SessionTrack::Kind::editable);
    SongSettings settings;
    settings.set = true;
    settings.pitchReferenceHz = 438;
    settings.tempoBpm = 72.25;
    settings.beatNumerator = 3;
    settings.beatDenominator = 4;
    settings.barOneSeconds = -0.4375;
    session.setSettings(settings);
    Session read;
    const auto json = SessionSerializer::toJson(session, {});
    CHECK(SessionSerializer::fromJson(read, json, {}));
    CHECK(read.getSettings() == settings && read.sameContentAs(session));
    // No grid or ruler mode in the file; one written before 2026-12-03 does
    // not change the user's.
    const auto text = juce::JSON::toString(json);
    CHECK(!text.contains("gridDivision") && !text.contains("displayMode"));
    EditPreferences::setGrid(TimelineGridDivision::Eighth);
    Session older;
    CHECK(SessionSerializer::fromJson(
        older, juce::JSON::parse(text.replace("\"beatDenominator\"", "\"gridDivision\": 16, \"displayMode\": 1, \"beatDenominator\"")), {}));
    CHECK(EditPreferences::current().grid == TimelineGridDivision::Eighth &&
          EditPreferences::current().displayMode == TimelineDisplayMode::Beats);
    CHECK(older.getSettings() == settings);
    EditPreferences::setGrid(TimelineGridDivision::Adaptive);

    auto project = lead(220.0);
    CHECK(songsettings::adopt(read, *project));
    CHECK(project->getTimelineTempoBpm() == 72.25 && project->getPitchReferenceHz() == 438);
    CHECK(project->getTimelineBarOneSeconds() == -0.4375);

    Session fresh; // none yet (a format 1 file)
    auto first = lead(220.0);
    first->setTimelineTempoBpm(88.0);
    CHECK(!songsettings::adopt(fresh, *first));
    CHECK(fresh.getSettings().set && fresh.getSettings().tempoBpm == 88.0);
    // Only the settings changed: the content differs.
    auto other = fresh;
    auto changed = fresh.getSettings();
    changed.tempoBpm = 89.0;
    other.setSettings(changed);
    CHECK(!other.sameContentAs(fresh));
    changed = fresh.getSettings();
    changed.barOneSeconds = 0.5;
    other.setSettings(changed);
    CHECK(!other.sameContentAs(fresh));
}

// 5. The first bar's place (2026-12-06): a file written before it has 0;
// "bar N starts at the playhead"; the project file there and back.
void theFirstBar()
{
    Session older;
    SongSettings settings;
    settings.set = true;
    settings.tempoBpm = 201.0;
    settings.beatNumerator = 3;
    older.setSettings(settings);
    auto text = juce::JSON::toString(SessionSerializer::toJson(older, {}));
    CHECK(text.contains("barOneSeconds"));
    text = text.replace("\"barOneSeconds\"", "\"unused\"");
    Session read;
    CHECK(SessionSerializer::fromJson(read, juce::JSON::parse(text), {}));
    CHECK(read.getSettings().barOneSeconds == 0.0);

    // 3/4 at 201 BPM: a bar is 3 * 60 / 201 s.
    const double bar = barone::barSeconds(201.0, 3, 4);
    CHECK(std::abs(bar - 180.0 / 201.0) < 1e-12);
    // Bar 5 at 10 s: bar 1 four bars before it.
    CHECK(std::abs(barone::barOneFor(10.0, 5, bar) - (10.0 - 4.0 * bar)) < 1e-12);
    // Bar 1 at 12 s (a long intro): what came before is bar 0, -1 ...
    CHECK(barone::nearestBar(12.0, 12.0, bar) == 1);
    CHECK(barone::nearestBar(12.0 + 2.4 * bar, 12.0, bar) == 3);
    CHECK(barone::nearestBar(12.0 + 2.6 * bar, 12.0, bar) == 4);
    CHECK(barone::nearestBar(12.0 - 1.0 * bar, 12.0, bar) == 0);
    // Put back where it was asked, it is the same bar.
    const double one = barone::barOneFor(7.25, 3, bar);
    CHECK(barone::nearestBar(7.25, one, bar) == 3);
    // Bar 0 or before: bar 1 (nothing is counted before it).
    CHECK(barone::barOneFor(7.25, 0, bar) == 7.25 && barone::barOneFor(7.25, -3, bar) == 7.25);

    // The project file.
    Project project;
    project.setTimelineBarOneSeconds(2.345);
    CHECK(project.isModified());
    const auto file = juce::File::createTempFile(".pitchnet");
    CHECK(ProjectSerializer::saveToFile(project, file));
    Project loaded;
    CHECK(ProjectSerializer::loadFromFile(loaded, file));
    CHECK(loaded.getTimelineBarOneSeconds() == 2.345);
    file.deleteFile();
    // Not a number, or past an hour: held.
    loaded.setTimelineBarOneSeconds(std::nan(""));
    CHECK(loaded.getTimelineBarOneSeconds() == 2.345);
    loaded.setTimelineBarOneSeconds(-1.0e6);
    CHECK(loaded.getTimelineBarOneSeconds() == -kTimelineBarOneLimitSeconds);
    std::printf("  the first bar: ok\n");
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    setOnTheCanvas();
    twice();
    ownStaysOwn();
    theFile();
    theFirstBar();
    std::printf("SongSettingsTests: all passed\n");
    return 0;
}
