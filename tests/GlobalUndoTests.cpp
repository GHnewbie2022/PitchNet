// Cubase's undo (multi-lead plan, section 2.12; Main/LeadTracks.h): every
// lead's history and the song's in one order - undo takes the latest step of
// them all, telling which lead it is on; a new step anywhere lets go of what
// could be redone; the song's key as a step of its own. And a history no one
// numbers (the plug-in's) as before. The rig of LeadTracksTests.
#include "../Source/UI/Main/LeadTracks.h"
#include "../Source/Models/SessionSave.h"
#include "../Source/Undo/SongKeyEdits.h"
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


using Step = LeadTracks::HistoryStep;

// The song's key edited on the canvas, as the window does on a flag let go.
void keyEdit(Rig& rig, int frame)
{
    rig.canvas.project->setKeyChanges({{frame, 9, ScaleMode::Major}});
    rig.canvas.project->setKeyConfirmed(true);
    rig.leads.recordSongKeyStep("key");
}

// Undo as the window does: the lead first, then the step.
Step undo(Rig& rig)
{
    const auto step = rig.leads.undoTarget();
    if (step.leadId.isNotEmpty() && step.leadId != rig.leads.activeId())
        rig.leads.activate(step.leadId);
    if (step.history != nullptr)
        step.history->undo();
    rig.leads.syncKeyFromCanvas();
    return step;
}

Step redo(Rig& rig)
{
    const auto step = rig.leads.redoTarget();
    if (step.leadId.isNotEmpty() && step.leadId != rig.leads.activeId())
        rig.leads.activate(step.leadId);
    if (step.history != nullptr)
        step.history->redo();
    rig.leads.syncKeyFromCanvas();
    return step;
}

// B opened with content beside A.
void openB(Rig& rig)
{
    rig.leads.activate(rig.b);
    rig.canvas.show(lead(330.0), rig.leads.historyOf(rig.b));
    rig.leads.shownProjectReplaced(true);
    rig.leads.activate(rig.a);
}

// 1, 2. A two steps, the key one, B one: undo takes B's (switching to B),
// the song's (no switch), then A's two (switching back).
void theOrder()
{
    Rig rig;
    openB(rig);
    edit(rig.canvas, 66.0f);
    edit(rig.canvas, 67.0f);
    keyEdit(rig, 150);
    rig.leads.activate(rig.b);
    edit(rig.canvas, 70.0f);
    rig.leads.activate(rig.a);

    auto step = rig.leads.undoTarget();
    CHECK(step.history == &rig.leads.historyOf(rig.b) && step.leadId == rig.b); // on B: switch first
    undo(rig);
    CHECK(rig.leads.activeId() == rig.b && rig.canvas.project->getNotes()[0].getMidiNote() == 65.0f);

    step = rig.leads.undoTarget();
    CHECK(step.history == &rig.leads.songHistory() && step.leadId.isEmpty()); // the song's: no switch
    undo(rig);
    CHECK(rig.leads.activeId() == rig.b);
    CHECK(rig.session.getKey().changes.empty() && rig.leads.projectOf(rig.a)->getKeyChanges().empty());

    CHECK(undo(rig).leadId == rig.a);
    CHECK(rig.leads.activeId() == rig.a && rig.canvas.project->getNotes()[0].getMidiNote() == 66.0f);
    CHECK(undo(rig).leadId == rig.a);
    CHECK(rig.canvas.project->getNotes()[0].getMidiNote() == 65.0f);
    CHECK(!rig.leads.canUndo());

    // 4. Redone in the opposite order.
    CHECK(redo(rig).leadId == rig.a);
    CHECK(rig.canvas.project->getNotes()[0].getMidiNote() == 66.0f);
    CHECK(redo(rig).leadId == rig.a);
    CHECK(redo(rig).history == &rig.leads.songHistory());
    CHECK(rig.session.getKey().changes.size() == 1);
    CHECK(redo(rig).leadId == rig.b);
    CHECK(rig.leads.activeId() == rig.b && rig.canvas.project->getNotes()[0].getMidiNote() == 70.0f);
    CHECK(!rig.leads.canRedo());
}

// 3. Two undone, then a new step: nothing anywhere can be redone.
void aNewStepLetsGo()
{
    Rig rig;
    openB(rig);
    edit(rig.canvas, 66.0f);
    keyEdit(rig, 150);
    rig.leads.activate(rig.b);
    edit(rig.canvas, 70.0f);
    undo(rig);
    undo(rig);
    CHECK(rig.leads.canRedo());
    CHECK(rig.leads.songHistory().canRedo() && rig.leads.historyOf(rig.b).canRedo());
    rig.leads.activate(rig.a);
    edit(rig.canvas, 68.0f); // a new step on A
    CHECK(!rig.leads.canRedo());
    CHECK(!rig.leads.songHistory().canRedo() && !rig.leads.historyOf(rig.b).canRedo());
}

