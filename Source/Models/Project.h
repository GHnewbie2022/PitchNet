#pragma once

#include "DebugJournal.h"
#include "../JuceHeader.h"
#include "../Audio/IO/MidiReference.h"
#include "../Audio/WarpMap.h"
#include "../Audio/Synthesis/WarpedSource.h"
#include "../Audio/ConvertedPieces.h"
#include "Note.h"
#include "NoteRef.h"
#include "DrawnCurve.h"
#include "RecordingFingerprint.h"
#include "../Undo/SoundHistory.h"
#include <cstdint>
#include <functional>
#include <vector>
#include <memory>
#include <utility>

/**
 * Container for audio data and extracted features.
 */
struct AudioData
{
    struct SegmentDebugEvent
    {
        int startFrame = 0;
        int endFrame = 0;
        int attachedStartFrame = 0;
        float midiNote = 0.0f;
        bool isRest = false;
        float durationSeconds = 0.0f;
        int durationFrames = 0;
    };

    struct SegmentDebugChunk
    {
        int chunkIndex = 0;
        int startFrame = 0;
        int endFrame = 0;
        int shortRestThreshold = 0;
        std::vector<SegmentDebugEvent> events;
    };

    juce::AudioBuffer<float> waveform;
    juce::AudioBuffer<float> originalWaveform; // pristine copy for blend (never modified after analysis)

    int sampleRate = 44100;
    double timelineOffsetSeconds = 0.0;
    // Absolute host-timeline ranges occupied by ARA playback regions.
    // Empty for standalone/non-ARA projects.
    std::vector<std::pair<double, double>> playbackRegionRanges;

