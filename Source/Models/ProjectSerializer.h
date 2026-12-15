#pragma once

#include "../JuceHeader.h"
#include "Project.h"

/**
 * Handles Project serialization to/from JSON format.
 *
 * Design principles:
 * - Decoupled from Project class (Project doesn't know about serialization details)
 * - Uses JUCE's built-in JSON support (no external dependencies)
 * - Stateless utility class
 */
class ProjectSerializer {
public:
    // 6: the warp layer (WarpMap.h). Older formats kept per-note timing that
    // the warp map cannot reproduce, so they are refused (spec Q3) and
    // lastLoadWasLegacy() says why.
    // 7: a project file may link its recording instead of embedding the
    // audio (spec Q11, RecordingFingerprint.h): "recording" and
    // "editPieces" in place of "waveform", "originalWaveform" and
    // "melSpectrogram". Version 6 files still open as before.
    // 8: a stretched project's edits are blended onto the recording
    // stretched once, at its own rate ("referenceFromRecording" in "warp",
    // AudioData::warpReferenceFromRecording). A build before it stretches
    // the analysis copy on its own and would lay the saved edits over a
    // reference they do not meet, so it refuses the file. Versions 6 and 7
    // still open: stretched, they keep their own reference until the warp
    // is next laid out.
    // 9: stretched audio is stretched by what it holds - voice, breath and
    // fry each their own way ("stretch": 2 in "warp", WarpedSource.h).
    // A build before it stretches everything with one setting and would
    // lay the saved edits over a reference they do not meet, so it refuses
    // the file. Versions 6 to 8 still open: stretched, they are laid out
    // again as they are opened (warpLayoutPending), which stretches the
    // recording the new way and renders every edit anew.
    // 10: a note may keep stretches of the recording marked by hand
    // ("keptHeadUntil", "keptTailFrom", Note::setKeptRange). A build before
    // it would not see them: it would render those notes by what the
    // detector finds, and save them without the marks. So it refuses the
    // file. Versions 6 to 9 still open, no note of theirs marked.
    // 11: the wizard's data (spec section 15): changes of key along the
    // recording ("keyChanges"), the accompaniment the project links
    // ("backing") with the voice's level beside it ("vocalGainDb"), and
    // notes locked against automatic tuning ("locked"). A build before it
    // would show and snap to one key throughout, and save the project
    // without any of them. So it refuses the file. Versions 6 to 10 still
    // open, with none of these.
    // Since the track list (spec section 15) the accompaniment and the
    // levels are the session's (SessionSerializer): "backing" and
    // "vocalGainDb" are no longer written. They are still read, into
    // Project::getLegacyMix(), for the session a track file opened by itself
    // makes. The format number stays 11: a file without them is one a build
    // of format 11 opens.
    static constexpr int FORMAT_VERSION = 11;
    // The stretch rules a file's composite was laid out with ("stretch" in
    // its warp; none: 1). A stretched file from older rules is laid out again
    // as it is opened, so a project always sounds as this build stretches
    // (the user, 2026-12-08: "規則改版就重算" - a Cubase project reopened
    // played the breath the old splice had broken). Raise it with every
    // change to how a stretch sounds (WarpedSource, BreathSplice,
    // NoiseStretch, OverlapStretch, StretchConsistency, their settings).
    //   2: each kind of sound stretched its own way (WarpedSource.h).
    //   3: breath and sibilance spliced from the recording, the splices
    //      kept to the breath (BreathSplice.h); runs with no silence cut
    //      at their quietest (2026-12-08).
    //   4: a breath's own waveform takes over through the quiet before it,
    //      so signalsmith does not smear its start ahead of it
    //      (WarpedSource.cpp breathLeadIn, 2026-12-08).
    //   5: a splice measures the breath by its highs and plays no piece of
    //      it a third time (BreathSplice.h); a breath where two blocks meet
    //      is made whole, once (WarpedSource.cpp layKindsOver, 2026-12-09).
    //   6: a splice takes no start, burst or pop (BreathSplice.h, 2026-12-09).
    //   7: plosives filled with shaped noise, other breath split at one join
    //      with its gap made again, onsets not smeared (StretchFill.h,
    //      2026-12-09).
    //   8: before an onset the copy starts where the map is and takes up
    //      how late it is across the closure, read slower (2026-12-09).
    //   9: the same in steps at rate 1, a voice under the closure spliced
    //      in step and what is left over shared out (StretchFill.cpp,
    //      2026-12-09; read slower the vowel's end came out lower).
    //  10: no step before it is done reads the onset early (a "d" heard
    //      three times, a click before an onset; 2026-12-09).
    //  11: steps only where the copy late would play again what the map
    //      has ended (a closure); through a voice that goes on, none (a
    //      thump at 0:54.174, 2026-12-09).
    //  12: walking back from an onset, the map's own onset not yet in the
    //      run is not taken for a clean run (1:01.21 at 1.40x, 2026-12-09).
    //  13: no step lands where the copy late swells again, and more steps
    //      are tried when one does not fit (the vowel's tail heard twice at
    //      5:18.248 at 1.40x, 2026-12-09).
    //  14: steps land past the vowel's end where they fit (the closure
    //      before the "d" at 5:18.248 at 1.40x not clean, 2026-12-09).
    //  15: a "ts" made again in its middle, the noise following its band
    //      (the splice played a piece twice, "tsu" 1:00.549 at 1.40x).
    //  16: the ring before an onset also sought over 2 kHz, and covered
    //      from there where the copy steps through a closure past the
    //      vowel's end (8 ms left before the "d" at 5:18.248 at 1.40x, the
    //      first difference there the voice; 2026-12-09).
    //  17: a breath's lows across its gap made again, following the
    //      recording (played twice, "X+X" at 0:57.255 at 1.50x); the most
    //      ratio measured from the map itself (2026-12-09).
    //  18: a "ts" given those lows too (its gap played the vowel after it,
    //      "chia" 3:38.649 at 1.50x); a breath or "s" straight into a voice
    //      played on at rate 1 through its onset, not rung ahead ("sei"
    //      3:38.012 at 1.50x; 2026-12-09).
    //  19: a breath's lead-in found quiet by what it plays, not by where
    //      the map is (the vowel before a "k" heard again, "back" 5:12.536
    //      at 1.50x; 2026-12-10).
    //  20: whether the copy late steps through a closure judged where the
    //      map really is, the closure against the voice before the onset,
    //      over 2 kHz too ("ho~do" 5:40.972, "tsu~ka" 5:43.011 at 1.50x);
    //      the farther start played straight where nothing heard repeats
    //      ("da" 5:57.474); steps not back over a click read ("ki" 3:10.948
    //      at 1.30x; 2026-12-10).
    //  21: the reference erase (對照擦除): between a vowel's end and where
    //      the recording plays as it is - an onset's copy, a filled plosive
    //      or affricate - what the run holds over the recording's closure
    //      is brought down to it, over a short transform (the user, after
    //      listening to the offline prototype on 少女レイ 1.40x; 2026-12-11).
    //  22: a noise span over 120 ms is not a plosive's aspiration: a breath
    //      that starts hard after a closure is made again as a breath, not
    //      played at rate 1 with a dark tail (煙幕 1.40x; 2026-12-11).
    //  23: two sounds in one noise span (a breath, then the "sh" of the word
    //      after it) are cut apart where the second starts and stretched
    //      each on its own; as one span only the breath grew (煙幕 1.40x;
    //      2026-12-11).
    //  24: a sound's dying end before a breath is not cut off as a part of
    //      its own (its gap was noise where the recording has none; 煙幕
    //      1.40x, 2026-12-11).
    //  25: a ring over 2 kHz before an onset that comes straight out of a
    //      voice (no closure: the copy is not taken back over it) is erased
    //      over 2 kHz against the recording where the map has it (the "z"
    //      of 煙幕 1:01.504 at 1.40x; 2026-12-11).
    //  26: ... against what the copy will play (late), not the recording
    //      where the map has it: the rise into the "z" stayed in the run
    //      and the copy played it again (2026-12-11).
    //  27: an onset's copy starts where the map has the onset, and drops
    //      back to where it is placed for the hand-back past it (placed
    //      for the hand-back all the way it was 3 - 17 ms late: a
    //      consonant shorter, the vowel before it longer; the "z" of 煙幕
    //      1:01.498 at 1.40x, 2026-12-11). A ring under the copy's fade in
    //      is erased over 2 kHz as well.
    // 28: an onset with a voice and no place to drop back at once starts within
    // a period of the map (a voice that starts later, its start there) and drops
    // back whole periods of the voice.
    // 29: a noise span is cut where a sound in it ends as well (12 dB down), and
    // the quiet after it, 20 dB under, is left to the run; a span with its
    // plosive's closure starts 5 ms before the burst (晚餐歌 3:00.377 and
    // 3:13.774 at 1.40x, the user, 2026-12-12).
    // 30: in a voice an onset's copy drops back one beat at a time, each time
    // it is a period ahead of the map, and every hand-back is in step with the
    // run where it takes over, not with the map (晚餐歌 0:48.669, 3:01.977 and
    // 3:13.774 at 1.40x, the user in RX, 2026-12-12: a seam in the harmonics).
    // 31: in a voice the fades between an onset's copy (or a breath's fill) and
    // the run are made in each frequency, the phase turned from the one to the
    // other, not sample by sample (the run is not the recording's wave: its
    // harmonics out of step cancelled half way, 晚餐歌 1:49.786 and 3:13.774
    // at 1.40x, the user in RX, 2026-12-12); and no copy drops back at once
    // where it leaves or lands in a voice (0:51.114, 1:56.762, 2:02.839).
    // 32: after a sound the fill plays on into the quiet until the run is
    // quiet too (the run rang an "s" on 25 ms past its end on the map: 晚餐歌
    // 3:57.387 and 4:10.400 at 1.40x), and the quiet ends where the next
    // sound starts (a breath 43 ms after an "s" was left to the run, 1:29.100;
    // the user, 2026-12-12).
    // 33: playing on into the quiet goes on to the recording's own quiet
    // (not only until the run is 20 dB under the sound), stops before the
    // recording it plays is the next sound, and is not joined in each
    // frequency (which read 21 ms more of it): 8 ms of the next sound 10 dB
    // over the quiet after 3:57.387, seen by the user in RX, 2026-12-12.
    // 34: a copy that plays on into a voice a beat at a time is handed back
    // where the voice's fundamental is in step with the run (it was where
    // all of the two were nearest, and the run's fundamental is 0.4 of a
    // period behind the rest of it: one beat 6.1 ms long among beats of
    // 3.75 ms, 煙幕 1:00.446 at 1.40x, the user, 2026-12-12).
    // 35: a fill whose spectrogram is not the recording's where the map has
    // it (8 dB off in a band for 12 ms), where the run's is, is left to the
    // run (晚餐歌 2:52.107 and 2:52.736 at 1.40x, the user in RX, 2026-12-12).
    // 36: a short sound is cut off from the quiet after it; a tick before the
    // closure is not the burst; a span off the map is made again in two
    // halves where that is nearer the map than the run; a gap in a quiet is
    // made at the join's own level (2026-12-12).
    // 37: the fry is laid from its end as well and meets the voice after it
    // in phase (六等星 1:18.567 at 1.40x, a catch in a "bo", 2026-12-12).
    // 38: an onset is handed back by the shortest period the recording has
    // there (晚餐歌 1:15.682 at 1.40x, found by the whole-song scan, 2026-12-12).
    // 39: a copy dropped back in a noise plays nothing twice; the time is
    // made again as noise that follows the recording (六等星 0:37.090 at
    // 1.40x, a "ta" whose aspiration played twice, the user in RX, 2026-12-12).
    // 40: over 1 kHz the ring before a vowel that opens out of a nasal is
    // taken down to the recording's (六等星 0:37.683 "me" and 0:37.968 "ni"
    // at 1.40x, the user in RX, 2026-12-12).
    // 41: rule 39 also where the noise is steady for 5 ms only, nothing made
    // before the burst, at the level of the recording next to it (六等星
    // 0:43.342, 1:46.151, 4:52.329, the user in RX, 2026-12-12).
    // 42: rule 39 with a voice under the noise - the noise over it made
    // again, the voice dropped back as before; fades of 2.5 ms where 5 leave
    // no room; made only where what is over 1 kHz is one level (六等星
    // 1:21.275, 2:27.016, 4:07.143, 5:16.136 and 煙幕 2:18.959 at 1.40x, the
    // user in RX, 2026-12-13).
    // 43: the rules for what does not stretch, and a breath's splices, past
    // 1.5x too (少女レイ 4:47.378 at 1.40x under a marker, 1.574x there: the
    // breath made again whole, "a little phaser", the user, 2026-12-14).
    // 44: the noise made again (NoiseStretch) on windows of 2048 samples,
    // not 1024 (煙幕 5:17.676 at 1.40x: a breath made again whole, "phaser
    // 感", the user, 2026-12-14).
    //  45: nearer the recording as the map has it, the whole song checked
    //      against it (whole.py; the user, 2026-12-15, four places in one
    //      chorus of 晚餐歌 that were not in the recording). An onset after
    //      the quiet a sound leaves is covered like any other (the run's
    //      ring 22 ms before a "g"); a voice has its beat where what is
    //      under 2 kHz comes up, a burst before it is played on the map with
    //      the time between made again as noise, and with no noise there the
    //      onset is the voice's and its beats are dropped as far on as it
    //      takes (71 of 160 onsets 6 ms or more late, now 10); a noise span
    //      under 40 ms that the run plays twice is made again (a "j"); and a
    //      plosive's recording is left for its noise before it dies away (a
    //      dark line in a "chi").
    static constexpr int STRETCH_RULES = 45;
    // The rules a file's edited notes were rendered with ("synth"; none: 1).
    // A file rendered by older rules is laid out again as it is opened, every
    // edited note rendered anew, as for STRETCH_RULES (the user, 2026-12-08:
    // "也加版本號" - the Cubase project holds the rendered audio, and a fix to
    // how a note is rendered would never reach a project saved before it).
    // Stretched or not: an unedited file is laid out once, which renders
    // nothing. Raise it with every change to how an edited note sounds
    // (IncrementalSynthesizer, the vocoder and its inputs, PSOLA, the formant
    // shift, the blend onto the reference, their settings).
    //   2: the first stamp (2026-12-08).
    //   3: PSOLA leaves no hole where a stretch with no pitch meets a voiced
    //      one (the wide grain stops short of the narrow one's mark;
    //      少女レイ 3:55.341, 2026-12-11).
    //   4: the recording is put back from where the track's voice stops
    //      having a pitch, 6 to 10 kHz (HighsCrossover.h), not from 10 kHz
    //      for every track (2026-12-11).
    //   5: Rubber Band changes the pitch where the curve does, not 82 to
    //      105 ms before it, and its audio keeps one alignment from one
    //      handover to the other (晚餐歌 1.40x 35.17 s, 2026-12-12).
    //   6: a note put back whose start is fry kept as the recording has no
    //      frames left to the vocoder between the two (六等星 1.40x 78.495 s,
    //      a click after 還原音高, the user, 2026-12-12).
    //   7: after fry kept as a word starts the vocoder is given the pitch the
    //      curve stops climbing at, not the first timeline frame of the one
    //      the voice arrives in (stretched, a value part way up: 六等星 1.40x
    //      78.55 and 79.88 s, the pitch heard split, the user, 2026-12-12).
    //   8: every handover between the render and the recording is checked
    //      (HandoverCheck.h): moved to where the two are as loud under
    //      1 kHz, lined up wherever a voice is on either side, each stretch
    //      of render on its own and by the sound itself; and the voice tail
    //      pressed down under a sibilant no longer rings back from the vowel
    //      after it (六等星 1.40x, every note lowered 0.1: 78.54, 79.77,
    //      109.2 and 152.31 s, the user, 2026-12-13).
    //   9: where the recording is warped the vocoder is given the mel of
    //      what the warp layer plays (PlayedMel.h), not the recording's mel
    //      read through the map: a burst the layer keeps at its own speed
    //      and place was rendered stretched and up to 20 ms early below the
    //      crossover (少女レイ 1.40x, every note raised 0.1: t, k, b, d
    //      smeared across the song, the user, 2026-12-13).
    //  10: a burst is the recording's below the crossover too
    //      (BurstKeep.h): the vocoder's own stood 1 to 10 ms from the one
    //      put back above it, a consonant in two pieces (the user,
    //      2026-12-13: "短子音被分頻點切割後上下落點不一致").
    //  11: the recording is put back from lower while the voice under the
    //      track's crossover has no pitch (PitchlessBands.h): a note dying
    //      away into its breath had the breath rendered as harmonics (煙幕
    //      1.40x 4:48.724, the user, 2026-12-14: "電感").
    //  12: a burst kept at every frequency is a handover like the rest
    //      (placed, lined up, judged), the lows stay the render's where the
    //      voice goes on through the rise (an "m" opening into a vowel, a
    //      vowel's own first periods), and nothing unheard is lined up
    //      (BurstKeep.h, HandoverCheck.h): the head of a vowel broke at its
    //      fundamental, 15 places in one chorus (the user, 2026-12-14).
    //  13: what one shift and one angle leave between the render and what
    //      it hands over to is taken up partial by partial
    //      (HandoverPartials.h): the vocoder handing over to a note rendered
    //      by Rubber Band left the fundamental 59 degrees apart, three
    //      periods a semitone flat (the user, 2026-12-14: "a 中間抖了一下").
    //  14: only where the two have one period (HandoverPartials.h): the
    //      head of a vowel after a burst, periods of 194 and 488 samples,
    //      had its first periods changed.
    //  15: between the notes the curve goes on as the recording does, from
    //      where the note left it (GapPitch.h): it fell to the note's name
    //      in one frame while the voice was still dying away, and the
    //      vocoder's last periods went semitones up and down (the user,
    //      2026-12-15: "na 的尾音有抖抖的感覺，原始錄音沒有").
    static constexpr int SYNTH_RULES = 15;
    static constexpr int FIRST_WARP_FORMAT_VERSION = 6;

