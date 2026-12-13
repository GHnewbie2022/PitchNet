#pragma once

#include "../WarpMap.h"
#include "StretchFill.h"
#include "../../JuceHeader.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

/**
 * The recording laid out on the timeline by the warp map - the layer every
 * other kind of processing is blended onto (spec Q1):
 *
 *   not stretched  the recording itself, moved to where the map puts it
 *   stretched      by what the recording holds there (SourceKinds.h):
 *                    voice   signalsmith-stretch, window 35 ms, hop 9 ms
 *                    noise   breath and unvoiced sibilance: the recording's
 *                            own waveform spliced (BreathSplice.h); stretched
 *                            shorter than breathSpliceMostRatio allows, the noise
 *                            made again (NoiseStretch.h)
 *                    fry     its own waveform, overlapped (OverlapStretch.h)
 *
 * One stretch for everything - signalsmith's default, a 120 ms window - was
 * heard as a haze over the voice at every ratio and as phasiness at 1.33x:
 * a window that long smears each moment over 60 ms either way (the gaps
 * between words fill in, the ripple of a vibrato in the harmonics blurs).
 * At 35 ms the voice stays as clear as the recording, but a breath turns
 * phasey and fry, whose pulses come further apart than the window can tell,
 * turns into a buzz; each of the two has a stretch that does not. Chosen by
 * ear on 4 sung phrases and 2 spoken ones at 0.80x, 1.10x and 1.33x.
 *
 * A run is signalsmith throughout; inside its stretched segments the noise
 * and the fry are then laid over it, each across 20 ms. Noise meets noise
 * with no phase to match, and two unrelated noises add in power: every
 * crossfade is raised by how unlike its two sides are, up to 3 dB halfway.
 * Where the recording is quiet before a breath (its highs 20 dB under the
 * breath's), the breath's own waveform takes over up to a window and a
 * fade before its label, playing that quiet at rate 1 to meet the map where
 * the label starts: signalsmith smears what a breath starts with (the burst
 * of a "k") half a window ahead of itself, heard in the quiet before it.
 * A breath that an anchor cuts in two starts its own noise a window before
 * the anchor (or ends it a window after), where signalsmith's rendering is
 * still the recording; next to the anchor it is not. Fry meets the voice
 * next to it in phase where it
 * starts (its first window is placed against signalsmith's rendering) and,
 * where it ends, at the place within 40 ms past it where the two differ
 * least.
 *
 * Neighbouring stretched segments are processed as one continuous run whose
 * rate changes at the anchors, so an anchor between two stretched segments
 * is not a seam. A run is rendered in blocks cut at its silences (60 dB
 * under its loudest, at least 5 frames long; blocks at least 0.5 s): each
 * block starts signalsmith afresh, so an edit changes only the block it is
 * in, instead of everything up to the next silence its state happens to
 * settle in (the user, 2026-12-07, waited 6.34 s for one drag). Blocks meet
 * by a crossfade across the silence, raised by how unlike the two sides
 * are, as the crossfades above. Where a run goes longer than 5 s without a
 * silence it is cut at its quietest stretch as well (QuietStretch::loud),
 * and the two blocks meet there in a 10 ms fade where they differ least. A run hands over to the copied recording inside unstretched
 * audio next to it, where the stretch plays at rate 1, with a 10 ms
 * crossfade. Both sides carry the same audio there, but the stretch keeps its
 * own phase: it starts aligned with the recording and can end up to half a
 * period off it, so a fade inside a held vowel can cancel (a dip, heard as a
 * click). The fade goes where the two differ least - a quiet spot, or one
 * where they happen to line up - searched up to handOverSeconds from the run.
 *
 * The random seed is fixed: past a ratio of 2 signalsmith randomises phases,
 * and the same edit must always render the same audio.
 */
namespace warp
{
/**
 * The stretched blocks of the last render (a run cut at its silences, as
 * above), kept so the next render of the same recording renders again only
 * the blocks whose inputs changed (the user, 2026-12-07: "只重算變動區段").
 * A block is taken from here only when everything it is rendered from is
 * the same: the same place on the timeline, the same core, the map the same
 * anchor for anchor from kMapReachSeconds (0.25 s) before it to as far
 * after it, the same recording (a hash of every sample), the same kinds and
 * the same settings. Rendering is deterministic (a fixed seed), so a block
 * taken from here is, bit for bit, the block rendered again; the
 * hand-overs to the copied recording are found again every time. One cache
 * per stream rendered (a channel, a rate): renderWarpedSource keeps in it
 * the blocks of its last call only.
 */
/**
 * Where a run may be cut into blocks: source samples [from, to). A silence
 * of the recording, or - where it goes longer than kLongestBlockSeconds
 * without one - its quietest stretch of the same length (`loud`: two blocks
 * meet there by a short crossfade where they differ least, not across it).
 */
struct QuietStretch
{
  double from = 0.0, to = 0.0;
  bool loud = false;
  bool operator==(const QuietStretch &o) const
  {
    return from == o.from && to == o.to && loud == o.loud;
  }
};

struct RunCache
{
  struct Entry
  {
    int first = 0, last = 0, coreStart = 0, coreEnd = 0;
    std::vector<Anchor> anchors; // the map's points around the block
    bool mapEmpty = false;
    double length = 0.0;
    std::vector<float> rendered; // [first, last), before the joins and hand-overs
  };
  std::mutex lock;
  std::uint64_t source = 0;          // hash of the recording and its length
  std::vector<double> settings;      // the settings that shape a block
  std::vector<std::uint8_t> kinds;
  bool hasKinds = false;
  std::vector<Entry> entries;
  // The recording's quiet stretches (timeline samples) at `quietHop`, found
  // for the recording `source` hashes: kept, as they depend on nothing else.
  std::vector<QuietStretch> quiet;
  double quietHop = -1.0;
  // What the last render put over each stretched noise span (StretchFill.h),
  // taken again where a span did not move.
  fill::Memo fills;
  // The last call: blocks taken from here, and rendered.
  int reused = 0;
  int rendered = 0;
};

/** The run caches of one recording, by stream name. */
struct RunCaches
{
  RunCache &get(const std::string &name)
  {
    std::lock_guard<std::mutex> guard(lock);
    auto &cache = byName[name];
    if (cache == nullptr)
      cache = std::make_unique<RunCache>();
    return *cache;
  }

