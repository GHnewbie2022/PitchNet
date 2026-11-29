#pragma once

#include "../JuceHeader.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

/**
 * Where an analysis' steps sit on its bar, 0 to 1 (EditorController::
 * analyzeAudio). The pitch (three models at once) and the notes (GAME,
 * from the audio alone) run side by side (the user, 2026-11-29: smoother,
 * and faster without losing anything): one bar for both, each its share of
 * the time they take together on a 4-minute lead, said as their chunks
 * finish - from any thread, never back - and creeping on between.
 */
namespace analysisprogress
{
inline constexpr double kMel = 0.175;
inline constexpr double kWorkFrom = 0.20; // the pitch and the notes from here...
inline constexpr double kWorkTo = 0.97;   // ...to here; the rest after
// The notes (about 3.5 s beside the pitch) are done well before the pitch
// (about 5.5 s): the pitch takes most of the bar.
inline constexpr double kPitchShare = 0.75;
inline constexpr double kNotesShare = 0.25;
// Between two things said, the bar creeps on at the pace so far, slowing as
// it nears this much beyond the last said, never reaching it (chunks finish
// three at once; the first three take 2.4 s while every model starts, then
// the bar jumps about 0.19). It never stands still (the user, 2026-11-30:
// it stood at 41 % - the cap was 0.10, reached early).
inline constexpr double kCreepAhead = 0.15;
// Before anything is said: the pace of a whole analysis in this many
// seconds (a 4-minute lead took about 4.5 s, 2026-11-29); the first chunks
// take a second or more.
inline constexpr double kFirstGuessSeconds = 6.0;

/** The bar with the pitch and the notes each `pitch`, `notes` (0 to 1) of the way. */
inline double work(double pitch, double notes)
{
  const double done = kPitchShare * std::clamp(pitch, 0.0, 1.0) + kNotesShare * std::clamp(notes, 0.0, 1.0);
  return kWorkFrom + (kWorkTo - kWorkFrom) * done;
}

/** Where the bar creeps to `sinceSaid` seconds after `said` was said, the
 *  bar having gone from `from` to `said` in `sinceStart` seconds: on at that
 *  pace at first, slowing as it nears kCreepAhead beyond `said`, never to
 *  kWorkTo. */
inline double creep(double from, double said, double sinceStart, double sinceSaid, double shownThen = -1.0)
{
  // From where the bar was when `said` came (it may have crept past it: a
  // small word after a long wait), toward kCreepAhead beyond `said`.
  const double base = std::max(said, shownThen);
  const double room = said + kCreepAhead - base;
  // The pace so far once there is a second of it to go by; before, the
  // first guess (one early word over a few milliseconds says nothing).
  const double pace = said > from && sinceStart >= 1.0 ? (said - from) / sinceStart
                                                       : (kWorkTo - kWorkFrom) / kFirstGuessSeconds;
  if (room <= 0.0)
    return std::min(base, kWorkTo - 0.005);
  // Nearing the cap ever more slowly: at first at `pace`.
  const double ahead = room * (1.0 - std::exp(-pace * std::max(0.0, sinceSaid) / room));
  return std::min(base + ahead, kWorkTo - 0.005);
}

/** The two said as one, from any thread, never back; the status says the
 *  pitch until it is found, then the notes. Between things said, a thread
 *  of its own lets the bar creep on (creep), every `tick`. */
class Together
{
public:
  using Say = std::function<void(double, const juce::String &)>;
  Together(Say sayTo, juce::String pitchStatus, juce::String notesStatus,
           std::chrono::milliseconds tick = std::chrono::milliseconds(50))
      : say(std::move(sayTo)), pitchText(std::move(pitchStatus)), notesText(std::move(notesStatus)),
        started(std::chrono::steady_clock::now()), saidAt(started)
  {
    if (tick.count() > 0)
      ticker = std::thread([this, tick] {
        std::unique_lock<std::mutex> held(lock);
        while (!stopping)
        {
          woken.wait_for(held, tick);
          if (stopping || pitch >= 1.0)
            continue; // the pitch found: the rest is said as it comes
          const auto now = std::chrono::steady_clock::now();
          const double crept =
              creep(kWorkFrom, reported, seconds(started, saidAt), seconds(saidAt, now), shownAtSaid);
          if (crept > shown + 1e-4)
          {
            shown = crept;
            if (say)
              say(shown, pitchText);
          }
        }
      });
  }
  ~Together()
  {
    {
      const std::lock_guard<std::mutex> held(lock);
      stopping = true;
    }
    woken.notify_all();
    if (ticker.joinable())
      ticker.join();
  }
  void pitchAt(double done) { tell(&pitch, done); }
  void notesAt(double done) { tell(&notes, done); }
  double now() const
  {
    const std::lock_guard<std::mutex> held(lock);
    return shown;
  }

private:
  static double seconds(std::chrono::steady_clock::time_point a, std::chrono::steady_clock::time_point b)
  {
    return std::chrono::duration<double>(b - a).count();
  }
  void tell(double *which, double done)
  {
    const std::lock_guard<std::mutex> held(lock);
    *which = std::max(*which, std::clamp(done, 0.0, 1.0));
    const double value = work(pitch, notes);
    if (value > reported)
    {
      reported = value;
      shownAtSaid = shown;
      saidAt = std::chrono::steady_clock::now();
    }
    if (value < shown)
      return; // crept past it already
    shown = value;
    if (say)
      say(value, pitch < 1.0 ? pitchText : notesText);
  }

  Say say;
  juce::String pitchText, notesText;
  mutable std::mutex lock;
  std::condition_variable woken;
  bool stopping = false;
  double pitch = 0.0, notes = 0.0, shown = 0.0, reported = kWorkFrom, shownAtSaid = 0.0;
  std::chrono::steady_clock::time_point started, saidAt;
  std::thread ticker;
};
} // namespace analysisprogress
