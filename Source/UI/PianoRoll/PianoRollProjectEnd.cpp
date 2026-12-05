// The project's end on the ruler (multi-lead plan, section 2.10; the
// standalone): a mark where the project ends, dragged to make it longer or
// shorter. The window holds it to the content (LeadTracks::setProjectLength)
// and draws it where that leaves it.

#include "../PianoRollComponent.h"
#include "../../Utils/UI/Theme.h"

#include <cmath>

namespace
{
juce::Colour endColour() { return theme::hue(0xFFFF9F43u); }
constexpr float kGrab = 6.0f; // pixels either side of the mark that take hold of it
} // namespace

void PianoRollComponent::setProjectEnd(double seconds, bool shown)
{
  if (std::abs(projectEndSeconds - seconds) < 1.0e-9 && projectEndShown == shown)
    return;
  projectEndSeconds = std::max(0.0, seconds);
  projectEndShown = shown;
  repaint(pianoKeysWidth, 0, getWidth() - pianoKeysWidth, timelineHeight);
}

float PianoRollComponent::projectEndX() const
{
  const double seconds = projectEndDragging ? projectEndDragSeconds : projectEndSeconds;
  return static_cast<float>(pianoKeysWidth) + timeToX(seconds) - static_cast<float>(scrollX);
}

void PianoRollComponent::drawProjectEnd(juce::Graphics &g)
{
  if (!projectEndShown || projectEndSeconds <= 0.0)
    return;
  const float x = projectEndX();
  if (x < static_cast<float>(pianoKeysWidth) - kGrab || x > static_cast<float>(getWidth()) + kGrab)
    return;
  juce::Graphics::ScopedSaveState state(g);
  g.reduceClipRegion(pianoKeysWidth, 0, getWidth() - pianoKeysWidth, getHeight());
  g.setColour(endColour().withAlpha(projectEndDragging ? 1.0f : 0.85f));
  g.fillRect(x - 0.5f, 0.0f, 1.0f, static_cast<float>(timelineHeight));
  // A tab pointing left: the project lies before it.
  juce::Path tab;
  tab.addTriangle(x, static_cast<float>(timelineHeight) - 1.0f, x, 1.0f, x - 7.0f, 1.0f);
  g.fillPath(tab);
  // Past the end, the canvas dims.
  g.setColour(theme::dark().withAlpha(0.18f));
  g.fillRect(x, static_cast<float>(timelineHeight), static_cast<float>(getWidth()) - x,
             static_cast<float>(getHeight() - timelineHeight));
}

bool PianoRollComponent::projectEndMouseDown(const juce::MouseEvent &e)
{
  if (!projectEndShown || project == nullptr || e.mods.isPopupMenu() || e.y >= timelineHeight ||
      e.x < pianoKeysWidth || std::abs(e.position.x - projectEndX()) > kGrab)
    return false;
  projectEndDragging = true;
  projectEndDragSeconds = projectEndSeconds;
  repaint();
  return true;
}

void PianoRollComponent::projectEndMouseDrag(const juce::MouseEvent &e)
{
  projectEndDragSeconds =
      std::max(0.0, xToTime(e.position.x - static_cast<float>(pianoKeysWidth) + static_cast<float>(scrollX)));
  repaint();
}

void PianoRollComponent::projectEndMouseUp()
{
  projectEndDragging = false;
  const double seconds = projectEndDragSeconds;
  repaint();
  if (onProjectEndDragged && std::abs(seconds - projectEndSeconds) > 1.0e-6)
    onProjectEndDragged(seconds);
}
