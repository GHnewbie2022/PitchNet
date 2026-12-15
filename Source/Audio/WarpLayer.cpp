#include "WarpLayer.h"

#include "BreathSibilanceDetector.h"
#include "ProjectGain.h"
#include "RecordingChange.h"
#include "BreathSibilanceAnalysis.h"
#include "Synthesis/SourceKinds.h"
#include "Synthesis/WarpedSource.h"
#include "SourceAudio.h"
#include "../Utils/AudioResampler.h"
#include "../Utils/Constants.h"
#include "../Utils/NoteGainCurve.h"
#include "../Utils/PitchCurveProcessor.h"

#include <cstdio>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>

namespace warp
{
void fitToProject(AudioData &audioData)
{
  // Before the mel exists (host-backed ARA state is hydrated later) the map
  // keeps the length it was saved with.
  const double frames = static_cast<double>(audioData.getNumFrames());
  if (frames > 0.0 && audioData.warpMap.length() != frames)
    audioData.warpMap.setLength(frames);
}

void syncNotes(Project &project)
{
  auto &audioData = project.getAudioData();
  fitToProject(audioData);
  const auto &map = audioData.warpMap;
  for (auto &note : project.getNotes())
  {
    const int start = static_cast<int>(
        std::lround(map.destinationAt(note.getSrcStartFrame())));
    int end = static_cast<int>(
        std::lround(map.destinationAt(note.getSrcEndFrame())));
    if (note.getSrcEndFrame() > note.getSrcStartFrame())
      end = std::max(end, start + 1);
    note.setStartFrame(start);
    note.setEndFrame(end);
    placeEdgeOffsets(map, note);
    note.clearTimingPreview();
  }
}

void placeEdgeOffsets(const WarpMap &map, Note &note)
{
  const auto past = [&map](int sourceFrame, float sourceOffset, int frame)
  {
    if (sourceOffset == 0.0f)
      return 0.0f;
    const double exact = static_cast<double>(sourceFrame) + sourceOffset;
    return static_cast<float>((map.isIdentity() ? exact : map.destinationAt(exact)) -
                              static_cast<double>(frame));
  };
  note.setStartOffset(past(note.getSrcStartFrame(), note.getSrcStartOffset(),
                           note.getStartFrame()));
  note.setEndOffset(past(note.getSrcEndFrame(), note.getSrcEndOffset(),
                         note.getEndFrame()));
}

void rememberCompositeMap(AudioData &audioData)
{
  if (audioData.compositeMapKnown)
    return;
  audioData.compositeMap = audioData.warpMap;
  audioData.compositeMapKnown = true;
}

bool compositeLagsMap(const AudioData &audioData)
{
  return audioData.compositeMapKnown &&
         !audioData.compositeMap.sameMappingAs(audioData.warpMap);
}

namespace
{
/** Timeline frames [first, last) where `now` reads another place of the
 *  recording than `previous` (both are straight between their points, so an
 *  interval whose ends read the same reads the same all through); {0, 0}
 *  where nowhere. */
std::pair<double, double> changedFrames(const WarpMap &previous, const WarpMap &now)
{
  std::vector<double> breaks;
  for (const auto &p : previous.points())
    breaks.push_back(p.destination);
  for (const auto &p : now.points())
    breaks.push_back(p.destination);
  std::sort(breaks.begin(), breaks.end());
  const auto same = [&](double d) { return std::abs(previous.sourceAt(d) - now.sourceAt(d)) < 1.0e-9; };
  double first = 0.0, last = 0.0;
  bool any = false;
  for (size_t i = 0; i + 1 < breaks.size(); ++i)
  {
    const double d0 = breaks[i], d1 = breaks[i + 1];
    if (!(d1 > d0) || (same(d0) && same(d1)))
      continue;
    first = any ? std::min(first, d0) : d0;
    last = any ? std::max(last, d1) : d1;
    any = true;
  }
  return {first, last};
}

/** Frames either side of where the map changed that the base pitch's
 *  smoothing reaches (NoteSplitter.cpp kBoundaryReach). */
constexpr int kBaseReachFrames = 12;
} // namespace

void apply(Project &project, const WarpMap &map)
{
  auto &audioData = project.getAudioData();
  rememberCompositeMap(audioData);
  const bool soundChanges = !audioData.warpMap.sameMappingAs(map);
  const WarpMap before = audioData.warpMap;
  audioData.warpMap = map;
  fitToProject(audioData);
  syncNotes(project);
  project.setModified(true);
  // Adding or removing an anchor that pins the recording where it already
  // plays changes nothing audible: nothing to lay out again.
  if (!soundChanges)
    return;
  // Only the notes where the map reads another place now, and those the
  // base's bend reaches from there: elsewhere every note sits where it did
  // on the same recorded frames against the same base, and its fit comes out
  // as it is. Refitting all of them took 25 ms on the message thread after
  // every drag (煙幕, 630 notes; the user asked to look at it, 2026-12-08,
  // "查").
  const auto changed = changedFrames(before, audioData.warpMap);
  PitchCurveProcessor::rebuildBaseFromNotes(project);
  // Stretched notes keep their curve per timeline frame: fit them to the
  // recording through the new map, or their contour slides. Edited notes
  // too: the contour their edits sit on is the recorded one.
  PitchCurveProcessor::refitUntouchedCurves(
      project, static_cast<int>(std::floor(changed.first)) - kBaseReachFrames,
      static_cast<int>(std::ceil(changed.second)) + kBaseReachFrames, true, true);
  audioData.warpLayoutPending = true;
}

const juce::AudioBuffer<float> &reference(const AudioData &audioData)
{
  if (audioData.warpedOriginal.getNumSamples() > 0)
    return audioData.warpedOriginal;
  if (audioData.originalWaveform.getNumSamples() > 0)
    return audioData.originalWaveform;
  return audioData.waveform;
}

namespace
{
/** The first sample at or after `from` (and before `to`) where a channel of
 *  `a` differs from `b`'s (as floats compare), or `to`. Blocks the same bit
 *  for bit are skipped whole (memcmp): an edit changes a few seconds of a
 *  track, and a sample-by-sample look at the rest took 10 ms after every
 *  drag (the user chose to do away with it, 2026-12-07, "做 A3 然後 A1"). */
int firstDifference(const juce::AudioBuffer<float> &a, const juce::AudioBuffer<float> &b,
                    int channels, int from, int to)
{
  constexpr int kBlock = 4096;
  for (int start = from; start < to; start += kBlock)
  {
    const int end = std::min(to, start + kBlock);
    bool same = true;
    for (int c = 0; c < channels && same; ++c)
      same = std::memcmp(a.getReadPointer(c, start), b.getReadPointer(c, start),
                         sizeof(float) * static_cast<size_t>(end - start)) == 0;
    if (same)
      continue;
    for (int i = start; i < end; ++i)
      for (int c = 0; c < channels; ++c)
        if (a.getSample(c, i) != b.getSample(c, i))
          return i;
  }
  return to;
}
} // namespace

bool convertAgainWhereChanged(AudioData &audioData, const juce::AudioBuffer<float> &convertedFrom)
{
  return convertAgainWhereChanged(audioData.warpedSourceAudio, convertedFrom,
                                  audioData.sourceSampleRate, audioData.warpedOriginal,
                                  audioData.originalWaveform.getNumSamples(),
                                  audioData.originalWaveform.getNumChannels());
}

bool convertAgainWhereChanged(const juce::AudioBuffer<float> &now,
                              const juce::AudioBuffer<float> &convertedFrom, int rate,
                              juce::AudioBuffer<float> &out, int outSamplesWanted,
                              int outChannelsWanted)
{
  if (convertedFrom.getNumChannels() != now.getNumChannels() || now.getNumChannels() <= 0 ||
      convertedFrom.getNumSamples() != now.getNumSamples() || now.getNumSamples() <= 0 ||
      out.getNumSamples() != outSamplesWanted || out.getNumChannels() != outChannelsWanted ||
      rate <= 0)
    return false;
  // Pieces start on whole periods of the two rates (48 -> 44.1 kHz: 160 in,
  // 147 out), so a piece's output lands on the same samples as the whole
  // conversion's.
  const long long common = std::gcd(static_cast<long long>(rate), static_cast<long long>(SAMPLE_RATE));
  const long long periodIn = rate / common, periodOut = SAMPLE_RATE / common;
  if (periodIn > rate)
    return false;
  const int samples = now.getNumSamples();
  // The converter's filter reaches well under this either side of a sample;
  // a piece is converted this much past what changed, and kept to half of it.
  const long long pad = ((8192 + periodIn - 1) / periodIn) * periodIn;

  std::vector<std::pair<int, int>> changed;
  for (int i = firstDifference(now, convertedFrom, now.getNumChannels(), 0, samples); i < samples;
       i = firstDifference(now, convertedFrom, now.getNumChannels(), i, samples))
  {
    int end = i + 1;
    // A run ends where nothing changes for twice the padding.
    for (int quietFor = 0; end < samples && quietFor < 2 * pad; ++end)
    {
      bool d = false;
      for (int c = 0; c < now.getNumChannels() && !d; ++c)
        d = now.getSample(c, end) != convertedFrom.getSample(c, end);
      quietFor = d ? 0 : quietFor + 1;
    }
    changed.push_back({i, end});
    i = end;
  }
  const int outSamples = out.getNumSamples();
  for (const auto &[a, b] : changed)
  {
    const long long from = std::max<long long>(0, ((a - pad) / periodIn) * periodIn);
    const long long to = std::min<long long>(samples, ((b + pad + periodIn - 1) / periodIn) * periodIn);
    juce::AudioBuffer<float> piece(now.getNumChannels(), static_cast<int>(to - from));
    for (int c = 0; c < now.getNumChannels(); ++c)
      piece.copyFrom(c, 0, now, c, static_cast<int>(from), static_cast<int>(to - from));
    const auto converted = recordingchange::analysisCopy(piece, rate);
    const long long outFrom = from * periodOut / periodIn;
    // Kept: from half the padding before what changed (the piece's own start
    // at the recording's start) to half after (its end at the end).
    const long long keepFrom =
        from == 0 ? 0 : ((a - pad / 2) * periodOut + periodIn - 1) / periodIn;
    const long long keepTo = to == samples ? outSamples : ((b + pad / 2) * periodOut) / periodIn;
    for (long long o = std::max<long long>(0, keepFrom); o < std::min<long long>(outSamples, keepTo); ++o)
    {
      const long long at = o - outFrom;
      if (at < 0 || at >= converted.getNumSamples())
        continue;
      for (int c = 0; c < out.getNumChannels(); ++c)
        out.setSample(c, static_cast<int>(o), converted.getSample(0, static_cast<int>(at)));
    }
  }
  return true;
}

namespace
{
// What rebuildReference builds, from what it reads, on buffers of the
// caller's (LayoutJob's, or the project's own).
struct ReferenceInputs
{
  const WarpMap &map;
  const std::vector<std::uint8_t> &kinds;
  bool fromRecording;
  const juce::AudioBuffer<float> &sourceAudio;
  int sourceRate;
  const std::shared_ptr<const juce::AudioBuffer<float>> &analysisSource;
  int analysisSourceRate;
  const juce::AudioBuffer<float> &original;
  int sampleRate;
  // What warpedOriginal (as passed in) was converted from, or empty.
  const juce::AudioBuffer<float> &convertedFrom;
  RunCaches *caches;
};

// warpedSource: the recording stretched at its own rate (empty without one).
// warpedOriginal: the reference; as passed in, the last one (converted
// again only where the stretch changed). converted: whether it is
// warpedSource converted.
void buildReference(const ReferenceInputs &in, juce::AudioBuffer<float> &warpedSource,
                    juce::AudioBuffer<float> &warpedOriginal, bool &converted,
                    const std::function<void(double)> &progress)
{
  converted = false;
  // Its share of `progress` for each stream stretched: the recording's own
  // channels, then the host's channel or the analysis copy's channels when
  // the reference is not converted from them.
  const bool atOwnRate =
      !in.map.isIdentity() && in.sourceAudio.getNumSamples() > 0 && in.sourceRate > 0;
  const int ownStreams = atOwnRate ? in.sourceAudio.getNumChannels() : 0;
  const bool hostStream = in.fromRecording && in.analysisSource != nullptr &&
                          in.analysisSourceRate > 0 &&
                          in.analysisSource->getNumChannels() > 0;
  const int streams = std::max(
      1, ownStreams + (in.fromRecording && atOwnRate ? 0
                       : hostStream                 ? 1
                                                    : in.original.getNumChannels()));
  int streamsDone = 0;
  const auto part = [&](int count) {
    const int from = streamsDone;
    streamsDone += count;
    return std::function<void(double)>([&progress, from, count, streams](double done) {
      if (progress)
        progress(std::min(1.0, (from + done * count) / streams));
    });
  };

  // The same layout at the recording's own rate, for playback (spec Q5 C).
  sourceaudio::stretchSource(in.sourceAudio, in.sourceRate, in.map, in.kinds, in.caches,
                             warpedSource, part(ownStreams));
  const auto &original = in.original;
  if (in.map.isIdentity() || original.getNumSamples() <= 0 || original.getNumChannels() <= 0)
  {
    warpedOriginal.setSize(0, 0);
    return;
  }

  // One stretch, not two (spec Q5 C). Where the recording is held at its
  // own rate, the reference is that stretch converted the way the analysis
  // copy was made from the recording. Stretched a second time from the
  // analysis copy, the reference carried the same audio at another phase:
  // signalsmith keeps its own, and two runs (44.1 and 48 kHz) drifted up to
  // 0.5 ms apart. Playback crossfades from the edited composite to the
  // recording at its own rate 20 ms outside each edit, and there the two
  // cancelled: a dip of 4 to 6 dB for 8 ms in a held voice next to an
  // edited note (煙幕 at 86.2 s stretched 1.33x, heard as a catch).
  if (in.fromRecording && warpedSource.getNumSamples() > 0 && in.sourceRate > 0)
  {
    if (convertAgainWhereChanged(warpedSource, in.convertedFrom, in.sourceRate, warpedOriginal,
                                 original.getNumSamples(), original.getNumChannels()))
    {
      converted = true;
      return;
    }
    auto again = recordingchange::analysisCopy(warpedSource, in.sourceRate);
    if (again.getNumSamples() == original.getNumSamples())
    {
      warpedOriginal.setSize(original.getNumChannels(), original.getNumSamples(), false, true,
                             false);
      for (int channel = 0; channel < original.getNumChannels(); ++channel)
        warpedOriginal.copyFrom(channel, 0, again, 0, 0, again.getNumSamples());
      converted = true;
      return;
    }
  }

  // The plug-in: the host owns the recording, and playback stretches the
  // host's audio at its own rate, channel by channel (the same call with the
  // same settings, sourceaudio::rebuildWarped). Channel 0 is what the
  // analysis copy was converted from, so the reference is that channel
  // stretched here the same way and converted the same way.
  if (hostStream && in.analysisSource->getNumSamples() > 0)
  {
    const auto &source = *in.analysisSource;
    const int rate = in.analysisSourceRate;
    WarpedSourceSettings atSourceRate;
    atSourceRate.sampleRate = rate;
    atSourceRate.hopSize = static_cast<double>(HOP_SIZE) * rate / SAMPLE_RATE;
    atSourceRate.kinds = &in.kinds;
    if (in.caches != nullptr)
      atSourceRate.cache = &in.caches->get("host 0");
    const auto share = part(1);
    atSourceRate.progress = &share;
    juce::AudioBuffer<float> stretched(1, source.getNumSamples());
    renderWarpedSource(source.getReadPointer(0), source.getNumSamples(), in.map,
                       stretched.getWritePointer(0), source.getNumSamples(), atSourceRate);
    // Converted again only where the stretch changed since the last time
    // (RunCaches::Conversion), as the standalone converts its own; the
    // first time, or in another shape, whole.
    juce::AudioBuffer<float> again;
    if (in.caches != nullptr)
    {
      auto &last = in.caches->conversion;
      std::lock_guard<std::mutex> guard(in.caches->conversionLock);
      bool partial = false;
      if (last.rate == rate && last.to.getNumSamples() == original.getNumSamples() &&
          last.to.getNumChannels() == 1)
      {
        again.makeCopyOf(last.to);
        partial = convertAgainWhereChanged(stretched, last.from, rate, again,
                                           original.getNumSamples(), 1);
      }
      if (partial)
        ++last.partial;
      else
        again = AudioResampler::resample(stretched, rate, SAMPLE_RATE);
      last.from = std::move(stretched);
      last.to.makeCopyOf(again);
      last.rate = rate;
    }
    else
      again = AudioResampler::resample(stretched, rate, SAMPLE_RATE);
    if (again.getNumSamples() == original.getNumSamples())
    {
      warpedOriginal.setSize(original.getNumChannels(), original.getNumSamples(), false, true,
                             false);
      for (int channel = 0; channel < original.getNumChannels(); ++channel)
        warpedOriginal.copyFrom(channel, 0, again, 0, 0, again.getNumSamples());
      return;
    }
  }

  // Without the recording at its own rate (an embedded project with no file
  // attached, a plug-in project at the host's rate or not yet given the
  // host's audio), or for a project saved before the one stretch
  // (AudioData::warpReferenceFromRecording): the analysis copy, stretched.
  WarpedSourceSettings settings;
  settings.sampleRate = in.sampleRate > 0 ? in.sampleRate : SAMPLE_RATE;
  settings.hopSize = HOP_SIZE;
  settings.kinds = &in.kinds;
  const int samples = original.getNumSamples();
  warpedOriginal.setSize(original.getNumChannels(), samples, false, true, false);
  const auto share = part(original.getNumChannels());
  for (int channel = 0; channel < original.getNumChannels(); ++channel)
  {
    settings.cache = in.caches != nullptr
                         ? &in.caches->get("analysis " + std::to_string(channel))
                         : nullptr;
    const std::function<void(double)> one = [&share, channel, &original](double done) {
      share((channel + done) / original.getNumChannels());
    };
    settings.progress = &one;
    renderWarpedSource(original.getReadPointer(channel), samples, in.map,
                       warpedOriginal.getWritePointer(channel), samples, settings);
  }
}

bool sameAudio(const juce::AudioBuffer<float> &a, const juce::AudioBuffer<float> &b)
{
  if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples())
    return false;
  for (int c = 0; c < a.getNumChannels(); ++c)
    if (std::memcmp(a.getReadPointer(c), b.getReadPointer(c),
                    sizeof(float) * static_cast<size_t>(a.getNumSamples())) != 0)
      return false;
  return true;
}
} // namespace

