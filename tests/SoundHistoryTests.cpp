// Undo and redo give back the sound sample for sample (Undo/SoundHistory.h,
// spec undo-sound.md).
#include "../Source/Models/Project.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Undo/SoundHistory.h"
#include "TestAssert.h"
#include <cmath>
#include <iostream>

namespace
{
constexpr int kHop = 16; // samples per frame in these tests
constexpr int kFrames = 400;

// A note's pitch offset changed: what a render reads.
class SetPitch final : public UndoableAction
{
public:
    SetPitch(Project& project, std::uint64_t uid, float before, float after, bool render = true)
        : project(project), uid(uid), before(before), after(after), render(render) {}
    void undo() override { set(before); }
    void redo() override { set(after); }
    juce::String getName() const override { return "pitch"; }
    bool requiresAudioResynthesis() const override { return render; }

private:
    void set(float value)
    {
        for (auto& note : project.getNotes())
            if (note.getUid() == uid)
            {
                note.setPitchOffset(value);
                note.markDirty();
                note.markSynthDirty();
            }
    }
    Project& project;
    std::uint64_t uid;
    float before, after;
    bool render;
};

// A warp edit: a new map, the composite to be laid out again (as
// warp::apply does; the curves and notes it also moves do not matter here).
class SetMap final : public UndoableAction
{
public:
    SetMap(Project& project, warp::WarpMap before, warp::WarpMap after)
        : project(project), before(std::move(before)), after(std::move(after)) {}
    void undo() override { set(before); }
    void redo() override { set(after); }
    juce::String getName() const override { return "warp"; }
    bool requiresAudioResynthesis() const override { return true; }

private:
    void set(const warp::WarpMap& map)
    {
        auto& audio = project.getAudioData();
        if (!audio.compositeMapKnown)
        {
            audio.compositeMap = audio.warpMap;
            audio.compositeMapKnown = true;
        }
        audio.warpMap = map;
        audio.warpLayoutPending = true;
    }
    Project& project;
    warp::WarpMap before, after;
};

warp::WarpMap mapWith(double source, double destination)
{
    warp::WarpMap map(static_cast<double>(kFrames));
    map.setAnchors({{source, destination}});
    return map;
}

void setUp(Project& project)
{
    for (int i = 0; i < 4; ++i)
        project.addNote(Note(i * 100, i * 100 + 80, 60.0f + i));
    auto& composite = project.getAudioData().waveform;
    composite.setSize(2, kFrames * kHop);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < composite.getNumSamples(); ++i)
            composite.setSample(ch, i, 0.1f * std::sin(0.01f * static_cast<float>(i + ch)));
}

Note& noteAt(Project& project, int index) { return project.getNotes()[static_cast<size_t>(index)]; }

// What the real render does that matters here: it writes the dirty notes,
// and what it writes leans on what the composite held (its splices are found
// there), so rendering the same settings twice does not give the same sound.
void render(Project& project)
{
    auto& audio = project.getAudioData();
    auto& composite = audio.waveform;
    if (audio.warpLayoutPending)
    {
        // What warp::layOut does that matters here: the recording stretched
        // by the map (at the analysis rate, and at the recording's own rate
        // and channels), the composite made that again, every edited note
        // queued. The stretch leans on what was there before, like the
        // render, so laying out the same map twice drifts too.
        const double shift = audio.warpMap.isIdentity() ? 0.0 : audio.warpMap.anchors()[0].destination -
                                                                  audio.warpMap.anchors()[0].source;
        const auto stretch = [&](juce::AudioBuffer<float>& into, int channels, int length)
        {
            if (audio.warpMap.isIdentity())
            {
                into.setSize(0, 0);
                return;
            }
            juce::AudioBuffer<float> held;
            held.makeCopyOf(into);
            into.setSize(channels, length);
            for (int ch = 0; ch < channels; ++ch)
                for (int i = 0; i < length; ++i)
                    into.setSample(ch, i, 0.1f * std::sin(0.01f * static_cast<float>(i - shift * kHop)) +
                                              (ch < held.getNumChannels() && i < held.getNumSamples()
                                                   ? 0.001f * held.getSample(ch, i)
                                                   : 0.0f));
        };
        stretch(audio.warpedOriginal, 2, composite.getNumSamples());
        stretch(audio.warpedSourceAudio, 1, composite.getNumSamples() * 2);
        audio.stretchKinds.assign(audio.warpMap.isIdentity() ? 0 : kFrames,
                                  static_cast<std::uint8_t>(shift));
        for (int ch = 0; ch < composite.getNumChannels(); ++ch)
            for (int i = 0; i < composite.getNumSamples(); ++i)
                composite.setSample(ch, i, audio.warpMap.isIdentity()
                                               ? 0.1f * std::sin(0.01f * static_cast<float>(i + ch))
                                               : audio.warpedOriginal.getSample(ch, i) +
                                                     0.001f * composite.getSample(ch, i));
        for (auto& note : project.getNotes())
            if (note.getPitchOffset() != 0.0f)
                note.markDirty();
        audio.compositeMap = audio.warpMap;
        audio.compositeMapKnown = true;
        audio.warpLayoutPending = false;
    }
    for (auto& note : project.getNotes())
    {
        if (!note.isDirty())
            continue;
        for (int ch = 0; ch < composite.getNumChannels(); ++ch)
            for (int i = note.getStartFrame() * kHop; i < note.getEndFrame() * kHop; ++i)
            {
                const float held = composite.getSample(ch, i);
                composite.setSample(ch, i, 0.2f * std::sin(0.02f * static_cast<float>(i) *
                                                           (1.0f + note.getPitchOffset())) +
                                               0.001f * held);
            }
        note.setRenderedEdit(note.getPitchOffset() != 0.0f);
        note.setSynthDirty(false);
    }
    project.clearAllDirty();
}

