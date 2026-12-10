// Spec Q5: playback is the recording at its own rate and channel count, with
// only the edited ranges replaced (SourceAudio.h).
#include "TestAssert.h"

#include "../Source/Audio/RecordingChange.h"
#include "../Source/Audio/SourceAudio.h"
#include "../Source/Audio/Synthesis/SourceKinds.h"
#include "../Source/Audio/Synthesis/WarpedSource.h"
#include "../Source/Audio/ProjectGain.h"
#include "../Source/Audio/WarpLayer.h"
#include "../Source/Audio/WarpMap.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/Utils/AudioResampler.h"
#include "../Source/Utils/Constants.h"

#include <cmath>
#include <cstring>
#include <cstdio>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr int kSourceRate = 48000;

// A 48 kHz stereo recording whose channels differ, and its 44.1 kHz mono
// analysis copy made the way the loaders make it.
AudioData makeRecording(double seconds)
{
  AudioData audio;
  const int samples = static_cast<int>(seconds * kSourceRate);
  audio.sourceAudio.setSize(2, samples);
  for (int i = 0; i < samples; ++i)
  {
    const double t = static_cast<double>(i) / kSourceRate;
    audio.sourceAudio.setSample(0, i, static_cast<float>(0.4 * std::sin(2 * kPi * 440 * t)));
    audio.sourceAudio.setSample(1, i, static_cast<float>(0.3 * std::sin(2 * kPi * 660 * t)));
  }
  audio.sourceSampleRate = kSourceRate;

  juce::AudioBuffer<float> mono(1, samples);
  for (int i = 0; i < samples; ++i)
    mono.setSample(0, i, 0.5f * (audio.sourceAudio.getSample(0, i) +
                                 audio.sourceAudio.getSample(1, i)));
  audio.originalWaveform = AudioResampler::resample(mono, kSourceRate, SAMPLE_RATE);
  audio.waveform.makeCopyOf(audio.originalWaveform);
  audio.sampleRate = SAMPLE_RATE;
  return audio;
}

double rmsDb(const std::vector<double> &values)
{
  double sum = 0.0;
  for (double v : values)
    sum += v * v;
  return 10.0 * std::log10(sum / std::max<size_t>(1, values.size()) + 1.0e-30);
}

void uneditedAudioIsTheRecordingItself()
{
  auto audio = makeRecording(1.0);
  const auto playback = sourceaudio::build(audio);
  CHECK(playback.sampleRate == kSourceRate);
  CHECK(playback.audio.getNumChannels() == 2);
  CHECK(playback.audio.getNumSamples() == audio.sourceAudio.getNumSamples());
  for (int channel = 0; channel < 2; ++channel)
    for (int i = 0; i < playback.audio.getNumSamples(); ++i)
      CHECK(playback.audio.getSample(channel, i) ==
            audio.sourceAudio.getSample(channel, i));
}

void onlyTheEditedRangeIsReplaced()
{
  auto audio = makeRecording(2.0);
  // The "edit": 0.8 to 1.2 s of the composite becomes an 880 Hz tone.
  const int editStart = static_cast<int>(0.8 * SAMPLE_RATE);
  const int editEnd = static_cast<int>(1.2 * SAMPLE_RATE);
  for (int i = editStart; i < editEnd; ++i)
    audio.waveform.setSample(
        0, i, static_cast<float>(0.25 * std::sin(2 * kPi * 880 * i / SAMPLE_RATE)));

  const auto playback = sourceaudio::build(audio);
  CHECK(playback.sampleRate == kSourceRate);

  const double margin = sourceaudio::kMarginSeconds;
  const int replacedFrom = static_cast<int>((0.8 - margin) * kSourceRate) - 2;
  const int replacedTo = static_cast<int>((1.2 + margin) * kSourceRate) + 2;
  int untouched = 0;
  for (int channel = 0; channel < 2; ++channel)
    for (int i = 0; i < playback.audio.getNumSamples(); ++i)
      if (i < replacedFrom || i >= replacedTo)
      {
        CHECK(playback.audio.getSample(channel, i) ==
              audio.sourceAudio.getSample(channel, i));
        ++untouched;
      }
  CHECK(untouched > 0);

  // The edit comes in and goes out through the fades: no sample steps from
  // the one before by more than the tones themselves do (at most about
  // 0.035), where a switch without a fade jumps by up to 0.65.
  for (int channel = 0; channel < 2; ++channel)
  {
    double biggestStep = 0.0;
    for (int i = 1; i < playback.audio.getNumSamples(); ++i)
      biggestStep = std::max(biggestStep,
                             static_cast<double>(std::abs(playback.audio.getSample(channel, i) -
                                                          playback.audio.getSample(channel, i - 1))));
    std::printf("  channel %d: biggest step %.4f\n", channel, biggestStep);
    CHECK(biggestStep < 0.05);
  }

  // Inside the edit, both channels carry the edit converted to 48 kHz.
  for (int channel = 0; channel < 2; ++channel)
  {
    std::vector<double> error;
    for (int i = static_cast<int>(0.85 * kSourceRate);
         i < static_cast<int>(1.15 * kSourceRate); ++i)
    {
      const double expected = 0.25 * std::sin(2 * kPi * 880 * i / kSourceRate);
      error.push_back(playback.audio.getSample(channel, i) - expected);
    }
    const double errorDb = rmsDb(error) - 20.0 * std::log10(0.25 / std::sqrt(2.0));
    std::printf("  channel %d: edit error %.1f dB\n", channel, errorDb);
    CHECK(errorDb < -60.0);
  }
}

void editedRangesAreWidenedAndJoined()
{
  std::vector<float> reference(1000, 0.0f), composite(1000, 0.0f);
  composite[100] = 1.0f;
  composite[130] = 1.0f; // within `join` of the first: one range
  composite[600] = 1.0f;
  const auto ranges = sourceaudio::editedRanges(composite.data(), 1000,
                                                reference.data(), 1000, 10, 40);
  CHECK(ranges.size() == 2);
  CHECK(ranges[0].first == 90 && ranges[0].second == 141);
  CHECK(ranges[1].first == 590 && ranges[1].second == 611);

  // Float noise is not an edit.
  composite.assign(1000, 0.0f);
  composite[500] = 1.0e-7f;
  CHECK(sourceaudio::editedRanges(composite.data(), 1000, reference.data(),
                                  1000, 10, 40)
            .empty());
}

