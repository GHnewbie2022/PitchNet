#pragma once

#include "../JuceHeader.h"
#include "../Audio/WarpMap.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

class Project;
struct AudioData;
class UndoableAction;
class PitchUndoManager;

/**
 * Undo and redo give back the sound itself, sample for sample (spec
 * undo-sound.md).
 *
 * A step's render looks for its splices in the composite as it stands, so
 * rendering a step undone again never gave back the sound from before it: each
 * do/undo cycle drifted a little further. Instead, every step keeps the sound
 * it wrote over and the sound it left (a Patch, over the samples that differ),
 * and undo and redo paste them back.
 *
 * The Ledger of a project holds the composite as it was when the sound last
 * settled (no render running, nothing left to render) - the reference - with
 * a token naming that sound. A patch goes from one token to another, and is
 * pasted only onto the sound it was made from; anything else that changed the
 * composite since (another render, a settings change, a load) gives the
 * reference a new token, and the step is rendered again as before.
 *
 * A warp edit (an anchor, a note boundary, the time tool) lays the whole
 * composite out again, and with it the recording stretched by the map (the
 * reference everything is blended onto, and its copy at the recording's own
 * rate that playback is built from). Those are kept the same way, with the
 * map the composite is laid out for (Layout), so a warp step is pasted back
 * as fast as any other (the user, 2026-12-07).
 *
 * Everything here runs on the message thread, at a moment no render writes
 * the composite.
 */
namespace soundhistory
{

/** What a render leaves on a note, besides the audio. */
struct NoteState
{
    std::uint64_t uid = 0;
    bool renderedEdit = false;
    int renderedStart = 0;
    int renderedEnd = 0;
    bool synthDirty = false;
};
using NoteStates = std::vector<NoteState>; // sorted by uid

/** Samples [start, end) of the composite. */
struct Range
{
    int start = 0;
    int end = 0;
    bool operator==(const Range& other) const { return start == other.start && end == other.end; }
};

/** One buffer before and after a step, where they differ. */
struct BufferPatch
{
    std::vector<Range> ranges;
    std::vector<std::vector<float>> fromSamples; // per channel, the ranges one after another
    std::vector<std::vector<float>> toSamples;
    // The buffer's size changed (the stretched recording appears with the
    // first warp and goes with the last): the whole buffers are kept, and
    // ranges is empty.
    bool resized = false;
    int fromChannels = 0, fromLength = 0, toChannels = 0, toLength = 0;

    std::size_t bytes() const;
};

/** What a layout leaves besides audio: which map the composite is laid out for. */
struct Layout
{
    warp::WarpMap map;          // warpMap when the sound settled: the one laid out
    warp::WarpMap compositeMap; // AudioData::compositeMap, compositeMapKnown
    bool compositeMapKnown = false;
    bool referenceFromRecording = true; // AudioData::warpReferenceFromRecording
    std::shared_ptr<const std::vector<std::uint8_t>> kinds; // AudioData::stretchKinds
};

/** One history step's sound: the composite before and after it where they differ. */
struct Patch
{
    std::uint64_t from = 0; // the sound before the step (a token)
    std::uint64_t to = 0;   // the sound it left
    BufferPatch composite;    // AudioData::waveform
    BufferPatch warped;       // AudioData::warpedOriginal
    BufferPatch warpedSource; // AudioData::warpedSourceAudio
    Layout fromLayout;
    Layout toLayout;
    NoteStates fromNotes;
    NoteStates toNotes;
    // Steps rendered together: a step done while the one before was still
    // rendering. The patch then starts from the sound before all of them,
    // and `middle` are the steps under this one (the latest first).
    int steps = 1;
    std::vector<std::uint64_t> middle;

