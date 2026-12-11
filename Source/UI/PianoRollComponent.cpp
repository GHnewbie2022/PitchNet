#include "PianoRollComponent.h"
#include "SynthEngineColours.h"
#include "../Utils/FryDetector.h"
#include <map>
#include "../Utils/PitchMacroScope.h"
#include "../Utils/AppLogger.h"
#include "../Undo/AmplitudeAction.h"
#include "../Undo/GainEditAction.h"
#include "../Audio/BreathNotes.h"
#include "../Audio/NoteTiming.h"
#include "../Utils/BasePitchCurve.h"
#include "../Utils/CurveResampler.h"
#include "../Utils/Constants.h"
#include "../Utils/Localization.h"
#include "../Utils/UI/TimecodeFont.h"
#include "../Utils/UI/Theme.h"
#include "../Utils/PitchCurveProcessor.h"
#include "../Utils/ScaleUtils.h"
#include "../Undo/NoteActions.h"
#include "../Undo/SynthChoiceAction.h"
#include "../Undo/HighsCrossoverAction.h"
#include "../Audio/Synthesis/HighsCrossover.h"
#include "PianoRoll/BreathSibilanceRenderer.h"
#include "PianoRoll/PaintCulling.h"
#include "PianoRoll/LayerStrip.h"
#include "PianoRoll/FrameMonitor.h"
#include "PianoRoll/PianoRollViewHelpers.h"
#include "PianoRoll/VisualWaveformEnvelope.h"
#include "PianoRoll/States/LoopDragHandler.h"
#include "PianoRoll/States/SelectHandler.h"
#include "PianoRoll/States/SplitHandler.h"
#include "PianoRoll/States/PitchShaperHandler.h"
#include "PianoRoll/States/WarpHandler.h"
#include "Components/PitchPopupMenu.h"
#include "Components/CanvasPopupMenu.h"
#include "../Undo/KeyFlagEdits.h"
#include "BinaryData.h"
#include <array>
#include <algorithm>
#include <cmath>
#include "../Utils/EditClock.h"
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace
{
  juce::Image createSplitCursorImage()
  {
    auto image = juce::ImageFileFormat::loadFrom(
        BinaryData::splitcursor_png,
        static_cast<size_t>(BinaryData::splitcursor_pngSize));
    return theme::recolour(image.rescaled(image.getWidth() / 2, image.getHeight() / 2,
                                          juce::Graphics::highResamplingQuality));
  }

  juce::Image createMergeCursorImage()
  {
    auto image = juce::ImageFileFormat::loadFrom(
        BinaryData::mergecursor_png,
        static_cast<size_t>(BinaryData::mergecursor_pngSize));
    return theme::recolour(image.rescaled(image.getWidth() / 2, (image.getHeight() + 1) / 2,
                                          juce::Graphics::highResamplingQuality));
  }

  juce::Image createZoomCursorImage()
  {
    auto image = juce::ImageFileFormat::loadFrom(
        BinaryData::zoom_png,
        static_cast<size_t>(BinaryData::zoom_pngSize));
    return theme::recolour(image.rescaled(image.getWidth() / 2, (image.getHeight() + 1) / 2,
                                          juce::Graphics::highResamplingQuality));
  }

  using pianoRollView::getScaleAccentColour;
  using pianoRollView::isBlackKey;
  using pianoRollView::ScaleToneState;
  using pianoRollView::getScaleToneState;
  using pianoRollView::isMultipleOf;

  int normalizeTimelineBeatDenominator(int denominator)
  {
    denominator = juce::jlimit(1, 32, denominator);
    int normalized = 1;
    while (normalized < denominator)
      normalized <<= 1;
    const int lower = normalized >> 1;
    if (lower >= 1 && (denominator - lower) < (normalized - denominator))
      normalized = lower;
    return juce::jlimit(1, 32, normalized);
  }

  double gridDivisionToQuarterNotes(TimelineGridDivision division)
  {
    switch (division)
    {
    case TimelineGridDivision::Adaptive: // see getTimelineGridSeconds
      return 1.0;
    case TimelineGridDivision::Whole:
      return 4.0;
    case TimelineGridDivision::Half:
      return 2.0;
    case TimelineGridDivision::Quarter:
      return 1.0;
    case TimelineGridDivision::Eighth:
      return 0.5;
    case TimelineGridDivision::Sixteenth:
      return 0.25;
    case TimelineGridDivision::ThirtySecond:
      return 0.125;
    case TimelineGridDivision::SixtyFourth:
      return 0.0625;
    }
    return 1.0;
  }

  // Curves are saved to 4 decimals (ProjectSerializer): read back, a note's
  // analysed curve is up to 5e-5 semitones from the analysis's own. The same
  // curve within 1e-3 semitones (0.1 cent) - exactly equal, every note of a
  // saved or cached project counted as pitch-edited (2026-12-02, the user's
  // M1: the restore menu's Pitch lit on a note never touched).
  constexpr float kSameCurveSemitones = 1.0e-3f;
  bool sameCurve(const std::vector<float>& a, const std::vector<float>& b)
  {
    if (a.size() != b.size())
      return false;
    for (size_t i = 0; i < a.size(); ++i)
      if (std::abs(a[i] - b[i]) > kSameCurveSemitones)
        return false;
    return true;
  }

  struct NoteEditState
  {
    float midiNote;
    float pitchOffset;
    float volumeDb;
    float sibilantBalance;
    float formantShift;
    float tiltLeft;
    float tiltRight;
    float vibrato;
    float pitchDrift;
    int smoothLeftFrames;
    int smoothRightFrames;
    float deltaScale;
    float deltaOffset;
    std::vector<float> bakedDeltaPitch;
    std::vector<float> deltaPitch;
    float originalMidiNote;
    std::vector<float> originalDeltaPitch;
    std::vector<float> frozenTilt;

    static NoteEditState capture(const Note& note)
    {
      return {note.getMidiNote(), note.getPitchOffset(), note.getVolumeDb(),
              note.getSibilantBalance(), note.getFormantShift(),
              note.getTiltLeft(), note.getTiltRight(), note.getVibrato(), note.getPitchDrift(),
              note.getSmoothLeftFrames(), note.getSmoothRightFrames(),
              note.getDeltaScale(), note.getDeltaOffset(),
              note.getBakedDeltaPitch(), note.getDeltaPitch(),
              note.getOriginalMidiNote(), note.getOriginalDeltaPitch(),
              note.getFrozenTilt()};
    }

    // The unedited pitch: what the analysis gave the note when it is a
    // detected note (merges and splits rewrite the note's own "original"
    // centre and curve with the edited pitch), else the note's originals.
    static NoteEditState defaultsFor(const Note& note)
    {
      if (const auto* span = note.exactAnalysisSpan())
        return {span->midi, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f,
                0, 0, 1.0f, 0.0f, {}, span->originalDelta,
                span->midi, span->originalDelta};
      return {note.getOriginalMidiNote(), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f,
              0, 0, 1.0f, 0.0f, {}, note.getOriginalDeltaPitch(),
              note.getOriginalMidiNote(), note.getOriginalDeltaPitch()};
    }

    // The same edit state. The scratch deltaPitch of a note with an analysed
    // curve is left out, as in hasPitchEdits (it is empty after a fresh scan
    // and filled when a drag starts, without the note being edited).
    bool sameAs(const NoteEditState& other, const Note& note) const
    {
      return midiNote == other.midiNote && pitchOffset == other.pitchOffset &&
             volumeDb == other.volumeDb && sibilantBalance == other.sibilantBalance &&
             formantShift == other.formantShift && tiltLeft == other.tiltLeft &&
             tiltRight == other.tiltRight && vibrato == other.vibrato &&
             pitchDrift == other.pitchDrift && smoothLeftFrames == other.smoothLeftFrames &&
             smoothRightFrames == other.smoothRightFrames && deltaScale == other.deltaScale &&
             deltaOffset == other.deltaOffset && bakedDeltaPitch == other.bakedDeltaPitch &&
             (note.hasOriginalDeltaPitch() || deltaPitch == other.deltaPitch) &&
             originalMidiNote == other.originalMidiNote &&
             sameCurve(originalDeltaPitch, other.originalDeltaPitch) && frozenTilt == other.frozenTilt;
    }

    void applyTo(Note& note) const
    {
      note.setMidiNote(midiNote);
      note.setPitchOffset(pitchOffset);
      note.setVolumeDb(volumeDb);
      note.setSibilantBalance(sibilantBalance);
      note.setFormantShift(formantShift);
      note.setTiltLeft(tiltLeft);
      note.setTiltRight(tiltRight);
      note.setVibrato(vibrato);
      note.setPitchDrift(pitchDrift);
      note.setSmoothLeftFrames(smoothLeftFrames);
      note.setSmoothRightFrames(smoothRightFrames);
      note.setDeltaScale(deltaScale);
      note.setDeltaOffset(deltaOffset);
      note.setBakedDeltaPitch(bakedDeltaPitch);
      note.setDeltaPitch(deltaPitch);
      note.setOriginalMidiNote(originalMidiNote);
      note.setOriginalDeltaPitch(originalDeltaPitch);
      note.setFrozenTilt(frozenTilt);
      note.markDirty();
      note.markSynthDirty();
    }
  };

  // Note::deltaPitch is only the active contour when the note has no
  // analysed originalDeltaPitch (legacy projects). Otherwise it is a scratch
  // copy that stays empty after a fresh scan and is filled from the global
  // curve when a drag starts, so comparing it to the original would flag
  // every untouched note as pitch-edited. Real contour edits live in
  // bakedDeltaPitch, which is compared separately.
  bool hasUnrenderedDeltaEdit(const Note& note, const NoteEditState& current,
                              const NoteEditState& defaults)
  {
    if (note.hasOriginalDeltaPitch())
      return false;
    return current.deltaPitch != defaults.deltaPitch;
  }

  // The analysed curve differs from the analysis's - and somebody changed
  // the note's pitch. A note nobody touched (no drag, tool or drawn curve,
  // centred where the analysis put it) sings the recording, and its curve is
  // refitted to the recording whenever the base under it bends: a
  // neighbour's edge dragged, a neighbour moved
  // (PitchCurveProcessor::refitUntouchedCurves). That is not an edit of this
  // note (2026-12-04: with a neighbour's edge dragged 4 frames away, the
  // restore menu's Pitch lit on a note never touched - and on a note just
  // put back with "Edges").
  bool curveEdited(const Note& note, const NoteEditState& current,
                   const NoteEditState& defaults)
  {
    if (sameCurve(current.originalDeltaPitch, defaults.originalDeltaPitch))
      return false;
    return !(note.isPitchUntouched() && current.midiNote == defaults.midiNote &&
             current.originalMidiNote == defaults.originalMidiNote);
  }

  bool hasPitchEdits(const Note& note)
  {
    const auto current = NoteEditState::capture(note);
    const auto defaults = NoteEditState::defaultsFor(note);
    return current.midiNote != defaults.midiNote ||
           current.pitchOffset != defaults.pitchOffset ||
           current.tiltLeft != defaults.tiltLeft ||
           current.tiltRight != defaults.tiltRight ||
           current.vibrato != defaults.vibrato ||
           current.pitchDrift != defaults.pitchDrift ||
           current.smoothLeftFrames != defaults.smoothLeftFrames ||
           current.smoothRightFrames != defaults.smoothRightFrames ||
           current.deltaScale != defaults.deltaScale ||
           current.deltaOffset != defaults.deltaOffset ||
           current.bakedDeltaPitch != defaults.bakedDeltaPitch ||
           current.originalMidiNote != defaults.originalMidiNote ||
           curveEdited(note, current, defaults) ||
           current.frozenTilt != defaults.frozenTilt ||
           hasUnrenderedDeltaEdit(note, current, defaults);
  }

  bool hasFormantEdits(const Note& note) { return note.getFormantShift() != 0.0f; }
  bool hasAmplitudeEdits(const Note& note)
  {
    return note.getVolumeDb() != 0.0f || note.getSibilantBalance() != 0.0f;
  }

  // Which of the pitch fields differ from the analysis's (a diagnostic).
  juce::StringArray pitchEditFieldsOf(const Note& note)
  {
    const auto current = NoteEditState::capture(note);
    const auto defaults = NoteEditState::defaultsFor(note);
    juce::StringArray fields;
    const auto check = [&fields](bool differs, const char* name)
    {
      if (differs)
        fields.add(name);
    };
    check(current.midiNote != defaults.midiNote, "midiNote");
    check(current.pitchOffset != defaults.pitchOffset, "pitchOffset");
    check(current.tiltLeft != defaults.tiltLeft, "tiltLeft");
    check(current.tiltRight != defaults.tiltRight, "tiltRight");
    check(current.vibrato != defaults.vibrato, "vibrato");
    check(current.pitchDrift != defaults.pitchDrift, "pitchDrift");
    check(current.smoothLeftFrames != defaults.smoothLeftFrames, "smoothLeftFrames");
    check(current.smoothRightFrames != defaults.smoothRightFrames, "smoothRightFrames");
    check(current.deltaScale != defaults.deltaScale, "deltaScale");
    check(current.deltaOffset != defaults.deltaOffset, "deltaOffset");
    check(current.bakedDeltaPitch != defaults.bakedDeltaPitch, "bakedDeltaPitch");
    check(current.originalMidiNote != defaults.originalMidiNote, "originalMidiNote");
    check(curveEdited(note, current, defaults), "originalDeltaPitch");
    check(current.frozenTilt != defaults.frozenTilt, "frozenTilt");
    check(hasUnrenderedDeltaEdit(note, current, defaults), "unrenderedDelta");
    return fields;
  }

  // Several actions as one history step: redone in order, undone backwards.
  class SequenceAction final : public UndoableAction
  {
  public:
    SequenceAction(std::vector<std::unique_ptr<UndoableAction>> stepsToRun,
                   juce::String actionName)
        : steps(std::move(stepsToRun)), name(std::move(actionName)) {}
    void undo() override
    {
      for (auto it = steps.rbegin(); it != steps.rend(); ++it)
        (*it)->undo();
    }
    void redo() override
    {
      for (auto &step : steps)
        step->redo();
    }
    juce::String getName() const override { return name; }
    bool requiresAudioResynthesis() const override
    {
      return std::any_of(steps.begin(), steps.end(),
                         [](const auto &step) { return step->requiresAudioResynthesis(); });
    }

  private:
    std::vector<std::unique_ptr<UndoableAction>> steps;
    juce::String name;
  };

  // (Spec Q12, how the notes are rendered: SynthChoiceAction.h, shared with
  // the drag of a note's green squares.)

  class ResetNoteEditsAction final : public UndoableAction
  {
  public:
    ResetNoteEditsAction(Project& project, std::vector<Note*> notes,
                         bool pitch, bool formant, bool amplitude,
                         juce::String name)
        : project(project), notes(noteref::refs(notes)), name(std::move(name))
    {
      before.reserve(notes.size());
      after.reserve(notes.size());
      // Resetting pitch drops the drawn curves on those notes.
      curvesBefore = project.getDrawnCurves();
      curvesAfter = curvesBefore;
      // Untouched notes whose curve is not the recorded pitch's fit (the
      // refit reports them without changing anything).
      int reachFrom = std::numeric_limits<int>::max(), reachTo = std::numeric_limits<int>::min();
      for (const auto* note : notes)
      {
        reachFrom = std::min(reachFrom, note->getStartFrame());
        reachTo = std::max(reachTo, note->getEndFrame());
      }
      const auto offRecording = reachFrom < reachTo
          ? PitchCurveProcessor::refitUntouchedCurves(project, reachFrom, reachTo, false)
          : std::vector<int>{};
      for (const auto* note : notes)
      {
        if (pitch)
          curvesAfter = drawncurve::without(curvesAfter, note->getStartFrame(),
                                            note->getEndFrame());
        before.push_back(NoteEditState::capture(*note));
        auto state = pitch ? NoteEditState::defaultsFor(*note) : before.back();
        state.formantShift = formant ? 0.0f : before.back().formantShift;
        state.volumeDb = amplitude ? 0.0f : before.back().volumeDb;
        state.sibilantBalance = amplitude ? 0.0f : before.back().sibilantBalance;
        // A selected note with nothing to restore is left as it is, both
        // ways: rewriting it marked it for rendering, and rendering it as a
        // restored note put a handover from the render to the recording on
        // its edge - mid-voice, unaligned, next to an edited neighbour sung
        // legato (a catch at 0:08.11 after Restore on three notes and undo).
        // A note that plays the recording now - neutral, no rendered audio
        // of an edit in the composite, its centre kept, and its curve the
        // recorded pitch over the unedited base (what the refit gives an
        // untouched note) - plays it after too: its stored curve may differ
        // from the analysis's only by that refit, which is not an edit. The
        // curve is checked, not the flags alone: a merge folds the merged
        // notes' edits into the curve of a note that then looks neutral
        // (Restore All after split, drag and glue left 0.2 semitones of edit
        // on such a note). Restore leaves the timing (the warp layer, edited
        // with the warp tool only), so the layout the curve is checked on is
        // the one it plays on after.
        constexpr float kSameCentre = 0.001f;
        const bool playsRecording =
            note->isNeutralForOriginalWaveform() && !note->hasRenderedEdit() &&
            std::abs(state.midiNote - before.back().midiNote) <= kSameCentre &&
            std::abs(state.originalMidiNote - before.back().originalMidiNote) <= kSameCentre &&
            state.formantShift == before.back().formantShift &&
            state.volumeDb == before.back().volumeDb &&
            state.sibilantBalance == before.back().sibilantBalance &&
            std::find(offRecording.begin(), offRecording.end(), note->getStartFrame()) ==
                offRecording.end();
        const bool curveGoes = pitch &&
            drawncurve::without(curvesBefore, note->getStartFrame(), note->getEndFrame()).size() !=
                curvesBefore.size();
        changes.push_back(curveGoes || note->hasRenderedEdit() ||
                          (!playsRecording && !state.sameAs(before.back(), *note)));
        after.push_back(std::move(state));
      }
    }

    void undo() override { apply(before, curvesBefore); }
    void redo() override { apply(after, curvesAfter); }
    juce::String getName() const override { return name; }

  private:
    void apply(const std::vector<NoteEditState>& states,
               const std::vector<DrawnCurve>& curves)
    {
      project.getDrawnCurves() = curves;
      const auto resolved = noteref::resolve(notes);
      int dirtyStart = std::numeric_limits<int>::max();
      int dirtyEnd = std::numeric_limits<int>::min();
      for (size_t i = 0; i < resolved.size() && i < states.size(); ++i)
      {
        if (!resolved[i] || !changes[i])
          continue;
        states[i].applyTo(*resolved[i]);
        dirtyStart = std::min(dirtyStart, resolved[i]->getStartFrame());
        dirtyEnd = std::max(dirtyEnd, resolved[i]->getEndFrame());
      }
      project.setModified(true);
      PitchCurveProcessor::rebuildBaseFromNotes(project);
      // Restored notes sing the recording again: their curve is the recorded
      // pitch over the base as it is now, edited neighbours included. The
      // base moved within reach of their edges too, so unedited neighbours
      // there are refitted as well (both ways: they sing the recording
      // whichever state is put back).
      constexpr int kBaseReach = 12; // as NoteSplitter's kBoundaryReach
      if (dirtyStart < dirtyEnd)
        PitchCurveProcessor::refitUntouchedCurves(project, dirtyStart - kBaseReach,
                                                  dirtyEnd + kBaseReach);
      // Same range the edit and its undo mark (Project::markNoteEditDirtyRange).
      project.markNoteEditDirtyRange(dirtyStart, dirtyEnd);
    }

    Project& project;
    std::vector<NoteRef> notes;
    std::vector<NoteEditState> before;
    std::vector<NoteEditState> after;
    std::vector<bool> changes; // per note: the restore changes it
    std::vector<DrawnCurve> curvesBefore;
    std::vector<DrawnCurve> curvesAfter;
    juce::String name;
  };
}

PianoRollComponent::NoteEdits PianoRollComponent::editsOf(const Note& note)
{
  return {hasPitchEdits(note), hasFormantEdits(note), hasAmplitudeEdits(note)};
}

juce::StringArray PianoRollComponent::pitchEditFields(const Note& note)
{
  return pitchEditFieldsOf(note);
}

PianoRollComponent::PianoRollComponent()
    : splitMouseCursor(createSplitCursorImage(), 10, 8),
      mergeMouseCursor(createMergeCursorImage(), 10, 8),
      zoomMouseCursor(createZoomCursorImage(), 6, 6)
{
  // Initialize modular components
  coordMapper = std::make_unique<CoordinateMapper>();
  pianoKeysRenderer = std::make_unique<PianoKeysRenderer>();
  gridRenderer = std::make_unique<GridRenderer>();
  timelineRenderer = std::make_unique<TimelineRenderer>();
  waveformBackgroundRenderer = std::make_unique<WaveformBackgroundRenderer>();
  noteRenderer = std::make_unique<NoteRenderer>();
  // Key colouring: each note by the key of the stretch it starts in.
  noteRenderer->setInKey([this](const Note &note) {
    const auto [root, mode] =
        keyAt(projectToTimeline(static_cast<double>(note.getStartFrame()) * HOP_SIZE / SAMPLE_RATE));
    return NoteRenderer::inKey(note.getAdjustedMidiNote(), pitchReferenceHz, root, mode);
  });
  pitchCurveRenderer = std::make_unique<PitchCurveRenderer>();
  // Track mode draws inactive regions with their own renderer instances. They
  // get no interaction handlers, so drags, hovers and selections on the
  // active region can never show up in them.
  previewNoteRenderer = std::make_unique<NoteRenderer>();
  previewCurveRenderer = std::make_unique<PitchCurveRenderer>();
  previewNoteRenderer->setGreyscale(false);
  scrollZoomController = std::make_unique<ScrollZoomController>();
  pitchEditor = std::make_unique<PitchEditor>();
  boxSelector = std::make_unique<BoxSelector>();
  noteSplitter = std::make_unique<NoteSplitter>();
  pitchToolHandles = std::make_unique<PitchToolHandles>();
  pitchToolController = std::make_unique<PitchToolController>();
  interactionContext = std::make_unique<PianoRollInteractionContext>(*this);

  // Initialize interaction handlers
  loopDragHandler_ = std::make_unique<LoopDragHandler>(*this);
  selectHandler_ = std::make_unique<SelectHandler>(*this);
  splitHandler_ = std::make_unique<SplitHandler>(*this);
  pitchShaperHandler_ = std::make_unique<PitchShaperHandler>(*this);
  warpHandler_ = std::make_unique<WarpHandler>(*this);
  currentHandler_ = selectHandler_.get();

  // Wire up components
  pianoKeysRenderer->setCoordinateMapper(coordMapper.get());
  gridRenderer->setCoordinateMapper(coordMapper.get());
  timelineRenderer->setCoordinateMapper(coordMapper.get());
  waveformBackgroundRenderer->setCoordinateMapper(coordMapper.get());
  // The background waveform shows a gain edit while it is dragged: a breath
  // note's level, or a gain handle.
  waveformBackgroundRenderer->gainPreview =
      [this]() -> const VisualWaveformEnvelope::GainCurve *
  {
    if (!project)
      return nullptr;
    if (breathDragging)
      return breathGainPreview();
    return pitchToolController ? pitchToolController->getGainPreview(*project)
                               : nullptr;
  };
  // Lets the waveform renderer request a full-quality rebuild once a zoom settles.
  waveformBackgroundRenderer->onRepaintRequested = [this] { repaint(); };
  noteRenderer->setCoordinateMapper(coordMapper.get());
  noteRenderer->setSelectHandler(selectHandler_.get());
  noteRenderer->setSplitHandler(splitHandler_.get());
  noteRenderer->setPitchEditor(pitchEditor.get());
  noteRenderer->setPitchToolController(pitchToolController.get());
  pitchCurveRenderer->setCoordinateMapper(coordMapper.get());
  previewNoteRenderer->setCoordinateMapper(coordMapper.get());
  previewCurveRenderer->setCoordinateMapper(coordMapper.get());
  pitchCurveRenderer->setSelectHandler(selectHandler_.get());
  pitchCurveRenderer->setPitchEditor(pitchEditor.get());
  scrollZoomController->setCoordinateMapper(coordMapper.get());
  pitchEditor->setCoordinateMapper(coordMapper.get());
  noteSplitter->setCoordinateMapper(coordMapper.get());

  // Setup scrollZoomController callbacks
  scrollZoomController->onRepaintNeeded = [this]()
  { repaint(); };
  scrollZoomController->onZoomChanged = [this](float pps)
  {
    if (onZoomChanged)
      onZoomChanged(pps);
  };
  scrollZoomController->onScrollChanged = [this](double x)
  {
    if (onScrollChanged)
      onScrollChanged(x);
  };

  // Setup pitchEditor callbacks
  pitchEditor->onNoteSelected = [this](Note *note)
  {
    if (onNoteSelected)
      onNoteSelected(note);
  };
  pitchEditor->onPitchEdited = [this]()
  {
    repaint();
    if (onPitchEdited)
      onPitchEdited();
  };
  pitchEditor->onPitchEditFinished = [this]()
  {
    if (onPitchEditFinished)
      onPitchEditFinished();
  };
  pitchEditor->onBasePitchCacheInvalidated = [this]()
  {
    invalidateBasePitchCache();
  };

  // Setup pitchToolController callbacks
  pitchToolController->onPitchEdited = [this]()
  {
    invalidateWaveformCache();
    updatePitchToolHandlesFromSelection();
    updatePreviewButtonBounds();
    repaint();
    if (onPitchEdited)
      onPitchEdited();
  };

  pitchToolController->onAmplitudeEdited = [this]()
  {
    invalidateWaveformCache();
    updatePitchToolHandlesFromSelection();
    updatePreviewButtonBounds();
    repaint();
    if (onAmplitudeEdited) onAmplitudeEdited();
  };

  // A green square let go: applied and recorded as a choice of the
  // synthesis menu is.
  pitchToolController->onSynthChoice = [this](std::unique_ptr<UndoableAction> action)
  {
    applyRestoreAction(std::move(action));
  };

  // Setup noteSplitter callbacks
  noteSplitter->onNoteSplit = [this]()
  {
    invalidateBasePitchCache();
    repaint();
  };

  addAndMakeVisible(horizontalScrollBar);
  addAndMakeVisible(verticalScrollBar);

  // Use scrollZoomController's scrollbars
  addAndMakeVisible(scrollZoomController->getHorizontalScrollBar());
  addAndMakeVisible(scrollZoomController->getVerticalScrollBar());

  horizontalScrollBar.addListener(this);
  verticalScrollBar.addListener(this);

  // Style scrollbars to match theme
  styleCanvasScrollBar(horizontalScrollBar);
  styleCanvasScrollBar(verticalScrollBar);

  // Set initial scroll range
  verticalScrollBar.setRangeLimits(0, (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) *
                                          pixelsPerSemitone);
  verticalScrollBar.setCurrentRange(0, 500);

  // Default view centered on C3-C4 (MIDI 48-60)
  centerOnPitchRange(48.0f, 60.0f);

  // Enable keyboard focus for shortcuts
  setWantsKeyboardFocus(true);
  setMouseClickGrabsKeyboardFocus(true);

  // No extra controls here; overview lives outside the piano roll.
  int previewImageSize = 0;
  if (const auto *previewImageData =
          BinaryData::getNamedResource("preview_png", previewImageSize))
  {
    previewButton.setImage(
        juce::ImageFileFormat::loadFrom(previewImageData, previewImageSize));
    previewButtonWidth = std::max(1, previewButton.getWidth());
    previewButtonHeight = std::max(1, previewButton.getHeight());
  }
  previewButton.setTooltip(TR("tooltip.context_audition"));
  previewButton.setVisible(false);
  previewButton.onClick = [this]()
  {
    if (hoveredNote)
      triggerPreviewForNote(*hoveredNote);
  };
  addAndMakeVisible(previewButton);

  int resetImageSize = 0;
  if (const auto *resetImageData =
          BinaryData::getNamedResource("reset_png", resetImageSize))
  {
    resetButton.setImage(
        juce::ImageFileFormat::loadFrom(resetImageData, resetImageSize));
    resetButtonWidth = std::max(1, resetButton.getWidth());
    resetButtonHeight = std::max(1, resetButton.getHeight());
  }
  resetButton.setTooltip(TR("tooltip.restore_original"));
  resetButton.setVisible(false);
  resetButton.onClick = [this]()
  {
    // Nothing changed on it: dimmed, and nothing to choose (2026-12-02).
    if (hoveredNote && canRestore(*hoveredNote))
      showResetMenu(*hoveredNote);
  };
  addAndMakeVisible(resetButton);

  int synthImageSize = 0;
  if (const auto *synthImageData =
          BinaryData::getNamedResource("synth_png", synthImageSize))
  {
    synthButton.setImage(
        juce::ImageFileFormat::loadFrom(synthImageData, synthImageSize));
    synthButtonWidth = std::max(1, synthButton.getWidth());
    synthButtonHeight = std::max(1, synthButton.getHeight());
  }
  synthButton.setTooltip(TR("tooltip.synthesis"));
  synthButton.setVisible(false);
  synthButton.onClick = [this]()
  {
    if (hoveredNote)
      showSynthMenu(*hoveredNote);
  };
  addAndMakeVisible(synthButton);

  paintLockSheet();
  lockButton.setTooltip(TR("tooltip.lock"));
  lockButton.setVisible(false);
  lockButton.onClick = [this]()
  {
    // The selection, when the note under the pointer is part of one.
    if (hoveredNote)
      toggleLock(getResetTargetNotes(*hoveredNote));
  };
  addAndMakeVisible(lockButton);

}

// The lock (spec section 15): drawn here in the others' three states
// (resting, hovered, pressed), one above the other.
void PianoRollComponent::paintLockSheet()
{
  constexpr int side = 42;
  juce::Image sheet(juce::Image::ARGB, side, side * 3, true);
  juce::Graphics sg(sheet);
  const juce::Colour grounds[3] = {theme::grey(0xFF2E2E2Du), theme::grey(0xFF5B5B5Bu),
                                   theme::grey(0xFF5B5B5Bu)};
  const juce::Colour inks[3] = {theme::grey(0xFFE6E6E6u), theme::grey(0xFFF2F2F2u),
                                theme::grey(0xFF151515u)};
  for (int frame = 0; frame < 3; ++frame)
  {
    const auto cell = juce::Rectangle<float>(0.0f, static_cast<float>(frame * side),
                                             static_cast<float>(side), static_cast<float>(side));
    sg.setColour(grounds[frame]);
    sg.fillRoundedRectangle(cell, 6.0f);
    sg.setColour(inks[frame]);
    const auto body = juce::Rectangle<float>(13.0f, 19.0f, 16.0f, 13.0f).translated(0.0f, cell.getY());
    sg.fillRoundedRectangle(body, 2.5f);
    juce::Path shackle;
    shackle.addCentredArc(21.0f, cell.getY() + 19.0f, 5.5f, 7.0f, 0.0f,
                          -juce::MathConstants<float>::halfPi, juce::MathConstants<float>::halfPi, true);
    sg.strokePath(shackle, juce::PathStrokeType(2.6f));
  }
  lockButton.setImage(sheet);
  lockButtonWidth = std::max(1, lockButton.getWidth());
  lockButtonHeight = std::max(1, lockButton.getHeight());
}

