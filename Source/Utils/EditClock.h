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
 *
 * And how long the mouse had been still when a drag was let go, and for a
 * warp drag how long the anchor had stayed where it was: what a render begun
 * while the mouse is held still would have had before the release (the user
 * asked to measure that, 2026-12-08, "量拖動中先算"). Pitch drags are
 * timed the same way, from the release to the bar going ("pitch drag: ...").
 * Message thread.
 */
namespace editclock
{
inline std::atomic<double> &releasedAt()
{
  static std::atomic<double> at{0.0};
  return at;
}

/** The drag on now: when it began, the mouse last moved, the value it sets
 *  last changed (0: not tracked), and how often the mouse moved. */
struct Drag
{
  double downAt = 0.0, movedAt = 0.0, changedAt = 0.0;
  int moves = 0;
  juce::String kind = "warp drag";
};

inline Drag &drag()
{
  static Drag d;
  return d;
}

inline void dragDown()
{
  const double now = juce::Time::getMillisecondCounterHiRes();
  drag() = {now, now, 0.0, 0, drag().kind};
}

inline void dragMoved()
{
  drag().movedAt = juce::Time::getMillisecondCounterHiRes();
  ++drag().moves;
}

/** What the drag sets has just changed (a warp anchor placed elsewhere). */
inline void valueChanged() { drag().changedAt = juce::Time::getMillisecondCounterHiRes(); }

/** A drag that moved is let go and a render follows: logs how long it was
 *  held and how long it had been still, and times what follows. */
inline void letGo(const juce::String &kind = "warp drag")
{
  auto &d = drag();
  const double now = juce::Time::getMillisecondCounterHiRes();
  if (d.downAt <= 0.0 || d.moves == 0)
    return;
  juce::String line = kind + ": let go after " + juce::String(now - d.downAt, 0) +
                      " ms held, the mouse still for " + juce::String(now - d.movedAt, 0) + " ms";
  if (d.changedAt > 0.0)
    line << ", the value the same for " << juce::String(now - d.changedAt, 0) << " ms";
  LOG(line);
  d.kind = kind;
  d.downAt = 0.0;
  releasedAt().store(now);
}

/** Logs `what` with the time since the drag was let go, if one was. */
inline void mark(const juce::String &what)
{
  const double at = releasedAt().load();
  if (at <= 0.0)
    return;
  LOG(drag().kind + ": " + what + " " + juce::String(juce::Time::getMillisecondCounterHiRes() - at, 0) +
      " ms after letting go");
}

/** The wait is over: marks it and forgets the drag. */
inline void finish(const juce::String &what)
{
  mark(what);
  releasedAt().store(0.0);
}
} // namespace editclock
