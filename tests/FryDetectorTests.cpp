// Spec Q7 / Q12: vocal fry at the end of a phrase and as a word starts
// (FryDetector.h).
#include "TestAssert.h"

#include "../Source/Utils/FryDetector.h"

#include <cmath>
#include <vector>

namespace
{
// A curve of `frames` frames at `hz`, appended.
void add(std::vector<float> &curve, int frames, float hz)
{
  curve.insert(curve.end(), static_cast<size_t>(frames), hz);
}

// A voice at 200 Hz dropping to 100 Hz for a short run, then silence.
void theEndOfAPhraseIsFound()
{
  std::vector<float> curve;
  add(curve, 20, 0.0f);
  add(curve, 40, 200.0f);
  add(curve, 8, 100.0f);
  add(curve, 30, 0.0f);
  const auto found = fry::candidates(curve);
  CHECK(found.size() == 1);
  CHECK(found[0].first == 60 && found[0].second == 68);
}

// The App's curve is resampled: the jump leaves one frame part-way between
// the two pitches (194 -> 136 -> 100 Hz in the recording the rule was tuned
// on). The run after it is still found.
void aFramePartWayDoesNotHideIt()
{
  std::vector<float> curve;
  add(curve, 40, 194.0f);
  add(curve, 1, 136.0f);
  add(curve, 7, 100.0f);
  add(curve, 30, 0.0f);
  const auto found = fry::candidates(curve);
  CHECK(found.size() == 1);
  CHECK(found[0].first == 41 && found[0].second == 48);
}

// A low run between two stretches of the same voice is a detection error
// (a sub-harmonic), not fry.
void aDropTheVoiceComesBackFromIsNot()
{
  std::vector<float> curve;
  add(curve, 40, 200.0f);
  add(curve, 8, 100.0f);
  add(curve, 40, 200.0f);
  CHECK(fry::candidates(curve).empty());
}

// A sung leap down: the low note is long, or the drop is under 7 semitones.
void aLeapDownIsNot()
{
  std::vector<float> longLow;
  add(longLow, 40, 200.0f);
  add(longLow, 60, 100.0f);
  add(longLow, 30, 0.0f);
  CHECK(fry::candidates(longLow).empty());

  std::vector<float> small;
  add(small, 40, 200.0f);
  add(small, 8, 140.0f); // 6.2 semitones
  add(small, 30, 0.0f);
  CHECK(fry::candidates(small).empty());
}

// What follows the run in the recording decides (rule 4). Irregular pulses
// that go on: fry. The voice going on periodic at its own pitch, the sound
// stopping, or a pause and then a consonant: not fry.
void whatFollowsDecides()
{
  constexpr int kRate = 44100;
  constexpr double kPi = 3.14159265358979323846;
  const auto build = [&](int kind)
  {
    AudioData data;
    data.sampleRate = kRate;
    add(data.rawF0, 40, 200.0f);
    add(data.rawF0, 8, 100.0f);
    add(data.rawF0, 40, 0.0f);
    const int total = 88 * 512;
    data.originalWaveform.setSize(1, total);
    auto *x = data.originalWaveform.getWritePointer(0);
    unsigned seed = 12345u;
    int nextPulse = 48 * 512;
    for (int i = 0; i < total; ++i)
    {
      const int frame = i / 512;
      float value = 0.0f;
      if (frame < 40)
        value = 0.3f * static_cast<float>(std::sin(2 * kPi * 200.0 * i / kRate));
      else if (frame < 48)
        value = 0.2f * static_cast<float>(std::sin(2 * kPi * 100.0 * i / kRate));
      else if (kind == 1) // the voice goes on, quieter, periodic
        value = 0.1f * static_cast<float>(std::sin(2 * kPi * 220.0 * i / kRate));
      else if (kind == 3 && frame >= 51) // a 35 ms pause, then a consonant's noise
      {
        seed = seed * 1664525u + 1013904223u;
        value = 0.1f * (static_cast<float>((seed >> 8) & 0xffff) / 32768.0f - 1.0f);
      }
      else if (kind == 0 && i >= nextPulse) // pulses 6 to 20 ms apart, each ringing out
      {
        seed = seed * 1664525u + 1013904223u;
        nextPulse = i + kRate * (6 + static_cast<int>((seed >> 16) % 15)) / 1000;
      }
      x[i] = value;
    }
    if (kind == 0)
    {
      // each pulse is a short damped ring at 900 Hz
      std::vector<int> starts;
      seed = 12345u;
      for (int at = 48 * 512; at < total;)
      {
        starts.push_back(at);
        seed = seed * 1664525u + 1013904223u;
        at += kRate * (6 + static_cast<int>((seed >> 16) % 15)) / 1000;
      }
      for (const int start : starts)
        for (int i = start; i < std::min(total, start + 400); ++i)
          x[i] += 0.6f * static_cast<float>(std::exp(-(i - start) / 80.0) *
                                            std::sin(2 * kPi * 900.0 * (i - start) / kRate));
    }
    return data;
  };
  CHECK(fry::detect(build(0)).size() == 1); // irregular pulses go on
  CHECK(fry::detect(build(1)).empty());     // periodic voice goes on
  CHECK(fry::detect(build(2)).empty());     // silence
  CHECK(fry::detect(build(3)).empty());     // a pause, then noise
}

// A note on Auto is rendered with the vocoder and the recording's highs;
// where its stretch of the recording holds 3 frames or more of fry, that
// fry keeps the recording. A note with a choice of its own keeps it.
void autoPicksByTheNote()
{
  const fry::Ranges ranges{{60, 68}};
  Note onFry(50, 70, 55.0f);
  Note before(20, 60, 55.0f);
  Note edge(40, 62, 55.0f); // 2 frames of it
  CHECK(fry::holds(onFry, ranges));
  CHECK(!fry::holds(before, ranges));
  CHECK(!fry::holds(edge, ranges));
  CHECK(fry::resolved(onFry) == Note::SynthEngine::VocoderRecordedHighs);

  // The fry, on to the end of its note (frame 70, a voiced frame at 69
  // included) and over the unvoiced frames after it, up to the next voiced
  // one.
  std::vector<float> curve(100, 0.0f);
  for (int i = 20; i < 68; ++i)
    curve[static_cast<size_t>(i)] = 200.0f;
  curve[69] = 100.0f;
  curve[80] = 200.0f;
  std::vector<Note> notes{before, onFry};
  const auto kept = fry::kept(notes, curve, ranges);
  CHECK(kept.size() == 1);
  CHECK(kept[0].first == 60);
  CHECK(kept[0].second == 80);

  // Less than 9 frames of voice before the fry: the whole note is kept.
  // With no other edit it plays the recording as an unedited note does and
  // is not rendered, so nothing of it is listed; with a volume edit it is
  // rendered and kept through the mask, from its first frame.
  std::vector<Note> shortLead{Note(20, 54, 55.0f), Note(54, 70, 55.0f)};
  CHECK(fry::playsRecording(shortLead[1], ranges));
  CHECK(fry::kept(shortLead, curve, ranges).empty());
  shortLead[1].setVolumeDb(3.0f);
  CHECK(!fry::playsRecording(shortLead[1], ranges));
  const auto whole = fry::kept(shortLead, curve, ranges);
  CHECK(whole.size() == 1);
  CHECK(whole[0].first == 54);
  CHECK(whole[0].second == 80);
  CHECK(fry::keepsWhole(shortLead[1], ranges));
  CHECK(!fry::keepsWhole(shortLead[0], ranges));
  CHECK(!fry::keepsWhole(onFry, ranges));

  // A note with a choice of its own is rendered whole with it.
  notes[1].setSynthEngine(Note::SynthEngine::RubberBand);
  CHECK(fry::kept(notes, curve, ranges).empty());
  CHECK(fry::resolved(notes[1]) == Note::SynthEngine::RubberBand);
}

// A word starting in fry: a short run an octave under the voice after it.
// What is kept runs from the low run to that voice, the frame part-way
// between them included, and back over the unvoiced frames before it, 6 at
// most.
void theStartOfAWordIsFound()
{
  std::vector<float> curve;
  add(curve, 20, 0.0f);
  add(curve, 2, 100.0f);
  add(curve, 1, 140.0f);
  add(curve, 40, 200.0f);
  const auto found = fry::onsets(curve);
  CHECK(found.size() == 1);
  CHECK(found[0].first == 14 && found[0].second == 23);
  CHECK(fry::candidates(curve).empty());
}

// As it reads in most of the sung ones (煙幕 at 31.57 s: 254 Hz, 6 unvoiced
// frames, 223, 110, 144, 215 Hz): the voice catches for one frame before it
// drops. That frame and the unvoiced ones before it are kept too; the walk
// back stops at the voice before.
void theVoiceCatchingFirstIsKept()
{
  std::vector<float> curve;
  add(curve, 30, 254.0f);
  add(curve, 4, 0.0f);
  add(curve, 1, 223.0f);
  add(curve, 1, 110.0f);
  add(curve, 1, 144.0f);
  add(curve, 30, 215.0f);
  const auto found = fry::onsets(curve);
  CHECK(found.size() == 1);
  CHECK(found[0].first == 30 && found[0].second == 37);
}

// Fry between two words with no break (the speech at 53.81 s: 268 Hz, five
// frames near 134 Hz, 258 Hz): the voice before it stays rendered. A low
// run before the unvoiced frames that lead in is part of the same creak
// (59.30 s: 197, 117, 97, 97, 96 Hz, 3 unvoiced, five frames at 105 Hz).
void fryBetweenTwoWords()
{
  std::vector<float> joined;
  add(joined, 30, 268.0f);
  add(joined, 5, 134.0f);
  add(joined, 30, 258.0f);
  const auto found = fry::onsets(joined);
  CHECK(found.size() == 1);
  CHECK(found[0].first == 30 && found[0].second == 35);

  std::vector<float> creak;
  add(creak, 30, 197.0f);
  add(creak, 4, 97.0f);
  add(creak, 3, 0.0f);
  add(creak, 5, 105.0f);
  add(creak, 30, 206.0f);
  const auto both = fry::onsets(creak);
  CHECK(both.size() == 1);
  CHECK(both[0].first == 31 && both[0].second == 42); // 6 frames back from 37
}

// A sung note under a leap is longer than 9 frames; a drop of less than 7
// semitones is a step of the melody; and the voice after has to be longer
// than the low run.
void aLeapUpIsNot()
{
  std::vector<float> longLow;
  add(longLow, 20, 0.0f);
  add(longLow, 10, 100.0f);
  add(longLow, 40, 200.0f);
  CHECK(fry::onsets(longLow).empty());

  std::vector<float> small;
  add(small, 20, 0.0f);
  add(small, 4, 140.0f); // 6.2 semitones
  add(small, 40, 200.0f);
  CHECK(fry::onsets(small).empty());

  std::vector<float> shortVoice;
  add(shortVoice, 20, 0.0f);
  add(shortVoice, 5, 100.0f);
  add(shortVoice, 4, 200.0f);
  add(shortVoice, 20, 0.0f);
  CHECK(fry::onsets(shortVoice).empty());
}

// Notes on Auto keep an onset they reach into; the frames of a note with a
// choice of its own are rendered with it; with no note on Auto there,
// nothing is kept.
void autoKeepsTheOnset()
{
  const fry::Ranges ranges{{34, 43}};
  std::vector<Note> notes{Note(10, 38, 55.0f), Note(38, 70, 55.0f)};
  auto kept = fry::keptOnsets(notes, ranges);
  CHECK(kept.size() == 1);
  CHECK(kept[0].first == 34 && kept[0].second == 43);

  notes[0].setSynthEngine(Note::SynthEngine::RubberBand);
  kept = fry::keptOnsets(notes, ranges);
  CHECK(kept.size() == 1);
  CHECK(kept[0].first == 38 && kept[0].second == 43);

  notes[1].setSynthEngine(Note::SynthEngine::VocoderRecordedHighs);
  CHECK(fry::keptOnsets(notes, ranges).empty());

  std::vector<Note> elsewhere{Note(50, 70, 55.0f)};
  CHECK(fry::keptOnsets(elsewhere, ranges).empty());
}

// The curve the vocoder sings can reach the voice a frame after the
// detector's own (煙幕 at 230.4 s: 337 against 424 Hz). Up to where it has
// arrived, 2 frames on at most, the vocoder is given the voice's pitch.
void theVoiceArrivesWithTheSungCurve()
{
  std::vector<float> raw{0.0f, 189.0f, 253.0f, 424.0f, 421.0f, 415.0f};
  std::vector<float> dense{0.0f, 189.0f, 253.0f, 337.0f, 421.0f, 415.0f};
  CHECK(fry::voiceArrivesAt(raw, dense, 3) == 4);
  CHECK(fry::voiceArrivesAt(raw, raw, 3) == 3); // arrives with the detector's

  // Never more than 2 frames on, nor past the curves or into unvoiced frames.
  std::vector<float> slow{0.0f, 189.0f, 253.0f, 300.0f, 310.0f, 320.0f, 424.0f};
  std::vector<float> high(slow.size(), 424.0f);
  CHECK(fry::voiceArrivesAt(high, slow, 3) == 5);
  CHECK(fry::voiceArrivesAt(raw, dense, 6) == 6);
  std::vector<float> unvoiced{0.0f, 189.0f, 253.0f, 0.0f, 421.0f};
  CHECK(fry::voiceArrivesAt(unvoiced, dense, 3) == 3);
}
} // namespace

