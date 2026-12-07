#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <functional>
#include <initializer_list>
#include <mutex>
#include <string>

/**
 * How far a render has come, for the bar under the tools (the user,
 * 2026-12-07: "我希望的是 0~100% smooth").
 *
 * The bar is shared out between the steps of a render by how long each
 * takes, so it moves at one pace: the shares come from what each step took
 * the times before (Timings), not from fixed numbers. A fixed 70% for the
 * layout left the bar standing at 70% while the vocoder ran, and jumping
 * from there.
 *
 * Every step starts the bar on towards its end at the pace it is expected
 * to take. A step that says how far it has come (the stretch, round by
 * round) moves the bar itself from its first word on. A step that cannot
 * (the vocoder runs as one call to the model) is expected to take its
 * frames times what a frame took last time; the bar moves there steadily
 * on its own, and past that it waits at the step's end until the step is
 * done. The bar never goes back within one render.
 */
struct RenderFraction
{
  double value = 0.0;   // where the bar is, 0 to 1
  double glideTo = 0.0; // where it is expected to be glideMs from now
  double glideMs = 0.0; // 0: it stays at value
};

namespace renderprogress
{
enum class Step
{
  Stretch, // the layout's stretch: tells how far (StretchConsistency rounds)
  Layout,  // the rest of the layout, and writing it back
  Render,  // the vocoder (or PSOLA) and what readies it
  Finish,  // blending the render in and writing it back
  Count
};

/** What each step took the last times, in ms (per frame for Render): the
 *  bar's shares. Process-wide; starts from the simulated project's times
 *  in the App, 2026-12-07 (layout 0.24 s, render 0.1 s for 443 frames). */
class Timings
{
public:
  static double expectedMs(Step step, int frames = 0)
  {
    const std::lock_guard<std::mutex> hold(lock());
    const auto &t = table();
    if (step == Step::Render)
      return frames > 0 ? t.renderMsPerFrame * frames : t.renderMs;
    return t.ms[static_cast<size_t>(step)];
  }
  static void measured(Step step, double ms, int frames = 0)
  {
    const std::lock_guard<std::mutex> hold(lock());
    auto &t = table();
    const auto mix = [](double &kept, double now) { kept = 0.5 * kept + 0.5 * now; };
    if (step == Step::Render)
    {
      mix(t.renderMs, ms);
      if (frames > 0)
        mix(t.renderMsPerFrame, ms / frames);
      return;
    }
    mix(t.ms[static_cast<size_t>(step)], ms);
  }

private:
  struct Table
  {
    std::array<double, static_cast<size_t>(Step::Count)> ms{{150.0, 90.0, 70.0, 30.0}};
    double renderMs = 70.0;
    double renderMsPerFrame = 70.0 / 443.0;
  };
  static Table &table()
  {
    static Table t;
    return t;
  }
  static std::mutex &lock()
  {
    static std::mutex m;
    return m;
  }
};

/** One render, 0 to 1. Any thread; `tell` is called under its lock, in
 *  order. */
class Wait
{
public:
  explicit Wait(std::function<void(RenderFraction)> tellBar) : tell(std::move(tellBar)), born(now()) {}

  /** A step begins. It takes the share of what is left of the bar that its
   *  expected time has of its own and the steps planned after it. */
  void begin(Step step, std::initializer_list<Step> after, int frames = 0)
  {
    const std::lock_guard<std::mutex> hold(lock);
    current = step;
    stepFrames = frames;
    expected = std::max(1.0, Timings::expectedMs(step, frames));
    double rest = expected;
    for (const auto later : after)
      rest += Timings::expectedMs(later);
    from = told;
    to = told + (1.0 - told) * expected / rest;
    started = now();
    running = true;
    note(std::string(stepName(step)) + " @" + ms(started - born) + " expected " + ms(expected) +
         (frames > 0 ? " (" + std::to_string(frames) + " frames)" : std::string()));
    // On at the expected pace; a step that says how far it has come takes
    // over from its first word (the stretch's first round comes some 40 ms
    // in, the bar stood at 0 till then).
    send({from, to, expected});
  }
  /** How far the step has come, 0 to 1 (a step that says). */
  void at(double done)
  {
    const std::lock_guard<std::mutex> hold(lock);
    if (!running)
      return;
    const double value = from + std::clamp(done, 0.0, 1.0) * (to - from);
    if (value - told < 0.005)
      return;
    send({value, value, 0.0});
  }
  /** The step is done: the bar at its end, and its time kept for next
   *  time. */
  void end()
  {
    const std::lock_guard<std::mutex> hold(lock);
    if (!running)
      return;
    running = false;
    const double took = now() - started;
    Timings::measured(current, took, stepFrames);
    note(" took " + ms(took) + " to " + std::to_string(static_cast<int>(to * 100.0 + 0.5)) + "%; ");
    send({to, to, 0.0});
  }
  bool inStep(Step step)
  {
    const std::lock_guard<std::mutex> hold(lock);
    return running && current == step;
  }
  /** The render is done. */
  void finish()
  {
    const std::lock_guard<std::mutex> hold(lock);
    running = false;
    note("done @" + ms(now() - born));
    send({1.0, 1.0, 0.0});
  }
  /** Each step: when it began after the wait did, what it was expected to
   *  take, what it took and where the bar was then (ms) - for the log. */
  std::string timeline()
  {
    const std::lock_guard<std::mutex> hold(lock);
    return record;
  }

private:
  static double now()
  {
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
  }
  static const char *stepName(Step step)
  {
    switch (step)
    {
    case Step::Stretch: return "stretch";
    case Step::Layout: return "layout";
    case Step::Render: return "render";
    case Step::Finish: return "finish";
    default: return "?";
    }
  }
  static std::string ms(double v) { return std::to_string(static_cast<int>(v + 0.5)); }
  void note(const std::string &text) { record += text; }
  // Never back: a step begins where the bar is, ends further on, and a
  // report behind it is not sent (at()).
  void send(RenderFraction f)
  {
    told = f.value;
    if (tell)
      tell(f);
  }

  std::mutex lock;
  std::function<void(RenderFraction)> tell;
  Step current = Step::Stretch;
  int stepFrames = 0;
  double expected = 1.0, from = 0.0, to = 0.0, told = 0.0, started = 0.0;
  double born = 0.0;
  std::string record;
  bool running = false;
};
} // namespace renderprogress
