#include "../Source/UI/PianoRoll/VisualWaveformEnvelope.h"
#include "TestAssert.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <random>

namespace
{
using namespace VisualWaveformEnvelope;

// The envelope as it was worked out until 2026-12-03: a running total of the
// squares over every sample, written out in full on every call.
std::vector<float> referenceBuild(const float *samples, int totalSamples,
                                  int startSample, int endSample, int pointCount,
                                  float displayWidthPixels, double sampleRate,
                                  float pixelsPerSecond, float gain,
                                  const std::vector<GainRegion> &gainRegions,
                                  const GainCurve *gainCurve)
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
        1, static_cast<int>(std::round(std::max(sampleRate * 0.012, samplesPerPixel * 10.0))));
    const int halfWindowSamples = windowSamples / 2;
    const auto levelAt = [&](int sample)
    {
        double value = static_cast<double>(samples[sample]) * gain;
        for (const auto &region : gainRegions)
            if (sample >= region.startSample && sample < region.endSample)
                value *= region.gain;
        if (gainCurve != nullptr)
        {
            const long long position = static_cast<long long>(sample) * gainCurve->curveRate /
                                       gainCurve->waveformRate;
            const long long index = position - gainCurve->startSample;
            if (index >= 0 && index < static_cast<long long>(gainCurve->gains.size()))
                value *= gainCurve->gains[static_cast<size_t>(index)];
        }
        return value;
    };
    // Since 2026-12-05, zoomed in: a Hann window 1.5 times as long (an odd
    // number of samples), sin squared, the weights of the samples it holds.
    if (windowSamples <= 1024)
    {
        const int length = static_cast<int>(std::lround(windowSamples * 1.5)) | 1;
        const float denominator = static_cast<float>(std::max(1, pointCount - 1));
        for (int point = 0; point < pointCount; ++point)
        {
            const int centre = static_cast<int>(std::round(
                startSample + (static_cast<double>(point) / denominator) * (endSample - startSample)));
            double total = 0.0, weights = 0.0;
            for (int j = 0; j < length; ++j)
            {
                const int sample = centre - length / 2 + j;
                if (sample < 0 || sample >= totalSamples)
                    continue;
                const double s = std::sin(3.14159265358979323846 * (j + 1) / (length + 1));
                const double v = levelAt(sample);
                total += s * s * v * v;
                weights += s * s;
            }
            values[static_cast<size_t>(point)] =
                weights > 0.0 ? std::min(1.0f, static_cast<float>(std::sqrt(total / weights)) * 1.75f) : 0.0f;
        }
        rejectSinglePointSpikes(values);
        smoothAttackRelease(values);
        return values;
    }
    const int prefixStartSample = std::max(0, startSample - halfWindowSamples - 1);
    const int prefixEndSample = std::min(totalSamples, endSample + halfWindowSamples + 1);
    std::vector<double> sumSquares(
        static_cast<size_t>(prefixEndSample - prefixStartSample + 1), 0.0);
    for (int sample = prefixStartSample; sample < prefixEndSample; ++sample)
    {
        double value = static_cast<double>(samples[sample]) * gain;
        for (const auto &region : gainRegions)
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
        const auto localIndex = static_cast<size_t>(sample - prefixStartSample + 1);
        sumSquares[localIndex] = sumSquares[localIndex - 1] + value * value;
    }
    const float denominator = static_cast<float>(std::max(1, pointCount - 1));
    for (int point = 0; point < pointCount; ++point)
    {
        const double samplePosition =
            startSample + (static_cast<double>(point) / denominator) * (endSample - startSample);
        const int centerSample = static_cast<int>(std::round(samplePosition));
        const int windowStart = std::max(prefixStartSample, centerSample - halfWindowSamples);
        const int windowEnd = std::min(prefixEndSample, centerSample + halfWindowSamples + 1);
        const double total = sumSquares[static_cast<size_t>(windowEnd - prefixStartSample)] -
                             sumSquares[static_cast<size_t>(windowStart - prefixStartSample)];
        values[static_cast<size_t>(point)] = std::min(
            1.0f, static_cast<float>(std::sqrt(total / std::max(1, windowEnd - windowStart))) * 1.75f);
    }
    rejectSinglePointSpikes(values);
    smoothAttackRelease(values);
    return values;
}

