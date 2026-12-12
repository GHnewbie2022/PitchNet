// The left and right locators on the ruler (multi-lead plan, section 2.10;
// PianoRoll/PianoRollLocators.cpp): each triangle dragged by itself, never
// past the other; the cycle left as it was; not there unless shown (the
// plug-in's ruler as before). The real PianoRollComponent and the mouse
// calls the App gets.
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/UI/ToolbarComponent.h"
#include "../Source/Models/SongLocators.h"
#include "../Source/UI/PianoRoll/PianoRollInteractionContext.h"
#include "../Source/UI/PianoRoll/RulerMarks.h"
#include "../Source/Undo/KeyFlagEdits.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/PitchCurveProcessor.h"
#include "../Source/Models/ProjectSerializer.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <vector>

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


void drag(PianoRollComponent &roll, juce::Point<float> from, juce::Point<float> to)
{
  roll.mouseMove(mouse(roll, from, 0));
  roll.mouseDown(mouse(roll, from));
  roll.mouseDrag(mouse(roll, to));
  roll.mouseUp(mouse(roll, to, 0));
}

// On the loop strip, at a frame.
juce::Point<float> onStrip(int frame)
{
  return {flagX(frame), PianoRollComponent::timelineHeight + PianoRollComponent::loopTimelineHeight * 0.5f};
}

// 1, 2. The loop strip's range as the locators (the standalone): each end
// dragged by itself and the whole moved, whether the cycle is on or off -
// left as it was, never turned on - and no step.
void eachByItself(PianoRollComponent &roll)
{
  Project project;
  fill(project);
  PitchUndoManager history;
  show(roll, project, history);
  roll.setLoopEditEnabled(false); // the loop button off
  roll.setLocatorsFreeOfCycle(true);
  project.setLoopRange(secondsOf(40), secondsOf(120));
  project.setLoopEnabled(false);
  int told = 0;
  roll.onLoopRangeChanged = [&](const LoopRange &) { ++told; };

  drag(roll, onStrip(40), onStrip(60));
  CHECK(std::abs(project.getLoopRange().startSeconds - secondsOf(60)) < 0.02);
  CHECK(std::abs(project.getLoopRange().endSeconds - secondsOf(120)) < 0.02);
  CHECK(!project.getLoopRange().enabled && told > 0);

  drag(roll, onStrip(120), onStrip(150));
  CHECK(std::abs(project.getLoopRange().startSeconds - secondsOf(60)) < 0.02);
  CHECK(std::abs(project.getLoopRange().endSeconds - secondsOf(150)) < 0.02);
  CHECK(!project.getLoopRange().enabled);

  // The whole moved: as long as it was.
  const double length = project.getLoopRange().endSeconds - project.getLoopRange().startSeconds;
  drag(roll, onStrip(100), onStrip(80));
  CHECK(std::abs((project.getLoopRange().endSeconds - project.getLoopRange().startSeconds) - length) < 0.02);
  CHECK(project.getLoopRange().startSeconds < secondsOf(60) && !project.getLoopRange().enabled);
  CHECK(!history.canUndo()); // no step

  // With the cycle on, it stays on.
  project.setLoopRange(secondsOf(40), secondsOf(120));
  project.setLoopEnabled(true);
  drag(roll, onStrip(120), onStrip(100));
  CHECK(project.getLoopRange().enabled);
  CHECK(std::abs(project.getLoopRange().endSeconds - secondsOf(100)) < 0.02);
  roll.setLocatorsFreeOfCycle(false);
}

juce::MouseEvent mouseWith(PianoRollComponent &roll, juce::Point<float> point, int modifiers)
{
  return mouse(roll, point, modifiers);
}

// A click (no drag) on the strip, with these keys held.
void click(PianoRollComponent &roll, juce::Point<float> at, int keys = 0)
{
  roll.mouseMove(mouseWith(roll, at, keys));
  roll.mouseDown(mouseWith(roll, at, juce::ModifierKeys::leftButtonModifier | keys));
  roll.mouseUp(mouseWith(roll, at, keys));
}

void dragWith(PianoRollComponent &roll, juce::Point<float> from, juce::Point<float> to, int keys)
{
  roll.mouseMove(mouseWith(roll, from, keys));
  roll.mouseDown(mouseWith(roll, from, juce::ModifierKeys::leftButtonModifier | keys));
  roll.mouseDrag(mouseWith(roll, to, juce::ModifierKeys::leftButtonModifier | keys));
  roll.mouseUp(mouseWith(roll, to, keys));
}

bool near(double seconds, int frame) { return std::abs(seconds - secondsOf(frame)) < 0.02; }

// 2026-12-02: the strip as the upper part of Cubase's ruler (Steinberg's
// help; the user: the loop strip should behave exactly as Cubase's). In the
// plug-in's setting (not free of the cycle, the loop button off) too.
void asCubasesRuler(PianoRollComponent &roll)
{
  Project project;
  fill(project);
  PitchUndoManager history;
  show(roll, project, history);
  roll.setLoopEditEnabled(false);
  roll.setLocatorsFreeOfCycle(false);
  project.setLoopRange(secondsOf(40), secondsOf(120));
  project.setLoopEnabled(false);
  int told = 0;
  bool toldOn = false;
  roll.onLoopRangeChanged = [&](const LoopRange &range) { ++told; toldOn = range.enabled; };

  // The cursors: a hand inside the range, a pencil outside, left and right
  // on an end.
  roll.mouseMove(mouse(roll, onStrip(80), 0));
  CHECK(roll.getMouseCursor() == juce::MouseCursor(juce::MouseCursor::DraggingHandCursor));
  roll.mouseMove(mouse(roll, onStrip(40), 0));
  CHECK(roll.getMouseCursor() == juce::MouseCursor(juce::MouseCursor::LeftRightResizeCursor));
  roll.mouseMove(mouse(roll, onStrip(170), 0));
  const auto pencil = roll.getMouseCursor();
  CHECK(pencil != juce::MouseCursor(juce::MouseCursor::NormalCursor) &&
        pencil != juce::MouseCursor(juce::MouseCursor::DraggingHandCursor) &&
        pencil != juce::MouseCursor(juce::MouseCursor::LeftRightResizeCursor));

  // A click on the range: the cycle on, again: off; the range as it was.
  click(roll, onStrip(80));
  CHECK(project.getLoopRange().enabled && told == 1 && toldOn);
  click(roll, onStrip(80));
  CHECK(!project.getLoopRange().enabled && told == 2 && !toldOn);
  CHECK(near(project.getLoopRange().startSeconds, 40) && near(project.getLoopRange().endSeconds, 120));
  // A click outside it changes nothing.
  click(roll, onStrip(170));
  CHECK(told == 2 && near(project.getLoopRange().startSeconds, 40));

  // A drag inside: moved; outside: a new range. The cycle stays off.
  drag(roll, onStrip(80), onStrip(100));
  CHECK(near(project.getLoopRange().startSeconds, 60) && near(project.getLoopRange().endSeconds, 140));
  drag(roll, onStrip(160), onStrip(200));
  CHECK(near(project.getLoopRange().startSeconds, 160) && near(project.getLoopRange().endSeconds, 200));
  CHECK(!project.getLoopRange().enabled);

  // Cmd-click: the left locator there; Opt-click: the right one.
  click(roll, onStrip(50), juce::ModifierKeys::commandModifier);
  CHECK(near(project.getLoopRange().startSeconds, 50) && near(project.getLoopRange().endSeconds, 200));
  click(roll, onStrip(120), juce::ModifierKeys::altModifier);
  CHECK(near(project.getLoopRange().startSeconds, 50) && near(project.getLoopRange().endSeconds, 120));
  CHECK(!project.getLoopRange().enabled);

  // Cmd-Opt and a drag inside the range: a new range there (not a move).
  dragWith(roll, onStrip(70), onStrip(100),
           juce::ModifierKeys::commandModifier | juce::ModifierKeys::altModifier);
  CHECK(near(project.getLoopRange().startSeconds, 70) && near(project.getLoopRange().endSeconds, 100));
  // Cmd-Opt-click: both locators there.
  click(roll, onStrip(90), juce::ModifierKeys::commandModifier | juce::ModifierKeys::altModifier);
  CHECK(near(project.getLoopRange().startSeconds, 90) && near(project.getLoopRange().endSeconds, 90));
  CHECK(!history.canUndo()); // no step

  // With the cycle on, setting the locators keeps it on.
  project.setLoopRange(secondsOf(40), secondsOf(120));
  project.setLoopEnabled(true);
  drag(roll, onStrip(160), onStrip(200));
  CHECK(project.getLoopRange().enabled && near(project.getLoopRange().startSeconds, 160));
  roll.onLoopRangeChanged = nullptr;
  roll.setProject(nullptr);
}

