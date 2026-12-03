#include "PitchCurveRenderer.h"
#include "PaintCulling.h"
#include "PitchEditor.h"
#include "States/SelectHandler.h"
#include "../../Audio/BreathSibilanceAnalysis.h"
#include "../../Utils/BasePitchCurve.h"
#include "../../Utils/PitchCurveProcessor.h"
#include "../../Utils/Constants.h"
#include "../../Utils/UI/Theme.h"

#include <algorithm>
#include <cmath>

void PitchCurveRenderer::beginMacroPreview(const std::vector<Note*>& notes)
{
  if (!project || !macroPreview.empty()) return;
  updateBasePitchCacheIfNeeded();
  for (const auto* note : notes)
    if (note)
    {
      macroPreview.emplace(note, MacroPreview{note->getMidiNote(), note->getPitchDrift(),
          PitchCurveProcessor::getDriftPreviewResponse(*project, *note),
          note->getMidiNote(), note->getPitchDrift()});
      macroNotes.push_back(note);
    }
  std::sort(macroNotes.begin(), macroNotes.end(), [](const Note* a, const Note* b)
  { return a->getStartFrame() < b->getStartFrame(); });
  lastMacroPreviewUpdate = 0.0;
}

float PitchCurveRenderer::macroOffset(const Note& note, int frame, bool includeDrift) const
{
  const auto it = macroPreview.find(&note);
  if (it == macroPreview.end()) return 0.0f;
  const auto& preview = it->second;
  float offset = preview.displayMidi - preview.midi;
  const int local = frame - note.getStartFrame();
  if (includeDrift && local >= 0 && local < static_cast<int>(preview.driftResponse.size()))
    offset += (preview.displayDrift - preview.drift) * preview.driftResponse[static_cast<size_t>(local)];
  return offset;
}

void PitchCurveRenderer::invalidateBasePitchCache()
{
  cacheInvalidated = true;
  cachedNoteCount = 0;
  cachedBasePitch.clear();
  cachedBasePitch.shrink_to_fit();
}

void PitchCurveRenderer::updateBasePitchCacheIfNeeded()
{
  if (!project)
  {
    cachedBasePitch.clear();
    cachedNoteCount = 0;
    cachedTotalFrames = 0;
    return;
  }

  const auto &notes = project->getNotes();
  const auto &audioData = project->getAudioData();
  const int totalFrames = static_cast<int>(audioData.f0.size());

  size_t currentNoteCount = 0;
  for (const auto &note : notes)
  {
    if (!note.isRest())
      ++currentNoteCount;
  }

  // Note: precise check would compare note positions/pitches but is expensive.
  if (cacheInvalidated || cachedNoteCount != currentNoteCount ||
      cachedTotalFrames != totalFrames || cachedBasePitch.empty())
  {
    if (currentNoteCount > 0 && totalFrames > 0)
    {
      std::vector<BasePitchCurve::NoteSegment> noteSegments;
      noteSegments.reserve(currentNoteCount);
      for (const auto &note : notes)
      {
        if (!note.isRest())
        {
          noteSegments.push_back(
              {note.getStartFrame(), note.getEndFrame(), note.getMidiNote(),
               note.getStartOffset(), note.getEndOffset()});
        }
      }

      if (!noteSegments.empty())
      {
        cachedBasePitch =
            BasePitchCurve::generateForNotes(noteSegments, totalFrames);
        cachedNoteCount = currentNoteCount;
        cachedTotalFrames = totalFrames;
        cacheInvalidated = false;
      }
      else
      {
        cachedBasePitch.clear();
        cachedNoteCount = 0;
        cachedTotalFrames = 0;
        cacheInvalidated = false;
      }
    }
    else
    {
      cachedBasePitch.clear();
      cachedNoteCount = 0;
      cachedTotalFrames = 0;
      cacheInvalidated = false;
    }
  }
}

