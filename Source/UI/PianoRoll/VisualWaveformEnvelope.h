#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

namespace VisualWaveformEnvelope
{
struct GainRegion
{
  int startSample;
  int endSample;
  float gain;
};

// A gain per sample: waveform sample s is multiplied by
// gains[s * curveRate / waveformRate - startSample] where that index exists.
struct GainCurve
{
  int startSample = 0; // in the curve's samples
  int curveRate = 1;
  int waveformRate = 1;
  std::vector<float> gains;
};

inline void rejectSinglePointSpikes(std::vector<float> &values)
{
  if (values.size() < 5)
    return;

  std::vector<float> filtered(values);
  for (size_t i = 2; i + 2 < values.size(); ++i)
  {
    float window[5] = {values[i - 2], values[i - 1], values[i],
                       values[i + 1], values[i + 2]};
    std::sort(std::begin(window), std::end(window));
    filtered[i] = window[2];
  }

  values.swap(filtered);
}

inline void smoothAttackRelease(std::vector<float> &values)
{
  if (values.size() < 2)
    return;

  constexpr float attack = 0.7f;
  constexpr float release = 0.32f;

  float envelope = values.front();
  for (auto &value : values)
  {
    const float coefficient = value > envelope ? attack : release;
    envelope += (value - envelope) * coefficient;
    value = envelope;
  }

  envelope = values.back();
  for (auto it = values.rbegin(); it != values.rend(); ++it)
  {
    const float coefficient = *it > envelope ? attack : release;
    envelope += (*it - envelope) * coefficient;
    *it = (*it + envelope) * 0.5f;
  }
}

// The longest window (samples) weighted as a Hann window (build): 1024 is 23 ms
// at 44.1 kHz, reached at about 430 pixels a second.
constexpr int kHannLongest = 1024;

// A note summing its own stretch sums it a block of kBlock samples at a time.
constexpr int kBlock = 64;

// The squares of `count` samples as a float: four running sums, so the
// additions do not wait on one another.
inline float squaresOf(const float *p, int count)
{
  float a0 = 0.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
  int i = 0;
  for (; i + 4 <= count; i += 4)
  {
    a0 += p[i] * p[i];
    a1 += p[i + 1] * p[i + 1];
    a2 += p[i + 2] * p[i + 2];
    a3 += p[i + 3] * p[i + 3];
  }
  for (; i < count; ++i)
    a0 += p[i] * p[i];
  return (a0 + a1) + (a2 + a3);
}

/**
 * The squares of a whole recording summed a block at a time, kept between
 * calls: block b is samples [b * kSize, (b + 1) * kSize). Every note of the
 * recording takes its windows from the one running total, where each summed
 * its own stretch again on every repaint (2026-12-03: at a zoom step a third
 * of the other leads' layer).
 *
 * The samples are not this object's and change under it - a render writes
 * its stretch into the composite in place, an undo of a gain edit scales it,
 * a project is let go and another loaded at the same address. So build()
 * asks holds() about the stretch it is about to use, on every call: the
 * first and last block of it and every kProbe-th between are summed again
 * and compared. Any change of kProbe blocks or longer within the stretch
 * (512 samples, 12 ms at 44.1 kHz; a render writes a frame of 512 samples
 * at the least) is found, and the recording summed afresh. clear() is for what changes a
 * recording by less than that (PianoRollComponent: another project, other
 * regions).
 */
class BlockSums
{
public:
  // The blocks are short: each point of an envelope sums the two ends of
  // its window sample by sample, half a block each on average, and with
  // the blocks kept that is all a note still sums (measured at 120 points a
  // second: 64 samples a block left 86 % of the envelopes' cost).
  static constexpr int kSize = 16;
  static constexpr int kProbe = 32;

  /** Summed afresh when these are not the samples summed (by address and
   *  length; what they hold is holds()'s to tell). */
  void prepare(const float *samples, int totalSamples)
  {
    if (samples != summed || totalSamples != length)
      sum(samples, totalSamples);
  }