void warpRendersAtTheRecordingsOwnRate()
{
  // Frame 40 is dragged to 50: 0-40 stretches, 40-80 compresses, and from
  // frame 80 on the recording plays unchanged.
  warp::WarpMap map(400.0);
  const int anchor = map.addAnchorAtDestination(40.0);
  map.addAnchorAtDestination(80.0);
  map.moveAnchor(anchor, 50.0);

  warp::WarpedSourceSettings settings;
  settings.sampleRate = kSourceRate;
  settings.hopSize = static_cast<double>(HOP_SIZE) * kSourceRate / SAMPLE_RATE;
  const int samples = static_cast<int>(std::ceil(400 * settings.hopSize));
  std::vector<float> source(static_cast<size_t>(samples));
  for (int i = 0; i < samples; ++i)
    source[static_cast<size_t>(i)] = static_cast<float>(std::sin(0.05 * i) * 0.5);
  std::vector<float> output(static_cast<size_t>(samples));
  warp::renderWarpedSource(source.data(), samples, map, output.data(), samples,
                           settings);

  // Past the hand-over after the last anchor (at most 0.3 s), the recording
  // plays unchanged, at the same place.
  const int from = static_cast<int>(std::ceil(80 * settings.hopSize)) +
                   static_cast<int>(0.4 * kSourceRate);
  CHECK(from < samples);
  for (int i = from; i < samples; ++i)
    CHECK(output[static_cast<size_t>(i)] == source[static_cast<size_t>(i)]);
}
// The plugin plays the host's audio with differingPieces laid over it. That
// has to be the standalone's playback, sample for sample, at any block size.
void piecesOverTheRecordingAreThePlayback()
{
  auto audio = makeRecording(2.0);
  for (int i = static_cast<int>(0.5 * SAMPLE_RATE);
       i < static_cast<int>(0.7 * SAMPLE_RATE); ++i)
    audio.waveform.setSample(0, i, 0.1f);
  for (int i = static_cast<int>(1.3 * SAMPLE_RATE);
       i < static_cast<int>(1.4 * SAMPLE_RATE); ++i)
    audio.waveform.setSample(0, i, -0.1f);

  // The recording kept apart from the edit, as the plugin keeps it.
  AudioData recording;
  recording.sourceAudio.makeCopyOf(audio.sourceAudio);
  recording.sourceSampleRate = audio.sourceSampleRate;
  const auto expected = sourceaudio::build(audio);
  const auto playback = sourceaudio::build(audio, audio.waveform, recording);
  CHECK(playback.sampleRate == expected.sampleRate);

  const auto pieces = sourceaudio::differingPieces(
      playback.audio, recording.sourceAudio, kSourceRate / 20);
  CHECK(pieces.size() == 2);

  for (int block : {64, 512, 1000})
  {
    juce::AudioBuffer<float> out(2, playback.audio.getNumSamples());
    for (int start = 0; start < out.getNumSamples(); start += block)
    {
      const int n = std::min(block, out.getNumSamples() - start);
      for (int c = 0; c < 2; ++c)
        out.copyFrom(c, start, recording.sourceAudio, c, start, n);
      sourceaudio::overlay(pieces, start, out, start, n);
    }
    for (int c = 0; c < 2; ++c)
      for (int i = 0; i < out.getNumSamples(); ++i)
        CHECK(out.getSample(c, i) == expected.audio.getSample(c, i));
  }

  // Nothing edited: nothing stored.
  auto untouched = makeRecording(1.0);
  CHECK(sourceaudio::differingPieces(sourceaudio::build(untouched).audio,
                                     untouched.sourceAudio, 100)
            .empty());
}

// One stretch, not two: with the recording held at its own rate, the
// reference every edit is blended onto is that stretch converted as the
// analysis copy was made, sample for sample. Stretched on its own from the
// analysis copy it sat at another phase, and the crossfade from an edit back
// to the recording dipped. Without the recording (the plug-in's project) the
// analysis copy is stretched as before.
void theReferenceIsThePlaybackStretch()
{
  auto audio = makeRecording(3.0);
  const int frames = audio.originalWaveform.getNumSamples() / HOP_SIZE;
  warp::WarpMap map(static_cast<double>(frames));
  const int anchor = map.addAnchorAtDestination(40.0);
  map.addAnchorAtDestination(80.0);
  map.moveAnchor(anchor, 50.0);
  audio.warpMap = map;

  warp::rebuildReference(audio);
  CHECK(audio.warpedSourceAudio.getNumSamples() == audio.sourceAudio.getNumSamples());
  const auto converted =
      recordingchange::analysisCopy(audio.warpedSourceAudio, audio.sourceSampleRate);
  CHECK(audio.warpedOriginal.getNumChannels() == audio.originalWaveform.getNumChannels());
  CHECK(audio.warpedOriginal.getNumSamples() == audio.originalWaveform.getNumSamples());
  CHECK(converted.getNumSamples() == audio.warpedOriginal.getNumSamples());
  for (int i = 0; i < converted.getNumSamples(); ++i)
    CHECK(audio.warpedOriginal.getSample(0, i) == converted.getSample(0, i));

  // Nothing edited: playback is the recording as the warp laid it out.
  audio.waveform.makeCopyOf(warp::reference(audio));
  const auto playback = sourceaudio::build(audio);
  for (int channel = 0; channel < 2; ++channel)
    for (int i = 0; i < playback.audio.getNumSamples(); ++i)
      CHECK(playback.audio.getSample(channel, i) ==
            audio.warpedSourceAudio.getSample(channel, i));

  // An edit in the stretched part: 20 ms outside it, where playback hands
  // back to the recording, the two sides are the same audio (they used to
  // differ by the phase of two separate stretches).
  const int editStart = static_cast<int>(0.30 * SAMPLE_RATE);
  const int editEnd = static_cast<int>(0.40 * SAMPLE_RATE);
  for (int i = editStart; i < editEnd; ++i)
    audio.waveform.setSample(0, i, 0.0f);
  const auto edited = sourceaudio::build(audio);
  std::vector<double> difference, level;
  const int from = static_cast<int>((0.40 + 0.002) * kSourceRate);
  const int to = static_cast<int>((0.40 + sourceaudio::kMarginSeconds - 0.001) * kSourceRate);
  for (int i = from; i < to; ++i)
  {
    const double mono = 0.5 * (audio.warpedSourceAudio.getSample(0, i) +
                               audio.warpedSourceAudio.getSample(1, i));
    const double played = 0.5 * (edited.audio.getSample(0, i) + edited.audio.getSample(1, i));
    difference.push_back(played - mono);
    level.push_back(mono);
  }
  const double errorDb = rmsDb(difference) - rmsDb(level);
  std::printf("  margin after an edit in a stretch: %.1f dB off the recording\n", errorDb);
  CHECK(errorDb < -40.0);

  AudioData withoutRecording;
  withoutRecording.originalWaveform.makeCopyOf(audio.originalWaveform);
  withoutRecording.sampleRate = SAMPLE_RATE;
  withoutRecording.warpMap = map;
  warp::rebuildReference(withoutRecording);
  CHECK(withoutRecording.warpedSourceAudio.getNumSamples() == 0);
  CHECK(withoutRecording.warpedOriginal.getNumSamples() ==
        audio.originalWaveform.getNumSamples());
}

