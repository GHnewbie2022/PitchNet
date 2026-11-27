// Several files dropped on the wizard at once (UI/Wizard/DropSort.h; the
// user, 2026-11-27): the accompaniment, the leads and the harmonies, with
// the files and the quiet shares measured from the test songs.
#include "../Source/UI/Wizard/DropSort.h"
#include "TestAssert.h"

#include <cstdio>

namespace
{
using wizard::VoiceRole;

wizard::DroppedFile at(const char* name, double quietPercent, bool read = true)
{
    return {juce::File("/songs/" + juce::String::fromUTF8(name) + ".wav"), quietPercent / 100.0, read};
}

juce::String nameOf(const std::vector<wizard::DroppedFile>& files, int index)
{
    return files[static_cast<size_t>(index)].file.getFileNameWithoutExtension();
}
} // namespace

int main()
{
    // 1. error: two leads (a duet), two harmonies, the accompaniment - in
    // the order Finder gives them. The leads sing 44.1 / 37.3 % quiet and
    // Itsuki's harmony sings more than his lead: only its name says harmony.
    const std::vector<wizard::DroppedFile> error{at("error - Harmo Itsuki", 34.3), at("error - Harmo Rei", 83.9),
                                                 at("error - Inst", 0.0), at("error - Lead vocal - Itsuki", 44.1),
                                                 at("error - Lead vocal - rei", 37.3)};
    auto sorted = wizard::sortDropped(error);
    CHECK(sorted.accompaniment == 2 && sorted.leftOut.empty());
    CHECK(sorted.voices.size() == 4);
    CHECK(nameOf(error, sorted.voices[0]) == "error - Lead vocal - rei" && sorted.roles[0] == VoiceRole::lead);
    CHECK(nameOf(error, sorted.voices[1]) == "error - Lead vocal - Itsuki" && sorted.roles[1] == VoiceRole::lead);
    CHECK(nameOf(error, sorted.voices[2]) == "error - Harmo Itsuki" && sorted.roles[2] == VoiceRole::harmony);
    CHECK(nameOf(error, sorted.voices[3]) == "error - Harmo Rei" && sorted.roles[3] == VoiceRole::harmony);

    // 2. Names that say nothing: the accompaniment by its sound; the one
    // singing most a lead, one singing clearly less a harmony (六等星).
    const std::vector<wizard::DroppedFile> plain{at("take 3", 53.6), at("take 1", 0.4), at("take 2", 6.9)};
    sorted = wizard::sortDropped(plain);
    CHECK(sorted.accompaniment == 1);
    CHECK(sorted.voices == std::vector<int>({2, 0}));
    CHECK(sorted.roles == std::vector<VoiceRole>({VoiceRole::lead, VoiceRole::harmony}));
    // ... and two singing about as much: a duet, two leads.
    sorted = wizard::sortDropped({at("A", 44.1), at("B", 37.3)});
    CHECK(sorted.accompaniment == -1 && sorted.voices == std::vector<int>({1, 0}));
    CHECK(sorted.roles == std::vector<VoiceRole>({VoiceRole::lead, VoiceRole::lead}));
    // 少女レイ: 24.7 against 40.8, just past the margin.
    sorted = wizard::sortDropped({at("girl a", 40.8), at("girl b", 24.7)});
    CHECK(sorted.roles == std::vector<VoiceRole>({VoiceRole::lead, VoiceRole::harmony}) && sorted.voices[0] == 1);

    // 3. Two accompaniments: the one named so; the other left out. A voice's
    // name keeps a dense voice a voice; an accompaniment's name, a sparse one.
    sorted = wizard::sortDropped({at("mix v18", 0.0), at("song Inst", 0.5), at("lead", 2.0), at("pad (伴奏)", 9.0)});
    CHECK(sorted.accompaniment == 1);
    CHECK(sorted.leftOut == std::vector<int>({3, 0}) || sorted.leftOut == std::vector<int>({0, 3}));
    CHECK(sorted.voices == std::vector<int>({2}) && sorted.roles[0] == VoiceRole::lead);
    // A file that could not be read is not taken for the accompaniment by its sound.
    sorted = wizard::sortDropped({at("unknown", 0.0, false), at("vox", 20.0)});
    CHECK(sorted.accompaniment == -1 && sorted.voices.size() == 2);

    // 4. The names.
    CHECK(wizard::nameSaysHarmony("Harmo Rei") && wizard::nameSaysHarmony(juce::String::fromUTF8("六等星_合音")) &&
          wizard::nameSaysHarmony("Backing Vocals"));
    CHECK(!wizard::nameSaysHarmony("Lead vocal"));
    CHECK(wizard::nameSaysLead("error - Lead vocal - rei") && wizard::nameSaysLead(juce::String::fromUTF8("主唱")));
    CHECK(!wizard::nameSaysLead("Lead Harmo")); // a harmony's name wins
    std::printf("DropSortTests: all passed\n");
    return 0;
}
