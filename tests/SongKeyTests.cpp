// The song's key (multi-lead plan, section 2.1): kept in seconds on the
// timeline, given to each lead in frames of its own recording, read back
// from one, and which wins when a project joins a session. With the calls
// the App makes (songkey, SongKeyEdits.h).
#include "../Source/Undo/SongKeyEdits.h"
#include "../Source/Utils/PitchCurveProcessor.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>

namespace
{
constexpr int kFrames = 400;

double secondsOf(double frame) { return frame * HOP_SIZE / SAMPLE_RATE; }

// kFrames of one steady voice and a note.
void fill(Project &project, int frames = kFrames)
{
  auto &audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.melSpectrogram.resize(static_cast<size_t>(frames));
  audio.denseF0.assign(static_cast<size_t>(frames), midiToFreq(65.0f));
  audio.f0 = audio.denseF0;
  audio.rawF0 = audio.denseF0;
  audio.voicedMask.assign(static_cast<size_t>(frames), true);
  audio.warpMap.setLength(static_cast<double>(frames));
  project.addNote(Note(20, 50, 65.0f));
  PitchCurveProcessor::rebuildBaseFromNotes(project);
}

// Frame 120 of the recording plays at timeline frame 150.
void stretch(Project &project) { project.getAudioData().warpMap.setAnchors({{120.0, 150.0}}); }

SongKey keyWith(std::vector<SongKeyChange> changes, int root = 8, ScaleMode mode = ScaleMode::Major,
                bool confirmed = true)
{
  SongKey key;
  key.set = true;
  key.confirmed = confirmed;
  key.root = root;
  key.mode = mode;
  key.changes = std::move(changes);
  return key;
}

// 1. Not stretched: seconds = frames x 512 / 44100, and back to the same frame.
void notStretched()
{
  Project a;
  fill(a);
  a.setScaleRootNote(8);
  a.setKeyChanges({{120, 9, ScaleMode::Major}});
  a.setKeyConfirmed(true);
  const auto key = songkey::fromProject(a);
  CHECK(key.set && key.confirmed && key.root == 8 && key.changes.size() == 1);
  CHECK(std::abs(key.changes[0].seconds - secondsOf(120)) < 1e-12);

  Project b;
  fill(b);
  CHECK(songkey::applyTo(key, b));
  CHECK(b.getKeyChanges().size() == 1 && b.getKeyChanges()[0].sourceFrame == 120);
  CHECK(b.getKeyChanges()[0].root == 9 && b.isKeyConfirmed());
}

// 2. Stretched (frame 120 plays at 150): the change stands at 150's place;
// an unstretched lead given it has it at frame 150.
void stretched()
{
  Project a;
  fill(a);
  stretch(a);
  a.setKeyChanges({{120, 9, ScaleMode::Major}});
  const auto key = songkey::fromProject(a);
  CHECK(std::abs(key.changes[0].seconds - secondsOf(150)) < 1e-9);

  Project b;
  fill(b);
  CHECK(songkey::applyTo(key, b));
  CHECK(b.getKeyChanges()[0].sourceFrame == 150);
}

// 3. Two leads stretched differently: A gives the key, B takes it, read
// back from B it is A's.
void twoStretches()
{
  Project a;
  fill(a);
  stretch(a);
  a.setScaleRootNote(3);
  a.setPreferredScaleMode(ScaleMode::Minor);
  a.setKeyChanges({{100, 5, ScaleMode::Major}, {200, 7, ScaleMode::Dorian}});
  Project b;
  fill(b);
  b.getAudioData().warpMap.setAnchors({{90.0, 60.0}, {250.0, 300.0}});
  const auto key = songkey::fromProject(a);
  CHECK(songkey::applyTo(key, b));
  CHECK(songkey::same(songkey::fromProject(b), key));
}

// 4. Given twice: the second time nothing changes, and the project is not
// marked modified.
void twice()
{
  Project a;
  fill(a);
  const auto key = keyWith({{secondsOf(150), 9, ScaleMode::Major}});
  CHECK(songkey::applyTo(key, a));
  a.setModified(false);
  CHECK(!songkey::applyTo(key, a));
  CHECK(!a.isModified());
}

// 5. Within a frame of a change the lead has: its frame stays. Two frames
// off: placed anew.
void withinAFrame()
{
  Project a;
  fill(a);
  a.setScaleRootNote(8);
  a.setKeyChanges({{150, 9, ScaleMode::Major}});
  a.setKeyConfirmed(true);
  // 0.6 of a frame later: the same change.
  CHECK(!songkey::applyTo(keyWith({{secondsOf(150.6), 9, ScaleMode::Major}}), a));
  CHECK(a.getKeyChanges()[0].sourceFrame == 150);
  // Two frames later: moved.
  CHECK(songkey::applyTo(keyWith({{secondsOf(152), 9, ScaleMode::Major}}), a));
  CHECK(a.getKeyChanges()[0].sourceFrame == 152);
  // Within a frame but another key: placed anew where the seconds say.
  CHECK(songkey::applyTo(keyWith({{secondsOf(152.4), 4, ScaleMode::Major}}), a));
  CHECK(a.getKeyChanges()[0].root == 4 && a.getKeyChanges()[0].sourceFrame == 152);
}

// 6. A change past where this recording plays: left out of this lead; the
// others are put in.
void pastTheEnd()
{
  Project shortOne;
  fill(shortOne, 200);
  const auto key = keyWith({{secondsOf(100), 9, ScaleMode::Major}, {secondsOf(300), 2, ScaleMode::Major}});
  CHECK(songkey::applyTo(key, shortOne));
  CHECK(shortOne.getKeyChanges().size() == 1 && shortOne.getKeyChanges()[0].sourceFrame == 100);
  // Read back it has one change: the song's key is the session's to keep.
  CHECK(!songkey::same(songkey::fromProject(shortOne), key));
}

// 7. The first stretch, on whichever level the project reads its key from.
void firstStretch()
{
  for (const bool useProjectKey : {true, false})
  {
    Project a;
    fill(a);
    a.setUseProjectKey(useProjectKey);
    CHECK(songkey::applyTo(keyWith({}, 10, ScaleMode::Minor), a));
    CHECK(a.getScaleRootNote() == 10 && a.getPreferredScaleMode() == ScaleMode::Minor);
    CHECK(a.getUseProjectKey() == useProjectKey);
  }
}

// 8. Which wins when a project joins a session.
void whichWins()
{
  Project unconfirmed, confirmed;
  fill(unconfirmed);
  fill(confirmed);
  confirmed.setKeyConfirmed(true);
  SongKey none;
  const auto sessionGuessed = keyWith({}, 2, ScaleMode::Major, false);
  const auto sessionConfirmed = keyWith({}, 2, ScaleMode::Major, true);
  using songkey::Merge;
  CHECK(songkey::mergeRule(none, unconfirmed) == Merge::takeProject);
  CHECK(songkey::mergeRule(none, confirmed) == Merge::takeProject);
  CHECK(songkey::mergeRule(sessionGuessed, unconfirmed) == Merge::keepSession);
  CHECK(songkey::mergeRule(sessionGuessed, confirmed) == Merge::takeProject);
  CHECK(songkey::mergeRule(sessionConfirmed, unconfirmed) == Merge::keepSession);
  CHECK(songkey::mergeRule(sessionConfirmed, confirmed) == Merge::keepSession);
}

// 9. A key not set leaves the project alone.
void notSet()
{
  Project a;
  fill(a);
  a.setScaleRootNote(5);
  a.setKeyChanges({{150, 9, ScaleMode::Major}});
  a.setModified(false);
  CHECK(!songkey::applyTo(SongKey{}, a));
  CHECK(!a.isModified() && a.getScaleRootNote() == 5 && a.getKeyChanges().size() == 1);
  // A project with no tonic gives no key.
  Project none;
  fill(none);
  none.setScaleRootNote(-1);
  CHECK(!songkey::fromProject(none).set);
}

// same(): within a frame is the same; more than a frame apart is not.
void sameKey()
{
  const auto a = keyWith({{secondsOf(150), 9, ScaleMode::Major}});
  CHECK(songkey::same(a, keyWith({{secondsOf(150.9), 9, ScaleMode::Major}})));
  CHECK(!songkey::same(a, keyWith({{secondsOf(151.2), 9, ScaleMode::Major}})));
  CHECK(!songkey::same(a, keyWith({{secondsOf(150), 9, ScaleMode::Minor}})));
  CHECK(!songkey::same(a, keyWith({{secondsOf(150), 9, ScaleMode::Major}}, 8, ScaleMode::Major, false)));
  CHECK(songkey::same(SongKey{}, SongKey{}));
  CHECK(!songkey::same(a, SongKey{}));
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI juce;
  notStretched();
  stretched();
  twoStretches();
  twice();
  withinAFrame();
  pastTheEnd();
  firstStretch();
  whichWins();
  notSet();
  sameKey();
  std::printf("SongKeyTests: all passed\n");
  return 0;
}