// A stretched project saved before the one stretch (format 7 and earlier)
// keeps the reference its edits were rendered onto - the analysis copy
// stretched on its own - until the warp is laid out again, which renders
// every edit anew. The file says which reference it was saved with.
void olderStretchedProjectsKeepTheirReference()
{
  auto audio = makeRecording(3.0);
  const int frames = audio.originalWaveform.getNumSamples() / HOP_SIZE;
  warp::WarpMap map(static_cast<double>(frames));
  const int anchor = map.addAnchorAtDestination(40.0);
  map.addAnchorAtDestination(80.0);
  map.moveAnchor(anchor, 50.0);
  audio.warpMap = map;

  AudioData separate;
  separate.originalWaveform.makeCopyOf(audio.originalWaveform);
  separate.sampleRate = SAMPLE_RATE;
  separate.warpMap = map;
  warp::rebuildReference(separate);

  audio.warpReferenceFromRecording = false;
  warp::rebuildReference(audio);
  CHECK(audio.warpedOriginal.getNumSamples() == separate.warpedOriginal.getNumSamples());
  for (int i = 0; i < audio.warpedOriginal.getNumSamples(); ++i)
    CHECK(audio.warpedOriginal.getSample(0, i) == separate.warpedOriginal.getSample(0, i));

  Project project;
  project.getAudioData() = audio;
  auto json = ProjectSerializer::toJson(project);
  CHECK(static_cast<int>(json.getProperty("formatVersion", 0)) == ProjectSerializer::FORMAT_VERSION);
  CHECK(!static_cast<bool>(json.getProperty("warp", juce::var())
                               .getProperty("referenceFromRecording", true)));
  CHECK(static_cast<int>(json.getProperty("warp", juce::var()).getProperty("stretch", 0)) ==
        ProjectSerializer::STRETCH_RULES);
  Project reopened;
  CHECK(ProjectSerializer::fromJson(reopened, json));
  CHECK(!reopened.getAudioData().warpReferenceFromRecording);
  CHECK(!reopened.getAudioData().warpLayoutPending);

  // Stretched by the rules before these (the breath spliced across its
  // start, 2026-12-08): laid out again as it is opened. Unstretched, nothing
  // to lay out.
  json.getProperty("warp", juce::var()).getDynamicObject()->setProperty(
      "stretch", ProjectSerializer::STRETCH_RULES - 1);
  Project olderRules;
  CHECK(ProjectSerializer::fromJson(olderRules, json));
  CHECK(olderRules.getAudioData().warpLayoutPending);
  {
    Project flat;
    auto flatJson = ProjectSerializer::toJson(flat);
    flatJson.getProperty("warp", juce::var()).getDynamicObject()->setProperty(
        "stretch", ProjectSerializer::STRETCH_RULES - 1);
    Project flatReopened;
    CHECK(ProjectSerializer::fromJson(flatReopened, flatJson));
    CHECK(!flatReopened.getAudioData().warpLayoutPending);

    // Rendered by older rules (SYNTH_RULES, 2026-12-08 "也加版本號"): laid
    // out again as it is opened, stretched or not.
    CHECK(static_cast<int>(flatJson.getProperty("synth", 0)) ==
          ProjectSerializer::SYNTH_RULES);
    flatJson.getDynamicObject()->setProperty("synth", ProjectSerializer::SYNTH_RULES - 1);
    Project flatRenderedBefore;
    CHECK(ProjectSerializer::fromJson(flatRenderedBefore, flatJson));
    CHECK(flatRenderedBefore.getAudioData().warpLayoutPending);
    flatJson.getDynamicObject()->removeProperty("synth");
    Project flatUnstamped;
    CHECK(ProjectSerializer::fromJson(flatUnstamped, flatJson));
    CHECK(flatUnstamped.getAudioData().warpLayoutPending);
  }
  json.getProperty("warp", juce::var()).getDynamicObject()->setProperty(
      "stretch", ProjectSerializer::STRETCH_RULES);

  // A format 8 file was stretched with one setting for everything: stretched,
  // it is laid out again as it is opened (the stretch by kind, WarpedSource.h).
  json.getDynamicObject()->setProperty("formatVersion", 8);
  json.getProperty("warp", juce::var()).getDynamicObject()->removeProperty("stretch");
  Project eight;
  CHECK(ProjectSerializer::fromJson(eight, json));
  CHECK(eight.getAudioData().warpLayoutPending);

  // A format 7 file has no such word: stretched, it was rendered onto the
  // separate stretch; unstretched, its first layout is the one stretch.
  json.getDynamicObject()->setProperty("formatVersion", 7);
  json.getProperty("warp", juce::var()).getDynamicObject()->removeProperty("referenceFromRecording");
  Project older;
  CHECK(ProjectSerializer::fromJson(older, json));
  CHECK(!older.getAudioData().warpReferenceFromRecording);
  Project plain;
  auto plainJson = ProjectSerializer::toJson(plain);
  plainJson.getDynamicObject()->setProperty("formatVersion", 7);
  Project plainReopened;
  CHECK(ProjectSerializer::fromJson(plainReopened, plainJson));
  CHECK(plainReopened.getAudioData().warpReferenceFromRecording);
  CHECK(!plainReopened.getAudioData().warpLayoutPending); // nothing stretched

  // Laid out again, the project is on the one stretch.
  warp::layOut(project);
  CHECK(project.getAudioData().warpReferenceFromRecording);
  const auto &laidOut = project.getAudioData();
  const auto converted =
      recordingchange::analysisCopy(laidOut.warpedSourceAudio, laidOut.sourceSampleRate);
  CHECK(converted.getNumSamples() == laidOut.warpedOriginal.getNumSamples());
  for (int i = 0; i < converted.getNumSamples(); ++i)
    CHECK(laidOut.warpedOriginal.getSample(0, i) == converted.getSample(0, i));
}

