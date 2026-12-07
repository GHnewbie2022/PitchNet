#include "../Source/UI/PianoRollComponent.h"
#include "../Source/UI/PianoRoll/NoteSplitter.h"
#include "../Source/UI/PianoRoll/States/SelectHandler.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/Audio/NoteTiming.h"
#include "../Source/Audio/WarpLayer.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Undo/DragActions.h"
#include "../Source/Utils/PitchCurveProcessor.h"
#include "TestAssert.h"
#include <cstring>
#include <tuple>
#include <iostream>

static juce::MouseEvent event(PianoRollComponent& roll, juce::Point<float> point,
    int modifiers = juce::ModifierKeys::leftButtonModifier) {
  return {juce::Desktop::getInstance().getMainMouseSource(), point,
      juce::ModifierKeys(modifiers), 1.0f, 0, 0, 0, 0,
      &roll, &roll, juce::Time::getCurrentTime(), point, juce::Time::getCurrentTime(), 1, true};
}

static void initWarpedOriginalDelta(Project& project) {
  const auto& audioData = project.getAudioData();
  const int maxFrame = static_cast<int>(audioData.basePitch.size()) - 1;
  if (maxFrame < 0)
    return;
  for (auto& n : project.getNotes()) {
    const auto map = notetiming::forNote(audioData, n);
    const int sLen = n.getSrcDurationFrames();
    std::vector<float> od(static_cast<size_t>(sLen), 0.0f);
    for (int i = 0; i < sLen; ++i) {
      const int s = n.getSrcStartFrame() + i;
      const double dst = std::clamp(
          map.destinationAt(static_cast<double>(s) + 0.5) - 0.5,
          0.0, static_cast<double>(maxFrame));
      const size_t t0 = static_cast<size_t>(std::floor(dst));
      const size_t t1 = std::min(t0 + 1, static_cast<size_t>(maxFrame));
      const float frac = static_cast<float>(dst - static_cast<double>(t0));
      const float base = audioData.basePitch[t0] * (1.0f - frac) +
                         audioData.basePitch[t1] * frac;
      od[static_cast<size_t>(i)] =
          freqToMidi(audioData.denseF0[static_cast<size_t>(s)]) - base;
    }
    n.setOriginalDeltaPitch(std::move(od));
  }
}

static void warpedSplitMergeAndDeletePreservePitchCurve(PianoRollComponent& roll) {
  Project proj;
  auto& audio = proj.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.melSpectrogram.resize(100);
  audio.denseF0.assign(100, midiToFreq(55.4f));
  for (int i = 30; i < 35; ++i)
    audio.denseF0[static_cast<size_t>(i)] = midiToFreq(55.5f);
  for (int i = 35; i < 45; ++i)
    audio.denseF0[static_cast<size_t>(i)] = midiToFreq(44.0f);
  for (int i = 45; i < 62; ++i)
    audio.denseF0[static_cast<size_t>(i)] = midiToFreq(55.4f);
  audio.f0 = audio.denseF0;
  audio.voicedMask.assign(100, true);
  audio.warpMap.setLength(100.0);
  audio.warpMap.setAnchors({{30.0, 40.0}, {45.0, 60.0}, {62.0, 82.0}});

  Note target(40, 60, 55.1f);
  target.setSrcStartFrame(30);
  target.setSrcEndFrame(45);
  Note rightNeighbour(60, 82, 55.4f);
  rightNeighbour.setSrcStartFrame(45);
  rightNeighbour.setSrcEndFrame(62);
  proj.addNote(target);
  proj.addNote(rightNeighbour);
  PitchCurveProcessor::rebuildBaseFromNotes(proj);
  initWarpedOriginalDelta(proj);
  proj.getNotes()[0].setAnalysisSpans(
      {{30, 45, 55.1f, proj.getNotes()[0].getOriginalDeltaPitch()}});
  proj.getNotes()[1].setAnalysisSpans(
      {{45, 62, 55.4f, proj.getNotes()[1].getOriginalDeltaPitch()}});
  PitchCurveProcessor::rebuildBaseFromNotes(proj);
  PitchCurveProcessor::refitUntouchedCurves(proj, 0, 100);

  const auto f0Before = proj.getAudioData().f0;

  auto findNoteAt = [&](int startFrame) -> Note* {
    for (auto& n : proj.getNotes())
      if (!n.isRest() && n.getStartFrame() == startFrame)
        return &n;
    return nullptr;
  };
  auto checkRangeMatches = [&](int from, int to) {
    for (int i = from; i < to; ++i) {
      const float gotMidi = freqToMidi(proj.getAudioData().f0[static_cast<size_t>(i)]);
      const float expMidi = freqToMidi(f0Before[static_cast<size_t>(i)]);
      CHECK(std::abs(gotMidi - expMidi) < 0.02f);
    }
  };

  PitchUndoManager history;
  NoteSplitter splitter;
  splitter.setProject(&proj);
  splitter.setUndoManager(&history);

  // Split the warped note across the high/low pitch jump: zero boundary spikes.
  CHECK(splitter.splitNoteAtFrame(findNoteAt(40), 46));
  CHECK(proj.getNotes().size() == 3);
  CHECK(findNoteAt(40) != nullptr && findNoteAt(46) != nullptr && findNoteAt(60) != nullptr);
  CHECK(findNoteAt(40)->getMidiNote() > 54.0f);
  CHECK(findNoteAt(46)->getMidiNote() < 46.0f);
  checkRangeMatches(40, 82);

  history.undo();
  CHECK(proj.getNotes().size() == 2);
  checkRangeMatches(40, 82);

  history.redo();
  CHECK(proj.getNotes().size() == 3);
  checkRangeMatches(40, 82);

  // Merge the warped halves back together: zero seam or neighbour spikes.
  CHECK(splitter.mergeNotes(findNoteAt(40), findNoteAt(46)));
  CHECK(proj.getNotes().size() == 2);
  checkRangeMatches(40, 82);

  history.undo();
  CHECK(proj.getNotes().size() == 3);
  checkRangeMatches(40, 82);

  history.redo();
  CHECK(proj.getNotes().size() == 2);
  checkRangeMatches(40, 82);

  // Back to split state, then delete the low half: surviving warped neighbours keep f0.
  history.undo();
  CHECK(proj.getNotes().size() == 3);
  roll.setProject(&proj);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(false);
  proj.deselectAllNotes();
  findNoteAt(46)->setSelected(true);
  CHECK(roll.keyPressed(juce::KeyPress(juce::KeyPress::backspaceKey)));
  CHECK(proj.getNotes().size() == 2);
  CHECK(findNoteAt(46) == nullptr);
  checkRangeMatches(40, 46);
  checkRangeMatches(60, 82);

  history.undo();
  CHECK(proj.getNotes().size() == 3);
  checkRangeMatches(40, 82);

  history.redo();
  CHECK(proj.getNotes().size() == 2);
  checkRangeMatches(40, 46);
  checkRangeMatches(60, 82);

  // Editing one half then merging a warped note without an exact analysis span
  // still returns to a spike-free curve.
  history.undo();
  CHECK(proj.getNotes().size() == 3);
  findNoteAt(40)->setAnalysisSpans({});
  findNoteAt(46)->setAnalysisSpans({});
  findNoteAt(46)->setMidiNote(findNoteAt(46)->getMidiNote() + 4.0f);
  PitchCurveProcessor::rebuildBaseFromNotes(proj);
  CHECK(splitter.mergeNotes(findNoteAt(40), findNoteAt(46)));
  CHECK(proj.getNotes().size() == 2);
  checkRangeMatches(40, 82);

  roll.setUndoManager(nullptr);
}

// Three warped notes with a moving contour: left neighbour, target, right
// neighbour. Each carries its exact analysis span.
static void buildWarpedTrio(Project& proj) {
  auto& audio = proj.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.melSpectrogram.resize(120);
  audio.denseF0.assign(120, midiToFreq(57.0f));
  for (int i = 0; i < 120; ++i) {
    float midi = 57.0f + 0.4f * std::sin(0.45f * static_cast<float>(i));
    // Sung glides between notes (a few frames each), not instant jumps.
    const auto glide = [i](float at) {
      return 0.5f * (1.0f + std::tanh((static_cast<float>(i) - at) / 1.5f));
    };
    midi += 2.0f * glide(37.5f) - 3.5f * glide(46.5f) + 4.5f * glide(57.5f);
    audio.denseF0[static_cast<size_t>(i)] = midiToFreq(midi);
  }
  audio.f0 = audio.denseF0;
  audio.voicedMask.assign(120, true);
  audio.warpMap.setLength(120.0);
  audio.warpMap.setAnchors({{20.0, 20.0}, {38.0, 40.0}, {58.0, 70.0}, {75.0, 92.0}});

  Note left(20, 40, 57.0f);
  left.setSrcStartFrame(20);
  left.setSrcEndFrame(38);
  Note target(40, 70, 58.0f);
  target.setSrcStartFrame(38);
  target.setSrcEndFrame(58);
  Note right(70, 92, 60.0f);
  right.setSrcStartFrame(58);
  right.setSrcEndFrame(75);
  proj.addNote(left);
  proj.addNote(target);
  proj.addNote(right);
  PitchCurveProcessor::rebuildBaseFromNotes(proj);
  initWarpedOriginalDelta(proj);
  for (auto& n : proj.getNotes()) {
    // Detected notes carry their recorded f0, as a loaded project's do.
    n.setF0Values({audio.denseF0.begin() + n.getSrcStartFrame(),
                   audio.denseF0.begin() + n.getSrcEndFrame()});
  }
  PitchCurveProcessor::rebuildBaseFromNotes(proj);
  initWarpedOriginalDelta(proj);
  for (auto& n : proj.getNotes())
    n.setAnalysisSpans({{n.getSrcStartFrame(), n.getSrcEndFrame(),
                         n.getOriginalMidiNote(), n.getOriginalDeltaPitch()}});
  PitchCurveProcessor::rebuildBaseFromNotes(proj);
  // As a loaded project is (ProjectSerializer): unedited notes sing the
  // recording exactly.
  PitchCurveProcessor::refitUntouchedCurves(proj, 0, 120);
}

static Note* noteAt(Project& proj, int startFrame) {
  for (auto& n : proj.getNotes())
    if (!n.isRest() && n.getStartFrame() == startFrame)
      return &n;
  return nullptr;
}

static void shiftNote(Project& proj, int startFrame, float semitones) {
  auto* n = noteAt(proj, startFrame);
  CHECK(n != nullptr);
  if (!n)
    return;
  n->setMidiNote(n->getMidiNote() + semitones);
  PitchCurveProcessor::rebuildBaseFromNotes(proj);
}

static float maxF0ErrorSemitones(const Project& proj, const std::vector<float>& ref,
                                 int from, int to) {
  float worst = 0.0f;
  for (int i = from; i < to; ++i)
    worst = std::max(worst, std::abs(
        freqToMidi(proj.getAudioData().f0[static_cast<size_t>(i)]) -
        freqToMidi(ref[static_cast<size_t>(i)])));
  return worst;
}

// Split a warped note in 4, drag every piece, merge in pairs, then merge the
// pairs: the analysed pitch comes back, and undo/redo walk it exactly.
static void warpedQuarteredShiftedPairMergeRestoresAnalysis() {
  Project proj;
  buildWarpedTrio(proj);
  const auto f0Initial = proj.getAudioData().f0;
  PitchUndoManager history;
  NoteSplitter splitter;
  splitter.setProject(&proj);
  splitter.setUndoManager(&history);

  CHECK(splitter.splitNoteAtFrame(noteAt(proj, 40), 55));
  CHECK(splitter.splitNoteAtFrame(noteAt(proj, 40), 47));
  CHECK(splitter.splitNoteAtFrame(noteAt(proj, 55), 62));
  CHECK(proj.getNotes().size() == 6);
  CHECK(maxF0ErrorSemitones(proj, f0Initial, 20, 92) < 0.02f);
  shiftNote(proj, 40, 5.0f);
  shiftNote(proj, 47, -8.0f);
  shiftNote(proj, 55, 9.0f);
  shiftNote(proj, 62, -6.0f);
  const auto f0Shifted = proj.getAudioData().f0;

  CHECK(splitter.mergeNotes(noteAt(proj, 40), noteAt(proj, 47)));
  CHECK(splitter.mergeNotes(noteAt(proj, 55), noteAt(proj, 62)));
  const auto f0Pairs = proj.getAudioData().f0;
  CHECK(maxF0ErrorSemitones(proj, f0Initial, 20, 92) < 0.02f);
  CHECK(splitter.mergeNotes(noteAt(proj, 40), noteAt(proj, 55)));
  CHECK(proj.getNotes().size() == 3);
  const float err = maxF0ErrorSemitones(proj, f0Initial, 20, 92);
  if (err >= 0.02f)
    std::cerr << "quartered pair merge max error " << err << " st\n";
  CHECK(err < 0.02f);

  history.undo();
  CHECK(maxF0ErrorSemitones(proj, f0Pairs, 20, 92) < 0.02f);
  history.undo();
  history.undo();
  CHECK(maxF0ErrorSemitones(proj, f0Shifted, 20, 92) < 0.02f);
  history.redo();
  history.redo();
  CHECK(maxF0ErrorSemitones(proj, f0Pairs, 20, 92) < 0.02f);
  history.redo();
  CHECK(maxF0ErrorSemitones(proj, f0Initial, 20, 92) < 0.02f);
}

// Split and drag, split a dragged half again and drag, drag the neighbours,
// then glue everything across the original note boundaries into one note.
static void warpedResplitShiftedCrossNoteMergeRestoresAnalysis() {
  Project proj;
  buildWarpedTrio(proj);
  const auto f0Initial = proj.getAudioData().f0;
  PitchUndoManager history;
  NoteSplitter splitter;
  splitter.setProject(&proj);
  splitter.setUndoManager(&history);

  CHECK(splitter.splitNoteAtFrame(noteAt(proj, 40), 52));
  shiftNote(proj, 40, 6.0f);
  shiftNote(proj, 52, -7.0f);
  CHECK(splitter.splitNoteAtFrame(noteAt(proj, 52), 61));
  shiftNote(proj, 52, 4.0f);
  shiftNote(proj, 61, -5.0f);
  shiftNote(proj, 20, -3.0f);
  shiftNote(proj, 70, -6.0f);
  CHECK(proj.getNotes().size() == 5);

  CHECK(splitter.mergeNotes(noteAt(proj, 52), noteAt(proj, 61)));
  CHECK(splitter.mergeNotes(noteAt(proj, 40), noteAt(proj, 52)));
  CHECK(splitter.mergeNotes(noteAt(proj, 20), noteAt(proj, 40)));
  CHECK(splitter.mergeNotes(noteAt(proj, 20), noteAt(proj, 70)));
  CHECK(proj.getNotes().size() == 1);
  const float err = maxF0ErrorSemitones(proj, f0Initial, 20, 92);
  if (err >= 0.02f)
    std::cerr << "cross-note merge max error " << err << " st\n";
  CHECK(err < 0.02f);
}

