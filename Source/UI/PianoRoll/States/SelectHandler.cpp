#include "SelectHandler.h"
#include "../../PianoRollComponent.h"
#include "../../../Utils/PitchCurveProcessor.h"
#include "../../../Utils/BasePitchPreview.h"
#include "../../../Utils/TransformParams.h"
#include "../../../Utils/ScaleUtils.h"
#include "../../../Undo/PitchToolAction.h"
#include "../../../Undo/GainEditAction.h"

#include <algorithm>
#include <unordered_set>

namespace
{
void rebuildProjectForNotes(Project *project,
                            const std::vector<Note *> &notes)
{
  if (!project)
    return;

  PitchCurveProcessor::rebuildBaseFromNotes(*project);

  int minFrame = std::numeric_limits<int>::max();
  int maxFrame = std::numeric_limits<int>::min();
  for (auto *note : notes)
  {
    if (!note)
      continue;
    note->markSynthDirty();
    minFrame = std::min(minFrame, note->getStartFrame());
    maxFrame = std::max(maxFrame, note->getEndFrame());
  }

  project->markNoteEditDirtyRange(minFrame, maxFrame);
}
}

SelectHandler::SelectHandler(PianoRollComponent &owner)
    : InteractionHandler(owner) {}

bool SelectHandler::mouseDown(const juce::MouseEvent &e, float worldX,
                              float worldY)
{
  pressedAt = e.position;
  auto *project = owner_.project;
  if (!project)
    return false;

  // The fine pitch handle drags the note's pitch like dragging the note
  // itself (same preview, audition, undo), in cents and without snapping.
  if (owner_.pitchToolHandles)
  {
    const int hitIndex = owner_.pitchToolHandles->hitTest(worldX, worldY);
    if (hitIndex >= 0 &&
        owner_.pitchToolHandles->getHandle(hitIndex).type ==
            PitchToolHandles::HandleType::FinePitch)
    {
      Note *note = owner_.pitchToolHandles->getHandle(hitIndex).note;
      if (note && !note->isRest())
      {
        auto selectedNotes = project->getSelectedNotes();
        if (note->isSelected() && selectedNotes.size() > 1)
        {
          owner_.pitchEditor->startMultiNoteDrag(selectedNotes, worldY, note,
                                                 true);
          armAudition();
        }
        else
        {
          startSingleNoteDrag(note, worldY, true);
        }
        owner_.updatePitchToolHandlesFromSelection();
        owner_.repaint();
      }
      return true;
    }
  }

  // Pitch tool controller interaction
  if (owner_.pitchToolController && owner_.pitchToolHandles)
  {
    juce::MouseEvent adjustedEvent =
        e.withNewPosition(juce::Point<float>(worldX, worldY));
    if (owner_.pitchToolController->mouseDown(
            adjustedEvent, *owner_.pitchToolHandles,
            owner_.getSelectedNotes(), *owner_.coordMapper))
    {
      // Match note dragging: hide controls immediately and leave only the
      // live drag-value tip visible until mouse-up.
      owner_.updatePitchToolHandlesFromSelection();
      owner_.repaint();
      return true;
    }
  }

  // Check if clicking on a note
  Note *note = owner_.findNoteAt(worldX, worldY);

  // Cmd (Ctrl elsewhere), as in Cubase: click a note to add it to the
  // selection or take it out; drag in empty space to box-select more.
#if JUCE_MAC
  const bool addToSelection = e.mods.isCommandDown();
#else
  const bool addToSelection = e.mods.isCtrlDown();
#endif
  if (note && addToSelection)
  {
    note->setSelected(!note->isSelected());
    owner_.updatePitchToolHandlesFromSelection();
    owner_.repaint();
    return true;
  }

  if (!addToSelection)
  {
    const auto [edgeNote, edge] = findResizeEdgeAt(worldX, worldY);
    if (edgeNote && edge != ResizeEdge::None)
    {
      const auto &audioData = project->getAudioData();
      const int totalFrames = std::max({
          audioData.getNumFrames(),
          static_cast<int>(audioData.denseF0.size()),
          static_cast<int>(audioData.f0.size()),
          edgeNote->getSrcEndFrame()});

      if (edge == ResizeEdge::Left)
      {
        int minFrame = 0;
        double minExact = 0.0;
        for (const auto &other : project->getNotes())
        {
          if (&other == edgeNote || other.isRest())
            continue;
          if (other.getSrcEndFrame() <= edgeNote->getSrcStartFrame())
          {
            minFrame = std::max(minFrame, other.getSrcEndFrame());
            minExact = std::max(minExact, other.getExactSrcEndFrame());
          }
        }
        minFrame = std::min(minFrame, edgeNote->getSrcStartFrame());
        const int maxFrame = std::max(minFrame, edgeNote->getSrcEndFrame() - 1);
        resizeMinSrcFrame = minFrame;
        resizeMaxSrcFrame = maxFrame;
        currentResizeSrcFrame = edgeNote->getSrcStartFrame();
        // Up to the note before, wherever between two frames that one ends;
        // a frame of the note is left.
        resizeMinSrcExact = std::min(minExact, edgeNote->getExactSrcStartFrame());
        resizeMaxSrcExact = std::max(resizeMinSrcExact,
                                     edgeNote->getExactSrcEndFrame() - 1.0);
        currentResizeSrcOffset = edgeNote->getSrcStartOffset();
      }
      else
      {
        int maxFrame = totalFrames;
        double maxExact = totalFrames;
        for (const auto &other : project->getNotes())
        {
          if (&other == edgeNote || other.isRest())
            continue;
          if (other.getSrcStartFrame() >= edgeNote->getSrcEndFrame())
          {
            maxFrame = std::min(maxFrame, other.getSrcStartFrame());
            maxExact = std::min(maxExact, other.getExactSrcStartFrame());
          }
        }
        maxFrame = std::max(maxFrame, edgeNote->getSrcEndFrame());
        const int minFrame = std::min(edgeNote->getSrcEndFrame(), edgeNote->getSrcStartFrame() + 1);
        resizeMinSrcFrame = minFrame;
        resizeMaxSrcFrame = std::max(minFrame, maxFrame);
        currentResizeSrcFrame = edgeNote->getSrcEndFrame();
        resizeMaxSrcExact = std::max(maxExact, edgeNote->getExactSrcEndFrame());
        resizeMinSrcExact = std::min(resizeMaxSrcExact,
                                     edgeNote->getExactSrcStartFrame() + 1.0);
        currentResizeSrcOffset = edgeNote->getSrcEndOffset();
      }

      originalResizedNote = *edgeNote;
      {
        const auto &notes = project->getNotes();
        resizeInitialNotes.assign(notes.begin(), notes.end());
      }
      resizedNoteRef = NoteRef(edgeNote);
      activeResizeEdge = edge;
      isResizingNote = true;
      hoveredEdgeNote = nullptr;
      hoveredEdge = ResizeEdge::None;
      owner_.updatePitchToolHandlesFromSelection();
      owner_.repaint();
      return true;
    }
  }

  if (note)
  {
    // Check if clicking on an already selected note (for multi-note drag)
    auto selectedNotes = project->getSelectedNotes();
    bool clickedOnSelected =
        note->isSelected() && selectedNotes.size() > 1;

    if (clickedOnSelected)
    {
      // Start multi-note drag
      owner_.pitchEditor->startMultiNoteDrag(selectedNotes, worldY, note);
      armAudition();
    }
    else
    {
      // A click selects the note alone, as in Cubase (the user, 2026-12-02:
      // a click only played it, one note could only be selected with a
      // box); a drag moves its pitch as before.
      project->deselectAllNotes();
      note->setSelected(true);
      if (owner_.onNoteSelected)
        owner_.onNoteSelected(note);
      startSingleNoteDrag(note, worldY, false);
    }

    owner_.repaint();
  }
  else if (const int breath = owner_.findBreathAt(worldX, worldY); breath >= 0)
  {
    // A breath note: drag its level. It is not selected, and the note
    // selection stays as it is, as for a handle.
    owner_.beginBreathDrag(breath, worldY);
  }
  else
  {
    // Clicked on empty area - start box selection (adding to the
    // selection with Cmd)
    boxBaseSelection.clear();
    if (addToSelection)
      boxBaseSelection = project->getSelectedNotes();
    else
      project->deselectAllNotes();
    owner_.updatePitchToolHandlesFromSelection();
    owner_.boxSelector->startSelection(worldX, worldY);
    owner_.repaint();
  }

  return true;
}