// The plug-in keeps the host's audio apart from the project and stretches it
// channel by channel for playback. Its analysis copy is channel 0 converted;
// given that channel at the host's rate, the project's reference is the same
// stretch converted the same way, so an edit hands back to the host's audio
// in phase there too.
void thePluginsReferenceIsTheHostsStretch()
{
  const auto standalone = makeRecording(3.0);
  AudioData recording; // as PluginProcessor::buildPlaybackPieces keeps it
  recording.sourceAudio.makeCopyOf(standalone.sourceAudio);
  recording.sourceSampleRate = kSourceRate;

  auto channel0 = std::make_shared<juce::AudioBuffer<float>>(1, recording.sourceAudio.getNumSamples());
  channel0->copyFrom(0, 0, recording.sourceAudio, 0, 0, recording.sourceAudio.getNumSamples());

  AudioData edit; // the plug-in's project: no sourceAudio of its own
  edit.originalWaveform = AudioResampler::resample(*channel0, kSourceRate, SAMPLE_RATE);
  edit.sampleRate = SAMPLE_RATE;
  edit.analysisSource = channel0;
  edit.analysisSourceRate = kSourceRate;
  const int frames = edit.originalWaveform.getNumSamples() / HOP_SIZE;
  warp::WarpMap map(static_cast<double>(frames));
  const int anchor = map.addAnchorAtDestination(40.0);
  map.addAnchorAtDestination(80.0);
  map.moveAnchor(anchor, 50.0);
  edit.warpMap = map;
  recording.warpMap = map;
  // The project's analysis, which the host's audio does not carry: a breath
  // and a fry onset inside the stretch. Each is stretched its own way
  // (SourceKinds.h), and the plug-in hands the same kinds to both.
  edit.breathSibilance.assign(static_cast<size_t>(frames), breathsibilance::None);
  for (int frame = 18; frame < 30; ++frame)
    edit.breathSibilance[static_cast<size_t>(frame)] = breathsibilance::Breath;
  edit.rawF0.assign(static_cast<size_t>(frames), 0.0f);
  for (int frame = 54; frame < 58; ++frame)
    edit.rawF0[static_cast<size_t>(frame)] = 100.0f;
  for (int frame = 58; frame < 78; ++frame)
    edit.rawF0[static_cast<size_t>(frame)] = 230.0f;
  const auto kinds = warp::sourceKinds(edit);
  CHECK(!kinds.empty());

  warp::rebuildReference(edit);
  sourceaudio::rebuildWarped(recording, {});
  juce::AudioBuffer<float> allVoice;
  allVoice.makeCopyOf(recording.warpedSourceAudio);
  sourceaudio::rebuildWarped(recording, kinds);
  CHECK(recording.stretchKinds == kinds);
  bool kindsHeard = false;
  for (int i = 0; i < allVoice.getNumSamples() && !kindsHeard; ++i)
    kindsHeard = allVoice.getSample(0, i) != recording.warpedSourceAudio.getSample(0, i);
  CHECK(kindsHeard);
  CHECK(edit.warpedSourceAudio.getNumSamples() == 0);
  CHECK(edit.warpedOriginal.getNumSamples() == edit.originalWaveform.getNumSamples());

  // The reference is channel 0 of what playback stretched, converted.
  juce::AudioBuffer<float> played(1, recording.warpedSourceAudio.getNumSamples());
  played.copyFrom(0, 0, recording.warpedSourceAudio, 0, 0, played.getNumSamples());
  const auto converted = AudioResampler::resample(played, kSourceRate, SAMPLE_RATE);
  CHECK(converted.getNumSamples() == edit.warpedOriginal.getNumSamples());
  for (int i = 0; i < converted.getNumSamples(); ++i)
    CHECK(edit.warpedOriginal.getSample(0, i) == converted.getSample(0, i));

  // An edit in the stretched part hands back to the host's audio in phase.
  edit.waveform.makeCopyOf(warp::reference(edit));
  for (int i = static_cast<int>(0.30 * SAMPLE_RATE); i < static_cast<int>(0.40 * SAMPLE_RATE); ++i)
    edit.waveform.setSample(0, i, 0.0f);
  const auto playback = sourceaudio::build(edit, edit.waveform, recording);
  std::vector<double> difference, level;
  for (int i = static_cast<int>(0.402 * kSourceRate);
       i < static_cast<int>((0.40 + sourceaudio::kMarginSeconds - 0.001) * kSourceRate); ++i)
  {
    const double host = recording.warpedSourceAudio.getSample(0, i);
    difference.push_back(playback.audio.getSample(0, i) - host);
    level.push_back(host);
  }
  const double errorDb = rmsDb(difference) - rmsDb(level);
  std::printf("  plug-in, margin after an edit in a stretch: %.1f dB off the host's audio\n", errorDb);
  CHECK(errorDb < -40.0);

  // At the host's own rate there is nothing to convert: the analysis copy is
  // that audio, and its stretch is the playback's.
  AudioData sameRate;
  sameRate.originalWaveform.makeCopyOf(edit.originalWaveform);
  sameRate.sampleRate = SAMPLE_RATE;
  sameRate.warpMap = map;
  warp::rebuildReference(sameRate);
  CHECK(sameRate.warpedOriginal.getNumSamples() == edit.originalWaveform.getNumSamples());
}
} // namespace


