// The wizard without its window (spec section 15): when it may go on from
// the files, what the key check holds, and the key it writes - with the
// calls the App's window makes (wizard::Model, keyfinder::find, KeyState).
#include "TestAssert.h"

#include "../Source/UI/Wizard/WizardModel.h"
#include "../Source/Undo/KeyFlagEdits.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/ScaleUtils.h"

#include <cmath>
#include <cstdio>

namespace
{
const juce::File voiceFile("/tmp/voice.wav"), backingFile("/tmp/backing.wav"),
    otherBacking("/tmp/other.wav");

// A chroma made by hand: 10 s windows, each with the major scale on keys[k].
keyfinder::Chroma chromaOf(const std::vector<int>& keys)
{
    keyfinder::Chroma chroma;
    chroma.frameSeconds = 1024.0 / 12000.0;
    const int perWindow = static_cast<int>(std::lround(keyfinder::kWindowSeconds / chroma.frameSeconds));
    for (const int key : keys)
        for (int f = 0; f < perWindow; ++f)
        {
            std::array<float, 12> frame{};
            for (int c = 0; c < 12; ++c)
                frame[static_cast<size_t>(c)] = keyfinder::inMajorScale(c, key) ? 1.0f : 0.05f;
            chroma.frames.push_back(frame);
        }
    return chroma;
}

std::vector<keyfinder::VocalNote> sing(const std::vector<double>& pitches, int count, double start)
{
    std::vector<keyfinder::VocalNote> notes;
    for (int i = 0; i < count; ++i)
        notes.push_back({start + 0.5 * i, 26.0, pitches[static_cast<size_t>(i) % pitches.size()], false});
    return notes;
}

// G# for 90 s, then A for 50 s: the accompaniment and the voice alike.
keyfinder::Result modulating()
{
    std::vector<int> keys(9, 8);
    keys.insert(keys.end(), 5, 9);
    const auto chroma = chromaOf(keys);
    auto notes = sing({68.0, 70.0, 72.0, 73.0, 75.0, 77.0, 79.0}, 170, 0.0);
    const auto later = sing({69.0, 71.0, 73.0, 74.0, 76.0, 78.0, 80.0}, 90, 90.0);
    notes.insert(notes.end(), later.begin(), later.end());
    return keyfinder::find(notes, &chroma);
}

keyfinder::Result steady(int key, int windows)
{
    const auto chroma = chromaOf(std::vector<int>(static_cast<size_t>(windows), key));
    return keyfinder::find(sing({60.0 + key, 62.0 + key, 64.0 + key, 67.0 + key, 69.0 + key}, 20 * windows, 0.0),
                           &chroma);
}

void fill(Project& project, int frames)
{
    auto& audio = project.getAudioData();
    audio.sampleRate = SAMPLE_RATE;
    audio.f0.assign(static_cast<size_t>(frames), 220.0f);
    audio.voicedMask.assign(static_cast<size_t>(frames), true);
    audio.warpMap.setLength(static_cast<double>(frames));
}

// 29. A new project: a row's recording, the accompaniment and the tick
// before it may go on (the user, 2026-12-01: the tick back); another
// accompaniment asks it again.
void aNewProjectNeedsBothFilesAndTheTick()
{
    auto model = wizard::Model::fresh();
    CHECK(model.page == wizard::Page::files && !model.existingProject);
    CHECK(!model.canAnalyse() && !model.hasFiles() && model.previewFiles().isEmpty());
    model.setVoice(0, voiceFile);
    CHECK(!model.canAnalyse() && model.hasFiles());
    model.setBacking(backingFile);
    CHECK(!model.aligned && !model.canAnalyse());
    model.aligned = true;
    CHECK(model.canAnalyse());
    CHECK(model.previewFiles() == juce::Array<juce::File>({voiceFile, backingFile}));
    CHECK(!model.nothingToAsk());
    model.setBacking(juce::File("/tmp/another backing.wav"));
    CHECK(!model.aligned && !model.canAnalyse());
    model.setBacking(backingFile);
    model.aligned = true;
    model.setVoice(0, juce::File{});
    CHECK(!model.canAnalyse() && model.hasFiles() && model.previewFiles() == juce::Array<juce::File>({backingFile}));
    // Each file's peaks, kept for the page's waveform (none: nothing kept).
    model.keepPeaks(backingFile, {0.1f, 0.5f});
    model.keepPeaks(voiceFile, {});
    CHECK(model.peaks.size() == 1 && model.peaks[backingFile.getFullPathName()].size() == 2);
}

// 29b. Several singers (the user, 2026-11-28: nobody says how many - the
// files' names do; a row's menu moves it to another singer or a new one).
// Every row needs its own file, none twice, none the accompaniment's.
void severalLeads()
{
    using Kind = wizard::Model::RowChoice::Kind;
    auto model = wizard::Model::fresh();
    CHECK(model.voiceCount() == 1 && model.singerCount() == 1 && model.firstVoiceMissing() == 0);
    const auto a = juce::File("/tmp/a.wav"), b = juce::File("/tmp/b.wav"), c = juce::File("/tmp/c.wav");
    // Rows by hand: a lead more, a harmony.
    CHECK(model.applyRowChoice(0, {Kind::addLead}) && model.applyRowChoice(0, {Kind::addHarmony}));
    CHECK(model.voiceCount() == 3 && model.roleOf(1) == wizard::VoiceRole::lead &&
          model.roleOf(2) == wizard::VoiceRole::harmony && model.numberInRole(1) == 2 && model.countInRole(0) == 2);
    model.setVoice(0, a);
    model.setVoice(1, b);
    model.setVoice(5, c); // no such row
    model.setBacking(backingFile);
    model.aligned = true;
    CHECK(!model.canAnalyse()); // the harmony's row has none
    model.setVoice(2, b);
    CHECK(model.voicesClash() && !model.canAnalyse()); // b twice
    model.setVoice(2, backingFile);
    CHECK(model.voicesClash() && !model.canAnalyse()); // the accompaniment's
    model.setVoice(2, c);
    CHECK(!model.voicesClash() && model.firstVoiceMissing() < 0 && model.canAnalyse());

    // A row's menu (the user, 2026-11-27: a menu, not a switch).
    CHECK(!model.canChoose(0, {Kind::singer, 0}) && !model.canChoose(0, {Kind::singer, 1}));
    CHECK(model.canChoose(1, {Kind::newSinger}) && model.applyRowChoice(1, {Kind::newSinger}));
    CHECK(model.singerCount() == 2 && model.singerNames[1].isEmpty());
    CHECK(model.voices[2] == b && model.singerOf(2) == 1); // after the first singer's rows
    CHECK(!model.canChoose(2, {Kind::newSinger})); // its singer's only row
    CHECK(!model.canChoose(2, {Kind::harmony}));   // its singer's only lead
    CHECK(!model.canChoose(2, {Kind::dubbing}));   // ... nor a dubbing
    // A dubbing (the user, 2026-11-30): from a harmony, and back; added as a row.
    CHECK(model.canChoose(1, {Kind::dubbing}) && model.applyRowChoice(1, {Kind::dubbing}));
    CHECK(model.roleOf(1) == wizard::VoiceRole::dubbing && model.voices[1] == c);
    CHECK(!model.canChoose(1, {Kind::dubbing}) && model.canChoose(1, {Kind::harmony})); // its only dubbing may be a harmony
    CHECK(model.applyRowChoice(1, {Kind::harmony}) && model.roleOf(1) == wizard::VoiceRole::harmony);
    CHECK(model.applyRowChoice(0, {Kind::addDubbing}) && model.voiceCount() == 4);
    CHECK(model.roleOf(1) == wizard::VoiceRole::dubbing && model.voices[1] == juce::File{} && model.singerOf(1) == 0);
    CHECK(model.roleOf(2) == wizard::VoiceRole::harmony); // a singer's lead, dubbing, harmony
    CHECK(model.applyRowChoice(1, {Kind::remove}) && model.voiceCount() == 3);
    CHECK(model.applyRowChoice(1, {Kind::singer, 1})); // the harmony to the second singer
    CHECK(model.voices[2] == c && model.singerOf(2) == 1 && model.roleOf(2) == wizard::VoiceRole::harmony);
    CHECK(model.applyRowChoice(0, {Kind::singer, 1})); // the first singer's last row: no first singer left
    CHECK(model.singerCount() == 1 && model.rowsOfSinger(0) == 3);
    CHECK(model.applyRowChoice(2, {Kind::remove}) && model.voiceCount() == 2);
    CHECK(model.applyRowChoice(1, {Kind::remove}) && model.voiceCount() == 1);
    CHECK(!model.canChoose(0, {Kind::remove})); // the page keeps a row

    // Files dropped, sorted: the singers the names give, their rows, the accompaniment.
    {
        auto dropped = wizard::Model::fresh();
        const auto heard = [](std::initializer_list<int> on)
        {
            std::vector<bool> active(20, false);
            for (const int t : on)
                active[static_cast<size_t>(t)] = true;
            return active;
        };
        const std::vector<wizard::DroppedFile> files{
            {juce::File("/s/song - Harmo Rei.wav"), 0.5, true, heard({2, 3, 12, 13})},
            {juce::File("/s/song - Inst.wav"), 0.0, true, heard({0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13})},
            {juce::File("/s/song - Lead - Itsuki.wav"), 0.4, true, heard({6, 7, 8, 9, 12, 13})},
            {juce::File("/s/song - Lead - Rei.wav"), 0.3, true, heard({0, 1, 2, 3, 4, 12, 13})}};
        dropped.takeSorted(files, wizard::sortDropped(files));
        CHECK(dropped.voiceCount() == 3 && dropped.singerCount() == 2);
        CHECK(dropped.singerNames[0] == "Rei" && dropped.singerNames[1] == "Itsuki");
        CHECK(dropped.voices[0] == files[3].file && dropped.roleOf(0) == wizard::VoiceRole::lead && dropped.singerOf(0) == 0);
        CHECK(dropped.voices[1] == files[0].file && dropped.roleOf(1) == wizard::VoiceRole::harmony && dropped.singerOf(1) == 0);
        CHECK(dropped.voices[2] == files[2].file && dropped.singerOf(2) == 1);
        CHECK(dropped.backing == files[1].file && !dropped.aligned);
        // Tidied names (the user, 2026-11-28): part, number, singer.
        CHECK(dropped.tidyTrackNames); // on, unless switched off
        CHECK(wizard::tidyNames(dropped) == std::vector<juce::String>({"Lead_Rei", "Harmo_Rei", "Lead_Itsuki"}));
        CHECK(wizard::tidyAccompanimentName() == "Inst");
        // Two leads of one singer: numbered, each; nobody named: the part alone.
        auto two = dropped;
        two.roles[1] = wizard::VoiceRole::lead;
        CHECK(wizard::tidyNames(two) == std::vector<juce::String>({"Lead_1_Rei", "Lead_2_Rei", "Lead_Itsuki"}));
        auto nobody = wizard::Model::fresh();
        nobody.voices = {juce::File("/s/a.wav"), juce::File("/s/b.wav"), juce::File("/s/c.wav")};
        nobody.roles = {wizard::VoiceRole::lead, wizard::VoiceRole::harmony, wizard::VoiceRole::harmony};
        nobody.singers = {0, 0, 0};
        nobody.singerNames = {juce::String()};
        CHECK(wizard::tidyNames(nobody) == std::vector<juce::String>({"Lead", "Harmo_1", "Harmo_2"}));
        // Two singers both unnamed (made on the page): alike names made apart.
        nobody.singers = {0, 1, 1};
        nobody.singerNames = {juce::String(), juce::String()};
        nobody.roles = {wizard::VoiceRole::lead, wizard::VoiceRole::lead, wizard::VoiceRole::harmony};
        CHECK(wizard::tidyNames(nobody) == std::vector<juce::String>({"Lead", "Lead_2", "Harmo"}));
        // A row no singer is known for: the part alone.
        nobody.singers = {0, -1, -1};
        nobody.singerNames = {"Mizuki Itsuki"};
        nobody.roles = {wizard::VoiceRole::lead, wizard::VoiceRole::lead, wizard::VoiceRole::lead};
        CHECK(wizard::tidyNames(nobody) == std::vector<juce::String>({"Lead_Mizuki Itsuki", "Lead_1", "Lead_2"}));
        // A project the wizard made: its locators its accompaniment's, end to
        // end (the user, 2026-11-30); an open one's are left as they are.
        {
            const auto span = wizard::Model::locatorsFor(true, 48000 * 289 + 24000, 48000.0);
            CHECK(span.has_value() && span->first == 0.0 && std::abs(span->second - 289.5) < 1.0e-9);
            CHECK(!wizard::Model::locatorsFor(false, 48000 * 289, 48000.0).has_value());
            CHECK(!wizard::Model::locatorsFor(true, 0, 48000.0).has_value() &&
                  !wizard::Model::locatorsFor(true, 48000, 0.0).has_value());
        }
        // A dubbing: named by its file's word (the user, 2026-11-30:
        // 8vb_Itsuki, Double_Itsuki), Dub with none; numbered among those
        // of the same word.
        {
            auto dubs = wizard::Model::fresh();
            dubs.voices = {juce::File("/s/error - Lead vocal - Itsuki.wav"), juce::File("/s/error - 8vb Itsuki.wav"),
                           juce::File("/s/Itsuki double.wav"), juce::File("/s/b.wav"), juce::File("/s/c.wav"),
                           juce::File("/s/d double.wav"), juce::File("/s/e double.wav")};
            dubs.roles = {wizard::VoiceRole::lead,    wizard::VoiceRole::dubbing, wizard::VoiceRole::dubbing,
                          wizard::VoiceRole::harmony, wizard::VoiceRole::dubbing, wizard::VoiceRole::dubbing,
                          wizard::VoiceRole::dubbing};
            dubs.singers = {0, 0, 0, 0, 0, 1, 1};
            dubs.singerNames = {"Itsuki", "Rei"};
            CHECK(wizard::tidyNames(dubs) == std::vector<juce::String>({"Lead_Itsuki", "8vb_Itsuki", "Double_Itsuki",
                                                                        "Harmo_Itsuki", "Dub_Itsuki", "Double_1_Rei",
                                                                        "Double_2_Rei"}));
        }
        // A singer the names give without a lead of theirs gets an empty
        // lead row to fill.
        wizard::DropSorted noLead;
        noLead.voices = {0};
        noLead.roles = {wizard::VoiceRole::harmony};
        noLead.singers = {0};
        noLead.singerNames = {"Rei"};
        dropped.takeSorted(files, noLead);
        CHECK(dropped.voiceCount() == 2 && dropped.voices[0] == juce::File{} &&
              dropped.roleOf(0) == wizard::VoiceRole::lead && dropped.firstVoiceMissing() == 0);
    }

    // An open project's leads given another recording (the user,
    // 2026-11-27): kept by index; none twice, none the accompaniment's.
    auto open = wizard::Model::fresh();
    open.existingProject = true;
    open.existingVoiceNames = {"Lead A", "Lead B"};
    CHECK(open.canAnalyse() && !open.replacesAny());
    open.replaceVoice(1, b);
    CHECK(open.replacesAny() && open.replacements.size() == 2 && open.replacements[1] == b &&
          open.replacements[0] == juce::File{});
    open.replaceVoice(5, c); // no such lead
    CHECK(open.replacements.size() == 2);
    open.replaceVoice(0, b);
    CHECK(open.voicesClash() && !open.canAnalyse());
    open.replaceVoice(0, a);
    open.setBacking(a);
    CHECK(open.voicesClash());
    open.setBacking(c);
    open.aligned = true;
    CHECK(!open.voicesClash() && open.canAnalyse());
}

// 30. An open project whose accompaniment was confirmed: nothing to ask.
void anOpenProjectIsAskedOnce()
{
    // The accompaniment is the reference track the session names.
    Session session;
    session.addTrack(SessionTrack::Kind::editable);
    const auto id = session.addTrack(SessionTrack::Kind::reference, backingFile);
    session.find(id)->aligned = true;
    session.setInstrumental(id);
    auto model = wizard::Model::forSession(session);
    CHECK(model.existingProject && model.backing == backingFile && model.aligned);
    CHECK(model.nothingToAsk() && model.canAnalyse());

    // Linked but never confirmed (chosen in the left panel): asked.
    session.find(id)->aligned = false;
    model = wizard::Model::forSession(session);
    CHECK(!model.nothingToAsk() && !model.canAnalyse());
    model.aligned = true;
    CHECK(model.canAnalyse());

    // A reference track the session does not name is not the wizard's.
    session.find(id)->aligned = true;
    session.setInstrumental({});
    model = wizard::Model::forSession(session);
    CHECK(model.existingProject && !model.hasBacking() && !model.aligned);

    // No accompaniment: it may go on, on the voice alone.
    Session bare;
    bare.addTrack(SessionTrack::Kind::editable);
    model = wizard::Model::forSession(bare);
    CHECK(!model.hasBacking() && !model.nothingToAsk() && model.canAnalyse());
    model.aligned = false;
    CHECK(model.canAnalyse());
}

// 31. Another accompaniment: the tick is for the file, and goes with it.
void anotherAccompanimentIsAskedAgain()
{
    Session session;
    const auto id = session.addTrack(SessionTrack::Kind::reference, backingFile);
    session.find(id)->aligned = true;
    session.setInstrumental(id);
    auto model = wizard::Model::forSession(session);
    model.setBacking(backingFile); // the same file: still confirmed
    CHECK(model.aligned && model.nothingToAsk());
    model.setBacking(otherBacking);
    CHECK(!model.aligned && !model.canAnalyse() && !model.nothingToAsk());
    model.aligned = true;
    CHECK(model.canAnalyse());
    model.setBacking(juce::File{}); // taken away: the voice alone
    CHECK(!model.aligned && model.canAnalyse());
}

// 32. The session's reference tracks, to choose the accompaniment from:
// offered when there are two or more, or one the session does not name;
// what was said of a track's alignment goes with the track.
void theReferenceTracksToChooseFrom()
{
    Session session;
    session.addTrack(SessionTrack::Kind::editable);
    const auto band = session.addTrack(SessionTrack::Kind::reference, backingFile);
    session.find(band)->aligned = true;
    session.setInstrumental(band);
    // One, and it is the one the session names: as before, nothing to choose.
    auto model = wizard::Model::forSession(session);
    CHECK(model.references.size() == 1 && !model.offersReferences && model.backingTrackId == band);
    CHECK(model.nothingToAsk());

    // A second one (never said to be aligned), and a track with no file yet, which is not offered.
    const auto demo = session.addTrack(SessionTrack::Kind::reference, otherBacking, "Demo");
    session.addTrack(SessionTrack::Kind::reference);
    model = wizard::Model::forSession(session);
    CHECK(model.offersReferences && model.references.size() == 2);
    CHECK(model.references[0].id == band && model.references[1].id == demo && model.references[1].name == "Demo");
    CHECK(model.references[0].name == backingFile.getFileNameWithoutExtension());
    CHECK(model.backingTrackId == band && model.backing == backingFile && model.aligned && model.nothingToAsk());

    // The other chosen: its file, and its own word on alignment - asked.
    CHECK(model.chooseReference(demo));
    CHECK(model.backingTrackId == demo && model.backing == otherBacking && !model.aligned);
    CHECK(!model.canAnalyse() && !model.nothingToAsk());
    model.aligned = true;
    CHECK(model.canAnalyse());
    // Back to the first: what was said of it before still stands.
    CHECK(model.chooseReference(band));
    CHECK(model.backing == backingFile && model.aligned && model.nothingToAsk());
    CHECK(!model.chooseReference("nobody") && model.backingTrackId == band);

    // None of them: by the voice alone.
    model.chooseNone();
    CHECK(!model.hasBacking() && model.backingTrackId.isEmpty() && !model.aligned && model.canAnalyse());
    CHECK(model.offersReferences); // the list stays to choose from

    // A file chosen here: one a track already is, is that track; another is a file of its own.
    model.setBacking(otherBacking);
    CHECK(model.backingTrackId == demo && !model.aligned);
    const juce::File third = otherBacking.getSiblingFile("third.wav");
    model.setBacking(third);
    CHECK(model.backing == third && model.backingTrackId.isEmpty() && !model.aligned && !model.canAnalyse());

    // One reference track that the session does not name: offered, with nothing chosen.
    Session unnamed;
    unnamed.addTrack(SessionTrack::Kind::editable);
    const auto only = unnamed.addTrack(SessionTrack::Kind::reference, backingFile);
    model = wizard::Model::forSession(unnamed);
    CHECK(model.offersReferences && !model.hasBacking() && model.backingTrackId.isEmpty() && model.canAnalyse());
    CHECK(model.chooseReference(only) && model.backing == backingFile && !model.canAnalyse());
    // A new project has none to offer.
    CHECK(!wizard::Model::fresh().offersReferences && wizard::Model::fresh().references.empty());
}

// 34. The key check: one stretch when no change is found; a change added
// makes two, each with its two candidates; taken away, one again.
void theStretchesOfTheKeyCheck()
{
    wizard::Model model;
    model.setResult(steady(0, 12)); // C for 2 minutes
    CHECK(model.getStretches().size() == 1);
    auto whole = model.getStretches().front();
    CHECK(whole.first == 0 && whole.chosen == 0 && whole.second != 0);
    CHECK(std::abs(whole.startSeconds) < 1.0e-9 && whole.endSeconds > 119.0);
    CHECK(model.stretchAt(0.0) == 0 && model.stretchAt(500.0) == 0);

    CHECK(model.addChangeAt(60.0));
    CHECK(model.getStretches().size() == 2);
    const auto a = model.getStretches()[0], b = model.getStretches()[1];
    CHECK(std::abs(a.endSeconds - 60.0) < 1.0e-9 && std::abs(b.startSeconds - 60.0) < 1.0e-9);
    CHECK(a.first == 0 && b.first == 0 && a.second != a.first && b.second != b.first);
    CHECK(a.chosen == 0 && b.chosen == 0);
    CHECK(model.stretchAt(59.9) == 0 && model.stretchAt(60.0) == 1);
    // Not within a second of another change or an end.
    CHECK(!model.addChangeAt(60.5) && !model.addChangeAt(59.5) && !model.addChangeAt(0.5));
    CHECK(model.getStretches().size() == 2);

    // Any of the twelve keys can be chosen for a stretch.
    model.choose(1, 14);
    CHECK(model.getStretches()[1].chosen == 2);
    CHECK(model.moveChange(1, 75.0));
    CHECK(std::abs(model.getStretches()[1].startSeconds - 75.0) < 1.0e-9 &&
          model.getStretches()[1].chosen == 2);
    CHECK(model.moveChange(1, 500.0)); // held a second inside the end
    CHECK(model.getStretches()[1].startSeconds < model.getStretches()[1].endSeconds - 0.99);
    CHECK(!model.removeChange(0) && model.removeChange(1));
    CHECK(model.getStretches().size() == 1 && model.getStretches()[0].chosen == 0);
    CHECK(std::abs(model.getStretches()[0].endSeconds - whole.endSeconds) < 1.0e-9);

    // A song that changes key comes as two stretches, each on its own key.
    model.setResult(modulating());
    CHECK(model.getStretches().size() == 2);
    CHECK(model.getStretches()[0].chosen == 8 && model.getStretches()[1].chosen == 9);
    CHECK(model.getStretches()[0].second != 8 && model.getStretches()[1].second != 9);
    // A change added inside the second: its two halves are both on A.
    CHECK(model.addChangeAt(120.0));
    CHECK(model.getStretches().size() == 3);
    CHECK(model.getStretches()[1].first == 9 && model.getStretches()[2].first == 9);
}

// 32, 33. Confirmed: the first stretch's key and mode (major, as found here), and the changes
// of key, as one history step - over whatever the analysis had guessed.
void whatIsWrittenWhenTheKeyIsConfirmed()
{
    Project project;
    fill(project, 12100); // 140 s
    // As the analysis may leave it (ScaleUtils::detectAndApplyScale): minor.
    project.setProjectKey(5, ScaleMode::Minor);
    wizard::Model model;
    model.setResult(modulating());
    PitchUndoManager history;

    const auto before = KeyState::of(project);
    const auto after = model.confirmed(project);
    after.applyTo(project);
    history.addAction(std::make_unique<KeyChangeAction>(project, before, after, "Confirm Key"));
    CHECK(project.getScaleRootNote() == 8 && project.getPreferredScaleMode() == ScaleMode::Major);
    CHECK(project.getKeyChanges().size() == 1);
    const auto change = project.getKeyChanges().front();
    CHECK(change.root == 9);
    const double changeSeconds = static_cast<double>(change.sourceFrame) * HOP_SIZE / SAMPLE_RATE;
    CHECK(std::abs(changeSeconds - model.getStretches()[1].startSeconds) < 0.02);
    CHECK(project.keyRootAt(100) == 8 && project.keyRootAt(change.sourceFrame + 1) == 9);

    history.undo(); // the whole of it
    CHECK(project.getKeyChanges().empty());
    CHECK(project.getScaleRootNote() == 5 && project.getPreferredScaleMode() == ScaleMode::Minor);
    history.redo();
    CHECK(project.getScaleRootNote() == 8 && project.getKeyChanges().size() == 1);

    // The user's choice, not the first candidate, is what is written; two
    // stretches left in one key are one stretch.
    model.choose(0, 1);
    model.choose(1, 1);
    const auto same = model.confirmed(project);
    CHECK(same.projectRoot == 1 && same.changes.empty());
    model.choose(1, 3);
    CHECK(model.confirmed(project).changes.size() == 1 && model.confirmed(project).changes[0].root == 3);

    // A stretched timeline: the change is kept where it was recorded. The
    // second half of the recording plays 10 s late: the stretch that starts
    // at 90 s on the timeline starts at 80 s of the recording.
    Project stretched;
    fill(stretched, 12100);
    auto& map = stretched.getAudioData().warpMap;
    const double from = 80.0 * SAMPLE_RATE / HOP_SIZE, to = 90.0 * SAMPLE_RATE / HOP_SIZE;
    const int anchor = map.addAnchorAtDestination(from);
    CHECK(anchor >= 0);
    map.moveAnchor(anchor, to);
    wizard::Model again;
    again.setResult(modulating());
    const auto moved = again.confirmed(stretched);
    CHECK(moved.changes.size() == 1);
    const double recorded = static_cast<double>(moved.changes[0].sourceFrame) * HOP_SIZE / SAMPLE_RATE;
    std::printf("  a change at %.2f s of the timeline is at %.2f s of the recording\n",
                again.getStretches()[1].startSeconds, recorded);
    CHECK(recorded < again.getStretches()[1].startSeconds - 1.0);
}
} // namespace