    // Extracted features
    std::vector<std::vector<float>> melSpectrogram;      // [T, NUM_MELS]
    // Pitch analysis stages, all aligned to the vocoder/mel frame grid.
    std::vector<float> rawF0;                            // [T] detector observations (0 = unvoiced)
    std::vector<float> cleanedF0;                        // [T] rawF0 after isolated-jump repair
    std::vector<float> denseF0;                          // [T] cleanedF0 with log-domain UV interpolation
    std::vector<float> f0;                               // [T] current composed/edited dense F0
    std::vector<float> baseF0;                           // [T] (cached base pitch in Hz)
    std::vector<float> basePitch;                        // [T] base pitch in MIDI (dense)
    std::vector<float> deltaPitch;                       // [T] delta pitch in MIDI (dense)
    std::vector<bool> voicedMask;                        // [T] uv mask (true = voiced, F0-based)
    std::vector<bool> vadMask;                           // [T] energy-based VAD (true = has audio energy, captures consonants)
    // [T] breathsibilance::Label per frame (0 none, 1 sibilance, 2 breath).
    // Derived from originalWaveform + voicedMask, so it is not saved with a
    // project; breathsibilance::ensure() rebuilds it after a load.
    std::vector<std::uint8_t> breathSibilance;
    // [T or shorter] gain of the breath notes in dB per source frame (0, or
    // past the end, = unchanged). A user edit, so it is saved with a project
    // (as runs); see breathnotes (BreathNotes.h).
    std::vector<float> breathGainDb;
    // The warp layer (WarpMap.h): where each recorded frame plays on the
    // timeline. A user edit, saved with the project. Notes keep their source
    // frames; their timeline frames are derived from this (WarpLayer.h).
    warp::WarpMap warpMap;
    // originalWaveform laid out by warpMap (WarpedSource.h): the reference
    // every edit is blended onto. Derived; empty while warpMap is the identity,
    // in which case originalWaveform itself is the reference.
    juce::AudioBuffer<float> warpedOriginal;
    // warpedOriginal is warpedSourceAudio as it is now, converted to the
    // analysis rate (WarpLayer.cpp, rebuildReference): the next rebuild then
    // converts only what changed. Cleared by anything else that writes
    // either of them.
    bool warpedOriginalConverted = false;
    // The recording at its own rate and channel count (spec Q5). Everything
    // above is the 44.1 kHz mono analysis copy the vocoder and models need;
    // playback and export are built from these instead, so audio nobody
    // edited is never resampled (SourceAudio.h). Read from the audio file,
    // not saved. Empty in plugin mode, where the host owns the audio.
    juce::AudioBuffer<float> sourceAudio;
    int sourceSampleRate = 0;
    // sourceAudio laid out by warpMap at its own rate; empty while the map is
    // the identity. Rebuilt together with warpedOriginal.
    juce::AudioBuffer<float> warpedSourceAudio;
    // The stretched runs of the last renders of warpedSourceAudio and
    // warpedOriginal, so a warp edit renders again only the runs it changed
    // (WarpedSource.h, RunCache). Shared by copies: what is in it is checked
    // against everything a run is made from before it is used.
    std::shared_ptr<warp::RunCaches> warpRunCaches = std::make_shared<warp::RunCaches>();
    // The edited ranges playback was last built with, at the recording's
    // rate (sourceaudio::build), so the next build converts again only the
    // ranges that changed. Shared by copies, checked as warpRunCaches is.
    std::shared_ptr<sourceaudio::ConvertedPieces> playbackPieces =
        std::make_shared<sourceaudio::ConvertedPieces>();
    // What each frame was stretched as in warpedSourceAudio (SourceKinds.h).
    // Derived, not saved. The plug-in's copy of the host's audio holds no
    // analysis: it is given the project's, and keeps it here to tell when
    // the stretch has to be made again.
    std::vector<std::uint8_t> stretchKinds;
    // Where the project does not hold the recording (the plug-in, whose
    // sourceAudio is empty): the audio the analysis copy was converted from,
    // at its own rate - channel 0 of the host's audio. Kept only when that
    // rate is not the analysis rate. Derived, not saved. The stretched
    // reference is then this audio stretched at its own rate and converted,
    // which is what playback stretches too (WarpLayer.h, rebuildReference).
    std::shared_ptr<const juce::AudioBuffer<float>> analysisSource;
    int analysisSourceRate = 0;
    // Where the recording is held at its own rate, warpedOriginal is that
    // stretch converted to the analysis rate: one stretch (WarpLayer.h,
    // rebuildReference). False for a stretched project saved before format
    // 8: its rendered edits are blended onto the analysis copy stretched on
    // its own, and the reference stays that one until the composite is laid
    // out again (warp::layOut), which renders every edit anew.
    bool warpReferenceFromRecording = true;
    // The warp map changed and the composite has not been laid out again yet.
    bool warpLayoutPending = false;
    // The composite was given back by the sound history without a render
    // (Undo/SoundHistory.h): the next render request publishes it as if it
    // had rendered (the plug-in hands it to the host, the standalone to its
    // audio engine).
    bool compositePasted = false;
    // The map the composite (waveform) is laid out for. It trails warpMap
    // while an anchor is dragged and until the next layOut, so the piano
    // roll can draw the composite where the new map will put it. Known once
    // the map is first edited or laid out (WarpLayer.h).
    warp::WarpMap compositeMap;
    bool compositeMapKnown = false;
    // The recording held with silence after its end (TailPad.h): its own
    // length at the analysis grid, at 44.1 kHz and at its own rate. 0: not
    // padded - everything is the recording's.
    int recordedFrames = 0;
    int recordedAnalysisSamples = 0;
    juce::int64 recordedSourceSamples = 0;
    std::vector<std::pair<int, int>> segmentChunkRanges; // [N] GAME slicer chunks in frame range [start, end)
    std::vector<SegmentDebugChunk> segmentDebugChunks;   // raw GAME outputs for debug visualization

    // A lead with no recording yet, in a project that has an accompaniment
    // (the user, 2026-12-04: such a project plays too): the project's
    // length, so the timeline, the grid and the transport have one. Set by
    // LeadTracks (the standalone); never saved; nothing once there is a
    // recording.
    float emptyTimelineSeconds = 0.0f;

    float getDuration() const
    {
        if (waveform.getNumSamples() == 0)
            return emptyTimelineSeconds;
        return static_cast<float>(waveform.getNumSamples()) / sampleRate;
    }

    int getNumFrames() const
    {
        return static_cast<int>(melSpectrogram.size());
    }
};