void rebuildReference(AudioData &audioData)
{
  fitToProject(audioData);
  // What each frame is stretched as (SourceKinds.h), the same for every
  // stretch below. The labels it reads are not saved with a project: made
  // here if no load path has yet, or a reference built before them would be
  // another stretch than the one built after.
  breathsibilance::ensure(audioData);
  audioData.stretchKinds = sourceKinds(audioData);
  // What warpedOriginal was converted from, to convert again only what the
  // stretch below changes.
  juce::AudioBuffer<float> convertedFrom;
  if (audioData.warpedOriginalConverted)
    convertedFrom.makeCopyOf(audioData.warpedSourceAudio);
  const ReferenceInputs in{audioData.warpMap,
                           audioData.stretchKinds,
                           audioData.warpReferenceFromRecording,
                           audioData.sourceAudio,
                           audioData.sourceSampleRate,
                           audioData.analysisSource,
                           audioData.analysisSourceRate,
                           audioData.originalWaveform,
                           audioData.sampleRate,
                           convertedFrom,
                           audioData.warpRunCaches.get()};
  bool converted = false;
  buildReference(in, audioData.warpedSourceAudio, audioData.warpedOriginal, converted, {});
  audioData.warpedOriginalConverted = converted;
}

std::vector<std::uint8_t> relayoutMask(const juce::AudioBuffer<float> &composite,
                                       const juce::AudioBuffer<float> &before,
                                       const juce::AudioBuffer<float> &after,
                                       const std::function<float(int)> &gainAt,
                                       const WarpMap &previous,
                                       const WarpMap &now, int dirtyStartFrame, int dirtyEndFrame,
                                       int hop)
{
  const int samples = composite.getNumSamples();
  std::vector<std::uint8_t> mask(static_cast<size_t>(std::max(0, samples)), 0);
  if (samples <= 0)
    return mask;
  const auto everything = [&]() {
    std::fill(mask.begin(), mask.end(), std::uint8_t{1});
    return mask;
  };
  if (before.getNumChannels() != after.getNumChannels() ||
      before.getNumSamples() != after.getNumSamples() || after.getNumChannels() <= 0 ||
      after.getNumSamples() < samples)
    return everything();
  const auto mark = [&](long long from, long long to) {
    from = std::clamp<long long>(from, 0, samples);
    to = std::clamp<long long>(to, 0, samples);
    for (long long i = from; i < to; ++i)
      mask[static_cast<size_t>(i)] = 1;
  };

  // 1. Where the reference changed (runs rendered again, hand-overs moved).
  for (int c = 0; c < after.getNumChannels(); ++c)
  {
    const float *x = before.getReadPointer(c);
    const float *y = after.getReadPointer(c);
    for (int i = 0; i < samples;)
    {
      // Skipped where the channel is the same bit for bit (firstDifference).
      constexpr int kBlock = 4096;
      const int end = std::min(samples, i + kBlock);
      if (std::memcmp(x + i, y + i, sizeof(float) * static_cast<size_t>(end - i)) != 0)
        for (int k = i; k < end; ++k)
          if (x[k] != y[k])
            mask[static_cast<size_t>(k)] = 1;
      i = end;
    }
  }

  // 2. Where the map reads another place of the recording: notes, pitch and
  // mel move there. Both maps are straight between their anchors, so an
  // interval whose ends read the same place reads the same all through.
  std::vector<double> breaks;
  for (const auto &p : previous.points())
    breaks.push_back(p.destination);
  for (const auto &p : now.points())
    breaks.push_back(p.destination);
  breaks.push_back(static_cast<double>(samples) / hop);
  std::sort(breaks.begin(), breaks.end());
  const auto same = [&](double d) { return std::abs(previous.sourceAt(d) - now.sourceAt(d)) < 1.0e-9; };
  for (size_t i = 0; i + 1 < breaks.size(); ++i)
  {
    const double d0 = breaks[i], d1 = breaks[i + 1];
    if (!(d1 > d0) || (same(d0) && same(d1)))
      continue;
    mark(static_cast<long long>(std::floor(d0 * hop)), static_cast<long long>(std::ceil(d1 * hop)));
  }

  // 3. What the edit that asked for the layout marked (a note deleted or
  // resized, an undo).
  if (dirtyStartFrame >= 0 && dirtyEndFrame > dirtyStartFrame)
    mark(static_cast<long long>(dirtyStartFrame) * hop, static_cast<long long>(dirtyEndFrame) * hop);

  // 4. Each changed stretch widened until the composite there is the
  // reference as it was (no render in it) for a run of kQuiet samples: the
  // reference laid in from there meets the composite kept with no seam.
  constexpr int kQuiet = 441; // 10 ms at 44.1 kHz
  const auto plain = [&](int i) {
    const float g = gainAt ? gainAt(i) : 1.0f;
    for (int c = 0; c < composite.getNumChannels(); ++c)
    {
      const float *from = before.getReadPointer(std::min(c, before.getNumChannels() - 1));
      if (std::abs(composite.getSample(c, i) - from[i] * g) > 1.0e-6f)
        return false;
    }
    return true;
  };
  std::vector<std::uint8_t> widened = mask;
  int widenedTo = 0; // the last stretch widened reaches here: no need to look again
  for (int i = 0; i < samples;)
  {
    if (mask[static_cast<size_t>(i)] == 0)
    {
      ++i;
      continue;
    }
    int end = i;
    while (end < samples && mask[static_cast<size_t>(end)] != 0)
      ++end;
    // Left: back to kQuiet plain samples in a row.
    int run = 0, left = i;
    while (left > widenedTo && run < kQuiet)
    {
      --left;
      run = plain(left) ? run + 1 : 0;
    }
    // Reached the stretch before: joined to it.
    left = run >= kQuiet ? left + kQuiet / 2 : widenedTo;
    // Right.
    run = 0;
    int right = end;
    while (right < samples && run < kQuiet)
    {
      run = plain(right) ? run + 1 : 0;
      ++right;
    }
    right = run >= kQuiet ? right - kQuiet / 2 : samples;
    for (int k = std::max(0, left); k < std::min(samples, right); ++k)
      widened[static_cast<size_t>(k)] = 1;
    widenedTo = std::max(widenedTo, right);
    i = std::max(end, right);
  }
  return widened;
}

