#pragma once

#include "../../Audio/AccompanimentPick.h"
#include "../../JuceHeader.h"

#include <algorithm>
#include <initializer_list>
#include <numeric>
#include <vector>

/**
 * Several files dropped on the wizard's files page at once (the user,
 * 2026-11-27, as other tuning tools do): which is the accompaniment, which
 * are the leads and which the harmonies.
 *
 *   accompaniment  its name says so, or (its name not a voice's) it is
 *                  quiet no more than accompaniment::kVoiceQuietShare of the
 *                  time; of several, one named so, then the fullest - the
 *                  others are left out;
 *   lead/harmony   by the name first (lead, 主唱 / harmo, 合音, 和聲...);
 *                  else the one singing most is a lead, and another is a
 *                  harmony when it sings clearly less (quiet kHarmonyMargin
 *                  more of the time) - else a lead too (a duet).
 *   order          the leads, then the harmonies; in each, the one singing
 *                  most first.
 *
 * What the test songs gave (2026-11-27): an accompaniment quiet 0-3.0 % of
 * the time, a voice 5.3-84 %; a lead against its harmony 6.9/53.6 %,
 * 24.7/40.8 %, 37.3/83.9 % - and once 44.1/34.3 % (error, Itsuki), which
 * only the name tells apart. The user corrects what is wrong on the page.
 */
namespace wizard
{
enum class VoiceRole { lead, harmony };

struct DroppedFile
{
    juce::File file;
    double quiet = 0.0; // accompaniment::quietShare
    bool read = true;   // false: could not be read (quiet unknown)
};

struct DropSorted
{
    int accompaniment = -1;       // index into the files dropped; -1: none
    std::vector<int> voices;      // indices, in the order the rows take
    std::vector<VoiceRole> roles; // one a voice
    std::vector<int> leftOut;     // more files that are accompaniments
};

constexpr double kHarmonyMargin = 0.15;

inline bool nameSaysHarmony(const juce::String& fileName)
{
    const auto name = fileName.toLowerCase();
    for (const char* harmony : {"harmo", "chorus", "backing vocal", "合音", "和聲", "和音", "ハモ", "コーラス"})
        if (name.contains(juce::String::fromUTF8(harmony)))
            return true;
    return false;
}

inline bool nameSaysLead(const juce::String& fileName)
{
    const auto name = fileName.toLowerCase();
    if (nameSaysHarmony(fileName))
        return false;
    for (const char* lead : {"lead", "main vocal", "主唱", "主旋律", "メイン"})
        if (name.contains(juce::String::fromUTF8(lead)))
            return true;
    return false;
}

inline DropSorted sortDropped(const std::vector<DroppedFile>& files)
{
    DropSorted sorted;
    std::vector<int> bands, voices;
    for (int i = 0; i < static_cast<int>(files.size()); ++i)
    {
        const auto name = files[static_cast<size_t>(i)].file.getFileNameWithoutExtension();
        const bool named = accompaniment::nameSaysAccompaniment(name);
        const bool sounds = !accompaniment::nameSaysVoice(name) && files[static_cast<size_t>(i)].read &&
                            files[static_cast<size_t>(i)].quiet <= accompaniment::kVoiceQuietShare;
        (named || sounds ? bands : voices).push_back(i);
    }
    // The accompaniment: one named so first, then the fullest.
    std::stable_sort(bands.begin(), bands.end(), [&](int a, int b) {
        const bool na = accompaniment::nameSaysAccompaniment(files[static_cast<size_t>(a)].file.getFileNameWithoutExtension());
        const bool nb = accompaniment::nameSaysAccompaniment(files[static_cast<size_t>(b)].file.getFileNameWithoutExtension());
        if (na != nb)
            return na;
        return files[static_cast<size_t>(a)].quiet < files[static_cast<size_t>(b)].quiet;
    });
    if (!bands.empty())
    {
        sorted.accompaniment = bands.front();
        sorted.leftOut.assign(bands.begin() + 1, bands.end());
    }

    // The voices: by name, else by how much each sings.
    const auto quiet = [&](int i) { return files[static_cast<size_t>(i)].quiet; };
    const auto nameOf = [&](int i) { return files[static_cast<size_t>(i)].file.getFileNameWithoutExtension(); };
    std::stable_sort(voices.begin(), voices.end(), [&](int a, int b) { return quiet(a) < quiet(b); });
    double leadQuiet = -1.0; // the lead singing most, among those named or found so
    for (const int i : voices)
        if (nameSaysLead(nameOf(i)))
            leadQuiet = leadQuiet < 0.0 ? quiet(i) : std::min(leadQuiet, quiet(i));
    std::vector<std::pair<int, VoiceRole>> roles;
    for (const int i : voices)
    {
        VoiceRole role = VoiceRole::lead;
        if (nameSaysHarmony(nameOf(i)))
            role = VoiceRole::harmony;
        else if (!nameSaysLead(nameOf(i)))
        {
            if (leadQuiet < 0.0)
                leadQuiet = quiet(i); // the one singing most
            else if (quiet(i) > leadQuiet + kHarmonyMargin)
                role = VoiceRole::harmony;
        }
        roles.push_back({i, role});
    }
    std::stable_sort(roles.begin(), roles.end(),
                     [](const auto& a, const auto& b) { return a.second == VoiceRole::lead && b.second != VoiceRole::lead; });
    for (const auto& [i, role] : roles)
    {
        sorted.voices.push_back(i);
        sorted.roles.push_back(role);
    }
    return sorted;
}
} // namespace wizard
