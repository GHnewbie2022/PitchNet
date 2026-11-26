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

// The App's Save, without its windows: name the file when one is needed.
bool save(Session &session, Project &project, bool saveAs, const juce::File &named)
{
  CHECK(sessionsave::needsName(session, project, saveAs) == (named != juce::File{}));
  return sessionsave::write(session, project, sessionsave::target(session, project, saveAs, named));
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
  CHECK(sessionsave::needsName(session, project, false));
  CHECK(sessionsave::nameExtension(session) == "pitchnet");

  // Named with or without the extension, it is a track file.
  auto where = sessionsave::target(session, project, false, folder.getChildFile("song"));
  CHECK(where.trackFile == folder.getChildFile("song.pitchnet") && where.sessionFile == juce::File{});
  CHECK(save(session, project, false, folder.getChildFile("song.pitchnet")));
  CHECK(filesIn(folder, "*.pitchnet") == 1 && filesIn(folder, "*." + SessionSerializer::extension()) == 0);
  CHECK(project.getProjectFilePath() == folder.getChildFile("song.pitchnet"));
  CHECK(session.editable()->file == project.getProjectFilePath());
  CHECK(session.getFile() == juce::File{});

  // Saved again: where it is, no name asked.
  CHECK(!sessionsave::needsName(session, project, false));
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
  session.editable()->gainDb = -2.0f;

  CHECK(sessionsave::needsSessionFile(session) && sessionsave::needsName(session, project, false));
  CHECK(sessionsave::nameExtension(session) == SessionSerializer::extension());
  const auto sessionFile = folder.getChildFile("My Song." + SessionSerializer::extension());
  // Named without the extension, or with the track file's: the session file all the same.
  CHECK(sessionsave::target(session, project, false, folder.getChildFile("My Song")).sessionFile == sessionFile);
  CHECK(sessionsave::target(session, project, false, folder.getChildFile("My Song.pitchnet")).sessionFile ==
        sessionFile);
  const auto where = sessionsave::target(session, project, false, sessionFile);
  CHECK(where.sessionFile == sessionFile && where.trackFile == folder.getChildFile("My Song.pitchnet"));
  CHECK(!sessionsave::wouldOverwriteAnotherTrackFile(where, project));

  CHECK(save(session, project, false, sessionFile));
  CHECK(sessionFile.existsAsFile() && where.trackFile.existsAsFile());
  CHECK(session.getFile() == sessionFile && project.getProjectFilePath() == where.trackFile);
  CHECK(session.editable()->file == where.trackFile);

  // The session file links the track file beside it; the track file keeps no mix.
  const auto saved = juce::JSON::parse(sessionFile.loadFileAsString());
  CHECK(saved.getProperty("tracks", juce::var())[0].getProperty("path", "").toString() == "My Song.pitchnet");
  CHECK(saved.getProperty("tracks", juce::var())[1].getProperty("path", "").toString() == "audio/band.wav");
  const auto track = juce::JSON::parse(where.trackFile.loadFileAsString());
  CHECK(!track.hasProperty("backing") && !track.hasProperty("vocalGainDb"));

  // Opened again: the same tracks, and the notes.
  Session reopened;
  CHECK(SessionSerializer::loadFromFile(reopened, sessionFile));
  CHECK(reopened.sameContentAs(session));
  CHECK(reopened.editable()->gainDb == -2.0f && reopened.instrumental()->gainDb == -9.5f);
  Project read;
  CHECK(ProjectSerializer::loadFromFile(read, reopened.editable()->file));
  CHECK(read.getNotes().size() == project.getNotes().size());

  // Saved again: both where they are.
  CHECK(!sessionsave::needsName(session, project, false));
  const auto again = sessionsave::target(session, project, false, {});
  CHECK(again.sessionFile == sessionFile && again.trackFile == where.trackFile);
  CHECK(save(session, project, false, {}));

  // The last reference track taken away: it has a session file, and keeps being saved to it.
  session.removeTrack(bandId);
  CHECK(sessionsave::needsSessionFile(session) && !sessionsave::needsName(session, project, false));
  CHECK(save(session, project, false, {}));
  CHECK(SessionSerializer::loadFromFile(reopened, sessionFile) && reopened.getTracks().size() == 1);

  // Saved as another: both anew under the new name; what was saved before stays as it was.
  session.setInstrumental(session.addTrack(Kind::reference, band));
  const auto oldSession = sessionFile.loadFileAsString();
  const auto oldTrack = where.trackFile.loadFileAsString();
  const auto other = folder.getChildFile("later/My Song v2." + SessionSerializer::extension());
  other.getParentDirectory().createDirectory();
  CHECK(sessionsave::needsName(session, project, true));
  const auto anew = sessionsave::target(session, project, true, other);
  CHECK(anew.sessionFile == other && anew.trackFile == folder.getChildFile("later/My Song v2.pitchnet"));
  CHECK(save(session, project, true, other));
  CHECK(session.getFile() == other && project.getProjectFilePath() == anew.trackFile);
  CHECK(sessionFile.loadFileAsString() == oldSession && where.trackFile.loadFileAsString() == oldTrack);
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
  CHECK(sessionsave::needsName(session, project, false));
  CHECK(sessionsave::suggestedName(session, project) ==
        folder.getChildFile("v18." + SessionSerializer::extension()));
  const auto named = folder.getChildFile("the song." + SessionSerializer::extension());
  const auto where = sessionsave::target(session, project, false, named);
  CHECK(where.sessionFile == named && where.trackFile == folder.getChildFile("v18.pitchnet"));
  CHECK(!sessionsave::wouldOverwriteAnotherTrackFile(where, project)); // its own file
  CHECK(save(session, project, false, named));

  // Saved as another, under the name of a track file that is already there.
  folder.getChildFile("taken.pitchnet").replaceWithText("someone else's");
  const auto taken = sessionsave::target(session, project, true, folder.getChildFile("taken"));
  CHECK(taken.trackFile == folder.getChildFile("taken.pitchnet"));
  CHECK(sessionsave::wouldOverwriteAnotherTrackFile(taken, project));
  const auto free = sessionsave::target(session, project, true, folder.getChildFile("free"));
  CHECK(!sessionsave::wouldOverwriteAnotherTrackFile(free, project));

  // What is offered when nothing is saved yet: beside the recording, under its name.
  Project fresh;
  fill(fresh);
  auto freshSession = oneVoice();
  CHECK(sessionsave::suggestedName(freshSession, fresh).getFileName() == "Untitled.pitchnet");
  const auto recording = folder.getChildFile(juce::String::fromUTF8("晚餐歌_LeadVocal 1.wav"));
  recording.replaceWithText("x");
  fresh.setFilePath(recording);
  CHECK(sessionsave::suggestedName(freshSession, fresh) ==
        folder.getChildFile(juce::String::fromUTF8("晚餐歌_LeadVocal 1.pitchnet")));
  freshSession.addTrack(Kind::reference, folder.getChildFile("band.wav"));
  CHECK(sessionsave::suggestedName(freshSession, fresh) ==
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
  CHECK(!sessionsave::write(session, empty, sessionsave::target(session, empty, false, folder.getChildFile("x"))));
  CHECK(filesIn(folder, "*") == 0);

  session.addTrack(Kind::reference, folder.getChildFile("band.wav"));
  const auto named = folder.getChildFile("refs." + SessionSerializer::extension());
  const auto where = sessionsave::target(session, empty, false, named);
  CHECK(where.trackFile == juce::File{} && where.sessionFile == named);
  CHECK(sessionsave::write(session, empty, where));
  CHECK(filesIn(folder, "*") == 1 && !session.editable()->hasFile());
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
  scratch().deleteRecursively();
  std::printf("SessionSaveTests: all passed\n");
  return 0;
}
