#pragma once

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>
#include <vector>

/**
 * Every handover between the render and the recording, measured.
 *
 * What a pass writes is, sample by sample, share x render + (1 - share) x
 * recording. Wherever the share is strictly between 0 and 1 the two are
 * heard together, whatever made it so - the ramp of the blend mask at an
 * unvoiced run, a breath or a sibilant kept as recorded, a note put back,
 * vocal fry kept, a Rubber Band note. Such a stretch is a handover, and it
 * is sound only if the two are the same sound there:
 *
 *  - in a voice, in phase: the two crossfade without a dip only if they
 *    agree sample by sample (their correlation, weighted by how much both
 *    are heard). A render a third of a period off the recording lost 2 dB
 *    and showed as a seam in the spectrogram (六等星 stretched 1.40x, every
 *    note lowered 0.1, at 78.54 s; the user, 2026-12-13).
 *  - as loud, band by band: a render that already sings under a recording
 *    that does not yet is heard before the recording's own onset.
 *
 * The rules that place each kind of handover were written one at a time,
 * each from what was heard go wrong; this measures the result of all of
 * them the same way, so that a handover no rule foresaw is still seen
 * (docs/spec/synthesis.md, "每個交接點自動核對").
 */
namespace handover
{
/** A stretch [from, to) where both the render and the recording are heard. */
struct Span
{
  int from = 0;
  int to = 0;
  bool renderComesIn = false; // the share rises across it
};

/**
 * The stretches of `share` strictly between 0 and 1 (by `edge` at either
 * end), each from where it leaves one end to where it reaches the other. A
 * stretch that comes back to the end it left (a dip in the middle of the
 * render) is two handovers, split at its extreme.
 */
inline std::vector<Span> spans(const std::vector<float> &share, int from, int to, float edge = 0.02f)
{
  std::vector<Span> found;
  from = std::max(0, from);
  to = std::min(to, static_cast<int>(share.size()));
  int i = from;
  while (i < to)
  {
    const float s = share[static_cast<size_t>(i)];
    if (s <= edge || s >= 1.0f - edge)
    {
      ++i;
      continue;
    }
    int end = i;
    while (end < to && share[static_cast<size_t>(end)] > edge &&
           share[static_cast<size_t>(end)] < 1.0f - edge)
      ++end;
    const float before = i > from ? share[static_cast<size_t>(i - 1)] : s;
    const float after = end < to ? share[static_cast<size_t>(end)] : share[static_cast<size_t>(end - 1)];
    const bool startsLow = before <= 0.5f, endsLow = after <= 0.5f;
    if (startsLow != endsLow)
    {
      found.push_back({i, end, startsLow});
    }
    else
    {
      // Out and back: split where it is furthest from the end it left.
      int extreme = i;
      for (int k = i; k < end; ++k)
        if (startsLow ? share[static_cast<size_t>(k)] > share[static_cast<size_t>(extreme)]
                      : share[static_cast<size_t>(k)] < share[static_cast<size_t>(extreme)])
          extreme = k;
      if (extreme > i)
        found.push_back({i, extreme, startsLow});
      if (end > extreme)
        found.push_back({extreme, end, !startsLow});
    }
    i = end;
  }
  return found;
}

/** What a handover measures. Levels in dB (mean square), 0 dB = full scale. */
struct Measure
{
  double agreement = 0.0;   // correlation of the two as they are, -1 to 1
  double best = 0.0;        // the highest with the render shifted up to maxLag either way
  int bestLag = 0;          // the shift that gives it (render sample n taken from n - lag)
  double renderDb = -200.0, recordedDb = -200.0;       // all of each
  double renderLowDb = -200.0, recordedLowDb = -200.0; // under about 1 kHz
  double renderPeriodic = 0.0, recordedPeriodic = 0.0; // 0 to 1: how like itself one period on
  double renderPeriod = 0.0, recordedPeriod = 0.0;     // that period, samples
};

namespace detail
{
inline double decibels(double meanSquare) { return 10.0 * std::log10(meanSquare + 1.0e-20); }

/** How like itself `x` is one period on, around `centre`, and that period. */
inline std::pair<double, double> periodic(const float *x, int total, int centre, int sampleRate)
{
  const int shortest = std::max(2, sampleRate / 600), longest = sampleRate / 70;
  const int window = std::max(2 * shortest, sampleRate / 50); // 20 ms
  const int first = centre - window / 2;
  if (first < 0 || first + window + longest >= total)
    return {0.0, 0.0};
  double own = 1.0e-20;
  for (int i = 0; i < window; ++i)
    own += static_cast<double>(x[first + i]) * x[first + i];
  if (own < window * 1.0e-9)
    return {0.0, 0.0};
  double best = 0.0;
  int at = 0;
  std::vector<double> scores(static_cast<size_t>(longest + 1), 0.0);
  for (int lag = shortest; lag <= longest; ++lag)
  {
    double both = 0.0, theirs = 1.0e-20;
    for (int i = 0; i < window; ++i)
    {
      both += static_cast<double>(x[first + i]) * x[first + i + lag];
      theirs += static_cast<double>(x[first + i + lag]) * x[first + i + lag];
    }
    scores[static_cast<size_t>(lag)] = both / std::sqrt(own * theirs);
    if (scores[static_cast<size_t>(lag)] > best)
    {
      best = scores[static_cast<size_t>(lag)];
      at = lag;
    }
  }
  // The shortest period nearly as good: twice a period is as like itself.
  for (int lag = shortest + 1; lag < at; ++lag)
    if (scores[static_cast<size_t>(lag)] >= best - 0.03 &&
        scores[static_cast<size_t>(lag)] >= scores[static_cast<size_t>(lag - 1)] &&
        scores[static_cast<size_t>(lag)] >= scores[static_cast<size_t>(lag + 1)])
    {
      at = lag;
      break;
    }
  return {best, static_cast<double>(at)};
}

/** The mean square of `x` over [from, to) under about 1 kHz (two running means). */
inline double lowMeanSquare(const float *x, int total, int from, int to, int sampleRate)
{
  const int box = std::max(1, sampleRate / 1000);
  const int first = std::max(0, from - 2 * box), last = std::min(total, to + 2 * box);
  if (last - first <= 2 * box)
    return 0.0;
  std::vector<double> once(static_cast<size_t>(last - first), 0.0), twice(once.size(), 0.0);
  double sum = 0.0;
  for (int i = first; i < last; ++i)
  {
    sum += x[i];
    if (i - box >= first)
      sum -= x[i - box];
    once[static_cast<size_t>(i - first)] = sum / box;
  }
  sum = 0.0;
  for (size_t i = 0; i < once.size(); ++i)
  {
    sum += once[i];
    if (i >= static_cast<size_t>(box))
      sum -= once[i - static_cast<size_t>(box)];
    twice[i] = sum / box;
  }
  // `twice` lags by one box.
  double energy = 0.0;
  int count = 0;
  for (int i = from; i < to; ++i)
  {
    const int k = i + box - first;
    if (k < 0 || k >= static_cast<int>(twice.size()))
      continue;
    energy += twice[static_cast<size_t>(k)] * twice[static_cast<size_t>(k)];
    ++count;
  }
  return count > 0 ? energy / count : 0.0;
}
} // namespace detail

/**
 * The correlation of the render (shifted by `lag`) with the recording over
 * `span`, each sample weighted by how much both are heard there. With
 * `moved`, as if the handover lay that many samples later (its shares with
 * it).
 */
inline double agreement(const float *render, const float *recorded, const std::vector<float> &share,
                        int total, const Span &span, int lag, int moved = 0)
{
  double both = 0.0, theirs = 1.0e-20, ours = 1.0e-20;
  for (int k = span.from; k < span.to; ++k)
  {
    const int i = k + moved;
    const int n = i - lag;
    if (i < 0 || i >= total || n < 0 || n >= total)
      continue;
    const double s = share[static_cast<size_t>(k)];
    const double weight = 4.0 * s * (1.0 - s);
    const double a = recorded[i], b = render[n];
    both += weight * a * b;
    theirs += weight * a * a;
    ours += weight * b * b;
  }
  return both / std::sqrt(theirs * ours);
}

/**
 * How far either way a handover's shift is looked for: three quarters of
 * the render's own period where it is a voice (`alike` at least
 * kVoiceAlike) - one of the shifts that agree lies within it, also where the
 * voice is changing and the nearest one is not quite half a period off -
 * and `most` where it is not: fry has no one period, and its pulses are
 * matched where they are (by the recording's period instead, 六等星's "wo"
 * at 79.76 s agreed 0.59 at best; over all the render reaches, 0.78). The
 * shift moves the render's onsets with it: up to `most`, 7 ms.
 */
constexpr double kVoiceAlike = 0.5;

inline int reach(double alike, double period, int least, int most)
{
  return alike >= kVoiceAlike && period > 0.0
             ? std::clamp(static_cast<int>(std::ceil(0.75 * period)) + 2, least, most)
             : most;
}

inline Measure measure(const float *render, const float *recorded, const std::vector<float> &share,
                       int total, const Span &span, int sampleRate, int maxLag, int moved = 0)
{
  Measure m;
  m.agreement = agreement(render, recorded, share, total, span, 0, moved);
  m.best = m.agreement;
  const int centre = (span.from + span.to) / 2 + moved;
  std::tie(m.renderPeriodic, m.renderPeriod) = detail::periodic(render, total, centre, sampleRate);
  std::tie(m.recordedPeriodic, m.recordedPeriod) = detail::periodic(recorded, total, centre, sampleRate);
  maxLag = std::min(maxLag, reach(m.renderPeriodic, m.renderPeriod, 0, maxLag));
  for (int lag = -maxLag; lag <= maxLag; ++lag)
  {
    const double score = agreement(render, recorded, share, total, span, lag, moved);
    if (score > m.best + 1.0e-9)
    {
      m.best = score;
      m.bestLag = lag;
    }
  }
  // Levels over the handover, and no less than 12 ms: a shorter stretch of
  // a voice holds a pulse or misses one.
  const int half = std::max((span.to - span.from) / 2, sampleRate * 6 / 1000);
  const int from = std::max(0, centre - half), to = std::min(total, centre + half);
  double renderEnergy = 0.0, recordedEnergy = 0.0;
  for (int i = from; i < to; ++i)
  {
    renderEnergy += static_cast<double>(render[i]) * render[i];
    recordedEnergy += static_cast<double>(recorded[i]) * recorded[i];
  }
  const int length = std::max(1, to - from);
  m.renderDb = detail::decibels(renderEnergy / length);
  m.recordedDb = detail::decibels(recordedEnergy / length);
  m.renderLowDb = detail::decibels(detail::lowMeanSquare(render, total, from, to, sampleRate));
  m.recordedLowDb = detail::decibels(detail::lowMeanSquare(recorded, total, from, to, sampleRate));
  return m;
}
/**
 * What is wrong with a handover as measured, if anything.
 *
 * Out of level: under 1 kHz one of the two is heard (kHeardDb) and they
 * differ by more than kSameSoundDb - one has a voice the other has not yet,
 * or has no more. Out of phase: a voice on one side at least (like itself a
 * period on, kVoiceAlike), the two alike at some shift within reach
 * (kAlignable: the same voice), and as they are mixed they agree less than
 * kInPhase and less by kToGain than they could - a crossfade of the two
 * dips (a tone 60 degrees apart agrees 0.5 and dips by 1.2 dB; opposite,
 * to nothing).
 */
constexpr double kSameSoundDb = 6.0;
constexpr double kHeardDb = -66.0;
constexpr double kAlignable = 0.6;
constexpr double kInPhase = 0.5;
constexpr double kToGain = 0.2;

struct Verdict
{
  bool outOfLevel = false;
  bool outOfPhase = false;
  bool ok() const { return !outOfLevel && !outOfPhase; }
};

/** Both of them heard: where the quieter is under kHeardDb a notch between
 *  the two is not, and nothing is lined up for it. */
inline bool bothHeard(const Measure &m) { return std::min(m.renderDb, m.recordedDb) >= kHeardDb; }

inline Verdict verdict(const Measure &m)
{
  Verdict v;
  v.outOfLevel = std::max(m.renderLowDb, m.recordedLowDb) >= kHeardDb &&
                 std::abs(m.renderLowDb - m.recordedLowDb) > kSameSoundDb;
  v.outOfPhase = std::max(m.renderPeriodic, m.recordedPeriodic) >= kVoiceAlike &&
                 bothHeard(m) && m.best >= kAlignable && m.agreement < kInPhase &&
                 m.best - m.agreement >= kToGain;
  return v;
}

/**
 * Where the render lines up with what it meets at a handover: the shift (the
 * render read `lag` samples earlier) and the angle (its phase turned,
 * SpliceAlignment.h) at which it agrees best with `against` over
 * [centre - half, centre + half), each sample weighted as the crossfade
 * there mixes the two.
 *
 * The shift is searched in whole samples within [lagLow, lagHigh] and the
 * angle is the best one for each shift, taken at the turn nearest
 * `nearAngle` and held within [angleLow, angleHigh]. Of the shifts that
 * agree within `asGood` of the best, the one nearest `nearLag` is taken: in
 * a voice every period further is as good, and the nearest costs the least
 * glide. `score` is the agreement there, -1 to 1 (0 where either is silent):
 * twice what the two have in common over what they hold together, so a
 * shift at which one is louder than the other scores less than one at which
 * they are as loud (`levelBlind`: the correlation alone, as it was up to
 * SYNTH_RULES 11).
 */
struct Fit
{
  double lag = 0.0;
  double angle = 0.0;
  double score = 0.0;
};

inline Fit fit(const float *against, const float *render, const float *renderHilbert, int total,
               int centre, int half, double lagLow, double lagHigh, double angleLow, double angleHigh,
               double nearLag, double nearAngle, double asGood, bool levelBlind = false)
{
  Fit none;
  none.lag = std::clamp(nearLag, lagLow, lagHigh);
  none.angle = std::clamp(nearAngle, angleLow, angleHigh);
  const int first = centre - half, last = centre + half;
  if (against == nullptr || render == nullptr || renderHilbert == nullptr || half <= 0 ||
      first < 0 || last > total || lagLow > lagHigh)
    return none;
  constexpr double kTurn = 6.283185307179586;
  std::vector<double> weight(static_cast<size_t>(2 * half));
  double theirs = 0.0;
  for (int i = first; i < last; ++i)
  {
    const double x = (static_cast<double>(i - first) + 0.5) / (2 * half);
    const double blend = x * x * (3.0 - 2.0 * x);
    weight[static_cast<size_t>(i - first)] = 4.0 * blend * (1.0 - blend);
    theirs += weight[static_cast<size_t>(i - first)] * against[i] * against[i];
  }
  if (theirs < 1.0e-14)
    return none;
  int from = static_cast<int>(std::ceil(lagLow)), to = static_cast<int>(std::floor(lagHigh));
  if (from > to) // less than a sample of room: the nearest whole one stands for it
    from = to = static_cast<int>(std::lround(none.lag));
  std::vector<Fit> all;
  double best = -2.0;
  for (int lag = from; lag <= to; ++lag)
  {
    if (first - lag < 0 || last - lag > total)
      continue;
    double a = 0.0, b = 0.0, ours = 0.0;
    for (int i = first; i < last; ++i)
    {
      const double w = weight[static_cast<size_t>(i - first)];
      const double x = render[i - lag];
      a += w * x * against[i];
      b += w * static_cast<double>(renderHilbert[i - lag]) * against[i];
      ours += w * x * x;
    }
    if (ours < 1.0e-14)
      continue;
    double angle = std::atan2(b, a);
    angle += kTurn * std::round((nearAngle - angle) / kTurn);
    angle = std::clamp(angle, angleLow, angleHigh);
    Fit one;
    one.lag = std::clamp(static_cast<double>(lag), lagLow, lagHigh);
    one.angle = angle;
    // As the two would mix, levels and all: 1 only where they line up and
    // are as loud. By the correlation alone a vowel coming in lined up as
    // well two periods early, where it was 10 dB louder than the recording
    // it met (晚餐歌 at 142.37 s, once a burst's end was a handover too).
    one.score = levelBlind ? (a * std::cos(angle) + b * std::sin(angle)) / std::sqrt(theirs * ours)
                           : 2.0 * (a * std::cos(angle) + b * std::sin(angle)) / (theirs + ours);
    best = std::max(best, one.score);
    all.push_back(one);
  }
  if (all.empty())
    return none;
  // Of those as good as the best, the peak nearest `nearLag`: walk from the
  // nearest such shift up to the top of its own peak.
  size_t pick = all.size();
  for (size_t k = 0; k < all.size(); ++k)
    if (all[k].score >= best - asGood &&
        (pick == all.size() || std::abs(all[k].lag - nearLag) < std::abs(all[pick].lag - nearLag)))
      pick = k;
  while (pick + 1 < all.size() && all[pick + 1].score > all[pick].score)
    ++pick;
  while (pick > 0 && all[pick - 1].score > all[pick].score)
    --pick;
  return all[pick];
}
} // namespace handover
