#include "FrameRateScript.h"

#include "../PianoRoll/FrameMonitor.h"
#include "../PianoRollComponent.h"
#include "../../Utils/Localization.h"

#include <algorithm>
#include <cmath>

FrameRateScript::FrameRateScript(PianoRollComponent &pianoRoll, Hooks scriptHooks)
    : roll(pianoRoll), hooks(std::move(scriptHooks))
{
  addStandardSteps();
}

void FrameRateScript::addStandardSteps()
{
  for (const bool wholeSong : {true, false})
  {
    const juce::String zoom = wholeSong ? "full" : "close";
    steps.push_back({zoom + "-settle", wholeSong, Move::Settle, 1500.0});
    steps.push_back({zoom + "-hover", wholeSong, Move::Hover, 5000.0});
    steps.push_back({zoom + "-scroll", wholeSong, Move::Scroll, 5000.0});
    steps.push_back({zoom + "-play", wholeSong, Move::Play, 5000.0});
  }
  steps.push_back({"zoom-settle", true, Move::Settle, 1500.0});
  steps.push_back({"zoom", true, Move::Zoom, 5000.0});
  // PITCHNET_FPS_EDIT=<seconds in view> (tests): then, that close, the
  // widest note in view edited by hand as the pointer would - its right
  // edge dragged in and back out, the note dragged up and down - a second
  // each way; let go where it was, so nothing is changed.
  const double edit = juce::SystemStats::getEnvironmentVariable("PITCHNET_FPS_EDIT", "0").getDoubleValue();
  // PITCHNET_FPS_EDIT_ONLY (tests): those two stretches alone.
  if (edit > 0.0 && juce::SystemStats::getEnvironmentVariable("PITCHNET_FPS_EDIT_ONLY", {}).isNotEmpty())
    steps.clear();
  if (edit > 0.0)
    for (const auto move : {Move::Resize, Move::Pitch})
    {
      const juce::String name = move == Move::Resize ? "edit-resize" : "edit-pitch";
      Step settle{name + "-settle", false, Move::Settle, 1500.0};
      settle.viewSeconds = edit;
      Step drag{name, false, move, 5000.0};
      drag.viewSeconds = edit;
      steps.push_back(settle);
      steps.push_back(drag);
    }
}

std::vector<FrameRateScript::ReplayEvent> FrameRateScript::readReplay(const juce::File &inputLog)
{
  std::vector<ReplayEvent> events;
  juce::StringArray lines;
  lines.addLines(inputLog.loadFileAsString());
  for (const auto &text : lines)
  {
    const auto line = juce::JSON::parse(text);
    if (!line.isObject())
      continue;
    ReplayEvent event;
    event.seconds = static_cast<double>(line["t"]);
    event.pinch = line["kind"].toString() == "pinch";
    if (event.pinch)
      event.scale = static_cast<float>(static_cast<double>(line["scale"]));
    event.deltaX = static_cast<float>(static_cast<double>(line["dx"]));
    event.deltaY = static_cast<float>(static_cast<double>(line["dy"]));
    event.smooth = static_cast<bool>(line["smooth"]);
    event.inertial = static_cast<bool>(line["inertial"]);
    event.reversed = static_cast<bool>(line["reversed"]);
    event.position = {static_cast<float>(static_cast<double>(line["x"])),
                      static_cast<float>(static_cast<double>(line["y"]))};
    int flags = 0;
    for (const auto &held : juce::StringArray::fromTokens(line["mods"].toString(), "+", {}))
      flags |= held == "shift"  ? juce::ModifierKeys::shiftModifier
               : held == "alt"  ? juce::ModifierKeys::altModifier
               : held == "cmd"  ? juce::ModifierKeys::commandModifier
               : held == "ctrl" ? juce::ModifierKeys::ctrlModifier
                                : 0;
    event.mods = juce::ModifierKeys(flags);
    event.pixelsPerSecond = static_cast<float>(static_cast<double>(line["pps"]));
    event.pixelsPerSemitone = static_cast<float>(static_cast<double>(line["ppsY"]));
    if (line.hasProperty("pps0"))
      event.pixelsPerSecondBefore = static_cast<float>(static_cast<double>(line["pps0"]));
    if (line.hasProperty("ppsY0"))
      event.pixelsPerSemitoneBefore = static_cast<float>(static_cast<double>(line["ppsY0"]));
    if (line.hasProperty("scrollX0"))
      event.scrollXBefore = static_cast<double>(line["scrollX0"]);
    if (line.hasProperty("scrollY0"))
      event.scrollYBefore = static_cast<double>(line["scrollY0"]);
    if (line.hasProperty("viewW"))
      event.viewWidth = static_cast<int>(line["viewW"]);
    if (line.hasProperty("viewH"))
      event.viewHeight = static_cast<int>(line["viewH"]);
    events.push_back(event);
  }
  std::stable_sort(events.begin(), events.end(),
                   [](const ReplayEvent &a, const ReplayEvent &b) { return a.seconds < b.seconds; });
  return events;
}

