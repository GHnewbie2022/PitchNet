#pragma once

#include "InteractionHandler.h"

class Note;
class NoteSplitter;

/**
 * Handles note splitting interactions in Split edit mode.
 * Manages the split guide line and executes note splits on click.
 */
class SplitHandler : public InteractionHandler {
public:
  explicit SplitHandler(PianoRollComponent &owner);

  bool mouseDown(const juce::MouseEvent &e, float worldX,
                 float worldY) override;
  void mouseMove(const juce::MouseEvent &e, float worldX,
                 float worldY) override;
  bool isActive() const override { return false; }
  void cancel() override;

  // Accessors for rendering
  float getSplitGuideX() const { return splitGuideX; }
  Note *getSplitGuideNote() const { return splitGuideNote; }
  // The guide spans the note's whole coloured blob.
  float getSplitGuideTop() const { return splitGuideTop; }
  float getSplitGuideBottom() const { return splitGuideBottom; }
  bool isHoveringMergeBoundary() const { return mergeFirstNote != nullptr; }
  bool isMergeBoundary(const Note *first, const Note *second) const
  {
    return mergeFirstNote == first && mergeSecondNote == second;
  }
  void clearGuide();

private:
  // The timeline frame a click at `worldX` cuts `note` at: under the
  // pointer, or with Snap on the grid line nearest it (the user,
  // 2026-12-04: "打開 J 的狀態...仍然是任意地方而不是吸附格線"). Negative
  // where that line is not inside the note, a frame from each edge: with
  // Snap on a cut is on a line or not made, as a dragged edge is.
  double cutFrameAt(const Note &note, float worldX) const;

  float splitGuideX = -1.0f;
  Note *splitGuideNote = nullptr;
  Note *mergeFirstNote = nullptr;
  Note *mergeSecondNote = nullptr;
  float splitGuideTop = 0.0f;
  float splitGuideBottom = 0.0f;
};
