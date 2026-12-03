#pragma once

// What the piano roll's frames were like over a stretch of time (the frame
// monitor, FrameMonitor.h; 2026-12-03, the user: zoomed all the way out it
// still did not feel like 60 fps, and a test needs the same measure before
// and after a change).
//
// Fed, in milliseconds:
// - every refresh of the screen the main thread was told of (JUCE's vblank
//   callback): when the screen showed it and when the main thread got to it.
//   The main thread hears of every refresh while it keeps up; one busy
//   drawing, or waiting for macOS to finish colouring the last frame
//   (drawing is finished on a background queue, and the next frame waits
//   for it), misses the refreshes in between. Those are the frames the
//   screen showed nothing new in: dropped frames.
// - every paint of the piano roll: when it began and ended on the main
//   thread, and whether it covered the whole view or a strip of it.
//
// 2026-12-03, later (the user, scrolling by hand with four leads: the box
// showed 30 to 50 frames a second, where the frame rate test had measured
// 103. The log of it: 105 to 111 refreshes heard a second and 48 to 55
// paints - a paint waits for the wheel's next event, and these came about
// 60 a second - but also 8 to 48 refreshes missed a second, stalls of 20 to
// 38 ms, where the test missed 3 to 5): what a stall was made of. Also fed:
// - the parts of each paint, timed one after another (Part), and what it
//   did to the other leads' layer (LayerWork);
// - every wheel or pinch event the roll handled (Input): its time on the
//   main thread, how far it moved the view, whether it was macOS's momentum.
// A stall - refreshes missed between two heard - is then the paints, the
// events and the rest (macOS finishing the last frame, other components,
// timers) in between.
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <vector>

namespace framestats
{
// The parts of a piano roll paint, in the order it draws them.
enum class Part
{
  Frame,    // the background, the scroll bars' tracks
  Rows,     // the rows' backgrounds
  Waveform, // the waveform behind the notes
  Lines,    // the grid's lines, the regions' backdrops
  Inactive, // Track mode: the regions not being edited (their layer)
  Pinned,   // the other leads' faint notes (their layer)
  Notes,    // this lead's notes, curves, handles and overlays
  Rest      // the ruler, the playhead, the keys, the border
};
constexpr int partCount = 8;

inline const char *partName(int part)
{
  static const char *const names[partCount] = {"frame",    "rows",   "waveform", "lines",
                                               "inactive", "pinned", "notes",    "rest"};
  return part >= 0 && part < partCount ? names[part] : "";
}

using PartTimes = std::array<double, partCount>;

// What paints did to a cached layer (LayerStrip.h).
struct LayerWork
{
  int parts = 0;       // parts drawn into it
  double pixels = 0.0; // their area, world pixels
  int moved = 0;       // times the view left its area and what was drawn moved along
  int remade = 0;      // times it was made anew (a new size, or the first time)
  // The edited lead's note bodies (BodyImageCache.h): drawn from the image
  // kept, and drawn as just filled - a new picture the system has to read
  // and send to the graphics card (a body cut by the view's edge while the
  // view scrolls, every body while it zooms), with their device pixels.
  int bodiesKept = 0;
  int bodiesNew = 0;
  double bodyPixelsNew = 0.0;
  // The same lead's bodies as one picture (BodyLayer.h): its tiles drawn
  // from the picture kept, the tiles filled anew, the pictures of the whole
  // view made instead of tiles (a zoom), and the device pixels filled.
  int noteTilesKept = 0;
  int noteTilesNew = 0;
  int noteSnapshots = 0;
  double notePixelsNew = 0.0;

  LayerWork &operator+=(const LayerWork &other)
  {
    parts += other.parts;
    pixels += other.pixels;
    moved += other.moved;
    remade += other.remade;
    bodiesKept += other.bodiesKept;
    bodiesNew += other.bodiesNew;
    bodyPixelsNew += other.bodyPixelsNew;
    noteTilesKept += other.noteTilesKept;
    noteTilesNew += other.noteTilesNew;
    noteSnapshots += other.noteSnapshots;
    notePixelsNew += other.notePixelsNew;
    return *this;
  }
};

// A wheel or pinch event the roll handled.
struct Input
{
  double beganMs = 0.0;
  double endedMs = 0.0;
  bool pinch = false;          // a pinch; else the wheel
  bool inertial = false;       // macOS's momentum, after the fingers left
  bool zoomed = false;         // it changed the zoom
  double scrolledPoints = 0.0; // how far it moved the view (0 when it zoomed)
};

// A press, drag or release of the mouse the roll handled (2026-12-03, the
// user dragging a note's edge a step now and then: three refreshes missed
// at each step, and nothing in the log to say whether the step or its
// paint took them).
struct Edit
{
  double beganMs = 0.0;
  double endedMs = 0.0;
};

struct Summary
{
  double seconds = 0.0;      // how long the stretch was
  int frames = 0;            // paints of the piano roll
  int wholeViewFrames = 0;   // of those, ones over (almost) the whole view
  int refreshes = 0;         // refreshes the main thread got to
  int dropped = 0;           // refreshes that went by while it was busy
  double refreshMs = 0.0;    // the screen's refresh period, 0 when unknown
  double longestStallMs = 0.0; // the longest the main thread did not get to one
  double paintMedianMs = 0.0;  // a paint's time on the main thread
  double paintMaxMs = 0.0;
  PartTimes partMs{};          // the paints' time, part by part
  LayerWork layer;             // what they did to the other leads' layer

