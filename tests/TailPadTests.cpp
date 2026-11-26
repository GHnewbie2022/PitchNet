// A lead longer than its recording (multi-lead plan, section 2.10;
// Audio/TailPad.h): silence after the recording up to the project's length -
// nothing padded is nothing changed; what was there stays bit for bit; the
// recording's end pinned where it plays; its end dragged later; the padding
// taken back; the track file there and back; a recording at its own rate.
#include "../Source/Audio/RecordingChange.h"
#include "../Source/Audio/SourceAudio.h"
#include "../Source/Audio/TailPad.h"
#include "../Source/Audio/WarpLayer.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/Utils/Constants.h"
#include "../Source/Utils/PitchCurveProcessor.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>

namespace
{
juce::File scratch()
{
  return juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("PitchNetTailPadTests");
}

juce::File writeWav(const juce::String &name, int channels, int rate, double seconds)
{
  const auto file = scratch().getChildFile(name);
  file.getParentDirectory().createDirectory();
  file.deleteFile();
  const int samples = static_cast<int>(seconds * rate);
  juce::AudioBuffer<float> audio(channels, samples);
  for (int ch = 0; ch < channels; ++ch)
    for (int i = 0; i < samples; ++i)
      audio.setSample(ch, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265358979 * (220.0 + ch) * i / rate)));
  juce::WavAudioFormat format;
  std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(
      new juce::FileOutputStream(file), rate, static_cast<unsigned int>(channels), 24, {}, 0));
  CHECK(writer != nullptr);
  CHECK(writer->writeFromAudioSampleBuffer(audio, 0, samples));
  return file;
}

// A lead as a linked track file opens: the recording, its analysis copy and
// mel, every per-frame array, two notes, its fingerprint.
std::unique_ptr<Project> lead(const juce::File &recording)
{
  auto project = std::make_unique<Project>();
  auto &audio = project->getAudioData();
  CHECK(sourceaudio::load(audio, recording));
  project->setFilePath(recording);
  project->setRecordingFingerprint(recordingchange::fingerprint(audio.sourceAudio, audio.sourceSampleRate));
  CHECK(recordingchange::hydrate(*project));
  const auto frames = static_cast<size_t>(audio.getNumFrames());
  audio.rawF0.assign(frames, 220.0f);
  audio.cleanedF0 = audio.rawF0;
  audio.denseF0 = audio.rawF0;
  audio.f0 = audio.rawF0;
  audio.voicedMask.assign(frames, true);
  audio.vadMask.assign(frames, true);
  project->addNote(Note(10, 40, 57.0f));
  project->addNote(Note(50, static_cast<int>(frames) - 5, 57.0f));
  PitchCurveProcessor::rebuildBaseFromNotes(*project);
  project->setModified(false);
  return project;
}

bool same(const juce::AudioBuffer<float> &a, const juce::AudioBuffer<float> &b, int samples)
{
  if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() < samples || b.getNumSamples() < samples)
    return false;
  for (int ch = 0; ch < a.getNumChannels(); ++ch)
    if (std::memcmp(a.getReadPointer(ch), b.getReadPointer(ch), sizeof(float) * static_cast<size_t>(samples)) != 0)
      return false;
  return true;
}

bool silentFrom(const juce::AudioBuffer<float> &a, int from)
{
  for (int ch = 0; ch < a.getNumChannels(); ++ch)
    for (int i = from; i < a.getNumSamples(); ++i)
      if (a.getSample(ch, i) != 0.0f)
        return false;
  return true;
}

// 1. Nothing to pad: nothing changes, and the project is not marked modified.
void nothingPadded()
{
  auto project = lead(writeWav("one.wav", 1, 48000, 2.0));
  const Project before = *project;
  const int frames = project->getAudioData().getNumFrames();
  CHECK(!tailpad::setTimelineFrames(*project, frames));
  CHECK(!tailpad::setTimelineFrames(*project, frames - 20)); // never shorter than the recording
  CHECK(!project->isModified());
  CHECK(project->getAudioData().melSpectrogram == before.getAudioData().melSpectrogram);
  CHECK(same(project->getAudioData().sourceAudio, before.getAudioData().sourceAudio,
             before.getAudioData().sourceAudio.getNumSamples()));
  CHECK(project->getAudioData().warpMap == before.getAudioData().warpMap);
}