// Pictures kept from paint to paint in the old colours are drawn again: the
// lock's, the recording's shape; the leads' layers see it in their key.
void PianoRollComponent::colourSchemeChanged()
{
  splitMouseCursor = juce::MouseCursor(createSplitCursorImage(), 10, 8);
  mergeMouseCursor = juce::MouseCursor(createMergeCursorImage(), 10, 8);
  zoomMouseCursor = juce::MouseCursor(createZoomCursorImage(), 6, 6);
  paintLockSheet();
  invalidateWaveformCache();
  repaint();
}

PianoRollComponent::~PianoRollComponent()
{
  horizontalScrollBar.removeListener(this);
  verticalScrollBar.removeListener(this);
}

int PianoRollComponent::getVisibleContentWidth() const
{
  constexpr int verticalScrollBarSize = APP_SCROLLBAR_THICKNESS;
  return std::max(0, getWidth() - pianoKeysWidth - verticalScrollBarSize);
}

int PianoRollComponent::getVisibleContentHeight() const
{
  constexpr int horizontalScrollBarSize = APP_SCROLLBAR_THICKNESS;
  return std::max(0, getHeight() - headerHeight -
                         (showHorizontalScrollBar ? horizontalScrollBarSize : 0));
}

void PianoRollComponent::setHorizontalScrollBarVisible(bool shouldShow)
{
  if (showHorizontalScrollBar == shouldShow)
    return;

  showHorizontalScrollBar = shouldShow;
  horizontalScrollBar.setVisible(showHorizontalScrollBar);
  resized();
  repaint();
}