  int inputs = 0;              // wheel and pinch events handled
  int inertialInputs = 0;      // of those, macOS's momentum
  int pinches = 0;
  int zooms = 0;               // ones that zoomed
  double scrolledPoints = 0.0; // how far they moved the view
  double longestScrollPoints = 0.0; // the most one of them moved it
  double inputMs = 0.0;        // the main thread's time on them
  double inputMaxMs = 0.0;

  int edits = 0;               // presses, drags and releases of the mouse handled
  double editMs = 0.0;         // the main thread's time on them
  double editMaxMs = 0.0;

  double framesPerSecond() const { return seconds > 0.0 ? frames / seconds : 0.0; }
  double droppedPerSecond() const { return seconds > 0.0 ? dropped / seconds : 0.0; }
};

// Refreshes missed one after another: from the refresh the main thread heard
// before them to the one it heard after, and what it did in between.
struct Stall
{
  double fromMs = 0.0; // the main thread's clock
  double toMs = 0.0;
  int missed = 0;      // refreshes shown with nothing new
  int paints = 0;
  double paintMs = 0.0;
  PartTimes partMs{};
  LayerWork layer;
  int inputs = 0;
  double inputMs = 0.0;
  double scrolledPoints = 0.0;
  // A refresh the main thread was late for is heard as soon as it is free,
  // and the next one on time: the busy stretch is then before fromMs. How
  // long the main thread had not heard one when it heard the one at fromMs,
  // and the mouse events it handled from then to toMs.
  double leadMs = 0.0;
  int edits = 0;
  double editMs = 0.0;

  double gapMs() const { return toMs - fromMs; }
  // What neither the roll's paints nor its wheel and pinch events took:
  // macOS finishing the last frame, other components, timers - and the one
  // refresh period any two heard refreshes are apart.
  double otherMs() const { return std::max(0.0, gapMs() - paintMs - inputMs); }
};

class Recorder
{
public:
  // A refresh: `shownMs` when the screen shows it (the display's own clock,
  // in steps of its period), `arrivedMs` when the main thread got to it.
  void refresh(double shownMs, double arrivedMs)
  {
    if (!refreshes.empty())
    {
      const double step = shownMs - refreshes.back().shownMs;
      // The shortest step seen is the period (refreshes the main thread got
      // to one after another); a busy stretch only makes steps longer.
      if (step > 2.0 && (period <= 0.0 || step < period))
        period = step;
    }
    refreshes.push_back({shownMs, arrivedMs});
    forgetBefore(arrivedMs - keepMs);
  }

  void paint(double beganMs, double endedMs, bool wholeView, const PartTimes &parts = {},
             const LayerWork &layer = {})
  {
    paints.push_back({beganMs, endedMs, wholeView, parts, layer});
    forgetBefore(endedMs - keepMs);
  }

  void input(const Input &event)
  {
    inputs.push_back(event);
    forgetBefore(event.endedMs - keepMs);
  }

  void edit(const Edit &event)
  {
    edits.push_back(event);
    forgetBefore(event.endedMs - keepMs);
  }

  double refreshPeriodMs() const { return period; }

