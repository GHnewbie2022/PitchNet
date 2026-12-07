#pragma once

#include "../JuceHeader.h"

/**
 * A long buffer converted to another rate block by block, each block from
 * the input around it alone, so that what was converted the last time from
 * the same input is taken as it was (the user chose this, 2026-12-07, "那就
 * 甲吧").
 *
 * Why: the playback audio of a 48 kHz recording went to a 44.1 kHz device
 * converted whole after every edit - 4 minutes of song, about 0.3 s on the
 * message thread after each drag in the warp tool, the render bar standing at
 * 60-80% meanwhile (error - Lead_Rei, 2026-12-07; sampled in the App). An
 * edit changes a few seconds of it.
 *
 * Blocks: kBlockSeconds of input on a grid from the start, each converted
 * with kPadSamples (about; whole steps) of input either side and those parts
 * of the output dropped. A block and its pads are a whole number of steps
 * (the smallest input length that is a whole number of output samples), so
 * output sample k of a block is exactly input time k * from / to from the
 * block's start: the blocks meet without a seam and line up with a
 * conversion of the whole. Past the ends of the input the pads read zeros,
 * as a conversion of the whole does. The result's length is that of
 * AudioResampler::resample.
 *
 * A block is taken from the last conversion when its input and pads are the
 * same samples as then (and the rates, channels, and where the input ends,
 * which the pads read); the conversion depends on nothing else, so it is bit
 * for bit the block converted again.
 *
 * Not the same bit for bit as AudioResampler::resample of the whole: within
 * float rounding where the pads cover the filter (BlockResamplerTests).
 * Message thread (or any one thread at a time).
 */
class BlockResampler
{
public:
  static constexpr double kBlockSeconds = 1.0;
  static constexpr int kPadSamples = 8192;

  juce::AudioBuffer<float> convert(const juce::AudioBuffer<float> &input, int fromRate,
                                   int toRate);

  /** The last convert: blocks converted, and taken from the one before. */
  int lastConverted() const { return converted; }
  int lastReused() const { return reused; }

private:
  juce::AudioBuffer<float> lastInput, lastOutput;
  int lastFrom = 0, lastTo = 0;
  int converted = 0, reused = 0;
};
