// The leads of a session, one on the canvas at a time (multi-lead plan,
// section 2.2; Main/LeadTracks.h): switching moves each Project, never a
// copy; each lead keeps its own history; the song's key reaches every lead;
// the leads put aside play as layers; what counts as unsaved. A real
// Session, SessionMixer and engine; the canvas is a stand-in holding one
// Project, as the window's editor does.
#include "../Source/UI/Main/LeadLoadProgress.h"
#include "../Source/UI/Main/LeadTracks.h"
#include "../Source/Models/SessionSave.h"
#include "../Source/Undo/SongKeyEdits.h"
#include "../Source/Audio/TailPad.h"
#include "../Source/Models/SessionSerializer.h"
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

// 1, 2. Switching moves A's Project aside - the same object - and shows B;
// back again, A's own object, its history still able to undo what was done
// before.
void switching()
{
    Rig rig;
    auto* aProject = rig.canvas.project.get();
    edit(rig.canvas, 70.0f);
    CHECK(rig.leads.activate(rig.b));
    CHECK(rig.leads.activeId() == rig.b);
    CHECK(rig.leads.projectOf(rig.a) == aProject); // the same object, put aside
    CHECK(rig.canvas.project.get() != aProject && rig.canvas.history == &rig.leads.historyOf(rig.b));
    CHECK(!sessionsave::hasContent(*rig.canvas.project)); // B holds nothing yet
    CHECK(rig.leads.status(rig.b) == LeadTracks::Status::empty);
    CHECK(rig.leads.status(rig.a) == LeadTracks::Status::ready);
    // The engine plays A as a layer, B is the voice, B has no layer.
    CHECK(rig.engine.hasLayer(rig.a) && !rig.engine.hasLayer(rig.b));
    CHECK(rig.mixer.getVoiceTrack() == rig.b);
    // Nothing selected comes back selected.
    CHECK(!aProject->getNotes()[0].isSelected());

    CHECK(rig.leads.activate(rig.a));
    CHECK(rig.canvas.project.get() == aProject && rig.canvas.history == &rig.leads.historyOf(rig.a));
    CHECK(!rig.engine.hasLayer(rig.a));
    CHECK(rig.canvas.history->canUndo());
    rig.canvas.history->undo();
    CHECK(aProject->getNotes()[0].getMidiNote() == 65.0f);
}

// 3. Each lead's own history.
void ownHistories()
{
    Rig rig;
    edit(rig.canvas, 66.0f);
    edit(rig.canvas, 67.0f);
    rig.leads.activate(rig.b);
    rig.canvas.show(lead(330.0), rig.leads.historyOf(rig.b)); // B opened
    rig.leads.shownProjectReplaced(true);
    edit(rig.canvas, 70.0f);
    int undoA = 0, undoB = 0;
    while (rig.leads.historyOf(rig.b).canUndo())
    {
        rig.leads.historyOf(rig.b).undo();
        ++undoB;
    }
    rig.leads.activate(rig.a);
    while (rig.leads.historyOf(rig.a).canUndo())
    {
        rig.leads.historyOf(rig.a).undo();
        ++undoA;
    }
    CHECK(undoA == 2 && undoB == 1);
}

// 4, 5. The song's key reaches every lead: changed on A, B has it in its own
// frames (B stretched); A's frames stay. Undone on A, both follow.
void theKeyReachesEveryLead()
{
    Rig rig;
    rig.leads.activate(rig.b);
    auto bProject = lead(330.0);
    bProject->getAudioData().warpMap.setAnchors({{120.0, 150.0}});
    rig.canvas.show(std::move(bProject), rig.leads.historyOf(rig.b));
    rig.leads.shownProjectReplaced(true);
    rig.leads.activate(rig.a);

    const auto before = KeyState::of(*rig.canvas.project);
    auto after = before;
    after.changes = {{150, 9, ScaleMode::Major}};
    rig.canvas.history->addAction(std::make_unique<KeyChangeAction>(*rig.canvas.project, before, after, "key"));
    after.applyTo(*rig.canvas.project);
    rig.leads.syncKeyFromCanvas();
    CHECK(rig.session.getKey().changes.size() == 1);
    CHECK(std::abs(rig.session.getKey().changes[0].seconds - secondsOf(150)) < 1e-9);
    const auto* bAside = rig.leads.projectOf(rig.b);
    CHECK(bAside->getKeyChanges().size() == 1 && bAside->getKeyChanges()[0].sourceFrame == 120);

    rig.leads.activate(rig.b);
    rig.leads.activate(rig.a);
    CHECK(rig.canvas.project->getKeyChanges()[0].sourceFrame == 150); // A's frames did not move

    rig.canvas.history->undo(); // the change of key undone on A
    rig.leads.syncKeyFromCanvas();
    CHECK(rig.session.getKey().changes.empty());
    CHECK(rig.leads.projectOf(rig.b)->getKeyChanges().empty());
}