// 2026-12-02: P with notes selected - the locators at the first one's start
// and the last one's end, the cycle as it was; the accompaniment's clip when
// it was clicked last (a click among the notes lets it go).
void pTakesTheSelectedNotes(PianoRollComponent &roll)
{
  Project project;
  fill(project);
  PitchUndoManager history;
  show(roll, project, history);
  CoordinateMapper::setLaneHeight(40);
  project.setLoopRange(0.0, secondsOf(kFrames)); // as long as the song
  project.setLoopEnabled(true);
  int told = 0;
  roll.onLoopRangeChanged = [&](const LoopRange &) { ++told; };

  project.deselectAllNotes();
  CHECK(!roll.hasSelectionForLocators());
  CHECK(!roll.keyPressed(juce::KeyPress('p')));
  project.getNotes()[1].setSelected(true); // [50, 90)
  project.getNotes()[2].setSelected(true); // [150, 190)
  CHECK(roll.hasSelectionForLocators());
  CHECK(roll.keyPressed(juce::KeyPress('p')));
  CHECK(near(project.getLoopRange().startSeconds, 50) && near(project.getLoopRange().endSeconds, 190));
  CHECK(project.getLoopRange().enabled && told == 1 && !history.canUndo());
  // The cycle off: left off.
  project.setLoopEnabled(false);
  CHECK(roll.keyPressed(juce::KeyPress('p')));
  CHECK(!project.getLoopRange().enabled && near(project.getLoopRange().endSeconds, 190));
  project.setLoopEnabled(true);

  // The clip clicked last: P takes it; a click among the notes lets it go.
  PianoRollComponent::LaneClip clip;
  clip.name = "Inst";
  clip.colour = juce::Colours::orange;
  clip.startSeconds = 0.0;
  clip.lengthSeconds = secondsOf(200);
  clip.peaks.assign(400, 0.5f);
  roll.setLaneClip(clip);
  const auto lane = roll.laneClipBounds();
  roll.mouseDown(mouse(roll, lane.getCentre().toFloat()));
  roll.mouseUp(mouse(roll, lane.getCentre().toFloat(), 0));
  CHECK(roll.isLaneClipSelected());
  CHECK(roll.keyPressed(juce::KeyPress('p')));
  CHECK(near(project.getLoopRange().startSeconds, 0) && near(project.getLoopRange().endSeconds, 200));
  const juce::Point<float> amongNotes(flagX(120), PianoRollComponent::headerHeight + 200.0f);
  roll.mouseDown(mouse(roll, amongNotes));
  roll.mouseUp(mouse(roll, amongNotes, 0));
  CHECK(!roll.isLaneClipSelected());
  project.deselectAllNotes();
  project.getNotes()[0].setSelected(true); // [20, 50)
  CHECK(roll.keyPressed(juce::KeyPress('p')));
  CHECK(near(project.getLoopRange().startSeconds, 20) && near(project.getLoopRange().endSeconds, 50));
  roll.setLaneClip(std::nullopt);
  CoordinateMapper::setLaneHeight(0);
  roll.onLoopRangeChanged = nullptr;
  roll.setProject(nullptr);
}

juce::Image picture(PianoRollComponent &roll);

// How many pixels are near white (the selection box, the pitch line) in `a`
// and not in `b`.
int whiteOnlyIn(const juce::Image &a, const juce::Image &b)
{
  const auto white = [](juce::Colour c)
  { return std::min({c.getRed(), c.getGreen(), c.getBlue()}) >= 150; };
  int count = 0;
  for (int y = 0; y < a.getHeight() && y < b.getHeight(); ++y)
    for (int x = 0; x < a.getWidth() && x < b.getWidth(); ++x)
      if (white(a.getPixelAt(x, y)) && !white(b.getPixelAt(x, y)))
        ++count;
  return count;
}