// A warp edit lays out again only where something changed (warp::layOut,
// relayoutMask): a rendered note far from the moved anchor keeps its render
// and is not rendered again; the note the edit moved is. The same for an
// edit that marks frames without moving the map (a note deleted).
void aWarpEditLaysOutOnlyWhatItChanged()
{
  Project project;
  project.getAudioData() = makeRecording(8.0);
  auto &audio = project.getAudioData();
  const int frames = audio.originalWaveform.getNumSamples() / HOP_SIZE;
  audio.f0.assign(static_cast<size_t>(frames), 0.0f); // the edit marks are held to its length
  warp::WarpMap map(static_cast<double>(frames));
  map.addAnchorAtDestination(40.0);
  const int nearAnchor = map.addAnchorAtDestination(80.0);
  map.addAnchorAtDestination(120.0);
  map.addAnchorAtDestination(400.0);
  const int farAnchor = map.addAnchorAtDestination(440.0);
  map.addAnchorAtDestination(480.0);
  map.moveAnchor(nearAnchor, 90.0);
  map.moveAnchor(farAnchor, 450.0);
  audio.warpMap = map;

  const auto note = [&](int from, int to) {
    Note n(from, to, 69.0f);
    n.setSrcStartFrame(from);
    n.setSrcEndFrame(to);
    n.setPitchOffset(2.0f); // edited
    // A gain edit too: what is laid out again carries it, sample for sample.
    if (from == 60)
      n.setVolumeDb(-9.0f);
    project.addNote(n);
  };
  note(60, 75);   // inside the near stretch
  note(250, 270); // between the two, far from both
  note(410, 430); // inside the far stretch
  warp::syncNotes(project);
  warp::layOut(project);
  for (const auto &n : project.getNotes())
    CHECK(n.isDirty()); // the first layout: everything

  // Rendered (a mark laid on each note), as the synthesiser would; the
  // render reaches 30 frames past the note (a curve edit's margin, the
  // splices), so it can cross where the map changed.
  std::vector<std::uint8_t> marked;
  const auto lay = [&]() {
    marked.assign(static_cast<size_t>(audio.waveform.getNumSamples()), 0);
    for (auto &n : project.getNotes())
    {
      const int from = std::max(0, (n.getStartFrame() - 30) * HOP_SIZE);
      const int to = std::min(audio.waveform.getNumSamples(), (n.getEndFrame() + 30) * HOP_SIZE);
      for (int i = from; i < to; ++i)
        if (marked[static_cast<size_t>(i)] == 0)
        {
          // Now and then a rendered sample is the recording's, by chance.
          const bool chance = i % 200 == 0;
          if (!chance)
            audio.waveform.setSample(0, i, audio.waveform.getSample(0, i) + 0.25f);
          marked[static_cast<size_t>(i)] = chance ? 2 : 1;
        }
      n.setRenderedEdit(true);
    }
    project.clearAllDirty();
  };
  lay();
  juce::AudioBuffer<float> rendered;
  rendered.makeCopyOf(audio.waveform);

  // The near anchor moves.
  map.moveAnchor(nearAnchor, 95.0);
  audio.warpMap = map;
  warp::syncNotes(project);
  warp::layOut(project);
  const auto &notes = project.getNotes();
  const auto find = [&](int srcStart) -> const Note & {
    for (const auto &n : notes)
      if (n.getSrcStartFrame() == srcStart)
        return n;
    return notes.front();
  };
  CHECK(find(60).isDirty() && !find(60).hasRenderedEdit());
  CHECK(!find(250).isDirty() && find(250).hasRenderedEdit());
  CHECK(!find(410).isDirty() && find(410).hasRenderedEdit());
  const auto &reference = warp::reference(audio);
  const auto gain = NoteGainCurve::build(projectgain::regions(project), 0, audio.waveform.getNumSamples(),
                                         audio.waveform.getNumSamples(), HOP_SIZE);
  int kept = 0, laid = 0, gained = 0;
  for (int i = 0; i < audio.waveform.getNumSamples(); ++i)
  {
    const float now = audio.waveform.getSample(0, i);
    if (now == rendered.getSample(0, i))
      ++kept;
    else
    {
      ++laid;
      gained += gain[static_cast<size_t>(i)] != 1.0f ? 1 : 0;
      // Laid out again: the reference, with the gain edits.
      CHECK(now == reference.getSample(0, i) * gain[static_cast<size_t>(i)]);
    }
  }
  CHECK(gained > 0);
  std::printf("a warp edit: %d samples laid out again, %d kept\n", laid, kept);
  // No render cut in two: each stretch of rendered audio is either kept
  // whole or laid out again whole.
  for (int i = 0; i < audio.waveform.getNumSamples();)
  {
    if (marked[static_cast<size_t>(i)] == 0)
    {
      ++i;
      continue;
    }
    int keptSamples = 0, markSamples = 0, end = i;
    for (; end < audio.waveform.getNumSamples() && marked[static_cast<size_t>(end)] != 0; ++end)
    {
      if (marked[static_cast<size_t>(end)] == 2)
        continue; // the same either way
      ++markSamples;
      keptSamples += audio.waveform.getSample(0, end) == rendered.getSample(0, end) ? 1 : 0;
    }
    CHECK(keptSamples == 0 || keptSamples == markSamples);
    i = end;
  }
  // The far notes' renders are where they were.
  for (const int srcStart : {250, 410})
    for (int i = find(srcStart).getStartFrame() * HOP_SIZE; i < find(srcStart).getEndFrame() * HOP_SIZE; ++i)
      CHECK(audio.waveform.getSample(0, i) == rendered.getSample(0, i));
  // Nothing well past the next anchors changed.
  for (int i = 200 * HOP_SIZE; i < audio.waveform.getNumSamples(); ++i)
    CHECK(audio.waveform.getSample(0, i) == rendered.getSample(0, i));

  // Frames marked by an edit that leaves the map as it is (a note deleted
  // there): laid out again, the note there with them.
  lay();
  project.markNoteEditDirtyRange(250, 270);
  audio.warpLayoutPending = true;
  warp::layOut(project);
  CHECK(find(250).isDirty() && !find(250).hasRenderedEdit());
  CHECK(!find(60).isDirty() && !find(410).isDirty());
}


// After a warp edit the reference is converted to the analysis rate again
// only where the stretch changed (warp::convertAgainWhereChanged): the same,
// to the converter's own precision, as converting all of it.
void theReferenceIsConvertedAgainOnlyWhereTheStretchChanged()
{
  AudioData audio = makeRecording(12.0);
  const int frames = audio.originalWaveform.getNumSamples() / HOP_SIZE;
  warp::WarpMap map(static_cast<double>(frames));
  map.addAnchorAtDestination(100.0);
  const int nearAnchor = map.addAnchorAtDestination(150.0);
  map.addAnchorAtDestination(200.0);
  map.addAnchorAtDestination(700.0);
  const int farAnchor = map.addAnchorAtDestination(760.0);
  map.addAnchorAtDestination(820.0);
  map.moveAnchor(nearAnchor, 160.0);
  map.moveAnchor(farAnchor, 770.0);
  audio.warpMap = map;
  warp::rebuildReference(audio);
  CHECK(audio.warpedOriginalConverted);
  juce::AudioBuffer<float> before;
  before.makeCopyOf(audio.warpedOriginal);

  map.moveAnchor(farAnchor, 775.0);
  audio.warpMap = map;
  warp::rebuildReference(audio);
  CHECK(audio.warpedOriginalConverted);
  const auto whole = recordingchange::analysisCopy(audio.warpedSourceAudio, audio.sourceSampleRate);
  CHECK(whole.getNumSamples() == audio.warpedOriginal.getNumSamples());
  double worst = 0.0;
  int touched = 0;
  for (int i = 0; i < whole.getNumSamples(); ++i)
  {
    worst = std::max(worst, static_cast<double>(std::abs(audio.warpedOriginal.getSample(0, i) -
                                                         whole.getSample(0, i))));
    touched += audio.warpedOriginal.getSample(0, i) != before.getSample(0, i) ? 1 : 0;
  }
  std::printf("converted again where changed: %d of %d samples, %.1f dB off converting all\n",
              touched, whole.getNumSamples(), 20.0 * std::log10(worst + 1.0e-30));
  CHECK(worst < 1.0e-5);
  CHECK(touched > 0 && touched < whole.getNumSamples() / 3);
  // The near stretch, untouched by the edit, is as it was, sample for sample.
  for (int i = 90 * HOP_SIZE; i < 210 * HOP_SIZE; ++i)
    CHECK(audio.warpedOriginal.getSample(0, i) == before.getSample(0, i));

  // Anything else that writes the stretch: converted all again.
  sourceaudio::rebuildWarped(audio, audio.stretchKinds);
  CHECK(!audio.warpedOriginalConverted);
}

