// The other leads' notes, faint on the canvas (multi-lead plan, section
// 2.5): a pinned preview drawn outside Track mode only when switched on (the
// plug-in's canvas as before); never clickable; let go before its Project is.
// The real PianoRollComponent and the mouse calls the App gets.
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/UI/Main/MenuHandler.h"
#include "../Source/UI/ToolbarComponent.h"
#include "../Source/UI/PianoRoll/PianoRollInteractionContext.h"
#include "../Source/Undo/KeyFlagEdits.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/PitchCurveProcessor.h"
#include "../Source/Utils/ScaleUtils.h"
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

// How notes are coloured (the standalone's View menu, the user, 2026-11-28):
// by pitch accuracy (the plug-in's, and the start), in the edited lead's
// track colour - the other leads' faint ones in theirs - or by the key each
// note is sung in.
void noteColours(PianoRollComponent &roll)
{
  const juce::Colour blue(0xFF1983E0u), red(0xFFF95D5Du);
  // A pitch in a key, on the reference's grid; none or chromatic: all are.
  CHECK(NoteRenderer::inKey(60.0f, 440, 0, ScaleMode::Major) && !NoteRenderer::inKey(61.0f, 440, 0, ScaleMode::Major));
  CHECK(NoteRenderer::inKey(61.4f, 440, 2, ScaleMode::Major) && !NoteRenderer::inKey(60.4f, 440, 2, ScaleMode::Major));
  const float sharp = ScaleUtils::getReferenceOffsetSemitones(446);
  CHECK(NoteRenderer::inKey(60.0f + sharp + 0.4f, 446, 0, ScaleMode::Major) &&
        !NoteRenderer::inKey(61.0f + sharp - 0.4f, 446, 0, ScaleMode::Major));
  CHECK(NoteRenderer::inKey(61.0f, 440, -1, ScaleMode::Major) && NoteRenderer::inKey(61.0f, 440, 0, ScaleMode::Chromatic));

  Project project;
  fill(project);
  project.addNote(Note(100, 140, 61.0f)); // C#: out of C major
  project.addNote(Note(200, 230, 65.0f)); // F: in C major, out of D major
  setKey(project, {});
  project.setScaleMode(ScaleMode::Major); // C major shown, as the toolbar picks it
  PitchUndoManager history;
  show(roll, project, history);
  const auto noteAt = [&](float midi) -> const Note &
  {
    for (const auto &note : project.getNotes())
      if (std::abs(note.getMidiNote() - midi) < 0.01f)
        return note;
    return project.getNotes().front();
  };

  // As it was: the pitch's accuracy (all on a semitone: blue).
  CHECK(roll.getNoteColouring() == NoteRenderer::Colouring::accuracy);
  CHECK(roll.noteBodyColour(noteAt(61.0f)) == blue && roll.noteBodyColour(noteAt(60.0f)) == blue);

  // By the key: C# out of C major red, the rest blue.
  roll.setNoteColouring(NoteRenderer::Colouring::key, {});
  CHECK(roll.noteBodyColour(noteAt(61.0f)) == red);
  for (const float in : {60.0f, 62.0f, 64.0f, 65.0f})
    CHECK(roll.noteBodyColour(noteAt(in)) == blue);
  // D major from frame 150: E still in, F out; C# before the change still out.
  setKey(project, {KeyChange{150, 2, ScaleMode::Major}});
  roll.refreshScaleFromProject();
  CHECK(roll.keyAt(0.0).first == 0 && roll.keyAt(250.0 * HOP_SIZE / SAMPLE_RATE).first == 2);
  CHECK(roll.noteBodyColour(noteAt(64.0f)) == blue && roll.noteBodyColour(noteAt(65.0f)) == red &&
        roll.noteBodyColour(noteAt(61.0f)) == red);

  // The track's colour: every note of the edited lead in it.
  const juce::Colour own(0xFF7FA7C9u);
  roll.setNoteColouring(NoteRenderer::Colouring::track, own);
  for (const float midi : {60.0f, 61.0f, 65.0f})
    CHECK(roll.noteBodyColour(noteAt(midi)) == own.brighter(0.3f));

  // The other lead's faint note: grey, but in its own colour under track colouring.
  auto lead = other();
  roll.setPinnedPreviewsOutsideTrackView(true);
  roll.setRegionPreviews(previewOf(*lead));
  const juce::Point<int> body(static_cast<int>(PianoRollComponent::pianoKeysWidth + 120 * kPixelsPerFrame),
                              static_cast<int>(PianoRollComponent::headerHeight +
                                               (MAX_MIDI_NOTE - 63.0f) * roll.getPixelsPerSemitone() -
                                               static_cast<float>(roll.getScrollY()) +
                                               roll.getPixelsPerSemitone() * 0.5f) -
                                  10); // off its centre line (its pitch curve, white)
  const auto inTrack = picture(roll).getPixelAt(body.x, body.y);
  CHECK(inTrack.getSaturation() > 0.25f && std::abs(inTrack.getHue() - juce::Colours::orange.getHue()) < 0.05f);
  roll.setNoteColouring(NoteRenderer::Colouring::accuracy, own);
  CHECK(picture(roll).getPixelAt(body.x, body.y).getSaturation() < 0.05f);
  roll.setRegionPreviews(nullptr);
  lead.reset();
  roll.setPinnedPreviewsOutsideTrackView(false);
}