// 2026-12-02 (O5): a click on a note selects it alone and is not heard; a
// press held 250 ms, or dragged, is heard (the toolbar's live audition);
// Cmd-click still adds to the selection.
void aClickSelectsAHoldIsHeard(PianoRollComponent &roll)
{
  Project project;
  fill(project);
  PitchUndoManager history;
  show(roll, project, history);
  int heard = 0;
  Note *told = nullptr;
  roll.onNoteDragAudition = [&heard](const Note &) { ++heard; };
  roll.onNoteSelected = [&told](Note *note) { told = note; };
  auto &notes = project.getNotes();
  Note &first = notes[0], &second = notes[1]; // [20, 50) at 60, [50, 90) at 62
  const auto on = [&roll](const Note &note)
  {
    const float x = PianoRollComponent::pianoKeysWidth +
                    (note.getStartFrame() + note.getEndFrame()) * 0.5f * kPixelsPerFrame -
                    static_cast<float>(roll.getScrollX());
    const float y = roll.getInteractionContext().midiToY(note.getAdjustedMidiNote()) +
                    roll.getPixelsPerSemitone() * 0.5f + PianoRollComponent::headerHeight -
                    static_cast<float>(roll.getScrollY());
    return juce::Point<float>(x, y);
  };
  project.deselectAllNotes();
  first.setSelected(true);

  // A click: the second note alone selected, told, not heard.
  roll.mouseMove(mouse(roll, on(second), 0));
  roll.mouseDown(mouse(roll, on(second)));
  roll.mouseUp(mouse(roll, on(second), 0));
  CHECK(second.isSelected() && !first.isSelected() && told == &second);
  CHECK(heard == 0);
  // It has the box a box-selected note has (Q2, the user, 2026-12-02:
  // "單擊應該也要有框框才對").
  {
    const auto boxed = picture(roll);
    second.setSelected(false);
    const auto bare = picture(roll);
    second.setSelected(true);
    CHECK(whiteOnlyIn(boxed, bare) > 20);
    CHECK(whiteOnlyIn(bare, boxed) == 0);
  }
  juce::MessageManager::getInstance()->runDispatchLoopUntil(400); // nothing after it either
  CHECK(heard == 0);
  // A press with a tremble under 3 px, let go at once: not heard either.
  roll.mouseDown(mouse(roll, on(second)));
  roll.mouseDrag(mouse(roll, on(second).translated(1.0f, 0.0f)));
  roll.mouseUp(mouse(roll, on(second).translated(1.0f, 0.0f), 0));
  CHECK(heard == 0);

  // Held: heard once 250 ms have passed.
  roll.mouseDown(mouse(roll, on(second)));
  juce::MessageManager::getInstance()->runDispatchLoopUntil(120);
  CHECK(heard == 0);
  juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
  CHECK(heard >= 1);
  roll.mouseUp(mouse(roll, on(second), 0));

  // Dragged at once: heard.
  heard = 0;
  roll.mouseDown(mouse(roll, on(second)));
  roll.mouseDrag(mouse(roll, on(second).translated(0.0f, -12.0f)));
  CHECK(heard >= 1);
  roll.mouseUp(mouse(roll, on(second).translated(0.0f, -12.0f), 0));

  // Cmd-click adds the first note to the selection.
  roll.mouseDown(mouse(roll, on(first), juce::ModifierKeys::leftButtonModifier |
                                            juce::ModifierKeys::commandModifier));
  roll.mouseUp(mouse(roll, on(first), juce::ModifierKeys::commandModifier));
  CHECK(first.isSelected() && second.isSelected());
  roll.onNoteDragAudition = nullptr;
  roll.onNoteSelected = nullptr;
  roll.setProject(nullptr);
}

// 2026-12-02 (L16): one Snap - the toolbar's magnet, J - for everything put
// on the time grid: the loop range's locators and the warp anchors (the
// user: "snap 應該要按照 cubase 那樣在主面板就有一顆按鈕，熱鍵 J，然後會統一所有
// 行為的吸附"). The project keeps it.
void oneSnapForTheGrid(PianoRollComponent &roll)
{
  Project project;
  fill(project);
  PitchUndoManager history;
  show(roll, project, history);
  // A fixed grid here (the adaptive one, the default: theAdaptiveGrid).
  roll.setTimelineGridDivision(TimelineGridDivision::Quarter);
  roll.setLoopEditEnabled(false);
  roll.setLocatorsFreeOfCycle(false);
  project.setLoopRange(secondsOf(40), secondsOf(200));
  int told = 0;
  bool toldOn = false;
  roll.onTimelineSnapChanged = [&](bool on) { ++told; toldOn = on; };
  const auto &context = roll.getInteractionContext();
  const auto onGrid = [](double seconds, double expected) { return std::abs(seconds - expected) < 1.0e-6; };
  const auto frameSeconds = [](double frame) { return frame * HOP_SIZE / static_cast<double>(SAMPLE_RATE); };
  CHECK(!roll.isTimelineSnapOn() && !project.getTimelineSnap());

  // Off: where they were put (frame 50 is 0.580 s).
  click(roll, onStrip(50), juce::ModifierKeys::commandModifier);
  CHECK(near(project.getLoopRange().startSeconds, 50));
  CHECK(std::abs(context.snapWarpFrame(50.0) - 50.0) < 1.0e-9);

  // On: both on the grid (a quarter at 120 BPM: 0.5 s).
  roll.toggleTimelineSnap();
  CHECK(roll.isTimelineSnapOn() && project.getTimelineSnap() && told == 1 && toldOn);
  click(roll, onStrip(50), juce::ModifierKeys::commandModifier);
  CHECK(onGrid(project.getLoopRange().startSeconds, 0.5));
  click(roll, onStrip(170), juce::ModifierKeys::altModifier); // 1.974 s
  CHECK(onGrid(project.getLoopRange().endSeconds, 2.0));
  CHECK(onGrid(frameSeconds(context.snapWarpFrame(50.0)), 0.5));
  CHECK(onGrid(frameSeconds(context.snapWarpFrame(170.0)), 2.0));
  // An eighth grid: 0.25 s.
  roll.setTimelineGridDivision(TimelineGridDivision::Eighth);
  CHECK(onGrid(frameSeconds(context.snapWarpFrame(50.0)), 0.5));
  CHECK(onGrid(frameSeconds(context.snapWarpFrame(60.0)), 0.75)); // 0.697 s
  roll.setTimelineGridDivision(TimelineGridDivision::Quarter);

  // Off again: neither.
  roll.toggleTimelineSnap();
  CHECK(!roll.isTimelineSnapOn() && !project.getTimelineSnap() && told == 2 && !toldOn);
  CHECK(std::abs(context.snapWarpFrame(50.0) - 50.0) < 1.0e-9);
  roll.setTimelineSnap(false); // no change, not told
  CHECK(told == 2);

  // The user's for every project (EditPreferences, 2026-12-03; saved with
  // each project before): not in the file; any project opened shows the Snap
  // in force, and the toolbar is told.
  roll.setTimelineSnap(true);
  CHECK(!juce::JSON::toString(ProjectSerializer::toJson(project)).contains("timelineSnap"));
  Project fresh;
  fill(fresh);
  told = 0;
  show(roll, fresh, history);
  CHECK(roll.isTimelineSnapOn() && fresh.getTimelineSnap() && told >= 1 && toldOn);
  roll.setTimelineSnap(false);
  roll.onTimelineSnapChanged = nullptr;
  roll.setProject(nullptr);
}