void SelectHandler::startSingleNoteDrag(Note *note, float worldY, bool fine)
{
  auto *project = owner_.project;
  if (!project || !note)
    return;
  // Edit the note without changing the box selection.
  // Capture delta slice from global dense deltaPitch for this note
  auto &audioData = project->getAudioData();
  int startFrame = note->getStartFrame();
  int endFrame = note->getEndFrame();
  int numFrames = endFrame - startFrame;

  std::vector<float> delta(numFrames, 0.0f);
  for (int i = 0; i < numFrames; ++i)
  {
    int globalFrame = startFrame + i;
    if (globalFrame >= 0 &&
        globalFrame <
            static_cast<int>(audioData.deltaPitch.size()))
      delta[i] =
          audioData.deltaPitch[static_cast<size_t>(globalFrame)];
  }
  note->setDeltaPitch(std::move(delta));

  // Start single note dragging
  isDragging = true;
  draggedNote = note;
  owner_.updatePitchToolHandlesFromSelection();
  dragStartY = worldY;
  originalPitchOffset = note->getPitchOffset();
  originalMidiNote = note->getMidiNote();

  // Save boundary F0 values and original F0 for undo
  int f0Size = static_cast<int>(audioData.f0.size());

  boundaryF0Start = (startFrame > 0 && startFrame - 1 < f0Size)
                        ? audioData.f0[startFrame - 1]
                        : 0.0f;
  boundaryF0End =
      (endFrame < f0Size) ? audioData.f0[endFrame] : 0.0f;

  // Save original F0 values for undo
  originalF0Values.clear();
  for (int i = startFrame; i < endFrame && i < f0Size; ++i)
    originalF0Values.push_back(audioData.f0[i]);

  fineDrag = fine;

  prepareDragBasePreview();
  armAudition();
}

bool SelectHandler::mouseDrag(const juce::MouseEvent &e, float worldX,
                              float worldY)
{
  auto *project = owner_.project;
  if (!project)
    return false;

  const auto now = juce::Time::currentTimeMillis();
  const bool shouldRepaint =
      (now - owner_.lastDragRepaintTime) >=
      PianoRollComponent::minDragRepaintInterval;

  if (owner_.isDraggingBreaths())
  {
    juce::ignoreUnused(e);
    owner_.dragBreaths(worldY);
    return true;
  }

  if (isResizingNote)
  {
    Note *note = resizedNoteRef.get();
    if (!note || !owner_.coordMapper || !owner_.noteSplitter)
    {
      cancel();
      return false;
    }

    const double timelineSec = owner_.coordMapper->xToTime(worldX);
    // With Snap on (J) the edge goes to the grid line nearest the pointer,
    // as an anchor of the timing tool does (2026-12-04, the user: "開啟
    // snap 時卻沒有黏在格線上"); the notes next to it still stop it.
    const double timelineFrame =
        owner_.snapWarpFrame(timelineSec * SAMPLE_RATE / HOP_SIZE);
    const auto &audioData = project->getAudioData();
    // The edge goes where the pointer is, between two frames of the
    // recording or not (2026-12-03, the user: "怎麼拖都是這五格" - it went
    // frame by frame, 11.6 ms): the frame nearest, and how far past it.
    const double rawSrcFrame = std::clamp(
        audioData.warpMap.isIdentity()
            ? timelineFrame
            : audioData.warpMap.sourceAt(timelineFrame),
        resizeMinSrcExact, resizeMaxSrcExact);
    const int clampedSrcFrame = std::clamp(
        static_cast<int>(std::lround(rawSrcFrame)),
        resizeMinSrcFrame, resizeMaxSrcFrame);
    const float srcOffset = wholeFrameEdges()
                                ? 0.0f
                                : static_cast<float>(rawSrcFrame - clampedSrcFrame);

    if (clampedSrcFrame != currentResizeSrcFrame ||
        srcOffset != currentResizeSrcOffset)
    {
      currentResizeSrcFrame = clampedSrcFrame;
      currentResizeSrcOffset = srcOffset;
      const bool left = activeResizeEdge == ResizeEdge::Left;
      const int newSrcStart =
          left ? clampedSrcFrame : originalResizedNote.getSrcStartFrame();
      const int newSrcEnd =
          left ? originalResizedNote.getSrcEndFrame() : clampedSrcFrame;
      const float newSrcStartOffset =
          left ? srcOffset : originalResizedNote.getSrcStartOffset();
      const float newSrcEndOffset =
          left ? originalResizedNote.getSrcEndOffset() : srcOffset;

      restoreResizeInitialNotes();
      note = resizedNoteRef.get();
      if (!note)
      {
        cancel();
        return false;
      }

      if (newSrcStart == originalResizedNote.getSrcStartFrame() &&
          newSrcEnd == originalResizedNote.getSrcEndFrame() &&
          newSrcStartOffset == originalResizedNote.getSrcStartOffset() &&
          newSrcEndOffset == originalResizedNote.getSrcEndOffset())
      {
        PitchCurveProcessor::rebuildBaseFromNotes(*project);
      }
      else
      {
        owner_.noteSplitter->previewResizeNote(
            note, originalResizedNote, newSrcStart, newSrcEnd,
            newSrcStartOffset, newSrcEndOffset);
      }
      owner_.invalidateBasePitchCache();
      owner_.updatePitchToolHandlesFromSelection();
      if (owner_.onPitchEdited)
        owner_.onPitchEdited();
      if (shouldRepaint)
      {
        owner_.repaint();
        owner_.lastDragRepaintTime = now;
      }
    }
    return true;
  }

  // Pitch tool drag
  if (owner_.pitchToolController &&
      owner_.pitchToolController->isDragging())
  {
    juce::MouseEvent adjustedEvent =
        e.withNewPosition(juce::Point<float>(worldX, worldY));
    auto selectedNotes = owner_.getSelectedNotes();
    if (owner_.pitchToolController->mouseDrag(
            adjustedEvent, selectedNotes, *owner_.coordMapper))
    {
      owner_.updatePitchToolHandlesFromSelection();
      if (owner_.onPitchEdited)
        owner_.onPitchEdited();
      if (shouldRepaint)
      {
        owner_.repaint();
        owner_.lastDragRepaintTime = now;
      }
      return true;
    }
  }

  // Delta scale drag
  if (isDeltaScaleDragging)
  {
    float deltaY = deltaScaleDragStartY - worldY;
    float newFactor =
        juce::jlimit(0.0f, 4.0f, 1.0f + deltaY * 0.01f);

    if (std::abs(newFactor - deltaScaleFactor) > 0.0001f)
    {
      deltaScaleFactor = newFactor;
      auto &audioData = project->getAudioData();

      for (auto &edit : deltaScaleEdits)
      {
        if (edit.idx < 0 ||
            edit.idx >=
                static_cast<int>(audioData.deltaPitch.size()))
          continue;

        const float newDelta = edit.oldDelta * deltaScaleFactor;
        edit.newDelta = newDelta;
        audioData.deltaPitch[static_cast<size_t>(edit.idx)] =
            newDelta;

        float newF0 = edit.oldF0;
        if (!edit.oldVoiced)
        {
          newF0 = 0.0f;
        }
        else
        {
          float baseMidi = 0.0f;
          bool hasBase = false;
          if (edit.idx >= 0 &&
              edit.idx <
                  static_cast<int>(audioData.basePitch.size()))
          {
            baseMidi =
                audioData.basePitch[static_cast<size_t>(edit.idx)];
            hasBase = true;
          }
          else if (edit.oldF0 > 0.0f)
          {
            baseMidi = freqToMidi(edit.oldF0) - edit.oldDelta;
            hasBase = true;
          }
          if (hasBase)
            newF0 = midiToFreq(baseMidi + newDelta);
        }

        if (edit.idx < static_cast<int>(audioData.f0.size()))
          audioData.f0[static_cast<size_t>(edit.idx)] = newF0;
        edit.newF0 = newF0;
      }
    }

    if (shouldRepaint)
    {
      owner_.repaint();
      owner_.lastDragRepaintTime = now;
    }
    return true;
  }

  // Delta offset drag
  if (isDeltaOffsetDragging)
  {
    deltaOffsetSemitones =
        (deltaOffsetDragStartY - worldY) / owner_.pixelsPerSemitone;
    auto &audioData = project->getAudioData();

    for (auto &edit : deltaOffsetEdits)
    {
      if (edit.idx < 0 ||
          edit.idx >=
              static_cast<int>(audioData.deltaPitch.size()))
        continue;

      const float newDelta = edit.oldDelta + deltaOffsetSemitones;
      edit.newDelta = newDelta;
      audioData.deltaPitch[static_cast<size_t>(edit.idx)] = newDelta;

      float newF0 = edit.oldF0;
      if (!edit.oldVoiced)
      {
        newF0 = 0.0f;
      }
      else
      {
        float baseMidi = 0.0f;
        bool hasBase = false;
        if (edit.idx >= 0 &&
            edit.idx <
                static_cast<int>(audioData.basePitch.size()))
        {
          baseMidi =
              audioData.basePitch[static_cast<size_t>(edit.idx)];
          hasBase = true;
        }
        else if (edit.oldF0 > 0.0f)
        {
          baseMidi = freqToMidi(edit.oldF0) - edit.oldDelta;
          hasBase = true;
        }
        if (hasBase)
          newF0 = midiToFreq(baseMidi + newDelta);
      }

      if (edit.idx < static_cast<int>(audioData.f0.size()))
        audioData.f0[static_cast<size_t>(edit.idx)] = newF0;
      edit.newF0 = newF0;
    }

    if (shouldRepaint)
    {
      owner_.repaint();
      owner_.lastDragRepaintTime = now;
    }
    return true;
  }

  // Box selection
  if (owner_.boxSelector->isSelecting())
  {
    owner_.boxSelector->updateSelection(worldX, worldY);
    project->deselectAllNotes();
    for (auto *kept : boxBaseSelection)
      kept->setSelected(true);
    auto notesInRect = owner_.boxSelector->getNotesInRect(
        project, owner_.coordMapper.get());
    for (auto *note : notesInRect)
      note->setSelected(true);

    if (shouldRepaint)
    {
      owner_.repaint();
      owner_.lastDragRepaintTime = now;
    }
    return true;
  }

  // Multi-note drag
  if (owner_.pitchEditor->isDraggingMultiNotes())
  {
    owner_.pitchEditor->updateMultiNoteDrag(worldX, worldY,
                                            e.mods.isAltDown());
    if (auto *note = owner_.pitchEditor->getHoveredMultiDragNote())
      auditionIfDue(&e, note);
    else if (!owner_.pitchEditor->getDraggedNotes().empty())
      auditionIfDue(&e, owner_.pitchEditor->getDraggedNotes().front());
    owner_.updatePitchToolHandlesFromSelection();
    if (shouldRepaint)
    {
      owner_.repaint();
      owner_.lastDragRepaintTime = now;
    }
    return true;
  }

  // Single note drag
  if (isDragging && draggedNote)
  {
    float deltaY = dragStartY - worldY;
    float deltaSemitones = deltaY / owner_.pixelsPerSemitone;
    if (fineDrag)
      deltaSemitones = ScaleUtils::finePitchDragOffset(
          deltaY, originalMidiNote, project->getPitchReferenceHz());
    else if (owner_.snapToSemitoneDrag != e.mods.isAltDown())
      deltaSemitones = owner_.pitchEditor->getSnappedDragOffset(
          deltaSemitones, originalMidiNote, draggedNote);

    draggedNote->setPitchOffset(deltaSemitones);
    draggedNote->markDirty();
    applyDragBasePreview(deltaSemitones);
    auditionIfDue(&e, draggedNote);

    // Update handle positions to follow notes during drag
    owner_.updatePitchToolHandlesFromSelection();

    if (shouldRepaint)
    {
      owner_.repaint();
      owner_.lastDragRepaintTime = now;
    }
    return true;
  }

  return false;
}

