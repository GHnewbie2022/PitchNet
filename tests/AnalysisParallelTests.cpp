// A recording's chunks analysed side by side (Audio/AnalysisParallel.h; the
// user, 2026-11-29: a WAV took 10 s to analyse): the pitch is the same
// value for value as one chunk after another, and the notes come back in
// the order of the recording. Needs the installed models (skipped without).
#include "../Source/Audio/AnalysisParallel.h"
#include "../Source/Audio/GAMEDetector.h"
#include "../Source/Audio/RMVPEPitchDetector.h"
#include "../Source/Utils/OnnxRuntime.h"
#include "../Source/Utils/PlatformPaths.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace
{
/** 70 s of a voice-like tone (over 2 RMVPE chunks of 30 s): notes of 0.6 s
 *  a semitone apart, with rests between, harmonics for the models. */
std::vector<float> sung(int rate)
{
  const double seconds = 70.0;
  std::vector<float> out(static_cast<size_t>(seconds * rate), 0.0f);
  double phase = 0.0;
  for (size_t i = 0; i < out.size(); ++i)
  {
    const double t = static_cast<double>(i) / rate;
    const int note = static_cast<int>(t / 0.8);
    const double within = t - note * 0.8;
    if (within > 0.6)
      continue; // a rest
    const double hz = 220.0 * std::pow(2.0, (note % 12) / 12.0);
    phase += 2.0 * 3.14159265358979323846 * hz / rate;
    const double envelope = std::min(1.0, std::min(within, 0.6 - within) / 0.03);
    out[i] = static_cast<float>(envelope * (0.3 * std::sin(phase) + 0.15 * std::sin(2 * phase) + 0.07 * std::sin(3 * phase)));
  }
  return out;
}
} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  juce::String error;
  const auto rmvpeFile = PlatformPaths::getModelFile("rmvpe.onnx");
  const auto gameDir = PlatformPaths::getModelSubDir("GAME", "encoder.onnx");
  if (!OnnxRuntime::initialise(&error) || !rmvpeFile.existsAsFile() || !gameDir.isDirectory())
  {
    std::printf("AnalysisParallelTests: skipped (no models)\n");
    return 0;
  }
  const int rate = 44100;
  const auto audio = sung(rate);

  // The pitch: the same, value for value, whatever runs at once.
  RMVPEPitchDetector rmvpe;
  CHECK(rmvpe.loadModel(rmvpeFile));
  analysisparallel::rmvpeChunks = 1;
  const auto oneByOne = rmvpe.extractF0(audio.data(), static_cast<int>(audio.size()), rate);
  analysisparallel::rmvpeChunks = analysisparallel::kStandaloneRmvpeChunks;
  const auto sideBySide = rmvpe.extractF0(audio.data(), static_cast<int>(audio.size()), rate);
  analysisparallel::rmvpeChunks = 3;
  const auto threeAtOnce = rmvpe.extractF0(audio.data(), static_cast<int>(audio.size()), rate);
  CHECK(oneByOne.size() > 6000 && oneByOne == sideBySide && oneByOne == threeAtOnce);
  // And as the detector's other way through the chunks, one after another
  // in a loop of its own (extractF0WithProgress): joined the same way.
  const auto inItsLoop = rmvpe.extractF0WithProgress(audio.data(), static_cast<int>(audio.size()), rate,
                                                     RMVPEPitchDetector::DEFAULT_THRESHOLD, {});
  CHECK(inItsLoop == oneByOne);
  int voiced = 0;
  for (const float hz : oneByOne)
    voiced += hz > 0.0f ? 1 : 0;
  CHECK(voiced > static_cast<int>(oneByOne.size()) / 3);

  // The notes: in the recording's order, as many as one by one finds give
  // or take (the segmenter draws at random: RandomUniformLike in its graph).
  GAMEDetector game;
  CHECK(game.loadModels(gameDir));
  analysisparallel::gameChunks = 1;
  const auto alone = game.detectNotes(audio.data(), static_cast<int>(audio.size()), rate);
  analysisparallel::gameChunks = analysisparallel::kStandaloneGameChunks;
  std::vector<double> said;
  const auto together = game.detectNotesWithProgress(audio.data(), static_cast<int>(audio.size()), rate,
                                                     [&](double p) { said.push_back(p); });
  CHECK(game.getLastChunkRanges().size() > 4); // several chunks to share out
  CHECK(!alone.empty() && !together.empty());
  CHECK(std::abs(static_cast<int>(together.size()) - static_cast<int>(alone.size())) <= static_cast<int>(alone.size()) / 5);
  for (size_t i = 1; i < together.size(); ++i)
    CHECK(together[i].startFrame >= together[i - 1].startFrame);
  CHECK(said.size() >= 3 && said.back() == 1.0);
  // Said as chunks finish, not only at the ends.
  CHECK(std::count_if(said.begin(), said.end(), [](double p) { return p > 0.06 && p < 0.99; }) >= 2);
  for (size_t i = 1; i < said.size(); ++i)
    CHECK(said[i] >= said[i - 1]);

  analysisparallel::rmvpeChunks = 1;
  analysisparallel::gameChunks = 1;
  std::printf("AnalysisParallelTests: all passed\n");
  return 0;
}