  /** The sums of blocks [fromBlock, toBlock) are still those of `samples`,
   *  as far as the blocks looked at tell. */
  bool holds(const float *samples, int fromBlock, int toBlock) const
  {
    fromBlock = std::max(0, fromBlock);
    toBlock = std::min(toBlock, blocks());
    const auto same = [&](int block)
    {
      const float now = squaresOf(samples + static_cast<size_t>(block) * kSize, kSize);
      return std::memcmp(&now, &sums[static_cast<size_t>(block)], sizeof(float)) == 0;
    };
    for (int block = fromBlock; block < toBlock; block += kProbe)
      if (!same(block))
        return false;
    return toBlock <= fromBlock || same(toBlock - 1);
  }

  void sum(const float *samples, int totalSamples)
  {
    summed = samples;
    length = std::max(0, totalSamples);
    const int count = samples != nullptr ? length / kSize : 0;
    sums.resize(static_cast<size_t>(count));
    totals.assign(static_cast<size_t>(count) + 1, 0.0);
    for (int block = 0; block < count; ++block)
    {
      const float squares = squaresOf(samples + static_cast<size_t>(block) * kSize, kSize);
      sums[static_cast<size_t>(block)] = squares;
      totals[static_cast<size_t>(block) + 1] =
          totals[static_cast<size_t>(block)] + static_cast<double>(squares);
    }
    ++summedTimes;
  }

  /** The squares of whole blocks [fromBlock, toBlock). */
  double between(int fromBlock, int toBlock) const
  {
    return totals[static_cast<size_t>(toBlock)] - totals[static_cast<size_t>(fromBlock)];
  }

  int blocks() const { return static_cast<int>(sums.size()); }
  const float *samples() const { return summed; }
  // How many times the recording was summed (tests).
  int timesSummed() const { return summedTimes; }

private:
  const float *summed = nullptr;
  int length = 0;
  std::vector<float> sums;    // each whole block's
  std::vector<double> totals; // totals[b]: the blocks before b
  int summedTimes = 0;
};

/** A BlockSums for each of a few recordings, the one used last kept longest
 *  (as fry::Caches: one repaint draws the notes of every lead). Not for use
 *  across threads. */
class SharedSums
{
public:
  BlockSums &of(const float *samples, int totalSamples)
  {
    auto it = std::find_if(slots.begin(), slots.end(),
                           [&](const BlockSums &s) { return s.samples() == samples; });
    if (it == slots.end())
    {
      if (slots.size() >= kSlots)
        slots.pop_back();
      it = slots.emplace(slots.begin());
    }
    else if (it != slots.begin())
    {
      std::rotate(slots.begin(), it, std::next(it)); // most recent first
      it = slots.begin();
    }
    it->prepare(samples, totalSamples);
    return *it;
  }