// 2026-12-05 (the user: the notes' edges shook at the highest zoom): a voice
// held at one level, 300 Hz with 14 overtones, at 2000 pixels a second. The
// even 12 ms window rose and fell 9.9 % once a period; the Hann window under
// 2 %. Zoomed out the even window stays (the same envelope as before).
void aSteadyVoiceHasASteadyEdge()
{
    constexpr int rate = 44100, total = rate / 2;
    std::vector<float> voice(static_cast<size_t>(total));
    for (int i = 0; i < total; ++i)
    {
        double v = 0.0;
        for (int k = 1; k < 15; ++k)
            v += 0.6 / k * std::sin(2.0 * 3.14159265358979323846 * 300.0 * k * i / rate + k);
        voice[static_cast<size_t>(i)] = static_cast<float>(0.3 * v);
    }
    const auto spread = [&](float pps)
    {
        const int start = rate / 10, end = total - rate / 10;
        const float width = static_cast<float>(end - start) / rate * pps;
        const int points = std::max(2, std::min(2048, static_cast<int>(std::ceil(width * 2.0f)) + 1));
        const auto values = build(voice.data(), total, start, end, points, width, rate, pps);
        // Away from the two ends the smoothing runs in from.
        const auto from = values.begin() + static_cast<long>(values.size() / 5);
        const auto to = values.end() - static_cast<long>(values.size() / 5);
        const auto [low, high] = std::minmax_element(from, to);
        double mean = 0.0;
        for (auto it = from; it != to; ++it)
            mean += *it;
        mean /= static_cast<double>(to - from);
        return (*high - *low) / mean;
    };
    const double nearest = spread(2000.0f), near = spread(430.0f);
    std::printf("a steady voice's edge: %.2f %% at 2000 points a second, %.2f %% at 430\n",
                100.0 * nearest, 100.0 * near);
    CHECK(nearest < 0.02);
    CHECK(near < 0.02);
}

// 2026-12-03 (zoomed all the way out the view stuttered): the squares are
// summed a block at a time. The envelope is the one worked out sample by
// sample before, rounding aside, for every kind of call the views make -
// a note a few pixels wide with the whole song in view, one filling the view,
// windows cut at either end of the recording, gains of every kind.
void theSameEnvelopeSummedByBlocks()
{
    constexpr double rate = 44100.0;
    constexpr int total = 44100 * 40;
    std::vector<float> song(static_cast<size_t>(total), 0.0f);
    std::mt19937 random(7);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    // Phrases of a voice (a tone with its overtones, swelling and fading),
    // breaths of noise, silences between.
    for (int at = 0; at < total;)
    {
        const int length = static_cast<int>(rate * (0.2 + 2.5 * unit(random)));
        const float level = 0.05f + 0.9f * unit(random);
        const float hz = 120.0f + 700.0f * unit(random);
        const bool breath = unit(random) < 0.25f;
        for (int i = 0; i < length && at + i < total; ++i)
        {
            const float shape = std::sin(3.14159265f * static_cast<float>(i) / static_cast<float>(length));
            const float t = static_cast<float>(i) / static_cast<float>(rate);
            const float tone = breath ? (unit(random) * 2.0f - 1.0f) * 0.3f
                                      : 0.7f * std::sin(6.2831853f * hz * t) +
                                            0.3f * std::sin(6.2831853f * 2.0f * hz * t);
            song[static_cast<size_t>(at + i)] = level * shape * tone;
        }
        at += length + static_cast<int>(rate * 0.6 * unit(random));
    }
    GainCurve curve;
    curve.startSample = 3000;
    curve.curveRate = 44100;
    curve.waveformRate = 44100;
    curve.gains.resize(200000);
    for (size_t i = 0; i < curve.gains.size(); ++i)
        curve.gains[i] = 0.5f + 0.5f * std::sin(static_cast<float>(i) * 1.0e-4f);
    GainCurve halfRate = curve;
    halfRate.curveRate = 22050;

    float worst = 0.0f;
    int cases = 0;
    const auto compare = [&](int start, int end, int points, float width, float pps,
                             float gain, const std::vector<GainRegion> &regions,
                             const GainCurve *gains)
    {
        const auto mine = build(song.data(), total, start, end, points, width, rate, pps,
                                true, gain, regions, gains);
        const auto theirs = referenceBuild(song.data(), total, start, end, points, width,
                                           rate, pps, gain, regions, gains);
        CHECK(mine.size() == theirs.size());
        for (size_t i = 0; i < mine.size(); ++i)
            worst = std::max(worst, std::abs(mine[i] - theirs[i]));
        ++cases;
    };
    // The whole song in a view 1400 points wide, note by note, as at full
    // zoom-out (5.7 points a second); then nearer in.
    for (const float pps : {5.7f, 20.0f, 100.0f, 700.0f, 3000.0f})
        for (int note = 0; note < 40; ++note)
        {
            const int start = static_cast<int>(unit(random) * (total - 1));
            const int length = 1 + static_cast<int>(unit(random) * rate * 3.0);
            const float width = static_cast<float>(length / rate) * pps;
            const int points = std::max(2, std::min(2048, static_cast<int>(std::ceil(width * 2.0f)) + 1));
            compare(start, start + length, points, width, pps, 1.0f, {}, nullptr);
        }
    // At either end of the recording, past its end, a single sample.
    compare(0, 5000, 50, 20.0f, 100.0f, 1.0f, {}, nullptr);
    compare(total - 3000, total + 4000, 64, 12.0f, 50.0f, 1.0f, {}, nullptr);
    compare(total - 1, total, 2, 1.0f, 5.7f, 1.0f, {}, nullptr);
    compare(0, total, 2048, 1400.0f, 1400.0f / 40.0f, 1.0f, {}, nullptr);
    compare(1, 2, 2, 0.5f, 5.7f, 1.0f, {}, nullptr);
    // Gains: the whole note, a stretch of it, a curve at either rate.
    compare(10000, 120000, 300, 150.0f, 60.0f, 0.3f, {}, nullptr);
    compare(10000, 120000, 300, 150.0f, 60.0f, 1.0f, {{20000, 50000, 2.5f}}, nullptr);
    compare(1000, 150000, 900, 450.0f, 130.0f, 1.0f, {}, &curve);
    compare(1000, 150000, 900, 450.0f, 130.0f, 0.8f, {{0, 9000, 0.0f}}, &halfRate);
    std::printf("summed by blocks: %d envelopes, largest difference %.2e\n", cases, worst);
    CHECK(cases == 209);
    CHECK(worst < 1.0e-5f);

    // The song with every note of it in view: faster than before (printed;
    // the time on a busy machine proves nothing either way).
    std::vector<std::pair<int, int>> notes;
    for (int at = 0; at + 44100 <= total; at += 44100)
        notes.emplace_back(at, at + 40000);
    const auto time = [&](bool reference)
    {
        const auto began = std::chrono::steady_clock::now();
        float sink = 0.0f;
        for (int repeat = 0; repeat < 5; ++repeat)
            for (const auto &[from, to] : notes)
            {
                const float width = static_cast<float>((to - from) / rate) * 5.7f;
                const int points = static_cast<int>(std::ceil(width * 2.0f)) + 1;
                const auto values = reference
                    ? referenceBuild(song.data(), total, from, to, points, width, rate, 5.7f, 1.0f, {}, nullptr)
                    : build(song.data(), total, from, to, points, width, rate, 5.7f);
                sink += values.empty() ? 0.0f : values.front();
            }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
        return std::make_pair(ms / 5.0, sink);
    };
    const auto before = time(true);
    const auto after = time(false);
    std::printf("40 s of notes at full zoom-out: %.2f ms a repaint before, %.2f ms now\n",
                before.first, after.first);
}
} // namespace

