#pragma once

#include "../../Audio/AccompanimentPick.h"
#include "../../Audio/ReferenceAudio.h"
#include "../../JuceHeader.h"

#include <algorithm>
#include <initializer_list>
#include <limits>
#include <map>
#include <vector>

/**
 * Several files dropped on the wizard's files page at once (the user,
 * 2026-11-27, as other tuning tools do): who sings them is found from the
 * names alone - the user's artists name every stem with the singer and its
 * part, but for a song of one singer - and nobody says how many sing (the
 * user, 2026-11-28: the count changes nothing the project keeps). Each
 * singer may have more than one lead - a melody that overlaps itself is
 * recorded as lead_1 and lead_2, still one person - and harmonies.
 *
 *   accompaniment  its name says so, or (its name not a voice's) it is
 *                  quiet no more than accompaniment::kVoiceQuietShare of the
 *                  time, heard over half the song or more; of several, one
 *                  named so, then the fullest - the others are left out;
 *   whose          the words of the file names that are not the song's (in
 *                  every voice's name; with one voice, in the
 *                  accompaniment's: 晚餐歌_LeadVocal 1 with 晚餐歌_伴奏 names
 *                  nobody, the user, 2026-12-01) and not a part's (lead, harmo, L, 2,
 *                  8vb...) and name someone with a lead: in 2 files or more,
 *                  one a lead ("rei", "Itsuki"); in 1 named a lead
 *                  ("Yuzumi lead"); or one word a file, no file naming its
 *                  part (Rei.wav, Kirali.wav, Yuzumi.wav). Words always in
 *                  the same files are one name ("Mizuki Itsuki"); a word in
 *                  another person's files and more is nobody's (a title not
 *                  in every name - a file of another song among them - or a
 *                  group's). Nobody found: every
 *                  voice is one singer's (a song of one, the voice by sound
 *                  is no person: the user, 2026-11-28). Someone found: a file
 *                  naming nobody - or two people - is no one known's (the user
 *                  says, on the page);
 *   another song   a voice whose name has none of the song's title - the
 *                  accompaniment's words in half the voices or more - nor
 *                  any other voice's word is of another song, most likely:
 *                  no one known's, said (the user, 2026-11-30);
 *   part           by the name first (harmo, har, ad lib, 合音: a harmony;
 *                  8vb, oct, double, dub, 疊唱: a dubbing - "Lead Dub",
 *                  but "Harmo Double" a harmony; lead, main, 主唱: a lead);
 *                  else by the sound: a lead has stretches of its own, sung
 *                  while no other voice dropped is (kLeadSoloShare of its
 *                  singing or more), a harmony sings along with someone;
 *                  the one singer of a song nobody is named in has a lead -
 *                  the voice most on its own, unless named another part;
 *   order          singer by singer (as the files come), their leads, then
 *                  dubbings, then harmonies; then those of no one known.
 *
 * What the test songs gave (2026-11-27), in half seconds sung while no
 * other voice was: a lead 22.6-57.0 % of its singing (error's two, 少女レイ,
 * 六等星), a harmony 0-2.2 % - error's Itsuki harmony, which sings more than
 * his lead, 0 %. An accompaniment was quiet 0-3.0 % of the time, a voice
 * 5.3-84 %.
 */