  void clear() { slots.clear(); }
  size_t recordings() const { return slots.size(); }

private:
  static constexpr size_t kSlots = 16;
  std::vector<BlockSums> slots;
};

/** The painting thread's. */
inline SharedSums &sharedSums()
{
  thread_local SharedSums sums;
  return sums;
}

/** On in the App. Off, every note sums its own stretch of the recording
 *  (tests compare the picture both ways; PITCHNET_NO_SHARED_SUMS). */
inline bool &sharing()
{
  static bool on = true;
  return on;
}

// `shared`: the recording's block sums, used where no gain region or curve
// applies (those are worked out sample by sample, as ever).
inline std::vector<float> build(const float *samples, int totalSamples,
                                int startSample, int endSample, int pointCount,
                                float displayWidthPixels, double sampleRate,
                                float pixelsPerSecond,
                                bool adaptWindowToPixels = true,
                                float gain = 1.0f,
                                const std::vector<GainRegion>& gainRegions = {},
                                const GainCurve* gainCurve = nullptr,
                                BlockSums *shared = nullptr)
{
  std::vector<float> values(static_cast<size_t>(std::max(0, pointCount)), 0.0f);
  if (!samples || totalSamples <= 0 || pointCount <= 0 || endSample <= startSample ||
      displayWidthPixels <= 0.0f || sampleRate <= 0.0 || pixelsPerSecond <= 0.0f)
    return values;

  startSample = std::max(0, std::min(startSample, totalSamples - 1));
  endSample = std::max(startSample + 1, std::min(endSample, totalSamples));

  const double samplesPerPixel =
      static_cast<double>(endSample - startSample) / displayWidthPixels;
  const int windowSamples = std::max(
      1, static_cast<int>(std::round(
             adaptWindowToPixels
                 ? std::max(sampleRate * 0.012, samplesPerPixel * 10.0)
                 : sampleRate * 0.012)));
  const int halfWindowSamples = windowSamples / 2;

  // Zoomed in, a Hann window, its two ends faded (2026-12-05, the user: the
  // notes' edges shook at the highest zoom). A window of even weights whose
  // length is not a whole number of the voice's periods takes in a part of
  // a period more or less as it slides, and the level rose and fell once a
  // period: 9.9 % with 12 ms over a 300 Hz voice, 0.8 % with this window.
  // It is 1.5 times as long, about as smooth as the even one was, and summed
  // sample by sample - only while it is short (kHannLongest); zoomed out,
  // the even window over the running total, its rise and fall finer than a
  // pixel there.
  if (windowSamples <= kHannLongest)
  {
    const int hannLength = static_cast<int>(std::lround(windowSamples * 1.5)) | 1;
    const int hannHalf = hannLength / 2;
    std::vector<double> weights(static_cast<size_t>(hannLength));
    for (int j = 0; j < hannLength; ++j)
      weights[static_cast<size_t>(j)] =
          0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * (j + 1) / (hannLength + 1));
    const bool plainHann = gainRegions.empty() && gainCurve == nullptr;
    const float denominatorHann = static_cast<float>(std::max(1, pointCount - 1));
    for (int point = 0; point < pointCount; ++point)
    {
      const double samplePosition =
          startSample + (static_cast<double>(point) / denominatorHann) * (endSample - startSample);
      const int centre = static_cast<int>(std::round(samplePosition));
      const int first = std::max(0, centre - hannHalf);
      const int last = std::min(totalSamples, centre + hannHalf + 1);
      double total = 0.0, weightTotal = 0.0;
      for (int sample = first; sample < last; ++sample)
      {
        const double weight = weights[static_cast<size_t>(sample - (centre - hannHalf))];
        double value = static_cast<double>(samples[sample]) * gain;
        if (!plainHann)
        {
          for (const auto &region : gainRegions)
            if (sample >= region.startSample && sample < region.endSample)
              value *= region.gain;
          if (gainCurve != nullptr)
          {
            const long long position =
                gainCurve->curveRate == gainCurve->waveformRate
                    ? static_cast<long long>(sample)
                    : static_cast<long long>(sample) * gainCurve->curveRate / gainCurve->waveformRate;
            const long long index = position - gainCurve->startSample;
            if (index >= 0 && index < static_cast<long long>(gainCurve->gains.size()))
              value *= gainCurve->gains[static_cast<size_t>(index)];
          }
        }
        total += weight * value * value;
        weightTotal += weight;
      }
      values[static_cast<size_t>(point)] =
          weightTotal > 0.0 ? std::min(1.0f, static_cast<float>(std::sqrt(total / weightTotal)) * 1.75f) : 0.0f;
    }
    rejectSinglePointSpikes(values);
    smoothAttackRelease(values);
    return values;
  }

  const int prefixStartSample = std::max(0, startSample - halfWindowSamples - 1);
  const int prefixEndSample = std::min(totalSamples, endSample + halfWindowSamples + 1);

  const auto valueAt = [&](int sample)
  {
    double value = static_cast<double>(samples[sample]) * gain;
    for (const auto& region : gainRegions)
      if (sample >= region.startSample && sample < region.endSample)
        value *= region.gain;
    if (gainCurve != nullptr)
    {
      const long long position =
          gainCurve->curveRate == gainCurve->waveformRate
              ? static_cast<long long>(sample)
              : static_cast<long long>(sample) * gainCurve->curveRate /
                    gainCurve->waveformRate;
      const long long index = position - gainCurve->startSample;
      if (index >= 0 && index < static_cast<long long>(gainCurve->gains.size()))
        value *= gainCurve->gains[static_cast<size_t>(index)];
    }
    return value;
  };