/**
 * Loop playback range in seconds.
 */
struct LoopRange
{
    double startSeconds = 0.0;
    double endSeconds = 0.0;
    bool enabled = false;

    bool isValid() const { return enabled && endSeconds > startSeconds; }
};

/**
 * Scale mode used for piano-roll grid coloring.
 */
enum class ScaleMode : int
{
    None = -1,
    Chromatic = 0,
    Major,
    Minor,
    Blues,
    Dorian,
    HarmonicMinor,
    Locrian,
    Lydian,
    MajorPentatonic,
    MelodicMinor,
    MinorPentatonic,
    Mixolydian,
    Phrygian,
    PhrygianDominant,
    WholeTone
};

enum class DragSnapMode : int
{
    Chromatic = 0,
    Scale
};

enum class DoubleClickSnapMode : int
{
    PitchCenter = 0,
    Scale,
    MidiReference
};

/**
 * Timeline ruler mode.
 */
enum class TimelineDisplayMode : int
{
    Beats = 0,
    Time
};

/**
 * Beat-grid subdivision expressed as note denominator (1/x), or Adaptive:
 * finer the more the view is zoomed in, as Cubase's Adapt to Zoom (the
 * user, 2026-12-03, also the default; see UI/PianoRoll/AdaptiveGrid.h).
 */
enum class TimelineGridDivision : int
{
    Adaptive = 0,
    Whole = 1,
    Half = 2,
    Quarter = 4,
    Eighth = 8,
    Sixteenth = 16,
    ThirtySecond = 32,
    SixtyFourth = 64 // 2026-12-04, the user: 1/32 is not fine enough
};

/**
 * The right panel's settings the user keeps for every project (the user,
 * 2026-12-03: "右側面板的參數尤其是格線應該是要 global 才對" - a grid changed
 * in a project and not saved came back as the file's 1/4): the grid, the
 * ruler in time or beats, drag snapping and its mode, double-click snapping
 * and Snap (J). One set in the process - every lead, every project, every
 * plug-in instance - kept in config.json by the UI (SettingsManager), shared
 * by the App and the plug-in; not in project or session files. Changing one
 * marks no project modified. Project's accessors for them read and write
 * this set. The song's own settings (tempo, signature, A4, key) stay in the
 * project.
 */
struct EditPreferences
{
    TimelineGridDivision grid = TimelineGridDivision::Adaptive;
    TimelineDisplayMode displayMode = TimelineDisplayMode::Beats;
    bool snapToSemitones = false;
    DragSnapMode dragSnapMode = DragSnapMode::Chromatic;
    DoubleClickSnapMode doubleClickSnapMode = DoubleClickSnapMode::PitchCenter;
    bool timelineSnap = false;

    bool operator==(const EditPreferences& other) const
    {
        return grid == other.grid && displayMode == other.displayMode &&
               snapToSemitones == other.snapToSemitones && dragSnapMode == other.dragSnapMode &&
               doubleClickSnapMode == other.doubleClickSnapMode && timelineSnap == other.timelineSnap;
    }
    bool operator!=(const EditPreferences& other) const { return !(*this == other); }

    /** Each value in its range (an unknown grid is the adaptive one). */
    EditPreferences normalised() const;

    /** The set now in force. */
    static EditPreferences current();
    /** Puts `next` (normalised) in force; tells the subscriptions when it
     *  changed anything. */
    static void set(const EditPreferences& next);
    static void setGrid(TimelineGridDivision division);
    static void setDisplayMode(TimelineDisplayMode mode);
    static void setSnapToSemitones(bool enabled);
    static void setDragSnapMode(DragSnapMode mode);
    static void setDoubleClickSnapMode(DoubleClickSnapMode mode);
    static void setTimelineSnap(bool enabled);

    /** As config.json keeps it, and back (missing or unknown values: the
     *  defaults). */
    juce::var toJson() const;
    static EditPreferences fromJson(const juce::var& json);