// The user's own choice of "keep the fry": what Auto does where the detector
// finds fry in the note, and all of the note where it finds none.
void theUsersChoiceOfKeptFry()
{
  const fry::Ranges ends{{60, 68}};
  std::vector<float> curve(100, 0.0f);
  for (int i = 20; i < 68; ++i)
    curve[static_cast<size_t>(i)] = 200.0f;
  curve[69] = 100.0f;
  curve[80] = 200.0f;
  const auto told = Note::SynthEngine::VocoderRecordedHighsFry;

  // On a note the detector finds fry in: as on Auto.
  std::vector<Note> notes{Note(20, 50, 55.0f), Note(50, 70, 55.0f)};
  const auto onAuto = fry::kept(notes, curve, ends);
  notes[1].setSynthEngine(told);
  CHECK(fry::keepsFry(notes[1]));
  CHECK(fry::resolved(notes[1]) == Note::SynthEngine::VocoderRecordedHighs);
  CHECK(fry::kept(notes, curve, ends) == onAuto);
  CHECK(onAuto.size() == 1 && onAuto[0].first == 60 && onAuto[0].second == 80);
  const fry::Found found{ends, {}};
  CHECK(!fry::toldWithoutFry(notes[1], found));
  CHECK(!fry::wholeAsRecorded(notes[1], found));
  CHECK(fry::keptAsTold(notes, found, true).empty());

  // What the menu marks: the choice, or on Auto what the detector decides.
  Note left(20, 50, 55.0f), fried(50, 70, 55.0f);
  CHECK(fry::shownAs(left, found) == Note::SynthEngine::VocoderRecordedHighs);
  CHECK(fry::shownAs(fried, found) == told);
  fried.setSynthEngine(Note::SynthEngine::VocoderRecordedHighs);
  CHECK(fry::shownAs(fried, found) == Note::SynthEngine::VocoderRecordedHighs);
  fried.setSynthEngine(Note::SynthEngine::RubberBand);
  CHECK(fry::shownAs(fried, found) == Note::SynthEngine::RubberBand);
  left.setSynthEngine(told);
  CHECK(fry::shownAs(left, found) == told);

  // On a note the detector finds none in: all of it is the recording. With
  // no other edit it plays the recording and is not rendered (not listed
  // for the synthesizer, listed for the display); with a volume edit it is
  // rendered, and kept whole.
  CHECK(fry::toldWithoutFry(left, found));
  CHECK(fry::wholeAsRecorded(left, found));
  CHECK(fry::playsRecording(left, found));
  std::vector<Note> plain{left, Note(50, 70, 55.0f)};
  CHECK(fry::keptAsTold(plain, found).empty());
  auto listed = fry::keptAsTold(plain, found, true);
  CHECK(listed.size() == 1 && listed[0].first == 20 && listed[0].second == 50);
  plain[0].setVolumeDb(3.0f);
  CHECK(!fry::playsRecording(plain[0], found));
  listed = fry::keptAsTold(plain, found);
  CHECK(listed.size() == 1 && listed[0].first == 20 && listed[0].second == 50);
  // Auto on the same note keeps nothing: the detector found nothing.
  Note untold(20, 50, 55.0f);
  CHECK(!fry::wholeAsRecorded(untold, found));
  CHECK(!fry::playsRecording(untold, found));

  // Fry as the word starts counts as found too: the note is not taken whole.
  const fry::Found starting{{}, {{34, 43}}};
  Note word(36, 60, 55.0f);
  word.setSynthEngine(told);
  CHECK(fry::holdsAny(word, starting));
  CHECK(!fry::toldWithoutFry(word, starting));
  std::vector<Note> words{Note(10, 30, 55.0f), word};
  const auto onset = fry::keptOnsets(words, starting.onsets);
  CHECK(onset.size() == 1 && onset[0].first == 34 && onset[0].second == 43);
  word.setSynthEngine(Note::SynthEngine::Auto);
  CHECK(fry::shownAs(word, starting) == told);

  // The display lists what stays the recording, the notes that play it
  // anyway included: the note kept whole for its short lead, which the
  // synthesizer's list leaves out.
  std::vector<Note> shortLead{Note(20, 54, 55.0f), Note(54, 70, 55.0f)};
  CHECK(fry::kept(shortLead, curve, ends).empty());
  const auto shown = fry::keptForDisplay(shortLead, curve, found);
  CHECK(shown.size() == 1 && shown[0].first == 54 && shown[0].second == 80);
}

