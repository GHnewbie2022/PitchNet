#pragma once

#include "../../JuceHeader.h"
#include "../../Audio/WarpMap.h"
#include "../../Models/Project.h"
#include "../../Models/Session.h"
#include "../../Undo/PitchUndoManager.h"
#include "../../Undo/SongKeyEdits.h"
#include "SessionMixer.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <utility>
#include <vector>

/**
 * The leads of a session, one on the canvas at a time (multi-lead plan,
 * section 2.2; standalone only).
 *
 * Each lead (an editable track) has its own Project and its own history.
 * The one being edited lives on the canvas (the window's editor); every
 * other lead's Project is put aside here, moved - never copied, so the
 * history's actions, which hold the Project by reference, stay good - and is
 * played as a layer of the engine (SessionMixer::setLeadAudio). Switching
 * moves the canvas's Project in here and the chosen one out to the canvas.
 *
 * The song's key is the session's (SongKey.h). Each lead keeps a copy in
 * frames of its own recording: whatever changed the one on the canvas is
 * taken into the session and given to every lead put aside
 * (syncKeyFromCanvas); a lead coming onto the canvas is given it first.
 *
 * History is Cubase's (section 2.12): each lead's own, and the song's
 * (what belongs to no one lead - the key), numbered in one order. Undo
 * takes back the latest step of them all - on another lead, the window
 * shows that lead first - and a new step anywhere lets go of everything
 * that could have been redone.
 *
 * It holds no window: the window is a Canvas, so that all of this is tested
 * with a stand-in and the calls the App makes. For the message thread.
 */
class LeadTracks
{
public:
    enum class Status
    {
        empty,  // nothing in it yet (no recording, no notes)
        ready,  // a Project with content
        missing // its track file could not be opened
    };

    /** The canvas side: the window, or a stand-in in tests. */
    struct Canvas
    {
        virtual ~Canvas() = default;
        /** The Project being edited; none while there is none. */
        virtual Project* shown() = 0;
        /** Hands the Project being edited over (the canvas is then empty). */
        virtual std::unique_ptr<Project> take() = 0;
        /** Edits this Project from now on, with this history. */
        virtual void show(std::unique_ptr<Project> project, PitchUndoManager& history) = 0;
    };

    static constexpr int kHistorySteps = 100;

    LeadTracks(Session& session, SessionMixer& mixer, Canvas& canvas);

    /** The lead on the canvas. */
    const juce::String& activeId() const { return active; }

    Status status(const juce::String& id) const;

    /** A lead's Project: the canvas's for the one on it; none for a lead
     *  with nothing in it, or that is not a lead. */
    Project* projectOf(const juce::String& id) const;

    /** The leads with content, in the list's order (the key finder, the
     *  export and the faint notes read them). */
    std::vector<std::pair<juce::String, const Project*>> projectsWithContent() const;

    /** A lead's history (made with the lead, kHistorySteps deep). */
    PitchUndoManager& historyOf(const juce::String& id);

    /** The song's history: what belongs to no one lead (the key). */
    PitchUndoManager& songHistory() { return *song; }

    /** Which history undo (or redo) takes its step from: the latest step
     *  of them all (redo: the one undone last). `leadId` is the lead whose
     *  it is - shown first if it is not on the canvas - or empty for the
     *  song's. No history: nothing to take. */
    struct HistoryStep
    {
        PitchUndoManager* history = nullptr;
        juce::String leadId;
    };
    HistoryStep undoTarget() const;
    HistoryStep redoTarget() const;
    bool canUndo() const { return undoTarget().history != nullptr; }
    bool canRedo() const { return redoTarget().history != nullptr; }

    /** The song's key as it is now (taken from the canvas) becomes a step of
     *  the song's history, from what it was at the last step - a flag let
     *  go, a key chosen, the wizard's key confirmed. Nothing when the key
     *  did not change. */
    void recordSongKeyStep(const juce::String& name);

    /** The song's key given to the session and every lead (a song key step
     *  undone or done again). */
    void applySongKey(const SongKey& key);

    /** The song's key was applied from the history: the window redraws. */
    std::function<void()> onSongKeyApplied;

    /** The session was replaced whole: nothing put aside is kept; `firstId`
     *  is on the canvas (whatever the canvas holds is the caller's). */
    void reset(const juce::String& firstId);

    /**
     * Puts the lead on the canvas aside and shows `id`. False, and nothing
     * changes, for the lead already shown, or an id that is no lead.
     *   1. the song's key is taken from the canvas;
     *   2. the lead going (if it holds anything) is put aside, its notes
     *      unselected; the mixer plays `id` as the voice and the lead going
     *      as a layer;
     *   3. the lead coming is given the song's key and shown with its own
     *      history - an empty Project when it holds nothing yet.
     * The window pauses playback and lets running work end first.
     */
    bool activate(const juce::String& id);

    /** The canvas's Project was replaced whole (a track file opened into the
     *  lead on the canvas, a recording analysed). `savedOnDisk`: it is as
     *  its track file has it. Its key and the song's meet (songkey::adopt;
     *  the leads put aside follow when the session took the new one's); its
     *  history begins anew. */
    void shownProjectReplaced(bool savedOnDisk);

    /** The lead goes, with what is put aside of it and its layer. The one on
     *  the canvas is switched away from first (to the lead before it, else
     *  the one after). The last lead stays. */
    void remove(const juce::String& id);

    /** The same as a step of the song's history: what goes - its track, its
     *  Project, its own history - is kept in the step, and comes back where
     *  it was when the step is undone (its history able to undo again). */
    bool removeAsStep(const juce::String& id, const juce::String& name);

