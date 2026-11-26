// The other leads' notes, faint on the canvas (multi-lead plan, section
// 2.5): a pinned preview drawn outside Track mode only when switched on (the
// plug-in's canvas as before); never clickable; let go before its Project is.
// The real PianoRollComponent and the mouse calls the App gets.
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


juce::Image picture(PianoRollComponent &roll)
{
  return roll.createComponentSnapshot(roll.getLocalBounds(), true, 1.0f);
}

int differing(const juce::Image &a, const juce::Image &b)
{
  int count = 0;
  for (int y = 0; y < a.getHeight(); ++y)
    for (int x = 0; x < a.getWidth(); ++x)
      if (a.getPixelAt(x, y) != b.getPixelAt(x, y))
        ++count;
  return count;
}

// Another lead: one note at 63 over frames [100, 140), where the edited one has none.
std::unique_ptr<Project> other()
{
  auto project = std::make_unique<Project>();
  auto &audio = project->getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.melSpectrogram.resize(kFrames);
  audio.denseF0.assign(kFrames, midiToFreq(63.0f));
  audio.f0 = audio.denseF0;
  audio.rawF0 = audio.denseF0;
  audio.voicedMask.assign(kFrames, true);
  audio.warpMap.setLength(static_cast<double>(kFrames));
  project->addNote(Note(100, 140, 63.0f));
  PitchCurveProcessor::rebuildBaseFromNotes(*project);
  return project;
}

MainViewRegionPreviewList previewOf(Project &lead)
{
  MainViewRegionPreview preview;
  preview.key = "B";
  preview.pinned = true;
  preview.hasContent = true;
  preview.startSeconds = 0.0;
  preview.endSeconds = kFrames * static_cast<double>(HOP_SIZE) / SAMPLE_RATE;
  preview.outlineColour = juce::Colours::orange;
  preview.project = std::shared_ptr<Project>(&lead, [](Project *) {});
  return std::make_shared<std::vector<MainViewRegionPreview>>(std::vector<MainViewRegionPreview>{preview});
}

void faintNotes(PianoRollComponent &roll)
{
  Project project;
  fill(project);
  PitchUndoManager history;
  show(roll, project, history);
  auto lead = other();
  const auto bare = picture(roll);

  // 1. Not switched on (the plug-in's canvas): drawn as if it were not there.
  roll.setRegionPreviews(previewOf(*lead));
  CHECK(differing(bare, picture(roll)) == 0);

  // 2. Switched on: the other lead's note is there; the edited one's as before.
  roll.setPinnedPreviewsOutsideTrackView(true);
  const auto withOther = picture(roll);
  CHECK(differing(bare, withOther) > 100);
  roll.setRegionPreviews(nullptr);
  CHECK(differing(bare, picture(roll)) == 0);
  roll.setRegionPreviews(previewOf(*lead));

  // 3. Pressed where the faint note is: nothing selected, no step.
  for (auto &note : project.getNotes())
    note.setSelected(false);
  const juce::Point<float> at{PianoRollComponent::pianoKeysWidth + 120 * kPixelsPerFrame,
                              PianoRollComponent::headerHeight +
                                  (MAX_MIDI_NOTE - 63.0f) * roll.getPixelsPerSemitone() -
                                  static_cast<float>(roll.getScrollY()) + 4.0f};
  roll.mouseMove(mouse(roll, at, 0));
  roll.mouseDown(mouse(roll, at));
  roll.mouseUp(mouse(roll, at, 0));
  for (const auto &note : project.getNotes())
    CHECK(!note.isSelected());
  CHECK(!history.canUndo());
  CHECK(!lead->getNotes()[0].isSelected());

  // 4. Let go first, then its Project: drawn again without trouble.
  roll.setRegionPreviews(nullptr);
  lead.reset();
  (void)picture(roll);
  roll.setPinnedPreviewsOutsideTrackView(false);
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  {
    PianoRollComponent roll;
    roll.setSize(1100, 400);
    faintNotes(roll);
  }
  std::printf("PinnedLeadTests: all passed\n");
  return 0;
}
