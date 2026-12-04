// Which reference track added together is the accompaniment when there is
// none yet (multi-lead plan, section 2.6; Audio/AccompanimentPick.h).
#include "../Source/Audio/AccompanimentPick.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>
#include <vector>

int main()
{
    using accompaniment::Candidate;
    // 1. One: it. None: none.
    CHECK(accompaniment::pick({{180.0, 0.1}}) == 0);
    CHECK(accompaniment::pick({}) == -1);
    // Known before the files are read (2026-12-05): one added, none yet.
    CHECK(accompaniment::knownBeforeReading(false, 1));
    CHECK(!accompaniment::knownBeforeReading(true, 1));  // one already: a plain reference
    CHECK(!accompaniment::knownBeforeReading(false, 2)); // several: picked once read
    CHECK(!accompaniment::knownBeforeReading(false, 0));
    // 2. Lengths far apart: the longest, however quiet.
    CHECK(accompaniment::pick({{30.0, 0.5}, {224.0, 0.05}, {120.0, 0.3}}) == 1);
    // 3. Within 2% of the longest: the fullest of those.
    CHECK(accompaniment::pick({{224.0, 0.08}, {222.0, 0.21}, {100.0, 0.9}}) == 1);
    CHECK(accompaniment::pick({{224.0, 0.21}, {218.0, 0.5}}) == 0); // 218 is more than 2% short
    // 4. A voice chosen as the accompaniment (the user, 2026-11-27): by its name...
    for (const char* voice : {"error - Lead vocal - rei", "六等星_合音", "Harmo Rei", "song VOX", "煙幕_乾音(NEW)",
                              "主唱", "Backing Vocals Lead"})
        CHECK(accompaniment::nameSaysVoice(juce::String::fromUTF8(voice)) == (juce::String(voice) != "Backing Vocals Lead"));
    for (const char* band : {"error - Inst", "晚餐歌_伴奏", "song (off vocal)", "Karaoke Lead", "mix v18"})
        CHECK(!accompaniment::nameSaysVoice(juce::String::fromUTF8(band)));
    // An accompaniment chosen as a lead, by its name (by its sound: quiet
    // no more than kVoiceQuietShare, below).
    for (const char* band : {"error - Inst", "少女レイ Inst", "晚餐歌_伴奏", "song (Off Vocal)", "Karaoke ver", "drums backing track"})
        CHECK(accompaniment::nameSaysAccompaniment(juce::String::fromUTF8(band)));
    for (const char* voice : {"error - Lead vocal - rei", "Backing Vocals", "error - Harmo Rei", "六等星_合音"})
        CHECK(!accompaniment::nameSaysAccompaniment(juce::String::fromUTF8(voice)));
    // Words that are not ASCII matched letter for letter (2026-11-27): JUCE's
    // own contains() compares as many bytes as the word has letters, so
    // "伴奏" (E4 BC ..) was found in "会" (E4 BC 9A) and "主唱" in "一".
    CHECK(!accompaniment::nameSaysAccompaniment(juce::String::fromUTF8("会いたい")));
    CHECK(!accompaniment::nameSaysVoice(juce::String::fromUTF8("一番星")));
    CHECK(accompaniment::nameHas(juce::String::fromUTF8("Song 伴奏 v2"), "伴奏") &&
          accompaniment::nameHas("SONG INST", "inst") && !accompaniment::nameHas("song", ""));
    // ... and by its sound: the share of half seconds nearly silent, the
    // silence before and after it left out.
    const double perSecond = 200.0;
    std::vector<float> band(static_cast<size_t>(perSecond * 60), 0.3f);
    CHECK(accompaniment::quietShare(band, perSecond) == 0.0);
    std::vector<float> padded(static_cast<size_t>(perSecond * 10), 0.0f); // 10 s of silence first
    padded.insert(padded.end(), band.begin(), band.end());
    padded.insert(padded.end(), static_cast<size_t>(perSecond * 5), 0.0f); // and after
    CHECK(accompaniment::quietShare(padded, perSecond) == 0.0);
    auto voice = band;
    for (size_t i = static_cast<size_t>(perSecond * 20); i < static_cast<size_t>(perSecond * 26); ++i)
        voice[i] = 0.001f; // 6 s of 60 quiet: 10 %
    const double quiet = accompaniment::quietShare(voice, perSecond);
    CHECK(std::abs(quiet - 0.1) < 0.01 && quiet > accompaniment::kVoiceQuietShare);
    CHECK(accompaniment::quietShare({}, perSecond) == 0.0);
    std::printf("AccompanimentPickTests: all passed\n");
    return 0;
}