std::unique_ptr<LayoutJob> prepareLayout(Project &project)
{
  auto &audioData = project.getAudioData();
  // Every edit is rendered again below, so the reference may be the one
  // stretch from here on, whatever the file was saved with.
  audioData.warpReferenceFromRecording = true;
  fitToProject(audioData);
  // The labels the kinds are read from (rebuildReference).
  breathsibilance::ensure(audioData);
  auto job = std::make_unique<LayoutJob>();
  job->map = audioData.warpMap;
  // What the composite was laid out from: where it stays the same it is
  // kept, renders and all (the user, 2026-12-07: "只重算變動區段").
  job->known = audioData.compositeMapKnown && audioData.waveform.getNumSamples() > 0;
  job->previous = audioData.compositeMap;
  job->kinds = sourceKinds(audioData);
  // (PITCHNET_KINDS_DUMP=<file>: the kinds, one byte a map frame - what a
  // test needs to stretch a cut of a recording as the song was.)
  if (const char *dump = std::getenv("PITCHNET_KINDS_DUMP"); dump != nullptr && *dump != 0)
    if (FILE *out = std::fopen(dump, "wb"))
    {
      std::fwrite(job->kinds.data(), 1, job->kinds.size(), out);
      std::fclose(out);
    }
  job->fromRecording = audioData.warpReferenceFromRecording;
  job->sourceAudio.makeCopyOf(audioData.sourceAudio);
  job->sourceRate = audioData.sourceSampleRate;
  job->analysisSource = audioData.analysisSource;
  job->analysisSourceRate = audioData.analysisSourceRate;
  job->original.makeCopyOf(audioData.originalWaveform);
  job->sampleRate = audioData.sampleRate;
  job->previousConverted = audioData.warpedOriginalConverted;
  if (job->previousConverted)
    job->previousWarpedSource.makeCopyOf(audioData.warpedSourceAudio);
  job->previousWarpedOriginal.makeCopyOf(audioData.warpedOriginal);
  job->compositeIn.makeCopyOf(audioData.waveform);
  job->gainRegions = projectgain::regions(project);
  job->dirty = project.getDirtyFrameRange();
  job->caches = audioData.warpRunCaches;
  return job;
}

