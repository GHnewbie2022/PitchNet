#pragma once

#include "../../Audio/AccompanimentPick.h"
#include "../../Audio/ReferenceAudio.h"
#include "../../JuceHeader.h"

#include <algorithm>
#include <initializer_list>
#include <map>
#include <vector>

/**
 * Several files dropped on the wizard's files page at once (the user,
 * 2026-11-27, as other tuning tools do), for a song sung by `singers`
 * people (chosen first, and kept: the user). Each singer may have more
 * than one lead - a melody that overlaps itself is recorded as lead_1 and
 * lead_2, still one person - and harmonies.
 *
 *   accompaniment  its name says so, or (its name not a voice's) it is
 *                  quiet no more than accompaniment::kVoiceQuietShare of the
 *                  time, heard over half the song or more; of several, one
 *                  named so, then the fullest - the others are left out;
 *   whose          with 2 singers or more: the words of the file names that
 *                  are not the song's (in every file) and not a part's
 *                  (lead, harmo, L, 2...) - "rei", "Itsuki"; up to `singers`
 *                  of them, the ones in most files first. A file with none
 *                  goes to the one singer still without a name, if there is
 *                  one; else whose it is is not known (the user says, on
 *                  the page). One singer: every voice is theirs;
 *   lead/harmony   by the name first (harmo, har, dub, ad lib, 合音 / lead,
 *                  main, 主唱; a harmony's word wins, as in "Lead Dub");
 *                  else by the sound: a lead has stretches of its own, sung
 *                  while no other voice dropped is (kLeadSoloShare of its
 *                  singing or more), a harmony sings along with someone;
 *                  each singer has a lead - the voice of theirs most on its
 *                  own, unless the name says harmony;
 *   order          singer by singer (named first, as the files come), their
 *                  leads then their harmonies; then those of no one known.
 *
 * What the test songs gave (2026-11-27), in half seconds sung while no
 * other voice was: a lead 22.6-57.0 % of its singing (error's two, 少女レイ,
 * 六等星), a harmony 0-2.2 % - error's Itsuki harmony, which sings more than
 * his lead, 0 %. An accompaniment was quiet 0-3.0 % of the time, a voice
 * 5.3-84 %.
 */