void PitchCurveRenderer::draw(juce::Graphics &g, const Params &params)
{
  if (!project || !coordMapper)
    return;

  if (params.hidePitchCurves)
    return;

  const double now = juce::Time::getMillisecondCounterHiRes();
  if (!macroPreview.empty() && now - lastMacroPreviewUpdate >= 33.0)
  {
    for (auto& entry : macroPreview)
    {
      entry.second.displayMidi = entry.first->getMidiNote();
      entry.second.displayDrift = entry.first->getPitchDrift();
    }
    lastMacroPreviewUpdate = now;
  }
  const auto &audioData = project->getAudioData();
  if (audioData.f0.empty())
    return;

  const float pixelsPerSecond = coordMapper->getPixelsPerSecond();
  const float pixelsPerSemitone = coordMapper->getPixelsPerSemitone();
  const double scrollX = coordMapper->getScrollX();

  const float globalOffset = project->getGlobalPitchOffset();

  // Draw the same composed pitch used by synthesis. basePitch already includes
  // any per-note pitch offset, including the live drag preview.
  if (params.showDeltaPitch)
  {
    const auto curveColour =
        greyscale ? APP_COLOR_PITCH_CURVE.withSaturation(0.0f)
                  : APP_COLOR_PITCH_CURVE;
    g.setColour(curveColour.withMultipliedAlpha(
        juce::jlimit(0.0f, 1.0f, params.pitchCurveAlpha)));

    juce::Path path;
    bool pathStarted = false;
    auto strokeCurrentPath = [&]()
    {
      if (pathStarted)
        g.strokePath(path, juce::PathStrokeType(2.0f));
      path.clear();
      pathStarted = false;
    };

    // Breath and sibilance frames break the curve. Inside the dashNoise range
    // they are drawn dashed instead, one run at a time: createDashedStroke
    // joins the separate sub-paths of a single path with straight lines.
    juce::Path dashedRun;
    bool dashedStarted = false;
    auto strokeDashedRun = [&]()
    {
      if (dashedStarted)
      {
        const float dashLengths[] = {5.0f, 4.0f};
        juce::Path dashes;
        juce::PathStrokeType(2.0f).createDashedStroke(dashes, dashedRun,
                                                      dashLengths, 2);
        g.fillPath(dashes);
      }
      dashedRun.clear();
      dashedStarted = false;
    };
    juce::Point<float> previousPoint;
    bool hasPreviousPoint = false;
    bool previousWasDashed = false;
    auto breakCurve = [&]()
    {
      strokeCurrentPath();
      strokeDashedRun();
      hasPreviousPoint = false;
    };

    const Note *previousNote = nullptr;
    // Two notes touch where one's right edge is the other's left one - where
    // the edges are, between two frames or not (a right edge dragged a
    // quarter of a frame back no longer touches the next note).
    const auto touching = [](const Note &left, const Note &right)
    {
      if (left.hasTimingPreview() || right.hasTimingPreview())
        return std::abs(right.getShownStartFrame() - left.getShownEndFrame()) < 0.001f;
      return std::abs(right.getExactStartFrame() - left.getExactEndFrame()) < 0.001;
    };

    // Only build path geometry for notes that can touch the viewport. Without
    // this, every repaint (drag, zoom, scroll) walked and stroked the pitch
    // curve of the entire project, which scales with song length and is
    // especially costly with the Direct2D renderer (geometry is rebuilt and
    // tessellated per frame). Path coordinates are in world space, so the
    // visible range is [scrollX, scrollX + componentWidth].
    // Within that, only what can reach the area being repainted - a strip a
    // few points wide as the playhead moves (PaintCulling.h); 32 points past
    // it on each side, further than a join of the 2-point line reaches. Not
    // while a drawn line has dashed stretches: a dash starts where its run
    // does, and cutting a run short would shift its dashes in the strip.
    const bool cullToClip = paintculling::enabled() &&
                            params.dashNoiseFirstFrame > params.dashNoiseLastFrame;
    const auto reachable = paintculling::reachableSpan(g, 32.0f);
    const double viewLeft =
        cullToClip ? std::max(scrollX, static_cast<double>(reachable.first)) : scrollX;
    const double viewRight =
        cullToClip ? std::min(scrollX + params.componentWidth,
                              static_cast<double>(reachable.second))
                   : scrollX + params.componentWidth;
    constexpr float cullPaddingPx = 16.0f;
    const float cullLeft = static_cast<float>(viewLeft) - cullPaddingPx;
    const float cullRight = static_cast<float>(viewRight) + cullPaddingPx;

    const auto &notes = project->getNotes();
    for (size_t noteIndex = 0; noteIndex < notes.size(); ++noteIndex)
    {
      const auto &note = notes[noteIndex];
      if (note.isRest())
        continue;

      {
        const float cullStartFrame = note.getVisualStartFrame();
        const float cullEndFrame = note.getVisualEndFrame();
        const float noteLeft =
            framesToSeconds(std::min(cullStartFrame, cullEndFrame) - 1.0f) *
            pixelsPerSecond;
        const float noteRight =
            framesToSeconds(std::max(cullStartFrame, cullEndFrame) + 1.0f) *
            pixelsPerSecond;
        if (noteRight < cullLeft || noteLeft > cullRight)
        {
          // Break the polyline here so the next visible note does not join
          // across the skipped (off-screen) span.
          breakCurve();
          previousNote = nullptr;
          continue;
        }
      }

      const int startFrame = note.getStartFrame();
      const int endFrame =
          std::min(note.getEndFrame(), static_cast<int>(audioData.f0.size()));
      const float visualStartFrame = note.getVisualStartFrame();
      const float visualEndFrame = note.getVisualEndFrame();
      // Touching notes join, whichever analysis chunk each came from: the
      // chunks only fed the model, and a note stretched across the silence
      // between two of them touches the next one.
      const bool continuesPreviousPath =
          previousNote != nullptr && touching(*previousNote, note);
      const Note *nextNote = nullptr;
      for (size_t next = noteIndex + 1; next < notes.size() && nextNote == nullptr; ++next)
        if (!notes[next].isRest())
          nextNote = &notes[next];
      const bool continuesIntoNext = nextNote != nullptr && touching(note, *nextNote);

      if (!continuesPreviousPath)
        breakCurve();

      // The curve is laid out over the note's committed frames and read
      // through its time map (NoteTiming.h), as the synthesizer reads it.
      // While a timing drag is in progress, each frame is drawn where the
      // same recorded frame will play: a stretched vowel spreads out, the
      // consonants keep their width.
      const auto committed = notetiming::forNote(audioData, note);
      const bool previewing = note.hasTimingPreview() &&
                              note.getSrcDurationFrames() > 0 &&
                              note.getDurationFrames() > 0 &&
                              visualEndFrame > visualStartFrame;
      const auto onScreen = previewing
                                ? notetiming::forNoteOnScreen(audioData, note)
                                : notetiming::TimeMap{};
      const auto visualFrameOf = [&](int frame)
      {
        if (!previewing)
          return static_cast<float>(frame);
        return static_cast<float>(
            onScreen.destinationAt(
                committed.sourceAt(static_cast<double>(frame) + 0.5)) -
            0.5);
      };
      const auto committedFrameOf = [&](double visualFrame)
      {
        if (!previewing)
          return visualFrame;
        return committed.destinationAt(onScreen.sourceAt(visualFrame + 0.5)) -
               0.5;
      };

      // Clip long notes to the viewport before constructing the path.
      int firstVisible = startFrame;
      int lastVisible = endFrame;
      if (visualEndFrame > visualStartFrame)
      {
        const double left = viewLeft / pixelsPerSecond * audioData.sampleRate / HOP_SIZE;
        const double right = viewRight / pixelsPerSecond * audioData.sampleRate / HOP_SIZE;
        firstVisible = std::max(startFrame, static_cast<int>(
            std::floor(committedFrameOf(left))) - 1);
        lastVisible = std::min(endFrame, static_cast<int>(
            std::ceil(committedFrameOf(right))) + 1);
      }
      // The pitch drawn at a frame of the note; 0 where there is none.
      const auto midiAt = [&](int i)
      {
        if (params.midiCurveOverride &&
            i < static_cast<int>(params.midiCurveOverride->size()))
          return (*params.midiCurveOverride)[static_cast<size_t>(i)] + globalOffset;
        const float baseMidi =
            (i < static_cast<int>(audioData.basePitch.size()))
                ? audioData.basePitch[static_cast<size_t>(i)]
                : ((i < static_cast<int>(audioData.f0.size()) &&
                    audioData.f0[static_cast<size_t>(i)] > 0.0f)
                       ? freqToMidi(audioData.f0[static_cast<size_t>(i)])
                       : 0.0f);
        const float deltaMidi =
            (i < static_cast<int>(audioData.deltaPitch.size()))
                ? audioData.deltaPitch[static_cast<size_t>(i)]
                : 0.0f;
        return baseMidi + deltaMidi + globalOffset + macroOffset(note, i, true);
      };
      const auto noiseAt = [&](int i)
      {
        return breathsibilance::isNoise(
            breathsibilance::labelAtNoteFrame(audioData, committed, i));
      };
      const auto dashedAt = [&](int i)
      {
        return noiseAt(i) && i >= params.dashNoiseFirstFrame &&
               i <= params.dashNoiseLastFrame;
      };
      // Whether the note has a point of the line at that frame.
      const auto drawnAt = [&](int i)
      {
        return i >= startFrame && i < endFrame && midiAt(i) > 0.0f &&
               (!noiseAt(i) || dashedAt(i));
      };
      // One frame past an end of the note, where the note has no pitch of
      // its own: the recording goes on as it does, from where the note's
      // line is at that end (an unedited note's line is the recording, so
      // this is the point the line gets when the edge is dragged over that
      // frame). Level where the recording has no pitch there, or jumps.
      // The recording's own pitch (denseF0, by recorded frame), not the
      // pitch being played (f0): past a note that is what the notes and the
      // gaps around it were made to play.
      const auto midiBeyond = [&](int outside, int edge, float edgeMidi)
      {
        const auto &recording =
            audioData.denseF0.empty() ? audioData.f0 : audioData.denseF0;
        const auto recorded = [&](int f)
        {
          return f >= 0 && f < static_cast<int>(recording.size()) &&
                         recording[static_cast<size_t>(f)] > 0.0f
                     ? freqToMidi(recording[static_cast<size_t>(f)])
                     : 0.0f;
        };
        // The recorded frame the note's nearest frame plays, and on from it.
        const int inside = std::clamp(edge, startFrame, std::max(startFrame, endFrame - 1));
        const int source = static_cast<int>(std::lround(
            committed.sourceAt(static_cast<double>(inside) + 0.5) - 0.5));
        const float there = recorded(source + outside - inside);
        const float here = recorded(source + edge - inside);
        if (!(there > 0.0f) || !(here > 0.0f) || std::abs(there - here) > 1.0f)
          return edgeMidi;
        return edgeMidi + there - here;
      };
      // Where between two frames each edge is (Note::getStartOffset). The
      // body is drawn there, and so is the line (2026-12-04, the user: the
      // body moved smoothly with a dragged edge, "音符裡面的白線卻還是不連續
      // 整數的感覺"): it runs from the note's left edge to its right one, on
      // the way between the two frames either side of each.
      // To the right edge: the line used to end at the note's last frame, a
      // frame short of that edge, which only the join to a touching note
      // hid (the user, 2026-12-04: with the edge dragged off the next note
      // "白線就會突然斷開且少一段", then "與右側邊界固定一個空間值").
      // An edge two notes share is drawn through as it always was, frame to
      // frame: the pitch there is what the two play, and the line has it.
      const float startOffset = previewing ? 0.0f : note.getStartOffset();
      const float endOffset = previewing ? 0.0f : note.getEndOffset();
      const bool startsAtEdge = endFrame - startFrame >= 2 && !continuesPreviousPath;
      const bool endsAtEdge = !continuesIntoNext && endFrame == note.getEndFrame();

      const auto addPoint = [&](float frameX, float midi, bool dashed)
      {
        const float x = framesToSeconds(frameX) * pixelsPerSecond;
        const float y = coordMapper->midiToY(midi) + pixelsPerSemitone * 0.5f;
        const juce::Point<float> point(x, y);
        if (dashed || (hasPreviousPoint && previousWasDashed))
        {
          // Any segment touching a dashed frame is dashed, so the solid and
          // dashed runs meet without a gap.
          if (!dashedStarted)
          {
            dashedRun.startNewSubPath(hasPreviousPoint ? previousPoint
                                                       : point);
            dashedStarted = true;
          }
          dashedRun.lineTo(point);
          if (dashed)
          {
            strokeCurrentPath();
          }
          else
          {
            strokeDashedRun();
            path.startNewSubPath(point);
            pathStarted = true;
          }
        }
        else if (!pathStarted)
        {
          path.startNewSubPath(point);
          pathStarted = true;
        }
        else
        {
          path.lineTo(point);
        }
        previousPoint = point;
        previousWasDashed = dashed;
        hasPreviousPoint = true;
      };

      for (int i = firstVisible; i < lastVisible; ++i)
      {
        const float finalMidi = midiAt(i);
        const bool noise = noiseAt(i);
        const bool dashed = dashedAt(i);
        if (finalMidi > 0.0f && (!noise || dashed))
        {
          float frameX = visualFrameOf(i);
          float midi = finalMidi;
          if (startsAtEdge && i == startFrame && startOffset != 0.0f)
          {
            if (startOffset > 0.0f)
            {
              // The edge is past this frame: the line starts at the edge.
              if (drawnAt(i + 1))
              {
                frameX += startOffset;
                midi += (midiAt(i + 1) - finalMidi) * startOffset;
              }
            }
            else
            {
              // ...before it: the line comes in from the edge.
              addPoint(frameX + startOffset,
                       finalMidi + (midiBeyond(i - 1, i, finalMidi) - finalMidi) *
                                       -startOffset,
                       dashed);
            }
          }
          addPoint(frameX, midi, dashed);
          if (endsAtEdge && i == endFrame - 1)
          {
            // On to the right edge: half a frame to a frame and a half past
            // the last frame, the way the recording goes there.
            const float lastX = visualFrameOf(i);
            const float next = midiBeyond(i + 1, i, finalMidi);
            if (previewing)
            {
              if (visualEndFrame > lastX)
                addPoint(visualEndFrame, next, dashed);
            }
            else
            {
              const float reach = 1.0f + endOffset;
              if (reach <= 1.0f)
              {
                addPoint(lastX + reach, finalMidi + (next - finalMidi) * reach, dashed);
              }
              else
              {
                addPoint(lastX + 1.0f, next, dashed);
                addPoint(lastX + reach,
                         next + (midiBeyond(i + 2, i + 1, next) - next) * (reach - 1.0f),
                         dashed);
              }
            }
          }
        }
        else
        {
          breakCurve();
        }
      }

      previousNote = &note;
    }

    strokeCurrentPath();
    strokeDashedRun();
  }

  auto drawHzDebugCurve =
      [&](const std::vector<float> &curve, juce::Colour colour,
          float strokeWidth, float midiOffset = 0.0f)
  {
    if (curve.empty())
      return;

    const double visibleStartTime = scrollX / pixelsPerSecond;
    const double visibleEndTime = (scrollX + params.componentWidth) / pixelsPerSecond;
    const int visStartFrame =
        std::max(0, static_cast<int>(visibleStartTime * audioData.sampleRate /
                                     HOP_SIZE));
    const int visEndFrame = std::min(
        static_cast<int>(curve.size()),
        static_cast<int>(visibleEndTime * audioData.sampleRate / HOP_SIZE) + 1);

    g.setColour(colour);
    juce::Path path;
    bool pathStarted = false;

    for (int i = visStartFrame; i < visEndFrame; ++i)
    {
      const float f0 = curve[static_cast<size_t>(i)];
      if (f0 <= 0.0f)
      {
        pathStarted = false;
        continue;
      }

      const float midi = freqToMidi(f0) + midiOffset;
      const float x = framesToSeconds(i) * pixelsPerSecond;
      const float y = coordMapper->midiToY(midi) + pixelsPerSemitone * 0.5f;
      if (!pathStarted)
      {
        path.startNewSubPath(x, y);
        pathStarted = true;
      }
      else
      {
        path.lineTo(x, y);
      }
    }

    g.strokePath(path, juce::PathStrokeType(strokeWidth));
  };

  if (params.showActualF0Debug)
  {
    drawHzDebugCurve(audioData.rawF0, juce::Colours::aqua.withAlpha(0.90f),
                     1.7f);
  }

  if (params.showCleanedF0Debug)
  {
    drawHzDebugCurve(audioData.cleanedF0,
                     juce::Colours::orange.withAlpha(0.90f), 1.7f);
  }

  if (params.showUvInterpolationDebug)
  {
    drawHzDebugCurve(audioData.denseF0,
                     juce::Colours::magenta.withAlpha(0.86f), 1.7f);
  }

  if (params.showVocoderF0Debug)
  {
    const auto vocoderF0 = project->getAdjustedF0();
    if (!vocoderF0.empty())
      drawHzDebugCurve(vocoderF0, juce::Colours::lime.withAlpha(0.86f), 2.0f);
    else
      drawHzDebugCurve(audioData.f0, juce::Colours::lime.withAlpha(0.86f),
                       2.0f, globalOffset);
  }

  // Draw base pitch curve as dashed line. Uses cached base pitch to avoid
  // expensive recalculation on every repaint.
  if (params.showBasePitch)
  {
    const bool useLiveBasePreview =
        selectHandler && pitchEditor &&
        (selectHandler->isSingleNoteDragging() || pitchEditor->isDraggingMultiNotes());
    if (!useLiveBasePreview)
      updateBasePitchCacheIfNeeded();

    const auto &basePitchCurve =
        useLiveBasePreview ? audioData.basePitch : cachedBasePitch;
    if (!basePitchCurve.empty())
    {
      const double visibleStartTime = scrollX / pixelsPerSecond;
      const double visibleEndTime = (scrollX + params.componentWidth) / pixelsPerSecond;
      const int visStartFrame =
          std::max(0, static_cast<int>(visibleStartTime * audioData.sampleRate /
                                       HOP_SIZE));
      const int visEndFrame = std::min(
          static_cast<int>(basePitchCurve.size()),
          static_cast<int>(visibleEndTime * audioData.sampleRate / HOP_SIZE) + 1);

      g.setColour((greyscale ? APP_COLOR_SECONDARY.withSaturation(0.0f)
                             : APP_COLOR_SECONDARY)
                      .withAlpha(0.6f));
      juce::Path basePath;
      bool basePathStarted = false;

      for (int i = visStartFrame; i < visEndFrame; ++i)
      {
        if (i >= 0 && i < static_cast<int>(basePitchCurve.size()))
        {
          float baseMidi = basePitchCurve[static_cast<size_t>(i)];
          if (!macroNotes.empty())
          {
            auto it = std::upper_bound(macroNotes.begin(), macroNotes.end(), i,
                [](int frame, const Note* note) { return frame < note->getStartFrame(); });
            if (it != macroNotes.begin())
            {
              const auto* note = *std::prev(it);
              if (i < note->getEndFrame())
                baseMidi += macroOffset(*note, i, false);
            }
          }
          if (baseMidi > 0.0f)
          {
            const float x = framesToSeconds(i) * pixelsPerSecond;
            const float y = coordMapper->midiToY(baseMidi) +
                            pixelsPerSemitone * 0.5f;

            if (!basePathStarted)
            {
              basePath.startNewSubPath(x, y);
              basePathStarted = true;
            }
            else
            {
              basePath.lineTo(x, y);
            }
          }
          else if (basePathStarted)
          {
            // Break path at unvoiced regions - draw current segment before
            // breaking.
            juce::Path dashedPath;
            juce::PathStrokeType stroke(1.5f);
            const float dashLengths[] = {4.0f, 4.0f};
            stroke.createDashedStroke(dashedPath, basePath, dashLengths, 2);
            g.strokePath(dashedPath, juce::PathStrokeType(1.5f));
            basePath.clear();
            basePathStarted = false;
          }
        }
      }

      if (basePathStarted)
      {
        juce::Path dashedPath;
        juce::PathStrokeType stroke(1.5f);
        const float dashLengths[] = {4.0f, 4.0f};
        stroke.createDashedStroke(dashedPath, basePath, dashLengths, 2);
        g.strokePath(dashedPath, juce::PathStrokeType(1.5f));
      }
    }
  }
}