    /** Told after each change, on the thread that made it, while it lives
     *  (MainComponent: saves config.json and shows the change). */
    class Subscription
    {
    public:
        explicit Subscription(std::function<void()> told);
        ~Subscription();
        Subscription(const Subscription&) = delete;
        Subscription& operator=(const Subscription&) = delete;

    private:
        int id = 0;
    };
};

/**
 * A change of key (spec section 15): from `sourceFrame` of the recording on,
 * the key is `mode` on `root` (0 = C; the mode's own tonic) - each stretch
 * its own mode, so a song in C major may pass through C mixolydian. The
 * frame is the recording's, as a note's source frames are, so a stretch of
 * the timeline takes the change along with the notes it belongs to. Before
 * the first change the key is the project's own (Project::getScaleRootNote,
 * getPreferredScaleMode).
 */
struct KeyChange
{
    int sourceFrame = 0;
    int root = 0;
    ScaleMode mode = ScaleMode::Major; // never None or Chromatic

    bool operator==(const KeyChange &other) const
    {
        return sourceFrame == other.sourceFrame && root == other.root && mode == other.mode;
    }
    bool operator!=(const KeyChange &other) const { return !(*this == other); }
};

/**
 * What a track file written before the track list kept beside its notes
 * (spec section 15): the accompaniment it linked and the voice's level.
 * They are the session's now (Session.h). Read from such a file so that the
 * session it is opened into takes them over (SessionSerializer::fromProject);
 * never written again, and not part of what makes a project modified.
 */
struct LegacyMix
{
    juce::File backingFile;
    int backingSampleRate = 0; // the file as it read when it was linked
    int backingChannels = 0;
    juce::int64 backingSamples = 0;
    bool backingAligned = false;
    bool backingAudible = false; // played along while editing
    float backingGainDb = -6.0f;
    float vocalGainDb = 0.0f;

    bool hasBacking() const { return backingFile != juce::File{}; }
};

// How far the first bar may be from the recording's start, either way.
inline constexpr double kTimelineBarOneLimitSeconds = 3600.0;

struct MacroParameters
{
    ScaleMode scaleMode = ScaleMode::Chromatic;
    int projectKeyRoot = 0;
    ScaleMode projectKeyMode = ScaleMode::Major;
    bool projectKeyInitialized = false;
    int pitchReferenceHz = 440;
    MidiReference::State midiReference;
    int timelineBeatNumerator = 4;
    int timelineBeatDenominator = 4;
    double timelineTempoBpm = 120.0;
    // Where the first bar begins, in the recording's seconds (the
    // standalone; spec editing-ui.md, "第 1 小節位置"). The grid, the ruler
    // and the metronome count bars from here; nothing in the audio moves.
    double timelineBarOneSeconds = 0.0;
    // The grid, the ruler's mode, the snapping and Snap (J) are not here:
    // they are the user's for every project (EditPreferences).
};

/**
 * Project data container.
 */
class Project
{
public:
    Project();
    ~Project() = default;

    // Presentation state saved with the project; zero size uses app defaults.
    int uiWidth = 0;
    int uiHeight = 0;
    bool thumbnailVisible = false;
    // Where the editor was looking, and the playhead, when last saved, so a
    // reopened project picks up where it was left. viewSaved is false for
    // projects saved before this existed.
    bool viewSaved = false;
    double viewScrollX = 0.0;
    double viewScrollY = 0.0;
    float viewPixelsPerSecond = 100.0f;
    float viewPixelsPerSemitone = 12.0f;
    double playheadSeconds = 0.0;

    // File operations
    void setFilePath(const juce::File &file) { filePath = file; }
    juce::File getFilePath() const { return filePath; }
    void setProjectFilePath(const juce::File &file) { projectFilePath = file; }
    juce::File getProjectFilePath() const { return projectFilePath; }
    void setAudioSha256(const juce::String &sha) { audioSha256 = sha; }
    juce::String getAudioSha256() const { return audioSha256; }
    juce::String getName() const { return name; }
    void setName(const juce::String &n) { name = n; }

    // The sound of each history step (Undo/SoundHistory.h); not copied.
    soundhistory::Ledger &getSoundLedger() { return soundLedger.get(); }
    const soundhistory::Ledger *findSoundLedger() const { return soundLedger.find(); }