bool SelectHandler::mouseUp(const juce::MouseEvent &e, float worldX,
                            float worldY)
{
  endAudition();
  auto *project = owner_.project;
  if (!project)
    return false;

  if (owner_.isDraggingBreaths())
  {
    owner_.releaseBreaths();
    return true;
  }

  if (isResizingNote)
  {
    restoreResizeInitialNotes();
    Note *note = resizedNoteRef.get();
    const bool left = activeResizeEdge == ResizeEdge::Left;
    const int newSrcStart =
        left ? currentResizeSrcFrame : originalResizedNote.getSrcStartFrame();
    const int newSrcEnd =
        left ? originalResizedNote.getSrcEndFrame() : currentResizeSrcFrame;
    const float newSrcStartOffset =
        left ? currentResizeSrcOffset : originalResizedNote.getSrcStartOffset();
    const float newSrcEndOffset =
        left ? originalResizedNote.getSrcEndOffset() : currentResizeSrcOffset;
    const bool changed =
        note && owner_.noteSplitter &&
        (newSrcStart != originalResizedNote.getSrcStartFrame() ||
         newSrcEnd != originalResizedNote.getSrcEndFrame() ||
         newSrcStartOffset != originalResizedNote.getSrcStartOffset() ||
         newSrcEndOffset != originalResizedNote.getSrcEndOffset());
    const bool needsResynthesis =
        !originalResizedNote.isNeutralForOriginalWaveform() ||
        originalResizedNote.hasRenderedEdit() ||
        std::abs(project->getFormantShift()) > 0.001f;

    if (changed)
    {
      owner_.noteSplitter->commitResizeNote(
          note, originalResizedNote, newSrcStart, newSrcEnd,
          newSrcStartOffset, newSrcEndOffset);
      owner_.invalidateBasePitchCache();
      if (owner_.onPitchEdited)
        owner_.onPitchEdited();
      if (needsResynthesis && owner_.onPitchEditFinished)
        owner_.onPitchEditFinished();
    }
    else
    {
      restoreResizeInitialNotes(/*rebuildBase=*/true);
    }

    isResizingNote = false;
    resizeInitialNotes.clear();
    resizedNoteRef = {};
    activeResizeEdge = ResizeEdge::None;
    owner_.updatePitchToolHandlesFromSelection();
    owner_.repaint();
    return true;
  }

  // Pitch tool mouseUp
  if (owner_.pitchToolController &&
      owner_.pitchToolController->isDragging())
  {
    const auto handleType = owner_.pitchToolController->getActiveHandleType();
    // Gain-only edits change the rendered audio directly: nothing to render.
    const bool amplitudeEdit =
        handleType == PitchToolHandles::HandleType::Amplitude ||
        handleType == PitchToolHandles::HandleType::SibilantBalance;
    // A green square (the stretch kept as recorded by hand) goes through
    // the history like a choice of the synthesis menu, which refreshes and
    // renders by itself (PianoRollComponent::applyRestoreAction).
    const bool keepEdit = PitchToolController::isKeepHandle(handleType);
    owner_.pitchToolController->mouseUp(e, owner_.undoManager,
                                        nullptr);
    owner_.updatePitchToolHandlesFromSelection();
    if (!keepEdit && owner_.onPitchEdited)
      owner_.onPitchEdited();
    if (!amplitudeEdit && !keepEdit && owner_.onPitchEditFinished)
      owner_.onPitchEditFinished();
    owner_.repaint();
    return true;
  }

  // Delta scale commit
  if (isDeltaScaleDragging)
  {
    const bool hasChange =
        std::abs(deltaScaleFactor - 1.0f) >= 0.001f;
    auto &audioData = project->getAudioData();

    if (!hasChange)
    {
      // No meaningful change: restore global arrays from captured old values
      for (const auto &edit : deltaScaleEdits)
      {
        if (edit.idx >= 0 &&
            edit.idx <
                static_cast<int>(audioData.deltaPitch.size()))
          audioData.deltaPitch[static_cast<size_t>(edit.idx)] =
              edit.oldDelta;
        if (edit.idx >= 0 &&
            edit.idx < static_cast<int>(audioData.f0.size()))
          audioData.f0[static_cast<size_t>(edit.idx)] = edit.oldF0;
      }
    }
    else if (!deltaScaleTargetNotes.empty())
    {
      // Capture old per-note params BEFORE updating
      std::vector<TransformParams> oldParams;
      oldParams.reserve(deltaScaleTargetNotes.size());
      for (auto *note : deltaScaleTargetNotes)
        oldParams.push_back(note ? TransformParams::fromNote(*note) : TransformParams{});

      // Update per-note deltaScale/deltaOffset
      for (auto *note : deltaScaleTargetNotes)
      {
        if (!note)
          continue;
        note->setDeltaScale(note->getDeltaScale() * deltaScaleFactor);
        note->setDeltaOffset(note->getDeltaOffset() * deltaScaleFactor);
        note->markDirty();
      }

      // Rebuild global arrays from per-note data (ensures consistency)
      PitchCurveProcessor::rebuildBaseFromNotes(*project);

      // Capture new per-note params AFTER updating
      std::vector<TransformParams> newParams;
      newParams.reserve(deltaScaleTargetNotes.size());
      for (auto *note : deltaScaleTargetNotes)
        newParams.push_back(note ? TransformParams::fromNote(*note) : TransformParams{});

      // Set dirty range for synthesis (the same range its undo marks)
      {
        int dirtyStart = std::numeric_limits<int>::max();
        int dirtyEnd = std::numeric_limits<int>::min();
        for (const auto *note : deltaScaleTargetNotes)
        {
          if (!note)
            continue;
          dirtyStart = std::min(dirtyStart, note->getStartFrame());
          dirtyEnd = std::max(dirtyEnd, note->getEndFrame());
        }
        project->markNoteEditDirtyRange(dirtyStart, dirtyEnd);
      }

      // Create undo action using PitchToolAction (saves per-note params)
      if (owner_.undoManager)
      {
        auto action = std::make_unique<PitchToolAction>(
            project, deltaScaleTargetNotes, oldParams, newParams,
            nullptr);
        owner_.undoManager->addAction(std::move(action));
      }

      if (owner_.onPitchEdited)
        owner_.onPitchEdited();
      if (owner_.onPitchEditFinished)
        owner_.onPitchEditFinished();
    }

    isDeltaScaleDragging = false;
    deltaScaleDragStartY = 0.0f;
    deltaScaleFactor = 1.0f;
    deltaScaleMinFrame = std::numeric_limits<int>::max();
    deltaScaleMaxFrame = std::numeric_limits<int>::min();
    deltaScaleTargetNotes.clear();
    deltaScaleEdits.clear();
    owner_.repaint();
    return true;
  }

  // Delta offset commit
  if (isDeltaOffsetDragging)
  {
    const bool hasChange =
        std::abs(deltaOffsetSemitones) >= 0.001f;
    auto &audioData = project->getAudioData();

    if (!hasChange)
    {
      // No meaningful change: restore global arrays from captured old values
      for (const auto &edit : deltaOffsetEdits)
      {
        if (edit.idx >= 0 &&
            edit.idx <
                static_cast<int>(audioData.deltaPitch.size()))
          audioData.deltaPitch[static_cast<size_t>(edit.idx)] =
              edit.oldDelta;
        if (edit.idx >= 0 &&
            edit.idx < static_cast<int>(audioData.f0.size()))
          audioData.f0[static_cast<size_t>(edit.idx)] = edit.oldF0;
      }
    }
    else if (!deltaOffsetTargetNotes.empty())
    {
      // Capture old per-note params BEFORE updating
      std::vector<TransformParams> oldParams;
      oldParams.reserve(deltaOffsetTargetNotes.size());
      for (auto *note : deltaOffsetTargetNotes)
        oldParams.push_back(note ? TransformParams::fromNote(*note) : TransformParams{});

      // Update per-note deltaOffset
      for (auto *note : deltaOffsetTargetNotes)
      {
        if (!note)
          continue;
        note->setDeltaOffset(note->getDeltaOffset() + deltaOffsetSemitones);
        note->markDirty();
      }

      // Rebuild global arrays from per-note data (ensures consistency)
      PitchCurveProcessor::rebuildBaseFromNotes(*project);

      // Capture new per-note params AFTER updating
      std::vector<TransformParams> newParams;
      newParams.reserve(deltaOffsetTargetNotes.size());
      for (auto *note : deltaOffsetTargetNotes)
        newParams.push_back(note ? TransformParams::fromNote(*note) : TransformParams{});

      // Set dirty range for synthesis (the same range its undo marks)
      {
        int dirtyStart = std::numeric_limits<int>::max();
        int dirtyEnd = std::numeric_limits<int>::min();
        for (const auto *note : deltaOffsetTargetNotes)
        {
          if (!note)
            continue;
          dirtyStart = std::min(dirtyStart, note->getStartFrame());
          dirtyEnd = std::max(dirtyEnd, note->getEndFrame());
        }
        project->markNoteEditDirtyRange(dirtyStart, dirtyEnd);
      }

      // Create undo action using PitchToolAction (saves per-note params)
      if (owner_.undoManager)
      {
        auto action = std::make_unique<PitchToolAction>(
            project, deltaOffsetTargetNotes, oldParams, newParams,
            nullptr);
        owner_.undoManager->addAction(std::move(action));
      }

      if (owner_.onPitchEdited)
        owner_.onPitchEdited();
      if (owner_.onPitchEditFinished)
        owner_.onPitchEditFinished();
    }

    isDeltaOffsetDragging = false;
    deltaOffsetDragStartY = 0.0f;
    deltaOffsetSemitones = 0.0f;
    deltaOffsetMinFrame = std::numeric_limits<int>::max();
    deltaOffsetMaxFrame = std::numeric_limits<int>::min();
    deltaOffsetTargetNotes.clear();
    deltaOffsetEdits.clear();
    owner_.repaint();
    return true;
  }

  // Box selection end
  if (owner_.boxSelector->isSelecting())
  {
    auto notesInRect = owner_.boxSelector->getNotesInRect(
        project, owner_.coordMapper.get());
    for (auto *note : notesInRect)
    {
      note->setSelected(true);
    }
    owner_.boxSelector->endSelection();
    boxBaseSelection.clear();
    owner_.updatePitchToolHandlesFromSelection();
    owner_.repaint();
    return true;
  }

  // Multi-note drag end
  if (owner_.pitchEditor->isDraggingMultiNotes())
  {
    owner_.pitchEditor->endMultiNoteDrag();
    if (owner_.onNoteDragAuditionFinished)
      owner_.onNoteDragAuditionFinished();
    owner_.repaint();
    return true;
  }

  // Single note drag end
  if (isDragging && draggedNote)
  {
    float newOffset = draggedNote->getPitchOffset();

    // Check if there was any meaningful change
    constexpr float CHANGE_THRESHOLD = 0.001f;
    bool hasChange = std::abs(newOffset) >= CHANGE_THRESHOLD;

    if (hasChange)
    {
      int startFrame = draggedNote->getStartFrame();
      int endFrame = draggedNote->getEndFrame();
      auto &audioData = project->getAudioData();
      int f0Size = static_cast<int>(audioData.f0.size());

      // Update note's midiNote with final offset
      const float finalMidiNote = originalMidiNote + newOffset;
      draggedNote->setMidiNote(finalMidiNote);
      draggedNote->setPitchOffset(0.0f);
      // Dirty as well (see PitchEditor::endMultiNoteDrag): the render must
      // anchor on this note, not on the whole edited pitch range.
      draggedNote->markDirty();
      draggedNote->markSynthDirty();

      // Rebuild base pitch curve and F0
      PitchCurveProcessor::rebuildBaseFromNotes(*project);
      owner_.invalidateBasePitchCache();

      // Mark dirty range for synthesis
      project->markNoteEditDirtyRange(startFrame, endFrame);

      // Create undo action
      if (owner_.undoManager)
      {
        std::vector<F0FrameEdit> f0Edits;
        for (int i = startFrame; i < endFrame && i < f0Size; ++i)
        {
          int localIdx = i - startFrame;
          F0FrameEdit edit;
          edit.idx = i;
          edit.oldF0 =
              (localIdx <
               static_cast<int>(originalF0Values.size()))
                  ? originalF0Values[localIdx]
                  : 0.0f;
          edit.newF0 = audioData.f0[static_cast<size_t>(i)];
          f0Edits.push_back(edit);
        }
        const int capturedStart = startFrame;
        const int capturedEnd = endFrame;
        auto *projectPtr = project;
        auto action = std::make_unique<NotePitchDragAction>(
            draggedNote, &audioData.f0, originalMidiNote,
            finalMidiNote, std::move(f0Edits),
            [projectPtr, capturedStart, capturedEnd](Note *n)
            {
              if (projectPtr)
              {
                PitchCurveProcessor::rebuildBaseFromNotes(
                    *projectPtr);
                projectPtr->markNoteEditDirtyRange(capturedStart,
                                                   capturedEnd);
                if (n)
                {
                  n->markSynthDirty();
                }
              }
            });
        owner_.undoManager->addAction(std::move(action));
      }

      if (owner_.onPitchEdited)
        owner_.onPitchEdited();
      owner_.repaint();
      if (owner_.onPitchEditFinished)
        owner_.onPitchEditFinished();
    }
    else
    {
      // No meaningful change: reset and repaint
      restoreDragBasePreview();
      draggedNote->setPitchOffset(0.0f);
      owner_.repaint();
    }
  }

  isDragging = false;
  fineDrag = false;
  draggedNote = nullptr;
  owner_.updatePitchToolHandlesFromSelection();
  if (owner_.onNoteDragAuditionFinished)
    owner_.onNoteDragAuditionFinished();
  dragPreviewStartFrame = -1;
  dragPreviewEndFrame = -1;
  dragPreviewWeights.clear();
  dragBasePitchSnapshot.clear();
  dragF0Snapshot.clear();
  return true;
}