juce::AudioBuffer<float> copyOf(const juce::AudioBuffer<float>& buffer)
{
    juce::AudioBuffer<float> copy;
    copy.makeCopyOf(buffer);
    return copy;
}

bool identical(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    return a.getNumSamples() == b.getNumSamples() && a.getNumChannels() == b.getNumChannels() &&
           soundhistory::differingRanges(a, b, 0).empty();
}

// One edit as the app does it: applied, added, rendered, settled.
UndoableAction* edit(Project& project, PitchUndoManager& history, int index, float to,
                     bool renderIt = true)
{
    auto& note = noteAt(project, index);
    auto action = std::make_unique<SetPitch>(project, note.getUid(), note.getPitchOffset(), to);
    action->redo();
    auto* raw = action.get();
    history.addAction(std::move(action));
    if (renderIt)
    {
        render(project);
        soundhistory::settle(project, project.getSoundLedger(), &history);
    }
    return raw;
}

// Undo or redo as MainComponent does: the step, then its sound pasted or
// rendered. Returns whether it was pasted with nothing left to render.
bool step(Project& project, PitchUndoManager& history, bool redo)
{
    if (redo)
        history.redo();
    else
        history.undo();
    auto* action = redo ? history.undoAt(0) : history.redoAt(0);
    auto& ledger = project.getSoundLedger();
    auto answer = soundhistory::answerFor(ledger, redo, *action, history, true);
    bool pasted = false;
    if (answer && soundhistory::apply(project, ledger, *answer, !answer->chain.empty()))
        pasted = answer->rerender.empty();
    if (project.hasDirtyNotes() || project.getAudioData().warpLayoutPending)
        render(project);
    soundhistory::settle(project, ledger, &history);
    return pasted;
}

void wire(Project& project, PitchUndoManager& history)
{
    history.onSoundStepAdded = [&project](UndoableAction& action)
    { soundhistory::recordAdd(project.getSoundLedger(), action, true); };
    soundhistory::settle(project, project.getSoundLedger(), &history); // the sound it opened with
}
} // namespace

