#include "IncrementalSynthesizer.h"
#include "SpliceAlignment.h"
#include "HandoverCheck.h"
#include "PlayedMel.h"
#include "BurstKeep.h"
#include "HandoverPartials.h"
#include "GapPitch.h"
#include "BreathSibilanceProtection.h"
#include "FormantShifter.h"
#include "../BreathSibilanceAnalysis.h"
#include "../NoteTiming.h"
#include "../ProjectGain.h"
#include "../WarpLayer.h"
#include "OriginalWaveformRestore.h"
#include "RubberBandShift.h"
#include "HarmonicFloor.h"
#include "HighBandRestore.h"
#include "PitchlessBands.h"
#include "HighsCrossover.h"
#include "RenderReach.h"
#include "ResetSpans.h"
#include "../../Utils/EditClock.h"
#include "ToneMatch.h"
#include "../../Utils/FryDetector.h"
#include "../../Utils/NoteGainCurve.h"
#include "../../Utils/PitchCurveProcessor.h"
#include "../../Utils/AppLogger.h"
#include "../../Utils/Constants.h"
#include "../../Utils/Localization.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>

namespace {
constexpr int kAdjacentFrameTolerance = 1;
// The vocoder's output lags its input by about 4.5 ms (measured on the
// envelope of whole renders; see the warp layer spec, Q6). It is advanced by
// this much before it is blended with the recording, so the two line up.
constexpr double kVocoderLatencySeconds = 0.0045;

struct EditedClusterSelection {
  std::vector<uint8_t> members;
  int startFrame = -1;
  int endFrame = -1;
};

struct CommitFrameRange {
  int start = 0;
  int end = 0;
};

std::vector<float> interpolateMelFrame(
    const std::vector<std::vector<float>> &mel, double sourceFrame) {
  if (mel.empty())
    return {};

  sourceFrame = std::clamp(sourceFrame, 0.0,
                           static_cast<double>(mel.size() - 1));
  const int left = static_cast<int>(std::floor(sourceFrame));
  const int right = std::min(left + 1, static_cast<int>(mel.size()) - 1);
  const float amount = static_cast<float>(sourceFrame - left);
  const size_t bins = std::min(mel[static_cast<size_t>(left)].size(),
                               mel[static_cast<size_t>(right)].size());
  std::vector<float> frame(bins, 0.0f);
  for (size_t bin = 0; bin < bins; ++bin)
    frame[bin] = mel[static_cast<size_t>(left)][bin] * (1.0f - amount) +
                 mel[static_cast<size_t>(right)][bin] * amount;
  return frame;
}

// Every timeline frame reads the mel where the warp map says its audio was
// recorded (WarpMap::sourceFrameAt): one continuous map for the whole track,
// so notes, gaps and breaths are stretched alike.
void applyWarpToMel(const Project &project, int rangeStart, int rangeEnd,
                    std::vector<std::vector<float>> &melRange) {
  const auto &audioData = project.getAudioData();
  if (audioData.warpMap.isIdentity())
    return;
  for (int frame = rangeStart; frame < rangeEnd; ++frame)
    melRange[static_cast<size_t>(frame - rangeStart)] = interpolateMelFrame(
        audioData.melSpectrogram, audioData.warpMap.sourceFrameAt(frame));
}

float interpolateF0(const std::vector<float> &f0, double frame) {
  if (f0.empty())
    return 0.0f;

  frame = std::clamp(frame, 0.0, static_cast<double>(f0.size() - 1));
  const int left = static_cast<int>(std::floor(frame));
  const int right = std::min(left + 1, static_cast<int>(f0.size()) - 1);
  const float leftValue = f0[static_cast<size_t>(left)];
  const float rightValue = f0[static_cast<size_t>(right)];

  // Never interpolate across an unvoiced gap: averaging a real pitch with a
  // zero would halve it and swing the ratio wildly for one frame.
  if (leftValue <= 0.0f)
    return rightValue;
  if (rightValue <= 0.0f)
    return leftValue;

  const float amount = static_cast<float>(frame - left);
  return leftValue * (1.0f - amount) + rightValue * amount;
}

// A note with no edit, or one kept whole as recorded for the vocal fry it
// holds or was told it holds (FryDetector.h): either plays the recording, and a pass that
// finds it dirty puts the recording back. Called per note on the message
// thread and on the synthesis thread: each keeps its own detection.
bool neutralForRender(const Note &note, const AudioData &audioData) {
  if (note.isNeutralForOriginalWaveform())
    return true;
  thread_local fry::Cache fryCache;
  return fry::playsRecording(note, fryCache.of(audioData));
}

// What a note going back to the recording takes back with it. A Rubber Band
// note hands over to the recording up to 93 ms into the unedited notes next
// to it, and its commit is carried over that (kR3HandoverSamples) and
// spliced there (kCommitSpliceSamples): the composite is R3 audio out to
// there. Putting the recording back over the note alone left that outside
// it - R3 audio against the recording at the note's edge, a click on every
// pass over it (少女レイ 3:56.3, raised 0.23 semitones, set to Rubber Band,
// then Restore: 127.6 ms before the note and 48.5 ms after it, as large as
// the voice, 2026-12-11). So the recording goes back that far either side
// too, over what plays the recording anyway: up to an edited note (its
// render stays), and no nearer an edited Rubber Band note than its own
// handover may reach.
std::pair<int, int> restoredReach(const Project &project, const Note &restored) {
  const auto &audioData = project.getAudioData();
  const int reach = (renderreach::kR3HandoverSamples + renderreach::kCommitSpliceSamples + HOP_SIZE) / HOP_SIZE + 1;
  int from = std::max(0, restored.getStartFrame() - reach);
  int to = restored.getEndFrame() + reach;
  for (const auto &other : project.getNotes()) {
    if (&other == &restored || other.isRest() || neutralForRender(other, audioData))
      continue;
    const int keep = other.getSynthEngine() == Note::SynthEngine::RubberBand ? reach : 0;
    if (other.getEndFrame() <= restored.getStartFrame())
      from = std::max(from, std::min(restored.getStartFrame(), other.getEndFrame() + keep));
    else if (other.getStartFrame() >= restored.getEndFrame())
      to = std::min(to, std::max(restored.getEndFrame(), other.getStartFrame() - keep));
  }
  return {from, to};
}

// The waveform a pass commits: the edited notes. Timing is not a note edit
// any more - the warp layer lays the whole composite out again (WarpLayer.h)
// - so a note's commit range is just where it plays now.
std::vector<CommitFrameRange>
collectCommitFrameRanges(const Project &project, bool hasDirtyNoteAnchors,
                         int f0DirtyStart, int f0DirtyEnd) {
  std::vector<CommitFrameRange> ranges;

  if (hasDirtyNoteAnchors) {
    for (const auto &note : project.getNotes()) {
      if (note.isRest() || !note.isDirty())
        continue;
      if (note.getEndFrame() <= note.getStartFrame())
        continue;
      // (A note that was a Rubber Band note until now takes the recording
      // back beside it as well: the same audio was left there.)
      if (neutralForRender(note, project.getAudioData()) || note.hasLeftRubberBand()) {
        const auto [from, to] = restoredReach(project, note);
        ranges.push_back({from, to});
      } else
        ranges.push_back({note.getStartFrame(), note.getEndFrame()});
    }
  }

  // F0-only tools have no dirty-note anchor, so their edited curve range is
  // the commit range.
  if (!hasDirtyNoteAnchors && f0DirtyStart >= 0 && f0DirtyEnd > f0DirtyStart)
    ranges.push_back({f0DirtyStart, f0DirtyEnd});

  std::sort(ranges.begin(), ranges.end(),
            [](const CommitFrameRange &a, const CommitFrameRange &b) {
              return a.start < b.start;
            });

  std::vector<CommitFrameRange> merged;
  for (const auto &range : ranges) {
    if (merged.empty() || range.start > merged.back().end) {
      merged.push_back(range);
    } else {
      merged.back().end = std::max(merged.back().end, range.end);
    }
  }
  return merged;
}

int findBestSpliceCenter(const float *existing,
                         const std::vector<float> &rendered,
                         int nominalCenter, int searchRadius,
                         int analysisHalfSamples) {
  const int sampleCount = static_cast<int>(rendered.size());
  if (existing == nullptr || sampleCount <= 0)
    return std::clamp(nominalCenter, 0, std::max(0, sampleCount - 1));

  const int firstCenter =
      std::max({1, analysisHalfSamples, nominalCenter - searchRadius});
  const int lastCenter = std::min(
      sampleCount - analysisHalfSamples - 1, nominalCenter + searchRadius);
  if (firstCenter > lastCenter)
    return std::clamp(nominalCenter, 0, sampleCount - 1);

  double bestScore = std::numeric_limits<double>::infinity();
  int bestCenter = std::clamp(nominalCenter, firstCenter, lastCenter);
  const double distanceScale = 1.0 / std::max(1, searchRadius);

  for (int center = firstCenter; center <= lastCenter; ++center) {
    double squaredError = 0.0;
    double signalEnergy = 1.0e-12;
    for (int offset = -analysisHalfSamples;
         offset <= analysisHalfSamples; ++offset) {
      const int sample = center + offset;
      const double weight =
          1.0 - static_cast<double>(std::abs(offset)) /
                    static_cast<double>(analysisHalfSamples + 1);
      const double oldSample = existing[sample];
      const double newSample = rendered[static_cast<size_t>(sample)];
      const double difference = oldSample - newSample;
      squaredError += weight * difference * difference;
      signalEnergy +=
          weight * (oldSample * oldSample + newSample * newSample);
    }

    const double oldValue = existing[center];
    const double newValue = rendered[static_cast<size_t>(center)];
    const double valueDifference = oldValue - newValue;
    const double valueEnergy =
        oldValue * oldValue + newValue * newValue + signalEnergy * 1.0e-3;

    const double oldSlope = existing[center] - existing[center - 1];
    const double newSlope = rendered[static_cast<size_t>(center)] -
                            rendered[static_cast<size_t>(center - 1)];
    const double slopeDifference = oldSlope - newSlope;
    const double slopeEnergy =
        oldSlope * oldSlope + newSlope * newSlope + signalEnergy * 1.0e-4;

    // Waveform agreement dominates. Matching the exact value and first
    // derivative at the splice center further suppresses residual clicks.
    const double score =
        squaredError / signalEnergy +
        0.25 * valueDifference * valueDifference / valueEnergy +
        0.10 * slopeDifference * slopeDifference / slopeEnergy +
        1.0e-6 * std::abs(center - nominalCenter) * distanceScale;
    if (score < bestScore) {
      bestScore = score;
      bestCenter = center;
    }
  }

  return bestCenter;
}

// Commit fades use their entire overlap as the comparison window. Keep the
// nominal boundary unless the improvement is substantial; timing patches keep
// their existing search policy in findBestSpliceCenter().
int findBestCommitSpliceCenter(const float *existing,
                              const std::vector<float> &rendered,
                              int nominalCenter, int searchRadius,
                              int fadeHalf) {
  const int sampleCount = static_cast<int>(rendered.size());
  // A truncated nominal fade cannot be compared fairly with a full candidate.
  if (existing == nullptr || fadeHalf <= 0 || searchRadius <= 0 ||
      nominalCenter < fadeHalf || nominalCenter > sampleCount - fadeHalf)
    return nominalCenter;

  auto scoreAt = [&](int center) {
    double error = 0.0;
    double energy = 0.0;
    for (int offset = -fadeHalf; offset < fadeHalf; ++offset) {
      const double t = static_cast<double>(offset + fadeHalf) / (2 * fadeHalf);
      const double blend = t * t * (3.0 - 2.0 * t);
      // Emphasize where both signals contribute, for either fade direction.
      const double weight = 4.0 * blend * (1.0 - blend);
      const double oldValue = existing[center + offset];
      const double newValue = rendered[static_cast<size_t>(center + offset)];
      const double difference = oldValue - newValue;
      error += weight * difference * difference;
      energy += weight * (oldValue * oldValue + newValue * newValue);
    }
    // Stabilize near-silent windows instead of chasing tiny numerical changes.
    return error / (energy + 2 * fadeHalf * 1.0e-10);
  };

  const double nominalScore = scoreAt(nominalCenter);
  double bestScore = nominalScore;
  int bestCenter = nominalCenter;
  const int radius = std::min(searchRadius, fadeHalf);
  // Visit nearest candidates first so equal scores prefer less displacement.
  for (int distance = 1; distance <= radius; ++distance) {
    for (int direction : {-1, 1}) {
      const int center = nominalCenter + direction * distance;
      if (center < fadeHalf || center > sampleCount - fadeHalf)
        continue;
      const double score = scoreAt(center);
      if (score < bestScore) {
        bestScore = score;
        bestCenter = center;
      }
    }
  }
  // Require both a 10% relative and 0.01 absolute normalized improvement.
  return nominalScore - bestScore > std::max(0.01, nominalScore * 0.10)
             ? bestCenter
             : nominalCenter;
}

EditedClusterSelection
selectConnectedEditedNotes(const Project &project, bool hasDirtyNoteAnchors,
                           int f0DirtyStart, int f0DirtyEnd) {
  const auto &notes = project.getNotes();
  EditedClusterSelection selection;
  selection.members.assign(notes.size(), uint8_t{0});

  const bool hasF0DirtyRange = f0DirtyStart >= 0 && f0DirtyEnd >= 0;
  auto isF0Anchor = [&](const Note &note) {
    return !hasDirtyNoteAnchors && hasF0DirtyRange &&
           note.getStartFrame() < f0DirtyEnd &&
           note.getEndFrame() > f0DirtyStart;
  };
  auto isSeed = [&](const Note &note) {
    if (note.isRest())
      return false;
    if (isF0Anchor(note))
      return true;
    return note.isDirty() && (std::abs(project.getFormantShift()) > 0.001f ||
                              !neutralForRender(note, project.getAudioData()));
  };
  auto isEditedClusterCandidate = [&](const Note &note) {
    if (note.isRest())
      return false;

    // A dirty neutral note is being reset. It must split the edited cluster
    // instead of pulling its neighbours into the new pass.
    if (std::abs(project.getFormantShift()) <= 0.001f &&
        note.isDirty() && neutralForRender(note, project.getAudioData()) &&
        !isF0Anchor(note))
      return false;

    return std::abs(project.getFormantShift()) > 0.001f ||
           isF0Anchor(note) || note.hasRenderedEdit() ||
           !neutralForRender(note, project.getAudioData());
  };
  auto areAdjacent = [&](size_t leftIndex, size_t rightIndex) {
    const auto &left = notes[leftIndex];
    const auto &right = notes[rightIndex];
    return right.getStartFrame() - left.getEndFrame() <=
           kAdjacentFrameTolerance;
  };

  std::vector<size_t> sortedIndices;
  sortedIndices.reserve(notes.size());
  for (size_t i = 0; i < notes.size(); ++i)
    if (!notes[i].isRest())
      sortedIndices.push_back(i);
  std::sort(sortedIndices.begin(), sortedIndices.end(),
            [&](size_t a, size_t b) {
              return notes[a].getStartFrame() < notes[b].getStartFrame();
            });

  // Every dirty/F0-edited note seeds a component. Walk transitively through
  // adjacent edited notes so the vocoder receives one continuous phrase as
  // render context. A separate commit mask later limits waveform replacement
  // to the notes that were actually edited.
  for (size_t seedPosition = 0; seedPosition < sortedIndices.size();
       ++seedPosition) {
    const size_t seedIndex = sortedIndices[seedPosition];
    if (!isSeed(notes[seedIndex]))
      continue;

    selection.members[seedIndex] = 1;

    size_t leftPosition = seedPosition;
    while (leftPosition > 0) {
      const size_t candidateIndex = sortedIndices[leftPosition - 1];
      const size_t currentIndex = sortedIndices[leftPosition];
      if (!isEditedClusterCandidate(notes[candidateIndex]) ||
          !areAdjacent(candidateIndex, currentIndex))
        break;
      selection.members[candidateIndex] = 1;
      --leftPosition;
    }

    size_t rightPosition = seedPosition;
    while (rightPosition + 1 < sortedIndices.size()) {
      const size_t currentIndex = sortedIndices[rightPosition];
      const size_t candidateIndex = sortedIndices[rightPosition + 1];
      if (!isEditedClusterCandidate(notes[candidateIndex]) ||
          !areAdjacent(currentIndex, candidateIndex))
        break;
      selection.members[candidateIndex] = 1;
      ++rightPosition;
    }
  }

  for (size_t i = 0; i < notes.size(); ++i) {
    if (selection.members[i] == 0)
      continue;
    const auto &note = notes[i];
    if (selection.startFrame < 0 ||
        note.getStartFrame() < selection.startFrame)
      selection.startFrame = note.getStartFrame();
    if (selection.endFrame < 0 || note.getEndFrame() > selection.endFrame)
      selection.endFrame = note.getEndFrame();
  }

  return selection;
}
} // namespace

IncrementalSynthesizer::IncrementalSynthesizer() = default;

IncrementalSynthesizer::~IncrementalSynthesizer() {
  alive->store(false);
  cancel();
}

bool IncrementalSynthesizer::rendersAfterLayout() const {
  if (project == nullptr)
    return false;
  for (const auto &note : project->getNotes())
    if (!note.isRest() && (note.isDirty() || note.hasRenderedEdit()))
      return true;
  return project->hasF0DirtyRange();
}

void IncrementalSynthesizer::tell(const Fraction &listener, RenderFraction fraction) {
  if (listener == nullptr || !*listener)
    return;
  auto *messages = juce::MessageManager::getInstanceWithoutCreating();
  if (messages != nullptr && messages->isThisTheMessageThread())
    (*listener)(fraction);
  else if (messages != nullptr)
    juce::MessageManager::callAsync([listener, fraction]() { (*listener)(fraction); });
}

void IncrementalSynthesizer::startLayout(ProgressCallback onProgress,
                                         CompleteCallback onComplete) {
  if (cancelFlag)
    cancelFlag->store(true);
  cancelFlag = std::make_shared<std::atomic<bool>>(false);
  const uint64_t currentJobId = ++jobId;
  isBusy = true;
  // What the layout reads, copied here; the stretching runs on a thread of
  // its own, so the editor goes on meanwhile (WarpLayer.h, LayoutJob).
  std::shared_ptr<warp::LayoutJob> job = warp::prepareLayout(*project);
  const double startMs = juce::Time::getMillisecondCounterHiRes();
  auto capturedCancelFlag = cancelFlag;
  auto *capturedProject = project;
  auto bar = wait;
  auto stillAlive = alive;
  using renderprogress::Step;
  const bool renders = rendersAfterLayout();
  if (renders)
    bar->begin(Step::Stretch, {Step::Layout, Step::Render, Step::Finish});
  else
    bar->begin(Step::Stretch, {Step::Layout});
  std::thread([this, job, currentJobId, capturedCancelFlag, capturedProject, bar, renders,
               stillAlive, startMs, onProgress, onComplete]() {
    const auto rest = [bar, renders]() {
      // The stretch is done (or there was none): the rest of the layout,
      // which tells nothing on its way.
      if (!bar->inStep(Step::Stretch))
        return;
      bar->end();
      if (renders)
        bar->begin(Step::Layout, {Step::Render, Step::Finish});
      else
        bar->begin(Step::Layout, {});
    };
    warp::computeLayout(*job, [bar, rest](double done) {
      if (done >= 1.0)
        rest();
      else
        bar->at(done);
    });
    rest();
    juce::MessageManager::callAsync([this, job, currentJobId, capturedCancelFlag,
                                     capturedProject, stillAlive, startMs, onProgress,
                                     onComplete, bar]() {
      if (!stillAlive->load() || currentJobId != jobId.load() || project != capturedProject)
        return;
      // Written back unless the project changed under it (an undo, the
      // recording replaced); then it is still to do, and the next pass
      // does it, its unchanged blocks taken from the cache.
      const bool committed = warp::commitLayout(*capturedProject, *job);
      if (committed)
        passLaidOut = true;
      bar->end();
      LOG(juce::String("synthesizeRegion: warp layout ") +
          (committed ? "rebuilt" : "discarded (the project changed meanwhile)") + " after " +
          juce::String((juce::Time::getMillisecondCounterHiRes() - startMs) / 1000.0, 2) + "s");
      isBusy = false;
      if (capturedCancelFlag->load()) {
        // A newer edit asked for its own render: it runs next.
        if (onComplete)
          onComplete(false);
        return;
      }
      runPass(onProgress, onComplete);
    });
  }).detach();
}

