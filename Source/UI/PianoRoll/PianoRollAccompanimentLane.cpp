// The accompaniment's lane under the loop strip (the standalone; the user,
// 2026-11-27, as Cubase shows an audio event): the accompaniment as a clip
// with its waveform, from where it starts on the timeline to where it ends.
// A click on the clip selects it, anywhere else in the lane lets it go; P
// with it selected puts the left and right locators at its two ends (the
// cycle as it was), as a locator dragged there would.

#include "../PianoRollComponent.h"
#include "../../Utils/Constants.h"
#include "../../Utils/Localization.h"
#include "../../Utils/UI/Theme.h"
#include "../Components/AppFont.h"
#include "LaneWaveform.h"

#include <algorithm>
#include <cmath>

namespace
{
juce::Colour laneBackground() { return theme::grey(0xFF1B1B1Bu); }
juce::Colour laneLine() { return theme::palette().gridLine; }
constexpr float kClipCorner = 3.0f;
constexpr int kClipInset = 2; // above and below the clip, in the lane
} // namespace

void PianoRollComponent::setLaneClip(std::optional<LaneClip> clip)
{
  const bool same = laneClip.has_value() == clip.has_value() &&
                    (!clip || (laneClip->startSeconds == clip->startSeconds &&
                               laneClip->lengthSeconds == clip->lengthSeconds));
  laneClip = std::move(clip);
  // The loudest of it fills the lane: a quiet file is seen as well as a loud one.
  lanePeakScale = 1.0f;
  if (laneClip && !laneClip->peaks.empty())
  {
    const float loudest = *std::max_element(laneClip->peaks.begin(), laneClip->peaks.end());
    lanePeakScale = loudest > 1.0e-4f ? 1.0f / loudest : 1.0f;
  }
  if (!same || !laneClip)
    laneClipSelected = false;
  repaint(0, loopStripBottom, getWidth(), CoordinateMapper::laneHeight);
}

juce::Rectangle<int> PianoRollComponent::laneClipBounds() const
{
  if (CoordinateMapper::laneHeight <= 0 || !laneClip || !(laneClip->lengthSeconds > 0.0))
    return {};
  const float left = static_cast<float>(pianoKeysWidth) + timeToX(laneClip->startSeconds) - static_cast<float>(scrollX);
  const float right = static_cast<float>(pianoKeysWidth) +
                      timeToX(laneClip->startSeconds + laneClip->lengthSeconds) - static_cast<float>(scrollX);
  return juce::Rectangle<float>(left, static_cast<float>(loopStripBottom + kClipInset), right - left,
                                static_cast<float>(CoordinateMapper::laneHeight - 2 * kClipInset - 1))
      .getSmallestIntegerContainer();
}