// 5. A history no one numbers (the plug-in's): as before.
void unnumbered()
{
    Project project;
    project.addNote(Note(0, 10, 60.0f));
    PitchUndoManager history;
    history.addAction(std::make_unique<NoteTo>(project, 61.0f));
    history.addAction(std::make_unique<NoteTo>(project, 62.0f));
    CHECK(history.undoSerial() == 0 && history.redoSerial() == 0);
    CHECK(history.canUndo());
    history.undo();
    CHECK(project.getNotes()[0].getMidiNote() == 61.0f && history.canRedo());
    history.redo();
    CHECK(project.getNotes()[0].getMidiNote() == 62.0f && !history.canRedo());
    history.undo();
    history.addAction(std::make_unique<NoteTo>(project, 63.0f));
    CHECK(!history.canRedo());
}

// 6. The key step undone: the session's key and every lead's copy back.
void theKeyStep()
{
    Rig rig;
    openB(rig);
    const auto before = rig.session.getKey();
    keyEdit(rig, 150);
    CHECK(rig.leads.projectOf(rig.b)->getKeyChanges().size() == 1);
    CHECK(rig.leads.songHistory().canUndo());
    // Nothing changed: no step.
    rig.leads.recordSongKeyStep("again");
    rig.leads.songHistory().undo();
    CHECK(rig.session.getKey() == before);
    CHECK(rig.canvas.project->getKeyChanges().empty() && rig.leads.projectOf(rig.b)->getKeyChanges().empty());
    CHECK(!rig.leads.songHistory().canUndo());
    rig.leads.songHistory().redo();
    CHECK(rig.session.getKey().changes.size() == 1 && rig.leads.projectOf(rig.b)->getKeyChanges().size() == 1);
}

// 7. A lead removed, then undone: the same Project object back where it
// was, its own history still able to undo; while it is away, its history is
// not one undo can take from.
void aLeadRemovedAndBack()
{
    Rig rig;
    openB(rig);
    rig.leads.activate(rig.b);
    edit(rig.canvas, 71.0f);
    auto* bProject = rig.canvas.project.get();
    rig.leads.activate(rig.a);
    const int index = rig.session.indexOf(rig.b);
    CHECK(rig.leads.removeAsStep(rig.b, "remove"));
    CHECK(rig.session.find(rig.b) == nullptr && !rig.engine.hasLayer(rig.b));
    CHECK(rig.leads.projectOf(rig.b) == nullptr);
    // B's own step is not taken while B is away: the song's (the removal) is.
    CHECK(rig.leads.undoTarget().history == &rig.leads.songHistory());
    rig.leads.songHistory().undo();
    CHECK(rig.session.indexOf(rig.b) == index && rig.leads.projectOf(rig.b) == bProject);
    CHECK(rig.engine.hasLayer(rig.b));
    // Its own history: undo goes there next (switching to it).
    CHECK(undo(rig).leadId == rig.b);
    CHECK(rig.canvas.project.get() == bProject && bProject->getNotes()[0].getMidiNote() == 65.0f);
    // The last lead never goes.
    CHECK(rig.leads.removeAsStep(rig.b, "remove"));
    CHECK(rig.session.editableCount() == 1 && !rig.leads.removeAsStep(rig.a, "remove"));
    CHECK(rig.session.find(rig.a) != nullptr);
}

// 8. A lead added, as a step: undone it goes, done again it is back (with
// its history).
void aLeadAdded()
{
    Rig rig;
    const int leads = rig.session.editableCount();
    const auto c = rig.leads.addLeadAsStep("add");
    CHECK(rig.session.editableCount() == leads + 1 && rig.session.find(c)->isEditable());
    CHECK(rig.leads.undoTarget().history == &rig.leads.songHistory());
    rig.leads.songHistory().undo();
    CHECK(rig.session.find(c) == nullptr && rig.session.editableCount() == leads);
    rig.leads.songHistory().redo();
    CHECK(rig.session.find(c) != nullptr && rig.session.editableCount() == leads + 1);
    // One the wizard adds as the new project begins: no step, undo leaves it.
    rig.leads.songHistory().clear();
    const auto d = rig.leads.addLead();
    CHECK(rig.session.find(d) != nullptr && rig.leads.status(d) == LeadTracks::Status::empty);
    CHECK(!rig.leads.songHistory().canUndo() && rig.leads.undoTarget().history != &rig.leads.songHistory());
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    theOrder();
    aNewStepLetsGo();
    unnumbered();
    theKeyStep();
    aLeadRemovedAndBack();
    aLeadAdded();
    std::printf("GlobalUndoTests: all passed\n");
    return 0;
}