// 6. A project replacing the canvas's: the session takes its key when it has
// none; a confirmed session key overrides one the project guessed.
void aProjectShown()
{
    Rig rig; // A was shown: the session took A's key (G#)
    CHECK(rig.session.getKey().set && rig.session.getKey().root == 8);
    rig.canvas.project->setKeyConfirmed(true); // confirmed on A (the wizard, a flag)
    rig.leads.syncKeyFromCanvas();
    CHECK(rig.session.getKey().confirmed);
    rig.leads.activate(rig.b);
    auto guessed = lead(330.0);
    guessed->setScaleRootNote(2);
    rig.canvas.show(std::move(guessed), rig.leads.historyOf(rig.b));
    rig.leads.shownProjectReplaced(true);
    CHECK(rig.canvas.project->getScaleRootNote() == 8 && rig.canvas.project->isKeyConfirmed());
    CHECK(rig.leads.isDirty(rig.b)); // it now differs from its file
}

// 7. What is unsaved.
void unsaved()
{
    Rig rig;
    CHECK(!rig.leads.isDirty(rig.a) && !rig.leads.anyDirty());
    edit(rig.canvas, 66.0f);
    CHECK(rig.leads.isDirty(rig.a));
    rig.leads.markSaved(rig.a);
    CHECK(!rig.leads.isDirty(rig.a));
    rig.leads.markUnsaved(rig.a);
    CHECK(rig.leads.isDirty(rig.a));
    rig.leads.markSaved(rig.a);
    // A put aside, unchanged: not dirty. B, with nothing in it: not dirty.
    rig.leads.activate(rig.b);
    CHECK(!rig.leads.isDirty(rig.a) && !rig.leads.isDirty(rig.b));
    // B opened and given a key change: A's copy changes, so A is dirty.
    rig.canvas.show(lead(330.0), rig.leads.historyOf(rig.b));
    rig.leads.shownProjectReplaced(true);
    CHECK(!rig.leads.isDirty(rig.b));
    rig.canvas.project->setKeyChanges({{200, 4, ScaleMode::Major}});
    rig.leads.syncKeyFromCanvas();
    CHECK(rig.leads.isDirty(rig.a) && rig.leads.isDirty(rig.b) && rig.leads.anyDirty());
}

// 8. A lead taken away: from the canvas first, to the one before it.
void removing()
{
    Rig rig;
    rig.leads.activate(rig.b);
    rig.canvas.show(lead(330.0), rig.leads.historyOf(rig.b));
    rig.leads.shownProjectReplaced(true);
    auto* aProject = rig.leads.projectOf(rig.a);
    rig.leads.remove(rig.b);
    CHECK(rig.session.find(rig.b) == nullptr && rig.leads.activeId() == rig.a);
    CHECK(rig.canvas.project.get() == aProject);
    CHECK(!rig.engine.hasLayer(rig.b) && !rig.engine.hasLayer(rig.a));
    // The last lead stays.
    rig.leads.remove(rig.a);
    CHECK(rig.session.find(rig.a) != nullptr && rig.session.editableCount() == 1);
}

// 9. An empty lead shown is an empty Project; it can be left again.
void anEmptyLead()
{
    Rig rig;
    rig.leads.activate(rig.b);
    CHECK(rig.canvas.project != nullptr && rig.canvas.project->getNotes().empty());
    CHECK(rig.leads.activate(rig.a));
    CHECK(rig.leads.projectOf(rig.b) == nullptr); // nothing kept of it
    CHECK(rig.leads.activate(rig.b));
}

// 10. Nothing changes for the lead shown, an id not there, a reference track.
void refused()
{
    Rig rig;
    auto* shown = rig.canvas.project.get();
    const int shows = rig.canvas.shows;
    CHECK(!rig.leads.activate(rig.a));
    CHECK(!rig.leads.activate("nobody"));
    CHECK(!rig.leads.activate(rig.band));
    CHECK(rig.canvas.project.get() == shown && rig.canvas.shows == shows && rig.leads.activeId() == rig.a);
}