// A project confirmed before (decision 乙): its own stretches and keys are
// what the wizard shows chosen, with this analysis's candidates.
void aConfirmedProjectIsAdopted()
{
    wizard::Model model;
    keyfinder::Result found;
    found.stretches.push_back({0.0, 170.0, 8, 1, 3.0});
    found.stretches.push_back({170.0, 230.0, 9, 2, 3.0});
    model.setResult(found);
    // The user had moved the change to 175 s and called the first part C#.
    model.adopt({{0.0, 1, ScaleMode::Major}, {175.0, 9, ScaleMode::Major}});
    const auto& stretches = model.getStretches();
    CHECK(stretches.size() == 2);
    CHECK(stretches[0].startSeconds == 0.0 && stretches[0].endSeconds == 175.0);
    CHECK(stretches[1].startSeconds == 175.0 && stretches[1].endSeconds == 230.0);
    CHECK(stretches[0].chosen == 1 && stretches[1].chosen == 9);
    CHECK(stretches[0].first == 8 && stretches[0].second == 1); // the candidates are the analysis's
    // One key throughout, where the analysis found two.
    model.setResult(found);
    model.adopt({{0.0, 4, ScaleMode::Major}});
    CHECK(model.getStretches().size() == 1 && model.getStretches()[0].chosen == 4);
    CHECK(model.getStretches()[0].endSeconds == 230.0);
    // A change too near the end is left out; nothing given changes nothing.
    model.setResult(found);
    model.adopt({{0.0, 8, ScaleMode::Major}, {229.5, 3, ScaleMode::Major}});
    CHECK(model.getStretches().size() == 1 && model.getStretches()[0].endSeconds == 230.0);
    model.setResult(found);
    model.adopt({});
    CHECK(model.getStretches().size() == 2 && model.getStretches()[0].chosen == 8);
}

