#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

/**
 * A burst plays as the warp layer lays it out, from top to bottom.
 *
 * Above the track's crossover an edited note is the recording
 * (HighBandRestore.h), sample for sample where the layer plays it; below it,
 * the vocoder's render. A vowel survives that: its harmonics have no instant
 * to disagree about. A plosive's burst is one instant, and the vocoder puts
 * its own a millisecond or six from the recording's - a consonant that is
 * one line from top to bottom in the recording came out in two pieces that
 * do not meet (the user, 2026-12-13, 少女レイ 1.40x raised 0.1: "短子音被分頻
 * 點切割後上下落點不一致"; 87 of the song's 164 sharp onsets were more than
 * 0.5 ms apart, up to 10 ms; unstretched as well).
 *
 * A burst has no pitch, so there is nothing in it for a pitch edit to move:
 * for as long as it lasts the render gives way to the recording below the
 * crossover too. Found in what plays, not in the analysis (whose frames are
 * 12 ms and are read through the map): where the sound above kVoiceTopHz
 * rises kRiseDb within kRiseSeconds, and from there for as long as it is not
 * like itself one period on or back - until the vowel is there - and back
 * through the closure before it (up to kClosureSeconds), where the vocoder's
 * own burst may stand early. Under a
 * burst a voice may go on (a "b", a "d", a closure still voiced): then only
 * what lies above kVoiceTopHz is the recording's and the voice under it
 * stays the render's, moved with the edit.
 *
 * Tried first and dropped: keeping the recording through everything
 * unvoiced, by the blend mask. A burst after a voiced closure was not found
 * (its frames are voiced), the fades inside each run ate the burst's first
 * 2 ms, and 240 more handovers came with it (少女レイ: 87 onsets apart -> 58).
 */
