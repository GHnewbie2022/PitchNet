// The render's bar (RenderProgress.h, ProgressLine.h, ToolbarComponent): the
// user, 2026-12-07, saw it stand at 70%, stop at 95% and vanish, and asked
// for "0~100% smooth". Shares by what each step took; a step that says
// nothing crossed at its expected pace; never back; drawn full before it
// goes; a render a newer one took over from leaves the bar alone.
#include "../Source/Audio/Synthesis/RenderProgress.h"
#include "../Source/UI/Components/ProgressLine.h"
#include "../Source/UI/ToolbarComponent.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
using renderprogress::Step;
using renderprogress::Timings;
using renderprogress::Wait;

void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

bool near(double a, double b, double within = 1.0e-9) { return std::abs(a - b) <= within; }

// Shares by the steps' times: with the times known, each step's end is
// where its time puts it; a step that says nothing is given a glide over
// its time, and the render's over its frames.
void sharesFollowTheTimes()
{
  std::vector<RenderFraction> heard;
  Wait wait([&heard](RenderFraction f) { heard.push_back(f); });
  const double stretch = Timings::expectedMs(Step::Stretch), layout = Timings::expectedMs(Step::Layout);
  const double finish = Timings::expectedMs(Step::Finish);
  const int frames = 400;
  const double render = Timings::expectedMs(Step::Render, frames);
  CHECK(near(render, Timings::expectedMs(Step::Render, 1) * frames, 1.0e-6)); // by frames

  wait.begin(Step::Stretch, {Step::Layout, Step::Render, Step::Finish});
  const double total = stretch + layout + Timings::expectedMs(Step::Render) + finish;
  CHECK(near(heard.back().value, 0.0));
  CHECK(near(heard.back().glideTo, stretch / total)); // its share of the bar, by its time
  CHECK(near(heard.back().glideMs, stretch));
  wait.at(0.5);
  CHECK(near(heard.back().value, 0.5 * stretch / total));
  wait.end();
  CHECK(near(heard.back().value, stretch / total));

  wait.begin(Step::Layout, {Step::Render, Step::Finish});
  const double from = stretch / total;
  CHECK(near(heard.back().glideTo,
             from + (1.0 - from) * layout / (layout + Timings::expectedMs(Step::Render) + finish)));
  CHECK(near(heard.back().glideMs, layout));
  wait.end();

  wait.begin(Step::Render, {Step::Finish}, frames);
  CHECK(near(heard.back().glideMs, render)); // the render's frames, at what a frame took
  wait.end();
  wait.begin(Step::Finish, {});
  CHECK(near(heard.back().glideTo, 1.0)); // the last step ends the bar
  wait.finish();
  CHECK(near(heard.back().value, 1.0));
  std::printf("shares: stretch to %.3f, %d reports\n", stretch / total, static_cast<int>(heard.size()));
}

// Never back: a report behind where the bar is, a step that begins over
// (a second layout when the map changed meanwhile), and the steps after
// it, all go on from there.
void neverBack()
{
  std::vector<RenderFraction> heard;
  Wait wait([&heard](RenderFraction f) { heard.push_back(f); });
  wait.begin(Step::Stretch, {Step::Layout, Step::Render, Step::Finish});
  wait.at(0.8);
  wait.at(0.3);
  wait.end();
  wait.begin(Step::Layout, {Step::Render, Step::Finish});
  wait.end();
  const double first = heard.back().value;
  wait.begin(Step::Stretch, {Step::Layout}); // laid out again
  wait.at(0.1);
  wait.end();
  wait.finish();
  double last = -1.0;
  for (const auto &f : heard)
  {
    CHECK(f.value >= last);
    CHECK(f.glideTo >= f.value);
    last = f.value;
  }
  CHECK(first < 1.0 && near(last, 1.0));
  std::printf("never back: %d reports, the second layout from %.3f\n", static_cast<int>(heard.size()), first);
}

// What a step took is kept for the next render's shares: a render twice as
// slow per frame as expected moves the expectation towards it.
void timesAreKept()
{
  const double before = Timings::expectedMs(Step::Render, 1000);
  Timings::measured(Step::Render, 2.0 * before, 1000);
  const double after = Timings::expectedMs(Step::Render, 1000);
  CHECK(after > before * 1.2 && after < before * 2.0);
  const double layout = Timings::expectedMs(Step::Layout);
  Timings::measured(Step::Layout, layout + 100.0);
  CHECK(Timings::expectedMs(Step::Layout) > layout + 10.0);
  std::printf("kept: render %.0f -> %.0f ms for 1000 frames\n", before, after);
}

