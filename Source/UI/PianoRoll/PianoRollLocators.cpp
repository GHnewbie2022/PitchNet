// The loop strip's range as the song's left and right locators (multi-lead
// plan, section 2.10; Cubase's; the standalone): moved whether the cycle is
// on or not, never turning it on (LoopDragHandler). The two triangles on the
// ruler that did this before were taken away: they showed the same range a
// second time (the user, 2026-11-27).

#include "../PianoRollComponent.h"

void PianoRollComponent::setLocatorsFreeOfCycle(bool free)
{
  viewState.locatorsFreeOfCycle = free;
  repaint();
}
