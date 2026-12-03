#include "FrameMonitor.h"

#include "../../Utils/Localization.h"
#include "../../Utils/PlatformPaths.h"

FrameMonitor::FrameMonitor(juce::Component &watchedComponent)
    : watched(watchedComponent),
      vblank(&watchedComponent,
             [this](double shownSeconds)
             { recorder.refresh(shownSeconds * 1000.0, nowMs()); })
{
  // Opaque, so that updating the numbers never repaints the piano roll
  // under it: those would be frames the monitor itself caused.
  setOpaque(true);
  setInterceptsMouseClicks(false, false);

  // PITCHNET_FRAMES_DIR (tests): somewhere else than the App's logs.
  const auto named = juce::SystemStats::getEnvironmentVariable("PITCHNET_FRAMES_DIR", {});
  auto folder = named.isNotEmpty() ? juce::File(named) : PlatformPaths::getLogsDirectory();
  folder.createDirectory();
  // A file of its own, also when shown again within the same second.
  logFile = folder.getChildFile(
      "frames_" + juce::Time::getCurrentTime().formatted("%Y-%m-%d_%H-%M-%S") + ".jsonl")
                .getNonexistentSibling(false);
  log = std::make_unique<juce::FileOutputStream>(logFile);
  if (!log->openedOk())
    log.reset();

  startedMs = secondStartMs = nowMs();
  numbers = "...";
  startTimer(1000);
}

FrameMonitor::~FrameMonitor() = default;

void FrameMonitor::paintBegan(const juce::Rectangle<int> &area,
                              const juce::Rectangle<int> &view)
{
  if (paintDepth++ > 0)
    return;
  paintStartMs = partStartMs = nowMs();
  paintParts = {};
  paintLayer = {};
  const auto drawn = area.getIntersection(view);
  paintIsWholeView = static_cast<double>(drawn.getWidth()) * drawn.getHeight() >=
                     0.9 * static_cast<double>(view.getWidth()) * view.getHeight();
}

void FrameMonitor::paintEnded()
{
  if (paintDepth == 0 || --paintDepth > 0)
    return;
  recorder.paint(paintStartMs, nowMs(), paintIsWholeView, paintParts, paintLayer);
}

void FrameMonitor::partDone(framestats::Part part)
{
  // Only the watched component's own paint (not one inside it).
  if (paintDepth != 1)
    return;
  const double now = nowMs();
  paintParts[static_cast<size_t>(part)] += now - partStartMs;
  partStartMs = now;
}

void FrameMonitor::layerWork(const framestats::LayerWork &work)
{
  if (paintDepth == 1)
    paintLayer += work;
}

juce::File FrameMonitor::getInputLogFile() const
{
  return logFile.getSiblingFile(logFile.getFileName().replace("frames_", "input_"));
}

void FrameMonitor::inputHandled(const framestats::Input &input, const juce::var &details)
{
  recorder.input(input);
  if (inputLog == nullptr)
  {
    inputLog = std::make_unique<juce::FileOutputStream>(getInputLogFile());
    if (!inputLog->openedOk())
    {
      inputLog.reset();
      return;
    }
  }
  if (auto *object = details.getDynamicObject())
    object->setProperty("t", std::round(input.beganMs - startedMs) / 1000.0);
  // Flushed each second (timerCallback) and when the monitor goes.
  inputLog->writeText(juce::JSON::toString(details, true) + "\n", false, false, nullptr);
}

void FrameMonitor::editHandled(double beganMs, double endedMs)
{
  recorder.edit({beganMs, endedMs});
}

void FrameMonitor::beginStretch(const juce::String &name)
{
  stretchName = name;
  stretchStartMs = nowMs();
}

framestats::Summary FrameMonitor::endStretch()
{
  const auto summary = recorder.summarise(stretchStartMs, nowMs());
  auto line = describe(summary, stretchName);
  if (auto *object = line.getDynamicObject())
    object->setProperty("summary", true);
  writeLine(line);
  stretchName = {};
  return summary;
}