  // The squares summed a block of kBlock samples at a time, then a running
  // total over the blocks: a window's sum is the whole blocks it covers plus
  // its two partial ends, summed sample by sample. The same sums as a running
  // total over every sample, rounding aside, at a fraction of the cost: with
  // the whole song in view a repaint reads every sample of it (2026-12-03,
  // zoomed all the way out the view stuttered), and a running total of
  // doubles over all of them was written out on every repaint.
  const bool plain = gainRegions.empty() && gainCurve == nullptr;
  const double gainSquared = static_cast<double>(gain) * static_cast<double>(gain);
  // The recording's own sums, where there are some and they still hold: the
  // blocks then count from the recording's first sample, and nothing is
  // summed here but the ends of each window.
  const bool useShared = shared != nullptr && plain;
  if (useShared)
  {
    shared->prepare(samples, totalSamples);
    if (!shared->holds(samples, (prefixStartSample + BlockSums::kSize - 1) / BlockSums::kSize,
                       prefixEndSample / BlockSums::kSize))
      shared->sum(samples, totalSamples);
  }
  const int origin = useShared ? 0 : prefixStartSample;
  const int blockSize = useShared ? BlockSums::kSize : kBlock;
  const int spanSamples = prefixEndSample - prefixStartSample;
  const int blocks = useShared ? 0 : (spanSamples + kBlock - 1) / kBlock;
  std::vector<double> blockTotals(static_cast<size_t>(blocks) + 1, 0.0);
  for (int block = 0; block < blocks; ++block)
  {
    const int first = prefixStartSample + block * kBlock;
    const int last = std::min(prefixEndSample, first + kBlock);
    double sum = 0.0;
    if (plain)
      sum = static_cast<double>(squaresOf(samples + first, last - first)) * gainSquared;
    else
    {
      for (int sample = first; sample < last; ++sample)
      {
        const double value = valueAt(sample);
        sum += value * value;
      }
    }
    blockTotals[static_cast<size_t>(block) + 1] =
        blockTotals[static_cast<size_t>(block)] + sum;
  }
  const auto squaresBetween = [&](int from, int to)
  {
    double sum = 0.0;
    for (int sample = from; sample < to; ++sample)
    {
      const double value = valueAt(sample);
      sum += value * value;
    }
    return sum;
  };
  // The squares of [from, to), both within [prefixStartSample, prefixEndSample].
  const auto sumOfSquares = [&](int from, int to)
  {
    const int firstWhole = (from - origin + blockSize - 1) / blockSize;
    const int lastWhole = (to - origin) / blockSize;
    if (firstWhole >= lastWhole)
      return squaresBetween(from, to);
    const double whole =
        useShared ? shared->between(firstWhole, lastWhole) * gainSquared
                : blockTotals[static_cast<size_t>(lastWhole)] -
                      blockTotals[static_cast<size_t>(firstWhole)];
    return squaresBetween(from, origin + firstWhole * blockSize) + whole +
           squaresBetween(origin + lastWhole * blockSize, to);
  };

  const float denominator = static_cast<float>(std::max(1, pointCount - 1));
  for (int point = 0; point < pointCount; ++point)
  {
    const double samplePosition =
        startSample +
        (static_cast<double>(point) / denominator) * (endSample - startSample);
    const int centerSample = static_cast<int>(std::round(samplePosition));
    const int windowStart =
        std::max(prefixStartSample, centerSample - halfWindowSamples);
    const int windowEnd =
        std::min(prefixEndSample, centerSample + halfWindowSamples + 1);

    const double total = std::max(0.0, sumOfSquares(windowStart, std::max(windowStart, windowEnd)));
    const int sampleCount = std::max(1, windowEnd - windowStart);
    values[static_cast<size_t>(point)] = std::min(
        1.0f, static_cast<float>(std::sqrt(total / sampleCount)) * 1.75f);
  }

  rejectSinglePointSpikes(values);
  smoothAttackRelease(values);

  return values;
}
} // namespace VisualWaveformEnvelope
