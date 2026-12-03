#pragma once

// Where the playhead is between two reports of it.
//
// The audio tells the window where playback is once for every buffer it has
// filled (AudioEngine's position callback; the host's position, in the
// plug-in): about 94 times a second at 512 samples and 48 kHz, 23 at 2048.
// Until 2026-12-03 the playhead was moved to the last report by a 60 Hz
// timer (in fact every 16 ms and whatever the main thread was late by: 56
// to 59 times a second on a screen that refreshes 120 times). Now it is
// moved at every refresh of the screen, to where playback is at that moment:
// the last report, and the time since.
//
// A report is heard a little after the audio made it (the main thread was
// busy), never before. So of the reports of the last moments, the one that
// puts playback furthest ahead is the one heard soonest, and the playhead
// runs from that one: position = time + the largest (reported position -
// time heard) of the last kWindowMs. A report further ahead than that moves
// the playhead there at once (the host jumped forward); a window whose
// largest is smaller than what the playhead runs on (the audio's clock runs
// a little slower than the computer's) eases it back, kEase of the time
// passed and at every frame (not a lump at each report: with a buffer of
// 93 ms that was a frame's move of 5 ms among ones of 8), so the playhead
// never steps back for it and never runs slower than 1 - kEase.
//
// What is not playback going on is not guessed at:
// - a report behind the last one (a loop back to its start, a jump back):
//   the playhead is there, and runs on from there;
// - a report more than kLeash behind where the playhead runs (playback
//   stood still a while and went on): the same;
// - moveTo (a jump by hand, an audition's start): the same, without waiting
//   for a report;
// - hold (paused, stopped, played to the end): the playhead stays where it
//   was last told, exactly;
// - no report for kLeash seconds (the audio device gone): it waits there;
// - setEnd (the end of the song, of the loop, of the audition): it waits
//   there for the report that says where playback went.
//
// Times are milliseconds of one clock (juce::Time::getMillisecondCounterHiRes
// in the App), positions seconds. Not for use across threads.
#include <algorithm>
#include <deque>
#include <limits>
#include <utility>

namespace playhead
{
class Clock
{
public:
  static constexpr double kWindowMs = 300.0;
  static constexpr double kEase = 0.05;
  static constexpr double kLeash = 0.25;

  /** Playback is at `seconds`, heard at `nowMs`; it goes on from there. */
  void report(double seconds, double nowMs)
  {
    const double ahead = seconds - nowMs / 1000.0;
    if (!live || seconds < told || ahead < offsetAt(nowMs) - kLeash)
    {
      // The first word since it began, playback went back, or it stood
      // still a while.
      heard.clear();
      heard.emplace_back(nowMs, ahead);
      offset = floor = ahead;
    }
    else
    {
      const double eased = offsetAt(nowMs);
      while (!heard.empty() && nowMs - heard.front().first > kWindowMs)
        heard.pop_front();
      heard.emplace_back(nowMs, ahead);
      floor = ahead;
      for (const auto &one : heard)
        floor = std::max(floor, one.second);
      offset = std::max(floor, eased);
    }
    offsetMs = nowMs;
    told = seconds;
    live = true;
  }

  /** Playback was put at `seconds` at `nowMs` (a jump, an audition's
   *  start): the playhead is there, and runs on from there if it was
   *  running. */
  void moveTo(double seconds, double nowMs)
  {
    heard.clear();
    offset = floor = seconds - nowMs / 1000.0;
    offsetMs = nowMs;
    told = seconds;
  }

  /** Not playing: the playhead stays where it was last told. */
  void hold()
  {
    live = false;
    heard.clear();
  }

  /** The furthest playback gets while it goes on as it is; none by default. */
  void setEnd(double seconds) { end = seconds; }

  /** A report came since it last held: at() is a guess, moving with time. */
  bool running() const { return live; }

  /** The position last reported or moved to. */
  double lastTold() const { return told; }

  /** Where the playhead is at `nowMs`. */
  double at(double nowMs) const
  {
    if (!live)
      return told;
    double guess = nowMs / 1000.0 + offsetAt(nowMs);
    guess = std::min(guess, told + kLeash);
    guess = std::min(guess, std::max(end, told));
    return std::max(guess, told);
  }

private:
  // What the playhead runs on at `nowMs`: eased from the last report's
  // towards the furthest ahead of the window.
  double offsetAt(double nowMs) const
  {
    return std::max(floor, offset - kEase * std::max(0.0, nowMs - offsetMs) / 1000.0);
  }

  bool live = false;
  double told = 0.0;
  double offset = 0.0;   // position - time, seconds, at offsetMs
  double offsetMs = 0.0; // when it was last set
  double floor = 0.0;    // the furthest ahead of the window: eased to, not below
  double end = std::numeric_limits<double>::infinity();
  std::deque<std::pair<double, double>> heard; // (when, position - time)
};
} // namespace playhead