// Split, drag a piece far up, delete it, stretch the left neighbour's right
// edge over the gap to meet the other piece, then glue: the analysed pitch
// comes back with no seam.
static void warpedDeleteShiftedPieceResizeMergeRestoresAnalysis(PianoRollComponent& roll) {
  Project proj;
  buildWarpedTrio(proj);
  const auto f0Initial = proj.getAudioData().f0;
  PitchUndoManager history;
  NoteSplitter splitter;
  splitter.setProject(&proj);
  splitter.setUndoManager(&history);
  auto report = [&](const char* step, int from, int to) {
    const float err = maxF0ErrorSemitones(proj, f0Initial, from, to);
    if (err >= 0.02f)
      std::cerr << "delete/resize/merge " << step << " max error " << err << " st\n";
    return err;
  };

  CHECK(splitter.splitNoteAtFrame(noteAt(proj, 40), 52));
  shiftNote(proj, 40, 8.0f);

  roll.setProject(&proj);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(false);
  proj.deselectAllNotes();
  noteAt(proj, 40)->setSelected(true);
  CHECK(roll.keyPressed(juce::KeyPress(juce::KeyPress::backspaceKey)));
  CHECK(noteAt(proj, 40) == nullptr);
  const float afterDelete = std::max(report("after delete (left)", 20, 40),
                                     report("after delete (right)", 52, 92));

  Note* left = noteAt(proj, 20);
  Note* piece = noteAt(proj, 52);
  CHECK(left != nullptr && piece != nullptr);
  const Note leftBefore = *left;
  CHECK(splitter.commitResizeNote(left, leftBefore, leftBefore.getSrcStartFrame(),
                                  piece->getSrcStartFrame()));
  CHECK(noteAt(proj, 20)->getEndFrame() == 52);
  const float afterResize = report("after resize", 20, 92);

  CHECK(splitter.mergeNotes(noteAt(proj, 20), noteAt(proj, 52)));
  const float afterMerge = report("after merge", 20, 92);
  roll.setUndoManager(nullptr);
  CHECK(afterDelete < 0.02f);
  CHECK(afterResize < 0.02f);
  CHECK(afterMerge < 0.02f);
}

// Split, drag and glue, then Restore All Edits over the notes: they sing
// the recording again, through the warp as it is (Restore leaves the
// timing), with no spike at any boundary.
static void warpedRestoreAllEditsSingsRecording(PianoRollComponent& roll) {
  Project proj;
  buildWarpedTrio(proj);
  PitchUndoManager history;
  NoteSplitter splitter;
  splitter.setProject(&proj);
  splitter.setUndoManager(&history);

  CHECK(splitter.splitNoteAtFrame(noteAt(proj, 40), 52));
  shiftNote(proj, 40, 6.0f);
  shiftNote(proj, 52, -7.0f);
  CHECK(splitter.splitNoteAtFrame(noteAt(proj, 52), 61));
  shiftNote(proj, 61, 4.0f);
  shiftNote(proj, 70, -5.0f);
  CHECK(splitter.mergeNotes(noteAt(proj, 40), noteAt(proj, 52)));

  roll.setProject(&proj);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(false);
  proj.deselectAllNotes();
  for (auto& n : proj.getNotes())
    if (!n.isRest() && n.getStartFrame() >= 40)
      n.setSelected(true);
  const auto f0Edited = proj.getAudioData().f0;
  const auto warpEdited = proj.getAudioData().warpMap;
  CHECK(!warpEdited.anchors().empty());
  roll.resetNoteEdits(*noteAt(proj, 40), PianoRollComponent::NoteRestoreMode::All);
  const auto f0Restored = proj.getAudioData().f0;
  // Timing belongs to the warp layer and its tool: Restore leaves it.
  CHECK(proj.getAudioData().warpMap == warpEdited);
  history.undo();
  CHECK(maxF0ErrorSemitones(proj, f0Edited, 20, 92) < 0.02f);
  history.redo();
  CHECK(maxF0ErrorSemitones(proj, f0Restored, 20, 92) < 0.02f);

  // The recording, through the warp as it now is.
  const auto& audio = proj.getAudioData();
  float worst = 0.0f;
  for (const auto& n : proj.getNotes()) {
    if (n.isRest() || n.getEndFrame() <= 40)
      continue;
    const auto& map = audio.warpMap;
    for (int t = n.getStartFrame(); t < n.getEndFrame(); ++t) {
      const int last = static_cast<int>(audio.denseF0.size()) - 1;
      const double src = std::clamp(map.sourceAt(t + 0.5) - 0.5, 0.0,
                                    static_cast<double>(last));
      const int a = static_cast<int>(std::floor(src));
      const int b = std::min(a + 1, last);
      const float k = static_cast<float>(src - a);
      const float expected = freqToMidi(audio.denseF0[size_t(a)]) * (1.0f - k) +
                             freqToMidi(audio.denseF0[size_t(b)]) * k;
      const float err = std::abs(freqToMidi(audio.f0[size_t(t)]) - expected);
      worst = std::max(worst, err);
    }
  }
  if (worst >= 0.02f)
    std::cerr << "restore all max error " << worst << " st\n";
  roll.setUndoManager(nullptr);
  CHECK(worst < 0.02f);
}

// Worst distance (semitones) between the sung pitch and the recording read
// through the warp, over the notes starting in [from, to).
static float maxErrorFromRecording(const Project& proj, int from, int to) {
  const auto& audio = proj.getAudioData();
  float worst = 0.0f;
  for (const auto& n : proj.getNotes()) {
    if (n.isRest() || n.getStartFrame() < from || n.getStartFrame() >= to)
      continue;
    const auto& map = audio.warpMap;
    for (int t = n.getStartFrame(); t < n.getEndFrame(); ++t) {
      const int last = static_cast<int>(audio.denseF0.size()) - 1;
      const double src = std::clamp(map.sourceAt(t + 0.5) - 0.5, 0.0,
                                    static_cast<double>(last));
      const int a = static_cast<int>(std::floor(src));
      const int b = std::min(a + 1, last);
      const float k = static_cast<float>(src - a);
      const float expected = freqToMidi(audio.denseF0[size_t(a)]) * (1.0f - k) +
                             freqToMidi(audio.denseF0[size_t(b)]) * k;
      worst = std::max(worst, std::abs(freqToMidi(audio.f0[size_t(t)]) - expected));
    }
  }
  return worst;
}

// A stretched note dragged up, its neighbour dragged down, then Restore Pitch
// on the stretched note: it sings as it would had only the neighbour been
// dragged - the recording, its end bending smoothly toward the neighbour.
static void warpedRestorePitchNextToShiftedNeighbour(PianoRollComponent& roll) {
  Project reference;
  buildWarpedTrio(reference);
  shiftNote(reference, 70, -5.0f);
  const auto f0Expected = reference.getAudioData().f0;

  Project proj;
  buildWarpedTrio(proj);
  PitchUndoManager history;
  shiftNote(proj, 40, 3.0f);
  shiftNote(proj, 70, -5.0f);

  roll.setProject(&proj);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(false);
  proj.deselectAllNotes();
  roll.resetNoteEdits(*noteAt(proj, 40), PianoRollComponent::NoteRestoreMode::Pitch);
  const float err = maxF0ErrorSemitones(proj, f0Expected, 20, 92);
  if (err >= 0.02f)
    std::cerr << "restore pitch next to shifted neighbour max error " << err << " st\n";
  roll.setUndoManager(nullptr);
  // Before the refit covered stretched notes, the end bent 1.24 st off.
  CHECK(err < 0.02f);
}

// Stretched note dragged up, its neighbour dragged down; Restore Pitch on the
// stretched note, then on the neighbour: the stretched note, already back to
// the recording, follows its neighbour back without a spike at the boundary.
static void warpedRestorePitchThenNeighbourKeepsBoundary(PianoRollComponent& roll) {
  Project proj;
  buildWarpedTrio(proj);
  PitchUndoManager history;
  shiftNote(proj, 40, 4.0f);
  shiftNote(proj, 70, -5.0f);

  roll.setProject(&proj);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(false);
  proj.deselectAllNotes();
  roll.resetNoteEdits(*noteAt(proj, 40), PianoRollComponent::NoteRestoreMode::Pitch);
  const auto f0OneRestored = proj.getAudioData().f0;
  roll.resetNoteEdits(*noteAt(proj, 70), PianoRollComponent::NoteRestoreMode::Pitch);
  const float err = maxErrorFromRecording(proj, 20, 92);
  if (err >= 0.02f)
    std::cerr << "restore pitch then neighbour max error " << err << " st\n";
  CHECK(err < 0.02f);

  history.undo();
  CHECK(maxF0ErrorSemitones(proj, f0OneRestored, 20, 92) < 0.02f);
  roll.setUndoManager(nullptr);
}

// Drag a note's pitch (undoable), Restore Pitch on its stretched neighbour,
// then undo both: back to the starting pitch, with no spike at the boundary.
static void dragThenRestoreNeighbourThenUndoAll(PianoRollComponent& roll) {
  Project proj;
  buildWarpedTrio(proj);
  const auto f0Initial = proj.getAudioData().f0;
  PitchUndoManager history;
  auto drag = [&](int start, float semitones) {
    Note* n = noteAt(proj, start);
    const float from = n->getMidiNote();
    auto action = std::make_unique<NotePitchDragAction>(
        n, nullptr, from, from + semitones, std::vector<F0FrameEdit>{},
        [&proj](Note*) { PitchCurveProcessor::rebuildBaseFromNotes(proj); });
    action->redo();
    history.addAction(std::move(action));
  };

  drag(70, 6.0f);
  drag(40, 3.0f);
  roll.setProject(&proj);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(false);
  proj.deselectAllNotes();
  roll.resetNoteEdits(*noteAt(proj, 40), PianoRollComponent::NoteRestoreMode::Pitch);
  history.undo();
  history.undo();
  history.undo();
  const float err = maxF0ErrorSemitones(proj, f0Initial, 20, 92);
  if (err >= 0.02f)
    std::cerr << "drag, restore neighbour, undo all max error " << err << " st\n";
  roll.setUndoManager(nullptr);
  CHECK(err < 0.02f);
}

// A note edited and then stretched kept its stored contour over its own
// frames, a fraction of a frame off the recording as the track's map plays
// it: target over recording then wobbled wherever the pitch moved, and
// Rubber Band sang that as a quiver (spec Q12). Its analysed contour is now
// fitted to the recording through the new map (warp::apply), so only the
// edit is left, measured against the note's own unedited curve and against
// the recording alike.
// A warp drag refits only the notes near where the map changed
// (warp::apply): every note is still at its fit after it. Here a short note
// right inside the changed frames moves its end, and the base's bend around
// that end reaches back into the note before the changed frames, which the
// map leaves where it was (2026-12-08: refitting every note took 25 ms).
// Four notes on a warp with an anchor at 58 to drag, every note at its fit.
static void buildFourNotesOnAWarp(Project& proj) {
  auto& audio = proj.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.melSpectrogram.resize(120);
  audio.denseF0.assign(120, midiToFreq(57.0f));
  for (int i = 0; i < 120; ++i)
    audio.denseF0[size_t(i)] =
        midiToFreq(57.0f + 0.3f * std::sin(0.5f * float(i)) + (i >= 40 ? 3.0f : 0.0f) +
                   (i >= 43 ? -5.0f : 0.0f) + (i >= 70 ? 4.0f : 0.0f));
  audio.f0 = audio.denseF0;
  audio.voicedMask.assign(120, true);
  audio.warpMap.setLength(120.0);
  audio.warpMap.setAnchors({{20.0, 20.0}, {40.0, 40.0}, {58.0, 58.0}, {92.0, 92.0}});
  for (const auto& [a, b, midi] : std::vector<std::tuple<int, int, float>>{
           {20, 40, 57.0f}, {40, 43, 60.0f}, {43, 70, 55.0f}, {70, 92, 59.0f}}) {
    Note n(a, b, midi);
    n.setSrcStartFrame(a);
    n.setSrcEndFrame(b);
    n.setF0Values({audio.denseF0.begin() + a, audio.denseF0.begin() + b});
    proj.addNote(n);
  }
  PitchCurveProcessor::rebuildBaseFromNotes(proj);
  initWarpedOriginalDelta(proj);
  for (auto& n : proj.getNotes())
    n.setAnalysisSpans({{n.getSrcStartFrame(), n.getSrcEndFrame(), n.getOriginalMidiNote(),
                         n.getOriginalDeltaPitch()}});
  PitchCurveProcessor::rebuildBaseFromNotes(proj);
  PitchCurveProcessor::refitUntouchedCurves(proj, 0, 120, true, true);
  CHECK(PitchCurveProcessor::refitUntouchedCurves(proj, 0, 120, false, true).empty());
}

static void aWarpDragLeavesEveryNoteAtItsFit() {
  Project proj;
  buildFourNotesOnAWarp(proj);
  auto& audio = proj.getAudioData();
  for (const double to : {61.0, 64.0, 55.0}) {
    auto map = audio.warpMap;
    map.setAnchors({{20.0, 20.0}, {40.0, 40.0}, {to, 58.0}, {92.0, 92.0}});
    warp::apply(proj, map);
    const auto off = PitchCurveProcessor::refitUntouchedCurves(proj, 0, 120, false, true);
    if (!off.empty())
      std::cerr << "anchor to " << to << ": " << off.size() << " note(s) off their fit, first at "
                << off.front() << "\n";
    CHECK(off.empty());
  }
}