void PianoRollComponent::drawAccompanimentLane(juce::Graphics &g)
{
  const int height = CoordinateMapper::laneHeight;
  if (height <= 0)
    return;
  const int right = getWidth() - APP_SCROLLBAR_THICKNESS;
  juce::Graphics::ScopedSaveState state(g);
  g.reduceClipRegion(0, loopStripBottom, right, height);
  g.setColour(laneBackground());
  g.fillRect(0, loopStripBottom, right, height);
  g.setColour(laneLine());
  g.drawHorizontalLine(loopStripBottom + height - 1, 0.0f, static_cast<float>(right));
  // Under the keys: what the lane is.
  g.setColour(APP_COLOR_TEXT_MUTED);
  g.setFont(AppFont::getFont(10.0f));
  g.drawFittedText(TR("lane.accompaniment"), juce::Rectangle<int>(0, loopStripBottom, pianoKeysWidth, height),
                   juce::Justification::centred, 2, 0.7f);
  g.reduceClipRegion(pianoKeysWidth, loopStripBottom, right - pianoKeysWidth, height);

  const auto clip = laneClipBounds();
  if (clip.isEmpty())
    return;
  const auto area = clip.toFloat();
  // No block of colour over it (the user, 2026-11-28): the waveform in the
  // track's own colour, a thin edge; selected, a faint fill and a white edge.
  const auto colour = theme::track(laneClip->colour);
  if (laneClipSelected)
  {
    g.setColour(colour.withAlpha(0.12f));
    g.fillRoundedRectangle(area, kClipCorner);
  }

  // The waveform: each column of pixels from the lowest to the highest
  // sample it covers (lanewave::columns; the loudest |sample| both ways when
  // zoomed out).
  if (!laneClip->peaks.empty())
  {
    const float middle = area.getCentreY();
    const float half = area.getHeight() * 0.5f - 1.0f;
    const double secondsPerPixel = 1.0 / std::max(1.0e-6f, coordMapper->getPixelsPerSecond());
    const int from = std::max(pianoKeysWidth, static_cast<int>(area.getX()));
    const int to = std::min(right, static_cast<int>(area.getRight()));
    const auto columns = lanewave::columns(laneClip->peaks, kLanePeaksPerSecond, laneClip->detail,
                                           kLaneDetailPerSecond, from, area.getX(),
                                           secondsPerPixel, to - from);
    g.setColour(colour.withAlpha(0.9f));
    for (int x = from; x < to; ++x)
    {
      const auto &c = columns[static_cast<size_t>(x - from)];
      if (c.low == -c.high) // the peaks, both ways: drawn as they always were
      {
        const float h = std::min(1.0f, c.high * lanePeakScale) * half;
        if (h >= 0.5f)
          g.fillRect(static_cast<float>(x), middle - h, 1.0f, 2.0f * h);
        continue;
      }
      const float top = middle - juce::jlimit(-1.0f, 1.0f, c.high * lanePeakScale) * half;
      const float bottom = middle - juce::jlimit(-1.0f, 1.0f, c.low * lanePeakScale) * half;
      // Silence (under half a point either way) is left out, as ever; any
      // other column at least a point high.
      if (std::max(std::abs(c.high), std::abs(c.low)) * lanePeakScale * half < 0.5f)
        continue;
      const float centre = (top + bottom) * 0.5f, tall = std::max(1.0f, bottom - top);
      g.fillRect(static_cast<float>(x), centre - tall * 0.5f, 1.0f, tall);
    }
  }

  g.setColour(laneClipSelected ? theme::palette().inkMax : colour.withAlpha(0.45f));
  g.drawRoundedRectangle(area.reduced(0.5f), kClipCorner, laneClipSelected ? 1.5f : 1.0f);
  // Its name, at the start that is in view.
  const auto font = AppFont::getFont(11.0f);
  g.setFont(font);
  const float textLeft = std::max(area.getX(), static_cast<float>(pianoKeysWidth)) + 4.0f;
  const float textWidth = std::min(area.getRight() - textLeft - 4.0f,
                                   juce::GlyphArrangement::getStringWidth(font, laneClip->name) + 8.0f);
  if (textWidth > 8.0f)
  {
    const juce::Rectangle<float> label(textLeft, area.getY() + 2.0f, textWidth, 13.0f);
    g.setColour(theme::shade(0xFF000000u).withAlpha(0.55f));
    g.fillRoundedRectangle(label, 2.0f);
    g.setColour(theme::onShade(0xFFFFFFFFu).withAlpha(0.9f));
    g.drawText(laneClip->name, label.reduced(4.0f, 0.0f), juce::Justification::centredLeft, true);
  }
}

bool PianoRollComponent::laneMouseDown(const juce::MouseEvent &e)
{
  if (CoordinateMapper::laneHeight <= 0 || e.y < loopStripBottom || e.y >= headerHeight)
    return false;
  const bool on = laneClipBounds().contains(e.getPosition()) && e.x >= pianoKeysWidth;
  if (on != laneClipSelected)
  {
    laneClipSelected = on;
    repaint(0, loopStripBottom, getWidth(), CoordinateMapper::laneHeight);
    if (onLaneClipSelectionChanged)
      onLaneClipSelectionChanged();
  }
  grabKeyboardFocus(); // for P
  return true; // the lane takes the click either way
}

bool PianoRollComponent::locatorsToLaneClip()
{
  if (!laneClipSelected || !laneClip || project == nullptr || !(laneClip->lengthSeconds > 0.0))
    return false;
  const bool cycle = project->getLoopRange().enabled;
  project->setLoopRange(std::max(0.0, laneClip->startSeconds), laneClip->startSeconds + laneClip->lengthSeconds);
  project->setLoopEnabled(cycle); // the cycle as it was
  if (onLoopRangeChanged)
    onLoopRangeChanged(project->getLoopRange());
  repaint();
  return true;
}
