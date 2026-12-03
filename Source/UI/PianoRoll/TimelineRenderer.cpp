#include "TimelineRenderer.h"
#include "PianoRollViewHelpers.h"
#include "RulerMarks.h"
#include "../../Utils/Constants.h"
#include "../../Utils/UI/TimecodeFont.h"
#include "../../Utils/UI/Theme.h"

namespace
{
// Where a line at `time` on the host timeline falls on the ruler: the
// column the canvas draws it in (it truncates in its own coordinates, then
// shifts by the same whole points), so a tick and its grid line line up.
int columnOf(const CoordinateMapper &mapper, double time, float pixelsPerSecond,
             int pianoKeysWidth, int scrollX)
{
  const float canvasX =
      static_cast<float>(mapper.timelineToProject(time) * pixelsPerSecond);
  return pianoKeysWidth - scrollX + static_cast<int>(canvasX);
}

// Whole bars in a grid line, or 1 when the grid is not whole bars.
int gridBarsOf(double gridSeconds, double barSeconds)
{
  if (gridSeconds <= 1.0e-6 || barSeconds <= 1.0e-6 ||
      !pianoRollView::isMultipleOf(gridSeconds, barSeconds))
    return 1;
  return std::max(1, static_cast<int>(std::lround(gridSeconds / barSeconds)));
}
} // namespace

void TimelineRenderer::drawTimeline(juce::Graphics &g, const TimelineParams &params)
{
  if (!coordMapper)
    return;

  const auto markerColour = juce::Colour(0xFF0D0B0Bu);
  const auto markerTextColour = juce::Colour(0xFF9B9B9Bu);
  constexpr int scrollBarSize = 8;
  const int pianoKeysWidth = CoordinateMapper::pianoKeysWidth;
  const int timelineHeight = CoordinateMapper::timelineHeight;
  const float pixelsPerSecond = coordMapper->getPixelsPerSecond();
  const int scrollX = static_cast<int>(coordMapper->getScrollX());

  auto timelineArea = juce::Rectangle<int>(
      pianoKeysWidth, 0, params.componentWidth - pianoKeysWidth - scrollBarSize,
      timelineHeight);

  juce::Graphics::ScopedSaveState savedState(g);
  g.reduceClipRegion(timelineArea);

  // Background
  g.setColour(juce::Colour(0xFF232323u));
  g.fillRect(timelineArea);

  // Bottom border
  g.setColour(juce::Colour(0xFF0D0B0Bu));
  g.drawHorizontalLine(timelineHeight - 1, static_cast<float>(pianoKeysWidth),
                       static_cast<float>(params.componentWidth - scrollBarSize));

  // The ruler describes the visible canvas, not only the loaded audio: bar
  // and time markers across empty space after a short region too.
  g.setFont(TimecodeFont::getBoldFont(12.0f));

  // Seconds on the host timeline across the view (the canvas is in project
  // time).
  const double viewStartTimeline =
      coordMapper->projectToTimeline(scrollX / pixelsPerSecond);
  const double viewEndTimeline = coordMapper->projectToTimeline(
      (scrollX + timelineArea.getWidth()) / pixelsPerSecond);

  if (params.displayMode == TimelineDisplayMode::Beats)
  {
    const double beatSeconds = params.beatSeconds;
    const double barSeconds = params.barSeconds;
    if (beatSeconds > 1.0e-6 && barSeconds > 1.0e-6)
    {
      // A bar number every 1, 2, 4... bars, the widest number in view and a
      // gap between two; on a grid line when the grid is whole bars. The
      // loop strip below has a tick at every grid line.
      const auto font = TimecodeFont::getBoldFont(12.0f);
      const int lastBar =
          static_cast<int>(std::ceil(viewEndTimeline / barSeconds)) + 1;
      const float labelPoints =
          3.0f + juce::GlyphArrangement::getStringWidth(font, juce::String(lastBar)) + 8.0f;
      const int labelStep = rulerMarks::barLabelStep(
          barSeconds * pixelsPerSecond, labelPoints,
          gridBarsOf(params.gridSeconds, barSeconds));

      rulerMarks::forEachLine(
          viewStartTimeline, viewEndTimeline, barSeconds * labelStep, true,
          [&](long long index, double time)
          {
            const int x = columnOf(*coordMapper, time, pixelsPerSecond,
                                   pianoKeysWidth, scrollX);
            if (x < pianoKeysWidth || x > timelineArea.getRight())
              return;
            g.setColour(markerColour);
            g.drawVerticalLine(x, 0.0f, static_cast<float>(timelineHeight - 1));
            const long long bar = index * labelStep + 1;
            g.setColour(markerTextColour);
            g.drawText(juce::String(bar), x + 3, 2, 64, timelineHeight - 4,
                       juce::Justification::centredLeft, false);
          });
      return;
    }
  }

  // Time: a labelled line at each of the canvas's lines, labelled in HOST
  // time and drawn at the matching project time.
  rulerMarks::forEachLine(
      viewStartTimeline, viewEndTimeline,
      rulerMarks::timeLineSeconds(pixelsPerSecond), false,
      [&](long long, double time)
      {
        const int x = columnOf(*coordMapper, time, pixelsPerSecond,
                               pianoKeysWidth, scrollX);
        if (x < pianoKeysWidth || x > timelineArea.getRight())
          return;
        g.setColour(markerColour);
        g.drawVerticalLine(x, 0.0f, static_cast<float>(timelineHeight - 1));

        const int totalSeconds = static_cast<int>(std::floor(time + 1.0e-6));
        const int minutes = totalSeconds / 60;
        const int seconds = totalSeconds % 60;
        g.setColour(markerTextColour);
        g.drawText(juce::String::formatted("%d:%02d", minutes, seconds), x + 3, 2,
                   50, timelineHeight - 4, juce::Justification::centredLeft, false);
      });
}

