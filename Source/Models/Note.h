#pragma once

#include "../JuceHeader.h"
#include <cstdint>
#include <utility>
#include <vector>

/**
 * Represents a single note/pitch segment.
 *
 * Timing model:
 * - srcStartFrame/srcEndFrame: Position in original waveform (fixed after detection)
 * - startFrame/endFrame: Position in output timeline
 *
 * Pitch model:
 * - midiNote: The base pitch of the note (can be changed by dragging)
 * - deltaPitch: Per-frame deviation from base pitch (preserved during drag)
 * - f0Values: Original F0 values from detection (for reference)
 *
 * When dragging a note up/down:
 * - midiNote changes
 * - deltaPitch stays the same
 * - Actual pitch = midiNote + deltaPitch[frame]
 *
 */
class Note
{
public:
    Note() = default;
    Note(int startFrame, int endFrame, float midiNote);

    // Source frame range (position in original waveform, fixed after detection)
    int getSrcStartFrame() const { return srcStartFrame; }
    int getSrcEndFrame() const { return srcEndFrame; }
    // (Another frame is another edge: where between two frames the old one
    // was goes with it. Code that only moves a note along keeps its offsets.)
    void setSrcStartFrame(int frame)
    {
        if (frame != srcStartFrame)
            srcStartOffset = startOffset = 0.0f;
        srcStartFrame = frame;
    }
    void setSrcEndFrame(int frame)
    {
        if (frame != srcEndFrame)
            srcEndOffset = endOffset = 0.0f;
        srcEndFrame = frame;
    }
    int getSrcDurationFrames() const { return srcEndFrame - srcStartFrame; }

    // Where between two frames an edge is (2026-12-03, the user dragging an
    // edge far in: "怎麼拖都是這五格，無法到達這五張照片之間的任意位置" -
    // an edge was a whole frame of the analysis, 11.6 ms, 32 pixels on his
    // screen). The frames above stay whole: the pitch is one value a frame,
    // and a frame is the note's whose edges, rounded, hold it.
    //
    // The source offset is where the edge was put, in frames of the
    // recording past the frame above (half a frame either way). The other
    // is the same place on the timeline, past the timeline frame
    // (warp::placeEdgeOffsets works it out; the same number where nothing
    // is stretched): where the edge is drawn and where the base pitch
    // passes from one note to the next.
    float getSrcStartOffset() const { return srcStartOffset; }
    float getSrcEndOffset() const { return srcEndOffset; }
    void setSrcStartOffset(float frames) { srcStartOffset = frames; }
    void setSrcEndOffset(float frames) { srcEndOffset = frames; }
    double getExactSrcStartFrame() const { return static_cast<double>(srcStartFrame) + srcStartOffset; }
    double getExactSrcEndFrame() const { return static_cast<double>(srcEndFrame) + srcEndOffset; }
    float getStartOffset() const { return startOffset; }
    float getEndOffset() const { return endOffset; }
    void setStartOffset(float frames) { startOffset = frames; }
    void setEndOffset(float frames) { endOffset = frames; }
    double getExactStartFrame() const { return static_cast<double>(startFrame) + startOffset; }
    double getExactEndFrame() const { return static_cast<double>(endFrame) + endOffset; }

    // The source ranges of the notes the analysis detected that this note
    // covers: one, its own, straight after analysis; several after merges;
    // a range reaching past the note after a split. "Restore note
    // separation" cuts the notes back along them. Empty for notes from
    // before this was kept (nothing to restore).
    // A detected note: its source range and the pitch the analysis gave it
    // (GAME's estimate, which is not the mean of the f0 a split or merge
    // computes). Two spans are the same detected note when the ranges match.
    struct SourceSpan
    {
        int first = 0;   // source start frame
        int second = 0;  // source end frame
        float midi = 0.0f;
        // The analysed deviation curve (originalDeltaPitch) of that note.
        std::vector<float> originalDelta;
        bool operator==(const SourceSpan& o) const { return first == o.first && second == o.second; }
        bool operator!=(const SourceSpan& o) const { return !(*this == o); }
        bool operator<(const SourceSpan& o) const
        { return first != o.first ? first < o.first : second < o.second; }
    };
    const std::vector<SourceSpan>& getAnalysisSpans() const { return analysisSpans; }
    void setAnalysisSpans(std::vector<SourceSpan> spans);
    // Keeps only the spans that overlap the note's own source range.
    void trimAnalysisSpans();
    // Moves the spans with the note (capture merges shift whole notes).
    void shiftAnalysisSpans(int frames);
    // The detected note this note is again (same source range), with its
    // analysed pitch and curve, or nullptr.
    const SourceSpan* exactAnalysisSpan() const;
    // Puts the pitch back to what the analysis gave this note: centre,
    // curves and every pitch tool. Needs exactAnalysisSpan(); returns
    // false (and changes nothing) without it.
    bool restoreAnalysisPitch();