namespace wizard
{
/** A voice's part: the melody, a harmony, or a dubbing - the melody (or a
 *  part) doubled, at the octave or not (the user, 2026-11-30: 8vb is no
 *  harmony). Shown in English: Lead Vocal, Harmonies, Dubbing. */
enum class VoiceRole { lead, harmony, dubbing };

struct DroppedFile
{
    juce::File file;
    double quiet = 0.0;      // accompaniment::quietShare
    bool read = true;        // false: could not be read (its sound unknown)
    std::vector<bool> active; // each half second: heard (accompaniment::activeBlocks)
    std::vector<float> peaks; // referenceaudio::peaksOf: the files page draws them
};

/** A file read for the sorting (in the background: it reads all of it). */
inline DroppedFile measure(const juce::File& file)
{
    const auto read = referenceaudio::read(file, 0);
    if (!read.ok())
        return {file, 0.0, false, {}};
    auto peaks = referenceaudio::peaksOf(read.audio, read.rate);
    auto active = accompaniment::activeBlocks(peaks, referenceaudio::kPeaksPerSecond);
    const double quiet = accompaniment::quietShare(active);
    return {file, quiet, true, std::move(active), std::move(peaks)};
}

struct DropSorted
{
    int accompaniment = -1;               // index into the files dropped; -1: none
    std::vector<int> voices;              // indices, in the order the rows take
    std::vector<VoiceRole> roles;         // one a voice
    std::vector<int> singers;             // one a voice: its singer; -1: not known
    std::vector<juce::String> singerNames; // one a singer (1 or more); empty: nobody named
    std::vector<int> leftOut;             // more files that are accompaniments
    /** Voices whose names lack the song's title the others and the
     *  accompaniment share: of another song, most likely - of no one
     *  known, and said (the user, 2026-11-30). */
    std::vector<int> otherSong;
    juce::String songTitle; // that title, as the accompaniment writes it
};

constexpr double kLeadSoloShare = 0.10;

/** The words of a file's name, as written: split at spaces and marks, where
 *  letters meet digits, a lower-case letter an upper-case one, or Latin
 *  letters other scripts ("kisu_LeadMain" - kisu, Lead, Main). */
/** Marks between words: ASCII's (but letters and digits), the CJK ones
 *  (、。「」…), full-width brackets, the middle dot, the ideographic space. */
inline bool nameMark(juce::juce_wchar c)
{
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
        return false;
    return c < 0x80 || (c >= 0x3000 && c <= 0x303F) || c == 0x30FB || (c >= 0xFF01 && c <= 0xFF0F) ||
           (c >= 0xFF1A && c <= 0xFF20) || (c >= 0xFF3B && c <= 0xFF40) || (c >= 0xFF5B && c <= 0xFF65) ||
           c == 0x2026 || c == 0x2014 || c == 0x2013;
}

inline juce::StringArray nameWords(const juce::String& name)
{
    enum class Kind { mark, latin, digit, other };
    const auto kindOf = [](juce::juce_wchar c)
    {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
            return Kind::latin;
        if (c >= '0' && c <= '9')
            return Kind::digit;
        if (nameMark(c))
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
                      "tuned", "solo", "duet", "part", "ver", "inst", "ah", "ahh", "ooh", "oohs", "vb", "va", "oct",
                      "octave", "octaves"}))
        return true;
    if (word.length() >= 2 && (word[0] == 'v' || word[0] == 'V') && word.substring(1).containsOnly("0123456789"))
        return true; // v2, V18
    for (const char* cjk : {"主唱", "主旋律", "合音", "和聲", "和声", "和音", "疊唱", "叠唱", "人聲", "乾音", "伴奏",
                            "八度", "ハモ", "コーラス", "メイン", "リード"})
        if (accompaniment::nameHas(word, cjk))
            return true;
    return false;
}
} // namespace detail

/**
 * The song a set of tracks is of, for the name a project is saved under (the
 * user, 2026-11-28): the words every name has - two names or more - in the
 * first's order, less those that name a part or an accompaniment ("error -
 * Lead vocal - rei", "error - Inst": "error"); else the accompaniment's name
 * less those ("少女レイ Inst": 少女レイ); else nothing. Words are split at
 * marks only ("六等星", "Mr.Blue": "Mr", "Blue"), compared in any case.
 */
