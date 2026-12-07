#include "BlockResampler.h"

#include "AudioResampler.h"

#include <CDSPResampler.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <numeric>
#include <vector>

namespace
{
constexpr double kTransitionBandPercent = 2.5; // as AudioResampler
constexpr int kFeedSamples = 4096;

bool sameSpan(const juce::AudioBuffer<float> &a, const juce::AudioBuffer<float> &b, int from,
              int to)
{
  if (from >= to)
    return true;
  for (int channel = 0; channel < a.getNumChannels(); ++channel)
    if (std::memcmp(a.getReadPointer(channel, from), b.getReadPointer(channel, from),
                    static_cast<size_t>(to - from) * sizeof(float)) != 0)
      return false;
  return true;
}
} // namespace

juce::AudioBuffer<float> BlockResampler::convert(const juce::AudioBuffer<float> &input,
                                                 int fromRate, int toRate)
{
  converted = reused = 0;
  const int channels = input.getNumChannels();
  const int samples = input.getNumSamples();
  if (channels <= 0 || samples <= 0 || fromRate <= 0 || toRate <= 0 || fromRate == toRate)
    return AudioResampler::resample(input, fromRate, toRate);

  const long long divisor = std::gcd(fromRate, toRate);
  const long long stepIn = fromRate / divisor, stepOut = toRate / divisor;
  const long long blockIn =
      stepIn * std::max<long long>(1, std::llround(kBlockSeconds * fromRate / static_cast<double>(stepIn)));
  const long long padIn = stepIn * ((kPadSamples + stepIn - 1) / stepIn);
  const long long blockOut = blockIn / stepIn * stepOut;
  const long long padOut = padIn / stepIn * stepOut;
  const long long pieceIn = blockIn + 2 * padIn, pieceOut = blockOut + 2 * padOut;
  // As AudioResampler::resample.
  const long long outputSamples =
      std::max<long long>(1, std::llround(static_cast<double>(samples) * toRate / fromRate));
  if (pieceIn > std::numeric_limits<int>::max() || outputSamples > std::numeric_limits<int>::max())
    return AudioResampler::resample(input, fromRate, toRate);

  juce::AudioBuffer<float> output(channels, static_cast<int>(outputSamples));
  output.clear();

  const bool comparable = lastFrom == fromRate && lastTo == toRate &&
                          lastInput.getNumChannels() == channels;
  // Where the input ends is read by the pads of the blocks near it.
  const int lastSamples = lastInput.getNumSamples();

  std::vector<float> piece(static_cast<size_t>(pieceIn));
  std::vector<float> result(static_cast<size_t>(pieceOut));
  std::vector<std::unique_ptr<r8b::CDSPResampler24>> converters;
  const auto converterFor = [&](int channel) -> r8b::CDSPResampler24 & {
    if (converters.empty())
      converters.resize(static_cast<size_t>(channels));
    auto &c = converters[static_cast<size_t>(channel)];
    if (c == nullptr)
      // Fed in short runs: past its input, oneshot feeds zeros in runs of
      // this length until the output is full, and a run of the whole piece
      // took the conversion of a song from 0.25 s whole to 0.65 s in blocks.
      c = std::make_unique<r8b::CDSPResampler24>(fromRate, toRate, kFeedSamples,
                                                 kTransitionBandPercent);
    return *c;
  };

  for (long long blockStart = 0, outStart = 0; outStart < outputSamples;
       blockStart += blockIn, outStart += blockOut)
  {
    const long long spanFrom = blockStart - padIn, spanTo = blockStart + blockIn + padIn;
    const int readFrom = static_cast<int>(std::clamp<long long>(spanFrom, 0, samples));
    const int readTo = static_cast<int>(std::clamp<long long>(spanTo, 0, samples));
    const int count = static_cast<int>(std::min<long long>(blockOut, outputSamples - outStart));

    // The same input, read the same way (the span reaches past the end of
    // both or of neither, at the same place), as the last time.
    const bool sameEnd = spanTo <= std::min(samples, lastSamples) ||
                         (samples == lastSamples);
    if (comparable && sameEnd && readTo <= lastSamples &&
        outStart + count <= lastOutput.getNumSamples() &&
        sameSpan(input, lastInput, readFrom, readTo))
    {
      for (int channel = 0; channel < channels; ++channel)
        output.copyFrom(channel, static_cast<int>(outStart), lastOutput, channel,
                        static_cast<int>(outStart), count);
      ++reused;
      continue;
    }

    for (int channel = 0; channel < channels; ++channel)
    {
      std::fill(piece.begin(), piece.end(), 0.0f);
      if (readTo > readFrom)
        std::memcpy(piece.data() + (readFrom - spanFrom), input.getReadPointer(channel, readFrom),
                    static_cast<size_t>(readTo - readFrom) * sizeof(float));
      // oneshot leaves the converter cleared for the next piece.
      converterFor(channel).oneshot(piece.data(), static_cast<int>(pieceIn), result.data(),
                                    static_cast<int>(pieceOut));
      output.copyFrom(channel, static_cast<int>(outStart), result.data() + padOut, count);
    }
    ++converted;
  }

  lastInput.makeCopyOf(input);
  lastOutput.makeCopyOf(output);
  lastFrom = fromRate;
  lastTo = toRate;
  return output;
}