void FrameRateScript::setReplay(std::vector<ReplayEvent> events, bool alone)
{
  if (running)
    return;
  replayEvents = std::move(events);
  steps.clear();
  if (!alone || replayEvents.empty())
    addStandardSteps();
  // A part for every pause of a second or more; named by what its events
  // did: "replay-2-zoom" if any of them zoomed, else "replay-1-scroll".
  int part = 0;
  for (size_t first = 0; first < replayEvents.size();)
  {
    size_t last = first + 1;
    while (last < replayEvents.size() &&
           replayEvents[last].seconds - replayEvents[last - 1].seconds < 1.0)
      ++last;
    bool zooms = false;
    for (size_t i = first; i < last; ++i)
      zooms = zooms || replayEvents[i].pinch ||
              replayEvents[i].pixelsPerSecond != replayEvents[first].pixelsPerSecond ||
              replayEvents[i].pixelsPerSemitone != replayEvents[first].pixelsPerSemitone;
    ++part;
    const juce::String name = "replay-" + juce::String(part);
    Step settle{name + "-settle", part == 1, Move::Settle, 1500.0};
    settle.replayPart = part;
    settle.firstEvent = first;
    settle.lastEvent = last;
    Step again{name + (zooms ? "-zoom" : "-scroll"), false, Move::Replay,
               1000.0 * (replayEvents[last - 1].seconds - replayEvents[first].seconds) + 250.0};
    again.replayPart = part;
    again.firstEvent = first;
    again.lastEvent = last;
    steps.push_back(settle);
    steps.push_back(again);
    first = last;
  }
}

void FrameRateScript::setViewSizeForReplayPart(const ReplayEvent &first)
{
  // The same wheel in a smaller view is over fewer notes and fewer pixels:
  // the user's 967 x 527 points against the 647 x 442 the window opens at
  // (2026-12-03: his slow scroll missed 19 refreshes a second, the same
  // events played again in the smaller view 1). Only a window on the
  // desktop (not the plug-in's editor, not a test's component), and never
  // larger than its screen has room for: finishStep says what is still off.
  if (first.viewWidth <= 0 || first.viewHeight <= 0)
    return;
  auto *window = dynamic_cast<juce::ResizableWindow *>(roll.getTopLevelComponent());
  if (window == nullptr || !window->isOnDesktop())
    return;
  const int wider = first.viewWidth - roll.getVisibleContentWidth();
  const int taller = first.viewHeight - roll.getVisibleContentHeight();
  if (wider == 0 && taller == 0)
    return;
  if (windowBoundsBefore.isEmpty())
    windowBoundsBefore = window->getBounds();
  auto bounds = window->getBounds();
  bounds.setSize(bounds.getWidth() + wider, bounds.getHeight() + taller);
  if (const auto *display =
          juce::Desktop::getInstance().getDisplays().getDisplayForRect(window->getScreenBounds()))
    bounds = bounds.constrainedWithin(display->userArea);
  window->setBounds(bounds);
}