void PianoRollComponent::paint(juce::Graphics &g)
{
  // The frame monitor times this paint, every way out of it.
  struct MonitoredPaint
  {
    FrameMonitor *monitor;
    const bodyimage::Cache &bodies;
    bodyimage::Cache::Work before;
    const bodylayer::Layer &layer;
    bodylayer::Layer::Work layerBefore;
    ~MonitoredPaint()
    {
      if (monitor == nullptr)
        return;
      // The note bodies this paint drew from the images kept, and the new
      // pictures it made (BodyImageCache.h); the same of the tiles of the
      // bodies' one picture (BodyLayer.h).
      const auto &after = bodies.workInAll();
      const auto &layerAfter = layer.workInAll();
      framestats::LayerWork work;
      work.bodiesKept = after.reused - before.reused;
      work.bodiesNew = after.fresh - before.fresh;
      work.bodyPixelsNew = after.freshPixels - before.freshPixels;
      work.noteTilesKept = layerAfter.tilesKept - layerBefore.tilesKept;
      work.noteTilesNew = layerAfter.tilesNew - layerBefore.tilesNew;
      work.noteSnapshots = layerAfter.snapshots - layerBefore.snapshots;
      work.notePixelsNew = layerAfter.pixelsNew - layerBefore.pixelsNew;
      monitor->layerWork(work);
      monitor->paintEnded();
    }
  } monitoredPaint{frameMonitor.get(), bodyImages, bodyImages.workInAll(), bodyLayer,
                   bodyLayer.workInAll()};
  if (frameMonitor != nullptr)
    frameMonitor->paintBegan(g.getClipBounds(), getLocalBounds());
  // Each part's time, for the monitor's stalls (FrameStats.h).
  const auto done = [this](framestats::Part part)
  {
    if (frameMonitor != nullptr)
      frameMonitor->partDone(part);
  };

  updatePitchToolHandlesFromSelection();
  // A step of a zoom: every body is another picture (BodyImageCache.h).
  const bool sameZoom = pixelsPerSecond == bodiesPaintedAtPixelsPerSecond &&
                        pixelsPerSemitone == bodiesPaintedAtPixelsPerSemitone;
  bodiesPaintedAtPixelsPerSecond = pixelsPerSecond;
  bodiesPaintedAtPixelsPerSemitone = pixelsPerSemitone;
  bodyImages.beginPaint(sameZoom);

  // Background (solid to keep grid clean)
  g.fillAll(APP_COLOR_BACKGROUND);
  g.setColour(theme::grey(0xFF232323u));
  g.fillRect(0, 0, getWidth(), headerHeight);

  const int horizontalScrollBarSize =
      showHorizontalScrollBar ? APP_SCROLLBAR_THICKNESS : 0;
  constexpr int verticalScrollBarSize = APP_SCROLLBAR_THICKNESS;
  auto contentBounds = getLocalBounds();

  g.setColour(APP_COLOR_SCROLLBAR_TRACK);
  g.fillRect(getWidth() - verticalScrollBarSize, 0, verticalScrollBarSize,
             headerHeight);
  g.fillRect(getWidth() - verticalScrollBarSize, headerHeight,
             verticalScrollBarSize,
             getHeight() - headerHeight - horizontalScrollBarSize);
  if (showHorizontalScrollBar)
  {
    g.fillRect(0, getHeight() - horizontalScrollBarSize, pianoKeysWidth,
               horizontalScrollBarSize);
    g.fillRect(pianoKeysWidth, getHeight() - horizontalScrollBarSize,
               getWidth() - pianoKeysWidth - verticalScrollBarSize,
               horizontalScrollBarSize);
    g.fillRect(getWidth() - verticalScrollBarSize,
               getHeight() - horizontalScrollBarSize,
               verticalScrollBarSize, horizontalScrollBarSize);
  }

  // Create clipping region for main area (below timelines)
  auto mainArea = contentBounds
                      .withTrimmedLeft(pianoKeysWidth)
                      .withTrimmedTop(headerHeight)
                      .withTrimmedBottom(horizontalScrollBarSize)
                      .withTrimmedRight(verticalScrollBarSize);

  // Draw row backgrounds first, then waveform, then grid lines/content.
  {
    juce::Graphics::ScopedSaveState saveState(g);
    g.reduceClipRegion(mainArea);
    done(framestats::Part::Frame);
    g.setOrigin(pianoKeysWidth - static_cast<int>(scrollX),
                headerHeight - static_cast<int>(scrollY));
    drawGrid(g, true, false);
  }
  done(framestats::Part::Rows);

  {
    juce::Graphics::ScopedSaveState saveState(g);
    g.reduceClipRegion(mainArea);
    drawBackgroundWaveform(g, mainArea);
  }
  done(framestats::Part::Waveform);

  // Draw scrolled content (grid lines, notes, pitch curves, handles)
  {
    juce::Graphics::ScopedSaveState saveState(g);
    g.reduceClipRegion(mainArea);
    g.setOrigin(pianoKeysWidth - static_cast<int>(scrollX),
                headerHeight - static_cast<int>(scrollY));

    drawGrid(g, false, true);
    drawRegionPreviews(g);
    done(framestats::Part::Lines);
    drawInactiveRegionEdits(g, mainArea);
    done(framestats::Part::Inactive);
    drawPinnedTrackNotes(g, mainArea);
    done(framestats::Part::Pinned);
    drawAudioSourceRegionOverlay(g);
    drawLoopOverlay(g);

    // Track mode shows the active modification only through its region's
    // window; the rest of the take would sit on top of the other regions.
    std::optional<juce::Graphics::ScopedSaveState> trackClip;
    if (const auto span = getTrackModeActiveSpan())
    {
      trackClip.emplace(g);
      const float height =
          (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
      g.reduceClipRegion(juce::Rectangle<float>(
                             timeToX(span->first), 0.0f,
                             timeToX(span->second) - timeToX(span->first),
                             height)
                             .getSmallestIntegerContainer());
    }

    // The warp layer stays visible in every tool: anchors and the tint of
    // stretched segments, behind the notes. The Warp tool draws its own,
    // interactive copy (with the ratio strip) through its handler.
    if (editMode != EditMode::Warp)
      WarpHandler::drawLayer(g, getInteractionContext(), -1, false, -1, false);

    drawGameChunksDebugOverlay(g);
    drawMidiReference(g);
    drawBreathNotes(g);
    drawNotes(g, NoteRenderPass::Body);
    drawNotes(g, NoteRenderPass::HoverShadow);
    drawNotes(g, NoteRenderPass::HoveredBody);
    drawPitchCurves(g);
    if (currentHandler_)
      currentHandler_->draw(g);
    drawNotes(g, NoteRenderPass::Overlay);
    drawGameValuesDebugOverlay(g);
    drawSelectionRect(g);

    // Draw pitch tool handles in world space (transform applied by g.setOrigin above)
    if (editMode == EditMode::Select && pitchToolHandles && !pitchToolHandles->isEmpty())
    {
      // A line through the tilt pivot while tilting, rotating or moving it
      // (or pointing at those handles), to see where the seesaw turns.
      const auto hoveredType =
          hoveredPitchToolHandle >= 0 &&
                  hoveredPitchToolHandle < static_cast<int>(pitchToolHandles->getHandles().size())
              ? pitchToolHandles->getHandle(hoveredPitchToolHandle).type
              : PitchToolHandles::HandleType::None;
      const bool tiltHandle = hoveredType == PitchToolHandles::HandleType::TiltLeft ||
                              hoveredType == PitchToolHandles::HandleType::TiltRight ||
                              hoveredType == PitchToolHandles::HandleType::TiltPivot;
      const auto line = pitchToolHandles->pivotLine();
      if ((tiltHandle || (pitchToolController &&
                          pitchToolController->isDraggingTiltOrPivot())) &&
          line.getLength() > 0.0f)
      {
        g.setColour(theme::light().withAlpha(0.85f));
        g.drawLine(line, 1.0f);
      }
      pitchToolHandles->draw(g);
    }
  }
  done(framestats::Part::Notes);

  if (trackGestureActive && trackBoxSelecting) {
    const auto rect = juce::Rectangle<float>(trackGestureStart, trackGestureEnd);
    g.setColour(theme::light().withAlpha(0.05f)); g.fillRect(rect);
    g.setColour(theme::light().withAlpha(0.25f)); g.drawRect(rect);
  }
  // Draw timeline (above grid, scrolls horizontally)
  drawTimeline(g);
  drawLoopTimeline(g);
  drawKeyFlags(g);
  drawProjectEnd(g);
  drawAccompanimentLane(g);
  drawPlayheadMarker(g);

  {
    float x = static_cast<float>(pianoKeysWidth) + timeToX(cursorTime) -
              static_cast<float>(scrollX);
    // Through the accompaniment's lane too, as through the notes.
    float cursorTop = static_cast<float>(CoordinateMapper::laneHeight > 0 ? loopStripBottom : headerHeight);
    float cursorBottom =
        static_cast<float>(getHeight() -
                           horizontalScrollBarSize); // Exclude scrollbar

    // Only draw if cursor is in visible area
    if (x >= pianoKeysWidth && x < getWidth() - verticalScrollBarSize)
    {
      g.setColour(APP_COLOR_PITCH_CURVE);
      g.fillRect(x - 0.5f, cursorTop, 1.0f, cursorBottom - cursorTop);
    }
  }

  // Draw piano keys
  drawPianoKeys(g);

  g.setColour(theme::palette().gridLine);
  g.drawVerticalLine(pianoKeysWidth, 0.0f,
                     static_cast<float>(getHeight() - horizontalScrollBarSize));

  const auto canvasBorderBounds = getLocalBounds()
                                      .withTrimmedRight(verticalScrollBarSize)
                                      .withTrimmedBottom(horizontalScrollBarSize);
  g.setColour(theme::grey(0xFF3C3C3Cu));
  g.drawRect(canvasBorderBounds, 1);
  done(framestats::Part::Rest);
}

void PianoRollComponent::resized()
{
  stopViewGlide(); // (its ends were for the old size)
  if (zoomVeil != nullptr)
    zoomVeil.reset();
  auto bounds = getLocalBounds();
  const int horizontalScrollBarSize =
      showHorizontalScrollBar ? APP_SCROLLBAR_THICKNESS : 0;
  constexpr int verticalScrollBarSize = APP_SCROLLBAR_THICKNESS;

  if (showHorizontalScrollBar)
  {
    horizontalScrollBar.setBounds(
        pianoKeysWidth, bounds.getHeight() - horizontalScrollBarSize,
        bounds.getWidth() - pianoKeysWidth - verticalScrollBarSize,
        horizontalScrollBarSize);
  }
  else
  {
    horizontalScrollBar.setBounds({});
  }

  verticalScrollBar.setBounds(
      bounds.getWidth() - verticalScrollBarSize, headerHeight,
      verticalScrollBarSize,
      bounds.getHeight() - horizontalScrollBarSize - headerHeight);

  updateScrollBars();
  updatePreviewButtonBounds();
  placeFrameMonitor();
}

void PianoRollComponent::drawBackgroundWaveform(
    juce::Graphics &g, const juce::Rectangle<int> &visibleArea)
{
  // Cheap when unchanged; picks up a region resize restamping the span.
  waveformBackgroundRenderer->setProjectDrawRange(getTrackModeActiveSpan());
  waveformBackgroundRenderer->draw(g, visibleArea);
}

void PianoRollComponent::invalidateWaveformCache()
{
  waveformBackgroundRenderer->invalidateCache();
}

void PianoRollComponent::beginMacroCurvePreview(const std::vector<Note*>& notes)
{
  pitchCurveRenderer->beginMacroPreview(notes);
}

void PianoRollComponent::beginInactiveMacroPreview(
    const std::vector<TrackPitchMacroTarget>& targets)
{
  if (!trackViewMode || !regionPreviews || !inactiveMacroPreviews.empty()) return;
  for (const auto& region : *regionPreviews) {
    if (region.active || region.pinned || !region.project) continue;
    auto target = std::find_if(targets.begin(), targets.end(), [&](const auto& item)
        { return item.project == region.sourceProject; });
    if (target == targets.end() || (target->isValid && !target->isValid())) continue;
    InactiveMacroPreview preview;
    preview.project = region.project;
    preview.isValid = target->isValid;
    std::multimap<int, const Note*> sourceNotes;
    for (const auto& note : target->project->getNotes())
      sourceNotes.emplace(note.getStartFrame(), &note);
    for (auto& display : region.project->getNotes()) {
      const auto matches = sourceNotes.equal_range(display.getStartFrame() + region.sourceFirstFrame);
      for (auto it = matches.first; it != matches.second; ++it)
        if (it->second->getEndFrame() == display.getEndFrame() + region.sourceFirstFrame) {
          preview.bindings.push_back({&display, it->second,
                                     display.getMidiNote(), display.getPitchDrift()});
          break;
        }
    }
    inactiveMacroPreviews.push_back(std::move(preview));
  }
  lastInactiveMacroUpdate = 0.0;
}

void PianoRollComponent::endMacroCurvePreview()
{
  pitchCurveRenderer->endMacroPreview();
  for (auto& preview : inactiveMacroPreviews)
    for (const auto& binding : preview.bindings) {
      binding.display->setMidiNoteFromPitchCorrection(binding.originalMidi);
      binding.display->setPitchDrift(binding.originalDrift);
    }
  inactiveMacroPreviews.clear();
  inactiveLayer = {};
}

void PianoRollComponent::invalidateBasePitchCache()
{
  pitchCurveRenderer->invalidateBasePitchCache();
}

void PianoRollComponent::drawGrid(juce::Graphics &g, bool drawRowBackgrounds,
                                  bool drawGridLines)
{
  GridRenderer::Params params;
  const bool scaleViewActive =
      selectedScaleMode != ScaleMode::None &&
      selectedScaleMode != ScaleMode::Chromatic;
  params.scaleMode = scaleViewActive
                         ? previewScaleMode.value_or(selectedScaleMode)
                         : selectedScaleMode;
  params.scaleRootNote = previewScaleRootNote.value_or(selectedScaleRootNote);
  params.pitchAxisOffsetSemitones =
      ScaleUtils::getReferenceOffsetSemitones(pitchReferenceHz);
  params.timelineDisplayMode = timelineDisplayMode;
  params.gridSeconds = getTimelineGridSeconds();
  tellAdaptiveGridStep();
  params.beatSeconds = getTimelineBeatSeconds();
  params.barSeconds = getTimelineBarSeconds();
  params.timelineDuration = getTimelineDuration();
  params.componentWidth = getWidth();
  params.visibleContentWidth = getVisibleContentWidth();
  params.visibleContentHeight = getVisibleContentHeight();
  params.drawRowBackgrounds = drawRowBackgrounds;
  params.drawGridLines = drawGridLines;
  // A song that changes key: each stretch in its own. The first is the
  // project's key, which is what the toolbar's menu previews.
  if (project != nullptr && !project->getKeyChanges().empty())
  {
    const auto stretches = keyflags::stretches(*project);
    // ...each in its own mode too (the first in what the menu previews).
    for (size_t i = 0; i < stretches.size(); ++i)
      params.scaleSpans.push_back(
          {static_cast<float>(stretches[i].startSeconds * pixelsPerSecond),
           i == 0 ? params.scaleRootNote : stretches[i].root,
           i == 0 ? params.scaleMode : stretches[i].mode});
  }
  gridRenderer->draw(g, params);
}

void PianoRollComponent::drawAudioSourceRegionOverlay(juce::Graphics &g)
{
  if (trackViewMode) return;
  if (!project)
    return;

  const auto &audioData = project->getAudioData();
  const double duration = static_cast<double>(audioData.getDuration());
  if (audioData.waveform.getNumSamples() <= 0 || duration <= 0.0)
    return;

  const float height =
      (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
  auto drawRange = [&](double startSeconds, double endSeconds,
                       bool drawBoundaries) {
    startSeconds = std::max(0.0, startSeconds);
    endSeconds = std::max(startSeconds, endSeconds);
    if (endSeconds <= startSeconds)
      return;
    const float startX = timeToX(startSeconds);
    const float endX = timeToX(endSeconds);
    g.setColour(theme::light().withAlpha(0.04f));
    g.fillRect(startX, 0.0f, endX - startX, height);
    if (drawBoundaries) {
      g.setColour(theme::light().withAlpha(0.25f));
      g.fillRect(startX - 0.5f, 0.0f, 1.0f, height);
      g.fillRect(endX - 0.5f, 0.0f, 1.0f, height);
    }
  };

  if (!audioData.playbackRegionRanges.empty()) {
    for (const auto &[start, end] : audioData.playbackRegionRanges)
      drawRange(start, end, true);
  } else {
    // Standalone is one continuous source: shade all visible bars as its
    // region and do not show a false audio-end boundary in the canvas.
    const double visibleEndSeconds =
        xToTime(static_cast<float>(scrollX + getVisibleContentWidth()));
    drawRange(audioData.timelineOffsetSeconds,
              std::max(duration, visibleEndSeconds), false);
  }
}

void PianoRollComponent::setPinnedPreviewsOutsideTrackView(bool shown)
{
  if (pinnedOutsideTrackView == shown)
    return;
  pinnedOutsideTrackView = shown;
  pinnedLayer = {};
  repaint();
}

void PianoRollComponent::setNoteColouring(NoteRenderer::Colouring mode, juce::Colour activeTrack)
{
  if (mode == noteColouring && activeTrack == activeTrackColour)
    return;
  noteColouring = mode;
  activeTrackColour = activeTrack;
  noteRenderer->setColouring(mode, activeTrack);
  pinnedLayer = {}; // the other leads' faint notes, drawn again
  repaint();
}

std::pair<int, ScaleMode> PianoRollComponent::keyAt(double seconds) const
{
  const bool scaleViewActive = selectedScaleMode != ScaleMode::None && selectedScaleMode != ScaleMode::Chromatic;
  std::pair<int, ScaleMode> key{previewScaleRootNote.value_or(selectedScaleRootNote),
                                scaleViewActive ? previewScaleMode.value_or(selectedScaleMode) : selectedScaleMode};
  if (project != nullptr && !project->getKeyChanges().empty())
  {
    // As the grid shades the rows (drawGrid): the first stretch in the
    // toolbar's key, each later one in its own.
    const auto stretches = keyflags::stretches(*project);
    for (size_t i = 1; i < stretches.size(); ++i)
      if (stretches[i].startSeconds <= seconds)
        key = {stretches[i].root, stretches[i].mode};
  }
  return key;
}

juce::Colour PianoRollComponent::noteBodyColour(const Note &note) const { return noteRenderer->bodyColour(note); }

void PianoRollComponent::setRegionPreviews(MainViewRegionPreviewList previews)
{
  regionPreviews = std::move(previews);
  VisualWaveformEnvelope::sharedSums().clear(); // other recordings, as setProject
  waveformBackgroundRenderer->setRegionPreviews(
      withoutPinnedRegions(regionPreviews));
  regionPreviewsEndSeconds = 0.0;
  if (regionPreviews)
    for (const auto &region : *regionPreviews)
      regionPreviewsEndSeconds =
          std::max(regionPreviewsEndSeconds, region.endSeconds);

  // The pointer may now sit over a region that changed state.
  if (swallowGestureUntilMouseUp && !isMouseButtonDown())
    swallowGestureUntilMouseUp = false;

  updateScrollBars();
  repaint();
}

const MainViewRegionPreview *PianoRollComponent::findActiveRegionPreview() const
{
  if (!regionPreviews)
    return nullptr;
  for (const auto &region : *regionPreviews)
    if (region.active)
      return &region;
  return nullptr;
}

bool PianoRollComponent::previewContains(const MainViewRegionPreview &region,
                                         double projectSeconds) const
{
  // Previews are placed in host-timeline seconds; the canvas is in the active
  // modification's time.
  return region.contains(projectToTimeline(projectSeconds));
}

const MainViewRegionPreview* PianoRollComponent::findTrackRegionAtPointer(
    juce::Point<float> point, bool notesOnly) const
{
  if (!trackViewMode || !regionPreviews) return nullptr;
  const double hostTime = projectToTimeline(xToTime(point.x - pianoKeysWidth + scrollX));
  const float worldY = point.y - headerHeight + scrollY;
  const MainViewRegionPreview* background = nullptr;
  // Stable drawing order, with actual note hits before empty region space.
  // The routing/bound-region flag must not influence interaction priority.
  for (auto it = regionPreviews->rbegin(); it != regionPreviews->rend(); ++it) {
    const auto& region = *it;
    if (region.pinned || !region.contains(hostTime)) continue;
    if (!background) background = &region;
    const bool live = region.sourceProject && region.sourceProject == project;
    const Project* display = live ? project : region.project.get();
    if (!display) continue;
    const double offset = region.projectHostOffsetSeconds -
        (live ? framesToSeconds(region.sourceFirstFrame) : 0.0);
    for (const auto& note : display->getNotes()) {
      if (note.isRest()) continue;
      const double start = framesToSeconds(note.getShownStartFrame()) + offset;
      const double end = framesToSeconds(note.getShownEndFrame()) + offset;
      const float top = coordMapper->midiToY(note.getAdjustedMidiNote());
      if (hostTime >= start && hostTime < end && worldY >= top && worldY < top + pixelsPerSemitone)
        return &region;
    }
  }
  return notesOnly ? nullptr : background;
}

bool PianoRollComponent::prepareTrackPointer(juce::Point<float> point, bool notesOnly)
{
  if (!trackViewMode || !onInactiveRegionClicked || trackGestureActive || isMouseButtonDown()) return false;
  const float worldX = point.x - pianoKeysWidth + scrollX;
  const float worldY = point.y - headerHeight + scrollY;
  if (hoveredNote && pitchToolHandles && pitchToolHandles->containsLayoutPoint(worldX, worldY))
    return false;
  if (pitchShaperHandler_ && pitchShaperHandler_->hasAnchors()) return false;
  const auto* region = findTrackRegionAtPointer(point, notesOnly);
  if (!region) return false;
  const double offset = region->projectHostOffsetSeconds - framesToSeconds(region->sourceFirstFrame);
  const auto* boundWindow = findActiveRegionPreview();
  if (region->sourceProject == project && juce::approximatelyEqual(offset, projectToTimeline(0.0)) &&
      boundWindow && boundWindow->key == region->key)
    return false;
  const auto key = region->key;
  const auto* before = project;
  onInactiveRegionClicked(key);
  return before != project || !juce::approximatelyEqual(offset, projectToTimeline(0.0));
}

void PianoRollComponent::drawInactiveRegionEdits(
    juce::Graphics &g, const juce::Rectangle<int> &mainArea)
{
  if (!trackViewMode || !regionPreviews || regionPreviews->empty() ||
      mainArea.isEmpty() || pixelsPerSecond <= 0.0f)
    return;

  // Preserve the active region's waveform geometry with a light-centred grey
  // note gradient, then desaturate the remaining edits in the cached layer.
  // Playhead and hover repaints only blit it.
  InactiveLayerKey key;
  key.colours = theme::generation();
  key.pixelsPerSecond = pixelsPerSecond;
  key.pixelsPerSemitone = pixelsPerSemitone;
  key.blobHeightScale = coordMapper->getBlobHeightScale();
  key.width = mainArea.getWidth();
  key.height = mainArea.getHeight();
  key.previews = regionPreviews.get();
  key.displayOffset = projectToTimeline(0.0);
  key.showDeltaPitch = showDeltaPitch;
  key.showBasePitch = showBasePitch;

  const double now = juce::Time::getMillisecondCounterHiRes();
  const bool updateMacro = !inactiveMacroPreviews.empty() &&
                          now - lastInactiveMacroUpdate >= 33.0;
  if (updateMacro) lastInactiveMacroUpdate = now;
  const auto view = viewInWorld(mainArea);
  const bool contentChanged =
      inactiveLayer.isValid() && (!(key == inactiveLayerKey) || updateMacro);
  if (!inactiveLayer.isValid() || contentChanged ||
      layerMovedOff(inactiveLayerArea, inactiveLayerScroll, inactiveLayerStrips, view))
  {
    inactiveLayerKey = key;
    const auto place = placeLayer(mainArea, contentChanged);
    inactiveLayerArea = place.area;
    inactiveLayerScroll = {scrollX, scrollY};
    inactiveLayerStrips = layerstrip::enabled();
    const auto area = inactiveLayerArea;
    inactiveLayer = juce::Image(juce::Image::ARGB, area.getWidth(), area.getHeight(), true);
    juce::Graphics lg(inactiveLayer);

    const double visibleHostStart =
        projectToTimeline(place.originX / pixelsPerSecond);
    const double visibleHostEnd = projectToTimeline(
        (place.originX + area.getWidth()) / pixelsPerSecond);
    const float height =
        (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
    const double savedScrollX = coordMapper->getScrollX();

    for (const auto &region : *regionPreviews)
    {
      if (region.active || region.pinned || region.project == nullptr ||
          region.endSeconds <= visibleHostStart ||
          region.startSeconds >= visibleHostEnd)
        continue;

      // Draw the region's window as if the canvas were scrolled onto it: the
      // window project's zero sits at this canvas time.
      const double zero = timelineToProject(region.projectHostOffsetSeconds);
      const double localScrollX = place.originX - zero * pixelsPerSecond;
      coordMapper->setScrollX(localScrollX - place.cullMargin);

      juce::Graphics::ScopedSaveState state(lg);
      lg.addTransform(juce::AffineTransform::translation(
          static_cast<float>(-localScrollX), static_cast<float>(-place.originY)));
      const double windowStart =
          region.startSeconds - region.projectHostOffsetSeconds;
      const double windowEnd =
          region.endSeconds - region.projectHostOffsetSeconds;
      lg.reduceClipRegion(
          juce::Rectangle<float>(
              static_cast<float>(windowStart * pixelsPerSecond), 0.0f,
              static_cast<float>((windowEnd - windowStart) * pixelsPerSecond),
              height)
              .getSmallestIntegerContainer());

      auto* curveRenderer = previewCurveRenderer.get();
      auto macro = std::find_if(inactiveMacroPreviews.begin(), inactiveMacroPreviews.end(),
          [&](const auto& item) { return item.project == region.project; });
      if (macro != inactiveMacroPreviews.end() &&
          (!macro->isValid || macro->isValid())) {
        if (!macro->renderer) {
          macro->renderer = std::make_unique<PitchCurveRenderer>();
          macro->renderer->setCoordinateMapper(coordMapper.get());
          macro->renderer->setProject(region.project.get());
          std::vector<Note*> notes;
          for (const auto& binding : macro->bindings) notes.push_back(binding.display);
          macro->renderer->beginMacroPreview(notes);
        }
        for (const auto& binding : macro->bindings) {
          binding.display->setMidiNoteFromPitchCorrection(binding.source->getMidiNote());
          binding.display->setPitchDrift(binding.source->getPitchDrift());
        }
        curveRenderer = macro->renderer.get();
      } else {
        previewCurveRenderer->setProject(region.project.get());
      }
      previewNoteRenderer->setProject(region.project.get());
      previewNoteRenderer->draw(lg, NoteRenderer::Pass::Body, false, place.cullWidth);

      PitchCurveRenderer::Params params;
      params.showDeltaPitch = showDeltaPitch;
      params.showBasePitch = showBasePitch;
      params.showUvInterpolationDebug = false;
      params.showActualF0Debug = false;
      params.showCleanedF0Debug = false;
      params.showVocoderF0Debug = false;
      params.componentWidth = place.cullWidth;
      curveRenderer->draw(lg, params);
    }

    coordMapper->setScrollX(savedScrollX);
    previewNoteRenderer->setProject(nullptr);
    previewCurveRenderer->setProject(nullptr);
    ++layerDraws;
  }

  // World coordinates: the graphics origin is already scrolled. JUCE draws
  // images with the current colour's opacity, and the region outlines just
  // set a faint one - so set it explicitly. Slightly below full opacity to
  // keep inactive regions a step darker than the active one.
  constexpr float inactiveLayerOpacity = 1.0f;
  juce::Graphics::ScopedSaveState opaque(g);
  g.setOpacity(inactiveLayerOpacity);
  g.drawImageAt(inactiveLayer, inactiveLayerArea.getX(), inactiveLayerArea.getY());
}

juce::Rectangle<int> PianoRollComponent::viewInWorld(const juce::Rectangle<int> &mainArea) const
{
  return {static_cast<int>(scrollX), static_cast<int>(scrollY), mainArea.getWidth(),
          mainArea.getHeight()};
}

bool PianoRollComponent::layerMovedOff(const juce::Rectangle<int> &area,
                                       juce::Point<double> drawnAt, bool drawnWithStrips,
                                       const juce::Rectangle<int> &view) const
{
  if (drawnWithStrips != layerstrip::enabled())
    return true;
  if (!layerstrip::enabled())
    return drawnAt != juce::Point<double>(scrollX, scrollY);
  return !area.contains(view);
}

PianoRollComponent::LayerPlacement
PianoRollComponent::placeLayer(const juce::Rectangle<int> &mainArea,
                               bool contentChanged) const
{
  LayerPlacement place;
  const auto view = viewInWorld(mainArea);
  if (!layerstrip::enabled())
  {
    // As before 2026-12-03: the view, drawn at the scroll position itself
    // (in between pixels too) and placed at the whole pixel below it; the
    // renderers leave out what lies off the view.
    place.area = view;
    place.originX = scrollX;
    place.originY = scrollY;
    place.cullWidth = getWidth();
    return place;
  }
  place.area = contentChanged ? view : layerstrip::around(view, layerContentHeight());
  // On whole pixels, as the canvas places the active lead's notes.
  place.originX = place.area.getX();
  place.originY = place.area.getY();
  place.cullMargin = layerstrip::cullMargin;
  place.cullWidth = place.area.getWidth() + (getWidth() - mainArea.getWidth()) +
                    static_cast<int>(2.0 * layerstrip::cullMargin);
  return place;
}

int PianoRollComponent::layerContentHeight() const
{
  return static_cast<int>(
      std::ceil((MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone));
}

void PianoRollComponent::drawPinnedPart(juce::Image &target, juce::Point<double> origin,
                                        juce::Rectangle<int> part, double cullMargin,
                                        int cullWidth)
{
  // The part's top left corner in world pixels.
  const double partX = origin.x + part.getX();
  const double partY = origin.y + part.getY();
  const double visibleHostStart = projectToTimeline(partX / pixelsPerSecond);
  const double visibleHostEnd =
      projectToTimeline((partX + part.getWidth()) / pixelsPerSecond);
  const float height = (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
  const double savedScrollX = coordMapper->getScrollX();

  // Into `image`, its (0, 0) at world (x, y), within `clip` (image pixels).
  const auto drawPass = [&](juce::Image &image, double x, double y,
                            juce::Rectangle<int> clip, bool outlines)
  {
    juce::Graphics lg(image);
    lg.reduceClipRegion(clip);
    for (const auto &region : *regionPreviews)
    {
      if (!region.pinned || region.project == nullptr ||
          region.endSeconds <= visibleHostStart ||
          region.startSeconds >= visibleHostEnd)
        continue;

      // Same placement as drawInactiveRegionEdits().
      const double zero = timelineToProject(region.projectHostOffsetSeconds);
      const double localScrollX = x - zero * pixelsPerSecond;
      coordMapper->setScrollX(partX - zero * pixelsPerSecond - cullMargin);

      juce::Graphics::ScopedSaveState state(lg);
      lg.addTransform(juce::AffineTransform::translation(
          static_cast<float>(-localScrollX), static_cast<float>(-y)));
      const double windowStart =
          region.startSeconds - region.projectHostOffsetSeconds;
      const double windowEnd =
          region.endSeconds - region.projectHostOffsetSeconds;
      lg.reduceClipRegion(
          juce::Rectangle<float>(
              static_cast<float>(windowStart * pixelsPerSecond) - 2.0f, 0.0f,
              static_cast<float>((windowEnd - windowStart) * pixelsPerSecond) + 4.0f,
              height)
              .getSmallestIntegerContainer());

      previewNoteRenderer->setProject(region.project.get());
      // Track colouring: the other leads in their own colours (the user,
      // 2026-11-28), else grey (desaturated below).
      previewNoteRenderer->setColouring(noteColouring == NoteRenderer::Colouring::track
                                            ? NoteRenderer::Colouring::track
                                            : NoteRenderer::Colouring::accuracy,
                                        region.outlineColour);
      previewNoteRenderer->setFillBodies(!outlines);
      previewNoteRenderer->setOutlineColour(
          outlines ? std::optional<juce::Colour>(region.outlineColour)
                   : std::nullopt);
      previewNoteRenderer->draw(lg, NoteRenderer::Pass::Body, false, cullWidth);
    }
  };

  // Bodies first, into their own image, so they can be dimmed exactly like
  // inactive regions; the outlines then go on top at full strength.
  juce::Image bodies(juce::Image::ARGB, part.getWidth(), part.getHeight(), true);
  previewNoteRenderer->keepEnvelopes(true); // the outlines take the bodies' shapes
  drawPass(bodies, partX, partY, bodies.getBounds(), false);
  if (noteColouring != NoteRenderer::Colouring::track)
    bodies.desaturate();
  {
    // Darker than inactive regions (0.6), so pinned notes read as
    // background reference; the outline stays at full strength.
    constexpr float pinnedBodyOpacity = 0.35f;
    juce::Graphics lg(target);
    lg.setOpacity(pinnedBodyOpacity);
    lg.drawImageAt(bodies, part.getX(), part.getY());
  }
  drawPass(target, origin.x, origin.y, part, true);
  previewNoteRenderer->keepEnvelopes(false);

  coordMapper->setScrollX(savedScrollX);
  previewNoteRenderer->setProject(nullptr);
  previewNoteRenderer->setFillBodies(true);
  previewNoteRenderer->setOutlineColour(std::nullopt);
  previewNoteRenderer->setColouring(NoteRenderer::Colouring::accuracy);
}

void PianoRollComponent::drawPinnedTrackNotes(
    juce::Graphics &g, const juce::Rectangle<int> &mainArea)
{
  if ((!trackViewMode && !pinnedOutsideTrackView) || !regionPreviews || regionPreviews->empty() ||
      mainArea.isEmpty() || pixelsPerSecond <= 0.0f)
    return;

  bool anyPinned = false;
  for (const auto &region : *regionPreviews)
    anyPinned = anyPinned || (region.pinned && region.project != nullptr);
  if (!anyPinned)
    return;

  InactiveLayerKey key;
  key.colours = theme::generation();
  key.pixelsPerSecond = pixelsPerSecond;
  key.pixelsPerSemitone = pixelsPerSemitone;
  key.blobHeightScale = coordMapper->getBlobHeightScale();
  key.width = mainArea.getWidth();
  key.height = mainArea.getHeight();
  key.previews = regionPreviews.get();
  key.displayOffset = projectToTimeline(0.0);

  const auto view = viewInWorld(mainArea);
  const bool contentChanged = pinnedLayer.isValid() && !(key == pinnedLayerKey);
  pinnedLayerKey = key;
  if (!layerstrip::enabled())
  {
    // As before 2026-12-03: the view alone, drawn at the scroll position
    // itself (in between pixels too) whenever it moves.
    if (!pinnedLayer.isValid() || contentChanged || pinnedLayerStrips ||
        pinnedLayerScroll != juce::Point<double>(scrollX, scrollY))
    {
      pinnedLayerScroll = {scrollX, scrollY};
      pinnedLayerStrips = false;
      pinnedLayerArea = view;
      pinnedLayerDrawn.clear();
      pinnedLayer = juce::Image(juce::Image::ARGB, view.getWidth(), view.getHeight(), true);
      drawPinnedPart(pinnedLayer, {scrollX, scrollY}, pinnedLayer.getBounds(), 0.0,
                     getWidth());
      ++layerDraws;
      if (frameMonitor != nullptr)
      {
        framestats::LayerWork work;
        work.parts = 1;
        work.pixels = static_cast<double>(view.getWidth()) * view.getHeight();
        work.remade = 1;
        frameMonitor->layerWork(work);
      }
    }
  }
  else
  {
    // A part at a time: what the view needs and is not drawn yet
    // (LayerStrip.h).
    if (contentChanged || !pinnedLayerStrips)
      pinnedLayerDrawn.clear();
    pinnedLayerStrips = true;
    const auto imageBefore = pinnedLayer.isValid() ? pinnedLayer.getBounds() : juce::Rectangle<int>();
    const auto areaBefore = pinnedLayerArea;
    const auto parts = layerstrip::partsToDraw(pinnedLayer, pinnedLayerArea, pinnedLayerDrawn,
                                               view, layerContentHeight());
    if (frameMonitor != nullptr)
    {
      // partsToDraw makes the image anew only for a new size (or none yet).
      framestats::LayerWork work;
      work.remade = pinnedLayer.getBounds() != imageBefore ? 1 : 0;
      work.moved = work.remade == 0 && pinnedLayerArea != areaBefore ? 1 : 0;
      for (const auto &part : parts)
      {
        ++work.parts;
        work.pixels += static_cast<double>(part.getWidth()) * part.getHeight();
      }
      frameMonitor->layerWork(work);
    }
    for (const auto &part : parts)
    {
      const auto inImage = part - pinnedLayerArea.getPosition();
      pinnedLayer.clear(inImage);
      drawPinnedPart(pinnedLayer, pinnedLayerArea.getPosition().toDouble(), inImage,
                     layerstrip::cullMargin,
                     part.getWidth() + (getWidth() - mainArea.getWidth()) +
                         static_cast<int>(2.0 * layerstrip::cullMargin));
    }
    if (!parts.isEmpty())
    {
      pinnedLayerDrawn.add(parts);
      pinnedLayerDrawn.consolidate();
      ++layerDraws;
    }
  }

  juce::Graphics::ScopedSaveState opaque(g);
  g.setOpacity(1.0f);
  g.drawImageAt(pinnedLayer, pinnedLayerArea.getX(), pinnedLayerArea.getY());
}

void PianoRollComponent::drawRegionPreviews(juce::Graphics &g)
{
  if (!regionPreviews || regionPreviews->empty())
    return;

  const float height =
      (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
  // Previews carry host-timeline seconds; compare in host time and place
  // them on the canvas through the active modification's display offset.
  const double visibleStart =
      projectToTimeline(xToTime(static_cast<float>(scrollX)));
  const double visibleEnd = projectToTimeline(
      xToTime(static_cast<float>(scrollX + getVisibleContentWidth())));
  const auto hx = [this](double hostSeconds) {
    return timeToX(timelineToProject(hostSeconds));
  };

  // drawAudioSourceRegionOverlay() paints the active backdrop from the canvas
  // project. While that project is missing (analysis pending) the active
  // region still gets its backdrop from the preview.
  const bool projectDrawsActiveBackdrop =
      project != nullptr &&
      project->getAudioData().waveform.getNumSamples() > 0 &&
      project->getAudioData().getDuration() > 0.0f;

  for (const auto &region : *regionPreviews)
  {
    // Pinned tracks draw notes only; their region edges would clutter this
    // track's own boundaries.
    if (region.pinned)
      continue;
    if (region.endSeconds <= visibleStart || region.startSeconds >= visibleEnd ||
        region.endSeconds <= region.startSeconds)
      continue;

    const float x1 = hx(region.startSeconds);
    const float x2 = hx(region.endSeconds);

    g.setColour(theme::light().withAlpha(0.04f));
    g.fillRect(x1, 0.0f, x2 - x1, height);
    g.setColour(theme::light().withAlpha(0.25f));
    g.fillRect(x1 - 0.5f, 0.0f, 1.0f, height);
    g.fillRect(x2 - 0.5f, 0.0f, 1.0f, height);

  }
}

void PianoRollComponent::drawLoopOverlay(juce::Graphics &g)
{
  if (!project)
    return;

  double loopStartSeconds = 0.0;
  double loopEndSeconds = 0.0;
  bool loopEnabled = false;
  if (loopDragHandler_ && loopDragHandler_->isDragging())
  {
    loopStartSeconds = loopDragHandler_->getDragStartSeconds();
    loopEndSeconds = loopDragHandler_->getDragEndSeconds();
    loopEnabled = true;
  }
  else
  {
    const auto &loopRange = project->getLoopRange();
    loopStartSeconds = loopRange.startSeconds;
    loopEndSeconds = loopRange.endSeconds;
    loopEnabled = loopRange.enabled;
  }

  if (loopStartSeconds > loopEndSeconds)
    std::swap(loopStartSeconds, loopEndSeconds);

  if (loopEndSeconds <= loopStartSeconds)
    return;

  if (!loopEnabled)
    return;

  const float startX = timeToX(loopStartSeconds);
  const float endX = timeToX(loopEndSeconds);

  const float height =
      (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;

  g.setColour(theme::light().withAlpha(0.04f));
  g.fillRect(startX, 0.0f, endX - startX, height);
}

void PianoRollComponent::setNoiseVisibility(bool show)
{
  showBreathsAndSibilance = show;
  if (!showBreathsAndSibilance && hoveredBreath >= 0)
  {
    hoveredBreath = -1;
    setMouseCursor(juce::MouseCursor::NormalCursor);
  }
  noteRenderer->setNoiseVisibility(show);
  previewNoteRenderer->setNoiseVisibility(show);
  inactiveLayer = {};
  pinnedLayer = {};
  repaint();
}

void PianoRollComponent::setMidiReferenceNotes(const std::vector<MidiReference::Note>& notes,
                                             bool visible)
{
  midiReferenceNotes = notes;
  midiReferenceVisible = visible;
  repaint();
}

std::pair<double, double> PianoRollComponent::getMidiReferenceSpan() const
{
  return MidiReference::getGuideSpan(project->getAudioData());
}

float PianoRollComponent::getDoubleClickSnapTarget(const Note& note) const
{
  const float pitch = note.getAdjustedMidiNote();
  switch (project->getDoubleClickSnapMode())
  {
    case DoubleClickSnapMode::Scale:
      return ScaleUtils::snapMidiToScale(pitch, project->keyModeFor(note),
                                       project->keyRootFor(note), pitchReferenceHz);
    case DoubleClickSnapMode::MidiReference:
    {
      const auto target = MidiReference::findSnapPitch(
          midiReferenceNotes, getMidiReferenceSpan(), framesToSeconds(note.getStartFrame()),
          framesToSeconds(note.getEndFrame()));
      return target ? static_cast<float>(*target) + ScaleUtils::getReferenceOffsetSemitones(pitchReferenceHz)
                    : pitch;
    }
    case DoubleClickSnapMode::PitchCenter:
      return ScaleUtils::snapMidiToSemitone(pitch, pitchReferenceHz);
  }
  return pitch;
}

void PianoRollComponent::drawMidiReference(juce::Graphics &g) const
{
  if (!midiReferenceVisible || midiReferenceNotes.empty() || project == nullptr)
    return;

  const auto [origin, end] = getMidiReferenceSpan();
  const auto clip = g.getClipBounds();
  const double visibleStart = std::max(origin, xToTime(static_cast<float>(clip.getX())));
  const double visibleEnd = std::min(end, xToTime(static_cast<float>(clip.getRight())));
  const float referenceOffset = ScaleUtils::getReferenceOffsetSemitones(pitchReferenceHz);
  const auto referenceColour = theme::hue(0xFF73D3E8u);
  const auto fillColour = referenceColour.withAlpha(0.13f);
  const auto borderColour = referenceColour.withAlpha(0.85f);
  constexpr float borderWidth = 1.0f;
  for (const auto& note : midiReferenceNotes)
  {
    const double start = origin + note.startSeconds;
    const double stop = std::min(end, origin + note.endSeconds);
    if (stop <= visibleStart || start >= visibleEnd || stop <= start)
      continue;

    const float x = timeToX(start);
    const float y = midiToY(static_cast<float>(note.midiPitch) + referenceOffset);
    const juce::Rectangle<float> bounds(x, y, timeToX(stop) - x, pixelsPerSemitone);
    if (!clip.toFloat().intersects(bounds))
      continue;

    const float cornerRadius = std::min(bounds.getWidth(), bounds.getHeight()) * 0.5f;
    const auto outline = bounds.reduced(borderWidth * 0.5f);
    g.setColour(outline.isEmpty() ? borderColour : fillColour);
    g.fillRoundedRectangle(bounds, cornerRadius);
    if (!outline.isEmpty())
    {
      g.setColour(borderColour);
      g.drawRoundedRectangle(outline, cornerRadius - borderWidth * 0.5f, borderWidth);
    }
  }
}

void PianoRollComponent::drawBreathNotes(juce::Graphics &g)
{
  if (!showBreathsAndSibilance || !project || !coordMapper || pixelsPerSecond <= 0.0f)
    return;

  // Only the breaths that can reach the area being repainted
  // (PaintCulling.h); a dragged one's level label reaches about 50 points
  // past it.
  const auto reachable = paintculling::reachableSpan(g, 100.0f);
  const double visibleStartSeconds =
      std::max(scrollX, static_cast<double>(reachable.first)) / pixelsPerSecond;
  const double visibleEndSeconds =
      std::min(scrollX + getWidth(), static_cast<double>(reachable.second)) /
      pixelsPerSecond;
  BreathSibilanceRenderer::BreathView view;
  view.noteColour = [this](const Note &note)
  { return noteRenderer ? noteRenderer->bodyColour(note) : juce::Colours::white; };
  // The breath under the pointer is highlighted, and the one being dragged
  // stays so while the pointer leaves it.
  view.hovered = breathDragging ? breathDragGrabbed
                 : editMode == EditMode::Select ? hoveredBreath
                                                : -1;
  if (breathDragging)
  {
    view.draggedDb = [this](int key) -> std::optional<float>
    {
      for (const auto &item : breathDragItems)
        if (item.key == key)
          return item.db;
      return std::nullopt;
    };
    view.labelled = breathDragGrabbed;
  }
  BreathSibilanceRenderer::drawOutsideNotes(g, *project, *coordMapper,
                                            visibleStartSeconds,
                                            visibleEndSeconds, view);
}

int PianoRollComponent::findBreathAt(float x, float y) const
{
  if (!showBreathsAndSibilance || !project || !coordMapper || editMode != EditMode::Select)
    return -1;
  return BreathSibilanceRenderer::breathAt(*project, *coordMapper, x, y);
}

void PianoRollComponent::beginBreathDrag(int key, float worldY)
{
  breathDragItems.clear();
  breathDragging = false;
  breathDragGrabbed = -1;
  if (!project || key < 0)
    return;
  const auto placements = breathnotes::place(*project);
  const auto *placement = breathnotes::find(placements, key);
  if (placement == nullptr)
    return;
  BreathDragItem item;
  item.key = key;
  item.sourceFirst = std::max(
      0, static_cast<int>(std::floor(placement->left - placement->shift + 0.5f)));
  item.sourceLast =
      static_cast<int>(std::floor(placement->right - placement->shift + 0.5f));
  item.firstSample = static_cast<int>(std::lround(placement->left * HOP_SIZE));
  item.lastSample = static_cast<int>(std::lround(placement->right * HOP_SIZE));
  item.startDb = item.db =
      breathnotes::gainDb(project->getAudioData(), *placement);
  breathDragItems.push_back(item);
  breathDragging = true;
  breathDragStartY = worldY;
  breathDragGrabbed = key;
  breathPreviewValid = false;
  repaint();
}

const VisualWaveformEnvelope::GainCurve *
PianoRollComponent::breathGainPreview() const
{
  if (!project || !breathDragging || breathDragItems.empty())
    return nullptr;
  if (!breathPreviewValid)
  {
    breathPreviewValid = true;
    breathPreview = {};
    const auto &item = breathDragItems.front();
    const auto &audioData = project->getAudioData();
    if (item.db != item.startDb)
    {
      // The level is stored only when the drag ends: the gain from the
      // stored level to the dragged one, smoothed as the edit will apply it.
      auto [start, gains] = projectgain::changeRatioAround(
          audioData, projectgain::regions(*project),
          projectgain::regions(*project, {}, {item.key, item.db}),
          item.firstSample, item.lastSample);
      breathPreview.startSample = start;
      breathPreview.curveRate = SAMPLE_RATE;
      breathPreview.waveformRate = audioData.sampleRate;
      breathPreview.gains = std::move(gains);
    }
  }
  return breathPreview.gains.empty() ? nullptr : &breathPreview;
}

void PianoRollComponent::dragBreaths(float worldY)
{
  if (!breathDragging)
    return;
  // Ten pixels per dB, as the amplitude handle.
  const float deltaDb = -(worldY - breathDragStartY) / 10.0f;
  bool changed = false;
  for (auto &item : breathDragItems)
  {
    const float db = juce::jlimit(
        -60.0f, 24.0f, std::round((item.startDb + deltaDb) * 10.0f) / 10.0f);
    changed = changed || db != item.db;
    item.db = db;
  }
  if (!changed)
    return;
  // The background waveform follows the level as it is dragged.
  breathPreviewValid = false;
  invalidateWaveformCache();
  repaint();
}

void PianoRollComponent::releaseBreaths()
{
  if (!breathDragging)
    return;
  std::vector<gainedit::BreathChange> changes;
  for (const auto &item : breathDragItems)
    if (item.db != item.startDb)
      changes.push_back({item.sourceFirst, item.sourceLast, item.firstSample,
                         item.lastSample, item.startDb, item.db});
  breathDragging = false;
  breathDragGrabbed = -1;
  breathDragItems.clear();
  if (project && !changes.empty())
  {
    auto action = gainedit::breathGains(
        *project, std::move(changes),
        pitchToolController ? pitchToolController->onAmplitudeEdited
                            : std::function<void()>{},
        "Change Breath Level");
    action->redo();
    if (undoManager)
      undoManager->addAction(std::move(action));
  }
  repaint();
}

void PianoRollComponent::resetBreathLevel(int key)
{
  if (!project)
    return;
  const auto placements = breathnotes::place(*project);
  const auto *placement = breathnotes::find(placements, key);
  if (placement == nullptr)
    return;
  const float db = breathnotes::gainDb(project->getAudioData(), *placement);
  if (db == 0.0f)
    return;
  gainedit::BreathChange change{
      std::max(0, static_cast<int>(
                      std::floor(placement->left - placement->shift + 0.5f))),
      static_cast<int>(std::floor(placement->right - placement->shift + 0.5f)),
      static_cast<int>(std::lround(placement->left * HOP_SIZE)),
      static_cast<int>(std::lround(placement->right * HOP_SIZE)), db, 0.0f};
  auto action = gainedit::breathGains(
      *project, {change},
      pitchToolController ? pitchToolController->onAmplitudeEdited
                          : std::function<void()>{},
      "Reset Breath Level");
  action->redo();
  if (undoManager)
    undoManager->addAction(std::move(action));
  repaint();
}

void PianoRollComponent::drawGameChunksDebugOverlay(juce::Graphics &g)
{
  if (!showSegmentsDebug || !project)
    return;

  const auto &audioData = project->getAudioData();
  if (audioData.segmentChunkRanges.empty())
    return;

  const float height =
      (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;

  g.setColour(juce::Colours::orange.withAlpha(0.10f));
  for (const auto &range : audioData.segmentChunkRanges)
  {
    int startFrame = std::max(0, range.first);
    int endFrame = std::max(startFrame, range.second);
    if (endFrame <= startFrame)
      continue;

    const float x1 = framesToSeconds(startFrame) * pixelsPerSecond;
    const float x2 = framesToSeconds(endFrame) * pixelsPerSecond;
    g.fillRect(x1, 0.0f, std::max(1.0f, x2 - x1), height);
  }

  g.setColour(juce::Colours::orange.withAlpha(0.75f));
  for (const auto &range : audioData.segmentChunkRanges)
  {
    int startFrame = std::max(0, range.first);
    int endFrame = std::max(startFrame, range.second);
    if (endFrame <= startFrame)
      continue;

    const float x = framesToSeconds(startFrame) * pixelsPerSecond;
    g.drawVerticalLine(static_cast<int>(x), 0.0f, height);
  }
}

void PianoRollComponent::drawGameValuesDebugOverlay(juce::Graphics &g)
{
  if (!showGameValuesDebug || !project)
    return;

  const auto &audioData = project->getAudioData();
  if (audioData.segmentDebugChunks.empty())
    return;

  const int totalFrames = static_cast<int>(audioData.f0.size());
  if (totalFrames <= 0)
    return;

  const int visibleStartFrame = std::max(
      0, static_cast<int>(scrollX / pixelsPerSecond * audioData.sampleRate /
                          HOP_SIZE));
  const int visibleEndFrame = std::min(
      totalFrames, static_cast<int>((scrollX + getVisibleContentWidth()) /
                                    pixelsPerSecond * audioData.sampleRate /
                                    HOP_SIZE) +
                       1);
  if (visibleEndFrame <= visibleStartFrame)
    return;

  const float contentHeight =
      (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
  g.setFont(juce::FontOptions(10.5f));
  const int maxChunks = 60;
  int chunksDrawn = 0;

  for (const auto &chunk : audioData.segmentDebugChunks)
  {
    const int startFrame = std::max(0, chunk.startFrame);
    const int endFrame = std::max(startFrame, chunk.endFrame);
    if (endFrame <= startFrame)
      continue;
    if (endFrame <= visibleStartFrame || startFrame >= visibleEndFrame)
      continue;

    int noteCount = 0;
    int restCount = 0;
    int eventLabelsInChunk = 0;

    const float x1 = framesToSeconds(startFrame) * pixelsPerSecond;
    const float x2 = framesToSeconds(endFrame) * pixelsPerSecond;
    const float width = x2 - x1;
    if (width < 8.0f)
      continue;

    const float chunkSeconds =
        static_cast<float>(endFrame - startFrame) * HOP_SIZE /
        static_cast<float>(audioData.sampleRate);

    // Chunk boundary and chunk-level debug label.
    g.setColour(juce::Colours::orange.withAlpha(0.78f));
    g.drawVerticalLine(static_cast<int>(x1), 0.0f, contentHeight);

    // Raw GAME event markers/labels inside this chunk.
    for (size_t i = 0; i < chunk.events.size(); ++i)
    {
      const auto &ev = chunk.events[i];
      if (ev.endFrame <= startFrame || ev.startFrame >= endFrame)
        continue;

      const int overlapStart = std::max(startFrame, ev.startFrame);
      const int overlapEnd = std::min(endFrame, ev.endFrame);
      if (overlapEnd <= overlapStart)
        continue;

      const float ex1 = framesToSeconds(overlapStart) * pixelsPerSecond;
      const float ex2 = framesToSeconds(overlapEnd) * pixelsPerSecond;
      const float ew = std::max(1.0f, ex2 - ex1);

      if (ev.isRest)
      {
        ++restCount;
        // Red: rest segments placed on nearby note lane (not at top).
        float anchorMidi = 60.0f;
        bool foundAnchor = false;
        for (int k = static_cast<int>(i) - 1; k >= 0; --k)
        {
          if (!chunk.events[static_cast<size_t>(k)].isRest)
          {
            anchorMidi = chunk.events[static_cast<size_t>(k)].midiNote;
            foundAnchor = true;
            break;
          }
        }
        if (!foundAnchor)
        {
          for (size_t k = i + 1; k < chunk.events.size(); ++k)
          {
            if (!chunk.events[k].isRest)
            {
              anchorMidi = chunk.events[k].midiNote;
              foundAnchor = true;
              break;
            }
          }
        }
        anchorMidi = juce::jlimit(static_cast<float>(MIN_MIDI_NOTE),
                                  static_cast<float>(MAX_MIDI_NOTE),
                                  anchorMidi);
        const float yCenter =
            midiToY(anchorMidi) + pixelsPerSemitone * 0.5f;
        const float restBandHeight = std::max(6.0f, pixelsPerSemitone * 0.62f);
        const float restBandTop = yCenter - restBandHeight * 0.5f;
        g.setColour(juce::Colours::red.withAlpha(0.55f));
        g.fillRect(ex1, restBandTop, ew, restBandHeight);
        g.setColour(juce::Colours::red.withAlpha(0.95f));
        g.drawVerticalLine(static_cast<int>(ex1), restBandTop,
                           restBandTop + restBandHeight);

        if (ew > 40.0f)
        {
          juce::String restTag = "rest";
          if (i == 0)
            restTag = "pre-rest";
          else if (i + 1 == chunk.events.size())
            restTag = "post-rest";
          g.setColour(juce::Colours::white.withAlpha(0.95f));
          g.drawFittedText(restTag + " d:" + juce::String(overlapEnd - overlapStart),
                           static_cast<int>(ex1) + 2,
                           static_cast<int>(restBandTop),
                           static_cast<int>(ew) - 3,
                           static_cast<int>(restBandHeight),
                           juce::Justification::centredLeft, 1, 0.85f);
        }
        else if (ew > 12.0f)
        {
          g.setColour(juce::Colours::white.withAlpha(0.95f));
          g.drawFittedText("R", static_cast<int>(ex1) + 1,
                           static_cast<int>(restBandTop),
                           static_cast<int>(ew) - 1,
                           static_cast<int>(restBandHeight),
                           juce::Justification::centredLeft, 1, 1.0f);
        }
        continue;
      }

      ++noteCount;

      // Black: midi segments (placed on their pitch row).
      const float noteMidi = juce::jlimit(static_cast<float>(MIN_MIDI_NOTE),
                                          static_cast<float>(MAX_MIDI_NOTE),
                                          ev.midiNote);
      const float yCenter = midiToY(noteMidi) + pixelsPerSemitone * 0.5f;
      const float h = std::max(6.0f, pixelsPerSemitone * 0.72f);
      const float ny = yCenter - h * 0.5f;
      g.setColour(juce::Colours::black.withAlpha(0.84f));
      g.fillRoundedRectangle(ex1, ny, ew, h, 2.0f);

      if (ew > 60.0f && eventLabelsInChunk < 80)
      {
        const juce::String noteLabel =
            "ev#" + juce::String(static_cast<int>(i)) + " m:" +
            juce::String(ev.midiNote, 2) + " f:" + juce::String(overlapStart) +
            "-" + juce::String(overlapEnd) + " d:" +
            juce::String(overlapEnd - overlapStart) + " att:" +
            juce::String(ev.attachedStartFrame) + " durS:" +
            juce::String(ev.durationSeconds, 3);
        g.setColour(juce::Colours::white.withAlpha(0.95f));
        g.drawFittedText(noteLabel, static_cast<int>(ex1) + 3,
                         static_cast<int>(ny) - 15,
                         static_cast<int>(std::min(320.0f, ew)), 13,
                         juce::Justification::centredLeft, 1, 0.70f);
        ++eventLabelsInChunk;
      }
      else if (ew > 22.0f)
      {
        g.setColour(juce::Colours::white.withAlpha(0.95f));
        g.drawFittedText("m:" + juce::String(ev.midiNote, 1),
                         static_cast<int>(ex1) + 2, static_cast<int>(ny),
                         static_cast<int>(ew) - 3, static_cast<int>(h),
                         juce::Justification::centredLeft, 1, 0.9f);
      }
      else if (ew > 8.0f)
      {
        g.setColour(juce::Colours::white.withAlpha(0.95f));
        g.drawVerticalLine(static_cast<int>(ex1 + 0.5f), ny, ny + h);
      }
    }

    const juce::String label =
        "S" + juce::String(chunk.chunkIndex) + " f:" +
        juce::String(startFrame) + "-" + juce::String(endFrame) + " len:" +
        juce::String(endFrame - startFrame) + "f/" +
        juce::String(chunkSeconds, 2) + "s n:" + juce::String(noteCount) +
        " r:" + juce::String(restCount) + " ev:" +
        juce::String(static_cast<int>(chunk.events.size())) + " rstTh:" +
        juce::String(chunk.shortRestThreshold);

    const int textX = static_cast<int>(x1 + 3.0f);
    const int textY = 16;
    const int textWidth = std::max(40, static_cast<int>(width - 6.0f));
    const int textHeight = 14;

    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.fillRect(static_cast<float>(textX), static_cast<float>(textY),
               static_cast<float>(textWidth), static_cast<float>(textHeight));
    g.setColour(juce::Colours::white.withAlpha(0.96f));
    g.drawFittedText(label, textX + 2, textY, textWidth - 4, textHeight,
                     juce::Justification::centredLeft, 1, 0.8f);

    ++chunksDrawn;
    if (chunksDrawn >= maxChunks)
      break;
  }
}

void PianoRollComponent::drawTimeline(juce::Graphics &g)
{
  TimelineRenderer::TimelineParams params;
  params.displayMode = timelineDisplayMode;
  params.beatNumerator = timelineBeatNumerator;
  params.beatSeconds = getTimelineBeatSeconds();
  params.barSeconds = getTimelineBarSeconds();
  params.gridSeconds = getTimelineGridSeconds();
  params.componentWidth = getWidth();
  timelineRenderer->drawTimeline(g, params);
}

void PianoRollComponent::drawLoopTimeline(juce::Graphics &g)
{
  TimelineRenderer::LoopParams params;
  params.displayMode = timelineDisplayMode;
  params.beatNumerator = timelineBeatNumerator;
  params.beatSeconds = getTimelineBeatSeconds();
  params.barSeconds = getTimelineBarSeconds();
  params.gridSeconds = getTimelineGridSeconds();
  params.componentWidth = getWidth();
  params.loopStartSeconds = 0.0;
  params.loopEndSeconds = 0.0;
  params.loopEnabled = false;
  // Match prior behaviour: if there's no project, draw only the empty gutter.
  if (project)
  {
    if (loopDragHandler_ && loopDragHandler_->isDragging())
    {
      params.loopStartSeconds = loopDragHandler_->getDragStartSeconds();
      params.loopEndSeconds = loopDragHandler_->getDragEndSeconds();
      params.loopEnabled = true;
    }
    else
    {
      const auto &loopRange = project->getLoopRange();
      params.loopStartSeconds = loopRange.startSeconds;
      params.loopEndSeconds = loopRange.endSeconds;
      params.loopEnabled = loopRange.enabled;
    }
  }
  timelineRenderer->drawLoopTimeline(g, params);
}

void PianoRollComponent::drawNotes(juce::Graphics &g, NoteRenderPass pass)
{
  auto rendererPass = NoteRenderer::Pass::Overlay;
  if (pass == NoteRenderPass::Body)
    rendererPass = NoteRenderer::Pass::Body;
  else if (pass == NoteRenderPass::HoverShadow)
    rendererPass = NoteRenderer::Pass::HoverShadow;
  else if (pass == NoteRenderPass::HoveredBody)
    rendererPass = NoteRenderer::Pass::HoveredBody;

  const bool splitModeActive = editMode == EditMode::Split;
  noteRenderer->setHoveredNote(hoveredNote);
  noteRenderer->setShowNoteFramesDebug(showNoteFramesDebug);
  noteRenderer->setPreviewPlaybackState(previewPlaybackActive,
                                        previewPlaybackStartFrame,
                                        previewPlaybackEndFrame,
                                        previewPlaybackCurrentTime);
  // The notes under the pointer's drag - an edge, or up and down - are
  // another body at every step: out of the bodies' one picture, each drawn
  // on its own with the lines.
  std::vector<const Note *> dragged;
  if (bodylayer::liveNotesApart())
  {
    if (selectHandler_)
    {
      if (const auto *note = selectHandler_->getResizedNote())
        dragged.push_back(note);
      if (selectHandler_->isSingleNoteDragging())
        if (const auto *note = selectHandler_->getDraggedNote())
          dragged.push_back(note);
    }
    if (pitchEditor)
    {
      if (pitchEditor->isDraggingNote())
        if (const auto *note = pitchEditor->getDraggedNote())
          dragged.push_back(note);
      if (pitchEditor->isDraggingMultiNotes())
        dragged.insert(dragged.end(), pitchEditor->getDraggedNotes().begin(),
                       pitchEditor->getDraggedNotes().end());
    }
  }
  noteRenderer->setLiveNotes(std::move(dragged));
  // The bodies from their one picture, the lines over it (BodyLayer.h).
  if (pass == NoteRenderPass::Body && bodylayer::enabled() &&
      bodylayer::wholePixels(g.getInternalContext().getPhysicalPixelScaleFactor()))
  {
    drawNoteBodiesKept(g, splitModeActive);
    return;
  }
  // (The cached layers draw other notes through the same renderer, into
  // images of their own: not from the bodies kept.)
  noteRenderer->setBodyImageCache(&bodyImages);
  if (pass == NoteRenderPass::Body && bodylayer::linesLast())
  {
    // (tests) The bodies as without the layer, the lines after them all.
    noteRenderer->setParts(NoteRenderer::Parts::bodiesAsImages);
    noteRenderer->draw(g, rendererPass, splitModeActive, getWidth());
    noteRenderer->setParts(NoteRenderer::Parts::lines);
    noteRenderer->draw(g, rendererPass, splitModeActive, getWidth());
    noteRenderer->setParts(NoteRenderer::Parts::whole);
  }
  else
    noteRenderer->draw(g, rendererPass, splitModeActive, getWidth());
  noteRenderer->setBodyImageCache(nullptr);
}

void PianoRollComponent::drawNoteBodiesKept(juce::Graphics &g, bool splitModeActive)
{
  // The rows in view, in the canvas's own points (paint() has moved the
  // origin there).
  const juce::Rectangle<int> view(static_cast<int>(scrollX), static_cast<int>(scrollY),
                                  getVisibleContentWidth(), getVisibleContentHeight());
  // The waveform shape worked out for a note is used by all that follows in
  // this paint: the digest, the tiles filled, the lines.
  noteRenderer->keepEnvelopes(true);
  const double savedScrollX = coordMapper->getScrollX();
  bodyLayer.paint(g, view, [&](juce::Graphics &target, juce::Rectangle<int> area)
  {
    // The notes that reach `area`: the renderer leaves out what lies off
    // its scroll position and width.
    coordMapper->setScrollX(area.getX() - layerstrip::cullMargin);
    // Into a picture, each body as it was drawn into the window (an image
    // of its own for a wide one); for the digest, the calls that make it.
    const bool asBefore = bodylayer::filledBySystem() && !drawingdigest::counting(target);
    noteRenderer->setParts(asBefore ? NoteRenderer::Parts::bodiesAsImages
                                    : NoteRenderer::Parts::bodies);
    noteRenderer->draw(target, NoteRenderer::Pass::Body, splitModeActive,
                       area.getWidth() + static_cast<int>(2.0 * layerstrip::cullMargin));
    noteRenderer->setParts(NoteRenderer::Parts::whole);
    coordMapper->setScrollX(savedScrollX);
  });
  coordMapper->setScrollX(savedScrollX);
  // (The body of a note being dragged: its image the one kept while the
  // pointer rests between two steps.)
  noteRenderer->setBodyImageCache(&bodyImages);
  noteRenderer->setParts(NoteRenderer::Parts::lines);
  noteRenderer->draw(g, NoteRenderer::Pass::Body, splitModeActive, getWidth());
  noteRenderer->setParts(NoteRenderer::Parts::whole);
  noteRenderer->setBodyImageCache(nullptr);
  noteRenderer->keepEnvelopes(false);
}

void PianoRollComponent::drawPitchCurves(juce::Graphics &g)
{
  PitchCurveRenderer::Params params;
  params.showDeltaPitch = showDeltaPitch;
  params.showBasePitch = showBasePitch;
  params.showUvInterpolationDebug = showUvInterpolationDebug;
  params.showActualF0Debug = showActualF0Debug;
  params.showCleanedF0Debug = showCleanedF0Debug;
  params.showVocoderF0Debug = showVocoderF0Debug;
  params.hidePitchCurves = false;
  params.componentWidth = getWidth();

  if (editMode == EditMode::PitchShaper && pitchShaperHandler_ &&
      pitchShaperHandler_->hasAnchors())
  {
    auto oldParams = params;
    oldParams.showDeltaPitch = true;
    oldParams.showBasePitch = false;
    oldParams.showUvInterpolationDebug = false;
    oldParams.showActualF0Debug = false;
    oldParams.showCleanedF0Debug = false;
    oldParams.showVocoderF0Debug = false;
    oldParams.pitchCurveAlpha = 0.24f;
    oldParams.midiCurveOverride = &pitchShaperHandler_->getOriginalMidiCurve();
    pitchCurveRenderer->draw(g, oldParams);

    params.showDeltaPitch = true;
    params.pitchCurveAlpha = 1.0f;
    params.midiCurveOverride = &pitchShaperHandler_->getPreviewMidiCurve();
    // Keep the line being placed whole: within the drawn stretch,
    // breath/sibilance frames are dashed now and left out once the drawing
    // is applied. The rest of the curve leaves them out as usual.
    const auto drawnFrames = pitchShaperHandler_->getDrawnFrameRange();
    params.dashNoiseFirstFrame = drawnFrames.first;
    params.dashNoiseLastFrame = drawnFrames.second;
  }
  pitchCurveRenderer->draw(g, params);
}

void PianoRollComponent::drawPianoKeys(juce::Graphics &g)
{
  ScaleMode activeScaleMode = ScaleMode::Chromatic;
  if (snapToSemitoneDrag && dragSnapMode == DragSnapMode::Scale)
  {
    // In a song that changes key: the key of the stretch at the left edge,
    // its mode with its root.
    activeScaleMode = previewScaleMode.value_or(keyModeAtViewLeft());
  }
  const int activeScaleRootNote = previewScaleRootNote.value_or(keyRootAtViewLeft());
  const int horizontalScrollBarSize =
      showHorizontalScrollBar ? APP_SCROLLBAR_THICKNESS : 0;
  pianoKeysRenderer->draw(g, getHeight(), horizontalScrollBarSize,
                          activeScaleMode, activeScaleRootNote,
                          ScaleUtils::getReferenceOffsetSemitones(
                              pitchReferenceHz));
}

float PianoRollComponent::midiToY(float midiNote) const
{
  return (MAX_MIDI_NOTE - midiNote) * pixelsPerSemitone;
}

float PianoRollComponent::yToMidi(float y) const
{
  return MAX_MIDI_NOTE - y / pixelsPerSemitone;
}

float PianoRollComponent::timeToX(double time) const
{
  return static_cast<float>(time * pixelsPerSecond);
}

double PianoRollComponent::xToTime(float x) const
{
  return x / pixelsPerSecond;
}

double PianoRollComponent::getTimelineQuarterNoteSeconds() const
{
  const double bpm = juce::jlimit(20.0, 300.0, timelineTempoBpm);
  return bpm > 0.0 ? 60.0 / bpm : (60.0 / 120.0);
}

double PianoRollComponent::getTimelineBeatSeconds() const
{
  const int denominator = normalizeTimelineBeatDenominator(timelineBeatDenominator);
  return getTimelineQuarterNoteSeconds() * (4.0 / static_cast<double>(denominator));
}

double PianoRollComponent::getTimelineBarSeconds() const
{
  const int numerator = juce::jmax(1, timelineBeatNumerator);
  return getTimelineBeatSeconds() * static_cast<double>(numerator);
}

double PianoRollComponent::getTimelineGridSeconds() const
{
  if (timelineGridDivision == TimelineGridDivision::Adaptive)
    return getTimelineQuarterNoteSeconds() * getAdaptiveGridStep().quarterNotes;
  const double quarterNotes = gridDivisionToQuarterNotes(timelineGridDivision);
  return getTimelineQuarterNoteSeconds() * quarterNotes;
}

adaptiveGrid::Step PianoRollComponent::getAdaptiveGridStep() const
{
  const double quarter = getTimelineQuarterNoteSeconds();
  return adaptiveGrid::choose(quarter * static_cast<double>(pixelsPerSecond),
                              getTimelineBarSeconds() / quarter);
}

void PianoRollComponent::tellAdaptiveGridStep()
{
  if (timelineGridDivision != TimelineGridDivision::Adaptive)
    return;
  const auto step = getAdaptiveGridStep();
  if (toldAdaptiveStep == step)
    return;
  toldAdaptiveStep = step;
  // After this paint, not in it: the panel's button repaints itself.
  juce::Component::SafePointer<PianoRollComponent> safeThis(this);
  juce::MessageManager::callAsync([safeThis, step]
  {
    if (safeThis != nullptr && safeThis->onAdaptiveGridChanged)
      safeThis->onAdaptiveGridChanged(step);
  });
}

bool PianoRollComponent::shouldSnapCycleToGrid() const
{
  return timelineDisplayMode == TimelineDisplayMode::Beats &&
         timelineSnap &&
         getTimelineGridSeconds() > 1.0e-6;
}

double PianoRollComponent::snapTimeToTimelineGrid(double timeSeconds) const
{
  if (!shouldSnapCycleToGrid())
    return std::max(getTimelineStart(), timeSeconds);

  const double interval = getTimelineGridSeconds();
  const double snapped =
      coordMapper->snapProjectTimeToTimelineGrid(timeSeconds, interval);
  return std::max(getTimelineStart(), snapped);
}

bool PianoRollComponent::shouldSnapWarpToGrid() const
{
  return timelineDisplayMode == TimelineDisplayMode::Beats &&
         timelineSnap && getTimelineGridSeconds() > 1.0e-6;
}

double PianoRollComponent::snapWarpFrameToGrid(double frame) const
{
  if (!shouldSnapWarpToGrid())
    return frame;
  const double seconds = frame * HOP_SIZE / static_cast<double>(SAMPLE_RATE);
  const double snapped = coordMapper->snapProjectTimeToTimelineGrid(
      seconds, getTimelineGridSeconds());
  return snapped * SAMPLE_RATE / static_cast<double>(HOP_SIZE);
}

bool PianoRollComponent::isCanvasPoint(const juce::MouseEvent &e) const
{
  return e.x >= pianoKeysWidth && e.y >= headerHeight &&
         e.x < pianoKeysWidth + getVisibleContentWidth() &&
         e.y < headerHeight + getVisibleContentHeight();
}

bool PianoRollComponent::isModifierZoomDrag(const juce::MouseEvent &e) const
{
  // Alt + drag in empty space zooms (Melodyne's magnifier); Cmd is left to
  // selection, as in Cubase. Shift + Alt sets the playhead, and Alt on a
  // note, handle or anchor belongs to the tool.
  if (!e.mods.isAltDown() || e.mods.isShiftDown() || e.mods.isCommandDown() ||
      e.mods.isCtrlDown())
    return false;
  return isEmptyCanvasAt(e.x - pianoKeysWidth + static_cast<float>(scrollX),
                         e.y - headerHeight + static_cast<float>(scrollY));
}

bool PianoRollComponent::isEmptyCanvasAt(float worldX, float worldY) const
{
  if (!project)
    return true;
  if (editMode == EditMode::Select && pitchToolHandles &&
      pitchToolHandles->hitTest(worldX, worldY) >= 0)
    return false;
  if (findBreathAt(worldX, worldY) >= 0)
    return false;
  if (editMode == EditMode::Warp && warpHandler_ &&
      (warpHandler_->isOverAnchor(worldX, worldY) ||
       warpHandler_->handlesDoubleClickAt(worldX, worldY)))
    return false;
  if (editMode == EditMode::PitchShaper && pitchShaperHandler_ &&
      pitchShaperHandler_->hasAnchorAt(worldX, worldY))
    return false;
  // A note's whole blob counts, not only its row.
  const double time = xToTime(worldX);
  for (const auto &note : project->getNotes())
  {
    if (note.isRest() || framesToSeconds(note.getEndFrame()) < time - 0.05 ||
        framesToSeconds(note.getStartFrame()) > time + 0.05)
      continue;
    if (getNoteHoverShadowBounds(note).contains(worldX, worldY))
      return false;
  }
  return true;
}

void PianoRollComponent::applyModifierZoomDrag(const juce::MouseEvent &e)
{
  const float deltaX = e.position.x - modifierZoomLastPosition.x;
  const float deltaY = modifierZoomLastPosition.y - e.position.y;
  modifierZoomLastPosition = e.position;

  if (std::abs(deltaX) < 0.01f && std::abs(deltaY) < 0.01f)
    return;

  const float mouseX = static_cast<float>(e.x - pianoKeysWidth);
  const float mouseY = static_cast<float>(e.y - headerHeight);

  if (std::abs(deltaX) >= 0.01f)
  {
    const float zoomFactorX = std::pow(1.0065f, deltaX);
    const double timeAtMouse = xToTime(mouseX + static_cast<float>(scrollX));
    const int visibleWidth = getVisibleContentWidth();
    const double totalTime = getTimelineLength();
    const float minPpsX =
        (visibleWidth > 0 && totalTime > 0.0)
            ? std::max(CoordinateMapper::minPixelsPerSecond,
                       static_cast<float>(visibleWidth / totalTime))
            : CoordinateMapper::minPixelsPerSecond;
    const float newPpsX = juce::jlimit(minPpsX, MAX_PIXELS_PER_SECOND,
                                       pixelsPerSecond * zoomFactorX);

    pixelsPerSecond = newPpsX;
    coordMapper->setPixelsPerSecond(newPpsX);

    const float newMouseX = static_cast<float>(timeAtMouse * newPpsX);
    scrollX = clampScrollX(static_cast<double>(newMouseX - mouseX));
    coordMapper->setScrollX(scrollX);
  }

  if (std::abs(deltaY) >= 0.01f)
  {
    const float zoomFactorY = std::pow(1.0065f, deltaY);
    setPixelsPerSemitone(pixelsPerSemitone * zoomFactorY, mouseY);
  }

  updateScrollBars();
  repaint();

  if (std::abs(deltaX) >= 0.01f && onZoomChanged)
    onZoomChanged(pixelsPerSecond);
}

std::vector<juce::Rectangle<float>> PianoRollComponent::trackNoteBounds(const Note& note, const Project& owner) const
{
  std::vector<juce::Rectangle<float>> result;
  if (!regionPreviews) return result;
  for (const auto& region : *regionPreviews) {
    if (region.pinned || region.sourceProject != &owner) continue;
    const double offset = region.projectHostOffsetSeconds - framesToSeconds(region.sourceFirstFrame);
    const double start = framesToSeconds(note.getShownStartFrame()) + offset;
    const double end = framesToSeconds(note.getShownEndFrame()) + offset;
    if (end <= region.startSeconds || start >= region.endSeconds) continue;
    const float left = pianoKeysWidth + timeToX(timelineToProject(std::max(start, region.startSeconds))) - scrollX;
    const float right = pianoKeysWidth + timeToX(timelineToProject(std::min(end, region.endSeconds))) - scrollX;
    const float y = headerHeight + coordMapper->midiToY(note.getAdjustedMidiNote()) - scrollY;
    result.emplace_back(left, y, std::max(4.0f, right - left), pixelsPerSemitone);
  }
  return result;
}

void PianoRollComponent::syncTrackPreviewSelection()
{
  if (regionPreviews)
    for (const auto& region : *regionPreviews) {
      if (region.active || region.pinned || !region.project || !region.sourceProject) continue;
      auto target = std::find_if(trackGestureTargets.begin(), trackGestureTargets.end(),
          [&](const auto& item) { return item.project == region.sourceProject; });
      if (target == trackGestureTargets.end() || (target->isValid && !target->isValid())) continue;
      for (auto& copy : region.project->getNotes())
        for (const auto& note : target->project->getNotes())
          if (note.getStartFrame() == copy.getStartFrame() + region.sourceFirstFrame &&
              note.getEndFrame() == copy.getEndFrame() + region.sourceFirstFrame) {
            copy.setSelected(note.isSelected());
            break;
          }
    }
  inactiveLayer = {};
  repaint();
}

bool PianoRollComponent::beginTrackGesture(const juce::MouseEvent& e)
{
  if (!trackViewMode || editMode != EditMode::Select || !getTrackEditTargets ||
      !e.mods.isLeftButtonDown() || !isCanvasPoint(e)) return false;
  trackGestureTargets = getTrackEditTargets();
  if (trackGestureTargets.empty()) return false;
  const float worldX = e.x - pianoKeysWidth + scrollX;
  const float worldY = e.y - headerHeight + scrollY;
  if ((hoveredNote && pitchToolHandles && pitchToolHandles->containsLayoutPoint(worldX, worldY)) ||
      (editMode == EditMode::Select && selectHandler_ &&
       selectHandler_->hitsResizeEdge(worldX, worldY)) ||
      findPreviewButtonNoteAt(worldX, worldY)) return false;
  Note* hit = nullptr;
  std::vector<Project*> selectedOwners;
  trackGestureNotes.clear();
  for (auto& target : trackGestureTargets) {
    for (auto* note : collectPitchMacroNotes(*target.project, true, target.frames)) {
      for (const auto& bounds : trackNoteBounds(*note, *target.project))
        if (bounds.contains(e.position)) hit = note;
      if (note->isSelected()) {
        trackGestureNotes.push_back({note, target.project, note->getMidiNote(), note->getMidiNote()});
        if (std::find(selectedOwners.begin(), selectedOwners.end(), target.project) == selectedOwners.end())
          selectedOwners.push_back(target.project);
      }
    }
  }
  const bool additive = e.mods.isCommandDown() || e.mods.isCtrlDown() || e.mods.isShiftDown();
  if (hit && additive) {
    hit->setSelected(!hit->isSelected());
    syncTrackPreviewSelection();
    trackGestureNotes.clear();
  } else if (hit && hit->isSelected() && selectedOwners.size() > 1) {
    std::vector<Note*> activeNotes;
    for (const auto& item : trackGestureNotes)
      if (item.owner == project) activeNotes.push_back(item.note);
    beginMacroCurvePreview(activeNotes);
    beginInactiveMacroPreview(trackGestureTargets);
  } else if (!hit) {
    trackBoxSelecting = true;
    trackBoxInitialSelection.clear();
    if (additive)
      for (const auto& item : trackGestureNotes) trackBoxInitialSelection.push_back(item.note);
    if (!additive)
      for (auto& target : trackGestureTargets)
        for (auto& note : target.project->getNotes()) note.setSelected(false);
    trackGestureNotes.clear();
    syncTrackPreviewSelection();
  } else {
    if (!hit->isSelected())
      for (auto& target : trackGestureTargets)
        for (auto& note : target.project->getNotes()) note.setSelected(false);
    syncTrackPreviewSelection();
    return false;
  }
  trackGestureActive = true;
  trackGestureStart = trackGestureEnd = e.position;
  return true;
}

void PianoRollComponent::updateTrackGesture(const juce::MouseEvent& e)
{
  trackGestureEnd = e.position;
  if (trackBoxSelecting) {
    const auto rect = juce::Rectangle<float>(trackGestureStart, trackGestureEnd);
    for (auto& target : trackGestureTargets) {
      if (target.isValid && !target.isValid()) continue;
      for (auto* note : collectPitchMacroNotes(*target.project, true, target.frames)) {
        bool selected = std::find(trackBoxInitialSelection.begin(), trackBoxInitialSelection.end(), note)
                        != trackBoxInitialSelection.end();
        for (const auto& bounds : trackNoteBounds(*note, *target.project))
          selected |= rect.intersects(bounds);
        note->setSelected(selected);
      }
    }
    syncTrackPreviewSelection();
  } else {
    float delta = (trackGestureStart.y - e.position.y) / pixelsPerSemitone;
    if (snapToSemitoneDrag != e.mods.isAltDown()) delta = std::round(delta);
    for (auto& item : trackGestureNotes) {
      auto target = std::find_if(trackGestureTargets.begin(), trackGestureTargets.end(),
          [&](const auto& target) { return target.project == item.owner; });
      if (target != trackGestureTargets.end() && (!target->isValid || target->isValid()))
        item.note->setMidiNote(item.midi + delta);
    }
    repaint();
  }
}

void PianoRollComponent::finishTrackGesture()
{
  trackGestureActive = false;
  trackBoxSelecting = false;
  endMacroCurvePreview();
  auto notes = trackGestureNotes;
  auto targets = trackGestureTargets;
  notes.erase(std::remove_if(notes.begin(), notes.end(), [&](const auto& item) {
    auto target = std::find_if(targets.begin(), targets.end(), [&](const auto& target)
        { return target.project == item.owner; });
    return target == targets.end() || (target->isValid && !target->isValid());
  }), notes.end());
  for (auto& item : notes) item.finalMidi = item.note->getMidiNote();
  if (std::none_of(notes.begin(), notes.end(), [](const auto& item) {
      return std::abs(item.finalMidi - item.midi) > 0.0001f; })) { repaint(); return; }
  auto safe = juce::Component::SafePointer<PianoRollComponent>(this);
  auto apply = [safe, notes, targets](bool redo) {
    if (!safe) return;
    for (const auto& target : targets) {
      if (target.isValid && !target.isValid()) continue;
      int first = std::numeric_limits<int>::max(), last = -1;
      for (const auto& item : notes) {
        if (item.owner != target.project) continue;
        item.note->setMidiNote(redo ? item.finalMidi : item.midi);
        item.note->markDirty(); item.note->markSynthDirty();
        first = std::min(first, item.note->getStartFrame());
        last = std::max(last, item.note->getEndFrame());
      }
      if (last < first) continue;
      PitchCurveProcessor::rebuildBaseFromNotes(*target.project);
      target.project->markNoteEditDirtyRange(first, last);
      target.project->setModified(true);
      if (target.project == safe->project) {
        if (safe->onPitchEdited) safe->onPitchEdited();
        if (safe->onPitchEditFinished) safe->onPitchEditFinished();
      } else if (target.onChanged) target.onChanged(true);
    }
    safe->invalidateBasePitchCache(); safe->repaint();
  };
  class TrackDragAction final : public UndoableAction {
  public:
    explicit TrackDragAction(std::function<void(bool)> apply) : apply(std::move(apply)) {}
    void undo() override { apply(false); }
    void redo() override { apply(true); }
    juce::String getName() const override { return "Drag Track Notes"; }
    bool ownsProjectContext() const override { return true; }
    bool requiresAudioResynthesis() const override { return false; }
  private: std::function<void(bool)> apply;
  };
  apply(true);
  if (undoManager) undoManager->addAction(std::make_unique<TrackDragAction>(apply));
}

namespace
{
// The frame monitor's record of a press, drag or release of the mouse the
// roll handles (FrameMonitor::editHandled), made as the handler is left:
// how long the main thread was on it.
class MonitoredEdit
{
public:
  explicit MonitoredEdit(const PianoRollComponent &rollHandling)
      : roll(rollHandling), beganMs(rollHandling.getFrameMonitor() != nullptr ? FrameMonitor::nowMs() : 0.0)
  {
  }

  ~MonitoredEdit()
  {
    if (beganMs > 0.0)
      if (auto *monitor = roll.getFrameMonitor())
        monitor->editHandled(beganMs, FrameMonitor::nowMs());
  }

private:
  const PianoRollComponent &roll;
  const double beganMs;
};
} // namespace

void PianoRollComponent::mouseDown(const juce::MouseEvent &e)
{
  stopViewGlide(); // the user's own hand: the view stays where it is
  editclock::dragDown(); // how long it is held still before it is let go
  if (onEditGestureStart)
    onEditGestureStart();
  const MonitoredEdit monitored(*this);
  swallowGestureUntilMouseUp = false;
  playheadDragActive = false;
  keyFlagDragIndex = -1;

  if (!project)
  {
    // The active region may still be analysing; the other regions stay
    // clickable so the user can move on to one that is ready.
    if (e.mods.isLeftButtonDown() && isCanvasPoint(e) && onInactiveRegionClicked)
    {
      if (const auto *region = findTrackRegionAtPointer(e.position))
      {
        const juce::String key = region->key;
        swallowGestureUntilMouseUp = true;
        onInactiveRegionClicked(key);
        repaint();
      }
    }
    return;
  }

  float adjustedX = e.x - pianoKeysWidth + static_cast<float>(scrollX);
  float adjustedY = e.y - headerHeight + static_cast<float>(scrollY);

  // A click among the notes lets go of the accompaniment's clip: P then
  // takes the notes (the last thing clicked).
  if (laneClipSelected && isCanvasPoint(e))
  {
    laneClipSelected = false;
    repaint(0, loopStripBottom, getWidth(), CoordinateMapper::laneHeight);
    if (onLaneClipSelectionChanged)
      onLaneClipSelectionChanged();
  }

  if (e.mods.isPopupMenu() && isCanvasPoint(e))
  {
    juce::PopupMenu menu;
    menu.setLookAndFeel(&canvasPopupMenu::getLookAndFeel());
    auto choice = std::make_shared<int>(0);
    menu.addCustomItem(1, std::make_unique<canvasPopupMenu::Content>(choice));
    juce::Component::SafePointer<PianoRollComponent> safeThis(this);
    menu.showMenuAsync(juce::PopupMenu::Options()
                          .withTargetScreenArea(canvasPopupMenu::Content::getTargetArea(
                              e.getScreenPosition()))
                          .withDeletionCheck(*this),
                      [safeThis, choice](int result)
    {
      if (safeThis == nullptr || !safeThis->project || result == 0)
        return;
      if (*choice >= 1 && *choice <= 4)
      {
        const EditMode modes[] = { EditMode::Select, EditMode::Split,
                                   EditMode::PitchShaper, EditMode::Warp };
        const auto mode = modes[*choice - 1];
        if (safeThis->onEditModeRequested)
          safeThis->onEditModeRequested(mode);
        else
          safeThis->setEditMode(mode);
      }
    });
    return;
  }

  // Middle-mouse scrub: click-and-drag anywhere in the timeline/canvas
  // (ruler or note area) to move the playback cursor, mirroring Reaper's
  // own middle-button scrub. Takes priority over every other gesture so
  // held modifier keys never redirect it into zoom/pan.
  if (e.mods.isMiddleButtonDown() && e.x >= pianoKeysWidth)
  {
    middleButtonScrubActive = true;
    double time = std::max(getTimelineStart(), xToTime(adjustedX));
    setCursorTime(time);
    if (onSeek)
      onSeek(time);
    return;
  }

  if (isCanvasPoint(e) && isModifierZoomDrag(e))
  {
    modifierZoomDragActive = true;
    modifierZoomLastPosition = e.position;
    return;
  }

  // Alt has no canvas-wide meaning (the Alt-drag pan was removed: trackpad
  // and Magic Mouse scrolling cover it). In Select mode it inverts note-drag
  // snapping; in Warp mode Alt + click on an anchor deletes it.

  // Shift + Alt + click anywhere on the canvas grabs the playhead: it
  // follows the pointer while the button is held and is set on release,
  // like a click on the ruler, never moving playback that is running. It
  // takes the whole gesture: no tool sees it.
  if (isCanvasPoint(e) && e.mods.isShiftDown() && e.mods.isAltDown() &&
      !e.mods.isCommandDown() && !e.mods.isCtrlDown())
  {
    playheadDragActive = true;
    previewPlayheadDrag(std::max(getTimelineStart(), xToTime(adjustedX)));
    return;
  }

  // The accompaniment's clip, selected or let go (the standalone).
  if (laneMouseDown(e))
    return;
  // The project's end dragged (the standalone).
  if (projectEndMouseDown(e))
    return;
  // A flag on the ruler (a change of key) is dragged, and has a menu; so
  // has the bare ruler, to add one.
  if (keyFlagMouseDown(e))
    return;

  // Pressing on the ruler grabs the playhead like Shift + Alt + click: it
  // follows the pointer while held and is set on release; running playback
  // carries on.
  if (e.y < timelineHeight && e.x >= pianoKeysWidth)
  {
    playheadDragActive = true;
    previewPlayheadDrag(std::max(getTimelineStart(), xToTime(adjustedX)));
    return;
  }

  // Clicking a note name auditions its labelled pitch without changing the
  // current edit or transport state.
  if (e.x < pianoKeysWidth && e.y >= headerHeight &&
      e.y < getHeight() - (showHorizontalScrollBar ? 8 : 0))
  {
    const float referenceOffset =
        ScaleUtils::getReferenceOffsetSemitones(pitchReferenceHz);
    // yToMidi() returns the note at the row's top edge and descends across
    // the row. Ceiling keeps every pixel in this rendered row mapped to its
    // label; rounding would switch to the adjacent note halfway down.
    const int midiNote = static_cast<int>(
        std::ceil(yToMidi(adjustedY) - referenceOffset));
    if (midiNote >= MIN_MIDI_NOTE && midiNote <= MAX_MIDI_NOTE &&
        onPianoKeyAudition)
    {
      pianoKeyAuditionMouseDown = true;
      onPianoKeyAudition(midiNote);
    }
    return;
  }

  // Handle loop timeline drag (always active, priority over edit modes)
  if (loopDragHandler_->mouseDown(e, adjustedX, adjustedY))
    return;

  // Ignore clicks outside main area
  if (e.y < headerHeight || e.x < pianoKeysWidth)
    return;

  if (beginTrackGesture(e)) return;

  // Bind the project owning this pointer hit internally, then deliver the
  // same event to its tool. Routing does not privilege the bound region.
  if (e.mods.isLeftButtonDown() && onInactiveRegionClicked && isCanvasPoint(e))
  {
    const auto* region = findTrackRegionAtPointer(e.position);
    const bool handleHit = hoveredNote && pitchToolHandles &&
        pitchToolHandles->containsLayoutPoint(adjustedX, adjustedY);
    const double regionOffset = region ? region->projectHostOffsetSeconds -
        framesToSeconds(region->sourceFirstFrame) : projectToTimeline(0.0);
    const auto* boundWindow = findActiveRegionPreview();
    if (region && !handleHit && (region->sourceProject != project ||
        !juce::approximatelyEqual(regionOffset, projectToTimeline(0.0)) ||
        !boundWindow || boundWindow->key != region->key))
    {
      const juce::String key = region->key; // previews may be replaced below
      const auto* requestedProject = region->sourceProject;
      const double previousHostScroll = getHostScrollSeconds();
      const double previousScrollY = scrollY;

      onInactiveRegionClicked(key);
      repaint();

      // The new region may belong to another modification (new project) or be
      // a sibling of this one (same project, new window and offset). Either
      // way the host view must not have moved for the click to carry on.
      const bool viewStill =
          std::abs(getHostScrollSeconds() - previousHostScroll) * pixelsPerSecond < 0.5 &&
          juce::approximatelyEqual(scrollY, previousScrollY);
      const bool continuesIntoRegion = project != nullptr && project == requestedProject &&
          viewStill && juce::approximatelyEqual(projectToTimeline(0.0), regionOffset);
      if (!continuesIntoRegion)
      {
        swallowGestureUntilMouseUp = true;
        return;
      }

      // Same screen point, now in the new region's time.
      adjustedX = e.x - pianoKeysWidth + static_cast<float>(scrollX);
      adjustedY = e.y - headerHeight + static_cast<float>(scrollY);
      setHoveredNote(nullptr);
    }
    else if (trackViewMode && project != nullptr && !region && !handleHit)
    {
      // Outside every region in Track mode: the active take's audio there is
      // hidden, so nothing may be edited.
      swallowGestureUntilMouseUp = true;
      return;
    }
  }

  if (editMode == EditMode::Select)
  {
    if (auto *note = findPreviewButtonNoteAt(adjustedX, adjustedY))
    {
      triggerPreviewForNote(*note);
      return;
    }
  }

  // Delegate to current mode handler
  if (currentHandler_)
  {
    currentHandler_->mouseDown(e, adjustedX, adjustedY);
    updatePreviewButtonBounds();
  }
}

void PianoRollComponent::mouseDrag(const juce::MouseEvent &e)
{
  const MonitoredEdit monitored(*this);
  editclock::dragMoved();
  if (trackGestureActive) { updateTrackGesture(e); return; }
  if (e.mods.isPopupMenu())
    return;
  if (projectEndDragging)
  {
    projectEndMouseDrag(e);
    return;
  }
  if (keyFlagDragIndex >= 0)
  {
    keyFlagMouseDrag(e);
    return;
  }
  if (playheadDragActive)
  {
    const float adjustedX = e.x - pianoKeysWidth + static_cast<float>(scrollX);
    previewPlayheadDrag(std::max(getTimelineStart(), xToTime(adjustedX)));
    return;
  }
  if (swallowGestureUntilMouseUp)
    return;
  if (middleButtonScrubActive)
  {
    float adjustedX = e.x - pianoKeysWidth + static_cast<float>(scrollX);
    double time = std::max(getTimelineStart(), xToTime(adjustedX));
    setCursorTime(time);
    if (onSeek)
      onSeek(time);
    return;
  }

  if (modifierZoomDragActive)
  {
    applyModifierZoomDrag(e);
    return;
  }


  // Throttle repaints during drag to ~60fps max
  juce::int64 now = juce::Time::getMillisecondCounter();
  bool shouldRepaint = (now - lastDragRepaintTime) >= minDragRepaintInterval;
  juce::ignoreUnused(shouldRepaint);

  float adjustedX = e.x - pianoKeysWidth + static_cast<float>(scrollX);
  float adjustedY = e.y - headerHeight + static_cast<float>(scrollY);

  // Loop drag has priority (always active)
  if (loopDragHandler_->mouseDrag(e, adjustedX, adjustedY))
  {
    if (shouldRepaint)
    {
      repaint();
      lastDragRepaintTime = now;
    }
    return;
  }

  // Delegate to current mode handler
  if (currentHandler_ && currentHandler_->mouseDrag(e, adjustedX, adjustedY))
  {
    updatePreviewButtonBounds();
    if (shouldRepaint)
    {
      repaint();
      lastDragRepaintTime = now;
    }
  }
}

void PianoRollComponent::mouseUp(const juce::MouseEvent &e)
{
  const MonitoredEdit monitored(*this);
  if (trackGestureActive) { finishTrackGesture(); return; }
  if (e.mods.isPopupMenu())
    return;
  if (projectEndDragging)
  {
    projectEndMouseUp();
    return;
  }
  if (keyFlagDragIndex >= 0)
  {
    keyFlagMouseUp();
    return;
  }
  if (playheadDragActive)
  {
    playheadDragActive = false;
    repaint(); // drops the drag line
    const double time = playheadDragTime;
    if (onSetPlayhead)
      onSetPlayhead(time);
    else
    {
      setCursorTime(time);
      if (onSeek)
        onSeek(time);
    }
    return;
  }
  if (swallowGestureUntilMouseUp)
  {
    swallowGestureUntilMouseUp = false;
    return;
  }
  if (middleButtonScrubActive)
  {
    middleButtonScrubActive = false;
    return;
  }

  if (pianoKeyAuditionMouseDown)
  {
    pianoKeyAuditionMouseDown = false;
    if (onPianoKeyAuditionFinished)
      onPianoKeyAuditionFinished();
    return;
  }

  if (modifierZoomDragActive)
  {
    modifierZoomDragActive = false;
    return;
  }


  float adjustedX = e.x - pianoKeysWidth + static_cast<float>(scrollX);
  float adjustedY = e.y - headerHeight + static_cast<float>(scrollY);

  // Loop drag has priority (always active)
  if (loopDragHandler_->mouseUp(e, adjustedX, adjustedY))
    return;

  // Delegate to current mode handler
  if (currentHandler_)
  {
    currentHandler_->mouseUp(e, adjustedX, adjustedY);
    updatePreviewButtonBounds();
  }
}

void PianoRollComponent::mouseMove(const juce::MouseEvent &e)
{
  if (isCanvasPoint(e) && !isModifierZoomDrag(e)) prepareTrackPointer(e.position, true);
  const bool showZoomCursor = isCanvasPoint(e) && isModifierZoomDrag(e);
  const float adjustedX =
      e.x - pianoKeysWidth + static_cast<float>(scrollX);
  const float adjustedY =
      e.y - headerHeight + static_cast<float>(scrollY);

  Note *noteAtPointer = nullptr;
  if (e.y >= headerHeight && e.x >= pianoKeysWidth)
    noteAtPointer = findNoteAt(adjustedX, adjustedY);


  // Hide the bound take outside the track's playback windows, rather than
  // treating any one region as the interaction boundary.
  const bool overHoverControls = hoveredNote &&
      ((pitchToolHandles && pitchToolHandles->containsLayoutPoint(adjustedX, adjustedY)) ||
       findPreviewButtonNoteAt(adjustedX, adjustedY));
  if (!showZoomCursor && isCanvasPoint(e) && trackViewMode && !overHoverControls &&
      findTrackRegionAtPointer(e.position) == nullptr)
  {
    setHoveredNote(nullptr);
    loopDragHandler_->mouseMove(e, adjustedX, adjustedY);
    const auto stripCursor = loopDragHandler_->stripCursor();
    setMouseCursor(stripCursor ? *stripCursor : juce::MouseCursor(juce::MouseCursor::NormalCursor));
    return;
  }

  // Handle rows (including their gaps) keep their owner. Everywhere else,
  // a note directly under the pointer takes priority over the old layout.
  const bool overCurrentHandleArea = hoveredNote && pitchToolHandles &&
      pitchToolHandles->containsLayoutPoint(adjustedX, adjustedY);
  Note *noteUnderMouse = overCurrentHandleArea ? hoveredNote : noteAtPointer;
  if (!noteUnderMouse && hoveredNote)
  {
    auto hoverLayoutBounds = getPreviewHoverBounds(*hoveredNote);
    if (pitchToolHandles && !pitchToolHandles->isEmpty())
      hoverLayoutBounds = hoverLayoutBounds.getUnion(
          pitchToolHandles->getLayoutBounds());

    // Keep controls reachable across empty canvas without masking other notes.
    if (hoverLayoutBounds.expanded(4.0f).contains(adjustedX, adjustedY))
      noteUnderMouse = hoveredNote;
  }
  if (!noteUnderMouse)
    noteUnderMouse = findPreviewButtonNoteAt(adjustedX, adjustedY);
  if (!noteUnderMouse && hoveredNote && pitchToolHandles &&
      !pitchToolHandles->isEmpty() &&
      pitchToolHandles->hitTest(adjustedX, adjustedY) >= 0)
  {
    // Keep the note's hover controls visible while moving onto a handle.
    noteUnderMouse = hoveredNote;
  }
  if (!noteUnderMouse && hoveredNote &&
      getPreviewHoverBounds(*hoveredNote).contains(adjustedX, adjustedY))
  {
    noteUnderMouse = hoveredNote;
  }
  // Pitch Shaper mode uses its own point hover treatment. Split mode must wait until
  // its handler has resolved merge-boundary hover before changing hoveredNote.
  // Otherwise the preview/reset child components are shown and hidden again
  // during the same mouse event, which can stall the Windows mouse-message
  // loop while a custom cursor is active over a boundary.
  if (editMode != EditMode::Split)
    setHoveredNote(editMode == EditMode::PitchShaper ? nullptr : noteUnderMouse);

  // A breath note under the pointer, where no note or note control is.
  {
    const int breath =
        !noteUnderMouse && e.y >= headerHeight && e.x >= pianoKeysWidth
            ? findBreathAt(adjustedX, adjustedY)
            : -1;
    if (breath != hoveredBreath)
    {
      hoveredBreath = breath;
      repaint();
    }
  }

  // Loop timeline cursor handling (always active)
  loopDragHandler_->mouseMove(e, adjustedX, adjustedY);

  // Delegate to current mode handler
  if (currentHandler_)
    currentHandler_->mouseMove(e, adjustedX, adjustedY);

  // A merge boundary draws its own two-note hover treatment. Resolve the
  // split-mode hover once, after boundary hit-testing, so child controls never
  // enter a transient visible state over the boundary.
  if (editMode == EditMode::Split)
    setHoveredNote(splitHandler_ && splitHandler_->isHoveringMergeBoundary()
                       ? nullptr
                       : noteUnderMouse);

  // Pitch tool handle hover (uses raw event coordinates, not world-adjusted)
  if (editMode == EditMode::Select && pitchToolHandles && !pitchToolHandles->isEmpty() &&
      e.y >= headerHeight && e.x >= pianoKeysWidth)
  {
    int hitIndex = pitchToolHandles->hitTest(adjustedX, adjustedY);
    if (hitIndex != hoveredPitchToolHandle)
    {
      hoveredPitchToolHandle = hitIndex;
      pitchToolHandles->setHoveredHandleIndex(hitIndex);
      repaint();
    }
  }
  else if (hoveredPitchToolHandle != -1)
  {
    hoveredPitchToolHandle = -1;
    if (pitchToolHandles)
      pitchToolHandles->setHoveredHandleIndex(-1);
    repaint();
  }

  // Cycle handles take priority over every edit-mode cursor. Once the pointer
  // leaves a handle, the active tool immediately restores its canvas cursor.
  if (const int flag = keyFlagAt(e.position);
      flag > 0 && keyFlags()[static_cast<size_t>(flag)].atOwnPlace)
  {
    setMouseCursor(juce::MouseCursor::LeftRightResizeCursor); // a change of key, to drag
  }
  else if (const auto stripCursor = loopDragHandler_ ? loopDragHandler_->stripCursor() : std::nullopt)
  {
    setMouseCursor(*stripCursor); // the loop strip: Cubase's cursors there
  }
  else if (showZoomCursor)
  {
    setMouseCursor(zoomMouseCursor);
  }
  else if (editMode == EditMode::Select)
  {
    // Note edges drag coverage without stretching; a breath note's level is dragged up and down.
    if (selectHandler_ &&
        (selectHandler_->isResizingNoteEdge() ||
         (selectHandler_->isHoveringNoteEdge() && hoveredPitchToolHandle < 0)))
    {
      setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
    }
    else
    {
      setMouseCursor(hoveredBreath >= 0 ? juce::MouseCursor::UpDownResizeCursor
                                        : juce::MouseCursor::NormalCursor);
    }
  }
  else if (editMode == EditMode::Split)
  {
    if (!isCanvasPoint(e))
      setMouseCursor(juce::MouseCursor::NormalCursor);
    else
    {
      const bool hoveringMergeBoundary =
          splitHandler_ && splitHandler_->isHoveringMergeBoundary();
      const bool hoveringNote =
          splitHandler_ && splitHandler_->getSplitGuideNote() != nullptr;
      setMouseCursor(hoveringMergeBoundary
                         ? mergeMouseCursor
                         : (hoveringNote ? splitMouseCursor
                                         : juce::MouseCursor::NormalCursor));
    }
  }
  else if (editMode == EditMode::PitchShaper)
  {
    // PitchShaperHandler owns its cursor (the eraser with Alt).
    if (!isCanvasPoint(e) || !pitchShaperHandler_)
      setMouseCursor(juce::MouseCursor::NormalCursor);
  }
  else if (editMode == EditMode::Warp)
  {
    // WarpHandler owns its cursor arbitration.
  }
}

void PianoRollComponent::mouseEnter(const juce::MouseEvent &e)
{
  // The pointer may enter from a toolbar child whose pointing-hand cursor was
  // active when the edit mode changed. Re-run canvas cursor arbitration on
  // entry instead of waiting for a later move event.
  mouseMove(e);
}

void PianoRollComponent::modifierKeysChanged(
    const juce::ModifierKeys &modifiers)
{
  const auto mousePosition = getMouseXYRelative();
  const bool mouseOverCanvas =
      mousePosition.x >= pianoKeysWidth && mousePosition.y >= headerHeight &&
      mousePosition.x < pianoKeysWidth + getVisibleContentWidth() &&
      mousePosition.y < headerHeight + getVisibleContentHeight();

  // Alt alone over empty canvas: the zoom magnifier (isModifierZoomDrag).
  const bool zoomModifierDown = modifiers.isAltDown() && !modifiers.isShiftDown() &&
                                !modifiers.isCommandDown() && !modifiers.isCtrlDown() &&
                                mouseOverCanvas &&
                                isEmptyCanvasAt(
                                    mousePosition.x - pianoKeysWidth + static_cast<float>(scrollX),
                                    mousePosition.y - headerHeight + static_cast<float>(scrollY));

  if (zoomModifierDown)
    setMouseCursor(zoomMouseCursor);
  else if (editMode == EditMode::Warp && warpHandler_)
    warpHandler_->modifiersChanged(modifiers);
  else if (editMode == EditMode::PitchShaper && pitchShaperHandler_ && mouseOverCanvas)
    pitchShaperHandler_->modifiersChanged(modifiers);
  else
    updateMouseCursorForEditMode();
}

void PianoRollComponent::mouseExit(const juce::MouseEvent &)
{
  if (editMode == EditMode::PitchShaper && pitchShaperHandler_)
    pitchShaperHandler_->clearHover();

  if (previewButton.isMouseOverOrDragging() ||
      resetButton.isMouseOverOrDragging() ||
      synthButton.isMouseOverOrDragging() ||
      lockButton.isMouseOverOrDragging())
    return;

  setHoveredNote(nullptr);
}

juce::String PianoRollComponent::getTooltip()
{
  if (!pitchToolHandles || pitchToolHandles->isEmpty())
    return {};

  const auto mousePosition = getMouseXYRelative();
  const float adjustedX = mousePosition.x - pianoKeysWidth +
                          static_cast<float>(scrollX);
  const float adjustedY = mousePosition.y - headerHeight +
                          static_cast<float>(scrollY);
  const int handleIndex = pitchToolHandles->hitTest(adjustedX, adjustedY);
  if (handleIndex < 0)
    return {};

  switch (pitchToolHandles->getHandle(handleIndex).type)
  {
    case PitchToolHandles::HandleType::TiltLeft: return TR("handle.tilt_left");
    case PitchToolHandles::HandleType::Vibrato: return TR("handle.vibrato");
    case PitchToolHandles::HandleType::PitchDrift: return TR("handle.pitch_drift");
    case PitchToolHandles::HandleType::FinePitch: return TR("handle.fine_pitch");
    case PitchToolHandles::HandleType::SibilantBalance: return TR("handle.sibilant_balance");
    case PitchToolHandles::HandleType::Amplitude: return TR("handle.amplitude");
    case PitchToolHandles::HandleType::Formant: return TR("handle.formant");
    case PitchToolHandles::HandleType::TiltRight: return TR("handle.tilt_right");
    case PitchToolHandles::HandleType::TiltPivot: return TR("handle.tilt_pivot");
    case PitchToolHandles::HandleType::KeepHead: return TR("handle.keep_head");
    case PitchToolHandles::HandleType::KeepTail: return TR("handle.keep_tail");
    default: return {};
  }
}

void PianoRollComponent::mouseDoubleClick(const juce::MouseEvent &e)
{
  // JUCE dispatches double-clicks after mouseUp clears the scrub state.
  // Keep repeated middle clicks from triggering transport or edit actions.
  if (e.mods.isMiddleButtonDown() || e.mods.isPopupMenu())
    return;

  if (!project)
    return;

  if (e.y >= timelineHeight && e.y < loopStripBottom && e.x >= pianoKeysWidth)
  {
    auto loopRange = project->getLoopRange();
    if (loopRange.endSeconds > loopRange.startSeconds)
    {
      project->setLoopEnabled(false);
      if (onLoopRangeChanged)
        onLoopRangeChanged(project->getLoopRange());
      repaint();
    }
    return;
  }

  // Ignore double-clicks outside main area
  if (e.y < headerHeight || e.x < pianoKeysWidth)
    return;

  float adjustedX = e.x - pianoKeysWidth + static_cast<float>(scrollX);
  float adjustedY = e.y - headerHeight + static_cast<float>(scrollY);

  // An empty-space double click works uniformly across track regions.
  const auto* pointerRegion = findTrackRegionAtPointer(e.position);
  if (pointerRegion && pointerRegion->sourceProject != project) {
    bool overNote = false;
    if (getTrackEditTargets)
      for (const auto& target : getTrackEditTargets())
        for (auto* note : collectPitchMacroNotes(*target.project, true, target.frames))
          for (const auto& bounds : trackNoteBounds(*note, *target.project))
            overNote |= bounds.contains(e.position);
    if (!overNote && onCanvasEmptyDoubleClick)
      onCanvasEmptyDoubleClick(std::max(getTimelineStart(), xToTime(adjustedX)));
    return;
  }

  // Anchors may be placed vertically outside their owning note rectangle, so
  // give Pitch Shaper mode first chance to remove one before the empty-canvas
  // double-click transport behavior runs.
  if (editMode == EditMode::PitchShaper && pitchShaperHandler_ &&
      pitchShaperHandler_->removeAnchorAt(adjustedX, adjustedY))
    return;

  // The sibilant balance and fine pitch handles and breath notes have
  // double-click actions of their own: mute or restore the sibilants (as in
  // Melodyne), centre the note on its semitone, and reset a breath's level.
  if (editMode == EditMode::Select && currentHandler_)
  {
    const int handle =
        pitchToolHandles ? pitchToolHandles->hitTest(adjustedX, adjustedY) : -1;
    const auto handleType = handle >= 0
        ? pitchToolHandles->getHandle(handle).type
        : PitchToolHandles::HandleType::None;
    // (A green square takes the double-click and does nothing with it:
    // neither the note under it nor the transport gets it.)
    const bool sibilantHandle =
        handleType == PitchToolHandles::HandleType::SibilantBalance ||
        handleType == PitchToolHandles::HandleType::FinePitch ||
        PitchToolController::isKeepHandle(handleType);
    if (sibilantHandle || (!findNoteAt(adjustedX, adjustedY) &&
                           findBreathAt(adjustedX, adjustedY) >= 0))
    {
      currentHandler_->mouseDoubleClick(e, adjustedX, adjustedY);
      return;
    }
  }

  // The warp layer's ratio strip edits a segment by double-click.
  if (editMode == EditMode::Warp && warpHandler_ &&
      warpHandler_->handlesDoubleClickAt(adjustedX, adjustedY))
  {
    warpHandler_->mouseDoubleClick(e, adjustedX, adjustedY);
    return;
  }

  // Keep note-specific double-click interactions with their edit handlers.
  // Everywhere else on the canvas, a double-click controls transport at the
  // clicked time rather than changing the current edit selection.
  if (!findNoteAt(adjustedX, adjustedY))
  {
    if (onCanvasEmptyDoubleClick)
      onCanvasEmptyDoubleClick(std::max(getTimelineStart(), xToTime(adjustedX)));
    return;
  }

  // Delegate to current mode handler
  if (currentHandler_)
    currentHandler_->mouseDoubleClick(e, adjustedX, adjustedY);
}

namespace
{
// The frame monitor's record of a wheel or pinch event the roll handles
// (FrameMonitor::inputHandled), made as the handler is left - every way out
// of it: its time, and what it did to the view.
class MonitoredInput
{
public:
  MonitoredInput(const PianoRollComponent &rollHandling, const juce::MouseEvent &e,
                 bool isPinch, bool isInertial, juce::DynamicObject::Ptr eventDetails)
      : roll(rollHandling), monitor(rollHandling.getFrameMonitor()), pinch(isPinch),
        inertial(isInertial), details(std::move(eventDetails))
  {
    if (monitor == nullptr)
      return;
    beganMs = FrameMonitor::nowMs();
    target = roll.getScrollTarget();
    pps = roll.getPixelsPerSecond();
    ppsY = roll.getPixelsPerSemitone();
    details->setProperty("x", juce::roundToInt(e.position.x));
    details->setProperty("y", juce::roundToInt(e.position.y));
    juce::StringArray held;
    if (e.mods.isShiftDown()) held.add("shift");
    if (e.mods.isAltDown()) held.add("alt");
    if (e.mods.isCommandDown()) held.add("cmd");
    if (e.mods.isCtrlDown()) held.add("ctrl");
    details->setProperty("mods", held.joinIntoString("+"));
    // The view before the event (2026-12-03: a replay that did not know it
    // began each part from wherever the part before had left the view, and
    // drifted to where there were no notes). To a ten-thousandth: it is set
    // again from these.
    const auto round4 = [](double value) { return std::round(value * 10000.0) / 10000.0; };
    details->setProperty("pps0", round4(pps));
    details->setProperty("ppsY0", round4(ppsY));
    details->setProperty("scrollX0", round4(target.x));
    details->setProperty("scrollY0", round4(target.y));
    // And how large the view was: a replay in a window of another size is
    // not the same moves over the same notes, and says so.
    details->setProperty("viewW", roll.getVisibleContentWidth());
    details->setProperty("viewH", roll.getVisibleContentHeight());
  }

  ~MonitoredInput()
  {
    if (monitor == nullptr)
      return;
    framestats::Input input;
    input.beganMs = beganMs;
    input.endedMs = FrameMonitor::nowMs();
    input.pinch = pinch;
    input.inertial = inertial;
    input.zoomed = roll.getPixelsPerSecond() != pps || roll.getPixelsPerSemitone() != ppsY;
    // The view follows the scroll bars a message later.
    const auto moved = roll.getScrollTarget() - target;
    const double movedX = moved.x;
    const double movedY = moved.y;
    input.scrolledPoints = input.zoomed ? 0.0 : std::hypot(movedX, movedY);
    const auto round2 = [](double value) { return std::round(value * 100.0) / 100.0; };
    details->setProperty("scrolledX", round2(movedX));
    details->setProperty("scrolledY", round2(movedY));
    details->setProperty("pps", round2(roll.getPixelsPerSecond()));
    details->setProperty("ppsY", round2(roll.getPixelsPerSemitone()));
    details->setProperty("handledMs", round2(input.endedMs - input.beganMs));
    monitor->inputHandled(input, juce::var(details.get()));
  }

private:
  const PianoRollComponent &roll;
  FrameMonitor *monitor;
  bool pinch;
  bool inertial;
  juce::DynamicObject::Ptr details;
  double beganMs = 0.0;
  juce::Point<double> target;
  float pps = 0.0f;
  float ppsY = 0.0f;

  JUCE_DECLARE_NON_COPYABLE(MonitoredInput)
};

juce::DynamicObject::Ptr wheelDetails(const PianoRollComponent &roll,
                                      const juce::MouseWheelDetails &wheel)
{
  if (roll.getFrameMonitor() == nullptr)
    return nullptr;
  juce::DynamicObject::Ptr details = new juce::DynamicObject();
  details->setProperty("kind", "wheel");
  details->setProperty("dx", wheel.deltaX);
  details->setProperty("dy", wheel.deltaY);
  details->setProperty("smooth", wheel.isSmooth);
  details->setProperty("inertial", wheel.isInertial);
  details->setProperty("reversed", wheel.isReversed);
  return details;
}
} // namespace

void PianoRollComponent::mouseWheelMove(const juce::MouseEvent &e,
                                        const juce::MouseWheelDetails &wheel)
{
  stopViewGlide();
  const MonitoredInput monitored(*this, e, false, wheel.isInertial, wheelDetails(*this, wheel));
  float scrollMultiplier = wheel.isSmooth ? 200.0f : 80.0f;
  const int visibleHeight = getVisibleContentHeight();
  const int visibleWidth = getVisibleContentWidth();
  const double totalTime = getTimelineDuration();
  const float minPpsForFill =
      visibleHeight > 0
          ? static_cast<float>(visibleHeight) / (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1)
          : MIN_PIXELS_PER_SEMITONE;
  const float minPps = std::max(MIN_PIXELS_PER_SEMITONE, minPpsForFill);
  const float minPpsX =
      (visibleWidth > 0 && totalTime > 0.0)
          ? std::max(CoordinateMapper::minPixelsPerSecond,
                     static_cast<float>(visibleWidth / totalTime))
          : CoordinateMapper::minPixelsPerSecond;

  bool isOverPianoKeys = e.x < pianoKeysWidth;
  bool isOverTimeline = e.y < headerHeight;

  // A zoom keeps the point under the pointer where it is, counted from the
  // view: a scroll the view has not followed yet is followed first, or the
  // zoom would undo it.
  if (e.mods.isCommandDown() || e.mods.isCtrlDown() || isOverPianoKeys || isOverTimeline)
    followScrollBarsNow();

  // Hover-based zoom (no modifier keys needed)
  if (!e.mods.isCommandDown() && !e.mods.isCtrlDown())
  {
    // Over piano keys: vertical zoom
    if (isOverPianoKeys)
    {
      float mouseY = e.y - headerHeight;

      float zoomFactor = 1.0f + wheel.deltaY * 0.3f;
      if (zoomFactor < 1.0f)
      {
        const float range = minPps * 0.35f;
        const float t = range > 0.0f ? juce::jlimit(0.0f, 1.0f, (pixelsPerSemitone - minPps) / range) : 0.0f;
        zoomFactor = 1.0f + (zoomFactor - 1.0f) * t; // elastic resistance near min
      }
      float newPps = pixelsPerSemitone * zoomFactor;
      newPps = juce::jlimit(minPps, MAX_PIXELS_PER_SEMITONE, newPps);
      setPixelsPerSemitone(newPps, mouseY);
      return;
    }

    // Over timeline: horizontal zoom
    if (isOverTimeline)
    {
      // Calculate time at mouse position before zoom
      float mouseX = e.x - pianoKeysWidth;
      double timeAtMouse = (mouseX + scrollX) / pixelsPerSecond;

      float zoomFactor = 1.0f + wheel.deltaY * 0.3f;
      float newPps = pixelsPerSecond * zoomFactor;
      newPps =
          juce::jlimit(minPpsX, MAX_PIXELS_PER_SECOND, newPps);
      pixelsPerSecond = newPps;
      coordMapper->setPixelsPerSecond(newPps);

      // Adjust scroll position to keep time at mouse position fixed
      double newScrollX = timeAtMouse * pixelsPerSecond - mouseX;
      newScrollX = clampScrollX(newScrollX);
      scrollX = newScrollX;
      coordMapper->setScrollX(newScrollX);

      updateScrollBars();
      repaint();
      if (onZoomChanged)
        onZoomChanged(pixelsPerSecond);
      return;
    }

    // Normal scrolling in grid area
    float deltaX = wheel.deltaX;
    float deltaY = wheel.deltaY;

    if (e.mods.isShiftDown() && std::abs(deltaX) < 0.001f)
    {
      deltaX = deltaY;
      deltaY = 0.0f;
    }

    // From where the scroll is going (the scroll bars), not from where the
    // view is: the view takes a bar's position on a message later, and a
    // Magic Mouse sends up to 119 events a second, 2 to 5 of them at once.
    // Counted from the view, an event that came before the view followed
    // the one before it replaced it: the view scrolled 10 to 32 % short of
    // the finger and stepped back 3 to 14 times a second (the user's log,
    // 2026-12-03).
    const auto target = getScrollTarget();

    if (std::abs(deltaX) > 0.001f)
    {
      double newScrollX = target.x - deltaX * scrollMultiplier;
      newScrollX = clampScrollX(newScrollX);
      horizontalScrollBar.setCurrentRangeStart(newScrollX);
    }

    if (std::abs(deltaY) > 0.001f)
    {
      double newScrollY = target.y - deltaY * scrollMultiplier;
      verticalScrollBar.setCurrentRangeStart(newScrollY);
    }
    return;
  }

  // Key-based zoom in grid area
  if (e.mods.isCommandDown() || e.mods.isCtrlDown())
  {
    float zoomFactor = 1.0f + wheel.deltaY * 0.3f;

    if (e.mods.isShiftDown())
    {
      // Vertical zoom - center on mouse position
      float mouseY = static_cast<float>(e.y - headerHeight);
      float midiAtMouse = yToMidi(mouseY + static_cast<float>(scrollY));

      float newPps = pixelsPerSemitone * zoomFactor;
      if (zoomFactor < 1.0f)
      {
        const float range = minPps * 0.35f;
        const float t = range > 0.0f ? juce::jlimit(0.0f, 1.0f, (pixelsPerSemitone - minPps) / range) : 0.0f;
        newPps = pixelsPerSemitone * (1.0f + (zoomFactor - 1.0f) * t);
      }
      juce::ignoreUnused(midiAtMouse);
      setPixelsPerSemitone(newPps, mouseY);
    }
    else
    {
      // Horizontal zoom - center on mouse position
      float mouseX = static_cast<float>(e.x - pianoKeysWidth);
      double timeAtMouse = xToTime(mouseX + static_cast<float>(scrollX));

      float newPps = pixelsPerSecond * zoomFactor;
      newPps =
          juce::jlimit(minPpsX, MAX_PIXELS_PER_SECOND, newPps);

      // Adjust scroll to keep mouse position stable
      pixelsPerSecond = newPps;
      coordMapper->setPixelsPerSecond(newPps);
      float newMouseX = static_cast<float>(timeAtMouse * newPps);
      scrollX = clampScrollX(static_cast<double>(newMouseX - mouseX));
      coordMapper->setScrollX(scrollX);

      coordMapper->setPixelsPerSecond(newPps);
      updateScrollBars();
      repaint();

      if (onZoomChanged)
        onZoomChanged(pixelsPerSecond);
    }
  }
}

void PianoRollComponent::mouseMagnify(const juce::MouseEvent &e,
                                      float scaleFactor)
{
  stopViewGlide();
  juce::DynamicObject::Ptr details;
  if (frameMonitor != nullptr)
  {
    details = new juce::DynamicObject();
    details->setProperty("kind", "pinch");
    details->setProperty("scale", scaleFactor);
  }
  const MonitoredInput monitored(*this, e, true, false, details);
  followScrollBarsNow(); // as the wheel's zooms
  // Pinch-to-zoom on trackpad - horizontal zoom, center on mouse position
  const int visibleWidth = getVisibleContentWidth();
  const double totalTime = getTimelineLength();
  const float minPpsX =
      (visibleWidth > 0 && totalTime > 0.0)
          ? std::max(CoordinateMapper::minPixelsPerSecond,
                     static_cast<float>(visibleWidth / totalTime))
          : CoordinateMapper::minPixelsPerSecond;
  float mouseX = static_cast<float>(e.x - pianoKeysWidth);
  double timeAtMouse = xToTime(mouseX + static_cast<float>(scrollX));

  float newPps = pixelsPerSecond * scaleFactor;
  newPps = juce::jlimit(minPpsX, MAX_PIXELS_PER_SECOND, newPps);

  // Adjust scroll to keep mouse position stable
  pixelsPerSecond = newPps;
  coordMapper->setPixelsPerSecond(newPps);
  float newMouseX = static_cast<float>(timeAtMouse * newPps);
  scrollX = clampScrollX(static_cast<double>(newMouseX - mouseX));
  coordMapper->setScrollX(scrollX);

  coordMapper->setPixelsPerSecond(newPps);
  updateScrollBars();
  repaint();

  if (onZoomChanged)
    onZoomChanged(pixelsPerSecond);
}

void PianoRollComponent::followScrollBarsNow()
{
  horizontalScrollBar.handleUpdateNowIfNeeded();
  verticalScrollBar.handleUpdateNowIfNeeded();
}

void PianoRollComponent::scrollBarMoved(juce::ScrollBar *scrollBar,
                                        double newRangeStart)
{
  if (scrollBar == &horizontalScrollBar)
  {
    scrollX = clampScrollX(newRangeStart);
    coordMapper->setScrollX(scrollX);

    // Notify scroll changed for synchronization
    if (onScrollChanged)
      onScrollChanged(scrollX);
  }
  else if (scrollBar == &verticalScrollBar)
  {
    scrollY = newRangeStart;
    coordMapper->setScrollY(newRangeStart);
  }
  updatePreviewButtonBounds();
  repaint();
}

void PianoRollComponent::setProject(Project *proj)
{
  if (pitchShaperHandler_)
    pitchShaperHandler_->cancel();
  liveTimelineEndSeconds = 0.0;
  liveRecordingSampleRate = 0.0;
  if (proj != project)
  {
    playheadTime = 0.0;
    if (onPlayheadChanged)
      onPlayheadChanged(playheadTime);
  }
  project = proj;
  // Another project may hold a recording that differs from the last one's
  // by a few samples at the same address (the recording changed outside the
  // App and opened again): its squares are summed afresh.
  VisualWaveformEnvelope::sharedSums().clear();
  hoveredNote = nullptr;
  hoveredBreath = -1;
  breathDragging = false;
  breathDragGrabbed = -1;
  breathDragItems.clear();
  setPreviewPlaybackState(false, 0, 0);
  selectedScaleMode =
      project != nullptr ? project->getScaleMode() : ScaleMode::Chromatic;
  selectedScaleRootNote = project != nullptr ? project->getScaleRootNote() : 0;
  pitchReferenceHz = project != nullptr ? project->getPitchReferenceHz() : 440;
  // The grid, the ruler's mode, the snapping and Snap (J): the user's, the
  // same with or without a project (EditPreferences).
  const auto preferences = EditPreferences::current();
  snapToSemitoneDrag = preferences.snapToSemitones;
  dragSnapMode = preferences.dragSnapMode;
  timelineDisplayMode = preferences.displayMode;
  timelineBeatNumerator = project != nullptr ? project->getTimelineBeatNumerator() : 4;
  timelineBeatDenominator =
      project != nullptr ? project->getTimelineBeatDenominator() : 4;
  timelineTempoBpm = project != nullptr ? project->getTimelineTempoBpm() : 120.0;
  timelineGridDivision = preferences.grid;
  applyBarOneOffset();
  toldAdaptiveStep.reset(); // the panel shows the step again
  timelineSnap = preferences.timelineSnap;
  if (onTimelineSnapChanged)
    onTimelineSnapChanged(timelineSnap); // the toolbar's Snap shows it
  previewScaleRootNote.reset();
  previewScaleMode.reset();

  // Update modular components
  gridRenderer->setProject(proj);
  timelineRenderer->setProject(proj);
  waveformBackgroundRenderer->setProject(proj); // also clears its cache
  noteRenderer->setProject(proj);
  pitchCurveRenderer->setProject(proj); // also clears its cache
  scrollZoomController->setProject(proj);
  pitchEditor->setProject(proj);
  pitchEditor->setSnapToSemitoneDragEnabled(snapToSemitoneDrag);
  pitchEditor->setDragSnapMode(dragSnapMode);
  pitchEditor->setPitchReferenceHz(pitchReferenceHz);
  noteSplitter->setProject(proj);
  pitchToolController->setProject(proj);

  // Note: waveform and base-pitch caches are cleared by their renderers'
  // setProject calls above.

  updatePitchToolHandlesFromSelection();

  updateScrollBars();
  repaint();
}

void PianoRollComponent::beginLiveRecordingWaveform(
    double sampleRate, double timelineOffsetSeconds)
{
  waveformBackgroundRenderer->beginLiveWaveform(sampleRate,
                                                timelineOffsetSeconds);
  liveRecordingSampleRate = sampleRate;
  liveTimelineEndSeconds = std::max(0.0, timelineOffsetSeconds);
  updateScrollBars();
  repaint();
}

void PianoRollComponent::appendLiveRecordingWaveform(
    const juce::AudioBuffer<float> &buffer)
{
  waveformBackgroundRenderer->appendLiveWaveform(buffer);
  if (liveRecordingSampleRate > 0.0)
    liveTimelineEndSeconds +=
        static_cast<double>(buffer.getNumSamples()) / liveRecordingSampleRate;
  updateScrollBars();
  repaint();
}

bool PianoRollComponent::extendTimelineTo(double endSeconds)
{
  const double newEndSeconds = std::max(0.0, endSeconds);
  if (newEndSeconds <= hostTimelineEndSeconds)
    return false;

  hostTimelineEndSeconds = newEndSeconds;
  updateScrollBars();
  repaint();
  return true;
}

void PianoRollComponent::refreshScaleFromProject()
{
  selectedScaleRootNote = project ? project->getScaleRootNote() : 0;
  selectedScaleMode = project ? project->getScaleMode() : ScaleMode::Chromatic;
  previewScaleRootNote.reset();
  previewScaleMode.reset();
  repaint();
}

void PianoRollComponent::setScaleMode(ScaleMode mode)
{
  if (selectedScaleMode == mode && !previewScaleMode.has_value())
    return;

  selectedScaleMode = mode;
  if (project != nullptr)
    project->setScaleMode(mode);
  previewScaleMode.reset();
  repaint();
}

void PianoRollComponent::setScaleRootNote(int noteInOctave)
{
  const int normalized = juce::jlimit(-1, 11, noteInOctave);
  const bool changed = selectedScaleRootNote != normalized;
  if (!changed && !previewScaleRootNote.has_value())
    return;

  selectedScaleRootNote = normalized;
  if (project != nullptr && changed)
    project->setScaleRootNote(normalized);
  previewScaleRootNote.reset();
  repaint();
}

void PianoRollComponent::setScaleRootPreview(std::optional<int> noteInOctave)
{
  std::optional<int> normalizedPreview;
  if (noteInOctave.has_value())
    normalizedPreview = juce::jlimit(-1, 11, *noteInOctave);

  if (previewScaleRootNote == normalizedPreview)
    return;

  previewScaleRootNote = normalizedPreview;
  repaint();
}

void PianoRollComponent::setScaleModePreview(std::optional<ScaleMode> mode)
{
  if (mode.has_value() &&
      (selectedScaleMode == ScaleMode::Chromatic ||
       selectedScaleMode == ScaleMode::None) &&
      !(snapToSemitoneDrag && dragSnapMode == DragSnapMode::Scale))
    mode.reset();

  if (previewScaleMode == mode)
    return;

  previewScaleMode = mode;
  repaint();
}

void PianoRollComponent::setSnapToSemitoneDrag(bool enabled)
{
  if (snapToSemitoneDrag == enabled)
    return;

  snapToSemitoneDrag = enabled;
  EditPreferences::setSnapToSemitones(enabled);
  pitchEditor->setSnapToSemitoneDragEnabled(enabled);
  repaint();
}

void PianoRollComponent::setDragSnapMode(DragSnapMode mode)
{
  if (dragSnapMode == mode)
    return;

  dragSnapMode = mode;
  EditPreferences::setDragSnapMode(mode);
  pitchEditor->setDragSnapMode(mode);
  repaint();
}

void PianoRollComponent::setPitchReferenceHz(int hz)
{
  const int normalized = juce::jlimit(420, 450, hz);
  if (pitchReferenceHz == normalized)
    return;

  pitchReferenceHz = normalized;
  if (project != nullptr)
    project->setPitchReferenceHz(normalized);
  pitchEditor->setPitchReferenceHz(normalized);
  repaint();
}

void PianoRollComponent::setTimelineDisplayMode(TimelineDisplayMode mode)
{
  if (timelineDisplayMode == mode)
    return;

  timelineDisplayMode = mode;
  EditPreferences::setDisplayMode(mode);
  applyBarOneOffset();
  repaint();
}

void PianoRollComponent::setBarOneFromProject(bool on)
{
  barOneFromProject = on;
  applyBarOneOffset();
}

void PianoRollComponent::setTimelineBarOneSeconds(double seconds)
{
  if (project != nullptr)
    project->setTimelineBarOneSeconds(seconds);
  applyBarOneOffset();
  repaint();
}

void PianoRollComponent::applyBarOneOffset()
{
  if (!barOneFromProject)
    return;
  const double barOne = project != nullptr ? project->getTimelineBarOneSeconds() : 0.0;
  setTimelineDisplayOffset(timelineDisplayMode == TimelineDisplayMode::Beats ? -barOne : 0.0);
  repaint();
}

void PianoRollComponent::setTimelineBeatSignature(int numerator, int denominator)
{
  const int normalizedNumerator = juce::jlimit(1, 32, numerator);
  const int normalizedDenominator = normalizeTimelineBeatDenominator(denominator);
  if (timelineBeatNumerator == normalizedNumerator &&
      timelineBeatDenominator == normalizedDenominator)
    return;

  timelineBeatNumerator = normalizedNumerator;
  timelineBeatDenominator = normalizedDenominator;
  if (project != nullptr)
    project->setTimelineBeatSignature(normalizedNumerator, normalizedDenominator);
  repaint();
}

void PianoRollComponent::setTimelineTempoBpm(double bpm)
{
  const double normalized = juce::jlimit(20.0, 300.0, bpm);
  if (std::abs(timelineTempoBpm - normalized) < 1.0e-6)
    return;

  timelineTempoBpm = normalized;
  if (project != nullptr)
    project->setTimelineTempoBpm(normalized);
  repaint();
}

void PianoRollComponent::setTimelineGridDivision(TimelineGridDivision division)
{
  if (timelineGridDivision == division)
    return;

  timelineGridDivision = division;
  toldAdaptiveStep.reset();
  EditPreferences::setGrid(division);
  repaint();
}

void PianoRollComponent::setTimelineSnap(bool enabled)
{
  if (timelineSnap == enabled)
    return;

  timelineSnap = enabled;
  EditPreferences::setTimelineSnap(enabled);
  if (onTimelineSnapChanged)
    onTimelineSnapChanged(enabled);
}

void PianoRollComponent::refreshEditPreferences()
{
  // Changed elsewhere - another lead's view, another plug-in instance, the
  // panel - or the same values again: shown as they are now.
  const auto preferences = EditPreferences::current();
  snapToSemitoneDrag = preferences.snapToSemitones;
  dragSnapMode = preferences.dragSnapMode;
  timelineDisplayMode = preferences.displayMode;
  if (timelineGridDivision != preferences.grid)
    toldAdaptiveStep.reset();
  timelineGridDivision = preferences.grid;
  pitchEditor->setSnapToSemitoneDragEnabled(snapToSemitoneDrag);
  pitchEditor->setDragSnapMode(dragSnapMode);
  if (timelineSnap != preferences.timelineSnap)
  {
    timelineSnap = preferences.timelineSnap;
    if (onTimelineSnapChanged)
      onTimelineSnapChanged(timelineSnap);
  }
  repaint();
}

void PianoRollComponent::setLoopEditEnabled(bool enabled)
{
  if (viewState.loopEditEnabled == enabled)
    return;
  viewState.loopEditEnabled = enabled;
  if (!enabled && loopDragHandler_)
    loopDragHandler_->cancel();
  repaint();
}

void PianoRollComponent::setCycleEditEnabled(bool enabled)
{
  if (cycleEditEnabled == enabled)
    return;

  cycleEditEnabled = enabled;
  if (!enabled && loopDragHandler_)
    loopDragHandler_->cancel();
  setMouseCursor(juce::MouseCursor::NormalCursor);
  repaint();
}

void PianoRollComponent::setUndoManager(PitchUndoManager *manager)
{
  undoManager = manager;
  pitchEditor->setUndoManager(manager);
  noteSplitter->setUndoManager(manager);
}

bool PianoRollComponent::nudgeSelectedNotesBySemitones(int semitoneDelta)
{
  if (project == nullptr || semitoneDelta == 0)
    return false;

  auto selectedNotes = project->getSelectedNotes();
  if (selectedNotes.empty())
    return false;

  constexpr float minMidi = static_cast<float>(MIN_MIDI_NOTE);
  constexpr float maxMidi = static_cast<float>(MAX_MIDI_NOTE);

  std::vector<Note *> notesToMove;
  std::vector<float> oldMidis;
  std::vector<float> newMidis;
  notesToMove.reserve(selectedNotes.size());
  oldMidis.reserve(selectedNotes.size());
  newMidis.reserve(selectedNotes.size());

  int dirtyStartFrame = std::numeric_limits<int>::max();
  int dirtyEndFrame = std::numeric_limits<int>::min();

  for (auto *note : selectedNotes)
  {
    if (!note || note->isRest())
      continue;

    const float oldMidi = note->getMidiNote();
    const float offset = note->getPitchOffset();
    const float oldAdjustedMidi = oldMidi + offset;
    const float movedAdjustedMidi =
        juce::jlimit(minMidi, maxMidi,
                     oldAdjustedMidi + static_cast<float>(semitoneDelta));
    const float movedMidi = movedAdjustedMidi - offset;

    if (std::abs(movedMidi - oldMidi) <= 1.0e-6f)
      continue;

    notesToMove.push_back(note);
    oldMidis.push_back(oldMidi);
    newMidis.push_back(movedMidi);
    dirtyStartFrame = std::min(dirtyStartFrame, note->getStartFrame());
    dirtyEndFrame = std::max(dirtyEndFrame, note->getEndFrame());
  }

  if (notesToMove.empty())
    return false;

  auto rebuildAndNotify =
      [this, dirtyStartFrame, dirtyEndFrame](const std::vector<Note *> &)
  {
    if (project == nullptr)
      return;

    PitchCurveProcessor::rebuildBaseFromNotes(*project);
    invalidateBasePitchCache();

    project->markNoteEditDirtyRange(dirtyStartFrame, dirtyEndFrame);

    if (onPitchEdited)
      onPitchEdited();
    if (onPitchEditFinished)
      onPitchEditFinished();

    repaint();
  };

  if (undoManager)
  {
    auto *projectPtr = project;
    auto action = std::make_unique<MultiNoteMidiNudgeAction>(
        notesToMove, oldMidis, newMidis,
        [projectPtr, dirtyStartFrame,
         dirtyEndFrame](const std::vector<Note *> &notes)
        {
          if (!projectPtr)
            return;
          PitchCurveProcessor::rebuildBaseFromNotes(*projectPtr);
          for (auto *note : notes)
            if (note)
              note->markSynthDirty();
          projectPtr->markNoteEditDirtyRange(dirtyStartFrame, dirtyEndFrame);
        });
    undoManager->addAction(std::move(action));
  }

  for (size_t i = 0; i < notesToMove.size(); ++i)
  {
    notesToMove[i]->setMidiNote(newMidis[i]);
    notesToMove[i]->markDirty();
    notesToMove[i]->markSynthDirty();
  }

  rebuildAndNotify(notesToMove);
  return true;
}

bool PianoRollComponent::keyPressed(const juce::KeyPress &key)
{
  const auto mods = key.getModifiers();
  if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown())
    return false;

  const int keyCode = key.getKeyCode();
  // Esc ends the drawn curve; what it drew stays.
  if (keyCode == juce::KeyPress::escapeKey && editMode == EditMode::PitchShaper &&
      pitchShaperHandler_ && pitchShaperHandler_->hasAnchors())
  {
    pitchShaperHandler_->finish();
    return true;
  }
  if (keyCode == juce::KeyPress::upKey || keyCode == juce::KeyPress::downKey)
  {
    const int direction = keyCode == juce::KeyPress::upKey ? 1 : -1;
    const int step = mods.isShiftDown() ? 12 : 1;
    return nudgeSelectedNotesBySemitones(direction * step);
  }
  if (keyCode == juce::KeyPress::deleteKey ||
      keyCode == juce::KeyPress::backspaceKey)
  {
    return deleteSelectedNotes();
  }
  // L locks the selection, or unlocks it when all of it is locked.
  if ((keyCode == 'l' || keyCode == 'L') && !mods.isShiftDown())
    return toggleLockOnSelection();
  // P: the locators to the selection - the accompaniment's clip, else the
  // selected notes (Cubase's).
  if ((keyCode == 'p' || keyCode == 'P') && !mods.isShiftDown())
    return locatorsToSelection();

  return false;
}

bool PianoRollComponent::deleteSelectedNotes()
{
  if (!project)
    return false;

  std::vector<Note *> targets;
  for (Note *n : project->getSelectedNotes())
  {
    if (n && !n->isRest())
      targets.push_back(n);
  }
  if (targets.empty() && hoveredNote != nullptr && !hoveredNote->isRest())
    targets.push_back(hoveredNote);

  if (targets.empty())
    return false;

  std::vector<Note> deletedNotes;
  deletedNotes.reserve(targets.size());
  for (Note *n : targets)
  {
    const bool alreadyAdded = std::any_of(
        deletedNotes.begin(), deletedNotes.end(),
        [n](const Note &existing)
        {
          return (n->getUid() != 0 && existing.getUid() == n->getUid()) ||
                 existing.getStartFrame() == n->getStartFrame();
        });
    if (!alreadyAdded)
      deletedNotes.push_back(*n);
  }

  std::sort(deletedNotes.begin(), deletedNotes.end(),
            [](const Note &a, const Note &b)
            { return a.getStartFrame() < b.getStartFrame(); });

  int minStart = std::numeric_limits<int>::max();
  int maxEnd = std::numeric_limits<int>::min();
  bool needsResynthesis = std::abs(project->getFormantShift()) > 0.001f;
  const auto curvesBefore = project->getDrawnCurves();
  auto curvesAfter = curvesBefore;

  for (const auto &note : deletedNotes)
  {
    minStart = std::min(minStart, note.getStartFrame());
    maxEnd = std::max(maxEnd, note.getEndFrame());
    if (!note.isNeutralForOriginalWaveform() || note.hasRenderedEdit())
      needsResynthesis = true;
    curvesAfter = drawncurve::without(curvesAfter, note.getStartFrame(),
                                      note.getEndFrame());
  }

  setHoveredNote(nullptr);
  if (selectHandler_)
    selectHandler_->clearEdgeHover();

  // Neighbours keep their analysed pitch, worked out without any drag.
  noteSplitter->setProject(project);
  auto neighbourEdits = noteSplitter->removeNotes(deletedNotes, curvesAfter);

  if (needsResynthesis)
  {
    project->getAudioData().warpLayoutPending = true;
    project->markNoteEditDirtyRange(minStart, maxEnd);
  }

  if (undoManager)
  {
    undoManager->addAction(std::make_unique<NoteDeleteAction>(
        project, std::move(deletedNotes), std::move(neighbourEdits),
        std::move(curvesBefore), std::move(curvesAfter),
        needsResynthesis, minStart, maxEnd));
  }

  project->setModified(true);
  invalidateBasePitchCache();
  updatePitchToolHandlesFromSelection();
  updatePreviewButtonBounds();

  if (onPitchEdited)
    onPitchEdited();
  if (needsResynthesis && onPitchEditFinished)
    onPitchEditFinished();
  repaint();
  return true;
}

bool PianoRollComponent::keyPressed(const juce::KeyPress &key,
                                    juce::Component *)
{
  return keyPressed(key);
}

void PianoRollComponent::focusLost(FocusChangeType cause)
{
  juce::ignoreUnused(cause);
  // Don't automatically re-grab focus - let the host manage focus normally
  // Focus will be re-acquired when user clicks on the piano roll
}

void PianoRollComponent::focusGained(FocusChangeType cause)
{
  juce::ignoreUnused(cause);
  // Focus gained - nothing special needed
}

void PianoRollComponent::setTimelineDisplayOffset(double seconds)
{
  if (!coordMapper ||
      juce::approximatelyEqual(coordMapper->getTimelineDisplayOffset(), seconds))
    return;

  const double previous = coordMapper->getTimelineDisplayOffset();
  coordMapper->setTimelineDisplayOffset(seconds);

  if (trackViewMode)
  {
    // The canvas is in the active modification's time, so a new offset (a
    // different region became active, or it moved) shifts where the host
    // timeline sits on it. Move the scroll with it so the track itself stays
    // still on screen.
    scrollX -= (seconds - previous) * pixelsPerSecond;
    coordMapper->setViewStartSeconds(getTimelineStart());
    coordMapper->setScrollX(scrollX);
    updateScrollBars();
  }

  // Region previews and the Track-mode clip are placed through the offset.
  waveformBackgroundRenderer->setProjectDrawRange(getTrackModeActiveSpan());
  invalidateWaveformCache();
  updatePreviewButtonBounds();
  repaint();
}

double PianoRollComponent::getHostScrollSeconds() const
{
  return projectToTimeline(scrollX / std::max(1.0e-6, (double)pixelsPerSecond));
}

double PianoRollComponent::projectToTimeline(double projectSeconds) const
{
  return coordMapper ? coordMapper->projectToTimeline(projectSeconds)
                     : projectSeconds;
}

double PianoRollComponent::timelineToProject(double timelineSeconds) const
{
  return coordMapper ? coordMapper->timelineToProject(timelineSeconds)
                     : timelineSeconds;
}

void PianoRollComponent::setCursorTime(double time)
{
  if (std::abs(cursorTime - time) < 0.0001)
    return; // Skip if no change

  // Calculate dirty rectangle for cursor position
  // Include full height so the old and new cursor lines are fully repainted.
  auto getCursorRect = [this](double t) -> juce::Rectangle<int>
  {
    float x =
        static_cast<float>(t * pixelsPerSecond - scrollX) + pianoKeysWidth;
    constexpr int cursorHalfWidth = 2;
    int rectX = static_cast<int>(x) - cursorHalfWidth;
    int rectWidth = cursorHalfWidth * 2 + 1;
    return juce::Rectangle<int>(rectX, 0, rectWidth, getHeight());
  };

  const auto oldCursorRect = getCursorRect(cursorTime);
  cursorTime = time;
  const auto cursorDirtyArea =
      oldCursorRect.getUnion(getCursorRect(cursorTime))
          .getIntersection(getLocalBounds());

  // Erase the old playhead and draw the new one in a single paint operation.
  // Separate invalidations can be presented independently when the positions
  // no longer overlap at high horizontal zoom, producing a visible blink.
  if (!cursorDirtyArea.isEmpty())
    repaint(cursorDirtyArea);

  if (onCursorMoved)
    onCursorMoved();
}

void PianoRollComponent::previewPlayheadDrag(double time)
{
  playheadDragTime = time;
  // Standalone draws a playhead marker: move it (and the time readout)
  // without setting anything yet. Plugin mode has none; the cursor shows
  // where it will land.
  if (playheadMarkerVisible)
  {
    playheadTime = time;
    if (onPlayheadChanged)
      onPlayheadChanged(playheadTime);
    repaint();
  }
  else
  {
    setCursorTime(time);
  }
}

void PianoRollComponent::setPlayheadTime(double time)
{
  playheadTime = time;
  playheadMarkerVisible = true;
  if (onPlayheadChanged)
    onPlayheadChanged(playheadTime);
  repaint();
}

void PianoRollComponent::drawPlayheadMarker(juce::Graphics &g)
{
  if (!playheadMarkerVisible)
    return;
  const float x = static_cast<float>(pianoKeysWidth) + timeToX(playheadTime) -
                  static_cast<float>(scrollX);
  const float right =
      static_cast<float>(getWidth() - APP_SCROLLBAR_THICKNESS);
  if (x < pianoKeysWidth - 6.0f || x > right + 6.0f)
    return;
  const juce::Colour colour = theme::palette().accent;
  juce::Graphics::ScopedSaveState state(g);
  g.reduceClipRegion(pianoKeysWidth, 0, getWidth() - pianoKeysWidth,
                     getHeight());
  // A thin faded line down the canvas while the playhead is dragged (Shift +
  // Alt), and while playing, where playback will return to.
  if (playheadDragActive || playbackActive)
  {
    g.setColour(colour.withAlpha(0.45f));
    g.fillRect(x - 0.5f, static_cast<float>(headerHeight), 1.0f,
               static_cast<float>(getHeight() - headerHeight));
  }
  juce::Path flag;
  flag.addTriangle(x - 6.0f, 1.0f, x + 6.0f, 1.0f, x,
                   static_cast<float>(timelineHeight) - 3.0f);
  g.setColour(colour);
  g.fillPath(flag);
}

void PianoRollComponent::setPlaybackActive(bool active)
{
  if (playbackActive == active)
    return;

  playbackActive = active;
  updatePreviewAvailability();
  repaint();
}

bool PianoRollComponent::canRestore(Note &note) const
{
  for (const auto *target : getResetTargetNotes(note))
    if (target != nullptr &&
        (editsOf(*target).any() ||
         (noteSplitter && (noteSplitter->canRestoreSeparation(*target) ||
                           noteSplitter->canRestoreEdges(*target)))))
      return true;
  return false;
}

void PianoRollComponent::updateResetAvailability()
{
  const bool can = hoveredNote != nullptr && canRestore(*hoveredNote);
  resetButton.setAlpha(can ? 1.0f : 0.35f);
  resetButton.setTooltip(TR(can ? "tooltip.restore_original" : "tooltip.nothing_to_restore"));
}

void PianoRollComponent::updatePreviewAvailability()
{
  previewButton.setAlpha(canAuditionNow() ? 1.0f : 0.35f);
  previewButton.setTooltip(TR(canAuditionNow() ? "tooltip.context_audition"
                                               : "tooltip.audition_while_playing"));
}

void PianoRollComponent::setPixelsPerSecond(float pps, bool centerOnCursor)
{
  float oldPps = pixelsPerSecond;
  const int visibleWidth = getVisibleContentWidth();
  const double totalTime = getTimelineLength();
  const float minPpsX =
      (visibleWidth > 0 && totalTime > 0.0)
          ? std::max(CoordinateMapper::minPixelsPerSecond,
                     static_cast<float>(visibleWidth / totalTime))
          : CoordinateMapper::minPixelsPerSecond;
  float newPps =
      juce::jlimit(minPpsX, MAX_PIXELS_PER_SECOND, pps);

  if (std::abs(oldPps - newPps) < 0.01f)
    return; // No significant change

  if (centerOnCursor)
  {
    // Calculate cursor position relative to view
    float cursorX = static_cast<float>(cursorTime * oldPps);
    float cursorRelativeX = cursorX - static_cast<float>(scrollX);

    // Calculate new scroll position to keep cursor at same relative position
    float newCursorX = static_cast<float>(cursorTime * newPps);
    pixelsPerSecond = newPps;
    coordMapper->setPixelsPerSecond(newPps);
    scrollX = clampScrollX(static_cast<double>(newCursorX - cursorRelativeX));
    coordMapper->setScrollX(scrollX);
  }

  pixelsPerSecond = newPps;
  coordMapper->setPixelsPerSecond(newPps);
  updateScrollBars();
  updatePreviewButtonBounds();
  repaint();

  // Don't call onZoomChanged here to avoid infinite recursion
  // The caller is responsible for synchronizing other components
}

void PianoRollComponent::zoomHorizontallyBy(float factor)
{
  stopViewGlide();
  const int visibleWidth = getVisibleContentWidth();
  if (visibleWidth <= 0 || !(factor > 0.0f))
    return;
  const double viewStart = scrollX / pixelsPerSecond;
  const double viewEnd = (scrollX + visibleWidth) / pixelsPerSecond;
  const bool cursorOnScreen = cursorTime >= viewStart && cursorTime <= viewEnd;
  const double anchorTime =
      cursorOnScreen ? cursorTime : (viewStart + viewEnd) * 0.5;
  const double anchorOffset = anchorTime * pixelsPerSecond - scrollX;

  const double totalTime = getTimelineLength();
  const float minPps = totalTime > 0.0
                           ? std::max(CoordinateMapper::minPixelsPerSecond,
                                      static_cast<float>(visibleWidth / totalTime))
                           : CoordinateMapper::minPixelsPerSecond;
  const float newPps =
      juce::jlimit(minPps, MAX_PIXELS_PER_SECOND, pixelsPerSecond * factor);
  if (std::abs(newPps - pixelsPerSecond) < 0.01f)
    return;

  pixelsPerSecond = newPps;
  coordMapper->setPixelsPerSecond(newPps);
  scrollX = clampScrollX(anchorTime * newPps - anchorOffset);
  coordMapper->setScrollX(scrollX);
  updateScrollBars();
  updatePreviewButtonBounds();
  repaint();
  if (onZoomChanged)
    onZoomChanged(pixelsPerSecond);
}

void PianoRollComponent::zoomVerticallyBy(float factor)
{
  stopViewGlide();
  if (!(factor > 0.0f))
    return;
  setPixelsPerSemitone(pixelsPerSemitone * factor,
                       static_cast<float>(getVisibleContentHeight()) * 0.5f);
  updateScrollBars();
  repaint();
}

bool PianoRollComponent::zoomToNotes()
{
  if (!project)
    return false;
  std::vector<const Note *> notes;
  for (const auto &note : project->getNotes())
    if (!note.isRest() && note.isSelected())
      notes.push_back(&note);
  if (notes.empty())
  {
    // Nothing selected: zoom in one step around the playhead (the playback
    // position in plugin mode, where the host owns the transport), and put
    // it in the middle of the view.
    const double centre = playheadMarkerVisible ? playheadTime : cursorTime;
    zoomHorizontallyBy(1.5f);
    scrollX = clampScrollX(centre * pixelsPerSecond -
                           getVisibleContentWidth() * 0.5);
    coordMapper->setScrollX(scrollX);
    updateScrollBars();
    updatePreviewButtonBounds();
    repaint();
    return true;
  }

  int firstFrame = std::numeric_limits<int>::max();
  int lastFrame = std::numeric_limits<int>::lowest();
  float lowMidi = std::numeric_limits<float>::max();
  float highMidi = std::numeric_limits<float>::lowest();
  for (const auto *note : notes)
  {
    firstFrame = std::min(firstFrame, note->getStartFrame());
    lastFrame = std::max(lastFrame, note->getEndFrame());
    lowMidi = std::min(lowMidi, note->getAdjustedMidiNote());
    highMidi = std::max(highMidi, note->getAdjustedMidiNote());
  }

  // Horizontal: the notes plus 5% on each side.
  const int visibleWidth = getVisibleContentWidth();
  if (visibleWidth > 0)
  {
    const double start = framesToSeconds(firstFrame);
    const double end = framesToSeconds(lastFrame);
    const double span = std::max(0.2, end - start);
    const double margin = span * 0.05;
    const double totalTime = getTimelineLength();
    const float minPps = totalTime > 0.0
                             ? std::max(CoordinateMapper::minPixelsPerSecond,
                                        static_cast<float>(visibleWidth / totalTime))
                             : CoordinateMapper::minPixelsPerSecond;
    pixelsPerSecond = juce::jlimit(
        minPps, MAX_PIXELS_PER_SECOND,
        static_cast<float>(visibleWidth / (span + margin * 2.0)));
    coordMapper->setPixelsPerSecond(pixelsPerSecond);
    // Centre the notes in the view (the limits may leave room to spare).
    const double centre = (start + start + span) * 0.5;
    scrollX = clampScrollX(centre * pixelsPerSecond - visibleWidth * 0.5);
    coordMapper->setScrollX(scrollX);
  }

  // Vertical: the notes' rows plus two semitones above and below.
  const int visibleHeight = getVisibleContentHeight();
  if (visibleHeight > 0)
  {
    const float rows = (highMidi - lowMidi) + 1.0f + 4.0f;
    setPixelsPerSemitone(static_cast<float>(visibleHeight) / rows);
    const double centreY =
        midiToY((lowMidi + highMidi) * 0.5f) + pixelsPerSemitone * 0.5;
    setScrollY(centreY - visibleHeight * 0.5);
  }

  updateScrollBars();
  updatePreviewButtonBounds();
  repaint();
  if (onZoomChanged)
    onZoomChanged(pixelsPerSecond);
  return true;
}

void PianoRollComponent::zoomToFullLength()
{
  // The smallest horizontal zoom is exactly the whole timeline in the view.
  zoomHorizontallyBy(0.0001f);
  scrollX = clampScrollX(getTimelineStart() * pixelsPerSecond);
  coordMapper->setScrollX(scrollX);
  updateScrollBars();
  repaint();
}

void PianoRollComponent::setBlobHeightScale(float scale)
{
  const float old = coordMapper->getBlobHeightScale();
  coordMapper->setBlobHeightScale(scale);
  if (std::abs(old - coordMapper->getBlobHeightScale()) > 0.0001f)
    repaint();
}

float PianoRollComponent::getBlobHeightScale() const
{
  return coordMapper->getBlobHeightScale();
}

void PianoRollComponent::setPixelsPerSemitone(float pps, float anchorContentY)
{
  const float oldPps = pixelsPerSemitone;
  const int visibleHeight = getVisibleContentHeight();
  const float minPpsForFill =
      visibleHeight > 0
          ? static_cast<float>(visibleHeight) / (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1)
          : MIN_PIXELS_PER_SEMITONE;
  const float minPps = std::max(MIN_PIXELS_PER_SEMITONE, minPpsForFill);

  const float newPps = juce::jlimit(minPps, MAX_PIXELS_PER_SEMITONE, pps);
  if (std::abs(oldPps - newPps) < 0.01f)
    return;

  float effectiveAnchorY = anchorContentY;
  if (effectiveAnchorY < 0.0f)
    effectiveAnchorY = static_cast<float>(visibleHeight) * 0.5f;
  effectiveAnchorY = juce::jlimit(0.0f, static_cast<float>(visibleHeight),
                                  effectiveAnchorY);

  const float midiAtAnchor =
      MAX_MIDI_NOTE -
      (effectiveAnchorY + static_cast<float>(scrollY)) / oldPps;

  pixelsPerSemitone = newPps;
  coordMapper->setPixelsPerSemitone(pixelsPerSemitone);

  const double totalHeight =
      (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
  const double maxScrollY =
      std::max(0.0, totalHeight - static_cast<double>(visibleHeight));
  const double anchoredScrollY =
      (MAX_MIDI_NOTE - midiAtAnchor) * pixelsPerSemitone - effectiveAnchorY;
  scrollY = juce::jlimit(0.0, maxScrollY, anchoredScrollY);
  coordMapper->setScrollY(scrollY);

  updateScrollBars();
  updatePreviewButtonBounds();
  repaint();
}

void PianoRollComponent::setScrollX(double x)
{
  const double clampedX = clampScrollX(x);

  if (std::abs(scrollX - clampedX) < 0.01)
    return; // No significant change

  scrollX = clampedX;
  coordMapper->setScrollX(clampedX);
  horizontalScrollBar.setCurrentRangeStart(clampedX);

  // Don't call onScrollChanged here to avoid infinite recursion
  // The caller is responsible for synchronizing other components

  repaint();
  updatePreviewButtonBounds();
}

void PianoRollComponent::setScrollY(double y)
{
  const double totalHeight =
      (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
  const double maxScrollY = std::max(
      0.0, totalHeight - static_cast<double>(getVisibleContentHeight()));
  const double clampedY = juce::jlimit(0.0, maxScrollY, y);

  if (std::abs(scrollY - clampedY) < 0.01)
    return;

  scrollY = clampedY;
  coordMapper->setScrollY(clampedY);
  verticalScrollBar.setCurrentRangeStart(clampedY);
  updatePreviewButtonBounds();
  repaint();
}

void PianoRollComponent::centerOnPitchRange(float minMidi, float maxMidi)
{
  // Calculate center MIDI note
  float centerMidi = (minMidi + maxMidi) / 2.0f;

  // Calculate Y position for center
  float centerY = midiToY(centerMidi);

  // Get visible height
  int visibleHeight = getHeight() - 8; // scrollbar height

  // Calculate scroll position to center the pitch range
  double newScrollY = centerY - visibleHeight / 2.0;

  // Clamp to valid range
  double totalHeight = (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
  newScrollY =
      juce::jlimit(0.0, std::max(0.0, totalHeight - visibleHeight), newScrollY);

  scrollY = newScrollY;
  coordMapper->setScrollY(newScrollY);
  verticalScrollBar.setCurrentRangeStart(newScrollY);
  updatePreviewButtonBounds();
  repaint();
}

bool PianoRollComponent::centerOnCurrentPitchRange()
{
  if (project == nullptr)
    return false;

  float minMidi = std::numeric_limits<float>::max();
  float maxMidi = std::numeric_limits<float>::lowest();
  bool hasNotePitch = false;

  for (const auto &note : project->getNotes())
  {
    if (note.isRest())
      continue;

    const float midi = note.getAdjustedMidiNote();
    minMidi = std::min(minMidi, midi);
    maxMidi = std::max(maxMidi, midi);
    hasNotePitch = true;

    for (const float delta : note.getActiveDeltaPitch())
    {
      minMidi = std::min(minMidi, midi + delta);
      maxMidi = std::max(maxMidi, midi + delta);
    }
  }

  if (!hasNotePitch)
    return false;

  minMidi -= 1.0f;
  maxMidi += 1.0f;
  if (maxMidi - minMidi < 2.0f)
  {
    const float centerMidi = (minMidi + maxMidi) * 0.5f;
    minMidi = centerMidi - 1.0f;
    maxMidi = centerMidi + 1.0f;
  }

  centerOnPitchRange(minMidi, maxMidi);
  return true;
}

void PianoRollComponent::fitPitchRangeToView(float minMidi, float maxMidi)
{
  if (!std::isfinite(minMidi) || !std::isfinite(maxMidi))
    return;

  if (minMidi > maxMidi)
    std::swap(minMidi, maxMidi);

  minMidi = juce::jlimit(static_cast<float>(MIN_MIDI_NOTE),
                         static_cast<float>(MAX_MIDI_NOTE), minMidi);
  maxMidi = juce::jlimit(static_cast<float>(MIN_MIDI_NOTE),
                         static_cast<float>(MAX_MIDI_NOTE), maxMidi);

  const int visibleHeight = getVisibleContentHeight();
  if (visibleHeight <= 0)
    return;

  const float rangeSemitones = std::max(1.0f, maxMidi - minMidi + 1.0f);
  const float minPpsForFill =
      static_cast<float>(visibleHeight) / (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1);
  const float minPps = std::max(MIN_PIXELS_PER_SEMITONE, minPpsForFill);
  pixelsPerSemitone = juce::jlimit(
      minPps, MAX_PIXELS_PER_SEMITONE,
      static_cast<float>(visibleHeight) / rangeSemitones);
  coordMapper->setPixelsPerSemitone(pixelsPerSemitone);

  const double totalHeight =
      (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;
  const double maxScrollY =
      std::max(0.0, totalHeight - static_cast<double>(visibleHeight));
  const double lowestNoteBottomY =
      (static_cast<double>(MAX_MIDI_NOTE) - static_cast<double>(minMidi) +
       1.0) *
      static_cast<double>(pixelsPerSemitone);

  scrollY = juce::jlimit(
      0.0, maxScrollY,
      lowestNoteBottomY - static_cast<double>(visibleHeight));
  coordMapper->setScrollY(scrollY);

  updateScrollBars();
  updatePreviewButtonBounds();
  repaint();
}

void PianoRollComponent::setEditMode(EditMode mode)
{
  const EditMode previousMode = editMode;
  if (previousMode == EditMode::PitchShaper && mode != EditMode::PitchShaper &&
      pitchShaperHandler_)
  {
    pitchShaperHandler_->cancel();
  }
  if (previousMode == EditMode::Warp && mode != EditMode::Warp && warpHandler_)
    warpHandler_->cancel();
  editMode = mode;

  if (mode == EditMode::PitchShaper)
    setHoveredNote(nullptr);

  // Clear split guide when leaving split mode
  if (mode != EditMode::Split && splitHandler_)
  {
    splitHandler_->clearGuide();
  }

  updateMouseCursorForEditMode();

  // Update currentHandler_ based on the new mode
  switch (mode)
  {
  case EditMode::Select:
    currentHandler_ = selectHandler_.get();
    break;
  case EditMode::Split:
    currentHandler_ = splitHandler_.get();
    break;
  case EditMode::PitchShaper:
    currentHandler_ = pitchShaperHandler_.get();
    break;
  case EditMode::Warp:
    currentHandler_ = warpHandler_.get();
    break;
  }

  if (mode != EditMode::Select)
  {
    hoveredPitchToolHandle = -1;
    if (pitchToolHandles)
      pitchToolHandles->setHoveredHandleIndex(-1);
  }
  updatePitchToolHandlesFromSelection();

  repaint();
}

void PianoRollComponent::updateMouseCursorForEditMode()
{
  if (editMode == EditMode::Split)
  {
    setMouseCursor(juce::MouseCursor::NormalCursor);
  }
  else if (editMode == EditMode::PitchShaper)
  {
    const auto pointer = getMouseXYRelative();
    const bool overCanvas = pointer.x >= pianoKeysWidth &&
                            pointer.y >= headerHeight &&
                            pointer.x < pianoKeysWidth + getVisibleContentWidth() &&
                            pointer.y < headerHeight + getVisibleContentHeight();
    const float worldX = pointer.x - pianoKeysWidth +
                         static_cast<float>(scrollX);
    if (overCanvas && pitchShaperHandler_ &&
        (pitchShaperHandler_->isHoveringAnchor() ||
         pitchShaperHandler_->isPitchRegionAtWorldX(worldX)))
      pitchShaperHandler_->modifiersChanged(juce::ModifierKeys::currentModifiers);
    else
      setMouseCursor(juce::MouseCursor::NormalCursor);
  }
  else
  {
    const bool hoveringResizeEdge =
        editMode == EditMode::Select && selectHandler_ &&
        (selectHandler_->isResizingNoteEdge() ||
         (selectHandler_->isHoveringNoteEdge() && hoveredPitchToolHandle < 0));
    setMouseCursor(hoveringResizeEdge
                       ? juce::MouseCursor::LeftRightResizeCursor
                       : juce::MouseCursor::NormalCursor);
  }
}

std::vector<Note *> PianoRollComponent::getSelectedNotes() const
{
  if (!project)
    return {};

  std::vector<Note *> selected;
  for (auto &note : project->getNotes())
  {
    if (note.isSelected())
      selected.push_back(&note);
  }
  return selected;
}

void PianoRollComponent::updatePitchToolHandlesFromSelection()
{
  if (!pitchToolHandles || !coordMapper)
    return;

  const bool isChangingPitch =
      (selectHandler_ && (selectHandler_->isSingleNoteDragging() ||
                          selectHandler_->isResizingNoteEdge() ||
                          selectHandler_->getIsDeltaScaleDragging() ||
                          selectHandler_->getIsDeltaOffsetDragging())) ||
      (pitchEditor && (pitchEditor->isDraggingNote() ||
                       pitchEditor->isDraggingMultiNotes()));

  // Dragging one of the handles (tilt, pivot, drift...): keep that note's
  // handles on screen, the dragged one lit, as Cubase does - the pivot line
  // and the other handles stay to judge by.
  if (project && editMode == EditMode::Select && pitchToolController &&
      pitchToolController->isDragging())
  {
    if (auto *note = pitchToolController->getActiveHandleNote())
    {
      pitchToolHandles->updateHandles({note}, *coordMapper,
                                      getNoteHoverShadowBounds(*note),
                                      keepMarksFor(*note));
      hoveredPitchToolHandle = -1;
      const auto &handles = pitchToolHandles->getHandles();
      for (int h = 0; h < static_cast<int>(handles.size()); ++h)
        if (handles[static_cast<size_t>(h)].type ==
            pitchToolController->getActiveHandleType())
          hoveredPitchToolHandle = h;
      pitchToolHandles->setHoveredHandleIndex(hoveredPitchToolHandle);
      return;
    }
  }

  if (!project || editMode != EditMode::Select)
  {
    pitchToolHandles->clear();
    hoveredPitchToolHandle = -1;
    pitchToolHandles->setHoveredHandleIndex(-1);
    return;
  }

  if (isChangingPitch)
  {
    pitchToolHandles->clear();
    hoveredPitchToolHandle = -1;
    pitchToolHandles->setHoveredHandleIndex(-1);
    return;
  }

  // Vibrato is a hover control: no hovered note means no visible handle.
  std::vector<Note *> targetNotes;
  if (hoveredNote)
    targetNotes.push_back(hoveredNote);

  const auto hoverBounds = hoveredNote ? getNoteHoverShadowBounds(*hoveredNote)
                                       : juce::Rectangle<float>();
  pitchToolHandles->updateHandles(targetNotes, *coordMapper, hoverBounds,
                                  hoveredNote ? keepMarksFor(*hoveredNote)
                                              : PitchToolHandles::KeepMarks{});
  if (hoveredPitchToolHandle >=
      static_cast<int>(pitchToolHandles->getHandles().size()))
  {
    hoveredPitchToolHandle = -1;
    pitchToolHandles->setHoveredHandleIndex(-1);
  }
}

// Where the note's two green squares stand (the stretches it keeps as
// recorded, fry::shownRange), as x on the roll: through the note's own time
// map, so that on a stretched note they stay on the sound.
PitchToolHandles::KeepMarks PianoRollComponent::keepMarksFor(const Note &note) const
{
  if (!project || note.isRest() || note.getSrcEndFrame() <= note.getSrcStartFrame())
    return {};
  const auto &audioData = project->getAudioData();
  // On every hover and drag step: the detection is kept between calls.
  thread_local fry::Cache found;
  const auto shown =
      fry::shownRange(note, project->getNotes(), audioData.rawF0, found.of(audioData));
  const auto map = notetiming::forNoteOnScreen(audioData, note);
  // What is inside the note is laid out by its whole frames; its two ends
  // are where its edges are drawn (Note::getShownStartFrame), which an edge
  // put between two frames moves off them. So a square at the note's end is
  // on the corner, and none is outside the note.
  const float shownStart = note.getShownStartFrame();
  const float shownEnd = std::max(shownStart, note.getShownEndFrame());
  const auto xAt = [&](int sourceFrame)
  {
    const float frame =
        sourceFrame <= note.getSrcStartFrame()
            ? shownStart
            : sourceFrame >= note.getSrcEndFrame()
                  ? shownEnd
                  : std::clamp(static_cast<float>(map.destinationAt(sourceFrame)),
                               shownStart, shownEnd);
    return framesToSeconds(frame) * pixelsPerSecond;
  };
  return {true, xAt(shown.headUntil), xAt(shown.tailFrom)};
}

Note *PianoRollComponent::findNoteForSplitAt(float x, float y, float *top,
                                             float *bottom)
{
  if (!project)
    return nullptr;
  for (auto &note : project->getNotes())
  {
    if (note.isRest())
      continue;
    const float noteX = framesToSeconds(note.getEdgeStartFrame()) * pixelsPerSecond;
    const float noteW = framesToSeconds(note.getEdgeDurationFrames()) * pixelsPerSecond;
    if (x < noteX || x >= noteX + noteW)
      continue;
    const float rowY = midiToY(note.getAdjustedMidiNote());
    const auto blob = getNoteHoverShadowBounds(note);
    const float blobTop = std::min(rowY, blob.getY());
    const float blobBottom = std::max(rowY + pixelsPerSemitone, blob.getBottom());
    if (y < blobTop || y >= blobBottom)
      continue;
    if (top != nullptr)
      *top = blobTop;
    if (bottom != nullptr)
      *bottom = blobBottom;
    return &note;
  }
  return nullptr;
}

void PianoRollComponent::setFrameMonitorShown(bool shown)
{
  if (shown == (frameMonitor != nullptr))
    return;
  if (!shown)
  {
    frameMonitor.reset();
    return;
  }
  frameMonitor = std::make_unique<FrameMonitor>(*this);
  frameMonitor->visibleSeconds = [this]
  {
    return pixelsPerSecond > 0.0f
               ? static_cast<double>(getVisibleContentWidth()) / pixelsPerSecond
               : 0.0;
  };
  addAndMakeVisible(*frameMonitor);
  placeFrameMonitor();
}

void PianoRollComponent::placeFrameMonitor()
{
  if (frameMonitor == nullptr)
    return;
  frameMonitor->setBounds(getWidth() - APP_SCROLLBAR_THICKNESS - FrameMonitor::boxWidth - 6,
                          headerHeight + 6, FrameMonitor::boxWidth,
                          FrameMonitor::boxHeight);
}

std::vector<juce::Point<float>> PianoRollComponent::noteCentresInView() const
{
  std::vector<juce::Point<float>> centres;
  if (!project)
    return centres;
  const auto view = getLocalBounds()
                        .withTrimmedLeft(pianoKeysWidth)
                        .withTrimmedTop(headerHeight)
                        .withTrimmedRight(APP_SCROLLBAR_THICKNESS)
                        .withTrimmedBottom(showHorizontalScrollBar ? APP_SCROLLBAR_THICKNESS : 0)
                        .toFloat();
  // The same body findNoteAt finds a note by.
  for (const auto &note : project->getNotes())
  {
    if (note.isRest())
      continue;
    const float x = framesToSeconds(note.getEdgeStartFrame()) * pixelsPerSecond;
    const float w = framesToSeconds(note.getEdgeDurationFrames()) * pixelsPerSecond;
    const float y = midiToY(note.getAdjustedMidiNote());
    const juce::Point<float> centre(
        x + w * 0.5f + pianoKeysWidth - static_cast<float>(scrollX),
        y + pixelsPerSemitone * 0.5f + headerHeight - static_cast<float>(scrollY));
    if (view.contains(centre))
      centres.push_back(centre);
  }
  std::sort(centres.begin(), centres.end(),
            [](const auto &a, const auto &b) { return a.x < b.x; });
  return centres;
}

juce::Rectangle<float> PianoRollComponent::widestNoteBoxInView() const
{
  juce::Rectangle<float> widest;
  if (!project)
    return widest;
  const auto view = getLocalBounds()
                        .withTrimmedLeft(pianoKeysWidth)
                        .withTrimmedTop(headerHeight)
                        .withTrimmedRight(APP_SCROLLBAR_THICKNESS)
                        .withTrimmedBottom(showHorizontalScrollBar ? APP_SCROLLBAR_THICKNESS : 0)
                        .toFloat();
  for (const auto &note : project->getNotes())
  {
    if (note.isRest())
      continue;
    const juce::Rectangle<float> box(
        framesToSeconds(note.getEdgeStartFrame()) * pixelsPerSecond + pianoKeysWidth - static_cast<float>(scrollX),
        midiToY(note.getAdjustedMidiNote()) + headerHeight - static_cast<float>(scrollY),
        framesToSeconds(note.getEdgeDurationFrames()) * pixelsPerSecond, pixelsPerSemitone);
    if (view.contains(box) && box.getWidth() > widest.getWidth())
      widest = box;
  }
  return widest;
}

Note *PianoRollComponent::findNoteAt(float x, float y)
{
  if (!project)
    return nullptr;

  for (auto &note : project->getNotes())
  {
    // Skip rest notes
    if (note.isRest())
      continue;

    float noteX = framesToSeconds(note.getEdgeStartFrame()) * pixelsPerSecond;
    float noteW = framesToSeconds(note.getEdgeDurationFrames()) * pixelsPerSecond;
    float noteY = midiToY(note.getAdjustedMidiNote());
    float noteH = pixelsPerSemitone;

    if (x >= noteX && x < noteX + noteW && y >= noteY && y < noteY + noteH)
    {
      return &note;
    }
  }

  return nullptr;
}

juce::Rectangle<float>
PianoRollComponent::getNoteHoverShadowBounds(const Note &note) const
{
  if (!project)
    return {};

  const auto &audioData = project->getAudioData();
  const float noteStartTime = static_cast<float>(framesToSeconds(note.getEdgeStartFrame()));
  const float noteEndTime = static_cast<float>(framesToSeconds(note.getEdgeEndFrame()));
  const float x = noteStartTime * pixelsPerSecond;
  const float w = (noteEndTime - noteStartTime) * pixelsPerSecond;
  const float renderedWidth = std::max(w, 4.0f);
  const float h = pixelsPerSemitone;
  const float y = midiToY(note.getAdjustedMidiNote());

  juce::Rectangle<float> shadowBounds(x, y, renderedWidth, h);
  const float *samples = nullptr;
  int totalSamples = 0;
  int startSample = 0;
  int endSample = 0;
  if (audioData.waveform.getNumSamples() > 0)
  {
    samples = audioData.waveform.getReadPointer(0);
    totalSamples = audioData.waveform.getNumSamples();
    startSample = static_cast<int>(noteStartTime * audioData.sampleRate);
    endSample = static_cast<int>(noteEndTime * audioData.sampleRate);
    startSample = std::max(0, std::min(startSample, totalSamples - 1));
    endSample = std::max(startSample + 1, std::min(endSample, totalSamples));
  }

  if (samples && totalSamples > 0 && w > 2.0f && endSample > startSample)
  {
    const int pointCount =
        std::max(2, std::min(512, static_cast<int>(std::ceil(w)) + 1));
    const auto envelope = VisualWaveformEnvelope::build(
        samples, totalSamples, startSample, endSample, pointCount,
        renderedWidth, audioData.sampleRate, pixelsPerSecond, true, 1.0f, {},
        pitchToolController && project
            ? pitchToolController->getGainPreview(*project)
            : nullptr);
    const float maxSample =
        envelope.empty()
            ? 0.0f
            : *std::max_element(envelope.begin(), envelope.end());

    const float centreY = y + h * 0.5f;
    const float waveHeight = h * 3.0f * coordMapper->getBlobHeightScale();
    shadowBounds = juce::Rectangle<float>(x, centreY - maxSample * waveHeight * 0.5f,
                                          renderedWidth, maxSample * waveHeight);
  }

  // Its two sides on the note's own edges (the user, 2026-12-04: the frame
  // stood out past them); above and below, a little past the blob.
  shadowBounds = shadowBounds.expanded(0.0f, 4.0f);
  if (shadowBounds.getWidth() < PitchToolHandles::buttonGroupWidth)
  {
    const float centreX = shadowBounds.getCentreX();
    shadowBounds.setX(centreX - PitchToolHandles::buttonGroupWidth * 0.5f);
    shadowBounds.setWidth(PitchToolHandles::buttonGroupWidth);
  }
  // Tall enough for the squares on its upper and lower corners to clear
  // each other: a quiet note's blob is thinner than two of them.
  if (shadowBounds.getHeight() < PitchToolHandles::minHoverHeight)
    shadowBounds = shadowBounds.withSizeKeepingCentre(
        shadowBounds.getWidth(), PitchToolHandles::minHoverHeight);

  return shadowBounds;
}

juce::Rectangle<float>
PianoRollComponent::getPreviewButtonBounds(const Note &note) const
{
  const auto shadowBounds = getNoteHoverShadowBounds(note);

  constexpr float buttonGap = 4.0f;
  const float buttonWidth = static_cast<float>(previewButtonWidth);
  const float buttonHeight = static_cast<float>(previewButtonHeight);
  const float buttonGroupWidth =
      buttonWidth + buttonGap + static_cast<float>(resetButtonWidth) + buttonGap +
      static_cast<float>(synthButtonWidth) + buttonGap + static_cast<float>(lockButtonWidth);
  const float buttonX = shadowBounds.getCentreX() - buttonGroupWidth * 0.5f;
  const float buttonY = shadowBounds.getBottom() + 7.0f +
      (editMode == EditMode::Select ? PitchToolHandles::buttonHeight + 10.0f : 0.0f);
  return {buttonX, buttonY, buttonWidth, buttonHeight};
}

juce::Rectangle<float>
PianoRollComponent::getPreviewHoverBounds(const Note &note) const
{
  const float noteStartTime =
      static_cast<float>(framesToSeconds(note.getEdgeStartFrame()));
  const float noteEndTime =
      static_cast<float>(framesToSeconds(note.getEdgeEndFrame()));
  const float noteX = noteStartTime * pixelsPerSecond;
  const float noteW = std::max((noteEndTime - noteStartTime) * pixelsPerSecond,
                               4.0f);
  const float noteY = midiToY(note.getAdjustedMidiNote());
  const juce::Rectangle<float> noteBounds(noteX, noteY, noteW,
                                          pixelsPerSemitone);

  return noteBounds.getUnion(getPreviewButtonBounds(note))
      .getUnion(getResetButtonBounds(note))
      .getUnion(getSynthButtonBounds(note))
      .getUnion(getLockButtonBounds(note))
      .expanded(4.0f);
}

juce::Rectangle<float>
PianoRollComponent::getResetButtonBounds(const Note &note) const
{
  constexpr float buttonGap = 4.0f;
  auto bounds = getPreviewButtonBounds(note);
  return {bounds.getRight() + buttonGap, bounds.getY(),
          static_cast<float>(resetButtonWidth),
          static_cast<float>(resetButtonHeight)};
}

juce::Rectangle<float>
PianoRollComponent::getSynthButtonBounds(const Note &note) const
{
  constexpr float buttonGap = 4.0f;
  auto bounds = getResetButtonBounds(note);
  return {bounds.getRight() + buttonGap, bounds.getY(),
          static_cast<float>(synthButtonWidth),
          static_cast<float>(synthButtonHeight)};
}

juce::Rectangle<int>
PianoRollComponent::getSynthButtonLocalBounds(const Note &note) const
{
  const auto bounds =
      getSynthButtonBounds(note)
          .translated(static_cast<float>(pianoKeysWidth) -
                          static_cast<float>(scrollX),
                      static_cast<float>(headerHeight) -
                          static_cast<float>(scrollY));
  return {static_cast<int>(std::round(bounds.getX())),
          static_cast<int>(std::round(bounds.getY())), synthButtonWidth,
          synthButtonHeight};
}

juce::Rectangle<int>
PianoRollComponent::getPreviewButtonLocalBounds(const Note &note) const
{
  const auto bounds =
      getPreviewButtonBounds(note)
          .translated(static_cast<float>(pianoKeysWidth) -
                          static_cast<float>(scrollX),
                      static_cast<float>(headerHeight) -
                          static_cast<float>(scrollY));
  return {static_cast<int>(std::round(bounds.getX())),
          static_cast<int>(std::round(bounds.getY())), previewButtonWidth,
          previewButtonHeight};
}

juce::Rectangle<int>
PianoRollComponent::getResetButtonLocalBounds(const Note &note) const
{
  const auto bounds =
      getResetButtonBounds(note)
          .translated(static_cast<float>(pianoKeysWidth) -
                          static_cast<float>(scrollX),
                      static_cast<float>(headerHeight) -
                          static_cast<float>(scrollY));
  return {static_cast<int>(std::round(bounds.getX())),
          static_cast<int>(std::round(bounds.getY())), resetButtonWidth,
          resetButtonHeight};
}

void PianoRollComponent::updatePreviewButtonBounds()
{
  const bool isChangingPitch =
      (selectHandler_ && (selectHandler_->isSingleNoteDragging() ||
                          selectHandler_->isResizingNoteEdge() ||
                          selectHandler_->getIsDeltaScaleDragging() ||
                          selectHandler_->getIsDeltaOffsetDragging())) ||
      (pitchToolController && pitchToolController->isDragging()) ||
      (pitchEditor && (pitchEditor->isDraggingNote() ||
                       pitchEditor->isDraggingMultiNotes()));

  const bool supportsNoteHoverControls =
      editMode == EditMode::Select || editMode == EditMode::Split ||
      editMode == EditMode::Warp;
  if (!hoveredNote || !project || !supportsNoteHoverControls ||
      isChangingPitch)
  {
    previewButton.setVisible(false);
    resetButton.setVisible(false);
    synthButton.setVisible(false);
    lockButton.setVisible(false);
    return;
  }

  const auto previewBounds = getPreviewButtonLocalBounds(*hoveredNote);
  const auto resetBounds = getResetButtonLocalBounds(*hoveredNote);
  const auto synthBounds = getSynthButtonLocalBounds(*hoveredNote);
  const int horizontalScrollBarSize =
      showHorizontalScrollBar ? APP_SCROLLBAR_THICKNESS : 0;
  constexpr int verticalScrollBarSize = APP_SCROLLBAR_THICKNESS;
  const auto mainArea = getLocalBounds()
                            .withTrimmedLeft(pianoKeysWidth)
                            .withTrimmedTop(headerHeight)
                            .withTrimmedBottom(horizontalScrollBarSize)
                            .withTrimmedRight(verticalScrollBarSize);

  previewButton.setBounds(previewBounds);
  previewButton.setVisible(previewBounds.intersects(mainArea));
  resetButton.setBounds(resetBounds);
  resetButton.setVisible(resetBounds.intersects(mainArea));
  synthButton.setBounds(synthBounds);
  synthButton.setVisible(synthBounds.intersects(mainArea));
  const auto lockBounds = getLockButtonLocalBounds(*hoveredNote);
  lockButton.setBounds(lockBounds);
  lockButton.setVisible(lockBounds.intersects(mainArea));
}

Note *PianoRollComponent::findPreviewButtonNoteAt(float x, float y) const
{
  if (!hoveredNote || !project)
    return nullptr;

  return (getPreviewButtonBounds(*hoveredNote).contains(x, y) ||
          getResetButtonBounds(*hoveredNote).contains(x, y) ||
          getSynthButtonBounds(*hoveredNote).contains(x, y) ||
          getLockButtonBounds(*hoveredNote).contains(x, y))
             ? hoveredNote
             : nullptr;
}

std::vector<Note *> PianoRollComponent::getResetTargetNotes(Note &note) const
{
  std::vector<Note *> targets{&note};
  if (!project || editMode != EditMode::Select)
    return targets;

  std::vector<Note *> selected;
  for (auto &candidate : project->getNotes())
    if (!candidate.isRest() && candidate.isSelected())
      selected.push_back(&candidate);
  return note.isSelected() && selected.size() > 1 ? selected : targets;
}

void PianoRollComponent::resetNoteEdits(Note &note, NoteRestoreMode mode)
{
  if (!project)
    return;

  if (mode == NoteRestoreMode::Edges)
  {
    applyRestoreAction(createRestoreEdgesAction(note));
    return;
  }

  const auto targets = getResetTargetNotes(note);
  if (mode == NoteRestoreMode::Amplitude)
  {
    // Volume and sibilant balance are both level edits.
    std::vector<float> volumes, balances, zeros(targets.size(), 0.0f);
    for (const auto* target : targets)
    {
      volumes.push_back(target->getVolumeDb());
      balances.push_back(target->getSibilantBalance());
    }
    if (volumes == zeros && balances == zeros) return;
    applyRestoreAction(gainedit::noteGains(
        *project, targets, volumes, zeros, balances, zeros,
        pitchToolController->onAmplitudeEdited, "Restore Amplitude"));
    return;
  }

  const bool all = mode == NoteRestoreMode::All;
  if (all)
  {
    // All edits includes the note separation: put the analysed cuts back
    // first, then restore everything on the notes those cuts give. Timing is
    // not restored here: it belongs to the warp layer and its tool (an
    // anchor is removed with Alt-click there).
    // The edges before the cuts (2026-12-04): pieces of a note that a
    // dragged edge pulled apart touch again, which the recut needs, and a
    // note back on its analysed range gets its analysed pitch from the
    // reset. Each step is made on the notes the one before leaves and taken
    // back again; applyRestoreAction() then applies them as one.
    // The notes are found again by what they were made of: the steps move
    // them in the list and the recut replaces them.
    std::vector<std::uint64_t> uids;
    for (const auto *target : targets)
      uids.push_back(target->getUid());
    const auto targetsNow = [this, &uids]()
    {
      std::vector<Note *> now;
      for (auto &candidate : project->getNotes())
        if (!candidate.isRest() &&
            std::find(uids.begin(), uids.end(), candidate.getUid()) != uids.end())
          now.push_back(&candidate);
      return now;
    };
    const auto anchorNow = [&]() -> Note *
    {
      for (auto &candidate : project->getNotes())
        if (candidate.getUid() == uids.front())
          return &candidate;
      return nullptr;
    };

    std::vector<std::unique_ptr<UndoableAction>> steps;
    if (auto edges = createRestoreEdgesAction(note))
    {
      edges->redo();
      steps.push_back(std::move(edges));
    }
    int first = std::numeric_limits<int>::max();
    int last = std::numeric_limits<int>::min();
    for (const auto *target : targetsNow())
    {
      first = std::min(first, target->getStartFrame());
      last = std::max(last, target->getEndFrame());
    }
    std::vector<Note *> resetTargets = targetsNow();
    if (Note *anchor = anchorNow())
      if (auto separation = createRestoreSeparationAction(*anchor))
      {
        separation->redo();
        resetTargets.clear();
        for (auto &candidate : project->getNotes())
          if (!candidate.isRest() && candidate.getStartFrame() < last &&
              candidate.getEndFrame() > first)
            resetTargets.push_back(&candidate);
        steps.push_back(std::move(separation));
      }
    steps.push_back(std::make_unique<ResetNoteEditsAction>(
        *project, resetTargets, true, true, true, "Restore All Edits"));
    // Back to where it started (the reset has not been applied).
    for (auto it = steps.rbegin() + 1; it != steps.rend(); ++it)
      (*it)->undo();
    if (steps.size() == 1)
      applyRestoreAction(std::move(steps.front()));
    else
      applyRestoreAction(std::make_unique<SequenceAction>(std::move(steps),
                                                          "Restore All Edits"));
    return;
  }
  applyRestoreAction(std::make_unique<ResetNoteEditsAction>(
      *project, targets, all || mode == NoteRestoreMode::Pitch,
      all || mode == NoteRestoreMode::Formant, all,
      all ? "Restore All Edits" : mode == NoteRestoreMode::Formant
          ? "Restore Formant" : "Restore Pitch"));
}

void PianoRollComponent::applyRestoreAction(std::unique_ptr<UndoableAction> action)
{
  if (!action)
    return;

  // Same order as MainComponent::undo(): drop any transient drawing preview,
  // change the data, record history, then let the shared post-history path
  // refresh the UI and trigger the render.
  cancelPitchShaperPreview();
  const bool requiresResynthesis = action->requiresAudioResynthesis();
  LOG("history: apply " + action->getName());
  action->redo();
  if (undoManager)
    undoManager->addAction(std::move(action));

  updatePitchToolHandlesFromSelection();
  updatePreviewButtonBounds();

  if (onHistoryActionApplied)
  {
    onHistoryActionApplied(requiresResynthesis);
    return;
  }

  // No host wiring (e.g. a bare component): keep the old behaviour.
  invalidateBasePitchCache();
  if (onPitchEdited)
    onPitchEdited();
  if (requiresResynthesis && onPitchEditFinished)
    onPitchEditFinished();
  repaint();
}

void PianoRollComponent::refreshLocalisedText()
{
  updatePreviewAvailability();
  updateResetAvailability();
  synthButton.setTooltip(TR("tooltip.synthesis"));
  lockButton.setTooltip(TR("tooltip.lock"));
}

void PianoRollComponent::showResetMenu(Note &note)
{
  juce::PopupMenu menu;
  menu.setLookAndFeel(&pitchPopupMenu::getLookAndFeel());
  const auto targets = getResetTargetNotes(note);
  const auto anyTarget = [&targets](bool (*predicate)(const Note&))
  {
    return std::any_of(targets.begin(), targets.end(),
                       [predicate](const Note* n) { return n && predicate(*n); });
  };
  const bool pitchChanged = anyTarget(hasPitchEdits);
  const bool formantChanged = anyTarget(hasFormantEdits);
  const bool amplitudeChanged = anyTarget(hasAmplitudeEdits);
  const bool separationChanged =
      noteSplitter &&
      std::any_of(targets.begin(), targets.end(), [this](const Note* n)
                  { return n && noteSplitter->canRestoreSeparation(*n); });
  const bool edgesChanged =
      noteSplitter &&
      std::any_of(targets.begin(), targets.end(), [this](const Note* n)
                  { return n && noteSplitter->canRestoreEdges(*n); });
  const bool anyChanged = pitchChanged || formantChanged || amplitudeChanged ||
                          separationChanged || edgesChanged;

  const auto addItem = [&menu](int id, const juce::String& label, bool enabled)
  {
    juce::PopupMenu::Item item(label);
    item.itemID = id;
    item.isEnabled = enabled;
    item.customComponent = std::make_unique<pitchPopupMenu::MenuItemComponent>(
        label, false, std::function<void()>{}, false).release();
    menu.addItem(std::move(item));
  };
  addItem(1, TR("restore.pitch"), pitchChanged);
  addItem(3, TR("restore.formant"), formantChanged);
  addItem(4, TR("restore.amplitude"), amplitudeChanged);
  addItem(6, TR("restore.separation"), separationChanged);
  addItem(7, TR("restore.edges"), edgesChanged);
  menu.addSeparator();
  addItem(5, TR("restore.all"), anyChanged);

  juce::Component::SafePointer<PianoRollComponent> safeThis(this);
  Note* notePtr = &note;
  menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&resetButton),
                     [safeThis, notePtr](int result)
  {
    if (safeThis == nullptr || !safeThis->project || result == 0)
      return;
    auto& notes = safeThis->project->getNotes();
    if (std::none_of(notes.begin(), notes.end(),
                     [notePtr](const Note& candidate)
                     { return &candidate == notePtr; }))
      return;
    if (result == 1)
      safeThis->resetNoteEdits(*notePtr);
    else if (result == 3)
      safeThis->resetNoteEdits(*notePtr, NoteRestoreMode::Formant);
    else if (result == 4)
      safeThis->resetNoteEdits(*notePtr, NoteRestoreMode::Amplitude);
    else if (result == 5)
      safeThis->resetNoteEdits(*notePtr, NoteRestoreMode::All);
    else if (result == 6)
      safeThis->applyRestoreAction(
          safeThis->createRestoreSeparationAction(*notePtr));
    else if (result == 7)
      safeThis->resetNoteEdits(*notePtr, NoteRestoreMode::Edges);
  });
}

namespace
{
// The synthesis menu's entries for where the recording is put back from.
constexpr int kHighsMenuAutomatic = 100;
constexpr int kHighsMenuFirst = 101; // 6 kHz, then a kHz more each
constexpr int kHighsMenuChoices = 5; // to 10 kHz
} // namespace

juce::PopupMenu PianoRollComponent::synthMenuFor(Note &note)
{
  juce::PopupMenu menu;
  menu.setLookAndFeel(&pitchPopupMenu::getLookAndFeel());
  const auto targets = getResetTargetNotes(note);
  // Three ways, each marked where it is what the notes do now. A note the
  // user has not chosen for is left to the detector (Auto, FryDetector.h):
  // it keeps its fry where the detector finds some in it, and is marked
  // with a ring - the detector's decision - on the entry that says so. A
  // dot is the user's own choice, which the detector never changes; "Back
  // to Automatic" hands the note back.
  const auto found = project ? fry::find(project->getAudioData()) : fry::Found{};
  const auto all = [&targets, &found](Note::SynthEngine engine)
  {
    return !targets.empty() &&
           std::all_of(targets.begin(), targets.end(), [&](const Note* n)
                       { return n && fry::shownAs(*n, found) == engine; });
  };
  const bool allAutomatic =
      std::all_of(targets.begin(), targets.end(), [](const Note* n)
                  { return n && n->getSynthEngine() == Note::SynthEngine::Auto; });
  const auto addItem = [&](int id, const juce::String& label, Note::SynthEngine engine)
  {
    juce::PopupMenu::Item item(label);
    item.itemID = id;
    auto component = std::make_unique<pitchPopupMenu::MenuItemComponent>(label, all(engine));
    component->setHollowMark(allAutomatic);
    // In the colour its notes carry: R3's outline, the fill of kept fry.
    if (synthEngineColour::has(engine))
      component->setTextColour(synthEngineColour::of(engine));
    else if (engine == Note::SynthEngine::VocoderRecordedHighsFry)
      component->setTextColour(synthEngineColour::keptFry());
    item.customComponent = component.release();
    menu.addItem(std::move(item));
  };
  // The frequency the recording is put back from is the track's own
  // (HighsCrossover.h): the entries say which.
  const auto kHz = [](double hz) { return juce::String(hz / 1000.0, hz == std::round(hz / 1000.0) * 1000.0 ? 0 : 1) + "kHz"; };
  if (project)
    highscrossover::ensureFound(*project);
  const double highsHz = project ? project->highsCrossoverHz() : 10000.0;
  addItem(1, TR("synth.vocoderRecordedHighs").replace("10kHz", kHz(highsHz)),
          Note::SynthEngine::VocoderRecordedHighs);
  addItem(4, TR("synth.vocoderRecordedHighsFry").replace("10kHz", kHz(highsHz)),
          Note::SynthEngine::VocoderRecordedHighsFry);
  addItem(2, TR("synth.rubberband"), Note::SynthEngine::RubberBand);
  menu.addSeparator();
  {
    juce::PopupMenu::Item item(TR("synth.backToAutomatic"));
    item.itemID = 3;
    item.isEnabled = !targets.empty() && !allAutomatic;
    item.customComponent =
        std::make_unique<pitchPopupMenu::MenuItemComponent>(TR("synth.backToAutomatic"))
            .release();
    menu.addItem(std::move(item));
  }
  // Where the recording is put back from, for the whole track: found from
  // the recording, or one of these.
  if (project)
  {
    menu.addSeparator();
    juce::PopupMenu& highs = menu; // in the menu itself: every row drawn the same way
    {
      juce::PopupMenu::Item item(TR("synth.highsFrom"));
      item.itemID = kHighsMenuAutomatic - 1;
      item.isEnabled = false;
      item.customComponent =
          std::make_unique<pitchPopupMenu::MenuItemComponent>(TR("synth.highsFrom")).release();
      menu.addItem(std::move(item));
    }
    const double choice = project->getHighsCrossoverChoice();
    const double found = project->getHighsCrossoverFound();
    const auto addHighs = [&](int id, const juce::String& label, bool ticked)
    {
      juce::PopupMenu::Item item(label);
      item.itemID = id;
      item.customComponent =
          std::make_unique<pitchPopupMenu::MenuItemComponent>(label, ticked).release();
      highs.addItem(std::move(item));
    };
    addHighs(kHighsMenuAutomatic,
             found > 0.0 ? TR("synth.highsAutomaticFound").replace("{value}", kHz(found))
                         : TR("synth.highsAutomatic"),
             !(choice > 0.0));
    for (int i = 0; i < kHighsMenuChoices; ++i)
    {
      const double hz = 6000.0 + 1000.0 * i;
      addHighs(kHighsMenuFirst + i, kHz(hz), choice == hz);
    }
  }
  return menu;
}

void PianoRollComponent::chooseHighsCrossover(double hz)
{
  if (!project || project->getHighsCrossoverChoice() == hz)
    return;
  applyRestoreAction(std::make_unique<HighsCrossoverAction>(
      *project, project->getHighsCrossoverChoice(), hz));
}

void PianoRollComponent::showSynthMenu(Note &note)
{
  auto menu = synthMenuFor(note);
  juce::Component::SafePointer<PianoRollComponent> safeThis(this);
  Note* notePtr = &note;
  menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&synthButton),
                     [safeThis, notePtr](int result)
  {
    if (safeThis == nullptr || !safeThis->project || result == 0)
      return;
    if (result >= kHighsMenuAutomatic)
    {
      safeThis->chooseHighsCrossover(
          result == kHighsMenuAutomatic ? 0.0 : 6000.0 + 1000.0 * (result - kHighsMenuFirst));
      return;
    }
    auto& notes = safeThis->project->getNotes();
    if (std::none_of(notes.begin(), notes.end(),
                     [notePtr](const Note& candidate)
                     { return &candidate == notePtr; }))
      return;
    safeThis->chooseSynthEngine(
        *notePtr, result == 2   ? Note::SynthEngine::RubberBand
                  : result == 3 ? Note::SynthEngine::Auto
                  : result == 4 ? Note::SynthEngine::VocoderRecordedHighsFry
                                : Note::SynthEngine::VocoderRecordedHighs);
  });
}

void PianoRollComponent::chooseSynthEngine(Note &note, Note::SynthEngine engine)
{
  if (!project)
    return;
  const auto targets = getResetTargetNotes(note);
  const auto before = SynthChoiceAction::current(targets);
  std::vector<SynthChoice> after;
  for (const auto *target : targets)
    after.push_back(target != nullptr ? SynthChoice::ofMenu(*target, engine)
                                      : SynthChoice{});
  if (before == after)
    return;
  applyRestoreAction(std::make_unique<SynthChoiceAction>(
      *project, targets, before, after, "Set Synthesis Engine"));
}

std::unique_ptr<UndoableAction>
PianoRollComponent::createRestoreSeparationAction(Note &note)
{
  if (!project || !noteSplitter)
    return {};

  // The groups first: recutting one moves the notes the others point at.
  std::vector<NoteSplitter::SeparationGroup> groups;
  for (auto *target : getResetTargetNotes(note))
  {
    if (!target)
      continue;
    auto group = noteSplitter->separationGroupFor(*target);
    if (!group || group->currentCuts == group->targetCuts)
      continue;
    const bool seen = std::any_of(groups.begin(), groups.end(),
                                  [&](const auto &g)
                                  { return g.srcStart == group->srcStart; });
    if (!seen)
      groups.push_back(std::move(*group));
  }
  if (groups.empty())
    return {};

  const auto notesBefore = project->getNotes();
  std::vector<Note> before, after;
  for (const auto &group : groups)
  {
    std::vector<Note> recut;
    if (!noteSplitter->restoreSeparation(group, recut))
      continue;
    before.insert(before.end(), group.notes.begin(), group.notes.end());
    after.insert(after.end(), recut.begin(), recut.end());
  }
  if (after.empty())
    return {};

  // Put the notes back as they were: applyRestoreAction() applies the action
  // (redo), so the edit and its history entry happen together.
  auto action = std::make_unique<NoteSeparationAction>(project, before, after);
  // The merges and splits of the recut compensate the neighbours' curves at
  // the group's edges: record that, so undo puts them back too.
  {
    const auto inRecut = [&](std::uint64_t uid)
    {
      const auto same = [uid](const Note &n) { return n.getUid() == uid; };
      return std::any_of(before.begin(), before.end(), same) ||
             std::any_of(after.begin(), after.end(), same);
    };
    std::vector<NoteCurveEdit> neighbourEdits;
    for (const auto &now : project->getNotes())
    {
      if (now.isRest() || inRecut(now.getUid()))
        continue;
      const auto was = std::find_if(notesBefore.begin(), notesBefore.end(),
                                    [&](const Note &n) { return n.getUid() == now.getUid(); });
      if (was == notesBefore.end() ||
          (was->getOriginalDeltaPitch() == now.getOriginalDeltaPitch() &&
           was->getBakedDeltaPitch() == now.getBakedDeltaPitch()))
        continue;
      neighbourEdits.push_back({now.getStartFrame(), was->getOriginalDeltaPitch(),
                                now.getOriginalDeltaPitch(), was->getBakedDeltaPitch(),
                                now.getBakedDeltaPitch()});
    }
    action->setNeighbourEdits(std::move(neighbourEdits));
  }
  action->undo();
  setHoveredNote(nullptr);
  return action;
}

std::unique_ptr<UndoableAction>
PianoRollComponent::createRestoreEdgesAction(Note &note)
{
  if (!project || !noteSplitter)
    return {};

  // By uid: each note put back is sorted into place again, and the next one
  // is clamped by where the one before ended up.
  std::vector<std::uint64_t> uids;
  bool any = false;
  for (const auto *target : getResetTargetNotes(note))
    if (target && !target->isRest())
    {
      uids.push_back(target->getUid());
      any = any || noteSplitter->canRestoreEdges(*target);
    }
  if (!any)
    return {};

  // One edit: no history entries or callbacks from the steps.
  const auto savedCallback = noteSplitter->onNoteSplit;
  noteSplitter->onNoteSplit = nullptr;
  std::vector<std::unique_ptr<UndoableAction>> steps;
  // Again while something moved: of two notes pushed into each other's
  // place, the one stopped by the other goes the rest of the way once the
  // other is back (whichever comes first in the list).
  for (bool moved = true; moved && steps.size() < 4 * uids.size();)
  {
    moved = false;
    for (const auto uid : uids)
    {
      Note *target = nullptr;
      for (auto &candidate : project->getNotes())
        if (!candidate.isRest() && candidate.getUid() == uid)
          target = &candidate;
      std::unique_ptr<UndoableAction> step;
      if (target && noteSplitter->restoreEdges(target, step) && step)
      {
        steps.push_back(std::move(step));
        moved = true;
      }
    }
  }
  noteSplitter->onNoteSplit = savedCallback;
  if (steps.empty())
    return {};

  // Put the notes back as they were: applyRestoreAction() applies the action
  // (redo), so the edit and its history entry happen together.
  auto action = std::make_unique<SequenceAction>(std::move(steps), "Restore Note Edges");
  action->undo();
  setHoveredNote(nullptr);
  return action;
}

void PianoRollComponent::triggerPreviewForNote(Note &note)
{
  if (!project || !canAuditionNow())
    return;

  auto &notes = project->getNotes();
  auto it = std::find_if(notes.begin(), notes.end(),
                         [&note](const Note &candidate)
                         { return &candidate == &note; });
  if (it == notes.end())
    return;

  // Spec: like Cubase, only the clicked note plays, start to end, as
  // rendered.
  Note *startNote = &note;
  Note *endNote = &note;

  const int startFrame = std::max(0, startNote->getStartFrame());
  const int endFrame = std::max(startFrame, endNote->getEndFrame());
  setPreviewPlaybackState(endFrame > startFrame, startFrame, endFrame);

  if (endFrame > startFrame && onPreviewRegionRequested)
    onPreviewRegionRequested(startFrame, endFrame);
}

void PianoRollComponent::setPreviewPlaybackState(bool active, int startFrame,
                                                 int endFrame)
{
  previewPlaybackActive = active && endFrame > startFrame;
  previewPlaybackStartFrame = previewPlaybackActive ? startFrame : 0;
  previewPlaybackEndFrame = previewPlaybackActive ? endFrame : 0;
  previewPlaybackCurrentTime =
      previewPlaybackActive ? framesToSeconds(startFrame) : 0.0;
  repaint();
}

void PianoRollComponent::setPreviewPlaybackPosition(double timeSeconds)
{
  if (!previewPlaybackActive)
    return;

  if (std::abs(previewPlaybackCurrentTime - timeSeconds) < 0.0001)
    return;

  previewPlaybackCurrentTime = timeSeconds;
  repaint();
}

void PianoRollComponent::setHoveredNote(Note *note)
{
  if (hoveredNote == note)
    return;

  hoveredNote = note;
  updatePitchToolHandlesFromSelection();
  updatePreviewButtonBounds();
  updateResetAvailability();
  repaint();
}

void PianoRollComponent::updateScrollBars()
{
  if (project)
  {
    float totalHeight = (MAX_MIDI_NOTE - MIN_MIDI_NOTE + 1) * pixelsPerSemitone;

    int visibleWidth = getVisibleContentWidth();
    int visibleHeight = getVisibleContentHeight();
    scrollX = clampScrollX(scrollX);
    coordMapper->setScrollX(scrollX);

    horizontalScrollBar.setRangeLimits(
        getTimelineStart() * pixelsPerSecond,
        std::max(getTimelineStart() * pixelsPerSecond +
                     static_cast<double>(visibleWidth),
                 getTimelineDuration() * pixelsPerSecond));
    horizontalScrollBar.setCurrentRange(scrollX, visibleWidth);

    verticalScrollBar.setRangeLimits(0, totalHeight);
    verticalScrollBar.setCurrentRange(scrollY, visibleHeight);
  }
}

double PianoRollComponent::getTimelineStart() const
{
  // Clip mode: the canvas starts at the modification's own time zero.
  // Track mode: it starts at the host's time zero, which in the active
  // modification's time can be negative (a region placed later in the song
  // than its offset in the take) or positive.
  return trackViewMode ? timelineToProject(0.0) : 0.0;
}

double PianoRollComponent::getTimelineDuration() const
{
  if (trackViewMode)
  {
    // The track's extent: every region on it plus the active region. The
    // rest of the active take is hidden in Track mode, so it does not extend
    // the timeline.
    double end = std::max(liveTimelineEndSeconds, hostTimelineEndSeconds);
    if (regionPreviewsEndSeconds > 0.0)
      end = std::max(end, timelineToProject(regionPreviewsEndSeconds));
    if (const auto span = getTrackModeActiveSpan())
      end = std::max(end, span->second);
    else if (project != nullptr)
      end = std::max(end, static_cast<double>(
                              project->getAudioData().getDuration()));
    end += getTimelineBarSeconds();
    return std::max(end, getTimelineStart() + getTimelineBarSeconds());
  }

  const double projectDuration =
      project ? static_cast<double>(project->getAudioData().getDuration()) : 0.0;
  double timelineDuration =
      std::max({projectDuration, liveTimelineEndSeconds, hostTimelineEndSeconds});

  // ARA region projects contain a playback range; give the editor one full bar
  // of writable-looking canvas after the real project end without extending
  // the underlying audio or playback range.
  if (project != nullptr &&
      !project->getAudioData().playbackRegionRanges.empty())
    timelineDuration += getTimelineBarSeconds();

  return timelineDuration;
}

double PianoRollComponent::getTimelineLength() const
{
  return std::max(0.0, getTimelineDuration() - getTimelineStart());
}

double PianoRollComponent::clampScrollX(double x) const
{
  const double minScrollX = getTimelineStart() * pixelsPerSecond;
  const double maxScrollX =
      std::max(minScrollX, getTimelineDuration() * pixelsPerSecond -
                               static_cast<double>(getVisibleContentWidth()));
  return juce::jlimit(minScrollX, maxScrollX, x);
}

std::optional<std::pair<double, double>>
PianoRollComponent::getTrackModeActiveSpan() const
{
  if (!trackViewMode || project == nullptr)
    return std::nullopt;
  const auto &ranges = project->getAudioData().playbackRegionRanges;
  if (ranges.empty() || ranges.front().second <= ranges.front().first)
    return std::nullopt;
  return ranges.front();
}

void PianoRollComponent::setTrackViewMode(bool shouldShowTrack)
{
  if (trackViewMode == shouldShowTrack)
    return;

  trackViewMode = shouldShowTrack;
  if (coordMapper)
    coordMapper->setViewStartSeconds(getTimelineStart());
  waveformBackgroundRenderer->setProjectDrawRange(getTrackModeActiveSpan());
  invalidateWaveformCache();
  setHoveredNote(nullptr);
  updateScrollBars();
  updatePreviewButtonBounds();
  repaint();
}

void PianoRollComponent::reapplyBasePitchForNote(Note *note)
{
  if (!note || !project)
    return;

  auto &audioData = project->getAudioData();
  int startFrame = note->getStartFrame();
  int endFrame = note->getEndFrame();
  int f0Size = static_cast<int>(audioData.f0.size());

  // Reapply base + delta from dense curves
  for (int i = startFrame; i < endFrame && i < f0Size; ++i)
  {
    float base = (i < static_cast<int>(audioData.basePitch.size()))
                     ? audioData.basePitch[static_cast<size_t>(i)]
                     : 0.0f;
    float delta = (i < static_cast<int>(audioData.deltaPitch.size()))
                      ? audioData.deltaPitch[static_cast<size_t>(i)]
                      : 0.0f;
    audioData.f0[i] = midiToFreq(base + delta);
  }

  // Always set F0 dirty range for synthesis (needed for undo/redo to trigger
  // resynthesis)
  project->markNoteEditDirtyRange(startFrame, endFrame);

  // Trigger repaint
  repaint();
}

void PianoRollComponent::cancelPitchShaperPreview()
{
  if (pitchShaperHandler_ && pitchShaperHandler_->isActive())
    pitchShaperHandler_->cancel();
}

void PianoRollComponent::drawSelectionRect(juce::Graphics &g)
{
  if (!boxSelector || !boxSelector->isSelecting())
    return;

  auto rect = boxSelector->getSelectionRect();

  // Draw semi-transparent fill
  g.setColour(theme::light().withAlpha(0.05f));
  g.fillRect(rect);

  // Draw border
  g.setColour(theme::light().withAlpha(0.25f));
  g.drawRect(rect, 1.0f);
}