std::pair<Note *, SelectHandler::ResizeEdge>
SelectHandler::findResizeEdgeAt(float worldX, float worldY) const
{
  if (!owner_.project || !owner_.coordMapper)
    return {nullptr, ResizeEdge::None};

  if (owner_.pitchToolHandles &&
      owner_.pitchToolHandles->hitTest(worldX, worldY) >= 0)
    return {nullptr, ResizeEdge::None};

  Note *bestNote = nullptr;
  ResizeEdge bestEdge = ResizeEdge::None;
  float bestDist = std::numeric_limits<float>::max();
  float bestBoundaryX = 0.0f;

  const float noteH = owner_.pixelsPerSemitone;
  constexpr float outsideMargin = 3.0f;

  for (auto &note : owner_.project->getNotes())
  {
    if (note.isRest())
      continue;

    const float noteX =
        owner_.coordMapper->timeToX(framesToSeconds(note.getEdgeStartFrame()));
    const float noteEndX =
        owner_.coordMapper->timeToX(framesToSeconds(note.getEdgeEndFrame()));
    const float noteW = noteEndX - noteX;
    const float noteY =
        owner_.coordMapper->midiToY(note.getAdjustedMidiNote());

    if (worldY < noteY || worldY >= noteY + noteH)
      continue;

    const float insideMargin =
        std::min(6.0f, std::max(2.0f, noteW * 0.25f));

    auto considerCandidate = [&](ResizeEdge edge, float boundaryX)
    {
      const float dist = std::abs(worldX - boundaryX);
      if (dist < bestDist - 0.001f)
      {
        bestNote = &note;
        bestEdge = edge;
        bestDist = dist;
        bestBoundaryX = boundaryX;
        return;
      }
      if (std::abs(dist - bestDist) <= 0.001f &&
          std::abs(boundaryX - bestBoundaryX) <= 0.5f)
      {
        // At touching boundaries, prefer the left note's right edge before the
        // boundary line and the right note's left edge at or past it.
        const bool preferCandidate =
            (worldX < boundaryX && edge == ResizeEdge::Right) ||
            (worldX >= boundaryX && edge == ResizeEdge::Left);
        if (preferCandidate)
        {
          bestNote = &note;
          bestEdge = edge;
          bestDist = dist;
          bestBoundaryX = boundaryX;
        }
      }
    };

    if (worldX >= noteX - outsideMargin && worldX <= noteX + insideMargin)
      considerCandidate(ResizeEdge::Left, noteX);
    if (worldX >= noteEndX - insideMargin && worldX <= noteEndX + outsideMargin)
      considerCandidate(ResizeEdge::Right, noteEndX);
  }

  return {bestNote, bestEdge};
}