// 2026-12-03: the grid adapts to the zoom, as Cubase's Adapt to Zoom, and
// is the default (the user: "放大愈多，切得越細"; "預設就要自適應"). The
// finest step whose lines stay 16 points apart - 1/64 to 1/2 when it fits
// the bar, then 1, 2, 4 bars - and Snap follows the lines shown.
// (1/64 since 2026-12-04, the user: 1/32 is not fine enough.)
void theAdaptiveGrid(PianoRollComponent &roll)
{
  using adaptiveGrid::Step;
  const auto choose = [](double points, double bar) { return adaptiveGrid::choose(points, bar); };
  // 4/4: 1/32 at 16 points a 32nd (128 a quarter), coarser below.
  CHECK(choose(128.0, 4.0) == (Step{0, 0.125}) && choose(127.0, 4.0) == (Step{0, 0.25}));
  // 1/64 at 16 points a 64th, and nothing finer however far in.
  CHECK(choose(256.0, 4.0) == (Step{0, 0.0625}) && choose(255.0, 4.0) == (Step{0, 0.125}));
  CHECK(choose(100000.0, 4.0) == (Step{0, 0.0625}));
  CHECK(choose(50.0, 4.0) == (Step{0, 0.5}) && choose(20.0, 4.0) == (Step{0, 1.0}));
  CHECK(choose(10.0, 4.0) == (Step{0, 2.0}) && choose(5.0, 4.0) == (Step{1, 4.0}));
  CHECK(choose(3.0, 4.0) == (Step{2, 8.0}) && choose(1.0, 4.0) == (Step{4, 16.0}));
  CHECK(choose(0.01, 4.0) == (Step{4, 16.0})); // 4 bars at the most
  // Only values that fit the bar: no 1/2 in 3/4; no 1/4 in 7/8.
  CHECK(choose(10.0, 3.0) == (Step{1, 3.0}) && choose(20.0, 3.0) == (Step{0, 1.0}));
  CHECK(choose(20.0, 3.5) == (Step{1, 3.5}) && choose(40.0, 3.5) == (Step{0, 0.5}));
  // Zooming in never makes it coarser; every step keeps its lines apart.
  double last = 1.0e9;
  for (double points = 0.5; points < 400.0; points *= 1.07)
  {
    const auto step = choose(points, 4.0);
    CHECK(step.quarterNotes <= last + 1.0e-9);
    CHECK(step.quarterNotes * points >= adaptiveGrid::kMinSpacing || step.bars == 4);
    last = step.quarterNotes;
  }

  // In the piano roll. The grid is the user's for every project
  // (EditPreferences): a new project shows the one in force (1/4, from
  // oneSnapForTheGrid); the adaptive one is the default of a new install.
  CHECK(EditPreferences{}.grid == TimelineGridDivision::Adaptive);
  Project project;
  fill(project);
  CHECK(project.getTimelineGridDivision() == TimelineGridDivision::Quarter);
  PitchUndoManager history;
  roll.setSize(240, 400); // narrow, so the roll zooms out far enough
  show(roll, project, history);
  project.setModified(false);
  roll.setTimelineGridDivision(TimelineGridDivision::Adaptive);
  CHECK(project.getTimelineGridDivision() == TimelineGridDivision::Adaptive && !project.isModified());
  std::vector<Step> told;
  roll.onAdaptiveGridChanged = [&](Step step) { told.push_back(step); };
  const auto &context = roll.getInteractionContext();
  const auto snapped = [&](int frame)
  { return context.snapWarpFrame(frame) * HOP_SIZE / static_cast<double>(SAMPLE_RATE); };
  roll.setTimelineSnap(true); // 120 BPM: a quarter is 0.5 s

  roll.setPixelsPerSecond(MAX_PIXELS_PER_SECOND);
  const auto fine = roll.getAdaptiveGridStep();
  CHECK(fine == (Step{0, 0.0625}));
  CHECK(std::abs(snapped(60) - 0.6875) < 1.0e-6); // 0.697 s to the 64th
  CHECK(std::abs(snapped(61) - 0.71875) < 1.0e-6); // 0.708 s: a 32nd would be 0.6875
  picture(roll);
  juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
  CHECK(!told.empty() && told.back() == fine);

  roll.setPixelsPerSecond(1.0f); // as far out as this roll goes
  const auto coarse = roll.getAdaptiveGridStep();
  std::printf("  adaptive grid: %.3f quarter notes at %.0f points a second\n",
              coarse.quarterNotes, roll.getPixelsPerSecond());
  CHECK(coarse.quarterNotes > fine.quarterNotes);
  CHECK(coarse == choose(0.5 * roll.getPixelsPerSecond(), 4.0));
  const double interval = 0.5 * coarse.quarterNotes;
  CHECK(std::abs(snapped(60) - std::round(secondsOf(60) / interval) * interval) < 1.0e-6);
  const auto toldBefore = told.size();
  picture(roll);
  juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
  CHECK(told.size() == toldBefore + 1 && told.back() == coarse);
  picture(roll); // the same step: not told again
  juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
  CHECK(told.size() == toldBefore + 1);

  // A fixed grid stays as chosen whatever the zoom. Not in the project file:
  // a project saved with 1/8 opens with the grid in force.
  roll.setTimelineGridDivision(TimelineGridDivision::Eighth);
  CHECK(std::abs(snapped(60) - 0.75) < 1.0e-6);
  const auto saved = ProjectSerializer::toJson(project);
  roll.setTimelineGridDivision(TimelineGridDivision::Adaptive);
  Project reopened;
  CHECK(ProjectSerializer::fromJson(reopened, saved));
  CHECK(reopened.getTimelineGridDivision() == TimelineGridDivision::Adaptive);
  CHECK(roll.getAdaptiveGridStep() == coarse);
  roll.setTimelineSnap(false);
  roll.onAdaptiveGridChanged = nullptr;
  roll.setProject(nullptr);
  roll.setSize(1100, 400);
}

