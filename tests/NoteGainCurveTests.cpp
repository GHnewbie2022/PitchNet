#include "../Source/Utils/NoteGainCurve.h"
#include "../Source/Utils/NoteAmplitude.h"
#include "TestAssert.h"
#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <random>

// The build as it was (a running sum from the build's start), to compare.
static std::vector<float> runningSumBuild(const std::vector<NoteGainCurve::Region>& regions,
                                          int start, int count, int totalSamples, int hopSize)
{
    const int half = std::max(64, hopSize / 2) / 2;
    const int first = std::max(0, start - half);
    const int end = std::min(totalSamples, start + count + half);
    std::vector<float> raw(static_cast<size_t>(end - first), 1.0f);
    for (const auto& region : regions)
    {
        const float gain = NoteGainCurve::linearGain(region.db);
        for (int i = std::max(first, region.start); i < std::min(end, region.end); ++i)
            raw[static_cast<size_t>(i - first)] *= gain;
    }
    const auto at = [&](int i) {
        return static_cast<double>(raw[static_cast<size_t>(std::clamp(i, first, end - 1) - first)]);
    };
    double sum = 0.0;
    for (int i = start - half; i <= start + half; ++i)
        sum += at(i);
    std::vector<float> result(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i)
    {
        result[static_cast<size_t>(i)] = static_cast<float>(sum / (2 * half + 1));
        sum -= at(start + i - half);
        sum += at(start + i + half + 1);
    }
    return result;
}

// Random notes' gains (-60 to +12 dB, some overlapping, some a few samples
// long) over a track: the curve the same bit for bit wherever a build
// starts, the same as the running sum (its sums are exact at these gains),
// and each sample the plain average of its window.
static void theSameWhereverItStarts()
{
    using namespace NoteGainCurve;
    std::mt19937 random(7);
    constexpr int total = 200000, hop = 512;
    std::vector<Region> regions;
    for (int i = 0; i < 300; ++i)
    {
        const int a = static_cast<int>(random() % total);
        const int length = i % 10 == 0 ? 1 + static_cast<int>(random() % 50) : 200 + static_cast<int>(random() % 4000);
        const float db = i % 7 == 0 ? -60.0f : -24.0f + static_cast<float>(random() % 3600) / 100.0f;
        regions.push_back({a, std::min(total, a + length), db});
    }
    // Edges within a window of the track's ends.
    regions.push_back({10, 70, -12.0f});
    regions.push_back({0, 40, 3.0f});
    regions.push_back({total - 60, total - 5, 6.0f});
    const auto whole = build(regions, 0, total, total, hop);
    const auto old = runningSumBuild(regions, 0, total, total, hop);
    CHECK(std::memcmp(whole.data(), old.data(), whole.size() * sizeof(float)) == 0);
    for (const int start : {1, 127, 128, 129, 5000, 123457, total - 300})
    {
        const int count = std::min(total - start, 7000);
        const auto part = build(regions, start, count, total, hop);
        CHECK(std::memcmp(part.data(), whole.data() + start, part.size() * sizeof(float)) == 0);
    }
    // The plain average, at some samples (the ends included).
    const int half = std::max(64, hop / 2) / 2;
    std::vector<float> raw(total, 1.0f);
    for (const auto& r : regions)
        for (int i = r.start; i < r.end; ++i)
            raw[static_cast<size_t>(i)] *= linearGain(r.db);
    for (const int at : {0, 1, 100, 77777, 150001, total - 1})
    {
        double sum = 0.0;
        for (int i = at - half; i <= at + half; ++i)
            sum += raw[static_cast<size_t>(std::clamp(i, 0, total - 1))];
        CHECK(std::abs(whole[static_cast<size_t>(at)] - static_cast<float>(sum / (2 * half + 1))) <= 1.0e-7f * whole[static_cast<size_t>(at)]);
    }
    std::cout << "gain curve: the same wherever it starts, and as the running sum\n";
}

int main()
{
    theSameWhereverItStarts();
    AudioData audio;
    audio.originalWaveform.setSize(2, 2 * HOP_SIZE);
    audio.waveform.setSize(2, 2 * HOP_SIZE);
    audio.waveform.clear();
    for (int channel = 0; channel < 2; ++channel)
        for (int sample = 0; sample < 2 * HOP_SIZE; ++sample)
            audio.originalWaveform.setSample(channel, sample, sample < HOP_SIZE ? 0.25f : 0.5f);
    Note left(0, 1, 60.0f), right(1, 2, 60.0f), merged(0, 2, 60.0f);
    NoteAmplitude::update(left, audio);
    NoteAmplitude::update(right, audio);
    NoteAmplitude::update(merged, audio);
    CHECK(std::abs(left.getSourceAmplitude() - 0.25f) < 1e-6f);
    CHECK(std::abs(right.getSourceAmplitude() - 0.5f) < 1e-6f);
    CHECK(std::abs(merged.getSourceAmplitude() - std::sqrt(0.15625f)) < 1e-6f);
    merged.setVolumeDb(6.0f);
    NoteAmplitude::update(merged, audio);
    CHECK(std::abs(merged.getSourceAmplitude() - std::sqrt(0.15625f)) < 1e-6f);
    Note empty(2, 3, 60.0f);
    NoteAmplitude::update(empty, audio);
    CHECK(empty.getSourceAmplitude() == 0.0f);

    using namespace NoteGainCurve;
    constexpr int count = 4096, hop = 256;
    const std::vector<Region> before{{512, 2048, -60.0f}, {2048, 3072, -3.0f}};
    const std::vector<Region> after{{512, 2048, 6.0f}, {2048, 3072, -3.0f}};
    const auto oldGain = build(before, 0, count, count, hop);
    const auto newGain = build(after, 0, count, count, hop);
    const auto crop = build(after, 448, 1664, count, hop);
    for (int i = 0; i < count; ++i)
    {
        // Direct gain edits match rendering from the same ungained audio,
        // including boundaries, and can be undone even from -60 dB.
        const float dry = 0.25f * std::sin(i * 0.1f);
        const float original = dry * oldGain[i];
        const float edited = original * (newGain[i] / oldGain[i]);
        assert(std::abs(edited - dry * newGain[i]) < 1e-6f);
        assert(std::abs(edited * (oldGain[i] / newGain[i]) - original) < 1e-6f);
        if (i < 448 || i >= 2112)
            assert(oldGain[i] == newGain[i]);
    }
    for (size_t i = 0; i < crop.size(); ++i)
        assert(std::abs(crop[i] - newGain[i + 448]) < 1e-6f);
    assert(std::abs(oldGain[1000] - 0.001f) < 1e-6f);
    assert(newGain[512] > 1.0f && newGain[512] < linearGain(6.0f));
    const auto overlap = build({{0, count, 6.0f}, {0, count, -6.0f}}, 0, count, count, hop);
    for (float gain : overlap) assert(std::abs(gain - 1.0f) < 1e-6f);
    assert(build({}, 0, 0, 0, hop).empty());
    const auto shortNote = build({{0, 1, -60.0f}}, 0, 1, 1, hop);
    assert(shortNote.size() == 1 && std::abs(shortNote[0] - 0.001f) < 1e-6f);
    const auto neutral = build({}, 0, count, count, hop);
    for (float gain : neutral) assert(gain == 1.0f);
    std::cout << "Note gain curve tests passed\n";
}
