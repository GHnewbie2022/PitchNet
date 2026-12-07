#pragma once

#include "../JuceHeader.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

/**
 * Floats into the integers of a 16- or 24-bit file (export). JUCE's writer
 * scales to 32 bits and then drops the low bits, which rounds every sample
 * down: at 16 bits an error that follows the signal (distortion on quiet
 * passages and fades) plus half a step of DC.
 *
 * Here each sample is rounded to the nearest step of the file itself, and at
 * 16 bits TPDF dither of ±1 step (two uniform values added, flat spectrum)
 * goes in before it: the error then no longer depends on the signal at all
 * and is a steady noise of half a step RMS, -96.3 dBFS. At 24 bits nothing is added (the
 * user, 2026-12-07: "24 轉 16 要加入高品質 dither，16 轉 24 不用"); its
 * rounding error is at -149 dBFS RMS.
 *
 * The noise is the same on every export of the same audio (a fixed seed per
 * channel), so two exports null.
 */
namespace requantize
{
/** Whether `bits` gets dither. */
inline bool dithers(int bits) { return bits <= 16; }

/** One channel to integers of `bits`, left-justified in 32 bits as
 *  AudioFormatWriter::write takes them. */
inline void channel(const float* in, int* out, int samples, int bits, std::uint32_t& seed)
{
    const double scale = std::ldexp(1.0, bits - 1);
    const double top = scale - 1.0, bottom = -scale;
    const int shift = 32 - bits;
    const bool dither = dithers(bits);
    const auto uniform = [&seed]() {
        // xorshift32: a step of the same sequence for every export.
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return static_cast<double>(seed) / 4294967296.0 - 0.5; // [-0.5, 0.5)
    };
    for (int i = 0; i < samples; ++i)
    {
        double v = static_cast<double>(in[i]) * scale;
        if (dither)
            v += uniform() + uniform();
        // Ties to even: a float of a loud signal falls on a half step often
        // (its mantissa reaches only 1 - 2 bits past 24), and rounding every
        // half up would leave a DC of a sixth of a step.
        const double q = std::clamp(std::nearbyint(v), bottom, top);
        out[i] = static_cast<int>(static_cast<std::uint32_t>(static_cast<std::int32_t>(q)) << shift);
    }
}

inline constexpr std::uint32_t kSeed = 0x9e3779b9u;

/** `audio` into `writer` at `bits`: rounded (and dithered at 16 bits) by
 *  the above when bits is 16 or 24 and the writer takes integers; otherwise
 *  as JUCE writes it (32-bit float, lossy formats). */
inline bool write(juce::AudioFormatWriter& writer, const juce::AudioBuffer<float>& audio, int bits)
{
    if (writer.isFloatingPoint() || (bits != 16 && bits != 24))
        return writer.writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples());
    constexpr int kBlock = 4096;
    const int channels = audio.getNumChannels();
    std::vector<std::vector<int>> data(static_cast<size_t>(channels), std::vector<int>(kBlock));
    std::vector<const int*> pointers(static_cast<size_t>(channels) + 1, nullptr);
    std::vector<std::uint32_t> seeds(static_cast<size_t>(channels));
    for (int c = 0; c < channels; ++c)
    {
        seeds[static_cast<size_t>(c)] = kSeed + 0x6d2b79f5u * static_cast<std::uint32_t>(c);
        pointers[static_cast<size_t>(c)] = data[static_cast<size_t>(c)].data();
    }
    for (int done = 0; done < audio.getNumSamples();)
    {
        const int n = std::min(kBlock, audio.getNumSamples() - done);
        for (int c = 0; c < channels; ++c)
            channel(audio.getReadPointer(c, done), data[static_cast<size_t>(c)].data(), n, bits,
                    seeds[static_cast<size_t>(c)]);
        if (!writer.write(pointers.data(), n))
            return false;
        done += n;
    }
    return true;
}
} // namespace requantize