inline juce::String songTitle(const juce::StringArray& names, const juce::String& accompanimentName)
{
    const auto wordsOf = [](const juce::String& name)
    {
        juce::StringArray words;
        juce::String word;
        for (auto c : name)
        {
            if (nameMark(c))
            {
                if (word.isNotEmpty())
                    words.add(word);
                word.clear();
            }
            else
                word += juce::String::charToString(c);
        }
        if (word.isNotEmpty())
            words.add(word);
        return words;
    };
    const auto lowered = [](const juce::String& from)
    {
        std::u32string out;
        for (auto c : from)
            out.push_back(static_cast<char32_t>(juce::CharacterFunctions::toLowerCase(c)));
        return out;
    };
    // A part's or an accompaniment's word; a number is kept ("1999").
    const auto titleWord = [](const juce::String& word)
    {
        return (word.containsOnly("0123456789") || !detail::partWord(word)) &&
               !accompaniment::nameSaysAccompaniment(word);
    };
    const auto kept = [&](const juce::String& name)
    {
        juce::StringArray words;
        for (const auto& word : wordsOf(name))
            if (titleWord(word))
                words.add(word);
        return words;
    };
    if (names.size() >= 2)
    {
        juce::StringArray common;
        for (const auto& word : kept(names[0]))
        {
            bool everywhere = true;
            for (int i = 1; everywhere && i < names.size(); ++i)
            {
                bool found = false;
                for (const auto& other : wordsOf(names[i]))
                    found = found || lowered(other) == lowered(word);
                everywhere = found;
            }
            if (everywhere)
                common.add(word);
        }
        if (!common.isEmpty())
            return common.joinIntoString(" ");
    }
    return kept(accompanimentName).joinIntoString(" ");
}

/**
 * The word a dubbing's name says it with, as written but for a capital
 * first letter - "8vb", "8va" (8, vb), "Oct", "Octave", "Double", "Dbl",
 * "Dub", 疊唱, 八度 - for its tidy name (the user, 2026-11-30: 8vb_Itsuki,
 * Double_Itsuki); empty: none.
 */
inline juce::String dubbingWord(const juce::String& fileName)
{
    const auto words = nameWords(fileName);
    for (int i = 0; i < words.size(); ++i)
    {
        if (i + 1 < words.size() && words[i] == "8" && detail::wordIs(words[i + 1], {"vb", "va"}))
            return words[i] + words[i + 1];
        if (detail::wordStarts(words[i], {"octav", "double", "dubbing"}) ||
            detail::wordIs(words[i], {"oct", "dbl", "dub", "dubs"}))
            return words[i].substring(0, 1).toUpperCase() + words[i].substring(1);
    }
    for (const char* cjk : {"疊唱", "叠唱", "八度"})
        if (accompaniment::nameHas(fileName, cjk))
            return juce::String::fromUTF8(cjk);
    return {};
}

/** A harmony's name: harmo, har, chorus, BGV, ad lib, 合音... - before a
 *  dubbing's word ("Harmo Double": a harmony). */
inline bool nameSaysHarmony(const juce::String& fileName)
{
    const auto words = nameWords(fileName);
    for (int i = 0; i < words.size(); ++i)
    {
        if (detail::wordStarts(words[i], {"harmo", "chorus", "adlib"}) ||
            detail::wordIs(words[i], {"har", "harm", "cho", "bgv", "bv"}))
            return true;
        // "ad lib", "Ad-Libs"; "backing vocal".
        if (i + 1 < words.size() && detail::wordIs(words[i], {"ad"}) && detail::wordStarts(words[i + 1], {"lib"}))
            return true;
        if (i + 1 < words.size() && detail::wordIs(words[i], {"backing"}) && detail::wordStarts(words[i + 1], {"vocal", "vox"}))
            return true;
    }
    for (const char* harmony : {"合音", "和聲", "和声", "和音", "ハモ", "コーラス"})
        if (accompaniment::nameHas(fileName, harmony))
            return true;
    return false;
}

/** A dubbing's name, not a harmony's ("Lead Dub", "8vb Itsuki"). */
inline bool nameSaysDubbing(const juce::String& fileName)
{
    return !nameSaysHarmony(fileName) && dubbingWord(fileName).isNotEmpty();
}