    // What the note was centred on (its unedited centre) each time it was
    // cut in two, kept by both halves: gluing the two together again gives
    // the note back where it was (NoteSplitter::mergeNotes). Without it the
    // glued note was centred on the mean of its recorded pitch - which is
    // not what the analysis gave a note whose edge had been dragged, so it
    // moved and changed colour (2026-12-04, the user: "剪完再粘貼會導致音符
    // 色塊移動或者變色"). The last entry is the last cut; two notes are the
    // halves of one cut when their last entries are the same.
    struct SplitMark
    {
        std::int64_t token = 0; // the cut (one more than any in the project)
        float centre = 0.0f;    // the whole note's unedited centre
        bool operator==(const SplitMark& o) const { return token == o.token && centre == o.centre; }
        bool operator!=(const SplitMark& o) const { return !(*this == o); }
    };
    const std::vector<SplitMark>& getSplitMarks() const { return splitMarks; }
    void setSplitMarks(std::vector<SplitMark> marks) { splitMarks = std::move(marks); }

    // Destination frame range (position in output timeline, can be changed)
    int getStartFrame() const { return startFrame; }
    int getEndFrame() const { return endFrame; }
    void setStartFrame(int frame) { startFrame = frame; }
    void setEndFrame(int frame) { endFrame = frame; }
    int getDurationFrames() const { return endFrame - startFrame; }

    // Sub-frame timing preview used while dragging timing boundaries. These
    // values are deliberately transient: only mouse-up commits integer frame
    // positions to the project and undo history.
    float getVisualStartFrame() const
    {
        return timingPreviewStartActive
                   ? timingPreviewStartFrame
                   : static_cast<float>(startFrame);
    }
    float getVisualEndFrame() const
    {
        return timingPreviewEndActive
                   ? timingPreviewEndFrame
                   : static_cast<float>(endFrame);
    }
    float getVisualDurationFrames() const
    {
        return getVisualEndFrame() - getVisualStartFrame();
    }
    // Where the note's edges are drawn: as above, and between two frames
    // where an edge was put (getStartOffset). What is inside the note is
    // laid out by the frames above.
    float getShownStartFrame() const
    {
        return timingPreviewStartActive ? timingPreviewStartFrame
                                        : static_cast<float>(getExactStartFrame());
    }
    float getShownEndFrame() const
    {
        return timingPreviewEndActive ? timingPreviewEndFrame
                                      : static_cast<float>(getExactEndFrame());
    }
    float getShownDurationFrames() const { return getShownEndFrame() - getShownStartFrame(); }
    // Where the edges are, a drag in progress aside: what a click is told
    // by.
    float getEdgeStartFrame() const { return static_cast<float>(getExactStartFrame()); }
    float getEdgeEndFrame() const { return static_cast<float>(getExactEndFrame()); }
    float getEdgeDurationFrames() const { return getEdgeEndFrame() - getEdgeStartFrame(); }
    void setTimingPreviewStartFrame(float frame)
    {
        timingPreviewStartFrame = frame;
        timingPreviewStartActive = true;
    }
    void setTimingPreviewEndFrame(float frame)
    {
        timingPreviewEndFrame = frame;
        timingPreviewEndActive = true;
    }
    void clearTimingPreview()
    {
        timingPreviewStartActive = false;
        timingPreviewEndActive = false;
    }
    bool hasTimingPreview() const
    {
        return timingPreviewStartActive || timingPreviewEndActive;
    }