    // Audio data
    AudioData &getAudioData() { return audioData; }
    const AudioData &getAudioData() const { return audioData; }

    // Notes
    std::vector<Note> &getNotes() { return notes; }
    const std::vector<Note> &getNotes() const { return notes; }
    void addNote(Note note);
    void clearNotes() { notes.clear(); }

    Note *getNoteAtFrame(int frame);
    std::vector<Note *> getNotesInRange(int startFrame, int endFrame);
    std::vector<Note *> getSelectedNotes();
    bool removeNoteByStartFrame(int startFrame);
    std::vector<Note *> getDirtyNotes();
    void selectAllNotes(bool includeRests = false);
    void deselectAllNotes();
    void clearAllDirty();

    // Curves drawn with the Pitch Shaper tool (DrawnCurve.h).
    std::vector<DrawnCurve>& getDrawnCurves() { return drawnCurves; }
    const std::vector<DrawnCurve>& getDrawnCurves() const { return drawnCurves; }
    int nextDrawnCurveId()
    {
        int id = 1;
        for (const auto& curve : drawnCurves)
            id = std::max(id, curve.id + 1);
        return id;
    }

    // Global settings
    float getGlobalPitchOffset() const { return globalPitchOffset; }
    void setGlobalPitchOffset(float offset) { globalPitchOffset = offset; }

    float getFormantShift() const { return formantShift; }
    void setFormantShift(float shift) { formantShift = shift; }

    // From where the recording is put back over an edited note
    // (HighsCrossover.h): the track's own choice in Hz (0: found from the
    // recording), and what was found (0: not looked for yet).
    double getHighsCrossoverChoice() const { return highsCrossoverChoice; }
    void setHighsCrossoverChoice(double hz) { highsCrossoverChoice = hz; }
    double getHighsCrossoverFound() const { return highsCrossoverFound; }
    void setHighsCrossoverFound(double hz) { highsCrossoverFound = hz; }
    double highsCrossoverHz() const
    {
        return highsCrossoverChoice > 0.0 ? highsCrossoverChoice
               : highsCrossoverFound > 0.0 ? highsCrossoverFound : 10000.0;
    }

    float getVolume() const { return volume; }
    void setVolume(float vol) { volume = vol; }

    // Per-project pitch-center correction strength (0-100%).  ARA regions
    // carry their own Project, so this remains independent per region.
    float getPitchCenter() const { return pitchCenter; }
    void setPitchCenter(float amount)
    {
        const float normalized = juce::jlimit(0.0f, 100.0f, amount);
        if (std::abs(pitchCenter - normalized) > 0.0001f)
        {
            pitchCenter = normalized;
            modified = true;
        }
    }

    // Get adjusted F0 with all modifications applied
    std::vector<float> getAdjustedF0() const;

    // Get adjusted F0 for a specific frame range
    std::vector<float> getAdjustedF0ForRange(int startFrame, int endFrame) const;

    // Get frame range that needs resynthesis (based on dirty notes)
    // Returns {-1, -1} if no dirty notes
    std::pair<int, int> getDirtyFrameRange() const;

    // Check if any notes are dirty
    bool hasDirtyNotes() const;

    // F0 curve dirty tracking (for pitch tools and undo/redo)
    void setF0DirtyRange(int startFrame, int endFrame);

    // The one F0 dirty range for note edits that re-render audio (pitch drag,
    // nudge, snap, pitch macro, pitch tools, formant, curve drawing) and for
    // their undo, redo and Restore. Pass the edited notes' own frame span; it
    // is padded by 60 frames each side. This range sets the synthesiser's
    // render window, so an edit, its undo and its Restore must mark it the
    // same way or the re-rendered audio around the note differs and clicks.
    void markNoteEditDirtyRange(int startFrame, int endFrame);
    void clearF0DirtyRange();
    bool hasF0DirtyRange() const;
    std::pair<int, int> getF0DirtyRange() const;

    // Modified state
    bool isModified() const { return modified; }
    void setModified(bool mod) { modified = mod; }