// A note at its fit is at its fit when the project is opened again: the
// contours come back from the file as they were. A value within 0.0001
// semitone of the fit counts as fitted (refitUntouchedCurves); kept to 4
// places in the file it could come back past that, and the note off its fit
// (10 notes of a project worked through and saved, 2026-12-08).
static void aFittedNoteIsFittedWhenOpenedAgain() {
  Project proj;
  buildFourNotesOnAWarp(proj);
  auto map = proj.getAudioData().warpMap;
  map.setAnchors({{20.0, 20.0}, {40.0, 40.0}, {61.0, 58.0}, {92.0, 92.0}});
  warp::apply(proj, map);
  // Edited, as a pitch drag leaves them; one with a baked contour.
  for (auto& n : proj.getNotes())
    n.setMidiNote(n.getMidiNote() + 0.5f);
  // Within the fit, off it by less than 0.0001 as a stretched note's
  // resampled contour is.
  for (auto& n : proj.getNotes()) {
    auto contour = n.getOriginalDeltaPitch();
    for (size_t i = 0; i < contour.size(); ++i)
      contour[i] += (i % 2 == 0 ? 0.00009f : -0.00009f);
    n.setOriginalDeltaPitch(contour);
    n.setDeltaPitch(contour);
  }
  {
    auto baked = proj.getNotes()[1].getOriginalDeltaPitch();
    for (auto& v : baked)
      v = v * 1.37f + 0.123456789f;
    proj.getNotes()[1].setBakedDeltaPitch(baked);
  }
  PitchCurveProcessor::rebuildBaseFromNotes(proj);
  CHECK(PitchCurveProcessor::refitUntouchedCurves(proj, 0, 120, false, true).empty());

  Project reopened;
  CHECK(ProjectSerializer::fromJson(
      reopened, juce::JSON::parse(juce::JSON::toString(ProjectSerializer::toSavedJson(proj)))));
  // The frames count, and the recorded pitch, as a project that links its
  // recording has them from the recording's analysis (bit for bit, the
  // project above). This one embeds them, which keeps the pitch to 0.01 Hz
  // (pitchDataToJson; reported 2026-12-08).
  reopened.getAudioData().melSpectrogram.resize(120);
  reopened.getAudioData().denseF0 = proj.getAudioData().denseF0;
  PitchCurveProcessor::rebuildBaseFromNotes(reopened); // as the App opens a file
  CHECK(reopened.getAudioData().basePitch.size() == 120);
  CHECK(reopened.getNotes().size() == proj.getNotes().size());
  const auto same = [](const std::vector<float>& a, const std::vector<float>& b) {
    return a.size() == b.size() &&
           (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0);
  };
  for (size_t k = 0; k < std::min(proj.getNotes().size(), reopened.getNotes().size()); ++k) {
    const auto& a = proj.getNotes()[k];
    const auto& b = reopened.getNotes()[k];
    CHECK(same(a.getOriginalDeltaPitch(), b.getOriginalDeltaPitch()));
    CHECK(same(a.getDeltaPitch(), b.getDeltaPitch()));
    CHECK(same(a.getBakedDeltaPitch(), b.getBakedDeltaPitch()));
  }
  const auto off = PitchCurveProcessor::refitUntouchedCurves(reopened, 0, 120, false, true);
  if (!off.empty())
    std::cerr << "opened again: " << off.size() << " note(s) off their fit, first at "
              << off.front() << "\n";
  CHECK(off.empty());
}

static void stretchedEditedNoteLeavesOnlyTheEdit() {
  Project proj;
  buildWarpedTrio(proj);
  shiftNote(proj, 40, 1.0f);
  auto map = proj.getAudioData().warpMap;
  map.setAnchors({{20.0, 20.0}, {38.0, 40.0}, {58.0, 75.4}, {75.0, 97.0}});
  warp::apply(proj, map);
  const auto* note = noteAt(proj, 40);
  CHECK(note != nullptr);
  if (!note)
    return;
  CHECK(note->getDurationFrames() != note->getSrcDurationFrames());
  const auto& audio = proj.getAudioData();
  const auto unedited = PitchCurveProcessor::uneditedPitchOnMovedNotes(proj, 0, 120);
  const auto target = proj.getAdjustedF0ForRange(0, 120);
  CHECK(unedited.size() == 120 && target.size() == 120);
  // Clear of the base pitch's bend toward the neighbours at both ends.
  const int from = note->getStartFrame() + 13, to = note->getEndFrame() - 13;
  CHECK(to - from >= 6);
  float editLow = 1.0e9f, editHigh = -1.0e9f, misfitLow = 1.0e9f, misfitHigh = -1.0e9f;
  const int last = static_cast<int>(audio.denseF0.size()) - 1;
  for (int t = from; t < to; ++t) {
    CHECK(unedited[size_t(t)] > 0.0f);
    const float sung = freqToMidi(target[size_t(t)]);
    const float edit = sung - unedited[size_t(t)];
    editLow = std::min(editLow, edit);
    editHigh = std::max(editHigh, edit);
    const double src = std::clamp(audio.warpMap.sourceAt(t + 0.5) - 0.5, 0.0,
                                  static_cast<double>(last));
    const int a = static_cast<int>(std::floor(src));
    const int b = std::min(a + 1, last);
    const float k = static_cast<float>(src - a);
    const float recorded = freqToMidi(audio.denseF0[size_t(a)]) * (1.0f - k) +
                           freqToMidi(audio.denseF0[size_t(b)]) * k;
    misfitLow = std::min(misfitLow, sung - recorded);
    misfitHigh = std::max(misfitHigh, sung - recorded);
  }
  if (editHigh - editLow >= 0.001f || misfitHigh - misfitLow >= 0.001f)
    std::cerr << "edit " << editLow << ".." << editHigh << " misfit " << misfitLow
              << ".." << misfitHigh << "\n";
  // The edit alone: the semitone the note was moved by, on every frame.
  CHECK(editHigh - editLow < 0.001f);
  CHECK(std::abs(0.5f * (editHigh + editLow) - 1.0f) < 0.01f);
  // Against the recording as the warp plays it too.
  CHECK(misfitHigh - misfitLow < 0.001f);
  CHECK(std::abs(0.5f * (misfitHigh + misfitLow) - 1.0f) < 0.01f);
  // Notes on their recorded frames are left to the recording itself.
  Project still;
  buildWarpedTrio(still);
  still.getAudioData().warpMap.setAnchors({});
  for (auto& n : still.getNotes()) {
    n.setStartFrame(n.getSrcStartFrame());
    n.setEndFrame(n.getSrcEndFrame());
  }
  PitchCurveProcessor::rebuildBaseFromNotes(still);
  for (float value : PitchCurveProcessor::uneditedPitchOnMovedNotes(still, 0, 120))
    CHECK(value == 0.0f);
}

// An edited note shortened next to a note read far lower (fry at the end of
// a phrase, read an octave down while the voice holds its pitch into it).
// The first note's contour ends in a rise that cancels the base's bend toward
// the low note, frame for frame. Spread over the shorter note that rise came
// early or late against the bend, which stays a fixed number of frames long:
// moved up a semitone and shortened to 0.80x, the note's last frames sang
// under the recording and then above the semitone, and stepped down where the
// next note played the recording. Fitted through the new map, the edit runs
// from the semitone down toward the neighbour and nowhere outside it.
static void editedNoteShortenedNextToLowNoteFollowsRecording() {
  Project proj;
  auto& audio = proj.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.melSpectrogram.resize(120);
  audio.denseF0.assign(120, midiToFreq(62.0f));
  for (int i = 63; i < 120; ++i)
    audio.denseF0[static_cast<size_t>(i)] = midiToFreq(48.0f);
  audio.f0 = audio.denseF0;
  audio.voicedMask.assign(120, true);
  audio.warpMap.setLength(120.0);
  Note held(20, 60, 62.0f);
  held.setSrcStartFrame(20);
  held.setSrcEndFrame(60);
  Note low(60, 100, 48.0f);
  low.setSrcStartFrame(60);
  low.setSrcEndFrame(100);
  proj.addNote(held);
  proj.addNote(low);
  PitchCurveProcessor::rebuildBaseFromNotes(proj);
  initWarpedOriginalDelta(proj);
  PitchCurveProcessor::rebuildBaseFromNotes(proj);
  PitchCurveProcessor::refitUntouchedCurves(proj, 0, 120); // as a loaded project is
  shiftNote(proj, 20, 1.0f);

  auto map = audio.warpMap;
  map.setAnchors({{20.0, 20.0}, {100.0, 84.0}});
  // What the note sings is the recording as the warp plays it, plus what the
  // edit adds to the base: the semitone, bending away toward the neighbour.
  const auto worstMisfit = [](Project& laidOut) {
    const auto& data = laidOut.getAudioData();
    const auto sung = laidOut.getAdjustedF0ForRange(0, 120);
    const auto edited = data.basePitch;
    Project plain = laidOut;
    for (auto& n : plain.getNotes())
      n.setMidiNote(n.getOriginalMidiNote());
    PitchCurveProcessor::rebuildBaseFromNotes(plain);
    const auto& unedited = plain.getAudioData().basePitch;
    const auto* note = noteAt(laidOut, 20);
    float worst = 0.0f;
    for (int t = note->getStartFrame(); t < note->getEndFrame(); ++t) {
      const double src = std::clamp(data.warpMap.sourceAt(t + 0.5) - 0.5, 0.0, 119.0);
      const int a = static_cast<int>(std::floor(src));
      const int b = std::min(a + 1, 119);
      const float k = static_cast<float>(src - a);
      const float recorded = freqToMidi(data.denseF0[size_t(a)]) * (1.0f - k) +
                             freqToMidi(data.denseF0[size_t(b)]) * k;
      worst = std::max(worst, std::abs(freqToMidi(sung[size_t(t)]) -
                                       (recorded + edited[size_t(t)] - unedited[size_t(t)])));
    }
    return worst;
  };
  // What this guards against: the layout as it was, the stored contour spread
  // over the shorter note. Two frames from its end the note sang 62.43 where
  // the recording plus the edit is 62.90.
  Project spread = proj;
  spread.getAudioData().warpMap = map;
  warp::syncNotes(spread);
  PitchCurveProcessor::rebuildBaseFromNotes(spread);
  PitchCurveProcessor::refitUntouchedCurves(spread, 0, 120);
  CHECK(noteAt(spread, 20) != nullptr);
  CHECK(worstMisfit(spread) > 0.3f);

  warp::apply(proj, map);
  const auto* note = noteAt(proj, 20);
  CHECK(note != nullptr);
  if (!note)
    return;
  CHECK(note->getEndFrame() == 52 && note->getSrcEndFrame() == 60);
  const float fitted = worstMisfit(proj);
  if (fitted >= 0.001f)
    std::cerr << "misfit after the warp " << fitted << "\n";
  CHECK(fitted < 0.001f);

  // The stretch taken back: the note is on its recorded frames again and its
  // contour, written at the shorter length, is fitted there too.
  auto back = audio.warpMap;
  back.setAnchors({});
  warp::apply(proj, back);
  note = noteAt(proj, 20);
  CHECK(note != nullptr);
  if (!note)
    return;
  CHECK(note->getEndFrame() == 60);
  CHECK(static_cast<int>(note->getOriginalDeltaPitch().size()) == 40);
  CHECK(worstMisfit(proj) < 0.001f);
}