    /** A new lead (an empty one) as a step of the song's history. Its id. */
    juce::String addLeadAsStep(const juce::String& name);

    /** A new lead that is no step: part of how the song begins (the
     *  wizard's leads of a new project), as a session's leads opened are. */
    juce::String addLead();

    /** What the leads hold, roughly, in bytes: each lead's buffers (on the
     *  canvas, put aside, or kept in the history after its removal) and the
     *  layer each lead put aside plays as. For the memory warning. */
    juce::int64 estimatedBytes() const;

    void setMissing(const juce::String& id, const juce::File& file);
    juce::File missingFile(const juce::String& id) const;

    /** The song's key from the lead on the canvas, given to every lead put
     *  aside (songkey::follow: a change of the canvas lead's warp map puts
     *  its changes of key back where the song has them instead). */
    songkey::Followed syncKeyFromCanvas();

    /** The song's A4 reference, tempo, time signature and grid from the
     *  lead on the canvas, given to every lead put aside (section 2.11).
     *  Whether the session's changed. */
    bool syncSettingsFromCanvas();

    /** The project's length (section 2.10), in frames of the timeline: as
     *  the user set it, but never shorter than its content - the
     *  accompaniment and where every lead's recording ends now. */
    int contentFrames() const;
    int timelineFrames() const;

    /** The length a lead with no recording is given while it is on the
     *  canvas (AudioData::emptyTimelineSeconds): the project's. */
    float emptyTimelineSeconds() const;

    /** Whether the project has a length to show and set (the end marker,
     *  File > Project Length...): an accompaniment alone gives it one (the
     *  user, 2026-12-04). */
    bool hasLength() const { return timelineFrames() > 0; }

    /** A session's leads are being read one after another: until it ends
     *  (false), the project is never shorter than a lead already read is
     *  (each was saved at the project's length; one read later may be what
     *  made it that long), so nothing is cut to be padded again. Ending it
     *  fits every lead to the length as all of them give it. */
    void setOpening(bool opening);

    /** Every lead held at the project's length (tailpad; nothing while the
     *  switch is off): padded with silence after its recording, or that
     *  taken back. The leads put aside are given to the mixer again; the
     *  canvas's change is told (onCanvasAudioChanged). */
    void fitLengths();

    /** The project's length set by the user (seconds; 0: as long as its
     *  content), as a step of the song's history. Held to the content. */
    void setProjectLength(double seconds, const juce::String& name);

    /** The canvas's lead was padded or had padding taken back: the window
     *  gives the engine its audio again. */
    std::function<void()> onCanvasAudioChanged;

    /** The left and right locators and the cycle from the lead on the
     *  canvas (its loop range), given to every lead put aside. Whether the
     *  session's changed. */
    bool syncLocatorsFromCanvas();
    /** The locators cleared (the right one typed at 0): none and no cycle,
     *  the session's and every lead's, as a new project's. Whether anything
     *  changed. */
    bool clearLocators();

    /** The canvas's Project is about to be replaced whole: nothing follows
     *  the song's key until the new one has met it (shownProjectReplaced). */
    void canvasReplacing() { keyMet = nullptr; }

    /** Every lead put aside given to the mixer again (the device changed
     *  rate: SessionMixer::onLeadAudioNeeded). */
    void rebuildLeadLayers();

    /** What a lead's track file would hold (sessionsave::trackSnapshot);
     *  empty for a lead with nothing in it. */
    juce::String snapshotOf(const juce::String& id) const;
    /** Has content, and was never saved or differs from what was. */
    bool isDirty(const juce::String& id) const;
    bool anyDirty() const;
    void markSaved(const juce::String& id);
    void markUnsaved(const juce::String& id);

    /** Shown leads, layers or statuses changed: the panel and the faint notes. */
    std::function<void()> onChanged;
    /** A Project is about to be moved or let go (a switch, a lead removed,
     *  all replaced): whatever points at one without owning it lets go
     *  first - the faint notes - and is given again on onChanged. */
    std::function<void()> onAboutToChange;

private:
public:
    struct Entry
    {
        std::unique_ptr<Project> project; // put aside; empty for the lead on the canvas
        std::unique_ptr<PitchUndoManager> history;
        juce::String savedSnapshot; // as last opened or saved; empty: never
        bool missing = false;
        juce::File missingFile;
    };

private:
    struct Removed
    {
        SessionTrack track;
        int index = 0;
        Entry entry;
    };
    // Owned by the steps of the song's history that took them away: freed
    // when a step drops out of it. Watched here for the memory estimate.
    std::vector<std::weak_ptr<Removed>> removedHeld;

    Entry& entry(const juce::String& id);
    void numbered(PitchUndoManager& history);
    const Entry* find(const juce::String& id) const;
    bool isLead(const juce::String& id) const;
    void giveLayer(const juce::String& id);
    void keyToLeadsAside();
    void metCanvas();
    void applyLength(double seconds);
    void changed();

    Session& session;
    SessionMixer& mixer;
    Canvas& canvas;
    juce::String active;
    std::map<juce::String, Entry> entries;
    std::uint64_t serial = 0;              // the last step's, across every history
    std::unique_ptr<PitchUndoManager> song; // the song's history
    SongKey keyAtLastStep;                  // the song's key as the history last left it
    warp::WarpMap keyLaidOutFor;       // the canvas lead's warp map when the key last met it
    const Project* keyMet = nullptr;   // the canvas Project the key last met
    bool opening = false;              // a session's leads being read (setOpening)

    JUCE_DECLARE_NON_COPYABLE(LeadTracks)
};
