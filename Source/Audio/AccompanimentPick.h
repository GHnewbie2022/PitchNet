#pragma once

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <vector>

#include "../JuceHeader.h"

/**
 * Which of the reference tracks added together is the accompaniment, when
 * the project has none yet (multi-lead plan, section 2.6): the longest; of
 * those within 2% of it, the fullest (the whole file's RMS). Only one
 * accompaniment: tracks added once there is one are plain references.
 */
namespace accompaniment
{
struct Candidate
{
    double seconds = 0.0;
    double rms = 0.0;
};

/** The index of the one picked; -1 with none to pick from. */
inline int pick(const std::vector<Candidate>& candidates)
{
    double longest = 0.0;
    for (const auto& candidate : candidates)
        longest = std::max(longest, candidate.seconds);
    int best = -1;
    for (int i = 0; i < static_cast<int>(candidates.size()); ++i)
    {
        const auto& candidate = candidates[static_cast<size_t>(i)];
        if (candidate.seconds < longest * 0.98)
            continue;
        if (best < 0 || candidate.rms > candidates[static_cast<size_t>(best)].rms)
            best = i;
    }
    return best;
}

/**
 * A file chosen as the accompaniment that may be a voice instead (the user,
 * 2026-11-27: a wizard given a lead as its accompaniment should say so).
 * Two signs, either enough:
 *   the name: "vocal", "vox", "lead", "harmo", 人聲, 主唱, 和聲... and none
 *   of "inst", 伴奏, "off vocal", "karaoke", "backing";
 *   the sound: quietShare above kVoiceQuietShare - of the 21 files of the
 *   test songs (2026-11-27) every accompaniment was quiet 3.0 % of the
 *   time or less, every voice 5.3 % or more (a harmony up to 84 %).
 */
constexpr double kVoiceQuietShare = 0.04;
constexpr double kQuietPeak = 0.01; // -40 dBFS

inline bool nameSaysVoice(const juce::String& fileName)
{
    const auto name = fileName.toLowerCase();
    for (const char* not_ : {"inst", "karaoke", "off vocal", "offvocal", "backing", "伴奏", "伴唱帶"})
        if (name.contains(juce::String::fromUTF8(not_)))
            return false;
    for (const char* voice : {"vocal", "vox", "voice", "lead", "harmo", "chorus", "人聲", "主唱", "和聲", "合音", "歌聲", "乾音"})
        if (name.contains(juce::String::fromUTF8(voice)))
            return true;
    return false;
}

/** The other way round (the user, 2026-11-27): an accompaniment chosen as a
 *  lead. Its name says so ("inst", 伴奏, "karaoke", "off vocal", "backing
 *  track" - "backing vocals" is a voice), or its sound: quiet no more than
 *  kVoiceQuietShare of the time. */
inline bool nameSaysAccompaniment(const juce::String& fileName)
{
    const auto name = fileName.toLowerCase();
    for (const char* band : {"inst", "伴奏", "伴唱帶", "karaoke", "off vocal", "offvocal", "off-vocal", "backing track"})
        if (name.contains(juce::String::fromUTF8(band)))
            return true;
    return false;
}

/** Of the half seconds between the first and last that are not quiet, the
 *  share that are (their loudest under kQuietPeak); `peaks` at
 *  `peaksPerSecond` (referenceaudio::peaksOf). 0 with nothing heard. */
inline double quietShare(const std::vector<float>& peaks, double peaksPerSecond)
{
    const auto perBlock = static_cast<size_t>(std::max(1.0, std::round(peaksPerSecond * 0.5)));
    std::vector<float> blocks;
    for (size_t i = 0; i < peaks.size(); i += perBlock)
        blocks.push_back(*std::max_element(peaks.begin() + static_cast<long>(i),
                                           peaks.begin() + static_cast<long>(std::min(peaks.size(), i + perBlock))));
    size_t first = 0, last = blocks.size();
    while (first < last && blocks[first] < kQuietPeak)
        ++first;
    while (last > first && blocks[last - 1] < kQuietPeak)
        --last;
    if (last <= first)
        return 0.0;
    const auto quiet = std::count_if(blocks.begin() + static_cast<long>(first), blocks.begin() + static_cast<long>(last),
                                     [](float peak) { return peak < kQuietPeak; });
    return static_cast<double>(quiet) / static_cast<double>(last - first);
}
} // namespace accompaniment