// 2026-12-03 (the user, dragging a note's edge far in, Snap off: "怎麼拖都是
// 這五格，無法到達這五張照片之間的任意位置"): an edge was a whole frame of
// the analysis, 11.6 ms. It goes where the pointer is now - the frame
// nearest and how far past it (Note::getSrcStartOffset) - and no further
// than the next note's edge, wherever between two frames that one is.
static void anEdgeGoesBetweenTwoFrames(PianoRollComponent& roll) {
  const float h = roll.getPixelsPerSemitone();
  const float header = PianoRollComponent::headerHeight;
  const float was = roll.getPixelsPerSecond();
  const float pps = 2000.0f; // a frame is 23 points
  const auto build = [](Project& p) {
    auto& audio = p.getAudioData();
    audio.sampleRate = SAMPLE_RATE;
    audio.melSpectrogram.resize(140);
    audio.denseF0.assign(140, midiToFreq(60.0f));
    for (int i = 60; i < 95; ++i)
      audio.denseF0[static_cast<size_t>(i)] = midiToFreq(64.0f);
    for (int i = 95; i < 140; ++i)
      audio.denseF0[static_cast<size_t>(i)] = midiToFreq(62.0f);
    audio.f0 = audio.denseF0;
    audio.voicedMask.assign(140, true);
    p.addNote(Note(30, 60, 60.0f));
    p.addNote(Note(60, 90, 64.0f));
    p.addNote(Note(100, 130, 62.0f));
    // As a loaded project's notes are (buildWarpedTrio).
    PitchCurveProcessor::rebuildBaseFromNotes(p);
    initWarpedOriginalDelta(p);
    for (auto& n : p.getNotes())
      n.setF0Values({audio.denseF0.begin() + n.getSrcStartFrame(),
                     audio.denseF0.begin() + n.getSrcEndFrame()});
    PitchCurveProcessor::rebuildBaseFromNotes(p);
    initWarpedOriginalDelta(p);
    for (auto& n : p.getNotes())
      n.setAnalysisSpans({{n.getSrcStartFrame(), n.getSrcEndFrame(),
                           n.getOriginalMidiNote(), n.getOriginalDeltaPitch()}});
    PitchCurveProcessor::rebuildBaseFromNotes(p);
    PitchCurveProcessor::refitUntouchedCurves(p, 0, 140);
  };
  Project p;
  build(p);
  const auto sung = p.getAudioData().f0;
  PitchUndoManager history;
  roll.setUndoManager(&history);
  roll.setEditMode(EditMode::Select);
  roll.setTrackViewMode(false);
  roll.setProject(&p);
  const auto size = roll.getLocalBounds();
  roll.setSize(1800, 400); // the first two notes' edges in view
  roll.setPixelsPerSecond(pps);
  roll.setScrollX(0);
  roll.setScrollY((MAX_MIDI_NOTE - 66.0f) * h);
  const double scrollX = roll.getScrollX();
  // The pointer is on whole points (the roll reads it so): the point
  // nearest a frame, and the place in frames that point is.
  const double pointsAFrame = static_cast<double>(HOP_SIZE) / SAMPLE_RATE * pps;
  const auto xAt = [&](double frame) {
    return static_cast<float>(std::round(PianoRollComponent::pianoKeysWidth +
                                         frame * pointsAFrame - scrollX));
  };
  const auto snap = [&](double frame) {
    return (xAt(frame) - PianoRollComponent::pianoKeysWidth + scrollX) / pointsAFrame;
  };
  const auto yOf = [&](float midi) {
    return header + (MAX_MIDI_NOTE - midi + 0.5f) * h - static_cast<float>(roll.getScrollY());
  };
  const auto note = [&](int index) -> Note& { return p.getNotes()[static_cast<size_t>(index)]; };
  const auto closeTo = [](double a, double b) { return std::abs(a - b) < 0.002; };
  // Unedited notes go on singing the recording, wherever the edges are.
  const auto singsTheRecording = [&] {
    float worst = 0.0f;
    for (const auto& n : p.getNotes())
      if (!n.isRest())
        worst = std::max(worst, maxF0ErrorSemitones(p, sung, n.getStartFrame(), n.getEndFrame()));
    if (worst >= 0.02f)
      std::cerr << "an edge between two frames: " << worst << " st from the recording\n";
    return worst < 0.02f;
  };
  const float rowA = yOf(60.0f), rowB = yOf(64.0f);

  // The first note's right edge, 2.37 frames in: between two frames, while
  // dragged and let go.
  roll.mouseMove(event(roll, {xAt(60.0) - 1.0f, rowA}, 0));
  roll.mouseDown(event(roll, {xAt(60.0) - 1.0f, rowA}));
  roll.mouseDrag(event(roll, {xAt(57.63), rowA}));
  CHECK(note(0).getEndFrame() == 58 && closeTo(note(0).getShownEndFrame(), snap(57.63)));
  roll.mouseUp(event(roll, {xAt(57.63), rowA}, 0));
  CHECK(note(0).getEndFrame() == 58 && note(0).getSrcEndFrame() == 58);
  CHECK(closeTo(note(0).getSrcEndOffset(), snap(57.63) - 58.0) &&
        closeTo(note(0).getEndOffset(), snap(57.63) - 58.0));
  CHECK(note(0).getSrcEndOffset() < -0.3f);
  CHECK(closeTo(note(0).getShownEndFrame(), snap(57.63)));
  CHECK(note(0).getStartFrame() == 30 && note(0).getSrcStartOffset() == 0.0f);
  CHECK(note(1).getStartFrame() == 60 && note(1).getStartOffset() == 0.0f);
  CHECK(singsTheRecording());
  history.undo();
  CHECK(note(0).getEndFrame() == 60 && note(0).getSrcEndOffset() == 0.0f &&
        note(0).getEndOffset() == 0.0f);
  history.redo();
  CHECK(note(0).getEndFrame() == 58 && closeTo(note(0).getShownEndFrame(), snap(57.63)));

  // It is taken hold of where it is shown (2 points outside it there: 6.6
  // points inside the whole frame, past what counts as on an edge), and
  // follows the pointer every bit of the way.
  roll.mouseMove(event(roll, {xAt(57.63) + 2.0f, rowA}, 0));
  roll.mouseDown(event(roll, {xAt(57.63) + 2.0f, rowA}));
  for (const double to : {57.9, 58.2, 58.49, 58.51, 59.0, 59.3}) {
    roll.mouseDrag(event(roll, {xAt(to), rowA}));
    CHECK(closeTo(note(0).getShownEndFrame(), snap(to)));
    CHECK(note(0).getEndFrame() == static_cast<int>(std::lround(snap(to))));
  }
  roll.mouseUp(event(roll, {xAt(59.3), rowA}, 0));
  CHECK(note(0).getEndFrame() == 59 && closeTo(note(0).getShownEndFrame(), snap(59.3)));
  CHECK(singsTheRecording());

  // The next note's left edge comes up to it and no further.
  roll.mouseMove(event(roll, {xAt(60.0) + 1.0f, rowB}, 0));
  roll.mouseDown(event(roll, {xAt(60.0) + 1.0f, rowB}));
  roll.mouseDrag(event(roll, {xAt(55.0), rowB}));
  roll.mouseUp(event(roll, {xAt(55.0), rowB}, 0));
  CHECK(note(1).getStartFrame() == 59 && closeTo(note(1).getShownStartFrame(), snap(59.3)));
  CHECK(note(1).getShownStartFrame() >= note(0).getShownEndFrame());
  CHECK(closeTo(note(0).getShownEndFrame(), snap(59.3)));
  // ...nor the first's right edge past the second's left: taken back a
  // frame, then - let go and taken again - a little on within the same
  // frame (the edge is elsewhere, though on no other frame), then out.
  roll.mouseMove(event(roll, {xAt(59.3) - 1.0f, rowA}, 0));
  roll.mouseDown(event(roll, {xAt(59.3) - 1.0f, rowA}));
  roll.mouseDrag(event(roll, {xAt(58.2), rowA}));
  roll.mouseUp(event(roll, {xAt(58.2), rowA}, 0));
  CHECK(note(0).getEndFrame() == 58 && closeTo(note(0).getShownEndFrame(), snap(58.2)));
  roll.mouseMove(event(roll, {xAt(58.2) - 1.0f, rowA}, 0));
  roll.mouseDown(event(roll, {xAt(58.2) - 1.0f, rowA}));
  roll.mouseDrag(event(roll, {xAt(58.4), rowA}));
  roll.mouseUp(event(roll, {xAt(58.4), rowA}, 0));
  CHECK(note(0).getEndFrame() == 58 && closeTo(note(0).getShownEndFrame(), snap(58.4)));
  CHECK(snap(58.4) - snap(58.2) > 0.1);
  roll.mouseMove(event(roll, {xAt(58.4) - 1.0f, rowA}, 0));
  roll.mouseDown(event(roll, {xAt(58.4) - 1.0f, rowA}));
  roll.mouseDrag(event(roll, {xAt(70.0), rowA}));
  roll.mouseUp(event(roll, {xAt(70.0), rowA}, 0));
  CHECK(note(0).getEndFrame() == 59 && closeTo(note(0).getShownEndFrame(), snap(59.3)));
  CHECK(note(0).getShownEndFrame() <= note(1).getShownStartFrame());
  CHECK(singsTheRecording());

  // Where the base pitch passes from the first note to the second is where
  // the edges are: not where it would with both on frame 59.
  {
    const auto base = p.getAudioData().basePitch;
    Project whole;
    build(whole);
    whole.getNotes()[0].setSrcEndFrame(59);
    whole.getNotes()[0].setEndFrame(59);
    whole.getNotes()[1].setSrcStartFrame(59);
    whole.getNotes()[1].setStartFrame(59);
    PitchCurveProcessor::rebuildBaseFromNotes(whole);
    const auto& onFrames = whole.getAudioData().basePitch;
    float apart = 0.0f;
    bool later = true;
    for (size_t i = 50; i < 70; ++i) {
      apart = std::max(apart, std::abs(base[i] - onFrames[i]));
      later = later && base[i] <= onFrames[i] + 1.0e-4f; // 60 a little longer, then 64
    }
    CHECK(apart > 0.02f && later);
  }

  // A frame of the note is left: its left edge stops a frame short of the
  // right one.
  roll.mouseMove(event(roll, {xAt(59.3) + 1.0f, rowB}, 0));
  roll.mouseDown(event(roll, {xAt(59.3) + 1.0f, rowB}));
  roll.mouseDrag(event(roll, {xAt(97.0), rowB}));
  CHECK(note(1).getStartFrame() == 89 && closeTo(note(1).getShownStartFrame(), 89.0));
  roll.mouseDrag(event(roll, {xAt(59.3), rowB}));
  roll.mouseUp(event(roll, {xAt(59.3), rowB}, 0));
  CHECK(note(1).getStartFrame() == 59 && closeTo(note(1).getShownStartFrame(), snap(59.3)));
  // Its right edge, out to the third note's left (on its frame) and no
  // further; then back between two frames.
  roll.mouseMove(event(roll, {xAt(90.0) - 1.0f, rowB}, 0));
  roll.mouseDown(event(roll, {xAt(90.0) - 1.0f, rowB}));
  roll.mouseDrag(event(roll, {xAt(111.4), rowB}));
  CHECK(note(1).getEndFrame() == 100 && closeTo(note(1).getShownEndFrame(), 100.0));
  roll.mouseDrag(event(roll, {xAt(93.42), rowB}));
  roll.mouseUp(event(roll, {xAt(93.42), rowB}, 0));
  CHECK(note(1).getEndFrame() == 93 && closeTo(note(1).getShownEndFrame(), snap(93.42)));
  CHECK(singsTheRecording());

  // The picture: the body ends where the edge is shown, not on the frame.
  {
    const auto area = roll.getLocalBounds();
    const auto shown = roll.createComponentSnapshot(area, true, 1.0f);
    Note& first = note(0);
    const float srcOffset = first.getSrcEndOffset(), offset = first.getEndOffset();
    first.setSrcEndOffset(0.0f);
    first.setEndOffset(0.0f);
    const auto onFrame = roll.createComponentSnapshot(area, true, 1.0f);
    first.setSrcEndOffset(srcOffset);
    first.setEndOffset(offset);
    const int y = static_cast<int>(rowA);
    const auto differ = [&](int x) { return shown.getPixelAt(x, y) != onFrame.getPixelAt(x, y); };
    // (frame 59 is at xAt(59.0), the edge 7 points right of it)
    int between = 0;
    for (int x = static_cast<int>(xAt(59.0)) + 2; x <= static_cast<int>(xAt(59.3)) - 2; ++x)
      between += differ(x) ? 1 : 0;
    CHECK(between >= 2);
    for (int x = static_cast<int>(xAt(59.3)) + 3; x < static_cast<int>(xAt(59.3)) + 12; ++x)
      CHECK(!differ(x));
  }

  // Cut in two, each half has the edge it had; the cut is on a frame.
  // Joined again, the note is as it was.
  {
    NoteSplitter splitter;
    splitter.setProject(&p);
    splitter.setUndoManager(&history);
    // (its left edge between two frames too)
    roll.mouseMove(event(roll, {xAt(30.0) + 1.0f, rowA}, 0));
    roll.mouseDown(event(roll, {xAt(30.0) + 1.0f, rowA}));
    roll.mouseDrag(event(roll, {xAt(29.6), rowA}));
    roll.mouseUp(event(roll, {xAt(29.6), rowA}, 0));
    CHECK(note(0).getStartFrame() == 30 && closeTo(note(0).getShownStartFrame(), snap(29.6)));
    CHECK(closeTo(note(0).getShownEndFrame(), snap(59.3)));
    const Note before = note(0);
    CHECK(splitter.splitNoteAtFrame(noteAt(p, 30), 45));
    Note* left = noteAt(p, 30);
    Note* right = noteAt(p, 45);
    CHECK(left != nullptr && right != nullptr);
    if (left && right) {
      CHECK(left->getSrcStartOffset() == before.getSrcStartOffset() &&
            left->getStartOffset() == before.getStartOffset());
      CHECK(left->getEndFrame() == 45 && left->getSrcEndOffset() == 0.0f &&
            left->getEndOffset() == 0.0f);
      CHECK(right->getSrcStartOffset() == 0.0f && right->getStartOffset() == 0.0f);
      CHECK(right->getEndFrame() == 59 && right->getSrcEndOffset() == before.getSrcEndOffset() &&
            right->getEndOffset() == before.getEndOffset());
      CHECK(splitter.mergeNotes(left, right));
    }
    Note* joined = noteAt(p, 30);
    CHECK(joined != nullptr);
    if (joined) {
      CHECK(joined->getEndFrame() == 59);
      CHECK(joined->getSrcStartOffset() == before.getSrcStartOffset() &&
            joined->getSrcEndOffset() == before.getSrcEndOffset() &&
            joined->getStartOffset() == before.getStartOffset() &&
            joined->getEndOffset() == before.getEndOffset());
    }
  }

  // Saved and opened again, the edges are where they were.
  {
    Project opened;
    CHECK(ProjectSerializer::fromJson(opened, ProjectSerializer::toJson(p)));
    CHECK(opened.getNotes().size() == p.getNotes().size());
    for (size_t i = 0; i < std::min(opened.getNotes().size(), p.getNotes().size()); ++i) {
      const auto& a = p.getNotes()[i];
      const auto& b = opened.getNotes()[i];
      CHECK(a.getSrcStartFrame() == b.getSrcStartFrame() && a.getSrcEndFrame() == b.getSrcEndFrame());
      CHECK(a.getSrcStartOffset() == b.getSrcStartOffset() &&
            a.getSrcEndOffset() == b.getSrcEndOffset() &&
            a.getStartOffset() == b.getStartOffset() && a.getEndOffset() == b.getEndOffset());
    }
    CHECK(opened.getNotes()[0].getSrcEndOffset() != 0.0f);
  }

  // As it was (PITCHNET_WHOLE_FRAME_EDGES): frame by frame.
  SelectHandler::wholeFrameEdges() = true;
  roll.mouseMove(event(roll, {xAt(130.0) - 1.0f, yOf(62.0f)}, 0));
  roll.mouseDown(event(roll, {xAt(130.0) - 1.0f, yOf(62.0f)}));
  for (const double to : {127.63, 127.2, 126.8}) {
    roll.mouseDrag(event(roll, {xAt(to), yOf(62.0f)}));
    CHECK(note(2).getEndFrame() == static_cast<int>(std::lround(snap(to))));
    CHECK(note(2).getShownEndFrame() == static_cast<float>(note(2).getEndFrame()));
  }
  roll.mouseUp(event(roll, {xAt(126.8), yOf(62.0f)}, 0));
  CHECK(note(2).getSrcEndOffset() == 0.0f && note(2).getEndOffset() == 0.0f);
  SelectHandler::wholeFrameEdges() = false;

  // Where the time is stretched (1.22 times here), the edge is under the
  // pointer all the same: the place in the recording the pointer is over,
  // and that place on the timeline however the stretch is changed after.
  Project w;
  {
    auto& audio = w.getAudioData();
    audio.sampleRate = SAMPLE_RATE;
    audio.melSpectrogram.resize(80);
    audio.denseF0.assign(80, midiToFreq(64.0f));
    for (int i = 0; i < 20; ++i)
      audio.denseF0[static_cast<size_t>(i)] = midiToFreq(60.0f);
    audio.f0 = audio.denseF0;
    audio.voicedMask.assign(80, true);
    audio.warpMap.setLength(80.0);
    audio.warpMap.setAnchors({{50.0, 61.0}});
    Note left(0, 24, 60.0f);
    left.setSrcStartFrame(0);
    left.setSrcEndFrame(20);
    Note right(24, 49, 64.0f);
    right.setSrcStartFrame(20);
    right.setSrcEndFrame(40);
    w.addNote(left);
    w.addNote(right);
    warp::syncNotes(w);
    PitchCurveProcessor::rebuildBaseFromNotes(w);
    initWarpedOriginalDelta(w);
    PitchCurveProcessor::rebuildBaseFromNotes(w);
    PitchCurveProcessor::refitUntouchedCurves(w, 0, 80);
  }
  // (recorded frame 20 plays at 24.4: frame 24, and on it - an edge on a
  // whole recorded frame is on its whole timeline frame, as every edge was)
  CHECK(w.getNotes()[1].getStartFrame() == 24 && w.getNotes()[1].getStartOffset() == 0.0f);
  CHECK(w.getNotes()[1].getEndFrame() == 49);
  PitchUndoManager warpedHistory;
  roll.setUndoManager(&warpedHistory);
  roll.setProject(&w);
  roll.setScrollX(0);
  roll.setScrollY((MAX_MIDI_NOTE - 66.0f) * h);
  const auto wxAt = [&](double frame) {
    return static_cast<float>(std::round(PianoRollComponent::pianoKeysWidth + frame * pointsAFrame));
  };
  const double pointed = (wxAt(43.7) - PianoRollComponent::pianoKeysWidth) / pointsAFrame; // 43.7 or so
  roll.mouseMove(event(roll, {wxAt(49.0) - 1.0f, rowB}, 0));
  roll.mouseDown(event(roll, {wxAt(49.0) - 1.0f, rowB}));
  roll.mouseDrag(event(roll, {wxAt(43.7), rowB}));
  roll.mouseUp(event(roll, {wxAt(43.7), rowB}, 0));
  {
    const Note& right = w.getNotes()[1];
    // 43.7 on the timeline is 35.82 of the recording: frame 36, 0.18 before.
    CHECK(right.getSrcEndFrame() == 36 && closeTo(right.getSrcEndOffset(), pointed / 1.22 - 36.0));
    CHECK(right.getEndFrame() == 44 && closeTo(right.getShownEndFrame(), pointed));
    CHECK(right.getStartFrame() == 24 && right.getStartOffset() == 0.0f);
  }
  w.getAudioData().warpMap.setAnchors({{50.0, 70.0}}); // 1.4 times
  warp::syncNotes(w);
  {
    const Note& right = w.getNotes()[1];
    CHECK(right.getSrcEndFrame() == 36 && right.getEndFrame() == 50);
    CHECK(closeTo(right.getShownEndFrame(), pointed / 1.22 * 1.4));
    CHECK(right.getStartFrame() == 28 && right.getStartOffset() == 0.0f);
  }

  roll.setUndoManager(nullptr);
  roll.setPixelsPerSecond(was);
  roll.setSize(size.getWidth(), size.getHeight());
}

