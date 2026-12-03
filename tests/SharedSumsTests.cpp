// 2026-12-03 (zooming a song of four leads: a third of the other leads'
// layer was each note summing the squares of its own stretch of the
// recording again, at every step): the squares of a recording are summed a
// block at a time once, and every note takes its windows from that
// (VisualWaveformEnvelope::BlockSums). The envelope is the one each note
// worked out for itself, rounding aside; a recording that changes under the
// sums - a render written into it, another loaded at the same address - is
// summed afresh; notes with a gain region or curve are worked out sample by
// sample as before; and the real PianoRollComponent draws the same picture
// with the sums shared and without, pixel by pixel (the differences are
// counted and printed: how many, how far apart, where).
#include "../Source/UI/PianoRoll/VisualWaveformEnvelope.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/UI/Theme.h"
#include "TestAssert.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <random>
#include <vector>

namespace
{
using namespace VisualWaveformEnvelope;

constexpr double kRate = 44100.0;

// 40 s of phrases (a tone with overtones, swelling and fading), breaths of
// noise and silences between; not a whole number of blocks long.
std::vector<float> aSong(unsigned seed, int total = 44100 * 40 + 37)
{
  std::vector<float> song(static_cast<size_t>(total), 0.0f);
  std::mt19937 random(seed);
  std::uniform_real_distribution<float> unit(0.0f, 1.0f);
  for (int at = 0; at < total;)
  {
    const int length = static_cast<int>(kRate * (0.2 + 2.5 * unit(random)));
    const float level = 0.05f + 0.9f * unit(random);
    const float hz = 120.0f + 700.0f * unit(random);
    const bool breath = unit(random) < 0.25f;
    for (int i = 0; i < length && at + i < total; ++i)
    {
      const float shape = std::sin(3.14159265f * static_cast<float>(i) / static_cast<float>(length));
      const float t = static_cast<float>(i) / static_cast<float>(kRate);
      const float tone = breath ? (unit(random) * 2.0f - 1.0f) * 0.3f
                                : 0.7f * std::sin(6.2831853f * hz * t) +
                                      0.3f * std::sin(6.2831853f * 2.0f * hz * t);
      song[static_cast<size_t>(at + i)] = level * shape * tone;
    }
    at += length + static_cast<int>(kRate * 0.6 * unit(random));
  }
  return song;
}

float largestDifference(const std::vector<float> &a, const std::vector<float> &b)
{
  CHECK(a.size() == b.size());
  float worst = 0.0f;
  for (size_t i = 0; i < a.size(); ++i)
    worst = std::max(worst, std::abs(a[i] - b[i]));
  return worst;
}

bool theVerySame(const std::vector<float> &a, const std::vector<float> &b)
{
  return a.size() == b.size() &&
         (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0);
}

// 1. Every kind of call the views make: the envelope from the recording's
//    sums is the one the note summed for itself, to the seventh decimal, and
//    the recording was summed once for all of them.
void theSameEnvelopeFromTheSharedSums()
{
  const auto song = aSong(7);
  const int total = static_cast<int>(song.size());
  constexpr int kBlock = BlockSums::kSize;
  CHECK(total % kBlock != 0);
  std::mt19937 random(5);
  std::uniform_real_distribution<float> unit(0.0f, 1.0f);
  BlockSums sums;
  float worst = 0.0f;
  int cases = 0;
  const auto compare = [&](int start, int end, int points, float width, float pps, float gain)
  {
    const auto own = build(song.data(), total, start, end, points, width, kRate, pps, true, gain);
    const auto shared = build(song.data(), total, start, end, points, width, kRate, pps, true,
                              gain, {}, nullptr, &sums);
    worst = std::max(worst, largestDifference(own, shared));
    ++cases;
  };
  for (const float pps : {5.7f, 20.0f, 100.0f, 700.0f, 3000.0f, 20000.0f})
    for (int note = 0; note < 60; ++note)
    {
      const int start = static_cast<int>(unit(random) * static_cast<float>(total - 1));
      const int length = 1 + static_cast<int>(unit(random) * kRate * 3.0);
      const float width = static_cast<float>(length / kRate) * pps;
      const int points = std::max(2, std::min(2048, static_cast<int>(std::ceil(width * 2.0f)) + 1));
      compare(start, start + length, points, width, pps, 1.0f);
    }
  // The recording's two ends, past its end, its last few samples (no whole
  // block there), one sample, all of it; a gain on the whole note.
  compare(0, 5000, 50, 20.0f, 100.0f, 1.0f);
  compare(total - 3000, total + 4000, 64, 12.0f, 50.0f, 1.0f);
  compare(total - 20, total, 4, 2.0f, 4000.0f, 1.0f);
  compare(total - 1, total, 2, 1.0f, 5.7f, 1.0f);
  compare(0, total, 2048, 1400.0f, 1400.0f / 40.0f, 1.0f);
  compare(1, 2, 2, 0.5f, 5.7f, 1.0f);
  compare(63, 65, 2, 3.0f, 60000.0f, 1.0f);
  compare(10000, 120000, 300, 150.0f, 60.0f, 0.3f);
  compare(10000, 120000, 300, 150.0f, 60.0f, 2.5f);
  std::printf("shared sums: %d envelopes, largest difference %.2e, the recording summed %d time(s)\n",
              cases, static_cast<double>(worst), sums.timesSummed());
  CHECK(cases == 369);
  CHECK(worst < 2.0e-6f);
  CHECK(sums.timesSummed() == 1);
  CHECK(sums.blocks() == total / kBlock);

  // The sums themselves: each block's squares, and the running total.
  for (const int block : {0, 1, 777, total / kBlock - 1})
  {
    double squares = 0.0;
    for (int s = block * kBlock; s < (block + 1) * kBlock; ++s)
      squares += static_cast<double>(song[static_cast<size_t>(s)]) * song[static_cast<size_t>(s)];
    CHECK(std::abs(sums.between(block, block + 1) - squares) <= 1.0e-6 * std::max(1.0, squares));
  }
  double all = 0.0;
  for (int s = 0; s < (total / kBlock) * kBlock; ++s)
    all += static_cast<double>(song[static_cast<size_t>(s)]) * song[static_cast<size_t>(s)];
  CHECK(std::abs(sums.between(0, sums.blocks()) - all) <= 1.0e-6 * all);
}

// 2. A gain region or a gain curve: worked out sample by sample, exactly as
//    without the sums - they are not asked at all.
void gainsAreWorkedOutAsBefore()
{
  const auto song = aSong(9);
  const int total = static_cast<int>(song.size());
  GainCurve curve;
  curve.startSample = 3000;
  curve.curveRate = 44100;
  curve.waveformRate = 44100;
  curve.gains.resize(200000);
  for (size_t i = 0; i < curve.gains.size(); ++i)
    curve.gains[i] = 0.5f + 0.5f * std::sin(static_cast<float>(i) * 1.0e-4f);
  GainCurve halfRate = curve;
  halfRate.curveRate = 22050;
  BlockSums sums;
  const auto same = [&](float gain, const std::vector<GainRegion> &regions, const GainCurve *gains)
  {
    const auto own = build(song.data(), total, 1000, 150000, 900, 450.0f, kRate, 130.0f, true,
                           gain, regions, gains);
    const auto shared = build(song.data(), total, 1000, 150000, 900, 450.0f, kRate, 130.0f, true,
                              gain, regions, gains, &sums);
    return theVerySame(own, shared);
  };
  CHECK(same(1.0f, {{20000, 50000, 2.5f}}, nullptr));
  CHECK(same(1.0f, {}, &curve));
  CHECK(same(0.8f, {{0, 9000, 0.0f}}, &halfRate));
  CHECK(sums.timesSummed() == 0); // never asked
  // And the gain does show: not the envelope of the plain note.
  const auto plain = build(song.data(), total, 1000, 150000, 900, 450.0f, kRate, 130.0f, true,
                           1.0f, {}, nullptr, &sums);
  const auto curved = build(song.data(), total, 1000, 150000, 900, 450.0f, kRate, 130.0f, true,
                            1.0f, {}, &curve, &sums);
  CHECK(largestDifference(plain, curved) > 0.01f);
  CHECK(sums.timesSummed() == 1);
}

// 3. The recording changes under the sums: found on the next call that uses
//    the changed stretch, and summed afresh.
void aChangedRecordingIsSummedAfresh()
{
  auto song = aSong(11);
  const int total = static_cast<int>(song.size());
  BlockSums sums;
  const int start = 200000, end = 290000; // a note of 2 s
  const auto draw = [&](BlockSums *with)
  {
    return build(song.data(), total, start, end, 400, 200.0f, kRate, 100.0f, true, 1.0f, {},
                 nullptr, with);
  };
  // Unchanged: summed once however often it is drawn.
  const auto first = draw(&sums);
  for (int i = 0; i < 50; ++i)
    CHECK(theVerySame(draw(&sums), first));
  CHECK(sums.timesSummed() == 1);

  // A render writes a stretch of the composite in place - as short as
  // kProbe blocks less one block plus a sample (497 samples, 11 ms),
  // anywhere in the note: at every offset it is found, and the envelope is
  // the changed recording's.
  const int shortest = (BlockSums::kProbe - 1) * BlockSums::kSize + 1;
  int found = 0, tried = 0;
  for (int offset = 0; offset + shortest <= end - start; offset += 331)
  {
    const int before = sums.timesSummed();
    for (int s = start + offset; s < start + offset + shortest; ++s)
      song[static_cast<size_t>(s)] = 0.6f * std::sin(static_cast<float>(s) * 0.05f) + 0.01f;
    const auto shared = draw(&sums);
    const auto own = draw(nullptr);
    CHECK(largestDifference(shared, own) < 2.0e-6f);
    found += sums.timesSummed() == before + 1 ? 1 : 0;
    ++tried;
    for (int s = start + offset; s < start + offset + shortest; ++s)
      song[static_cast<size_t>(s)] *= 0.25f; // and again, an undo of a gain edit
    CHECK(largestDifference(draw(&sums), draw(nullptr)) < 2.0e-6f);
    CHECK(sums.timesSummed() == before + 2);
  }
  std::printf("a change of %d samples in place: found at %d of %d offsets\n", shortest, found, tried);
  CHECK(tried > 250 && found == tried);

  // In the stretch the window reaches before the note and after it, too.
  for (const int at : {start - 200, end + 100})
  {
    const int before = sums.timesSummed();
    for (int s = at - 300; s < at + 300; ++s)
      song[static_cast<size_t>(s)] = 0.9f;
    CHECK(largestDifference(draw(&sums), draw(nullptr)) < 2.0e-6f);
    CHECK(sums.timesSummed() == before + 1);
  }

  // A change elsewhere in the recording is none of this note's business: it
  // is found by the note drawn there.
  {
    const int before = sums.timesSummed();
    for (int s = 900000; s < 950000; ++s)
      song[static_cast<size_t>(s)] = 0.3f;
    CHECK(theVerySame(draw(&sums), draw(&sums)));
    CHECK(sums.timesSummed() == before);
    const auto there = build(song.data(), total, 890000, 960000, 300, 150.0f, kRate, 100.0f,
                             true, 1.0f, {}, nullptr, &sums);
    const auto own = build(song.data(), total, 890000, 960000, 300, 150.0f, kRate, 100.0f);
    CHECK(largestDifference(there, own) < 2.0e-6f);
    CHECK(sums.timesSummed() == before + 1);
  }

  // The stretch's last block is looked at whatever the probes' spacing: a
  // change that reaches into the stretch's end by one block alone (a render
  // of what comes after, beginning in this note's window) is found.
  {
    BlockSums ends;
    ends.prepare(song.data(), total);
    const int from = 1000, to = from + 5 * BlockSums::kProbe + 7; // the last block is no probe's
    CHECK(ends.holds(song.data(), from, to));
    const size_t last = static_cast<size_t>(to - 1) * BlockSums::kSize;
    const float was = song[last + 3];
    song[last + 3] = was + 0.25f;
    CHECK(!ends.holds(song.data(), from, to));
    CHECK(ends.holds(song.data(), from, to - 1)); // not this stretch's
    song[last + 3] = was;
    CHECK(ends.holds(song.data(), from, to));
    // And the block after the stretch is none of its business.
    song[last + BlockSums::kSize + 3] += 0.25f;
    CHECK(ends.holds(song.data(), from, to));
    song[last + BlockSums::kSize + 3] -= 0.25f;
  }

  // The whole recording replaced at the same address and length (a project
  // loaded where the last one was; makeCopyOf into the composite).
  {
    const int before = sums.timesSummed();
    const auto other = aSong(12);
    std::copy(other.begin(), other.end(), song.begin());
    CHECK(largestDifference(draw(&sums), draw(nullptr)) < 2.0e-6f);
    CHECK(sums.timesSummed() == before + 1);
  }

  // Another length at the same address; other samples altogether.
  {
    const int before = sums.timesSummed();
    const auto shorter = build(song.data(), total - 5000, start, end, 400, 200.0f, kRate, 100.0f,
                               true, 1.0f, {}, nullptr, &sums);
    CHECK(sums.timesSummed() == before + 1 && sums.blocks() == (total - 5000) / BlockSums::kSize);
    CHECK(largestDifference(shorter, draw(nullptr)) < 2.0e-6f);
    const auto other = aSong(13);
    const auto theirs = build(other.data(), total, start, end, 400, 200.0f, kRate, 100.0f, true,
                              1.0f, {}, nullptr, &sums);
    const auto own = build(other.data(), total, start, end, 400, 200.0f, kRate, 100.0f);
    CHECK(sums.timesSummed() == before + 2 && sums.samples() == other.data());
    CHECK(largestDifference(theirs, own) < 2.0e-6f);
  }

  // What is not a number stays what it was: not summed again at every call.
  {
    BlockSums odd;
    auto broken = aSong(14);
    broken[250000] = std::numeric_limits<float>::quiet_NaN();
    const auto drawBroken = [&]
    {
      return build(broken.data(), total, 249000, 252000, 30, 15.0f, kRate, 100.0f, true, 1.0f,
                   {}, nullptr, &odd);
    };
    (void)drawBroken();
    (void)drawBroken();
    (void)drawBroken();
    CHECK(odd.timesSummed() == 1);
  }
}

// 4. A change shorter than the probes' spacing can go unseen (between two
//    blocks looked at): what changes a recording by that little - the
//    recording repaired outside the App and the project opened again - comes
//    with another project, and the view lets every recording's sums go.
void anotherProjectLetsTheSumsGo()
{
  auto song = aSong(21);
  const int total = static_cast<int>(song.size());
  auto &store = sharedSums();
  store.clear();
  constexpr int kBlock = BlockSums::kSize;
  const int start = kBlock * BlockSums::kProbe * 400, end = start + kBlock * BlockSums::kProbe * 90;
  const auto draw = [&](bool shared)
  {
    return build(song.data(), total, start, end, 400, 200.0f, kRate, 100.0f, true, 1.0f, {},
                 nullptr, shared ? &store.of(song.data(), total) : nullptr);
  };
  const auto before = draw(true);
  // A click of 20 samples in blocks the probes pass over.
  const int quietBlock = start / kBlock + 3;
  for (int s = quietBlock * kBlock + 2; s < quietBlock * kBlock + 22; ++s)
    song[static_cast<size_t>(s)] = 1.0f;
  const auto unseen = draw(true);
  CHECK(theVerySame(unseen, before)); // the limit of the probes, stated
  CHECK(largestDifference(unseen, draw(false)) > 1.0e-4f);

  Project project, other;
  PitchUndoManager history;
  PianoRollComponent roll;
  roll.setSize(600, 300);
  CHECK(store.recordings() == 1);
  roll.setProject(&project);
  CHECK(store.recordings() == 0);
  CHECK(largestDifference(draw(true), draw(false)) < 2.0e-6f);
  CHECK(store.recordings() == 1);
  // The other regions and leads replaced: the same.
  roll.setRegionPreviews(nullptr);
  CHECK(store.recordings() == 0);
  roll.setProject(nullptr);

  // One set of sums for each recording, 16 of them at the most, the one
  // used last kept longest.
  store.clear();
  std::vector<std::vector<float>> songs;
  for (unsigned i = 0; i < 17; ++i)
    songs.push_back(aSong(30 + i, 44100 * 2 + static_cast<int>(i)));
  for (int i = 0; i < 16; ++i)
    (void)store.of(songs[static_cast<size_t>(i)].data(), static_cast<int>(songs[static_cast<size_t>(i)].size()));
  CHECK(store.recordings() == 16);
  auto &firstOnes = store.of(songs[0].data(), static_cast<int>(songs[0].size())); // used again
  CHECK(firstOnes.timesSummed() == 1 && firstOnes.samples() == songs[0].data());
  (void)store.of(songs[16].data(), static_cast<int>(songs[16].size())); // lets songs[1] go
  CHECK(store.recordings() == 16);
  CHECK(store.of(songs[0].data(), static_cast<int>(songs[0].size())).timesSummed() == 1);
  CHECK(store.of(songs[2].data(), static_cast<int>(songs[2].size())).timesSummed() == 1);
  CHECK(store.of(songs[1].data(), static_cast<int>(songs[1].size())).timesSummed() == 1); // afresh, a new one
  CHECK(store.recordings() == 16);
  store.clear();
}

// ---- The real view --------------------------------------------------------

constexpr int kFrames = 20685; // 240 s

// A note every `every` frames from `first`: a voice-like tone (overtones, a
// tremor, some breath in it) swelling and fading, each its own length.
void fillSong(Project &project, unsigned seed, int first, int every, float lowest)
{
  auto &audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.melSpectrogram.resize(kFrames);
  audio.f0.assign(kFrames, 0.0f);
  audio.voicedMask.assign(kFrames, false);
  audio.warpMap.setLength(static_cast<double>(kFrames));
  audio.waveform.setSize(1, kFrames * HOP_SIZE);
  audio.waveform.clear();
  auto *samples = audio.waveform.getWritePointer(0);
  std::mt19937 random(seed);
  for (int start = first; start + every < kFrames; start += every)
  {
    const int frames = 8 + static_cast<int>(random() % static_cast<unsigned>(every - 10));
    const float midi = lowest + static_cast<float>(random() % 12);
    project.addNote(Note(start, start + frames, midi));
    for (int frame = start; frame < start + frames; ++frame)
    {
      audio.f0[static_cast<size_t>(frame)] =
          midiToFreq(midi + 0.4f * std::sin(static_cast<float>(frame) * 0.4f));
      audio.voicedMask[static_cast<size_t>(frame)] = true;
    }
    const int from = start * HOP_SIZE;
    const int to = (start + frames) * HOP_SIZE;
    const float hz = midiToFreq(midi);
    const float level = 0.05f + 0.85f * static_cast<float>(random() % 100) / 100.0f;
    for (int s = from; s < to; ++s)
    {
      const float along = static_cast<float>(s - from) / static_cast<float>(to - from);
      const float shape = std::sin(3.14159265f * along) * (0.8f + 0.2f * std::sin(40.0f * along));
      const float t = static_cast<float>(s) / static_cast<float>(SAMPLE_RATE);
      const float noise = static_cast<float>(random() % 2001) / 1000.0f - 1.0f;
      samples[s] = level * shape *
                   (0.6f * std::sin(6.2831853f * hz * t) + 0.25f * std::sin(6.2831853f * 2.0f * hz * t) +
                    0.1f * std::sin(6.2831853f * 3.0f * hz * t) + 0.05f * noise);
    }
  }
  audio.rawF0 = audio.f0;
  audio.denseF0 = audio.f0;
  audio.originalWaveform = audio.waveform;
}

struct Leads
{
  std::vector<std::unique_ptr<Project>> projects;
  MainViewRegionPreviewList previews;
};

// Three other leads, pinned as the standalone shows them.
Leads otherLeads()
{
  Leads leads;
  auto list = std::make_shared<std::vector<MainViewRegionPreview>>();
  const juce::Colour colours[] = {juce::Colours::orange, juce::Colours::cyan,
                                  juce::Colours::magenta};
  for (int i = 0; i < 3; ++i)
  {
    auto project = std::make_unique<Project>();
    fillSong(*project, 11u + static_cast<unsigned>(i), 120 + 17 * i, 70 + 9 * i,
             50.0f + 6.0f * static_cast<float>(i));
    if (i == 0)
      for (size_t n = 0; n < project->getNotes().size(); n += 3)
        project->getNotes()[n].setSynthEngine(Note::SynthEngine::RubberBand);
    MainViewRegionPreview preview;
    preview.key = juce::String(i);
    preview.pinned = true;
    preview.hasContent = true;
    preview.startSeconds = 0.0;
    preview.endSeconds = project->getAudioData().getDuration();
    preview.outlineColour = colours[i];
    preview.project = std::shared_ptr<Project>(project.get(), [](Project *) {});
    list->push_back(std::move(preview));
    leads.projects.push_back(std::move(project));
  }
  leads.previews = list;
  return leads;
}

juce::Image shot(PianoRollComponent &roll)
{
  return roll.createComponentSnapshot(roll.getLocalBounds(), true, 2.0f); // a Retina screen's
}

struct Difference
{
  int pixels = 0;
  int beyond = 0; // of them, more than a level apart
  int most = 0; // the largest difference of a colour channel, of 255
  int left = 1 << 30, right = -1, top = 1 << 30, bottom = -1;
};

Difference compare(const juce::Image &a, const juce::Image &b)
{
  Difference d;
  CHECK(a.getWidth() == b.getWidth() && a.getHeight() == b.getHeight());
  for (int y = 0; y < a.getHeight(); ++y)
    for (int x = 0; x < a.getWidth(); ++x)
    {
      const auto p = a.getPixelAt(x, y), q = b.getPixelAt(x, y);
      if (p == q)
        continue;
      const int apart = std::max({std::abs(p.getRed() - q.getRed()),
                                  std::abs(p.getGreen() - q.getGreen()),
                                  std::abs(p.getBlue() - q.getBlue()),
                                  std::abs(p.getAlpha() - q.getAlpha())});
      d.most = std::max(d.most, apart);
      d.beyond += apart > 1 ? 1 : 0;
      ++d.pixels;
      d.left = std::min(d.left, x);
      d.right = std::max(d.right, x);
      d.top = std::min(d.top, y);
      d.bottom = std::max(d.bottom, y);
    }
  return d;
}

juce::MouseEvent pointerAt(PianoRollComponent &roll, juce::Point<float> at)
{
  const auto now = juce::Time::getCurrentTime();
  return {juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys(),
          juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
          &roll, &roll, now, at, now, 0, false};
}

// The picture with each note summing for itself, then from the shared sums;
// every cached layer drawn again for each.
struct Pair
{
  juce::Image own, shared;
};

Pair bothWays(PianoRollComponent &roll, const Leads &leads)
{
  const auto drawAfresh = [&]
  {
    // Another list of the same leads: the other leads' layer is drawn again
    // (it is kept for as long as the list is the same one), the sums let go.
    roll.setRegionPreviews(std::make_shared<std::vector<MainViewRegionPreview>>(*leads.previews));
    roll.invalidateWaveformCache();
    return shot(roll);
  };
  Pair pair;
  sharing() = false;
  pair.own = drawAfresh();
  sharing() = true;
  pair.shared = drawAfresh();
  return pair;
}

// 5. Four leads in the real view, from the whole song in view to one note
//    filling it: the same picture, pixel by pixel. What differs is printed
//    (and saved where SHARED_SUMS_SHOTS names a folder).
void theSamePicture()
{
  Project project;
  fillSong(project, 3u, 100, 60, 57.0f);
  PitchUndoManager history;
  PianoRollComponent roll;
  roll.setSize(1400, 700);
  CoordinateMapper::setMinPixelsPerSecond(1.0f); // the standalone's
  roll.setProject(&project);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(false);
  roll.setEditMode(EditMode::Select);
  auto leads = otherLeads();
  roll.setPinnedPreviewsOutsideTrackView(true);
  roll.setRegionPreviews(leads.previews);
  roll.centerOnPitchRange(50.0f, 75.0f);
  const char *folder = std::getenv("SHARED_SUMS_SHOTS");

  int pictures = 0, differing = 0, pixels = 0, most = 0, beyond = 0, beyondIn = 0, bodies = 0;
  long long compared = 0;
  const auto look = [&](const char *what)
  {
    const auto pair = bothWays(roll, leads);
    const auto d = compare(pair.own, pair.shared);
    ++pictures;
    compared += static_cast<long long>(pair.own.getWidth()) * pair.own.getHeight();
    if (d.pixels > 0)
    {
      ++differing;
      pixels += d.pixels;
      most = std::max(most, d.most);
      beyond += d.beyond;
      beyondIn += d.beyond > 0 ? 1 : 0;
      bodies += d.pixels > 200 ? 1 : 0;
      std::printf("  %s, %.1f points a second, scroll %.1f: %d pixels differ, by %d of 255 at the most, "
                  "within x %d..%d, y %d..%d (of %d x %d)\n",
                  what, static_cast<double>(roll.getPixelsPerSecond()), roll.getScrollX(), d.pixels,
                  d.most, d.left, d.right, d.top, d.bottom, pair.own.getWidth(), pair.own.getHeight());
      if (d.most > 1)
      {
        int listed = 0;
        for (int y = d.top; y <= d.bottom; ++y)
          for (int x = d.left; x <= d.right; ++x)
          {
            const auto p = pair.own.getPixelAt(x, y), q = pair.shared.getPixelAt(x, y);
            const int apart = std::max({std::abs(p.getRed() - q.getRed()), std::abs(p.getGreen() - q.getGreen()),
                                        std::abs(p.getBlue() - q.getBlue())});
            if (apart > 1 && listed++ < 60)
              std::printf("    (%d, %d): %s -> %s\n", x, y, p.toString().toRawUTF8(), q.toString().toRawUTF8());
          }
        std::printf("    %d pixels more than a level apart\n", listed);
      }
      if (d.pixels > 50)
      {
        // Where they are, and what colours.
        int shown = 0;
        for (int y = d.top; y <= d.bottom; ++y)
        {
          int inRow = 0, first = -1, last = -1;
          for (int x = d.left; x <= d.right; ++x)
            if (pair.own.getPixelAt(x, y) != pair.shared.getPixelAt(x, y))
            {
              ++inRow;
              if (first < 0) first = x;
              last = x;
            }
          if (inRow > 0 && shown++ < 400 && (shown % 20 == 1))
          {
            const auto p = pair.own.getPixelAt(first, y), q = pair.shared.getPixelAt(first, y);
            std::printf("    row %d: %d pixels, x %d..%d; at x %d %s -> %s\n", y, inRow, first, last,
                        first, p.toString().toRawUTF8(), q.toString().toRawUTF8());
          }
        }
      }
      if (folder != nullptr)
      {
        const auto base = juce::File(folder).getChildFile(
            juce::String(pictures).paddedLeft('0', 2) + "_" + juce::String(what).replaceCharacter(' ', '_'));
        juce::PNGImageFormat png;
        for (const auto &[name, image] : {std::pair<const char *, const juce::Image *>{"_own.png", &pair.own},
                                          {"_shared.png", &pair.shared}})
        {
          juce::FileOutputStream out(juce::File(base.getFullPathName() + name));
          out.setPosition(0);
          out.truncate();
          png.writeImageToStream(*image, out);
        }
      }
    }
  };

  roll.zoomToFullLength();
  CHECK(roll.getPixelsPerSecond() < 6.0f);
  look("the whole song");
  // The steps of a zoom, as the wheel takes them, and scrolled along.
  for (const float pps : {8.0f, 13.0f, 21.0f, 34.0f, 55.0f, 100.0f, 162.0f, 263.0f, 426.0f,
                          690.0f, 1118.0f, 1811.0f, 2933.0f})
  {
    roll.setPixelsPerSecond(pps);
    for (const double seconds : {0.0, 37.3, 121.9})
    {
      roll.setScrollX(seconds * pps);
      look("zoomed");
    }
  }
  // A note hovered (its shadow is laid out from the envelope's height).
  roll.setPixelsPerSecond(200.0f);
  roll.setScrollX(30.0 * 200.0);
  const auto centres = roll.noteCentresInView();
  CHECK(centres.size() >= 2);
  roll.mouseMove(pointerAt(roll, centres[1]));
  CHECK(roll.getHoveredNote() != nullptr);
  look("a note hovered");
  roll.mouseExit(pointerAt(roll, {0.0f, 0.0f}));

  std::printf("the real view: %d pictures (%lld pixels), %d differ: %d pixels, by %d of 255 at the most; "
              "%d pixels more than a level apart, in %d picture(s); %d picture(s) with a whole body a level apart\n",
              pictures, compared, differing, pixels, most, beyond, beyondIn, bodies);
  // The sums were shared: one per recording drawn.
  std::printf("recordings summed: %zu\n", sharedSums().recordings());
  CHECK(sharedSums().recordings() == 4);
  // Rounding in the seventh decimal, and what it tips over. Nearly all of
  // it is an edge pixel a level apart, a handful a picture. In 3 of these
  // 41 pictures a whole body is a level apart in one channel: its gradient's
  // table has 3 entries for each pixel of its height, truncated
  // (juce::ColourGradient::createLookupTable), and the height sat on a whole
  // number. Once a joint of a dashed outline is drawn another way, 17 pixels
  // by up to 17 levels: where the envelope leaves its ceiling of 1 one of
  // the two has the next point at 1 exactly and the other a seventh decimal
  // under it, and the stroker joins level segments differently.
  CHECK(pictures == 41);
  CHECK(pixels <= 40000);
  CHECK(beyond <= 40 && beyondIn <= 2 && most <= 24);
  // (3 with the bodies drawn one by one. From their one picture -
  // BodyLayer.h, 2026-12-03 - 5: measured that day, 3 again with the
  // pictures filled by JUCE's renderer, the other numbers as they were.)
  CHECK(bodies <= 5);

  // A render written into the lead's composite in place, with no word to the
  // view: the next picture is the changed recording's, as with each note
  // summing for itself.
  {
    roll.setPixelsPerSecond(100.0f);
    roll.setScrollX(20.0 * 100.0);
    const auto before = shot(roll);
    auto *samples = project.getAudioData().waveform.getWritePointer(0);
    const int from = static_cast<int>(22.0 * SAMPLE_RATE), to = static_cast<int>(26.0 * SAMPLE_RATE);
    for (int s = from; s < to; ++s)
      samples[s] *= 0.3f;
    const auto shared = shot(roll);
    sharing() = false;
    const auto own = shot(roll);
    sharing() = true;
    const auto changed = compare(before, shared);
    const auto d = compare(own, shared);
    std::printf("a stretch rewritten in place: %d pixels changed; shared against own: %d pixels, by %d\n",
                changed.pixels, d.pixels, d.most);
    CHECK(changed.pixels > 2000);
    CHECK(d.beyond <= 20 && d.pixels <= 400);
  }

  // The cost of the envelopes at a zoom step: every note in view worked out
  // once (printed; a busy machine proves nothing either way).
  {
    const auto &notes = project.getNotes();
    const auto &audio = project.getAudioData();
    const float *samples = audio.waveform.getReadPointer(0);
    const int total = audio.waveform.getNumSamples();
    for (const float pps : {5.7f, 30.0f, 120.0f, 600.0f})
    {
      const auto time = [&](bool shared)
      {
        BlockSums sums;
        sums.prepare(samples, total);
        const auto began = std::chrono::steady_clock::now();
        float sink = 0.0f;
        for (int repeat = 0; repeat < 20; ++repeat)
          for (const auto &note : notes)
          {
            const int start = static_cast<int>(framesToSeconds(note.getStartFrame()) * SAMPLE_RATE);
            const int end = static_cast<int>(framesToSeconds(note.getEndFrame()) * SAMPLE_RATE);
            const float width = static_cast<float>(end - start) / static_cast<float>(SAMPLE_RATE) * pps;
            if (width <= 2.0f)
              continue;
            const int points = std::max(2, std::min(2048, static_cast<int>(std::ceil(width * 2.0f)) + 1));
            const auto values = build(samples, total, start, end, points, width, SAMPLE_RATE, pps, true,
                                      1.0f, {}, nullptr, shared ? &sums : nullptr);
            sink += values.front();
          }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
        return std::make_pair(ms / 20.0, sink);
      };
      const auto own = time(false);
      const auto shared = time(true);
      std::printf("  %zu notes' envelopes at %.1f points a second: %.3f ms each summing its own, %.3f ms shared\n",
                  notes.size(), static_cast<double>(pps), own.first, shared.first);
    }
  }
  roll.setRegionPreviews(nullptr);
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  theSameEnvelopeFromTheSharedSums();
  gainsAreWorkedOutAsBefore();
  aChangedRecordingIsSummedAfresh();
  anotherProjectLetsTheSumsGo();
  theSamePicture();
  std::printf("SharedSumsTests: all passed\n");
  return 0;
}
