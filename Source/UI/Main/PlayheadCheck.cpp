// UI tests only: PITCHNET_PLAYHEAD_CHECK=1 (the standalone).
//
// The playhead is moved at every refresh of the screen to where playback is
// (PlayheadClock.h; PlayheadClockTests has the arithmetic). This checks the
// wiring in the App itself, with its engine and its window: once a project
// of 30 s or more is open it plays, jumps forward and back, pauses, loops,
// stops, auditions a stretch, plays to the end and swaps new audio in while
// playing, and writes to the log, for each, whether every position the
// cursor was put on was a true one ("playhead check: ... ok" or "FAILED").
// Run it with PITCHNET_SILENT_OUTPUT=1 on a copy of a project: it moves the
// playhead and the loop.
#include "../MainComponent.h"

void MainComponent::PlayheadSeen::see(double position)
{
  if (any && position > last)
  {
    ++moves;
    biggestStep = std::max(biggestStep, position - last);
  }
  if (any && position < last)
  {
    ++back;
    backFromLeast = std::min(backFromLeast, last);
    backToMost = std::max(backToMost, position);
  }
  least = any ? std::min(least, position) : position;
  most = any ? std::max(most, position) : position;
  last = position;
  any = true;
}

void MainComponent::runPlayheadScript()
{
  static const bool wanted =
      juce::SystemStats::getEnvironmentVariable("PITCHNET_PLAYHEAD_CHECK", {}).isNotEmpty();
  struct State
  {
    int step = 0;
    double since = 0.0;   // when the step began, ms
    double t0 = 0.0;      // where it plays from
    double duration = 0.0;
    double target = 0.0;
    double cursorBefore = 0.0;
    double mostOff = 0.0; // the cursor against the engine's position, playing
    bool swapped = false;
    double swapSeconds = 0.0; // how long the loading held the main thread
    int failures = 0;
    LoopRange loopBefore;
    double playheadBefore = 0.0;
    bool modifiedBefore = false;
  };
  static State c;
  if (!wanted || c.step < 0 || isPluginMode())
    return;
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  auto *project = getProject();
  if (engine == nullptr || project == nullptr || engine->getDuration() < 30.0 ||
      project->getNotes().empty() || leadLoadTotal > 0)
    return;

  const double now = juce::Time::getMillisecondCounterHiRes();
  if (c.since == 0.0)
    c.since = now;
  const double waited = (now - c.since) / 1000.0;
  const auto next = [&]()
  {
    ++c.step;
    c.since = now;
    c.mostOff = 0.0;
    playheadSeen = {};
    previewSeen = {};
  };
  const auto verdict = [&](const juce::String &what, bool ok, const juce::String &detail)
  {
    LOG("playhead check: " + what + (ok ? " ok - " : " FAILED - ") + detail);
    c.failures += ok ? 0 : 1;
  };
  const auto seen = [&](const PlayheadSeen &s)
  {
    if (!s.any)
      return juce::String("the cursor was not moved");
    return "the cursor was put on " + juce::String(s.least, 4) + " to " + juce::String(s.most, 4) +
           " s, forward " + juce::String(s.moves) + " times (" + juce::String(s.biggestStep * 1000.0, 1) +
           " ms at the most), back " + juce::String(s.back) + " times";
  };
  const double cursor = pianoRoll.getCursorTime();
  if (engine->isPlaying() && playheadSeen.any)
    c.mostOff = std::max(c.mostOff, std::abs(cursor - engine->getPosition()));
  const double slack = 0.6; // how far past a place 0.5 s of playing gets
  // The engine keeps whole samples and the cursor ignores less than 0.1 ms.
  const auto near = [](double a, double b) { return std::abs(a - b) < 1.0e-4; };
  const auto stayedOn = [&](const PlayheadSeen &s, double place)
  { return !s.any || (near(s.least, place) && near(s.most, place)); };

  switch (c.step)
  {
  case 0: // a project is open and still
    if (isPlaying || previewRegionActive || engine->isPlaying())
    {
      c.since = now;
      return;
    }
    if (waited < 3.0)
      return;
    playheadWatched = true;
    c.duration = engine->getDuration();
    c.t0 = std::min(20.0, c.duration * 0.2);
    c.loopBefore = project->getLoopRange();
    c.playheadBefore = pianoRoll.getPlayheadTime();
    c.modifiedBefore = project->isModified();
    if (c.loopBefore.enabled && toolbar.onToggleLoop)
      toolbar.onToggleLoop(false);
    LOG("playhead check: a song of " + juce::String(c.duration, 2) + " s, from " + juce::String(c.t0, 2) + " s");
    setPlayhead(c.t0, false);
    play();
    next();
    return;

  case 1: // playing
    if (waited < 1.5)
      return;
    verdict("playing", playheadSeen.back == 0 && playheadSeen.moves >= 100 &&
                           playheadSeen.least >= c.t0 - 1.0e-4 &&
                           playheadSeen.most <= c.t0 + 1.5 + slack && c.mostOff < 0.05,
            seen(playheadSeen) + " in 1.5 s, at most " + juce::String(c.mostOff * 1000.0, 1) +
                " ms from the engine's position");
    // A jump forward while it plays.
    c.target = std::min(c.t0 + 30.0, c.duration - 15.0);
    setPlayhead(c.target, false);
    verdict("a jump forward, at once", pianoRoll.getCursorTime() == c.target,
            "the cursor on " + juce::String(pianoRoll.getCursorTime(), 4) + " s for " + juce::String(c.target, 4));
    next();
    return;

  case 2:
    if (waited < 0.5)
      return;
    verdict("a jump forward, after", playheadSeen.any && playheadSeen.back == 0 &&
                                         playheadSeen.least >= c.target - 1.0e-4 &&
                                         playheadSeen.most <= c.target + slack && c.mostOff < 0.05,
            seen(playheadSeen) + ", the target " + juce::String(c.target, 4) + " s");
    // And back.
    c.target = c.t0 + 5.0;
    setPlayhead(c.target, false);
    verdict("a jump back, at once", pianoRoll.getCursorTime() == c.target,
            "the cursor on " + juce::String(pianoRoll.getCursorTime(), 4) + " s for " + juce::String(c.target, 4));
    next();
    return;

  case 3:
    if (waited < 0.5)
      return;
    verdict("a jump back, after", playheadSeen.any && playheadSeen.back == 0 &&
                                      playheadSeen.least >= c.target - 1.0e-4 &&
                                      playheadSeen.most <= c.target + slack && c.mostOff < 0.05,
            seen(playheadSeen) + ", the target " + juce::String(c.target, 4) + " s");
    pause(); // back to the playhead's marker
    verdict("paused, at once", pianoRoll.getCursorTime() == pianoRoll.getPlayheadTime() && !engine->isPlaying(),
            "the cursor on " + juce::String(pianoRoll.getCursorTime(), 4) + " s, the playhead " +
                juce::String(pianoRoll.getPlayheadTime(), 4));
    next();
    return;

  case 4: // paused
    if (waited < 0.5)
      return;
    verdict("paused, after", pianoRoll.getCursorTime() == pianoRoll.getPlayheadTime() &&
                                 stayedOn(playheadSeen, pianoRoll.getPlayheadTime()),
            seen(playheadSeen) + ", the playhead " + juce::String(pianoRoll.getPlayheadTime(), 4));
    // A loop of a second.
    project->setLoopRange(c.t0, c.t0 + 1.0);
    if (toolbar.onToggleLoop)
      toolbar.onToggleLoop(true);
    setPlayhead(c.t0, false);
    play();
    next();
    return;

  case 5: // looping
    if (waited < 3.4)
      return;
    verdict("a loop", playheadSeen.least >= c.t0 - 1.0e-4 && playheadSeen.most <= c.t0 + 1.0 + 1.0e-4 &&
                          playheadSeen.back >= 2 && playheadSeen.back <= 4 &&
                          playheadSeen.backFromLeast >= c.t0 + 0.9 && playheadSeen.backToMost <= c.t0 + 0.1,
            seen(playheadSeen) + "; back from " + juce::String(playheadSeen.backFromLeast, 4) +
                " s at the least, to " + juce::String(playheadSeen.backToMost, 4) + " s at the most; the loop " +
                juce::String(c.t0, 4) + " to " + juce::String(c.t0 + 1.0, 4));
    stop();
    if (toolbar.onToggleLoop)
      toolbar.onToggleLoop(false);
    verdict("stopped, at once", pianoRoll.getCursorTime() == pianoRoll.getPlayheadTime() && !engine->isPlaying(),
            "the cursor on " + juce::String(pianoRoll.getCursorTime(), 4) + " s, the playhead " +
                juce::String(pianoRoll.getPlayheadTime(), 4));
    next();
    return;

  case 6: // stopped
    if (waited < 0.5)
      return;
    verdict("stopped, after", pianoRoll.getCursorTime() == pianoRoll.getPlayheadTime() &&
                                  stayedOn(playheadSeen, pianoRoll.getPlayheadTime()),
            seen(playheadSeen) + ", the playhead " + juce::String(pianoRoll.getPlayheadTime(), 4));
    // A stretch auditioned, as the headphones do.
    c.cursorBefore = pianoRoll.getCursorTime();
    previewNoteRegion(secondsToFrames(static_cast<float>(c.t0 + 2.0)),
                      secondsToFrames(static_cast<float>(c.t0 + 2.6)));
    next();
    return;

  case 7: // the audition
  {
    if (previewRegionActive && waited < 3.0)
      return;
    if (waited < 1.2)
      return; // a little after it ended
    const double from = framesToSeconds(secondsToFrames(static_cast<float>(c.t0 + 2.0)));
    const double to = framesToSeconds(secondsToFrames(static_cast<float>(c.t0 + 2.6)));
    verdict("an audition", !previewRegionActive && previewSeen.any && previewSeen.back == 0 &&
                               previewSeen.moves >= 30 && previewSeen.least >= from - 1.0e-4 &&
                               previewSeen.most <= to + 1.0e-4 && previewSeen.most >= to - 0.05 &&
                               pianoRoll.getCursorTime() == c.cursorBefore &&
                               stayedOn(playheadSeen, c.cursorBefore),
            "its progress: " + seen(previewSeen) + ", the stretch " + juce::String(from, 4) + " to " +
                juce::String(to, 4) + "; the song's cursor: " + seen(playheadSeen) + ", on " +
                juce::String(pianoRoll.getCursorTime(), 4) + " s after, " + juce::String(c.cursorBefore, 4) +
                " before");
    // To the end of the song.
    setPlayhead(c.duration - 1.0, false);
    play();
    next();
    return;
  }

  case 8: // played to the end
    if (waited < 2.5)
      return;
    verdict("played to the end", !isPlaying && !engine->isPlaying() &&
                                     playheadSeen.most <= c.duration + 1.0e-4 &&
                                     playheadSeen.most >= c.duration - 0.05 && playheadSeen.back <= 1 &&
                                     playheadSeen.least >= c.duration - 1.0 - 1.0e-4 &&
                                     pianoRoll.getCursorTime() == pianoRoll.getPlayheadTime(),
            seen(playheadSeen) + ", the song ends at " + juce::String(c.duration, 4) + " s; the cursor on " +
                juce::String(pianoRoll.getCursorTime(), 4) + " s after, the playhead " +
                juce::String(pianoRoll.getPlayheadTime(), 4));
    // New audio swapped in while it plays.
    c.swapped = false;
    setPlayhead(c.t0, false);
    play();
    next();
    return;

  case 9:
    if (!c.swapped && waited >= 0.7)
    {
      c.swapped = true;
      // The loading holds the main thread (a whole song: 0.17 s), and no
      // frame is drawn meanwhile: the cursor's one step over that time is
      // playback having gone on, and is allowed for.
      const double began = juce::Time::getMillisecondCounterHiRes();
      engine->loadWaveform(project->getAudioData().waveform, project->getAudioData().sampleRate, true);
      c.swapSeconds = (juce::Time::getMillisecondCounterHiRes() - began) / 1000.0;
    }
    if (waited < 1.8)
      return;
    verdict("new audio while playing", playheadSeen.back == 0 && playheadSeen.moves >= 120 &&
                                           playheadSeen.biggestStep < 0.04 + c.swapSeconds &&
                                           c.mostOff < 0.05 && playheadSeen.most <= c.t0 + 1.8 + slack,
            seen(playheadSeen) + " in 1.8 s, at most " + juce::String(c.mostOff * 1000.0, 1) +
                " ms from the engine's position; the loading held the main thread " +
                juce::String(c.swapSeconds * 1000.0, 1) + " ms");
    stop();
    // As it was found.
    project->setLoopRange(c.loopBefore.startSeconds, c.loopBefore.endSeconds);
    if (toolbar.onToggleLoop)
      toolbar.onToggleLoop(c.loopBefore.enabled);
    setPlayhead(c.playheadBefore, false);
    project->setModified(c.modifiedBefore); // the loop it set and put back is no change to save
    playheadWatched = false;
    LOG("playhead check: done, " + juce::String(c.failures) + " failed");
    c.step = -1;
    return;

  default:
    return;
  }
}
