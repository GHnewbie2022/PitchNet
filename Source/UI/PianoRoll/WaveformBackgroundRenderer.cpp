#include "WaveformBackgroundRenderer.h"
#include "VisualWaveformEnvelope.h"
#include "../../Utils/Constants.h"
#include "../../Utils/UI/Theme.h"
#include "../../Audio/WarpLayer.h"

#include <cmath>
#include <limits>

void WaveformBackgroundRenderer::beginLiveWaveform(
    double sampleRate, double timelineOffsetSeconds)
{
  liveWaveform.setSize(0, 0);
  liveNumSamples = 0;
  liveSampleRate = sampleRate;
  liveTimelineOffsetSeconds = std::max(0.0, timelineOffsetSeconds);
  invalidateCache();
}

void WaveformBackgroundRenderer::appendLiveWaveform(
    const juce::AudioBuffer<float> &buffer)
{
  if (buffer.getNumSamples() <= 0 || liveSampleRate <= 0.0)
    return;

  const int required = liveNumSamples + buffer.getNumSamples();
  const int capacity = liveWaveform.getNumSamples();
  if (capacity < required) {
    const int newCapacity = std::max(required, std::max(32768, capacity * 2));
    liveWaveform.setSize(buffer.getNumChannels(), newCapacity, true, true,
                         false);
  }

  const int channels = std::min(liveWaveform.getNumChannels(),
                                buffer.getNumChannels());
  for (int ch = 0; ch < channels; ++ch)
    liveWaveform.copyFrom(ch, liveNumSamples, buffer, ch, 0,
                          buffer.getNumSamples());
  liveNumSamples = required;
  invalidateCache();
}

/**
 * The composite (laid out for audio.compositeMap) moved to where warpMap puts
 * it, sample by sample: each output sample reads the composite at the
 * position relayout() maps it back to. Nearest sample, which is enough for
 * an envelope drawn a pixel at a time.
 */
const float *WaveformBackgroundRenderer::relaidOutComposite(const AudioData &audio)
{
  const int numSamples = audio.waveform.getNumSamples();
  const float *composite = audio.waveform.getReadPointer(0);
  relaidOut.assign(static_cast<size_t>(numSamples), 0.0f);
  const double samplesPerFrame =
      audio.sampleRate * static_cast<double>(HOP_SIZE) / SAMPLE_RATE;
  if (!(samplesPerFrame > 0.0))
    return composite;

  const auto breaks = warp::WarpMap::relayout(audio.compositeMap, audio.warpMap);
  size_t segment = 0;
  for (int i = 0; i < numSamples; ++i)
  {
    const double frame = static_cast<double>(i) / samplesPerFrame;
    double from = frame; // outside the map: 1:1
    if (breaks.size() >= 2 && frame >= breaks.front().destination &&
        frame <= breaks.back().destination)
    {
      while (segment + 2 < breaks.size() &&
             frame >= breaks[segment + 1].destination)
        ++segment;
      const auto &a = breaks[segment];
      const auto &b = breaks[segment + 1];
      const double span = b.destination - a.destination;
      from = span > 0.0 ? a.source + (frame - a.destination) *
                                         (b.source - a.source) / span
                        : a.source;
    }
    const auto j = static_cast<long long>(std::llround(from * samplesPerFrame));
    if (j >= 0 && j < numSamples)
      relaidOut[static_cast<size_t>(i)] = composite[j];
  }
  return relaidOut.data();
}

void WaveformBackgroundRenderer::timerCallback()
{
  stopTimer();
  zoomSettled = true;
  if (onRepaintRequested)
    onRepaintRequested();
}