// The line: told 0.2 and on to 0.6 over 200 ms, it is near 0.2 at first,
// moves on, never passes 0.6, and gets there; a lower target does not take
// it back; full, it says when it was first drawn so.
void lineGlidesAndNeverGoesBack()
{
  ProgressLine line;
  line.setBounds(0, 0, 200, 4);
  line.setVisible(true);
  line.setValue(0.0);
  line.setTarget(0.2, 0.6, 200.0);
  pump(60);
  const double early = line.getValue();
  pump(100);
  const double middle = line.getValue();
  pump(300);
  const double late = line.getValue();
  std::printf("glide: %.3f, %.3f, %.3f\n", early, middle, late);
  CHECK(early > 0.15 && early < 0.45);
  CHECK(middle > early && middle <= 0.6 + 1.0e-9);
  CHECK(late <= 0.6 + 1.0e-9 && late > 0.59);
  line.setTarget(0.3); // behind it
  pump(100);
  CHECK(line.getValue() >= late - 1.0e-9);
  line.setTarget(1.0);
  pump(300);
  CHECK(near(line.getValue(), 1.0));
  CHECK(line.fullShownAt() <= 0.0); // not drawn yet
  line.createComponentSnapshot(line.getLocalBounds());
  CHECK(line.fullShownAt() > 0.0);
}

// Along a glide the line is where the glide is, not an ease's time behind
// it: at the end of the render's last step it was at 90% (the user,
// 2026-12-07, "跑到 90% 卡一下").
void lineIsOnTheGlide()
{
  ProgressLine line;
  line.setBounds(0, 0, 200, 4);
  line.setVisible(true);
  line.setValue(0.0);
  const double start = juce::Time::getMillisecondCounterHiRes();
  line.setTarget(0.0, 1.0, 200.0);
  while (juce::Time::getMillisecondCounterHiRes() - start < 200.0)
    pump(5);
  const double atTheEnd = line.getValue();
  std::printf("glide 0 -> 1.0 over 200 ms: the line at %.3f when it ends\n", atTheEnd);
  // Drawn every 16 ms, read up to 21 ms after the last time it moved (0.1 on
  // this glide): on it, 0.89 or more; 40 ms behind it, 0.72 or less.
  CHECK(atTheEnd > 0.85);
  CHECK(atTheEnd <= 1.0);
}

// Told to go on from 0.5 to the end, the line is there, not nearly there:
// an ease slows down as it comes near, and the last 2% took 100 ms or more.
void lineGetsThere()
{
  ProgressLine line;
  line.setBounds(0, 0, 200, 4);
  line.setVisible(true);
  line.setValue(0.5);
  line.setTarget(1.0);
  pump(180);
  std::printf("0.5 to 1.0: after 180 ms at %.4f\n", line.getValue());
  CHECK(line.getValue() == 1.0);
}

// Ahead of where a step's glide is (the ease's time ahead), when the next
// step glides on more slowly from there: the line waits for it, and does not
// go back to it.
void lineAheadWaits()
{
  ProgressLine line;
  line.setBounds(0, 0, 200, 4);
  line.setVisible(true);
  line.setValue(0.0);
  const double start = juce::Time::getMillisecondCounterHiRes();
  line.setTarget(0.0, 1.0, 400.0); // its lead: 0.1 of the bar
  while (juce::Time::getMillisecondCounterHiRes() - start < 200.0)
    pump(5);
  const double ahead = line.getValue();
  line.setTarget(0.0, 1.0, 100000.0); // on from where the step was, slowly
  double lowest = 2.0;
  for (int k = 0; k < 20; ++k)
  {
    pump(5);
    lowest = std::min(lowest, line.getValue());
  }
  std::printf("ahead at %.3f, then at least %.3f\n", ahead, lowest);
  CHECK(lowest >= ahead - 1.0e-9);
}

// Told every 2 ms, as the stretch tells its rounds, the line keeps up with
// what it is told: a timer started again at each word never ticked, and the
// line stood still till the words stopped, then jumped (the user,
// 2026-12-07, "70% 卡一下").
void lineKeepsUpWhileTold()
{
  ProgressLine line;
  line.setBounds(0, 0, 200, 4);
  line.setVisible(true);
  line.setValue(0.0);
  const double start = juce::Time::getMillisecondCounterHiRes();
  double told = 0.0;
  while (told < 0.6)
  {
    told = std::min(0.6, (juce::Time::getMillisecondCounterHiRes() - start) / 250.0); // 0.6 in 150 ms
    line.setTarget(told);
    pump(2);
  }
  const double shown = line.getValue();
  std::printf("told every 2 ms to 0.6: the line at %.3f\n", shown);
  CHECK(shown > 0.35); // some 40 ms behind, at most
}