    // Pitch
    float getMidiNote() const { return midiNote; }
    // Regular pitch edits become the source for the next Pitch Center macro
    // pass. The macro uses the dedicated setter below so that repeatedly
    // previewing/applying correction never compounds its own output.
    void setMidiNote(float note)
    {
        midiNote = note;
        lastNonMacroMidiNote = note;
        macroPitchCenter = 0.0f; // The new pitch is uncorrected source material.
    }
    float getLastNonMacroMidiNote() const { return lastNonMacroMidiNote; }
    void setLastNonMacroMidiNote(float note) { lastNonMacroMidiNote = note; }
    void setMidiNoteFromPitchCorrection(float note) { midiNote = note; }
    // Pitch Center strength (0-100%) the macro last applied to this note, so
    // the macro popup can show the targets' actual state (or their range).
    float getMacroPitchCenter() const { return macroPitchCenter; }
    void setMacroPitchCenter(float amount) { macroPitchCenter = juce::jlimit(0.0f, 100.0f, amount); }
    float getOriginalMidiNote() const { return originalMidiNote; }
    void setOriginalMidiNote(float note) { originalMidiNote = note; }
    float getPitchOffset() const { return pitchOffset; }
    void setPitchOffset(float offset) { pitchOffset = offset; }
    float getAdjustedMidiNote() const { return midiNote + pitchOffset; }
    float getFormantShift() const { return formantShift; }
    void setFormantShift(float st) { formantShift = juce::jlimit(-12.0f, 12.0f, st); }
    float getVolumeDb() const { return volumeDb; }
    void setVolumeDb(float db) { volumeDb = db; }

    // Sibilant balance, -1..1 (shown as -100%..+100%; 0 = unchanged), like
    // Melodyne's: below 0 the note's hatched sibilant/breath frames get
    // quieter, above 0 the rest of the note does. It only ever cuts.
    float getSibilantBalance() const { return sibilantBalance; }
    void setSibilantBalance(float balance)
    {
        sibilantBalance = juce::jlimit(-1.0f, 1.0f, balance);
    }

    // RMS of pristine source audio; gain edits are applied separately.
    float getSourceAmplitude() const { return sourceAmplitude; }
    void setSourceAmplitude(float rms) { sourceAmplitude = rms; }

    // Delta pitch (per-frame deviation from base pitch in semitones)
    const std::vector<float>& getDeltaPitch() const { return deltaPitch; }
    void setDeltaPitch(std::vector<float> delta) { deltaPitch = std::move(delta); }
    bool hasDeltaPitch() const { return !deltaPitch.empty(); }

    // Original delta pitch (pristine curve from analysis, never modified)
    const std::vector<float>& getOriginalDeltaPitch() const { return originalDeltaPitch; }
    void setOriginalDeltaPitch(std::vector<float> delta) { originalDeltaPitch = std::move(delta); }
    bool hasOriginalDeltaPitch() const { return !originalDeltaPitch.empty(); }

    // Optional committed per-frame contour. This is the editable source used
    // by pitch tools after a destructive/baked curve operation, while
    // originalDeltaPitch remains the immutable analysis result.
    const std::vector<float>& getBakedDeltaPitch() const { return bakedDeltaPitch; }
    void setBakedDeltaPitch(std::vector<float> delta) { bakedDeltaPitch = std::move(delta); }
    void clearBakedDeltaPitch() { bakedDeltaPitch.clear(); }
    bool hasBakedDeltaPitch() const { return !bakedDeltaPitch.empty(); }
    const std::vector<float>& getActiveDeltaPitch() const
    {
        if (hasBakedDeltaPitch())
            return bakedDeltaPitch;
        if (hasOriginalDeltaPitch())
            return originalDeltaPitch;
        return deltaPitch;
    }

