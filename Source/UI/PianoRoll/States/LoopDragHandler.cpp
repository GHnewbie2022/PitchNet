#include "LoopDragHandler.h"
#include "../../PianoRollComponent.h"
#include "../../../Utils/UI/Theme.h"

// The strip is the upper part of Cubase's ruler, and behaves as it does
// (Steinberg's help, "Setting up Locator Ranges", "Moving Locator Ranges",
// "Left and Right Locators"; the user, 2026-12-02: 「loop 橫條希望行為跟
// cubase 一模一樣」):
//  - drag outside the range: a new range (pencil); inside it: the range moved
//    (hand); a locator's handle: that locator;
//  - a click inside the range, without dragging: the cycle on or off;
//  - Cmd/Ctrl-click: the left locator there; Opt/Alt-click: the right one;
//    Cmd-Opt-click: both there; Cmd-Opt and a drag: a new range anywhere,
//    inside the range too;
//  - positions snap to the grid. Setting or moving the locators leaves the
//    cycle as it was; only the click on the range (or the loop button)
//    turns it on or off. The strip works whether the cycle is on or off.

namespace {
// Cubase's pencil over the strip outside the range: 24 points, drawn at 2x,
// its point at the bottom left is where it draws.
juce::MouseCursor makePencilCursor() {
  constexpr float scale = 2.0f;
  juce::Image image(juce::Image::ARGB, 48, 48, true);
  juce::Graphics g(image);
  g.addTransform(juce::AffineTransform::scale(scale));
  const auto place =
      juce::AffineTransform::rotation(-juce::MathConstants<float>::pi / 4.0f)
          .translated(2.0f, 22.0f);
  juce::Path tip, body, end, lead;
  tip.addTriangle(0.0f, 0.0f, 5.0f, -2.6f, 5.0f, 2.6f);
  body.addRectangle(5.0f, -2.6f, 13.0f, 5.2f);
  end.addRectangle(18.0f, -2.6f, 3.0f, 5.2f);
  lead.addTriangle(0.0f, 0.0f, 1.8f, -0.95f, 1.8f, 0.95f);
  for (auto *path : {&tip, &body, &end, &lead})
    path->applyTransform(place);
  g.setColour(theme::grey(0xFFFFFFFFu));
  g.fillPath(tip);
  g.fillPath(body);
  g.setColour(theme::hue(0xFFF2A7A7u));
  g.fillPath(end);
  g.setColour(theme::grey(0xFF000000u));
  const juce::PathStrokeType stroke(1.0f);
  g.strokePath(tip, stroke);
  g.strokePath(body, stroke);
  g.strokePath(end, stroke);
  g.fillPath(lead);
  return juce::MouseCursor(image, 2, 22, scale);
}
} // namespace

LoopDragHandler::LoopDragHandler(PianoRollComponent &owner)
    : InteractionHandler(owner), pencilCursor(makePencilCursor()),
      pencilColours(theme::generation()) {}

std::optional<juce::MouseCursor> LoopDragHandler::stripCursor() const {
  switch (stripHover) {
  case StripHover::Handle:
    return juce::MouseCursor(juce::MouseCursor::LeftRightResizeCursor);
  case StripHover::Inside:
    return juce::MouseCursor(juce::MouseCursor::DraggingHandCursor);
  case StripHover::Outside:
    if (pencilColours != theme::generation()) {
      pencilCursor = makePencilCursor();
      pencilColours = theme::generation();
    }
    return pencilCursor;
  case StripHover::None:
    break;
  }
  return std::nullopt;
}

void LoopDragHandler::setLocators(double startSeconds, double endSeconds) {
  auto *project = owner_.project;
  const bool cycle = project->getLoopRange().enabled;
  project->setLoopRange(startSeconds, endSeconds);
  project->setLoopEnabled(cycle); // the cycle as it was
  if (owner_.onLoopRangeChanged)
    owner_.onLoopRangeChanged(project->getLoopRange());
  owner_.repaint();
}