void FrameRateScript::setViewForReplayPart(const Step &step)
{
  const auto &first = replayEvents[step.firstEvent];
  setViewSizeForReplayPart(first);
  // The log says where the view was before the part's first event: there.
  if (first.pixelsPerSecondBefore > 0.0f && first.scrollXBefore >= 0.0)
  {
    if (first.pixelsPerSemitoneBefore > 0.0f)
      roll.setPixelsPerSemitone(first.pixelsPerSemitoneBefore);
    roll.setPixelsPerSecond(first.pixelsPerSecondBefore);
    roll.setScrollX(first.scrollXBefore);
    if (first.scrollYBefore >= 0.0)
      roll.setScrollY(first.scrollYBefore);
    else
      centreOnBusiestRows(); // the rows the notes are on
    roll.followScrollBarsNow();
    return;
  }
  bool sameZoom = true;
  for (size_t i = step.firstEvent; i < step.lastEvent; ++i)
    sameZoom = sameZoom && !replayEvents[i].pinch &&
               replayEvents[i].pixelsPerSecond == first.pixelsPerSecond &&
               replayEvents[i].pixelsPerSemitone == first.pixelsPerSemitone;
  // A part that zooms begins where the part before it ended (the log has
  // the zoom after each event, not before the first).
  if (!sameZoom && step.replayPart > 1)
    return;
  const float secondsBefore = roll.getPixelsPerSecond();
  const float semitoneBefore = roll.getPixelsPerSemitone();
  if (sameZoom && first.pixelsPerSemitone > 0.0f)
    roll.setPixelsPerSemitone(first.pixelsPerSemitone);
  if (sameZoom && first.pixelsPerSecond > 0.0f)
    roll.setPixelsPerSecond(first.pixelsPerSecond);
  // Zoomed otherwise than the part before left it (by something the log
  // does not have): where the notes are densest, as the close view.
  const bool moved = roll.getPixelsPerSecond() != secondsBefore ||
                     roll.getPixelsPerSemitone() != semitoneBefore;
  if (step.replayPart > 1 && !moved)
    return;
  if (step.replayPart > 1)
    roll.setScrollX(closeViewStart() * roll.getPixelsPerSecond());
  centreOnBusiestRows();
}

void FrameRateScript::replay(const ReplayEvent &event)
{
  // The pointer where it was, inside the roll as it is now.
  const auto position = juce::Point<float>(
      juce::jlimit(0.0f, static_cast<float>(std::max(1, roll.getWidth() - 1)), event.position.x),
      juce::jlimit(0.0f, static_cast<float>(std::max(1, roll.getHeight() - 1)), event.position.y));
  const auto now = juce::Time::getCurrentTime();
  const juce::MouseEvent pointer(juce::Desktop::getInstance().getMainMouseSource(), position,
                                 event.mods, juce::MouseInputSource::defaultPressure,
                                 0.0f, 0.0f, 0.0f, 0.0f,
                                 &roll, &roll, now, position, now, 0, false);
  if (event.pinch)
  {
    roll.mouseMagnify(pointer, event.scale);
    return;
  }
  juce::MouseWheelDetails wheel{};
  wheel.deltaX = event.deltaX;
  wheel.deltaY = event.deltaY;
  wheel.isReversed = event.reversed;
  wheel.isSmooth = event.smooth;
  wheel.isInertial = event.inertial;
  roll.mouseWheelMove(pointer, wheel);
}

// Gone with the window: nothing of the App is called back any more.
FrameRateScript::~FrameRateScript() { stopTimer(); }

void FrameRateScript::start()
{
  if (running)
    return;
  roll.setFrameMonitorShown(true);
  // The result goes beside the monitor's log, even if the monitor is closed
  // before the end.
  resultFolder = roll.getFrameMonitor()->getLogFile().getParentDirectory();
  pixelsPerSecondBefore = roll.getPixelsPerSecond();
  pixelsPerSemitoneBefore = roll.getPixelsPerSemitone();
  scrollXBefore = roll.getScrollX();
  scrollYBefore = roll.getScrollY();
  playheadBefore = hooks.playhead ? hooks.playhead() : 0.0;
  results.clear();
  startedAt = juce::Time::getCurrentTime();
  running = true;
  stepIndex = 0;
  beginStep();
  startTimerHz(120);
}