    // Pitch tool transformation parameters (non-destructive)
    float getTiltLeft() const { return tiltLeft; }
    void setTiltLeft(float tilt) { tiltLeft = tilt; }
    float getTiltRight() const { return tiltRight; }
    void setTiltRight(float tilt) { tiltRight = tilt; }
    // Where the tilt pivots, as a fraction of the note's length (Cubase's
    // diamond): tiltLeft moves the left edge and tiltRight the right edge,
    // each side ramping to zero at the pivot.
    float getTiltPivot() const { return tiltPivot; }
    void setTiltPivot(float pivot) { tiltPivot = juce::jlimit(0.0f, 1.0f, pivot); }
    /** The mean offset a tilt gives the note's frames. Only for reading
     *  projects saved when a tilt still moved the note's centre by it. */
    static float tiltMeanFor(float left, float right, float pivot)
    {
        return 0.5f * (left * pivot + right * (1.0f - pivot));
    }
    /** How far a tilt moves the note's centre: not at all. The seesaw turns
     *  about its pivot, which stays, so the blob stays at the pitch the
     *  note turns about rather than following the mean offset (a scoop
     *  pulled up would otherwise lift the blob above the curve). The tools
     *  still add this to the centre, so it stays the one place to change. */
    float getTiltMean() const { return 0.0f; }
    // Tilt from earlier pivots, kept as it was when the pivot moved: moving
    // the pivot (Cubase's diamond) leaves the curve where it is; only the
    // tilts made after it turn about the new place.
    const std::vector<float>& getFrozenTilt() const { return frozenTilt; }
    void setFrozenTilt(std::vector<float> offsets) { frozenTilt = std::move(offsets); }
    static float meanOf(const std::vector<float>& values)
    {
        if (values.empty())
            return 0.0f;
        float sum = 0.0f;
        for (const float v : values)
            sum += v;
        return sum / static_cast<float>(values.size());
    }
    // Scales deviations from the note center: 1.0 preserves the recorded
    // contour, 0.0 flattens it, and negative values invert it. The range is
    // limited to -10.0 through 10.0 (-1000% through 1000%).
    float getVibrato() const { return vibrato; }
    void setVibrato(float scale) { vibrato = juce::jlimit(-10.0f, 10.0f, scale); }
    // Slow pitch-trend scale: 100% original, 0% removed, negative inverted.
    float getPitchDrift() const { return pitchDrift; }
    void setPitchDrift(float scale) { pitchDrift = juce::jlimit(-10.0f, 10.0f, scale); }
    int getSmoothLeftFrames() const { return smoothLeftFrames; }
    void setSmoothLeftFrames(int frames) { smoothLeftFrames = frames; }
    int getSmoothRightFrames() const { return smoothRightFrames; }
    void setSmoothRightFrames(int frames) { smoothRightFrames = frames; }

    // Delta scale/offset (post-transformation, from delta control handles)
    float getDeltaScale() const { return deltaScale; }
    void setDeltaScale(float scale) { deltaScale = scale; }
    float getDeltaOffset() const { return deltaOffset; }
    void setDeltaOffset(float offset) { deltaOffset = offset; }

    // F0 values (original detected values)
    const std::vector<float>& getF0Values() const { return f0Values; }
    void setF0Values(std::vector<float> values) { f0Values = std::move(values); }
    std::vector<float> getAdjustedF0() const;

    // Get F0 values based on current midiNote + deltaPitch
    std::vector<float> computeF0FromDelta() const;

    // How an edited note is rendered (spec Q12). Two ways are offered: the
    // vocoder below 10 kHz with the recording above it (HighBandRestore.h),
    // which keeps the fine rasp the vocoder turns to noise up there; and
    // Rubber Band's R3 engine, which shifts the recording itself, for what
    // the vocoder breaks below 10 kHz (vocal fry). A third keeps vocal fry
    // as recorded: the vocoder with recorded highs, and the recording itself
    // where the note holds fry at the end of a phrase or as a word starts
    // (FryDetector.h) - all of the note where the detector finds none in it,
    // for fry it misses, or just the stretches the user marks by hand
    // (setKeptRange below). A note the user has not chosen for is on Auto: the
    // detector decides between the first and the third (fry::shownAs), and
    // the menu shows which. Auto is not an entry of its own; "Back to
    // Automatic" returns a note to it. The
    // vocoder on its own lost every listening test and is not offered in the
    // App; the listening-test tool still renders with it. A note that plays
    // the recording ignores the choice.
    enum class SynthEngine
    {
        Vocoder,
        RubberBand,
        VocoderRecordedHighs,
        Auto,
        VocoderRecordedHighsFry
    };
    SynthEngine getSynthEngine() const { return synthEngine; }
    // Any way but VocoderRecordedHighsFry drops the stretches kept by hand
    // (below): they belong to that way alone.
    void setSynthEngine(SynthEngine engine)
    {
        synthEngine = engine;
        if (engine != SynthEngine::VocoderRecordedHighsFry)
            clearKeptRange();
    }