int main()
{
    // Differing runs, joined across small gaps, per sample over all channels.
    {
        juce::AudioBuffer<float> a(2, 1000), b(2, 1000);
        a.clear();
        b.clear();
        b.setSample(1, 10, 1.0f);
        b.setSample(0, 50, 1.0f);
        b.setSample(0, 500, 1.0f);
        const auto joined = soundhistory::differingRanges(a, b, 64);
        CHECK(joined.size() == 2);
        CHECK((joined[0] == soundhistory::Range{10, 51}));
        CHECK((joined[1] == soundhistory::Range{500, 501}));
        CHECK(soundhistory::differingRanges(a, b, 0).size() == 3);
        b.setSample(0, 999, -0.0f); // a different bit pattern counts
        CHECK(soundhistory::differingRanges(a, b, 0).size() == 4);
        CHECK(soundhistory::differingRanges(a, a, 64).empty());
    }

    // The drift itself: rendering the undone settings again does not give the
    // sound back (why the patches exist).
    {
        Project project;
        setUp(project);
        const auto before = copyOf(project.getAudioData().waveform);
        noteAt(project, 1).setPitchOffset(0.5f);
        noteAt(project, 1).markDirty();
        render(project);
        noteAt(project, 1).setPitchOffset(0.0f);
        noteAt(project, 1).markDirty();
        render(project);
        CHECK(!identical(before, project.getAudioData().waveform));
    }

    // Undo and redo paste back sample for sample, through several steps, with
    // the notes' render state.
    {
        Project project;
        setUp(project);
        PitchUndoManager history;
        wire(project, history);
        const auto s0 = copyOf(project.getAudioData().waveform);
        const auto notes0 = soundhistory::capture(project);
        edit(project, history, 1, 0.5f);
        const auto s1 = copyOf(project.getAudioData().waveform);
        const auto notes1 = soundhistory::capture(project);
        edit(project, history, 2, -0.3f);
        const auto s2 = copyOf(project.getAudioData().waveform);
        CHECK(history.undoAt(0)->soundPatch != nullptr);
        CHECK(history.undoAt(0)->soundPatch->steps == 1);

        CHECK(step(project, history, false));
        CHECK(identical(project.getAudioData().waveform, s1));
        CHECK(soundhistory::sameRenderState(soundhistory::capture(project), notes1));
        CHECK(!project.hasDirtyNotes());
        CHECK(step(project, history, false));
        CHECK(identical(project.getAudioData().waveform, s0));
        CHECK(soundhistory::sameRenderState(soundhistory::capture(project), notes0));
        CHECK(!noteAt(project, 1).hasRenderedEdit());
        CHECK(step(project, history, true));
        CHECK(identical(project.getAudioData().waveform, s1));
        CHECK(step(project, history, true));
        CHECK(identical(project.getAudioData().waveform, s2));
        // Round trips many times over: still the same samples.
        for (int i = 0; i < 5; ++i)
        {
            CHECK(step(project, history, false));
            CHECK(step(project, history, true));
        }
        CHECK(identical(project.getAudioData().waveform, s2));
        CHECK(soundhistory::bytesHeld(project.getSoundLedger(), history) > 0);
    }

    // Undone while its render was still running (never settled): back to the
    // sound before it, whatever the render had written already.
    {
        Project project;
        setUp(project);
        PitchUndoManager history;
        wire(project, history);
        const auto s0 = copyOf(project.getAudioData().waveform);
        edit(project, history, 1, 0.5f, false);
        render(project); // it wrote, but the sound never settled
        history.undo();
        auto& ledger = project.getSoundLedger();
        auto answer = soundhistory::answerFor(ledger, false, *history.redoAt(0), history, true);
        CHECK(answer.has_value());
        CHECK(answer->chain.empty() && answer->rerender.empty());
        CHECK(soundhistory::apply(project, ledger, *answer, false));
        CHECK(identical(project.getAudioData().waveform, s0));
        CHECK(!project.hasDirtyNotes());
        CHECK(ledger.open.empty());
    }

    // Two steps rendered together (the second done while the first rendered):
    // undoing the second pastes the sound before both and renders only the
    // first from there; then both ways paste.
    {
        Project project;
        setUp(project);
        PitchUndoManager history;
        wire(project, history);
        const auto s0 = copyOf(project.getAudioData().waveform);
        auto* first = edit(project, history, 1, 0.5f, false);
        auto* second = edit(project, history, 2, -0.3f, false);
        render(project);
        soundhistory::settle(project, project.getSoundLedger(), &history);
        const auto both = copyOf(project.getAudioData().waveform);
        CHECK(second->soundPatch != nullptr && second->soundPatch->steps == 2);
        CHECK(first->soundPatch == nullptr);

        // What doing the first alone from s0 sounds like.
        Project alone;
        setUp(alone);
        noteAt(alone, 1).setPitchOffset(0.5f);
        noteAt(alone, 1).markDirty();
        render(alone);
        const auto firstAlone = copyOf(alone.getAudioData().waveform);

        history.undo();
        auto& ledger = project.getSoundLedger();
        auto answer = soundhistory::answerFor(ledger, false, *second, history, true);
        CHECK(answer.has_value());
        CHECK(answer->rerender.size() == 1 && answer->rerender[0] == first);
        CHECK(soundhistory::apply(project, ledger, *answer, true));
        CHECK(identical(project.getAudioData().waveform, s0));
        CHECK(noteAt(project, 1).isDirty());   // the first, to render again
        CHECK(!noteAt(project, 2).isDirty());  // the one undone stays as it was before
        CHECK(noteAt(project, 1).getPitchOffset() == 0.5f);
        render(project);
        soundhistory::settle(project, ledger, &history);
        CHECK(identical(project.getAudioData().waveform, firstAlone));
        CHECK(first->soundPatch != nullptr && first->soundPatch->steps == 1);

        CHECK(step(project, history, true)); // back to both: paste
        CHECK(identical(project.getAudioData().waveform, both));
        CHECK(step(project, history, false)); // and the first alone again: paste
        CHECK(identical(project.getAudioData().waveform, firstAlone));
        CHECK(step(project, history, false));
        CHECK(identical(project.getAudioData().waveform, s0));
        CHECK(step(project, history, true));
        CHECK(step(project, history, true));
        CHECK(identical(project.getAudioData().waveform, both));
    }

    // Something changed the composite outside the history (a settings change
    // rendered everything): the steps before it are rendered again, and a
    // step rendered back gets its patch the other way.
    {
        Project project;
        setUp(project);
        PitchUndoManager history;
        wire(project, history);
        auto* action = edit(project, history, 1, 0.5f);
        auto& composite = project.getAudioData().waveform;
        composite.setSample(0, 5, 0.75f); // not a step
        soundhistory::settle(project, project.getSoundLedger(), &history);
        const auto after = copyOf(composite);
        CHECK(!step(project, history, false)); // rendered
        CHECK(action->soundPatch != nullptr);
        CHECK(step(project, history, true)); // the patch rendering left: pasted
        CHECK(identical(composite, after));
    }

    // A composite that is not the reference (changed and never settled) is
    // not pasted onto, and nothing is changed.
    {
        Project project;
        setUp(project);
        PitchUndoManager history;
        wire(project, history);
        edit(project, history, 1, 0.5f);
        project.getAudioData().waveform.setSample(1, 7, 0.5f);
        const auto changed = copyOf(project.getAudioData().waveform);
        history.undo();
        auto& ledger = project.getSoundLedger();
        const auto token = ledger.token;
        auto answer = soundhistory::answerFor(ledger, false, *history.redoAt(0), history, true);
        CHECK(answer.has_value());
        CHECK(!soundhistory::apply(project, ledger, *answer, true));
        CHECK(identical(project.getAudioData().waveform, changed));
        CHECK(ledger.token == token);
    }

    // A step that is not safe to paste (an edit of several projects at once)
    // is rendered, and leaves no patch.
    {
        Project project;
        setUp(project);
        PitchUndoManager history;
        history.onSoundStepAdded = [&project](UndoableAction& action)
        { soundhistory::recordAdd(project.getSoundLedger(), action, false); };
        soundhistory::settle(project, project.getSoundLedger(), &history);
        auto* action = edit(project, history, 1, 0.5f);
        CHECK(action->soundPatch == nullptr);
    }

    // A note the saved state does not know (here: added since) stops the paste.
    {
        Project project;
        setUp(project);
        PitchUndoManager history;
        wire(project, history);
        edit(project, history, 1, 0.5f);
        history.undo();
        project.addNote(Note(380, 390, 70.0f));
        auto& ledger = project.getSoundLedger();
        auto answer = soundhistory::answerFor(ledger, false, *history.redoAt(0), history, true);
        CHECK(answer.has_value());
        CHECK(!soundhistory::apply(project, ledger, *answer, true));
    }

    // Warp steps (the user, 2026-12-07: no waiting for the layout): the
    // composite, the stretched recording at both rates, the map it is laid
    // out for and the stretch kinds all come back, from no warp at all to
    // two maps and back, every way pasted.
    {
        Project project;
        setUp(project);
        PitchUndoManager history;
        wire(project, history);
        struct Sound
        {
            juce::AudioBuffer<float> composite, warped, warpedSource;
            warp::WarpMap map, compositeMap;
            std::vector<std::uint8_t> kinds;
        };
        const auto take = [&project]()
        {
            const auto& audio = project.getAudioData();
            Sound sound;
            sound.composite.makeCopyOf(audio.waveform);
            sound.warped.makeCopyOf(audio.warpedOriginal);
            sound.warpedSource.makeCopyOf(audio.warpedSourceAudio);
            sound.map = audio.warpMap;
            sound.compositeMap = audio.compositeMap;
            sound.kinds = audio.stretchKinds;
            return sound;
        };
        const auto is = [&project](const Sound& sound)
        {
            const auto& audio = project.getAudioData();
            return identical(audio.waveform, sound.composite) &&
                   identical(audio.warpedOriginal, sound.warped) &&
                   identical(audio.warpedSourceAudio, sound.warpedSource) &&
                   audio.warpMap == sound.map && audio.compositeMap == sound.compositeMap &&
                   audio.stretchKinds == sound.kinds && !audio.warpLayoutPending &&
                   !project.hasDirtyNotes();
        };
        const auto warpTo = [&](const warp::WarpMap& map)
        {
            auto action = std::make_unique<SetMap>(project, project.getAudioData().warpMap, map);
            action->redo();
            history.addAction(std::move(action));
            render(project);
            render(project); // the edited notes it queued
            soundhistory::settle(project, project.getSoundLedger(), &history);
        };

        edit(project, history, 1, 0.5f);
        const auto s1 = take();
        warpTo(mapWith(100.0, 110.0));
        const auto s2 = take();
        CHECK(s2.warped.getNumSamples() > 0 && s2.warpedSource.getNumChannels() == 1);
        CHECK(history.undoAt(0)->soundPatch != nullptr);
        CHECK(history.undoAt(0)->soundPatch->warped.resized); // appeared with the first warp
        warpTo(mapWith(100.0, 95.0));
        const auto s3 = take();
        CHECK(!history.undoAt(0)->soundPatch->warped.resized);
        edit(project, history, 2, -0.3f);
        const auto s4 = take();

        // Laying out the map of s2 again does not give s2 back (why it is kept).
        {
            Project again(project);
            again.getAudioData().warpMap = s2.map;
            again.getAudioData().warpLayoutPending = true;
            render(again);
            render(again);
            CHECK(!identical(again.getAudioData().waveform, s2.composite));
        }

        for (int round = 0; round < 3; ++round)
        {
            CHECK(step(project, history, false));
            CHECK(is(s3));
            CHECK(step(project, history, false));
            CHECK(is(s2));
            CHECK(step(project, history, false));
            CHECK(is(s1));
            CHECK(project.getAudioData().warpedOriginal.getNumSamples() == 0);
            CHECK(step(project, history, true));
            CHECK(is(s2));
            CHECK(step(project, history, true));
            CHECK(is(s3));
            CHECK(step(project, history, true));
            CHECK(is(s4));
        }
    }

    // A warp step whose sound is laid out for another map than the project
    // now has is not pasted, and nothing changes.
    {
        Project project;
        setUp(project);
        PitchUndoManager history;
        wire(project, history);
        edit(project, history, 1, 0.5f);
        auto action = std::make_unique<SetMap>(project, project.getAudioData().warpMap,
                                               mapWith(100.0, 110.0));
        action->redo();
        history.addAction(std::move(action));
        render(project);
        render(project);
        soundhistory::settle(project, project.getSoundLedger(), &history);
        history.undo();
        project.getAudioData().warpMap = mapWith(200.0, 190.0); // not the map it had
        const auto held = copyOf(project.getAudioData().waveform);
        auto& ledger = project.getSoundLedger();
        auto answer = soundhistory::answerFor(ledger, false, *history.redoAt(0), history, true);
        CHECK(answer.has_value());
        CHECK(!soundhistory::apply(project, ledger, *answer, true));
        CHECK(identical(project.getAudioData().waveform, held));
        CHECK(project.getAudioData().warpLayoutPending);
    }

    // A ledger is not copied with its project.
    {
        Project project;
        setUp(project);
        soundhistory::settle(project, project.getSoundLedger(), nullptr);
        CHECK(project.getSoundLedger().hasReference());
        Project copy(project);
        CHECK(!copy.getSoundLedger().hasReference());
        Project assigned;
        assigned = project;
        CHECK(!assigned.getSoundLedger().hasReference());
    }

    std::cout << "SoundHistoryTests passed\n";
    return 0;
}