inline bool nameSaysLead(const juce::String& fileName)
{
    if (nameSaysHarmony(fileName) || nameSaysDubbing(fileName))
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

/**
 * Whether a file read (measure) is an accompaniment, the rest voices: its
 * name says so ("inst", 伴奏...), or, its name not saying it is a voice,
 * its sound - quiet no more than accompaniment::kVoiceQuietShare of the
 * time, and heard from near the song's start to near its end (over half
 * of `longest`, the song's length in half seconds): a short take sung
 * without a break (an ad lib) is quiet as seldom, but over a fraction of
 * the song. The wizard's sorting and "+ Add track" (TrackKind.h) alike.
 */
inline bool isAccompaniment(const DroppedFile& file, size_t longest)
{
    const auto name = file.file.getFileNameWithoutExtension();
    if (accompaniment::nameSaysAccompaniment(name))
        return true;
    if (accompaniment::nameSaysVoice(name) || !file.read || file.quiet > accompaniment::kVoiceQuietShare)
        return false;
    const auto first = std::find(file.active.begin(), file.active.end(), true);
    const auto last = std::find(file.active.rbegin(), file.active.rend(), true);
    if (first == file.active.end())
        return false;
    const auto heard = static_cast<size_t>(std::distance(first, last.base()));
    return heard * 2 >= longest;
}

/**
 * Of the voices named `voiceNames` (file names without the extension), those
 * of another song, most likely (the user, 2026-11-30: 少女レイ lead
 * vocal.wav among error's took 少女レイ for a singer): the song's title -
 * the accompaniment's words that are no part's, in half the voices or more,
 * two at least - is in none of their words, and none of their words is
 * another voice's ("Harmo Rei" beside "error - Lead vocal - rei" is Rei's).
 * The title, when there are any, in `title`. A drop is sorted by it, and the
 * files page says it of the rows as they are (the user, 2026-12-01).
 */
inline std::vector<int> otherSongVoices(const juce::StringArray& voiceNames, const juce::String& accompanimentName,
                                        juce::String* titleOut = nullptr)
{
    std::vector<int> others;
    if (accompanimentName.isEmpty() || voiceNames.size() < 2)
        return others;
    std::vector<juce::StringArray> lowered;
    for (const auto& name : voiceNames)
    {
        juce::StringArray words;
        for (const auto& word : nameWords(name))
            words.addIfNotAlreadyThere(word.toLowerCase());
        lowered.push_back(words);
    }
    juce::StringArray title;
    for (const auto& word : nameWords(accompanimentName))
    {
        if (detail::partWord(word) || accompaniment::nameSaysAccompaniment(word))
            continue;
        int in = 0;
        for (const auto& own : lowered)
            in += own.contains(word.toLowerCase()) ? 1 : 0;
        if (in >= 2 && in * 2 >= voiceNames.size())
            title.addIfNotAlreadyThere(word);
    }
    if (title.isEmpty())
        return others;
    for (int v = 0; v < voiceNames.size(); ++v)
    {
        const auto& own = lowered[static_cast<size_t>(v)];
        if (std::any_of(title.begin(), title.end(),
                        [&](const juce::String& word) { return own.contains(word.toLowerCase()); }))
            continue;
        bool shares = false;
        for (const auto& word : nameWords(voiceNames[v]))
            for (int other = 0; other < voiceNames.size(); ++other)
                shares = shares || (other != v && !detail::partWord(word) &&
                                    lowered[static_cast<size_t>(other)].contains(word.toLowerCase()));
        if (!shares)
            others.push_back(v);
    }
    if (!others.empty() && titleOut != nullptr)
        *titleOut = title.joinIntoString(" ");
    return others;
}

/**
 * `fromThisDrop`: the first that many files are the ones just dropped, the
 * rest were on the page before. An accompaniment just dropped is the one
 * taken, the one before put aside unsaid (the user, 2026-12-01: 晚餐歌's
 * dropped over 六等星's changed nothing); leftOut is of this drop only.
 */
inline DropSorted sortDropped(const std::vector<DroppedFile>& files,
                              size_t fromThisDrop = std::numeric_limits<size_t>::max())
{
    DropSorted sorted;
    const auto nameOf = [&](int i) { return files[static_cast<size_t>(i)].file.getFileNameWithoutExtension(); };
    // The files in the order of their names (as Finder lists them).
    std::vector<int> order(files.size());
    for (size_t i = 0; i < order.size(); ++i)
        order[i] = static_cast<int>(i);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return nameOf(a).compareNatural(nameOf(b)) < 0; });

    size_t longest = 0;
    for (const auto& file : files)
        longest = std::max(longest, file.active.size());
    std::vector<int> bands, voices;
    for (const int i : order)
        (isAccompaniment(files[static_cast<size_t>(i)], longest) ? bands : voices).push_back(i);
    // The accompaniment: one named so first, then the fullest.
    std::stable_sort(bands.begin(), bands.end(), [&](int a, int b) {
        const bool na = accompaniment::nameSaysAccompaniment(nameOf(a));
        const bool nb = accompaniment::nameSaysAccompaniment(nameOf(b));
        if (na != nb)
            return na;
        return files[static_cast<size_t>(a)].quiet < files[static_cast<size_t>(b)].quiet;
    });
    const auto dropped = [&](int i) { return static_cast<size_t>(i) < fromThisDrop; };
    std::stable_partition(bands.begin(), bands.end(), dropped);
    if (!bands.empty())
    {
        sorted.accompaniment = bands.front();
        for (auto band = bands.begin() + 1; band != bands.end(); ++band)
            if (dropped(*band))
                sorted.leftOut.push_back(*band);
    }

    // Files of another song, most likely: of no one known, and said
    // (otherSongVoices).
    if (sorted.accompaniment >= 0)
    {
        juce::StringArray voiceNames;
        for (const int v : voices)
            voiceNames.add(nameOf(v));
        for (const int n : otherSongVoices(voiceNames, nameOf(sorted.accompaniment), &sorted.songTitle))
            sorted.otherSong.push_back(voices[static_cast<size_t>(n)]);
    }
    const auto ofOtherSong = [&](int v)
    { return std::find(sorted.otherSong.begin(), sorted.otherSong.end(), v) != sorted.otherSong.end(); };
    // Those of this song, for whose they are.
    std::vector<int> placed;
    for (const int v : voices)
        if (!ofOtherSong(v))
            placed.push_back(v);

    // Lead, harmony or dubbing: by the name, else (lead or harmony) by the sound.
    std::map<int, VoiceRole> roleOf;
    std::map<int, double> solo;
    for (const int v : voices)
    {
        solo[v] = soloShare(files, voices, v);
        if (nameSaysHarmony(nameOf(v)))
            roleOf[v] = VoiceRole::harmony;
        else if (nameSaysDubbing(nameOf(v)))
            roleOf[v] = VoiceRole::dubbing;
        else if (nameSaysLead(nameOf(v)))
            roleOf[v] = VoiceRole::lead;
        else
            roleOf[v] = solo[v] >= kLeadSoloShare ? VoiceRole::lead : VoiceRole::harmony;
    }

    // Whose: the words that may be people's - in some voices' names, not in
    // all of them (the song's), no part's.
    std::map<int, juce::StringArray> candidates; // voice -> its words, lower case
    std::map<juce::String, std::vector<int>> filesOf;
    std::map<juce::String, juce::String> written; // lower case -> as first written
    std::vector<juce::String> firstSeen;
    for (const int v : placed)
    {
        juce::StringArray own;
        for (const auto& word : nameWords(nameOf(v)))
            if (!detail::partWord(word) && !own.contains(word.toLowerCase()))
                own.add(word.toLowerCase());
        candidates[v] = own;
    }
    std::map<int, juce::StringArray> kept; // their words but the song's (every voice's own, not yet kept)
    // One voice has no other to tell the song's words by: the
    // accompaniment's name does.
    juce::StringArray bandWords;
    if (placed.size() == 1 && sorted.accompaniment >= 0)
        for (const auto& word : nameWords(nameOf(sorted.accompaniment)))
            bandWords.addIfNotAlreadyThere(word.toLowerCase());
    for (const int v : placed)
    {
        auto& keep = kept[v];
        for (const auto& word : candidates[v])
        {
            bool everywhere = placed.size() >= 2;
            for (const int other : placed)
                everywhere = everywhere && candidates[other].contains(word);
            if (everywhere || bandWords.contains(word))
                continue;
            keep.add(word);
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
    }
    candidates = kept;
    // One word a file, each another, no file naming its part: each a person.
    bool namesOnly = placed.size() >= 2;
    for (const int v : placed)
        namesOnly = namesOnly && candidates[v].size() == 1 && filesOf[candidates[v][0]].size() == 1 &&
                    !nameSaysLead(nameOf(v)) && !nameSaysHarmony(nameOf(v)) && !nameSaysDubbing(nameOf(v));
    // Words always together - in the same files - are one name ("Mizuki
    // Itsuki"), written as in the first file.
    struct Person
    {
        juce::String name;
        std::vector<int> files;
    };
    std::vector<Person> merged;
    for (const auto& word : firstSeen)
    {
        const auto& theirs = filesOf[word];
        const auto same = std::find_if(merged.begin(), merged.end(), [&](const Person& p) { return p.files == theirs; });
        if (same != merged.end())
            same->name << " " << written[word];
        else
            merged.push_back({written[word], theirs});
    }
    std::vector<Person> people;
    for (const auto& candidate : merged)
    {
        bool lead = false, namedLead = false;
        for (const int v : candidate.files)
        {
            lead = lead || roleOf[v] == VoiceRole::lead;
            namedLead = namedLead || nameSaysLead(nameOf(v));
        }
        if (namesOnly || (candidate.files.size() >= 2 && lead) || namedLead)
            people.push_back(candidate);
    }
    // A word over another person's files too names no one of them: the
    // song's, or a group's - "error" when a file of another song is among
    // them, and so in fewer than every name (2026-11-28).
    const auto within = [](const std::vector<int>& inner, const std::vector<int>& outer)
    {
        return inner.size() < outer.size() &&
               std::all_of(inner.begin(), inner.end(), [&](int v) { return std::find(outer.begin(), outer.end(), v) != outer.end(); });
    };
    std::vector<Person> named;
    for (const auto& person : people)
        if (std::none_of(people.begin(), people.end(), [&](const Person& other) { return within(other.files, person.files); }))
            named.push_back(person);

    std::map<int, int> singerOf; // voice -> singer
    if (named.empty())
    {
        sorted.singerNames = {juce::String()};
        for (const int v : placed)
            singerOf[v] = 0;
        // The one singer has a lead: the voice most on its own, unless named a harmony or a dubbing.
        int best = -1;
        bool hasLead = false;
        for (const int v : placed)
        {
            hasLead = hasLead || roleOf[v] == VoiceRole::lead;
            if (!nameSaysHarmony(nameOf(v)) && !nameSaysDubbing(nameOf(v)) && (best < 0 || solo[v] > solo[best]))
                best = v;
        }
        if (!hasLead && best >= 0)
            roleOf[best] = VoiceRole::lead;
    }
    else
    {
        // Whose each is; naming nobody, or two people: not known. A person
        // left with no file of their own is no singer.
        std::vector<int> owner(voices.size(), -1);
        std::vector<int> owned(named.size(), 0);
        for (size_t n = 0; n < voices.size(); ++n)
        {
            if (ofOtherSong(voices[n]))
                continue;
            int found = -1, count = 0;
            for (size_t k = 0; k < named.size(); ++k)
                if (std::find(named[k].files.begin(), named[k].files.end(), voices[n]) != named[k].files.end())
                {
                    found = static_cast<int>(k);
                    ++count;
                }
            if (count == 1)
            {
                owner[n] = found;
                ++owned[static_cast<size_t>(found)];
            }
        }
        std::vector<int> index(named.size(), -1);
        for (size_t k = 0; k < named.size(); ++k)
            if (owned[k] > 0)
            {
                index[k] = static_cast<int>(sorted.singerNames.size());
                sorted.singerNames.push_back(named[k].name);
            }
        if (sorted.singerNames.empty())
            sorted.singerNames = {juce::String()};
        for (size_t n = 0; n < voices.size(); ++n)
            if (owner[n] >= 0)
                singerOf[voices[n]] = index[static_cast<size_t>(owner[n])];
    }

    // Singer by singer, leads, dubbings, then harmonies; then those of no
    // one known.
    const int singers = static_cast<int>(sorted.singerNames.size());
    for (int k = 0; k <= singers; ++k)
        for (const auto role : {VoiceRole::lead, VoiceRole::dubbing, VoiceRole::harmony})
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