    /** True when the last fromJson()/fromBinaryArchive() call refused a
     *  project saved by a PitchNet without the warp layer. */
    static bool lastLoadWasLegacy();

    enum class BinaryArchiveMode {
        // Standalone documents and conventional plug-in state must remain
        // usable without an external audio source.
        selfContained,

        // ARA region state can recover immutable source samples from the host,
        // cheaply rebuild source-derived features, and restore edited audio
        // from the separately persisted processed-region render. Keep edit
        // state, but omit all project-level waveform and mel buffers.
        hostBackedARA
    };

    /**
     * Save project to JSON file.
     */
    static bool saveToFile(const Project& project, const juce::File& file);

    /**
     * What saveToFile writes, as JSON: with the recording known, the linked
     * form (the rendered edits as pieces); without, the audio and the
     * analysis embedded. toJson's defaults are not this - they leave the
     * pieces and the caches out - so whoever needs the project "as saved"
     * (the App's Relink Recording reads it back) asks here.
     */
    static juce::var toSavedJson(const Project& project);

    /**
     * Load project from JSON file.
     */
    static bool loadFromFile(Project& project, const juce::File& file);
    // Same, reporting progress (0..1) between the read, parse and build stages.
    // Safe to call off the message thread; the callback runs on that thread.
    static bool loadFromFile(Project& project, const juce::File& file,
                             const std::function<void(double)>& onProgress);