// 2. 100 frames padded: every array as long; what was there, bit for bit;
// the padding silent and unvoiced; the map as long.
void hundredFrames()
{
  auto project = lead(writeWav("one.wav", 1, 48000, 2.0));
  const Project before = *project;
  const auto &was = before.getAudioData();
  const int frames = was.getNumFrames();
  CHECK(tailpad::setTimelineFrames(*project, frames + 100));
  const auto &now = project->getAudioData();
  const auto size = static_cast<size_t>(frames + 100);
  CHECK(now.getNumFrames() == frames + 100 && now.warpMap.length() == frames + 100.0);
  CHECK(now.rawF0.size() == size && now.f0.size() == size && now.voicedMask.size() == size &&
        now.vadMask.size() == size && now.basePitch.size() == size);
  for (int i = 0; i < frames; ++i)
  {
    CHECK(now.melSpectrogram[static_cast<size_t>(i)] == was.melSpectrogram[static_cast<size_t>(i)]);
    CHECK(now.f0[static_cast<size_t>(i)] == was.f0[static_cast<size_t>(i)]);
  }
  for (int i = frames; i < frames + 100; ++i)
  {
    CHECK(now.melSpectrogram[static_cast<size_t>(i)] == tailpad::silentMelFrame());
    CHECK(!now.voicedMask[static_cast<size_t>(i)] && now.f0[static_cast<size_t>(i)] == 0.0f);
  }
  CHECK(tailpad::recordedFrames(now) == frames);
  const int samples = was.originalWaveform.getNumSamples();
  CHECK(now.originalWaveform.getNumSamples() == samples + 100 * HOP_SIZE);
  CHECK(same(now.originalWaveform, was.originalWaveform, samples) && silentFrom(now.originalWaveform, samples));
  CHECK(same(now.waveform, was.waveform, was.waveform.getNumSamples()));
  CHECK(same(now.sourceAudio, was.sourceAudio, was.sourceAudio.getNumSamples()) &&
        silentFrom(now.sourceAudio, was.sourceAudio.getNumSamples()));
  // The silent mel frame is the mel of silence (about -13.4), not 0.
  CHECK(tailpad::silentMelFrame().size() == static_cast<size_t>(NUM_MELS));
  CHECK(tailpad::silentMelFrame()[0] < -10.0f);
  // The notes are where they were; the project is changed.
  CHECK(project->getNotes()[1].getEndFrame() == before.getNotes()[1].getEndFrame());
  CHECK(project->isModified());
}

// 3. Stretched: where each frame of the recording plays is the same after.
void stretchedStays()
{
  auto project = lead(writeWav("one.wav", 1, 48000, 2.0));
  auto &audio = project->getAudioData();
  const int frames = audio.getNumFrames();
  audio.warpMap.setAnchors({{60.0, 80.0}});
  const auto map = audio.warpMap;
  CHECK(tailpad::setTimelineFrames(*project, frames + 200));
  for (int f = 0; f <= frames; ++f)
    CHECK(std::abs(audio.warpMap.destinationAt(f) - map.destinationAt(f)) < 1.0e-9);
  // The recording's end pinned where it plays: the handle to lengthen it.
  bool pinned = false;
  for (const auto &a : audio.warpMap.anchors())
    pinned = pinned || std::abs(a.source - frames) < 1.0e-9;
  CHECK(pinned);
}

// 4. The end dragged 50 frames later: the last note longer; the shortest
// the project can be is where the end plays now; shorter is refused.
void endDraggedLater()
{
  auto project = lead(writeWav("one.wav", 1, 48000, 2.0));
  auto &audio = project->getAudioData();
  const int frames = audio.getNumFrames();
  CHECK(tailpad::setTimelineFrames(*project, frames + 200));
  const int noteEnd = project->getNotes()[1].getEndFrame();
  auto map = audio.warpMap;
  int index = -1;
  for (int i = 0; i < static_cast<int>(map.anchors().size()); ++i)
    if (std::abs(map.anchors()[static_cast<size_t>(i)].source - frames) < 1.0e-9)
      index = i;
  CHECK(index >= 0);
  map.moveAnchor(index, frames + 50.0);
  warp::apply(*project, map);
  CHECK(project->getNotes()[1].getEndFrame() > noteEnd + 40);
  CHECK(tailpad::minimumFrames(*project) == frames + 50);
  CHECK(!tailpad::setTimelineFrames(*project, frames + 10) || audio.getNumFrames() >= frames + 50);
  CHECK(audio.getNumFrames() >= frames + 50);
}