    // The stretches of the note the user keeps as recorded by hand (the two
    // green squares on its lower corners, spec Q12): from the note's start
    // up to `keptHeadUntil`, and from `keptTailFrom` to its end. Frames of
    // the recording, like srcStartFrame, so a stretch, a split or a moved
    // edge leaves them on the same sound; kKeepsNone on a side that keeps
    // nothing. Once set the note is on VocoderRecordedHighsFry and the
    // detector no longer decides inside it (FryDetector.h): there is no note
    // with a range kept by hand and another way of rendering.
    static constexpr int kKeepsNone = -1;
    bool hasKeptRange() const { return keptRangeSet; }
    int getKeptHeadUntil() const { return keptHeadUntil; }
    int getKeptTailFrom() const { return keptTailFrom; }
    void setKeptRange(int headUntil, int tailFrom)
    {
        keptRangeSet = true;
        keptHeadUntil = headUntil < 0 ? kKeepsNone : headUntil;
        keptTailFrom = tailFrom < 0 ? kKeepsNone : tailFrom;
        synthEngine = SynthEngine::VocoderRecordedHighsFry;
    }
    void clearKeptRange()
    {
        keptRangeSet = false;
        keptHeadUntil = kKeepsNone;
        keptTailFrom = kKeepsNone;
    }

    // Locked (spec section 15): the user heard this note and wants it left
    // as it is. The wizard's automatic tuning passes it by; editing by hand
    // is as free as ever. A split leaves both pieces locked, a merge with a
    // locked note is locked.
    bool isLocked() const { return locked; }
    void setLocked(bool lock) { locked = lock; }

    // True after this note has contributed to the rendered composite waveform.
    // This lightweight state replaces the former per-note audio cache and lets
    // incremental synthesis refresh connected edited-note clusters.
    bool hasRenderedEdit() const { return renderedEdit; }
    void setRenderedEdit(bool rendered)
    {
        renderedEdit = rendered;
        renderedStartFrame = startFrame;
        renderedEndFrame = endFrame;
    }
    int getRenderedStartFrame() const { return renderedStartFrame; }
    int getRenderedEndFrame() const { return renderedEndFrame; }
    // Relocate the rendered bounds together with the note. Anything that moves
    // a note's timeline coordinates wholesale (non-ARA capture padding/merge)
    // must move these too, or the synthesizer mistakes the relocation for a
    // pending timing edit and clears audio before the region's first note.
    void setRenderedFrames(int start, int end)
    {
        renderedStartFrame = start;
        renderedEndFrame = end;
    }

    // Synth dirty flag (needs re-synthesis; separate from display dirty flag)
    bool isSynthDirty() const { return synthDirty; }
    void setSynthDirty(bool d) { synthDirty = d; }
    void markSynthDirty() { synthDirty = true; }

    // Selection
    bool isSelected() const { return selected; }
    void setSelected(bool sel) { selected = sel; }

    // Dirty flag (for incremental synthesis)
    bool isDirty() const { return dirty; }
    void setDirty(bool d) { dirty = d; }
    void markDirty() { dirty = true; }
    void clearDirty() { dirty = false; leftRubberBand = false; }
    // Its way of synthesis was Rubber Band until the last choice and it is
    // rendered another way now: the pass that renders it puts the recording
    // back beside it, where the Rubber Band render handed over
    // (IncrementalSynthesizer.cpp, restoredReach). Not saved: it lasts from
    // the choice to the render it asks for.
    bool hasLeftRubberBand() const { return leftRubberBand; }
    void markLeftRubberBand() { leftRubberBand = true; }

    // Rest note (no pitch, just a placeholder for silence)
    bool isRest() const { return rest; }
    void setRest(bool r) { rest = r; }

    // Lyric (character/syllable for this note)
    juce::String getLyric() const { return lyric; }
    void setLyric(const juce::String& text) { lyric = text; }
    bool hasLyric() const { return lyric.isNotEmpty(); }

    // Phoneme (pronunciation for this note)
    juce::String getPhoneme() const { return phoneme; }
    void setPhoneme(const juce::String& ph) { phoneme = ph; }
    bool hasPhoneme() const { return phoneme.isNotEmpty(); }