    /**
     * Convert project to JSON object.
     */
    static juce::var toJson(const Project& project,
                            bool includeAnalysisCache = false,
                            bool includePitchData = true);

    /**
     * Load project from JSON object.
     */
    static bool fromJson(Project& project, const juce::var& json);

    /**
     * Serialize project metadata as compact JSON plus heavy analysis/render
     * caches as raw binary buffers. Intended for DAW/plugin state archives.
     */
    static bool toBinaryArchive(const Project& project,
                                juce::MemoryBlock& destData,
                                BinaryArchiveMode mode =
                                    BinaryArchiveMode::selfContained);

    /**
     * Same archive, written straight into a caller-owned stream. Lets the
     * plug-in state path emit the archive once instead of building a whole
     * second copy of it in an intermediate MemoryBlock.
     */
    static bool toBinaryArchive(const Project& project,
                                juce::OutputStream& out,
                                BinaryArchiveMode mode =
                                    BinaryArchiveMode::selfContained);

    /**
     * Load a project from toBinaryArchive(). Falls back to false for unknown
     * input so callers can try legacy JSON.
     */
    static bool fromBinaryArchive(Project& project, const void* data,
                                  size_t sizeInBytes);

    /** True when the two notes would be saved the same: every field a
     *  project file holds for a note, its curves included. */
    static bool writtenAlike(const Note& a, const Note& b);

private:
    // Note serialization
    static juce::var noteToJson(const Note& note, bool includeAnalysisCache,
                                bool includePitchData);
    // legacyPitchCenter is the project-wide strength, used for notes saved
    // before each note stored its own (0 when no correction was applied).
    static bool noteFromJson(Note& note, const juce::var& json,
                             float legacyPitchCenter);

    // Pitch data serialization
    static juce::var pitchDataToJson(const AudioData& audioData);
    static bool pitchDataFromJson(AudioData& audioData, const juce::var& json);
    static juce::var audioBufferToJson(const juce::AudioBuffer<float>& buffer);
    static bool audioBufferFromJson(juce::AudioBuffer<float>& buffer, const juce::var& json);
    static juce::var melSpectrogramToJson(const std::vector<std::vector<float>>& mel);
    static bool melSpectrogramFromJson(std::vector<std::vector<float>>& mel, const juce::var& json);

    // Array helpers (compact string format)
    // Every value as it is (its bits, base 64), read back bit for bit; the
    // reader also takes the values as text, as projects were saved before.
    static juce::String floatArrayToString(const std::vector<float>& arr);
    static std::vector<float> stringToFloatArray(const juce::String& str);
    static juce::String boolArrayToString(const std::vector<bool>& arr);
    static std::vector<bool> stringToBoolArray(const juce::String& str);

    ProjectSerializer() = delete;
};
