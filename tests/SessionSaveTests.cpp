// What saving writes and where (spec section 15, the track list;
// Models/SessionSave.h): the track file alone while there is one editable
// track and nothing else, the track file and the session file once there is
// a reference track, both anew when saved as another - and what counts as
// changed. With the calls the App's Save makes.
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/Models/SessionSave.h"
#include "../Source/Models/SessionSerializer.h"
#include "../Source/Utils/Constants.h"
#include "../Source/Utils/PitchCurveProcessor.h"
#include "TestAssert.h"

#include <cstdio>
#include <memory>
#include <vector>

namespace
{
using Kind = SessionTrack::Kind;

juce::File scratch()
{
  return juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("PitchNetSessionSaveTests");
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

// A session as the App has it for a project just analysed.
Session oneVoice()
{
  Session session;
  session.addTrack(Kind::editable);
  return session;
}

// The one lead a save is about, on the canvas, as the App gives it.
sessionsave::Tracks one(const Session &session, Project &project)
{
  const auto *voice = session.firstEditable();
  return {{voice != nullptr ? voice->id : juce::String(), &project, true, true}};
}

juce::File trackFileOf(const sessionsave::Target &target)
{
  return target.tracks.empty() ? juce::File{} : target.tracks.front().file;
}

bool writeOk(Session &session, Project &project, const sessionsave::Target &target)
{
  return sessionsave::write(session, one(session, project), target).ok;
}

// The App's Save, without its windows: name the file when one is needed.
bool save(Session &session, Project &project, bool saveAs, const juce::File &named)
{
  CHECK(sessionsave::needsName(session, one(session, project), saveAs) == (named != juce::File{}));
  return writeOk(session, project, sessionsave::target(session, one(session, project), saveAs, named));
}

int filesIn(const juce::File &folder, const juce::String &pattern)
{
  return folder.findChildFiles(juce::File::findFiles, false, pattern).size();
}

// 1. One editable track and nothing else: the track file alone, as before the track list.
void theTrackFileAlone()
{
  const auto folder = scratch().getChildFile("alone");
  folder.createDirectory();
  Project project;
  fill(project);
  auto session = oneVoice();

  CHECK(sessionsave::hasContent(project));
  CHECK(!sessionsave::needsSessionFile(session));
  CHECK(sessionsave::needsName(session, one(session, project), false));
  CHECK(sessionsave::nameExtension(session) == "pitchnet");

  // Named with or without the extension, it is a track file.
  auto where = sessionsave::target(session, one(session, project), false, folder.getChildFile("song"));
  CHECK(trackFileOf(where) == folder.getChildFile("song.pitchnet") && where.sessionFile == juce::File{});
  CHECK(save(session, project, false, folder.getChildFile("song.pitchnet")));
  CHECK(filesIn(folder, "*.pitchnet") == 1 && filesIn(folder, "*." + SessionSerializer::extension()) == 0);
  CHECK(project.getProjectFilePath() == folder.getChildFile("song.pitchnet"));
  CHECK(session.firstEditable()->file == project.getProjectFilePath());
  CHECK(session.getFile() == juce::File{});

  // Saved again: where it is, no name asked.
  CHECK(!sessionsave::needsName(session, one(session, project), false));
  CHECK(save(session, project, false, {}));
  CHECK(filesIn(folder, "*") == 1);

  // Saved as another: another track file; the first stays as it was.
  const auto before = folder.getChildFile("song.pitchnet").loadFileAsString();
  CHECK(save(session, project, true, folder.getChildFile("song v2.pitchnet")));
  CHECK(project.getProjectFilePath() == folder.getChildFile("song v2.pitchnet"));
  CHECK(folder.getChildFile("song.pitchnet").loadFileAsString() == before);
  CHECK(filesIn(folder, "*.pitchnet") == 2 && filesIn(folder, "*." + SessionSerializer::extension()) == 0);

  // The track file is one the track-file reader opens, without the mix.
  Project read;
  CHECK(ProjectSerializer::loadFromFile(read, folder.getChildFile("song v2.pitchnet")));
  CHECK(read.getNotes().size() == project.getNotes().size());
  const auto json = juce::JSON::parse(folder.getChildFile("song v2.pitchnet").loadFileAsString());
  CHECK(!json.hasProperty("backing") && !json.hasProperty("vocalGainDb"));
}

// 2. With a reference track: the track file and the session file, side by side.
void theTwoFiles()
{
  const auto folder = scratch().getChildFile("two");
  const auto band = folder.getChildFile("audio/band.wav");
  band.getParentDirectory().createDirectory();
  band.replaceWithText("x");
  Project project;
  fill(project);
  auto session = oneVoice();
  const auto bandId = session.addTrack(Kind::reference, band);
  session.setInstrumental(bandId);
  session.find(bandId)->gainDb = -9.5f;
  session.firstEditable()->gainDb = -2.0f;

  CHECK(sessionsave::needsSessionFile(session) && sessionsave::needsName(session, one(session, project), false));
  CHECK(sessionsave::nameExtension(session) == SessionSerializer::extension());
  const auto sessionFile = folder.getChildFile("My Song." + SessionSerializer::extension());
  // Named without the extension, or with the track file's: the session file all the same.
  CHECK(sessionsave::target(session, one(session, project), false, folder.getChildFile("My Song")).sessionFile == sessionFile);
  CHECK(sessionsave::target(session, one(session, project), false, folder.getChildFile("My Song.pitchnet")).sessionFile ==
        sessionFile);
  const auto where = sessionsave::target(session, one(session, project), false, sessionFile);
  // "<session> - <track>", with one lead too (the user, 2026-11-27 and
  // 2026-12-02); this lead has no name: "Track".
  CHECK(where.sessionFile == sessionFile && trackFileOf(where) == folder.getChildFile("My Song - Track.pitchnet"));
  CHECK(!sessionsave::wouldOverwriteAnotherTrackFile(where, one(session, project)));

  CHECK(save(session, project, false, sessionFile));
  CHECK(sessionFile.existsAsFile() && trackFileOf(where).existsAsFile());
  CHECK(session.getFile() == sessionFile && project.getProjectFilePath() == trackFileOf(where));
  CHECK(session.firstEditable()->file == trackFileOf(where));

  // The session file links the track file beside it; the track file keeps no mix.
  const auto saved = juce::JSON::parse(sessionFile.loadFileAsString());
  CHECK(saved.getProperty("tracks", juce::var())[0].getProperty("path", "").toString() == "My Song - Track.pitchnet");
  CHECK(saved.getProperty("tracks", juce::var())[1].getProperty("path", "").toString() == "audio/band.wav");
  const auto track = juce::JSON::parse(trackFileOf(where).loadFileAsString());
  CHECK(!track.hasProperty("backing") && !track.hasProperty("vocalGainDb"));

  // Opened again: the same tracks, and the notes.
  Session reopened;
  CHECK(SessionSerializer::loadFromFile(reopened, sessionFile));
  CHECK(reopened.sameContentAs(session));
  CHECK(reopened.firstEditable()->gainDb == -2.0f && reopened.instrumental()->gainDb == -9.5f);
  Project read;
  CHECK(ProjectSerializer::loadFromFile(read, reopened.firstEditable()->file));
  CHECK(read.getNotes().size() == project.getNotes().size());

  // Saved again: both where they are.
  CHECK(!sessionsave::needsName(session, one(session, project), false));
  const auto again = sessionsave::target(session, one(session, project), false, {});
  CHECK(again.sessionFile == sessionFile && trackFileOf(again) == trackFileOf(where));
  CHECK(save(session, project, false, {}));

  // The last reference track taken away: it has a session file, and keeps being saved to it.
  session.removeTrack(bandId);
  CHECK(sessionsave::needsSessionFile(session) && !sessionsave::needsName(session, one(session, project), false));
  CHECK(save(session, project, false, {}));
  CHECK(SessionSerializer::loadFromFile(reopened, sessionFile) && reopened.getTracks().size() == 1);

  // Saved as another: both anew under the new name; what was saved before stays as it was.
  session.setInstrumental(session.addTrack(Kind::reference, band));
  const auto oldSession = sessionFile.loadFileAsString();
  const auto oldTrack = trackFileOf(where).loadFileAsString();
  const auto other = folder.getChildFile("later/My Song v2." + SessionSerializer::extension());
  other.getParentDirectory().createDirectory();
  CHECK(sessionsave::needsName(session, one(session, project), true));
  const auto anew = sessionsave::target(session, one(session, project), true, other);
  CHECK(anew.sessionFile == other && trackFileOf(anew) == folder.getChildFile("later/My Song v2 - Track.pitchnet"));
  CHECK(save(session, project, true, other));
  CHECK(session.getFile() == other && project.getProjectFilePath() == trackFileOf(anew));
  CHECK(sessionFile.loadFileAsString() == oldSession && trackFileOf(where).loadFileAsString() == oldTrack);
  // The reference audio is linked from where the new session file is, not copied.
  CHECK(juce::JSON::parse(other.loadFileAsString())
            .getProperty("tracks", juce::var())[1]
            .getProperty("path", "")
            .toString() == "../audio/band.wav");
  CHECK(filesIn(other.getParentDirectory(), "*") == 2);
}

// 3. A track file that has its place keeps it when the session file comes;
// another file where a new track file would go is asked about first.
void whereTheTrackFileGoes()
{
  const auto folder = scratch().getChildFile("where");
  folder.createDirectory();
  Project project;
  fill(project);
  auto session = oneVoice();
  CHECK(save(session, project, false, folder.getChildFile("v18.pitchnet")));

  // A reference track added later: the session file is asked for, offered
  // beside the track file under its name; the track file stays where it is.
  session.addTrack(Kind::reference, folder.getChildFile("band.wav"));
  CHECK(sessionsave::needsName(session, one(session, project), false));
  CHECK(sessionsave::suggestedName(session, one(session, project)) ==
        folder.getChildFile("v18." + SessionSerializer::extension()));
  const auto named = folder.getChildFile("the song." + SessionSerializer::extension());
  const auto where = sessionsave::target(session, one(session, project), false, named);
  CHECK(where.sessionFile == named && trackFileOf(where) == folder.getChildFile("v18.pitchnet"));
  CHECK(!sessionsave::wouldOverwriteAnotherTrackFile(where, one(session, project))); // its own file
  CHECK(save(session, project, false, named));

  // Saved as another where a file of that name is already there: the track
  // file is numbered past it, never written over it.
  folder.getChildFile("taken - Track.pitchnet").replaceWithText("someone else's");
  const auto taken = sessionsave::target(session, one(session, project), true, folder.getChildFile("taken"));
  CHECK(trackFileOf(taken) == folder.getChildFile("taken - Track 2.pitchnet"));
  CHECK(!sessionsave::wouldOverwriteAnotherTrackFile(taken, one(session, project)));

  // As the user's: one lead called Lead and an accompaniment, saved as
  // 晚餐歌 - the track file is 晚餐歌 - Lead.pitchnet.
  {
    Project lead;
    fill(lead);
    auto song = oneVoice();
    song.firstEditable()->name = "Lead";
    song.setInstrumental(song.addTrack(Kind::reference, folder.getChildFile("band.wav")));
    const auto sessionNamed = folder.getChildFile(juce::String::fromUTF8("晚餐歌.") + SessionSerializer::extension());
    const auto target = sessionsave::target(song, one(song, lead), false, sessionNamed);
    CHECK(trackFileOf(target) == folder.getChildFile(juce::String::fromUTF8("晚餐歌 - Lead.pitchnet")));
  }
  const auto free = sessionsave::target(session, one(session, project), true, folder.getChildFile("free"));
  CHECK(!sessionsave::wouldOverwriteAnotherTrackFile(free, one(session, project)));

  // What is offered when nothing is saved yet: beside the recording, under its name.
  Project fresh;
  fill(fresh);
  auto freshSession = oneVoice();
  CHECK(sessionsave::suggestedName(freshSession, one(freshSession, fresh)).getFileName() == "Untitled.pitchnet");
  const auto recording = folder.getChildFile(juce::String::fromUTF8("晚餐歌_LeadVocal 1.wav"));
  recording.replaceWithText("x");
  fresh.setFilePath(recording);
  CHECK(sessionsave::suggestedName(freshSession, one(freshSession, fresh)) ==
        folder.getChildFile(juce::String::fromUTF8("晚餐歌_LeadVocal 1.pitchnet")));
  freshSession.addTrack(Kind::reference, folder.getChildFile("band.wav"));
  CHECK(sessionsave::suggestedName(freshSession, one(freshSession, fresh)) ==
        folder.getChildFile(juce::String::fromUTF8("晚餐歌_LeadVocal 1.") + SessionSerializer::extension()));
}

// 4. Nothing of the project to write: the session file alone; nothing at all: nothing.
void withNoProject()
{
  const auto folder = scratch().getChildFile("no project");
  folder.createDirectory();
  Project empty;
  CHECK(!sessionsave::hasContent(empty));
  auto session = oneVoice();
  CHECK(!writeOk(session, empty, sessionsave::target(session, one(session, empty), false, folder.getChildFile("x"))));
  CHECK(filesIn(folder, "*") == 0);

  session.addTrack(Kind::reference, folder.getChildFile("band.wav"));
  const auto named = folder.getChildFile("refs." + SessionSerializer::extension());
  const auto where = sessionsave::target(session, one(session, empty), false, named);
  CHECK(trackFileOf(where) == juce::File{} && where.sessionFile == named);
  CHECK(writeOk(session, empty, where));
  CHECK(filesIn(folder, "*") == 1 && !session.firstEditable()->hasFile());
}

// 5. What counts as changed.
void whatCountsAsChanged()
{
  auto session = oneVoice();
  const auto bandId = session.addTrack(Kind::reference, juce::File("/a/band.wav"));
  const auto saved = sessionsave::snapshot(session);

  session.find(bandId)->gainDb = -12.0f; // a level
  CHECK(sessionsave::snapshot(session) != saved);
  session.find(bandId)->gainDb = Session::kReferenceDefaultDb;
  CHECK(sessionsave::snapshot(session) == saved);

  session.find(bandId)->muted = true;
  CHECK(sessionsave::snapshot(session) != saved);
  session.find(bandId)->muted = false;
  session.find(bandId)->solo = true;
  CHECK(sessionsave::snapshot(session) != saved);
  session.find(bandId)->solo = false;
  session.find(bandId)->name = "Band";
  CHECK(sessionsave::snapshot(session) != saved);
  session.find(bandId)->name = "band";
  session.find(bandId)->aligned = true;
  CHECK(sessionsave::snapshot(session) != saved);
  session.find(bandId)->aligned = false;
  session.setInstrumental(bandId);
  CHECK(sessionsave::snapshot(session) != saved);
  session.setInstrumental({});
  CHECK(sessionsave::snapshot(session) == saved);

  const auto added = session.addTrack(Kind::reference); // a track
  CHECK(sessionsave::snapshot(session) != saved);
  session.removeTrack(added);
  CHECK(sessionsave::snapshot(session) == saved);

  // Where the session is saved is not a change to it.
  session.setFile(juce::File("/somewhere/else.pitchnetproj"));
  CHECK(sessionsave::snapshot(session) == saved);
}

// --- Several leads (multi-lead plan, stage 1) -------------------------------

struct Lead
{
  juce::String id;
  Project project;
};

// Two (or more) leads with content, each named; no reference track.
std::vector<std::unique_ptr<Lead>> leads(Session &session, std::initializer_list<const char *> names)
{
  std::vector<std::unique_ptr<Lead>> out;
  for (const auto *name : names)
  {
    auto lead = std::make_unique<Lead>();
    lead->id = session.addTrack(Kind::editable, {}, juce::String::fromUTF8(name));
    fill(lead->project);
    out.push_back(std::move(lead));
  }
  return out;
}

sessionsave::Tracks toSave(const std::vector<std::unique_ptr<Lead>> &all, int active,
                           std::vector<bool> dirty = {})
{
  sessionsave::Tracks out;
  for (size_t i = 0; i < all.size(); ++i)
    out.push_back({all[i]->id, &all[i]->project, i < dirty.size() ? static_cast<bool>(dirty[i]) : true,
                   static_cast<int>(i) == active});
  return out;
}

// 6. Two leads never saved: a track file each, "<session> - <track>", and
// the session file, written last.
void twoLeadsNeverSaved()
{
  const auto folder = scratch().getChildFile("two leads");
  folder.createDirectory();
  Session session;
  auto all = leads(session, {"Alto", "Tenor"});
  const auto tracks = toSave(all, 1);
  CHECK(sessionsave::needsSessionFile(session) && sessionsave::needsName(session, tracks, false));
  CHECK(sessionsave::nameExtension(session) == SessionSerializer::extension());

  const auto where = sessionsave::target(session, tracks, false, folder.getChildFile("Duet"));
  CHECK(where.sessionFile == folder.getChildFile("Duet." + SessionSerializer::extension()));
  CHECK(where.tracks.size() == 2);
  CHECK(where.find(all[0]->id)->file == folder.getChildFile("Duet - Alto.pitchnet"));
  CHECK(where.find(all[1]->id)->file == folder.getChildFile("Duet - Tenor.pitchnet"));
  CHECK(where.tracks[0].write && where.tracks[1].write);
  CHECK(!sessionsave::wouldOverwriteAnotherTrackFile(where, tracks));

  const auto result = sessionsave::write(session, tracks, where);
  CHECK(result.ok && result.sessionWritten && result.failed.empty());
  CHECK(result.written == (std::vector<juce::String>{all[0]->id, all[1]->id}));
  CHECK(all[0]->project.getProjectFilePath() == where.tracks[0].file);
  CHECK(session.find(all[1]->id)->file == where.tracks[1].file);
  CHECK(session.getFile() == where.sessionFile && session.getActiveTrackId() == all[1]->id);
  // Written last: not before either track file.
  const auto sessionTime = where.sessionFile.getLastModificationTime();
  for (const auto &track : where.tracks)
    CHECK(track.file.getLastModificationTime() <= sessionTime);

  // Opened again: both leads, the one edited last, and each lead's notes.
  Session reopened;
  CHECK(SessionSerializer::loadFromFile(reopened, where.sessionFile));
  CHECK(reopened.editableCount() == 2 && reopened.getActiveTrackId() == all[1]->id);
  for (const auto &id : reopened.editableIds())
  {
    Project read;
    CHECK(ProjectSerializer::loadFromFile(read, reopened.find(id)->file));
    CHECK(read.getNotes().size() == 2);
  }
}

// 7. Two leads of the same name: the second file gets " 2".
void sameNames()
{
  const auto folder = scratch().getChildFile("same names");
  folder.createDirectory();
  Session session;
  auto all = leads(session, {"Lead", "Lead", "Lead"});
  const auto where = sessionsave::target(session, toSave(all, 0), false, folder.getChildFile("Song"));
  CHECK(where.tracks[0].file.getFileName() == "Song - Lead.pitchnet");
  CHECK(where.tracks[1].file.getFileName() == "Song - Lead 2.pitchnet");
  CHECK(where.tracks[2].file.getFileName() == "Song - Lead 3.pitchnet");
  // A name a file cannot have is made one.
  Session slashed;
  auto two = leads(slashed, {"A/B", "C:D"});
  const auto named = sessionsave::target(slashed, toSave(two, 0), false, folder.getChildFile("S"));
  CHECK(!named.tracks[0].file.getFileName().containsChar('/'));
  CHECK(named.tracks[0].file.getParentDirectory() == folder);
}

// 7b. A track named with the session's name first (the user, 2026-11-28:
// "error - error - Harmo Itsuki"): the name once. Only a whole word, in any
// case, in any script; a track named only that keeps it.
void theSongNameOnce()
{
  CHECK(sessionsave::trackFileBase("error", "error - Harmo Itsuki") == "error - Harmo Itsuki");
  CHECK(sessionsave::trackFileBase("error", "Error_Lead vocal - rei") == "error - Lead vocal - rei");
  CHECK(sessionsave::trackFileBase("error", "errors - Lead") == "error - errors - Lead");
  CHECK(sessionsave::trackFileBase("error", "error") == "error - error");
  CHECK(sessionsave::trackFileBase("error", "Lead_rei") == "error - Lead_rei");
  CHECK(sessionsave::trackFileBase(juce::String::fromUTF8("少女レイ"), juce::String::fromUTF8("少女レイ Harmo")) ==
        juce::String::fromUTF8("少女レイ - Harmo"));
  // Not fooled by bytes alike (JUCE's startsWith on UTF-8): 少女レイ / 少女ハモ.
  CHECK(sessionsave::trackFileBase(juce::String::fromUTF8("少女レイ"), juce::String::fromUTF8("少女ハモ Lead")) ==
        juce::String::fromUTF8("少女レイ - 少女ハモ Lead"));

  const auto folder = scratch().getChildFile("song name once");
  folder.createDirectory();
  Session session;
  auto all = leads(session, {"error - Harmo Itsuki", "error - Lead vocal - rei"});
  const auto where = sessionsave::target(session, toSave(all, 0), false, folder.getChildFile("error"));
  CHECK(where.tracks[0].file.getFileName() == "error - Harmo Itsuki.pitchnet");
  CHECK(where.tracks[1].file.getFileName() == "error - Lead vocal - rei.pitchnet");

  // The Save panel offers the song's name for a session file never saved;
  // none known: as before (the recording's).
  const auto tracks = toSave(all, 1);
  CHECK(sessionsave::suggestedName(session, tracks, "error").getFileName() ==
        "error." + SessionSerializer::extension());
  CHECK(sessionsave::suggestedName(session, tracks, "a/b").getFileName() != "a/b." + SessionSerializer::extension());
  CHECK(sessionsave::suggestedName(session, tracks, "  ") == sessionsave::suggestedName(session, tracks));
  // Saved once: where it was.
  session.setFile(folder.getChildFile("Kept." + SessionSerializer::extension()));
  CHECK(sessionsave::suggestedName(session, tracks, "error") == session.getFile());
}

// 8. One lead and nothing else: its track file alone; a second lead makes a
// session file needed (and named).
void aSecondLeadNeedsTheSessionFile()
{
  const auto folder = scratch().getChildFile("second lead");
  folder.createDirectory();
  Session session;
  auto all = leads(session, {"Solo"});
  CHECK(!sessionsave::needsSessionFile(session));
  auto where = sessionsave::target(session, toSave(all, 0), false, folder.getChildFile("solo"));
  CHECK(where.sessionFile == juce::File{} && where.tracks.size() == 1);
  CHECK(sessionsave::write(session, toSave(all, 0), where).ok);
  CHECK(filesIn(folder, "*") == 1);

  auto lead = std::make_unique<Lead>();
  lead->id = session.addTrack(Kind::editable, {}, "Harmony");
  fill(lead->project);
  all.push_back(std::move(lead));
  CHECK(sessionsave::needsSessionFile(session) && sessionsave::needsName(session, toSave(all, 0), false));
  where = sessionsave::target(session, toSave(all, 0), false, folder.getChildFile("song"));
  // The first lead keeps its file; the second goes beside the session file.
  CHECK(where.find(all[0]->id)->file == folder.getChildFile("solo.pitchnet"));
  CHECK(where.find(all[1]->id)->file == folder.getChildFile("song - Harmony.pitchnet"));
}

// 9. Saved again: a lead put aside with nothing changed is not written; the
// one on the canvas is, changed or not; a changed one put aside is.
void onlyWhatChanged()
{
  const auto folder = scratch().getChildFile("only changed");
  folder.createDirectory();
  Session session;
  auto all = leads(session, {"One", "Two", "Three"});
  CHECK(sessionsave::write(session, toSave(all, 0),
                           sessionsave::target(session, toSave(all, 0), false, folder.getChildFile("trio")))
            .ok);
  const auto file = [&](int i) { return all[static_cast<size_t>(i)]->project.getProjectFilePath(); };
  // Older times, to see which are written again.
  const auto old = juce::Time::getCurrentTime() - juce::RelativeTime::hours(1);
  for (int i = 0; i < 3; ++i)
    file(i).setLastModificationTime(old);

  const auto tracks = toSave(all, 1, {false, false, true});
  CHECK(!sessionsave::needsName(session, tracks, false));
  const auto where = sessionsave::target(session, tracks, false, {});
  CHECK(!where.tracks[0].write && where.tracks[1].write && where.tracks[2].write);
  const auto result = sessionsave::write(session, tracks, where);
  CHECK(result.ok && result.written == (std::vector<juce::String>{all[1]->id, all[2]->id}));
  CHECK(file(0).getLastModificationTime() == old);
  CHECK(file(1).getLastModificationTime() > old && file(2).getLastModificationTime() > old);
}

// 10. Saved as another: every file anew; what was saved before stays as it was.
void saveAsWritesAll()
{
  const auto folder = scratch().getChildFile("save as all");
  folder.createDirectory();
  Session session;
  auto all = leads(session, {"One", "Two"});
  CHECK(sessionsave::write(session, toSave(all, 0),
                           sessionsave::target(session, toSave(all, 0), false, folder.getChildFile("first")))
            .ok);
  const auto before = folder.findChildFiles(juce::File::findFiles, false, "*");
  juce::StringArray contents;
  for (const auto &f : before)
    contents.add(f.loadFileAsString());

  const auto tracks = toSave(all, 0, {false, false});
  CHECK(sessionsave::needsName(session, tracks, true));
  const auto where = sessionsave::target(session, tracks, true, folder.getChildFile("second"));
  CHECK(where.tracks[0].write && where.tracks[1].write);
  CHECK(where.tracks[0].file == folder.getChildFile("second - One.pitchnet"));
  CHECK(sessionsave::write(session, tracks, where).ok);
  CHECK(filesIn(folder, "*") == 6);
  for (int i = 0; i < before.size(); ++i)
    CHECK(before[i].loadFileAsString() == contents[i]);
  CHECK(all[1]->project.getProjectFilePath() == folder.getChildFile("second - Two.pitchnet"));
}

// 11. The second of three cannot be written: the others are, the session
// file is not, and the result says which failed.
void oneFails()
{
  const auto folder = scratch().getChildFile("one fails");
  folder.createDirectory();
  Session session;
  auto all = leads(session, {"One", "Two", "Three"});
  const auto tracks = toSave(all, 0);
  auto where = sessionsave::target(session, tracks, false, folder.getChildFile("trio"));
  where.tracks[1].file = juce::File("/dev/null/cannot be.pitchnet");
  const auto result = sessionsave::write(session, tracks, where);
  CHECK(!result.ok && !result.sessionWritten);
  CHECK(result.failed == (std::vector<juce::String>{all[1]->id}));
  CHECK(result.written == (std::vector<juce::String>{all[0]->id, all[2]->id}));
  CHECK(!where.sessionFile.existsAsFile() && session.getFile() == juce::File{});
  CHECK(all[0]->project.getProjectFilePath() == where.tracks[0].file);
  CHECK(all[1]->project.getProjectFilePath() == juce::File{});
  CHECK(all[2]->project.getProjectFilePath().existsAsFile());
}

// 12. A lead's snapshot: the window and the view are no change; the key is.
void trackSnapshots()
{
  Project project;
  fill(project);
  const auto saved = sessionsave::trackSnapshot(project);
  project.uiWidth = 1234;
  project.uiHeight = 777;
  project.viewSaved = true;
  project.viewScrollX = 42.0;
  project.playheadSeconds = 3.5;
  CHECK(sessionsave::trackSnapshot(project) == saved);
  project.setKeyChanges({{60, 9, ScaleMode::Major}});
  CHECK(sessionsave::trackSnapshot(project) != saved);

  // The session's: which lead was edited last is no change; the key is.
  Session session;
  auto all = leads(session, {"A", "B"});
  const auto before = sessionsave::snapshot(session);
  session.setActiveTrack(all[1]->id);
  CHECK(sessionsave::snapshot(session) == before);
  SongKey key;
  key.set = true;
  key.root = 8;
  session.setKey(key);
  CHECK(sessionsave::snapshot(session) != before);
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI juce;
  scratch().deleteRecursively();
  theTrackFileAlone();
  theTwoFiles();
  whereTheTrackFileGoes();
  withNoProject();
  whatCountsAsChanged();
  twoLeadsNeverSaved();
  sameNames();
  theSongNameOnce();
  aSecondLeadNeedsTheSessionFile();
  onlyWhatChanged();
  saveAsWritesAll();
  oneFails();
  trackSnapshots();
  scratch().deleteRecursively();
  std::printf("SessionSaveTests: all passed\n");
  return 0;
}
