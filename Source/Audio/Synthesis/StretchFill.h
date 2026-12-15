#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

/**
 * What a stretched run is given after signalsmith, the fry and the breath
 * (WarpedSource.h) have rendered it: three ways of not stretching what does
 * not stretch, chosen by ear on 少女レイ at 1.20x and 1.30x (the user,
 * 2026-12-09, the whole song listened to with headphones).
 *
 * 1. A plosive's aspiration (the "k" of "ki"): where the recording has a
 *    burst after a closure - its highs (the first difference, 1 ms) rise 20
 *    dB or more over 2 ms, and the 25 ms before are 20 dB or more under the
 *    burst - and from 10 ms after the burst less than 90% of its power lies
 *    above 4 kHz - and the span is 120 ms or shorter (longer, it is a breath
 *    that starts hard: point 3). Its start plays the recording at rate 1, from the span's
 *    start to 15 ms before its end; the time the stretch adds is filled from
 *    there to the span's end with noise shaped like the recording: two
 *    noises, one coloured like the 18 ms before that point, one like the
 *    last 10 ms, crossfaded in power across the fill. Each is one long
 *    random block filtered to its colour at once. Spliced, the "k" played
 *    22.9 ms of itself again (heard as a repeat); smeared by signalsmith it
 *    pulsed; rebuilt frame by frame (Griffin-Lim) it repeated itself about
 *    every 6 ms. This was heard as the same as RX Spectral Repair's Replace.
 * 2. An affricate ("ts": 90% or more above 4 kHz) is made again as point 3,
 *    but over 1 kHz with noise that follows its band down (colours over 5
 *    ms along the recording across the gap): two fixed colours broke that
 *    band (0:35.066), and the splice it was once left to played 20 - 31 ms
 *    of it again (1:00.549). Under 1 kHz as point 3 (2026-12-09: the two
 *    halves run on into the gap played the vowel after a "chia" there).
 * 3. Any other noise (a breath, an "s"): one join, where the 20 ms on its
 *    two sides are most alike (in spectrum, 560 Hz to 18.7 kHz) within the
 *    middle half of the span; both halves play at rate 1 and the time the
 *    stretch adds goes between them. The gap and 10 ms on each side of it
 *    (at most an eighth of the span) are made again. Over 1 kHz (a raised
 *    cosine from 700 to 1300 Hz): noise coloured like the 20 ms before and
 *    after. From 80 Hz to 1 kHz: noise whose colour follows the recording
 *    from 10 ms before the join to 10 ms after across the gap (frames of 21
 *    ms), at the level of the span's own 20 ms either side, its colour taken
 *    from the span alone. Under 80 Hz (a 12 Hz airflow, coloured into noise,
 *    came out as a dirty low rumble): the recording itself read along that
 *    path. Under 1 kHz the two halves, run on into the gap and crossfaded,
 *    played there what each plays in its own place, heard as the breath
 *    twice ("X+X", 0:57.255 at 1.50x, 2026-12-09). Spliced 3 times, an inhale
 *    played 36.8 ms of itself three times over, heard as a pulse
 *    (0:49.616). The sound after a breath can start up to 54 ms off its
 *    place; heard and accepted. Where a voice starts right after the span
 *    (an "s" into "ei": its lows, under about 2 kHz, rise 18 dB or more over
 *    the span's last 20 ms within 30 ms of its end) and the run between the
 *    span and that onset carries 3 dB or more over the recording's, the
 *    second half plays on at rate 1 through the onset, handed back to the
 *    run 10 to 60 ms after it as an onset is (point 4); the time that adds
 *    goes into the gap, and the voice comes 3 - 20 ms late. Left to the
 *    run, signalsmith rang it back over the span's end, where point 4 does
 *    not go ("sei" 3:38.012 of 少女レイ at 1.50x: 18 ms before the vowel 7 -
 *    11 dB over the recording under 1 kHz, heard as a flam; 2026-12-09).
 *    Two sounds in one span - a breath, then the "sh" of the word after it:
 *    the labels tell noise from voice, not one noise from the next - are
 *    cut apart first and each is a span of its own (points 1 to 3): where
 *    the 30 ms after are 12 dB or more over the 30 ms before, at the
 *    quietest 10 ms of the 40 ms before that, each part 60 ms or longer.
 *    A part before a cut that does not last (10 ms within 20 dB of its
 *    loudest, starting anywhere over 40 ms or more) is a sound's dying end
 *    and stays with the sound after it.
 *    Across the cut the recording plays on. As one span its one join went
 *    into the breath and the "sh" played at rate 1 (煙幕 1:11.997 at 1.40x,
 *    the user, 2026-12-11: a consonant is stretched too).
 * 4. A voice starting after a closure (an onset: its highs rise 15 dB or more
 *    over 2 ms and the 12 ms before are 18 dB or more under it, and the 15
 *    ms of the run before it carry 3 dB or more over the recording's):
 *    signalsmith smears it half a window back into the quiet before it,
 *    heard as a ring before the note. The recording plays at rate 1 there
 *    instead, handed back to the run 10 to 60 ms after the onset where both
 *    play the same moment of the recording and differ least. Placed for
 *    that all the way the copy is a few ms late (0.29 of the way to the
 *    hand-back at 1.40x): its onset late and its end where the map has it,
 *    a consonant came out shorter. So it starts where the map has the
 *    onset and, past it, drops back over 5 ms to where it hands back, where
 *    the recording and itself that much earlier are nearest; the hand-back
 *    and the drop are chosen together (rule 27). With no such place and a
 *    voice within 30 ms, it joins the run from whole periods of the voice
 *    less behind - in a voice the run is the recording's wave at the
 *    recording's own period - and drops them a period or more at a time,
 *    one beat faded into the one before; the onset is then within a period
 *    of the map, or, when the voice starts after it, the voice's start is
 *    (rule 28). After a plosive it runs
 *    into the plosive's own recording. Before the onset it covers the run back from the earlier of
 *    the run's onset and its own, as long as the run there is 3 dB or more
 *    over what an ideal stretch holds there (the recording at its place on
 *    the map; a clean stretch of under 3 ms does not end it), and 2 ms
 *    more: at most 45 ms before its onset, never back into a noise span.
 *    Where the run is clean - a vowel's or a breath's end - it stays. Taking
 *    only the recording's quiet (as deep as 18 dB) instead left the run's
 *    own onset before the copy's, heard twice ("de", 4:11.907), and its ring
 *    (3:40.951); going back as far as the closure went cut a breath's end
 *    (2:42.120). Onsets in or within 60 ms of another noise span are left
 *    to it. After a plosive the walk back starts where the plosive's fill
 *    has faded into the recording (its start plus 5 ms), and nothing is
 *    copied if nothing before is rung: past that point the run already is
 *    the recording, and the quiet of its own closure there, 3 ms or more,
 *    stopped the copy short of the ring before the span (2:48.624).
 *
 * 5. The reference erase (對照擦除), after the four above, a second line
 *    behind them: their thresholds were all found on one song. Before each
 *    place where the recording plays as it is - an onset's copy from after
 *    its last step, a filled plosive or affricate from 5 ms after its start
 *    - the dark band runs from the vowel's end (the last millisecond of the
 *    150 before the onset within 15 dB of the loudest, over 2 kHz; a closure
 *    of 8 ms or more that falls 18 dB) on the map to there, at most to 3 ms
 *    before the onset. What should be heard in it is the recording's
 *    closure, spread evenly over it. Over a transform of about 10 ms every
 *    eighth of it, each cell of the run over the most the recording holds
 *    within 2 frames and 1 bin of it, and 3 dB, is brought down to that:
 *    only down, its phase kept. From the onset on nothing changes. Where
 *    the copy covers the whole closure (a breath's end played at rate 1)
 *    there is no band and nothing is taken: assuming only the last 8 ms
 *    were the recording took the ends of three breaths (1:49.675 of 少女レイ
 *    1.40x, the offline prototype; the user, 2026-12-11). What it cannot
 *    take: the 8 ms or so right after the vowel's end, where what it may
 *    hold follows the vowel's own end.
 *
 * What a span is given depends on the recording and on where the span lies
 * on both sides of the map alone: kept in the run cache (Memo) and taken
 * again on the next render while it lies there, so a drag makes again only
 * the spans it moves.
 *
 *    An onset straight out of a voice has no closure: where a ring was
 *    found over 2 kHz before it and the copy was not taken back over it (it
 *    would play the voice again), the erase works over 2 kHz only, from
 *    where the ring starts to where the copy is the recording, against
 *    what the copy will play (the recording late by the copy's shift: against
 *    the recording where the map has it the rise into the onset stayed in
 *    the run and the copy played it again), each cell held to the mean power of
 *    the cells around it and 3 dB more (noise against noise: against their
 *    largest most of the ring stayed). Under 2 kHz nothing changes (the "z"
 *    of 煙幕 1:01.504 at 1.40x, seen as a fade-in of noise before it, up to
 *    12 dB over the recording over 3 kHz; the user, 2026-12-11).
 *
 * Each of the four is used where its span (or, for an onset, the map where
 * it is) is stretched longer, however far (rule 43: up to rule 42 only as
 * far as 1.5x, the range that had been listened to and no more of a reason
 * than that; past it a breath was the noise made again from end to end,
 * heard as "a little phaser" at 1.574x, 少女レイ 4:47.378 at 1.40x with a
 * marker 84 ms late, the user, 2026-12-14: "如果沒有明確理由要設上限 那就
 * 不要設限"); shortened, the run is as rendered (not listened to).
 */