void computeLayout(LayoutJob &job, const std::function<void(double)> &progress)
{
  job.warpedOriginal.makeCopyOf(job.previousWarpedOriginal);
  const ReferenceInputs in{job.map,
                           job.kinds,
                           job.fromRecording,
                           job.sourceAudio,
                           job.sourceRate,
                           job.analysisSource,
                           job.analysisSourceRate,
                           job.original,
                           job.sampleRate,
                           job.previousWarpedSource,
                           job.caches.get()};
  buildReference(in, job.warpedSource, job.warpedOriginal, job.converted, progress);

  // The reference as it was and as it is now (reference()).
  const auto &before = job.previousWarpedOriginal.getNumSamples() > 0 ? job.previousWarpedOriginal
                       : job.original.getNumSamples() > 0              ? job.original
                                                                       : job.compositeIn;
  const juce::AudioBuffer<float> *after = job.warpedOriginal.getNumSamples() > 0 ? &job.warpedOriginal
                                          : job.original.getNumSamples() > 0     ? &job.original
                                                                                 : nullptr;
  const int samples = job.compositeIn.getNumSamples();
  job.everything = true;
  job.redo.clear();
  job.compositeBuilt = false;
  if (samples <= 0 || after == nullptr || after->getNumChannels() <= 0)
    return;
  // Built only where read (the curve was built for the whole track after
  // every drag, 11 to 15 ms; the user chose to do away with it, 2026-12-07,
  // "做 A3 然後 A1").
  NoteGainCurve::Lazy gain(job.gainRegions, samples, HOP_SIZE);
  std::vector<std::uint8_t> redo(static_cast<size_t>(samples), 1);
  if (job.known)
    redo = relayoutMask(job.compositeIn, before, *after, [&gain](int i) { return gain.at(i); },
                        job.previous, job.map,
                        job.dirty.first, job.dirty.second, HOP_SIZE);
  job.everything = false;
  for (int i = 0; i < samples;)
  {
    if (redo[static_cast<size_t>(i)] == 0)
    {
      ++i;
      continue;
    }
    int end = i;
    while (end < samples && redo[static_cast<size_t>(end)] != 0)
      ++end;
    job.redo.push_back({i, end});
    i = end;
  }
  // Laid in again only over what is redone.
  job.composite.makeCopyOf(job.compositeIn);
  for (int channel = 0; channel < job.composite.getNumChannels(); ++channel)
  {
    const float *from = after->getReadPointer(std::min(channel, after->getNumChannels() - 1));
    float *to = job.composite.getWritePointer(channel);
    const int count = std::min(samples, after->getNumSamples());
    for (const auto &[a, b] : job.redo)
    {
      const auto g = a < std::min(b, count) ? gain.span(a, std::min(b, count) - a) : std::vector<float>();
      for (int i = a; i < std::min(b, count); ++i)
        to[i] = from[i] * g[static_cast<size_t>(i - a)];
      for (int i = std::max(a, count); i < b; ++i)
        to[i] = 0.0f;
    }
  }
  job.compositeBuilt = true;
}

