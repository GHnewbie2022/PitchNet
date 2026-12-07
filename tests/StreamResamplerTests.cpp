// The wizard preview's sample-rate conversion (Utils/StreamResampler.h; the
// user, 2026-12-07: "預聽不要用便宜做法"): r8brain fed a block at a time,
// in time with the source, free of aliasing, the same however it is pulled.
#include "TestAssert.h"

#include "../Source/Utils/StreamResampler.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;

juce::AudioBuffer<float> tone(double hz, double rate, int samples, float level = 0.5f)
{
    juce::AudioBuffer<float> x(2, samples);
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < samples; ++i)
            x.setSample(c, i, level * static_cast<float>(std::sin(2 * kPi * hz * i / rate + c)));
    return x;
}

/** `total` samples pulled `sizes` at a time, round and round. */
juce::AudioBuffer<float> pullAll(StreamResampler& r, int total, const std::vector<int>& sizes)
{
    juce::AudioBuffer<float> out(2, total);
    out.clear();
    for (int done = 0, k = 0; done < total; ++k)
    {
        const int n = std::min(sizes[static_cast<size_t>(k) % sizes.size()], total - done);
        r.pull(out, done, n);
        done += n;
    }
    return out;
}

double worstDb(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, int from, int to)
{
    double worst = 0.0;
    for (int c = 0; c < 2; ++c)
        for (int i = from; i < to; ++i)
            worst = std::max(worst, std::abs(static_cast<double>(a.getSample(c, i)) - b.getSample(c, i)));
    return 20.0 * std::log10(worst + 1e-30);
}

// 1 kHz at 44.1 kHz comes out at 48 kHz on time: sample n is the tone at
// n / 48000 s.
void keepsTime()
{
    auto in = tone(1000.0, 44100.0, 44100);
    juce::MemoryAudioSource source(in, false);
    StreamResampler r;
    r.prepare(&source, 44100.0, 48000.0, 2, 512);
    const auto out = pullAll(r, 40000, {512});
    const auto expected = tone(1000.0, 48000.0, 40000);
    const double err = worstDb(out, expected, 2000, 38000);
    std::printf("  44.1 -> 48 kHz, 1 kHz off the tone by at most %.1f dB\n", err);
    CHECK(err < -90.0);
}

// 23 kHz at 48 kHz has no place at 44.1 kHz (Nyquist 22.05): filtered out,
// where an interpolator would fold it down to 21.1 kHz.
void leavesNoAlias()
{
    auto in = tone(23000.0, 48000.0, 48000);
    juce::MemoryAudioSource source(in, false);
    StreamResampler r;
    r.prepare(&source, 48000.0, 44100.0, 2, 512);
    const auto out = pullAll(r, 40000, {512});
    const double level = 20.0 * std::log10(out.getMagnitude(0, 4000, 32000) / 0.5 + 1e-30);
    std::printf("  23 kHz into 44.1 kHz: %.1f dB left\n", level);
    CHECK(level < -100.0);
}

// Pulled in any sizes - odd ones, some over the input block - the samples
// are the same.
void sameHoweverPulled()
{
    auto in = tone(3000.0, 44100.0, 44100);
    juce::MemoryAudioSource a(in, false), b(in, false);
    StreamResampler ra, rb;
    ra.prepare(&a, 44100.0, 48000.0, 2, 2048);
    rb.prepare(&b, 44100.0, 48000.0, 2, 2048);
    const auto even = pullAll(ra, 30000, {512});
    const auto odd = pullAll(rb, 30000, {1, 7, 2048, 333, 1500, 64});
    CHECK(even == odd);
}

// Moved history() before a place and reset: from its first sample the
// output is the tone at that place, as if it had played on from the start -
// nothing of before, and no start through the filter from silence.
void startsAgainAfterReset()
{
    auto in = tone(1000.0, 44100.0, 88200);
    juce::MemoryAudioSource moved(in, false);
    StreamResampler r;
    r.prepare(&moved, 44100.0, 48000.0, 2, 512);
    CHECK(r.history() > 0 && r.history() % 147 == 0);
    pullAll(r, 10000, {512});
    moved.setNextReadPosition(44100 - r.history()); // 1 s
    r.reset();
    const auto after = pullAll(r, 4000, {512});
    const auto expected = tone(1000.0, 48000.0, 4000); // whole cycles in 1 s
    const double err = worstDb(after, expected, 0, 4000);
    std::printf("  moved to 1 s: off the tone by at most %.1f dB from the first sample\n", err);
    CHECK(err < -90.0);
}

// The same rate: the source as it is.
void sameRatePassesThrough()
{
    auto in = tone(5000.0, 48000.0, 20000);
    juce::MemoryAudioSource source(in, false);
    StreamResampler r;
    r.prepare(&source, 48000.0, 48000.0, 2, 512);
    const auto out = pullAll(r, 20000, {512, 100});
    CHECK(worstDb(out, in, 0, 20000) < -200.0);
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    keepsTime();
    leavesNoAlias();
    sameHoweverPulled();
    startsAgainAfterReset();
    sameRatePassesThrough();
    std::printf("StreamResamplerTests passed\n");
    return 0;
}
