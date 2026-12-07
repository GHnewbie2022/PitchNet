// Every float array a project file keeps comes back bit for bit (the user
// chose this, 2026-12-08, "乙：二進位編碼"): written as text to a few places,
// a note the App counted as fitted came back off its fit, and the recorded
// pitch changed on the first save after an analysis
// (docs/spec/warp-layer.md section 7 item 10.11.9). Files saved before, with
// the values as text, still open.
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/Utils/Constants.h"
#include "../Source/Utils/FryNoteCuts.h"
#include "TestAssert.h"
#include <cstdint>
#include <cstring>
#include <iostream>
#include <random>

namespace
{
// Floats of every kind but NaN: any sign, size and fraction, the smallest
// ones and both zeros.
std::vector<float> anyFloats(std::mt19937 &random, size_t count)
{
  std::vector<float> values(count);
  std::uniform_int_distribution<std::uint32_t> bits;
  for (auto &v : values)
  {
    std::uint32_t b = bits(random);
    if ((b & 0x7f800000u) == 0x7f800000u) // NaN or infinity: an ordinary value instead
      b &= 0xbfffffffu;
    std::memcpy(&v, &b, sizeof v);
  }
  if (count >= 4)
  {
    values[0] = 0.0f;
    values[1] = -0.0f;
    values[2] = std::numeric_limits<float>::denorm_min();
    values[3] = 0.17105f; // a contour value from 煙幕 that came back as 0.1710
  }
  return values;
}

bool same(const std::vector<float> &a, const std::vector<float> &b, const char *what)
{
  const bool ok = a.size() == b.size() &&
                  (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0);
  if (!ok)
    std::cerr << what << ": " << a.size() << " values saved, " << b.size()
              << " read back, or not the same bits\n";
  return ok;
}

std::vector<float> channel(const juce::AudioBuffer<float> &buffer, int c)
{
  if (c >= buffer.getNumChannels())
    return {};
  return {buffer.getReadPointer(c), buffer.getReadPointer(c) + buffer.getNumSamples()};
}

void everyArrayComesBackBitForBit()
{
  std::mt19937 random(20261208);
  constexpr int frames = 300;
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  for (auto *pitch : {&audio.f0, &audio.rawF0, &audio.cleanedF0, &audio.denseF0, &audio.baseF0,
                      &audio.basePitch, &audio.deltaPitch})
    *pitch = anyFloats(random, frames);
  audio.voicedMask.assign(frames, true);
  // Not linked to a recording: the audio and the analysis are in the file.
  audio.waveform.setSize(2, 5000);
  audio.originalWaveform.setSize(1, 5000);
  for (auto *buffer : {&audio.waveform, &audio.originalWaveform})
    for (int c = 0; c < buffer->getNumChannels(); ++c)
    {
      const auto values = anyFloats(random, 5000);
      std::memcpy(buffer->getWritePointer(c), values.data(), values.size() * sizeof(float));
    }
  audio.melSpectrogram.assign(frames, {});
  for (auto &frame : audio.melSpectrogram)
    frame = anyFloats(random, 16);

  Note note(20, 60, 60.0f);
  note.setOriginalDeltaPitch(anyFloats(random, 40));
  note.setDeltaPitch(anyFloats(random, 40));
  note.setBakedDeltaPitch(anyFloats(random, 40));
  note.setF0Values(anyFloats(random, 40));
  note.setFrozenTilt(anyFloats(random, 40));
  project.addNote(note);
  DrawnCurve curve;
  curve.id = 1;
  curve.anchorFrames = {100, 140};
  curve.underStart = 100;
  curve.underDiff = anyFloats(random, 41);
  project.getDrawnCurves().push_back(curve);

  Project reopened;
  CHECK(ProjectSerializer::fromJson(
      reopened, juce::JSON::parse(juce::JSON::toString(ProjectSerializer::toSavedJson(project)))));
  const auto &back = reopened.getAudioData();
  CHECK(same(audio.f0, back.f0, "f0"));
  CHECK(same(audio.rawF0, back.rawF0, "rawF0"));
  CHECK(same(audio.cleanedF0, back.cleanedF0, "cleanedF0"));
  CHECK(same(audio.denseF0, back.denseF0, "denseF0"));
  CHECK(same(audio.baseF0, back.baseF0, "baseF0"));
  CHECK(same(audio.basePitch, back.basePitch, "basePitch"));
  CHECK(same(audio.deltaPitch, back.deltaPitch, "deltaPitch"));
  for (int c = 0; c < 2; ++c)
    CHECK(same(channel(audio.waveform, c), channel(back.waveform, c), "waveform"));
  CHECK(same(channel(audio.originalWaveform, 0), channel(back.originalWaveform, 0), "originalWaveform"));
  CHECK(back.melSpectrogram.size() == audio.melSpectrogram.size());
  for (size_t f = 0; f < std::min(back.melSpectrogram.size(), audio.melSpectrogram.size()); ++f)
    CHECK(same(audio.melSpectrogram[f], back.melSpectrogram[f], "melSpectrogram"));
  CHECK(reopened.getNotes().size() == 1);
  if (reopened.getNotes().size() == 1)
  {
    const auto &a = project.getNotes()[0];
    const auto &b = reopened.getNotes()[0];
    CHECK(same(a.getOriginalDeltaPitch(), b.getOriginalDeltaPitch(), "originalDeltaPitch"));
    CHECK(same(a.getDeltaPitch(), b.getDeltaPitch(), "note deltaPitch"));
    CHECK(same(a.getBakedDeltaPitch(), b.getBakedDeltaPitch(), "bakedDeltaPitch"));
    CHECK(same(a.getF0Values(), b.getF0Values(), "f0Values"));
    CHECK(same(a.getFrozenTilt(), b.getFrozenTilt(), "frozenTilt"));
  }
  CHECK(reopened.getDrawnCurves().size() == 1);
  if (reopened.getDrawnCurves().size() == 1)
    CHECK(same(curve.underDiff, reopened.getDrawnCurves()[0].underDiff, "underDiff"));
}

// A file saved before: the values as text.
void textSavedBeforeStillOpens()
{
  Project project;
  project.getAudioData().sampleRate = SAMPLE_RATE;
  Note note(20, 23, 60.0f);
  note.setOriginalDeltaPitch({0.1f, 0.2f, 0.3f});
  project.addNote(note);
  auto json = ProjectSerializer::toSavedJson(project);
  auto *notes = json.getProperty("notes", {}).getArray();
  CHECK(notes != nullptr && notes->size() == 1);
  if (notes == nullptr || notes->isEmpty())
    return;
  CHECK((*notes)[0].getProperty("originalDeltaPitch", {}).toString().startsWith("f32:"));
  (*notes)[0].getDynamicObject()->setProperty("originalDeltaPitch", "0.1710 -1.9101 0.0017");
  Project reopened;
  CHECK(ProjectSerializer::fromJson(reopened, juce::JSON::parse(juce::JSON::toString(json))));
  CHECK(reopened.getNotes().size() == 1);
  if (reopened.getNotes().size() == 1)
    CHECK(reopened.getNotes()[0].getOriginalDeltaPitch() ==
          (std::vector<float>{0.1710f, -1.9101f, 0.0017f}));
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI juce;
  frycut::setEnabled(false); // the notes as saved, not cut where a fry starts
  everyArrayComesBackBitForBit();
  textSavedBeforeStillOpens();
  std::cout << "Saved floats tests passed\n";
  return 0;
}