void WaveformBackgroundRenderer::draw(juce::Graphics &g,
                                      const juce::Rectangle<int> &visibleArea)
{
  if (!coordMapper)
    return;

  const bool drawingLive = liveNumSamples > 0 && liveSampleRate > 0.0;
  const auto *projectAudio = project ? &project->getAudioData() : nullptr;
  const bool drawingProject =
      projectAudio && projectAudio->waveform.getNumSamples() > 0 &&
      projectAudio->sampleRate > 0;
  bool drawingPreviews = false;
  if (regionPreviews)
    for (const auto &region : *regionPreviews)
      if (!region.active && region.waveformSamples &&
          !region.waveformSamples->empty() && region.waveformSampleRate > 0.0)
        drawingPreviews = true;
  if (!drawingLive && !drawingProject && !drawingPreviews)
    return;

  const int viewWidth = visibleArea.getWidth();
  const int viewHeight = visibleArea.getHeight();
  if (viewWidth <= 0 || viewHeight <= 0)
    return;

  // PianoRollComponent places scrolled content at an integer origin
  // (static_cast<int>(scrollX)); use the same here so the waveform stays
  // aligned with the grid and notes.
  const int viewLeft = static_cast<int>(coordMapper->getScrollX());
  const int viewRight = viewLeft + viewWidth;
  const float pixelsPerSecond = coordMapper->getPixelsPerSecond();

  // A gain drag in progress (a handle, a breath note's level), previewed
  // below with the gain it will apply - smoothed edges included.
  const auto *activeGainPreview = gainPreview ? gainPreview() : nullptr;
  const bool amplitudePreview = activeGainPreview != nullptr;

  // A warp edit not laid out yet: redraw whenever either map changes.
  const bool relayout = projectAudio && warp::compositeLagsMap(*projectAudio);
  if (projectAudio &&
      (relayout != cachedRelayout ||
       (relayout && (projectAudio->warpMap != cachedWarpMap ||
                     projectAudio->compositeMap != cachedCompositeMap))))
  {
    cacheDirty = true;
    cachedRelayout = relayout;
    cachedWarpMap = projectAudio->warpMap;
    cachedCompositeMap = projectAudio->compositeMap;
  }

  const bool cacheUsable = waveformCache.isValid() && !cacheDirty &&
                           cachedAmplitudePreview == amplitudePreview &&
                           cachedHeight == viewHeight;
  const int cachedImageWidth = waveformCache.getWidth();

  // Fast path: same zoom and the viewport is inside the cached strip. Scrolling
  // only changes which slice of the strip is blitted.
  if (cacheUsable &&
      std::abs(cachedPixelsPerSecond - pixelsPerSecond) < 0.01f &&
      viewLeft >= cachedStripStartX &&
      viewRight <= cachedStripStartX + cachedImageWidth)
  {
    g.drawImageAt(waveformCache,
                  visibleArea.getX() + cachedStripStartX - viewLeft,
                  visibleArea.getY());
    return;
  }

  // Zoom in progress: stretch the stale strip to the new zoom instead of
  // rebuilding the envelope for every wheel event, then rebuild once the zoom
  // has stopped changing (timerCallback).
  if (cacheUsable && !zoomSettled && cachedPixelsPerSecond > 0.0f)
  {
    const double scale =
        static_cast<double>(pixelsPerSecond) / cachedPixelsPerSecond;
    const int stretchedStart =
        juce::roundToInt(static_cast<double>(cachedStripStartX) * scale);
    const int stretchedWidth =
        juce::jmax(1, juce::roundToInt(static_cast<double>(cachedImageWidth) * scale));
    if (scale >= 0.25 && scale <= 4.0 && viewLeft >= stretchedStart &&
        viewRight <= stretchedStart + stretchedWidth)
    {
      g.drawImage(waveformCache,
                  visibleArea.getX() + stretchedStart - viewLeft,
                  visibleArea.getY(), stretchedWidth, viewHeight, 0, 0,
                  cachedImageWidth, waveformCache.getHeight());
      startTimer(zoomSettleMs);
      return;
    }
  }

  // Rebuild. When the content itself changed (live recording, amplitude drag,
  // new project) keep the strip viewport-sized so per-frame rebuilds cost what
  // they used to; otherwise add half a viewport of margin on each side so the
  // next scrolls and zoom-outs are pure blits.
  int stripWidth = viewWidth;
  if (!cacheDirty)
    stripWidth = juce::jmax(viewWidth, juce::jmin(viewWidth * 2, 8192));
  const int stripStart = viewLeft - (stripWidth - viewWidth) / 2;

  waveformCache = juce::Image(juce::Image::ARGB, stripWidth, viewHeight, true);
  juce::Graphics cacheGraphics(waveformCache);

  const float visibleHeight = static_cast<float>(visibleArea.getHeight());
  const float centerY = visibleHeight * 0.5f;
  const float waveformHeight = visibleHeight * 0.8f;

  // The strip is built in world pixels: pixel 0 of the image is world x =
  // stripStart, so the lambda below treats stripStart as its "scrollX".
  const int visibleWidth = stripWidth;
  const double scrollX = static_cast<double>(stripStart);

  auto drawWaveform = [&](const float *samples, int numSamples,
                          double sampleRate, double timelineOffset,
                          bool previewGain,
                          double clipStartSeconds =
                              std::numeric_limits<double>::lowest(),
                          double clipEndSeconds =
                              std::numeric_limits<double>::max()) {
    if (samples == nullptr || numSamples <= 0 || sampleRate <= 0.0)
      return;

    const double samplesPerPixel = sampleRate / pixelsPerSecond;
    const double offsetPixels = timelineOffset * pixelsPerSecond;
    const double waveformStartX = offsetPixels - scrollX;
    const double waveformEndX =
        offsetPixels + static_cast<double>(numSamples) / samplesPerPixel -
        scrollX;
    // An optional clip (Track mode) narrows the drawn span without moving it.
    const double clipStartX = clipStartSeconds * pixelsPerSecond - scrollX;
    const double clipEndX = clipEndSeconds * pixelsPerSecond - scrollX;
    const int firstPixel = juce::jlimit(
        0, visibleWidth,
        static_cast<int>(std::floor(std::max(waveformStartX, clipStartX))));
    const int lastPixel = juce::jlimit(
        0, visibleWidth,
        static_cast<int>(std::ceil(std::min(waveformEndX, clipEndX))));
    if (lastPixel <= firstPixel)
      return;

    // Map only the portion of the viewport covered by real waveform samples.
    // Clamping the sample range and then drawing it across visibleWidth would
    // stretch a short waveform to the right edge of the viewport.
    const int startSample = juce::jlimit(
        0, numSamples - 1,
        static_cast<int>(std::floor((scrollX + firstPixel - offsetPixels) *
                                    samplesPerPixel)));
    const int endSample = juce::jlimit(
        startSample + 1, numSamples,
        static_cast<int>(std::ceil((scrollX + lastPixel - offsetPixels) *
                                   samplesPerPixel)));
    const int pointCount = lastPixel - firstPixel;

    const auto displayEnvelope = VisualWaveformEnvelope::build(
        samples, numSamples, startSample, endSample, pointCount,
        static_cast<float>(pointCount), sampleRate, pixelsPerSecond, true, 1.0f,
        {}, previewGain ? activeGainPreview : nullptr);

    juce::Path waveformPath;
    waveformPath.startNewSubPath(static_cast<float>(firstPixel), centerY);

    // Top half
    for (int px = 0; px < pointCount; ++px)
    {
      const float y =
          centerY -
          displayEnvelope[static_cast<size_t>(px)] * waveformHeight * 0.5f;
      waveformPath.lineTo(static_cast<float>(firstPixel + px), y);
    }

    // Bottom half (reverse)
    for (int px = pointCount - 1; px >= 0; --px)
    {
      const float y =
          centerY +
          displayEnvelope[static_cast<size_t>(px)] * waveformHeight * 0.5f;
      waveformPath.lineTo(static_cast<float>(firstPixel + px), y);
    }

    waveformPath.closeSubPath();

    cacheGraphics.setColour(theme::palette().waveInk.withAlpha(theme::palette().waveAlpha));
    cacheGraphics.fillPath(waveformPath);
  };

  // Inactive regions of the track: same envelope, same colour.
  if (drawingPreviews)
    for (const auto &region : *regionPreviews)
      if (!region.active && region.waveformSamples)
        drawWaveform(region.waveformSamples->data(),
                     static_cast<int>(region.waveformSamples->size()),
                     region.waveformSampleRate,
                     // Previews are in host time; the canvas in project time.
                     coordMapper->timelineToProject(region.waveformStartSeconds),
                     false);

  // Keep completed captures visible while a new region is being recorded.
  if (drawingProject && projectAudio->waveform.getNumChannels() > 0)
    drawWaveform(relayout ? relaidOutComposite(*projectAudio)
                          : projectAudio->waveform.getReadPointer(0),
                 projectAudio->waveform.getNumSamples(),
                 projectAudio->sampleRate, 0.0, true,
                 projectDrawRange ? projectDrawRange->first
                                  : std::numeric_limits<double>::lowest(),
                 projectDrawRange ? projectDrawRange->second
                                  : std::numeric_limits<double>::max());
  if (drawingLive && liveWaveform.getNumChannels() > 0)
    drawWaveform(liveWaveform.getReadPointer(0), liveNumSamples,
                 liveSampleRate, liveTimelineOffsetSeconds, false);

  cachedAmplitudePreview = amplitudePreview;
  cachedStripStartX = stripStart;
  cachedPixelsPerSecond = pixelsPerSecond;
  cachedHeight = viewHeight;
  cacheDirty = false;
  zoomSettled = false;
  stopTimer();

  g.drawImageAt(waveformCache, visibleArea.getX() + stripStart - viewLeft,
                visibleArea.getY());
}