bool SelectHandler::hitsResizeEdge(float worldX, float worldY) const
{
  return findResizeEdgeAt(worldX, worldY).second != ResizeEdge::None;
}

void SelectHandler::mouseMove(const juce::MouseEvent &e, float worldX,
                              float worldY)
{
  // Pitch tool handle hover
  const bool inCanvas = e.y >= PianoRollComponent::headerHeight &&
                        e.x >= PianoRollComponent::pianoKeysWidth;
  if (owner_.pitchToolHandles && !owner_.pitchToolHandles->isEmpty() && inCanvas)
  {
    int hitIndex = owner_.pitchToolHandles->hitTest(worldX, worldY);
    if (hitIndex != owner_.hoveredPitchToolHandle)
    {
      owner_.hoveredPitchToolHandle = hitIndex;
      owner_.pitchToolHandles->setHoveredHandleIndex(hitIndex);
      owner_.repaint();
    }
  }
  else if (owner_.hoveredPitchToolHandle != -1)
  {
    owner_.hoveredPitchToolHandle = -1;
    if (owner_.pitchToolHandles)
      owner_.pitchToolHandles->setHoveredHandleIndex(-1);
    owner_.repaint();
  }

  Note *edgeNote = nullptr;
  ResizeEdge edge = ResizeEdge::None;
  if (inCanvas && !isResizingNote && owner_.hoveredPitchToolHandle < 0)
  {
    const auto [hitNote, hitEdge] = findResizeEdgeAt(worldX, worldY);
    edgeNote = hitNote;
    edge = hitEdge;
  }

  if (edgeNote != hoveredEdgeNote || edge != hoveredEdge)
  {
    hoveredEdgeNote = edgeNote;
    hoveredEdge = edge;
    owner_.repaint();
  }
}

