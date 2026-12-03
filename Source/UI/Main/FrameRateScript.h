#pragma once

#include "../../JuceHeader.h"
#include "../PianoRoll/FrameStats.h"

#include <functional>
#include <vector>

class PianoRollComponent;

// The frame rate test (2026-12-03, for tests; View -> Run Frame Rate Test,
// or PITCHNET_FPS_SCRIPT=1 at launch): the same moves every time, so that a
// change to how the piano roll draws is measured in the App, before and
// after it. macOS finishes colouring a frame on a background queue and the
// next frame waits for it, which a measure outside the App does not see.
//
// With the whole song in view, then close in (8 s in view, where the notes
// are densest), 5 s of each, after 1.5 s for the view to settle:
// - hover: the pointer goes to the next note in view 120 times a second,
//   so the note under it changes every time;
// - scroll: the wheel scrolls one way, then back, 480 points a second
//   (the other way at once at the top or the bottom, and a quarter of the
//   view's height from where the notes' rows are centred: since 2026-12-03,
//   when the user saw it scroll over rows with no notes - half the frames
//   of the close view drew none, and the frame rate read high);
// - play: the song plays, silenced, from the view's left.
// Then, from the whole song again, 5 s of zoom: the wheel over the ruler,
// above where the notes are densest, zooms in to about 8 s in view and back
// out (added 2026-12-03: zooming by hand with four leads was slow too; at
// the view's middle until that afternoon, which in the user's song is a
// break with no notes).
// Then, if a log of the wheel by hand was given (setReplay; at launch,
// PITCHNET_FPS_REPLAY=<an input_*.jsonl the frame monitor wrote>): its
// events again, each at its time and with its deltas, pointer and held keys
// (added 2026-12-03: the user's Magic Mouse sends 58 to 119 events a second,
// some of them 2 to 5 at once, and the view stalled as the test's even 120 a
// second never made it). The log is taken in parts, one for every pause of a
// second or more in it; before a part the view is put where the log says it
// was before the part's first event (zoom and scroll; a log without that
// has the zoom alone, and the part goes where the notes are densest - along
// the song and down the rows; so does the close view of the test's own).
// PITCHNET_FPS_REPLAY_ONLY=1: the replay alone.
// The frame monitor (PianoRoll/FrameMonitor.h) is shown and writes each
// stretch to its log; all of them are written together to
// frames_test_<date>_<time>.json beside it, and its box shows the frames a
// second of each. The view, the playhead and the sound are put back.
class FrameRateScript : private juce::Timer
{
public:
  struct Hooks
  {
    std::function<double()> playhead;
    std::function<void(double)> setPlayhead;
    std::function<void(bool)> setPlaying;
    std::function<void(bool)> silence;
    std::function<void()> finished;
  };

  // An event of the frame monitor's input log (FrameMonitor::inputHandled).
  struct ReplayEvent
  {
    double seconds = 0.0; // the log's t
    bool pinch = false;
    float scale = 1.0f; // a pinch's
    float deltaX = 0.0f;
    float deltaY = 0.0f;
    bool smooth = true;
    bool inertial = false;
    bool reversed = false;
    juce::Point<float> position;
    juce::ModifierKeys mods;
    // The view's zoom after it.
    float pixelsPerSecond = 0.0f;
    float pixelsPerSemitone = 0.0f;
    // The view before it, when the log has it (pps0, ppsY0, scrollX0,
    // scrollY0: logs since 2026-12-03, or worked out for an older one). A
    // value the log does not have is below zero.
    float pixelsPerSecondBefore = -1.0f;
    float pixelsPerSemitoneBefore = -1.0f;
    double scrollXBefore = -1.0;
    double scrollYBefore = -1.0;
    // How large the view was (viewW, viewH, points); below zero without.
    int viewWidth = -1;
    int viewHeight = -1;
  };
  static std::vector<ReplayEvent> readReplay(const juce::File &inputLog);

  FrameRateScript(PianoRollComponent &roll, Hooks hooks);
  ~FrameRateScript() override;