// 11. The device changed rate: each lead put aside is given again, once.
void layersAgain()
{
    Rig rig;
    const auto c = rig.session.addTrack(Kind::editable, {}, "C");
    rig.leads.activate(rig.b);
    rig.canvas.show(lead(330.0), rig.leads.historyOf(rig.b));
    rig.leads.shownProjectReplaced(true);
    rig.leads.activate(c);
    CHECK(rig.engine.hasLayer(rig.a) && rig.engine.hasLayer(rig.b));
    rig.engine.removeLayer(rig.a);
    rig.engine.removeLayer(rig.b);
    rig.leads.rebuildLeadLayers();
    CHECK(rig.engine.hasLayer(rig.a) && rig.engine.hasLayer(rig.b) && !rig.engine.hasLayer(c));
}

// 12. A project replacing the canvas's has not met the song's key: nothing
// is taken from it until it has (the window calls canvasReplacing first).
void notMetYet()
{
    Rig rig;
    const auto before = rig.session.getKey();
    rig.leads.canvasReplacing();
    rig.canvas.project->setScaleRootNote(3); // as a project read from elsewhere would be
    CHECK(rig.leads.syncKeyFromCanvas() == songkey::Followed::nothing);
    CHECK(rig.session.getKey() == before);
    rig.leads.shownProjectReplaced(false);
    rig.canvas.project->setKeyChanges({{150, 9, ScaleMode::Major}});
    CHECK(rig.leads.syncKeyFromCanvas() == songkey::Followed::sessionTook);
}

// 13. The lead on the canvas stretched: its changes of key put back where the
// song has them, and the window told so (it redraws the flags).
void stretchedOnTheCanvas()
{
    Rig rig;
    rig.canvas.project->setKeyChanges({{200, 9, ScaleMode::Major}});
    CHECK(rig.leads.syncKeyFromCanvas() == songkey::Followed::sessionTook);
    rig.canvas.project->getAudioData().warpMap.setAnchors({{120.0, 150.0}});
    CHECK(rig.leads.syncKeyFromCanvas() == songkey::Followed::leadReplaced);
    CHECK(rig.canvas.project->getKeyChanges()[0].sourceFrame != 200);
}

// 14. The project's length (TailPad.h on): a lead opened padded longer than
// its content gives the project its length; an accompaniment longer than
// every lead pads them all; set by the user, a step of the song's history.
void projectLength()
{
    tailpad::setEnabled(true);
    Rig rig; // A: 400 frames
    CHECK(rig.leads.timelineFrames() == 400);
    // B opened as saved 600 frames long. Fitted before it gave its length
    // (the panel refreshed while the session is set up): left alone.
    rig.leads.activate(rig.b);
    auto b = lead(330.0);
    CHECK(tailpad::setTimelineFrames(*b, 600));
    rig.leads.canvasReplacing();
    rig.canvas.show(std::move(b), rig.leads.historyOf(rig.b));
    rig.leads.fitLengths();
    CHECK(rig.canvas.project->getAudioData().getNumFrames() == 600);
    rig.leads.shownProjectReplaced(true);
    CHECK(rig.canvas.project->getAudioData().getNumFrames() == 600);
    CHECK(rig.leads.timelineFrames() == 600);
    CHECK(rig.leads.projectOf(rig.a)->getAudioData().getNumFrames() == 600); // A as long
    CHECK(!rig.leads.isDirty(rig.b));                                        // as opened

    // Set by the user: longer, then undone.
    rig.leads.setProjectLength(800 * static_cast<double>(HOP_SIZE) / SAMPLE_RATE, "length");
    CHECK(rig.leads.timelineFrames() == 800);
    CHECK(rig.canvas.project->getAudioData().getNumFrames() == 800 &&
          rig.leads.projectOf(rig.a)->getAudioData().getNumFrames() == 800);
    CHECK(rig.leads.undoTarget().history == &rig.leads.songHistory());
    rig.leads.songHistory().undo();
    CHECK(rig.leads.timelineFrames() == 600 && rig.canvas.project->getAudioData().getNumFrames() == 600);
    // Shorter than the content: as long as the content.
    rig.leads.setProjectLength(1.0, "length");
    CHECK(rig.session.getLengthSeconds() == 0.0 && rig.leads.timelineFrames() >= 400);

    // An accompaniment longer than every lead.
    auto* band = rig.session.find(rig.band);
    band->sampleRate = 48000;
    band->samples = 48000 * 12; // 12 s: 1034 frames
    rig.session.setInstrumental(rig.band);
    rig.leads.fitLengths();
    const int frames = static_cast<int>(std::ceil(12.0 * SAMPLE_RATE / HOP_SIZE));
    CHECK(rig.leads.timelineFrames() == frames);
    CHECK(rig.canvas.project->getAudioData().getNumFrames() == frames);
    CHECK(rig.leads.projectOf(rig.a)->getAudioData().getNumFrames() == frames);
    tailpad::setEnabled(false);
}

