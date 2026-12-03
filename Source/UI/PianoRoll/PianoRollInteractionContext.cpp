#include "PianoRollInteractionContext.h"
#include "../PianoRollComponent.h"

PianoRollInteractionContext::PianoRollInteractionContext(
    PianoRollComponent &component)
    : project(component.project), undoManager(component.undoManager),
      coordMapper(component.coordMapper), pitchEditor(component.pitchEditor),
      boxSelector(component.boxSelector), noteSplitter(component.noteSplitter),
      pitchToolHandles(component.pitchToolHandles),
      pitchToolController(component.pitchToolController),
      viewState(component.viewState),
      hoveredPitchToolHandle(component.hoveredPitchToolHandle),
      pixelsPerSecond(component.pixelsPerSecond),
      pixelsPerSemitone(component.pixelsPerSemitone),
      scrollX(component.scrollX),
      snapToSemitoneDrag(component.snapToSemitoneDrag),
      pitchReferenceHz(component.pitchReferenceHz),
      selectedScaleMode(component.selectedScaleMode),
      selectedScaleRootNote(component.selectedScaleRootNote),
      lastDragRepaintTime(component.lastDragRepaintTime),
      onNoteSelected(component.onNoteSelected),
      onPitchEdited(component.onPitchEdited),
      onPitchEditFinished(component.onPitchEditFinished),
      onPitchPreviewRenderRequested(component.onPitchPreviewRenderRequested),
      onPitchEditCommitted(component.onPitchEditCommitted),
      onNoteDragAudition(component.onNoteDragAudition),
      onNoteDragAuditionFinished(component.onNoteDragAuditionFinished),
      onLoopRangeChanged(component.onLoopRangeChanged),
      onReinterpolateUV(component.onReinterpolateUV), component(component)
{
}

void PianoRollInteractionContext::repaint() { component.repaint(); }

void PianoRollInteractionContext::setMouseCursor(
    const juce::MouseCursor &cursorType)
{
  component.setMouseCursor(cursorType);
}

float PianoRollInteractionContext::midiToY(float midiNote) const
{
  return component.midiToY(midiNote);
}

float PianoRollInteractionContext::yToMidi(float y) const
{
  return component.yToMidi(y);
}

float PianoRollInteractionContext::timeToX(double time) const
{
  return component.timeToX(time);
}

double PianoRollInteractionContext::xToTime(float x) const
{
  return component.xToTime(x);
}

double PianoRollInteractionContext::snapTimeToTimelineGrid(
    double timeSeconds) const
{
  return component.snapTimeToTimelineGrid(timeSeconds);
}

double PianoRollInteractionContext::snapWarpFrame(double frame) const
{
  return component.snapWarpFrameToGrid(frame);
}

bool PianoRollInteractionContext::snapsWarpFrames() const
{
  return component.shouldSnapWarpToGrid();
}

double PianoRollInteractionContext::projectToTimeline(
    double projectSeconds) const
{
  return component.projectToTimeline(projectSeconds);
}

juce::Rectangle<float> PianoRollInteractionContext::getVisibleWorldArea() const
{
  return {static_cast<float>(component.scrollX),
          static_cast<float>(component.scrollY),
          static_cast<float>(component.getVisibleContentWidth()),
          static_cast<float>(component.getVisibleContentHeight())};
}

juce::Point<int> PianoRollInteractionContext::worldToComponent(
    float worldX, float worldY) const
{
  return {juce::roundToInt(worldX - static_cast<float>(component.scrollX)) +
              PianoRollComponent::pianoKeysWidth,
          juce::roundToInt(worldY - static_cast<float>(component.scrollY)) +
              PianoRollComponent::headerHeight};
}

juce::Component &PianoRollInteractionContext::getComponent()
{
  return component;
}

bool PianoRollInteractionContext::isCanvasPoint(
    const juce::MouseEvent &e) const
{
  return component.isCanvasPoint(e);
}

Note *PianoRollInteractionContext::findNoteForSplitAt(float x, float y,
                                                      float *top,
                                                      float *bottom)
{
  return component.findNoteForSplitAt(x, y, top, bottom);
}

Note *PianoRollInteractionContext::findNoteAt(float x, float y)
{
  return component.findNoteAt(x, y);
}

float PianoRollInteractionContext::getDoubleClickSnapTarget(const Note& note) const
{
  return component.getDoubleClickSnapTarget(note);
}

std::vector<Note *> PianoRollInteractionContext::getSelectedNotes() const
{
  return component.getSelectedNotes();
}

int PianoRollInteractionContext::findBreathAt(float x, float y) const
{
  return component.findBreathAt(x, y);
}

void PianoRollInteractionContext::beginBreathDrag(int key, float worldY)
{
  component.beginBreathDrag(key, worldY);
}

void PianoRollInteractionContext::dragBreaths(float worldY)
{
  component.dragBreaths(worldY);
}

void PianoRollInteractionContext::releaseBreaths()
{
  component.releaseBreaths();
}

bool PianoRollInteractionContext::isDraggingBreaths() const
{
  return component.isDraggingBreaths();
}

void PianoRollInteractionContext::resetBreathLevel(int key)
{
  component.resetBreathLevel(key);
}

void PianoRollInteractionContext::updatePitchToolHandlesFromSelection()
{
  component.updatePitchToolHandlesFromSelection();
}

void PianoRollInteractionContext::invalidateWaveformCache()
{
  component.invalidateWaveformCache();
}

void PianoRollInteractionContext::invalidateBasePitchCache()
{
  component.invalidateBasePitchCache();
}