void SelectHandler::mouseDoubleClick(const juce::MouseEvent &e,
                                     float worldX, float worldY)
{
  auto *project = owner_.project;
  if (!project)
    return;

  // A green square (the stretch kept as recorded by hand) is dragged, not
  // double-clicked: the click stops here, short of the note under it (a
  // double-click on a note moves its pitch).
  if (owner_.pitchToolHandles)
  {
    const int hitIndex = owner_.pitchToolHandles->hitTest(worldX, worldY);
    if (hitIndex >= 0 && PitchToolController::isKeepHandle(
                             owner_.pitchToolHandles->getHandle(hitIndex).type))
      return;
  }

  // Sibilant balance, as in Melodyne: double-click mutes the sibilants
  // (-100%); double-click again restores the note (0%). It acts on the
  // handle's note, or the whole selection when that note is in it.
  if (owner_.pitchToolHandles)
  {
    const int hitIndex = owner_.pitchToolHandles->hitTest(worldX, worldY);
    if (hitIndex >= 0 &&
        owner_.pitchToolHandles->getHandle(hitIndex).type ==
            PitchToolHandles::HandleType::SibilantBalance)
    {
      Note *handleNote = owner_.pitchToolHandles->getHandle(hitIndex).note;
      auto targets = project->getSelectedNotes();
      if (handleNote &&
          std::find(targets.begin(), targets.end(), handleNote) == targets.end())
        targets = {handleNote};
      if (targets.empty())
        return;
      const bool allMuted = std::all_of(
          targets.begin(), targets.end(), [](const Note *note)
          { return !note || note->getSibilantBalance() <= -1.0f; });
      std::vector<float> volumes, before, after;
      for (const auto *note : targets)
      {
        volumes.push_back(note ? note->getVolumeDb() : 0.0f);
        before.push_back(note ? note->getSibilantBalance() : 0.0f);
        after.push_back(allMuted ? 0.0f : -1.0f);
      }
      if (before != after)
      {
        auto action = gainedit::noteGains(
            *project, targets, volumes, volumes, before, after,
            owner_.pitchToolController
                ? owner_.pitchToolController->onAmplitudeEdited
                : std::function<void()>{},
            "Change Sibilant Balance");
        action->redo();
        if (owner_.undoManager)
          owner_.undoManager->addAction(std::move(action));
      }
      owner_.updatePitchToolHandlesFromSelection();
      owner_.repaint();
      return;
    }
  }

  // Fine pitch: double-click puts the note back on its nearest semitone
  // (0 cents). It acts on the handle's note, or the whole selection when that
  // note is in it.
  if (owner_.pitchToolHandles)
  {
    const int hitIndex = owner_.pitchToolHandles->hitTest(worldX, worldY);
    if (hitIndex >= 0 &&
        owner_.pitchToolHandles->getHandle(hitIndex).type ==
            PitchToolHandles::HandleType::FinePitch)
    {
      Note *handleNote = owner_.pitchToolHandles->getHandle(hitIndex).note;
      auto targets = project->getSelectedNotes();
      if (handleNote &&
          std::find(targets.begin(), targets.end(), handleNote) == targets.end())
        targets = {handleNote};
      std::vector<Note *> notesToSnap;
      std::vector<float> oldMidis, oldOffsets, newMidis;
      for (auto *note : targets)
      {
        if (!note || note->isRest())
          continue;
        const float pitch = note->getAdjustedMidiNote();
        const float snapped = ScaleUtils::snapMidiToSemitone(
            pitch, project->getPitchReferenceHz());
        if (std::abs(snapped - pitch) <= 0.001f)
          continue;
        notesToSnap.push_back(note);
        oldMidis.push_back(note->getMidiNote());
        oldOffsets.push_back(note->getPitchOffset());
        newMidis.push_back(snapped);
      }
      if (!notesToSnap.empty())
      {
        if (owner_.undoManager)
          owner_.undoManager->addAction(
              std::make_unique<MultiNoteSnapToSemitoneAction>(
                  notesToSnap, oldMidis, oldOffsets, newMidis,
                  [project](const std::vector<Note *> &notes)
                  { rebuildProjectForNotes(project, notes); }));
        for (size_t i = 0; i < notesToSnap.size(); ++i)
        {
          notesToSnap[i]->setMidiNote(newMidis[i]);
          notesToSnap[i]->setPitchOffset(0.0f);
          notesToSnap[i]->markDirty();
        }
        rebuildAndNotify();
      }
      owner_.updatePitchToolHandlesFromSelection();
      owner_.repaint();
      return;
    }
  }

  // A breath note: double-click resets its level.
  if (!owner_.findNoteAt(worldX, worldY))
    if (const int breath = owner_.findBreathAt(worldX, worldY); breath >= 0)
    {
      owner_.resetBreathLevel(breath);
      return;
    }

  // Check if double-clicking on a pitch tool handle
  if (owner_.pitchToolHandles &&
      !project->getSelectedNotes().empty())
  {
    int hitIndex =
        owner_.pitchToolHandles->hitTest(worldX, worldY);
    if (hitIndex >= 0)
    {
      const auto &handle =
          owner_.pitchToolHandles->getHandle(hitIndex);

      // SmoothLeft/SmoothRight: Toggle smoothing (moved from mouseMove bug fix)
      if (handle.type ==
              PitchToolHandles::HandleType::SmoothLeft ||
          handle.type ==
              PitchToolHandles::HandleType::SmoothRight)
      {
        auto selectedNotes = project->getSelectedNotes();
        if (!selectedNotes.empty())
        {

          // Capture old params
          std::vector<TransformParams> oldParams;
          oldParams.reserve(selectedNotes.size());
          for (auto *note : selectedNotes)
          {
            if (note)
              oldParams.push_back(TransformParams::fromNote(*note));
            else
              oldParams.emplace_back();
          }

          // Apply toggle
          for (auto *note : selectedNotes)
          {
            if (!note)
              continue;
            if (handle.type ==
                PitchToolHandles::HandleType::SmoothLeft)
            {
              int current = note->getSmoothLeftFrames();
              note->setSmoothLeftFrames(
                  current != 0 ? 0 : 1);
            }
            else
            {
              int current = note->getSmoothRightFrames();
              note->setSmoothRightFrames(
                  current != 0 ? 0 : 1);
            }
            note->markDirty();
          }

          // Capture new params
          std::vector<TransformParams> newParams;
          newParams.reserve(selectedNotes.size());
          for (auto *note : selectedNotes)
          {
            if (note)
              newParams.push_back(TransformParams::fromNote(*note));
            else
              newParams.emplace_back();
          }

          // Register undo
          if (owner_.undoManager)
          {
            auto action = std::make_unique<PitchToolAction>(
                project, selectedNotes, oldParams, newParams,
                nullptr);
            owner_.undoManager->addAction(std::move(action));
          }

          // Rebuild and update
          PitchCurveProcessor::rebuildBaseFromNotes(*project);

          // Mark dirty range
          int minFrame = std::numeric_limits<int>::max();
          int maxFrame = std::numeric_limits<int>::min();
          for (const auto *note : selectedNotes)
          {
            if (note)
            {
              minFrame =
                  std::min(minFrame, note->getStartFrame());
              maxFrame =
                  std::max(maxFrame, note->getEndFrame());
            }
          }
          project->markNoteEditDirtyRange(minFrame, maxFrame);

          owner_.updatePitchToolHandlesFromSelection();
          if (owner_.onPitchEdited)
            owner_.onPitchEdited();
          if (owner_.onPitchEditFinished)
            owner_.onPitchEditFinished();
          owner_.repaint();
          return;
        }
      }

      // Vibrato/drift: toggle between 0% and 100% (original).
      if (handle.type ==
          PitchToolHandles::HandleType::Vibrato ||
          handle.type == PitchToolHandles::HandleType::PitchDrift)
      {
        const bool drift = handle.type == PitchToolHandles::HandleType::PitchDrift;
        const auto getter = drift ? &Note::getPitchDrift : &Note::getVibrato;
        const auto setter = drift ? &Note::setPitchDrift : &Note::setVibrato;
        auto selectedNotes = project->getSelectedNotes();

        float currentScale =
            (selectedNotes[0]->*getter)();
        float newScale =
            (std::abs(currentScale - 1.0f) < 0.001f) ? 0.0f : 1.0f;

        if (owner_.undoManager)
        {
          std::vector<float> oldScales;
          std::vector<float> newScales;
          oldScales.reserve(selectedNotes.size());
          newScales.reserve(selectedNotes.size());

          for (auto *note : selectedNotes)
          {
            if (note)
            {
              oldScales.push_back((note->*getter)());
              newScales.push_back(newScale);
            }
          }

          auto action = std::make_unique<MultiNoteFloatPropertyAction>(
              selectedNotes, oldScales, newScales,
              setter, drift ? "Toggle Pitch Drift" : "Toggle Vibrato",
              [project, selectedNotes]()
              { rebuildProjectForNotes(project, selectedNotes); });
          owner_.undoManager->addAction(std::move(action));
        }

        for (auto *note : selectedNotes)
        {
          if (note)
          {
            (note->*setter)(newScale);
            note->markDirty();
          }
        }

        rebuildAndNotify();
        return;
      }

      // TiltLeft: Reset tiltLeft to 0
      if (handle.type ==
          PitchToolHandles::HandleType::TiltLeft)
      {
        auto selectedNotes = project->getSelectedNotes();

        if (owner_.undoManager)
        {
          std::vector<float> oldTilts;
          std::vector<float> oldMidiNotes;
          oldTilts.reserve(selectedNotes.size());
          oldMidiNotes.reserve(selectedNotes.size());

          for (auto *note : selectedNotes)
          {
            if (note)
            {
              oldTilts.push_back(note->getTiltLeft());
              oldMidiNotes.push_back(note->getMidiNote());
            }
          }

          auto action = std::make_unique<TiltResetAction>(
              selectedNotes, TiltResetAction::TiltSide::Left,
              oldTilts, oldMidiNotes,
              [project, selectedNotes]()
              { rebuildProjectForNotes(project, selectedNotes); });
          owner_.undoManager->addAction(std::move(action));
        }

        for (auto *note : selectedNotes)
        {
          if (note)
          {
            const float oldTiltMean =
                note->getTiltMean();
            const float baseline =
                note->getMidiNote() - oldTiltMean;
            note->setTiltLeft(0.0f);
            const float newTiltMean =
                note->getTiltMean();
            note->setMidiNote(baseline + newTiltMean);
            note->markDirty();
          }
        }

        rebuildAndNotify();
        return;
      }

      // TiltRight: Reset tiltRight to 0
      if (handle.type ==
          PitchToolHandles::HandleType::TiltRight)
      {
        auto selectedNotes = project->getSelectedNotes();

        if (owner_.undoManager)
        {
          std::vector<float> oldTilts;
          std::vector<float> oldMidiNotes;
          oldTilts.reserve(selectedNotes.size());
          oldMidiNotes.reserve(selectedNotes.size());

          for (auto *note : selectedNotes)
          {
            if (note)
            {
              oldTilts.push_back(note->getTiltRight());
              oldMidiNotes.push_back(note->getMidiNote());
            }
          }

          auto action = std::make_unique<TiltResetAction>(
              selectedNotes, TiltResetAction::TiltSide::Right,
              oldTilts, oldMidiNotes,
              [project, selectedNotes]()
              { rebuildProjectForNotes(project, selectedNotes); });
          owner_.undoManager->addAction(std::move(action));
        }

        for (auto *note : selectedNotes)
        {
          if (note)
          {
            const float oldTiltMean =
                note->getTiltMean();
            const float baseline =
                note->getMidiNote() - oldTiltMean;
            note->setTiltRight(0.0f);
            const float newTiltMean =
                note->getTiltMean();
            note->setMidiNote(baseline + newTiltMean);
            note->markDirty();
          }
        }

        rebuildAndNotify();
        return;
      }
    }
  }

  // Check if double-clicking on a note
  Note *note = owner_.findNoteAt(worldX, worldY);

  if (note && !note->isRest())
  {
    if (note->isSelected())
    {
      auto selectedNotes = project->getSelectedNotes();
      if (selectedNotes.size() > 1)
      {
        std::vector<Note *> notesToSnap;
        std::vector<float> oldMidis;
        std::vector<float> oldOffsets;
        std::vector<float> newMidis;

        notesToSnap.reserve(selectedNotes.size());
        oldMidis.reserve(selectedNotes.size());
        oldOffsets.reserve(selectedNotes.size());
        newMidis.reserve(selectedNotes.size());

        for (auto *selected : selectedNotes)
        {
          if (!selected || selected->isRest())
            continue;

          float oldMidi = selected->getMidiNote();
          float oldOffset = selected->getPitchOffset();
          float adjustedMidi = oldMidi + oldOffset;
          float snappedMidi = owner_.getDoubleClickSnapTarget(*selected);

          if (std::abs(snappedMidi - adjustedMidi) <= 0.001f)
            continue;

          notesToSnap.push_back(selected);
          oldMidis.push_back(oldMidi);
          oldOffsets.push_back(oldOffset);
          newMidis.push_back(snappedMidi);
        }

        if (!notesToSnap.empty())
        {
          if (owner_.undoManager)
          {
            auto action =
                std::make_unique<MultiNoteSnapToSemitoneAction>(
                    notesToSnap, oldMidis, oldOffsets, newMidis,
                    [project](const std::vector<Note *> &notes)
                    {
                      rebuildProjectForNotes(project, notes);
                    });
            owner_.undoManager->addAction(std::move(action));
          }

          for (size_t i = 0; i < notesToSnap.size(); ++i)
          {
            notesToSnap[i]->setMidiNote(newMidis[i]);
            notesToSnap[i]->setPitchOffset(0.0f);
            notesToSnap[i]->markDirty();
          }

          rebuildAndNotify();
        }
        return;
      }
    }

    // Snap single note pitch
    float oldMidi = note->getMidiNote();
    float oldOffset = note->getPitchOffset();
    float adjustedMidi = oldMidi + oldOffset;
    float snappedMidi = owner_.getDoubleClickSnapTarget(*note);

    if (std::abs(snappedMidi - adjustedMidi) > 0.001f)
    {
      if (owner_.undoManager)
      {
        auto action =
            std::make_unique<NoteSnapToSemitoneAction>(
                note, oldMidi, oldOffset, snappedMidi,
                [project](Note *changedNote)
                { rebuildProjectForNotes(project, {changedNote}); });
        owner_.undoManager->addAction(std::move(action));
      }

      note->setMidiNote(snappedMidi);
      note->setPitchOffset(0.0f);
      note->markDirty();
      rebuildAndNotify();
    }
  }
}