    // Loop range
    const LoopRange &getLoopRange() const { return loopRange; }
    void setLoopRange(double startSeconds, double endSeconds);
    void setLoopEnabled(bool enabled);
    void clearLoopRange();

    // Piano-roll scale visualization
    ScaleMode getScaleMode() const {
        const auto mode = macroParameters->scaleMode;
        return mode == ScaleMode::None || mode == ScaleMode::Chromatic ? mode : getPreferredScaleMode();
    }
    void setScaleMode(ScaleMode mode);
    ScaleMode getPreferredScaleMode() const { return useProjectKey ? getProjectKeyMode() : preferredScaleMode; }
    void setPreferredScaleMode(ScaleMode mode);
    int getScaleRootNote() const { return useProjectKey ? getProjectKeyRoot() : scaleRootNote; }
    void setScaleRootNote(int noteInOctave);
    void setDetectedKey(int root, ScaleMode mode) {
        detectedKeyRoot = juce::jlimit(0, 11, root);
        detectedKeyMode = mode;
        modified = true;
    }
    int getDetectedScaleRootNote() const { return detectedKeyRoot; }
    ScaleMode getDetectedScaleMode() const { return detectedKeyMode; }
    int getRegionKeyRoot() const { return scaleRootNote; }
    ScaleMode getRegionKeyMode() const { return preferredScaleMode; }
    bool getUseProjectKey() const { return useProjectKey; }
    void setUseProjectKey(bool inherit);
    int getProjectKeyRoot() const { return macroParameters->projectKeyRoot; }
    ScaleMode getProjectKeyMode() const { return macroParameters->projectKeyMode; }
    void setProjectKey(int root, ScaleMode mode);

    // Changes of key along the recording (KeyChange), in order. None: the
    // project's key throughout.
    const std::vector<KeyChange> &getKeyChanges() const { return keyChanges; }
    /** Kept in order, one a frame (the last given wins), roots 0..11, a
     *  mode that is a scale (major in place of none or chromatic); a change
     *  at or before frame 0 is dropped (that is the project's key). */
    void setKeyChanges(std::vector<KeyChange> changes);
    /** The root of the key at a frame of the recording. */
    int keyRootAt(int sourceFrame) const;
    /** ...and its mode: the project's own up to the first change of key,
     *  then each change's. */
    ScaleMode keyModeAt(int sourceFrame) const;
    /** ...of the key a note is sung in: where the middle of it was recorded. */
    int keyRootFor(const Note &note) const
    {
        return keyRootAt((note.getSrcStartFrame() + note.getSrcEndFrame()) / 2);
    }
    ScaleMode keyModeFor(const Note &note) const
    {
        return keyModeAt((note.getSrcStartFrame() + note.getSrcEndFrame()) / 2);
    }

    // What an older track file kept of the mix (LegacyMix): as it was read.
    const LegacyMix &getLegacyMix() const { return legacyMix; }
    void setLegacyMix(LegacyMix mix) { legacyMix = std::move(mix); }
    // The user confirmed the key (the wizard, or a flag on the ruler): the
    // wizard, run again, starts from it rather than from its own first guess.
    bool isKeyConfirmed() const { return keyConfirmed; }
    void setKeyConfirmed(bool confirmed)
    {
        if (keyConfirmed != confirmed)
        {
            keyConfirmed = confirmed;
            modified = true;
        }
    }

    int getPitchReferenceHz() const { return macroParameters->pitchReferenceHz; }
    void setPitchReferenceHz(int hz);
    // The snapping is the user's for every project (EditPreferences).
    bool getSnapToSemitones() const { return EditPreferences::current().snapToSemitones; }
    void setSnapToSemitones(bool enabled) { EditPreferences::setSnapToSemitones(enabled); }
    DragSnapMode getDragSnapMode() const { return EditPreferences::current().dragSnapMode; }
    void setDragSnapMode(DragSnapMode mode) { EditPreferences::setDragSnapMode(mode); }
    DoubleClickSnapMode getDoubleClickSnapMode() const { return EditPreferences::current().doubleClickSnapMode; }
    void setDoubleClickSnapMode(DoubleClickSnapMode mode) { EditPreferences::setDoubleClickSnapMode(mode); }
    const MidiReference::State& getMidiReference() const { return macroParameters->midiReference; }
    bool setMidiReference(MidiReference::State state);