// 16. A session opened, its leads read one after another (setOpening): A
// was saved padded to 600 frames because B, read after it, is that long;
// the length the user set is shorter. A is not cut while B is still to come
// (cut and padded again, it would read as changed, and anything in its
// padding would go); as all of them are read, nothing is unsaved. Opened
// without B (its file not found): A is fitted when the opening ends.
void openingLeadByLead()
{
    tailpad::setEnabled(true);
    const auto paddedA = []
    {
        auto a = lead(220.0); // 400 frames recorded
        CHECK(tailpad::setTimelineFrames(*a, 600));
        a->setModified(false);
        return a;
    };
    for (const bool withB : {true, false})
    {
        Rig rig;
        rig.session.setLengthSeconds(secondsOf(450));
        rig.leads.reset(rig.a);
        rig.leads.setOpening(true);
        rig.leads.canvasReplacing();
        rig.canvas.show(paddedA(), rig.leads.historyOf(rig.a));
        rig.leads.shownProjectReplaced(true);
        CHECK(rig.canvas.project->getAudioData().getNumFrames() == 600);
        if (withB)
        {
            rig.leads.activate(rig.b);
            rig.leads.canvasReplacing();
            rig.canvas.show(lead(330.0, 600), rig.leads.historyOf(rig.b));
            rig.leads.shownProjectReplaced(true);
        }
        rig.leads.setOpening(false);
        CHECK(rig.leads.projectOf(rig.a)->getAudioData().getNumFrames() == (withB ? 600 : 450));
        CHECK(rig.leads.timelineFrames() == (withB ? 600 : 450));
        CHECK(rig.leads.isDirty(rig.a) == !withB); // without B it is shorter than saved
        CHECK(!rig.leads.isDirty(rig.b));
    }
    tailpad::setEnabled(false);
}

// 15. The left and right locators: set on A (its loop range), the session
// and B have them; B shown, the same; there and back in the session file.
void locatorsShared()
{
    Rig rig;
    rig.leads.activate(rig.b);
    rig.canvas.show(lead(330.0), rig.leads.historyOf(rig.b));
    rig.leads.shownProjectReplaced(true);
    rig.leads.activate(rig.a);
    rig.canvas.project->setLoopRange(1.0, 2.5);
    rig.canvas.project->setLoopEnabled(true);
    CHECK(rig.leads.syncLocatorsFromCanvas());
    const auto& song = rig.session.getLocators();
    CHECK(song.set && song.left == 1.0 && song.right == 2.5 && song.cycle);
    const auto& loopB = rig.leads.projectOf(rig.b)->getLoopRange();
    CHECK(loopB.startSeconds == 1.0 && loopB.endSeconds == 2.5 && loopB.enabled);
    CHECK(!rig.leads.syncLocatorsFromCanvas());
    rig.leads.activate(rig.b);
    CHECK(rig.canvas.project->getLoopRange().startSeconds == 1.0);
    Session read;
    CHECK(SessionSerializer::fromJson(read, SessionSerializer::toJson(rig.session, {}), {}));
    CHECK(read.getLocators() == song);

    // Cleared (the right one typed at 0, the user, 2026-11-28): the song's
    // and every lead's, the cycle off; switching leads brings none back.
    CHECK(rig.leads.clearLocators());
    CHECK(!rig.session.getLocators().set && rig.session.getLocators() == SongLocators{});
    for (const auto* loop : {&rig.canvas.project->getLoopRange(), &rig.leads.projectOf(rig.a)->getLoopRange()})
        CHECK(loop->startSeconds == 0.0 && loop->endSeconds == 0.0 && !loop->enabled);
    CHECK(!rig.leads.clearLocators()); // nothing left to clear
    rig.leads.activate(rig.a);
    CHECK(rig.canvas.project->getLoopRange().endSeconds == 0.0 && !rig.session.getLocators().set);
    CHECK(SessionSerializer::fromJson(read, SessionSerializer::toJson(rig.session, {}), {}));
    CHECK(!read.getLocators().set);
}

