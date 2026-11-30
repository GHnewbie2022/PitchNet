// Several files dropped on the wizard at once (UI/Wizard/DropSort.h; the
// user, 2026-11-27), for a song sung by so many people: the accompaniment,
// whose each voice is, its leads and harmonies - with the files and the
// measures of the test songs, and the names of real sessions' stems.
#include "../Source/UI/Wizard/DropSort.h"
#include "TestAssert.h"

#include <cstdio>

namespace
{
using wizard::VoiceRole;

constexpr int kBlocks = 40; // half seconds

/** A file heard in the half seconds [from, to) of each pair. */
wizard::DroppedFile at(const char* name, std::initializer_list<std::pair<int, int>> heard, bool read = true)
{
    std::vector<bool> active(kBlocks, false);
    for (const auto& [from, to] : heard)
        for (int t = from; t < to; ++t)
            active[static_cast<size_t>(t)] = true;
    return {juce::File("/songs/" + juce::String::fromUTF8(name) + ".wav"), accompaniment::quietShare(active), read,
            read ? active : std::vector<bool>{}};
}

juce::String nameOf(const std::vector<wizard::DroppedFile>& files, const wizard::DropSorted& sorted, size_t row)
{
    return files[static_cast<size_t>(sorted.voices[row])].file.getFileNameWithoutExtension();
}

// What error's stems do, roughly: rei sings verse 1 and the choruses, Itsuki
// verse 2 and the choruses; Itsuki's harmony sings in both verses and the
// choruses (more than his lead), rei's in the last chorus.
std::vector<wizard::DroppedFile> errorSong(bool named)
{
    const auto n = [named](const char* withName, const char* without) { return named ? withName : without; };
    return {at(n("error - Harmo Itsuki", "error 3"), {{3, 8}, {12, 18}, {20, 26}, {30, 36}}),
            at(n("error - Harmo Rei", "error 4"), {{31, 35}}),
            at("error - Inst", {{0, kBlocks}}),
            at(n("error - Lead vocal - Itsuki", "error 1"), {{9, 18}, {20, 26}, {30, 36}}),
            at(n("error - Lead vocal - rei", "error 2"), {{0, 8}, {20, 26}, {30, 36}})};
}
} // namespace

// Of another song by the names alone (wizard::otherSongVoices): the
// title is the accompaniment's words in half the voices or more, two at
// least; a voice without it and sharing no word with another is another
// song's (the user, 2026-11-30 and 2026-12-01).
void otherSongByTheNames()
{
    juce::String title;
    const auto other = wizard::otherSongVoices({"error - Lead vocal - Itsuki", "error - 8vb Itsuki",
                                                juce::String::fromUTF8("少女レイ lead vocal"), "error - Harmo Rei"},
                                               "error - Inst", &title);
    CHECK(other == std::vector<int>{2} && title == "error");
    // "error" in one voice only: no title, none of another song.
    title.clear();
    CHECK(wizard::otherSongVoices({"error - Lead vocal - Itsuki", "Kirali", "Yuzumi"}, "error - Inst", &title).empty() &&
          title.isEmpty());
    // A word shared with another voice: that singer's ("Harmo Rei").
    CHECK(wizard::otherSongVoices({"error - Lead vocal - rei", "error - Lead vocal - Itsuki", "Harmo Rei"},
                                  "error - Inst")
              .empty());
    // No accompaniment, or one voice: nothing to go by.
    CHECK(wizard::otherSongVoices({"error - Lead", "Kirali"}, {}).empty());
    CHECK(wizard::otherSongVoices({"Kirali"}, "error - Inst").empty());
}

