#pragma once

#include "../JuceHeader.h"
#include "AppLogger.h"

#include <atomic>

/**
 * When the last warp drag was let go, and how long after it the new sound
 * was swapped into playback and the render bar went: written to the log, as
 * the wait the user has after a drag ("warp drag: ... ms after letting go").
 * A stopwatch read 0.42 - 0.46 s both with and without the bar's 150 ms
 * hold (2026-12-08): what it reads is the user's own reaction as much.
 * Message thread.
 */
namespace editclock
{
inline std::atomic<double> &releasedAt()
{
  static std::atomic<double> at{0.0};
  return at;
}

inline void letGo() { releasedAt().store(juce::Time::getMillisecondCounterHiRes()); }

/** Logs `what` with the time since the drag was let go, if one was. */
inline void mark(const juce::String &what)
{
  const double at = releasedAt().load();
  if (at <= 0.0)
    return;
  LOG("warp drag: " + what + " " + juce::String(juce::Time::getMillisecondCounterHiRes() - at, 0) +
      " ms after letting go");
}

/** The wait is over: marks it and forgets the drag. */
inline void finish(const juce::String &what)
{
  mark(what);
  releasedAt().store(0.0);
}
} // namespace editclock
