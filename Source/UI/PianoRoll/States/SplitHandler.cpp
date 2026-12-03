#include "SplitHandler.h"
#include "../../PianoRollComponent.h"
#include "../NoteSplitter.h"

SplitHandler::SplitHandler(PianoRollComponent &owner)
    : InteractionHandler(owner) {}

bool SplitHandler::mouseDown(const juce::MouseEvent &e, float worldX,
                             float worldY) {
  if (!owner_.isCanvasPoint(e))
    return false;

  if (mergeFirstNote && mergeSecondNote &&
      owner_.noteSplitter->mergeNotes(mergeFirstNote, mergeSecondNote))
  {
    clearGuide();
    return true;
  }

  Note *note = owner_.findNoteForSplitAt(worldX, worldY);
  if (note) {
    const double frame = cutFrameAt(*note, worldX);
    if (frame >= 0.0)
      owner_.noteSplitter->splitNoteAtExactFrame(note, frame);
    return true;
  }
  return false;
}

double SplitHandler::cutFrameAt(const Note &note, float worldX) const {
  const double pointer = static_cast<double>(worldX) / owner_.pixelsPerSecond *
                         SAMPLE_RATE / HOP_SIZE;
  if (!owner_.snapsWarpFrames())
    return pointer;
  const double snapped = owner_.snapWarpFrame(pointer);
  if (snapped < note.getExactStartFrame() + 1.0 ||
      snapped > note.getExactEndFrame() - 1.0)
    return -1.0;
  return snapped;
}

void SplitHandler::mouseMove(const juce::MouseEvent &e, float worldX,
                             float worldY) {
  if (!owner_.isCanvasPoint(e)) {
    clearGuide();
    return;
  }

  if (!owner_.project) {
    clearGuide();
    return;
  }

  const auto mergeNotes =
      owner_.noteSplitter->findMergeableNotesAt(worldX, worldY);
  Note *const nextMergeFirst = mergeNotes.first;
  Note *const nextMergeSecond = mergeNotes.second;
  float nextTop = 0.0f, nextBottom = 0.0f;
  Note *nextGuideNote =
      nextMergeFirst ? nullptr
                     : owner_.findNoteForSplitAt(worldX, worldY, &nextTop,
                                                 &nextBottom);
  // The line is drawn where a click would cut: on the grid with Snap on.
  const double cutFrame =
      nextGuideNote ? cutFrameAt(*nextGuideNote, worldX) : -1.0;
  if (cutFrame < 0.0)
    nextGuideNote = nullptr;
  splitGuideTop = nextTop;
  splitGuideBottom = nextBottom;
  const float nextGuideX =
      nextGuideNote ? static_cast<float>(cutFrame * HOP_SIZE / SAMPLE_RATE *
                                         owner_.pixelsPerSecond)
                    : -1.0f;

  const bool hoverChanged =
      nextMergeFirst != mergeFirstNote || nextMergeSecond != mergeSecondNote ||
      nextGuideNote != splitGuideNote || nextGuideX != splitGuideX;

  mergeFirstNote = nextMergeFirst;
  mergeSecondNote = nextMergeSecond;
  splitGuideNote = nextGuideNote;
  splitGuideX = nextGuideX;

  if (hoverChanged)
    owner_.repaint();
}

void SplitHandler::cancel() { clearGuide(); }

void SplitHandler::clearGuide() {
  const bool hadHover = splitGuideX >= 0 || splitGuideNote != nullptr ||
                        mergeFirstNote != nullptr || mergeSecondNote != nullptr;
  splitGuideX = -1.0f;
  splitGuideNote = nullptr;
  mergeFirstNote = nullptr;
  mergeSecondNote = nullptr;
  if (hadHover)
    owner_.repaint();
}