// The toolbar: a render's bar goes only after it was drawn full, and then
// at once (the user, 2026-12-07: "畫滿一格就收"). A drag during a render asks for one render more with the bar
// still up: what is left of the bar is shared by the running render's rest
// and a whole render after it; that render starts its reports from 0 and
// fills the rest. Drags before it starts all go into it: one render after.
void toolbarEndsWhereItShould()
{
  ToolbarComponent toolbar;
  toolbar.setBounds(0, 0, 1200, 60);
  toolbar.setVisible(true);
  toolbar.beginRenderWait();
  toolbar.setRenderProgress({0.5, 0.5, 0.0});
  pump(300);
  CHECK(toolbar.getProgress() > 0.49 && toolbar.getProgress() <= 0.5 + 1.0e-6);
  toolbar.beginRenderWait(); // a second drag, the bar still up at 0.5
  toolbar.setRenderProgress({0.8, 0.8, 0.0});
  pump(300);
  toolbar.beginRenderWait(); // a third, before the rerun: still one render after this one
  toolbar.setRenderProgress({1.0, 1.0, 0.0}); // the running render's rest
  pump(300);
  const double ranOut = toolbar.getProgress();
  CHECK(std::abs(ranOut - (0.5 + 0.5 * 0.5 / 1.5)) < 0.01); // its rest of 1.5 renders' worth
  toolbar.setRenderProgress({0.0, 0.1, 50.0}); // the render that answers it, from 0
  pump(300);
  CHECK(std::abs(toolbar.getProgress() - (ranOut + (1.0 - ranOut) * 0.1)) < 0.01); // on, not stuck
  toolbar.setRenderProgress({0.5, 0.5, 0.0});
  pump(300);
  const double halfway = toolbar.getProgress();
  CHECK(std::abs(halfway - (ranOut + (1.0 - ranOut) * 0.5)) < 0.01);
  toolbar.endRenderWait();
  // Full at once, from the half it was at: eased there it took 65-100 ms
  // from 85-95% (2026-12-08).
  CHECK(toolbar.getProgress() >= 1.0f);
  pump(400); // full, but never drawn (no window): it waits for that
  CHECK(toolbar.isShowingProgress());
  toolbar.createComponentSnapshot(toolbar.getLocalBounds()); // drawn full now
  pump(60);
  CHECK(!toolbar.isShowingProgress()); // gone at the next look
  toolbar.beginRenderWait(); // the next wait starts from 0
  pump(50);
  CHECK(toolbar.isShowingProgress() && toolbar.getProgress() < 0.01);
  std::printf("toolbar: the running render to %.3f, the next on from there to %.3f at its half\n", ranOut,
              halfway);
}

// A render that has told the bar it is done, its callback still to come,
// when a drag starts a render of its own: that render's wait is from 0 (the
// bar stood full the whole render, 2026-12-07).
void toolbarAfterADoneRenderStartsAgain()
{
  ToolbarComponent toolbar;
  toolbar.setBounds(0, 0, 1200, 60);
  toolbar.setVisible(true);
  toolbar.beginRenderWait();
  toolbar.setRenderProgress({0.7, 1.0, 100.0});
  toolbar.setRenderProgress({1.0, 1.0, 0.0});
  pump(300);
  CHECK(toolbar.getProgress() > 0.99);
  toolbar.beginRenderWait();
  pump(30);
  CHECK(toolbar.getProgress() < 0.01);
  toolbar.setRenderProgress({0.0, 0.5, 100.0});
  pump(300);
  CHECK(std::abs(toolbar.getProgress() - 0.5) < 0.01);

  // Glided full while its last step runs, before it says it is done: no
  // room is left to share, so the same.
  toolbar.setRenderProgress({0.9, 1.0, 20.0});
  pump(300);
  CHECK(toolbar.getProgress() > 0.99);
  toolbar.beginRenderWait();
  pump(30);
  CHECK(toolbar.getProgress() < 0.01);
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  sharesFollowTheTimes();
  neverBack();
  timesAreKept();
  lineGlidesAndNeverGoesBack();
  lineKeepsUpWhileTold();
  lineIsOnTheGlide();
  lineGetsThere();
  lineAheadWaits();
  toolbarEndsWhereItShould();
  toolbarAfterADoneRenderStartsAgain();
  std::printf("RenderProgressTests passed\n");
  return 0;
}