void FrameMonitor::setNote(const juce::String &text)
{
  note = text;
  repaint();
}

juce::var FrameMonitor::describe(const framestats::Summary &s,
                                 const juce::String &stretch) const
{
  const auto round2 = [](double value) { return std::round(value * 100.0) / 100.0; };
  auto *object = new juce::DynamicObject();
  object->setProperty("t", round2((nowMs() - startedMs) / 1000.0));
  if (stretch.isNotEmpty())
    object->setProperty("stretch", stretch);
  object->setProperty("seconds", round2(s.seconds));
  object->setProperty("fps", round2(s.framesPerSecond()));
  object->setProperty("frames", s.frames);
  object->setProperty("wholeView", s.wholeViewFrames);
  object->setProperty("refreshes", s.refreshes);
  object->setProperty("dropped", s.dropped);
  object->setProperty("droppedPerSecond", round2(s.droppedPerSecond()));
  object->setProperty("refreshMs", round2(s.refreshMs));
  object->setProperty("longestStallMs", round2(s.longestStallMs));
  object->setProperty("paintMedianMs", round2(s.paintMedianMs));
  object->setProperty("paintMaxMs", round2(s.paintMaxMs));
  if (visibleSeconds)
    object->setProperty("visibleSeconds", round2(visibleSeconds()));

  // What the paints took, part by part (FrameStats.h), and the layer's work.
  auto *parts = new juce::DynamicObject();
  for (int i = 0; i < framestats::partCount; ++i)
    parts->setProperty(framestats::partName(i), round2(s.partMs[static_cast<size_t>(i)]));
  object->setProperty("partMs", juce::var(parts));
  object->setProperty("layerParts", s.layer.parts);
  object->setProperty("layerPixels", juce::roundToInt(s.layer.pixels));
  object->setProperty("layerMoved", s.layer.moved);
  object->setProperty("layerRemade", s.layer.remade);
  object->setProperty("bodiesKept", s.layer.bodiesKept);
  object->setProperty("bodiesNew", s.layer.bodiesNew);
  object->setProperty("bodyPixelsNew", juce::roundToInt(s.layer.bodyPixelsNew));
  object->setProperty("noteTilesKept", s.layer.noteTilesKept);
  object->setProperty("noteTilesNew", s.layer.noteTilesNew);
  object->setProperty("noteSnapshots", s.layer.noteSnapshots);
  object->setProperty("notePixelsNew", juce::roundToInt(s.layer.notePixelsNew));

  // The wheel and pinch events.
  object->setProperty("inputs", s.inputs);
  object->setProperty("inertial", s.inertialInputs);
  object->setProperty("pinches", s.pinches);
  object->setProperty("zooms", s.zooms);
  object->setProperty("scrolledPoints", round2(s.scrolledPoints));
  object->setProperty("longestScrollPoints", round2(s.longestScrollPoints));
  object->setProperty("inputMs", round2(s.inputMs));
  object->setProperty("inputMaxMs", round2(s.inputMaxMs));
  // The presses, drags and releases of the mouse.
  object->setProperty("edits", s.edits);
  object->setProperty("editMs", round2(s.editMs));
  object->setProperty("editMaxMs", round2(s.editMaxMs));
  return juce::var(object);
}