// The stretches a note keeps as recorded by hand (the two green squares):
// what the synthesizer and the piano roll are told (fry::keptAsRecorded, the
// call both make), and where the squares stand (fry::shownRange).
void stretchesKeptByHand()
{
  const auto told = Note::SynthEngine::VocoderRecordedHighsFry;
  const int none = Note::kKeepsNone;
  // The voice at 200 Hz from frame 20, fry from 60 to 68, silence after it
  // but for one frame, and a voice again at 80.
  std::vector<float> curve(100, 0.0f);
  for (int i = 20; i < 68; ++i)
    curve[static_cast<size_t>(i)] = 200.0f;
  curve[69] = 100.0f;
  curve[80] = 200.0f;
  const fry::Found nothing{{}, {}};
  const fry::Found atTheEnd{{{60, 68}}, {}};
  const fry::Found asItStarts{{}, {{34, 43}}};
  const auto frames = [](const fry::Ranges &ranges)
  {
    std::vector<int> all;
    for (const auto &[from, to] : ranges)
      for (int frame = from; frame < to; ++frame)
        all.push_back(frame);
    std::sort(all.begin(), all.end());
    all.erase(std::unique(all.begin(), all.end()), all.end());
    return all;
  };

  // 1. The start, the end, or both: just the frames marked. Marking a note
  //    puts it on "keep the fry", the user's own choice.
  {
    std::vector<Note> notes{Note(20, 50, 55.0f), Note(50, 70, 55.0f)};
    notes[0].setKeptRange(25, none);
    CHECK(notes[0].getSynthEngine() == told);
    CHECK(fry::shownAs(notes[0], nothing) == told);
    CHECK(fry::resolved(notes[0]) == Note::SynthEngine::VocoderRecordedHighs);
    auto kept = fry::keptAsRecorded(notes, curve, nothing);
    CHECK((kept.all == fry::Ranges{{20, 25}}));
    CHECK((kept.heads == fry::Ranges{{20, 25}}));
    notes[0].setKeptRange(none, 44);
    kept = fry::keptAsRecorded(notes, curve, nothing);
    CHECK((kept.all == fry::Ranges{{44, 50}}));
    CHECK(kept.heads.empty());
    notes[0].setKeptRange(25, 44);
    kept = fry::keptAsRecorded(notes, curve, nothing);
    CHECK((kept.all == fry::Ranges{{20, 25}, {44, 50}}));
    CHECK((kept.heads == fry::Ranges{{20, 25}}));
    // Not all of the note, as it would be told from the menu.
    CHECK(!fry::toldWithoutFry(notes[0], nothing));
    CHECK(!fry::wholeAsRecorded(notes[0], nothing));
    // Any other way of rendering drops the marks.
    notes[0].setSynthEngine(Note::SynthEngine::RubberBand);
    CHECK(!notes[0].hasKeptRange());
    CHECK(fry::keptAsRecorded(notes, curve, nothing).all.empty());
  }

  // 2. The two meeting is all of the note: as a note told to keep fry the
  //    detector misses, it plays the recording and is not rendered (listed
  //    for the display only) until it has a volume edit.
  {
    std::vector<Note> notes{Note(20, 50, 55.0f), Note(50, 70, 55.0f)};
    notes[0].setKeptRange(30, 30);
    CHECK(fry::wholeByHand(notes[0]));
    CHECK(fry::wholeAsRecorded(notes[0], nothing));
    CHECK(fry::playsRecording(notes[0], nothing));
    CHECK(fry::keptAsRecorded(notes, curve, nothing).all.empty());
    CHECK((fry::keptAsRecorded(notes, curve, nothing, true).all == fry::Ranges{{20, 50}}));
    notes[0].setVolumeDb(3.0f);
    CHECK(!fry::playsRecording(notes[0], nothing));
    CHECK((fry::keptAsRecorded(notes, curve, nothing).all == fry::Ranges{{20, 50}}));
    notes[0].setKeptRange(50, none); // the start's stretch alone, to the end
    CHECK(fry::wholeByHand(notes[0]));
    notes[0].setKeptRange(49, none);
    CHECK(!fry::wholeByHand(notes[0]));
  }

  // 3. Inside a marked note the detector's rules are off: not from where the
  //    fry starts on to the end of the note, and not the whole note for the
  //    short voice before its fry.
  {
    std::vector<Note> notes{Note(20, 50, 55.0f), Note(50, 70, 55.0f)};
    CHECK((fry::keptAsRecorded(notes, curve, atTheEnd).all == fry::Ranges{{60, 80}}));
    notes[1].setKeptRange(none, 64);
    CHECK((frames(fry::keptAsRecorded(notes, curve, atTheEnd).all) ==
           frames(fry::Ranges{{64, 80}})));
    std::vector<Note> shortLead{Note(20, 54, 55.0f), Note(54, 70, 55.0f)};
    CHECK(fry::keepsWhole(shortLead[1], atTheEnd.ends));
    shortLead[1].setKeptRange(none, 62);
    CHECK(!fry::keepsWhole(shortLead[1], atTheEnd.ends));
    CHECK(!fry::wholeAsRecorded(shortLead[1], atTheEnd));
    CHECK((frames(fry::keptAsRecorded(shortLead, curve, atTheEnd).all) ==
           frames(fry::Ranges{{62, 80}})));
  }

  // 4. Marked exactly where the detector found it, a note keeps what it keeps
  //    left to the detector - outside the note too: the unvoiced frames after
  //    its end, the lead before its start (in the note before, or in no note).
  {
    std::vector<Note> notes{Note(20, 50, 55.0f), Note(50, 70, 55.0f)};
    const auto automatic = fry::keptAsRecorded(notes, curve, atTheEnd);
    const auto shown = fry::shownRange(notes[1], notes, curve, atTheEnd);
    CHECK(shown.headUntil == 50 && shown.tailFrom == 60);
    notes[1].setKeptRange(none, shown.tailFrom);
    const auto byHand = fry::keptAsRecorded(notes, curve, atTheEnd);
    CHECK(frames(byHand.all) == frames(automatic.all));
    CHECK(byHand.heads == automatic.heads);

    std::vector<Note> words{Note(10, 38, 55.0f), Note(38, 70, 55.0f)};
    const auto onset = fry::keptAsRecorded(words, curve, asItStarts);
    CHECK((onset.heads == fry::Ranges{{34, 43}}));
    const auto at = fry::shownRange(words[1], words, curve, asItStarts);
    CHECK(at.headUntil == 43 && at.tailFrom == 70);
    words[1].setKeptRange(at.headUntil, none);
    auto marked = fry::keptAsRecorded(words, curve, asItStarts);
    CHECK(frames(marked.all) == frames(onset.all));
    CHECK(marked.heads == onset.heads); // the lead and the stretch after it as one

    // The lead of the word, kept by the right square of the note before it:
    // still one onset to the vocoder, with what the word's own note keeps.
    std::vector<Note> lead{Note(10, 38, 55.0f), Note(38, 70, 55.0f)};
    const auto before = fry::shownRange(lead[0], lead, curve, asItStarts);
    CHECK(before.headUntil == 10 && before.tailFrom == 34);
    lead[0].setKeptRange(none, before.tailFrom);
    marked = fry::keptAsRecorded(lead, curve, asItStarts);
    CHECK(frames(marked.all) == frames(onset.all));
    CHECK(marked.heads == onset.heads);

    std::vector<Note> alone{Note(38, 70, 55.0f)}; // its lead in no note
    const auto gap = fry::keptAsRecorded(alone, curve, asItStarts);
    CHECK((gap.heads == fry::Ranges{{34, 43}}));
    alone[0].setKeptRange(43, none);
    marked = fry::keptAsRecorded(alone, curve, asItStarts);
    CHECK(frames(marked.all) == frames(gap.all));
    CHECK(marked.heads == gap.heads);
  }

  // 5. A side that keeps nothing takes nothing along outside the note.
  {
    std::vector<Note> notes{Note(20, 50, 55.0f), Note(50, 70, 55.0f)};
    notes[1].setKeptRange(55, none);
    CHECK((fry::keptAsRecorded(notes, curve, atTheEnd).all == fry::Ranges{{50, 55}}));
    std::vector<Note> alone{Note(38, 70, 55.0f)};
    alone[0].setKeptRange(none, 60);
    CHECK((fry::keptAsRecorded(alone, curve, asItStarts).all == fry::Ranges{{60, 70}}));
    // Where the detector found nothing, nothing is added outside.
    alone[0].setKeptRange(45, 60);
    CHECK((fry::keptAsRecorded(alone, curve, nothing).all ==
           fry::Ranges{{38, 45}, {60, 70}}));
  }

  // 6. The notes next to a marked one stay the detector's, and what it
  //    decides for them stops at the marked note.
  {
    // (The second note, with no voice before its fry, plays the recording
    // whole and is not listed: the first one's run stops at the voiced frame
    // 69.)
    std::vector<Note> notes{Note(40, 64, 55.0f), Note(64, 70, 55.0f)};
    CHECK((fry::keptAsRecorded(notes, curve, atTheEnd).all == fry::Ranges{{60, 69}}));
    notes[1].setKeptRange(none, none); // marked, keeping nothing
    CHECK(notes[1].hasKeptRange());
    CHECK((fry::keptAsRecorded(notes, curve, atTheEnd).all == fry::Ranges{{60, 64}}));
  }

  // 7. Where the squares stand on a note not marked by hand.
  {
    std::vector<Note> notes{Note(20, 50, 55.0f), Note(50, 70, 55.0f)};
    auto shown = fry::shownRange(notes[0], notes, curve, atTheEnd);
    CHECK(shown.headUntil == 20 && shown.tailFrom == 50); // nothing kept
    // Told to keep fry the detector misses: all of it, the left square at
    // the far right.
    notes[0].setSynthEngine(told);
    shown = fry::shownRange(notes[0], notes, curve, atTheEnd);
    CHECK(shown.headUntil == 50 && shown.tailFrom == 50);
    // Whole for the short voice before its fry: the two meet where it starts.
    std::vector<Note> shortLead{Note(20, 54, 55.0f), Note(54, 70, 55.0f)};
    shown = fry::shownRange(shortLead[1], shortLead, curve, atTheEnd);
    CHECK(shown.headUntil == 60 && shown.tailFrom == 60);
    // An onset in the middle of a note has no square.
    std::vector<Note> middle{Note(30, 70, 55.0f)};
    shown = fry::shownRange(middle[0], middle, curve, asItStarts);
    CHECK(shown.headUntil == 30 && shown.tailFrom == 70);
    // Marked by hand: where the user put them.
    middle[0].setKeptRange(36, 66);
    shown = fry::shownRange(middle[0], middle, curve, asItStarts);
    CHECK(shown.headUntil == 36 && shown.tailFrom == 66);
  }
}