// The mode (2026-11-26): the analysis says major or minor, for the whole
// song; what is written to the project is each stretch's own tonic and mode.
void theModeNamesTheTonic()
{
    wizard::Model model;
    keyfinder::Result found;
    found.minor = true;
    found.stretches.push_back({0.0, 100.0, 0, 5, 3.0});   // C major's notes
    found.stretches.push_back({100.0, 200.0, 2, 7, 3.0}); // D major's
    model.setResult(found);
    CHECK(model.getStretches()[0].mode == ScaleMode::Minor && model.getStretches()[1].mode == ScaleMode::Minor);
    CHECK(wizard::Model::tonicOf(0, ScaleMode::Minor) == 9 && wizard::Model::majorRootOf(9, ScaleMode::Minor) == 0);
    Project project;
    auto state = model.confirmed(project);
    CHECK(state.projectRoot == 9 && state.projectMode == ScaleMode::Minor); // A minor
    CHECK(state.changes.size() == 1 && state.changes[0].root == 11);        // then B minor
    CHECK(state.changes[0].mode == ScaleMode::Minor);
    // Another mode is one stretch's, on the tonic it has (the user,
    // 2026-12-01): A minor made dorian is A dorian; the second still B minor.
    model.setMode(0, ScaleMode::Dorian);
    state = model.confirmed(project);
    CHECK(state.projectRoot == 9 && state.projectMode == ScaleMode::Dorian);
    CHECK(state.changes.size() == 1 && state.changes[0].root == 11 && state.changes[0].mode == ScaleMode::Minor);
    CHECK(model.getStretches()[0].chosen == 7 && model.getStretches()[1].chosen == 2); // A dorian is G major's notes
    model.setMode(1, ScaleMode::None); // no scale is no mode: nothing happens
    model.setMode(7, ScaleMode::Lydian);
    CHECK(model.getStretches()[1].mode == ScaleMode::Minor);
    // A project confirmed in A minor then B dorian comes back as it was.
    found.minor = false;
    model.setResult(found);
    model.adopt({{0.0, 9, ScaleMode::Minor}, {100.0, 11, ScaleMode::Dorian}});
    CHECK(model.getStretches()[0].mode == ScaleMode::Minor && model.getStretches()[1].mode == ScaleMode::Dorian);
    CHECK(model.getStretches()[0].chosen == 0 && model.getStretches()[1].chosen == 9); // B dorian is A major's notes
    for (const auto mode : {ScaleMode::Major, ScaleMode::MajorPentatonic, ScaleMode::WholeTone})
        CHECK(wizard::tonicOffset(mode) == 0);
}