// The same in the plug-in: its reference is the host's channel stretched and
// converted, and after an edit it is converted again only where that stretch
// changed (RunCaches::Conversion; the user, 2026-12-08, "我希望跟獨立版一樣").
void thePluginConvertsItsReferenceAgainOnlyWhereTheStretchChanged()
{
  const auto standalone = makeRecording(12.0);
  auto channel0 = std::make_shared<juce::AudioBuffer<float>>(1, standalone.sourceAudio.getNumSamples());
  channel0->copyFrom(0, 0, standalone.sourceAudio, 0, 0, standalone.sourceAudio.getNumSamples());
  AudioData edit; // the plug-in's project: no sourceAudio of its own
  edit.originalWaveform = AudioResampler::resample(*channel0, kSourceRate, SAMPLE_RATE);
  edit.sampleRate = SAMPLE_RATE;
  edit.analysisSource = channel0;
  edit.analysisSourceRate = kSourceRate;
  const int frames = edit.originalWaveform.getNumSamples() / HOP_SIZE;
  warp::WarpMap map(static_cast<double>(frames));
  map.addAnchorAtDestination(100.0);
  const int nearAnchor = map.addAnchorAtDestination(150.0);
  map.addAnchorAtDestination(200.0);
  map.addAnchorAtDestination(700.0);
  const int farAnchor = map.addAnchorAtDestination(760.0);
  map.addAnchorAtDestination(820.0);
  map.moveAnchor(nearAnchor, 160.0);
  map.moveAnchor(farAnchor, 770.0);
  edit.warpMap = map;
  warp::rebuildReference(edit);
  CHECK(edit.warpRunCaches->conversion.partial == 0); // the first time: whole
  juce::AudioBuffer<float> before;
  before.makeCopyOf(edit.warpedOriginal);

  map.moveAnchor(farAnchor, 775.0);
  edit.warpMap = map;
  warp::rebuildReference(edit);
  CHECK(edit.warpRunCaches->conversion.partial == 1);

  // Within float rounding of converting the whole stretch again.
  AudioData recording; // as PluginProcessor::buildPlaybackPieces keeps it
  recording.sourceAudio.makeCopyOf(*channel0);
  recording.sourceSampleRate = kSourceRate;
  recording.warpMap = map;
  sourceaudio::rebuildWarped(recording, warp::sourceKinds(edit));
  const auto whole = AudioResampler::resample(recording.warpedSourceAudio, kSourceRate, SAMPLE_RATE);
  CHECK(whole.getNumSamples() == edit.warpedOriginal.getNumSamples());
  double worst = 0.0;
  int touched = 0;
  for (int i = 0; i < whole.getNumSamples(); ++i)
  {
    worst = std::max(worst, static_cast<double>(std::abs(edit.warpedOriginal.getSample(0, i) -
                                                         whole.getSample(0, i))));
    touched += edit.warpedOriginal.getSample(0, i) != before.getSample(0, i) ? 1 : 0;
  }
  std::printf("plug-in converted again where changed: %d of %d samples, %.1f dB off converting all\n",
              touched, whole.getNumSamples(), 20.0 * std::log10(worst + 1.0e-30));
  CHECK(worst < 1.0e-5);
  CHECK(touched > 0 && touched < whole.getNumSamples() / 3);
  for (int i = 90 * HOP_SIZE; i < 210 * HOP_SIZE; ++i)
    CHECK(edit.warpedOriginal.getSample(0, i) == before.getSample(0, i));

  // The host's audio edited (spec Q11): its stretch changes there, and only
  // there is it converted again.
  auto changed = std::make_shared<juce::AudioBuffer<float>>();
  changed->makeCopyOf(*channel0);
  for (int i = static_cast<int>(5.0 * kSourceRate); i < static_cast<int>(5.1 * kSourceRate); ++i)
    changed->setSample(0, i, 0.0f);
  edit.analysisSource = changed;
  warp::rebuildReference(edit);
  CHECK(edit.warpRunCaches->conversion.partial == 2);
  recording.sourceAudio.makeCopyOf(*changed);
  sourceaudio::rebuildWarped(recording, warp::sourceKinds(edit));
  const auto wholeAgain = AudioResampler::resample(recording.warpedSourceAudio, kSourceRate, SAMPLE_RATE);
  double worstAgain = 0.0;
  for (int i = 0; i < wholeAgain.getNumSamples(); ++i)
    worstAgain = std::max(worstAgain, static_cast<double>(std::abs(
                                          edit.warpedOriginal.getSample(0, i) - wholeAgain.getSample(0, i))));
  std::printf("plug-in after the host's audio changed: %.1f dB off converting all\n",
              20.0 * std::log10(worstAgain + 1.0e-30));
  CHECK(worstAgain < 1.0e-5);
}

// A project stretched at two places, laid out once and rendered (a mark
// laid on each edited note and 30 frames around it), as
// aWarpEditLaysOutOnlyWhatItChanged starts.
struct Stretched
{
  Project project;
  warp::WarpMap map;
  int nearAnchor = 0, middleAnchor = 0, farAnchor = 0;
};

std::unique_ptr<Stretched> stretchedAndRendered()
{
  auto s = std::make_unique<Stretched>();
  auto &project = s->project;
  project.getAudioData() = makeRecording(8.0);
  auto &audio = project.getAudioData();
  const int frames = audio.originalWaveform.getNumSamples() / HOP_SIZE;
  audio.f0.assign(static_cast<size_t>(frames), 0.0f);
  s->map = warp::WarpMap(static_cast<double>(frames));
  s->map.addAnchorAtDestination(40.0);
  s->nearAnchor = s->map.addAnchorAtDestination(80.0);
  s->middleAnchor = s->map.addAnchorAtDestination(120.0);
  s->map.addAnchorAtDestination(400.0);
  s->farAnchor = s->map.addAnchorAtDestination(440.0);
  s->map.addAnchorAtDestination(480.0);
  s->map.moveAnchor(s->nearAnchor, 90.0);
  s->map.moveAnchor(s->farAnchor, 450.0);
  audio.warpMap = s->map;
  // 130 - 140: edited, its render the recording's own (no mark), just past
  // the near stretch.
  for (const auto &[from, to] : {std::pair<int, int>{60, 75}, {130, 140}, {250, 270}, {410, 430}})
  {
    Note n(from, to, 69.0f);
    n.setSrcStartFrame(from);
    n.setSrcEndFrame(to);
    n.setPitchOffset(2.0f);
    project.addNote(n);
  }
  warp::syncNotes(project);
  warp::layOut(project);
  for (auto &n : project.getNotes())
  {
    n.setRenderedEdit(true);
    if (n.getSrcStartFrame() == 130)
      continue;
    const int from = std::max(0, (n.getStartFrame() - 30) * HOP_SIZE);
    const int to = std::min(audio.waveform.getNumSamples(), (n.getEndFrame() + 30) * HOP_SIZE);
    for (int i = from; i < to; ++i)
      audio.waveform.setSample(0, i, audio.waveform.getSample(0, i) + 0.25f);
  }
  project.clearAllDirty();
  return s;
}

