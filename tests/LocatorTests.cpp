// The left and right locators on the ruler (multi-lead plan, section 2.10;
// PianoRoll/PianoRollLocators.cpp): each triangle dragged by itself, never
// past the other; the cycle left as it was; not there unless shown (the
// plug-in's ruler as before). The real PianoRollComponent and the mouse
// calls the App gets.
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/UI/PianoRoll/PianoRollInteractionContext.h"
#include "../Source/Undo/KeyFlagEdits.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/PitchCurveProcessor.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>

namespace
{
constexpr int kFrames = 240;

// 240 frames of one steady voice and three notes: [20, 50), [50, 90), [150, 190).
void fill(Project &project)
{
  auto &audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.melSpectrogram.resize(kFrames);
  audio.denseF0.assign(kFrames, midiToFreq(60.0f));
  audio.f0 = audio.denseF0;
  audio.rawF0 = audio.denseF0;
  audio.voicedMask.assign(kFrames, true);
  audio.warpMap.setLength(static_cast<double>(kFrames));
  project.addNote(Note(20, 50, 60.0f));
  project.addNote(Note(50, 90, 62.0f));
  project.addNote(Note(150, 190, 64.0f));
  PitchCurveProcessor::rebuildBaseFromNotes(project);
  PitchCurveProcessor::refitUntouchedCurves(project, 0, kFrames);
}

// C major, then the changes given.
void setKey(Project &project, std::vector<KeyChange> changes)
{
  KeyState::confirmed(project, 0, std::move(changes)).applyTo(project);
}

juce::MouseEvent mouse(PianoRollComponent &roll, juce::Point<float> point,
                       int modifiers = juce::ModifierKeys::leftButtonModifier)
{
  return {juce::Desktop::getInstance().getMainMouseSource(), point,
          juce::ModifierKeys(modifiers), 1.0f, 0, 0, 0, 0, &roll, &roll,
          juce::Time::getCurrentTime(), point, juce::Time::getCurrentTime(), 1, true};
}

constexpr float kPixelsPerFrame = 4.0f;

// undo() and redo() say whether the audio is to be rendered again (never,
// for these), not whether there was a step: that is asked first.
void stepBack(PitchUndoManager &history)
{
  CHECK(history.canUndo());
  history.undo();
}
void stepForward(PitchUndoManager &history)
{
  CHECK(history.canRedo());
  history.redo();
}

void show(PianoRollComponent &roll, Project &project, PitchUndoManager &history)
{
  roll.setProject(&project);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(false);
  roll.setEditMode(EditMode::Select);
  roll.setPixelsPerSecond(kPixelsPerFrame * SAMPLE_RATE / HOP_SIZE);
  roll.setScrollX(0.0);
  roll.centerOnPitchRange(58.0f, 66.0f);
  roll.refreshScaleFromProject();
}

float flagX(int sourceFrame)
{
  return PianoRollComponent::pianoKeysWidth + sourceFrame * kPixelsPerFrame;
}


double secondsOf(int frame) { return frame * static_cast<double>(HOP_SIZE) / SAMPLE_RATE; }

// On the ruler, at a frame.
juce::Point<float> onRuler(int frame) { return {flagX(frame), PianoRollComponent::timelineHeight - 3.0f}; }

void drag(PianoRollComponent &roll, juce::Point<float> from, juce::Point<float> to)
{
  roll.mouseMove(mouse(roll, from, 0));
  roll.mouseDown(mouse(roll, from));
  roll.mouseDrag(mouse(roll, to));
  roll.mouseUp(mouse(roll, to, 0));
}

// 1, 2. Each by itself; not past the other; the cycle as it was.
void eachByItself(PianoRollComponent &roll)
{
  Project project;
  fill(project);
  PitchUndoManager history;
  show(roll, project, history);
  roll.setLocatorHandlesShown(true);
  project.setLoopRange(secondsOf(40), secondsOf(120));
  project.setLoopEnabled(false);
  int told = 0;
  roll.onLoopRangeChanged = [&](const LoopRange &) { ++told; };

  drag(roll, onRuler(40), onRuler(60));
  CHECK(std::abs(project.getLoopRange().startSeconds - secondsOf(60)) < 1.0e-6);
  CHECK(std::abs(project.getLoopRange().endSeconds - secondsOf(120)) < 1.0e-6);
  CHECK(!project.getLoopRange().enabled && told > 0);

  drag(roll, onRuler(120), onRuler(150));
  CHECK(std::abs(project.getLoopRange().startSeconds - secondsOf(60)) < 1.0e-6);
  CHECK(std::abs(project.getLoopRange().endSeconds - secondsOf(150)) < 1.0e-6);

  // The left past the right: a frame short of it.
  drag(roll, onRuler(60), onRuler(200));
  CHECK(std::abs(project.getLoopRange().startSeconds - secondsOf(149)) < 1.0e-6);
  CHECK(project.getLoopRange().endSeconds > project.getLoopRange().startSeconds);
  CHECK(!history.canUndo()); // no step

  // With the cycle on, it stays on.
  project.setLoopRange(secondsOf(40), secondsOf(120));
  project.setLoopEnabled(true);
  drag(roll, onRuler(120), onRuler(100));
  CHECK(project.getLoopRange().enabled);
  CHECK(std::abs(project.getLoopRange().endSeconds - secondsOf(100)) < 1.0e-6);
}

juce::Image picture(PianoRollComponent &roll)
{
  return roll.createComponentSnapshot(roll.getLocalBounds(), true, 1.0f);
}

bool sameImage(const juce::Image &a, const juce::Image &b)
{
  if (a.getWidth() != b.getWidth() || a.getHeight() != b.getHeight())
    return false;
  for (int y = 0; y < a.getHeight(); ++y)
    for (int x = 0; x < a.getWidth(); ++x)
      if (a.getPixelAt(x, y) != b.getPixelAt(x, y))
        return false;
  return true;
}

// 4. Not shown (the plug-in): the ruler as before, and no triangle to take.
void notShown(PianoRollComponent &roll)
{
  Project project;
  fill(project);
  PitchUndoManager history;
  show(roll, project, history);
  project.setLoopRange(secondsOf(40), secondsOf(120));
  roll.setLocatorHandlesShown(false);
  const auto without = picture(roll);
  roll.setLocatorHandlesShown(true);
  const auto with = picture(roll);
  CHECK(!sameImage(without, with));
  roll.setLocatorHandlesShown(false);
  CHECK(sameImage(without, picture(roll)));
  drag(roll, onRuler(40), onRuler(80));
  CHECK(std::abs(project.getLoopRange().startSeconds - secondsOf(40)) < 1.0e-6 ||
        std::abs(project.getLoopRange().endSeconds - secondsOf(120)) > 1.0e-6); // not the left triangle
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  {
    PianoRollComponent roll;
    roll.setSize(1100, 400);
    eachByItself(roll);
    notShown(roll);
  }
  std::printf("LocatorTests: all passed\n");
  return 0;
}