void IncrementalSynthesizer::cancel() {
  if (cancelFlag)
    cancelFlag->store(true);
}

// ---------------------------------------------------------------------------
// computeSynthesisRange: find voiced segments overlapping dirty range,
// expand to include complete segments + padding.
// ---------------------------------------------------------------------------
std::pair<int, int>
IncrementalSynthesizer::computeSynthesisRange(int dirtyStart, int dirtyEnd) {
  if (!project)
    return {dirtyStart, dirtyEnd};

  const auto &audioData = project->getAudioData();
  const int totalFrames = static_cast<int>(audioData.voicedMask.size());
  if (totalFrames == 0)
    return {dirtyStart, dirtyEnd};

  dirtyStart = std::max(0, dirtyStart);
  dirtyEnd = std::min(totalFrames, dirtyEnd);

  // Give the vocoder enough temporal context to stabilize local phase when
  // doing chunked re-synthesis.
  constexpr int kPadFrames = 24;
  // Bridge short UV gaps so adjacent notes around consonants are synthesized
  // together; this avoids junction phase resets between neighboring notes.
  constexpr int kGapBridgeFrames = 16;

  auto isVoiced = [&](int idx) -> bool {
    return idx >= 0 && idx < totalFrames && warp::voicedAt(audioData, idx);
  };

  // Expand backward to include neighboring voiced segments across short gaps.
  int start = dirtyStart;
  int backGap = 0;
  while (start > 0) {
    if (isVoiced(start - 1)) {
      --start;
      backGap = 0;
      continue;
    }
    if (backGap < kGapBridgeFrames) {
      --start;
      ++backGap;
      continue;
    }
    break;
  }
  start = std::max(0, start - kPadFrames);

  // Expand forward to include neighboring voiced segments across short gaps.
  int end = dirtyEnd;
  int fwdGap = 0;
  while (end < totalFrames) {
    if (isVoiced(end)) {
      ++end;
      fwdGap = 0;
      continue;
    }
    if (fwdGap < kGapBridgeFrames) {
      ++end;
      ++fwdGap;
      continue;
    }
    break;
  }
  end = std::min(totalFrames, end + kPadFrames);

  return {start, end};
}

// ---------------------------------------------------------------------------
// generateBlendMask: per-sample blend factor from voicedMask and the
// breath/sibilance labels.
// 1.0 = synthesized, 0.0 = original, smooth ramps at transitions.
// ---------------------------------------------------------------------------
std::vector<float>
IncrementalSynthesizer::generateBlendMask(int startFrame, int endFrame,
                                          int hopSize) {
  // Timeline frames read the analysis of the audio that plays there, through
  // the warp map (WarpLayer.h).
  const auto &audioData = project->getAudioData();
  const int totalFrames = static_cast<int>(audioData.voicedMask.size());
  const int numFrames = endFrame - startFrame;
  const int numSamples = numFrames * hopSize;
  auto isVoicedAt = [&](int frame) {
    return frame >= 0 && frame < totalFrames && warp::voicedAt(audioData, frame);
  };

  // Step 1: stability-first frame mask.
  // Default to synthesized audio in the whole region to avoid internal
  // orig/synth combing artifacts at note junctions.
  std::vector<float> frameMask(numFrames, 1.0f);

  // Keep original audio only for long unvoiced runs (e.g. clear breaths/silence),
  // not for short UV gaps between notes.
  constexpr int kKeepOriginalUnvoicedFrames = 24;
  if (numFrames > 0 && totalFrames > 0) {
    int i = 0;
    while (i < numFrames) {
      if (isVoicedAt(startFrame + i)) {
        ++i;
        continue;
      }

      const int runStart = i;
      while (i < numFrames) {
        if (isVoicedAt(startFrame + i))
          break;
        ++i;
      }
      const int runEnd = i;
      const int runLen = runEnd - runStart;
      if (runLen >= kKeepOriginalUnvoicedFrames) {
        for (int k = runStart; k < runEnd; ++k)
          frameMask[k] = 0.0f;
      }
    }
  }

  // Step 2: expand to per-sample (sample-and-hold)
  std::vector<float> mask(numSamples, 0.0f);
  for (int i = 0; i < numFrames; ++i) {
    int ss = i * hopSize;
    int se = std::min(ss + hopSize, numSamples);
    for (int s = ss; s < se; ++s)
      mask[s] = frameMask[i];
  }

  // Step 3: smooth transitions with linear ramp at frame boundaries
  constexpr int kMinRampSamples = 512;
  const int kRampSamples = std::max(kMinRampSamples, hopSize * 2);
  for (int i = 0; i < numFrames - 1; ++i) {
    if (frameMask[i] == frameMask[i + 1])
      continue;
    // Transition at frame boundary. The ramp lies inside the unvoiced run
    // (a kept run is always the unvoiced side): centred on the boundary, its
    // second half crossfaded the recording with the render over the voice's
    // onset (or its last moment), where the two meet at unrelated phases and
    // cancel - a 5-10 dB notch as a note starts after a rest. Here it hands
    // over before the voice starts, between breath and breath.
    const int boundary = (i + 1) * hopSize;
    const bool voiceStarts = frameMask[i] < frameMask[i + 1];
    int rampStart = voiceStarts ? std::max(0, boundary - kRampSamples) : boundary;
    int rampEnd =
        voiceStarts ? boundary : std::min(numSamples, boundary + kRampSamples);
    float fromVal = frameMask[i];
    float toVal = frameMask[i + 1];
    for (int s = rampStart; s < rampEnd; ++s) {
      float t = static_cast<float>(s - rampStart) /
                static_cast<float>(rampEnd - rampStart);
      mask[s] = fromVal + (toVal - fromVal) * t;
    }
  }

  // Step 4: detected breaths and sibilants keep the original recording at
  // any length (see BreathSibilanceProtection.h for why and how).
  if (audioData.warpMap.isIdentity()) {
    breathsibilance::protectNoiseInBlendMask(
        mask, audioData.breathSibilance, startFrame, numFrames, hopSize);
  } else {
    std::vector<std::uint8_t> timelineLabels(
        static_cast<size_t>(std::max(0, endFrame)), 0);
    for (int frame = std::max(0, startFrame); frame < endFrame; ++frame)
      timelineLabels[static_cast<size_t>(frame)] =
          warp::labelAt(audioData, frame);
    breathsibilance::protectNoiseInBlendMask(mask, timelineLabels, startFrame,
                                             numFrames, hopSize);
  }

  return mask;
}

// ---------------------------------------------------------------------------
// synthesizeRegion: Voiced-Only Blend approach.
// ---------------------------------------------------------------------------
std::vector<double>
IncrementalSynthesizer::buildSourceFrameMap(int startFrame, int endFrame) const {
  std::vector<double> sourceFrameMap;
  if (!project || endFrame <= startFrame)
    return sourceFrameMap;

  sourceFrameMap.resize(static_cast<size_t>(endFrame - startFrame));
  for (int frame = startFrame; frame < endFrame; ++frame)
    sourceFrameMap[static_cast<size_t>(frame - startFrame)] =
        static_cast<double>(frame);

  const auto &warpMap = project->getAudioData().warpMap;
  if (!warpMap.isIdentity())
    for (int frame = startFrame; frame < endFrame; ++frame)
      sourceFrameMap[static_cast<size_t>(frame - startFrame)] =
          warpMap.sourceFrameAt(frame);
  return sourceFrameMap;
}

std::vector<float> IncrementalSynthesizer::buildPitchRatioCurve(
    int startFrame, int endFrame, const std::vector<double> &sourceFrameMap,
    const std::vector<float> &targetF0) const {
  std::vector<float> ratio;
  if (!project || endFrame <= startFrame)
    return ratio;

  const auto &audioData = project->getAudioData();
  const auto &sourceF0 =
      audioData.denseF0.empty() ? audioData.f0 : audioData.denseF0;

  const int numFrames = endFrame - startFrame;
  ratio.assign(static_cast<size_t>(numFrames), 1.0f);
  if (sourceF0.empty())
    return ratio;

  for (int frame = 0; frame < numFrames; ++frame) {
    const size_t index = static_cast<size_t>(frame);
    if (index >= targetF0.size() || index >= sourceFrameMap.size())
      break;

    const float target = targetF0[index];
    const float source = interpolateF0(sourceF0, sourceFrameMap[index]);

    // An unvoiced frame has no meaningful pitch to move. Those frames come
    // from the original side of the blend anyway, so leaving the ratio at
    // unity keeps the transform out of their way.
    if (target > 0.0f && source > 0.0f)
      ratio[index] = target / source;
  }

  return ratio;
}

void IncrementalSynthesizer::synthesizeRegion(ProgressCallback onProgress,
                                              CompleteCallback onComplete) {
  passLaidOut = false;
  const Fraction listener =
      fractionListener ? std::make_shared<const std::function<void(RenderFraction)>>(fractionListener)
                       : nullptr;
  wait = std::make_shared<renderprogress::Wait>(
      [listener](RenderFraction f) { tell(listener, f); });
  runPass(std::move(onProgress), std::move(onComplete));
}