// 2026-12-03, the user (result 18, T2): zoomed in, the ruler's divisions
// and the canvas's grid did not keep together - the ruler had its own rule
// (a beat at the finest, steps 20 points apart), the grid its own (1/32 at
// the finest, 16 points). The user chose the ruler follows the grid: a tick
// on the loop strip at every grid line, adaptive or fixed (a bar longest, a
// beat half, finer a quarter); bar numbers every 1, 2, 4... bars, on grid
// lines; in time the same lines on both (the canvas kept 20 s below 10
// points a second, the ruler 30 s, 60 s...). Read off the picture: the
// columns with a tick are the columns with a grid line.
void theRulerFollowsTheGrid(PianoRollComponent &roll)
{
  // The rules.
  CHECK(rulerMarks::timeLineSeconds(300.0) == 1.0 && rulerMarks::timeLineSeconds(150.0) == 2.0);
  CHECK(rulerMarks::timeLineSeconds(60.0) == 4.0 && rulerMarks::timeLineSeconds(30.0) == 10.0);
  CHECK(rulerMarks::timeLineSeconds(12.0) == 20.0 && rulerMarks::timeLineSeconds(5.0) == 30.0);
  CHECK(rulerMarks::timeLineSeconds(1.5) == 60.0 && rulerMarks::timeLineSeconds(0.5) == 120.0);
  CHECK(rulerMarks::timeLineSeconds(0.01) == 1200.0);
  CHECK(rulerMarks::barLabelStep(100.0, 30.0) == 1 && rulerMarks::barLabelStep(24.0, 31.0) == 2);
  CHECK(rulerMarks::barLabelStep(10.0, 31.0) == 4 && rulerMarks::barLabelStep(10.0, 31.0, 2) == 4);
  CHECK(rulerMarks::barLabelStep(100.0, 30.0, 2) == 2); // on the lines of a 2-bar grid
  CHECK(rulerMarks::barLabelStep(0.001, 40.0) >= 32768);

  const auto preferences = EditPreferences::current(); // put back after
  Project project;
  fill(project);
  PitchUndoManager history;
  roll.setSize(1100, 400);
  show(roll, project, history);
  project.setLoopEnabled(false);
  CoordinateMapper::setMinPixelsPerSecond(1.0f); // the standalone's
  const juce::Colour tickColour(0xFF0D0B0Bu);
  const int left = PianoRollComponent::pianoKeysWidth + 3; // past the keys' edge and bar 1
  const int right = roll.getWidth() - 12;                  // before the scroll bar
  const int stripRow = PianoRollComponent::loopStripBottom - 2;
  struct Columns
  {
    std::vector<int> ticks, lines, numbers;
    int barTicks = 0, beatTicks = 0;
  };
  const auto read = [&]
  {
    const auto image = picture(roll);
    // A canvas row in the middle of a semitone's, near the bottom (58 to 66
    // in view): below the notes and the curve, no pitch line.
    const float perSemitone = roll.getPixelsPerSemitone();
    const double canvasY = roll.getScrollY() + 0.95 * roll.getVisibleContentHeight();
    const float midi = std::floor(static_cast<float>(MAX_MIDI_NOTE - canvasY / perSemitone));
    const int y = PianoRollComponent::headerHeight +
                  static_cast<int>((MAX_MIDI_NOTE - midi - 0.5f) * perSemitone) -
                  static_cast<int>(roll.getScrollY());
    if (!(midi < 59.0f))
      std::printf("  canvas row: MIDI %.1f, %.1f points a semitone, scrolled %.1f, %d high\n", midi,
                  perSemitone, roll.getScrollY(), roll.getVisibleContentHeight());
    CHECK(midi < 59.0f);
    CHECK(y > PianoRollComponent::headerHeight + 2 && y < roll.getHeight() - 12);
    std::map<juce::uint32, int> counts; // the row's own colour: most columns'
    for (int x = left; x < right; ++x)
      ++counts[image.getPixelAt(x, y).getARGB()];
    juce::uint32 background = 0;
    int most = 0;
    for (const auto &[argb, n] : counts)
      if (n > most)
      {
        most = n;
        background = argb;
      }
    Columns c;
    for (int x = left; x < right; ++x)
    {
      if (image.getPixelAt(x, stripRow) == tickColour)
      {
        c.ticks.push_back(x);
        c.barTicks += image.getPixelAt(x, PianoRollComponent::timelineHeight + 1) == tickColour;
        c.beatTicks += image.getPixelAt(x, PianoRollComponent::timelineHeight + 9) == tickColour;
      }
      if (image.getPixelAt(x, y).getARGB() != background)
        c.lines.push_back(x);
      if (image.getPixelAt(x, 1) == tickColour)
        c.numbers.push_back(x);
    }
    return c;
  };
  const auto has = [](const std::vector<int> &columns, int x)
  { return std::find(columns.begin(), columns.end(), x) != columns.end(); };
  // Every tick on a grid line; every grid line (a bar's is 2 points wide,
  // so up to 3 columns) with its tick.
  const auto together = [&](const Columns &c)
  {
    bool same = !c.ticks.empty();
    for (const int x : c.ticks)
      same = same && has(c.lines, x);
    for (size_t i = 0; i < c.lines.size();)
    {
      size_t end = i + 1;
      while (end < c.lines.size() && c.lines[end] == c.lines[end - 1] + 1)
        ++end;
      bool ticked = false;
      for (size_t k = i; k < end; ++k)
        ticked = ticked || has(c.ticks, c.lines[k]);
      same = same && ticked;
      i = end;
    }
    return same;
  };

  struct Case
  {
    TimelineDisplayMode mode;
    TimelineGridDivision grid;
    float pointsPerSecond;
    int ticksAtLeast;
  };
  using Mode = TimelineDisplayMode;
  using Grid = TimelineGridDivision;
  for (const auto &each : std::initializer_list<Case>{
           {Mode::Beats, Grid::Adaptive, 2000.0f, 12}, // 1/64, 62.5 points apart
           {Mode::Beats, Grid::SixtyFourth, 300.0f, 80}, // fixed 1/64, 9.4 apart
           {Mode::Beats, Grid::Adaptive, 300.0f, 40},  // 1/32, 19
           {Mode::Beats, Grid::Adaptive, 100.0f, 30},  // 1/8, 25 (the ruler had beats, 50)
           {Mode::Beats, Grid::Adaptive, 40.0f, 40},   // 1/4, 20
           {Mode::Beats, Grid::Adaptive, 12.0f, 30},   // 1 bar, 24 (the ruler had 2 beats)
           {Mode::Beats, Grid::Adaptive, 5.0f, 40},    // 2 bars, 20 (the ruler had 4 beats)
           {Mode::Beats, Grid::Adaptive, 1.5f, 40},    // 4 bars, 12
           {Mode::Beats, Grid::Quarter, 300.0f, 6},    // fixed: 150 apart (the ruler had every beat)
           {Mode::Beats, Grid::Quarter, 40.0f, 40},
           {Mode::Beats, Grid::Sixteenth, 100.0f, 70}, // 12.5 apart (the ruler had beats)
           {Mode::Beats, Grid::Whole, 12.0f, 30},
           {Mode::Time, Grid::Adaptive, 300.0f, 3},    // 1 s
           {Mode::Time, Grid::Adaptive, 60.0f, 3},     // 4 s
           {Mode::Time, Grid::Adaptive, 12.0f, 3},     // 20 s
           {Mode::Time, Grid::Adaptive, 5.0f, 5},      // 30 s (the canvas had 20 s)
           {Mode::Time, Grid::Adaptive, 1.5f, 5}})     // 60 s (the canvas had 20 s)
  {
    roll.setTimelineDisplayMode(each.mode);
    roll.setTimelineGridDivision(each.grid);
    roll.setPixelsPerSecond(each.pointsPerSecond);
    CHECK(std::abs(roll.getPixelsPerSecond() - each.pointsPerSecond) < 0.01f);
    const auto c = read();
    std::printf("  ruler %s %d at %.1f: %d ticks, %d grid columns, %d numbers\n",
                each.mode == Mode::Beats ? "beats" : "time", static_cast<int>(each.grid),
                each.pointsPerSecond, static_cast<int>(c.ticks.size()),
                static_cast<int>(c.lines.size()), static_cast<int>(c.numbers.size()));
    CHECK(static_cast<int>(c.ticks.size()) >= each.ticksAtLeast);
    CHECK(together(c));
    // The labelled lines above: on ticks, never closer than a number needs
    // (time: one at each tick).
    CHECK(!c.numbers.empty() || each.pointsPerSecond > 1000.0f); // 2000: no bar past 1 in view
    for (size_t i = 0; i < c.numbers.size(); ++i)
    {
      CHECK(has(c.ticks, c.numbers[i]));
      if (i > 0)
        CHECK(c.numbers[i] - c.numbers[i - 1] >= 20);
    }
    if (each.mode == Mode::Time)
      CHECK(c.numbers == c.ticks && c.barTicks == static_cast<int>(c.ticks.size()));
  }

  // Three lengths: at 1/32 (300 points a second) the bars' reach the top of
  // the strip, the beats' its middle, the rest a quarter of it.
  roll.setTimelineDisplayMode(TimelineDisplayMode::Beats);
  roll.setTimelineGridDivision(TimelineGridDivision::Adaptive);
  roll.setPixelsPerSecond(300.0f);
  const auto fine = read();
  CHECK(fine.barTicks >= 1 && fine.beatTicks > fine.barTicks &&
        static_cast<int>(fine.ticks.size()) > fine.beatTicks);
  CHECK(fine.beatTicks <= 8 && fine.barTicks <= 2); // 3.5 s in view: 7 beats, 2 bars

  EditPreferences::set(preferences);
  CoordinateMapper::setMinPixelsPerSecond(MIN_PIXELS_PER_SECOND);
  roll.setProject(nullptr);
}