// 17. The leads put aside are heard through everything the window does
// with them (the user, 2026-11-27: the other leads fell silent at some
// point): after each step, every lead put aside with content has its layer,
// audible, at the device's rate.
void heardThroughout()
{
    tailpad::setEnabled(true);
    Rig rig;
    std::vector<juce::String> said;
    const auto allHeard = [&](const char* after)
    {
        bool ok = true;
        for (const auto& id : rig.session.editableIds())
        {
            if (id == rig.leads.activeId() || rig.leads.status(id) != LeadTracks::Status::ready)
                continue;
            const bool here = rig.engine.hasLayer(id) && rig.engine.isLayerAudible(id) &&
                              rig.engine.getLayerRate(id) == rig.engine.getDeviceRate() &&
                              rig.engine.getLayerGainDb(id) > -60.0f;
            if (!here)
                std::printf("  not heard after %s: %s (layer %d audible %d rate %d gain %.1f)\n", after,
                            id.toRawUTF8(), rig.engine.hasLayer(id) ? 1 : 0, rig.engine.isLayerAudible(id) ? 1 : 0,
                            rig.engine.getLayerRate(id), rig.engine.getLayerGainDb(id));
            ok = ok && here;
        }
        CHECK(ok);
    };
    rig.leads.activate(rig.b);
    rig.leads.canvasReplacing();
    rig.canvas.show(lead(330.0, 450), rig.leads.historyOf(rig.b));
    rig.leads.shownProjectReplaced(true);
    rig.mixer.sync();
    allHeard("B shown");
    edit(rig.canvas, 70.0f); // an edit on B
    rig.leads.syncKeyFromCanvas();
    rig.leads.syncSettingsFromCanvas();
    rig.leads.syncLocatorsFromCanvas();
    rig.leads.fitLengths();
    rig.mixer.sync();
    allHeard("an edit on B and the syncs");
    rig.leads.activate(rig.a);
    allHeard("back to A");
    edit(rig.canvas, 62.0f);
    // Undo the step on B (the window shows B first), then the one on A.
    auto step = rig.leads.undoTarget();
    CHECK(step.leadId == rig.a);
    step.history->undo();
    step = rig.leads.undoTarget();
    CHECK(step.leadId == rig.b);
    rig.leads.activate(rig.b);
    step.history->undo();
    rig.mixer.sync();
    allHeard("undo on A, then on B");
    rig.mixer.setMuted(rig.a, true);
    rig.mixer.setMuted(rig.a, false);
    rig.mixer.setSolo(rig.b, true);
    rig.mixer.setSolo(rig.b, false);
    allHeard("mute and solo, back");
    rig.leads.setProjectLength(secondsOf(700), "length");
    rig.mixer.sync();
    allHeard("a longer project");
    // A new lead, read in (the window's lead-load queue).
    const auto c = rig.leads.addLeadAsStep("add");
    rig.leads.activate(c);
    rig.leads.canvasReplacing();
    rig.canvas.show(lead(440.0, 520), rig.leads.historyOf(c));
    rig.leads.shownProjectReplaced(false);
    rig.mixer.sync();
    allHeard("a new lead read in");
    rig.leads.activate(rig.a);
    rig.mixer.sync();
    allHeard("A again");
    rig.leads.removeAsStep(c, "remove");
    rig.mixer.sync();
    allHeard("the new lead removed");
    rig.leads.songHistory().undo();
    rig.mixer.sync();
    allHeard("its removal undone");
    tailpad::setEnabled(false);
}