void IncrementalSynthesizer::runPass(ProgressCallback onProgress, CompleteCallback onComplete) {
  // PSOLA transforms the original waveform, so it needs neither the model nor
  // a loaded one, and it does not want the mel.
  const bool usePsola = synthesisEngine == SynthesisEngineType::Psola;

  if (!project || (!usePsola && !vocoder)) {
    if (onComplete)
      onComplete(false);
    return;
  }

  auto &audioData = project->getAudioData();
  if (audioData.melSpectrogram.empty() || audioData.f0.empty()) {
    if (onComplete)
      onComplete(false);
    return;
  }

  if (!usePsola && !vocoder->isLoaded()) {
    if (onComplete)
      onComplete(false);
    return;
  }

  if (usePsola && audioData.originalWaveform.getNumSamples() == 0 &&
      audioData.waveform.getNumSamples() == 0) {
    if (onComplete)
      onComplete(false);
    return;
  }

  // From where this track's recording is put back over an edited note
  // (HighsCrossover.h): found once from the recording, and kept with the
  // project.
  highscrossover::ensureFound(*project);

  // A warp edit lays the composite out again first (WarpLayer.h): the
  // recording moved and stretched, every gain applied, and every note whose
  // pitch is edited queued to be rendered where it now plays.
  if (audioData.warpLayoutPending) {
    startLayout(std::move(onProgress), std::move(onComplete));
    return;
  }
  const bool laidOut = passLaidOut;
  if (!audioData.warpMap.isIdentity() &&
             audioData.warpedOriginal.getNumSamples() == 0) {
    // A loaded project: its composite is laid out already, but the
    // reference it blends onto is derived and not saved.
    warp::rebuildReference(audioData);
  }

  if (!project->hasDirtyNotes() && !project->hasF0DirtyRange()) {
    if (laidOut)
    {
      wait->finish();
      LOG("synthesizeRegion: bar " + juce::String(wait->timeline()));
    }
    if (onComplete)
      onComplete(laidOut);
    return;
  }

  // An edited neighbour is rendered again with any note that changed next
  // to it. The base pitch is smoothed across note boundaries, so a change on
  // one note bends the first and last frames of the notes beside it; an
  // untouched neighbour is refitted to keep singing the recording, but an
  // edited one keeps its curve and its earlier render, which then plays the
  // old bend under the new line (two drags in a fast turn left the note
  // between them 2 semitones off at its start: a catch). And a note put back
  // to the recording next to an edited one sung legato would meet that
  // note's earlier render, which nothing can line up with the recording.
  // Rendered again in the same pass, the neighbour follows the new line and
  // its handovers are lined up (the commit's splices and reset-edge anchors).
  {
    constexpr int kBoundaryReach = 12; // frames the base smoothing reaches past a boundary
    auto &notes = project->getNotes();
    std::vector<Note *> neighbours;
    journalNeighbours.clear();
    for (const auto &changed : notes) {
      if (changed.isRest() || !changed.isDirty())
        continue;
      for (auto &other : notes) {
        if (other.isRest() || other.isDirty() || &other == &changed)
          continue;
        // Next to it first: whether a note plays the recording reads its
        // whole curve, and asked of every note of the song for every changed
        // one it held the message thread 94 ms after a stretch (630 notes,
        // 10 changed; 2026-12-07, the bar standing still at 70%).
        if (other.getStartFrame() >= changed.getEndFrame() + kBoundaryReach ||
            other.getEndFrame() <= changed.getStartFrame() - kBoundaryReach)
          continue;
        if (neutralForRender(other, project->getAudioData()) && !other.hasRenderedEdit())
          continue; // plays the recording (refitted to it)
        neighbours.push_back(&other);
      }
    }
    for (auto *note : neighbours) {
      note->markDirty();
      note->markSynthDirty();
      journalNeighbours.push_back(note->getStartFrame());
    }
  }

  auto [dirtyStart, dirtyEnd] = project->getDirtyFrameRange();
  const int rawDirtyStart = dirtyStart;
  const int rawDirtyEnd = dirtyEnd;
  if (dirtyStart < 0 || dirtyEnd < 0) {
    if (onComplete)
      onComplete(false);
    return;
  }
  const bool hasDirtyNoteAnchors = project->hasDirtyNotes();
  const auto [f0DirtyStart, f0DirtyEnd] = project->getF0DirtyRange();
  auto commitFrameRanges = collectCommitFrameRanges(
      *project, hasDirtyNoteAnchors, f0DirtyStart, f0DirtyEnd);
  if (commitFrameRanges.empty()) {
    if (onComplete)
      onComplete(false);
    return;
  }
  auto editedClusters = selectConnectedEditedNotes(
      *project, hasDirtyNoteAnchors, f0DirtyStart, f0DirtyEnd);
  if (editedClusters.startFrame >= 0)
    dirtyStart = std::min(dirtyStart, editedClusters.startFrame);
  if (editedClusters.endFrame >= 0)
    dirtyEnd = std::max(dirtyEnd, editedClusters.endFrame);

  // Compute synthesis range after expanding to complete connected edited-note
  // clusters, then add voiced-segment context and padding.
  auto [startFrame, endFrame] = computeSynthesisRange(dirtyStart, dirtyEnd);
  // Past the last frame written the render is only read, never written, and
  // only so far (RenderReach.h): it ends there, not at the end of the voiced
  // segment and the edited notes joined to it (a drag that wrote 349 frames
  // rendered 1234, 2026-12-07).
  {
    int lastCommitEnd = 0;
    for (const auto &range : commitFrameRanges)
      lastCommitEnd = std::max(lastCommitEnd, range.end);
    const int hop = (vocoder != nullptr && vocoder->isLoaded()) ? vocoder->getHopSize() : HOP_SIZE;
    endFrame = renderreach::renderEnd(endFrame, lastCommitEnd, hop, audioData.sampleRate);
  }
  for (const auto &range : commitFrameRanges)
    startFrame = std::min(startFrame, range.start);
  startFrame = std::max(0, startFrame);
  endFrame =
      std::min(static_cast<int>(audioData.melSpectrogram.size()), endFrame);

  if (startFrame >= endFrame) {
    if (onComplete)
      onComplete(false);
    return;
  }
  // From here to the audio coming back: the bar moves on by how long this
  // many frames took last time (the model is one call, and says nothing).
  auto bar = wait;
  bar->begin(renderprogress::Step::Render, {renderprogress::Step::Finish}, endFrame - startFrame);

  // Breath/sibilance labels are not saved with a project. Every load path
  // rebuilds them; this catches any path that did not, before the blend
  // mask reads them.
  breathsibilance::ensure(audioData);

  // Generate blend mask before async call (voicedMask is stable here).
  // Both engines share the analysis frame grid; the phase vocoder just may
  // not have a model to ask for it.
  const int hopSize = (vocoder != nullptr && vocoder->isLoaded())
                          ? vocoder->getHopSize()
                          : HOP_SIZE;
  // Kept deliberately, not leftover debugging. Four lines and roughly 250
  // bytes per pass, against a log already dominated by model loading and
  // detection - cheap enough to leave on, and it turns "editing one note
  // rewrote the region" from a discussion into a question a user's debug log
  // answers directly. That is how the commit-range bug in 717ad6f was found.
  //
  // One line per synthesis pass. Two ranges matter and they are easy to
  // confuse: `commit` is what actually replaces waveform, `render` is only
  // the context handed to the engine and is expected to be far wider. If a
  // single note edit ever shows a commit spanning more than that note, the
  // discriminator is `noteAnchors` - `no` means the F0 branch of
  // collectCommitFrameRanges fired and committed the whole edited curve
  // range instead of one note.
  {
    const double framesToSeconds =
        static_cast<double>(hopSize) /
        static_cast<double>(std::max(1, audioData.sampleRate));

    int dirtyNoteCount = 0;
    for (const auto &note : project->getNotes())
      if (!note.isRest() && note.isDirty())
        ++dirtyNoteCount;

    juce::String commitText;
    int committedFrames = 0;
    for (const auto &range : commitFrameRanges) {
      commitText << "[" << range.start << "," << range.end << ") ";
      committedFrames += range.end - range.start;
    }
    if (commitText.isEmpty())
      commitText = "(none)";

    LOG(juce::String("synthesizeRegion: engine=") +
        (usePsola ? "PSOLA" : "Vocoder") +
        "  noteAnchors=" + (hasDirtyNoteAnchors ? "yes" : "NO") +
        "  dirtyNotes=" + juce::String(dirtyNoteCount) +
        "  f0Dirty=[" + juce::String(f0DirtyStart) + "," +
        juce::String(f0DirtyEnd) + ")");
    LOG(juce::String("  dirty=[") + juce::String(rawDirtyStart) + "," +
        juce::String(rawDirtyEnd) + ")  cluster=[" +
        juce::String(editedClusters.startFrame) + "," +
        juce::String(editedClusters.endFrame) + ")  render=[" +
        juce::String(startFrame) + "," + juce::String(endFrame) + ") " +
        juce::String(static_cast<double>(endFrame - startFrame) *
                         framesToSeconds,
                     2) + "s");
    LOG(juce::String("  commit=") + commitText + " " +
        juce::String(static_cast<double>(committedFrames) * framesToSeconds,
                     2) + "s");

#if PITCHNET_SYNTH_NOTE_DIAGNOSTICS
    // The exact inputs to collectCommitFrameRanges' branch, per dirty note.
    // pendingTiming=YES on an edit that moved nothing is the false positive
    // that promotes the commit from one note to the whole F0 dirty range.
    const auto &allNotes = project->getNotes();
    for (size_t i = 0; i < allNotes.size(); ++i) {
      const auto &note = allNotes[i];
      if (note.isRest() || !note.isDirty())
        continue;
      LOG(juce::String("  dirtyNote[") + juce::String(static_cast<int>(i)) +
          "] cur=[" + juce::String(note.getStartFrame()) + "," +
          juce::String(note.getEndFrame()) + ")  src=[" +
          juce::String(note.getSrcStartFrame()) + "," +
          juce::String(note.getSrcEndFrame()) + ")  rendered=[" +
          juce::String(note.getRenderedStartFrame()) + "," +
          juce::String(note.getRenderedEndFrame()) + ")" +
          "  hasRenderedEdit=" + (note.hasRenderedEdit() ? "yes" : "no") +
          "  neutral=" +
          (neutralForRender(note, project->getAudioData()) ? "yes" : "no"));
    }
#endif
  }

  std::vector<float> blendMask = generateBlendMask(startFrame, endFrame, hopSize);

  // Early exit: if blend mask is all-zero, nothing to synthesize
  bool hasVoiced = std::any_of(blendMask.begin(), blendMask.end(),
                               [](float v) { return v > 0.0f; });
  if (!hasVoiced) {
    project->clearAllDirty();
    if (onComplete)
      onComplete(true);
    return;
  }

  // Copy original waveform segment for blending
  // The recording as laid out by the warp map: moved where it is not
  // stretched, signalsmith where it is (WarpLayer.h).
  const auto &origWaveform = warp::reference(audioData);
  int startSample = startFrame * hopSize;
  int numSynthSamples = (endFrame - startFrame) * hopSize;
  int totalOrigSamples = origWaveform.getNumSamples();

  std::vector<float> originalSegment(numSynthSamples, 0.0f);
  {
    const float *origPtr = origWaveform.getReadPointer(0);
    int copyLen = std::min(numSynthSamples,
                           std::max(0, totalOrigSamples - startSample));
    if (copyLen > 0 && startSample >= 0)
      std::copy(origPtr + startSample, origPtr + startSample + copyLen,
                originalSegment.begin());
  }

  std::vector<float> adjustedF0Range =
      project->getAdjustedF0ForRange(startFrame, endFrame);

  if (adjustedF0Range.empty()) {
    if (onComplete)
      onComplete(false);
    return;
  }

  // Snapshot controls before dispatch: workers must not read live note edits.
  std::vector<float> formantShifts(endFrame - startFrame, project->getFormantShift());
  for (const auto& note : project->getNotes()) {
    if (note.isRest()) continue;
    for (int frame = std::max(startFrame, note.getStartFrame());
         frame < std::min(endFrame, note.getEndFrame()); ++frame)
      formantShifts[frame - startFrame] += note.getFormantShift();
  }
  // Between the notes the curve goes on as the recording does (GapPitch.h).
  if (std::getenv("PITCHNET_GAP_PITCH_FLAT") == nullptr) {
    const auto &recorded = audioData.denseF0.empty() ? audioData.f0 : audioData.denseF0;
    const auto sourceFrames = buildSourceFrameMap(startFrame, endFrame);
    std::vector<float> recordedHz(adjustedF0Range.size(), 0.0f);
    if (!recorded.empty())
      for (size_t f = 0; f < recordedHz.size() && f < sourceFrames.size(); ++f)
        recordedHz[f] = interpolateF0(recorded, sourceFrames[f]);
    std::vector<char> inNote(adjustedF0Range.size(), 0);
    for (const auto &note : project->getNotes()) {
      if (note.isRest()) continue;
      for (int frame = std::max(startFrame, note.getStartFrame());
           frame < std::min(endFrame, note.getEndFrame()); ++frame)
        inNote[static_cast<size_t>(frame - startFrame)] = 1;
    }
    const auto flat = adjustedF0Range;
    adjustedF0Range = gappitch::through(adjustedF0Range, recordedHz, inNote);
    if (std::getenv("PITCHNET_GAP_PITCH_LOG") != nullptr)
      for (size_t f = 0; f < flat.size(); ++f)
        if (!inNote[f] && ((f > 0 && inNote[f - 1]) || (f > 1 && inNote[f - 2]) || (f > 2 && inNote[f - 3]) || (f > 3 && inNote[f - 4]) ||
                           (f + 1 < flat.size() && inNote[f + 1]) || std::abs(flat[f] - adjustedF0Range[f]) > 0.01f))
          std::fprintf(stderr, "GAPPITCH %.4f s frame %d: named %.1f Hz, recording %.1f Hz, now %.1f Hz; in note before %.1f Hz\n",
                       (startFrame + static_cast<int>(f)) * 512.0 / 44100.0, startFrame + static_cast<int>(f), flat[f], recordedHz[f],
                       adjustedF0Range[f], f > 0 ? flat[f - 1] : 0.0f);
  }
  const auto formantF0 = adjustedF0Range;
  const int formantSampleRate = audioData.sampleRate;
  const bool hasGlobalFormant = std::abs(project->getFormantShift()) > 0.001f;
  // Tone matching (ToneMatch.h): the recording's pitch per frame of this
  // range, where the warp reads it, for the recording's harmonic envelope.
  std::vector<float> toneRecordedHz(static_cast<size_t>(endFrame - startFrame), 0.0f);
  {
    const auto &recorded = audioData.denseF0.empty() ? audioData.f0 : audioData.denseF0;
    const auto sourceFrames = buildSourceFrameMap(startFrame, endFrame);
    if (!recorded.empty())
      for (size_t f = 0; f < toneRecordedHz.size() && f < sourceFrames.size(); ++f)
        toneRecordedHz[f] = interpolateF0(recorded, sourceFrames[f]);
  }

  // Mel is the neural vocoder's input and is not cheap to copy, so the PSOLA
  // path skips building it entirely.
  std::vector<std::vector<float>> melRange;
  if (!usePsola) {
    melRange.assign(audioData.melSpectrogram.begin() + startFrame,
                    audioData.melSpectrogram.begin() + endFrame);
    // Where the recording is warped the vocoder is given the mel of what
    // the warp layer plays there (PlayedMel.h); the recording's mel read
    // through the map stays only where the layer's audio does not reach.
    applyWarpToMel(*project, startFrame, endFrame, melRange);
    if (!audioData.warpMap.isIdentity() &&
        std::getenv("PITCHNET_MEL_THROUGH_MAP") == nullptr) {
      MelSpectrogram melComputer(audioData.sampleRate, N_FFT, HOP_SIZE, NUM_MELS, FMIN, FMAX);
      playedmel::read(melComputer, origWaveform.getReadPointer(0), totalOrigSamples,
                      startFrame, endFrame, hopSize, N_FFT, melRange);
    }

    if (melRange.empty()) {
      if (onComplete)
        onComplete(false);
      return;
    }
  }

  // Spec Q12: notes set to "vocoder + recorded highs". Their render keeps
  // the vocoder below 10 kHz and takes the recording above it
  // (HighBandRestore.h). Notes with a formant edit too: the recording's
  // highs stay where they were recorded, and that was preferred to the
  // vocoder's and to R3's in all 6 listening tests (formant +2 and -2
  // semitones, unstretched, 0.90x and 1.33x). A formant shift on the whole
  // project renders every note, the ones with no edit of their own included.
  // A note on Auto is one of these (fry::resolved()); the fry it holds at
  // the end of a phrase or as a word starts stays the recording
  // (fryKeptFrames below).
  std::vector<std::pair<int, int>> recordedHighsFrames;
  const double highsCrossoverHz = project->highsCrossoverHz();
  if (!usePsola)
    for (const auto &note : project->getNotes())
      if (!note.isRest() && note.isDirty() &&
          (std::abs(project->getFormantShift()) > 0.001f ||
           !neutralForRender(note, project->getAudioData())) &&
          fry::resolved(note) == Note::SynthEngine::VocoderRecordedHighs &&
          note.getEndFrame() > startFrame && note.getStartFrame() < endFrame)
        recordedHighsFrames.emplace_back(note.getStartFrame(), note.getEndFrame());
  // The notes whose render keeps its own highs (R3, the vocoder alone),
  // edited or rendered for the whole project's formant: the recording's
  // highs fade out at their edges. Everywhere else the render is written
  // over the recording takes the recording's highs - an unedited note or a
  // gap beside an edited one is the recording already, and fading there left
  // the vocoder's highs at half for 5 ms inside every such edge (-20 dB
  // against the recording above 10.2 kHz, 煙幕 v17 copy, 2026-12-07).
  std::vector<std::pair<int, int>> ownHighsFrames;
  if (!usePsola)
    for (const auto &note : project->getNotes())
      if (!note.isRest() &&
          (std::abs(project->getFormantShift()) > 0.001f ||
           !neutralForRender(note, project->getAudioData())) &&
          fry::resolved(note) != Note::SynthEngine::VocoderRecordedHighs &&
          note.getEndFrame() > startFrame && note.getStartFrame() < endFrame)
        ownHighsFrames.emplace_back(note.getStartFrame(), note.getEndFrame());

  // Vocal fry at the end of a phrase, and as a word starts, stays the
  // recording in notes left on Auto (FryDetector.h): no engine tried kept
  // its pulses. So do the notes told to keep fry the detector misses
  // (whole), and the stretches the user marks by hand. Timeline frames of
  // this range that play it; they hand over
  // as a restored note does (lined up with the render next to them, then
  // crossfaded where the two agree best). Kept through the blend mask with
  // a 6 ms fade, the voice crossfaded with itself out of phase, which was
  // heard as less smooth.
  std::vector<std::pair<int, int>> fryKeptFrames;
  fry::Ranges onsetHeld; // the onsets kept, for what the vocoder sings under them
  {
    auto keptNow = fry::keptAsRecorded(project->getNotes(), audioData.rawF0,
                                       fry::find(audioData));
    const auto &fryKept = keptNow.all;
    onsetHeld = std::move(keptNow.heads);
    if (!fryKept.empty())
      for (int frame = std::max(0, startFrame); frame < endFrame; ++frame) {
        const int source = warp::sourceFrameAt(audioData, frame);
        bool kept = false;
        for (const auto &[from, to] : fryKept)
          kept = kept || (source >= from && source < to);
        if (!kept)
          continue;
        if (!fryKeptFrames.empty() && fryKeptFrames.back().second == frame)
          fryKeptFrames.back().second = frame + 1;
        else
          fryKeptFrames.emplace_back(frame, frame + 1);
      }
  }

  // What an edited vowel leaves under the sibilant after it
  // (BreathSibilanceProtection.h): where the vowel a run follows is rendered
  // with an edit, the run loses the harmonics of the pitch that vowel was
  // recorded ending on - all of the run, in whichever note its frames lie:
  // the consonant mostly belongs to the next note, edited or not, and the
  // tail under it is the edited vowel's (煙幕 01:21.15: one frame of the run
  // in the edited note, ten in the unedited one after it, and only the first
  // was taken). What this pass does not write of the run is taken from the
  // composite as it stands, and when the vowel is put back the recording is
  // put back as far. Not vocal fry
  // kept as recorded, which is the recording on purpose, all of it.
  std::vector<breathsibilance::VoiceTailSpan> voiceTailSpans;
  std::vector<std::pair<int, int>> voiceTailRestores;
  {
    const auto noteAt = [&](int frame) -> const Note * {
      for (const auto &note : project->getNotes())
        if (!note.isRest() && frame >= note.getStartFrame() && frame < note.getEndFrame())
          return &note;
      return nullptr;
    };
    const auto edited = [&](const Note &note) {
      return std::abs(project->getFormantShift()) > 0.001f ||
             !neutralForRender(note, audioData);
    };
    const auto keptAsFry = [&](int frame) {
      return std::any_of(fryKeptFrames.begin(), fryKeptFrames.end(),
                         [frame](const auto &kept) {
                           return frame >= kept.first && frame < kept.second;
                         });
    };
    const auto tails = breathsibilance::voiceTailsUnderSibilants(
        [&](int frame) {
          return frame >= 0 ? warp::labelAt(audioData, frame)
                            : static_cast<std::uint8_t>(breathsibilance::None);
        },
        [&](int frame) { return frame >= 0 && warp::voicedAt(audioData, frame); },
        [&](int frame) {
          const int source = frame >= 0 ? warp::sourceFrameAt(audioData, frame) : -1;
          return source >= 0 && source < static_cast<int>(audioData.rawF0.size())
                     ? audioData.rawF0[static_cast<size_t>(source)]
                     : 0.0f;
        },
        startFrame, endFrame);
    for (const auto &tail : tails) {
      const Note *vowel = noteAt(tail.voiceFrame);
      if (vowel == nullptr || !vowel->isDirty())
        continue;
      // The first unbroken stretch of the run inside the range that is not
      // kept fry.
      int from = -1, to = -1;
      for (int frame = std::max(tail.runStart, startFrame);
           frame < std::min(tail.runEnd, endFrame); ++frame) {
        if (!keptAsFry(frame)) {
          if (from < 0)
            from = frame;
          to = frame + 1;
        } else if (from >= 0) {
          break;
        }
      }
      if (from < 0)
        continue;
      // A vowel whose end the user keeps as recorded (the right green
      // square, Note::setKeptRange) ends on the pitch it was recorded on:
      // what it leaves under the consonant is its own, as in the recording,
      // and the run stays the recording like after a vowel put back. (Taken
      // out, the kept end ran into a run with its harmonics gone - 2e-3 off
      // the recording from the note's end on, and over the last 500 samples
      // of the kept stretch: 煙幕 at 37.2 s.) Only for a note marked by
      // hand: what the detector keeps runs on over the unvoiced frames after
      // the note, the run among them.
      const bool endsAsRecorded = fry::byHand(*vowel) && keptAsFry(tail.voiceFrame);
      if (!edited(*vowel) || endsAsRecorded) {
        // The vowel goes back to the recording: so does what a pass before
        // this one took from under the consonant, past the vowel's note and
        // short of a note this pass renders with an edit.
        int end = std::max(from, vowel->getEndFrame());
        while (end < to) {
          const Note *note = noteAt(end);
          if (note != nullptr && note->isDirty() && edited(*note))
            break;
          ++end;
        }
        if (end > vowel->getEndFrame())
          voiceTailRestores.emplace_back(vowel->getEndFrame(), end);
        continue;
      }
      if (voiceTailRemoved)
        voiceTailSpans.push_back({from, to, to == tail.runEnd, tail.pitchHz});
    }
  }

  // Spec Q12: notes the user chose to render with Rubber Band R3. They take
  // the recording shifted by R3 instead of the engine's render, by the same
  // ratio PSOLA would apply (target over recorded pitch, per frame).
  std::vector<std::pair<int, int>> rubberBandFrames;
  std::vector<float> rubberBandRatio;
  // The recorded pitch where it is voiced (0 elsewhere), per frame: R3's
  // formant envelope is smoothed across the voice's own harmonics with it.
  std::vector<float> rubberBandSourceHz;
  for (const auto &note : project->getNotes())
    if (!note.isRest() && note.isDirty() && !neutralForRender(note, project->getAudioData()) &&
        fry::resolved(note) == Note::SynthEngine::RubberBand &&
        note.getEndFrame() > startFrame && note.getStartFrame() < endFrame)
      rubberBandFrames.emplace_back(note.getStartFrame(), note.getEndFrame());
  if (!rubberBandFrames.empty()) {
    std::sort(rubberBandFrames.begin(), rubberBandFrames.end());
    // Target over recorded pitch where both are voiced. Unvoiced frames take
    // the ratio across them (interpolated, held at the ends) instead of 1:
    // a step in R3's pitch scale clicks (168.767 s, where a note's last
    // voiced frame went from 0.973 to 1 in one step).
    const auto sourceFrames = buildSourceFrameMap(startFrame, endFrame);
    const auto &recorded = audioData.denseF0.empty() ? audioData.f0 : audioData.denseF0;
    const int frames = endFrame - startFrame;
    rubberBandRatio.assign(static_cast<size_t>(frames), 0.0f);
    rubberBandSourceHz.assign(static_cast<size_t>(frames), 0.0f);
    // A note the warp stretched or moved after its pitch was edited keeps
    // its stored contour, spread over its own frames, and that sits a
    // fraction of a frame off the recording as the track's map plays it.
    // Target over recording then carried that misfit wherever the pitch
    // moves (a glide, vibrato): on the 煙幕 phrase at 165.65 s stretched
    // 1.02x the ratio stepped 9.8 cent rms from one frame to the next,
    // against a flat line inside each note unstretched, and R3 sang it as a
    // quiver from 1.02x up. Such notes are measured against their own
    // unedited curve laid out the same way, which leaves the edit alone.
    const auto unedited =
        PitchCurveProcessor::uneditedPitchOnMovedNotes(*project, startFrame, endFrame);
    for (int f = 0; f < frames; ++f) {
      const auto index = static_cast<size_t>(f);
      // Voicing is the recording's, where this frame reads it (the warp).
      const int absolute = index < sourceFrames.size()
                               ? static_cast<int>(std::lround(sourceFrames[index]))
                               : startFrame + f;
      const bool voiced = absolute >= 0 &&
                          static_cast<size_t>(absolute) < audioData.voicedMask.size() &&
                          audioData.voicedMask[static_cast<size_t>(absolute)];
      const float target = index < adjustedF0Range.size() ? adjustedF0Range[index] : 0.0f;
      const float source = index < sourceFrames.size() && !recorded.empty()
                               ? interpolateF0(recorded, sourceFrames[index])
                               : 0.0f;
      const float reference = index < unedited.size() && unedited[index] > 0.0f
                                  ? midiToFreq(unedited[index])
                                  : source;
      if (voiced && target > 0.0f && reference > 0.0f)
        rubberBandRatio[index] = target / reference;
      if (voiced && source > 0.0f)
        rubberBandSourceHz[index] = source;
    }
    int previous = -1;
    for (int f = 0; f <= frames; ++f) {
      if (f < frames && rubberBandRatio[static_cast<size_t>(f)] <= 0.0f)
        continue;
      const float left = previous >= 0 ? rubberBandRatio[static_cast<size_t>(previous)]
                         : f < frames  ? rubberBandRatio[static_cast<size_t>(f)]
                                       : 1.0f;
      const float right = f < frames ? rubberBandRatio[static_cast<size_t>(f)] : left;
      for (int g = previous + 1; g < f; ++g) {
        const float amount = static_cast<float>(g - previous) / static_cast<float>(f - previous);
        rubberBandRatio[static_cast<size_t>(g)] = left + amount * (right - left);
      }
      previous = f;
    }
  }

  // PSOLA's two input curves: where each output frame reads from in the
  // original audio, and how far its pitch has to move once it gets there.
  // Built here on the message thread while the project is stable.
  DspSynthesisRequest dspRequest;
  if (usePsola) {
    const auto sourceFrameMap = buildSourceFrameMap(startFrame, endFrame);
    auto pitchRatio =
        buildPitchRatioCurve(startFrame, endFrame, sourceFrameMap, adjustedF0Range);

    if (sourceFrameMap.empty() || pitchRatio.empty()) {
      if (onComplete)
        onComplete(false);
      return;
    }

    // Copy only the span the curves actually reach, plus a window of context
    // on each side, rather than the whole track on every keystroke.
    double minSourceFrame = sourceFrameMap.front();
    double maxSourceFrame = sourceFrameMap.front();
    for (double frame : sourceFrameMap) {
      minSourceFrame = std::min(minSourceFrame, frame);
      maxSourceFrame = std::max(maxSourceFrame, frame);
    }

    // Enough margin for the widest grain PSOLA can ask for at the lowest
    // pitch it will track, plus room for the mark search either side.
    const int context = 4096;
    const int totalSourceSamples = origWaveform.getNumSamples();
    const int sourceStart = std::clamp(
        static_cast<int>(std::floor(minSourceFrame)) * hopSize - context, 0,
        std::max(0, totalSourceSamples));
    const int sourceEnd = std::clamp(
        (static_cast<int>(std::ceil(maxSourceFrame)) + 1) * hopSize + context, 0,
        totalSourceSamples);

    if (sourceEnd <= sourceStart || origWaveform.getNumChannels() <= 0) {
      if (onComplete)
        onComplete(false);
      return;
    }

    const float *sourcePtr = origWaveform.getReadPointer(0);
    dspRequest.source.assign(sourcePtr + sourceStart, sourcePtr + sourceEnd);
    dspRequest.sourceStartSample = sourceStart;
    dspRequest.sourceFrame = sourceFrameMap;
    dspRequest.pitchRatio = std::move(pitchRatio);
    dspRequest.hopSize = hopSize;
    dspRequest.numOutputFrames = endFrame - startFrame;
    dspRequest.sampleRate = audioData.sampleRate;

    // PSOLA places one grain per pitch period, so it needs the original pitch
    // itself rather than only the ratio, and the voiced mask to know where a
    // period is meaningful at all. Absolute frame indexing, so a retimed note
    // reading outside the range still resolves.
    dspRequest.sourceF0 =
        audioData.denseF0.empty() ? audioData.f0 : audioData.denseF0;
    dspRequest.sourceVoiced.resize(audioData.voicedMask.size());
    for (size_t frame = 0; frame < audioData.voicedMask.size(); ++frame)
      dspRequest.sourceVoiced[frame] =
          audioData.voicedMask[frame] ? uint8_t{1} : uint8_t{0};
  }

  if (onProgress)
    onProgress(TR("progress.synthesizing"));

  // Cancel previous job
  if (cancelFlag)
    cancelFlag->store(true);
  cancelFlag = std::make_shared<std::atomic<bool>>(false);
  uint64_t currentJobId = ++jobId;
  isBusy = true;

  int capturedStartFrame = startFrame;
  int capturedEndFrame = endFrame;
  const size_t capturedNoteCount = project->getNotes().size();
  auto capturedCancelFlag = cancelFlag;
  auto capturedProject = project;
  // Debug recording: what this pass was asked to do (DebugJournal.h).
  juce::String journalDetail;
  if (project->getDebugJournal().isEnabled()) {
    juce::StringArray dirtyNotes, neighbourNotes, commits;
    for (const auto &note : project->getNotes())
      if (!note.isRest() && note.isDirty())
        dirtyNotes.add(juce::String(note.getStartFrame()));
    for (const int start : journalNeighbours)
      neighbourNotes.add(juce::String(start));
    for (const auto &range : commitFrameRanges)
      commits.add("[" + juce::String(range.start) + "," + juce::String(range.end) + ")");
    journalDetail = "dirty notes " + dirtyNotes.joinIntoString(" ") +
                    "; rendered with them " + neighbourNotes.joinIntoString(" ") +
                    "; f0 dirty [" + juce::String(f0DirtyStart) + "," + juce::String(f0DirtyEnd) +
                    "); render [" + juce::String(startFrame) + "," + juce::String(endFrame) +
                    "); commit " + commits.joinIntoString(" ") + " (frames, 512 samples)";
  }
  // Paired with the synthesizeRegion lines above: without an outcome line a
  // log cannot tell a render that committed from one that was superseded.
  const double renderStartMs = juce::Time::getMillisecondCounterHiRes();
  auto elapsedText = [renderStartMs]() {
    return juce::String((juce::Time::getMillisecondCounterHiRes() -
                         renderStartMs) / 1000.0, 1) + "s";
  };


  // Spec Q12: where the warp map is not the identity, R3 reads the
  // recording itself and does the stretch and the pitch change in one pass
  // (rubberbandshift::warpShift): the slice of the recording this render
  // plays, and where each of its frames reads it. Shifting what Signalsmith
  // had already stretched left a quiver from 1.33x up.
  std::vector<float> warpedRecording;
  std::vector<double> warpedSourceAt;
  if (rubberBandOnePass && !rubberBandFrames.empty() && !audioData.warpMap.isIdentity() &&
      audioData.originalWaveform.getNumSamples() > 0) {
    const auto &recording = audioData.originalWaveform;
    const int frames = endFrame - startFrame;
    warpedSourceAt.resize(static_cast<size_t>(frames) + 1);
    for (int f = 0; f <= frames; ++f)
      warpedSourceAt[static_cast<size_t>(f)] =
          audioData.warpMap.sourceAt(static_cast<double>(startFrame + f)) * hopSize;
    // R3 is fed past the end until its delayed tail is out: at the smallest
    // time ratio (1/8) that is about 16000 samples more.
    constexpr int kLead = 64, kTail = 32768;
    const int total = recording.getNumSamples();
    const int sliceStart = std::clamp(
        static_cast<int>(std::floor(warpedSourceAt.front())) - kLead, 0, total);
    const int sliceEnd = std::clamp(
        static_cast<int>(std::ceil(warpedSourceAt.back())) + kTail, sliceStart, total);
    warpedRecording.assign(recording.getReadPointer(0) + sliceStart,
                           recording.getReadPointer(0) + sliceEnd);
    for (auto &position : warpedSourceAt)
      position -= static_cast<double>(sliceStart);
  }

  // Everything past the render is engine-agnostic: both paths hand back the
  // same span of samples and share this callback verbatim.
  // The render's share of the bar: after the layout's, if this pass laid
  // the warp out. Told where the render starts, when the audio comes back
  // (the vocoder or PSOLA, most of the time), and when it is written.
  auto onRendered =
      [this, bar, capturedCancelFlag, capturedProject, capturedStartFrame,
       capturedEndFrame, hopSize, currentJobId, onComplete, elapsedText,
       formantShifts, formantF0, formantSampleRate, hasGlobalFormant, usePsola, highsCrossoverHz,
       toneRecordedHz = std::move(toneRecordedHz), hasDirtyNoteAnchors, f0DirtyStart, f0DirtyEnd,
       capturedNoteCount, journalDetail, commitFrameRanges = std::move(commitFrameRanges),
       recordedHighsFrames = std::move(recordedHighsFrames),
       ownHighsFrames = std::move(ownHighsFrames),
       fryKeptFrames = std::move(fryKeptFrames),
       voiceTailSpans = std::move(voiceTailSpans),
       voiceTailRestores = std::move(voiceTailRestores),
       rubberBandFrames = std::move(rubberBandFrames),
       rubberBandRatio = std::move(rubberBandRatio),
       rubberBandFormant = rubberBandFormantPreserved,
       rubberBandSourceHz = std::move(rubberBandSourceHz),
       warpedRecording = std::move(warpedRecording),
       warpedSourceAt = std::move(warpedSourceAt),
       blendMask = std::move(blendMask),
       originalSegment = std::move(originalSegment)](
          std::vector<float> synthesizedAudio) {
        if (currentJobId != jobId.load())
          return;
        bar->end();
        bar->begin(renderprogress::Step::Finish, {});
        if (capturedCancelFlag->load()) {
          LOG("synthesizeRegion: cancelled after " + elapsedText() +
              " (superseded by a newer edit)");
          isBusy = false;
          if (onComplete)
            onComplete(false);
          return;
        }
        if (synthesizedAudio.empty()) {
          LOG("synthesizeRegion: render returned no audio after " +
              elapsedText());
          isBusy = false;
          if (onComplete)
            onComplete(false);
          return;
        }

        std::thread([this, bar, capturedCancelFlag, capturedProject,
                     capturedStartFrame, capturedEndFrame, hopSize,
                     currentJobId, onComplete, elapsedText, hasDirtyNoteAnchors,
                     f0DirtyStart, f0DirtyEnd, capturedNoteCount, journalDetail,
                     commitFrameRanges, blendMask, originalSegment,
                     recordedHighsFrames, ownHighsFrames, fryKeptFrames, voiceTailSpans, voiceTailRestores,
                     rubberBandFrames, rubberBandRatio, rubberBandFormant,
                     rubberBandSourceHz, warpedRecording, warpedSourceAt,
                     formantShifts, formantF0, formantSampleRate, hasGlobalFormant, usePsola,
                     highsCrossoverHz, toneRecordedHz, synthesizedAudio = std::move(synthesizedAudio)]() mutable {
          if (currentJobId != jobId.load())
            return;
          if (capturedCancelFlag->load()) {
            isBusy = false;
            if (onComplete)
              juce::MessageManager::callAsync(
                  [onComplete]() { onComplete(false); });
            return;
          }

          auto &audioData = capturedProject->getAudioData();
          if (capturedProject->getNotes().size() != capturedNoteCount) {
            LOG("synthesizeRegion: discarded after " + elapsedText() +
                " (note count changed during render)");
            isBusy = false;
            if (onComplete)
              juce::MessageManager::callAsync(
                  [onComplete]() { onComplete(false); });
            return;
          }
          int totalSamples = audioData.waveform.getNumSamples();
          int startSample = capturedStartFrame * hopSize;
          int expectedSamples =
              (capturedEndFrame - capturedStartFrame) * hopSize;

          if (expectedSamples <= 0) {
            isBusy = false;
            if (onComplete)
              juce::MessageManager::callAsync(
                  [onComplete]() { onComplete(false); });
            return;
          }

          // Back a short render with the original, never with silence.
          //
          // A render that returns fewer samples than the frame count asks for
          // used to be zero-filled to length. Those samples land where the
          // blend mask reads 1.0 - fully synthesized - so the hole is
          // committed with no fade on either side and reads as a dropout.
          // Continuing with the original samples degrades to leaving that
          // stretch unedited, which is what the blend already does for every
          // unvoiced frame. The short fade keeps the handover from being a
          // step in its own right.
          //
          // Whether this ever fires is unknown, hence the log line: if the
          // model is truncating, that is worth finding out from a user's
          // debug log rather than by inference.
          {
            const size_t target = static_cast<size_t>(expectedSamples);
            const size_t rendered = std::min(synthesizedAudio.size(), target);
            if (rendered < target) {
              LOG("IncrementalSynthesizer: short render, " +
                  juce::String(static_cast<int>(rendered)) + " of " +
                  juce::String(expectedSamples) +
                  " samples; padding from original");
            }
            synthesizedAudio.resize(target, 0.0f);
            for (size_t i = rendered; i < target; ++i)
              synthesizedAudio[i] =
                  i < originalSegment.size() ? originalSegment[i] : 0.0f;

            const size_t fade = std::min<size_t>(128, rendered);
            if (rendered < target && fade > 0) {
              for (size_t i = rendered - fade; i < rendered; ++i) {
                if (i >= originalSegment.size())
                  break;
                const float t = static_cast<float>(i - (rendered - fade)) /
                                static_cast<float>(fade);
                synthesizedAudio[i] +=
                    t * (originalSegment[i] - synthesizedAudio[i]);
              }
            }
          }

          // Debug: the vocoder's output as it came, 150 ms either side of
          // PITCHNET_RAW_DUMP seconds, raw float32 into PITCHNET_RAW_DUMP_TO.
          if (const char *rawAt = std::getenv("PITCHNET_RAW_DUMP"))
            if (const char *rawTo = std::getenv("PITCHNET_RAW_DUMP_TO")) {
              if (std::string(rawAt) == "all") {
                const auto name = std::string(rawTo) + "." + std::to_string(startSample);
                if (FILE *file = std::fopen(name.c_str(), "wb")) {
                  std::fwrite(synthesizedAudio.data(), sizeof(float), synthesizedAudio.size(), file);
                  std::fclose(file);
                }
              }
              const int centre = static_cast<int>(std::atof(rawAt) * formantSampleRate) - startSample;
              const int half = static_cast<int>(0.15 * formantSampleRate);
              if (std::string(rawAt) != "all" && centre - half >= 0 && centre + half < static_cast<int>(synthesizedAudio.size()))
                if (FILE *file = std::fopen(rawTo, "wb")) {
                  std::fwrite(synthesizedAudio.data() + (centre - half), sizeof(float), static_cast<size_t>(2 * half), file);
                  std::fclose(file);
                }
            }

          // Advance the vocoder's output by its latency so it lines up with
          // the recording it is blended with. The range carries 24 frames of
          // context past the commit, so the tail filled in from the
          // recording is never committed.
          if (!usePsola) {
            const int latency = static_cast<int>(
                std::lround(kVocoderLatencySeconds * formantSampleRate));
            if (latency > 0 &&
                latency < static_cast<int>(synthesizedAudio.size())) {
              synthesizedAudio.erase(synthesizedAudio.begin(),
                                     synthesizedAudio.begin() + latency);
              const size_t size = synthesizedAudio.size();
              synthesizedAudio.resize(size + static_cast<size_t>(latency));
              for (size_t i = size; i < synthesizedAudio.size(); ++i)
                synthesizedAudio[i] =
                    i < originalSegment.size() ? originalSegment[i] : 0.0f;
            }
          }

          if (!formant::process(synthesizedAudio, formantShifts, formantF0,
                                hopSize, formantSampleRate, capturedCancelFlag.get())) {
            if (currentJobId == jobId.load()) {
              isBusy = false;
              if (onComplete)
                juce::MessageManager::callAsync([onComplete]() { onComplete(false); });
            }
            return;
          }

          int samplesToWrite =
              std::min(expectedSamples, totalSamples - startSample);
          if (samplesToWrite <= 0) {
            isBusy = false;
            if (onComplete)
              juce::MessageManager::callAsync(
                  [onComplete]() { onComplete(false); });
            return;
          }

          // Spec Q12: the Rubber Band notes. Over each of them the recording
          // becomes the recording shifted by R3 where the voice is (the blend
          // mask), consonants, breaths and silence staying as recorded (R3
          // smears a note into the silence after it). The mask is smoothed
          // over 20 ms first: switched sample by sample with it, the two
          // signals, whose phases do not agree, met in a step wherever the
          // mask moved fast (a note edge sung legato, a voiced run ending): a
          // pop (02:48.568). Past each edge the R3 audio goes on over the
          // whole handover fade below, then back to the recording over 10 ms,
          // where a neighbour's render covers it. The notes are then laid in
          // like a restored span: the render is dropped there, and at their
          // edges a neighbour's render is lined up with the R3 audio.
          // What plays there with no edit, before R3's render is laid into it.
          const std::vector<float> playedSegment = originalSegment;
          std::vector<std::pair<int, int>> rubberBandSamples;
          if (!rubberBandFrames.empty()) {
            const int ratioFrames = static_cast<int>(rubberBandRatio.size());
            std::vector<float> ratio(originalSegment.size(), 1.0f);
            for (size_t i = 0; i < ratio.size(); ++i)
              ratio[i] = dspSynthesis::samplePitchRatio(
                  rubberBandRatio,
                  (static_cast<double>(i) + 0.5) / hopSize - 0.5, ratioFrames);
            std::vector<float> sourceHz(originalSegment.size(), 0.0f);
            for (size_t i = 0; i < sourceHz.size(); ++i) {
              const size_t frame = i / static_cast<size_t>(hopSize);
              if (frame < rubberBandSourceHz.size())
                sourceHz[i] = rubberBandSourceHz[frame];
            }
            auto shifted = warpedRecording.empty()
                               ? rubberbandshift::shift(originalSegment, ratio,
                                                        formantSampleRate,
                                                        capturedCancelFlag.get(),
                                                        rubberBandFormant, &sourceHz)
                               : rubberbandshift::warpShift(
                                     warpedRecording.data(),
                                     static_cast<int>(warpedRecording.size()),
                                     warpedSourceAt, hopSize, ratio,
                                     formantSampleRate, capturedCancelFlag.get(),
                                     rubberBandFormant, &sourceHz);
            if (shifted.empty() ||
                !formant::process(shifted, formantShifts, formantF0, hopSize,
                                  formantSampleRate, capturedCancelFlag.get())) {
              if (currentJobId == jobId.load()) {
                isBusy = false;
                if (onComplete)
                  juce::MessageManager::callAsync([onComplete]() { onComplete(false); });
              }
              return;
            }
            for (const auto &[from, to] : rubberBandFrames) {
              const int first = std::max(0, (from - capturedStartFrame) * hopSize);
              const int last = std::min(samplesToWrite, (to - capturedStartFrame) * hopSize);
              if (last <= first)
                continue;
              if (!rubberBandSamples.empty() && rubberBandSamples.back().second == first)
                rubberBandSamples.back().second = last;
              else
                rubberBandSamples.emplace_back(first, last);
            }
            // R3 rebuilds the phase: even where it does not shift, its output
            // does not line up with the recording (correlation -0.6 to 0.0 at a
            // ratio of 1). So where R3 audio meets anything else mid-voice it
            // is lined up first, as a render is. Two kinds of edge:
            //  - inner: a neighbour rendered in this pass. Its render is lined
            //    up with the R3 audio by the handover below (the R3 audio goes
            //    on over that whole fade, then back to the recording over
            //    10 ms where the render covers it);
            //  - outer: the commit ends there (an unedited neighbour). The R3
            //    audio hands over to the recording where the two agree best
            //    once lined up: candidate points from just inside the note to
            //    93 ms into the neighbour, each with its own shift and rotation
            //    (splicealign), scored by what is left of their difference -
            //    in silence that is the silence (a note after a rest), sung
            //    legato the closest match. The whole run of R3 audio holds that
            //    alignment (below), the crossfade takes 512 samples, and the commit
            //    is carried past it with no render up to the reach of its own
            //    fade, so it ends where both sides are the recording. Ending
            //    the commit at the note edge crossfaded the R3 audio into the
            //    old render there: an uneven joint (會 into 我, 03:50.37).
            constexpr int kReach = 256 + 128 + 64; // the handover fade's reach
            constexpr int kOuterHalf = 256;        // half the handover crossfade
            constexpr int kOuterSearchIn = 256;    // candidates inside the note
            constexpr int kOuterSearchOut = 4096;  // and into the neighbour
            constexpr int kOuterStep = 32;
            constexpr int kOuterGlide = 2048;
            constexpr int kCommitReach = 512 + 128; // the commit fade's reach
            static_assert(kOuterSearchOut + kOuterHalf + kCommitReach <= renderreach::kR3HandoverSamples,
                          "the render past the commit must reach this handover (RenderReach.h)");
            const int ramp = std::max(1, formantSampleRate / 100);
            const int total = static_cast<int>(originalSegment.size());
            const std::vector<float> recordedSegment = originalSegment;
            const auto commitEdgeAt = [&](int sample, bool end) {
              for (const auto &range : commitFrameRanges)
                if (((end ? range.end : range.start) - capturedStartFrame) * hopSize == sample)
                  return true;
              return false;
            };
            const auto maxLagAt = [&](int centre) {
              const int frame = capturedStartFrame + centre / hopSize;
              const auto &f0 = audioData.f0;
              if (frame < 0 || frame >= static_cast<int>(f0.size()) ||
                  !(f0[static_cast<size_t>(frame)] > 0.0f))
                return splicealign::kMaxLagSamples;
              return std::clamp(static_cast<int>(std::ceil(
                                    audioData.sampleRate / f0[static_cast<size_t>(frame)] / 2.0)),
                                splicealign::kMaxLagSamples, 320);
            };
            const auto smooth = [](float x) {
              x = std::clamp(x, 0.0f, 1.0f);
              return x * x * (3.0f - 2.0f * x);
            };
            const auto shiftedHilbert = splicealign::hilbert(shifted);
            // The best handover point between `from` and `to`: its alignment
            // and its score (the lined-up difference over the energy there,
            // the energy itself counting against loud points).
            struct Handover {
              int at = -1;
              splicealign::Alignment alignment;
            };
            const auto bestHandover = [&](int from, int to) {
              Handover best;
              double bestScore = std::numeric_limits<double>::infinity();
              double loudest = 1.0e-12;
              for (int c = from; c <= to; c += kOuterStep)
                if (c - kOuterHalf >= 0 && c + kOuterHalf <= total)
                  for (int i = c - kOuterHalf; i < c + kOuterHalf; ++i)
                    loudest = std::max(loudest, static_cast<double>(std::abs(recordedSegment[static_cast<size_t>(i)])));
              for (int c = from; c <= to; c += kOuterStep) {
                if (c - kOuterHalf < 0 || c + kOuterHalf > total)
                  continue;
                const auto alignment = splicealign::find(recordedSegment.data(), shifted,
                                                         shiftedHilbert, c, kOuterHalf,
                                                         maxLagAt(c));
                double error = 0.0, energy = 1.0e-12;
                for (int i = c - kOuterHalf; i < c + kOuterHalf; ++i) {
                  const double w = 1.0 - std::abs(i - c) / static_cast<double>(kOuterHalf + 1);
                  const double o = recordedSegment[static_cast<size_t>(i)];
                  const double r = splicealign::sample(shifted, shiftedHilbert, i, alignment);
                  error += w * (o - r) * (o - r);
                  energy += w * (o * o + r * r);
                }
                // Mismatch in proportion to what is heard there.
                const double level = std::sqrt(energy / kOuterHalf) / loudest;
                const double score = (error / energy) * level;
                if (score < bestScore) {
                  bestScore = score;
                  best = {c, alignment};
                }
              }
              return best;
            };
            std::vector<float> aligned = shifted;
            std::vector<float> weight(originalSegment.size(), 0.0f);
            std::vector<std::pair<int, int>> renderless; // samples with no render
            struct Extension {
              int edge;     // span edge (samples)
              bool end;     // the span's end, else its start
              int reachTo;  // commit carried to cover this sample
            };
            std::vector<Extension> extensions;
            for (const auto &[first, last] : rubberBandSamples) {
              const bool outerLeft = commitEdgeAt(first, false) && first > 0;
              const bool outerRight = commitEdgeAt(last, true) && last < samplesToWrite;
              const int glide = std::max(1, std::min(kOuterGlide,
                                                     (last - first) / (outerLeft && outerRight ? 2 : 1)));
              Handover right, left;
              if (outerRight)
                right = bestHandover(std::max(first + glide / 2, last - kOuterSearchIn),
                                     std::min(total - kOuterHalf, last + kOuterSearchOut));
              if (outerLeft)
                left = bestHandover(std::max(kOuterHalf, first - kOuterSearchOut),
                                    std::min(last - glide / 2, first + kOuterSearchIn));
              // One alignment for the whole span, the outer handover's: a
              // shift and a rotation that stay put change nothing that is
              // heard. With a handover at each end it goes from the left one
              // to the right one over everything between them, the right
              // angle taken the short way round. (Until 2026-12-12 each
              // handover's alignment was let go to none over the 46 ms
              // inside it: half a period and half a turn undone that fast
              // is a pitch bend. 晚餐歌 1.40x at 35.17 s, an R3 note sung
              // legato after B3: 77 samples and 3.04 rad let go over 2048
              // samples sang 58.2 - 59.98 - 58.2 where the line is level,
              // 88 ms before the note - "起飛後驟降".)
              if (left.at >= 0 || right.at >= 0) {
                const auto across = splicealign::acrossSpan(
                    left.at >= 0 ? &left.alignment : nullptr,
                    right.at >= 0 ? &right.alignment : nullptr,
                    left.at >= 0 ? left.at + kOuterHalf : first,
                    right.at >= 0 ? right.at - kOuterHalf : last, 2 * kOuterHalf);
                const int alignFrom = std::max(0, left.at >= 0 ? left.at - kOuterHalf - 64
                                                              : first - kReach - ramp);
                const int alignTo = std::min(total, right.at >= 0 ? right.at + kOuterHalf + 64
                                                                 : last + kReach + ramp);
                for (int n = alignFrom; n < alignTo; ++n)
                  aligned[static_cast<size_t>(n)] =
                      splicealign::sample(shifted, shiftedHilbert, n, across.at(n));
              }
              if (right.at >= 0) {
                const int reachTo = std::min(total, right.at + kOuterHalf);
                renderless.emplace_back(last, std::min(total, reachTo + 2 * kCommitReach + hopSize));
                extensions.push_back({last, true, reachTo});
              }
              if (left.at >= 0) {
                const int reachTo = std::max(0, left.at - kOuterHalf);
                renderless.emplace_back(std::max(0, reachTo - 2 * kCommitReach - hopSize), first);
                extensions.push_back({first, false, reachTo});
              }
              // R3 over the note; past an outer edge up to its handover
              // (crossfaded over it), past an inner edge over the handover
              // fade's reach and then 10 ms.
              const int from = std::max(0, left.at >= 0 ? left.at - kOuterHalf : first - kReach - ramp);
              const int to = std::min(total, right.at >= 0 ? right.at + kOuterHalf : last + kReach + ramp);
              for (int i = from; i < to; ++i) {
                float w = 1.0f;
                if (left.at >= 0 && i < left.at + kOuterHalf)
                  w = smooth(static_cast<float>(i - (left.at - kOuterHalf)) / (2 * kOuterHalf));
                else if (left.at < 0 && i < first - kReach)
                  w = smooth(static_cast<float>(i - (first - kReach - ramp)) / ramp);
                if (right.at >= 0 && i >= right.at - kOuterHalf)
                  w = std::min(w, smooth(static_cast<float>((right.at + kOuterHalf) - i) / (2 * kOuterHalf)));
                else if (right.at < 0 && i >= last + kReach)
                  w = std::min(w, smooth(static_cast<float>((last + kReach + ramp) - i) / ramp));
                weight[static_cast<size_t>(i)] = std::max(weight[static_cast<size_t>(i)], w);
              }
            }
            // The voice, smoothed: a 20 ms moving average of the blend mask.
            const int smoothing = std::max(1, formantSampleRate / 50);
            std::vector<double> sum(originalSegment.size() + 1, 0.0);
            for (size_t i = 0; i < originalSegment.size(); ++i)
              sum[i + 1] = sum[i] + (i < blendMask.size() ? blendMask[i] : 0.0f);
            for (size_t i = 0; i < originalSegment.size() && i < aligned.size(); ++i) {
              if (weight[i] <= 0.0f)
                continue;
              const auto lo = static_cast<size_t>(std::max<long long>(0, static_cast<long long>(i) - smoothing / 2));
              const auto hi = std::min(originalSegment.size(), i + static_cast<size_t>(smoothing / 2) + 1);
              const float voice = static_cast<float>((sum[hi] - sum[lo]) / static_cast<double>(hi - lo));
              originalSegment[i] += weight[i] * voice * (aligned[i] - originalSegment[i]);
            }
            // No render past an outer edge, and the commit carried over the
            // handover with room for its own fade.
            for (const auto &[from, to] : renderless)
              for (int i = from; i < to && i < static_cast<int>(blendMask.size()); ++i)
                blendMask[static_cast<size_t>(i)] = 0.0f;
            for (const auto &extension : extensions)
              for (auto &range : commitFrameRanges) {
                if (extension.end &&
                    (range.end - capturedStartFrame) * hopSize == extension.edge) {
                  const int need = (extension.reachTo + kCommitReach + hopSize - 1) / hopSize;
                  range.end = std::min(capturedEndFrame, capturedStartFrame + std::max(
                      range.end - capturedStartFrame, need));
                }
                if (!extension.end &&
                    (range.start - capturedStartFrame) * hopSize == extension.edge) {
                  const int need = std::max(0, (extension.reachTo - kCommitReach) / hopSize);
                  range.start = std::max(capturedStartFrame, capturedStartFrame + std::min(
                      range.start - capturedStartFrame, need));
                }
              }
          }

          // Build blended target from model/original. `keptOriginal` is the
          // part of it that is the recording (unvoiced runs, breaths and
          // sibilants, restored spans): the splice alignment below moves and
          // rotates only the render, so this part is written as it is.
          std::vector<float> targetSegment(samplesToWrite, 0.0f);
          std::vector<float> keptOriginal(samplesToWrite, 0.0f);
          for (int i = 0; i < samplesToWrite; ++i) {
            const float b =
                (i < static_cast<int>(blendMask.size())) ? blendMask[i] : 0.0f;
            const float synth = synthesizedAudio[static_cast<size_t>(i)];
            const float orig = originalSegment[static_cast<size_t>(i)];
            keptOriginal[static_cast<size_t>(i)] = (1.0f - b) * orig;
            targetSegment[static_cast<size_t>(i)] =
                b * synth + keptOriginal[static_cast<size_t>(i)];
          }

          // Use the same gain envelope as direct gain edits (GainEditAction):
          // note volumes, sibilant balance and breath levels.
          const auto gainRegions = projectgain::regions(*capturedProject);
          const auto sampleGain = NoteGainCurve::build(
              gainRegions, startSample, samplesToWrite,
              audioData.waveform.getNumSamples(), hopSize);
          // Gains outside the notes alone (breath levels, stray sibilants):
          // a restore of pristine audio around a neutral note must keep them.
          const auto breathRegions =
              projectgain::outsideNoteRegions(*capturedProject);
          const auto breathGain =
              breathRegions.empty()
                  ? std::vector<float>{}
                  : NoteGainCurve::build(breathRegions, startSample,
                                         samplesToWrite,
                                         audioData.waveform.getNumSamples(),
                                         hopSize);

          for (int i = 0; i < samplesToWrite; ++i) {
            targetSegment[static_cast<size_t>(i)] *=
                sampleGain[static_cast<size_t>(i)];
            keptOriginal[static_cast<size_t>(i)] *=
                sampleGain[static_cast<size_t>(i)];
          }
          // The render alone (with its gain), and the share of it each
          // sample keeps (the blend mask, then less where a reset span takes
          // over): the splice alignment moves and rotates the render first and
          // weighs it after, so a shift never carries a fade along with it.
          std::vector<float> synthGained(static_cast<size_t>(samplesToWrite));
          std::vector<float> renderShare(static_cast<size_t>(samplesToWrite));
          for (int i = 0; i < samplesToWrite; ++i) {
            synthGained[static_cast<size_t>(i)] =
                synthesizedAudio[static_cast<size_t>(i)] * sampleGain[static_cast<size_t>(i)];
            renderShare[static_cast<size_t>(i)] =
                (i < static_cast<int>(blendMask.size())) ? blendMask[i] : 0.0f;
          }

          // A neutral dirty note is an explicit reset: its body must be the
          // pristine source, not a vocoder round-trip at neutral pitch.
          //
          // Consecutive neutral notes form one contiguous reset span. Fading
          // at every internal note boundary crossfaded the synthesized pass
          // against the original, and those two match in energy but not in
          // phase, so the blend cancels instead of smoothing - no fade length
          // avoids that. Inside a span there is nothing to smooth between,
          // since both sides are the same source audio, so the span is copied
          // wholesale. Only its outer edges, where it meets genuinely edited
          // audio, need a transition, and those are placed where the two
          // signals agree best rather than on the note boundary.
          constexpr int kResetFadeHalfSamples = 256;
          constexpr int kResetSpliceSearchRadiusSamples = 128;

          struct ResetSpan {
            int startSample;
            int endSample;
            bool rubberBand = false; // a Rubber Band note (Q12) or kept fry, not a restore
            bool recording = true;   // plays the recording itself (a restore, kept fry)
          };
          std::vector<ResetSpan> resetSpans;
          if (!hasGlobalFormant) {
            // Notes are not guaranteed to be in frame order, so collect and
            // sort before looking for contiguity.
            std::vector<std::pair<int, int>> neutralFrameRanges;
            for (const auto &note : capturedProject->getNotes()) {
              // Beside a note that has just stopped being a Rubber Band
              // note the recording goes back as beside a restored one; the
              // note itself is rendered.
              if (!note.isRest() && note.isDirty() && note.hasLeftRubberBand() &&
                  !neutralForRender(note, capturedProject->getAudioData())) {
                const auto [from, to] = restoredReach(*capturedProject, note);
                if (from < note.getStartFrame())
                  neutralFrameRanges.emplace_back(from, note.getStartFrame());
                if (to > note.getEndFrame())
                  neutralFrameRanges.emplace_back(note.getEndFrame(), to);
                continue;
              }
              if (note.isRest() || !note.isDirty() ||
                  !neutralForRender(note, capturedProject->getAudioData()))
                continue;
              // With what a Rubber Band render of it may have left beside
              // it (restoredReach).
              neutralFrameRanges.push_back(restoredReach(*capturedProject, note));
            }
            // What an edited vowel leaves under the sibilant after it
            // (BreathSibilanceProtection.h) is taken out of the run even
            // where a note going back to the recording plays it, and a vowel
            // going back takes the recording with it as far as its run went.
            for (const auto &span : voiceTailSpans)
              for (auto &range : neutralFrameRanges)
                if (range.first >= span.from && range.first < span.to)
                  range.first = std::min(range.second, span.to);
            for (const auto &restore : voiceTailRestores)
              neutralFrameRanges.push_back(restore);
            std::sort(neutralFrameRanges.begin(), neutralFrameRanges.end());

            int spanStartFrame = -1;
            int spanEndFrame = -1;
            auto flushSpan = [&]() {
              if (spanStartFrame < 0)
                return;
              const int first =
                  std::max(0, (spanStartFrame - capturedStartFrame) * hopSize);
              const int last =
                  std::min(samplesToWrite,
                           (spanEndFrame - capturedStartFrame) * hopSize);
              if (last > first)
                resetSpans.push_back({first, last});
              spanStartFrame = -1;
              spanEndFrame = -1;
            };
            for (const auto &range : neutralFrameRanges) {
              // Only exactly contiguous notes join a span. Any gap - a rest,
              // or an edited note between two neutral ones - ends it, so the
              // restore is never silently widened past what it covered before.
              if (spanStartFrame >= 0 && range.first == spanEndFrame) {
                spanEndFrame = std::max(spanEndFrame, range.second);
              } else {
                flushSpan();
                spanStartFrame = range.first;
                spanEndFrame = range.second;
              }
            }
            flushSpan();
          }

          auto resetSmoothstep = [](float t) {
            t = std::clamp(t, 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
          };

          // The Rubber Band notes hand over like restored spans; only the
          // restores go on to the exact restore of the recording further down.
          std::vector<ResetSpan> handoverSpans = resetSpans;
          for (const auto &[first, last] : rubberBandSamples)
            handoverSpans.push_back({first, last, true, false});
          // Vocal fry kept as recorded hands over the same way, with the
          // note's own gains like a Rubber Band note.
          for (const auto &[from, to] : fryKeptFrames) {
            const int first =
                std::max(0, (from - capturedStartFrame) * hopSize);
            const int last =
                std::min(samplesToWrite, (to - capturedStartFrame) * hopSize);
            // Fry kept at the start of a note that is being restored lies
            // inside the restore: the restore has those samples, and the fry
            // keeps what is outside it. The two were taken for neighbours,
            // each stopped where the other began, and what lay between the
            // restore's start and the fry's end was written by neither - the
            // render of the restored note, met by the recording with a step
            // (六等星 stretched 1.40x at 78.495 s, every note lowered and one
            // restored: 0.045 between two samples, 2026-12-12).
            std::vector<std::pair<int, int>> restored;
            for (const auto &span : resetSpans)
              restored.emplace_back(span.startSample, span.endSample);
            for (const auto &piece : resetspans::outside(first, last, std::move(restored)))
              handoverSpans.push_back({piece.first, piece.second, true});
          }
          std::sort(handoverSpans.begin(), handoverSpans.end(),
                    [](const ResetSpan &a, const ResetSpan &b) {
                      return a.startSample < b.startSample;
                    });

          for (size_t spanIndex = 0; spanIndex < handoverSpans.size();
               ++spanIndex) {
            const auto &span = handoverSpans[spanIndex];
            const int bodySamples = span.endSample - span.startSample;
            if (bodySamples <= 0)
              continue;

            const int fadeHalf =
                std::min(kResetFadeHalfSamples, std::max(1, bodySamples / 4));
            const int searchRadius =
                std::min(kResetSpliceSearchRadiusSamples,
                         std::max(0, bodySamples / 2 - fadeHalf));
            // Where two spans that both play the recording touch there is
            // nothing to hand over: a fade there let the render in between
            // the recording and itself.
            const bool recordingBefore =
                span.recording && spanIndex > 0 && handoverSpans[spanIndex - 1].recording &&
                handoverSpans[spanIndex - 1].endSample == span.startSample;
            const bool recordingAfter =
                span.recording && spanIndex + 1 < handoverSpans.size() &&
                handoverSpans[spanIndex + 1].recording &&
                handoverSpans[spanIndex + 1].startSample == span.endSample;
            const bool fadeLeft = span.startSample > 0 && !recordingBefore;
            const bool fadeRight = span.endSample < samplesToWrite && !recordingAfter;

            const int leftCenter =
                fadeLeft ? findBestCommitSpliceCenter(
                               originalSegment.data(), targetSegment,
                               span.startSample, searchRadius, fadeHalf)
                         : span.startSample;
            const int rightCenter =
                fadeRight ? findBestCommitSpliceCenter(
                                originalSegment.data(), targetSegment,
                                span.endSample, searchRadius, fadeHalf)
                          : span.endSample;

            // A fade needs room outside the span, so keep it from reaching
            // into a neighbouring span and blending the same samples twice.
            const int previousEnd =
                spanIndex > 0 ? handoverSpans[spanIndex - 1].endSample : 0;
            const int nextStart = spanIndex + 1 < handoverSpans.size()
                                      ? handoverSpans[spanIndex + 1].startSample
                                      : samplesToWrite;
            const int firstSample = std::max(
                {0, previousEnd,
                 fadeLeft ? leftCenter - fadeHalf : span.startSample});
            const int lastSample = std::min(
                {samplesToWrite, nextStart,
                 fadeRight ? rightCenter + fadeHalf : span.endSample});

            for (int sample = firstSample; sample < lastSample; ++sample) {
              float leftBlend = 1.0f;
              if (fadeLeft && sample < leftCenter + fadeHalf)
                leftBlend = resetSmoothstep(
                    static_cast<float>(sample - (leftCenter - fadeHalf)) /
                    static_cast<float>(2 * fadeHalf));

              float rightBlend = 1.0f;
              if (fadeRight && sample >= rightCenter - fadeHalf)
                rightBlend = resetSmoothstep(
                    static_cast<float>((rightCenter + fadeHalf) - sample) /
                    static_cast<float>(2 * fadeHalf));

              const float blend = std::min(leftBlend, rightBlend);
              const auto index = static_cast<size_t>(sample);
              // A Rubber Band note keeps its own gains (volume, sibilants);
              // a restored note only the breath levels around it.
              const float restored =
                  span.rubberBand ? originalSegment[index] * sampleGain[index]
                  : breathGain.empty() ? originalSegment[index]
                                       : originalSegment[index] * breathGain[index];
              targetSegment[index] += blend * (restored - targetSegment[index]);
              keptOriginal[index] += blend * (restored - keptOriginal[index]);
              renderShare[index] *= 1.0f - blend;
            }
          }

          // Commit only the edited interval. Preserve the 1024-sample
          // smoothstep fade (~23 ms at 44.1 kHz), allowing a conservative
          // displacement of at most 128 samples (~2.9 ms) when agreement
          // across the full overlap meaningfully improves.
          constexpr int kCommitFadeHalfSamples = 512;
          constexpr int kSpliceSearchRadiusSamples = 128;
          std::vector<float> commitMask(static_cast<size_t>(samplesToWrite),
                                        0.0f);
          const float *existingSamples =
              audioData.waveform.getReadPointer(0, startSample);
          auto smoothstep = [](float t) {
            t = std::clamp(t, 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
          };
          // Every handover between the render and the recording, checked
          // (HandoverCheck.h): wherever both are heard, whichever rule put the
          // handover there, the two have to be the same sound.
          //
          // First where it lies. Under 1 kHz the two are to be as loud, within
          // kSameSoundDb: a vocoder sings some 10 ms before the recording's
          // voice starts and after it ends (its frames are 11.6 ms), and a
          // handover placed by the frame labels "between noise and noise" let
          // that through - 11 dB over the recording for 15 ms before the "i"
          // of 六等星 at 109.2 s, heard as the onset smeared (the user,
          // 2026-12-13). A handover that fails is moved toward the render, a
          // millisecond at a time (the recording kept that much longer), to
          // the first place where the two are as loud and, if both are a
          // voice there, can be lined up. None within kMostMoved: the place where they
          // are nearest, if that is nearer by kWorthDb; else it stays.
          // What the render is mixed with: where some of it is kept, that
          // (a restored note has its own gains); elsewhere the recording with
          // the notes' gains, as it would be kept.
          //
          // A burst kept from top to bottom (BurstKeep.h, put in further
          // down, after everything that works on long windows) is a handover
          // like any other: the render gives way to the recording under
          // 1 kHz and comes back at the head of the vowel after it. Until
          // SYNTH_RULES 12 that was done after this check and the alignment
          // below, so the render came back wherever its own phase happened
          // to stand - a break in the fundamental at the head of a vowel
          // (the user, 2026-12-14, 晚餐歌 1.40x lowered 0.1). Its share goes
          // into `renderShare` here: the handover is placed, lined up and
          // judged with the rest.
          const bool burstsKept = !usePsola && std::getenv("PITCHNET_RENDER_BURSTS") == nullptr;
          const auto recordedPeriodAt = [&](int sample) {
            const int frames = static_cast<int>(toneRecordedHz.size());
            const int frame = std::clamp((sample + hopSize / 2) / hopSize, 0, std::max(0, frames - 1));
            for (int d = 0; d <= 3 && frames > 0; ++d)
              for (const int f : {frame - d, frame + d})
                if (f >= 0 && f < frames && toneRecordedHz[static_cast<size_t>(f)] > 0.0f)
                  return static_cast<double>(formantSampleRate) / toneRecordedHz[static_cast<size_t>(f)];
            return 0.0;
          };
          if (burstsKept && std::getenv("PITCHNET_BURST_UNCHECKED") == nullptr) {
            std::vector<float> played(static_cast<size_t>(samplesToWrite), 0.0f);
            for (size_t i = 0; i < played.size() && i < playedSegment.size(); ++i)
              played[i] = playedSegment[i] * sampleGain[i];
            const auto bursts = burstkeep::find(played, formantSampleRate, recordedPeriodAt);
            std::vector<float> whole, upper;
            burstkeep::weights(bursts, samplesToWrite, formantSampleRate, whole, upper);
            const std::vector<float> shareWas = renderShare;
            burstkeep::yield(renderShare, whole, formantSampleRate);
            for (int i = 0; i < samplesToWrite; ++i) {
              const auto index = static_cast<size_t>(i);
              if (renderShare[index] == shareWas[index])
                continue;
              const float heard = shareWas[index] < 0.98f
                                      ? keptOriginal[index] / (1.0f - shareWas[index])
                                      : originalSegment[index] * sampleGain[index];
              keptOriginal[index] = (1.0f - renderShare[index]) * heard;
              targetSegment[index] = renderShare[index] * synthGained[index] + keptOriginal[index];
            }
          }
          std::vector<float> recordedHeard(static_cast<size_t>(samplesToWrite));
          for (int i = 0; i < samplesToWrite; ++i) {
            const auto index = static_cast<size_t>(i);
            recordedHeard[index] = renderShare[index] < 0.98f
                                       ? keptOriginal[index] / (1.0f - renderShare[index])
                                       : originalSegment[index] * sampleGain[index];
          }
          constexpr double kAimDb = handover::kSameSoundDb - 2.0; // where one is moved to: with room
          constexpr double kWorthDb = 3.0;
          constexpr int kMaxPeriodLag = 320; // half the period of a 70 Hz voice
          using handover::kAlignable;
          using handover::kHeardDb;
          using handover::kSameSoundDb;
          using handover::kVoiceAlike;
          const bool handoversChecked = spliceAligned && std::getenv("PITCHNET_HANDOVER_CHECK_OFF") == nullptr;
          if (handoversChecked) {
            const int step = std::max(1, formantSampleRate / 1000);
            const int kMostMoved = formantSampleRate * 30 / 1000;
            // How far apart the two are under 1 kHz at a handover moved so
            // (dB; 0 where neither is heard), and whether two voices there
            // could be lined up.
            auto apart = [&](const handover::Span &span, int moved) {
              const auto m = handover::measure(synthGained.data(), recordedHeard.data(), renderShare,
                                               samplesToWrite, span, formantSampleRate, kMaxPeriodLag, moved);
              const double level = std::max(m.renderLowDb, m.recordedLowDb) >= kHeardDb
                                       ? std::abs(m.renderLowDb - m.recordedLowDb)
                                       : 0.0;
              const bool voices = m.renderPeriodic >= kVoiceAlike && m.recordedPeriodic >= kVoiceAlike;
              return std::pair<double, bool>(level, !voices || m.best >= kAlignable);
            };
            auto spansNow = handover::spans(renderShare, 0, samplesToWrite);
            for (size_t k = 0; k < spansNow.size(); ++k) {
              const auto span = spansNow[k];
              const auto here = apart(span, 0);
              if (here.first <= kSameSoundDb && here.second)
                continue;
              // Only where what is kept is the recording with the notes'
              // gains: that is what the recording would go on as.
              bool plain = true;
              for (int i = span.from; i < span.to && plain; ++i) {
                const auto index = static_cast<size_t>(i);
                const float kept = originalSegment[index] * sampleGain[index];
                plain = std::abs(recordedHeard[index] - kept) <= 1.0e-3f * std::abs(kept) + 1.0e-7f;
              }
              if (!plain)
                continue;
              const int direction = span.renderComesIn ? 1 : -1;
              const int floor = k > 0 ? spansNow[k - 1].to : 0;
              const int ceiling = k + 1 < spansNow.size() ? spansNow[k + 1].from : samplesToWrite;
              int moved = 0, nearestAt = 0;
              double nearest = 1.0e12;
              for (int d = step; d <= kMostMoved; d += step) {
                if (span.from - (direction < 0 ? d : 0) < floor ||
                    span.to + (direction > 0 ? d : 0) > ceiling)
                  break;
                // What the recording takes over has to be the render's now.
                bool renders = true;
                const int first = direction > 0 ? span.to + d - step : span.from - d;
                for (int i = first; i < first + step && renders; ++i)
                  renders = renderShare[static_cast<size_t>(i)] >= 0.98f;
                if (!renders)
                  break;
                const auto there = apart(span, direction * d);
                if (!there.second)
                  continue;
                if (there.first <= kAimDb) {
                  moved = d;
                  break;
                }
                if (there.first < nearest) {
                  nearest = there.first;
                  nearestAt = d;
                }
              }
              // None as loud: the nearest to it, if that is nearer by
              // kWorthDb than where it is (or where it is cannot be lined up).
              if (moved == 0 && nearestAt > 0 && (!here.second || nearest <= here.first - kWorthDb))
                moved = nearestAt;
              if (moved == 0)
                continue;
              // The whole ramp goes, its ends under the spans' threshold too.
              const bool rising = span.renderComesIn;
              int rampFrom = span.from, rampTo = span.to;
              for (int n = 0; n < 64 && rampFrom > floor; ++n, --rampFrom) {
                const float before = renderShare[static_cast<size_t>(rampFrom - 1)];
                const float here = renderShare[static_cast<size_t>(rampFrom)];
                if (rising ? before >= here : before <= here)
                  break;
              }
              for (int n = 0; n < 64 && rampTo < ceiling; ++n, ++rampTo) {
                const float before = renderShare[static_cast<size_t>(rampTo - 1)];
                const float here = renderShare[static_cast<size_t>(rampTo)];
                if (rising ? here <= before : here >= before)
                  break;
              }
              const std::vector<float> was(renderShare.begin() + rampFrom, renderShare.begin() + rampTo);
              int first = rampFrom, last = rampTo;
              if (direction > 0) {
                last = std::min(samplesToWrite, rampTo + moved);
                for (int i = rampFrom; i < last; ++i)
                  renderShare[static_cast<size_t>(i)] =
                      i < rampFrom + moved ? was.front() : was[static_cast<size_t>(i - moved - rampFrom)];
              } else {
                first = std::max(0, rampFrom - moved);
                for (int i = first; i < rampTo; ++i)
                  renderShare[static_cast<size_t>(i)] =
                      i < rampTo - moved ? was[static_cast<size_t>(std::max(0, i + moved - rampFrom))] : was.back();
              }
              for (int i = first; i < last; ++i) {
                const auto index = static_cast<size_t>(i);
                keptOriginal[index] = (1.0f - renderShare[index]) * recordedHeard[index];
                targetSegment[index] = renderShare[index] * synthGained[index] + keptOriginal[index];
              }
              spansNow[k].from += direction > 0 ? moved : -moved;
              spansNow[k].to += direction > 0 ? moved : -moved;
            }
          }

          // What is committed: the render, shifted and phase-rotated at each
          // splice to match the audio it fades into (SpliceAlignment.h).
          std::vector<float> committed = targetSegment;
          // The render as it is heard (shifted and rotated), for the check of
          // every handover below (HandoverCheck.h).
          std::vector<float> heardRender = synthGained;
          const auto renderHilbert = splicealign::hilbert(targetSegment);
          // The render alone is what gets moved and rotated: shifting the
          // kept recording too smeared sibilants with a gliding fractional
          // delay (a consonant wobbled after a whole-song render).
          const auto synthHilbert = splicealign::hilbert(synthGained);
          const bool journalOn = capturedProject->getDebugJournal().isEnabled();
          std::vector<debugjournal::Splice> journalSplices;
          for (const auto &range : commitFrameRanges) {
            const int bodyStart =
                (range.start - capturedStartFrame) * hopSize;
            const int bodyEnd = (range.end - capturedStartFrame) * hopSize;
            const int bodySamples = bodyEnd - bodyStart;
            if (bodySamples <= 0)
              continue;

            // Quarter of the body rather than a half: the fade is centred on
            // a searched point, not on the boundary, so it needs room to be
            // displaced into without colliding with the fade at the far end.
            const int fadeHalf =
                std::min(kCommitFadeHalfSamples,
                         std::max(1, bodySamples / 4));
            const bool fadeLeft = range.start > 0;
            const bool fadeRight = range.end * hopSize < totalSamples;
            const int nonOverlappingSearchRadius =
                std::max(0, bodySamples / 2 - fadeHalf);
            const int searchRadius =
                std::min(kSpliceSearchRadiusSamples, nonOverlappingSearchRadius);
            const int leftCenter = fadeLeft
                                       ? findBestCommitSpliceCenter(
                                             existingSamples, targetSegment,
                                             bodyStart, searchRadius, fadeHalf)
                                       : bodyStart;
            const int rightCenter = fadeRight
                                        ? findBestCommitSpliceCenter(
                                              existingSamples, targetSegment,
                                              bodyEnd, searchRadius, fadeHalf)
                                        : bodyEnd;
            const int leftFadeStart = leftCenter - fadeHalf;
            const int leftFadeEnd = leftCenter + fadeHalf;
            const int rightFadeStart = rightCenter - fadeHalf;
            const int rightFadeEnd = rightCenter + fadeHalf;
            const int firstSample =
                std::max(0, fadeLeft ? leftFadeStart : bodyStart);
            const int lastSample = std::min(
                samplesToWrite, fadeRight ? rightFadeEnd : bodyEnd);

            // Each splice its own shift and angle; between them they glide.
            // The vocoder starts its own phase, so in a voice the render can
            // sit anywhere within a pitch period of the recording: the shift
            // is searched over half a period either way (kMaxLagSamples, about
            // 1 ms, left a low voice's render up to half a period off, and the
            // crossfade dipped where an edited note met an unedited one sung
            // legato).
            static_assert(kSpliceSearchRadiusSamples + kCommitFadeHalfSamples + kMaxPeriodLag +
                                  splicealign::kSincTaps / 2 <=
                              renderreach::kCommitSpliceSamples,
                          "the render past the commit must reach this splice (RenderReach.h)");
            // Then in phase. Every handover inside the range where the render
            // meets a voice is a splice too (a note put back next to an edited
            // one, vocal fry kept, a breath or a sibilant whose label ends
            // after the voice has started, an unvoiced run that is a voice
            // still): the render is lined up with the recording there as well
            // (only the render moves; the recording is written as it is).
            // Until 2026-12-13 only the edges of a note put back and of kept
            // fry were: of the 46 handovers in a voice in 六等星 (1.40x, every
            // note lowered 0.1) 45 were out of phase, each a notch of 4 to
            // 7 dB for some 4 ms.
            struct Anchor {
              int at;
              splicealign::Alignment alignment;
              // What the render is lined up with there (null: nothing, the
              // anchor follows its neighbours).
              const float *against = nullptr;
              const std::vector<float> *render = nullptr;
              const std::vector<float> *hilbert = nullptr;
              int half = 0;
              int reach = 0;        // how far its shift is searched
              const char *kind = "hold";
              double need = -300.0; // dB: how loud the quieter of the two is
              bool placed = false;
              int renderLies = 0;   // -1: before the handover, +1: after it
            };
            const auto loudness = [&](const float *x, int centre, int half) {
              double energy = 0.0;
              int count = 0;
              for (int i = std::max(0, centre - half); i < std::min(samplesToWrite, centre + half); ++i, ++count)
                energy += static_cast<double>(x[i]) * x[i];
              return 10.0 * std::log10(energy / std::max(1, count) + 1.0e-20);
            };
            const auto alike = [&](const float *x, int centre) {
              const auto [like, period] = handover::detail::periodic(x, samplesToWrite, centre, formantSampleRate);
              return std::pair<double, double>(like, period);
            };
            // An edge of the commit is a splice with what is there already
            // where the render is heard at it; where the recording is kept
            // across it, nothing is lined up.
            const auto edge = [&](int centre, bool fades) {
              Anchor anchor{centre, {}};
              double share = 0.0;
              for (int i = std::max(0, centre - fadeHalf); i < std::min(samplesToWrite, centre + fadeHalf); ++i)
                share = std::max(share, static_cast<double>(renderShare[static_cast<size_t>(i)]));
              if (!fades || share < 0.02)
                return anchor;
              anchor.against = existingSamples;
              anchor.render = &targetSegment;
              anchor.hilbert = &renderHilbert;
              anchor.half = fadeHalf;
              const auto ours = alike(targetSegment.data(), centre);
              anchor.reach = handover::reach(ours.first, ours.second, splicealign::kMaxLagSamples,
                                             kMaxPeriodLag);
              anchor.need = std::min(loudness(existingSamples, centre, fadeHalf),
                                     loudness(targetSegment.data(), centre, fadeHalf));
              return anchor;
            };
            std::vector<Anchor> met; // where the render meets something
            if (auto left = edge(leftCenter, fadeLeft); left.against != nullptr) {
              left.kind = "left";
              left.renderLies = 1;
              met.push_back(left);
            }
            if (handoversChecked)
              for (const auto &span : handover::spans(renderShare, std::max(0, firstSample), lastSample)) {
                const int centre = (span.from + span.to) / 2;
                const int half = std::max(32, (span.to - span.from) / 2);
                // What the check below would call out of phase is lined up:
                // a voice on one side at least, and the two alike at some
                // shift. Noise against noise has nothing to line up.
                const auto m = handover::measure(synthGained.data(), recordedHeard.data(), renderShare,
                                                 samplesToWrite, span, formantSampleRate, kMaxPeriodLag);
                const auto passedOver = [&](const char *why) {
                  if (std::getenv("PITCHNET_HANDOVER_LOG") != nullptr)
                    std::fprintf(stderr,
                                 "ANCHOR %.4f s handover not lined up (%s): agree %+.2f best %+.2f at %+d; render %.1f dB "
                                 "periodic %.2f / %.0f, recording %.1f dB periodic %.2f / %.0f\n",
                                 (startSample + centre) / static_cast<double>(formantSampleRate), why, m.agreement, m.best,
                                 m.bestLag, m.renderDb, m.renderPeriodic, m.renderPeriod, m.recordedDb, m.recordedPeriodic,
                                 m.recordedPeriod);
                };
                if (std::max(m.renderPeriodic, m.recordedPeriodic) < kVoiceAlike || m.best < kAlignable) {
                  passedOver(m.best < kAlignable ? "alike at no shift" : "no voice");
                  continue;
                }
                // Nor has one that is not heard: the quieter of the two under
                // kHeardDb leaves no notch to hear, and its shift is carried
                // by everything the stretch holds before the next anchor - a
                // closure at -68 dB moved the "da" a second before it 5.4 ms
                // off the recording's (晚餐歌 at 81.49 s, once the bursts'
                // handovers were lined up as well).
                if (!handover::bothHeard(m) && std::getenv("PITCHNET_ANCHOR_UNHEARD") == nullptr) {
                  passedOver("not heard");
                  continue;
                }
                Anchor anchor{centre, {}};
                anchor.against = recordedHeard.data();
                anchor.render = &synthGained;
                anchor.hilbert = &synthHilbert;
                anchor.half = half;
                anchor.reach = handover::reach(m.renderPeriodic, m.renderPeriod,
                                               splicealign::kMaxLagSamples, kMaxPeriodLag);
                anchor.need = std::min(m.renderDb, m.recordedDb);
                anchor.kind = "handover";
                anchor.renderLies = span.renderComesIn ? 1 : -1;
                met.push_back(anchor);
              }
            if (auto right = edge(rightCenter, fadeRight); right.against != nullptr) {
              right.kind = "right";
              right.renderLies = -1;
              met.push_back(right);
            }
            // Between two anchors the shift and the angle glide, and a glide
            // is a change of pitch: a sample of shift over n samples is 1/n
            // of the pitch, a turn of the angle over a second is 1 Hz on
            // every partial. That is heard only where the render is: between
            // two stretches of it (the recording kept in between) the shift
            // is free, so each stretch is lined up on its own - a render
            // lower than the recording by 0.1 semitone falls behind it by a
            // period every 170, and no one shift fits two notes.
            //
            // Within a stretch the glide is held to kMostGlide and
            // kMostTurnHz, and its anchors are placed loudest first: each
            // takes, within what those placed before it allow, the shift and
            // angle that agree best with what it meets, and of the shifts
            // that agree as well (in a voice, every period further) the one
            // nearest its neighbour's. Checked against the sound itself, not
            // by the pitch curve's period, which lies between the two where
            // fry meets the voice (六等星 at 78.54 s: the curve 164 samples,
            // the render 123, and a shift by "a period" left the render a
            // third of a period off the recording - a notch the user heard,
            // 2026-12-13). Where what is allowed is too little (a stretch
            // shorter than some 50 periods can need more), the quieter
            // handover gives way, and the check below reports it.
            constexpr double kPi = 3.14159265358979323846;
            constexpr double kMostGlide = 0.01; // 17 cents
            constexpr double kMostTurnHz = 4.0;
            constexpr double kAsGood = 0.03;
            constexpr float kRenderHeard = 0.02f;
            const auto oneStretch = [&](int a, int b) {
              for (int i = std::min(a, b); i <= std::max(a, b); ++i)
                if (renderShare[static_cast<size_t>(i)] <= kRenderHeard)
                  return false;
              return true;
            };
            // Lined up, heard, and looked at again by the check's own measure:
            // what is lined up is decided on the render as it is made, and the
            // check below measures it where the anchors around it have put
            // it. A handover just under a voice by the one (how like itself
            // a period on: 0.46, 六等星 at 79.88 s, every note lowered 0.1)
            // was a voice by the other (0.51), left as rendered and reported
            // out of phase at -26 dB, the two alike at +0.84 a fifth of a
            // period off. So what the check would report out of phase with
            // nothing lined up there is lined up too, and the whole placed
            // again (SYNTH_RULES 15; at most kRounds times: every round adds
            // an anchor or is the last).
            constexpr int kRounds = 4;
            std::vector<Anchor> anchors;
            for (int round = 0;; ++round) {
            for (auto &anchor : met)
              anchor.placed = false;
            {
              std::vector<size_t> order(met.size());
              std::iota(order.begin(), order.end(), size_t{0});
              std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
                return met[a].need > met[b].need;
              });
              const double turnPerSample = 2.0 * kPi * kMostTurnHz / formantSampleRate;
              for (const size_t k : order) {
                auto &anchor = met[k];
                double lagLow = -1.0e12, lagHigh = 1.0e12, angleLow = -1.0e12, angleHigh = 1.0e12;
                double nearLag = 0.0, nearAngle = 0.0;
                int nearest = std::numeric_limits<int>::max();
                for (const auto &other : met) {
                  if (!other.placed || !oneStretch(other.at, anchor.at))
                    continue;
                  const int distance = std::abs(other.at - anchor.at);
                  lagLow = std::max(lagLow, other.alignment.lag - kMostGlide * distance);
                  lagHigh = std::min(lagHigh, other.alignment.lag + kMostGlide * distance);
                  angleLow = std::max(angleLow, other.alignment.angle - turnPerSample * distance);
                  angleHigh = std::min(angleHigh, other.alignment.angle + turnPerSample * distance);
                  if (distance < nearest) {
                    nearest = distance;
                    nearLag = other.alignment.lag;
                    nearAngle = other.alignment.angle;
                  }
                }
                if (lagLow > lagHigh) // two placed anchors that leave nothing between them
                  lagLow = lagHigh = nearLag;
                if (angleLow > angleHigh)
                  angleLow = angleHigh = nearAngle;
                // Its reach either side of the neighbour's holds one of the
                // shifts that agree; never past what the render reaches.
                lagLow = std::clamp(std::max(lagLow, nearLag - anchor.reach), -double(kMaxPeriodLag), double(kMaxPeriodLag));
                lagHigh = std::clamp(std::min(lagHigh, nearLag + anchor.reach), lagLow, double(kMaxPeriodLag));
                const auto found = handover::fit(anchor.against, anchor.render->data(), anchor.hilbert->data(),
                                                 samplesToWrite, anchor.at, anchor.half, lagLow, lagHigh,
                                                 angleLow, angleHigh, nearLag, nearAngle, kAsGood,
                                                 std::getenv("PITCHNET_FIT_LEVEL_BLIND") != nullptr);
                if (std::getenv("PITCHNET_HANDOVER_LOG") != nullptr) {
                  const auto freely = handover::fit(anchor.against, anchor.render->data(), anchor.hilbert->data(),
                                                    samplesToWrite, anchor.at, anchor.half, -anchor.reach,
                                                    anchor.reach, -1.0e12, 1.0e12, 0.0, 0.0, kAsGood);
                  std::fprintf(stderr,
                               "ANCHOR %.4f s %s need %.1f dB: free lag %+.1f angle %+.2f agree %+.2f; "
                               "allowed %+.1f..%+.1f; placed lag %+.1f angle %+.2f agree %+.2f\n",
                               (startSample + anchor.at) / static_cast<double>(formantSampleRate), anchor.kind,
                               anchor.need, freely.lag, freely.angle, freely.score, lagLow, lagHigh,
                               found.lag, found.angle, found.score);
                }
                anchor.alignment = {found.lag, found.angle};
                anchor.placed = true;
              }
            }
            // What the glide runs through: each stretch of render holds its
            // first anchor's shift up to it and its last one's after it (one
            // with none is left as rendered), so nothing glides where the
            // render is heard but between two anchors of one stretch.
            anchors.clear();
            std::sort(met.begin(), met.end(), [](const Anchor &a, const Anchor &b) { return a.at < b.at; });
            {
              size_t next = 0;
              int sample = std::max(0, firstSample);
              while (sample < lastSample) {
                if (renderShare[static_cast<size_t>(sample)] <= kRenderHeard) {
                  ++sample;
                  continue;
                }
                const int from = sample;
                while (sample < lastSample && renderShare[static_cast<size_t>(sample)] > kRenderHeard)
                  ++sample;
                const int to = sample - 1;
                while (next < met.size() && met[next].at < from)
                  ++next;
                size_t last = next;
                while (last < met.size() && met[last].at <= to)
                  ++last;
                Anchor hold{from, next < last ? met[next].alignment : splicealign::Alignment{}};
                anchors.push_back(hold);
                for (size_t k = next; k < last; ++k)
                  anchors.push_back(met[k]);
                hold.at = to;
                hold.alignment = next < last ? met[last - 1].alignment : splicealign::Alignment{};
                anchors.push_back(hold);
                next = last;
              }
              if (anchors.size() < 2) {
                anchors.clear();
                anchors.push_back({std::max(0, firstSample), {}});
                anchors.push_back({lastSample, {}});
              }
            }
            if (!spliceAligned)
              for (auto &anchor : anchors)
                anchor.alignment = {};
            size_t segment = 0;
            for (int sample = firstSample; sample < lastSample; ++sample) {
              while (segment + 2 < anchors.size() && sample >= anchors[segment + 1].at)
                ++segment;
              const auto &from = anchors[segment];
              const auto &to = anchors[segment + 1];
              const double t = std::clamp(
                  static_cast<double>(sample - from.at) / std::max(1, to.at - from.at),
                  0.0, 1.0);
              const splicealign::Alignment at{
                  from.alignment.lag + t * (to.alignment.lag - from.alignment.lag),
                  from.alignment.angle + t * (to.alignment.angle - from.alignment.angle)};
              heardRender[static_cast<size_t>(sample)] =
                  splicealign::sample(synthGained, synthHilbert, sample, at);
              committed[static_cast<size_t>(sample)] =
                  renderShare[static_cast<size_t>(sample)] * heardRender[static_cast<size_t>(sample)] +
                  keptOriginal[static_cast<size_t>(sample)];
            }
            if (!handoversChecked || round + 1 >= kRounds || std::getenv("PITCHNET_ANCHORS_ONCE") != nullptr)
              break;
            bool more = false;
            for (const auto &span : handover::spans(renderShare, std::max(0, firstSample), lastSample)) {
              const int centre = (span.from + span.to) / 2;
              bool linedUp = false;
              for (const auto &anchor : met)
                linedUp = linedUp || (anchor.at == centre && anchor.against == recordedHeard.data());
              if (linedUp)
                continue;
              const auto m = handover::measure(heardRender.data(), recordedHeard.data(), renderShare, samplesToWrite,
                                               span, formantSampleRate, formantSampleRate / 140);
              if (!handover::verdict(m).outOfPhase)
                continue;
              Anchor anchor{centre, {}};
              anchor.against = recordedHeard.data();
              anchor.render = &synthGained;
              anchor.hilbert = &synthHilbert;
              anchor.half = std::max(32, (span.to - span.from) / 2);
              anchor.reach = handover::reach(m.renderPeriodic, m.renderPeriod,
                                             splicealign::kMaxLagSamples, kMaxPeriodLag);
              anchor.need = std::min(m.renderDb, m.recordedDb);
              anchor.kind = "handover";
              anchor.renderLies = span.renderComesIn ? 1 : -1;
              met.push_back(anchor);
              more = true;
              if (std::getenv("PITCHNET_HANDOVER_LOG") != nullptr)
                std::fprintf(stderr, "ANCHOR %.4f s handover lined up after all: agree %+.2f best %+.2f at %+d\n",
                             (startSample + centre) / static_cast<double>(formantSampleRate), m.agreement, m.best, m.bestLag);
            }
            if (!more)
              break;
            }
            if (journalOn)
              for (size_t k = 0; k < anchors.size(); ++k)
                journalSplices.push_back({startSample + anchors[k].at, anchors[k].kind,
                                          anchors[k].alignment.lag, anchors[k].alignment.angle});

            // What one shift and one angle leave between the two is taken up
            // partial by partial (HandoverPartials.h): the loudest handover
            // first, each within the render that is its own - heard alone,
            // and not already turned for another. Kept only where the
            // handover then agrees better by the check's own measure (by
            // more than kAsGood: within that, two alignments are as good as
            // each other) and is judged no worse: measured first as the two
            // are around it, and
            // where that does not hold (they are something else either side),
            // on what is mixed alone.
            if (spliceAligned && handoversChecked && std::getenv("PITCHNET_HANDOVER_ONE_ANGLE") == nullptr) {
              constexpr float kRenderAlone = 0.98f;
              std::vector<char> turned(static_cast<size_t>(samplesToWrite), 0);
              std::vector<size_t> order(met.size());
              std::iota(order.begin(), order.end(), size_t{0});
              std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
                return met[a].need > met[b].need;
              });
              std::vector<float> edgeShare, mixing, before;
              for (const size_t k : order) {
                const auto &anchor = met[k];
                if (!anchor.placed || anchor.against == nullptr || anchor.renderLies == 0)
                  continue;
                const handover::Span span{std::max(0, anchor.at - anchor.half),
                                          std::min(samplesToWrite - 1, anchor.at + anchor.half),
                                          anchor.renderLies > 0};
                if (span.to - span.from < 2)
                  continue;
                // How the two are mixed there. At the edge of what is
                // rendered again that is the fade into what was there, and
                // the render is heard with whatever is kept under it: alone
                // there, or left be.
                const std::vector<float> *share = &renderShare;
                if (anchor.against == existingSamples) {
                  if (renderShare[static_cast<size_t>(std::clamp(anchor.at, 0, samplesToWrite - 1))] < kRenderAlone)
                    continue;
                  edgeShare.assign(static_cast<size_t>(samplesToWrite), 1.0f);
                  for (int i = span.from; i < span.to; ++i) {
                    const float t = static_cast<float>(i - span.from) / static_cast<float>(span.to - span.from);
                    edgeShare[static_cast<size_t>(i)] = smoothstep(anchor.renderLies > 0 ? t : 1.0f - t);
                  }
                  share = &edgeShare;
                }
                // From where the render is heard alone: the handover's own
                // end is where its share has only begun to fall.
                int edge = anchor.renderLies < 0 ? span.from : span.to;
                const int far = anchor.renderLies < 0 ? span.to : span.from;
                for (int step = 0; step < anchor.half && edge > 0 && edge < samplesToWrite - 1 &&
                                   renderShare[static_cast<size_t>(edge)] < kRenderAlone;
                     ++step)
                  edge += anchor.renderLies;
                const auto was = handover::measure(heardRender.data(), anchor.against, *share,
                                                   samplesToWrite, span, formantSampleRate, kMaxPeriodLag);
                if (std::min(was.renderPeriodic, was.recordedPeriodic) < kVoiceAlike || !handover::bothHeard(was))
                  continue;
                // The partials of one sound, lined up as far as a shift can:
                // where the two are out of level they are not the same sound
                // (少女レイ at 46.88 s, periods of 122 and 132 samples), and
                // where a shift would gain (kToGain: this handover gave way
                // to a louder one, 六等星 at 40.73 s, two periods off) there
                // is no alignment for anything to be left of.
                if (handover::verdict(was).outOfLevel || was.best - was.agreement >= handover::kToGain)
                  continue;
                // Nor are they one sound with two periods.
                if (!handoverpartials::onePeriod(was.renderPeriod, was.recordedPeriod))
                  continue;
                int room = 0;
                for (int i = edge; i >= std::max(0, firstSample) && i < lastSample; i += anchor.renderLies) {
                  if (renderShare[static_cast<size_t>(i)] < kRenderAlone || turned[static_cast<size_t>(i)])
                    break;
                  ++room;
                }
                const int low = std::max(0, anchor.renderLies < 0 ? edge - room : std::min(edge, far));
                const int high = std::min(samplesToWrite, anchor.renderLies < 0 ? std::max(edge, far) : edge + room);
                if (high <= low)
                  continue;
                before.assign(heardRender.begin() + low, heardRender.begin() + high);
                const double period = 0.5 * (was.renderPeriod + was.recordedPeriod);
                const auto wasJudged = handover::verdict(was);
                int reach = 0;
                const char *by = "";
                handover::Measure now;
                for (const bool mixedOnly : {false, true}) {
                  if (mixedOnly) {
                    mixing.assign(static_cast<size_t>(samplesToWrite), 0.0f);
                    for (int i = span.from; i < span.to; ++i) {
                      const float s = (*share)[static_cast<size_t>(i)];
                      mixing[static_cast<size_t>(i)] = std::sqrt(std::max(0.0f, 4.0f * s * (1.0f - s)));
                    }
                  }
                  const auto residual = handoverpartials::measure(anchor.against, heardRender.data(), samplesToWrite,
                                                                  span.from, span.to, period,
                                                                  mixedOnly ? mixing.data() : nullptr);
                  bool stopped = false;
                  reach = handoverpartials::apply(heardRender, residual, edge, far, anchor.renderLies, room,
                                                  formantSampleRate, kMostGlide, kMostTurnHz,
                                                  capturedCancelFlag.get(), &stopped);
                  if (stopped) {
                    if (currentJobId == jobId.load()) {
                      isBusy = false;
                      if (onComplete)
                        juce::MessageManager::callAsync([onComplete]() { onComplete(false); });
                    }
                    return;
                  }
                  if (reach <= 0)
                    continue;
                  now = handover::measure(heardRender.data(), anchor.against, *share, samplesToWrite, span,
                                          formantSampleRate, kMaxPeriodLag);
                  const auto judged = handover::verdict(now);
                  if (now.agreement > was.agreement + kAsGood && (wasJudged.outOfLevel || !judged.outOfLevel) &&
                      (wasJudged.outOfPhase || !judged.outOfPhase)) {
                    by = mixedOnly ? "what is mixed" : "around";
                    break;
                  }
                  std::copy(before.begin(), before.end(), heardRender.begin() + low);
                  reach = 0;
                }
                if (reach <= 0)
                  continue;
                for (int i = low; i < high; ++i) {
                  turned[static_cast<size_t>(i)] = 1;
                  committed[static_cast<size_t>(i)] =
                      renderShare[static_cast<size_t>(i)] * heardRender[static_cast<size_t>(i)] +
                      keptOriginal[static_cast<size_t>(i)];
                }
                if (std::getenv("PITCHNET_HANDOVER_LOG") != nullptr)
                  std::fprintf(stderr, "PARTIALS %.4f s %s: agree %+.2f -> %+.2f measured %s, room %d, turned %d samples\n",
                               (startSample + anchor.at) / static_cast<double>(formantSampleRate), anchor.kind,
                               was.agreement, now.agreement, by, room, reach);
              }
            }

            for (int sample = firstSample; sample < lastSample; ++sample) {
              float leftBlend = 1.0f;
              if (fadeLeft && sample < leftFadeEnd)
                leftBlend = smoothstep(
                    static_cast<float>(sample - leftFadeStart) /
                    static_cast<float>(2 * fadeHalf));

              float rightBlend = 1.0f;
              if (fadeRight && sample >= rightFadeStart)
                rightBlend = smoothstep(
                    static_cast<float>(rightFadeEnd - sample) /
                    static_cast<float>(2 * fadeHalf));

              const float blend = std::min(leftBlend, rightBlend);
              auto &mask = commitMask[static_cast<size_t>(sample)];
              mask = std::max(mask, blend);
            }
          }

          // Debug: the parts of a handover, as raw float32 (render as heard,
          // what it meets, the render's share, their sum), 150 ms either side
          // of PITCHNET_HANDOVER_DUMP seconds, into PITCHNET_HANDOVER_DUMP_TO.
          if (const char *dumpAt = std::getenv("PITCHNET_HANDOVER_DUMP"))
            if (const char *dumpTo = std::getenv("PITCHNET_HANDOVER_DUMP_TO")) {
              const int centre = static_cast<int>(std::atof(dumpAt) * formantSampleRate) - static_cast<int>(startSample);
              const int half = static_cast<int>(0.15 * formantSampleRate);
              if (centre - half >= 0 && centre + half < samplesToWrite &&
                  commitMask[static_cast<size_t>(centre)] > 0.0f)
                if (FILE *file = std::fopen(dumpTo, "wb")) {
                  for (const auto *part : {&heardRender, &recordedHeard, &renderShare, &committed})
                    std::fwrite(part->data() + (centre - half), sizeof(float), static_cast<size_t>(2 * half), file);
                  std::fclose(file);
                  std::fprintf(stderr, "DUMP %d Hz, %d samples a part\n", static_cast<int>(formantSampleRate), 2 * half);
                }
            }

          // The check itself, on what is about to be written: every handover
          // measured as it is heard, and one still out of level or out of
          // phase goes into the debug journal (and, with
          // PITCHNET_HANDOVER_LOG=1, every one is printed).
          if (handoversChecked) {
            const bool printed = std::getenv("PITCHNET_HANDOVER_LOG") != nullptr;
            for (const auto &span : handover::spans(renderShare, 0, samplesToWrite)) {
              const int centre = (span.from + span.to) / 2;
              if (commitMask[static_cast<size_t>(centre)] <= 0.0f)
                continue;
              const auto m = handover::measure(heardRender.data(), recordedHeard.data(), renderShare,
                                               samplesToWrite, span, formantSampleRate,
                                               formantSampleRate / 140);
              const auto verdict = handover::verdict(m);
              if (journalOn && !verdict.ok())
                journalSplices.push_back({startSample + centre,
                                          verdict.outOfPhase ? "handover out of phase"
                                                             : "handover out of level",
                                          static_cast<double>(m.bestLag), m.agreement});
              if (printed)
                std::fprintf(stderr,
                             "HANDOVER %.4f s %s %.1f ms: agree %+.2f best %+.2f at %+d; render %.1f dB "
                             "(low %.1f, periodic %.2f / %.0f), recording %.1f dB (low %.1f, periodic %.2f / %.0f) -> %s\n",
                             (startSample + centre) / static_cast<double>(formantSampleRate),
                             span.renderComesIn ? "in " : "out",
                             (span.to - span.from) * 1000.0 / formantSampleRate, m.agreement, m.best,
                             m.bestLag, m.renderDb, m.renderLowDb, m.renderPeriodic, m.renderPeriod,
                             m.recordedDb, m.recordedLowDb, m.recordedPeriodic, m.recordedPeriod,
                             verdict.ok() ? "ok" : verdict.outOfPhase && verdict.outOfLevel ? "PHASE LEVEL"
                                                 : verdict.outOfPhase ? "PHASE" : "LEVEL");
            }
          }

          // Spec Q12, "vocoder + recorded highs" (after the tone matching
          // just below): with one such note in the pass, the band above
          // 10 kHz of all that is written comes from the recording as the
          // warp layer laid it out (with the same gain), except over the
          // notes that keep their own highs (ownHighsFrames), faded out and
          // in over 10 ms at their edges. Done last, on what is about to be written: the splice
          // alignment moves and rotates the render where it meets the
          // recording, and highs put back before it were carried along (the
          // notes next to an unedited one came out 2.5 dB down above 11 kHz
          // and unrelated to the recording there).
          // Tone matching (ToneMatch.h, docs/spec/vocoder-tone.md section 5):
          // each frame's envelope back to the recording's at the same time,
          // before the highs are put back (the gain fades out by 10 kHz).
          // Not under a formant edit (the note's or the whole project's):
          // that envelope is meant to differ from the recording's.
          {
            const int total = static_cast<int>(committed.size());
            std::vector<float> recorded(committed.size(), 0.0f);
            for (int i = 0; i < total; ++i)
              recorded[static_cast<size_t>(i)] =
                  originalSegment[static_cast<size_t>(i)] * sampleGain[static_cast<size_t>(i)];
            std::vector<float> share(committed.size(), 1.0f);
            for (int i = 0; i < total; ++i) {
              const auto frame = static_cast<size_t>(i / hopSize);
              if (frame < formantShifts.size() && std::abs(formantShifts[frame]) > 0.001f)
                share[static_cast<size_t>(i)] = 0.0f;
            }
            if (!tonematch::match(committed, recorded, share, formantF0, toneRecordedHz, hopSize,
                                  formantSampleRate, capturedCancelFlag.get(), tonematch::kLimitDb,
                                  highsCrossoverHz)) {
              if (currentJobId == jobId.load()) {
                isBusy = false;
                if (onComplete)
                  juce::MessageManager::callAsync([onComplete]() { onComplete(false); });
              }
              return;
            }
          }

          if (!recordedHighsFrames.empty()) {
            const int total = static_cast<int>(committed.size());
            std::vector<float> recorded(committed.size(), 0.0f);
            for (int i = 0; i < total; ++i)
              recorded[static_cast<size_t>(i)] =
                  originalSegment[static_cast<size_t>(i)] * sampleGain[static_cast<size_t>(i)];
            const auto share = highband::outside(ownHighsFrames, capturedStartFrame, total,
                                                 hopSize, std::max(1, formantSampleRate / 100));
            // The crossover comes down from the track's while the voice under
            // it has no pitch (PitchlessBands.h): a note dying away into its
            // breath. PITCHNET_HIGHS_FIXED keeps the track's throughout (what
            // it was up to SYNTH_RULES 10).
            std::vector<float> crossovers;
            if (std::getenv("PITCHNET_HIGHS_FIXED") == nullptr)
              crossovers = pitchless::crossovers(recorded, formantSampleRate, highsCrossoverHz,
                                                 capturedCancelFlag.get());
            if (std::getenv("PITCHNET_HIGHS_LOG") != nullptr)
              for (size_t f = 0; f < crossovers.size(); ++f)
                if (crossovers[f] < highsCrossoverHz && share[std::min(share.size() - 1, f * pitchless::kHop)] > 0.0f)
                  std::printf("HIGHS %.4f s from %.0f Hz\n",
                              (startSample + static_cast<double>(f) * pitchless::kHop) / formantSampleRate,
                              crossovers[f]);
            if (!highband::restoreFrom(committed, recorded, share, formantSampleRate,
                                       capturedCancelFlag.get(), [&](int centre) {
                                         return pitchless::at(crossovers, centre, highsCrossoverHz);
                                       })) {
              if (currentJobId == jobId.load()) {
                isBusy = false;
                if (onComplete)
                  juce::MessageManager::callAsync([onComplete]() { onComplete(false); });
              }
              return;
            }
          }

          // A burst is the recording's from top to bottom, whichever engine
          // renders the note (BurstKeep.h): it has no pitch, the vocoder's
          // own stands a few ms from the one put back above the crossover,
          // and R3's comes with an echo ahead of it. `audio` gives way to
          // `truth` through the bursts found in `truth`, samples [from, to).
          const bool burstsPrinted = std::getenv("PITCHNET_BURST_LOG") != nullptr;
          const auto keepBursts = [&](std::vector<float> &audio, const std::vector<float> &truth,
                                      int from, int to) {
            from = std::max(0, from);
            to = std::min(to, static_cast<int>(std::min(audio.size(), truth.size())));
            if (!burstsKept || to <= from)
              return true;
            std::vector<float> mine(audio.begin() + from, audio.begin() + to);
            const std::vector<float> theirs(truth.begin() + from, truth.begin() + to);
            const auto periodAt = [&](int sample) { return recordedPeriodAt(sample + from); };
            auto bursts = burstkeep::find(theirs, formantSampleRate, periodAt);
            if (std::getenv("PITCHNET_BURST_NARROW") == nullptr)
              burstkeep::widen(bursts, mine, theirs, formantSampleRate, highsCrossoverHz, periodAt);
            std::vector<float> whole, upper;
            burstkeep::weights(bursts, static_cast<int>(mine.size()), formantSampleRate, whole, upper);
            for (size_t i = 0; i < mine.size(); ++i)
              mine[i] += whole[i] * (theirs[i] - mine[i]);
            if (!highband::restore(mine, theirs, upper, formantSampleRate, capturedCancelFlag.get(),
                                   burstkeep::kVoiceTopHz))
              return false;
            std::copy(mine.begin(), mine.end(), audio.begin() + from);
            if (burstsPrinted)
              for (const auto &burst : bursts)
                std::printf("BURST %.4f s for %.1f ms %s\n",
                            (startSample + from + burst.from) / static_cast<double>(formantSampleRate),
                            (burst.to - burst.from) * 1000.0 / formantSampleRate,
                            burst.whole ? "whole" : "above the voice");
            return true;
          };

          // What an edited vowel leaves under the sibilant after it: the
          // harmonics of the pitch it was recorded ending on go down to the
          // noise around them (BreathSibilanceProtection.h). On what is about
          // to be written, like the highs above, whichever of the render and
          // the recording it came from.
          for (const auto &span : voiceTailSpans) {
            const auto weight = breathsibilance::voiceTailWeight(
                span, capturedStartFrame, static_cast<int>(committed.size()), hopSize,
                formantSampleRate);
            if (!harmonicfloor::flatten(committed, weight, formantSampleRate, span.pitchHz,
                                        breathsibilance::kVoiceTailTopHz,
                                        capturedCancelFlag.get())) {
              if (currentJobId == jobId.load()) {
                isBusy = false;
                if (onComplete)
                  juce::MessageManager::callAsync([onComplete]() { onComplete(false); });
              }
              return;
            }
          }

          // After the tail is taken from under the sibilants: that works on
          // windows of 46 to 186 ms, and a burst inside one came out with an
          // echo ahead of it.
          {
            std::vector<float> played(committed.size(), 0.0f);
            for (size_t i = 0; i < played.size() && i < playedSegment.size(); ++i)
              played[i] = playedSegment[i] * sampleGain[i];
            if (!keepBursts(committed, played, 0, static_cast<int>(committed.size()))) {
              if (currentJobId == jobId.load()) {
                isBusy = false;
                if (onComplete)
                  juce::MessageManager::callAsync([onComplete]() { onComplete(false); });
              }
              return;
            }
          }

          // The composite as it was before this pass wrote (debug recording).
          std::vector<float> journalBefore;
          if (journalOn && audioData.waveform.getNumChannels() > 0)
            journalBefore.assign(audioData.waveform.getReadPointer(0, startSample),
                                 audioData.waveform.getReadPointer(0, startSample) + samplesToWrite);

          for (int channel = 0; channel < audioData.waveform.getNumChannels();
               ++channel) {
            auto *destination =
                audioData.waveform.getWritePointer(channel, startSample);
            for (int sample = 0; sample < samplesToWrite; ++sample) {
              const float blend = commitMask[static_cast<size_t>(sample)];
              if (blend <= 0.0f)
                continue;
              const float current = destination[sample];
              const float rendered = committed[static_cast<size_t>(sample)];
              destination[sample] = current + blend * (rendered - current);
            }
          }

          // What an edited vowel leaves under the sibilant after it, where
          // the run lies past what this pass wrote - in the next note, which
          // may not be edited at all: taken from the composite as it stands
          // there. The commit ranges stay the edited notes' own, so the
          // splices and their alignment are where they were.
          for (const auto &span : voiceTailSpans) {
            auto weight = breathsibilance::voiceTailWeight(
                span, capturedStartFrame, samplesToWrite, hopSize, formantSampleRate);
            bool any = false;
            for (int sample = 0; sample < samplesToWrite; ++sample) {
              auto &w = weight[static_cast<size_t>(sample)];
              w *= 1.0f - std::clamp(commitMask[static_cast<size_t>(sample)], 0.0f, 1.0f);
              any = any || w > 0.0f;
            }
            if (!any)
              continue;
            std::vector<float> standing(static_cast<size_t>(samplesToWrite));
            for (int channel = 0; channel < audioData.waveform.getNumChannels(); ++channel) {
              auto *destination = audioData.waveform.getWritePointer(channel, startSample);
              std::copy(destination, destination + samplesToWrite, standing.begin());
              const std::vector<float> stood = standing;
              if (!harmonicfloor::flatten(standing, weight, formantSampleRate, span.pitchHz,
                                          breathsibilance::kVoiceTailTopHz))
                break;
              // The bursts in the run stay as they stood (see above).
              int firstWeighted = samplesToWrite, lastWeighted = -1;
              for (int sample = 0; sample < samplesToWrite; ++sample)
                if (weight[static_cast<size_t>(sample)] > 0.0f) {
                  firstWeighted = std::min(firstWeighted, sample);
                  lastWeighted = sample;
                }
              if (!keepBursts(standing, stood, firstWeighted - formantSampleRate / 10,
                              lastWeighted + formantSampleRate / 10))
                break;
              for (int sample = 0; sample < samplesToWrite; ++sample)
                if (weight[static_cast<size_t>(sample)] > 0.0f)
                  destination[sample] = standing[static_cast<size_t>(sample)];
            }
          }

          // Exact restore next to unedited audio.
          //
          // Reverting a note (undo or Restore) copies the original into its
          // body, but the splices above still crossfade each edge between the
          // original, this pass's render and whatever the composite already
          // held - which includes the reverted edit's own earlier crossfade.
          // So a revert never gave back the original around the edges, and
          // every edit/revert cycle left slightly different audio there (up to
          // -21 dBFS in an A/B of two identical edit/undo exports).
          //
          // Where no edited audio is nearby, the composite around the note
          // should simply be the original, so copy it sample for sample over
          // the note and past each such edge far enough to cover any earlier
          // splice. A straight copy, not a blend: blending with weight 1.0 is
          // not bit-exact in float. Edges next to edited audio keep their
          // crossfade; there the body is still copied up to where it starts.
          //
          // Timing patches protect only their own samples (including fades).
          // A global formant shift still means no note is neutral.
          {
            // Covers the widest splice any version has written past a note
            // edge: commit fade (512 before, 384 now) + 128 search, and the
            // reset fade 256 + 128 search.
            constexpr int kExactRestoreReachSamples = 2 * 512;
            static_assert(kExactRestoreReachSamples >=
                              kCommitFadeHalfSamples + kSpliceSearchRadiusSamples,
                          "exact restore must cover the commit splice");
            static_assert(kExactRestoreReachSamples >=
                              kResetFadeHalfSamples +
                                  kResetSpliceSearchRadiusSamples,
                          "exact restore must cover the reset splice");

            const auto &original = warp::reference(audioData);
            const int originalSamples = original.getNumSamples();
            if (!hasGlobalFormant && !resetSpans.empty() && originalSamples > 0 &&
                original.getNumChannels() > 0) {
              std::vector<OriginalWaveformRestore::Range> timingProtectedRanges;
              // A breath with its level changed is not pristine either; its
              // gain curve is smoothed 128 samples past its ends.
              for (const auto &region : breathRegions)
                timingProtectedRanges.push_back({region.start - 128,
                                                 region.end + 128});
              // Nor is a run an edited vowel's tail was taken from under.
              for (const auto &span : voiceTailSpans) {
                const int reach = hopSize;
                timingProtectedRanges.push_back(
                    {startSample + (span.from - capturedStartFrame) * hopSize - reach,
                     startSample + (span.to - capturedStartFrame) * hopSize + reach});
              }
              const auto &allNotes = capturedProject->getNotes();

              // True if audio of an edited note (current edit, or rendered
              // audio still in the composite) can reach [absStart, absEnd).
              // Notes being reverted in this pass are excluded: their
              // renderedEdit flag is only cleared after this block.
              auto editedAudioNear = [&](int absStart, int absEnd) {
                for (const auto &note : allNotes) {
                  if (note.isRest())
                    continue;
                  const bool neutral = neutralForRender(note, capturedProject->getAudioData());
                  if (note.isDirty() && neutral)
                    continue;
                  if (neutral && !note.hasRenderedEdit())
                    continue;
                  // Where the note plays and where its render was written:
                  // timeline frames. Its frames in the recording are not a
                  // place in the composite (WarpLayer.h); counted here, a
                  // note the warp had moved reached notes it does not
                  // touch, the copy below then stopped 1024 samples short
                  // of a restored note's end, and what the pass had left
                  // there met it with a step (煙幕 at 229.9 s stretched
                  // 0.80x: 0.059 between two samples, heard as a click).
                  const int first = std::min(note.getStartFrame(),
                                             note.getRenderedStartFrame());
                  const int last = std::max(note.getEndFrame(),
                                            note.getRenderedEndFrame());
                  const int footprintStart =
                      first * hopSize - kExactRestoreReachSamples;
                  const int footprintEnd =
                      last * hopSize + kExactRestoreReachSamples;
                  if (footprintStart < absEnd && footprintEnd > absStart)
                    return true;
                }
                return false;
              };

              const int writeLimit =
                  std::min(samplesToWrite, originalSamples - startSample);
              for (const auto &span : resetSpans) {
                const int absStart = startSample + span.startSample;
                const int absEnd = startSample + span.endSample;
                const bool leftExact = !editedAudioNear(
                    absStart - kExactRestoreReachSamples, absStart);
                const bool rightExact = !editedAudioNear(
                    absEnd, absEnd + kExactRestoreReachSamples);

                const int copyStart = std::max(
                    0, leftExact ? span.startSample - kExactRestoreReachSamples
                                 : span.startSample + kExactRestoreReachSamples);
                const int copyEnd = std::min(
                    writeLimit, rightExact
                                    ? span.endSample + kExactRestoreReachSamples
                                    : span.endSample - kExactRestoreReachSamples);
                if (copyEnd <= copyStart)
                  continue;

                for (int channel = 0;
                     channel < audioData.waveform.getNumChannels(); ++channel) {
                  const int sourceChannel =
                      std::min(channel, original.getNumChannels() - 1);
                  OriginalWaveformRestore::copy(
                      audioData.waveform.getWritePointer(channel),
                      original.getReadPointer(sourceChannel),
                      startSample + copyStart, startSample + copyEnd,
                      timingProtectedRanges);
                }
              }
            }
          }

          // Debug recording: what this pass changed in the composite, with a
          // little around it, before and after.
          if (journalOn && !journalBefore.empty()) {
            const float *after = audioData.waveform.getReadPointer(0, startSample);
            int first = -1, last = -1;
            for (int i = 0; i < samplesToWrite; ++i)
              if (after[i] != journalBefore[static_cast<size_t>(i)]) {
                if (first < 0)
                  first = i;
                last = i;
              }
            debugjournal::Entry entry;
            entry.name = "render pass";
            entry.detail = journalDetail;
            entry.splices = std::move(journalSplices);
            if (first >= 0) {
              constexpr int kAround = 2048;
              first = std::max(0, first - kAround);
              last = std::min(samplesToWrite - 1, last + kAround);
              entry.audioStart = startSample + first;
              entry.audioBefore.assign(journalBefore.begin() + first, journalBefore.begin() + last + 1);
              entry.audioAfter.assign(after + first, after + last + 1);
            } else {
              entry.detail += "; wrote nothing";
            }
            capturedProject->getDebugJournal().recordRender(std::move(entry));
          }

          // Persist only semantic render state. Previously this loop stored a
          // copy of the rendered samples on every note; the composite waveform
          // is now authoritative, while this flag keeps adjacency selection and
          // project edit detection independent of audio caches.
          const bool hasF0DirtyRange = f0DirtyStart >= 0 && f0DirtyEnd >= 0;
          auto overlapsF0DirtyRange = [&](const Note &note) {
            return hasF0DirtyRange && note.getStartFrame() < f0DirtyEnd &&
                   note.getEndFrame() > f0DirtyStart;
          };
          auto isCommitAnchor = [&](const Note &note) {
            if (note.isRest())
              return false;
            if (note.isDirty())
              return true;

            // F0-range edits may not mark a specific note dirty. In that case,
            // notes overlapping the F0 dirty range are the edited anchors.
            return !hasDirtyNoteAnchors && overlapsF0DirtyRange(note);
          };

          auto &notes = capturedProject->getNotes();
          for (auto &note : notes) {
            if (note.isRest())
              continue;

            const int noteStart = note.getStartFrame();
            const int noteEnd = note.getEndFrame();
            const int overlapStart = std::max(capturedStartFrame, noteStart);
            const int overlapEnd = std::min(capturedEndFrame, noteEnd);
            if (overlapEnd <= overlapStart)
              continue;

            const bool isF0Anchor =
                !hasDirtyNoteAnchors && overlapsF0DirtyRange(note);
            if (!isCommitAnchor(note))
              continue;

            const bool isNeutralReset =
                !hasGlobalFormant && note.isDirty() && neutralForRender(note, capturedProject->getAudioData()) &&
                !isF0Anchor;
            note.setRenderedEdit(!isNeutralReset);
            note.setSynthDirty(false);
          }

          LOG("synthesizeRegion: committed after " + elapsedText());
          isBusy = false;
          juce::MessageManager::callAsync(
              [capturedProject, onComplete, bar]() {
                bar->end();
                bar->finish();
                LOG("synthesizeRegion: bar " + juce::String(bar->timeline()));
                editclock::mark("render done");
                capturedProject->clearAllDirty();
                if (onComplete) onComplete(true);
              });
        }).detach();
      };

  // Under vocal fry kept as a word starts (FryDetector.h) the vocoder is
  // given the pitch of the voice after it, not the fry's own low one, up to
  // where the curve it sings has arrived at that voice. What it renders
  // there is not heard - the recording plays - but it reached the handover
  // still singing the fry: a low period or two past the kept frames, and the
  // tail of its own, louder fry under the crossfade. At 70 to 300 Hz that
  // was 5 to 14 dB over the recording around the handover (煙幕 at 230.4 s
  // stretched 1.10x), as strong as one pulse of the fry, and it was heard
  // as one grain more. Given the voice's pitch it meets the handover already
  // singing the voice. Unvoiced frames stay unvoiced.
  if (!usePsola && !onsetHeld.empty()) {
    for (const auto &[from, to] : onsetHeld) {
      const int arrived = fry::voiceArrivesAt(audioData.rawF0, audioData.denseF0, to);
      int firstAfter = -1;
      for (int frame = std::max(0, startFrame); frame < endFrame; ++frame) {
        const int source = warp::sourceFrameAt(audioData, frame);
        if (source < arrived)
          continue;
        if (source < arrived + 3 &&
            adjustedF0Range[static_cast<size_t>(frame - startFrame)] > 0.0f)
          firstAfter = frame;
        if (firstAfter >= 0 || source >= arrived + 3)
          break;
      }
      if (firstAfter < 0)
        continue;
      // (On the timeline the curve may still be climbing there: climbedTo.)
      int most = firstAfter;
      while (most + 1 < endFrame && warp::sourceFrameAt(audioData, most + 1) < arrived + 4)
        ++most;
      firstAfter = startFrame + fry::climbedTo(adjustedF0Range, firstAfter - startFrame, most - startFrame);
      const float pitch = adjustedF0Range[static_cast<size_t>(firstAfter - startFrame)];
      for (int frame = std::max(0, startFrame); frame < firstAfter; ++frame) {
        const int source = warp::sourceFrameAt(audioData, frame);
        auto &value = adjustedF0Range[static_cast<size_t>(frame - startFrame)];
        if (source >= from && value > 0.0f)
          value = pitch;
      }
    }
    // Before it, the voice the fry breaks out of: its pitch up to the middle
    // of the kept frames, not the curve's fall to the fry (fry::fellFrom),
    // nor the pitch of the voice after it from the first kept frame on: the
    // recording still holds the voice where the vocoder hands over to it.
    for (const auto &[from, to] : onsetHeld) {
      int firstKept = -1, endKept = endFrame, least = -1;
      for (int frame = std::max(0, startFrame); frame < endFrame; ++frame) {
        const int source = warp::sourceFrameAt(audioData, frame);
        if (least < 0 && source >= from - 4)
          least = frame;
        if (firstKept < 0 && source >= from)
          firstKept = frame;
        if (source >= to) {
          endKept = frame;
          break;
        }
      }
      if (firstKept <= startFrame || least < 0 || endKept <= firstKept)
        continue;
      const int last = firstKept - 1 - startFrame;
      if (!(adjustedF0Range[static_cast<size_t>(last)] > 0.0f))
        continue;
      const int held = fry::fellFrom(adjustedF0Range, last, least - startFrame);
      const float pitch = adjustedF0Range[static_cast<size_t>(held)];
      const int until = firstKept + (endKept - firstKept) / 2 - startFrame;
      for (int k = held + 1; k < until; ++k)
        if (adjustedF0Range[static_cast<size_t>(k)] > 0.0f)
          adjustedF0Range[static_cast<size_t>(k)] = pitch;
    }
  }

  // Debug: the pitch the vocoder is given, PITCHNET_F0_LOG="first,last" frames.
  if (const char *range = std::getenv("PITCHNET_F0_LOG")) {
    int first = 0, last = 0;
    if (std::sscanf(range, "%d,%d", &first, &last) == 2)
      for (int frame = std::max(first, startFrame); frame <= last && frame < endFrame; ++frame) {
        const float hz = adjustedF0Range[static_cast<size_t>(frame - startFrame)];
        const auto &recordedF0 = audioData.denseF0.empty() ? audioData.f0 : audioData.denseF0;
        const float was = interpolateF0(recordedF0, warp::sourceFrameAt(audioData, frame));
        std::fprintf(stderr, "F0 %d %.4f s %.3f recorded %.3f (region %d..%d)\n", frame, frame * 512.0 / 44100.0,
                     hz > 0.0f ? 69.0 + 12.0 * std::log2(hz / 440.0) : 0.0,
                     was > 0.0f ? 69.0 + 12.0 * std::log2(was / 440.0) : 0.0, startFrame, endFrame);
      }
  }

  if (usePsola) {
    psola.renderAsync(std::move(dspRequest), std::move(onRendered),
                      capturedCancelFlag);
  } else {
    // Pass the cancel flag so the worker skips stale queued jobs instead of
    // running full inference on renders a newer edit already superseded.
    vocoder->inferAsync(std::move(melRange), std::move(adjustedF0Range),
                        std::move(onRendered), capturedCancelFlag);
  }
}