bool LoopDragHandler::mouseDown(const juce::MouseEvent &e, float worldX,
                                float worldY) {
  juce::ignoreUnused(worldY);

  // Cycle editing is disabled when the plugin cannot drive the host transport
  // (non-ARA plugin mode): the range would be purely cosmetic.
  if (!owner_.viewState.cycleEditEnabled)
    return false;

  // Only handle clicks in the loop timeline area
  if (e.y < PianoRollComponent::timelineHeight ||
      e.y >= PianoRollComponent::loopStripBottom ||
      e.x < PianoRollComponent::pianoKeysWidth)
    return false;

  auto *project = owner_.project;
  if (!project)
    return false;

  float adjustedX =
      e.x - PianoRollComponent::pianoKeysWidth + static_cast<float>(owner_.scrollX);
  const double at = owner_.snapTimeToTimelineGrid(owner_.xToTime(adjustedX));
  loopDragStartX = static_cast<float>(e.x);
  const auto &loopRange = project->getLoopRange();

  // Cubase's modifier clicks: Cmd-Opt - both locators here, or a new range
  // when dragged; Cmd - the left locator here; Opt - the right one.
  const bool command = e.mods.isCommandDown(), option = e.mods.isAltDown();
  if (command && option) {
    loopDragMode = LoopDragMode::Create;
    loopDragFromAnywhere = true;
    loopDragStartSeconds = loopDragEndSeconds = at;
    owner_.repaint();
    return true;
  }
  if (command || option) {
    const bool hasRange = loopRange.endSeconds > loopRange.startSeconds;
    if (command)
      setLocators(at, hasRange ? loopRange.endSeconds : at);
    else
      setLocators(hasRange ? loopRange.startSeconds : at, at);
    return true;
  }

  if (loopRange.endSeconds > loopRange.startSeconds) {
    const float startX =
        static_cast<float>(PianoRollComponent::pianoKeysWidth) +
        owner_.timeToX(loopRange.startSeconds) -
        static_cast<float>(owner_.scrollX);
    const float endX =
        static_cast<float>(PianoRollComponent::pianoKeysWidth) +
        owner_.timeToX(loopRange.endSeconds) -
        static_cast<float>(owner_.scrollX);

    if (std::abs(static_cast<float>(e.x) - startX) <= loopHandleHitPadding) {
      loopDragMode = LoopDragMode::ResizeStart;
      loopDragStartSeconds = loopRange.startSeconds;
      loopDragEndSeconds = loopRange.endSeconds;
      owner_.repaint();
      return true;
    }
    if (std::abs(static_cast<float>(e.x) - endX) <= loopHandleHitPadding) {
      loopDragMode = LoopDragMode::ResizeEnd;
      loopDragStartSeconds = loopRange.startSeconds;
      loopDragEndSeconds = loopRange.endSeconds;
      owner_.repaint();
      return true;
    }
    if (static_cast<float>(e.x) >= startX &&
        static_cast<float>(e.x) <= endX) {
      loopDragMode = LoopDragMode::Move;
      loopDragAnchorSeconds =
          owner_.snapTimeToTimelineGrid(owner_.xToTime(adjustedX));
      loopDragOriginalStart = loopRange.startSeconds;
      loopDragOriginalEnd = loopRange.endSeconds;
      loopDragStartSeconds = loopRange.startSeconds;
      loopDragEndSeconds = loopRange.endSeconds;
      owner_.repaint();
      return true;
    }
  }

  loopDragMode = LoopDragMode::Create;
  loopDragFromAnywhere = false;
  loopDragStartSeconds = at;
  loopDragEndSeconds = loopDragStartSeconds;
  owner_.repaint();
  return true;
}