// Where it is chosen: the standalone's menu bar, View, "Note colour" - the
// three, the one in use ticked; the plug-in has no View menu.
void theViewMenu()
{
  MenuHandler menus;
  menus.setPluginMode(false);
  const auto names = menus.getMenuBarNames();
  CHECK(names.size() == 3 && names[2] == TR("menu.view"));
  menus.noteColouring = [] { return 1; };
  std::vector<int> chosen;
  menus.onNoteColouringChosen = [&chosen](int mode) { chosen.push_back(mode); };
  const auto menu = menus.getMenuForIndex(2, names[2]);
  std::vector<std::pair<int, bool>> items;
  for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
    if (it.getItem().itemID != 0)
      items.push_back({it.getItem().itemID, it.getItem().isTicked});
  CHECK(items.size() == 3);
  for (int mode = 0; mode < 3; ++mode)
    CHECK(items[static_cast<size_t>(mode)].first == MenuHandler::kNoteColouringBaseId + mode &&
          items[static_cast<size_t>(mode)].second == (mode == 1));
  menus.menuItemSelected(MenuHandler::kNoteColouringBaseId + 2, 2);
  CHECK(chosen == std::vector<int>{2});
  menus.setPluginMode(true);
  CHECK(!menus.getMenuBarNames().contains(TR("menu.view")));

  // ... and on the toolbar, left of the key (the user, 2026-11-28: the View
  // menu was not found): hidden until shown (the plug-in's toolbar as it was).
  ToolbarComponent toolbar;
  toolbar.setSize(1400, 60);
  toolbar.setLocatorsShown(true);
  auto &button = toolbar.noteColourControl();
  CHECK(!button.isVisible());
  toolbar.setNoteColourShown(true);
  toolbar.setNoteColour(1, juce::Colour(0xFF7FA7C9u));
  const auto key = toolbar.scaleControl().getBounds();
  CHECK(button.isVisible() && button.getRight() < key.getX() && button.getY() == key.getY() &&
        button.getHeight() == key.getHeight() && button.getWidth() >= button.getPreferredWidth());
  // The locators clear of it at any width (hidden when there is no room).
  for (int width = 800; width <= 1400; width += 20)
  {
    toolbar.setSize(width, 60);
    CHECK(!toolbar.locatorLabel(true).isVisible() || toolbar.locatorLabel(true).getRight() < button.getX());
  }
  toolbar.setSize(1400, 60);
  CHECK(toolbar.locatorLabel(true).isVisible());
  CHECK(button.getButtonText() == TR("menu.note_colour") && button.getTooltip().contains(TR("menu.note_colour_track")));
  // Pressed: the three, the one in use ticked; one chosen is said.
  std::vector<std::pair<int, juce::String>> listed;
  const auto list = button.menu();
  for (juce::PopupMenu::MenuItemIterator it(list); it.next();)
    listed.push_back({it.getItem().itemID, it.getItem().text});
  CHECK(listed.size() == 3 && listed[0].second == TR("menu.note_colour_accuracy") &&
        listed[2].second == TR("menu.note_colour_key"));
  std::vector<int> said;
  toolbar.onNoteColourChosen = [&said](int mode) { said.push_back(mode); };
  button.choose(0); // dismissed
  CHECK(said.empty() && button.getMode() == 1);
  button.choose(NoteColourControl::kFirstItem + 2);
  CHECK(said == std::vector<int>{2} && button.getMode() == 2);
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  theViewMenu();
  {
    PianoRollComponent roll;
    roll.setSize(1100, 400);
    faintNotes(roll);
  }
  {
    PianoRollComponent roll;
    roll.setSize(1100, 400);
    noteColours(roll);
  }
  std::printf("PinnedLeadTests: all passed\n");
  return 0;
}
