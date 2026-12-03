#pragma once

#include "../../JuceHeader.h"
#include "../../Models/Project.h"
#include "../../Undo/UndoActions.h"
#include "CoordinateMapper.h"
#include <functional>
#include <optional>

/**
 * Handles note splitting operations.
 */
class NoteSplitter {
public:
    NoteSplitter() = default;
    ~NoteSplitter() = default;

    void setProject(Project* proj) { project = proj; }
    void setUndoManager(PitchUndoManager* manager) { undoManager = manager; }
    void setCoordinateMapper(CoordinateMapper* mapper) { coordMapper = mapper; }

    /**
     * Find note at the given world coordinates.
     */
    Note* findNoteAt(float x, float y);

    /**
     * Split a note at the given frame position.
     * Returns true if split was successful.
     * Each piece is centred on its own voiced pitch. With `keepCentre` both
     * keep the note's centre instead: for a cut that is not the user's
     * (FryNoteCuts.h), where the piece that starts in fry would be centred
     * 2 semitones under the voice it goes on with by those few low frames.
     */
    bool splitNoteAtFrame(Note* note, int splitFrame, bool keepCentre = false);

    /**
     * Split where `exactFrame` of the timeline is, between two frames or
     * not (2026-12-04, the user: the scissors' line moves anywhere, the cut
     * landed on a whole frame - "希望可以在任意點按下去就剪在點的地方上").
     * The two halves' frames stay whole, as a dragged edge's do: the cut is
     * the frame nearest and how far past it (Note::getSrcEndOffset). A
     * frame of the recording is left on each side.
     */
    bool splitNoteAtExactFrame(Note* note, double exactFrame);

    /**
     * Split note at world X coordinate: where the pointer is
     * (splitNoteAtExactFrame).
     * Returns true if split was successful.
     */
    bool splitNoteAtX(Note* note, float x);

    /** Returns the adjacent note pair represented by a split boundary at x/y. */
    std::pair<Note*, Note*> findMergeableNotesAt(float x, float y);

    /**
     * Whether `right` goes on where `left` ends, on the timeline and on the
     * recording: the two a cut leaves, which the scissors mark with a line
     * and glue again. Where the edges are, between two frames or not: an
     * edge dragged a part of a frame off the other note no longer touches it.
     */
    static bool continuesFrom(const Note& left, const Note& right);

    /** Where two such notes meet, in timeline frames (the cut, as drawn). */
    static double boundaryFrame(const Note& left, const Note& right)
    {
        return 0.5 * (left.getExactEndFrame() + right.getExactStartFrame());
    }

    /** Merges two adjacent segments that originated from the same note. */
    bool mergeNotes(Note* first, Note* second);

    /** Removes `removed` (matched by start frame) and puts `curvesAfter` in
     *  place. The neighbours keep their analysed pitch, worked out without
     *  any note's drag; baked neighbours keep what they sang. Returns the
     *  neighbours' curve edits for undo. Records no undo itself. */
    std::vector<struct NoteCurveEdit> removeNotes(const std::vector<Note>& removed,
                                                  std::vector<DrawnCurve> curvesAfter);

    /** Live preview for Select-mode boundary resizing (does not record undo).
     *  The offsets: where between two recorded frames each edge is, past the
     *  frame given (Note::getSrcStartOffset); 0 puts it on the frame. */
    bool previewResizeNote(Note* note, const Note& originalNote,
                           int newSrcStartFrame, int newSrcEndFrame,
                           float newSrcStartOffset = 0.0f,
                           float newSrcEndOffset = 0.0f);

    /** Commit Select-mode boundary resize and record undo action. With
     *  `actionOut` the undo step is handed over instead of recorded (for an
     *  edit made of several: "Restore edges"). */
    bool commitResizeNote(Note* note, const Note& originalNote,
                          int newSrcStartFrame, int newSrcEndFrame,
                          float newSrcStartOffset = 0.0f,
                          float newSrcEndOffset = 0.0f,
                          std::unique_ptr<UndoableAction>* actionOut = nullptr);

    /**
     * "Restore edges" (2026-12-04, the user: a note whose edge was dragged
     * has nothing to restore in the menu): where the analysis put the two
     * ends of the note - the first start and last end of the detected notes
     * it covers (Note::getAnalysisSpans) - no further than the notes next to
     * it, which keep their own edges (an edge that touches another note is a
     * cut, and belongs to "Restore note separation"). Nothing when the note
     * is there already, on the frame and between frames.
     */
    struct EdgeTarget
    {
        int srcStart = 0;
        int srcEnd = 0;
        float srcStartOffset = 0.0f;
        float srcEndOffset = 0.0f;
    };
    std::optional<EdgeTarget> restoredEdgesFor(const Note& note) const;
    bool canRestoreEdges(const Note& note) const { return restoredEdgesFor(note).has_value(); }
    /** Moves the edges there. Records no undo; `action` receives the step. */
    bool restoreEdges(Note* note, std::unique_ptr<UndoableAction>& action);

    /**
     * "Restore note separation": the notes that share analysed notes with
     * `note` (Note::getAnalysisSpans), cut back the way the analysis cut
     * them - merges undone, extra splits joined - and each note that is a
     * detected note again gets its analysed pitch back, as Cubase does.
     * Formant and level edits stay.
     */
    struct SeparationGroup
    {
        int srcStart = 0;
        int srcEnd = 0;
        std::vector<int> currentCuts; // source frames between the notes now
        std::vector<int> targetCuts;  // where the analysis cut
        std::vector<Note> notes;      // the notes now, in order
    };
    std::optional<SeparationGroup> separationGroupFor(const Note& note) const;
    bool canRestoreSeparation(const Note& note) const;
    /** Recuts the group. Records no undo; `after` receives the new notes. */
    bool restoreSeparation(const SeparationGroup& group, std::vector<Note>& after);

    // Callbacks
    std::function<void()> onNoteSplit;

private:
    /** The split. `srcSplit`: the recorded frame the cut is on, instead of
     *  the one `splitFrame` plays; `srcOffset`: how far past it. */
    bool splitNote(Note* note, int splitFrame, bool keepCentre,
                   const int* srcSplit, float srcOffset);

    Project* project = nullptr;
    PitchUndoManager* undoManager = nullptr;
    CoordinateMapper* coordMapper = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoteSplitter)
};
