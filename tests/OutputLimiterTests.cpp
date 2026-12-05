// The output limiter (Source/Audio/OutputLimiter.h): the rule inside a
// half-cycle, nothing changed under the ceiling, the block-by-block form the
// same as the whole, and the playback engine putting out the limited mix -
// its stop fade too.
#include "TestAssert.h"

#include "../Source/Audio/AudioEngine.h"
#include "../Source/Audio/OutputLimiter.h"

#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

namespace
{
constexpr double kRate = 48000.0;
constexpr double kPi = 3.14159265358979323846;
constexpr float kCeiling = outputlimiter::kCeiling;

std::vector<float> limited(std::vector<float> x, double rate = kRate)
{
    outputlimiter::limit(x.data(), static_cast<int>(x.size()), rate);
    return x;
}

// A song-like signal: tones, a low one, noise, a stretch near DC (no
// crossing for longer than a half-cycle may be), loud enough to go over.
std::vector<float> loudSignal(int n, unsigned seed)
{
    std::mt19937 rng(seed);
    std::normal_distribution<double> noise(0.0, 0.15);
    std::vector<float> x(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i)
    {
        const double t = i / kRate;
        double v = 0.55 * std::sin(2 * kPi * 220 * t) + 0.35 * std::sin(2 * kPi * 37 * t + 1.0) +
                   0.25 * std::sin(2 * kPi * 3.0 * t) + noise(rng);
        if (i > n / 2 && i < n / 2 + 9000)
            v = 0.4 + 0.2 * std::sin(2 * kPi * 1.0 * t) + 0.05 * noise(rng); // no crossing for long
        x[static_cast<size_t>(i)] = static_cast<float>(v * 1.3);
    }
    return x;
}

// 1. Under the ceiling, sample for sample as it went in.
void underTheCeilingNothingChanges()
{
    auto x = loudSignal(48000, 1);
    float peak = 0.0f;
    for (float v : x)
        peak = std::max(peak, std::abs(v));
    for (auto &v : x)
        v *= 0.98f * kCeiling / peak;
    const auto y = limited(x);
    for (size_t i = 0; i < x.size(); ++i)
        CHECK(y[i] == x[i]);
    std::printf("  1. under the ceiling: unchanged\n");
}

// 2. One half-cycle, as Invisible Limiter G3 was measured to do it (a
// half-cycle of the test song): the rise to a first peak under the ceiling
// untouched, each later record peak on the ceiling, a straight line between
// them, the peak's gain held to the crossing, the next half-cycle untouched.
void theRuleInsideAHalfCycle()
{
    const std::vector<float> x = {
        -0.2936f, -0.0477f, 0.0524f, 0.1346f, 0.2051f, 0.2682f, 0.3306f, 0.3955f, 0.4753f,
        0.5661f,  0.6641f,  0.7760f, 0.8951f, 0.9538f, 0.9366f, 0.9732f, 1.0009f, 0.9956f,
        0.9974f,  1.0537f,  1.1084f, 1.1090f, 1.1333f, 1.1267f, 1.0585f, 0.9434f, 0.8279f,
        0.7131f,  0.5673f,  0.3984f, 0.2565f, 0.1229f, -0.0274f, -0.1661f};
    const auto y = limited(x);
    const auto gain = [&](int i) { return static_cast<double>(y[static_cast<size_t>(i)]) / x[static_cast<size_t>(i)]; };
    for (int i = 0; i <= 13; ++i) // up to the first peak (0.9538): untouched
        CHECK(y[static_cast<size_t>(i)] == x[static_cast<size_t>(i)]);
    // the nodes: 13 (under), 16 and 22 (record local maxima; 20 and 21 are
    // not local maxima) - on the ceiling
    CHECK(std::abs(y[16] - kCeiling) < 1.0e-6f);
    CHECK(std::abs(y[22] - kCeiling) < 1.0e-6f);
    // straight lines between them, never letting a sample over
    const double g13 = 1.0, g16 = kCeiling / 1.0009, g22 = kCeiling / 1.1333;
    CHECK(std::abs(gain(14) - (g13 + (g16 - g13) / 3)) < 1.0e-5);
    CHECK(std::abs(gain(18) - (g16 + (g22 - g16) / 3)) < 1.0e-5);
    CHECK(std::abs(gain(19) - (g16 + (g22 - g16) / 2)) < 1.0e-5);
    CHECK(std::abs(y[20] - kCeiling) < 1.0e-6f); // the line would put 20 and 21 over
    CHECK(std::abs(y[21] - kCeiling) < 1.0e-6f);
    for (int i = 22; i <= 31; ++i) // the peak's gain to the crossing
        CHECK(std::abs(gain(i) - g22) < 1.0e-5);
    CHECK(y[32] == x[32] && y[33] == x[33]);
    std::printf("  2. inside a half-cycle: the measured rule\n");
}

// 3. Falling peaks after the highest one: each a node too, the gain back up
// to 1 at the first one under the ceiling and held there.
void theFallingSide()
{
    // (the song's: peak 1.0484, then 0.9675 under the ceiling)
    const std::vector<float> x = {0.0595f, 0.5092f, 0.9006f, 1.0151f, 1.0446f, 1.0435f, 1.0484f,
                                  1.0164f, 0.9755f, 0.9573f, 0.9675f, 0.9458f, 0.5276f, 0.0376f,
                                  -0.1f};
    const auto y = limited(x);
    const double gPeak = kCeiling / 1.0484, g4 = kCeiling / 1.0446;
    const auto gain = [&](int i) { return static_cast<double>(y[static_cast<size_t>(i)]) / x[static_cast<size_t>(i)]; };
    for (int i = 0; i <= 4; ++i) // the first node (4) held back to the crossing
        CHECK(std::abs(gain(i) - g4) < 1.0e-5);
    CHECK(std::abs(gain(5) - (g4 + gPeak) / 2) < 1.0e-5);
    CHECK(std::abs(gain(6) - gPeak) < 1.0e-5);
    for (int i = 7; i < 10; ++i) // 6 -> 10: from the peak's gain up to 1
    {
        const double want = gPeak + (1.0 - gPeak) * (i - 6) / 4.0;
        CHECK(std::abs(static_cast<double>(y[static_cast<size_t>(i)]) / x[static_cast<size_t>(i)] - want) < 1.0e-5);
    }
    for (int i = 10; i < static_cast<int>(x.size()); ++i)
        CHECK(y[static_cast<size_t>(i)] == x[static_cast<size_t>(i)]);
    std::printf("  3. the falling side: back to 1\n");
}

// 4. Never over the ceiling, whatever comes in; under it, untouched.
void neverOver()
{
    const auto x = loudSignal(96000, 2);
    const auto y = limited(x);
    int over = 0, changedUnder = 0;
    for (size_t i = 0; i < x.size(); ++i)
    {
        if (std::abs(y[i]) > kCeiling)
            ++over;
        if (std::abs(x[i]) <= kCeiling && std::abs(y[i]) > std::abs(x[i]))
            ++changedUnder; // never made louder
    }
    CHECK(over == 0 && changedUnder == 0);
    std::printf("  4. never over the ceiling, never louder\n");
}

// 5. Block by block, given what follows each block, the same as the whole -
// at any block sizes, through the long stretch with no crossing.
void blocksAreTheWhole()
{
    const auto x = loudSignal(96000, 3);
    const auto whole = limited(x);
    outputlimiter::Stream stream;
    const int ahead = outputlimiter::maxHalfCycle(kRate) + 600;
    stream.prepare(4096, ahead, kRate);
    std::mt19937 rng(7);
    std::uniform_int_distribution<int> sizes(1, 4096);
    std::vector<float> out, block, next(static_cast<size_t>(ahead));
    int at = 0;
    while (at < static_cast<int>(x.size()))
    {
        const int n = std::min(sizes(rng), static_cast<int>(x.size()) - at);
        block.assign(x.begin() + at, x.begin() + at + n);
        for (int k = 0; k < ahead; ++k)
            next[static_cast<size_t>(k)] = at + n + k < static_cast<int>(x.size()) ? x[static_cast<size_t>(at + n + k)] : 0.0f;
        CHECK(stream.process(block.data(), n, next.data(), ahead));
        // the gains given for what follows are the ones it then gets
        for (int k = 0; k < 600 && at + n + k < static_cast<int>(x.size()); ++k)
            CHECK(outputlimiter::apply(next[static_cast<size_t>(k)], stream.futureGain(k)) ==
                  whole[static_cast<size_t>(at + n + k)]);
        out.insert(out.end(), block.begin(), block.end());
        at += n;
    }
    for (size_t i = 0; i < x.size(); ++i)
        CHECK(out[i] == whole[i]);
    std::printf("  5. block by block: the same as the whole\n");
}

// 6. The playback engine: a voice and a layer that go over together come
// out as the limited sum; with the limiter off, as the plain sum.
juce::AudioBuffer<float> sine(int samples, double hz, double level)
{
    juce::AudioBuffer<float> b(1, samples);
    for (int i = 0; i < samples; ++i)
        b.setSample(0, i, static_cast<float>(level * std::sin(2 * kPi * hz * i / kRate)));
    return b;
}

juce::AudioBuffer<float> play(AudioEngine &engine, int blocks, int blockSize)
{
    juce::AudioBuffer<float> out(2, blocks * blockSize), block(2, blockSize);
    for (int k = 0; k < blocks; ++k)
    {
        juce::AudioSourceChannelInfo info(&block, 0, blockSize);
        engine.getNextAudioBlock(info);
        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom(ch, k * blockSize, block, ch, 0, blockSize);
    }
    return out;
}

void theEnginePlaysItLimited()
{
    const int length = static_cast<int>(kRate * 2);
    const auto voice = sine(length, 220.0, 0.7);
    const auto band = sine(length, 330.0, 0.6);
    for (const bool on : {true, false})
    {
        AudioEngine engine;
        engine.setEdgeFades(false);
        engine.setOutputLimiter(on);
        engine.prepareToPlay(480, kRate);
        engine.loadWaveform(voice, static_cast<int>(kRate), false);
        engine.setLayer("band", band, static_cast<int>(kRate));
        engine.setLayerAudible("band", true);
        engine.setLayerGainDb("band", 0.0f);
        engine.play();
        const int blocks = 150;
        const auto out = play(engine, blocks, 480);
        std::vector<float> sum(static_cast<size_t>(blocks * 480));
        for (size_t i = 0; i < sum.size(); ++i)
            sum[i] = voice.getSample(0, static_cast<int>(i)) + band.getSample(0, static_cast<int>(i));
        // what the limiter is given past the end of the played part: the rest of the song
        std::vector<float> longer(static_cast<size_t>(length));
        for (int i = 0; i < length; ++i)
            longer[static_cast<size_t>(i)] = voice.getSample(0, i) + band.getSample(0, i);
        const auto want = on ? limited(longer) : longer;
        double worst = 0.0, peak = 0.0;
        for (int ch = 0; ch < 2; ++ch)
            for (size_t i = 0; i < sum.size(); ++i)
            {
                worst = std::max(worst, std::abs(static_cast<double>(out.getSample(ch, static_cast<int>(i))) - want[i]));
                peak = std::max(peak, std::abs(static_cast<double>(out.getSample(ch, static_cast<int>(i)))));
            }
        std::printf("     limiter %s: largest difference %.2e, peak %.4f\n", on ? "on" : "off", worst, peak);
        CHECK(worst < 1.0e-6);
        CHECK(on ? peak <= kCeiling : peak > 1.0);
    }
    std::printf("  6. the engine: the mix limited as it plays\n");
}

// 7. Stopped where it is loud: the stop fade goes out limited, never over.
void theStopFadeIsLimited()
{
    const int length = static_cast<int>(kRate * 2);
    const auto voice = sine(length, 220.0, 0.7);
    const auto band = sine(length, 330.0, 0.6);
    AudioEngine engine;
    engine.prepareToPlay(512, kRate);
    engine.loadWaveform(voice, static_cast<int>(kRate), false);
    engine.setLayer("band", band, static_cast<int>(kRate));
    engine.setLayerAudible("band", true);
    engine.setLayerGainDb("band", 0.0f);
    engine.play();
    const auto playing = play(engine, 40, 512);
    engine.pause();
    const auto after = play(engine, 4, 512);
    double peak = 0.0, tail = 0.0;
    for (int ch = 0; ch < 2; ++ch)
    {
        for (int i = 0; i < playing.getNumSamples(); ++i)
            peak = std::max(peak, std::abs(static_cast<double>(playing.getSample(ch, i))));
        for (int i = 0; i < after.getNumSamples(); ++i)
        {
            peak = std::max(peak, std::abs(static_cast<double>(after.getSample(ch, i))));
            tail = std::max(tail, std::abs(static_cast<double>(after.getSample(ch, i))));
        }
    }
    std::printf("     peak %.4f, stop fade's peak %.4f\n", peak, tail);
    CHECK(peak <= kCeiling);
    CHECK(tail > 0.3); // there is a fade, and it was loud
    CHECK(std::abs(after.getSample(0, 1000)) < 1.0e-6f); // and it is over
    std::printf("  7. the stop fade: limited\n");
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    std::printf("OutputLimiterTests\n");
    underTheCeilingNothingChanges();
    theRuleInsideAHalfCycle();
    theFallingSide();
    neverOver();
    blocksAreTheWhole();
    theEnginePlaysItLimited();
    theStopFadeIsLimited();
    std::printf("all passed\n");
    return 0;
}
