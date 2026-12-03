// 2026-12-03 (the user: the playhead moved 56 to 59 times a second on a
// screen that refreshes 120 times; measured, a 60 Hz timer moved it - 60 to
// 62 ticks a second, each to the last of the 94 positions the audio had
// reported): the playhead is moved at every refresh of the screen, to the
// last report and the time since (playhead::Clock). It moves evenly between
// the reports and with them, and what is not playback going on puts it on
// the true position at once: paused, stopped, a jump, a loop back to its
// start, new audio swapped in while playing, an audition of a stretch,
// played to the end.
#include "../Source/UI/Main/PlayheadClock.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

namespace
{
using playhead::Clock;

constexpr double kFrameMs = 1000.0 / 120.0;

// Playback as the audio runs it: `blockSeconds` more for every buffer, each
// position heard by the main thread up to `lateMs` after the buffer was
// done. The audio's clock runs `speed` of the computer's.
struct Transport
{
  double blockSeconds = 512.0 / 48000.0;
  double lateMs = 6.0;
  double speed = 1.0;
  double position = 0.0;  // at the end of the last buffer
  double blockAtMs = 0.0; // when that buffer was done
  std::mt19937 random{17};

  // Where playback truly is at `nowMs`.
  double truth(double nowMs) const { return position + (nowMs - blockAtMs) / 1000.0 * speed; }

