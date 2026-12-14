#include "../../Utils/LaneHash.h"
#include "WarpedSource.h"
#include <cstdio>
#include <cstdlib>

#include "BreathSplice.h"
#include "NoiseStretch.h"
#include "OverlapStretch.h"
#include "StretchConsistency.h"
#include "StretchFill.h"
#include "signalsmith-stretch.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <cstring>
#include <thread>
#include <limits>

namespace warp
{
namespace
{
constexpr double kUnityTolerance = 1.0e-6;
// The voice: signalsmith's window and hop, in seconds (its default is 0.12
// and 0.03).
constexpr double kVoiceWindowSeconds = 0.035;
constexpr double kVoiceHopSeconds = 0.009;

// signalsmith reads inputs[channel][index]; this reads the recording from an
// absolute offset and is silent outside it.
struct SourceReader
{
  const float *samples = nullptr;
  long long count = 0;
  long long base = 0;

  float operator[](int index) const
  {
    const long long position = base + index;
    return position >= 0 && position < count
               ? samples[static_cast<size_t>(position)]
               : 0.0f;
  }
};

struct SourceInputs
{
  SourceReader reader;
  SourceReader &operator[](int) { return reader; }
};

struct BufferOutputs
{
  float *samples = nullptr;
  float *operator[](int) { return samples; }
};

/**
 * signalsmith-stretch over timeline samples [first, last), reading the
 * recording at inputAt(timeline sample). The rate may change from chunk to
 * chunk. Mirrors SignalsmithStretch::exact(): after outputSeek() the output
 * is aligned with the input it was given, and from then on the input is kept
 * inputLatency() + rate * outputLatency() ahead of the output.
 */
template <class InputAt>
void stretchRange(const float *source, int sourceSamples, InputAt inputAt,
                  int first, int last, float *output,
                  const WarpedSourceSettings &settings)
{
  const int count = last - first;
  if (count <= 0)
    return;

  signalsmith::stretch::SignalsmithStretch<float> stretch(settings.seed);
  stretch.configure(1, static_cast<int>(settings.sampleRate * kVoiceWindowSeconds),
                    static_cast<int>(settings.sampleRate * kVoiceHopSeconds));
  const int inputLatency = stretch.inputLatency();
  const int outputLatency = stretch.outputLatency();

  const double startInput = inputAt(static_cast<double>(first));
  const double startRate =
      (inputAt(static_cast<double>(first + outputLatency)) - startInput) /
      std::max(1, outputLatency);
  const long long base = static_cast<long long>(std::floor(startInput));
  const int seekLength = std::max(
      inputLatency, static_cast<int>(std::lround(
                        inputLatency + std::max(0.0, startRate) * outputLatency)));

  stretch.outputSeek(SourceInputs{{source, sourceSamples, base}}, seekLength);
  long long fed = base + seekLength;

  constexpr int kChunk = 256;
  for (int position = first; position < last;)
  {
    const int n = std::min(kChunk, last - position);
    const long long target = std::llround(
        inputAt(static_cast<double>(position + n + outputLatency)) +
        inputLatency);
    const int consume = static_cast<int>(std::max<long long>(0, target - fed));
    stretch.process(SourceInputs{{source, sourceSamples, fed}}, consume,
                    BufferOutputs{output + (position - first)}, n);
    fed += consume;
    position += n;
  }
}

// Start of the `length`-sample window in [from, to) where two renderings of
// the same timeline differ least, so a crossfade between them loses least.
// Scanned from `nearest` outward; a later window has to be clearly better to
// win, so where the two agree the fade stays where it was asked for.
// `a` holds timeline samples from `aFirst` on, `b` from `bFirst` on.
int leastDifferenceWindow(const float *a, int aFirst, const float *b, int bFirst,
                          int from, int to, int length, bool nearestIsEnd)
{
  if (to - from <= length)
    return from;
  constexpr int kStep = 32;
  auto difference = [&](int start)
  {
    double energy = 0.0;
    for (int i = start; i < start + length; ++i)
    {
      const double d = static_cast<double>(b[i - bFirst]) - a[i - aFirst];
      energy += d * d;
    }
    return energy;
  };
  const int lastStart = to - length;
  int best = nearestIsEnd ? lastStart : from;
  double bestEnergy = difference(best);
  for (int k = 1;; ++k)
  {
    const int start = nearestIsEnd ? lastStart - k * kStep : from + k * kStep;
    if (start < from || start > lastStart)
      break;
    const double energy = difference(start);
    if (energy < bestEnergy * 0.9)
    {
      bestEnergy = energy;
      best = start;
    }
  }
  return best;
}

// How alike two renderings are across `length` samples from `start`: their
// correlation with no lag, from 0 (unrelated - two noises) to 1 (the same).
double likeness(const float *a, int aFirst, const float *b, int bFirst, int start,
                int length)
{
  double ab = 0.0, aa = 0.0, bb = 0.0;
  for (int i = start; i < start + length; ++i)
  {
    const double x = a[i - aFirst], y = b[i - bFirst];
    ab += x * y;
    aa += x * x;
    bb += y * y;
  }
  if (aa <= 0.0 || bb <= 0.0)
    return 1.0;
  return std::clamp(ab / std::sqrt(aa * bb), 0.0, 1.0);
}

// What a crossfade `amount` of the way between two renderings has to be
// raised by to keep their level. Two of the same add up to it by themselves;
// two unrelated ones add in power, 3 dB short of it halfway - a breath that
// an anchor cuts in two (the recording up to it, its noise made again past
// it) was heard to flutter there.
double levelGain(double amount, double like)
{
  const double other = 1.0 - amount;
  return 1.0 / std::sqrt(amount * amount + other * other + 2.0 * like * amount * other);
}

// Where a run takes over from the copied recording, or hands back to it.
// `stretched` holds timeline samples from `stretchedFirst` on.
int handOverWindow(const float *copy, const float *stretched,
                   int stretchedFirst, int from, int to, int length,
                   bool nearestIsEnd)
{
  return leastDifferenceWindow(copy, 0, stretched, stretchedFirst, from, to, length,
                               nearestIsEnd);
}

struct Segment
{
  int start = 0;
  int end = 0;
  bool stretched = false;
};

// Timeline samples [start, end) that play one kind of the recording, from
// its frame `sourceFrame` on.
struct KindSpan
{
  int start = 0;
  int end = 0;
  SourceKind kind = SourceKind::Voice;
  int sourceFrame = 0;
};

// The breath and the fry inside the stretched segments of [from, to). A
// frame of the recording sits on its centre: frame f is [f - 0.5, f + 0.5).
std::vector<KindSpan> kindSpans(const WarpMap &map, double hop,
                                const std::vector<std::uint8_t> &kinds,
                                const std::vector<Segment> &segments, int from, int to)
{
  std::vector<KindSpan> spans;
  for (const auto &segment : segments)
  {
    const int a = std::max(segment.start, from);
    const int b = std::min(segment.end, to);
    if (!segment.stretched || b <= a)
      continue;
    const int firstFrame = std::max(
        0, static_cast<int>(std::floor(map.sourceAt(a / hop) + 0.5)));
    const int lastFrame = std::min(
        static_cast<int>(kinds.size()) - 1,
        static_cast<int>(std::floor(map.sourceAt(b / hop) + 0.5)));
    for (int frame = firstFrame; frame <= lastFrame; ++frame)
    {
      const auto kind = static_cast<SourceKind>(kinds[static_cast<size_t>(frame)]);
      if (kind != SourceKind::Noise && kind != SourceKind::Pulses)
        continue;
      const int start = std::clamp(
          static_cast<int>(std::llround(map.destinationAt(frame - 0.5) * hop)), a, b);
      const int end = std::clamp(
          static_cast<int>(std::llround(map.destinationAt(frame + 0.5) * hop)), a, b);
      if (end <= start)
        continue;
      if (!spans.empty() && spans.back().kind == kind && spans.back().end == start)
        spans.back().end = end;
      else
        spans.push_back({start, end, kind, frame});
    }
  }
  return spans;
}

// A breath that an anchor cuts in two. The run renders the unstretched side
// at rate 1, but within about half a window of the anchor signalsmith is
// already turning into the stretched side, and noise loses level while it
// does (2 dB over 15 ms, heard as a flutter in the breath). So the breath's
// own noise starts `lead` before the run's first stretched sample `from`, or
// goes on `lead` past its last `to` - as far as the breath itself goes, and
// no further than the run [first, last).
void extendBreathPastTheAnchors(std::vector<KindSpan> &spans, const WarpMap &map,
                                double hop, const std::vector<std::uint8_t> &kinds,
                                int from, int to, int first, int last, int lead)
{
  if (spans.empty())
    return;
  const auto isBreath = [&](int frame)
  {
    return frame >= 0 && frame < static_cast<int>(kinds.size()) &&
           static_cast<SourceKind>(kinds[static_cast<size_t>(frame)]) == SourceKind::Noise;
  };
  const auto sampleAt = [&](double frame)
  { return static_cast<int>(std::llround(map.destinationAt(frame) * hop)); };

  auto &head = spans.front();
  if (head.kind == SourceKind::Noise && head.start == from)
  {
    const int limit = std::max(first, from - lead);
    for (int frame = static_cast<int>(std::floor(map.sourceAt(from / hop) + 0.5));
         isBreath(frame) && head.start > limit; --frame)
      head.start = std::max(limit, std::min(head.start, sampleAt(frame - 0.5)));
  }
  auto &tail = spans.back();
  if (tail.kind == SourceKind::Noise && tail.end == to)
  {
    const int limit = std::min(last, to + lead);
    for (int frame = static_cast<int>(std::floor(map.sourceAt(to / hop) + 0.5));
         isBreath(frame) && tail.end < limit; ++frame)
      tail.end = std::min(limit, std::max(tail.end, sampleAt(frame + 0.5)));
  }
}

// Where the fade into a breath's own waveform starts, for a breath labelled
// from timeline sample `start` to `end`: a window plus the fade before
// `start`, as far as the recording before it is quiet, so the fade is over
// before signalsmith, whose window reaches half of it either way, smears
// into the quiet what the breath starts with (a "k" stretched to 1.23x,
// its burst heard ahead of itself, 10 - 13 dB more highs over the 20 ms
// before it; the user, 2026-12-08, 少女レイ 46.35 s). Quiet: each 10 ms
// of the recording there at least kQuietBeforeBreathDb under the breath's
// median in its highs (the first difference, which the smeared burst is
// made of; the "k" came after a low thump as loud as the breath).
// Nothing quiet before it: the fade starts half a fade before `start`, as
// it always did. Never before `earliest`. (What it covers of the span
// before, quiet, is the recording either way.)
constexpr double kQuietBeforeBreathDb = 20.0;

int breathLeadIn(const float *source, int sourceSamples,
                 const std::function<double(double)> &inputAt, int start, int end,
                 int earliest, int lead, int fade, double sampleRate)
{
  const int plain = start - fade / 2;
  const int window = std::max(2, static_cast<int>(0.010 * sampleRate));
  const int step = std::max(1, window / 2);
  const auto highs = [&](long long from)
  {
    const long long a = std::max<long long>(1, from);
    const long long b = std::min<long long>(sourceSamples, from + window);
    double sum = 0.0;
    for (long long i = a; i < b; ++i)
    {
      const double d = static_cast<double>(source[i]) - source[i - 1];
      sum += d * d;
    }
    return b > a ? sum / static_cast<double>(b - a) : 0.0;
  };
  const auto sourceAt = [&](int timeline)
  { return static_cast<long long>(std::llround(inputAt(static_cast<double>(timeline)))); };
  std::vector<double> body;
  for (long long at = sourceAt(start), to = sourceAt(end); at + window <= to; at += step)
    body.push_back(highs(at));
  if (body.empty())
    return std::max(earliest, plain);
  std::nth_element(body.begin(), body.begin() + static_cast<long>(body.size() / 2), body.end());
  const double floor = body[body.size() / 2] * std::pow(10.0, -kQuietBeforeBreathDb / 10.0);
  // Back from `start`, 5 ms at a time, while the 10 ms of the recording
  // before is quiet: the recording the lead-in plays there, at rate 1 back
  // from where the map has `start`. Stretched, that is further back than
  // the map is there, a third of it at 1.5x; looked at where the map was,
  // its first 8 ms at 1.5x went unseen and the end of a vowel there was
  // heard again ("back" 5:12.536 of 少女レイ 1.50x, 2026-12-10: the "a"
  // pasted again after it had ended, 7 - 11 dB over the recording at 400 -
  // 1000 Hz).
  const int want = start - lead - fade;
  const long long startsAt = sourceAt(start);
  int quietFrom = start;
  while (quietFrom > want)
  {
    const long long before = startsAt - (start - quietFrom) - window;
    if (before < 1 || highs(before) > floor)
      break;
    quietFrom = std::max(want, quietFrom - step);
  }
  return std::max(earliest, std::min(plain, quietFrom));
}

// The fry laid from its end as well, to meet the voice after it in phase
// (layKindsOver). A switch for the tests.
constexpr bool kFryMeetsTheVoiceAfterIt = true;

// Lays the fry and then the breath of `spans` over `rendered`, signalsmith's
// rendering of timeline samples [first, last), one block of the run
// [runFirst, runLast) whose stretched part in this block is [coreFrom,
// coreTo). `spans` are the run's. The fry is the block's own, as far as
// the block's stretched part goes. A breath is made whole, once for the run
// (its splices, its noise, its lead-in), and the block takes its share of
// it: two blocks meet where the recording is quiet, a breath most of all,
// and each splicing the part it had of a breath put its splices in
// different places - crossed over, two copies a few ms apart (a comb; at
// 少女レイ 108.3 s, 2026-12-09).
void layKindsOver(const float *source, int sourceSamples,
                  const std::function<double(double)> &inputAt,
                  const std::vector<KindSpan> &spans, int first, int last,
                  std::vector<float> &rendered, const WarpedSourceSettings &settings,
                  int runFirst, int runLast, int coreFrom, int coreTo)
{
  const int fade = std::max(2, static_cast<int>(settings.kindFadeSeconds *
                                                settings.sampleRate) / 2 * 2);
  const int half = fade / 2;
  const int reach = std::max(0, static_cast<int>(settings.kindReachSeconds *
                                                 settings.sampleRate));
  const auto raisedCosine = [](double x)
  { return 0.5 - 0.5 * std::cos(3.14159265358979323846 * std::clamp(x, 0.0, 1.0)); };
  std::vector<float> other;

  // `other`, timeline samples from `otherFirst`, takes over across `fade`
  // samples from `in` and hands back across `fade` samples from `out`, as
  // far as this block goes. At `edgeFirst` or `edgeLast` there is nothing to
  // fade from.
  const auto mix = [&](int otherFirst, int otherLast, int in, int out, int edgeFirst,
                       int edgeLast)
  {
    const int from = std::max(otherFirst, first), to = std::min(otherLast, last);
    // How alike the two are across each fade, taken before either is mixed.
    const auto likenessAcross = [&](int at)
    {
      const int a = std::max(at, from), b = std::min(at + fade, to);
      return b > a ? likeness(rendered.data(), first, other.data(), otherFirst, a, b - a) : 1.0;
    };
    const double likeIn = likenessAcross(in), likeOut = likenessAcross(out);
    for (int i = from; i < to; ++i)
    {
      const double up =
          in <= edgeFirst ? 1.0 : raisedCosine((i - in) / static_cast<double>(fade));
      const double down = out + fade >= edgeLast
                              ? 1.0
                              : 1.0 - raisedCosine((i - out) / static_cast<double>(fade));
      const double amount = std::min(up, down);
      if (amount <= 0.0)
        continue;
      auto &sample = rendered[static_cast<size_t>(i - first)];
      const double mixed = sample + amount * (other[static_cast<size_t>(i - otherFirst)] - sample);
      sample = static_cast<float>(levelGain(amount, up <= down ? likeIn : likeOut) * mixed);
    }
  };

  for (size_t index = 0; index < spans.size(); ++index)
  {
    if (spans[index].kind != SourceKind::Pulses)
      continue;
    auto span = spans[index];
    span.start = std::max(span.start, coreFrom);
    span.end = std::min(span.end, coreTo);
    if (span.end <= span.start)
      continue;
    // The hand-over back may go past the fry, into the voice after it, but
    // not into what the next span lays down.
    const int limit = index + 1 < spans.size()
                          ? std::max(span.end + half, spans[index + 1].start - half)
                          : last;
    const int otherFirst = std::max(first, span.start - half);
    const int otherLast = std::min({last, limit, span.end + half + reach});
    if (otherLast <= otherFirst)
      continue;
    other.assign(static_cast<size_t>(otherLast - otherFirst), 0.0f);
    OverlapStretchSettings overlap;
    overlap.sampleRate = settings.sampleRate;
    overlapStretch(source, sourceSamples, inputAt, otherFirst, otherLast, other.data(),
                   overlap, rendered.data(), first, static_cast<int>(rendered.size()));
    // How alike the fry and signalsmith's rendering are across the fade where
    // the fry would hand back.
    const auto handBack = [&]()
    {
      return leastDifferenceWindow(
          rendered.data(), first, other.data(), otherFirst,
          std::max(otherFirst, std::min(span.end - half, otherLast - fade)), otherLast, fade,
          false);
    };
    const auto likeAt = [&](int at)
    {
      return likeness(rendered.data(), first, other.data(), otherFirst, at,
                      std::min(fade, otherLast - at));
    };
    const double likeForwards = likeAt(handBack());
    const std::vector<float> forwards = other;
    // The fry starts in phase with signalsmith's rendering (its first window
    // is placed against it) and keeps its own phase from there, so where it
    // ends the two are apart by whatever part of a period it came to: a fade
    // between them in the voice that follows moves the fundamental by that
    // much within 20 ms (六等星 1:18.567, a "bo": one period 4.06 ms among
    // 2.77 ms ones, heard as a catch and not seen in a spectrogram; the two
    // were alike by 0.34 there, and by 0 to 0.76 at the song's 14 fry ends).
    // So the fry is laid a second time from its end backwards, its last
    // window placed against signalsmith's rendering past the end, and the
    // two layings meet inside the fry where they differ least - between two
    // of its pulses, where there is little of either.
    if (kFryMeetsTheVoiceAfterIt)
    {
      const int window = std::max(4, static_cast<int>(overlap.windowSeconds * overlap.sampleRate) / 2 * 2);
      const int alignEnd = std::min(last, otherLast + 2 * window);
      const int count = otherLast - otherFirst;
      const int joinLength = std::min(fade, count / 3);
      if (alignEnd - otherLast >= window && joinLength >= 2)
      {
        const int margin = static_cast<int>(0.1 * settings.sampleRate);
        const long long low = std::max<long long>(
            0, std::llround(std::floor(inputAt(static_cast<double>(otherFirst - window)))) - margin);
        const long long high = std::min<long long>(
            sourceSamples, std::llround(std::ceil(inputAt(static_cast<double>(alignEnd)))) + margin);
        if (high > low)
        {
          // Time turned round: the recording, the map and signalsmith's
          // rendering, so that the same stretch runs from the end.
          std::vector<float> turned(static_cast<size_t>(high - low));
          for (long long k = 0; k < high - low; ++k)
            turned[static_cast<size_t>(k)] = source[static_cast<size_t>(high - 1 - k)];
          std::vector<float> against(static_cast<size_t>(alignEnd - otherFirst));
          for (int j = 0; j < alignEnd - otherFirst; ++j)
            against[static_cast<size_t>(j)] = rendered[static_cast<size_t>(alignEnd - 1 - j - first)];
          const auto turnedInputAt = [&](double t) {
            return static_cast<double>(high - 1) - inputAt(static_cast<double>(otherLast - 1) - t);
          };
          std::vector<float> back(static_cast<size_t>(count));
          overlapStretch(turned.data(), static_cast<int>(turned.size()), turnedInputAt, 0, count,
                         back.data(), overlap, against.data(), -(alignEnd - otherLast),
                         static_cast<int>(against.size()));
          std::reverse(back.begin(), back.end());
          // Where the two layings differ least across a fade.
          const int from = std::max(0, std::min(span.start - otherFirst, count - joinLength));
          const int to = std::max(from, std::min(span.end - otherFirst, count) - joinLength);
          int join = from;
          double least = -1.0;
          for (int start = from; start <= to; start += 16)
          {
            double energy = 0.0;
            for (int i = start; i < start + joinLength; ++i)
            {
              const double d = static_cast<double>(back[static_cast<size_t>(i)]) - other[static_cast<size_t>(i)];
              energy += d * d;
            }
            if (least < 0.0 || energy < least)
            {
              least = energy;
              join = start;
            }
          }
          for (int i = join; i < count; ++i)
          {
            const double w = raisedCosine((i - join + 0.5) / joinLength);
            auto &sample = other[static_cast<size_t>(i)];
            sample = static_cast<float>(sample + w * (back[static_cast<size_t>(i)] - sample));
          }
        }
      }
    }
    // Laid from its end it is kept where that leaves the two more alike at
    // the hand-back; where it does not (nothing to place its last window
    // against, or a voice that changes there), the fry stays as it was.
    if (likeAt(handBack()) < likeForwards)
      other = forwards;
    const int out = handBack();
    if (std::getenv("PITCHNET_WARP_LOG") != nullptr)
      std::fprintf(stderr, "WARP fry %.3f to %.3f laid %.3f to %.3f back at %.3f like %.2f (forwards alone %.2f)\n",
                   span.start / settings.sampleRate, span.end / settings.sampleRate,
                   otherFirst / settings.sampleRate, otherLast / settings.sampleRate,
                   out / settings.sampleRate,
                   likeAt(out), likeForwards);
    mix(otherFirst, otherLast, span.start - half, out, first, last);
  }

  const int lead = static_cast<int>(settings.sampleRate * kVoiceWindowSeconds);
  for (const auto &span : spans)
  {
    if (span.kind != SourceKind::Noise)
      continue;
    const int otherLast = std::min(runLast, span.end + half);
    // The recording's own waveform, spliced (BreathSplice.h), while the span
    // is shortened no further than breathSpliceMostRatio (longer: however
    // far, rule 43); past that, or where the span cannot hold its splices,
    // its noise made again.
    // Spliced, it takes over through the quiet before it (breathLeadIn).
    int in = breathLeadIn(source, sourceSamples, inputAt, span.start, span.end, runFirst, lead,
                          fade, settings.sampleRate);
    int otherFirst = std::max(runFirst, in);
    if (otherLast <= otherFirst || otherLast <= first || otherFirst >= last)
      continue;
    other.assign(static_cast<size_t>(otherLast - otherFirst), 0.0f);
    // Its ratio is the breath's own: the quiet before it plays at rate 1.
    const int bodyFrom = std::max(otherFirst, span.start);
    const double sourceLength = inputAt(static_cast<double>(otherLast)) -
                                inputAt(static_cast<double>(bodyFrom));
    const double ratio = sourceLength > 0.0 ? (otherLast - bodyFrom) / sourceLength : 0.0;
    const double most = settings.breathSpliceMostRatio;
    bool spliced = false;
    if (most >= 1.0 && ratio > 0.0 && ratio >= 1.0 / most - 1.0e-6)
    {
      BreathSpliceSettings splice;
      splice.sampleRate = settings.sampleRate;
      splice.bodyFirst = span.start;
      splice.bodyLast = span.end;
      // The quiet taken over before the breath plays at rate 1 and meets
      // the map where the breath starts: what the breath starts with stays
      // where the map puts it (at the map's own rate through the quiet, a
      // "k" at 1.23x came 9 ms early).
      const double startsAt = inputAt(static_cast<double>(span.start));
      const auto leadInAt = [&inputAt, &span, startsAt](double timeline)
      {
        return timeline < span.start ? startsAt - (span.start - timeline) : inputAt(timeline);
      };
      spliced = breathSplice(source, sourceSamples, leadInAt, otherFirst, otherLast,
                             other.data(), splice) >= 0;
    }
    if (!spliced)
    {
      // Made again, the noise keeps to the breath: the quiet before it is
      // the voice's.
      in = span.start - half;
      otherFirst = std::max(runFirst, in);
      if (otherLast <= otherFirst || otherLast <= first || otherFirst >= last)
        continue;
      other.assign(static_cast<size_t>(otherLast - otherFirst), 0.0f);
      NoiseStretchSettings noise;
      noise.sampleRate = settings.sampleRate;
      // By where the breath starts in the recording: the same breath is the
      // same noise whatever else the map moves, and on every channel.
      noise.seed = static_cast<std::uint32_t>(settings.seed) ^
                   (static_cast<std::uint32_t>(span.sourceFrame) * 2654435761u);
      // From the breath alone (NoiseStretch.h).
      noise.sourceFrom = std::llround(inputAt(static_cast<double>(span.start)));
      noise.sourceTo = std::llround(inputAt(static_cast<double>(span.end)));
      noiseStretch(source, sourceSamples, inputAt, otherFirst, otherLast, other.data(), noise);
    }
    if (std::getenv("PITCHNET_WARP_LOG") != nullptr)
      std::fprintf(stderr, "WARP noise %.3f to %.3f at %.3fx %s\n", span.start / settings.sampleRate,
                   span.end / settings.sampleRate, ratio, spliced ? "spliced" : "made again");
    mix(otherFirst, otherLast, in, span.end - half, runFirst, runLast);
  }
}
// Where the recording is silent: kQuietFrames frames or more in a row each
// below kQuietDb RMS (map frames of `hop` samples). Source samples [a, b),
// in order. The silences are the recording's own, so a block boundary stays
// where it is whatever is edited.
constexpr double kQuietDb = -60.0;
constexpr int kQuietFrames = 5;          // about 58 ms
constexpr double kShortestBlockSeconds = 0.5;
// No block longer than this (of the recording) for want of a silence: a
// drag renders its block again, and 51 s of a song with no silence in it
// took 0.9 s after every drag (少女レイ in Cubase, 2026-12-08; the user,
// "cubase 裡面的 audio warp 就沒這問題", chose to cut at the quietest place,
// "甲：最安靜處也切塊").
constexpr double kLongestBlockSeconds = 5.0;
constexpr double kMapReachSeconds = 0.25;
constexpr size_t kMostBlockThreads = 4; // each block's consistency rounds run on threads of their own

std::vector<QuietStretch> quietStretches(const float *source, int sourceSamples, double hop,
                                         double sampleRate)
{
  const double limit = std::pow(10.0, kQuietDb / 10.0); // mean square
  const int frames = static_cast<int>(sourceSamples / hop);
  std::vector<double> level(static_cast<size_t>(std::max(0, frames)), 0.0);
  for (int f = 0; f < frames; ++f)
  {
    const int a = static_cast<int>(std::llround(f * hop));
    const int b = std::min(sourceSamples, static_cast<int>(std::llround((f + 1) * hop)));
    double energy = 0.0;
    for (int i = a; i < b; ++i)
      energy += static_cast<double>(source[i]) * source[i];
    level[static_cast<size_t>(f)] = b > a ? energy / (b - a) : 0.0;
  }
  // The silences, in frames.
  std::vector<std::pair<int, int>> silent;
  int runStart = -1;
  for (int f = 0; f <= frames; ++f)
  {
    const bool quiet = f < frames && level[static_cast<size_t>(f)] < limit;
    if (quiet && runStart < 0)
      runStart = f;
    if (!quiet && runStart >= 0)
    {
      if (f - runStart >= kQuietFrames)
        silent.push_back({runStart, f});
      runStart = -1;
    }
  }
  // Between two silences (or the ends) further apart than the longest
  // block: cut in as many parts as that takes, each cut the quietest
  // kQuietFrames frames within a quarter of the longest block of where an
  // even split puts it. Found from the recording alone, as the silences.
  const int longest = std::max(4 * kQuietFrames,
                               static_cast<int>(kLongestBlockSeconds * sampleRate / hop));
  std::vector<QuietStretch> stretches;
  int gapStart = 0;
  const auto cutLoud = [&](int from, int to)
  {
    const int length = to - from;
    if (length <= longest)
      return;
    const int parts = (length + longest - 1) / longest;
    int earliest = from;
    for (int i = 1; i < parts; ++i)
    {
      const int aim = from + static_cast<int>(static_cast<long long>(length) * i / parts);
      const int a = std::max(earliest, aim - longest / 4);
      const int b = std::min(to - kQuietFrames, aim + longest / 4);
      int best = -1;
      double bestEnergy = 0.0;
      for (int f = a; f <= b; ++f)
      {
        double energy = 0.0;
        for (int k = 0; k < kQuietFrames; ++k)
          energy += level[static_cast<size_t>(f + k)];
        if (best < 0 || energy < bestEnergy)
        {
          best = f;
          bestEnergy = energy;
        }
      }
      if (best < 0)
        continue;
      stretches.push_back({best * hop, (best + kQuietFrames) * hop, true});
      earliest = best + kQuietFrames;
    }
  };
  for (const auto &[a, b] : silent)
  {
    cutLoud(gapStart, a);
    stretches.push_back({a * hop, b * hop, false});
    gapStart = b;
  }
  cutLoud(gapStart, frames);
  return stretches;
}

// What a cached run must match: the hash of the recording (LaneHash.h).
std::uint64_t hashOf(const float *source, int sourceSamples) { return lanehash::of(source, sourceSamples); }

std::vector<double> fingerprint(const WarpedSourceSettings &s)
{
  return {s.sampleRate,      s.hopSize,          s.padSeconds,
          s.handOverSeconds, s.fadeSeconds,      static_cast<double>(s.seed),
          s.kindFadeSeconds, s.kindReachSeconds, static_cast<double>(s.consistencyRounds),
          s.breathSpliceMostRatio};
}

// The map's points whose segments reach into timeline samples [from, to).
std::vector<Anchor> anchorsAround(const std::vector<Anchor> &points, double hop, int from, int to)
{
  std::vector<Anchor> around;
  for (size_t i = 0; i + 1 < points.size(); ++i)
  {
    const double a = points[i].destination * hop, b = points[i + 1].destination * hop;
    if (b < from || a > to)
      continue;
    if (around.empty() || around.back() != points[i])
      around.push_back(points[i]);
    around.push_back(points[i + 1]);
  }
  return around;
}
} // namespace

std::vector<StretchedRun> renderWarpedSource(const float *source,
                                             int sourceSamples,
                                             const WarpMap &map,
                                             float *output, int outputSamples,
                                             const WarpedSourceSettings &settings)
{
  std::vector<StretchedRun> runs;
  if (output == nullptr || outputSamples <= 0)
    return runs;
  std::fill(output, output + outputSamples, 0.0f);
  if (source == nullptr || sourceSamples <= 0)
    return runs;

  const double hop = settings.hopSize;
  const auto inputAt = [&](double timelineSample)
  { return map.sourceAt(timelineSample / hop) * hop; };
  const auto toSample = [&](double frame)
  {
    return std::clamp(static_cast<int>(std::llround(frame * hop)), 0,
                      outputSamples);
  };

  // 1. Every unstretched segment: the recording, moved.
  const auto points = map.points();
  std::vector<Segment> segments;
  for (size_t i = 0; i + 1 < points.size(); ++i)
  {
    const auto &a = points[i];
    const auto &b = points[i + 1];
    Segment segment{toSample(a.destination), toSample(b.destination),
                    std::abs(WarpMap::segmentRatio(a, b) - 1.0) >
                        kUnityTolerance};
    if (i + 2 == points.size())
      segment.end = outputSamples; // the track's tail, past the last frame
    if (segment.end <= segment.start)
      continue;
    segments.push_back(segment);
    if (segment.stretched)
      continue;
    const long long offset =
        std::llround((a.destination - a.source) * hop);
    for (int sample = segment.start; sample < segment.end; ++sample)
    {
      const long long from = sample - offset;
      if (from >= 0 && from < sourceSamples)
        output[sample] = source[static_cast<size_t>(from)];
    }
  }

  // 2. Stretched runs. Unstretched stretches too short to hold both hand-
  // overs stay inside the run.
  const int pad = std::max(1, static_cast<int>(settings.padSeconds *
                                               settings.sampleRate));
  const int fade = std::max(1, static_cast<int>(settings.fadeSeconds *
                                                settings.sampleRate));
  std::vector<StretchedRun> cores;
  for (const auto &segment : segments)
  {
    if (!segment.stretched)
      continue;
    if (!cores.empty() && segment.start - cores.back().endSample < 2 * pad + fade)
      cores.back().endSample = segment.end;
    else
      cores.push_back({segment.start, segment.end});
  }

  const int reach = std::max(pad, static_cast<int>(settings.handOverSeconds *
                                                   settings.sampleRate));
  // The runs of the last render, where nothing they are made from changed.
  std::unique_lock<std::mutex> cacheLock;
  std::vector<RunCache::Entry> kept;
  // A block reads the map a little past its ends: signalsmith feeds itself
  // its output latency plus a chunk ahead (under 0.1 s at 35 ms windows),
  // the consistency rounds half a frame (under 50 ms), the breath and the
  // fry their window and reach (35 and 40 ms). Its anchors are compared
  // kMapReachSeconds further on each side, more than all of these.
  const int around = static_cast<int>(kMapReachSeconds * settings.sampleRate);
  if (settings.cache != nullptr)
  {
    auto &cache = *settings.cache;
    cacheLock = std::unique_lock<std::mutex>(cache.lock);
    const auto hash = hashOf(source, sourceSamples);
    const auto shape = fingerprint(settings);
    const bool hasKinds = settings.kinds != nullptr && !settings.kinds->empty();
    if (cache.source != hash)
      cache.quietHop = -1.0;
    if (cache.source != hash || cache.settings != shape || cache.hasKinds != hasKinds ||
        (hasKinds && cache.kinds != *settings.kinds))
    {
      cache.entries.clear();
      cache.fills.clear();
    }
    cache.fills.turn(); // the last render's become the ones looked up
    cache.source = hash;
    cache.settings = shape;
    cache.hasKinds = hasKinds;
    cache.kinds = hasKinds ? *settings.kinds : std::vector<std::uint8_t>();
    cache.reused = 0;
    cache.rendered = 0;
  }
  std::vector<QuietStretch> quiet;
  if (settings.cache != nullptr && settings.cache->quietHop == hop)
    quiet = settings.cache->quiet;
  else
  {
    quiet = quietStretches(source, sourceSamples, hop, settings.sampleRate);
    if (settings.cache != nullptr)
    {
      settings.cache->quiet = quiet;
      settings.cache->quietHop = hop;
    }
  }
  // Every run's blocks are looked up first, and the ones to render are then
  // rendered together, side by side: how much is left is known from the
  // start (settings.progress), and the threads stay busy across runs.
  struct Cut
  {
    int from = 0, to = 0; // timeline samples of the silence
    bool loud = false;    // not silent: the blocks meet within it (QuietStretch)
    int fadeFrom = 0, fadeTo = 0; // where the next block takes over
  };
  struct Plan
  {
    int first = 0, last = 0;
    std::vector<Cut> cuts;
    std::vector<RunCache::Entry> keys;
    std::vector<std::vector<float>> blocks;
    std::vector<KindSpan> spans; // the breath and the fry of the whole run
  };
  std::vector<Plan> plans(cores.size());
  std::vector<std::pair<size_t, size_t>> missing; // (run, block)
  for (size_t c = 0; c < cores.size(); ++c)
  {
    const auto &core = cores[c];
    auto &plan = plans[c];
    // Up to `reach` into the unstretched audio, but at most halfway to the
    // neighbouring run, so two runs never hand over in the same place.
    int first = std::max(0, core.startSample - reach);
    int last = std::min(outputSamples, core.endSample + reach);
    if (c > 0)
      first = std::max(first, (cores[c - 1].endSample + core.startSample) / 2);
    if (c + 1 < cores.size())
      last = std::min(last, (core.endSample + cores[c + 1].startSample) / 2);
    plan.first = first;
    plan.last = last;
    const int lead = static_cast<int>(settings.sampleRate * kVoiceWindowSeconds);
    if (settings.kinds != nullptr && !settings.kinds->empty())
    {
      plan.spans = kindSpans(map, hop, *settings.kinds, segments, core.startSample, core.endSample);
      extendBreathPastTheAnchors(plan.spans, map, hop, *settings.kinds, core.startSample,
                                 core.endSample, first, last, lead);
    }
    // The run in blocks that meet in the recording's silences (quietStretches):
    // each block is stretched on its own, so an edit changes only the block
    // it is in - signalsmith carries its state on to the next silence, and
    // no further - and a block nothing changed in is taken from the cache.
    // Neighbouring blocks both render the silence between them and cross
    // over through it.
    auto &cuts = plan.cuts;
    {
      const int shortest = static_cast<int>(kShortestBlockSeconds * settings.sampleRate);
      int blockStart = first;
      for (const auto &stretch : quiet)
      {
        const int from = static_cast<int>(std::llround(map.destinationAt(stretch.from / hop) * hop));
        const int to = static_cast<int>(std::llround(map.destinationAt(stretch.to / hop) * hop));
        if (to <= from || from - blockStart < shortest || last - to < shortest)
          continue;
        cuts.push_back({from, to, stretch.loud, from, to});
        blockStart = to;
      }
    }
    // Each block: from the cache where nothing it is made from changed;
    // the others rendered below.
    const size_t blockCount = cuts.size() + 1;
    plan.keys.resize(blockCount);
    plan.blocks.resize(blockCount);
    for (size_t k = 0; k < blockCount; ++k)
    {
      auto &key = plan.keys[k];
      key.first = k == 0 ? first : cuts[k - 1].from;
      key.last = k == cuts.size() ? last : cuts[k].to;
      key.coreStart = std::max(core.startSample, key.first);
      key.coreEnd = std::min(core.endSample, key.last);
      // A breath a block has a share of is made whole (layKindsOver): the
      // block is made from the map as far as the breath goes.
      int reachFrom = key.first, reachTo = key.last;
      const int kindFade = static_cast<int>(settings.kindFadeSeconds * settings.sampleRate);
      for (const auto &span : plan.spans)
        if (span.kind == SourceKind::Noise && span.end + kindFade > key.first &&
            span.start - lead - kindFade < key.last)
        {
          reachFrom = std::min(reachFrom, span.start - lead - kindFade);
          reachTo = std::max(reachTo, span.end + kindFade);
        }
      key.anchors = anchorsAround(points, hop, reachFrom - around, reachTo + around);
      key.mapEmpty = map.anchors().empty();
      key.length = map.length();
      const RunCache::Entry *found = nullptr;
      if (settings.cache != nullptr)
        for (const auto &entry : settings.cache->entries)
          if (entry.first == key.first && entry.last == key.last &&
              entry.coreStart == key.coreStart && entry.coreEnd == key.coreEnd &&
              entry.mapEmpty == key.mapEmpty && entry.length == key.length &&
              entry.anchors == key.anchors)
          {
            found = &entry;
            break;
          }
      if (found != nullptr)
      {
        plan.blocks[k] = found->rendered;
        ++settings.cache->reused;
      }
      else
        missing.push_back({c, k});
    }
  }
  {
    // How far: each block by its length, and within a block its rounds
    // (StretchConsistency.h, most of a block's time: 77 - 128 ms of 83 - 161
    // on the simulated project, 2026-12-07) between the stretch before them
    // (the first kBefore of it) and the breath and fry after them (the last
    // kAfter). Told when it has moved on by a hundredth, and at the end.
    constexpr double kBefore = 0.05, kAfter = 0.05;
    double total = 0.0, lastTold = 0.0;
    size_t finished = 0; // blocks done: all of them is 1, whatever the sum rounds to
    for (const auto &[c, k] : missing)
      total += plans[c].keys[k].last - plans[c].keys[k].first;
    std::vector<double> partial(missing.size(), 0.0); // each block's share done, 0 to 1
    double partialSum = 0.0;
    std::mutex progressLock;
    const auto tell = [&](size_t i, double share) {
      if (settings.progress == nullptr || !*settings.progress)
        return;
      const std::lock_guard<std::mutex> hold(progressLock);
      const double length = plans[missing[i].first].keys[missing[i].second].last -
                            plans[missing[i].first].keys[missing[i].second].first;
      partialSum += (share - partial[i]) * length;
      partial[i] = share;
      finished += share >= 1.0 ? 1 : 0;
      const double now = finished == missing.size() ? 1.0 : std::min(1.0, partialSum / total);
      if (now - lastTold < 0.01 && !(now >= 1.0 && lastTold < 1.0))
        return;
      lastTold = now;
      (*settings.progress)(now);
    };
    const auto renderBlock = [&](size_t i) {
      const auto [c, k] = missing[i];
      const auto &key = plans[c].keys[k];
      const int blockFirst = key.first, blockLast = key.last;
      const int coreFrom = key.coreStart, coreTo = key.coreEnd;
      auto &block = plans[c].blocks[k];
      block.assign(static_cast<size_t>(blockLast - blockFirst), 0.0f);
      stretchRange(source, sourceSamples, inputAt, blockFirst, blockLast, block.data(), settings);
      tell(i, kBefore);
      // The voice's level lost where its pitch moves (StretchConsistency.h),
      // before the breath and the fry are laid over it.
      stretchconsistency::restore(block.data(), blockFirst, blockLast - blockFirst, source,
                                  sourceSamples, inputAt, settings.sampleRate,
                                  settings.consistencyRounds, [&tell, i](double rounds) {
                                    tell(i, kBefore + (1.0 - kBefore - kAfter) * rounds);
                                  });
      if (!plans[c].spans.empty() && coreTo > coreFrom)
        layKindsOver(source, sourceSamples, inputAt, plans[c].spans, blockFirst, blockLast, block,
                     settings, plans[c].first, plans[c].last, coreFrom, coreTo);
      tell(i, 1.0);
    };
    if (missing.empty())
    {
      if (settings.progress != nullptr && *settings.progress)
        (*settings.progress)(1.0); // nothing to render: done
    }
    else if (settings.progress != nullptr && *settings.progress)
      (*settings.progress)(0.0);
    std::atomic<size_t> next{0};
    const auto work = [&]() {
      for (size_t i = next++; i < missing.size(); i = next++)
        renderBlock(i);
    };
    const size_t workers = std::min<size_t>(missing.size(), kMostBlockThreads);
    std::vector<std::thread> threads;
    for (size_t t = 1; t < workers; ++t)
      threads.emplace_back(work);
    work();
    for (auto &thread : threads)
      thread.join();
    if (settings.cache != nullptr)
      settings.cache->rendered += static_cast<int>(missing.size());
  }
  std::vector<float> rendered;
  for (size_t c = 0; c < cores.size(); ++c)
  {
    const auto &core = cores[c];
    auto &plan = plans[c];
    const int first = plan.first, last = plan.last;
    auto &cuts = plan.cuts;
    auto &keys = plan.keys;
    auto &blocks = plan.blocks;
    // Where the recording is not silent, two blocks are two renderings of
    // the same sound from different starts, a little apart in phase: a fade
    // across the whole stretch would hear both at once. The next block takes
    // over within fadeSeconds where the two differ least.
    for (size_t k = 0; k < cuts.size(); ++k)
    {
      auto &cut = cuts[k];
      if (!cut.loud)
        continue;
      const int length = std::min(cut.to - cut.from,
                                  std::max(2, static_cast<int>(settings.fadeSeconds * settings.sampleRate)));
      cut.fadeFrom = leastDifferenceWindow(blocks[k].data(), keys[k].first, blocks[k + 1].data(),
                                           keys[k + 1].first, cut.from, cut.to, length, false);
      cut.fadeTo = cut.fadeFrom + length;
      if (std::getenv("PITCHNET_WARP_LOG") != nullptr)
        std::fprintf(stderr, "WARP cut %.3f to %.3f fade %.3f to %.3f\n",
                     cut.from / settings.sampleRate, cut.to / settings.sampleRate,
                     cut.fadeFrom / settings.sampleRate, cut.fadeTo / settings.sampleRate);
    }
    if (settings.cache != nullptr)
      for (size_t k = 0; k < keys.size(); ++k)
      {
        keys[k].rendered = blocks[k];
        kept.push_back(std::move(keys[k])); // its first and last stay for the joins below
      }
    rendered.assign(static_cast<size_t>(last - first), 0.0f);
    for (size_t k = 0; k <= cuts.size(); ++k)
    {
      const int blockFirst = k == 0 ? first : cuts[k - 1].from;
      const int blockLast = k == cuts.size() ? last : cuts[k].to;
      const auto &block = blocks[k];
      const auto add = [&](int from, int to) {
        for (int n = from; n < to; ++n)
        {
          // Through the silence before it, this block comes in as the last
          // one goes.
          const auto into = [n](const Cut &cut) {
            return std::clamp((n - cut.fadeFrom + 0.5) / (cut.fadeTo - cut.fadeFrom), 0.0, 1.0);
          };
          double weight = 1.0;
          if (k > 0 && n < cuts[k - 1].to)
            weight = into(cuts[k - 1]);
          if (k < cuts.size() && n >= cuts[k].from)
            weight = 1.0 - into(cuts[k]);
          rendered[static_cast<size_t>(n - first)] +=
              static_cast<float>(weight * block[static_cast<size_t>(n - blockFirst)]);
        }
      };
      // Between the silences the weight is 1, and a float times 1 is
      // itself: added as it is, in a loop that runs wide (the whole track
      // went through the one above after every drag; the user chose to make
      // it cheaper, 2026-12-07, "做 A3 然後 A1").
      const int plainFrom = std::min(blockLast, k > 0 ? std::max(blockFirst, cuts[k - 1].to) : blockFirst);
      const int plainTo = std::max(plainFrom, k < cuts.size() ? std::min(blockLast, cuts[k].from) : blockLast);
      add(blockFirst, plainFrom);
      {
        float *to = rendered.data() + (plainFrom - first);
        const float *from = block.data() + (plainFrom - blockFirst);
        for (int n = 0; n < plainTo - plainFrom; ++n)
          to[n] += from[n];
      }
      add(plainTo, blockLast);
    }
    // Two blocks stretch the silence each from its own start, so they are
    // not the same there: added, they keep their level only as far as they
    // are alike (levelGain).
    for (size_t k = 0; k < cuts.size(); ++k)
    {
      const int from = cuts[k].fadeFrom, length = cuts[k].fadeTo - cuts[k].fadeFrom;
      const double like = likeness(blocks[k].data(), keys[k].first, blocks[k + 1].data(),
                                   keys[k + 1].first, from, length);
      for (int n = from; n < cuts[k].fadeTo; ++n)
        rendered[static_cast<size_t>(n - first)] = static_cast<float>(
            levelGain((n - from + 0.5) / length, like) * rendered[static_cast<size_t>(n - first)]);
    }

    // What does not stretch: plosives, the gaps a stretched breath leaves,
    // onsets (StretchFill.h). On the run whole, after its blocks: a block
    // from the cache is the block as rendered, and this is found again.
    {
      std::vector<fill::Span> noise;
      for (const auto &span : plan.spans)
        if (span.kind == SourceKind::Noise)
          noise.push_back({span.start, span.end, span.sourceFrame});
      fill::Settings refine;
      refine.sampleRate = settings.sampleRate;
      refine.seed = static_cast<std::uint32_t>(settings.seed);
      const std::function<double(double)> sourceAt = inputAt;
      const std::function<double(double)> timelineAt = [&](double sourceSample)
      { return map.destinationAt(sourceSample / hop) * hop; };
      fill::refineRun(source, sourceSamples, sourceAt, timelineAt, noise, rendered.data(), first, last,
                      core.startSample, core.endSample, refine, nullptr,
                      settings.cache != nullptr ? &settings.cache->fills : nullptr);
    }

    // Where the run takes over from the copy, and hands back to it.
    const bool fadeIn = first > 0;
    const bool fadeOut = last < outputSamples;
    const int inStart =
        fadeIn ? handOverWindow(output, rendered.data(), first, first,
                                core.startSample, fade, true)
               : first;
    const int outStart =
        fadeOut ? handOverWindow(output, rendered.data(), first,
                                 core.endSample, last, fade, false)
                : last;
    const auto likenessAcross = [&](int from)
    {
      const int length = std::min(fade, std::min(last, outputSamples) - from);
      return length > 0
                 ? likeness(output, 0, rendered.data(), first, from, length)
                 : 1.0;
    };
    const double likeIn = fadeIn ? likenessAcross(inStart) : 1.0;
    const double likeOut = fadeOut ? likenessAcross(outStart) : 1.0;
    const int writeEnd = std::min(outputSamples, fadeOut ? outStart + fade : last);
    // Between the fades the run is written whole (amount 1: the copy plus
    // the difference, as below), in a loop that runs wide.
    const int wholeFrom = std::min(writeEnd, fadeIn ? std::max(inStart, inStart + fade) : inStart);
    const int wholeTo = std::max(wholeFrom, std::min(writeEnd, fadeOut ? outStart : writeEnd));
    {
      float *to = output + wholeFrom;
      const float *from = rendered.data() + (wholeFrom - first);
      for (int n = 0; n < wholeTo - wholeFrom; ++n)
        to[n] += from[n] - to[n];
    }
    for (int sample = inStart; sample < writeEnd; ++sample)
    {
      if (sample == wholeFrom && wholeTo > wholeFrom)
      {
        sample = wholeTo - 1;
        continue;
      }
      float amount = 1.0f;
      double like = 1.0;
      if (fadeIn && sample < inStart + fade)
      {
        amount = static_cast<float>(sample - inStart + 1) /
                 static_cast<float>(fade + 1);
        like = likeIn;
      }
      if (fadeOut && sample >= outStart)
      {
        const float down = static_cast<float>(outStart + fade - sample) /
                           static_cast<float>(fade + 1);
        if (down < amount)
          like = likeOut;
        amount = std::min(amount, down);
      }
      const float stretched = rendered[static_cast<size_t>(sample - first)];
      output[sample] += amount * (stretched - output[sample]);
      if (amount < 1.0f)
        output[sample] = static_cast<float>(levelGain(amount, like) * output[sample]);
    }
    runs.push_back({first, last});
  }
  if (settings.cache != nullptr)
    settings.cache->entries = std::move(kept);
  return runs;
}
} // namespace warp