    // Timeline/grid settings
    // The ruler's mode, the grid and Snap (J) are the user's for every
    // project (EditPreferences); the signature and tempo are the song's.
    TimelineDisplayMode getTimelineDisplayMode() const { return EditPreferences::current().displayMode; }
    void setTimelineDisplayMode(TimelineDisplayMode mode) { EditPreferences::setDisplayMode(mode); }
    int getTimelineBeatNumerator() const { return macroParameters->timelineBeatNumerator; }
    int getTimelineBeatDenominator() const { return macroParameters->timelineBeatDenominator; }
    void setTimelineBeatSignature(int numerator, int denominator);
    double getTimelineTempoBpm() const { return macroParameters->timelineTempoBpm; }
    void setTimelineTempoBpm(double bpm);
    double getTimelineBarOneSeconds() const { return macroParameters->timelineBarOneSeconds; }
    void setTimelineBarOneSeconds(double seconds);
    TimelineGridDivision getTimelineGridDivision() const { return EditPreferences::current().grid; }
    void setTimelineGridDivision(TimelineGridDivision division) { EditPreferences::setGrid(division); }
    bool getTimelineSnap() const { return EditPreferences::current().timelineSnap; }
    void setTimelineSnap(bool enabled) { EditPreferences::setTimelineSnap(enabled); }

    // Debug recording (DebugJournal.h): shared by copies of the project, so
    // the render worker's copy writes into the one that is saved.
    debugjournal::Journal &getDebugJournal() const { return *debugJournal; }

    // Q11 (RecordingFingerprint.h): the recording the analysis and the edits
    // belong to. Invalid for a project without its recording.
    const recording::Fingerprint &getRecordingFingerprint() const { return recordingFingerprint; }
    void setRecordingFingerprint(recording::Fingerprint fingerprint)
    {
        recordingFingerprint = std::move(fingerprint);
    }
    // The rendered edits of a project file that links its recording, kept
    // from the load until the recording is read (recordingchange::hydrate).
    // linksRecording: the file carried no audio of its own.
    std::vector<recording::Piece> &getLinkedEditPieces() { return linkedEditPieces; }
    bool linksRecording() const { return linkedRecording; }
    void setLinksRecording(bool links) { linkedRecording = links; }

    std::shared_ptr<MacroParameters> getMacroParameters() const
    {
        return macroParameters;
    }
    void setMacroParameters(std::shared_ptr<MacroParameters> parameters);

private:
    juce::String name = "Untitled";
    juce::File filePath;
    juce::File projectFilePath;
    juce::String audioSha256;

    AudioData audioData;
    NoteList notes;
    std::vector<DrawnCurve> drawnCurves;

    float globalPitchOffset = 0.0f;
    float formantShift = 0.0f;
    double highsCrossoverChoice = 0.0;
    double highsCrossoverFound = 0.0;
    float volume = 0.0f; // dB
    float pitchCenter = 0.0f;

    // F0 direct edit dirty range
    int f0DirtyStart = -1;
    int f0DirtyEnd = -1;

    bool modified = false;

    LoopRange loopRange;
    bool useProjectKey = true;
    int detectedKeyRoot = 0;
    ScaleMode detectedKeyMode = ScaleMode::Major;
    ScaleMode preferredScaleMode = ScaleMode::Major;
    int scaleRootNote = 0; // 0 = C, 1 = C#, ..., 11 = B
    std::vector<KeyChange> keyChanges;
    LegacyMix legacyMix;
    bool keyConfirmed = false;
    std::shared_ptr<MacroParameters> macroParameters;
    std::shared_ptr<debugjournal::Journal> debugJournal = std::make_shared<debugjournal::Journal>();
    recording::Fingerprint recordingFingerprint;
    std::vector<recording::Piece> linkedEditPieces;
    bool linkedRecording = false;
    soundhistory::Slot soundLedger;
};