namespace wizard
{
enum class VoiceRole { lead, harmony };

struct DroppedFile
{
    juce::File file;
    double quiet = 0.0;      // accompaniment::quietShare
    bool read = true;        // false: could not be read (its sound unknown)
    std::vector<bool> active; // each half second: heard (accompaniment::activeBlocks)
};

/** A file read for the sorting (in the background: it reads all of it). */
inline DroppedFile measure(const juce::File& file)
{
    const auto read = referenceaudio::read(file, 0);
    if (!read.ok())
        return {file, 0.0, false, {}};
    auto active = accompaniment::activeBlocks(referenceaudio::peaksOf(read.audio, read.rate),
                                              referenceaudio::kPeaksPerSecond);
    const double quiet = accompaniment::quietShare(active);
    return {file, quiet, true, std::move(active)};
}

struct DropSorted
{
    int accompaniment = -1;               // index into the files dropped; -1: none
    std::vector<int> voices;              // indices, in the order the rows take
    std::vector<VoiceRole> roles;         // one a voice
    std::vector<int> singers;             // one a voice: its singer; -1: not known
    std::vector<juce::String> singerNames; // one a singer; empty: no name found
    std::vector<int> leftOut;             // more files that are accompaniments
    /** People the names tell apart (each in 2 files or more), when more
     *  than the singers chosen: the page says so. */
    std::vector<juce::String> morePeople;
};

constexpr double kLeadSoloShare = 0.10;

/** The words of a file's name, as written: split at spaces and marks, where
 *  letters meet digits, a lower-case letter an upper-case one, or Latin
 *  letters other scripts ("kisu_LeadMain" - kisu, Lead, Main). */
inline juce::StringArray nameWords(const juce::String& name)
{
    enum class Kind { mark, latin, digit, other };
    const auto kindOf = [](juce::juce_wchar c)
    {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
            return Kind::latin;
        if (c >= '0' && c <= '9')
            return Kind::digit;
        // Marks: ASCII's, the CJK ones (、。「」…), full-width brackets, the
        // middle dot, the ideographic space.
        if (c < 0x80 || (c >= 0x3000 && c <= 0x303F) || c == 0x30FB || (c >= 0xFF01 && c <= 0xFF0F) ||
            (c >= 0xFF1A && c <= 0xFF20) || (c >= 0xFF3B && c <= 0xFF40) || (c >= 0xFF5B && c <= 0xFF65) ||
            c == 0x2026 || c == 0x2014 || c == 0x2013)
            return Kind::mark;
        return Kind::other;
    };
    juce::StringArray words;
    juce::String word;
    Kind wordKind = Kind::mark;
    juce::juce_wchar previous = 0;
    for (auto c : name)
    {
        const auto kind = kindOf(c);
        const bool camel = kind == Kind::latin && wordKind == Kind::latin && juce::CharacterFunctions::isUpperCase(c) &&
                           juce::CharacterFunctions::isLowerCase(previous);
        if (kind == Kind::mark || kind != wordKind || camel)
        {
            if (word.isNotEmpty())
                words.add(word);
            word.clear();
        }
        if (kind != Kind::mark)
            word += juce::String::charToString(c);
        wordKind = kind;
        previous = c;
    }
    if (word.isNotEmpty())
        words.add(word);
    return words;
}

namespace detail
{
inline bool wordIs(const juce::String& word, std::initializer_list<const char*> any)
{
    const auto lower = word.toLowerCase();
    for (const char* w : any)
        if (lower == w)
            return true;
    return false;
}
inline bool wordStarts(const juce::String& word, std::initializer_list<const char*> any)
{
    const auto lower = word.toLowerCase();
    for (const char* w : any)
        if (lower.startsWith(w)) // ASCII words only: juce compares their bytes
            return true;
    return false;
}

/** A word that names a part of a song rather than a person. */
inline bool partWord(const juce::String& word)
{
    if (word.containsOnly("0123456789") || (word.length() == 1 && word[0] < 0x80))
        return true;
    if (wordStarts(word, {"harmo", "chorus", "backing", "double", "adlib", "lead", "vocal", "voice", "take", "version"}))
        return true;
    if (wordIs(word, {"har", "harm", "cho", "bgv", "bv", "dub", "dubs", "dbl", "ad", "lib", "libs", "main", "lv",
                      "vox", "vo", "tk", "left", "right", "outro", "intro", "verse", "bridge", "hook", "pre",
                      "high", "low", "mid", "top", "final", "mix", "edit", "new", "old", "dry", "wet", "raw",
                      "tuned", "solo", "duet", "part", "ver", "inst", "ah", "ahh", "ooh", "oohs"}))
        return true;
    if (word.length() >= 2 && (word[0] == 'v' || word[0] == 'V') && word.substring(1).containsOnly("0123456789"))
        return true; // v2, V18
    for (const char* cjk : {"主唱", "主旋律", "合音", "和聲", "和声", "和音", "疊唱", "叠唱", "人聲", "乾音", "伴奏",
                            "ハモ", "コーラス", "メイン", "リード"})
        if (accompaniment::nameHas(word, cjk))
            return true;
    return false;
}
} // namespace detail

inline bool nameSaysHarmony(const juce::String& fileName)
{
    const auto words = nameWords(fileName);
    for (int i = 0; i < words.size(); ++i)
    {
        if (detail::wordStarts(words[i], {"harmo", "chorus", "double", "adlib"}) ||
            detail::wordIs(words[i], {"har", "harm", "cho", "bgv", "bv", "dub", "dubs", "dbl"}))
            return true;
        // "ad lib", "Ad-Libs"; "backing vocal".
        if (i + 1 < words.size() && detail::wordIs(words[i], {"ad"}) && detail::wordStarts(words[i + 1], {"lib"}))
            return true;
        if (i + 1 < words.size() && detail::wordIs(words[i], {"backing"}) && detail::wordStarts(words[i + 1], {"vocal", "vox"}))
            return true;
    }
    for (const char* harmony : {"合音", "和聲", "和声", "和音", "疊唱", "叠唱", "ハモ", "コーラス"})
        if (accompaniment::nameHas(fileName, harmony))
            return true;
    return false;
}

inline bool nameSaysLead(const juce::String& fileName)
{
    if (nameSaysHarmony(fileName))
        return false;
    for (const auto& word : nameWords(fileName))
        if (detail::wordStarts(word, {"lead"}) || detail::wordIs(word, {"main", "lv"}))
            return true;
    for (const char* lead : {"主唱", "主旋律", "メイン", "リード"})
        if (accompaniment::nameHas(fileName, lead))
            return true;
    return false;
}

/** Of a voice's half seconds heard, the share no other of `voices` is heard
 *  in. 0 with nothing known of its sound. */
inline double soloShare(const std::vector<DroppedFile>& files, const std::vector<int>& voices, int voice)
{
    const auto& own = files[static_cast<size_t>(voice)].active;
    size_t heard = 0, alone = 0;
    for (size_t t = 0; t < own.size(); ++t)
    {
        if (!own[t])
            continue;
        ++heard;
        bool others = false;
        for (const int other : voices)
        {
            const auto& theirs = files[static_cast<size_t>(other)].active;
            if (other != voice && t < theirs.size() && theirs[t])
            {
                others = true;
                break;
            }
        }
        alone += others ? 0 : 1;
    }
    return heard == 0 ? 0.0 : static_cast<double>(alone) / static_cast<double>(heard);
}

inline DropSorted sortDropped(const std::vector<DroppedFile>& files, int singers = 1)
{
    singers = std::max(1, singers);
    DropSorted sorted;
    const auto nameOf = [&](int i) { return files[static_cast<size_t>(i)].file.getFileNameWithoutExtension(); };
    // The files in the order of their names (as Finder lists them).
    std::vector<int> order(files.size());
    for (size_t i = 0; i < order.size(); ++i)
        order[i] = static_cast<int>(i);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return nameOf(a).compareNatural(nameOf(b)) < 0; });

    // An accompaniment by its sound is heard from near the song's start to
    // near its end: a short take sung without a break (an ad lib) is quiet
    // as seldom, but over a fraction of the song.
    size_t longest = 0;
    for (const auto& file : files)
        longest = std::max(longest, file.active.size());
    const auto spans = [&](const DroppedFile& file)
    {
        const auto first = std::find(file.active.begin(), file.active.end(), true);
        const auto last = std::find(file.active.rbegin(), file.active.rend(), true);
        if (first == file.active.end())
            return false;
        const auto heard = static_cast<size_t>(std::distance(first, last.base()));
        return heard * 2 >= longest;
    };
    std::vector<int> bands, voices;
    for (const int i : order)
    {
        const auto& file = files[static_cast<size_t>(i)];
        const bool named = accompaniment::nameSaysAccompaniment(nameOf(i));
        const bool sounds = !accompaniment::nameSaysVoice(nameOf(i)) && file.read &&
                            file.quiet <= accompaniment::kVoiceQuietShare && spans(file);
        (named || sounds ? bands : voices).push_back(i);
    }
    // The accompaniment: one named so first, then the fullest.
    std::stable_sort(bands.begin(), bands.end(), [&](int a, int b) {
        const bool na = accompaniment::nameSaysAccompaniment(nameOf(a));
        const bool nb = accompaniment::nameSaysAccompaniment(nameOf(b));
        if (na != nb)
            return na;
        return files[static_cast<size_t>(a)].quiet < files[static_cast<size_t>(b)].quiet;
    });
    if (!bands.empty())
    {
        sorted.accompaniment = bands.front();
        sorted.leftOut.assign(bands.begin() + 1, bands.end());
    }

    // Whose: the words that may be people's - in some voices' names, not in
    // all of them (the song's), no part's.
    std::map<int, juce::StringArray> candidates; // voice -> its words, lower case
    std::map<juce::String, std::vector<int>> filesOf;
    std::map<juce::String, juce::String> written;  // lower case -> as first written
    std::vector<juce::String> firstSeen;
    for (const int v : voices)
    {
        juce::StringArray own;
        for (const auto& word : nameWords(nameOf(v)))
            if (!detail::partWord(word) && !own.contains(word.toLowerCase()))
                own.add(word.toLowerCase());
        candidates[v] = own;
    }
    for (const int v : voices)
        for (const auto& word : candidates[v])
        {
            bool everywhere = voices.size() >= 2;
            for (const int other : voices)
                everywhere = everywhere && candidates[other].contains(word);
            if (everywhere)
                continue;
            if (filesOf.find(word) == filesOf.end())
            {
                firstSeen.push_back(word);
                for (const auto& asWritten : nameWords(nameOf(v)))
                    if (asWritten.toLowerCase() == word)
                    {
                        written[word] = asWritten;
                        break;
                    }
            }
            filesOf[word].push_back(v);
        }
    std::vector<juce::String> people = firstSeen; // most files first, then as they came
    std::stable_sort(people.begin(), people.end(),
                     [&](const juce::String& a, const juce::String& b) { return filesOf[a].size() > filesOf[b].size(); });

    sorted.singerNames.assign(static_cast<size_t>(singers), {});
    std::map<int, int> singerOf; // voice -> singer
    if (singers == 1)
    {
        for (const int v : voices)
            singerOf[v] = 0;
    }
    else
    {
        std::vector<juce::String> chosen;
        std::vector<int> claimed;
        for (const auto& word : people)
        {
            if (static_cast<int>(chosen.size()) == singers)
                break;
            const auto& theirs = filesOf[word];
            const bool shared = std::any_of(theirs.begin(), theirs.end(), [&](int v) {
                return std::find(claimed.begin(), claimed.end(), v) != claimed.end();
            });
            if (shared)
                continue; // a word of a person already found ("rei" and "lv rei")
            chosen.push_back(word);
            claimed.insert(claimed.end(), theirs.begin(), theirs.end());
        }
        // In the order the files come.
        std::stable_sort(chosen.begin(), chosen.end(), [&](const juce::String& a, const juce::String& b) {
            return std::find(voices.begin(), voices.end(), filesOf[a].front()) <
                   std::find(voices.begin(), voices.end(), filesOf[b].front());
        });
        for (size_t k = 0; k < chosen.size(); ++k)
            sorted.singerNames[k] = written[chosen[k]];
        std::vector<int> unknown;
        for (const int v : voices)
        {
            int found = -1, count = 0;
            for (size_t k = 0; k < chosen.size(); ++k)
                if (candidates[v].contains(chosen[k]))
                {
                    found = static_cast<int>(k);
                    ++count;
                }
            if (count == 1)
                singerOf[v] = found;
            else if (count == 0)
                unknown.push_back(v); // (two people's names: whose is not known)
        }
        // One singer left without a name: what no name places is theirs.
        if (static_cast<int>(chosen.size()) == singers - 1)
            for (const int v : unknown)
                singerOf[v] = singers - 1;
    }
    // People the names tell apart, beyond those chosen.
    {
        std::vector<juce::String> clear;
        for (const auto& word : people)
            if (filesOf[word].size() >= 2)
                clear.push_back(written[word]);
        if (static_cast<int>(clear.size()) > singers)
            sorted.morePeople = clear;
    }

    // Lead or harmony.
    std::map<int, VoiceRole> roleOf;
    std::map<int, double> solo;
    for (const int v : voices)
    {
        solo[v] = soloShare(files, voices, v);
        if (nameSaysHarmony(nameOf(v)))
            roleOf[v] = VoiceRole::harmony;
        else if (nameSaysLead(nameOf(v)))
            roleOf[v] = VoiceRole::lead;
        else
            roleOf[v] = solo[v] >= kLeadSoloShare ? VoiceRole::lead : VoiceRole::harmony;
    }
    // Each singer a lead: theirs most on its own, unless named a harmony.
    for (int k = 0; k < singers; ++k)
    {
        int best = -1;
        bool hasLead = false;
        for (const int v : voices)
        {
            const auto it = singerOf.find(v);
            if (it == singerOf.end() || it->second != k)
                continue;
            hasLead = hasLead || roleOf[v] == VoiceRole::lead;
            if (!nameSaysHarmony(nameOf(v)) && (best < 0 || solo[v] > solo[best]))
                best = v;
        }
        if (!hasLead && best >= 0)
            roleOf[best] = VoiceRole::lead;
    }

    // Singer by singer, leads then harmonies; then those of no one known.
    for (int k = 0; k <= singers; ++k)
        for (const auto role : {VoiceRole::lead, VoiceRole::harmony})
            for (const int v : voices)
            {
                const auto it = singerOf.find(v);
                const int singer = it == singerOf.end() ? -1 : it->second;
                if ((k < singers ? singer != k : singer != -1) || roleOf[v] != role)
                    continue;
                sorted.voices.push_back(v);
                sorted.roles.push_back(role);
                sorted.singers.push_back(singer);
            }
    return sorted;
}
} // namespace wizard
