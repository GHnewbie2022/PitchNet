// The left and right locators on the ruler (multi-lead plan, section 2.10;
// Cubase's; the standalone): the loop range's two ends as triangles, each
// dragged by itself. Dragging a range out on the ruler still sets both at
// once (LoopDragHandler). Moving them changes neither whether the cycle is
// on nor the history.

#include "../PianoRollComponent.h"
#include "../../Utils/Constants.h"

#include <cmath>

namespace
{
const juce::Colour kLocatorColour{0xFF7CD992u};
constexpr float kLocatorGrab = 6.0f;
constexpr float kLocatorSize = 7.0f;
} // namespace

void PianoRollComponent::setLocatorHandlesShown(bool shown)
{
  if (locatorHandlesShown == shown)
    return;
  locatorHandlesShown = shown;
  repaint(pianoKeysWidth, 0, getWidth() - pianoKeysWidth, timelineHeight);
}

float PianoRollComponent::locatorX(double seconds) const
{
  return static_cast<float>(pianoKeysWidth) + timeToX(seconds) - static_cast<float>(scrollX);
}

void PianoRollComponent::drawLocators(juce::Graphics &g)
{
  if (!locatorHandlesShown || project == nullptr)
    return;
  const auto &loop = project->getLoopRange();
  if (!(loop.endSeconds > loop.startSeconds))
    return;
  juce::Graphics::ScopedSaveState state(g);
  g.reduceClipRegion(pianoKeysWidth, 0, getWidth() - pianoKeysWidth, timelineHeight);
  const float bottom = static_cast<float>(timelineHeight);
  const auto colour = loop.enabled ? kLocatorColour : kLocatorColour.withAlpha(0.55f);
  // The left one points right, the right one left: the range is between.
  const float left = locatorX(loop.startSeconds);
  const float right = locatorX(loop.endSeconds);
  juce::Path handles;
  handles.addTriangle(left, bottom, left, bottom - kLocatorSize * 1.4f, left + kLocatorSize, bottom);
  handles.addTriangle(right, bottom, right, bottom - kLocatorSize * 1.4f, right - kLocatorSize, bottom);
  g.setColour(colour.withMultipliedBrightness(locatorDrag != 0 ? 1.2f : 1.0f));
  g.fillPath(handles);
}

bool PianoRollComponent::locatorMouseDown(const juce::MouseEvent &e)
{
  if (!locatorHandlesShown || project == nullptr || e.mods.isPopupMenu() || e.y >= timelineHeight ||
      e.x < pianoKeysWidth)
    return false;
  const auto &loop = project->getLoopRange();
  if (!(loop.endSeconds > loop.startSeconds))
    return false;
  const float dl = std::abs(e.position.x - locatorX(loop.startSeconds));
  const float dr = std::abs(e.position.x - locatorX(loop.endSeconds));
  if (std::min(dl, dr) > kLocatorGrab)
    return false;
  // The nearer one; on top of each other, the one the pointer is inside of.
  locatorDrag = dl < dr ? -1 : dr < dl ? 1 : (e.position.x >= locatorX(loop.startSeconds) ? -1 : 1);
  return true;
}

void PianoRollComponent::locatorMouseDrag(const juce::MouseEvent &e)
{
  if (locatorDrag == 0 || project == nullptr)
    return;
  const auto loop = project->getLoopRange();
  const double frame = static_cast<double>(HOP_SIZE) / SAMPLE_RATE;
  const double at =
      std::max(0.0, xToTime(e.position.x - static_cast<float>(pianoKeysWidth) + static_cast<float>(scrollX)));
  double start = loop.startSeconds, end = loop.endSeconds;
  // Not past the other one: a frame short of it.
  if (locatorDrag < 0)
    start = std::min(at, end - frame);
  else
    end = std::max(at, start + frame);
  project->setLoopRange(std::max(0.0, start), end);
  project->setLoopEnabled(loop.enabled); // the cycle as it was
  if (onLoopRangeChanged)
    onLoopRangeChanged(project->getLoopRange());
  repaint();
}

void PianoRollComponent::locatorMouseUp()
{
  locatorDrag = 0;
  repaint();
}