// A song in C major that passes through C mixolydian and comes back
// ("Always Remember Us This Way": the analysis finds C major's notes, F
// major's from 1:49 to 2:19, C major's again). The middle stretch read in
// mixolydian is C mixolydian - and the two around it stay C major.
void oneStretchInAnotherMode()
{
    wizard::Model model;
    keyfinder::Result found;
    found.stretches.push_back({0.0, 109.8, 0, 5, 3.0});
    found.stretches.push_back({109.8, 139.8, 5, 10, 3.0});
    found.stretches.push_back({139.8, 229.6, 0, 5, 3.0});
    model.setResult(found);
    const auto names = [&]
    {
        juce::String all;
        for (const auto& stretch : model.getStretches())
            all << wizard::Model::tonicOf(stretch) << ":" << static_cast<int>(stretch.mode) << " ";
        return all.trim();
    };
    const juce::String major(static_cast<int>(ScaleMode::Major)), mixolydian(static_cast<int>(ScaleMode::Mixolydian));
    CHECK(names() == "0:" + major + " 5:" + major + " 0:" + major); // C major, F major, C major
    model.setMode(1, ScaleMode::Mixolydian);
    CHECK(names() == "0:" + major + " 5:" + mixolydian + " 0:" + major); // F mixolydian: the tonic stays
    CHECK(model.getStretches()[1].chosen == 10 && model.getStretches()[1].first == 5);
    model.chooseTonic(1, 0);
    CHECK(names() == "0:" + major + " 0:" + mixolydian + " 0:" + major); // C major, C mixolydian, C major
    CHECK(model.getStretches()[1].chosen == 5);

    // Confirmed: the project in C major, a change to C mixolydian, a change back to C major -
    // though the tonic is C throughout, each is a change of key.
    Project project;
    fill(project, 19800); // 229.6 s and a little
    const auto state = model.confirmed(project);
    CHECK(state.projectRoot == 0 && state.projectMode == ScaleMode::Major);
    CHECK(state.changes.size() == 2);
    CHECK(state.changes[0].root == 0 && state.changes[0].mode == ScaleMode::Mixolydian);
    CHECK(state.changes[1].root == 0 && state.changes[1].mode == ScaleMode::Major);
    state.applyTo(project);
    const int inTheMiddle = (state.changes[0].sourceFrame + state.changes[1].sourceFrame) / 2;
    CHECK(project.keyRootAt(100) == 0 && project.keyModeAt(100) == ScaleMode::Major);
    CHECK(project.keyRootAt(inTheMiddle) == 0 && project.keyModeAt(inTheMiddle) == ScaleMode::Mixolydian);
    CHECK(project.keyModeAt(state.changes[1].sourceFrame + 10) == ScaleMode::Major);
    // A# is in the middle stretch's scale and B is not; around it, the other way.
    CHECK(ScaleUtils::isPitchClassInScale(project.keyModeAt(inTheMiddle), 10, project.keyRootAt(inTheMiddle)));
    CHECK(!ScaleUtils::isPitchClassInScale(project.keyModeAt(inTheMiddle), 11, project.keyRootAt(inTheMiddle)));
    CHECK(ScaleUtils::isPitchClassInScale(project.keyModeAt(100), 11, project.keyRootAt(100)));
    CHECK(!ScaleUtils::isPitchClassInScale(project.keyModeAt(100), 10, project.keyRootAt(100)));

    // The wizard run again on that project shows it as it was left.
    wizard::Model again;
    again.setResult(found);
    std::vector<wizard::Model::Span> spans;
    for (const auto& stretch : keyflags::stretches(project))
        spans.push_back({stretch.startSeconds, stretch.root, stretch.mode});
    again.adopt(spans);
    CHECK(again.getStretches().size() == 3);
    CHECK(again.getStretches()[1].mode == ScaleMode::Mixolydian && again.getStretches()[1].chosen == 5);
    CHECK(again.getStretches()[0].mode == ScaleMode::Major && again.getStretches()[2].mode == ScaleMode::Major);
    // ...and confirmed again with nothing touched, it is the same key: no change of key moves.
    CHECK(again.confirmed(project) == state);

    // A change added inside a stretch starts in that stretch's mode; taken away, the one before stays.
    CHECK(model.addChangeAt(125.0));
    CHECK(model.getStretches().size() == 4 && model.getStretches()[2].mode == ScaleMode::Mixolydian);
    CHECK(model.removeChange(2));
    CHECK(model.getStretches().size() == 3 && model.getStretches()[1].mode == ScaleMode::Mixolydian);
    // The same notes under another name are still a change of key: A minor after C major.
    model.setMode(1, ScaleMode::Major);
    model.choose(1, 0);
    model.setMode(1, ScaleMode::Minor);
    CHECK(wizard::Model::tonicOf(model.getStretches()[1]) == 0); // C minor: the tonic stays
    model.chooseTonic(1, 9);
    const auto relative = model.confirmed(project);
    CHECK(relative.changes.size() == 2 && relative.changes[0].root == 9 && relative.changes[0].mode == ScaleMode::Minor);
    // ...and the same key twice running is none.
    model.setMode(1, ScaleMode::Major);
    model.chooseTonic(1, 0);
    CHECK(model.confirmed(project).changes.empty());
}