// One voice and its accompaniment: the song's words are the
// accompaniment's, no singer (the user, 2026-12-01: 晚餐歌_LeadVocal 1 with
// 晚餐歌_伴奏 was a singer 晚餐歌, its track Lead_晚餐歌, where 少女レイ's
// two voices made Lead and Harmo). A word not in it still names someone.
void oneVoiceAndItsAccompaniment()
{
    auto sorted = wizard::sortDropped({at("晚餐歌_LeadVocal 1", {{0, 30}}), at("晚餐歌_伴奏", {{0, kBlocks}})});
    CHECK(sorted.accompaniment == 1 && sorted.voices == std::vector<int>{0});
    CHECK(sorted.singerNames == std::vector<juce::String>{juce::String()} && sorted.singers == std::vector<int>{0});
    sorted = wizard::sortDropped({at("Yuzumi lead", {{0, 30}}), at("song Inst", {{0, kBlocks}})});
    CHECK(sorted.singerNames == std::vector<juce::String>{"Yuzumi"});
    sorted = wizard::sortDropped({at("song - Yuzumi lead", {{0, 30}}), at("song - Inst", {{0, kBlocks}})});
    CHECK(sorted.singerNames == std::vector<juce::String>{"Yuzumi"});
    // Two voices or more tell the song's words by themselves: people named
    // in the accompaniment's name too are still people.
    sorted = wizard::sortDropped({at("Rei lead", {{0, 20}}), at("Itsuki lead", {{20, 40}}),
                                  at("Rei Itsuki - Inst", {{0, kBlocks}})});
    CHECK(sorted.singerNames.size() == 2);
    // No accompaniment: nothing to tell by, as before.
    sorted = wizard::sortDropped({at("晚餐歌_LeadVocal 1", {{0, 30}})});
    CHECK(sorted.singerNames == std::vector<juce::String>{juce::String::fromUTF8("晚餐歌")});
}