bool SelectHandler::isActive() const
{
  return isDragging || isResizingNote || isDeltaScaleDragging ||
         isDeltaOffsetDragging ||
         (owner_.pitchToolController &&
          owner_.pitchToolController->isDragging()) ||
         owner_.boxSelector->isSelecting() ||
         owner_.pitchEditor->isDraggingMultiNotes();
}

void SelectHandler::armAudition()
{
  auditionArmed = true;
  auditionStarted = false;
  pressedAtMs = juce::Time::getMillisecondCounterHiRes();
  startTimer(kHoldToAuditionMs);
}

void SelectHandler::auditionIfDue(const juce::MouseEvent *drag, const Note *note, bool heldLongEnough)
{
  if (note == nullptr || !owner_.onNoteDragAudition)
    return;
  if (!auditionStarted)
  {
    // The timer's own call is the hold (it may come a moment early).
    const bool held = heldLongEnough ||
                      juce::Time::getMillisecondCounterHiRes() - pressedAtMs >= kHoldToAuditionMs;
    const bool moved = drag != nullptr && drag->position.getDistanceFrom(pressedAt) >= kDragToAuditionPixels;
    if (!auditionArmed || !(held || moved))
      return;
    auditionStarted = true;
    stopTimer();
  }
  owner_.onNoteDragAudition(*note);
}

void SelectHandler::timerCallback()
{
  stopTimer();
  if (!auditionArmed || auditionStarted)
    return;
  // Held without moving: heard now.
  if (isDragging && draggedNote != nullptr)
    auditionIfDue(nullptr, draggedNote, true);
  else if (owner_.pitchEditor->isDraggingMultiNotes())
  {
    if (auto *note = owner_.pitchEditor->getHoveredMultiDragNote())
      auditionIfDue(nullptr, note, true);
    else if (!owner_.pitchEditor->getDraggedNotes().empty())
      auditionIfDue(nullptr, owner_.pitchEditor->getDraggedNotes().front(), true);
  }
}

void SelectHandler::endAudition()
{
  stopTimer();
  auditionArmed = false;
  auditionStarted = false;
}

void SelectHandler::cancel()
{
  endAudition();
  clearEdgeHover();
  if (isResizingNote)
  {
    restoreResizeInitialNotes(/*rebuildBase=*/true);
    isResizingNote = false;
    resizeInitialNotes.clear();
    resizedNoteRef = {};
    activeResizeEdge = ResizeEdge::None;
    owner_.updatePitchToolHandlesFromSelection();
  }
  if (isDragging && draggedNote)
  {
    restoreDragBasePreview();
    draggedNote->setPitchOffset(0.0f);
    isDragging = false;
    fineDrag = false;
    draggedNote = nullptr;
    dragPreviewStartFrame = -1;
    dragPreviewEndFrame = -1;
    dragPreviewWeights.clear();
    dragBasePitchSnapshot.clear();
    dragF0Snapshot.clear();
  }
  if (owner_.onNoteDragAuditionFinished)
    owner_.onNoteDragAuditionFinished();
  if (isDeltaScaleDragging)
  {
    auto *project = owner_.project;
    if (project)
    {
      auto &audioData = project->getAudioData();
      for (const auto &edit : deltaScaleEdits)
      {
        if (edit.idx >= 0 &&
            edit.idx <
                static_cast<int>(audioData.deltaPitch.size()))
          audioData.deltaPitch[static_cast<size_t>(edit.idx)] =
              edit.oldDelta;
        if (edit.idx >= 0 &&
            edit.idx < static_cast<int>(audioData.f0.size()))
          audioData.f0[static_cast<size_t>(edit.idx)] = edit.oldF0;
      }
    }
    isDeltaScaleDragging = false;
    deltaScaleTargetNotes.clear();
    deltaScaleEdits.clear();
  }
  if (isDeltaOffsetDragging)
  {
    auto *project = owner_.project;
    if (project)
    {
      auto &audioData = project->getAudioData();
      for (const auto &edit : deltaOffsetEdits)
      {
        if (edit.idx >= 0 &&
            edit.idx <
                static_cast<int>(audioData.deltaPitch.size()))
          audioData.deltaPitch[static_cast<size_t>(edit.idx)] =
              edit.oldDelta;
        if (edit.idx >= 0 &&
            edit.idx < static_cast<int>(audioData.f0.size()))
          audioData.f0[static_cast<size_t>(edit.idx)] = edit.oldF0;
      }
    }
    isDeltaOffsetDragging = false;
    deltaOffsetTargetNotes.clear();
    deltaOffsetEdits.clear();
  }
  owner_.repaint();
}

