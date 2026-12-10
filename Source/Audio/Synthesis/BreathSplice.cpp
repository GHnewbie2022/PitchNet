#include "BreathSplice.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace warp
{
int breathSplice(const float *source, int sourceSamples,
                 const std::function<double(double)> &inputAt, int first, int last,
                 float *output, const BreathSpliceSettings &settings)
{
  const int count = last - first;
  if (count <= 0 || output == nullptr)
    return 0;
  const auto at = [&](long long position)
  {
    return source != nullptr && position >= 0 && position < sourceSamples
               ? source[static_cast<size_t>(position)]
               : 0.0f;
  };

  // The recording's sample at timeline sample t is t + offset.
  const long long startOffset = std::llround(inputAt(static_cast<double>(first))) - first;
  const long long endOffset = std::llround(inputAt(static_cast<double>(last))) - last;
  const long long total = endOffset - startOffset; // > 0 skips, < 0 plays again
  const int fade = std::max(2, static_cast<int>(settings.fadeSeconds * settings.sampleRate));
  const long long longest =
      std::max<long long>(1, std::llround(settings.longestJumpSeconds * settings.sampleRate));
  const int splices = total == 0 ? 0 : static_cast<int>((std::llabs(total) + longest - 1) / longest);
  if (splices > 0 && count < (2 * splices + 1) * fade)
    return -1;

  // How far the map has moved past the copy's start offset at t.
  const auto drift = [&](int t)
  { return static_cast<double>(std::llround(inputAt(static_cast<double>(t))) - t - startOffset); };

  // What a splice plays again or leaves out - the recording from one side of
  // its jump to the other, and its fade - is the breath: through a breath's
  // start a splice played the start twice, the quiet before it between ("a
  // gap", 少女レイ "tsu" at 1.22x, 2026-12-08). And the two sides of its fade
  // are about as loud: the fade, raised for two unlike sides of one level,
  // dipped where one side was the breath's end. How loud, by its highs (the
  // first difference), what a breath is made of: by its whole level the
  // rumble under the end of an inhale stayed where it was while its noise
  // fell 16 dB, and a splice played the fading end again - the inhale, then
  // nothing, then a little of it once more, "two pieces" (少女レイ 44.7 s at
  // 1.23x, the user, 2026-12-09). Squared sums from the earliest a jump can
  // reach to the latest, for the windows.
  const long long reachFrom = std::min(startOffset, endOffset) + first - longest - fade;
  const long long reachTo = std::max(startOffset, endOffset) + last + longest + fade;
  std::vector<double> sums(static_cast<size_t>(std::max<long long>(1, reachTo - reachFrom + 1)), 0.0);
  for (long long p = reachFrom; p < reachTo; ++p)
  {
    const double v = static_cast<double>(at(p)) - at(p - 1);
    sums[static_cast<size_t>(p - reachFrom + 1)] = sums[static_cast<size_t>(p - reachFrom)] + v * v;
  }
  const auto energyAt = [&](long long p)
  {
    const long long a = std::clamp(p, reachFrom, reachTo) - reachFrom;
    const long long b = std::clamp(p + fade, reachFrom, reachTo) - reachFrom;
    return sums[static_cast<size_t>(b)] - sums[static_cast<size_t>(a)];
  };
  const double kMostSideRatio = std::pow(10.0, 3.0 / 10.0); // 3 dB

  // And it holds nothing that starts or stands out: a splice played again
  // the start of a "k" (the 2 ms of quiet before its burst and the burst,
  // heard "twice as many", 少女レイ 45.665 s) and a low pop at the end of an
  // "s" ("clicking", 44.930 s; the user, 2026-12-09). Its highs neither
  // start nor stop in it (noStart, below), each 1 ms of them no more than
  // kMostOverDb over their median, and each 2.5 ms of its lows (the recording averaged over 1.25 ms, under
  // about 800 Hz, where the pop was and the highs did not show it) no more
  // than kMostOverDb over theirs. The 10 ms windows below average both away.
  constexpr double kMostOverDb = 9.0;
  const int lowReach = std::max(1, static_cast<int>(std::lround(0.000625 * settings.sampleRate)));
  std::vector<double> runningSum(static_cast<size_t>(std::max<long long>(1, reachTo - reachFrom + 2 * lowReach + 1)), 0.0);
  for (long long p = reachFrom - lowReach; p < reachTo + lowReach; ++p)
    runningSum[static_cast<size_t>(p - reachFrom + lowReach + 1)] =
        runningSum[static_cast<size_t>(p - reachFrom + lowReach)] + at(p);
  std::vector<double> lowSums(static_cast<size_t>(std::max<long long>(1, reachTo - reachFrom + 1)), 0.0);
  for (long long p = reachFrom; p < reachTo; ++p)
  {
    const size_t i = static_cast<size_t>(p - reachFrom);
    const double v = (runningSum[i + 2 * static_cast<size_t>(lowReach) + 1] - runningSum[i]) /
                     (2 * lowReach + 1);
    lowSums[i + 1] = lowSums[i] + v * v;
  }
  const auto sumOver = [&](const std::vector<double> &sum, long long p, int length)
  {
    const long long a = std::clamp(p, reachFrom, reachTo) - reachFrom;
    const long long b = std::clamp(p + length, reachFrom, reachTo) - reachFrom;
    return sum[static_cast<size_t>(b)] - sum[static_cast<size_t>(a)];
  };
  const int highWindow = std::max(2, static_cast<int>(std::lround(0.001 * settings.sampleRate)));
  const int lowWindow = std::max(2, static_cast<int>(std::lround(0.0025 * settings.sampleRate)));
  std::vector<double> levels;
  // Whether the windows of `sum` over [from, to) keep within `under` and
  // `over` (ratios) of their median; under 0: no limit below.
  const auto even = [&](const std::vector<double> &sum, int window, long long from, long long to,
                        double under, double over)
  {
    levels.clear();
    for (long long w = from; w + window <= to; w += window / (window == highWindow ? 1 : 2))
      levels.push_back(sumOver(sum, w, window));
    if (levels.size() < 2)
      return true;
    auto sorted = levels;
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<long>(sorted.size() / 2), sorted.end());
    const double median = sorted[sorted.size() / 2];
    for (const double level : levels)
      if (level > over * median || (under > 0.0 && level < under * median))
        return false;
    return true;
  };
  // And it is the breath, not what is around it: inside the breath as
  // labelled, and no window of it more than kMostUnderDb under the breath's
  // middle level (its median window) - the quiet in it. Played again, what
  // came before a breath only put its start off the map; by level alone the
  // end of the vowel before a "tsu", 5 - 15 dB under it, passed for it.
  constexpr double kMostUnderDb = 20.0;
  double floor = 0.0;
  long long sourceFrom = 0, sourceTo = 0; // the breath as labelled, in the recording
  if (splices > 0)
  {
    const int from = std::clamp(settings.bodyFirst < 0 ? first : settings.bodyFirst, first, last);
    const int to = std::clamp(settings.bodyLast < 0 ? last : settings.bodyLast, from, last);
    sourceFrom = std::llround(inputAt(static_cast<double>(from)));
    sourceTo = std::llround(inputAt(static_cast<double>(to)));
    std::vector<double> windows;
    for (long long p = sourceFrom; p + fade <= sourceTo; p += std::max(1, fade / 4))
      windows.push_back(energyAt(p));
    if (windows.empty())
      return -1;
    std::nth_element(windows.begin(), windows.begin() + static_cast<long>(windows.size() / 2),
                     windows.end());
    floor = windows[windows.size() / 2] * std::pow(10.0, -kMostUnderDb / 10.0);
  }
  // And what one splice plays again, the next does not: two splices side by
  // side with nowhere else to go played the same 33 ms three times over.
  // Recording samples before `replayedTo` have been played again already.
  long long replayedTo = std::numeric_limits<long long>::min();
  // Whether the highs over [from, to) neither start nor stop: no 1 ms more
  // than kMostUnderDb over or under the 1 ms before it, a quarter of a ms
  // apart. From 2 ms before the piece to 2 ms after: a "k" starting where
  // the piece starts is still a start, whichever 1 ms its start falls in.
  // (A quieter stretch in a breath, 12 dB under it, is still where a splice
  // goes best: aSpliceGoesWhereTheBreathIsQuiet.)
  const auto noStart = [&](long long from, long long to)
  {
    const double most = std::pow(10.0, kMostUnderDb / 10.0);
    const int step = std::max(1, highWindow / 4);
    for (long long w = from + highWindow; w + highWindow <= to; w += step)
    {
      const double before = sumOver(sums, w - highWindow, highWindow) + 1.0e-20;
      const double now = sumOver(sums, w, highWindow) + 1.0e-20;
      if (now > most * before || before > most * now)
        return false;
    }
    return true;
  };
  const auto takesTheBreath = [&](int p, long long offset, long long jump)
  {
    if (jump < 0 && p + offset + jump < replayedTo)
      return false;
    const long long from = p + offset + std::min<long long>(0, jump);
    const long long to = p + offset + std::max<long long>(0, jump); // last window's start
    double low = -1.0;
    const int step = std::max(1, fade / 4);
    for (long long w = from;; w += step)
    {
      const double e = energyAt(std::min(w, to));
      low = low < 0.0 ? e : std::min(low, e);
      if (w >= to)
        break;
    }
    const double a = energyAt(p + offset), b = energyAt(p + offset + jump);
    if (!(from >= sourceFrom && to + fade <= sourceTo && low >= floor &&
          std::max(a, b) <= kMostSideRatio * std::min(a, b)))
      return false;
    const double over = std::pow(10.0, kMostOverDb / 10.0);
    return even(sums, highWindow, from, to + fade, -1.0, over) &&
           even(lowSums, lowWindow, from, to + fade, -1.0, over) &&
           noStart(from - 2 * highWindow, to + fade + 2 * highWindow);
  };

  struct Splice
  {
    int at = 0;
    long long jump = 0;
  };
  std::vector<Splice> plan;
  long long offset = startOffset, done = 0;
  int earliest = first + fade; // a splice is a fade clear of the ends and of the one before
  const int share = count / std::max(1, splices);
  for (int i = 0; i < splices; ++i)
  {
    const long long jump = total * (i + 1) / splices - done;
    // Where the map has moved on by this splice's share, halfway into it.
    const double target = static_cast<double>(done) + 0.5 * static_cast<double>(jump);
    int aim = last - fade;
    for (int t = first; t < last; t += 16)
      if ((total > 0 && drift(t) >= target) || (total < 0 && drift(t) <= target))
      {
        aim = t;
        break;
      }
    const int latest = last - fade * (2 * (splices - i) - 1);
    const int from = std::max(earliest, aim - share / 2);
    const int to = std::max(from, std::min(latest, aim + share / 2));
    int best = -1;
    double bestEnergy = -1.0;
    for (int p = from; p <= to; p += 4)
    {
      if (!takesTheBreath(p, offset, jump))
        continue;
      double energy = 0.0;
      for (int k = 0; k < fade; ++k)
      {
        const double d = static_cast<double>(at(p + k + offset)) - at(p + k + offset + jump);
        energy += d * d;
      }
      if (bestEnergy < 0.0 || energy < bestEnergy)
      {
        bestEnergy = energy;
        best = p;
      }
    }
    if (best < 0)
      return -1;
    plan.push_back({best, jump});
    replayedTo = best + offset;
    offset += jump;
    done += jump;
    earliest = best + 2 * fade;
  }

  offset = startOffset;
  int t = first;
  for (const auto &splice : plan)
  {
    for (; t < splice.at; ++t)
      output[t - first] = at(t + offset);
    double ab = 0.0, aa = 0.0, bb = 0.0;
    for (int k = 0; k < fade; ++k)
    {
      const double a = at(splice.at + k + offset), b = at(splice.at + k + offset + splice.jump);
      ab += a * b;
      aa += a * a;
      bb += b * b;
    }
    const double like = aa > 0.0 && bb > 0.0 ? std::clamp(ab / std::sqrt(aa * bb), 0.0, 1.0) : 1.0;
    for (int k = 0; k < fade; ++k, ++t)
    {
      const double up = 0.5 - 0.5 * std::cos(3.14159265358979323846 * (k + 0.5) / fade);
      const double down = 1.0 - up;
      const double gain = 1.0 / std::sqrt(up * up + down * down + 2.0 * like * up * down);
      output[t - first] = static_cast<float>(
          gain * (down * at(t + offset) + up * at(t + offset + splice.jump)));
    }
    offset += splice.jump;
  }
  for (; t < last; ++t)
    output[t - first] = at(t + offset);
  return static_cast<int>(plan.size());
}
} // namespace warp