  /**
   * The plug-in's reference (WarpLayer.cpp): the host's channel stretched at
   * its own rate (`from`), and that converted to the analysis rate (`to`).
   * The next one is converted again only where its stretch differs from
   * `from` (convertAgainWhereChanged), as the standalone converts its own
   * (the user, 2026-12-08: "我希望跟獨立版一樣" - the plug-in converted the
   * whole song after every drag, 145 - 149 ms of 274 - 338). Taken under
   * `conversionLock`.
   */
  struct Conversion
  {
    juce::AudioBuffer<float> from, to;
    int rate = 0;
    int partial = 0; // conversions done again only where the stretch changed
  };
  std::mutex conversionLock;
  Conversion conversion;

private:
  std::mutex lock;
  std::map<std::string, std::unique_ptr<RunCache>> byName;
};

struct WarpedSourceSettings
{
  double sampleRate = 44100.0;
  // Samples per map frame. Fractional when the recording is rendered at its
  // own rate (spec Q5 C): 48 kHz is 512 * 48000 / 44100 = 557.3 samples.
  double hopSize = 512.0;
  // Unstretched audio a run always renders on each side; runs closer than
  // twice this are joined into one.
  double padSeconds = 0.06;
  // How far into unstretched audio a run may go to find its hand-over (at
  // most halfway to the next run).
  double handOverSeconds = 0.3;
  double fadeSeconds = 0.010;
  long seed = 20261115L;
  // What each frame of the recording is (SourceKind, one per map frame; a
  // frame sits on its centre, as the labels do in the blend mask). Null, or
  // past its end: voice.
  const std::vector<std::uint8_t> *kinds = nullptr;
  double kindFadeSeconds = 0.020;
  // How far past the end of fry its hand-over to the voice may go.
  double kindReachSeconds = 0.040;
  // Breath and unvoiced sibilance keep the recording's waveform, spliced
  // (BreathSplice.h), where their span is shortened by at most this (1.5:
  // down to 0.67x) or made longer, however far (rule 43, 2026-12-14: 1.5x
  // had been the limit that way too, for no reason but that nothing past it
  // had been listened to); shortened further, their noise is made again
  // (NoiseStretch.h). Below 1: always made again. Splices at 0.80x, 0.977x,
  // 1.10x and 1.20x were not heard (the user, 2026-12-08).
  double breathSpliceMostRatio = 1.5;
  // Rounds that bring the stretched voice's frames back to the stretch's own
  // magnitude (StretchConsistency.h); 0: signalsmith as it renders.
  int consistencyRounds = 32;
  // Blocks of the last render to take again where nothing they are rendered
  // from changed (RunCache); null: every block rendered.
  RunCache *cache = nullptr;
  // Told how much of what this call renders is done, 0 to 1, by length of
  // the blocks rendered (the cached ones are not counted) and, within a
  // block, its consistency rounds: 0 before the first (1 when every block
  // is cached), then each time it has moved on by a hundredth, and 1 at the
  // end. Called one at a time, from whichever thread rendered. Null: not
  // told.
  const std::function<void(double)> *progress = nullptr;
};

enum class SourceKind : std::uint8_t
{
  Voice = 0,
  Noise = 1,  // breath, unvoiced sibilance
  Pulses = 2, // vocal fry
};

struct StretchedRun
{
  int startSample = 0; // timeline samples [startSample, endSample)
  int endSample = 0;
};

/**
 * Renders timeline samples [0, outputSamples) of `source` (mono, at the
 * map's hop) laid out by `map`. Returns the stretched runs, padding
 * included, so a caller can tell which samples are not plain copies.
 */
std::vector<StretchedRun> renderWarpedSource(const float *source,
                                             int sourceSamples,
                                             const WarpMap &map,
                                             float *output, int outputSamples,
                                             const WarpedSourceSettings &settings = {});
} // namespace warp