// --- Private helpers ---

void SelectHandler::rebuildAndNotify()
{
  PitchCurveProcessor::rebuildBaseFromNotes(*owner_.project);
  if (owner_.onPitchEdited)
    owner_.onPitchEdited();
  if (owner_.onPitchEditFinished)
    owner_.onPitchEditFinished();
  owner_.repaint();
}

bool SelectHandler::initDeltaDrag(
    float worldY,
    bool &isDraggingOut,
    float &dragStartYOut,
    std::vector<Note *> &targetNotesOut,
    std::vector<F0FrameEdit> &editsOut,
    int &minFrameOut,
    int &maxFrameOut)
{

  auto *project = owner_.project;
  if (!project)
    return false;

  isDraggingOut = true;
  dragStartYOut = worldY;
  targetNotesOut.clear();
  editsOut.clear();
  minFrameOut = std::numeric_limits<int>::max();
  maxFrameOut = std::numeric_limits<int>::min();

  auto &audioData = project->getAudioData();
  if (audioData.deltaPitch.size() < audioData.f0.size())
    audioData.deltaPitch.resize(audioData.f0.size(), 0.0f);

  auto selectedNotes = project->getSelectedNotes();
  std::unordered_set<int> seenFrames;
  for (auto *selected : selectedNotes)
  {
    if (!selected || selected->isRest())
      continue;
    targetNotesOut.push_back(selected);

    const int startFrame = std::max(0, selected->getStartFrame());
    const int endFrame = std::min(
        selected->getEndFrame(),
        static_cast<int>(audioData.deltaPitch.size()));
    for (int frame = startFrame; frame < endFrame; ++frame)
    {
      if (!seenFrames.insert(frame).second)
        continue;
      F0FrameEdit edit;
      edit.idx = frame;
      edit.oldDelta =
          audioData.deltaPitch[static_cast<size_t>(frame)];
      if (frame < static_cast<int>(audioData.f0.size()))
        edit.oldF0 = audioData.f0[static_cast<size_t>(frame)];
      if (frame < static_cast<int>(audioData.voicedMask.size()))
        edit.oldVoiced =
            audioData.voicedMask[static_cast<size_t>(frame)];
      else
        edit.oldVoiced = true;
      edit.newVoiced = edit.oldVoiced;
      editsOut.push_back(edit);
      minFrameOut = std::min(minFrameOut, frame);
      maxFrameOut = std::max(maxFrameOut, frame);
    }
  }

  if (editsOut.empty())
  {
    isDraggingOut = false;
    targetNotesOut.clear();
    return false;
  }

  return true;
}

void SelectHandler::prepareDragBasePreview()
{
  auto *project = owner_.project;
  if (!project || !draggedNote)
    return;

  auto &audioData = project->getAudioData();
  if (audioData.basePitch.empty() || audioData.f0.empty())
    return;

  auto range = computeBasePitchPreviewRange(
      project->getNotes(),
      static_cast<int>(audioData.basePitch.size()),
      [this](const Note &note)
      { return &note == draggedNote; });

  if (range.startFrame < 0 ||
      range.endFrame <= range.startFrame || range.weights.empty())
  {
    return;
  }

  dragPreviewStartFrame = range.startFrame;
  dragPreviewEndFrame = range.endFrame;
  dragPreviewWeights = std::move(range.weights);

  const int count = dragPreviewEndFrame - dragPreviewStartFrame;
  dragBasePitchSnapshot.resize(static_cast<size_t>(count));
  dragF0Snapshot.resize(static_cast<size_t>(count));

  for (int i = 0; i < count; ++i)
  {
    const int frame = dragPreviewStartFrame + i;
    dragBasePitchSnapshot[static_cast<size_t>(i)] =
        audioData.basePitch[static_cast<size_t>(frame)];
    dragF0Snapshot[static_cast<size_t>(i)] =
        audioData.f0[static_cast<size_t>(frame)];
  }

  lastDragPitchOffset = 0.0f;
}

void SelectHandler::applyDragBasePreview(float pitchOffsetSemitones)
{
  if (std::abs(pitchOffsetSemitones - lastDragPitchOffset) < 0.0001f)
    return;

  lastDragPitchOffset = pitchOffsetSemitones;
  auto *project = owner_.project;
  if (!project || dragPreviewStartFrame < 0 ||
      dragPreviewEndFrame <= dragPreviewStartFrame ||
      dragPreviewWeights.empty() || dragBasePitchSnapshot.empty())
    return;

  auto &audioData = project->getAudioData();
  const int count = dragPreviewEndFrame - dragPreviewStartFrame;

  if (audioData.basePitch.size() <
      static_cast<size_t>(dragPreviewEndFrame))
    return;

  if (audioData.baseF0.size() < audioData.basePitch.size())
    audioData.baseF0.resize(audioData.basePitch.size(), 0.0f);

  for (int i = 0; i < count; ++i)
  {
    const int frame = dragPreviewStartFrame + i;
    const float baseMidi =
        dragBasePitchSnapshot[static_cast<size_t>(i)] +
        pitchOffsetSemitones *
            dragPreviewWeights[static_cast<size_t>(i)];
    audioData.basePitch[static_cast<size_t>(frame)] = baseMidi;
    audioData.baseF0[static_cast<size_t>(frame)] =
        midiToFreq(baseMidi);

    const float deltaMidi =
        (frame < static_cast<int>(audioData.deltaPitch.size()))
            ? audioData.deltaPitch[static_cast<size_t>(frame)]
            : 0.0f;
    if (frame < static_cast<int>(audioData.voicedMask.size()) &&
        !audioData.voicedMask[static_cast<size_t>(frame)])
    {
      audioData.f0[static_cast<size_t>(frame)] = 0.0f;
    }
    else
    {
      audioData.f0[static_cast<size_t>(frame)] =
          midiToFreq(baseMidi + deltaMidi);
    }
  }
}

void SelectHandler::restoreDragBasePreview()
{
  auto *project = owner_.project;
  if (!project || dragPreviewStartFrame < 0 ||
      dragPreviewEndFrame <= dragPreviewStartFrame ||
      dragBasePitchSnapshot.empty() || dragF0Snapshot.empty())
    return;

  auto &audioData = project->getAudioData();
  const int count = dragPreviewEndFrame - dragPreviewStartFrame;
  if (audioData.basePitch.size() <
      static_cast<size_t>(dragPreviewEndFrame))
    return;

  for (int i = 0; i < count; ++i)
  {
    const int frame = dragPreviewStartFrame + i;
    audioData.basePitch[static_cast<size_t>(frame)] =
        dragBasePitchSnapshot[static_cast<size_t>(i)];
    if (frame < static_cast<int>(audioData.baseF0.size()))
      audioData.baseF0[static_cast<size_t>(frame)] = midiToFreq(
          audioData.basePitch[static_cast<size_t>(frame)]);
    audioData.f0[static_cast<size_t>(frame)] =
        dragF0Snapshot[static_cast<size_t>(i)];
  }
  lastDragPitchOffset = 0.0f;
}

void SelectHandler::restoreResizeInitialNotes(bool rebuildBase)
{
  auto *project = owner_.project;
  if (!project)
    return;
  if (!resizeInitialNotes.empty())
  {
    auto &notes = project->getNotes();
    notes.assign(resizeInitialNotes.begin(), resizeInitialNotes.end());
  }
  else if (Note *note = resizedNoteRef.get())
  {
    *note = originalResizedNote;
  }

  if (!rebuildBase)
    return;

  auto &notes = project->getNotes();
  if (!std::is_sorted(notes.begin(), notes.end(),
                      [](const Note &a, const Note &b)
                      { return a.getStartFrame() < b.getStartFrame(); }))
  {
    std::stable_sort(notes.begin(), notes.end(),
                     [](const Note &a, const Note &b)
                     { return a.getStartFrame() < b.getStartFrame(); });
  }
  PitchCurveProcessor::rebuildBaseFromNotes(*project);
  owner_.invalidateBasePitchCache();
}