// The magnet after the tools: a click tells which way it went; the state
// shown comes from the piano roll.
void theMagnetOnTheToolbar()
{
  ToolbarComponent toolbar;
  toolbar.setSize(1400, 60);
  const auto bounds = toolbar.snapButtonBounds();
  CHECK(!bounds.isEmpty() && bounds.getX() > 0);
  juce::Button *magnet = nullptr;
  for (auto *child : toolbar.getChildren())
    if (child->isVisible() && child->getBounds() == bounds)
      magnet = dynamic_cast<juce::Button *>(child);
  CHECK(magnet != nullptr && magnet->getTooltip().contains("J"));
  std::vector<bool> heard;
  toolbar.onSnapChanged = [&heard](bool on) { heard.push_back(on); };
  magnet->triggerClick();
  juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
  CHECK(heard == std::vector<bool>{true} && toolbar.isSnapOn());
  magnet->triggerClick();
  juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
  CHECK((heard == std::vector<bool>{true, false}) && !toolbar.isSnapOn());
  toolbar.setSnapOn(true); // from the piano roll: shown, not told back
  CHECK(toolbar.isSnapOn() && heard.size() == 2);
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

// 4. Not free of the cycle (the plug-in): with the loop button off the strip
// works as in the standalone and Cubase - a locator dragged, the cycle left
// off (until 2026-12-02 it took the click and changed nothing); the ruler has
// no triangles either way (the picture is the same).
void notShown(PianoRollComponent &roll)
{
  Project project;
  fill(project);
  PitchUndoManager history;
  show(roll, project, history);
  project.setLoopRange(secondsOf(40), secondsOf(120));
  project.setLoopEnabled(false);
  roll.setLoopEditEnabled(false);
  roll.setLocatorsFreeOfCycle(false);
  const auto plugIn = picture(roll);
  drag(roll, onStrip(40), onStrip(80));
  CHECK(std::abs(project.getLoopRange().startSeconds - secondsOf(80)) < 0.02);
  CHECK(std::abs(project.getLoopRange().endSeconds - secondsOf(120)) < 0.02);
  CHECK(!project.getLoopRange().enabled);
  project.setLoopRange(secondsOf(40), secondsOf(120));
  project.setLoopEnabled(false);
  roll.setLocatorsFreeOfCycle(true);
  CHECK(sameImage(plugIn, picture(roll)));
  roll.setLocatorsFreeOfCycle(false);
}

// 5. The accompaniment's lane (PianoRollAccompanimentLane.cpp; the user,
// 2026-11-27): under the loop strip, the notes below it; the clip where the
// accompaniment plays; clicked, it is selected and P puts the locators at
// its two ends (the cycle as it was, no step); clicked beside it, let go,
// and P does nothing. No lane: the picture as before.
void theAccompanimentLane(PianoRollComponent &roll)
{
  Project project;
  fill(project);
  PitchUndoManager history;
  show(roll, project, history);
  project.setLoopRange(secondsOf(40), secondsOf(120));
  project.setLoopEnabled(true);
  const auto without = picture(roll);

  CoordinateMapper::setLaneHeight(40);
  CHECK(PianoRollComponent::headerHeight == PianoRollComponent::loopStripBottom + 40);
  PianoRollComponent::LaneClip clip;
  clip.name = "band";
  clip.colour = juce::Colours::orange;
  clip.startSeconds = 0.0;
  clip.lengthSeconds = secondsOf(200);
  clip.peaks.assign(static_cast<size_t>(clip.lengthSeconds * PianoRollComponent::kLanePeaksPerSecond) + 1, 0.5f);
  roll.setLaneClip(clip);
  const auto bounds = roll.laneClipBounds();
  CHECK(!bounds.isEmpty());
  CHECK(bounds.getY() >= PianoRollComponent::loopStripBottom && bounds.getBottom() <= PianoRollComponent::headerHeight);
  CHECK(std::abs(bounds.getX() - flagX(0)) <= 1.0f && std::abs(bounds.getRight() - flagX(200)) <= 1.0f);
  CHECK(!sameImage(without, picture(roll)));

  // No block of colour over it (the user, 2026-11-28): inside the clip,
  // above a quiet waveform, the lane's own grey; the waveform in the clip's
  // colour. Selected: a faint fill.
  {
    auto quiet = clip;
    std::fill(quiet.peaks.begin(), quiet.peaks.end(), 0.1f);
    quiet.peaks.front() = 1.0f; // the loudest, drawn full height: the rest low
    roll.setLaneClip(quiet);
    const juce::Point<int> above(bounds.getCentreX(), bounds.getY() + 5);
    const juce::Point<int> onWave(bounds.getCentreX(), bounds.getCentreY());
    auto image = picture(roll);
    CHECK(image.getPixelAt(above.x, above.y) == juce::Colour(0xFF1B1B1Bu));
    const auto wave = image.getPixelAt(onWave.x, onWave.y);
    CHECK(std::abs(wave.getHue() - juce::Colours::orange.getHue()) < 0.03f && wave.getBrightness() > 0.6f);
    roll.mouseDown(mouse(roll, onWave.toFloat()));
    roll.mouseUp(mouse(roll, onWave.toFloat(), 0));
    CHECK(roll.isLaneClipSelected());
    image = picture(roll);
    CHECK(image.getPixelAt(above.x, above.y) != juce::Colour(0xFF1B1B1Bu));
    const juce::Point<float> away(flagX(220), static_cast<float>(bounds.getCentreY()));
    roll.mouseDown(mouse(roll, away)); // let go
    roll.mouseUp(mouse(roll, away, 0));
    CHECK(!roll.isLaneClipSelected());
    roll.setLaneClip(clip);
  }

  int told = 0;
  roll.onLoopRangeChanged = [&](const LoopRange &) { ++told; };
  CHECK(!roll.keyPressed(juce::KeyPress('p'))); // nothing selected
  roll.mouseDown(mouse(roll, bounds.getCentre().toFloat()));
  roll.mouseUp(mouse(roll, bounds.getCentre().toFloat(), 0));
  CHECK(roll.isLaneClipSelected());
  CHECK(roll.getSelectedNotes().empty());
  CHECK(roll.keyPressed(juce::KeyPress('p')));
  CHECK(std::abs(project.getLoopRange().startSeconds) < 1.0e-9);
  CHECK(std::abs(project.getLoopRange().endSeconds - secondsOf(200)) < 1.0e-9);
  CHECK(project.getLoopRange().enabled && told == 1 && !history.canUndo());

  // Beside it, in the lane: let go; P does nothing.
  project.setLoopRange(secondsOf(40), secondsOf(120));
  const juce::Point<float> beside(flagX(220), static_cast<float>(bounds.getCentreY()));
  roll.mouseDown(mouse(roll, beside));
  roll.mouseUp(mouse(roll, beside, 0));
  CHECK(!roll.isLaneClipSelected());
  CHECK(!roll.keyPressed(juce::KeyPress('p')));
  CHECK(std::abs(project.getLoopRange().startSeconds - secondsOf(40)) < 1.0e-6);

  // Another accompaniment: nothing selected; none: no clip.
  roll.mouseDown(mouse(roll, bounds.getCentre().toFloat()));
  clip.lengthSeconds = secondsOf(180);
  roll.setLaneClip(clip);
  CHECK(!roll.isLaneClipSelected());
  roll.setLaneClip(std::nullopt);
  CHECK(roll.laneClipBounds().isEmpty());

  // No lane: as before, pixel for pixel.
  CoordinateMapper::setLaneHeight(0);
  roll.setLaneClip(clip);
  CHECK(roll.laneClipBounds().isEmpty());
  CHECK(sameImage(without, picture(roll)));
  roll.setLaneClip(std::nullopt);
}

// 6. The locators' times on the toolbar (the user, 2026-11-27): shown as
// MM:SS:mmm, dim with none set; a double click types one, which is said
// once; the rule for what it makes of the two (locators::typed, as the
// window calls it): never past the other, a frame short of it.
void typedOnTheToolbar()
{
  const double frame = static_cast<double>(HOP_SIZE) / SAMPLE_RATE;
  auto made = locators::typed(30.0, 45.5, true, false, 40.0, frame);
  CHECK(made && made->first == 40.0 && made->second == 45.5);
  made = locators::typed(30.0, 45.5, true, false, 50.0, frame); // the left past the right
  CHECK(made && made->first == 50.0 && std::abs(made->second - (50.0 + frame)) < 1.0e-12);
  made = locators::typed(30.0, 45.5, true, true, 20.0, frame); // the right before the left
  CHECK(made && std::abs(made->first - (20.0 - frame)) < 1.0e-12 && made->second == 20.0);
  made = locators::typed(0.0, 0.0, false, false, 10.0, frame); // none yet
  CHECK(made && made->first == 10.0 && made->second == 14.0);
  made = locators::typed(0.0, 0.0, false, true, 2.0, frame);
  CHECK(made && made->first == 0.0 && made->second == 2.0);
  // The right one at 0 (or before a frame): cleared, both at 0 (the user,
  // 2026-11-28: R could not be put back to 0).
  made = locators::typed(30.0, 45.5, true, true, 0.0, frame);
  CHECK(made && made->first == 0.0 && made->second == 0.0);
  made = locators::typed(0.0, 1.0, true, true, frame * 0.5, frame);
  CHECK(made && made->first == 0.0 && made->second == 0.0);
  made = locators::typed(0.0, 0.0, false, true, 0.0, frame);
  CHECK(made && made->first == 0.0 && made->second == 0.0);
  made = locators::typed(30.0, 45.5, true, false, -3.0, frame);
  CHECK(made && made->first == 0.0);

  ToolbarComponent toolbar;
  toolbar.setSize(1400, 60);
  toolbar.setLocatorsShown(true);
  toolbar.setLocators(30.0, 45.5, true);
  auto &left = toolbar.locatorLabel(false);
  auto &right = toolbar.locatorLabel(true);
  CHECK(left.isVisible() && right.isVisible());
  CHECK(left.getText() == "00:00:30.000" && right.getText() == "00:00:45.500");
  CHECK(left.getBounds().getBottom() <= right.getY()); // the left over the right
  CHECK(!left.isEditableOnSingleClick() && left.isEditableOnDoubleClick());
  std::vector<std::pair<bool, double>> said;
  toolbar.onLocatorEntered = [&](bool isRight, double seconds) { said.push_back({isRight, seconds}); };
  right.setText("00:01:02.500", juce::sendNotificationSync);
  CHECK(said.size() == 1 && said[0].first && std::abs(said[0].second - 62.5) < 1.0e-9);
  CHECK(right.getText() == "00:00:45.500"); // shown as the window says until it does
  left.setText("garbage", juce::sendNotificationSync);
  CHECK(said.size() == 1 && left.getText() == "00:00:30.000");
  toolbar.setLocatorsShown(false);
  CHECK(!left.isVisible() && !right.isVisible());
}

// 7. Zoom to full length (Shift+F) on a 4-minute song (the user,
// 2026-11-27): the plug-in's view stops at 20 px/s; the standalone's
// (CoordinateMapper::setMinPixelsPerSecond) has the whole of it in view.

// Shift+S and Shift+F (motion.md section 3, ViewGlide): the view glides
// there over 250 ms on the shared curve, its size in even steps of scale,
// where it is going with its size; the end exact; the user's own hand stops
// it where it is; Reduce Motion or no window: there at once.
void theViewGliding(PianoRollComponent &roll)
{
  // The arithmetic first: a slide (same size) goes straight; a zoom's
  // size goes by its logarithm and its start with it.
  {
    const ViewGlide::Span a{0.0, 10.0}, b{4.0, 10.0}, c{6.0, 1.0};
    const auto slid = ViewGlide::between(a, b, 0.5);
    CHECK(std::abs(slid.start - 2.0) < 1.0e-9 && std::abs(slid.size - 10.0) < 1.0e-9);
    const auto zoomed = ViewGlide::between(a, c, 0.5);
    CHECK(std::abs(zoomed.size - std::sqrt(10.0)) < 1.0e-9);
    // The point that stays put: start = P - (P - a.start) * size / a.size.
    const double fixed = (c.start * a.size - a.start * c.size) / (a.size - c.size);
    CHECK(std::abs(zoomed.start - (fixed - (fixed - a.start) * zoomed.size / a.size)) < 1.0e-9);
  }

  Project project;
  fill(project);
  PitchUndoManager history;
  show(roll, project, history);
  for (auto &note : project.getNotes())
    note.setSelected(false);
  project.getNotes()[2].setSelected(true);
  const auto startPps = roll.getPixelsPerSecond();
  const auto startX = roll.getScrollX();
  const auto startY = roll.getScrollY();
  const auto startSemi = roll.getPixelsPerSemitone();
  const auto from = roll.currentView();
  // Where it goes: as the jump puts it.
  roll.zoomToNotes();
  const auto endPps = roll.getPixelsPerSecond();
  const auto endX = roll.getScrollX();
  const auto endY = roll.getScrollY();
  const auto endSemi = roll.getPixelsPerSemitone();
  const auto to = roll.currentView();
  CHECK(std::abs(endPps - startPps) > 1.0f);
  const auto back = [&] {
    roll.setPixelsPerSecond(startPps);
    roll.setScrollX(startX);
    roll.setPixelsPerSemitone(startSemi);
    roll.setScrollY(startY);
  };
  back();
  CHECK(roll.getPixelsPerSecond() == startPps && roll.getScrollX() == startX);

  // Unseen: there at once.
  CHECK(roll.glideToNotes() && !roll.viewGliding());
  CHECK(roll.getPixelsPerSecond() == endPps && roll.getScrollX() == endX);
  back();

  roll.setViewGlideWhenHidden(true);
  CHECK(roll.glideToNotes() && roll.viewGliding());
  CHECK(roll.getPixelsPerSecond() == startPps && roll.getScrollX() == startX); // from where it was
  roll.advanceViewGlide(ViewGlide::kMs * 0.25f);
  const double e = motion::ease(0.25f);
  const auto now = roll.currentView();
  const double size = from.time.size * std::pow(to.time.size / from.time.size, e);
  CHECK(std::abs(now.time.size - size) / size < 1.0e-3);
  const double along = (now.time.size - from.time.size) / (to.time.size - from.time.size);
  CHECK(std::abs(now.time.start - (from.time.start + (to.time.start - from.time.start) * along)) < 1.0e-3);
  const double rows = from.rows.size * std::pow(to.rows.size / from.rows.size, e);
  CHECK(std::abs(now.rows.size - rows) / rows < 1.0e-3);
  roll.advanceViewGlide(ViewGlide::kMs * 0.75f - 1.0f);
  CHECK(roll.viewGliding() && roll.getPixelsPerSecond() != endPps);
  roll.advanceViewGlide(1.0f);
  CHECK(!roll.viewGliding());
  CHECK(roll.getPixelsPerSecond() == endPps && roll.getScrollX() == endX && roll.getScrollY() == endY &&
        roll.getPixelsPerSemitone() == endSemi); // the end exactly
  back();

  // The user's hand (a click, the wheel, a key's zoom): it stays where it is.
  roll.glideToNotes();
  roll.advanceViewGlide(40.0f);
  const auto heldPps = roll.getPixelsPerSecond();
  const auto heldX = roll.getScrollX();
  roll.mouseDown(mouse(roll, {600.0f, 395.0f}, juce::ModifierKeys::rightButtonModifier));
  roll.mouseUp(mouse(roll, {600.0f, 395.0f}, juce::ModifierKeys::rightButtonModifier));
  CHECK(!roll.viewGliding());
  roll.advanceViewGlide(300.0f);
  CHECK(roll.getPixelsPerSecond() == heldPps && roll.getScrollX() == heldX);
  std::printf("  selected after the click: %d\n", (int) project.getNotes()[2].isSelected());
  for (auto &note : project.getNotes())
    note.setSelected(false);
  project.getNotes()[2].setSelected(true); // (the click is the canvas's own: it may select)
  back();
  roll.glideToNotes();
  roll.advanceViewGlide(40.0f);
  roll.zoomVerticallyBy(1.25f);
  CHECK(!roll.viewGliding());
  back();

  // Shift+F: the whole length, horizontally only.
  roll.glideToFullLength();
  CHECK(roll.viewGliding());
  roll.advanceViewGlide(ViewGlide::kMs);
  CHECK(!roll.viewGliding() && roll.getScrollY() == startY && roll.getPixelsPerSemitone() == startSemi);
  CHECK(roll.getPixelsPerSecond() < startPps);
  back();

  // Reduce Motion: there at once (and no window: no fade to show).
  motion::stillWanted() = [] { return true; };
  roll.glideToNotes();
  CHECK(!roll.viewGliding() && roll.getPixelsPerSecond() == endPps && roll.getScrollX() == endX);
  CHECK(roll.zoomFade() == nullptr);
  motion::stillWanted() = [] { return false; };
  roll.setViewGlideWhenHidden(false);
  for (auto &note : project.getNotes())
    note.setSelected(false);
  roll.setProject(nullptr);
  std::printf("  the view gliding: ok\n");
}

void zoomToTheWholeSong(PianoRollComponent &roll)
{
  Project project;
  constexpr int frames = 20685; // 240 s
  auto &audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.melSpectrogram.resize(frames);
  audio.f0.assign(frames, 0.0f);
  audio.voicedMask.assign(frames, false);
  audio.warpMap.setLength(static_cast<double>(frames));
  audio.waveform.setSize(1, frames * HOP_SIZE);
  audio.waveform.clear();
  audio.originalWaveform = audio.waveform;
  PitchUndoManager history;
  show(roll, project, history);
  const double seconds = roll.getTimelineLength();
  CHECK(seconds > 239.0);
  roll.zoomToFullLength();
  CHECK(std::abs(roll.getPixelsPerSecond() - MIN_PIXELS_PER_SECOND) < 1.0e-3f); // the plug-in's, as ever
  CoordinateMapper::setMinPixelsPerSecond(1.0f);
  roll.setPixelsPerSecond(100.0f);
  roll.zoomToFullLength();
  const float whole = static_cast<float>(roll.getVisibleContentWidth() / seconds);
  CHECK(std::abs(roll.getPixelsPerSecond() - whole) < 0.05f);
  CHECK(roll.getPixelsPerSecond() * seconds <= roll.getVisibleContentWidth() + 1.0);
  // Never further out than the whole song.
  roll.setPixelsPerSecond(0.5f);
  CHECK(roll.getPixelsPerSecond() >= whole - 0.05f);
  (void)picture(roll); // the ruler drawn that far out
  CoordinateMapper::setMinPixelsPerSecond(MIN_PIXELS_PER_SECOND);
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  {
    PianoRollComponent roll;
    roll.setSize(1100, 400);
    eachByItself(roll);
    asCubasesRuler(roll);
    pTakesTheSelectedNotes(roll);
    aClickSelectsAHoldIsHeard(roll);
    oneSnapForTheGrid(roll);
    theAdaptiveGrid(roll);
    theRulerFollowsTheGrid(roll);
    notShown(roll);
    theAccompanimentLane(roll);
    theViewGliding(roll);
    zoomToTheWholeSong(roll);
  }
  {
    typedOnTheToolbar();
    theMagnetOnTheToolbar();
  }
  std::printf("LocatorTests: all passed\n");
  return 0;
}
