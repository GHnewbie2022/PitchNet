// The track list's data (spec section 15): the tracks of a session and the
// file that strings them together - the list's own rules, what is heard
// under mute and solo, the file there and back, links found by the relative
// path and by the absolute one, a track file opened by itself, and what is
// refused. With the calls the App makes.
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/Models/SessionSerializer.h"
#include "../Source/Utils/Constants.h"
#include "../Source/Utils/PitchCurveProcessor.h"
#include "TestAssert.h"

#include <cstdio>
#include <set>

namespace
{
using Kind = SessionTrack::Kind;

juce::File scratch()
{
  return juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("PitchNetSessionTests");
}

juce::File touch(const juce::File &file, const juce::String &content = "x")
{
  file.getParentDirectory().createDirectory();
  file.replaceWithText(content);
  return file;
}

// A voice with two references, each field its own value.
Session someSession(const juce::File &voice, const juce::File &band, const juce::File &guide)
{
  Session session;
  const auto voiceId = session.addTrack(Kind::editable, voice, juce::String::fromUTF8("主唱"));
  session.find(voiceId)->gainDb = -1.5f;
  const auto bandId = session.addTrack(Kind::reference, band);
  auto *bandTrack = session.find(bandId);
  bandTrack->sampleRate = 48000;
  bandTrack->channels = 2;
  bandTrack->samples = 10732800;
  bandTrack->aligned = true;
  bandTrack->gainDb = -9.5f;
  const auto guideId = session.addTrack(Kind::reference, guide, juce::String::fromUTF8("原唱 參考"));
  auto *guideTrack = session.find(guideId);
  guideTrack->sampleRate = 44100;
  guideTrack->channels = 1;
  guideTrack->samples = 9878400;
  guideTrack->muted = true;
  guideTrack->solo = true;
  session.setInstrumental(bandId);
  return session;
}

// 1. The list's own rules.
void theList()
{
  Session session;
  CHECK(session.isEmpty() && session.firstEditable() == nullptr && session.instrumental() == nullptr);

  const auto band = session.addTrack(Kind::reference, juce::File(juce::String::fromUTF8("/a/晚餐歌_伴奏.wav")));
  const auto voice = session.addTrack(Kind::editable, juce::File("/a/v18.pitchnet"), "Lead");
  const auto empty = session.addTrack(Kind::reference, {}, juce::String::fromUTF8("軌道 3"));

  // Editable tracks first; references in the order they were added.
  CHECK(session.getTracks().size() == 3);
  CHECK(session.getTracks()[0].id == voice && session.getTracks()[1].id == band &&
        session.getTracks()[2].id == empty);
  CHECK(session.firstEditable()->id == voice && session.referenceCount() == 2);

  // Named after its file unless a name is given; a level by its kind.
  CHECK(session.find(band)->name == juce::String::fromUTF8("晚餐歌_伴奏"));
  CHECK(session.find(voice)->name == "Lead");
  CHECK(session.find(voice)->gainDb == Session::kEditableDefaultDb);
  CHECK(session.find(band)->gainDb == Session::kReferenceDefaultDb);
  CHECK(session.find(band)->hasFile() && !session.find(empty)->hasFile());
  CHECK(!session.find(band)->muted && !session.find(band)->solo && !session.find(band)->aligned);

  // The wizard's accompaniment is a reference track of this session.
  CHECK(!session.setInstrumental(voice));
  CHECK(!session.setInstrumental("nobody"));
  CHECK(session.getInstrumentalId().isEmpty());
  CHECK(session.setInstrumental(band) && session.instrumental()->id == band);
  CHECK(session.setInstrumental({}) && session.instrumental() == nullptr);
  CHECK(session.setInstrumental(band));

  // Removed, it is the accompaniment no more.
  CHECK(!session.removeTrack("nobody"));
  CHECK(session.removeTrack(band));
  CHECK(session.getTracks().size() == 2 && session.find(band) == nullptr);
  CHECK(session.instrumental() == nullptr);

  // Ids do not repeat.
  Session many;
  std::set<juce::String> ids;
  for (int i = 0; i < 200; ++i)
    ids.insert(many.addTrack(Kind::reference));
  CHECK(ids.size() == 200);
  for (const auto &id : ids)
    CHECK(id.isNotEmpty());
}

// 2. Colours: each of the fifteen past white once, then round again; one
// given back is taken next. White is the accompaniment's: it takes it when
// chosen, and the user can give any track any of the sixteen.
void theColours()
{
  Session session;
  std::vector<juce::String> ids;
  for (int i = 0; i < Session::kColourCount - 1; ++i)
  {
    ids.push_back(session.addTrack(Kind::reference));
    CHECK(session.find(ids.back())->colour == i + 2);
  }
  CHECK(session.find(session.addTrack(Kind::reference))->colour == 2);
  Session fresh;
  for (int i = 0; i < 5; ++i)
    ids[static_cast<size_t>(i)] = fresh.addTrack(Kind::reference);
  fresh.removeTrack(ids[2]); // colour 4
  CHECK(fresh.find(fresh.addTrack(Kind::reference))->colour == 4);
  CHECK(fresh.find(fresh.addTrack(Kind::reference))->colour == 7);

  // The accompaniment: white once chosen; a lead cannot be it.
  const auto band = fresh.addTrack(Kind::reference);
  CHECK(fresh.find(band)->colour != Session::kAccompanimentColour);
  CHECK(fresh.setAccompaniment(band) && fresh.find(band)->colour == Session::kAccompanimentColour);
  const auto lead = fresh.addTrack(Kind::editable);
  CHECK(!fresh.setAccompaniment(lead) && fresh.find(lead)->colour != Session::kAccompanimentColour);
  // Chosen by the user: any of the sixteen, nothing else.
  CHECK(fresh.setColour(band, 9) && fresh.find(band)->colour == 9);
  CHECK(fresh.setColour(lead, Session::kAccompanimentColour) && fresh.find(lead)->colour == 1);
  CHECK(!fresh.setColour(band, 0) && !fresh.setColour(band, Session::kColourCount + 1) &&
        fresh.find(band)->colour == 9);
  CHECK(!fresh.setColour("nobody", 3));
  // setInstrumental alone (a project read back) leaves the colour as saved.
  CHECK(fresh.setInstrumental(band) && fresh.find(band)->colour == 9);
}

// 3. What is heard under mute and solo.
void muteAndSolo()
{
  Session session;
  const auto voice = session.addTrack(Kind::editable);
  const auto band = session.addTrack(Kind::reference);
  const auto guide = session.addTrack(Kind::reference);
  const auto heard = [&](const juce::String &id) { return session.isAudible(*session.find(id)); };

  CHECK(heard(voice) && heard(band) && heard(guide)); // nothing set

  session.find(guide)->muted = true;
  CHECK(heard(voice) && heard(band) && !heard(guide));

  session.find(band)->solo = true; // one solo: it alone, the voice too goes
  CHECK(!heard(voice) && heard(band) && !heard(guide));

  session.find(voice)->solo = true; // two solos
  CHECK(heard(voice) && heard(band) && !heard(guide));

  session.find(guide)->solo = true; // soloed and muted: not heard
  CHECK(!heard(guide));
  session.find(guide)->muted = false;
  CHECK(heard(guide));
}

// 4. The file, there and back.
void theFileThereAndBack()
{
  const auto folder = scratch().getChildFile("roundtrip");
  const auto voice = touch(folder.getChildFile("song.pitchnet"));
  const auto band = touch(folder.getChildFile(juce::String::fromUTF8("audio/伴奏 檔.wav")));
  const auto guide = touch(folder.getChildFile("audio/guide.wav"));
  const auto session = someSession(voice, band, guide);
  const auto file = folder.getChildFile("song." + SessionSerializer::extension());

  CHECK(SessionSerializer::isSessionFile(file) && !SessionSerializer::isSessionFile(voice));
  CHECK(SessionSerializer::saveToFile(session, file));

  Session read;
  CHECK(SessionSerializer::loadFromFile(read, file));
  CHECK(read.getFile() == file);
  CHECK(read.sameContentAs(session)); // every field of every track, their order, the accompaniment
  CHECK(read.getTracks().size() == 3);
  CHECK(read.getTracks()[0].isEditable() && read.getTracks()[0].gainDb == -1.5f);
  CHECK(read.getTracks()[1].aligned && read.getTracks()[1].samples == 10732800 &&
        read.getTracks()[1].gainDb == -9.5f);
  CHECK(read.getTracks()[2].muted && read.getTracks()[2].solo &&
        read.getTracks()[2].name == juce::String::fromUTF8("原唱 參考"));
  CHECK(read.instrumental() != nullptr && read.instrumental()->file == band);

  // What is in the file: each link twice, the relative one from the file's folder.
  const auto json = juce::JSON::parse(file.loadFileAsString());
  CHECK(json.getProperty("type", "").toString() == "pitchnet-session");
  CHECK(static_cast<int>(json.getProperty("formatVersion", 0)) == SessionSerializer::FORMAT_VERSION);
  const auto &tracks = *json.getProperty("tracks", juce::var()).getArray();
  CHECK(tracks[0].getProperty("path", "").toString() == "song.pitchnet");
  CHECK(tracks[0].getProperty("absolutePath", "").toString() == voice.getFullPathName());
  CHECK(tracks[1].getProperty("path", "").toString() == juce::String::fromUTF8("audio/伴奏 檔.wav"));
  // A reference's own fields are a reference's alone.
  CHECK(tracks[1].hasProperty("aligned") && tracks[1].hasProperty("samples"));
  CHECK(!tracks[0].hasProperty("aligned") && !tracks[0].hasProperty("samples"));

  // Not saved yet: no folder to be relative to, the absolute paths alone;
  // a track with no file has none of either, and reads back with none.
  Session unsaved;
  unsaved.addTrack(Kind::editable);
  unsaved.addTrack(Kind::reference, band);
  const auto loose = SessionSerializer::toJson(unsaved, {});
  const auto &looseTracks = *loose.getProperty("tracks", juce::var()).getArray();
  CHECK(looseTracks[0].getProperty("path", "x").toString().isEmpty());
  CHECK(looseTracks[0].getProperty("absolutePath", "x").toString().isEmpty());
  CHECK(looseTracks[1].getProperty("path", "x").toString().isEmpty());
  CHECK(looseTracks[1].getProperty("absolutePath", "").toString() == band.getFullPathName());
  Session back;
  CHECK(SessionSerializer::fromJson(back, loose, {}));
  CHECK(back.sameContentAs(unsaved) && !back.getTracks()[0].hasFile());
}

// 5. Links: the relative path first, the absolute one after, and neither.
void theLinks()
{
  const auto root = scratch().getChildFile("links");
  const auto voice = touch(root.getChildFile("proj/song.pitchnet"), "voice");
  const auto band = touch(root.getChildFile("audio/band.wav"), "band");
  const auto file = root.getChildFile("proj/song." + SessionSerializer::extension());
  Session session;
  session.addTrack(Kind::editable, voice);
  session.setInstrumental(session.addTrack(Kind::reference, band));
  CHECK(SessionSerializer::saveToFile(session, file));
  CHECK(juce::JSON::parse(file.loadFileAsString())
            .getProperty("tracks", juce::var())[1]
            .getProperty("path", "")
            .toString() == "../audio/band.wav");

  // The whole folder copied elsewhere: everything is found in the copy,
  // though the originals are still where the absolute paths say.
  const auto copy = scratch().getChildFile("links copy");
  CHECK(root.copyDirectoryTo(copy));
  Session moved;
  CHECK(SessionSerializer::loadFromFile(moved, copy.getChildFile("proj/song." + SessionSerializer::extension())));
  CHECK(moved.getTracks()[0].file == copy.getChildFile("proj/song.pitchnet"));
  CHECK(moved.getTracks()[1].file == copy.getChildFile("audio/band.wav"));
  CHECK(moved.getTracks()[1].file.existsAsFile());
  CHECK(moved.instrumental() != nullptr);

  // The session file alone moved: nothing beside it, the absolute paths find the tracks.
  const auto alone = scratch().getChildFile("elsewhere/deep/song." + SessionSerializer::extension());
  alone.getParentDirectory().createDirectory();
  CHECK(file.copyFileTo(alone));
  Session lone;
  CHECK(SessionSerializer::loadFromFile(lone, alone));
  CHECK(lone.getTracks()[0].file == voice && lone.getTracks()[1].file == band);

  // Saved from there, the relative links are from there.
  CHECK(SessionSerializer::saveToFile(lone, alone));
  Session again;
  CHECK(SessionSerializer::loadFromFile(again, alone));
  CHECK(again.sameContentAs(lone));

  // The audio gone from both places: the track stays, pointing at where
  // it was last known to be, and that is no file.
  CHECK(band.deleteFile());
  Session missing;
  CHECK(SessionSerializer::loadFromFile(missing, alone));
  CHECK(missing.getTracks().size() == 2);
  CHECK(missing.getTracks()[1].file == band && !missing.getTracks()[1].file.existsAsFile());
  CHECK(missing.getTracks()[0].file.existsAsFile());

  // resolve() by itself.
  const auto folder = root.getChildFile("proj");
  CHECK(SessionSerializer::resolve("song.pitchnet", "/nowhere/song.pitchnet", folder) == voice);
  CHECK(SessionSerializer::resolve("gone.wav", voice.getFullPathName(), folder) == voice);
  CHECK(SessionSerializer::resolve("gone.wav", "/nowhere/gone.wav", folder) == juce::File("/nowhere/gone.wav"));
  CHECK(SessionSerializer::resolve("gone.wav", {}, folder) == folder.getChildFile("gone.wav"));
  CHECK(SessionSerializer::resolve({}, {}, folder) == juce::File{});
  CHECK(SessionSerializer::relativeLink({}, folder).isEmpty());
  CHECK(SessionSerializer::relativeLink(voice, {}).isEmpty());
}

// 120 frames of one steady voice and two notes on it (as KeyChangeTests).
void fill(Project &project)
{
  auto &audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.melSpectrogram.resize(120);
  audio.denseF0.assign(120, midiToFreq(65.0f));
  audio.f0 = audio.denseF0;
  audio.rawF0 = audio.denseF0;
  audio.voicedMask.assign(120, true);
  audio.warpMap.setLength(120.0);
  project.addNote(Note(20, 50, 65.0f));
  project.addNote(Note(70, 100, 65.0f));
  PitchCurveProcessor::rebuildBaseFromNotes(project);
  PitchCurveProcessor::refitUntouchedCurves(project, 0, 120);
}

// 6. A track file opened by itself; one from before the track list brings its accompaniment.
void aTrackFileByItself()
{
  const auto folder = scratch().getChildFile("legacy");
  const auto recording = folder.getChildFile(juce::String::fromUTF8("晚餐歌_LeadVocal 1.wav"));
  const auto bandFile = folder.getChildFile(juce::String::fromUTF8("晚餐歌_伴奏.wav"));
  const auto trackFile = folder.getChildFile("dinner.pitchnet");
  folder.createDirectory();

  Project project;
  fill(project);
  project.setFilePath(recording);

  // As a build before the track list saved it (format 11): the notes, and
  // beside them the accompaniment and the voice's level.
  const auto withTheMix = [&](bool playsAlong)
  {
    auto json = ProjectSerializer::toSavedJson(project);
    auto *backing = new juce::DynamicObject();
    backing->setProperty("path", bandFile.getFullPathName());
    backing->setProperty("sampleRate", 48000);
    backing->setProperty("channels", 2);
    backing->setProperty("samples", static_cast<juce::int64>(10732800));
    backing->setProperty("aligned", true);
    backing->setProperty("audible", playsAlong);
    backing->setProperty("gainDb", -9.5);
    json.getDynamicObject()->setProperty("backing", juce::var(backing));
    json.getDynamicObject()->setProperty("vocalGainDb", -2.0);
    CHECK(static_cast<int>(json.getProperty("formatVersion", 0)) == 11);
    CHECK(trackFile.replaceWithText(juce::JSON::toString(json, true)));
  };
  const auto openIt = [&](Project &into)
  {
    CHECK(ProjectSerializer::loadFromFile(into, trackFile)); // as the App reads it
    into.setProjectFilePath(trackFile);                       // as the App does on opening
    into.setFilePath(recording);
  };

  withTheMix(false); // did not play along: muted
  Project read;
  openIt(read);

  const auto session = SessionSerializer::fromProject(read);
  CHECK(session.getFile() == juce::File{}); // not saved as a session yet
  CHECK(session.getTracks().size() == 2);
  const auto &voice = session.getTracks()[0];
  CHECK(voice.isEditable() && voice.file == trackFile);
  CHECK(voice.name == juce::String::fromUTF8("晚餐歌_LeadVocal 1"));
  CHECK(voice.gainDb == -2.0f && !voice.muted);
  const auto &band = session.getTracks()[1];
  CHECK(band.isReference() && band.file == bandFile);
  CHECK(band.name == juce::String::fromUTF8("晚餐歌_伴奏"));
  CHECK(band.sampleRate == 48000 && band.channels == 2 && band.samples == 10732800);
  CHECK(band.aligned && band.gainDb == -9.5f && band.muted);
  CHECK(session.instrumental() != nullptr && session.instrumental()->id == band.id);

  // Playing along: not muted.
  withTheMix(true);
  Project along;
  openIt(along);
  CHECK(!SessionSerializer::fromProject(along).getTracks()[1].muted);

  // Saved again by this build, the track file no longer keeps the mix: it
  // is the session's.
  CHECK(ProjectSerializer::saveToFile(along, trackFile));
  const auto rewritten = juce::JSON::parse(trackFile.loadFileAsString());
  CHECK(!rewritten.hasProperty("backing") && !rewritten.hasProperty("vocalGainDb"));
  CHECK(static_cast<int>(rewritten.getProperty("formatVersion", 0)) == 11);
  Project bare;
  openIt(bare);

  // No accompaniment: the one track; with no recording known, named after its file.
  bare.setFilePath({});
  const auto alone = SessionSerializer::fromProject(bare);
  CHECK(alone.getTracks().size() == 1 && alone.instrumental() == nullptr);
  CHECK(alone.getTracks()[0].name == "dinner");

  // Never saved: an editable track with no file.
  Project fresh;
  fresh.setFilePath(recording);
  const auto unsaved = SessionSerializer::fromProject(fresh);
  CHECK(unsaved.getTracks().size() == 1 && !unsaved.getTracks()[0].hasFile());
  CHECK(unsaved.getTracks()[0].gainDb == 0.0f);
}

// 7. What is refused, and what is mended.
void whatIsRefused()
{
  const auto folder = scratch().getChildFile("refused");
  const auto band = touch(folder.getChildFile("band.wav"));
  Session session;
  session.addTrack(Kind::editable);
  session.setInstrumental(session.addTrack(Kind::reference, band));
  const auto good = juce::JSON::toString(SessionSerializer::toJson(session, folder));

  const auto reads = [&](const juce::String &text, Session &into)
  { return SessionSerializer::fromJson(into, juce::JSON::parse(text), folder); };
  Session kept = session;

  CHECK(reads(good, kept) && kept.sameContentAs(session));
  // A later build's file.
  CHECK(!reads(good.replace("\"formatVersion\": 2", "\"formatVersion\": 3"), kept));
  CHECK(!reads(good.replace("\"formatVersion\": 2", "\"formatVersion\": 0"), kept));
  // Not a session: a track file, something else, nothing.
  CHECK(!reads("{\"formatVersion\": 11, \"name\": \"Untitled\", \"notes\": []}", kept));
  CHECK(!reads(good.replace("pitchnet-session", "something-else"), kept));
  CHECK(!reads("[1, 2, 3]", kept));
  CHECK(!reads("", kept));
  // A kind this build does not know; no tracks at all.
  CHECK(!reads(good.replace("\"reference\"", "\"aux\""), kept));
  CHECK(!reads("{\"type\": \"pitchnet-session\", \"formatVersion\": 1}", kept));
  // Refused, what was there stays.
  CHECK(kept.sameContentAs(session));

  const auto notThere = folder.getChildFile("none." + SessionSerializer::extension());
  CHECK(!SessionSerializer::loadFromFile(kept, notThere));
  CHECK(kept.sameContentAs(session));

  // Mended: an id missing or met twice is given anew; an accompaniment
  // that is no reference track of the file is none; editable tracks first.
  const juce::String odd =
      "{\"type\": \"pitchnet-session\", \"formatVersion\": 1, \"instrumental\": \"v\", \"tracks\": ["
      "{\"id\": \"r\", \"kind\": \"reference\", \"name\": \"a\", \"colour\": 99},"
      "{\"id\": \"r\", \"kind\": \"reference\", \"name\": \"b\"},"
      "{\"kind\": \"reference\", \"name\": \"c\"},"
      "{\"id\": \"v\", \"kind\": \"editable\", \"name\": \"voice\"}]}";
  Session mended;
  CHECK(reads(odd, mended));
  CHECK(mended.getTracks().size() == 4);
  CHECK(mended.getTracks()[0].name == "voice" && mended.getTracks()[1].name == "a" &&
        mended.getTracks()[2].name == "b" && mended.getTracks()[3].name == "c");
  std::set<juce::String> ids;
  for (const auto &track : mended.getTracks())
  {
    CHECK(track.id.isNotEmpty());
    ids.insert(track.id);
    CHECK(track.colour >= 1 && track.colour <= Session::kColourCount);
  }
  CHECK(ids.size() == 4);
  CHECK(mended.getTracks()[1].id == "r");
  CHECK(mended.instrumental() == nullptr);
  // Levels not written: each kind's own.
  CHECK(mended.getTracks()[0].gainDb == Session::kEditableDefaultDb);
  CHECK(mended.getTracks()[1].gainDb == Session::kReferenceDefaultDb);
}

// --- Several leads and the song's key (multi-lead plan, stage 1) ------------

SongKey aKey()
{
  SongKey key;
  key.set = true;
  key.confirmed = true;
  key.root = 8;
  key.mode = ScaleMode::Minor;
  key.changes = {{169.3, 9, ScaleMode::Major}, {201.25, 2, ScaleMode::Dorian}};
  return key;
}

// 8. Format 2 there and back: the key, every field; the lead edited last.
void theKeyThereAndBack()
{
  const auto folder = scratch().getChildFile("key");
  Session session;
  const auto a = session.addTrack(Kind::editable, touch(folder.getChildFile("a.pitchnet")), "A");
  const auto b = session.addTrack(Kind::editable, touch(folder.getChildFile("b.pitchnet")), "B");
  session.setKey(aKey());
  CHECK(session.setActiveTrack(b) && session.getActiveTrackId() == b);
  const auto file = folder.getChildFile("song." + SessionSerializer::extension());
  CHECK(SessionSerializer::saveToFile(session, file));

  const auto json = juce::JSON::parse(file.loadFileAsString());
  CHECK(static_cast<int>(json.getProperty("formatVersion", 0)) == 2);
  const auto key = json.getProperty("key", juce::var());
  CHECK(static_cast<int>(key.getProperty("root", -1)) == 8);
  CHECK(static_cast<int>(key.getProperty("mode", -1)) == static_cast<int>(ScaleMode::Minor));
  CHECK(static_cast<bool>(key.getProperty("confirmed", false)));
  CHECK(key.getProperty("changes", juce::var()).size() == 2);
  CHECK(json.getProperty("activeTrack", "").toString() == b);

  Session read;
  CHECK(SessionSerializer::loadFromFile(read, file));
  CHECK(read.getKey() == aKey());
  CHECK(read.getActiveTrackId() == b && read.sameContentAs(session));
  CHECK(read.editableCount() == 2 && read.editableIds() == (std::vector<juce::String>{a, b}));

  // No key given yet: none written, none read.
  Session none;
  none.addTrack(Kind::editable);
  CHECK(!SessionSerializer::toJson(none, folder).hasProperty("key"));
  // An active track that is no lead of the file: none.
  const auto text = juce::JSON::toString(SessionSerializer::toJson(session, folder))
                        .replace("\"activeTrack\": \"" + b + "\"", "\"activeTrack\": \"zzz\"");
  Session odd;
  CHECK(SessionSerializer::fromJson(odd, juce::JSON::parse(text), folder));
  CHECK(odd.getActiveTrackId().isEmpty());
  // Only a lead can be the active one.
  const auto ref = session.addTrack(Kind::reference);
  CHECK(!session.setActiveTrack(ref) && session.getActiveTrackId() == b);
  // The active lead taken away: none.
  session.removeTrack(b);
  CHECK(session.getActiveTrackId().isEmpty());
}

// 9. A format 1 file reads with no key, the rest as before.
void formatOne()
{
  const auto folder = scratch().getChildFile("format one");
  const juce::String old =
      "{\"type\": \"pitchnet-session\", \"formatVersion\": 1, \"instrumental\": \"r\", \"tracks\": ["
      "{\"id\": \"v\", \"kind\": \"editable\", \"name\": \"voice\"},"
      "{\"id\": \"r\", \"kind\": \"reference\", \"name\": \"band\", \"gainDb\": -9.5}]}";
  Session read;
  CHECK(SessionSerializer::fromJson(read, juce::JSON::parse(old), folder));
  CHECK(!read.getKey().set && read.getActiveTrackId().isEmpty());
  CHECK(read.getTracks().size() == 2 && read.instrumental()->gainDb == -9.5f);
}

// 10. Three leads and two references: leads first in order, counted.
void severalLeads()
{
  Session session;
  const auto r1 = session.addTrack(Kind::reference, {}, "band");
  const auto l1 = session.addTrack(Kind::editable, {}, "one");
  const auto r2 = session.addTrack(Kind::reference, {}, "guide");
  const auto l2 = session.addTrack(Kind::editable, {}, "two");
  const auto l3 = session.addTrack(Kind::editable, {}, "three");
  CHECK(session.editableCount() == 3 && session.referenceCount() == 2);
  CHECK(session.editableIds() == (std::vector<juce::String>{l1, l2, l3}));
  CHECK(session.getTracks()[3].id == r1 && session.getTracks()[4].id == r2);
  CHECK(session.firstEditable()->id == l1);
}

// 11. Only the key changed: the content differs.
void theKeyIsContent()
{
  Session a;
  a.addTrack(Kind::editable);
  Session b = a;
  CHECK(a.sameContentAs(b));
  b.setKey(aKey());
  CHECK(!a.sameContentAs(b));
  auto changed = aKey();
  changed.changes[0].seconds += 0.5;
  a.setKey(changed);
  CHECK(!a.sameContentAs(b));
  a.setKey(aKey());
  CHECK(a.sameContentAs(b));
  // Which lead is active is not content.
  a.setActiveTrack(a.firstEditable()->id);
  CHECK(a.sameContentAs(b));
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI juce;
  scratch().deleteRecursively();
  theList();
  theColours();
  muteAndSolo();
  theFileThereAndBack();
  theLinks();
  aTrackFileByItself();
  whatIsRefused();
  theKeyThereAndBack();
  formatOne();
  severalLeads();
  theKeyIsContent();
  scratch().deleteRecursively();
  std::printf("SessionTests: all passed\n");
  return 0;
}