// 18. A lead with no recording on the canvas (the user, 2026-12-04: a
// project with only an accompaniment plays too): it is as long as the
// project, the engine plays silence that long under the layers, and it
// follows the project's length. With nothing at all, nothing to play.
void playsWithoutARecording()
{
    tailpad::setEnabled(true);
    Rig rig;
    auto* band = rig.session.find(rig.band);
    band->sampleRate = 48000;
    band->samples = 48000 * 12; // 12 s
    rig.session.setInstrumental(rig.band);
    rig.leads.fitLengths();
    rig.leads.activate(rig.b); // B: nothing in it
    rig.leads.fitLengths();
    const double project = rig.leads.timelineFrames() * static_cast<double>(HOP_SIZE) / SAMPLE_RATE;
    CHECK(project >= 12.0);
    const auto& empty = rig.canvas.project->getAudioData();
    CHECK(!sessionsave::hasContent(*rig.canvas.project));
    CHECK(rig.leads.hasLength()); // its length can be shown and set
    CHECK(std::abs(empty.getDuration() - project) < 1e-3);
    rig.engine.loadProjectAudio(empty);
    CHECK(std::abs(rig.engine.getDuration() - project) < 1e-3);
    rig.engine.play();
    CHECK(rig.engine.isPlaying());
    rig.engine.stop();
    // A holds no length of its own: nothing saved changes.
    CHECK(rig.leads.projectOf(rig.a)->getAudioData().emptyTimelineSeconds == 0.0f);
    // A longer project: B follows.
    rig.leads.setProjectLength(20.0, "length");
    CHECK(std::abs(rig.canvas.project->getAudioData().getDuration() - 20.0f) < 0.05f);
    tailpad::setEnabled(false);

    // Nothing at all: no length, nothing to play.
    {
        Session session;
        SessionMixer mixer{session};
        FakeCanvas canvas;
        LeadTracks leads{session, mixer, canvas};
        const auto only = session.addTrack(Kind::editable, {}, "A");
        leads.reset(only);
        CHECK(!leads.hasLength());
    }
    Project nothing;
    CHECK(nothing.getAudioData().getDuration() == 0.0f);
    AudioEngine engine;
    engine.prepareToPlay(512, kRate);
    engine.loadProjectAudio(nothing.getAudioData());
    engine.play();
    CHECK(!engine.isPlaying());
}
} // namespace

// A session's leads in one bar (the user, 2026-11-29: back to 0 % for each
// track, it flashed): each track an equal share, read then linked, never
// back from one step or track to the next, 100 % at the last's end.
static void oneBarForAllLeads()
{
  constexpr int total = 5;
  double last = 0.0;
  CHECK(leadload::bar(0, total, leadload::kWhole, 0.0) == 0.0);
  for (int finished = 0; finished < total; ++finished)
  {
    for (const auto phase : {leadload::kReadTrackFile, leadload::kLinkRecording})
      for (double done = 0.0; done <= 1.0; done += 0.125)
      {
        const double now = leadload::bar(finished, total, phase, done);
        CHECK(now >= last - 1e-12 && now - last <= 0.2 / total + 1e-9);
        last = now;
      }
    // Between two: where the last one ended.
    CHECK(std::abs(leadload::bar(finished + 1, total, leadload::kWhole, 0.0) - last) < 1e-12);
  }
  CHECK(std::abs(last - 1.0) < 1e-12);
  CHECK(std::abs(leadload::bar(2, total, leadload::kLinkRecording, 0.5) - (2.0 + 0.525) / 5.0) < 1e-12);
  // One alone: its own progress.
  CHECK(leadload::bar(0, 0, leadload::kWhole, 0.4) == 0.4);
}

// What a lead's card says while the leads are read in (the user,
// 2026-11-30: one being analysed said "drop a recording here").
static void whileTheLeadsAreReadIn()
{
    const std::vector<juce::String> queue{"c", "d"};
    const std::map<juce::String, juce::File> given{{"c", juce::File("/tmp/c.wav")}};
    using leadload::Opening;
    CHECK(leadload::opening("b", "b", juce::File("/tmp/b.wav"), queue, given, {}) == Opening::analysing);
    CHECK(leadload::opening("b", "b", juce::File("/tmp/b.pitchnet"), queue, given, {}) == Opening::reading);
    CHECK(leadload::opening("c", "b", juce::File("/tmp/b.wav"), queue, given, juce::File("/tmp/c.pitchnet")) ==
          Opening::analysing); // the file given to it, not its track file
    CHECK(leadload::opening("d", "b", juce::File("/tmp/b.wav"), queue, given, juce::File("/tmp/d.pitchnet")) ==
          Opening::reading); // a session's: its track file
    CHECK(leadload::opening("e", "b", juce::File("/tmp/b.wav"), queue, given, {}) == Opening::none);
    CHECK(leadload::opening("e", "", {}, {}, {}, {}) == Opening::none);
}

int main()
{
    oneBarForAllLeads();
    whileTheLeadsAreReadIn();
    juce::ScopedJuceInitialiser_GUI juce;
    switching();
    ownHistories();
    theKeyReachesEveryLead();
    aProjectShown();
    unsaved();
    removing();
    anEmptyLead();
    refused();
    layersAgain();
    notMetYet();
    stretchedOnTheCanvas();
    projectLength();
    locatorsShared();
    openingLeadByLead();
    heardThroughout();
    playsWithoutARecording();
    std::printf("LeadTracksTests: all passed\n");
    return 0;
}