    std::size_t bytes() const;
};

/** A step between two settled sounds. */
struct Transition
{
    enum class Kind { add, undo, redo };
    Kind kind = Kind::add;
    std::uint64_t action = 0; // UndoableAction::soundId
    // False when the sound it leads to cannot be pasted back: a warp edit
    // (it lays out the whole composite and its reference again), an edit of
    // several projects at once, a step of another history, a drag rendering
    // as it goes.
    bool safe = true;
};

/** How to reach a step's sound without rendering it. */
struct Answer
{
    // Applied in order from the reference: (patch, forward).
    std::vector<std::pair<std::shared_ptr<const Patch>, bool>> chain;
    // Steps under the one undone that never had a sound of their own: undone
    // and redone again after the paste, to be rendered from it (latest first).
    std::vector<UndoableAction*> rerender;
    // The open steps after it, oldest first.
    std::vector<Transition> openAfter;
};

class Ledger
{
public:
    bool hasReference() const { return token != 0; }

    juce::AudioBuffer<float> reference;
    juce::AudioBuffer<float> referenceWarped;       // warpedOriginal then
    juce::AudioBuffer<float> referenceWarpedSource; // warpedSourceAudio then
    Layout referenceLayout;
    NoteStates referenceNotes;
    std::uint64_t token = 0;
    // Steps since the sound last settled, oldest first.
    std::vector<Transition> open;
    // An answer waiting for the render running to end (the standalone).
    std::optional<Answer> deferred;
};

/**
 * The project's ledger, which a copy of the project does not take: the copy
 * handed to a render, a snapshot or another region starts with none.
 */
class Slot
{
public:
    Slot();
    ~Slot();
    Slot(const Slot&);
    Slot& operator=(const Slot&);
    Slot(Slot&&) noexcept;
    Slot& operator=(Slot&&) noexcept;

    Ledger& get();
    const Ledger* find() const { return ledger.get(); }

private:
    std::unique_ptr<Ledger> ledger;
};

std::uint64_t newToken();

/** Samples where any channel differs (bit for bit), runs closer than mergeGap joined. */
std::vector<Range> differingRanges(const juce::AudioBuffer<float>& a,
                                   const juce::AudioBuffer<float>& b, int mergeGap = 64);

/** `before` to `after`: over the samples that differ, or whole if the size changed. */
BufferPatch makeBufferPatch(const juce::AudioBuffer<float>& before,
                            const juce::AudioBuffer<float>& after);

/** Writes the patch's after (forward) or before samples into `dest`. False if it does not fit. */
bool write(juce::AudioBuffer<float>& dest, const BufferPatch& patch, bool forward);

/** The project's layout. `like` lends its kinds when they are the same. */
Layout captureLayout(const AudioData& audio, const Layout* like = nullptr);
bool sameLayout(const Layout& a, const Layout& b);

NoteStates capture(const Project& project);
/** False, and nothing changed, if a note of the project has no state there. */
bool restore(Project& project, const NoteStates& states);
/** The same flags note for note (where the notes were rendered may move with them). */
bool sameRenderState(const NoteStates& a, const NoteStates& b);

/**
 * A step was added to the project's history (already applied). `safe` as
 * for Transition.
 */
void recordAdd(Ledger& ledger, const UndoableAction& action, bool safe);

/**
 * A step undone (redo false) or redone, already applied. Returns how to reach
 * its sound without rendering, and records the step otherwise.
 */
std::optional<Answer> answerFor(Ledger& ledger, bool redo, const UndoableAction& action,
                                const PitchUndoManager& history, bool safe);

/**
 * Puts the answer's sound into the project: the reference moved along the
 * chain, the composite and the stretched recording made equal to it, the
 * layout and the notes' render state, every dirty mark and the pending
 * layout cleared, then the steps to render again undone and redone (which
 * marks them dirty). With `requireSettled` the composite must still be the
 * reference. The sound must be laid out for the map the project now has.
 * False, with nothing changed, when anything does not fit.
 */
bool apply(Project& project, Ledger& ledger, const Answer& answer, bool requireSettled);

/**
 * The sound has settled (no dirt, no render running or waiting): attach what
 * the open steps changed to the latest of them, and make the composite the
 * reference.
 */
void settle(Project& project, Ledger& ledger, const PitchUndoManager* history);

/** Memory every patch of the history and the reference hold (debug log). */
std::size_t bytesHeld(const Ledger& ledger, const PitchUndoManager& history);

} // namespace soundhistory