double FrameRateScript::closeViewStart() const
{
  if (noteTimes.empty())
    return roll.getTimelineStart() + 0.5 * roll.getTimelineLength() - 0.5 * closeViewSeconds;
  // The 8 s with the most notes (by their middles), half a second of room on
  // the left.
  const double span = closeViewSeconds - 1.0;
  size_t best = 0, bestCount = 0;
  for (size_t first = 0, last = 0; first < noteTimes.size(); ++first)
  {
    while (last < noteTimes.size() && noteTimes[last] < noteTimes[first] + span)
      ++last;
    if (last - first > bestCount)
    {
      bestCount = last - first;
      best = first;
    }
  }
  return noteTimes[best] - 0.5;
}

void FrameRateScript::centreOnBusiestRows()
{
  struct Sung
  {
    double midi, seconds;
  };
  std::vector<Sung> shown, all;
  const double perSecond = std::max(1.0e-6, static_cast<double>(roll.getPixelsPerSecond()));
  const double from = roll.getScrollX() / perSecond;
  const double to = from + roll.getVisibleContentWidth() / perSecond;
  if (const auto *project = roll.getProject())
    for (const auto &note : project->getNotes())
    {
      if (note.isRest())
        continue;
      const double start = framesToSeconds(note.getStartFrame());
      const double length = framesToSeconds(note.getDurationFrames());
      all.push_back({note.getAdjustedMidiNote(), length});
      const double inView = std::min(to, start + length) - std::max(from, start);
      if (inView > 0.0)
        shown.push_back({note.getAdjustedMidiNote(), inView});
    }
  // No note along the view: the song's.
  auto &sung = shown.empty() ? all : shown;
  if (sung.empty())
  {
    roll.centerOnCurrentPitchRange();
    return;
  }
  std::sort(sung.begin(), sung.end(), [](const Sung &a, const Sung &b) { return a.midi < b.midi; });
  // The stretch of pitch as many semitones wide as there are rows in view
  // (the notes at its two ends are half in view: their middles are) with
  // the most seconds of notes.
  const double rows = roll.getVisibleContentHeight() / std::max(1.0e-6, static_cast<double>(roll.getPixelsPerSemitone()));
  const double wide = std::max(0.0, rows - 0.05);
  double best = -1.0, seconds = 0.0, lowest = sung.front().midi, highest = sung.front().midi;
  for (size_t first = 0, last = 0; first < sung.size(); ++first)
  {
    while (last < sung.size() && sung[last].midi <= sung[first].midi + wide)
      seconds += sung[last++].seconds;
    if (seconds > best + 1.0e-9)
    {
      best = seconds;
      lowest = sung[first].midi;
      highest = sung[last - 1].midi;
    }
    seconds -= sung[first].seconds;
  }
  // A note's body is from its pitch's line down a row: the highest's top
  // and the lowest's bottom, their middle at the middle of the rows in view.
  const double semitone = roll.getPixelsPerSemitone();
  const double top = (MAX_MIDI_NOTE - highest) * semitone;
  const double bottom = (MAX_MIDI_NOTE - lowest + 1.0) * semitone;
  roll.setScrollY(std::max(0.0, 0.5 * (top + bottom) - 0.5 * roll.getVisibleContentHeight()));
}

juce::MouseEvent FrameRateScript::pointerAt(juce::Point<float> position, bool buttonDown) const
{
  const auto now = juce::Time::getCurrentTime();
  return {juce::Desktop::getInstance().getMainMouseSource(), position,
          buttonDown ? juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier) : juce::ModifierKeys(),
          juce::MouseInputSource::defaultPressure,
          0.0f, 0.0f, 0.0f, 0.0f,
          &roll, &roll, now, position, now, 0, false};
}