int main()
{
    theSameEnvelopeSummedByBlocks();
    aSteadyVoiceHasASteadyEdge();
    std::vector<float> samples(48000, 0.1f);
    const auto envelope = [&](float gain, const std::vector<GainRegion>& regions = {}) {
        return build(samples.data(), static_cast<int>(samples.size()), 0, 48000,
                     1000, 1000.0f, 48000.0, 1000.0f, true, gain, regions);
    };
    const auto unity = envelope(1.0f);
    const auto louder = envelope(2.0f);
    const auto quieter = envelope(0.5f);
    const auto muted = envelope(0.0f);
    for (size_t i = 0; i < unity.size(); ++i)
    {
        CHECK(std::abs(louder[i] - 2.0f * unity[i]) < 1e-5f);
        CHECK(std::abs(quieter[i] - 0.5f * unity[i]) < 1e-5f);
        CHECK(muted[i] == 0.0f);
    }
    // A selected note changes only its interval in the background waveform.
    const auto regional = envelope(1.0f, {{12000, 24000, 2.0f}});
    CHECK(std::abs(regional[375] - louder[375]) < 1e-5f);
    CHECK(std::abs(regional[100] - unity[100]) < 1e-5f);
    CHECK(std::abs(regional[800] - unity[800]) < 1e-5f);
    // Apply gain before visual saturation, so reducing a loud signal works.
    std::fill(samples.begin(), samples.end(), 1.0f);
    const auto reduced = envelope(0.1f);
    CHECK(std::abs(reduced[500] - 0.175f) < 1e-5f);
    std::cout << "Visual waveform envelope tests passed\n";
}
