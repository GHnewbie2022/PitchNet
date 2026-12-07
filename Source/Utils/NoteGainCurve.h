#pragma once

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <vector>

namespace NoteGainCurve
{
struct Region { int start; int end; float db; };

// Keep the -60 dB endpoint finite so gain edits remain reversible.
inline float linearGain(float db) { return std::pow(10.0f, db / 20.0f); }

// The regions' gains (multiplied where they overlap, in their order),
// smoothed over a window of 2 * half + 1 samples, for samples [start,
// start + count). Past the ends of the track the first and last samples'
// gains go on.
//
// A sample's value depends on its window alone, not on where the build
// starts (the user chose this, 2026-12-07, "做 A3 然後 A1"): the curve is
// even between region edges, and each window adds up the even pieces it
// covers, left to right. A running sum, as before, carried its rounding from
// the build's start along, so a build from another start could differ in
// the last bit; and the warp layout built it for the whole track after every
// drag (15 ms for 4 minutes). Inside one piece the value is the piece's own.
inline std::vector<float> build(const std::vector<Region>& regions,
                                int start, int count, int totalSamples, int hopSize)
{
    if (count <= 0 || totalSamples <= 0)
        return {};
    const int half = std::max(64, hopSize / 2) / 2;
    const int width = 2 * half + 1;
    // The windows' reach, kept within the track.
    const int first = std::clamp(start - half, 0, totalSamples - 1);
    const int end = std::clamp(start + count + half, first + 1, totalSamples);

    // Even pieces of [first, end): cut at every region edge inside it.
    std::vector<int> cuts{ first, end };
    for (const auto& region : regions)
        for (const int edge : { region.start, region.end })
            if (edge > first && edge < end)
                cuts.push_back(edge);
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    const size_t pieces = cuts.size() - 1;
    std::vector<float> value(pieces, 1.0f);
    for (const auto& region : regions)
    {
        if (region.end <= first || region.start >= end || region.end <= region.start)
            continue;
        const float gain = linearGain(region.db);
        auto k = static_cast<size_t>(std::upper_bound(cuts.begin(), cuts.end(), std::max(first, region.start)) - cuts.begin()) - 1;
        for (; k < pieces && cuts[k] < region.end; ++k)
            value[k] *= gain;
    }

    std::vector<float> result(static_cast<size_t>(count));
    size_t piece = 0; // the piece the window's left end is in
    for (int i = 0; i < count; ++i)
    {
        const int at = start + i;
        int lo = at - half;
        const int hi = at + half; // inclusive
        // Before the track's first sample, and after its last: their gains.
        double sum = 0.0;
        if (lo < first)
        {
            sum += static_cast<double>(first - lo) * value.front();
            lo = first;
        }
        while (piece + 1 < pieces && cuts[piece + 1] <= lo)
            ++piece;
        if (lo <= hi && hi < cuts[piece + 1] && lo >= first)
        {
            // One piece across the window (and nothing past the ends).
            if (sum == 0.0)
            {
                result[static_cast<size_t>(i)] = value[piece];
                continue;
            }
        }
        for (size_t k = piece; k < pieces && cuts[k] <= hi && lo <= hi; ++k)
        {
            const int from = std::max(lo, cuts[k]);
            const int to = std::min(hi + 1, cuts[k + 1]);
            if (to > from)
                sum += static_cast<double>(to - from) * value[k];
        }
        if (hi >= end)
            sum += static_cast<double>(hi - end + 1) * value.back();
        result[static_cast<size_t>(i)] = static_cast<float>(sum / width);
    }
    return result;
}

// The curve of a track, built a piece at a time where it is asked for: the
// same values as build() of the whole (a sample's value is its window's
// alone), for when only a few seconds of a long track are read.
class Lazy
{
public:
    Lazy(std::vector<Region> regionsIn, int totalSamplesIn, int hopSizeIn)
        : regions(std::move(regionsIn)), totalSamples(totalSamplesIn), hopSize(hopSizeIn) {}

    float at(int sample)
    {
        const int index = sample / kChunk;
        if (index != lastIndex)
        {
            auto& chunk = chunks[index];
            if (chunk.empty())
            {
                const int start = index * kChunk;
                chunk = build(regions, start, std::min(kChunk, totalSamples - start), totalSamples, hopSize);
            }
            last = &chunk;
            lastIndex = index;
        }
        return (*last)[static_cast<size_t>(sample - index * kChunk)];
    }

    // Samples [start, start + count), built at once.
    std::vector<float> span(int start, int count) const
    {
        return build(regions, start, count, totalSamples, hopSize);
    }

private:
    static constexpr int kChunk = 1 << 15;
    std::vector<Region> regions;
    int totalSamples = 0, hopSize = 0;
    std::unordered_map<int, std::vector<float>> chunks;
    const std::vector<float>* last = nullptr;
    int lastIndex = -1;
};
}