namespace warp
{
namespace fill
{
enum class NoiseType : std::uint8_t
{
  Plosive,
  Affricate,
  Other,
};

/** A noise span of the run: timeline samples [start, end). */
struct Span
{
  int start = 0, end = 0;
  int sourceFrame = 0; // where it starts in the recording, for its seed
};

struct Settings
{
  double sampleRate = 44100.0;
  std::uint32_t seed = 0;
  // Rule 35: a fill that is not what the recording is on the map, where the
  // run is, is left to the run. (Off in tests whose run is not an engine's.)
  bool checkAgainstTheMap = true;
};

/** What refineRun did, for tests and the offline tool. */
struct Report
{
  struct Filled
  {
    int start = 0, end = 0;
    NoiseType type = NoiseType::Other;
    bool filled = false; // false: left as rendered
    // Played on through an onset after it (3): where it hands back, and how
    // far behind the recording is there (timeline sample - the recording's).
    int handBack = -1, handBackLag = 0;
    int handBackBeats = -1; // the beats it dropped on the way (rule 30; -1: not a beat at a time)
  };
  struct Onset
  {
    int at = 0;        // the run's onset (timeline sample)
    int copyAt = 0;    // the recording's onset as the copy plays it
    int from = 0;      // where the copy starts covering the run (before its fade)
    int handBack = -1; // where it hands back (-1: into a plosive)
    int shift = 0;     // the copy plays the recording's sample t - shift at t
    double excessDb = 0.0, differenceDb = 0.0;
    int eraseFrom = 0, eraseTo = 0; // the reference erase's band (point 5), empty where it did nothing
    double erasedDb = 0.0;           // what it took from the band (dB, 0 or under)
    // In a voice the copy drops back a period or more at a time (rule 28):
    // from each of `periodAt`, over one period or 5 ms, `periodBy` further
    // behind than `shift`, and the ones before it.
    std::vector<int> periodAt, periodBy;
    // Or all at once (rule 27): from `backAt`, `back` samples, the two
    // `backAlike` alike there (1 the same wave, 0 as two noises). Not in a
    // voice that can be dropped a beat at a time (rule 30).
    int backAt = -1, back = 0;
    double backAlike = 1.0;
    // Or, in a noise, nothing twice (rule 39): from `madeFrom` to `madeTo`
    // the time the drop makes room for is made again as noise that follows
    // the recording, and past it the copy goes on from where it left, `back`
    // further behind. (-1: not made.)
    int madeFrom = -1, madeTo = -1;
  };
  // Every place the fills fade one signal into another (the run into a
  // copy of the recording, the copy into itself further behind, the copy
  // back into the run), and how alike the two are over the fade: 1 one wave,
  // 0 as two noises, under 0 out of step. In a voice, out of step the two
  // cancel as they cross - a break across the harmonics, heard as the
  // onset twice (晚餐歌 at 1.40x, the user in RX, 2026-12-12: the 9 heard
  // were -0.22 to 0.41 alike but one, the 10 of 少女レイ heard as clean 0.63
  // to 0.97 but one).
  struct Seam
  {
    int at = 0, length = 0;   // the fade (timeline samples)
    const char *kind = "";    // "into" / "step" / "back" / "beat" / "hand-back" / "span-in" / "span-beat" / "span-out"
    double alike = 0.0;       // of the two over the fade (10 ms or more)
    double voiced = 0.0;      // how periodic what is there is (1 a steady voice)
    double levelDb = -120.0;  // the quieter of the two
    double dipDb = 0.0;       // what is played half way against the quieter of the two, in the band that loses most
    bool joined = false;      // faded in each frequency (rule 31), not sample by sample
  };
  std::vector<Seam> seams;
  // Where what is left to the run is not the recording (the quiet after a
  // sound, the 30 ms after a fill): how far over it (+) or under it (-).
  struct Off
  {
    int at = 0, length = 0;
    double db = 0.0;
  };
  std::vector<Off> offs;
  // Spans whose fill was not what the recording is on the map where the
  // run was (rule 35), left to the run: where the fill was off, for how
  // long, in which band (0 to 4: from 150 Hz, 1, 2, 4, 8 kHz) and by how
  // much (+ over, - under).
  struct Unfilled
  {
    int at = 0, length = 0, band = 0;
    double db = 0.0;
  };
  std::vector<Unfilled> unfilled;
  std::vector<Filled> spans;
  std::vector<Onset> onsets;
};

/**
 * What refineRun made of each noise span, kept from one render to the next
 * (WarpedSource.h's RunCache): taken again while the span lies where it did
 * on both sides of the map. Made from the recording alone, so it is the
 * same.
 */
struct Memo
{
  struct Item
  {
    long long t0 = 0, t1 = 0, s0 = 0, s1 = 0; // the span on the timeline, in the recording
    int frame = 0;
    NoiseType type = NoiseType::Other;
    bool filled = false;
    bool equalPowerOut = false; // its end fades into the run in power (noise) or in level
    long long gapFrom = 0, gapTo = 0;
    long long te = 0; // where the fill ends: t1, or a hand-back past an onset after the span
    // That hand-back, the recording's sample there on the map, and how far
    // behind the recording the fill plays there (in step with the run).
    long long handBack = -1, handBackAt = 0, handBackLag = 0;
    int handBackBeats = -1; // the beats it dropped in the voice it plays on into (-1: not a beat at a time)
    std::string note;       // (for the log: how those beats were found)
    std::vector<long long> beatAt, beatBy; // those drops: where, and how far each
    long long tailLag = 0;                 // how far behind the recording the fill's end is
    bool tailKnown = false;                // (a breath's fill: its end is the recording at rate 1)
    bool ownLevel = false; // (rule 36) its gap made at the join's own level
    std::vector<float> target; // what takes the run's place, [t0 - 5 ms, te + 5 ms)
  };
  std::vector<Item> last, now;
  int reused = 0; // spans taken from `last` since the turn
  /** The spans of this render become the ones kept. */
  void turn()
  {
    last.swap(now);
    now.clear();
    reused = 0;
  }
  void clear()
  {
    last.clear();
    now.clear();
  }
};

/**
 * The type of a noise span of the recording, source samples [from, to)
 * (as point 1 above).
 */
NoiseType classify(const float *source, int sourceSamples, int from, int to, double sampleRate);

/**
 * Applies points 1 to 5 to `rendered`, timeline samples [first, last) of a
 * run whose stretched part is [coreFrom, coreTo). `inputAt(timeline sample)`
 * is the recording's sample the map plays there, `timelineAt(recording
 * sample)` its inverse. `noise` are the run's breath and sibilance spans.
 */
void refineRun(const float *source, int sourceSamples,
               const std::function<double(double)> &inputAt,
               const std::function<double(double)> &timelineAt, const std::vector<Span> &noise,
               float *rendered, int first, int last, int coreFrom, int coreTo,
               const Settings &settings, Report *report = nullptr, Memo *memo = nullptr);

/** Off for listening to the run as rendered (PITCHNET_STRETCH_FILL=0 in WarpRender). */
void setEnabled(bool enabled);
bool enabled();
/** The reference erase alone (point 5) off, to compare with (PITCHNET_REFERENCE_ERASE=0 in WarpRender). */
void setEraseEnabled(bool enabled);
/**
 * A candidate (2026-12-12, not yet heard by the user): past an onset in a
 * voice the copy drops back all at once only where the two waves are this
 * alike (0.85), else a period at a time or late. -1, the default: wherever
 * the levels allow (rule 27). PITCHNET_BACK_ALIKE in WarpRender.
 */
bool eraseEnabled();
/** Told what refineRun did, one line per span and onset (WarpRender's log). */
void setLog(std::function<void(const std::string &)> log);
} // namespace fill
} // namespace warp