bool sameAudio(const juce::AudioBuffer<float> &a, const juce::AudioBuffer<float> &b)
{
  if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples())
    return false;
  for (int c = 0; c < a.getNumChannels(); ++c)
    for (int i = 0; i < a.getNumSamples(); ++i)
      if (a.getSample(c, i) != b.getSample(c, i))
        return false;
  return true;
}

// The layout runs off the message thread while the editor goes on
// (WarpLayer.h, LayoutJob; the user, 2026-12-07): made from copies, written
// back only onto the project it was made from, and whatever was asked for
// meanwhile still to do.
void aLayoutRunsWhileTheEditorGoesOn()
{
  // 1. Another anchor moved while it ran: the result is the layout for the
  // map it was asked for, bit for bit, and the newer map is still to do.
  {
    auto s = stretchedAndRendered();
    auto &project = s->project;
    auto &audio = project.getAudioData();
    Project alone = project; // the same edit, nothing in between
    s->map.moveAnchor(s->nearAnchor, 95.0);
    warp::apply(alone, s->map);
    warp::layOut(alone);
    warp::apply(project, s->map);
    auto job = warp::prepareLayout(project);
    std::thread worker([&job]() { warp::computeLayout(*job); });
    // Meanwhile: the far anchor moves, and the middle one, which takes the
    // note at 130 out of what this layout lays out again - where it was for
    // the layout, not where it is now.
    auto later = s->map;
    later.moveAnchor(s->farAnchor, 455.0);
    later.moveAnchor(s->middleAnchor, 200.0);
    warp::apply(project, later);
    worker.join();
    CHECK(warp::commitLayout(project, *job));
    CHECK(sameAudio(audio.waveform, alone.getAudioData().waveform));
    CHECK(sameAudio(audio.warpedOriginal, alone.getAudioData().warpedOriginal));
    CHECK(sameAudio(audio.warpedSourceAudio, alone.getAudioData().warpedSourceAudio));
    CHECK(audio.compositeMap == s->map);
    CHECK(audio.warpLayoutPending);
    // The notes the layout touched where the job's map puts them, though
    // they have moved on since (the far ones).
    for (size_t i = 0; i < project.getNotes().size(); ++i)
    {
      if (project.getNotes()[i].getSrcStartFrame() == 130)
        std::printf("note at 130 while laying out: now at %d, laid out %s\n",
                    project.getNotes()[i].getStartFrame(),
                    alone.getNotes()[i].isDirty() ? "with it" : "without it");
      CHECK(project.getNotes()[i].isDirty() == alone.getNotes()[i].isDirty());
      CHECK(project.getNotes()[i].hasRenderedEdit() == alone.getNotes()[i].hasRenderedEdit());
    }
    // The newer one after it: as the two laid out one after the other.
    warp::layOut(project);
    warp::apply(alone, later);
    warp::layOut(alone);
    CHECK(sameAudio(audio.waveform, alone.getAudioData().waveform));
    CHECK(!audio.warpLayoutPending);
    for (size_t i = 0; i < project.getNotes().size(); ++i)
      CHECK(project.getNotes()[i].isDirty() == alone.getNotes()[i].isDirty());
  }

  // 2. The project changed under it: nothing written, still to do.
  const std::vector<std::pair<const char *, std::function<void(Stretched &)>>> changes{
      {"a render committed",
       [](Stretched &s) {
         auto &w = s.project.getAudioData().waveform;
         w.setSample(0, 1000, w.getSample(0, 1000) + 0.1f);
       }},
      {"an undo put back another reference",
       [](Stretched &s) {
         auto &r = s.project.getAudioData().warpedOriginal;
         r.setSample(0, 1000, r.getSample(0, 1000) + 0.1f);
       }},
      {"the recording changed",
       [](Stretched &s) {
         auto &r = s.project.getAudioData().sourceAudio;
         r.setSample(1, 1000, r.getSample(1, 1000) + 0.1f);
       }},
      {"the composite laid out for another map",
       [](Stretched &s) {
         auto other = s.map;
         other.moveAnchor(s.farAnchor, 460.0);
         s.project.getAudioData().compositeMap = other;
       }},
  };
  for (const auto &[what, change] : changes)
  {
    auto s = stretchedAndRendered();
    auto &audio = s->project.getAudioData();
    s->map.moveAnchor(s->nearAnchor, 95.0);
    warp::apply(s->project, s->map);
    auto job = warp::prepareLayout(s->project);
    warp::computeLayout(*job);
    change(*s);
    juce::AudioBuffer<float> composite, reference;
    composite.makeCopyOf(audio.waveform);
    reference.makeCopyOf(audio.warpedOriginal);
    const auto laidFor = audio.compositeMap;
    const bool written = warp::commitLayout(s->project, *job);
    std::printf("%s while laying out: %s\n", what, written ? "written" : "not written");
    CHECK(!written);
    CHECK(sameAudio(audio.waveform, composite));
    CHECK(sameAudio(audio.warpedOriginal, reference));
    CHECK(audio.compositeMap == laidFor);
    CHECK(audio.warpLayoutPending);
  }

  // 3. An edit marked meanwhile (a note deleted): written, and still to do.
  {
    auto s = stretchedAndRendered();
    s->map.moveAnchor(s->nearAnchor, 95.0);
    warp::apply(s->project, s->map);
    auto job = warp::prepareLayout(s->project);
    warp::computeLayout(*job);
    s->project.markNoteEditDirtyRange(250, 270);
    CHECK(warp::commitLayout(s->project, *job));
    CHECK(s->project.getAudioData().warpLayoutPending);
  }
}

// How far the layout has come goes from 0 to 1, never back.
void aLayoutTellsHowFarItHasCome()
{
  auto s = stretchedAndRendered();
  s->map.moveAnchor(s->nearAnchor, 95.0);
  warp::apply(s->project, s->map);
  auto job = warp::prepareLayout(s->project);
  std::vector<double> told;
  warp::computeLayout(*job, [&told](double done) { told.push_back(done); });
  std::printf("layout progress told %d times\n", static_cast<int>(told.size()));
  CHECK(told.size() >= 3);
  CHECK(!told.empty() && told.front() == 0.0 && told.back() == 1.0);
  bool between = false;
  for (size_t i = 0; i < told.size(); ++i)
  {
    if (i > 0)
      CHECK(told[i] >= told[i - 1]);
    between = between || (told[i] > 0.0 && told[i] < 1.0);
  }
  CHECK(between);
  // Nothing left to stretch (every block from the cache): still ends at 1.
  CHECK(warp::commitLayout(s->project, *job));
  s->project.getAudioData().warpLayoutPending = true;
  auto again = warp::prepareLayout(s->project);
  told.clear();
  warp::computeLayout(*again, [&told](double done) { told.push_back(done); });
  CHECK(!told.empty() && told.back() == 1.0);
}

