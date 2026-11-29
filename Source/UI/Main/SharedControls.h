#pragma once

#include "../ParameterPanel.h"
#include "../PianoRoll/CoordinateMapper.h"
#include "../ToolbarComponent.h"

/**
 * What the standalone and the plug-in have alike that once was the
 * standalone's alone (the user, 2026-11-29: "the plug-in lacks things -
 * align them"). The window calls it in both; the tests call it too.
 *
 *   - the note colouring on the toolbar, left of the key (the colour "by
 *     track" is the edited lead's in the standalone, the host's track colour
 *     in the plug-in - MainComponent::applyNoteColouring);
 *   - tempo, A4 and brightness take no scroll wheel; Cmd+click resets the
 *     brightness;
 *   - zoomed out as far as a whole song needs (Shift+F), not stopped at
 *     20 px/s.
 *
 * Analysis chunks side by side (AnalysisParallel.h) and the note splitter's
 * fixed noise (NoteNoise.h) are both theirs by default.
 */
namespace sharedcontrols
{
inline void setUp(ToolbarComponent &toolbar, ParameterPanel &panel)
{
  toolbar.setNoteColourShown(true);
  panel.setStandaloneControls(true);
  CoordinateMapper::setMinPixelsPerSecond(1.0f);
}
} // namespace sharedcontrols