int main()
{
    otherSongByTheNames();
    oneVoiceAndItsAccompaniment();
    // 1. error: whose by the names (rei, Itsuki - each in 2 files, one a
    // lead), each a lead and a harmony. Nobody said how many sing (the
    // user, 2026-11-28).
    auto error = errorSong(true);
    auto sorted = wizard::sortDropped(error);
    CHECK(sorted.accompaniment == 2 && sorted.leftOut.empty());
    CHECK(sorted.singerNames == std::vector<juce::String>({"Itsuki", "Rei"}));
    CHECK(sorted.voices.size() == 4);
    CHECK(nameOf(error, sorted, 0) == "error - Lead vocal - Itsuki" && sorted.roles[0] == VoiceRole::lead && sorted.singers[0] == 0);
    CHECK(nameOf(error, sorted, 1) == "error - Harmo Itsuki" && sorted.roles[1] == VoiceRole::harmony && sorted.singers[1] == 0);
    CHECK(nameOf(error, sorted, 2) == "error - Lead vocal - rei" && sorted.roles[2] == VoiceRole::lead && sorted.singers[2] == 1);
    CHECK(nameOf(error, sorted, 3) == "error - Harmo Rei" && sorted.roles[3] == VoiceRole::harmony && sorted.singers[3] == 1);
    // ... with a file of another song among them (the user, 2026-11-28): the
    // song's word is no longer in every name, and was taken for a person -
    // over Itsuki's and Rei's files, every one of theirs was no one known's.
    // A word over another person's files is nobody's; the other song's file
    // names nobody here.
    auto mixed = error;
    mixed.push_back(at("煙幕_乾音(NEW)", {{0, 20}}));
    sorted = wizard::sortDropped(mixed);
    CHECK(sorted.singerNames == std::vector<juce::String>({"Itsuki", "Rei"}));
    CHECK(sorted.singers == std::vector<int>({0, 0, 1, 1, -1}) && nameOf(mixed, sorted, 4) == juce::String::fromUTF8("煙幕_乾音(NEW)"));
    // ... said to be of another song: no "error" in its name, no word of the
    // others' (the user, 2026-11-30).
    CHECK(sorted.otherSong == std::vector<int>({5}) && sorted.songTitle == "error");
    // A lead of another song, named "<title> lead vocal" as "Yuzumi lead"
    // names a singer: no singer 少女レイ (the user, 2026-11-30), of no one
    // known, said; Itsuki and Rei as they were.
    {
        auto withRei = error;
        withRei.push_back(at("少女レイ lead vocal", {{0, 10}, {18, 32}}));
        sorted = wizard::sortDropped(withRei);
        CHECK(sorted.singerNames == std::vector<juce::String>({"Itsuki", "Rei"}));
        CHECK(sorted.singers == std::vector<int>({0, 0, 1, 1, -1}) &&
              nameOf(withRei, sorted, 4) == juce::String::fromUTF8("少女レイ lead vocal"));
        CHECK(sorted.otherSong == std::vector<int>({5}) && sorted.songTitle == "error");
        // With 煙幕 too: both.
        withRei.push_back(at("煙幕_乾音(NEW)", {{0, 20}}));
        sorted = wizard::sortDropped(withRei);
        CHECK(sorted.singerNames == std::vector<juce::String>({"Itsuki", "Rei"}) && sorted.otherSong.size() == 2);
        CHECK(sorted.singers == std::vector<int>({0, 0, 1, 1, -1, -1}));
        // No accompaniment dropped: no title to go by, as before.
        withRei.erase(withRei.begin() + 2);
        sorted = wizard::sortDropped(withRei);
        CHECK(sorted.otherSong.empty() && sorted.songTitle.isEmpty());
    }
    // The song's own files never: error's alone, 少女レイ's alone.
    CHECK(wizard::sortDropped(error).otherSong.empty());
    // A song nobody is named in: the other song's file is still no one's,
    // not the one singer's.
    {
        const std::vector<wizard::DroppedFile> six{at("六等星_LeadVocal", {{0, 10}, {18, 32}}), at("六等星_合音", {{4, 8}}),
                                                   at("六等星_伴奏", {{0, kBlocks}}), at("煙幕_乾音(NEW)", {{0, 20}})};
        sorted = wizard::sortDropped(six);
        CHECK(sorted.accompaniment == 2 && sorted.otherSong == std::vector<int>({3}));
        CHECK(sorted.singerNames.size() == 1 && sorted.singerNames[0].isEmpty());
        CHECK(sorted.singers == std::vector<int>({0, 0, -1}) &&
              nameOf(six, sorted, 2) == juce::String::fromUTF8("煙幕_乾音(NEW)"));
        CHECK(sorted.songTitle == juce::String::fromUTF8("六等星"));
    }
    // ... the song's word missing from one name: the same.
    auto untitled = error;
    untitled[1] = at("Harmo Rei", {{31, 35}});
    sorted = wizard::sortDropped(untitled);
    CHECK(sorted.singerNames == std::vector<juce::String>({"Itsuki", "rei"}) && // as first written
          sorted.singers == std::vector<int>({0, 0, 1, 1}));
    CHECK(sorted.otherSong.empty()); // "Rei" is another file's word: this song's
    // Words always together are one name.
    sorted = wizard::sortDropped({at("song - Lead - Mizuki Itsuki", {{0, 10}}), at("song - Harmo - Mizuki Itsuki", {{0, 10}}),
                                  at("song - Lead - Oboro", {{10, 20}})});
    CHECK(sorted.singerNames == std::vector<juce::String>({"Mizuki Itsuki", "Oboro"}) &&
          sorted.singers == std::vector<int>({0, 0, 1}));
    // ... names saying nobody: one singer; lead or harmony by who sings alone
    // (the sound never says who: the user, 2026-11-28).
    const auto plain = errorSong(false);
    CHECK(wizard::soloShare(plain, {0, 1, 3, 4}, 0) == 0.0);  // Itsuki's octave double
    CHECK(wizard::soloShare(plain, {0, 1, 3, 4}, 3) >= 0.10); // his lead
    sorted = wizard::sortDropped(plain);
    CHECK(sorted.accompaniment == 2 && sorted.singerNames == std::vector<juce::String>({juce::String()}));
    CHECK(nameOf(plain, sorted, 0) == "error 1" && nameOf(plain, sorted, 1) == "error 2");
    CHECK(sorted.roles == std::vector<VoiceRole>({VoiceRole::lead, VoiceRole::lead, VoiceRole::harmony, VoiceRole::harmony}));
    CHECK(sorted.singers == std::vector<int>({0, 0, 0, 0}));

    // 2. 少女レイ: its name was taken for a harmony's (JUCE compared "ハモ"
    // by its first bytes, which every katakana word has); and the song's
    // word, in every name, is nobody's (it was taken for a person once the
    // first file had let it go).
    const std::vector<wizard::DroppedFile> rei{at("少女レイ Harmo", {{4, 8}, {20, 30}}),
                                               at("少女レイ Inst", {{0, kBlocks}}),
                                               at("少女レイ lead vocal", {{0, 10}, {18, 32}})};
    CHECK(!wizard::nameSaysHarmony(juce::String::fromUTF8("少女レイ lead vocal")) &&
          wizard::nameSaysLead(juce::String::fromUTF8("少女レイ lead vocal")));
    sorted = wizard::sortDropped(rei);
    CHECK(sorted.accompaniment == 1 && sorted.voices == std::vector<int>({2, 0}));
    CHECK(sorted.roles == std::vector<VoiceRole>({VoiceRole::lead, VoiceRole::harmony}));
    CHECK(sorted.singers == std::vector<int>({0, 0}) && sorted.singerNames.size() == 1 && sorted.singerNames[0].isEmpty());
    CHECK(sorted.otherSong.empty());

    // 3. A singer's lead in two files (the user: lead_1 and lead_2 overlap,
    // still one person), named only by the singer (Neon Light: Rei.wav,
    // Kirali.wav, Yuzumi.wav), and stems of real sessions.
    sorted = wizard::sortDropped({at("rei_lead_1", {{0, 10}, {20, 30}}), at("rei_lead_2", {{8, 14}, {28, 36}}),
                                  at("rei harmo", {{20, 30}})});
    CHECK(sorted.roles == std::vector<VoiceRole>({VoiceRole::lead, VoiceRole::lead, VoiceRole::harmony}));
    CHECK(sorted.singerNames.size() == 1 && sorted.singers == std::vector<int>({0, 0, 0}));
    sorted = wizard::sortDropped({at("Kirali", {{10, 20}, {30, 36}}), at("Neon Light_Inst", {{0, kBlocks}}),
                                  at("Rei", {{0, 10}, {30, 36}}), at("Yuzumi", {{20, 30}, {30, 36}})});
    CHECK(sorted.accompaniment == 1 && sorted.singerNames == std::vector<juce::String>({"Kirali", "Rei", "Yuzumi"}));
    CHECK(sorted.singers == std::vector<int>({0, 1, 2}));
    CHECK(sorted.roles == std::vector<VoiceRole>({VoiceRole::lead, VoiceRole::lead, VoiceRole::lead}));
    // Someone in one file: a person when it names a lead.
    sorted = wizard::sortDropped({at("rei lead", {{0, 10}}), at("rei harmo", {{0, 10}}), at("Yuzumi lead", {{10, 20}})});
    CHECK(sorted.singerNames == std::vector<juce::String>({"rei", "Yuzumi"}) && sorted.singers == std::vector<int>({0, 0, 1}));
    // A file naming nobody, beside people named: not known (the user says).
    sorted = wizard::sortDropped({at("rei lead", {{0, 10}}), at("rei harmo", {{0, 10}}), at("lead 2", {{10, 20}})});
    CHECK(sorted.singerNames == std::vector<juce::String>({"rei"}) && sorted.singers == std::vector<int>({0, 0, -1}));
    // No person: ad libs named alike (kisu's "baka" in 3 takes, no lead
    // among them), a laugh alone (one file, no lead in its name).
    sorted = wizard::sortDropped({at("kisu_LeadMain ", {{0, 30}}), at("kisu_Harmo L", {{0, 10}}),
                                  at("kisu_ad-libs-baka take1", {{30, 32}}), at("kisu_ad-libs-baka take2", {{32, 34}}),
                                  at("kisu_ad-libs-baka take3", {{34, 36}})});
    CHECK(sorted.singerNames.size() == 1 && sorted.singerNames[0].isEmpty());
    CHECK(sorted.roles == std::vector<VoiceRole>({VoiceRole::lead, VoiceRole::harmony, VoiceRole::harmony, VoiceRole::harmony,
                                                  VoiceRole::harmony}));
    sorted = wizard::sortDropped({at("Lead Main", {{0, 30}}), at("Harmo 1 L", {{0, 10}}), at("creepy laugh", {{36, 39}})});
    CHECK(sorted.singerNames.size() == 1 && sorted.singerNames[0].isEmpty() &&
          sorted.singers == std::vector<int>({0, 0, 0}));
    // Octave doubles and doubles (the user, 2026-11-28: error's "Harmo
    // Itsuki" is an 8vb dub; 2026-11-30: a part of its own, Dubbing, not a
    // harmony): nobody's name. A harmony's word first ("Harmo Double").
    CHECK(wizard::nameSaysDubbing("Itsuki Dub 8vb") && wizard::nameSaysDubbing("Lead 8va") &&
          wizard::nameSaysDubbing("Lead Oct") && wizard::nameSaysDubbing("Lead octave down") &&
          wizard::nameSaysDubbing(juce::String::fromUTF8("主唱 低八度")) && !wizard::nameSaysLead("Lead 8vb"));
    CHECK(!wizard::nameSaysHarmony("Itsuki Dub 8vb") && !wizard::nameSaysHarmony("Lead 8va") &&
          !wizard::nameSaysHarmony(juce::String::fromUTF8("主唱 低八度")));
    CHECK(wizard::nameSaysHarmony("Harmo Double") && !wizard::nameSaysDubbing("Harmo Double"));
    CHECK(wizard::dubbingWord("error - 8vb Itsuki") == "8vb" && wizard::dubbingWord("Lead 8VA") == "8VA" &&
          wizard::dubbingWord("rei double 2") == "Double" && wizard::dubbingWord("Lead Dub 1") == "Dub" &&
          wizard::dubbingWord(juce::String::fromUTF8("主唱 低八度")) == juce::String::fromUTF8("八度") &&
          wizard::dubbingWord("rei lead").isEmpty() && wizard::dubbingWord("Dubai").isEmpty());
    sorted = wizard::sortDropped({at("Itsuki lead", {{0, 10}}), at("Itsuki harmo", {{0, 10}}), at("Itsuki 8vb", {{0, 10}}),
                                  at("rei lead", {{10, 20}}), at("rei harmo", {{10, 20}})});
    CHECK(sorted.singerNames == std::vector<juce::String>({"Itsuki", "rei"}) &&
          sorted.singers == std::vector<int>({0, 0, 0, 1, 1}));
    // Each singer's lead, dubbing, then harmonies.
    CHECK(sorted.roles == std::vector<VoiceRole>({VoiceRole::lead, VoiceRole::dubbing, VoiceRole::harmony,
                                                  VoiceRole::lead, VoiceRole::harmony}));
    CHECK(sorted.voices == std::vector<int>({0, 2, 1, 3, 4}));
    CHECK(wizard::nameSaysLead("Lead Main") && wizard::nameSaysLead("kisu_LeadMain ") && wizard::nameSaysLead("Outro Main") &&
          wizard::nameSaysLead("Teeth_Kirali_Main Lead 2"));
    CHECK(wizard::nameSaysDubbing("Lead Dub 1") && !wizard::nameSaysLead("Lead Dub 1")); // a double
    CHECK(wizard::nameSaysHarmony("Ad Lib 3") && wizard::nameSaysHarmony("kisu_ad-libs") &&
          wizard::nameSaysHarmony("Teeth_Kirali_Har High 2") && wizard::nameSaysHarmony("Outro Harmo L") &&
          wizard::nameSaysHarmony("Backing Vocals") && wizard::nameSaysHarmony(juce::String::fromUTF8("六等星_合音")));
    CHECK(!wizard::nameSaysHarmony("Charlie") && !wizard::nameSaysHarmony("Shark")); // "har" is a word
    CHECK(wizard::nameWords("kisu_LeadMain ") == juce::StringArray("kisu", "Lead", "Main"));
    CHECK(wizard::nameWords(juce::String::fromUTF8("六等星_LeadVocal2")) ==
          juce::StringArray(juce::String::fromUTF8("六等星"), "Lead", "Vocal", "2"));
    CHECK(wizard::nameWords(juce::String::fromUTF8("澪Rei - 少女レイ（Harmo）")) ==
          juce::StringArray(juce::String::fromUTF8("澪"), "Rei", juce::String::fromUTF8("少女レイ"), "Harmo"));

    // 4. Two accompaniments: the one named so; the other left out. A voice's
    // name keeps a dense voice a voice; an accompaniment's name, a sparse one.
    sorted = wizard::sortDropped({at("mix v18", {{0, kBlocks}}), at("song Inst", {{0, kBlocks}}),
                                  at("lead", {{0, kBlocks}}), at("pad (伴奏)", {{0, 10}, {20, 30}})});
    CHECK(sorted.accompaniment == 1); // named, and the fuller of the two named
    CHECK(sorted.leftOut.size() == 2);
    CHECK(sorted.voices == std::vector<int>({2}) && sorted.roles[0] == VoiceRole::lead);
    // ... one just dropped on a page that had one: the one just dropped,
    // the one before put aside unsaid (the user, 2026-12-01: 晚餐歌's
    // accompaniment dropped over 六等星's changed nothing).
    {
        const std::vector<wizard::DroppedFile> again{
            at("晚餐歌_伴奏", {{0, kBlocks}}), at("六等星_LeadVocal", {{0, 30}}), at("六等星_合音", {{10, 20}}),
            at("六等星_伴奏", {{0, kBlocks}})};
        CHECK(wizard::sortDropped(again).accompaniment == 3); // all at once: by name, 六 before 晚
        const auto dropped = wizard::sortDropped(again, 1);
        CHECK(dropped.accompaniment == 0 && dropped.leftOut.empty() && dropped.voices.size() == 2);
        // Two just dropped: the one named so of them; the other said left out.
        const std::vector<wizard::DroppedFile> two{at("mix v18", {{0, kBlocks}}), at("晚餐歌_伴奏", {{0, kBlocks}}),
                                                   at("六等星_LeadVocal", {{0, 30}}), at("六等星_伴奏", {{0, kBlocks}})};
        const auto both = wizard::sortDropped(two, 2);
        CHECK(both.accompaniment == 1 && both.leftOut == std::vector<int>{0});
    }
    // A take sung without a break, over a small part of the song, is no
    // accompaniment: heard over less than half of it.
    sorted = wizard::sortDropped({at("song", {{0, kBlocks}}), at("take 7", {{30, 36}}), at("lead", {{0, 30}})});
    CHECK(sorted.accompaniment == 0 && sorted.voices.size() == 2 && sorted.leftOut.empty());
    // A file that could not be read is not taken for the accompaniment by its sound.
    sorted = wizard::sortDropped({at("unknown", {}, false), at("vox", {{0, 30}})});
    CHECK(sorted.accompaniment == -1 && sorted.voices.size() == 2);
    // The one singer has a lead: theirs most on its own, though it sings little.
    sorted = wizard::sortDropped({at("a vocal", {{0, 30}}), at("b vocal", {{0, 30}})});
    CHECK(sorted.roles == std::vector<VoiceRole>({VoiceRole::lead, VoiceRole::harmony}));

    // 5. The song's name, for the Save panel (the user, 2026-11-28): the words
    // every name has, less parts and accompaniment words; else the
    // accompaniment's name less those; else nothing.
    const auto u = [](const char* text) { return juce::String::fromUTF8(text); };
    CHECK(wizard::songTitle({"error - Harmo Itsuki", "error - Harmo Rei", "error - Inst", "error - Lead vocal - Itsuki",
                             "error - Lead vocal - rei"},
                            "error - Inst") == "error");
    CHECK(wizard::songTitle({u("少女レイ Harmo"), u("少女レイ lead vocal"), u("少女レイ Inst")}, u("少女レイ Inst")) ==
          u("少女レイ"));
    CHECK(wizard::songTitle({"Always Remember_LV_Hiyori", "always remember_Harmo_Hiyori", "Always Remember_Inst"},
                            "Always Remember_Inst") == "Always Remember");
    CHECK(wizard::songTitle({u("六等星_LV"), u("六等星_伴奏")}, u("六等星_伴奏")) == u("六等星"));
    CHECK(wizard::songTitle({"1999 Lead", "1999 Harmo"}, {}) == "1999"); // a number kept
    // Another song's file among them: from the accompaniment.
    CHECK(wizard::songTitle({"error - Lead vocal - rei", u("煙幕_Vo"), "error - Inst"}, "error - Inst") == "error");
    // Nothing in common, no accompaniment's name: nothing.
    CHECK(wizard::songTitle({"take one", "other"}, {}).isEmpty());
    CHECK(wizard::songTitle({"Lead", "Harmo"}, "Inst").isEmpty());
    // One name: not a song's (it is the recording's).
    CHECK(wizard::songTitle({"error - Lead vocal - rei"}, {}).isEmpty());
    // Words alike in bytes are not the same (JUCE's UTF-8 compare): 少女レイ, 少女ハモ.
    CHECK(wizard::songTitle({u("少女レイ a"), u("少女ハモ a")}, {}).isEmpty());
    std::printf("DropSortTests: all passed\n");
    return 0;
}