// The curve the vocoder sings after an onset kept as recorded, stretched
// 1.40x: the frame the voice "arrives" at is still part way up from the fry
// ("bo" and "wo" of 六等星, 78.55 and 79.88 s). The voice's pitch is where
// the curve stops climbing.
void theVoicesPitchIsWhereTheCurveStopsClimbing()
{
  // "bo": from frame 3 (331.8), the voice is 359.6.
  const std::vector<float> bo{177.5f, 201.5f, 269.8f, 331.8f, 359.6f, 358.8f, 359.0f, 360.5f, 362.8f};
  CHECK(fry::climbedTo(bo, 3, 8) == 4);
  // "wo": from frame 2 (269.7), settled at 286.8.
  const std::vector<float> wo{176.8f, 226.4f, 269.7f, 277.9f, 283.6f, 286.8f, 287.2f, 287.0f};
  CHECK(fry::climbedTo(wo, 2, 7) == 5);
  // Already there: stays.
  CHECK(fry::climbedTo(bo, 4, 8) == 4);
  // A voice that goes down or holds: stays.
  const std::vector<float> down{300.0f, 298.0f, 296.0f};
  CHECK(fry::climbedTo(down, 0, 2) == 0);
  // Not past `most`, an unvoiced frame, or the end.
  CHECK(fry::climbedTo(wo, 2, 3) == 3);
  const std::vector<float> gap{200.0f, 250.0f, 0.0f, 300.0f};
  CHECK(fry::climbedTo(gap, 0, 3) == 1);
  const std::vector<float> rising{200.0f, 250.0f, 300.0f};
  CHECK(fry::climbedTo(rising, 0, 9) == 2);
  // Before the fry: "bo" falls from frame 3 (465.4), the last before the
  // kept frames is 4 (439.1); "wo" from frame 4 (308.5), the voice's own
  // slower fall before it left as it is.
  const std::vector<float> intoBo{476.6f, 474.9f, 471.1f, 465.4f, 439.1f, 348.3f};
  CHECK(fry::fellFrom(intoBo, 4, 0) == 3);
  const std::vector<float> intoWo{323.2f, 321.3f, 318.4f, 314.1f, 308.5f, 293.0f, 264.9f};
  CHECK(fry::fellFrom(intoWo, 5, 0) == 4);
  // Not before `least`, an unvoiced frame or the start; a voice that holds stays.
  CHECK(fry::fellFrom(intoWo, 5, 5) == 5);
  const std::vector<float> afterGap{300.0f, 0.0f, 280.0f, 250.0f};
  CHECK(fry::fellFrom(afterGap, 3, 0) == 2);
  CHECK(fry::fellFrom(intoBo, 1, 0) == 1);
  const std::vector<float> falling{300.0f, 250.0f, 200.0f};
  CHECK(fry::fellFrom(falling, 2, 0) == 0);
}

int main()
{
  theVoicesPitchIsWhereTheCurveStopsClimbing();
  theEndOfAPhraseIsFound();
  aFramePartWayDoesNotHideIt();
  aDropTheVoiceComesBackFromIsNot();
  aLeapDownIsNot();
  whatFollowsDecides();
  autoPicksByTheNote();
  theStartOfAWordIsFound();
  theVoiceCatchingFirstIsKept();
  fryBetweenTwoWords();
  aLeapUpIsNot();
  autoKeepsTheOnset();
  theVoiceArrivesWithTheSungCurve();
  theUsersChoiceOfKeptFry();
  stretchesKeptByHand();
  std::printf("FryDetectorTests passed\n");
  return 0;
}