void TimelineRenderer::drawLoopTimeline(juce::Graphics &g, const LoopParams &params)
{
  if (!coordMapper)
    return;

  constexpr int scrollBarSize = 8;
  const auto markerColour = juce::Colour(0xFF0D0B0Bu);
  const int pianoKeysWidth = CoordinateMapper::pianoKeysWidth;
  const int timelineHeight = CoordinateMapper::timelineHeight;
  const int loopTimelineHeight = CoordinateMapper::loopTimelineHeight;
  const int headerHeight = CoordinateMapper::loopStripBottom; // the loop strip's bottom
  const float pixelsPerSecond = coordMapper->getPixelsPerSecond();
  const int scrollX = static_cast<int>(coordMapper->getScrollX());

  auto loopClipArea = juce::Rectangle<int>(
      0, timelineHeight, params.componentWidth - scrollBarSize,
      loopTimelineHeight);
  auto loopArea = juce::Rectangle<int>(
      pianoKeysWidth, timelineHeight,
      params.componentWidth - pianoKeysWidth - scrollBarSize, loopTimelineHeight);

  juce::Graphics::ScopedSaveState savedState(g);
  g.reduceClipRegion(loopClipArea);

  g.setColour(juce::Colour(0xFF232323u));
  g.fillRect(loopArea);

  g.setColour(markerColour);
  g.drawHorizontalLine(headerHeight - 1,
                       0.0f,
                       static_cast<float>(params.componentWidth - scrollBarSize));

  const auto baseColor = juce::Colour(0xFF888888u);
  const auto edgeColor =
      params.loopEnabled ? baseColor : juce::Colour(0xFF3E3E3Eu);
  double loopStartSeconds = params.loopStartSeconds;
  double loopEndSeconds = params.loopEndSeconds;
  if (loopStartSeconds > loopEndSeconds)
    std::swap(loopStartSeconds, loopEndSeconds);
  const bool hasLoopRange = loopEndSeconds > loopStartSeconds;
  float startX = 0.0f;
  float endX = 0.0f;

  if (hasLoopRange)
  {
    startX =
        static_cast<float>(pianoKeysWidth) + coordMapper->timeToX(loopStartSeconds) -
        static_cast<float>(scrollX);
    endX =
        static_cast<float>(pianoKeysWidth) + coordMapper->timeToX(loopEndSeconds) -
        static_cast<float>(scrollX);

    auto range = juce::Rectangle<float>(
        startX, static_cast<float>(timelineHeight), endX - startX,
        static_cast<float>(loopTimelineHeight - 1));

    if (params.loopEnabled)
    {
      juce::Graphics::ScopedSaveState rangeClip(g);
      g.reduceClipRegion(loopArea);
      g.setColour(baseColor.withAlpha(0.5f));
      g.fillRect(range);
    }
  }

  const double visibleStart = coordMapper->projectToTimeline(scrollX / pixelsPerSecond);
  const double visibleEnd = coordMapper->projectToTimeline(
      (scrollX + loopArea.getWidth()) / pixelsPerSecond);
  const float stripTop = static_cast<float>(timelineHeight);
  const float stripHeight = static_cast<float>(loopTimelineHeight);
  const auto tick = [&](double time, float top)
  {
    const int x = columnOf(*coordMapper, time, pixelsPerSecond, pianoKeysWidth, scrollX);
    if (x < pianoKeysWidth || x > loopArea.getRight())
      return;
    g.setColour(markerColour);
    g.drawVerticalLine(x, top, static_cast<float>(headerHeight - 1));
  };

  if (params.displayMode == TimelineDisplayMode::Beats &&
      params.beatSeconds > 1.0e-6 && params.barSeconds > 1.0e-6)
  {
    // A tick at every grid line (the canvas's, adaptive or fixed): a bar the
    // strip's height, a beat half, finer a quarter.
    const double gridSeconds =
        params.gridSeconds > 1.0e-6 ? params.gridSeconds : params.barSeconds;
    rulerMarks::forEachLine(
        visibleStart, visibleEnd, gridSeconds, true,
        [&](long long, double time)
        {
          if (pianoRollView::isMultipleOf(time, params.barSeconds))
            tick(time, stripTop);
          else if (pianoRollView::isMultipleOf(time, params.beatSeconds))
            tick(time, stripTop + stripHeight * 0.5f);
          else
            tick(time, stripTop + stripHeight * 0.75f);
        });
  }
  else if (params.displayMode != TimelineDisplayMode::Beats)
  {
    // At each of the canvas's lines, the labelled lines above.
    rulerMarks::forEachLine(visibleStart, visibleEnd,
                            rulerMarks::timeLineSeconds(pixelsPerSecond), false,
                            [&](long long, double time) { tick(time, stripTop); });
  }

  if (!hasLoopRange)
    return;

  constexpr float flagWidth = 8.0f;
  constexpr float flagHeight = 8.0f;
  const float flagY = static_cast<float>(timelineHeight);

  juce::Graphics::ScopedSaveState flagClip(g);
  g.reduceClipRegion(loopArea);
  g.setColour(edgeColor);

  juce::Path startFlag;
  startFlag.addTriangle(startX, flagY, startX, flagY + flagHeight,
                        startX + flagWidth, flagY);
  g.fillPath(startFlag);

  juce::Path endFlag;
  endFlag.addTriangle(endX, flagY, endX, flagY + flagHeight,
                      endX - flagWidth, flagY);
  g.fillPath(endFlag);
}