void FrameRateScript::beginStep()
{
  const auto &step = steps[stepIndex];
  stepStartMs = FrameMonitor::nowMs();
  if (step.move == Move::Settle && step.replayPart > 1)
  {
    setViewForReplayPart(step);
  }
  else if (step.move == Move::Settle)
  {
    if (step.wholeSong)
    {
      roll.zoomToFullLength();
      // Where the notes are, read off the whole song in view: close in, the
      // view goes where they are densest (a song's middle can be a break).
      noteTimes.clear();
      for (const auto &centre : roll.noteCentresInView())
        noteTimes.push_back((centre.x - PianoRollComponent::pianoKeysWidth +
                             roll.getScrollX()) / roll.getPixelsPerSecond());
    }
    else
    {
      // (PITCHNET_FPS_EDIT_ONLY: no whole song before this to read them off)
      if (noteTimes.empty())
        if (const auto *project = roll.getProject())
          for (const auto &note : project->getNotes())
            if (!note.isRest())
              noteTimes.push_back(framesToSeconds(note.getStartFrame()) +
                                  0.5 * framesToSeconds(note.getDurationFrames()));
      const int width = roll.getVisibleContentWidth();
      roll.setPixelsPerSecond(static_cast<float>(
          width / (step.viewSeconds > 0.0 ? step.viewSeconds : closeViewSeconds)));
      roll.setScrollX(closeViewStart() * roll.getPixelsPerSecond());
    }
    centreOnBusiestRows();
    if (step.replayPart > 0)
      setViewForReplayPart(step);
  }
  else if (auto *monitor = roll.getFrameMonitor())
  {
    monitor->beginStretch(step.name);
  }

  if (step.move == Move::Hover)
  {
    hoverPath = roll.noteCentresInView();
    hoverIndex = 0;
    // PITCHNET_FPS_HOVER_NOTES=<n>: over the first n of them only (how soon
    // the pointer is back on a note: 2026-12-03, BodyLayer.h).
    const int only = juce::SystemStats::getEnvironmentVariable("PITCHNET_FPS_HOVER_NOTES", "0").getIntValue();
    if (only > 0 && static_cast<size_t>(only) < hoverPath.size())
      hoverPath.resize(static_cast<size_t>(only));
  }
  if (step.move == Move::Resize || step.move == Move::Pitch)
  {
    dragging = false;
    const auto box = roll.widestNoteBoxInView();
    if (box.getWidth() >= 8.0f)
    {
      slowStepMs = step.move == Move::Resize
                       ? juce::SystemStats::getEnvironmentVariable("PITCHNET_FPS_EDIT_SLOW", "0").getDoubleValue()
                       : 0.0;
      slowStep = -1;
      if (slowStepMs > 0.0)
      {
        // (2026-12-03, the user's own drag: the note selected, its handles
        // shown.)
        roll.mouseMove(pointerAt(box.getCentre()));
        roll.mouseDown(pointerAt(box.getCentre(), true));
        roll.mouseUp(pointerAt(box.getCentre()));
      }
      if (step.move == Move::Resize)
      {
        // Just inside its right edge; in by half its width, 60 points at most.
        dragFrom = {box.getRight() - 1.0f, box.getCentreY()};
        dragHome = box.getRight();
        dragReach = std::min(60.0f, 0.5f * box.getWidth());
      }
      else
      {
        // Its middle; up and down a row and a half.
        dragFrom = box.getCentre();
        dragReach = 1.5f * box.getHeight();
      }
      roll.mouseMove(pointerAt(dragFrom));
      roll.mouseDown(pointerAt(dragFrom, true));
      dragging = true;
    }
  }
  if (step.move == Move::Scroll)
  {
    scrollDown = true;
    scrollSecond = 0;
    lastScrollY = -1.0;
    scrollHomeY = roll.getScrollY(); // settled with the notes' rows centred
  }
  if (step.move == Move::Zoom)
  {
    // As many ticks in as out, each zooming by the same factor: in from the
    // whole song to about 8 s in view in the first half (a tick zooms by
    // 1 + 0.3 deltaY, PianoRollComponent::mouseWheelMove).
    const double ticks = 0.5 * step.ms * durationScale * 120.0 / 1000.0;
    const double inView = roll.getVisibleContentWidth() / roll.getPixelsPerSecond();
    const double factor = std::pow(std::max(1.0, inView / closeViewSeconds), 1.0 / std::max(1.0, ticks));
    zoomStepDelta = (factor - 1.0) / 0.3;
    // The pointer above the middle of the 8 s with the most notes: what is
    // under it stays under it, so that is where the zoom ends.
    const double densest = closeViewStart() + 0.5 * closeViewSeconds;
    zoomPointerX = juce::jlimit(
        static_cast<float>(PianoRollComponent::pianoKeysWidth + 1),
        static_cast<float>(PianoRollComponent::pianoKeysWidth + std::max(2, roll.getVisibleContentWidth()) - 1),
        static_cast<float>(PianoRollComponent::pianoKeysWidth + densest * roll.getPixelsPerSecond() -
                           roll.getScrollX()));
  }
  if (step.move == Move::Play)
  {
    if (hooks.silence)
      hooks.silence(true);
    if (hooks.setPlayhead && roll.getPixelsPerSecond() > 0.0f)
      hooks.setPlayhead(roll.getScrollX() / roll.getPixelsPerSecond());
    if (hooks.setPlaying)
      hooks.setPlaying(true);
    playing = true;
  }
  // A replayed event goes out within a millisecond of its time (events 6
  // to 11 ms apart, on a 120 Hz tick, would go out in twos).
  if (step.move == Move::Replay)
  {
    replayIndex = step.firstEvent;
    startTimer(1);
  }
  else if (running)
  {
    startTimerHz(120);
  }
  showProgress();
}