// Where a stretch's scale is heard from on the key check page (2026-12-02,
// the user's L7: the first key pressed after the analysis started in the
// intro, the playhead standing at 0:00).
void whereTheScaleIsHeardFrom()
{
    wizard::Stretch g;
    g.startSeconds = 0.0;
    g.endSeconds = 169.0;
    auto near = [](double a, double b) { return std::abs(a - b) < 1.0e-9; };
    // Stopped at 0:00, the first sung note at 12 s: from 11 s.
    auto from = wizard::auditionStart(false, 0.0, g, 12.0);
    CHECK(!from.carryOn && near(from.seconds, 11.0));
    // Stopped anywhere else in it: the same.
    from = wizard::auditionStart(false, 80.0, g, 12.0);
    CHECK(!from.carryOn && near(from.seconds, 11.0));
    // Playing inside it with room for the scale: it carries on from there.
    from = wizard::auditionStart(true, 80.0, g, 12.0);
    CHECK(from.carryOn && near(from.seconds, 80.0));
    // Playing too near its end: from the first sung note.
    from = wizard::auditionStart(true, 168.0, g, 12.0);
    CHECK(!from.carryOn && near(from.seconds, 11.0));
    // Playing in another stretch: this one's first sung note, kept inside it.
    wizard::Stretch a;
    a.startSeconds = 169.0;
    a.endSeconds = 240.0;
    from = wizard::auditionStart(true, 100.0, a, 169.5);
    CHECK(!from.carryOn && near(from.seconds, 169.0));
    // No sung note: the stretch's start; one near its end: early enough for the scale.
    from = wizard::auditionStart(false, 0.0, a, std::nullopt);
    CHECK(near(from.seconds, 169.0));
    from = wizard::auditionStart(false, 0.0, a, 239.0);
    CHECK(near(from.seconds, 240.0 - wizard::kAuditionSeconds));
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    whereTheScaleIsHeardFrom();
    aConfirmedProjectIsAdopted();
    theModeNamesTheTonic();
    oneStretchInAnotherMode();
    aNewProjectNeedsBothFilesAndTheTick();
    severalLeads();
    anOpenProjectIsAskedOnce();
    anotherAccompanimentIsAskedAgain();
    theReferenceTracksToChooseFrom();
    theStretchesOfTheKeyCheck();
    whatIsWrittenWhenTheKeyIsConfirmed();
    std::printf("WizardModelTests: all passed\n");
    return 0;
}