  // The stretch [fromMs, toMs) of the main thread's clock.
  Summary summarise(double fromMs, double toMs) const
  {
    Summary s;
    s.seconds = std::max(0.0, (toMs - fromMs) / 1000.0);
    s.refreshMs = period;

    std::vector<double> paintMs;
    for (const auto &p : paints)
      if (p.beganMs >= fromMs && p.beganMs < toMs)
      {
        ++s.frames;
        if (p.wholeView)
          ++s.wholeViewFrames;
        paintMs.push_back(p.endedMs - p.beganMs);
        for (int i = 0; i < partCount; ++i)
          s.partMs[static_cast<size_t>(i)] += p.parts[static_cast<size_t>(i)];
        s.layer += p.layer;
      }
    if (!paintMs.empty())
    {
      std::sort(paintMs.begin(), paintMs.end());
      s.paintMedianMs = paintMs[paintMs.size() / 2];
      s.paintMaxMs = paintMs.back();
    }

    for (const auto &event : inputs)
      if (event.beganMs >= fromMs && event.beganMs < toMs)
      {
        ++s.inputs;
        s.inertialInputs += event.inertial ? 1 : 0;
        s.pinches += event.pinch ? 1 : 0;
        s.zooms += event.zoomed ? 1 : 0;
        s.scrolledPoints += event.scrolledPoints;
        s.longestScrollPoints = std::max(s.longestScrollPoints, event.scrolledPoints);
        const double took = event.endedMs - event.beganMs;
        s.inputMs += took;
        s.inputMaxMs = std::max(s.inputMaxMs, took);
      }

    for (const auto &event : edits)
      if (event.beganMs >= fromMs && event.beganMs < toMs)
      {
        ++s.edits;
        const double took = event.endedMs - event.beganMs;
        s.editMs += took;
        s.editMaxMs = std::max(s.editMaxMs, took);
      }

    forEachHeard(fromMs, toMs,
                 [&](const Refresh *previous, const Refresh &r, int missed)
                 {
                   ++s.refreshes;
                   if (previous != nullptr)
                     s.longestStallMs =
                         std::max(s.longestStallMs, r.arrivedMs - previous->arrivedMs);
                   s.dropped += missed;
                 });
    return s;
  }

  // The stalls that ended in [fromMs, toMs) (as summarise counts their
  // missed refreshes), each with the paints and events that began in it.
  std::vector<Stall> stalls(double fromMs, double toMs) const
  {
    std::vector<Stall> found;
    forEachHeard(fromMs, toMs,
                 [&](const Refresh *previous, const Refresh &r, int missed)
                 {
                   if (previous == nullptr || missed <= 0)
                     return;
                   Stall stall;
                   stall.fromMs = previous->arrivedMs;
                   stall.toMs = r.arrivedMs;
                   stall.missed = missed;
                   const double leadFrom = arrivalBefore(*previous);
                   stall.leadMs = stall.fromMs - leadFrom;
                   for (const auto &event : edits)
                     if (event.beganMs >= leadFrom && event.beganMs < stall.toMs)
                     {
                       ++stall.edits;
                       stall.editMs += event.endedMs - event.beganMs;
                     }
                   for (const auto &p : paints)
                     if (p.beganMs >= stall.fromMs && p.beganMs < stall.toMs)
                     {
                       ++stall.paints;
                       stall.paintMs += p.endedMs - p.beganMs;
                       for (int i = 0; i < partCount; ++i)
                         stall.partMs[static_cast<size_t>(i)] += p.parts[static_cast<size_t>(i)];
                       stall.layer += p.layer;
                     }
                   for (const auto &event : inputs)
                     if (event.beganMs >= stall.fromMs && event.beganMs < stall.toMs)
                     {
                       ++stall.inputs;
                       stall.inputMs += event.endedMs - event.beganMs;
                       stall.scrolledPoints += event.scrolledPoints;
                     }
                   found.push_back(stall);
                 });
    return found;
  }

private:
  struct Refresh
  {
    double shownMs;
    double arrivedMs;
  };
  struct Paint
  {
    double beganMs;
    double endedMs;
    bool wholeView;
    PartTimes parts;
    LayerWork layer;
  };

  // Every refresh heard in [fromMs, toMs): the one heard before it (or
  // nothing), and the refreshes missed between the two.
  template <typename Visit>
  void forEachHeard(double fromMs, double toMs, Visit &&visit) const
  {
    const Refresh *previous = nullptr;
    for (const auto &r : refreshes)
    {
      if (r.arrivedMs >= toMs)
        break;
      if (r.arrivedMs >= fromMs)
      {
        int missed = 0;
        if (previous != nullptr && period > 0.0)
        {
          const double steps = std::round((r.shownMs - previous->shownMs) / period);
          if (steps > 1.0)
            missed = static_cast<int>(steps) - 1;
        }
        visit(previous, r, missed);
      }
      previous = &r;
    }
  }

  // When the refresh heard before `r` arrived (r's own time when it is the
  // first kept).
  double arrivalBefore(const Refresh &r) const
  {
    double before = r.arrivedMs;
    for (const auto &other : refreshes)
    {
      if (&other == &r)
        break;
      before = other.arrivedMs;
    }
    return before;
  }

  // A minute is kept: enough for a test's longest stretch.
  static constexpr double keepMs = 60000.0;

  void forgetBefore(double ms)
  {
    while (!refreshes.empty() && refreshes.front().arrivedMs < ms)
      refreshes.pop_front();
    while (!paints.empty() && paints.front().endedMs < ms)
      paints.pop_front();
    while (!inputs.empty() && inputs.front().endedMs < ms)
      inputs.pop_front();
    while (!edits.empty() && edits.front().endedMs < ms)
      edits.pop_front();
  }

  std::deque<Refresh> refreshes;
  std::deque<Paint> paints;
  std::deque<Input> inputs;
  std::deque<Edit> edits;
  double period = 0.0;
};
} // namespace framestats
