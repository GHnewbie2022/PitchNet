#include "NoteRenderer.h"
#include "../SynthEngineColours.h"
#include "../../Utils/FryDetector.h"
#include <functional>
#include "BreathSibilanceRenderer.h"
#include "PitchToolController.h"
#include "PitchToolHandles.h"
#include "PaintCulling.h"
#include "PitchEditor.h"
#include "States/SelectHandler.h"
#include "States/SplitHandler.h"
#include "NoteSplitter.h"
#include "VisualWaveformEnvelope.h"
#include "../Components/AppFont.h"
#include "../../Audio/NoteTiming.h"
#include "../../Utils/Constants.h"
#include "../../Utils/ScaleUtils.h"
#include "../../Utils/UI/Theme.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace
{
// `values` is an envelope spread evenly over the note's recorded frames.
// Lay it out over the note's on-screen frames the way the note will play
// them (NoteTiming.h): during a timing drag, the vowel stretches and the
// consonants keep their width, as they will sound.
std::vector<float> layOutAsPlayed(const std::vector<float> &values,
                                  const AudioData &audioData,
                                  const Note &note)
{
  const size_t count = values.size();
  const double sourceStart = note.getSrcStartFrame();
  const double sourceLength = note.getSrcDurationFrames();
  const double visualStart = note.getShownStartFrame();
  const double visualLength = note.getShownDurationFrames();
  if (count < 2 || !(sourceLength > 0.0) || !(visualLength > 0.0))
    return values;

  const auto map = notetiming::forNoteOnScreen(audioData, note);
  const double last = static_cast<double>(count - 1);
  std::vector<float> laidOut(count);
  for (size_t i = 0; i < count; ++i)
  {
    const double visual = visualStart + visualLength * static_cast<double>(i) / last;
    const double source = map.sourceAt(visual + 0.5) - 0.5;
    const double position =
        std::clamp((source - sourceStart) / sourceLength * last, 0.0, last);
    const auto left = static_cast<size_t>(std::floor(position));
    const size_t right = std::min(left + 1, count - 1);
    const auto amount = static_cast<float>(position - static_cast<double>(left));
    laidOut[i] = values[left] * (1.0f - amount) + values[right] * amount;
  }
  return laidOut;
}

struct NoteGradientColours
{
  juce::Colour centre;
  juce::Colour side;
};

float getPitchCenterAmount(float midi, int pitchReferenceHz)
{
  const float pitchCenter =
      ScaleUtils::snapMidiToSemitone(midi, pitchReferenceHz);
  const float distanceFromCenter = std::abs(midi - pitchCenter);

  return juce::jlimit(0.0f, 1.0f, distanceFromCenter / 0.5f);
}

juce::Colour interpolateLayeredColour(juce::Colour first,
                                      juce::Colour second,
                                      juce::Colour third,
                                      juce::Colour fourth,
                                      float amount)
{
  if (amount < 1.0f / 3.0f)
    return first.interpolatedWith(second, amount * 3.0f);

  if (amount < 2.0f / 3.0f)
    return second.interpolatedWith(third, amount * 3.0f - 1.0f);

  return third.interpolatedWith(fourth, amount * 3.0f - 2.0f);
}

NoteGradientColours accuracyColours(float amount)
{
  // In tune, the first and second layers, out of tune (the scheme's).
  const auto &centre = theme::palette().noteCentre;
  const auto &side = theme::palette().noteSide;
  return {
      interpolateLayeredColour(centre[0], centre[1], centre[2], centre[3], amount),
      interpolateLayeredColour(side[0], side[1], side[2], side[3], amount)};
}

NoteGradientColours getNoteGradientColours(float midi, int pitchReferenceHz)
{
  return accuracyColours(getPitchCenterAmount(midi, pitchReferenceHz));
}

void setNoteGradientFill(juce::Graphics &g,
                         const juce::Rectangle<float> &bounds,
                         float centreY,
                         const NoteGradientColours &colours)
{
  const float height = bounds.getHeight();
  if (height <= 0.0f || !std::isfinite(height))
  {
    g.setColour(colours.centre);
    return;
  }

  const float top = bounds.getY();
  const float bottom = bounds.getBottom();
  const float gradientCentre =
      juce::jlimit(0.0f, 1.0f, (centreY - top) / height);

  juce::ColourGradient gradient(colours.side, bounds.getCentreX(), top,
                                colours.side, bounds.getCentreX(), bottom,
                                false);
  gradient.addColour(gradientCentre, colours.centre);
  g.setGradientFill(gradient);
}

// Fills a note body (and hatches its noise parts) with JUCE's own software
// renderer into an image of just its visible part, then draws that image.
// macOS renders the context's paths asynchronously, scanline by scanline on
// every frame; a body several hundred pixels tall at high zoom made scrolling
// and playback stutter, where blitting an image costs next to nothing.
// Returns false when there is nothing visible to draw.
bool fillBodyAsImage(juce::Graphics &g, const juce::Path &shape,
                     const juce::Rectangle<float> &gradientBounds,
                     float centreY, const NoteGradientColours &colours,
                     const std::function<void(juce::Graphics &)> &extra,
                     bodyimage::Cache *kept)
{
  const auto area = shape.getBounds()
                        .getSmallestIntegerContainer()
                        .expanded(1)
                        .getIntersection(g.getClipBounds());
  if (area.isEmpty())
    return false;
  const float scale = std::max(
      1.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
  const int width = static_cast<int>(std::ceil(area.getWidth() * scale));
  const int height = static_cast<int>(std::ceil(area.getHeight() * scale));

  // Kept from paint to paint, the image is of the system's own kind
  // (BodyImageCache.h); JUCE's own renderer fills it either way, the same
  // pixels.
  const bool keeping = kept != nullptr && kept->keeping();
  juce::Image image = keeping ? bodyimage::newImage(width, height)
                              : juce::Image(juce::Image::ARGB, width, height, true,
                                            juce::SoftwareImageType());
  const auto fill = [&](juce::Graphics &ig)
  {
    ig.addTransform(juce::AffineTransform::translation(
                        static_cast<float>(-area.getX()),
                        static_cast<float>(-area.getY()))
                        .scaled(scale));
    setNoteGradientFill(ig, gradientBounds, centreY, colours);
    ig.fillPath(shape);
    if (extra)
      extra(ig);
  };
  if (keeping)
  {
    juce::LowLevelGraphicsSoftwareRenderer renderer(image);
    juce::Graphics ig(renderer);
    fill(ig);
  }
  else
  {
    juce::Graphics ig(image);
    fill(ig);
  }
  // drawImage draws at the current fill's opacity: whatever was drawn last
  // (a translucent waveform, a hover shadow) would fade the note.
  juce::Graphics::ScopedSaveState state(g);
  g.setOpacity(1.0f);
  // The image kept from an earlier paint if this one is the very same:
  // one the system has already (BodyImageCache.h).
  g.drawImage(kept != nullptr ? kept->imageToDraw(image, area) : image, area.toFloat());
  return true;
}

// The stretches of a note that stay the recording for the vocal fry in them
// (`kept`, source frames: fry::keptForDisplay), filled grass green over its
// body: where the note is not moved, whatever the rest of it is tuned to.
void fillKeptFry(juce::Graphics &g, const AudioData &audioData, const Note &note,
                 const juce::Path &bodyShape, float x, float width,
                 const fry::Ranges &kept)
{
  const int sourceStart = note.getSrcStartFrame();
  const int sourceEnd = note.getSrcEndFrame();
  const float visualStart = note.getShownStartFrame();
  const float visualLength = note.getShownDurationFrames();
  if (kept.empty() || bodyShape.isEmpty() || width <= 2.0f || sourceEnd <= sourceStart ||
      !(visualLength > 0.0f))
    return;
  // Most notes keep nothing; skip the path clip for them (the costly part).
  if (std::none_of(kept.begin(), kept.end(), [&](const auto &range)
                   { return std::min(range.second, sourceEnd) >
                            std::max(range.first, sourceStart); }))
    return;

  const auto map = notetiming::forNoteOnScreen(audioData, note);
  const float pixelsPerFrame = width / visualLength;
  const auto xAt = [&](int sourceFrame)
  {
    return x + (static_cast<float>(map.destinationAt(sourceFrame)) - visualStart) *
                   pixelsPerFrame;
  };
  const auto bounds = bodyShape.getBounds();
  juce::Graphics::ScopedSaveState state(g);
  g.reduceClipRegion(bodyShape);
  g.setColour(synthEngineColour::keptFry());
  juce::RectangleList<float> filled;
  for (const auto &[from, to] : kept)
  {
    const int first = std::max(from, sourceStart);
    const int last = std::min(to, sourceEnd);
    if (last <= first)
      continue;
    const float left = std::max(x, xAt(first));
    const float right = std::min(x + width, xAt(last));
    if (right > left)
    {
      const juce::Rectangle<float> span(left, bounds.getY() - 1.0f, right - left,
                                        bounds.getHeight() + 2.0f);
      g.fillRect(span);
      filled.add(span);
    }
  }
  // In a light scheme the body's edge along the green is drawn dark (inside
  // the body: 1 point), so the green is seen on the light ground.
  if (const auto edge = theme::markerEdge(); edge.has_value() && !filled.isEmpty())
  {
    juce::RectangleList<int> clip;
    for (const auto &r : filled)
      clip.add(r.getSmallestIntegerContainer());
    g.reduceClipRegion(clip);
    g.setColour(*edge);
    g.strokePath(bodyShape, juce::PathStrokeType(2.0f));
  }
}

bool isContinuousSplitPair(const Note &left, const Note &right)
{
  return NoteSplitter::continuesFrom(left, right);
}

// Where two such notes meet, in seconds: the cut, between two frames where
// it was made there. (Until 2026-12-04 this was read off the whole frames:
// the user saw the scissors' mark beside a cut, "莫名其妙多出一條垂直線", and
// the hovered half's highlight reach over the other half.)
float splitBoundarySeconds(const Note &left, const Note &right)
{
  return framesToSeconds(static_cast<float>(NoteSplitter::boundaryFrame(left, right)));
}
} // namespace

bool NoteRenderer::inKey(float midi, int referenceHz, int root, ScaleMode mode)
{
  if (root < 0 || mode == ScaleMode::None || mode == ScaleMode::Chromatic)
    return true;
  const int semitone = static_cast<int>(
      std::lround(midi - ScaleUtils::getReferenceOffsetSemitones(referenceHz)));
  return ScaleUtils::isPitchClassInScale(mode, ((semitone % 12) + 12) % 12, root);
}

std::pair<juce::Colour, juce::Colour> NoteRenderer::gradientOf(const Note &note) const
{
  if (greyscale)
    return {theme::grey(0xFFCCCCCCu), theme::grey(0xFF3A3A3Au)};
  if (note.isLocked())
    // Locked (the wizard leaves it alone): grey, whatever its pitch (spec
    // section 15), with a lock on its corner.
    return {theme::grey(0xFF9C9C9Cu), theme::grey(0xFF3A3A3Au)};
  if (colouring == Colouring::track)
  {
    const auto own = theme::track(ownColour);
    return {own.brighter(0.3f), own.darker(0.6f)};
  }
  if (colouring == Colouring::key)
  {
    const auto colours = accuracyColours(!inKeyOf || inKeyOf(note) ? 0.0f : 1.0f);
    return {colours.centre, colours.side};
  }
  const int pitchReferenceHz = project ? project->getPitchReferenceHz() : 440;
  const auto colours = getNoteGradientColours(note.getAdjustedMidiNote(), pitchReferenceHz);
  return {colours.centre, colours.side};
}

juce::Colour NoteRenderer::bodyColour(const Note &note) const { return gradientOf(note).first; }

void NoteRenderer::draw(juce::Graphics &g, Pass pass, bool splitModeActive,
                        int componentWidth)
{
  if (!project || !coordMapper)
    return;

  const bool drawBodies = pass == Pass::Body || pass == Pass::HoveredBody;
  const bool drawOverlays = pass == Pass::Overlay;
  const bool drawHoverShadow = pass == Pass::HoverShadow;
  const bool drawHoveredBody = pass == Pass::HoveredBody;

  if ((drawHoverShadow || drawHoveredBody) && hoveredNote == nullptr)
    return;

  const float pixelsPerSecond = coordMapper->getPixelsPerSecond();
  const float pixelsPerSemitone = coordMapper->getPixelsPerSemitone();
  const double scrollX = coordMapper->getScrollX();
  const int pitchReferenceHz = project->getPitchReferenceHz();

  // Pre-allocated scratch buffers to avoid per-note heap allocations
  std::vector<float> waveValues;
  waveValues.reserve(2048);

  const bool isMultiDragging = pitchEditor && pitchEditor->isDraggingMultiNotes();
  const bool isSingleDragging =
      selectHandler && selectHandler->isSingleNoteDragging();
  const bool isDraggingNote = isSingleDragging || isMultiDragging;
  if (drawHoverShadow && isDraggingNote)
    return;

  const std::vector<Note *> *draggedNotes =
      isMultiDragging ? &pitchEditor->getDraggedNotes() : nullptr;
  Note *hoveredMultiDragNote =
      isMultiDragging ? pitchEditor->getHoveredMultiDragNote() : nullptr;
  const auto &audioData = project->getAudioData();
  // Where the recording is kept for its vocal fry (FryDetector.h): painted
  // over the bodies of the track being edited. On every repaint, so the
  // detection is kept between calls - one for each recording, as one repaint
  // draws the other leads' notes too.
  thread_local fry::Caches fryCaches;
  fry::Cache &fryCache = fryCaches.of(project->getAudioData());
  const fry::Ranges keptFry =
      drawBodies && !greyscale
          ? fry::keptForDisplay(project->getNotes(), audioData.rawF0, fryCache.of(audioData))
          : fry::Ranges{};
  const auto getSplitHoverLimits = [&](const Note &note)
  {
    int leftLimit = std::numeric_limits<int>::min();
    int rightLimit = std::numeric_limits<int>::max();
    if (!splitModeActive)
      return std::pair {leftLimit, rightLimit};

    std::vector<const Note *> timelineNotes;
    for (const auto &candidate : project->getNotes())
      if (!candidate.isRest())
        timelineNotes.push_back(&candidate);
    std::sort(timelineNotes.begin(), timelineNotes.end(),
              [](const Note *left, const Note *right)
              { return left->getStartFrame() < right->getStartFrame(); });

    const auto it = std::find(timelineNotes.begin(), timelineNotes.end(), &note);
    if (it == timelineNotes.end())
      return std::pair {leftLimit, rightLimit};

    const auto index = static_cast<size_t>(std::distance(timelineNotes.begin(), it));
    if (index > 0 && isContinuousSplitPair(*timelineNotes[index - 1], note))
    {
      leftLimit = static_cast<int>(std::lround(
          splitBoundarySeconds(*timelineNotes[index - 1], note) * pixelsPerSecond)) + 2;
    }
    if (index + 1 < timelineNotes.size() &&
        isContinuousSplitPair(note, *timelineNotes[index + 1]))
    {
      rightLimit = static_cast<int>(std::lround(
          splitBoundarySeconds(note, *timelineNotes[index + 1]) * pixelsPerSecond)) - 2;
    }
    return std::pair {leftLimit, rightLimit};
  };
  const float *globalSamples =
      (drawBodies || drawHoverShadow) && audioData.waveform.getNumSamples() > 0
          ? audioData.waveform.getReadPointer(0)
          : nullptr;
  int globalTotalSamples =
      (drawBodies || drawHoverShadow) ? audioData.waveform.getNumSamples() : 0;
  // The recording's squares summed once for all its notes, and kept for the
  // repaints after (VisualWaveformEnvelope::BlockSums).
  VisualWaveformEnvelope::BlockSums *sharedSums =
      globalSamples != nullptr && VisualWaveformEnvelope::sharing()
          ? &VisualWaveformEnvelope::sharedSums().of(globalSamples, globalTotalSamples)
          : nullptr;

  auto getHighlightedShadowBounds = [&](const Note &note, float x, float y,
                                        float renderedWidth, float noteWidth,
                                        float noteHeight)
  {
    auto shadowVisualBounds =
        juce::Rectangle<float>(x, y, renderedWidth, noteHeight);
    const float *samples = globalSamples;
    int totalSamples = globalTotalSamples;
    int startSample = 0;
    int endSample = 0;
    if (samples && totalSamples > 0)
    {
      const float sampleStartFrame = note.hasTimingPreview()
                                         ? static_cast<float>(note.getSrcStartFrame())
                                         : note.getShownStartFrame();
      const float sampleEndFrame = note.hasTimingPreview()
                                       ? static_cast<float>(note.getSrcEndFrame())
                                       : note.getShownEndFrame();
      startSample = static_cast<int>(framesToSeconds(sampleStartFrame) *
                                     audioData.sampleRate);
      endSample = static_cast<int>(framesToSeconds(sampleEndFrame) *
                                   audioData.sampleRate);
      startSample = std::max(0, std::min(startSample, totalSamples - 1));
      endSample = std::max(startSample + 1, std::min(endSample, totalSamples));
    }

    if (samples && totalSamples > 0 && noteWidth > 2.0f &&
        endSample > startSample)
    {
      const int shadowPointCount =
          std::max(2, std::min(512, static_cast<int>(std::ceil(noteWidth)) + 1));
      const auto shadowEnvelope = VisualWaveformEnvelope::build(
          samples, totalSamples, startSample, endSample, shadowPointCount,
          renderedWidth, audioData.sampleRate, pixelsPerSecond, true, 1.0f,
          {},
          pitchToolController ? pitchToolController->getGainPreview(*project)
                              : nullptr,
          sharedSums);
      const float maxSample =
          shadowEnvelope.empty()
              ? 0.0f
              : *std::max_element(shadowEnvelope.begin(), shadowEnvelope.end());

      const float centerY = y + noteHeight * 0.5f;
      const float waveHeight = noteHeight * 3.0f * coordMapper->getBlobHeightScale();
      shadowVisualBounds =
          juce::Rectangle<float>(x, centerY - maxSample * waveHeight * 0.5f,
                                 renderedWidth, maxSample * waveHeight);
    }

    // As PianoRollComponent::getNoteHoverShadowBounds, which lays the
    // handles out: tall enough for the corner squares of both edges.
    // Its two sides on the note's own edges, not past them; above and
    // below on whole points, as it was.
    auto shadowBounds = shadowVisualBounds.expanded(0.0f, 4.0f);
    if (shadowBounds.getHeight() < PitchToolHandles::minHoverHeight)
      shadowBounds = shadowBounds.withSizeKeepingCentre(
          shadowBounds.getWidth(), PitchToolHandles::minHoverHeight);
    const float top = std::floor(shadowBounds.getY());
    return juce::Rectangle<float>(shadowBounds.getX(), top, shadowBounds.getWidth(),
                                  std::ceil(shadowBounds.getBottom()) - top);
  };

  // Calculate visible time range for culling
  const double visibleStartTime = scrollX / pixelsPerSecond;
  const double visibleEndTime = (scrollX + componentWidth) / pixelsPerSecond;
  // A body draws within its own span, its outlines a few points past it;
  // one wholly outside the area being repainted is not worked out
  // (PaintCulling.h). Not the overlay pass: its labels reach further.
  const auto reachable = paintculling::reachableSpan(g, 8.0f);
  // Up and down the same: a body reaches its waveform's height from its
  // centre - the envelope is at most 1, the curve between its points
  // overshoots by an eighth at most - or half a row for a plain one.
  const auto reachableRows = paintculling::reachableRows(g, 8.0f);
  const float bodyReach =
      std::max(0.5f, 1.25f * 1.5f * coordMapper->getBlobHeightScale()) * pixelsPerSemitone;

  // What a note on Auto is rendered with (spec Q12), for its outline.

  for (auto &note : project->getNotes())
  {
    if (note.isRest())
      continue;
    if (drawHoveredBody && &note != hoveredNote)
      continue;

    // Viewport culling: skip notes outside visible area
    const double noteStartTime = framesToSeconds(note.getShownStartFrame());
    const double noteEndTime = framesToSeconds(note.getShownEndFrame());
    if (noteEndTime < visibleStartTime || noteStartTime > visibleEndTime)
      continue;

    const float x = static_cast<float>(noteStartTime * pixelsPerSecond);
    const float w = framesToSeconds(note.getShownDurationFrames()) *
                    pixelsPerSecond;
    const float h = pixelsPerSemitone;
    const float renderedWidth = std::max(w, 4.0f);
    if (drawBodies &&
        (x + renderedWidth < reachable.first || x > reachable.second))
      continue;

    // Position at grid cell center for MIDI note, then offset by pitch adjustment
    const float baseGridCenterY =
        coordMapper->midiToY(note.getMidiNote()) + pixelsPerSemitone * 0.5f;
    const float pitchOffsetPixels = -note.getPitchOffset() * pixelsPerSemitone;
    const float y = baseGridCenterY + pitchOffsetPixels - h * 0.5f;
    if (drawBodies && (y + h * 0.5f + bodyReach < reachableRows.first ||
                       y + h * 0.5f - bodyReach > reachableRows.second))
      continue;
    const bool isPreviewPlaybackNote =
        previewPlaybackActive && note.getEndFrame() > previewStartFrame &&
        note.getStartFrame() < previewEndFrame;
    if (drawHoveredBody && isPreviewPlaybackNote)
      continue;

    if (drawHoverShadow)
    {
      if (&note != hoveredNote)
        continue;
      if (isPreviewPlaybackNote)
        return;

      auto shadowBounds =
          getHighlightedShadowBounds(note, x, y, renderedWidth, w, h);
      const float minimumHoverWidth = PitchToolHandles::buttonGroupWidth;
      if (shadowBounds.getWidth() < minimumHoverWidth)
      {
        const float centerX = x + renderedWidth * 0.5f;
        shadowBounds.setX(centerX - minimumHoverWidth * 0.5f);
        shadowBounds.setWidth(minimumHoverWidth);
      }
      const auto [leftLimit, rightLimit] = getSplitHoverLimits(note);
      if (leftLimit != std::numeric_limits<int>::min())
        shadowBounds.setLeft(std::max(shadowBounds.getX(), static_cast<float>(leftLimit)));
      if (rightLimit != std::numeric_limits<int>::max())
        shadowBounds.setRight(std::min(shadowBounds.getRight(), static_cast<float>(rightLimit)));
      g.setColour(theme::light().withAlpha(0.08f));
      g.fillRoundedRectangle(shadowBounds, 3.0f);
      return;
    }

    if (drawBodies)
    {
      // The bodies alone, or the lines alone (Parts). The note being
      // auditioned and the notes being dragged are filled with the lines:
      // their bodies are another at every paint.
      const bool bodiesAlone =
          (parts == Parts::bodies || parts == Parts::bodiesAsImages) && !drawHoveredBody;
      const bool linesAlone = parts == Parts::lines && !drawHoveredBody;
      // (A note shown where a stretch would put it is being dragged too.)
      const bool withTheLines =
          isPreviewPlaybackNote || note.hasTimingPreview() ||
          std::find(liveNotes.begin(), liveNotes.end(), &note) != liveNotes.end();
      if (bodiesAlone && withTheLines)
        continue;
      const auto synthEngine = fry::resolved(note);
      // A note with nothing over its body has nothing to work out for the
      // lines.
      if (linesAlone && !withTheLines && !outlineColour.has_value() &&
          !synthEngineColour::has(synthEngine) && !note.isSelected() && !note.isLocked())
        continue;
      const bool fillBodies = this->fillBodies && (!linesAlone || withTheLines);
      const bool drawLines = !bodiesAlone;
      const auto [centreColour, sideColour] = gradientOf(note);
      const NoteGradientColours noteColours{centreColour, sideColour};
      juce::Rectangle<float> noteVisualBounds(x, y, renderedWidth, h);
      // The shape that was filled, for the pinned-track outline.
      juce::Path bodyShape;
      // The whole shape where bodyShape left out runs off the clip, for a
      // dashed outline (below).
      juce::Path wholeShape;
      // The image path below hatches the body itself.
      bool bodyHatched = false;
      // Outline-only pass: fill nothing, but build the same shapes. (The
      // lines alone leave the clip as it is: their shapes are the ones the
      // bodies were filled with, runs off the clip left out.)
      std::optional<juce::Graphics::ScopedSaveState> noFill;
      if (!this->fillBodies)
      {
        noFill.emplace(g);
        g.reduceClipRegion(juce::Rectangle<int>());
      }

      const float *samples = globalSamples;
      int totalSamples = globalTotalSamples;
      int startSample = 0;
      int endSample = 0;
      if (samples && totalSamples > 0)
      {
        const float sampleStartFrame = note.hasTimingPreview()
                                           ? static_cast<float>(note.getSrcStartFrame())
                                           : note.getShownStartFrame();
        const float sampleEndFrame = note.hasTimingPreview()
                                         ? static_cast<float>(note.getSrcEndFrame())
                                         : note.getShownEndFrame();
        startSample = static_cast<int>(framesToSeconds(sampleStartFrame) *
                                       audioData.sampleRate);
        endSample = static_cast<int>(framesToSeconds(sampleEndFrame) *
                                     audioData.sampleRate);
        startSample = std::max(0, std::min(startSample, totalSamples - 1));
        endSample = std::max(startSample + 1, std::min(endSample, totalSamples));
      }

      if (samples && totalSamples > 0 && w > 2.0f && endSample > startSample)
      {
        const float centerY = y + h * 0.5f;
        const float waveHeight = h * 3.0f * coordMapper->getBlobHeightScale();
        const int pointCount =
            std::max(2, std::min(2048, static_cast<int>(std::ceil(w * 2.0f)) + 1));
        // While a gain handle (amplitude, sibilant balance) is dragged, the
        // note at its new levels: the gain the edit will apply, smoothed
        // edges included, so a cut part comes back exactly as it will sound.
        const auto *gainPreview =
            pitchToolController ? pitchToolController->getGainPreview(*project) : nullptr;
        const auto build = [&]
        {
          return VisualWaveformEnvelope::build(
              samples, totalSamples, startSample, endSample, pointCount, w,
              audioData.sampleRate, pixelsPerSecond, true, 1.0f, {}, gainPreview,
              sharedSums);
        };
        if (envelopesKept && gainPreview == nullptr)
        {
          // Worked out for the pass before, on the same notes (keepEnvelopes).
          auto &kept = keptEnvelopes[&note];
          const KeptEnvelope inputs{samples,    totalSamples, startSample,
                                    endSample,  pointCount,   w,
                                    pixelsPerSecond, static_cast<double>(audioData.sampleRate), {}};
          if (kept.values.empty() || !kept.sameInputs(inputs))
          {
            kept = inputs;
            kept.values = build();
          }
          waveValues = kept.values;
        }
        else
          waveValues = build();
        if (note.hasTimingPreview())
          waveValues = layOutAsPlayed(waveValues, audioData, note);

        const size_t numPoints = waveValues.size();
        if (numPoints < 2)
        {
          if (!fillBodies)
          {
            // The outline on its own: nothing to fill (the clip is empty).
          }
          else if (isPreviewPlaybackNote)
            g.setColour(theme::light().withAlpha(0.20f));
          else
            setNoteGradientFill(g, noteVisualBounds,
                                noteVisualBounds.getCentreY(), noteColours);

          if (fillBodies)
            g.fillRoundedRectangle(x, y, renderedWidth, h, 2.0f);

          if (fillBodies && isPreviewPlaybackNote)
          {
            const float previewProgressX =
                static_cast<float>(previewCurrentTime * pixelsPerSecond);
            const float clipRight =
                juce::jlimit(x, x + renderedWidth, previewProgressX);
            if (clipRight > x)
            {
              juce::Graphics::ScopedSaveState previewClipState(g);
              g.reduceClipRegion(
                  juce::Rectangle<float>(x, y, clipRight - x, h)
                      .getSmallestIntegerContainer());
              setNoteGradientFill(g, noteVisualBounds,
                                  noteVisualBounds.getCentreY(), noteColours);
              g.fillRoundedRectangle(x, y, renderedWidth, h, 2.0f);
            }
          }

          noteVisualBounds = {x, y, renderedWidth, h};
          bodyShape.addRoundedRectangle(x, y, renderedWidth, h, 2.0f);
        }
        else
        {
          auto catmullRom = [](float t, float p0, float p1, float p2,
                               float p3) -> float
          {
            const float t2 = t * t;
            const float t3 = t2 * t;
            return 0.5f * ((2.0f * p1) + (-p0 + p2) * t +
                           (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 +
                           (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3);
          };

          // Outline vertices: the top edge left to right, then the bottom
          // edge back. The envelope already has two points a pixel; the
          // Catmull-Rom subdivision only adds vertices while the points are
          // further apart than that (at most 2 a pixel). Each vertex is an
          // edge for the path clip the gradient fill renders through, so a
          // wide note at high zoom used to cost tens of thousands of them.
          const float spacing =
              w / static_cast<float>(std::max<size_t>(1, numPoints - 1));
          const int curveSegments =
              juce::jlimit(1, 4, static_cast<int>(std::floor(spacing * 2.0f)));
          std::vector<juce::Point<float>> outline;
          outline.reserve((numPoints - 1) * 2 * curveSegments + 4);
          outline.emplace_back(x, centerY - waveValues[0] * waveHeight * 0.5f);
          for (size_t i = 0; i + 1 < numPoints; ++i)
          {
            const float px1 = (static_cast<float>(i) /
                               static_cast<float>(numPoints - 1)) *
                              w;
            const float px2 = (static_cast<float>(i + 1) /
                               static_cast<float>(numPoints - 1)) *
                              w;

            const size_t idx0 = (i > 0) ? i - 1 : i;
            const size_t idx1 = i;
            const size_t idx2 = i + 1;
            const size_t idx3 = (i + 2 < numPoints) ? i + 2 : i + 1;

            const float val0 = waveValues[idx0];
            const float val1 = waveValues[idx1];
            const float val2 = waveValues[idx2];
            const float val3 = waveValues[idx3];

            for (int seg = 1; seg <= curveSegments; ++seg)
            {
              const float t =
                  static_cast<float>(seg) / static_cast<float>(curveSegments);
              const float px = px1 + (px2 - px1) * t;
              const float val = catmullRom(t, val0, val1, val2, val3);
              outline.emplace_back(x + px, centerY - val * waveHeight * 0.5f);
            }
          }

          outline.emplace_back(x + w, centerY + waveValues[numPoints - 1] *
                                                    waveHeight * 0.5f);

          for (int i = static_cast<int>(numPoints) - 2; i >= 0; --i)
          {
            const float px1 = (static_cast<float>(i + 1) /
                               static_cast<float>(numPoints - 1)) *
                              w;
            const float px2 =
                (static_cast<float>(i) / static_cast<float>(numPoints - 1)) *
                w;

            const size_t idx0 = (i + 2 < numPoints) ? i + 2 : i + 1;
            const size_t idx1 = i + 1;
            const size_t idx2 = i;
            const size_t idx3 = (i > 0) ? i - 1 : i;

            const float val0 = waveValues[idx0];
            const float val1 = waveValues[idx1];
            const float val2 = waveValues[idx2];
            const float val3 = waveValues[idx3];

            for (int seg = 1; seg <= curveSegments; ++seg)
            {
              const float t =
                  static_cast<float>(seg) / static_cast<float>(curveSegments);
              const float px = px1 + (px2 - px1) * t;
              const float val = catmullRom(t, val0, val1, val2, val3);
              outline.emplace_back(x + px, centerY + val * waveHeight * 0.5f);
            }
          }

          // Off-screen runs collapse to their two ends: the edge into the
          // visible part keeps its slope, and what lies outside the clip is
          // never seen.
          // The outline-only pass clips everything away to build bodyShape;
          // it keeps the full shape.
          const auto visible = g.getClipBounds();
          const auto clip = visible.toFloat().expanded(2.0f, 0.0f);
          const bool cull = this->fillBodies && !visible.isEmpty();
          const auto offscreen = [&](const juce::Point<float> &p)
          { return cull && (p.x < clip.getX() || p.x > clip.getRight()); };
          juce::Path waveformPath;
          waveformPath.preallocateSpace(
              static_cast<int>(outline.size()) * 3 + 8);
          waveformPath.startNewSubPath(outline.front());
          bool leftOut = false;
          for (size_t i = 1; i < outline.size(); ++i)
          {
            const bool inRun = offscreen(outline[i]) &&
                               offscreen(outline[i - 1]) &&
                               i + 1 < outline.size() &&
                               offscreen(outline[i + 1]);
            if (!inRun)
              waveformPath.lineTo(outline[i]);
            leftOut = leftOut || inRun;
          }

          waveformPath.closeSubPath();
          // Bounds of the whole shape, off-screen parts included, so the
          // gradient does not shift while the note scrolls past the edge.
          auto outlineBounds =
              juce::Rectangle<float>::findAreaContainingPoints(
                  outline.data(), static_cast<int>(outline.size()));
          // Consonants and breaths follow the waveform like the rest of the
          // note, so their size shows their level - and the sibilant
          // balance. A 1 px band keeps a near-silent one visible, never
          // thicker than the note's own loudest part.
          const float noiseBandHeight =
              std::min(1.0f, outlineBounds.getHeight());
          juce::Path bands;
          if (showBreathsAndSibilance)
          {
            bands = BreathSibilanceRenderer::noiseBands(
                audioData, note, x, renderedWidth, centerY, noiseBandHeight);
            waveformPath.addPath(bands);
            if (!bands.isEmpty())
              outlineBounds = outlineBounds.getUnion(bands.getBounds());
          }
          noteVisualBounds = outlineBounds;
          bodyShape = waveformPath;
          // (The outline on its own fills nothing below: its clip is empty.)
          // 2026-12-03: dashes start where the path does, so a dashed
          // outline drawn from the shortened path shifted its dashes with
          // the clip - a repaint of part of the note (the playhead's strip,
          // a part of a cached layer) did not meet the rest of it.
          if (leftOut && synthEngineColour::has(fry::resolved(note)) &&
              note.isNeutralForOriginalWaveform())
          {
            wholeShape.startNewSubPath(outline.front());
            for (size_t i = 1; i < outline.size(); ++i)
              wholeShape.lineTo(outline[i]);
            wholeShape.closeSubPath();
            wholeShape.addPath(bands);
          }

          if (!fillBodies)
          {
          }
          else if (isPreviewPlaybackNote)
          {
            g.setColour(theme::light().withAlpha(0.20f));
            g.fillPath(waveformPath);

            const float previewProgressX =
                static_cast<float>(previewCurrentTime * pixelsPerSecond);
            const float clipRight =
                juce::jlimit(x, x + renderedWidth, previewProgressX);
            if (clipRight > x)
            {
              juce::Graphics::ScopedSaveState previewClipState(g);
              const auto clipBounds =
                  juce::Rectangle<float>(x - 2.0f, y - h * 2.0f,
                                         (clipRight - x) + 2.0f, h * 5.0f)
                      .getSmallestIntegerContainer();
              g.reduceClipRegion(clipBounds);
              setNoteGradientFill(g, noteVisualBounds, centerY, noteColours);
              g.fillPath(waveformPath);
            }
          }
          else
          {
            const auto hatchInImage = [&](juce::Graphics &ig)
            {
              fillKeptFry(ig, audioData, note, waveformPath, x, renderedWidth, keptFry);
              if (showBreathsAndSibilance)
                BreathSibilanceRenderer::hatchNoteBody(
                    ig, audioData, note, waveformPath, noteVisualBounds, x, renderedWidth);
            };
            if (bodiesAlone && parts == Parts::bodies)
            {
              // Into the picture of all the bodies (BodyLayer.h), filled by
              // JUCE's own renderer as the image of one body is.
              setNoteGradientFill(g, noteVisualBounds, centerY, noteColours);
              g.fillPath(waveformPath);
              hatchInImage(g);
            }
            else
              fillBodyAsImage(g, waveformPath, noteVisualBounds, centerY,
                              noteColours, hatchInImage, bodyImages);
            bodyHatched = true;
          }
        }
      }
      else
      {
        if (!fillBodies)
        {
          // The outline on its own: nothing to fill (the clip is empty).
        }
        else if (isPreviewPlaybackNote)
          g.setColour(theme::light().withAlpha(0.20f));
        else
          setNoteGradientFill(g, noteVisualBounds, noteVisualBounds.getCentreY(),
                              noteColours);

        if (fillBodies)
          g.fillRoundedRectangle(x, y, renderedWidth, h, 2.0f);

        if (fillBodies && isPreviewPlaybackNote)
        {
          const float previewProgressX =
              static_cast<float>(previewCurrentTime * pixelsPerSecond);
          const float clipRight =
              juce::jlimit(x, x + renderedWidth, previewProgressX);
          if (clipRight > x)
          {
            juce::Graphics::ScopedSaveState previewClipState(g);
            g.reduceClipRegion(
                juce::Rectangle<float>(x, y, clipRight - x, h)
                    .getSmallestIntegerContainer());
            setNoteGradientFill(g, noteVisualBounds,
                                noteVisualBounds.getCentreY(), noteColours);
            g.fillRoundedRectangle(x, y, renderedWidth, h, 2.0f);
          }
        }

        noteVisualBounds = {x, y, renderedWidth, h};
        bodyShape.addRoundedRectangle(x, y, renderedWidth, h, 2.0f);
      }

      // Bodies not drawn as an image: the kept fry, then the hatch, over them.
      if (fillBodies && !bodyHatched)
        fillKeptFry(g, audioData, note, bodyShape, x, renderedWidth, keptFry);

      // Hatch the unpitched parts (sibilants, breaths) of the body.
      if (fillBodies && showBreathsAndSibilance && !bodyHatched)
        BreathSibilanceRenderer::hatchNoteBody(g, audioData, note, bodyShape,
                                               noteVisualBounds, x, renderedWidth);

      noFill.reset();
      if (!drawLines)
        continue;
      if (outlineColour.has_value() && !bodyShape.isEmpty())
      {
        g.setColour(theme::track(*outlineColour));
        g.strokePath(bodyShape, juce::PathStrokeType(1.0f));
      }

      // Spec Q12: a note rendered with Rubber Band R3 is outlined in bold
      // yellow, so the choice shows without opening its menu. The default
      // has no outline. A note set to R3 that still plays the recording
      // (no edit of its own: R3 has nothing to shift) takes a thinner,
      // dashed outline: the choice is kept for when it is edited.
      if (synthEngineColour::has(synthEngine) && !bodyShape.isEmpty())
      {
        // In a light scheme a dark edge first, 1 point each side of the
        // yellow (theme::markerEdge): the yellow alone is lost on the ground.
        const auto edge = theme::markerEdge();
        if (note.isNeutralForOriginalWaveform())
        {
          const float dashes[] = {5.0f, 4.0f};
          const auto dashedAt = [&](float thickness)
          {
            juce::Path dashed;
            juce::PathStrokeType(thickness, juce::PathStrokeType::curved,
                                 juce::PathStrokeType::butt)
                .createDashedStroke(dashed, wholeShape.isEmpty() ? bodyShape : wholeShape,
                                    dashes, 2);
            return dashed;
          };
          if (edge.has_value())
          {
            g.setColour(*edge);
            g.fillPath(dashedAt(3.5f));
          }
          g.setColour(synthEngineColour::of(synthEngine));
          g.fillPath(dashedAt(1.5f));
        }
        else
        {
          if (edge.has_value())
          {
            g.setColour(*edge);
            g.strokePath(bodyShape, juce::PathStrokeType(4.5f, juce::PathStrokeType::curved,
                                                         juce::PathStrokeType::rounded));
          }
          g.setColour(synthEngineColour::of(synthEngine));
          g.strokePath(bodyShape, juce::PathStrokeType(2.5f, juce::PathStrokeType::curved,
                                                       juce::PathStrokeType::rounded));
        }
      }

      // Every selected note has the box, one clicked alone too (the user,
      // 2026-12-02, Q2: since a click selects, without it one cannot tell
      // the click took). Until then a lone note had it only when selected
      // with a box.
      if (note.isSelected())
      {
        const auto outlineBounds = noteVisualBounds.expanded(1.0f);
        g.setColour(theme::light().withAlpha(0.72f));
        g.drawRoundedRectangle(outlineBounds, 2.0f, 1.5f);
      }

      // The lock, on the upper right corner (a note too narrow shows the grey alone).
      if (note.isLocked() && this->fillBodies && noteVisualBounds.getWidth() >= 12.0f)
      {
        const float lockRight = noteVisualBounds.getRight() - 2.0f;
        const float lockTop = noteVisualBounds.getY() + 1.5f;
        const juce::Rectangle<float> body(lockRight - 7.0f, lockTop + 3.5f, 7.0f, 5.0f);
        juce::Path shackle;
        shackle.addCentredArc(body.getCentreX(), body.getY(), 2.2f, 2.8f, 0.0f,
                              -juce::MathConstants<float>::halfPi,
                              juce::MathConstants<float>::halfPi, true);
        g.setColour(theme::shade(0xFF101010u).withAlpha(0.85f));
        g.fillRoundedRectangle(body.expanded(1.0f), 1.5f);
        g.strokePath(shackle, juce::PathStrokeType(2.6f));
        g.setColour(theme::onShade(0xFFFFFFFFu));
        g.fillRoundedRectangle(body, 1.0f);
        g.strokePath(shackle, juce::PathStrokeType(1.2f));
      }
    }

    const bool isSingleDragged =
        isSingleDragging && selectHandler->getDraggedNote() == &note;
    const bool isMultiDragged =
        isMultiDragging && draggedNotes &&
        std::find(draggedNotes->begin(), draggedNotes->end(), &note) !=
            draggedNotes->end();
    const bool shouldShowPitchTip =
        isSingleDragged || (isMultiDragged && hoveredMultiDragNote == &note);
    const bool isVibratoDragged =
        pitchToolController && pitchToolController->isDraggingVibrato() &&
        pitchToolController->getActiveHandleNote() == &note;
    const bool isTiltDragged =
        pitchToolController && pitchToolController->isDraggingTilt() &&
        pitchToolController->getActiveHandleNote() == &note;
    const bool isDriftDragged = pitchToolController && pitchToolController->isDragging() &&
        pitchToolController->getActiveHandleType() == PitchToolHandles::HandleType::PitchDrift &&
        pitchToolController->getActiveHandleNote() == &note;
    const bool isFormantDragged = pitchToolController && pitchToolController->isDragging() &&
        pitchToolController->getActiveHandleType() == PitchToolHandles::HandleType::Formant &&
        pitchToolController->getActiveHandleNote() == &note;
    const bool isAmplitudeDragged = pitchToolController && pitchToolController->isDragging() &&
        pitchToolController->getActiveHandleType() == PitchToolHandles::HandleType::Amplitude &&
        pitchToolController->getActiveHandleNote() == &note;
    const bool isSibilantDragged = pitchToolController &&
        pitchToolController->isDraggingSibilantBalance() &&
        pitchToolController->getActiveHandleNote() == &note;
    // A note drag from the fine pitch handle shows the note and cents.
    const bool isFinePitchDragged = shouldShowPitchTip &&
        ((isSingleDragged && selectHandler->isFinePitchDragging()) ||
         (isMultiDragged && pitchEditor->isFineMultiDragging()));
    // A green square (the stretch kept as recorded by hand).
    const bool isKeepDragged = pitchToolController &&
        pitchToolController->isDraggingKeep() &&
        pitchToolController->getActiveHandleNote() == &note;
    if (drawOverlays && (shouldShowPitchTip || isVibratoDragged || isTiltDragged || isFormantDragged || isDriftDragged || isAmplitudeDragged || isSibilantDragged || isKeepDragged))
    {
      juce::String label;
      if (isKeepDragged)
      {
        // How much of the recording the dragged side keeps, as recorded
        // (a stretched note plays it longer or shorter).
        const auto shown = fry::shownRange(note, project->getNotes(), audioData.rawF0,
                                           fryCache.of(audioData));
        const int frames =
            pitchToolController->getActiveHandleType() ==
                    PitchToolHandles::HandleType::KeepHead
                ? shown.headUntil - note.getSrcStartFrame()
                : note.getSrcEndFrame() - shown.tailFrom;
        label = juce::String(juce::roundToInt(framesToSeconds(frames) * 1000.0f)) + " ms";
      }
      else if (isFinePitchDragged)
      {
        // Nearest note and the cents from it, e.g. "C#4 +12 ct".
        static const char *names[] = {"C", "C#", "D", "D#", "E", "F",
                                      "F#", "G", "G#", "A", "A#", "B"};
        const float pitch = note.getAdjustedMidiNote() -
            ScaleUtils::getReferenceOffsetSemitones(pitchReferenceHz);
        const int totalCents = static_cast<int>(std::lround(pitch * 100.0f));
        const int nearest = static_cast<int>(
            std::floor((totalCents + 50) / 100.0));
        const int cents = totalCents - nearest * 100;
        const int pitchClass = ((nearest % 12) + 12) % 12;
        const int octave = static_cast<int>(std::floor(nearest / 12.0)) - 1;
        label = juce::String(names[pitchClass]) + juce::String(octave) + " " +
                (cents >= 0 ? "+" : "") + juce::String(cents) + " ct";
      }
      else if (isSibilantDragged)
      {
        const int percent =
            static_cast<int>(std::lround(note.getSibilantBalance() * 100.0f));
        label = (percent > 0 ? "+" : "") + juce::String(percent) + " %";
      }
      else if (isAmplitudeDragged)
      {
        const juce::String prefix = note.getVolumeDb() > 0.0f ? "+" : "";
        const float rms = note.getSourceAmplitude();
        const juce::String level = rms > 0.0f
            ? juce::String(20.0f * std::log10(rms) + note.getVolumeDb(), 1)
            : juce::String::fromUTF8("−∞");
        label = level + " dB (" + prefix +
                juce::String(note.getVolumeDb(), 1) + " dB)";
      }
      else if (isDriftDragged)
      {
        label = juce::String(std::round(note.getPitchDrift() * 100.0f)) + " %";
      }
      else if (isFormantDragged)
      {
        label = juce::String(note.getFormantShift(), 1) + " st";
      }
      else if (isVibratoDragged)
      {
        label = juce::String(std::round(note.getVibrato() * 100.0f)) + " %";
      }
      else if (isTiltDragged)
      {
        const float tilt =
            pitchToolController->getActiveHandleType() ==
                    PitchToolHandles::HandleType::TiltLeft
                ? note.getTiltLeft()
                : note.getTiltRight();
        const juce::String prefix = tilt > 0.0f ? "+" : "";
        label = prefix + juce::String(tilt, 1) + " st";
      }
      else
      {
        const float deltaSemitones =
            note.getAdjustedMidiNote() - note.getOriginalMidiNote();
        const juce::String prefix = deltaSemitones > 0.0f ? "+" : "";
        label = prefix + juce::String(deltaSemitones, 1) + " st";
      }

      const auto labelFont =
          juce::Font("Montserrat", "Regular", 11.0f).withPointHeight(11.0f);
      const float labelWidth = std::max(
          60.0f, static_cast<float>(juce::GlyphArrangement::getStringWidthInt(
                     labelFont, label)) + 16.0f);
      constexpr float labelHeight = 20.0f;
      const float labelX = x + renderedWidth * 0.5f - labelWidth * 0.5f;
      const auto shadowBounds =
          getHighlightedShadowBounds(note, x, y, renderedWidth, w, h);
      const float labelY =
          shadowBounds.toFloat().getY() - labelHeight + 5.0f;

      g.setColour(theme::grey(0xFF2E2E2Du));
      g.fillRoundedRectangle(labelX, labelY, labelWidth, labelHeight, 4.0f);
      g.setColour(theme::grey(0xFFEFEFEFu));
      g.setFont(labelFont);
      g.drawFittedText(label, static_cast<int>(labelX),
                       static_cast<int>(labelY),
                       static_cast<int>(labelWidth),
                       static_cast<int>(labelHeight),
                       juce::Justification::centred, 1);
    }

    if (drawOverlays && showNoteFramesDebug && &note == hoveredNote)
    {
      const Note *nextNote = nullptr;
      for (const auto &candidate : project->getNotes())
      {
        if (candidate.isRest() || &candidate == &note ||
            candidate.getStartFrame() <= note.getStartFrame())
          continue;
        if (nextNote == nullptr ||
            candidate.getStartFrame() < nextNote->getStartFrame())
          nextNote = &candidate;
      }

      juce::String label =
          "begin " + juce::String(note.getStartFrame()) +
          "   end " + juce::String(note.getEndFrame()) +
          "   length " + juce::String(note.getDurationFrames());
      if (nextNote != nullptr)
      {
        const int gapFrames =
            nextNote->getStartFrame() - note.getEndFrame();
        label += "   next begin " + juce::String(nextNote->getStartFrame()) +
                 "   gap " + juce::String(gapFrames);
      }
      else
      {
        label += "   next begin —";
      }

      constexpr float preferredLabelWidth = 350.0f;
      constexpr float labelHeight = 22.0f;
      const float viewportLeft = static_cast<float>(scrollX) + 4.0f;
      const float viewportRight =
          static_cast<float>(scrollX) + static_cast<float>(componentWidth) -
          4.0f;
      const float labelWidth =
          std::min(preferredLabelWidth, viewportRight - viewportLeft);
      const float preferredX =
          x + renderedWidth * 0.5f - labelWidth * 0.5f;
      const float labelX =
          juce::jlimit(viewportLeft, viewportRight - labelWidth, preferredX);

      const auto hoverBounds =
          getHighlightedShadowBounds(note, x, y, renderedWidth, w, h).toFloat();
      const float viewportTop =
          static_cast<float>(coordMapper->getScrollY()) + 4.0f;
      float labelY = hoverBounds.getY() - labelHeight - 3.0f;
      if (labelY < viewportTop)
        labelY = hoverBounds.getBottom() + 3.0f;

      g.setColour(theme::grey(0xE6282828u));
      g.fillRoundedRectangle(labelX, labelY, labelWidth, labelHeight, 4.0f);
      g.setColour(theme::grey(0xFFF2F2F2u));
      g.setFont(AppFont::getFont(11.0f));
      g.drawFittedText(label, static_cast<int>(labelX),
                       static_cast<int>(labelY),
                       static_cast<int>(labelWidth),
                       static_cast<int>(labelHeight),
                       juce::Justification::centred, 1);
    }
  }

  // In split mode, show boundaries only for true contiguous splits. A gap in
  // either timeline or source frames starts a separate logical region, even
  // when GAME placed both notes in the same analysis chunk.
  if (drawOverlays && splitModeActive)
  {
    std::vector<const Note *> timelineNotes;
    timelineNotes.reserve(project->getNotes().size());
    for (const auto &note : project->getNotes())
    {
      if (!note.isRest())
        timelineNotes.push_back(&note);
    }
    std::sort(timelineNotes.begin(), timelineNotes.end(),
              [](const Note *left, const Note *right)
              {
                return left->getStartFrame() < right->getStartFrame();
              });

    g.setColour(theme::grey(0xFF9A9A9Au)); // Pitch-grid note-name colour
    for (size_t i = 0; i + 1 < timelineNotes.size(); ++i)
    {
      const auto &left = *timelineNotes[i];
      const auto &right = *timelineNotes[i + 1];
      if (!isContinuousSplitPair(left, right))
        continue;

      const float boundaryX = splitBoundarySeconds(left, right) * pixelsPerSecond;
      if (boundaryX < static_cast<float>(scrollX) ||
          boundaryX > static_cast<float>(scrollX + componentWidth))
        continue;

      const float leftY = coordMapper->midiToY(left.getAdjustedMidiNote());
      const float rightY = coordMapper->midiToY(right.getAdjustedMidiNote());
      const float lineTop = std::min(leftY, rightY);
      const float lineBottom = std::max(leftY, rightY) + pixelsPerSemitone;

      const bool hoveringMergeBoundary = splitHandler &&
          splitHandler->isMergeBoundary(&left, &right);
      if (hoveringMergeBoundary)
      {
        const int boundaryPixel = static_cast<int>(std::lround(boundaryX));
        int firstHighlightLeft = std::numeric_limits<int>::min();
        int secondHighlightRight = std::numeric_limits<int>::max();
        if (i > 0 && isContinuousSplitPair(*timelineNotes[i - 1], left))
        {
          firstHighlightLeft = static_cast<int>(std::lround(
              splitBoundarySeconds(*timelineNotes[i - 1], left) * pixelsPerSecond)) + 2;
        }
        if (i + 2 < timelineNotes.size() &&
            isContinuousSplitPair(right, *timelineNotes[i + 2]))
        {
          secondHighlightRight = static_cast<int>(std::lround(
              splitBoundarySeconds(right, *timelineNotes[i + 2]) * pixelsPerSecond)) - 2;
        }

        const auto highlightNote = [&](const Note &note, float noteY,
                                       int leftLimit, int rightLimit)
        {
          const float noteX = framesToSeconds(note.getEdgeStartFrame()) * pixelsPerSecond;
          const float noteWidth = framesToSeconds(note.getEdgeDurationFrames()) * pixelsPerSecond;
          const float renderedWidth = std::max(noteWidth, 4.0f);
          auto shadowBounds = getHighlightedShadowBounds(
              note, noteX, noteY, renderedWidth, noteWidth, pixelsPerSemitone);
          if (leftLimit != std::numeric_limits<int>::min())
            shadowBounds.setLeft(std::max(shadowBounds.getX(), static_cast<float>(leftLimit)));
          if (rightLimit != std::numeric_limits<int>::max())
            shadowBounds.setRight(std::min(shadowBounds.getRight(), static_cast<float>(rightLimit)));
          g.setColour(theme::light().withAlpha(0.08f));
          g.fillRoundedRectangle(shadowBounds, 3.0f);
        };

        highlightNote(left, leftY, firstHighlightLeft, boundaryPixel);
        highlightNote(right, rightY, boundaryPixel, secondHighlightRight);

        const auto drawAdjacentBoundary = [&](const Note &first, const Note &second)
        {
          const float adjacentBoundaryX =
              splitBoundarySeconds(first, second) * pixelsPerSecond;
          const float firstY = coordMapper->midiToY(first.getAdjustedMidiNote());
          const float secondY = coordMapper->midiToY(second.getAdjustedMidiNote());
          g.setColour(theme::grey(0xFF9A9A9Au));
          g.drawLine(adjacentBoundaryX, std::min(firstY, secondY),
                     adjacentBoundaryX,
                     std::max(firstY, secondY) + pixelsPerSemitone, 1.5f);
        };
        if (i > 0 && isContinuousSplitPair(*timelineNotes[i - 1], left))
          drawAdjacentBoundary(*timelineNotes[i - 1], left);
        if (i + 2 < timelineNotes.size() &&
            isContinuousSplitPair(right, *timelineNotes[i + 2]))
          drawAdjacentBoundary(right, *timelineNotes[i + 2]);
        continue;
      }

      g.drawLine(boundaryX, lineTop, boundaryX, lineBottom, 1.5f);
    }
  }

  // Draw split guide line when in split mode and hovering over a note
  if (drawOverlays && splitModeActive && splitHandler &&
      splitHandler->getSplitGuideNote() &&
      splitHandler->getSplitGuideX() >= 0)
  {
    auto *guideNote = splitHandler->getSplitGuideNote();
    const float guideX = splitHandler->getSplitGuideX();
    const double guideFrame = static_cast<double>(guideX) / pixelsPerSecond *
                              SAMPLE_RATE / HOP_SIZE;

    if (guideFrame > guideNote->getExactStartFrame() &&
        guideFrame < guideNote->getExactEndFrame())
    {
      g.setColour(theme::grey(0xFF9A9A9Au));
      g.drawLine(guideX, splitHandler->getSplitGuideTop(), guideX,
                 splitHandler->getSplitGuideBottom(), 1.5f);
    }
  }
}
