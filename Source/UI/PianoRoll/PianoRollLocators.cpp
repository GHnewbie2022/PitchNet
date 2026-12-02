// The loop strip's range as the song's left and right locators (multi-lead
// plan, section 2.10; Cubase's; the standalone): moved whether the cycle is
// on or not, never turning it on (LoopDragHandler). The two triangles on the
// ruler that did this before were taken away: they showed the same range a
// second time (the user, 2026-11-27).

#include "../PianoRollComponent.h"

#include <algorithm>
#include <limits>

void PianoRollComponent::setLocatorsFreeOfCycle(bool free)
{
  viewState.locatorsFreeOfCycle = free;
  repaint();
}

// P (Cubase: "Select a range or an event, and press P to set the locators to
// the selection"): the selected accompaniment clip's two ends, else the
// selected notes' - the first one's start to the last one's end. The cycle
// is left as it was. False with nothing selected.
bool PianoRollComponent::locatorsToSelection()
{
  if (locatorsToLaneClip())
    return true;
  if (project == nullptr)
    return false;
  double start = std::numeric_limits<double>::max(), end = -1.0;
  for (const auto *note : project->getSelectedNotes())
    if (note != nullptr && !note->isRest())
    {
      start = std::min(start, static_cast<double>(framesToSeconds(note->getStartFrame())));
      end = std::max(end, static_cast<double>(framesToSeconds(note->getEndFrame())));
    }
  if (!(end > start))
    return false;
  const bool cycle = project->getLoopRange().enabled;
  project->setLoopRange(start, end);
  project->setLoopEnabled(cycle); // the cycle as it was
  if (onLoopRangeChanged)
    onLoopRangeChanged(project->getLoopRange());
  repaint();
  return true;
}

bool PianoRollComponent::hasSelectionForLocators() const
{
  if (laneClipSelected)
    return true;
  if (project == nullptr)
    return false;
  for (const auto &note : project->getNotes())
    if (note.isSelected() && !note.isRest())
      return true;
  return false;
}