// 2026-12-04, the user's result 24. A note whose edge was dragged had
// nothing to restore ("邊界被拉動者，應該要在還原清單裡面有 邊界 可以點選才對");
// with Snap on the edge did not go to the grid lines ("開啟 snap 時卻沒有黏在
// 格線上"); the scissors cut on a whole frame wherever the pointer was
// ("希望可以在任意點按下去就剪在點的地方上"); and cut and glued again, the
// note moved and changed colour ("剪完再粘貼會導致音符色塊移動或者變色").
static void edgesRestoredSnappedAndCutWhereThePointerIs(PianoRollComponent& roll) {
  const float h = roll.getPixelsPerSemitone();
  const float header = PianoRollComponent::headerHeight;
  const float was = roll.getPixelsPerSecond();
  const float pps = 2000.0f; // a frame is 23 points
  const auto build = [](Project& p) {
    auto& audio = p.getAudioData();
    audio.sampleRate = SAMPLE_RATE;
    audio.melSpectrogram.resize(140);
    // The first note's recorded pitch slopes: its mean (60.3) is not the
    // centre the analysis gave the note (60).
    audio.denseF0.assign(140, midiToFreq(60.0f));
    for (int i = 30; i < 60; ++i)
      audio.denseF0[static_cast<size_t>(i)] = midiToFreq(60.0f + 0.02f * (i - 30));
    for (int i = 60; i < 95; ++i)
      audio.denseF0[static_cast<size_t>(i)] = midiToFreq(64.0f);
    for (int i = 95; i < 140; ++i)
      audio.denseF0[static_cast<size_t>(i)] = midiToFreq(62.0f);
    audio.f0 = audio.denseF0;
    audio.voicedMask.assign(140, true);
    p.addNote(Note(30, 60, 60.0f));
    p.addNote(Note(60, 90, 64.0f));
    p.addNote(Note(100, 130, 62.0f));
    PitchCurveProcessor::rebuildBaseFromNotes(p);
    initWarpedOriginalDelta(p);
    for (auto& n : p.getNotes())
      n.setF0Values({audio.denseF0.begin() + n.getSrcStartFrame(),
                     audio.denseF0.begin() + n.getSrcEndFrame()});
    PitchCurveProcessor::rebuildBaseFromNotes(p);
    initWarpedOriginalDelta(p);
    for (auto& n : p.getNotes())
      n.setAnalysisSpans({{n.getSrcStartFrame(), n.getSrcEndFrame(),
                           n.getOriginalMidiNote(), n.getOriginalDeltaPitch()}});
    PitchCurveProcessor::rebuildBaseFromNotes(p);
    PitchCurveProcessor::refitUntouchedCurves(p, 0, 140);
  };
  Project p;
  build(p);
  const auto sung = p.getAudioData().f0;
  PitchUndoManager history;
  roll.setUndoManager(&history);
  roll.setEditMode(EditMode::Select);
  roll.setTrackViewMode(false);
  roll.setProject(&p);
  const auto size = roll.getLocalBounds();
  roll.setSize(1800, 400);
  roll.setPixelsPerSecond(pps);
  roll.setScrollX(0);
  roll.setScrollY((MAX_MIDI_NOTE - 66.0f) * h);
  const double scrollX = roll.getScrollX();
  const double pointsAFrame = static_cast<double>(HOP_SIZE) / SAMPLE_RATE * pps;
  const auto xAt = [&](double frame) {
    return static_cast<float>(std::round(PianoRollComponent::pianoKeysWidth +
                                         frame * pointsAFrame - scrollX));
  };
  const auto snap = [&](double frame) {
    return (xAt(frame) - PianoRollComponent::pianoKeysWidth + scrollX) / pointsAFrame;
  };
  const auto yOf = [&](float midi) {
    return header + (MAX_MIDI_NOTE - midi + 0.5f) * h - static_cast<float>(roll.getScrollY());
  };
  const auto note = [&](int index) -> Note& { return p.getNotes()[static_cast<size_t>(index)]; };
  const auto closeTo = [](double a, double b) { return std::abs(a - b) < 0.002; };
  const auto singsTheRecording = [&] {
    float worst = 0.0f;
    for (const auto& n : p.getNotes())
      if (!n.isRest())
        worst = std::max(worst, maxF0ErrorSemitones(p, sung, n.getStartFrame(), n.getEndFrame()));
    if (worst >= 0.02f)
      std::cerr << "edges restored: " << worst << " st from the recording\n";
    return worst < 0.02f;
  };
  const float rowA = yOf(60.0f), rowB = yOf(64.0f), rowC = yOf(62.0f);
  const auto drag = [&](double from, float inward, double to, float row) {
    roll.mouseMove(event(roll, {xAt(from) + inward, row}, 0));
    roll.mouseDown(event(roll, {xAt(from) + inward, row}));
    roll.mouseDrag(event(roll, {xAt(to), row}));
    roll.mouseUp(event(roll, {xAt(to), row}, 0));
  };
  NoteSplitter splitter;
  splitter.setProject(&p);
  using Mode = PianoRollComponent::NoteRestoreMode;
  int added = 0; // steps recorded
  history.onActionAdded = [&added] { ++added; };

  // --- "Edges" in the restore menu -----------------------------------
  // Nothing to restore on a note as the analysis left it.
  CHECK(!roll.canRestore(note(0)) && !splitter.canRestoreEdges(note(0)));
  // Its right edge 2.4 frames in, between two frames: now there is, and it
  // is the edges - not the pitch, which nobody touched.
  drag(60.0, -1.0f, 57.63, rowA);
  CHECK(note(0).getEndFrame() == 58 && note(0).getSrcEndOffset() < -0.3f);
  CHECK(roll.canRestore(note(0)) && splitter.canRestoreEdges(note(0)));
  CHECK(!PianoRollComponent::editsOf(note(0)).any());
  CHECK(!splitter.canRestoreEdges(note(1)) && !splitter.canRestoreEdges(note(2)));
  const int stepsBefore = added;
  roll.resetNoteEdits(note(0), Mode::Edges);
  CHECK(added == stepsBefore + 1); // one step
  CHECK(note(0).getSrcStartFrame() == 30 && note(0).getSrcEndFrame() == 60 &&
        note(0).getEndFrame() == 60);
  CHECK(note(0).getSrcEndOffset() == 0.0f && note(0).getEndOffset() == 0.0f);
  // As the analysis left it again: nothing to restore, and it sings the
  // recording.
  CHECK(!splitter.canRestoreEdges(note(0)) && !roll.canRestore(note(0)));
  CHECK(note(0).exactAnalysisSpan() != nullptr && singsTheRecording());
  history.undo();
  CHECK(note(0).getEndFrame() == 58 && note(0).getSrcEndOffset() < -0.3f &&
        splitter.canRestoreEdges(note(0)));
  history.redo();
  CHECK(note(0).getEndFrame() == 60 && !splitter.canRestoreEdges(note(0)));

  // An edge moved by less than a frame counts (the frame is the same one).
  drag(60.0, -1.0f, 59.8, rowA);
  CHECK(note(0).getEndFrame() == 60 && note(0).getSrcEndOffset() < -0.1f);
  CHECK(splitter.canRestoreEdges(note(0)));
  roll.resetNoteEdits(note(0), Mode::Edges);
  CHECK(note(0).getSrcEndOffset() == 0.0f && !roll.canRestore(note(0)));

  // Both edges of a note, and a note dragged longer than the analysis made
  // it (the third: 100..130, out to 96.4 and 133.3), come back.
  drag(100.0, 1.0f, 96.4, rowC);
  drag(130.0, -1.0f, 133.3, rowC);
  CHECK(note(2).getStartFrame() == 96 && note(2).getEndFrame() == 133);
  CHECK(splitter.canRestoreEdges(note(2)));
  roll.resetNoteEdits(note(2), Mode::Edges);
  CHECK(note(2).getSrcStartFrame() == 100 && note(2).getSrcEndFrame() == 130 &&
        note(2).getSrcStartOffset() == 0.0f && note(2).getSrcEndOffset() == 0.0f);
  CHECK(!roll.canRestore(note(2)) && singsTheRecording());

  // The note next to it keeps its own edge: the first note, taken back to
  // 55, cannot return past the second's left edge once that has come down
  // to 57.4 - it stops there, touching it, and has nothing more to restore.
  drag(60.0, -1.0f, 55.0, rowA);
  drag(60.0, 1.0f, 57.4, rowB);
  CHECK(note(0).getEndFrame() == 55 && note(1).getStartFrame() == 57 &&
        closeTo(note(1).getShownStartFrame(), snap(57.4)));
  CHECK(splitter.canRestoreEdges(note(0)) && splitter.canRestoreEdges(note(1)));
  roll.resetNoteEdits(note(0), Mode::Edges);
  CHECK(note(0).getEndFrame() == 57 && closeTo(note(0).getShownEndFrame(), snap(57.4)));
  CHECK(closeTo(note(0).getShownEndFrame(), note(1).getShownStartFrame()));
  CHECK(!splitter.canRestoreEdges(note(0)));
  // (the second's own edge, out past where the analysis put it, can go back)
  CHECK(splitter.canRestoreEdges(note(1)));
  // With the first note's edge taken back again, both selected: one step
  // puts both where the analysis did, whichever is clicked - the first,
  // stopped by the second at 57.4, goes on to 60 once the second is back.
  drag(57.4, -1.0f, 50.0, rowA);
  note(0).setSelected(true);
  note(1).setSelected(true);
  const int stepsThen = added;
  roll.resetNoteEdits(note(1), Mode::Edges);
  CHECK(added == stepsThen + 1);
  CHECK(note(0).getSrcEndFrame() == 60 && note(1).getSrcStartFrame() == 60 &&
        note(0).getSrcEndOffset() == 0.0f && note(1).getSrcStartOffset() == 0.0f);
  CHECK(!roll.canRestore(note(0)) && !roll.canRestore(note(1)) && singsTheRecording());
  history.undo();
  CHECK(note(0).getEndFrame() == 50 && note(1).getStartFrame() == 57);
  history.redo();
  note(0).setSelected(false);
  note(1).setSelected(false);

  // "All edits" takes the edges too: a dragged edge and a pitch drag, back
  // in one step.
  drag(60.0, -1.0f, 56.3, rowA);
  shiftNote(p, 30, 1.0f);
  CHECK(roll.canRestore(note(0)) && PianoRollComponent::editsOf(note(0)).pitch);
  const int stepsAll = added;
  roll.resetNoteEdits(note(0), Mode::All);
  CHECK(added == stepsAll + 1);
  CHECK(note(0).getSrcEndFrame() == 60 && note(0).getSrcEndOffset() == 0.0f);
  CHECK(std::abs(note(0).getAdjustedMidiNote() - 60.0f) < 1.0e-4f);
  CHECK(!roll.canRestore(note(0)));
  history.undo();
  CHECK(note(0).getEndFrame() == 56 && std::abs(note(0).getAdjustedMidiNote() - 61.0f) < 1.0e-4f);
  history.redo();
  CHECK(note(0).getSrcEndFrame() == 60 && !roll.canRestore(note(0)));

  // --- The white line ends where the edges are ------------------------
  // (the user: the body moved smoothly, "音符裡面的白線卻還是不連續整數的
  // 感覺，你只修了半套"). Read off the picture: the columns that differ with
  // the pitch line shown and hidden, in the first note's rows. The line
  // runs from the note's left edge to its right one - wherever between two
  // frames those are. (To the right one: it ended a frame short of it, and
  // the user saw that once the edge was dragged off the next note - "白線
  // 就會突然斷開且少一段", then "與右側邊界固定一個空間值去連續移動".)
  {
    // The columns from x0 to x1 that have the line in rows top..bottom,
    // and how high it is in the last of them.
    struct Line {
      int first = -1, last = -1, columns = 0;
      float lastY = 0.0f;
    };
    const auto lineIn = [&](int x0, int x1, float top, float bottom) {
      // (the pointer off the notes: what is drawn on a hovered note's edge
      // is drawn over the line)
      roll.mouseMove(event(roll, {xAt(20.0), rowC}, 0));
      const auto area = roll.getLocalBounds();
      roll.setShowDeltaPitch(true);
      const auto with = roll.createComponentSnapshot(area, true, 1.0f);
      roll.setShowDeltaPitch(false);
      const auto without = roll.createComponentSnapshot(area, true, 1.0f);
      roll.setShowDeltaPitch(true);
      Line line;
      for (int x = x0; x <= x1; ++x) {
        float sum = 0.0f;
        int rows = 0;
        for (int y = static_cast<int>(top); y <= static_cast<int>(bottom); ++y)
          if (with.getPixelAt(x, y) != without.getPixelAt(x, y)) {
            sum += static_cast<float>(y) + 0.5f;
            ++rows;
          }
        if (rows > 0) {
          line.first = line.first < 0 ? x : line.first;
          line.last = x;
          line.lastY = sum / static_cast<float>(rows);
          ++line.columns;
        }
      }
      return line;
    };
    const auto lineColumns = [&]() {
      const auto line = lineIn(static_cast<int>(xAt(26.0)), static_cast<int>(xAt(62.0)),
                               rowA - 1.5f * h, rowA + 1.5f * h);
      return std::pair<int, int>{line.first, line.last};
    };
    // How high the line's right end is: the first note's recorded pitch
    // climbs 0.02 a frame from 60 at frame 30.
    const auto endsAtPitch = [&](float midi) {
      const auto line = lineIn(static_cast<int>(xAt(26.0)), static_cast<int>(xAt(62.0)),
                               rowA - 1.5f * h, rowA + 1.5f * h);
      if (std::abs(line.lastY - yOf(midi)) > 2.0f)
        std::cerr << "the line ends at y " << line.lastY << ", pitch " << midi << " is at "
                  << yOf(midi) << "\n";
      return std::abs(line.lastY - yOf(midi)) <= 2.0f;
    };
    const auto near = [](int column, double x) { return std::abs(column - x) <= 2.5; };
    // Touching notes (the first ends where the second starts, at 60): the
    // line runs on from one into the other, in every column between frames
    // 59 and 60.
    {
      const int x0 = static_cast<int>(xAt(59.0)), x1 = static_cast<int>(xAt(60.0));
      CHECK(lineIn(x0, x1, rowB - 1.5f * h, rowA + 1.5f * h).columns == x1 - x0 + 1);
      // The first's edge 0.4 of a frame back - the same frame, 60, and no
      // longer touching: 9 points apart, and no line across them. The
      // first's line ends at its edge.
      drag(60.0, -1.0f, 59.6, rowA);
      CHECK(note(0).getEndFrame() == 60 && note(1).getStartFrame() == 60 &&
            closeTo(note(0).getShownEndFrame(), snap(59.6)));
      const auto apart = lineIn(static_cast<int>(xAt(59.6)) + 3, x1 - 3,
                                rowB - 1.5f * h, rowA + 1.5f * h);
      if (apart.columns != 0)
        std::cerr << "a line across the gap: " << apart.columns << " columns\n";
      CHECK(apart.columns == 0);
      CHECK(near(lineColumns().second, xAt(59.6)));
      roll.resetNoteEdits(note(0), Mode::Edges);
      CHECK(!roll.canRestore(note(0)));
      CHECK(lineIn(x0, x1, rowB - 1.5f * h, rowA + 1.5f * h).columns == x1 - x0 + 1);
    }
    // (the second note out of the way: touching notes' lines join)
    drag(60.0, 1.0f, 64.0, rowB);
    CHECK(note(1).getStartFrame() == 64);
    // (a note next to a dragged edge is refitted to the recording over
    // the base as it bends now: nobody changed its pitch, nothing to restore)
    CHECK(!PianoRollComponent::editsOf(note(0)).any() && !roll.canRestore(note(0)));
    // On whole frames: from the left edge, frame 30, to the right one,
    // frame 60 - level past the last frame, 59, where the recording jumps
    // to the next note's pitch.
    const auto whole = lineColumns();
    if (!(near(whole.first, xAt(30.0)) && near(whole.second, xAt(60.0))))
      std::cerr << "the line on whole frames: columns " << whole.first << ".." << whole.second
                << ", frames 30 and 60 are at " << xAt(30.0) << " and " << xAt(60.0) << "\n";
    CHECK(near(whole.first, xAt(30.0)) && near(whole.second, xAt(60.0)));
    CHECK(endsAtPitch(60.0f + 0.02f * 29.0f));
    int ends = 0;
    for (const double to : {59.4, 58.8, 58.3, 57.63, 57.2, 56.75}) {
      drag(note(0).getShownEndFrame(), -1.0f, to, rowA);
      CHECK(closeTo(note(0).getShownEndFrame(), snap(to)));
      const auto shown = lineColumns();
      if (!near(shown.second, xAt(to)))
        std::cerr << "the line ends at column " << shown.second << ", the edge is at "
                  << xAt(to) << " (edge " << to << ")\n";
      CHECK(near(shown.first, xAt(30.0)) && near(shown.second, xAt(to)));
      // ...at the pitch the recording has there.
      CHECK(endsAtPitch(60.0f + 0.02f * static_cast<float>(to - 30.0)));
      ++ends;
    }
    CHECK(ends == 6);
    // 58.8 and 58.3 are on the same frame (58), 57.63 and 57.2 on another:
    // the line's end is elsewhere all the same - 11 points, not a frame's 23.
    roll.resetNoteEdits(note(0), Mode::Edges);
    for (const double to : {30.4, 29.7, 31.3}) {
      drag(note(0).getShownStartFrame(), 1.0f, to, rowA);
      CHECK(closeTo(note(0).getShownStartFrame(), snap(to)));
      const auto shown = lineColumns();
      if (!near(shown.first, xAt(to)))
        std::cerr << "the line starts at column " << shown.first << ", the edge is at "
                  << xAt(to) << " (edge " << to << ")\n";
      CHECK(near(shown.first, xAt(to)) && near(shown.second, xAt(60.0)));
    }
    roll.resetNoteEdits(note(0), Mode::Edges);
    CHECK(!roll.canRestore(note(0)));
    const auto back = lineColumns();
    CHECK(back == whole);
    roll.resetNoteEdits(note(1), Mode::Edges);
    CHECK(note(1).getStartFrame() == 60 && !roll.canRestore(note(1)));
  }

  // --- Snap on: an edge goes to the grid lines ------------------------
  // 120 BPM, a fixed grid of 1/64: a line every 31.25 ms, 2.6917 frames.
  const auto preferences = EditPreferences::current();
  roll.setTimelineDisplayMode(TimelineDisplayMode::Beats);
  roll.setTimelineTempoBpm(120.0);
  roll.setTimelineGridDivision(TimelineGridDivision::SixtyFourth);
  roll.setTimelineSnap(true);
  const double line = 0.03125 * SAMPLE_RATE / HOP_SIZE; // frames between lines
  const auto lineNear = [&](double frame) { return std::round(frame / line) * line; };
  roll.mouseMove(event(roll, {xAt(60.0) - 1.0f, rowA}, 0));
  roll.mouseDown(event(roll, {xAt(60.0) - 1.0f, rowA}));
  for (const double to : {57.63, 56.9, 55.2, 54.0}) {
    roll.mouseDrag(event(roll, {xAt(to), rowA}));
    // On the line nearest the pointer: not where the pointer is.
    CHECK(closeTo(note(0).getShownEndFrame(), lineNear(snap(to))));
  }
  CHECK(std::abs(lineNear(snap(55.2)) - snap(55.2)) > 0.5); // (a line is not under the pointer)
  roll.mouseUp(event(roll, {xAt(54.0), rowA}, 0));
  CHECK(closeTo(note(0).getShownEndFrame(), lineNear(snap(54.0))));
  CHECK(closeTo(note(0).getExactSrcEndFrame(), lineNear(snap(54.0))));
  // The grid coarser (1/32): the lines twice as far apart.
  roll.setTimelineGridDivision(TimelineGridDivision::ThirtySecond);
  drag(lineNear(snap(54.0)), -1.0f, 57.0, rowA);
  CHECK(closeTo(note(0).getShownEndFrame(), std::round(snap(57.0) / (2.0 * line)) * 2.0 * line));
  // Still stopped by the next note: its left edge is on no line.
  drag(note(0).getShownEndFrame(), -1.0f, 70.0, rowA);
  CHECK(closeTo(note(0).getShownEndFrame(), 60.0));
  // Snap off: under the pointer again.
  roll.setTimelineSnap(false);
  drag(60.0, -1.0f, 57.63, rowA);
  CHECK(closeTo(note(0).getShownEndFrame(), snap(57.63)));
  roll.resetNoteEdits(note(0), Mode::Edges);
  CHECK(!roll.canRestore(note(0)));
  EditPreferences::set(preferences);

  // --- The scissors cut where the pointer is --------------------------
  splitter.setUndoManager(&history);
  {
    const Note before = note(1); // 60..90 at 64
    const double at = 71.37;
    CHECK(splitter.splitNoteAtExactFrame(&note(1), at));
    Note* left = noteAt(p, 60);
    Note* right = noteAt(p, 71);
    CHECK(left != nullptr && right != nullptr);
    if (left && right) {
      // The frames stay whole; the cut is 0.37 past frame 71 on both.
      CHECK(left->getEndFrame() == 71 && left->getSrcEndFrame() == 71 &&
            right->getSrcStartFrame() == 71);
      CHECK(closeTo(left->getShownEndFrame(), at) && closeTo(right->getShownStartFrame(), at));
      CHECK(closeTo(left->getExactSrcEndFrame(), at) && closeTo(right->getExactSrcStartFrame(), at));
      CHECK(left->getSrcStartOffset() == 0.0f && right->getSrcEndOffset() == 0.0f);
      CHECK(singsTheRecording());
      // The cut is found where it is drawn, and the halves glue again.
      CoordinateMapper mapper;
      mapper.setPixelsPerSecond(pps);
      mapper.setPixelsPerSemitone(h);
      splitter.setCoordinateMapper(&mapper);
      const float cutX = static_cast<float>(at * pointsAFrame);
      const float cutY = mapper.midiToY(left->getAdjustedMidiNote()) + 0.5f * h;
      CHECK(splitter.findMergeableNotesAt(cutX, cutY).first == left);
      CHECK(splitter.findMergeableNotesAt(cutX - 8.0f, cutY).first == nullptr);
      CHECK(splitter.mergeNotes(left, right));
    }
    CHECK(note(1).getSrcStartFrame() == 60 && note(1).getSrcEndFrame() == 90 &&
          note(1).getSrcStartOffset() == 0.0f && note(1).getSrcEndOffset() == 0.0f);
    CHECK(note(1).getMidiNote() == before.getMidiNote());
    history.undo(); // the merge
    history.undo(); // the cut
    CHECK(note(1).getSrcEndFrame() == 90 && note(1).getSplitMarks().empty());
    // Within half a frame of an end, a frame is left on that side.
    CHECK(splitter.splitNoteAtExactFrame(&note(1), 60.2));
    CHECK(closeTo(note(1).getShownEndFrame(), 61.0) && note(1).getEndFrame() == 61);
    history.undo();
    // Through the tool: a click cuts under the pointer.
    roll.setEditMode(EditMode::Split);
    // (frame 66.6 is in view; the tool takes no click outside the canvas)
    roll.mouseMove(event(roll, {xAt(66.6), rowB}, 0));
    roll.mouseDown(event(roll, {xAt(66.6), rowB}));
    roll.mouseUp(event(roll, {xAt(66.6), rowB}, 0));
    CHECK(note(1).getEndFrame() == 67 && closeTo(note(1).getShownEndFrame(), snap(66.6)));
    CHECK(std::abs(snap(66.6) - 67.0) > 0.2);
    history.undo();
    roll.setEditMode(EditMode::Select);
    CHECK(note(1).getSrcEndFrame() == 90);

    // Snap on, the scissors cut on the grid (the user, 2026-12-04: "打開 J
    // 的狀態卻沒有反過來，仍然是任意地方而不是吸附格線"). 120 BPM, 1/64: a
    // line every 2.6917 frames; the one nearest the pointer at 68.5 is 67.29.
    roll.setTimelineDisplayMode(TimelineDisplayMode::Beats);
    roll.setTimelineTempoBpm(120.0);
    roll.setTimelineGridDivision(TimelineGridDivision::SixtyFourth);
    roll.setTimelineSnap(true);
    roll.setEditMode(EditMode::Split);
    const auto click = [&](double frame, float row) {
      roll.mouseMove(event(roll, {xAt(frame), row}, 0));
      roll.mouseDown(event(roll, {xAt(frame), row}));
      roll.mouseUp(event(roll, {xAt(frame), row}, 0));
    };
    const auto away = [&] { roll.mouseMove(event(roll, {xAt(20.0), rowC}, 0)); };
    // (the columns of rows top..bottom, from frame `from` to `to`, that
    // differ between two pictures)
    const auto differing = [&](const juce::Image& a, const juce::Image& b, double from,
                               double to, float top, float bottom) {
      std::vector<int> columns;
      for (int x = static_cast<int>(xAt(from)); x <= static_cast<int>(xAt(to)); ++x)
        for (int y = static_cast<int>(top); y <= static_cast<int>(bottom); ++y)
          if (a.getPixelAt(x, y) != b.getPixelAt(x, y)) {
            columns.push_back(x);
            break;
          }
      return columns;
    };
    const auto picture = [&] { return roll.createComponentSnapshot(roll.getLocalBounds(), true, 1.0f); };
    const double cutLine = lineNear(snap(68.5));
    CHECK(std::abs(cutLine - snap(68.5)) > 1.0); // (no line under the pointer)
    {
      // The scissors' line is drawn where the cut will be: on the grid line.
      away();
      const auto bare = picture();
      roll.mouseMove(event(roll, {xAt(68.5), rowB}, 0));
      const auto guided = picture();
      // (read along the middle of the row: a hovered note's body is lit
      // above and below it)
      const auto columns = differing(bare, guided, 61.0, 73.0, rowB, rowB);
      CHECK(!columns.empty());
      if (!columns.empty() && (std::abs(columns.front() - xAt(cutLine)) > 2.5 ||
                               std::abs(columns.back() - xAt(cutLine)) > 2.5))
        std::cerr << "the scissors' line: columns " << columns.front() << ".." << columns.back()
                  << " (" << columns.size() << "), the grid line is at " << xAt(cutLine)
                  << ", the pointer at " << xAt(68.5) << "\n";
      for (const int x : columns)
        CHECK(std::abs(x - xAt(cutLine)) <= 2.5);
    }
    int steps = added;
    click(68.5, rowB);
    CHECK(added == steps + 1);
    CHECK(closeTo(note(1).getShownEndFrame(), cutLine) && closeTo(note(2).getShownStartFrame(), cutLine));
    history.undo();
    CHECK(note(1).getSrcEndFrame() == 90);
    // No line inside the note (1/2 notes: a line every 86.13 frames, none
    // in the first note's 30..60): no cut - on a line, or not made.
    roll.setTimelineGridDivision(TimelineGridDivision::Half);
    const double halfLine = 1.0 * SAMPLE_RATE / HOP_SIZE;
    steps = added;
    click(45.0, rowA);
    CHECK(added == steps && note(0).getEndFrame() == 60 && note(1).getStartFrame() == 60);
    // The second note (60..90) has the line at 86.13: a click anywhere on
    // it cuts there.
    click(70.0, rowB);
    CHECK(added == steps + 1 && closeTo(note(1).getShownEndFrame(), halfLine));
    history.undo();
    // Snap off: under the pointer again.
    roll.setTimelineSnap(false);
    click(68.5, rowB);
    CHECK(closeTo(note(1).getShownEndFrame(), snap(68.5)));
    history.undo();
    EditPreferences::set(preferences);

    // The mark on a cut is where the cut is, between two frames or not
    // (the user: after a cut "莫名其妙多出一條垂直線" - the mark was drawn on
    // the whole frame, 0.37 of a frame beside the cut).
    CHECK(splitter.splitNoteAtExactFrame(&note(1), 68.37));
    CHECK(note(1).getEndFrame() == 68 && closeTo(note(1).getShownEndFrame(), 68.37));
    roll.setEditMode(EditMode::Select);
    away();
    const auto plain = picture();
    roll.setEditMode(EditMode::Split);
    away();
    const auto marked = picture();
    {
      const auto columns = differing(plain, marked, 65.0, 71.5, rowB - 0.3f * h, rowB + 0.3f * h);
      CHECK(!columns.empty());
      for (const int x : columns) {
        if (std::abs(x - xAt(68.37)) > 2.5)
          std::cerr << "the cut's mark: column " << x << ", the cut is at " << xAt(68.37) << "\n";
        CHECK(std::abs(x - xAt(68.37)) <= 2.5);
      }
    }
    // The hovered half's highlight stops at the cut ("邊界凸出去跟隔壁重疊，
    // 照理說邊界只能到剪開的位置而已"): nothing changes over the other half.
    roll.mouseMove(event(roll, {xAt(72.0), rowB}, 0));
    const auto hovered = picture();
    {
      const auto over = differing(marked, hovered, 61.0, 68.37 - 3.0 / pointsAFrame,
                                  rowB - 0.45f * h, rowB + 0.45f * h);
      if (!over.empty())
        std::cerr << "the highlight reaches over the left half: columns " << over.front() << ".."
                  << over.back() << ", the cut is at " << xAt(68.37) << "\n";
      CHECK(over.empty());
      // (and it is drawn: the right half's rows differ past the cut)
      CHECK(!differing(marked, hovered, 68.37 + 4.0 / pointsAFrame, 71.5, rowB - 2.0f * h,
                       rowB + 2.0f * h).empty());
    }
    // The other way round: the left half hovered, nothing over the right.
    roll.mouseMove(event(roll, {xAt(64.0), rowB}, 0));
    {
      const auto over = differing(marked, picture(), 68.37 + 3.0 / pointsAFrame, 71.5,
                                  rowB - 0.45f * h, rowB + 0.45f * h);
      CHECK(over.empty());
    }
    away();
    // An edge of the cut dragged a part of a frame away: the two no longer
    // touch, and are no longer two halves to glue.
    roll.setEditMode(EditMode::Select);
    CHECK(NoteSplitter::continuesFrom(note(1), note(2)));
    drag(68.37, -1.0f, 68.0, rowB);
    CHECK(note(1).getEndFrame() == 68 && closeTo(note(1).getShownEndFrame(), snap(68.0)));
    CHECK(!NoteSplitter::continuesFrom(note(1), note(2)));
    history.undo();
    CHECK(NoteSplitter::continuesFrom(note(1), note(2)));
    history.undo(); // the cut
    CHECK(note(1).getSrcEndFrame() == 90);
    // Two halves that touch: the line goes through the cut frame to frame,
    // as it always did - whatever the pitch of each half. Cut at 67.7 (the
    // right half starts on frame 68, its edge 0.3 before it) and the right
    // half 3 semitones down: at the cut the line is on its way from frame
    // 67 to frame 68, at the pitch played there - the right half does not
    // come in from its edge at its own pitch.
    CHECK(splitter.splitNoteAtExactFrame(&note(1), 67.7));
    CHECK(note(2).getStartFrame() == 68 && note(2).getStartOffset() < -0.2f);
    shiftNote(p, 68, -3.0f);
    {
      away();
      roll.setShowDeltaPitch(true);
      const auto with = picture();
      roll.setShowDeltaPitch(false);
      const auto without = picture();
      roll.setShowDeltaPitch(true);
      const int x = static_cast<int>(xAt(67.7));
      float sum = 0.0f;
      int rows = 0;
      for (int y = static_cast<int>(yOf(64.6f)); y <= static_cast<int>(yOf(60.4f)); ++y)
        if (with.getPixelAt(x, y) != without.getPixelAt(x, y)) {
          sum += static_cast<float>(y) + 0.5f;
          ++rows;
        }
      const auto& played = p.getAudioData().f0;
      const float before = freqToMidi(played[67]), after = freqToMidi(played[68]);
      CHECK(before - after > 0.4f); // (the pitch is on its way down there)
      const float there =
          yOf(before + (after - before) * static_cast<float>(snap(67.7) - 67.0));
      const float shown = rows > 0 ? sum / static_cast<float>(rows) : 0.0f;
      if (std::abs(shown - there) > 4.0f)
        std::cerr << "the line at the cut: y " << shown << ", on the way from frame 67 to 68 it is "
                  << there << " (frame 68 itself: " << yOf(after) << ")\n";
      CHECK(rows > 0 && std::abs(shown - there) <= 4.0f);
    }
    shiftNote(p, 68, 3.0f);
    history.undo(); // the cut
    CHECK(note(1).getSrcEndFrame() == 90);
  }

  // --- Cut and glued again, the note is where it was ------------------
  {
    // The first note with an edge dragged: no longer the detected note, so
    // gluing does not find its analysed pitch by its range. It was centred
    // on 60 (the analysis's); the mean of its recorded pitch is 60.3.
    drag(60.0, -1.0f, 58.4, rowA);
    const Note before = note(0);
    CHECK(before.exactAnalysisSpan() == nullptr && std::abs(before.getMidiNote() - 60.0f) < 1.0e-4f);
    CHECK(splitter.splitNoteAtExactFrame(&note(0), 44.5));
    Note* left = noteAt(p, 30);
    Note* right = note(1).getSrcEndFrame() == 58 ? &note(1) : nullptr;
    CHECK(left != nullptr && right != nullptr);
    if (left && right) {
      // Each half is centred on its own pitch (as a cut always did)...
      CHECK(left->getMidiNote() < 60.2f && right->getMidiNote() > 60.35f);
      CHECK(left->getSplitMarks().size() == 1 && left->getSplitMarks() == right->getSplitMarks());
      // (saved and opened again, the halves still know)
      Project opened;
      CHECK(ProjectSerializer::fromJson(opened, ProjectSerializer::toJson(p)));
      CHECK(opened.getNotes()[0].getSplitMarks() == left->getSplitMarks() &&
            opened.getNotes()[1].getSplitMarks() == right->getSplitMarks());
      CHECK(splitter.mergeNotes(left, right));
    }
    // ...and glued, the note is the one that was cut: centre, edges, pitch.
    const Note& joined = note(0);
    CHECK(joined.getMidiNote() == before.getMidiNote() &&
          joined.getOriginalMidiNote() == before.getOriginalMidiNote());
    CHECK(joined.getSrcStartFrame() == before.getSrcStartFrame() &&
          joined.getSrcEndFrame() == before.getSrcEndFrame() &&
          joined.getSrcEndOffset() == before.getSrcEndOffset());
    CHECK(joined.getSplitMarks().empty() && singsTheRecording());
    CHECK(!PianoRollComponent::editsOf(joined).any());

    // Cut twice and glued in the order it was cut: each glue undoes its cut.
    CHECK(splitter.splitNoteAtExactFrame(&note(0), 44.5));
    const float rightCentre = note(1).getMidiNote();
    CHECK(splitter.splitNoteAtExactFrame(&note(1), 51.2));
    CHECK(note(1).getSplitMarks().size() == 2 && note(2).getSplitMarks().size() == 2);
    CHECK(splitter.mergeNotes(&note(1), &note(2)));
    CHECK(note(1).getMidiNote() == rightCentre && note(1).getSplitMarks().size() == 1);
    CHECK(splitter.mergeNotes(&note(0), &note(1)));
    CHECK(note(0).getMidiNote() == before.getMidiNote() && note(0).getSplitMarks().empty());
    // Not the halves of one cut (the left of the first, the left of the
    // second): centred on what the two sing, as any two notes glued.
    CHECK(splitter.splitNoteAtExactFrame(&note(0), 44.5));
    CHECK(splitter.splitNoteAtExactFrame(&note(1), 51.2));
    CHECK(splitter.mergeNotes(&note(0), &note(1)));
    CHECK(note(0).getSplitMarks().empty() && note(0).getMidiNote() != before.getMidiNote());
    for (int i = 0; i < 9; ++i) // 5 cuts, 4 glues
      history.undo();
    // Two cuts that leave every piece on the note's centre (the cuts that
    // are not the user's, FryNoteCuts.h) are two cuts all the same: the
    // left piece of the first and the left piece of the second are not the
    // halves of one.
    CHECK(splitter.splitNoteAtFrame(&note(0), 44, true));
    CHECK(splitter.splitNoteAtFrame(&note(1), 51, true));
    CHECK(note(0).getMidiNote() == before.getMidiNote() && note(1).getMidiNote() == before.getMidiNote());
    CHECK(note(1).getSplitMarks().size() == 2 &&
          note(1).getSplitMarks()[0].token != note(1).getSplitMarks()[1].token);
    CHECK(splitter.mergeNotes(&note(0), &note(1)));
    CHECK(note(0).getSplitMarks().empty() && note(0).getMidiNote() != before.getMidiNote());
    for (int i = 0; i < 3; ++i)
      history.undo();
    CHECK(note(0).getSrcEndFrame() == before.getSrcEndFrame() &&
          note(0).getMidiNote() == before.getMidiNote());
    roll.resetNoteEdits(note(0), Mode::Edges);
    CHECK(!roll.canRestore(note(0)));
  }

  roll.setProject(nullptr);
  roll.setUndoManager(nullptr);
  roll.setPixelsPerSecond(was);
  roll.setSize(size.getWidth(), size.getHeight());
}

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  aWarpDragLeavesEveryNoteAtItsFit();
  aFittedNoteIsFittedWhenOpenedAgain();
  stretchedEditedNoteLeavesOnlyTheEdit();
  editedNoteShortenedNextToLowNoteFollowsRecording();
  {
    PianoRollComponent scratchRoll;
    scratchRoll.setSize(800, 400);
    warpedDeleteShiftedPieceResizeMergeRestoresAnalysis(scratchRoll);
    warpedRestoreAllEditsSingsRecording(scratchRoll);
    warpedRestorePitchNextToShiftedNeighbour(scratchRoll);
    warpedRestorePitchThenNeighbourKeepsBoundary(scratchRoll);
    dragThenRestoreNeighbourThenUndoAll(scratchRoll);
  }
  warpedQuarteredShiftedPairMergeRestoresAnalysis();
  warpedResplitShiftedCrossNoteMergeRestoresAnalysis();
  Project a, b;
  for (auto* project : {&a, &b}) {
    project->getAudioData().sampleRate = SAMPLE_RATE;
    project->getAudioData().f0.assign(50, 440.0f);
    project->getAudioData().basePitch.assign(50, 88.0f);
    project->getAudioData().deltaPitch.assign(50, 0.0f);
    project->addNote(Note(3, 20, 88));
  }
  PianoRollComponent roll;
  PitchUndoManager history;
  roll.setSize(800, 400);
  roll.setProject(&a);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(true);
  roll.setScrollX(0); roll.setScrollY(0);
  auto regions = std::make_shared<std::vector<MainViewRegionPreview>>();
  MainViewRegionPreview first;
  first.active = true; first.sourceProject = &a; first.startSeconds = 0; first.endSeconds = 0.5;
  regions->push_back(first);
  MainViewRegionPreview second;
  second.project = std::make_shared<Project>(b);
  second.sourceProject = &b; second.startSeconds = 1; second.endSeconds = 1.5;
  second.projectHostOffsetSeconds = 1;
  regions->push_back(second);
  roll.setRegionPreviews(regions);
  bool bAlive = true;
  int aRenders = 0, bRenders = 0;
  roll.onPitchEditFinished = [&] { ++aRenders; };
  roll.getTrackEditTargets = [&] {
    return std::vector<TrackPitchMacroTarget>{
        {&a, {{0, 50}}, [] { return true; }, {}},
        {&b, {{0, 50}}, [&] { return bAlive; }, [&](bool render) { if (render) ++bRenders; }}};
  };
  const float h = roll.getPixelsPerSemitone();
  const float header = PianoRollComponent::headerHeight;
  // A newly focused region can be published before its analysis completes.
  // Its canvas then gains notes, but selection must also receive the new
  // source binding without recreating the component/editor.
  (*regions)[0].sourceProject = nullptr;
  roll.setRegionPreviews(regions);
  CHECK(roll.beginTrackGesture(event(roll, {31, header + 1})));
  roll.updateTrackGesture(event(roll, {220, header + 3*h}));
  roll.finishTrackGesture();
  CHECK(!a.getNotes()[0].isSelected());
  a.getNotes()[0].setSelected(false);
  b.getNotes()[0].setSelected(false);
  auto analyzedRegions = std::make_shared<std::vector<MainViewRegionPreview>>(*regions);
  (*analyzedRegions)[0].sourceProject = &a;
  roll.setRegionPreviews(analyzedRegions);
  CHECK(roll.beginTrackGesture(event(roll, {31, header + 1})));
  roll.updateTrackGesture(event(roll, {220, header + 3*h}));
  roll.finishTrackGesture();
  CHECK(a.getNotes()[0].isSelected() && b.getNotes()[0].isSelected());
  CHECK(second.project->getNotes()[0].isSelected());
  CHECK(!history.canUndo());
  const float x = PianoRollComponent::pianoKeysWidth + framesToSeconds(10) * roll.getPixelsPerSecond();
  CHECK(roll.beginTrackGesture(event(roll, {x, header + 1.5f*h})));
  roll.updateTrackGesture(event(roll, {x, header + 0.5f*h}));
  roll.finishTrackGesture();
  CHECK(a.getNotes()[0].getMidiNote() == 89 && b.getNotes()[0].getMidiNote() == 89);
  CHECK(history.getUndoName() == "Drag Track Notes");
  CHECK(aRenders == 1 && bRenders == 1);
  bAlive = false;
  history.undo();
  CHECK(a.getNotes()[0].getMidiNote() == 88 && b.getNotes()[0].getMidiNote() == 89);
  CHECK(bRenders == 1);
  history.redo();
  CHECK(a.getNotes()[0].getMidiNote() == 89);
  // A note in an overlapping peer region must get hover/tools even when
  // the bound region covers that same timeline position at another pitch.
  bAlive = true;
  a.getNotes()[0].setMidiNote(88);
  b.getNotes()[0].setMidiNote(86);
  auto peers = std::make_shared<std::vector<MainViewRegionPreview>>(*analyzedRegions);
  (*peers)[0].key = "a";
  (*peers)[0].active = true;
  (*peers)[0].project = std::make_shared<Project>(a);
  (*peers)[1].key = "b";
  (*peers)[1].active = false;
  (*peers)[1].startSeconds = 0;
  (*peers)[1].endSeconds = 0.5;
  (*peers)[1].projectHostOffsetSeconds = 0;
  (*peers)[1].project = std::make_shared<Project>(b);
  roll.setRegionPreviews(peers);
  juce::String routed;
  roll.onInactiveRegionClicked = [&](const juce::String& key) {
    routed = key;
    roll.setProject(key == "a" ? &a : &b);
    roll.setTimelineDisplayOffset(0);
    (*peers)[0].active = key == "a";
    (*peers)[1].active = key == "b";
    roll.setRegionPreviews(peers);
  };
  roll.mouseMove(event(roll, {x, header + 3.5f*h}, 0));
  CHECK(routed == "b" && roll.getProject() == &b);
  // Hover returns to A without a selection/activation click.
  roll.mouseMove(event(roll, {x, header + 1.5f*h}, 0));
  CHECK(routed == "a" && roll.getProject() == &a);
  // Flags affect only routing metadata, not which overlapping note can be hit.
  (*peers)[0].active = false;
  (*peers)[1].active = true;
  roll.setRegionPreviews(peers);
  routed.clear();
  roll.mouseMove(event(roll, {x, header + 3.5f*h}, 0));
  CHECK(routed == "b");
  // Clip Mode retains its existing local hover behavior.
  roll.setTrackViewMode(false);
  roll.setProject(&a);
  routed.clear();
  roll.mouseMove(event(roll, {x, header + 3.5f*h}, 0));
  CHECK(routed.isEmpty() && roll.getProject() == &a);

  // Select-mode left-edge resize expands frame coverage while preserving the
  // note's pitch center and keeping the pitch contour spike-free.
  Project c;
  c.getAudioData().sampleRate = SAMPLE_RATE;
  c.getAudioData().melSpectrogram.resize(60);
  c.getAudioData().denseF0.assign(60, midiToFreq(86.0f));
  for (int i = 20; i < 40; ++i)
    c.getAudioData().denseF0[static_cast<size_t>(i)] = midiToFreq(88.0f);
  c.getAudioData().f0 = c.getAudioData().denseF0;
  c.getAudioData().voicedMask.assign(60, true);
  c.addNote(Note(20, 40, 88.0f));
  PitchCurveProcessor::rebuildBaseFromNotes(c);

  PitchUndoManager resizeHistory;
  roll.setUndoManager(&resizeHistory);
  roll.setEditMode(EditMode::Select);
  roll.setTrackViewMode(false);
  roll.setProject(&c);
  roll.setScrollX(0);
  roll.setScrollY(0);

  const float pps = roll.getPixelsPerSecond();
  const float leftEdgeX = PianoRollComponent::pianoKeysWidth + framesToSeconds(20) * pps;
  const float dragTargetX = PianoRollComponent::pianoKeysWidth + framesToSeconds(10) * pps;
  const float noteCenterY = header + 1.5f * h;

  roll.mouseMove(event(roll, {leftEdgeX, noteCenterY}, 0));
  roll.mouseDown(event(roll, {leftEdgeX, noteCenterY}));
  roll.mouseDrag(event(roll, {dragTargetX, noteCenterY}));
  roll.mouseUp(event(roll, {dragTargetX, noteCenterY}, 0));

  CHECK(c.getNotes().size() == 1);
  CHECK(c.getNotes()[0].getStartFrame() == 10 && c.getNotes()[0].getEndFrame() == 40);
  CHECK(c.getNotes()[0].getSrcStartFrame() == 10 && c.getNotes()[0].getSrcEndFrame() == 40);
  CHECK(c.getAudioData().warpMap.isIdentity());
  CHECK(std::abs(c.getNotes()[0].getMidiNote() - 88.0f) < 0.01f);
  CHECK(std::abs(c.getNotes()[0].getOriginalMidiNote() - 88.0f) < 0.01f);
  CHECK(c.getNotes()[0].getF0Values().size() == 30);
  CHECK(c.getNotes()[0].getOriginalDeltaPitch().size() == 30);
  for (int i = 10; i < 20; ++i)
    CHECK(std::abs(freqToMidi(c.getAudioData().f0[static_cast<size_t>(i)]) - 86.0f) < 0.05f);
  for (int i = 20; i < 40; ++i)
    CHECK(std::abs(freqToMidi(c.getAudioData().f0[static_cast<size_t>(i)]) - 88.0f) < 0.05f);
  CHECK(resizeHistory.canUndo());
  CHECK(resizeHistory.getUndoName() == "Resize Note");

  resizeHistory.undo();
  CHECK(c.getNotes()[0].getStartFrame() == 20 && c.getNotes()[0].getEndFrame() == 40);
  CHECK(c.getNotes()[0].getSrcStartFrame() == 20 && c.getNotes()[0].getSrcEndFrame() == 40);
  CHECK(std::abs(c.getNotes()[0].getMidiNote() - 88.0f) < 0.01f);

  resizeHistory.redo();
  CHECK(c.getNotes()[0].getStartFrame() == 10 && c.getNotes()[0].getEndFrame() == 40);
  CHECK(std::abs(c.getNotes()[0].getMidiNote() - 88.0f) < 0.01f);

  // Backspace deletes selected notes with Undo/Redo support.
  c.getNotes()[0].setSelected(true);
  CHECK(roll.keyPressed(juce::KeyPress(juce::KeyPress::backspaceKey)));
  CHECK(c.getNotes().empty());
  CHECK(resizeHistory.getUndoName() == "Delete Note");

  resizeHistory.undo();
  CHECK(c.getNotes().size() == 1);
  CHECK(c.getNotes()[0].getStartFrame() == 10 && c.getNotes()[0].getEndFrame() == 40);

  resizeHistory.redo();
  CHECK(c.getNotes().empty());

  // Resizing a warped note adjacent to another pitch preserves its pitch center
  // and does not introduce a boundary spike on either note.
  Project d;
  d.getAudioData().sampleRate = SAMPLE_RATE;
  d.getAudioData().melSpectrogram.resize(80);
  d.getAudioData().denseF0.assign(80, midiToFreq(88.0f));
  for (int i = 0; i < 20; ++i)
    d.getAudioData().denseF0[static_cast<size_t>(i)] = midiToFreq(82.0f);
  for (int i = 32; i < 80; ++i)
    d.getAudioData().denseF0[static_cast<size_t>(i)] = midiToFreq(76.0f);
  d.getAudioData().f0 = d.getAudioData().denseF0;
  d.getAudioData().voicedMask.assign(80, true);
  d.getAudioData().warpMap.setLength(80.0);
  d.getAudioData().warpMap.setAnchors({{50.0, 60.0}});

  Note leftNote(0, 24, 82.0f);
  leftNote.setSrcStartFrame(0);
  leftNote.setSrcEndFrame(20);
  Note rightNote(24, 48, 88.0f);
  rightNote.setSrcStartFrame(20);
  rightNote.setSrcEndFrame(40);
  d.addNote(leftNote);
  d.addNote(rightNote);
  PitchCurveProcessor::rebuildBaseFromNotes(d);
  initWarpedOriginalDelta(d);
  PitchCurveProcessor::rebuildBaseFromNotes(d);
  // As a loaded project is: unedited notes sing the recording through the
  // warp. Frames 23 and 24 play recorded frames 19.08 and 19.92, either side
  // of the 82 -> 88 step, so each reads a little toward the other note.
  PitchCurveProcessor::refitUntouchedCurves(d, 0, 80);

  const float f0LeftBoundaryBefore = d.getAudioData().f0[23];
  const float f0RightBoundaryBefore = d.getAudioData().f0[24];
  CHECK(std::abs(freqToMidi(f0LeftBoundaryBefore) - 82.0f) < 0.6f);
  CHECK(std::abs(freqToMidi(f0RightBoundaryBefore) - 88.0f) < 0.6f);

  PitchUndoManager warpResizeHistory;
  roll.setUndoManager(&warpResizeHistory);
  roll.setProject(&d);
  roll.setScrollX(0);
  roll.setScrollY(0);

  const float rightEdgeX = PianoRollComponent::pianoKeysWidth + framesToSeconds(48) * pps;
  const float dragRightTargetX = PianoRollComponent::pianoKeysWidth + framesToSeconds(36) * pps;

  roll.mouseMove(event(roll, {rightEdgeX, noteCenterY}, 0));
  roll.mouseDown(event(roll, {rightEdgeX, noteCenterY}));
  roll.mouseDrag(event(roll, {dragRightTargetX, noteCenterY}));
  roll.mouseUp(event(roll, {dragRightTargetX, noteCenterY}, 0));

  CHECK(d.getNotes().size() == 2);
  CHECK(std::abs(d.getNotes()[1].getMidiNote() - 88.0f) < 0.01f);
  CHECK(std::abs(d.getNotes()[1].getOriginalMidiNote() - 88.0f) < 0.01f);
  CHECK(d.getNotes()[1].getStartFrame() == 24 && d.getNotes()[1].getEndFrame() == 36);
  CHECK(d.getNotes()[1].getSrcStartFrame() == 20 && d.getNotes()[1].getSrcEndFrame() == 30);
  CHECK(!d.getAudioData().warpMap.isIdentity());
  CHECK(std::abs(freqToMidi(d.getAudioData().f0[23]) - freqToMidi(f0LeftBoundaryBefore)) < 0.05f);
  CHECK(std::abs(freqToMidi(d.getAudioData().f0[24]) - freqToMidi(f0RightBoundaryBefore)) < 0.05f);
  CHECK(std::abs(freqToMidi(d.getAudioData().f0[28]) - 88.0f) < 0.05f);

  // Wiggling a note boundary across multiple mouseDrag steps must not
  // cumulatively drift neighbouring notes' white pitch curve, and dragging the
  // boundary back to re-touch the neighbour must leave f0 unchanged.
  Project e;
  e.getAudioData().sampleRate = SAMPLE_RATE;
  e.getAudioData().melSpectrogram.resize(80);
  e.getAudioData().denseF0.assign(80, midiToFreq(58.0f));
  for (int i = 0; i < 20; ++i)
    e.getAudioData().denseF0[static_cast<size_t>(i)] =
        (i >= 15) ? midiToFreq(45.0f) : midiToFreq(55.1f);
  for (int i = 20; i < 40; ++i)
    e.getAudioData().denseF0[static_cast<size_t>(i)] =
        (i < 22) ? midiToFreq(45.0f) : midiToFreq(55.4f);
  e.getAudioData().f0 = e.getAudioData().denseF0;
  e.getAudioData().voicedMask.assign(80, true);
  e.getAudioData().warpMap.setLength(80.0);
  e.getAudioData().warpMap.setAnchors({{60.0, 72.0}});

  Note eLeft(0, 24, 55.1f);
  eLeft.setSrcStartFrame(0);
  eLeft.setSrcEndFrame(20);
  Note eRight(24, 48, 55.4f);
  eRight.setSrcStartFrame(20);
  eRight.setSrcEndFrame(40);
  Note eThird(48, 72, 58.0f);
  eThird.setSrcStartFrame(40);
  eThird.setSrcEndFrame(60);
  e.addNote(eLeft);
  e.addNote(eRight);
  e.addNote(eThird);
  PitchCurveProcessor::rebuildBaseFromNotes(e);
  initWarpedOriginalDelta(e);
  PitchCurveProcessor::rebuildBaseFromNotes(e);
  PitchCurveProcessor::refitUntouchedCurves(e, 0, 80); // as a loaded project is
  const auto initialEF0 = e.getAudioData().f0;

  PitchUndoManager wiggleHistory;
  roll.setUndoManager(&wiggleHistory);
  roll.setProject(&e);
  roll.setScrollX(0);
  roll.setScrollY((MAX_MIDI_NOTE - 58.0f) * h);

  const float eRightLeftEdgeX = PianoRollComponent::pianoKeysWidth + framesToSeconds(24) * pps;
  const float eWiggleAx = PianoRollComponent::pianoKeysWidth + framesToSeconds(30) * pps;
  const float eWiggleBx = PianoRollComponent::pianoKeysWidth + framesToSeconds(33) * pps;
  const float eRightCenterY =
      header + (MAX_MIDI_NOTE - 55.4f) * h - static_cast<float>(roll.getScrollY()) + 0.5f * h;

  roll.mouseMove(event(roll, {eRightLeftEdgeX, eRightCenterY}, 0));
  roll.mouseDown(event(roll, {eRightLeftEdgeX, eRightCenterY}));
  for (int step = 0; step < 10; ++step)
    roll.mouseDrag(event(roll, {(step % 2 == 0) ? eWiggleBx : eWiggleAx, eRightCenterY}));
  roll.mouseUp(event(roll, {eWiggleAx, eRightCenterY}, 0));

  CHECK(e.getNotes()[1].getStartFrame() == 30);
  for (int i = 0; i < 24; ++i)
  {
    const float gotMidi = freqToMidi(e.getAudioData().f0[static_cast<size_t>(i)]);
    const float expMidi = freqToMidi(initialEF0[static_cast<size_t>(i)]);
    CHECK(std::abs(gotMidi - expMidi) < 0.02f);
  }

  roll.mouseMove(event(roll, {eWiggleAx, eRightCenterY}, 0));
  roll.mouseDown(event(roll, {eWiggleAx, eRightCenterY}));
  roll.mouseDrag(event(roll, {eRightLeftEdgeX, eRightCenterY}));
  roll.mouseUp(event(roll, {eRightLeftEdgeX, eRightCenterY}, 0));

  CHECK(e.getNotes()[1].getStartFrame() == 24);
  for (int i = 0; i < 48; ++i)
  {
    const float got = e.getAudioData().f0[static_cast<size_t>(i)];
    const float exp = initialEF0[static_cast<size_t>(i)];
    CHECK(std::abs(got - exp) < 0.02f);
  }

  warpedSplitMergeAndDeletePreservePitchCurve(roll);
  anEdgeGoesBetweenTwoFrames(roll);
  edgesRestoredSnappedAndCutWhereThePointerIs(roll);

  std::cout << "Track gesture tests passed\n";
}
