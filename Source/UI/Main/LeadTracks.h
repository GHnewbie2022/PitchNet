#pragma once

#include "../../JuceHeader.h"
#include "../../Audio/WarpMap.h"
#include "../../Models/Project.h"
#include "../../Models/Session.h"
#include "../../Undo/PitchUndoManager.h"
#include "../../Undo/SongKeyEdits.h"
#include "SessionMixer.h"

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

    void setMissing(const juce::String& id, const juce::File& file);
    juce::File missingFile(const juce::String& id) const;

    /** The song's key from the lead on the canvas, given to every lead put
     *  aside (songkey::follow: a change of the canvas lead's warp map puts
     *  its changes of key back where the song has them instead). */
    songkey::Followed syncKeyFromCanvas();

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

private:
    struct Entry
    {
        std::unique_ptr<Project> project; // put aside; empty for the lead on the canvas
        std::unique_ptr<PitchUndoManager> history;
        juce::String savedSnapshot; // as last opened or saved; empty: never
        bool missing = false;
        juce::File missingFile;
    };

    Entry& entry(const juce::String& id);
    const Entry* find(const juce::String& id) const;
    bool isLead(const juce::String& id) const;
    void giveLayer(const juce::String& id);
    void keyToLeadsAside();
    void metCanvas();
    void changed();

    Session& session;
    SessionMixer& mixer;
    Canvas& canvas;
    juce::String active;
    std::map<juce::String, Entry> entries;
    warp::WarpMap keyLaidOutFor;       // the canvas lead's warp map when the key last met it
    const Project* keyMet = nullptr;   // the canvas Project the key last met

    JUCE_DECLARE_NON_COPYABLE(LeadTracks)
};