void FrameRateScript::showProgress()
{
  auto *monitor = roll.getFrameMonitor();
  if (monitor == nullptr)
    return;
  const auto &step = steps[stepIndex];
  const char *moveKey = step.move == Move::Hover    ? "frames.move_hover"
                        : step.move == Move::Scroll ? "frames.move_scroll"
                        : step.move == Move::Play   ? "frames.move_play"
                        : step.move == Move::Zoom   ? "frames.move_zoom"
                        : step.move == Move::Replay ? "frames.move_replay"
                                                    : "frames.move_settle";
  const bool wholeSongInView =
      step.replayPart > 0
          ? roll.getVisibleContentWidth() >= 0.9 * roll.getTimelineLength() * roll.getPixelsPerSecond()
          : step.wholeSong;
  monitor->setNote(TR("frames.test_running")
                       .replace("{zoom}", TR(wholeSongInView ? "frames.zoom_full" : "frames.zoom_close"))
                       .replace("{move}", TR(moveKey))
                       .replace("{n}", juce::String(static_cast<int>(stepIndex) + 1))
                       .replace("{total}", juce::String(static_cast<int>(steps.size()))));
}

void FrameRateScript::timerCallback()
{
  if (roll.getFrameMonitor() == nullptr)
  {
    // The monitor was closed: the test stops where it is.
    finish(false);
    return;
  }
  const auto &step = steps[stepIndex];
  const double elapsed = FrameMonitor::nowMs() - stepStartMs;
  if (elapsed >= step.ms * durationScale)
  {
    finishStep();
    return;
  }

  if (step.move == Move::Hover && !hoverPath.empty())
  {
    roll.mouseMove(pointerAt(hoverPath[hoverIndex % hoverPath.size()]));
    ++hoverIndex;
  }
  else if ((step.move == Move::Resize || step.move == Move::Pitch) && dragging)
  {
    const double turn = 2.0 * juce::MathConstants<double>::pi * elapsed / (2000.0 * durationScale);
    if (step.move == Move::Resize && slowStepMs > 0.0)
    {
      const int at = static_cast<int>(elapsed / (slowStepMs * durationScale));
      if (at != slowStep)
      {
        slowStep = at;
        const float frame = static_cast<float>(HOP_SIZE) / SAMPLE_RATE * roll.getPixelsPerSecond();
        const int reach = std::max(1, static_cast<int>(dragReach / std::max(0.01f, frame)));
        int in = at % (2 * reach);
        if (in > reach)
          in = 2 * reach - in;
        roll.mouseDrag(pointerAt({dragFrom.x - static_cast<float>(in) * frame, dragFrom.y}, true));
      }
    }
    else if (step.move == Move::Resize)
      roll.mouseDrag(pointerAt({dragFrom.x - dragReach * static_cast<float>(0.5 - 0.5 * std::cos(turn)), dragFrom.y}, true));
    else
      roll.mouseDrag(pointerAt({dragFrom.x, dragFrom.y + dragReach * static_cast<float>(std::sin(turn))}, true));
  }
  else if (step.move == Move::Scroll)
  {
    // One way for a second, back for a second, 4 points a tick, as a
    // trackpad; the other way at once at the top or the bottom.
    const int second = static_cast<int>(elapsed / (1000.0 * durationScale));
    if (second != scrollSecond || roll.getScrollY() == lastScrollY)
      scrollDown = !scrollDown;
    // Not off the rows the notes are on: back from a quarter of the view's
    // height either side of them.
    const double reach = 0.25 * std::max(1, roll.getHeight() - PianoRollComponent::headerHeight);
    const double away = roll.getScrollTarget().y - scrollHomeY;
    if (away >= reach)
      scrollDown = false;
    else if (away <= -reach)
      scrollDown = true;
    scrollSecond = second;
    lastScrollY = roll.getScrollY();
    juce::MouseWheelDetails wheel{};
    wheel.deltaX = 0.0f;
    wheel.deltaY = scrollDown ? -0.02f : 0.02f;
    wheel.isReversed = false;
    wheel.isSmooth = true;
    wheel.isInertial = false;
    const auto middle = juce::Point<float>(
        0.5f * (PianoRollComponent::pianoKeysWidth + roll.getWidth()),
        0.5f * (PianoRollComponent::headerHeight + roll.getHeight()));
    roll.mouseWheelMove(pointerAt(middle), wheel);
  }
  else if (step.move == Move::Replay)
  {
    // Every event whose time has come: those the log has at one time go out
    // together, no message between them, as they came.
    const double seconds = replayEvents[step.firstEvent].seconds + elapsed / (1000.0 * durationScale);
    const size_t from = replayIndex;
    while (replayIndex < step.lastEvent && replayEvents[replayIndex].seconds <= seconds)
      replay(replayEvents[replayIndex++]);
    replayedAtOnce = std::max(replayedAtOnce, static_cast<int>(replayIndex - from));
  }
  else if (step.move == Move::Zoom)
  {
    // In for the first half, out for the second: the wheel over the ruler.
    const bool zoomIn = elapsed < 0.5 * step.ms * durationScale;
    juce::MouseWheelDetails wheel{};
    wheel.deltaX = 0.0f;
    // Out by the factor in was: 1 / (1 + 0.3 d) = 1 - 0.3 d'.
    const double in = zoomStepDelta;
    const double out = (1.0 - 1.0 / (1.0 + 0.3 * in)) / 0.3;
    wheel.deltaY = static_cast<float>(zoomIn ? in : -out);
    wheel.isReversed = false;
    wheel.isSmooth = true;
    wheel.isInertial = false;
    const auto overRuler = juce::Point<float>(zoomPointerX, 0.5f * PianoRollComponent::headerHeight);
    roll.mouseWheelMove(pointerAt(overRuler), wheel);
  }
}