  // Before start(): the events to play again after the test's own moves
  // (alone, without them).
  void setReplay(std::vector<ReplayEvent> events, bool alone = false);
  // The most replayed events sent with no message between them.
  int mostReplayedAtOnce() const { return replayedAtOnce; }

  void start();
  bool isRunning() const { return running; }
  // Every stretch this many times as long (tests: shorter).
  void setDurationScale(double scale) { durationScale = scale; }
  juce::File getResultFile() const { return resultFile; }

  static constexpr double closeViewSeconds = 8.0;

private:
  enum class Move
  {
    Settle,
    Hover,
    Scroll,
    Play,
    Zoom,
    Replay,
    Resize, // (PITCHNET_FPS_EDIT) a note's right edge dragged in and back out
    Pitch   // (PITCHNET_FPS_EDIT) a note dragged up and down
  };
  struct Step
  {
    juce::String name; // the log's: "full-hover"
    bool wholeSong;
    Move move;
    double ms;
    // A part of the replay (and the settling before it): its events.
    int replayPart = -1;
    size_t firstEvent = 0;
    size_t lastEvent = 0; // one past
    // A close view this many seconds wide (0: closeViewSeconds).
    double viewSeconds = 0.0;
  };

  void timerCallback() override;
  void beginStep();
  void finishStep();
  void finish(bool completed);
  void showProgress();
  void addStandardSteps();
  // The view as the log says it was before this part of the replay.
  void setViewForReplayPart(const Step &step);
  // The roll's view as large as the log's (viewW, viewH): the window grows
  // or shrinks by what it is off, inside its screen; put back at the end.
  void setViewSizeForReplayPart(const ReplayEvent &first);
  void replay(const ReplayEvent &event);
  juce::MouseEvent pointerAt(juce::Point<float> position, bool buttonDown = false) const;
  // Where the close view begins: the 8 s with the most notes.
  double closeViewStart() const;
  // Down the rows: the rows with the most notes among those the view shows
  // along the song, at the view's middle (2026-12-03: the middle of the
  // song's lowest and highest note is no place the notes are, with rows 52
  // points high and two or three of them in view - the user's zoom).
  void centreOnBusiestRows();

  PianoRollComponent &roll;
  Hooks hooks;
  std::vector<Step> steps;
  size_t stepIndex = 0;
  double stepStartMs = 0.0;
  bool running = false;
  bool playing = false;
  double durationScale = 1.0;
  std::vector<juce::Point<float>> hoverPath;
  size_t hoverIndex = 0;
  std::vector<double> noteTimes; // seconds, read with the whole song in view
  bool scrollDown = true;
  int scrollSecond = 0;
  double lastScrollY = -1.0;
  double scrollHomeY = 0.0;    // the notes' rows centred: the scroll stays near
  float zoomPointerX = 0.0f;   // over the ruler, above the densest notes
  double zoomStepDelta = 0.0; // the wheel's deltaY a tick, zooming in
  // A drag of a note (Move::Resize, Move::Pitch): where the button went
  // down, how far it goes, whether it is down.
  juce::Point<float> dragFrom;
  float dragReach = 0.0f;
  float dragHome = 0.0f; // Resize: the edge itself, where the drag ends
  bool dragging = false;
  // PITCHNET_FPS_EDIT_SLOW=<ms> (tests): the edge is dragged as by a slow
  // hand - the note clicked first, then one frame of the recording every so
  // many ms and no event in between.
  double slowStepMs = 0.0;
  int slowStep = -1;
  std::vector<ReplayEvent> replayEvents;
  size_t replayIndex = 0;
  int replayedAtOnce = 0;

  // What is put back at the end.
  float pixelsPerSecondBefore = 0.0f;
  float pixelsPerSemitoneBefore = 0.0f;
  double scrollXBefore = 0.0;
  double scrollYBefore = 0.0;
  double playheadBefore = 0.0;
  juce::Rectangle<int> windowBoundsBefore; // empty: the window was not resized

  struct Result
  {
    Step step;
    framestats::Summary summary;
    juce::var line;
  };
  std::vector<Result> results;
  juce::Time startedAt;
  juce::File resultFolder;
  juce::File resultFile;
};