bool LoopDragHandler::mouseDrag(const juce::MouseEvent &e, float worldX,
                                float worldY) {
  juce::ignoreUnused(worldY);

  if (!owner_.viewState.cycleEditEnabled || loopDragMode == LoopDragMode::None)
    return false;

  float adjustedX =
      e.x - PianoRollComponent::pianoKeysWidth + static_cast<float>(owner_.scrollX);
  const double dragTime =
      owner_.snapTimeToTimelineGrid(owner_.xToTime(adjustedX));

  switch (loopDragMode) {
  case LoopDragMode::ResizeStart:
    loopDragStartSeconds = dragTime;
    break;
  case LoopDragMode::ResizeEnd:
    loopDragEndSeconds = dragTime;
    break;
  case LoopDragMode::Create:
    loopDragEndSeconds = dragTime;
    break;
  case LoopDragMode::Move: {
    double delta = dragTime - loopDragAnchorSeconds;
    double newStart = loopDragOriginalStart + delta;
    double newEnd = loopDragOriginalEnd + delta;

    if (owner_.project) {
      const double duration = owner_.project->getAudioData().getDuration();
      if (duration > 0.0) {
        if (newStart < 0.0) {
          newEnd -= newStart;
          newStart = 0.0;
        }
        if (newEnd > duration) {
          double overflow = newEnd - duration;
          newStart -= overflow;
          newEnd = duration;
          if (newStart < 0.0)
            newStart = 0.0;
        }
      }
    }

    loopDragStartSeconds = newStart;
    loopDragEndSeconds = newEnd;
    break;
  }
  case LoopDragMode::None:
    break;
  }

  owner_.repaint();
  return true;
}

bool LoopDragHandler::mouseUp(const juce::MouseEvent &e, float worldX,
                              float worldY) {
  juce::ignoreUnused(worldX, worldY);

  if (loopDragMode == LoopDragMode::None)
    return false;

  if (!owner_.viewState.cycleEditEnabled)
  {
    loopDragMode = LoopDragMode::None;
    owner_.repaint();
    return false;
  }

  constexpr float minDragDistance = 4.0f;
  const auto mode = loopDragMode;
  loopDragMode = LoopDragMode::None;
  const bool dragged =
      std::abs(static_cast<float>(e.x) - loopDragStartX) >= minDragDistance;

  if (!owner_.project) {
    owner_.repaint();
    return true;
  }

  if (mode == LoopDragMode::Move && !dragged) {
    // A click on the range: the cycle on or off (Cubase's).
    owner_.project->setLoopEnabled(!owner_.project->getLoopRange().enabled);
    if (owner_.onLoopRangeChanged)
      owner_.onLoopRangeChanged(owner_.project->getLoopRange());
    owner_.repaint();
    return true;
  }
  // A plain click outside the range changes nothing; Cmd-Opt-click puts
  // both locators there.
  if (mode != LoopDragMode::Create || dragged || loopDragFromAnywhere)
    setLocators(loopDragStartSeconds, loopDragEndSeconds);
  owner_.repaint();
  return true;
}

void LoopDragHandler::mouseMove(const juce::MouseEvent &e, float worldX,
                                float worldY) {
  juce::ignoreUnused(worldX, worldY);

  hoveringHandle = false;
  stripHover = StripHover::None;
  if (!owner_.viewState.cycleEditEnabled || !owner_.project ||
      e.y < PianoRollComponent::timelineHeight ||
      e.y >= PianoRollComponent::loopStripBottom ||
      e.x < PianoRollComponent::pianoKeysWidth)
    return;

  stripHover = StripHover::Outside;
  const auto &loopRange = owner_.project->getLoopRange();
  if (loopRange.endSeconds > loopRange.startSeconds) {
    const float startX =
        static_cast<float>(PianoRollComponent::pianoKeysWidth) +
        owner_.timeToX(loopRange.startSeconds) -
        static_cast<float>(owner_.scrollX);
    const float endX =
        static_cast<float>(PianoRollComponent::pianoKeysWidth) +
        owner_.timeToX(loopRange.endSeconds) -
        static_cast<float>(owner_.scrollX);

    if (std::abs(static_cast<float>(e.x) - startX) <= loopHandleHitPadding ||
        std::abs(static_cast<float>(e.x) - endX) <= loopHandleHitPadding) {
      hoveringHandle = true;
      stripHover = StripHover::Handle;
    } else if (static_cast<float>(e.x) > startX && static_cast<float>(e.x) < endX) {
      stripHover = StripHover::Inside;
    }
  }
  if (auto cursor = stripCursor())
    owner_.setMouseCursor(*cursor);
}

bool LoopDragHandler::isActive() const {
  return loopDragMode != LoopDragMode::None;
}

void LoopDragHandler::cancel() {
  loopDragMode = LoopDragMode::None;
  hoveringHandle = false;
  stripHover = StripHover::None;
}