void FrameRateScript::finishStep()
{
  const auto step = steps[stepIndex];
  if (step.move == Move::Hover)
    roll.mouseExit(pointerAt({0.0f, 0.0f}));
  if ((step.move == Move::Resize || step.move == Move::Pitch) && dragging)
  {
    // Back where it was, and let go: no edit.
    const juce::Point<float> home(step.move == Move::Resize ? dragHome : dragFrom.x, dragFrom.y);
    roll.mouseDrag(pointerAt(home, true));
    roll.mouseUp(pointerAt(home));
    dragging = false;
  }
  if (step.move == Move::Play && playing)
  {
    if (hooks.setPlaying)
      hooks.setPlaying(false);
    playing = false;
    if (hooks.silence)
      hooks.silence(false);
  }
  if (step.move != Move::Settle)
    if (auto *monitor = roll.getFrameMonitor())
    {
      const auto summary = monitor->endStretch();
      auto line = monitor->describe(summary, step.name);
      // A part of a log made in a view of another size: the same wheel over
      // other notes, and more or fewer of them. Its numbers are not the
      // log's; the result says so (viewRecorded, viewNow: "width x height").
      if (step.move == Move::Replay && step.firstEvent < replayEvents.size())
      {
        const auto &first = replayEvents[step.firstEvent];
        const int width = roll.getVisibleContentWidth();
        const int height = roll.getVisibleContentHeight();
        if (first.viewWidth > 0 && first.viewHeight > 0 &&
            (std::abs(first.viewWidth - width) > 2 || std::abs(first.viewHeight - height) > 2))
          if (auto *object = line.getDynamicObject())
          {
            object->setProperty("viewRecorded", juce::String(first.viewWidth) + " x " + juce::String(first.viewHeight));
            object->setProperty("viewNow", juce::String(width) + " x " + juce::String(height));
          }
      }
      results.push_back({step, summary, line});
    }

  if (++stepIndex >= steps.size())
  {
    finish(true);
    return;
  }
  beginStep();
}

