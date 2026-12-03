#pragma once

#include "../../JuceHeader.h"
#include "FrameStats.h"

#include <functional>
#include <memory>

// The frame monitor (2026-12-03, for tests; View -> Frame Rate Monitor,
// Cmd+Option+F, or PITCHNET_FPS=1 at launch): a box in the piano roll's
// corner showing, each second, the frames the piano roll drew, the screen
// refreshes that went by without one (FrameStats.h) and the longest stall,
// and the same written as a line a second to
// ~/Library/Logs/PitchNet/frames_<date>_<time>.jsonl (PITCHNET_FRAMES_DIR:
// elsewhere, for tests). A stretch of a test
// can be named (beginStretch / endStretch): the seconds in it carry its name,
// and its summary is written as a line of its own.
//
// 2026-12-03, later (FrameStats.h: by hand, scrolling stalled where the test
// did not): each second's line also has what its paints took part by part,
// the wheel and pinch events, and every stall in it - what it was made of.
// Every event is also written as a line of its own to input_<the same
// date and time>.jsonl beside the log: as macOS sent it (its deltas,
// momentum, the pointer, the keys held) and what it did to the view, enough
// to replay a hand's scrolling in a test.
class FrameMonitor : public juce::Component, private juce::Timer
{
public:
  // `watched`: the component whose paints are counted; the refreshes heard
  // are those of the screen it is on.
  explicit FrameMonitor(juce::Component &watched);
  ~FrameMonitor() override;

  // Called by the watched component at the start and the end of its paint:
  // `area` the part being drawn, `view` the part that counts as all of it.
  void paintBegan(const juce::Rectangle<int> &area, const juce::Rectangle<int> &view);
  void paintEnded();
  // Called by the watched component's paint after each of its parts: the
  // time since the last part (or the paint's start) is that part's.
  void partDone(framestats::Part part);
  // What this paint did to a cached layer.
  void layerWork(const framestats::LayerWork &work);
  // A wheel or pinch event handled; `details` (an object) is written to the
  // input log, with the time.
  void inputHandled(const framestats::Input &input, const juce::var &details);
  /** A press, drag or release of the mouse the roll handled, and how long
   *  the main thread was on it. */
  void editHandled(double beganMs, double endedMs);

  // How many seconds of the song are in view, for the log.
  std::function<double()> visibleSeconds;

  void beginStretch(const juce::String &name);
  framestats::Summary endStretch();
  // A second line in the box (a test's progress or result).
  void setNote(const juce::String &text);

  // A summary as the log writes it.
  juce::var describe(const framestats::Summary &summary, const juce::String &stretch) const;
  // A stall as the log writes it, among its second's.
  juce::var describe(const framestats::Stall &stall) const;

  juce::File getLogFile() const { return logFile; }
  juce::File getInputLogFile() const;
  static double nowMs() { return juce::Time::getMillisecondCounterHiRes(); }
  // The box's size in points.
  static constexpr int boxWidth = 470;
  static constexpr int boxHeight = 34;

  void paint(juce::Graphics &g) override;

private:
  void timerCallback() override;
  void writeLine(const juce::var &line);

  juce::Component &watched;
  framestats::Recorder recorder;
  juce::VBlankAttachment vblank;
  double startedMs = 0.0;
  double secondStartMs = 0.0;
  double paintStartMs = 0.0;
  bool paintIsWholeView = false;
  int paintDepth = 0;
  double partStartMs = 0.0;
  framestats::PartTimes paintParts{};
  framestats::LayerWork paintLayer;
  juce::String stretchName;
  double stretchStartMs = 0.0;
  juce::File logFile;
  std::unique_ptr<juce::FileOutputStream> log;
  std::unique_ptr<juce::FileOutputStream> inputLog; // made at the first event
  juce::String numbers;
  juce::String note;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(FrameMonitor)
};