    // Check if frame is within note
    bool containsFrame(int frame) const;
    bool isNeutralForOriginalWaveform() const;
    /** No pitch edit of any kind (centre, drag, pitch tools, drawn curve,
     *  frozen tilt): the note sings what was recorded. */
    bool isPitchUntouched() const;

    // Identifies the note across edits that move it in memory (a split or
    // merge inserts into and erases from the project's note list): copies
    // keep it, so undo can find the note it changed (NoteRef.h). A note
    // made from scratch - the right half of a split - gets a new one.
    std::uint64_t getUid() const { return uid; }

private:
    static std::uint64_t nextUid();
    std::uint64_t uid = nextUid();

    // Source position (in original waveform, fixed after detection)
    int srcStartFrame = 0;
    int srcEndFrame = 0;

    // Destination position in the output timeline
    int startFrame = 0;
    int endFrame = 0;
    float srcStartOffset = 0.0f; // see getSrcStartOffset()
    float srcEndOffset = 0.0f;
    float startOffset = 0.0f;
    float endOffset = 0.0f;
    float timingPreviewStartFrame = 0.0f;
    float timingPreviewEndFrame = 0.0f;
    bool timingPreviewStartActive = false;
    bool timingPreviewEndActive = false;

    float midiNote = 60.0f;
    float lastNonMacroMidiNote = 60.0f;
    float macroPitchCenter = 0.0f;
    float originalMidiNote = 60.0f;
    float pitchOffset = 0.0f;
    float formantShift = 0.0f; // Semitones, independent of F0
    float sourceAmplitude = 0.0f;
    float volumeDb = 0.0f; // Per-note gain in dB (0 = unity)
    float sibilantBalance = 0.0f; // -1..1, see getSibilantBalance()

    std::vector<float> deltaPitch;  // Per-frame deviation from midiNote in semitones
    std::vector<float> originalDeltaPitch;  // Pristine curve from analysis (never modified)
    std::vector<float> bakedDeltaPitch; // Optional committed editable contour

    // Pitch tool transformation parameters (non-destructive, stored as parameters)
    float tiltLeft = 0.0f;           // Tilt amount at left edge (semitones)
    float tiltRight = 0.0f;          // Tilt amount at right edge (semitones)
    float tiltPivot = 0.5f;          // Where the tilt pivots (0..1 of the note)
    // Tilts made about earlier pivots, frozen when the pivot moved
    // (semitones per frame, laid over the note's length).
    std::vector<float> frozenTilt;
    float vibrato = 1.0f;            // 1.0=original, 0.0=flat, >1.0=amplify, <0.0=invert
    float pitchDrift = 1.0f;
    int smoothLeftFrames = 0;        // Smoothing transition length at left boundary
    int smoothRightFrames = 0;       // Smoothing transition length at right boundary

    // Post-transformation scale/offset from delta control handles
    float deltaScale = 1.0f;        // Applied after all other transformations (1.0=unchanged)
    float deltaOffset = 0.0f;       // Added after scale (0.0=unchanged)

    std::vector<float> f0Values;
    std::vector<SourceSpan> analysisSpans;
    std::vector<SplitMark> splitMarks;
    bool renderedEdit = false; // Audio for this note is present in the composite
    SynthEngine synthEngine = SynthEngine::Auto;
    bool locked = false;              // see isLocked()
    bool keptRangeSet = false;        // kept by hand, see setKeptRange()
    int keptHeadUntil = kKeepsNone;   // source frame, or kKeepsNone
    int keptTailFrom = kKeepsNone;    // source frame, or kKeepsNone
    // Timeline bounds represented by the current composite waveform. These can
    // differ from both the immutable source bounds and the next pending edit.
    int renderedStartFrame = 0;
    int renderedEndFrame = 0;
    bool selected = false;
    bool dirty = false;       // For incremental synthesis (display/trigger)
    bool leftRubberBand = false; // see hasLeftRubberBand()
    bool synthDirty = true;   // Needs re-synthesis (separate from display dirty)
    bool rest = false;        // Rest note (silence placeholder)

    juce::String lyric;   // Lyric text (e.g., "a", "SP" for silence)
    juce::String phoneme; // Phoneme (e.g., "a", "sp", for pronunciation)
};