void FrameRateScript::finish(bool completed)
{
  stopTimer();
  if (playing)
  {
    if (hooks.setPlaying)
      hooks.setPlaying(false);
    playing = false;
  }
  if (hooks.silence)
    hooks.silence(false);
  running = false;

  // The view and the playhead as they were.
  if (pixelsPerSemitoneBefore > 0.0f)
    roll.setPixelsPerSemitone(pixelsPerSemitoneBefore);
  if (pixelsPerSecondBefore > 0.0f)
    roll.setPixelsPerSecond(pixelsPerSecondBefore);
  if (!windowBoundsBefore.isEmpty())
  {
    if (auto *window = dynamic_cast<juce::ResizableWindow *>(roll.getTopLevelComponent()))
      window->setBounds(windowBoundsBefore);
    windowBoundsBefore = {};
  }
  roll.setScrollX(scrollXBefore);
  roll.setScrollY(scrollYBefore);
  if (hooks.setPlayhead)
    hooks.setPlayhead(playheadBefore);

  auto *monitor = roll.getFrameMonitor();
  juce::Array<juce::var> stretches;
  for (const auto &result : results)
    stretches.add(result.line);
  auto *object = new juce::DynamicObject();
  object->setProperty("started", startedAt.toISO8601(true));
  object->setProperty("completed", completed);
  if (monitor != nullptr)
    object->setProperty("monitorLog", monitor->getLogFile().getFullPathName());
  object->setProperty("stretches", stretches);
  resultFolder.createDirectory();
  resultFile = resultFolder.getChildFile(
      "frames_test_" + startedAt.formatted("%Y-%m-%d_%H-%M-%S") + ".json")
                   .getNonexistentSibling(false);
  resultFile.replaceWithText(juce::JSON::toString(juce::var(object)));

  if (monitor != nullptr)
  {
    if (!completed)
    {
      monitor->setNote(TR("frames.test_stopped"));
    }
    else
    {
      const auto fps = [this](bool wholeSong, Move move)
      {
        for (const auto &result : results)
          if (result.step.wholeSong == wholeSong && result.step.move == move)
            return juce::String(juce::roundToInt(result.summary.framesPerSecond()));
        return juce::String("-");
      };
      monitor->setNote(TR("frames.test_result")
                           .replace("{fullHover}", fps(true, Move::Hover))
                           .replace("{fullScroll}", fps(true, Move::Scroll))
                           .replace("{fullPlay}", fps(true, Move::Play))
                           .replace("{closeHover}", fps(false, Move::Hover))
                           .replace("{closeScroll}", fps(false, Move::Scroll))
                           .replace("{closePlay}", fps(false, Move::Play))
                           .replace("{zoom}", fps(true, Move::Zoom)));
    }
  }
  if (hooks.finished)
    hooks.finished();
}