// Playback is built again after every render (EditorController ->
// AudioEngine::loadProjectAudio): the ranges converted before and not
// changed since are taken as they were, and the playback is, bit for bit,
// one built from nothing. In the simulated project, 2026-12-07, every build
// converted 194 s of edits again, 165 ms after each drag.
void unchangedRangesAreNotConvertedAgain()
{
  auto audio = makeRecording(3.0);
  const auto tone = [&audio](double from, double to, double hz) {
    for (int i = static_cast<int>(from * SAMPLE_RATE); i < static_cast<int>(to * SAMPLE_RATE); ++i)
      audio.waveform.setSample(0, i, static_cast<float>(0.25 * std::sin(2 * kPi * hz * i / SAMPLE_RATE)));
  };
  const auto same = [](const sourceaudio::Playback &a, const sourceaudio::Playback &b) {
    if (a.sampleRate != b.sampleRate || a.audio.getNumChannels() != b.audio.getNumChannels() ||
        a.audio.getNumSamples() != b.audio.getNumSamples())
      return false;
    for (int c = 0; c < a.audio.getNumChannels(); ++c)
      if (std::memcmp(a.audio.getReadPointer(c), b.audio.getReadPointer(c),
                      sizeof(float) * static_cast<size_t>(a.audio.getNumSamples())) != 0)
        return false;
    return true;
  };
  const auto fromNothing = [](const AudioData &data) {
    AudioData cold = data;
    cold.playbackPieces = std::make_shared<sourceaudio::ConvertedPieces>();
    return sourceaudio::build(cold);
  };
  auto &pieces = *audio.playbackPieces;
  tone(0.5, 0.8, 880.0);
  tone(1.8, 2.1, 660.0);
  sourceaudio::build(audio);
  CHECK(pieces.lastConverted() == 2 && pieces.lastReused() == 0);

  tone(1.9, 2.0, 990.0); // the second range only
  const auto edited = sourceaudio::build(audio);
  std::printf("  one range changed: %d converted, %d taken again\n", pieces.lastConverted(), pieces.lastReused());
  CHECK(pieces.lastConverted() == 1 && pieces.lastReused() == 1);
  CHECK(same(edited, fromNothing(audio)));

  const auto again = sourceaudio::build(audio); // nothing changed
  CHECK(pieces.lastConverted() == 0 && pieces.lastReused() == 2);
  CHECK(same(again, edited));

  // A copy with another recording rate shares the ranges kept: none fits.
  AudioData other = audio;
  other.sourceAudio = AudioResampler::resample(audio.sourceAudio, kSourceRate, 96000);
  other.sourceSampleRate = 96000;
  const auto at96 = sourceaudio::build(other);
  CHECK(pieces.lastConverted() == 2);
  CHECK(same(at96, fromNothing(other)));
}

// An unstretched project whose edits were rendered by older rules
// (ProjectSerializer::SYNTH_RULES, 2026-12-08 "也加版本號"): opened, its
// composite is laid out again from the recording and every edited note is
// rendered anew; an unedited note stays as it is.
void aProjectRenderedByOlderRulesIsRenderedAgain()
{
  Project project;
  project.getAudioData() = makeRecording(4.0);
  auto &audio = project.getAudioData();
  const int frames = audio.originalWaveform.getNumSamples() / HOP_SIZE;
  audio.f0.assign(static_cast<size_t>(frames), 0.0f);
  audio.warpMap = warp::WarpMap(static_cast<double>(frames));
  const auto note = [&](int from, int to, bool edited) {
    Note n(from, to, 69.0f);
    n.setSrcStartFrame(from);
    n.setSrcEndFrame(to);
    if (edited)
      n.setPitchOffset(2.0f);
    project.addNote(n);
  };
  note(60, 75, true);
  note(200, 220, false);
  warp::syncNotes(project);

  auto json = ProjectSerializer::toJson(project);
  json.getDynamicObject()->setProperty("synth", ProjectSerializer::SYNTH_RULES - 1);
  Project reopened;
  CHECK(ProjectSerializer::fromJson(reopened, json));
  auto &again = reopened.getAudioData();
  CHECK(again.warpMap.isIdentity());
  CHECK(again.warpLayoutPending);
  // The audio as the file gave it back: the recording, the edit rendered
  // over it by the old rules.
  again.originalWaveform.makeCopyOf(audio.originalWaveform);
  again.f0 = audio.f0;
  again.waveform.makeCopyOf(audio.originalWaveform);
  for (int i = 60 * HOP_SIZE; i < 75 * HOP_SIZE; ++i)
    again.waveform.setSample(0, i, again.waveform.getSample(0, i) + 0.25f);
  CHECK(reopened.getNotes().size() == 2);
  for (auto &n : reopened.getNotes())
  {
    n.setRenderedEdit(n.getPitchOffset() != 0.0f);
    n.clearDirty();
  }

  warp::layOut(reopened);
  CHECK(!again.warpLayoutPending);
  for (const auto &n : reopened.getNotes())
    CHECK(n.isDirty() == (n.getPitchOffset() != 0.0f));
  // The old render is gone: what is not rendered anew is the recording.
  for (int i = 0; i < again.waveform.getNumSamples(); ++i)
    CHECK(again.waveform.getSample(0, i) == audio.originalWaveform.getSample(0, i));
}

int main()
{
  uneditedAudioIsTheRecordingItself();
  onlyTheEditedRangeIsReplaced();
  editedRangesAreWidenedAndJoined();
  warpRendersAtTheRecordingsOwnRate();
  piecesOverTheRecordingAreThePlayback();
  theReferenceIsThePlaybackStretch();
  olderStretchedProjectsKeepTheirReference();
  thePluginsReferenceIsTheHostsStretch();
  aWarpEditLaysOutOnlyWhatItChanged();
  theReferenceIsConvertedAgainOnlyWhereTheStretchChanged();
  thePluginConvertsItsReferenceAgainOnlyWhereTheStretchChanged();
  aLayoutRunsWhileTheEditorGoesOn();
  aLayoutTellsHowFarItHasCome();
  unchangedRangesAreNotConvertedAgain();
  aProjectRenderedByOlderRulesIsRenderedAgain();
  std::printf("SourceAudioTests passed\n");
  return 0;
}