// 5. Padded and taken back: as at first.
void andBack()
{
  auto project = lead(writeWav("one.wav", 1, 48000, 2.0));
  const Project before = *project;
  const int frames = project->getAudioData().getNumFrames();
  CHECK(tailpad::setTimelineFrames(*project, frames + 64));
  CHECK(tailpad::setTimelineFrames(*project, frames));
  const auto &now = project->getAudioData();
  const auto &was = before.getAudioData();
  CHECK(now.getNumFrames() == frames && now.melSpectrogram == was.melSpectrogram && now.f0 == was.f0);
  CHECK(now.originalWaveform.getNumSamples() == was.originalWaveform.getNumSamples());
  CHECK(now.sourceAudio.getNumSamples() == was.sourceAudio.getNumSamples());
  CHECK(same(now.sourceAudio, was.sourceAudio, was.sourceAudio.getNumSamples()));
  CHECK(now.warpMap.sameMappingAs(was.warpMap) && now.warpMap.length() == was.warpMap.length());
}

// 6. The track file there and back: opened, it is padded to its saved
// length again - the anchor past the recording's end and the note there kept.
void theTrackFile()
{
  tailpad::setEnabled(true);
  const auto recording = writeWav("one.wav", 1, 48000, 2.0);
  auto project = lead(recording);
  auto &audio = project->getAudioData();
  const int frames = audio.getNumFrames();
  CHECK(tailpad::setTimelineFrames(*project, frames + 150));
  auto map = audio.warpMap;
  for (int i = 0; i < static_cast<int>(map.anchors().size()); ++i)
    if (std::abs(map.anchors()[static_cast<size_t>(i)].source - frames) < 1.0e-9)
      map.moveAnchor(i, frames + 60.0);
  warp::apply(*project, map);
  const auto file = scratch().getChildFile("lead.pitchnet");
  CHECK(ProjectSerializer::saveToFile(*project, file));

  Project read;
  CHECK(ProjectSerializer::loadFromFile(read, file));
  CHECK(read.linksRecording());
  const auto opened = recordingchange::openLinked(read, recording, nullptr);
  CHECK(opened.result == recordingchange::Opened::Result::opened && !opened.changed);
  const auto &back = read.getAudioData();
  CHECK(back.getNumFrames() == frames + 150 && back.warpMap.length() == frames + 150.0);
  CHECK(std::abs(back.warpMap.destinationAt(frames) - (frames + 60.0)) < 1.0e-6);
  CHECK(read.getNotes()[1].getEndFrame() == project->getNotes()[1].getEndFrame());
  CHECK(tailpad::recordedFrames(back) == frames);

  // The switch off (the plug-in): opened at the recording's length.
  tailpad::setEnabled(false);
  Project plain;
  CHECK(ProjectSerializer::loadFromFile(plain, file));
  CHECK(recordingchange::openLinked(plain, recording, nullptr).result == recordingchange::Opened::Result::opened);
  CHECK(plain.getAudioData().getNumFrames() == frames);
}

// 7. A stereo recording at 44.1 kHz and one at 48 kHz: padded at its own
// rate, its conversion exactly as long as the padded analysis copy.
void ownRate()
{
  for (const int rate : {48000, 44100, 96000})
  {
    auto project = lead(writeWav("stereo.wav", 2, rate, 1.5));
    auto &audio = project->getAudioData();
    const int frames = audio.getNumFrames();
    CHECK(tailpad::setTimelineFrames(*project, frames + 77));
    CHECK(audio.sourceAudio.getNumChannels() == 2);
    CHECK(std::llround(static_cast<double>(audio.sourceAudio.getNumSamples()) * SAMPLE_RATE / rate) ==
          audio.originalWaveform.getNumSamples());
  }
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI juce;
  scratch().deleteRecursively();
  nothingPadded();
  hundredFrames();
  stretchedStays();
  endDraggedLater();
  andBack();
  theTrackFile();
  ownRate();
  scratch().deleteRecursively();
  std::printf("TailPadTests: all passed\n");
  return 0;
}