  // The buffers done up to `nowMs`, each reported when the main thread
  // hears of it (in order; a late one is heard with the next).
  void runTo(double nowMs, Clock &clock)
  {
    std::uniform_real_distribution<double> late(0.0, lateMs);
    const double blockMs = blockSeconds * 1000.0 / speed;
    while (blockAtMs + blockMs <= nowMs)
    {
      blockAtMs += blockMs;
      position += blockSeconds;
      const double heardAt = std::min(nowMs, blockAtMs + late(random));
      clock.report(position, heardAt);
    }
  }
};

struct Run
{
  int frames = 0;
  int moved = 0;          // frames the playhead moved in
  int steppedBack = 0;
  double worstError = 0.0;  // against where playback truly was, seconds
  double leastStep = 1.0e9; // the smallest and largest move in a frame, seconds
  double mostStep = 0.0;
  double last = 0.0;
};

// Frames from `fromMs` for `seconds`: the transport runs, the playhead is
// read at each.
Run frames(Transport &transport, Clock &clock, double fromMs, double seconds, double settleMs = 0.0)
{
  Run run;
  bool first = true;
  for (double now = fromMs; now < fromMs + seconds * 1000.0; now += kFrameMs)
  {
    transport.runTo(now, clock);
    const double at = clock.at(now);
    if (now - fromMs >= settleMs)
    {
      if (!first)
      {
        const double step = at - run.last;
        run.moved += step > 0.0 ? 1 : 0;
        run.steppedBack += step < 0.0 ? 1 : 0;
        run.leastStep = std::min(run.leastStep, step);
        run.mostStep = std::max(run.mostStep, step);
      }
      run.worstError = std::max(run.worstError, std::abs(at - transport.truth(now)));
      ++run.frames;
      first = false;
    }
    run.last = at;
  }
  return run;
}

// 1. Between the reports: a move at every refresh of the screen, all nearly
//    the same size, none back, within 2 ms of where playback is. Whatever
//    the buffer: 512 samples at 48 kHz (94 reports a second), 128, 2048 at
//    44.1 kHz (21 a second), 4096.
void itMovesAtEveryRefresh()
{
  struct Case { double block; double late; };
  for (const auto &c : {Case{512.0 / 48000.0, 6.0}, Case{128.0 / 48000.0, 6.0},
                        Case{2048.0 / 44100.0, 6.0}, Case{4096.0 / 44100.0, 10.0},
                        Case{512.0 / 48000.0, 0.0}})
  {
    Transport transport;
    transport.blockSeconds = c.block;
    transport.lateMs = c.late;
    transport.position = 30.0;
    transport.blockAtMs = 5000.0;
    Clock clock;
    const auto run = frames(transport, clock, 5000.0, 10.0, 600.0);
    std::printf("a buffer of %.1f ms, heard up to %.0f ms late: %d frames, moved in %d, back in %d, "
                "a frame's move %.2f to %.2f ms, at most %.2f ms from playback\n",
                c.block * 1000.0, c.late, run.frames, run.moved, run.steppedBack,
                run.leastStep * 1000.0, run.mostStep * 1000.0, run.worstError * 1000.0);
    CHECK(run.frames >= 1127);
    CHECK(run.moved == run.frames - 1); // every refresh
    CHECK(run.steppedBack == 0);
    CHECK(run.leastStep > 0.9 * kFrameMs / 1000.0 * 0.9);
    CHECK(run.mostStep < kFrameMs / 1000.0 + 0.004);
    CHECK(run.worstError < 0.002 + (c.late > 6.0 ? 0.002 : 0.0));
    CHECK(clock.running());
  }
  // The timer before: moved to the last report every 16 ms and a little. In
  // a second, 60 moves of 0 to 21 ms. (What was measured, for the record.)
}

// 2. The audio's clock is not the computer's: 0.1 % slower or faster, the
//    playhead stays with playback and never steps back.
void anotherClock()
{
  for (const double speed : {0.999, 1.001})
  {
    Transport transport;
    transport.speed = speed;
    transport.blockAtMs = 1000.0;
    Clock clock;
    const auto run = frames(transport, clock, 1000.0, 30.0, 600.0);
    std::printf("the audio's clock at %.3f: at most %.2f ms from playback, back in %d frames\n", speed,
                run.worstError * 1000.0, run.steppedBack);
    CHECK(run.steppedBack == 0);
    CHECK(run.worstError < 0.002);
  }
}

// 3. Paused: the playhead is on the position it was last told, exactly, and
//    stays. Played again from there: it runs on from the first report.
void paused()
{
  Transport transport;
  transport.blockAtMs = 2000.0;
  transport.position = 12.0;
  Clock clock;
  (void)frames(transport, clock, 2000.0, 2.0);
  const double now = 4000.0;
  CHECK(clock.at(now) > clock.lastTold()); // guessed ahead of the last report
  clock.hold();
  CHECK(!clock.running());
  const double told = clock.lastTold();
  CHECK(told == transport.position);
  for (const double later : {now, now + 8.0, now + 500.0, now + 60000.0})
    CHECK(clock.at(later) == told);
  // The engine's own position, told on pausing (MainComponent::pause seeks
  // to the playhead): there.
  clock.moveTo(12.5, now + 10.0);
  CHECK(clock.at(now + 10.0) == 12.5 && clock.at(now + 3000.0) == 12.5);
  // Played again: still until the first report, then on from it.
  transport.position = 12.5;
  transport.blockAtMs = now + 5000.0;
  CHECK(clock.at(now + 5005.0) == 12.5);
  const auto run = frames(transport, clock, now + 5000.0, 1.0, 600.0);
  CHECK(clock.running() && run.steppedBack == 0 && run.worstError < 0.002);
}

// 4. Stopped: on the position the transport was put back to (the playhead's
//    marker), exactly, whatever was guessed.
void stopped()
{
  Transport transport;
  transport.blockAtMs = 0.0;
  transport.position = 40.0;
  Clock clock;
  (void)frames(transport, clock, 0.0, 3.0);
  clock.hold();
  clock.moveTo(7.25, 3000.0);
  CHECK(clock.at(3000.0) == 7.25);
  CHECK(clock.at(3008.0) == 7.25 && clock.at(9000.0) == 7.25);
  CHECK(!clock.running());
}

// 5. A jump while playing, forward or back: the playhead is on the new
//    position in the same frame, then runs on from it - no way back to the
//    old place, no step when the reports from the new place come.
void aJump()
{
  for (const double target : {95.0, 3.0})
  {
    Transport transport;
    transport.blockAtMs = 0.0;
    transport.position = 50.0;
    Clock clock;
    (void)frames(transport, clock, 0.0, 2.0);
    const double now = 2000.0;
    clock.moveTo(target, now);
    CHECK(clock.at(now) == target);
    CHECK(clock.running());
    // The audio goes on from the target with its next buffer.
    transport.position = target;
    transport.blockAtMs = now;
    const auto run = frames(transport, clock, now, 2.0);
    std::printf("a jump to %.0f s: back in %d frames, a frame's move %.2f to %.2f ms, at most %.2f ms off\n",
                target, run.steppedBack, run.leastStep * 1000.0, run.mostStep * 1000.0,
                run.worstError * 1000.0);
    CHECK(run.steppedBack == 0);
    CHECK(run.mostStep < kFrameMs / 1000.0 + 0.004);
    // On the target it is a buffer ahead at the most (the audio had not
    // moved yet), and eases back.
    CHECK(run.worstError < transport.blockSeconds + 0.002);
    CHECK(std::abs(clock.at(now + 2000.0) - transport.truth(now + 2000.0)) < 0.002);
  }
  // The host jumps (the plug-in: no word but the reports): forward, there
  // with the report; back, the same.
  Transport transport;
  transport.position = 20.0;
  Clock clock;
  (void)frames(transport, clock, 0.0, 1.0);
  clock.report(64.0, 1000.0);
  CHECK(clock.at(1000.0) == 64.0);
  CHECK(std::abs(clock.at(1008.0) - 64.008) < 1.0e-9);
  clock.report(5.0, 1010.0);
  CHECK(clock.at(1010.0) == 5.0);
  CHECK(std::abs(clock.at(1020.0) - 5.010) < 1.0e-9);
  // A little back (a tenth of a second: less than the playhead may run
  // ahead of the reports): there too, at once.
  clock.report(4.9, 1020.0);
  CHECK(clock.at(1020.0) == 4.9);
  CHECK(std::abs(clock.at(1028.0) - 4.908) < 1.0e-9);
}

// 6. A loop: the playhead does not pass the loop's end, and is on the true
//    position with the report from past the wrap, in the same frame.
void aLoop()
{
  const double loopStart = 10.0, loopEnd = 12.0;
  Transport transport;
  transport.position = 10.0;
  Clock clock;
  clock.setEnd(loopEnd);
  double mostPast = 0.0, worstAfterWrap = 0.0;
  int wraps = 0, frameCount = 0, backWithinLap = 0;
  double last = 0.0;
  bool wrappedThisFrame = false;
  std::uniform_real_distribution<double> late(0.0, 4.0);
  for (double now = 0.0; now < 9000.0; now += kFrameMs, ++frameCount)
  {
    // The audio, wrapping at the loop's end on the sample.
    wrappedThisFrame = false;
    const double blockMs = transport.blockSeconds * 1000.0;
    while (transport.blockAtMs + blockMs <= now)
    {
      transport.blockAtMs += blockMs;
      transport.position += transport.blockSeconds;
      if (transport.position >= loopEnd)
      {
        transport.position = loopStart + (transport.position - loopEnd);
        ++wraps;
        wrappedThisFrame = true;
      }
      clock.report(transport.position, std::min(now, transport.blockAtMs + late(transport.random)));
    }
    const double at = clock.at(now);
    mostPast = std::max(mostPast, at - loopEnd);
    if (wrappedThisFrame)
      worstAfterWrap = std::max(worstAfterWrap, std::abs(at - transport.truth(now)));
    else if (frameCount > 0 && at < last)
      ++backWithinLap;
    last = at;
  }
  std::printf("a loop of 2 s: %d wraps, %.3f ms past its end at the most, %.2f ms off in the frame of a wrap, "
              "%d steps back within a lap\n",
              wraps, mostPast * 1000.0, worstAfterWrap * 1000.0, backWithinLap);
  CHECK(wraps == 4);
  CHECK(mostPast <= 0.0);
  CHECK(worstAfterWrap < 0.004);
  CHECK(backWithinLap == 0);
}

// 7. New audio swapped in while playing: playback goes on where it was (the
//    engine keeps its position), and so does the playhead - no step. When
//    the swap does move the position (another sample rate, rounded), the
//    playhead is where the next report says.
void newAudioWhilePlaying()
{
  Transport transport;
  transport.position = 33.0;
  Clock clock;
  const auto before = frames(transport, clock, 0.0, 2.0, 600.0);
  // The swap: nothing told, the reports go on.
  const auto after = frames(transport, clock, 2000.0, 2.0);
  CHECK(before.steppedBack == 0 && after.steppedBack == 0);
  CHECK(after.mostStep < kFrameMs / 1000.0 + 0.004 && after.worstError < 0.002);
  // Moved by the swap, a little ahead, then behind.
  const double now = 4000.0;
  transport.runTo(now, clock);
  clock.report(transport.position + 0.180, now);
  CHECK(clock.at(now) == transport.position + 0.180);
  clock.report(transport.position - 0.090, now + 1.0);
  CHECK(clock.at(now + 1.0) == transport.position - 0.090);
}

// 8. An audition of a stretch (playRangeOnce): from its start at once, not
//    past its end, and off it the moment it is over.
void anAudition()
{
  const double start = 61.2, end = 61.9, cursorBefore = 14.0;
  Clock clock;
  clock.hold();
  clock.moveTo(cursorBefore, 0.0);
  // Begun: the stretch's start, the end set.
  clock.moveTo(start, 100.0);
  clock.setEnd(end);
  CHECK(clock.at(100.0) == start && clock.at(150.0) == start); // nothing heard yet
  Transport transport;
  transport.position = start;
  transport.blockAtMs = 100.0;
  double most = 0.0, last = start;
  int back = 0;
  for (double now = 100.0; now < 100.0 + 760.0; now += kFrameMs)
  {
    // The engine stops on the stretch's end.
    const double blockMs = transport.blockSeconds * 1000.0;
    while (transport.blockAtMs + blockMs <= now && transport.position < end)
    {
      transport.blockAtMs += blockMs;
      transport.position = std::min(end, transport.position + transport.blockSeconds);
      clock.report(transport.position, transport.blockAtMs);
    }
    const double at = clock.at(now);
    most = std::max(most, at);
    back += at < last ? 1 : 0;
    last = at;
  }
  CHECK(most == end); // reached it, never passed it
  CHECK(back == 0);
  // Over: back where the cursor was.
  clock.hold();
  clock.moveTo(cursorBefore, 900.0);
  clock.setEnd(std::numeric_limits<double>::infinity());
  CHECK(clock.at(900.0) == cursorBefore && clock.at(5000.0) == cursorBefore);
}

// 9. Played to the end: the playhead stops on the end (the last report may
//    be a buffer short of it), then is wherever the transport is put.
void playedToTheEnd()
{
  const double duration = 100.0;
  Transport transport;
  transport.position = 99.0;
  Clock clock;
  clock.setEnd(duration);
  double most = 0.0;
  for (double now = 0.0; now < 1400.0; now += kFrameMs)
  {
    const double blockMs = transport.blockSeconds * 1000.0;
    while (transport.blockAtMs + blockMs <= now && transport.position + transport.blockSeconds <= duration)
    {
      transport.blockAtMs += blockMs;
      transport.position += transport.blockSeconds;
      clock.report(transport.position, transport.blockAtMs);
    }
    most = std::max(most, clock.at(now));
  }
  CHECK(most <= duration);
  CHECK(most > duration - transport.blockSeconds);
  CHECK(clock.at(60000.0) <= duration);
  // The engine's word that it finished: stopped, back at the playhead.
  clock.hold();
  clock.moveTo(20.0, 1500.0);
  CHECK(clock.at(1500.0) == 20.0);
}

// 10. The audio stops telling (the device gone, the host stalled): the
//     playhead waits a quarter of a second past the last report.
void noWord()
{
  Transport transport;
  transport.position = 5.0;
  Clock clock;
  (void)frames(transport, clock, 0.0, 1.0);
  const double told = clock.lastTold();
  CHECK(clock.at(1100.0) > told + 0.05);
  CHECK(clock.at(1400.0) == told + Clock::kLeash);
  CHECK(clock.at(90000.0) == told + Clock::kLeash);
  // The same positions reported again and again (a host polled by a timer
  // while its transport stands still): the same.
  for (double now = 1400.0; now < 2400.0; now += 33.0)
    clock.report(told, now);
  CHECK(clock.at(2400.0) <= told + Clock::kLeash);
}

// 11. The plug-in's other way to hear of the host's position: a timer of
//     its own asks 30 times a second and is told the last buffer's. Still a
//     move at every refresh, none back.
void askedByATimer()
{
  const double block = 1024.0 / 48000.0;
  Clock clock;
  double last = 0.0;
  int back = 0, moved = 0, count = 0;
  double worst = 0.0;
  double nextAsk = 0.0;
  for (double now = 0.0; now < 6000.0; now += kFrameMs)
  {
    while (nextAsk <= now)
    {
      // The position of the last whole buffer at the time of asking.
      const double position = 8.0 + std::floor(nextAsk / 1000.0 / block) * block;
      clock.report(position, nextAsk);
      nextAsk += 1000.0 / 30.0;
    }
    const double at = clock.at(now);
    if (now >= 700.0)
    {
      back += at < last ? 1 : 0;
      moved += at > last ? 1 : 0;
      worst = std::max(worst, std::abs(at - (8.0 + now / 1000.0)));
      ++count;
    }
    last = at;
  }
  std::printf("asked 30 times a second: moved in %d of %d frames, back in %d, at most %.2f ms off\n", moved,
              count, back, worst * 1000.0);
  CHECK(back == 0);
  CHECK(moved == count);
  CHECK(worst < block + 0.002);
}

// 12. Playback stands still and goes on (a note held and dragged loops on
//     its own over the song; the device stalls): the position did not move
//     while the time did. A long while: the playhead waited kLeash past the
//     last report, and is on the true position with the first report after.
//     A short one: it does not step back, and is with playback again within
//     the time kEase takes.
void stoodStill()
{
  for (const double stillMs : {700.0, 5000.0, 120.0})
  {
    Transport transport;
    transport.position = 44.0;
    Clock clock;
    (void)frames(transport, clock, 0.0, 2.0);
    const double told = clock.lastTold();
    const double resumed = 2000.0 + stillMs;
    double most = 0.0;
    for (double now = 2000.0; now < resumed; now += kFrameMs)
      most = std::max(most, clock.at(now));
    CHECK(most <= told + Clock::kLeash);
    // It goes on from where it stood.
    transport.blockAtMs = resumed;
    const bool longWhile = stillMs > Clock::kLeash * 1000.0;
    const auto first = frames(transport, clock, resumed, 0.05); // the first reports come
    const auto then = frames(transport, clock, resumed + 50.0, 3.95);
    const auto settled = frames(transport, clock, resumed + 4000.0, 1.0);
    std::printf("still for %.0f ms: at most %.1f ms past the last report; 50 ms after it went on, "
                "at most %.1f ms off; back in %d frames\n", stillMs, (most - told) * 1000.0,
                then.worstError * 1000.0, first.steppedBack + then.steppedBack);
    CHECK(settled.worstError < 0.002 && settled.steppedBack == 0 && then.steppedBack == 0);
    if (longWhile)
    {
      // One step back, onto the truth, with the first report.
      CHECK(first.steppedBack == 1);
      CHECK(then.worstError < transport.blockSeconds + 0.002);
    }
    else
    {
      CHECK(first.steppedBack == 0);
      // Ahead by the while it stood still (and the buffer it was ahead by).
      CHECK(then.worstError <= stillMs / 1000.0 + transport.blockSeconds + 0.002);
    }
  }
}
} // namespace

int main()
{
  itMovesAtEveryRefresh();
  anotherClock();
  paused();
  stopped();
  aJump();
  aLoop();
  newAudioWhilePlaying();
  anAudition();
  playedToTheEnd();
  noWord();
  askedByATimer();
  stoodStill();
  std::printf("PlayheadClockTests: all passed\n");
  return 0;
}