juce::var FrameMonitor::describe(const framestats::Stall &stall) const
{
  const auto round2 = [](double value) { return std::round(value * 100.0) / 100.0; };
  auto *object = new juce::DynamicObject();
  object->setProperty("t", round2((stall.toMs - startedMs) / 1000.0));
  object->setProperty("gapMs", round2(stall.gapMs()));
  object->setProperty("missed", stall.missed);
  object->setProperty("paints", stall.paints);
  object->setProperty("paintMs", round2(stall.paintMs));
  // Only the parts that took time, the longest first.
  std::vector<int> order;
  for (int i = 0; i < framestats::partCount; ++i)
    if (stall.partMs[static_cast<size_t>(i)] >= 0.05)
      order.push_back(i);
  std::sort(order.begin(), order.end(), [&](int a, int b)
            { return stall.partMs[static_cast<size_t>(a)] > stall.partMs[static_cast<size_t>(b)]; });
  auto *parts = new juce::DynamicObject();
  for (const int i : order)
    parts->setProperty(framestats::partName(i), round2(stall.partMs[static_cast<size_t>(i)]));
  object->setProperty("partMs", juce::var(parts));
  if (stall.layer.parts > 0 || stall.layer.moved > 0 || stall.layer.remade > 0)
  {
    object->setProperty("layerParts", stall.layer.parts);
    object->setProperty("layerPixels", juce::roundToInt(stall.layer.pixels));
    object->setProperty("layerMoved", stall.layer.moved);
    object->setProperty("layerRemade", stall.layer.remade);
  }
  if (stall.layer.bodiesKept > 0 || stall.layer.bodiesNew > 0)
  {
    object->setProperty("bodiesKept", stall.layer.bodiesKept);
    object->setProperty("bodiesNew", stall.layer.bodiesNew);
    object->setProperty("bodyPixelsNew", juce::roundToInt(stall.layer.bodyPixelsNew));
  }
  if (stall.layer.noteTilesKept > 0 || stall.layer.noteTilesNew > 0 || stall.layer.noteSnapshots > 0)
  {
    object->setProperty("noteTilesKept", stall.layer.noteTilesKept);
    object->setProperty("noteTilesNew", stall.layer.noteTilesNew);
    object->setProperty("noteSnapshots", stall.layer.noteSnapshots);
    object->setProperty("notePixelsNew", juce::roundToInt(stall.layer.notePixelsNew));
  }
  object->setProperty("inputs", stall.inputs);
  object->setProperty("inputMs", round2(stall.inputMs));
  object->setProperty("scrolledPoints", round2(stall.scrolledPoints));
  object->setProperty("otherMs", round2(stall.otherMs()));
  object->setProperty("leadMs", round2(stall.leadMs));
  object->setProperty("edits", stall.edits);
  object->setProperty("editMs", round2(stall.editMs));
  return juce::var(object);
}

void FrameMonitor::writeLine(const juce::var &line)
{
  if (log == nullptr)
    return;
  log->writeText(juce::JSON::toString(line, true) + "\n", false, false, nullptr);
  log->flush();
}

void FrameMonitor::timerCallback()
{
  const double now = nowMs();
  const auto second = recorder.summarise(secondStartMs, now);
  auto line = describe(second, stretchName);
  juce::Array<juce::var> stalls;
  for (const auto &stall : recorder.stalls(secondStartMs, now))
    stalls.add(describe(stall));
  if (auto *object = line.getDynamicObject())
    object->setProperty("stalls", stalls);
  secondStartMs = now;
  writeLine(line);
  if (inputLog != nullptr)
    inputLog->flush();

  numbers = TR("frames.monitor_line")
                .replace("{fps}", juce::String(juce::roundToInt(second.framesPerSecond())))
                .replace("{dropped}", juce::String(second.dropped))
                .replace("{stall}", juce::String(juce::roundToInt(second.longestStallMs)))
                .replace("{paint}", juce::String(second.paintMedianMs, 1))
                .replace("{paintMax}", juce::String(second.paintMaxMs, 1));
  repaint();
}

void FrameMonitor::paint(juce::Graphics &g)
{
  g.fillAll(juce::Colour(0xFF101010u));
  g.setColour(juce::Colour(0xFF3C3C3Cu));
  g.drawRect(getLocalBounds(), 1);
  auto area = getLocalBounds().reduced(6, 2);
  g.setFont(juce::FontOptions(11.5f));
  g.setColour(juce::Colours::white.withAlpha(0.9f));
  g.drawText(numbers, area.removeFromTop(area.getHeight() / 2),
             juce::Justification::centredLeft, true);
  g.setColour(juce::Colours::white.withAlpha(0.6f));
  g.drawText(note.isNotEmpty() ? note : logFile.getFileName(), area,
             juce::Justification::centredLeft, true);
}