bool commitLayout(Project &project, LayoutJob &job)
{
  auto &audioData = project.getAudioData();
  // The project still holds what the job was made from: otherwise its
  // result belongs to audio no longer there.
  const bool known = audioData.compositeMapKnown && audioData.waveform.getNumSamples() > 0;
  if (known != job.known || (known && !(audioData.compositeMap == job.previous)) ||
      !audioData.warpReferenceFromRecording || audioData.sourceSampleRate != job.sourceRate ||
      audioData.sampleRate != job.sampleRate || audioData.analysisSource != job.analysisSource ||
      audioData.analysisSourceRate != job.analysisSourceRate ||
      audioData.warpedOriginalConverted != job.previousConverted ||
      audioData.warpMap.length() != job.map.length() ||
      !sameAudio(audioData.waveform, job.compositeIn) ||
      !sameAudio(audioData.warpedOriginal, job.previousWarpedOriginal) ||
      (job.previousConverted && !sameAudio(audioData.warpedSourceAudio, job.previousWarpedSource)) ||
      !sameAudio(audioData.sourceAudio, job.sourceAudio) ||
      !sameAudio(audioData.originalWaveform, job.original) || sourceKinds(audioData) != job.kinds)
    return false;

  // Asked for again meanwhile: another map, or another edit marked (a note
  // deleted or resized). Read before the notes below are marked.
  const bool askedAgain =
      !(audioData.warpMap == job.map) || project.getDirtyFrameRange() != job.dirty;

  audioData.warpedSourceAudio = std::move(job.warpedSource);
  audioData.stretchKinds = job.kinds;
  audioData.warpedOriginal = std::move(job.warpedOriginal);
  audioData.warpedOriginalConverted = job.converted;
  if (job.compositeBuilt)
    audioData.waveform = std::move(job.composite);

  // Where the composite was laid out again it holds no rendered edit; every
  // note there whose pitch is edited has to be rendered again where it now
  // plays. Notes elsewhere keep their render. A note's place is where the
  // job's map puts it (where it is now, unless the map changed since).
  const bool sameMap = audioData.warpMap == job.map;
  const long long samples = audioData.waveform.getNumSamples();
  const auto touches = [&](const Note &note) {
    if (job.everything)
      return true;
    int start = note.getStartFrame(), end = note.getEndFrame();
    if (!sameMap)
    {
      start = static_cast<int>(std::lround(job.map.destinationAt(note.getSrcStartFrame())));
      end = static_cast<int>(std::lround(job.map.destinationAt(note.getSrcEndFrame())));
      if (note.getSrcEndFrame() > note.getSrcStartFrame())
        end = std::max(end, start + 1);
    }
    const long long from = std::max<long long>(0, static_cast<long long>(start) * HOP_SIZE);
    const long long to = std::min<long long>(samples, static_cast<long long>(end) * HOP_SIZE);
    for (const auto &[a, b] : job.redo)
      if (a < to && b > from)
        return true;
    return false;
  };
  for (auto &note : project.getNotes())
  {
    if (note.isRest() || !touches(note))
      continue;
    note.setRenderedEdit(false);
    if (std::abs(project.getFormantShift()) > 0.001f ||
        !note.isNeutralForOriginalWaveform())
    {
      note.markDirty();
      note.markSynthDirty();
    }
  }
  audioData.compositeMap = job.map;
  audioData.compositeMapKnown = true;
  audioData.warpLayoutPending = askedAgain;
  return true;
}

void layOut(Project &project)
{
  auto job = prepareLayout(project);
  computeLayout(*job);
  const bool committed = commitLayout(project, *job);
  jassert(committed); // nothing ran in between
  juce::ignoreUnused(committed);
}

int sourceFrameAt(const AudioData &audioData, int frame)
{
  if (audioData.warpMap.isIdentity())
    return frame;
  return static_cast<int>(std::floor(
      audioData.warpMap.sourceAt(static_cast<double>(frame) + 0.5)));
}

bool voicedAt(const AudioData &audioData, int frame)
{
  const int source = sourceFrameAt(audioData, frame);
  return source >= 0 && source < static_cast<int>(audioData.voicedMask.size()) &&
         audioData.voicedMask[static_cast<size_t>(source)];
}

std::uint8_t labelAt(const AudioData &audioData, int frame)
{
  return breathsibilance::labelAt(audioData.breathSibilance,
                                  sourceFrameAt(audioData, frame));
}
} // namespace warp