namespace burstkeep
{
constexpr double kVoiceTopHz = 1000.0;   // a closure's voice lies under this
constexpr double kRiseDb = 12.0;
constexpr double kRiseSeconds = 0.003;
constexpr double kStepSeconds = 0.0005;
constexpr double kPitchedAlike = 0.5;
constexpr double kHeardMeanSquare = 1.0e-7; // -70 dB
constexpr double kPitchedForSeconds = 0.003;
constexpr double kLongestSeconds = 0.08;
constexpr double kClosureSeconds = 0.03; // how far back the silence before a burst is taken with it
constexpr double kPeriodSlack = 0.08;
constexpr double kDisagreeDb = 6.0;
constexpr double kDisagreeSeconds = 0.015;
constexpr double kAgreedSeconds = 0.002;
constexpr double kShortestVoiceSeconds = 0.012; // less than this between two bursts is not a sung voice
constexpr double kLeadSeconds = 0.001;
constexpr double kFadeSeconds = 0.001;
constexpr double kClearSeconds = 0.002;
constexpr double kUnderFadeSeconds = 0.004;
constexpr double kPulseDb = 6.0;
constexpr double kOverVoice = 4.0; // 6 dB: the burst's lows over the voice under it

/** Zero-phase high-pass (a second-order Butterworth run forwards and
 *  backwards): nothing is moved in time. */
inline std::vector<float> highpass(const std::vector<float> &x, int sampleRate, double hz)
{
  std::vector<float> y(x);
  if (x.empty() || sampleRate <= 0 || hz <= 0.0)
    return y;
  const double k = std::tan(3.14159265358979323846 * hz / sampleRate);
  const double q = 0.70710678118654752;
  const double norm = 1.0 / (1.0 + k / q + k * k);
  const double b0 = norm, b1 = -2.0 * norm, b2 = norm;
  const double a1 = 2.0 * (k * k - 1.0) * norm, a2 = (1.0 - k / q + k * k) * norm;
  const auto pass = [&](bool backwards) {
    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
    const int n = static_cast<int>(y.size());
    for (int j = 0; j < n; ++j)
    {
      const int i = backwards ? n - 1 - j : j;
      const double in = y[static_cast<size_t>(i)];
      const double out = b0 * in + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
      x2 = x1;
      x1 = in;
      y2 = y1;
      y1 = out;
      y[static_cast<size_t>(i)] = static_cast<float>(out);
    }
  };
  pass(false);
  pass(true);
  return y;
}

/** How like the `window` samples from `at` are to those `period` further on
 *  (back, when negative): 1 the same, 0 unrelated or silent. */
inline double alike(const std::vector<float> &x, int at, int period, int window)
{
  const int total = static_cast<int>(x.size());
  const int other = at + period;
  if (at < 0 || other < 0 || at + window > total || other + window > total || window <= 0)
    return 0.0;
  double both = 0.0, own = 0.0, theirs = 0.0;
  for (int i = 0; i < window; ++i)
  {
    both += static_cast<double>(x[static_cast<size_t>(at + i)]) * x[static_cast<size_t>(other + i)];
    own += static_cast<double>(x[static_cast<size_t>(at + i)]) * x[static_cast<size_t>(at + i)];
    theirs += static_cast<double>(x[static_cast<size_t>(other + i)]) * x[static_cast<size_t>(other + i)];
  }
  if (own < window * kHeardMeanSquare || theirs < window * kHeardMeanSquare)
    return 0.0;
  return both / std::sqrt(own * theirs);
}

/** Like itself one period on, or one period back. The period is the
 *  analysis's, a frame away and read through the map: the true one is looked
 *  for within kPeriodSlack of it (3 samples off is a fifth of a cycle at
 *  3 kHz, and the likeness is gone). */
inline bool pitched(const std::vector<float> &x, int centre, double period, int sampleRate)
{
  if (period <= 0.0)
    return false;
  const int nominal = std::max(2, static_cast<int>(std::lround(period)));
  const int slack = std::max(1, static_cast<int>(std::ceil(period * kPeriodSlack)));
  const int window = std::max(nominal, sampleRate / 500);
  const int at = centre - window / 2;
  for (int lag = nominal - slack; lag <= nominal + slack; ++lag)
    if (lag >= 2 && std::max(alike(x, at, lag, window), alike(x, at, -lag, window)) >= kPitchedAlike)
      return true;
  return false;
}

struct Burst
{
  int from = 0;       // samples, [from, to): the recording's
  int to = 0;
  bool whole = false; // false: above kVoiceTopHz; true: under it as well (a stretch inside one of the others)
};

/**
 * `burst` after the ones in `bursts` (in order, all of one kind): two with
 * less between them than a sung voice lasts are one.
 */
inline void add(std::vector<Burst> &bursts, Burst burst, int sampleRate)
{
  if (bursts.empty() || burst.from > bursts.back().to + static_cast<int>(kShortestVoiceSeconds * sampleRate))
    bursts.push_back(burst);
  else
    bursts.back().to = std::max(bursts.back().to, burst.to);
}

/**
 * The bursts in `recorded` (what plays). `periodAt(sample)` is the period of
 * the voice at or nearest that sample, 0 where no voice is near.
 *
 * Each starts as the rise itself (kLeadSeconds before it to kRiseSeconds
 * after: a hard attack straight into a vowel is no longer than that), and
 * reaches from there, both ways, for as long as the sound above kVoiceTopHz
 * has no pitch: forwards until the vowel is there, backwards through the
 * closure, where the vocoder's own burst may stand early. That much is the
 * recording's above kVoiceTopHz (a record with `whole` false).
 *
 * Under kVoiceTopHz a voice goes on where there is none above: the vowel's
 * last periods into the closure, the next vowel's first before its highs
 * are there. The recording put in over those met the render's voice out of
 * step, a line from top to bottom 20 ms before the burst that neither had.
 * So under kVoiceTopHz it is the recording's only from where the closure is
 * quietest to where the lows have a pitch again, and only where the burst
 * is louder down there than any voice under it, and is not that voice going
 * on (a second record, `whole` true, inside the first). The records come back all of the first kind,
 * then all of the second.
 */
template <typename PeriodAt>
std::vector<Burst> find(const std::vector<float> &recorded, int sampleRate, PeriodAt &&periodAt)
{
  std::vector<Burst> bursts, wholes;
  const int total = static_cast<int>(recorded.size());
  if (total <= 0 || sampleRate <= 0)
    return bursts;
  const auto high = highpass(recorded, sampleRate, kVoiceTopHz);
  std::vector<float> low(recorded.size());
  for (size_t i = 0; i < low.size(); ++i)
    low[i] = recorded[i] - high[i];
  const int step = std::max(1, static_cast<int>(std::lround(kStepSeconds * sampleRate)));
  const int window = std::max(step, sampleRate / 1000);
  const int count = (total - window) / step;
  if (count <= 0)
    return bursts;
  std::vector<double> level(static_cast<size_t>(count));
  for (int k = 0; k < count; ++k)
  {
    double sum = 0.0;
    for (int i = 0; i < window; ++i)
      sum += static_cast<double>(high[static_cast<size_t>(k * step + i)]) * high[static_cast<size_t>(k * step + i)];
    level[static_cast<size_t>(k)] = 10.0 * std::log10(sum / window + 1.0e-12);
  }
  std::vector<signed char> known(static_cast<size_t>(count), -1);
  const auto hasPitch = [&](int k) {
    if (k < 0 || k >= count)
      return false;
    auto &answer = known[static_cast<size_t>(k)];
    if (answer < 0)
    {
      const int centre = k * step + window / 2;
      answer = pitched(high, centre, periodAt(centre), sampleRate) ? 1 : 0;
    }
    return answer == 1;
  };
  const int rise = std::max(1, static_cast<int>(std::lround(kRiseSeconds / kStepSeconds)));
  const double heardDb = 10.0 * std::log10(kHeardMeanSquare);
  const int pitchedFor = std::max(1, static_cast<int>(std::lround(kPitchedForSeconds / kStepSeconds)));
  const int longest = static_cast<int>(kLongestSeconds / kStepSeconds);
  const int closure = static_cast<int>(kClosureSeconds / kStepSeconds);
  // From `from`, one step at a time towards `direction`, until a voice has
  // been there for kPitchedForSeconds or `reach` steps are done: the last
  // step before that voice.
  const auto unpitchedTo = [&](int from, int direction, int reach) {
    int at = from, run = 0;
    for (int n = 0; n < reach; ++n)
    {
      const int next = at + direction;
      if (next < 0 || next >= count)
        break;
      run = hasPitch(next) ? run + 1 : 0;
      at = next;
      if (run >= pitchedFor)
        break;
    }
    return at - direction * run;
  };
  int k = 0, seedEnd = 0;
  while (k + rise < count)
  {
    const double before = level[static_cast<size_t>(k)];
    double top = before;
    for (int d = 1; d <= rise; ++d)
      top = std::max(top, level[static_cast<size_t>(k + d)]);
    if (top - before < kRiseDb || top < heardDb)
    {
      ++k;
      continue;
    }
    // Where it starts to rise: the first step clear of what came before.
    int start = k + 1;
    while (start < k + rise && level[static_cast<size_t>(start)] < before + 3.0)
      ++start;
    // One pulse of a voice rises like that every period, where the voice
    // is low or creaks: what was as loud one period ago is no burst.
    {
      const double period = periodAt(start * step);
      if (period > 0.0)
      {
        const int slack = std::max(1, static_cast<int>(std::ceil(period * kPeriodSlack / step)));
        const int ago = static_cast<int>(std::lround(period / step));
        int peak = k + 1;
        for (int d = 1; d <= rise; ++d)
          if (level[static_cast<size_t>(k + d)] > level[static_cast<size_t>(peak)])
            peak = k + d;
        // One period before its peak, and not in the rise itself.
        double earlier = -200.0;
        for (int j = peak - ago - slack; j <= std::min(k, peak - ago + slack); ++j)
          if (j >= 0)
            earlier = std::max(earlier, level[static_cast<size_t>(j)]);
        if (earlier >= top - kPulseDb)
        {
          ++k;
          continue;
        }
      }
    }
    int end = unpitchedTo(start + rise, 1, longest);
    // It may fall silent before any voice comes: it ends where it has.
    while (end > start + rise && level[static_cast<size_t>(end)] < std::max(heardDb, before + 3.0))
      --end;
    // Back through the closure, and not past the rise before this one: a
    // rise inside another's reach is a burst of its own (a "d" 40 ms after
    // the closure began with a click), with or without a voice under it.
    const int back = std::max(unpitchedTo(start, -1, closure), std::min(start, seedEnd));
    seedEnd = start + rise;
    Burst burst;
    burst.from = std::max(0, back * step - static_cast<int>(kLeadSeconds * sampleRate));
    burst.to = std::min(total, end * step + window);
    // A voice under it: in the 5 ms that end kClearSeconds before the rise
    // (the burst's own lows ring back that far through the split), heard
    // and like itself one period back - back only, the burst lies ahead.
    {
      const int clear = static_cast<int>(kClearSeconds * sampleRate);
      const int lead = sampleRate / 200;
      const int to = start * step - clear, from = to - lead;
      const int lag = std::max(2, static_cast<int>(std::lround(periodAt(start * step))));
      double under = 0.0;
      for (int i = std::max(0, from); i < to; ++i)
        under += static_cast<double>(low[static_cast<size_t>(i)]) * low[static_cast<size_t>(i)];
      bool voiced = false;
      if (from >= 0 && under / lead >= kHeardMeanSquare && periodAt(start * step) > 0.0)
      {
        const int slack = std::max(1, static_cast<int>(std::ceil(lag * kPeriodSlack)));
        for (int l = lag - slack; l <= lag + slack && !voiced; ++l)
          voiced = l >= 2 && alike(low, from, -l, lead) >= kPitchedAlike;
      }
      // ... and louder than the burst is down there: a closure's last
      // murmur at -50 dB is no reason to leave the burst's lows to the
      // render (少女レイ: every "t" the user marked had one, and came out
      // split at 1 kHz instead of at the crossover).
      // ... or the voice itself going on through the rise: a vowel opening
      // out of an "m" or an "n", or its own first periods after a "t", rise
      // like a burst above kVoiceTopHz and are louder down here than the
      // murmur before them, and are that voice all the same - what stands
      // from the rise on is what stood one period back, twice over half a
      // period apart. The recording put in under those met the render's
      // voice out of step for a few ms in the middle of it (the user,
      // 2026-12-14, 晚餐歌 1.40x lowered 0.1: "母音的頭卡一下", 15 places in
      // one chorus). A burst's own lows are like nothing before them.
      // Asked on its own: the voice may have started a period or two
      // before the rise (the "a" of a "ta", 15 ms after the "t"), too late
      // for the 5 ms before it to be like the 5 before those.
      bool goesOn = false;
      if (periodAt(start * step) > 0.0)
      {
        const int slack = std::max(1, static_cast<int>(std::ceil(lag * kPeriodSlack)));
        const auto likeBack = [&](int from) {
          double most = -1.0;
          for (int l = lag - slack; l <= lag + slack; ++l)
            if (l >= 2)
              most = std::max(most, alike(low, from, -l, lag));
          return most;
        };
        goesOn = likeBack(start * step) >= kPitchedAlike && likeBack(start * step + lag / 2) >= kPitchedAlike;
      }
      if (goesOn)
        voiced = true;
      else if (voiced)
      {
        double loudest = 0.0;
        for (int at = start * step; at + window <= total && at <= (start + rise) * step; at += step)
        {
          double sum = 0.0;
          for (int i = at; i < at + window; ++i)
            sum += static_cast<double>(low[static_cast<size_t>(i)]) * low[static_cast<size_t>(i)];
          loudest = std::max(loudest, sum / window);
        }
        voiced = under / lead * kOverVoice > loudest;
      }
      if (!voiced)
      {
        const auto lowLevel = [&](int at) {
          double sum = 0.0;
          for (int i = at * step; i < at * step + window; ++i)
            sum += static_cast<double>(low[static_cast<size_t>(i)]) * low[static_cast<size_t>(i)];
          return sum;
        };
        int quietest = start;
        double least = lowLevel(start);
        for (int at = start - 1; at >= std::max(back, 0); --at)
          if (const double here = lowLevel(at); here < least)
          {
            least = here;
            quietest = at;
          }
        int last = start + rise, run = 0;
        while (last < end)
        {
          const int centre = (last + 1) * step + window / 2;
          run = pitched(low, centre, periodAt(centre), sampleRate) ? run + 1 : 0;
          ++last;
          if (run >= pitchedFor)
            break;
        }
        last -= run;
        Burst under;
        under.from = quietest * step;
        under.to = std::min(total, std::max(last, start + rise) * step + window);
        under.whole = true;
        add(wholes, under, sampleRate);
      }
    }
    add(bursts, burst, sampleRate);
    k = start + rise;
  }
  bursts.insert(bursts.end(), wholes.begin(), wholes.end());
  return bursts;
}

/**
 * Each burst as far as the render is not the recording around it: between
 * kVoiceTopHz and `topHz` (the crossover; above it the render is the
 * recording already), a period at a time, the two more than kDisagreeDb
 * apart - the vocoder's burst early in a closure that still has a voice, or
 * the vowel's first period missing after it. Up to kDisagreeSeconds each
 * way, ending where they have agreed for kAgreedSeconds.
 */
template <typename PeriodAt>
void widen(std::vector<Burst> &bursts, const std::vector<float> &render,
           const std::vector<float> &recorded, int sampleRate, double topHz, PeriodAt &&periodAt)
{
  const int total = static_cast<int>(std::min(render.size(), recorded.size()));
  if (bursts.empty() || total <= 0 || topHz <= kVoiceTopHz)
    return;
  const auto between = [&](const std::vector<float> &x) {
    auto band = highpass(x, sampleRate, kVoiceTopHz);
    const auto above = highpass(band, sampleRate, topHz);
    for (size_t i = 0; i < band.size(); ++i)
      band[i] -= above[i];
    std::vector<double> sum(band.size() + 1, 0.0);
    for (size_t i = 0; i < band.size(); ++i)
      sum[i + 1] = sum[i] + static_cast<double>(band[i]) * band[i];
    return sum;
  };
  const auto rendered = between(render), played = between(recorded);
  const int step = std::max(1, static_cast<int>(std::lround(kStepSeconds * sampleRate)));
  const int reach = static_cast<int>(kDisagreeSeconds * sampleRate);
  const int agreed = static_cast<int>(kAgreedSeconds * sampleRate);
  const auto apart = [&](int centre) {
    const double period = periodAt(centre);
    const int half = std::max(sampleRate / 1000, static_cast<int>(std::lround(period)) / 2);
    const int a = std::max(0, centre - half), b = std::min(total, centre + half);
    if (b <= a)
      return false;
    const double one = (rendered[static_cast<size_t>(b)] - rendered[static_cast<size_t>(a)]) / (b - a);
    const double other = (played[static_cast<size_t>(b)] - played[static_cast<size_t>(a)]) / (b - a);
    if (std::max(one, other) < kHeardMeanSquare)
      return false;
    return std::abs(10.0 * std::log10((one + 1.0e-12) / (other + 1.0e-12))) > kDisagreeDb;
  };
  for (auto &burst : bursts)
  {
    if (burst.whole)
      continue;
    int last = burst.to;
    for (int at = burst.to; at < std::min(total, burst.to + reach) && at - last <= agreed; at += step)
      if (apart(at))
        last = at + step;
    burst.to = std::min(total, last);
    int first = burst.from;
    for (int at = burst.from; at >= std::max(0, burst.from - reach) && first - at <= agreed; at -= step)
      if (apart(at))
        first = at - step;
    burst.from = std::max(0, first);
  }
  std::vector<Burst> joined, wholes;
  for (const auto &burst : bursts)
    add(burst.whole ? wholes : joined, burst, sampleRate);
  joined.insert(joined.end(), wholes.begin(), wholes.end());
  bursts = std::move(joined);
}

/**
 * How much of the recording each sample takes through the bursts: `upper`
 * above kVoiceTopHz (the caller splits there, steeply - a gentle filter let
 * the vocoder's early burst through at -45 dB), `whole` at every frequency
 * (the records marked so, each inside one of the others). Fades outside each
 * record, of kFadeSeconds, and of kUnderFadeSeconds for the ones marked.
 */
inline void weights(const std::vector<Burst> &bursts, int total, int sampleRate,
                    std::vector<float> &whole, std::vector<float> &upper)
{
  whole.assign(static_cast<size_t>(std::max(0, total)), 0.0f);
  upper.assign(static_cast<size_t>(std::max(0, total)), 0.0f);
  for (const auto &burst : bursts)
  {
    // Under kVoiceTopHz the render may still hold a voice where the
    // recording's closure is quiet: cut off in 1 ms it was a line up to
    // 1 kHz, 8 ms before the burst.
    const int fade = std::max(1, static_cast<int>((burst.whole ? kUnderFadeSeconds : kFadeSeconds) * sampleRate));
    for (int i = std::max(0, burst.from - fade); i < std::min(total, burst.to + fade); ++i)
    {
      float w = 1.0f;
      if (i < burst.from)
        w = static_cast<float>(i - (burst.from - fade) + 1) / static_cast<float>(fade + 1);
      else if (i >= burst.to)
        w = static_cast<float>(burst.to + fade - i) / static_cast<float>(fade + 1);
      w = 0.5f - 0.5f * std::cos(3.14159265f * w);
      auto &weight = burst.whole ? whole : upper;
      weight[static_cast<size_t>(i)] = std::max(weight[static_cast<size_t>(i)], w);
    }
  }
}

/**
 * The render's share of each sample (1 all of it, 0 the recording) with the
 * bursts that are the recording's at every frequency (`whole`, from
 * weights()) taken out of it, so that each is a handover the caller places,
 * lines up and judges like any other. What is left of the render between
 * such a burst and the next stretch of recording, shorter than a sung voice
 * lasts, goes with them: 5 ms of it between a burst and a note kept as
 * recorded had three handovers to line up within 11 ms, and the last could
 * not be (晚餐歌 at 134.66 s).
 */
inline void yield(std::vector<float> &share, const std::vector<float> &whole, int sampleRate)
{
  constexpr float kGone = 0.02f;
  const int total = static_cast<int>(std::min(share.size(), whole.size()));
  for (int i = 0; i < total; ++i)
    share[static_cast<size_t>(i)] *= 1.0f - whole[static_cast<size_t>(i)];
  const int shortest = static_cast<int>(kShortestVoiceSeconds * sampleRate);
  int i = 0;
  while (i < total)
  {
    if (share[static_cast<size_t>(i)] <= kGone)
    {
      ++i;
      continue;
    }
    const int from = i;
    bool atBurst = from > 0 && whole[static_cast<size_t>(from - 1)] > 0.0f;
    for (; i < total && share[static_cast<size_t>(i)] > kGone; ++i)
      atBurst = atBurst || whole[static_cast<size_t>(i)] > 0.0f;
    atBurst = atBurst || (i < total && whole[static_cast<size_t>(i)] > 0.0f);
    if (atBurst && from > 0 && i < total && i - from < shortest)
      std::fill(share.begin() + from, share.begin() + i, 0.0f);
  }
}
} // namespace burstkeep
