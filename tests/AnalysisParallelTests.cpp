// A recording's chunks analysed side by side (Audio/AnalysisParallel.h; the
// user, 2026-11-29: a WAV took 10 s to analyse): the pitch is the same
// value for value as one chunk after another, and the notes come back in
// the order of the recording. With the note splitter's noise fixed
// (NoteNoise.h), the same notes every time. Needs the installed models
// (skipped without).
#include "../Source/Audio/AnalysisParallel.h"
#include "../Source/Audio/AnalysisProgress.h"
#include "../Source/Audio/GAMEDetector.h"
#include "../Source/Audio/NoteNoise.h"
#include "../Source/Audio/OrtThreads.h"
#include "../Source/Audio/RMVPEPitchDetector.h"
#include "../Source/Utils/OnnxRuntime.h"
#include "../Source/Utils/PlatformPaths.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <thread>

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
  // The models' threads wait without spinning (OrtThreads.h).
  {
    Ort::SessionOptions options;
    ortthreads::noSpinning(options);
    CHECK(options.HasConfigEntry("session.intra_op.allow_spinning") &&
          options.GetConfigEntry("session.intra_op.allow_spinning") == "0" &&
          options.GetConfigEntry("session.inter_op.allow_spinning") == "0");
  }
  // Side by side unless told otherwise: the standalone and the plug-in
  // alike (the user, 2026-11-29: the plug-in too; neither sets it).
  CHECK(analysisparallel::rmvpeChunks.load() == 3 && analysisparallel::gameChunks.load() == 4 && analysisparallel::notesWithPitch.load());
  const int rate = 44100;
  const auto audio = sung(rate);

  // The pitch: the same, value for value, whatever runs at once.
  RMVPEPitchDetector rmvpe;
  CHECK(rmvpe.loadModel(rmvpeFile));
  analysisparallel::rmvpeChunks = 1;
  const auto oneByOne = rmvpe.extractF0(audio.data(), static_cast<int>(audio.size()), rate);
  analysisparallel::rmvpeChunks = analysisparallel::kRmvpeChunks;
  const auto sideBySide = rmvpe.extractF0(audio.data(), static_cast<int>(audio.size()), rate);
  analysisparallel::rmvpeChunks = 3;
  const auto threeAtOnce = rmvpe.extractF0(audio.data(), static_cast<int>(audio.size()), rate);
  CHECK(oneByOne.size() > 6000 && oneByOne == sideBySide && oneByOne == threeAtOnce);
  // And as the detector's other way through the chunks, one after another
  // in a loop of its own (extractF0WithProgress): joined the same way.
  const auto inItsLoop = rmvpe.extractF0WithProgress(audio.data(), static_cast<int>(audio.size()), rate,
                                                     RMVPEPitchDetector::DEFAULT_THRESHOLD, {});
  CHECK(inItsLoop == oneByOne);
  // Said as its chunks finish (the user, 2026-11-29: the bar stood still
  // through the pitch), one by one or side by side, from whichever thread
  // ran the chunk, never back; the pitch the same as unasked.
  for (const int workers : {1, analysisparallel::kRmvpeChunks})
  {
    analysisparallel::rmvpeChunks = workers;
    std::vector<double> said;
    const auto told = rmvpe.extractF0(audio.data(), static_cast<int>(audio.size()), rate,
                                      RMVPEPitchDetector::DEFAULT_THRESHOLD,
                                      [&](double p) { said.push_back(p); }); // one at a time (its lock)
    CHECK(told == oneByOne);
    CHECK(said.size() >= 2 && said.back() == 1.0);
    CHECK(std::count_if(said.begin(), said.end(), [](double p) { return p > 0.0 && p < 1.0; }) >= 1);
    for (size_t i = 1; i < said.size(); ++i)
      CHECK(said[i] >= said[i - 1]);
  }
  // One bar for the pitch and the notes found side by side (the user,
  // 2026-11-29: smoother): the pitch the larger share, never back whatever
  // thread says what, the status the pitch's until it is found.
  {
    CHECK(analysisprogress::work(0.0, 0.0) == analysisprogress::kWorkFrom &&
          analysisprogress::work(1.0, 1.0) == analysisprogress::kWorkTo);
    CHECK(analysisprogress::kPitchShare > analysisprogress::kNotesShare &&
          std::abs(analysisprogress::kPitchShare + analysisprogress::kNotesShare - 1.0) < 1e-12);
    std::mutex heardLock;
    std::vector<std::pair<double, juce::String>> heard;
    {
      analysisprogress::Together together(
          [&](double p, const juce::String &msg) {
            const std::lock_guard<std::mutex> held(heardLock);
            heard.push_back({p, msg});
          },
          "pitch", "notes", std::chrono::milliseconds(0));
      std::thread a([&] { for (int i = 1; i <= 50; ++i) together.pitchAt(i / 50.0 * 0.9); });
      std::thread b([&] { for (int i = 1; i <= 50; ++i) together.notesAt(i / 50.0); });
      a.join();
      b.join();
      together.notesAt(0.5); // late, from before: changes nothing
      together.pitchAt(1.0);
    }
    CHECK(!heard.empty() && std::abs(heard.back().first - analysisprogress::kWorkTo) < 1e-12 && heard.back().second == "notes");
    for (size_t i = 1; i < heard.size(); ++i)
      CHECK(heard[i].first >= heard[i - 1].first);
    for (const auto &[p, msg] : heard)
      CHECK(msg == (p < analysisprogress::kWorkTo ? juce::String("pitch") : juce::String("notes")) || msg == "pitch");
    // Between things said: on at the pace so far, at most kCreepAhead more.
    // 0.1 a second at first, slowing as it nears +kCreepAhead, never there;
    // never standing still (the user, 2026-11-30: it stood at 41 %).
    const double cap = analysisprogress::kCreepAhead;
    CHECK(std::abs(analysisprogress::creep(0.2, 0.4, 2.0, 0.01) - (0.4 + 0.001)) < 1e-5);
    CHECK(std::abs(analysisprogress::creep(0.2, 0.4, 2.0, 2.0) - (0.4 + cap * (1.0 - std::exp(-0.2 / cap)))) < 1e-12);
    double before = 0.4;
    for (double t = 0.5; t <= 10.0; t += 0.5)
    {
      const double now = analysisprogress::creep(0.2, 0.4, 2.0, t);
      CHECK(now > before && now < 0.4 + cap);
      before = now;
    }
    // A small word after the bar crept past it: on from where the bar is,
    // not back to the word (the user, 2026-11-30: it stood still there).
    CHECK(analysisprogress::creep(0.2, 0.40, 2.0, 0.05, 0.45) > 0.45);
    CHECK(analysisprogress::creep(0.2, 0.40, 2.0, 30.0, 0.45) < 0.40 + cap);
    CHECK(analysisprogress::creep(0.2, 0.40, 2.0, 0.05, 0.60) == 0.60); // past the cap already: holds
    // Less than a second gone: the first guess, not one early word's pace.
    CHECK(analysisprogress::creep(0.2, 0.25, 0.01, 0.1) < 0.25 + 0.02);
    // Nothing said yet: the first guess's pace.
    const double guess = (analysisprogress::kWorkTo - analysisprogress::kWorkFrom) / analysisprogress::kFirstGuessSeconds;
    CHECK(std::abs(analysisprogress::creep(0.2, 0.2, 0.5, 0.5) - (0.2 + cap * (1.0 - std::exp(-guess * 0.5 / cap)))) < 1e-12);
    CHECK(analysisprogress::creep(0.2, 0.95, 1.0, 5.0) < analysisprogress::kWorkTo);
    // Left alone with its ticker, it creeps; no further than allowed.
    std::vector<double> crept;
    {
      analysisprogress::Together ticking(
          [&](double p, const juce::String &) {
            const std::lock_guard<std::mutex> held(heardLock);
            crept.push_back(p);
          },
          "pitch", "notes", std::chrono::milliseconds(10));
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      ticking.pitchAt(0.2); // 0.2 of the pitch in 0.1 s
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      ticking.pitchAt(0.21); // further, but short of where it crept: not said
    }
    for (size_t i = 1; i < crept.size(); ++i)
      CHECK(crept[i] >= crept[i - 1]);
    const double said = analysisprogress::work(0.2, 0.0);
    CHECK(crept.size() >= 3 && crept.back() > said + 0.01 && crept.back() <= said + analysisprogress::kCreepAhead + 1e-9);
    // It crept before anything was said, too (the first chunks take a second).
    CHECK(crept.front() > analysisprogress::kWorkFrom && crept.front() < said);
  }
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
  analysisparallel::gameChunks = analysisparallel::kGameChunks;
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

  // The note splitter's noise fixed (NoteNoise.h; the user, 2026-11-29):
  // the same notes every time, one chunk after another or four at once.
  // Fixed unless told otherwise: the standalone and the plug-in alike (the
  // user, 2026-11-29: the plug-in too; neither sets it).
  CHECK(game.givesSegmenterNoise() && notenoise::fixed.load());
  const auto same = [](const std::vector<GAMEDetector::NoteEvent> &a, const std::vector<GAMEDetector::NoteEvent> &b) {
    if (a.size() != b.size())
      return false;
    for (size_t i = 0; i < a.size(); ++i)
      if (a[i].startFrame != b[i].startFrame || a[i].endFrame != b[i].endFrame || a[i].midiNote != b[i].midiNote)
        return false;
    return true;
  };
  analysisparallel::gameChunks = 1;
  const auto first = game.detectNotes(audio.data(), static_cast<int>(audio.size()), rate);
  const auto again = game.detectNotes(audio.data(), static_cast<int>(audio.size()), rate);
  analysisparallel::gameChunks = analysisparallel::kGameChunks;
  const auto fourAtOnce = game.detectNotes(audio.data(), static_cast<int>(audio.size()), rate);
  CHECK(!first.empty() && same(first, again) && same(first, fourAtOnce));
  // A model loaded again: still the same.
  GAMEDetector reloaded;
  CHECK(reloaded.loadModels(gameDir) && same(first, reloaded.detectNotes(audio.data(), static_cast<int>(audio.size()), rate)));
  // The noise itself: from the chunk's place and the step alone, uniform in [0, 1).
  std::vector<float> a(4000), b(4000), c(4000), d(4000);
  notenoise::fill(a, 1000, 0, true);
  notenoise::fill(b, 1000, 0, true);
  notenoise::fill(c, 1000, 1, true);
  notenoise::fill(d, 2000, 0, true);
  CHECK(a == b && a != c && a != d);
  double sum = 0.0;
  for (const float v : a)
  {
    CHECK(v >= 0.0f && v < 1.0f);
    sum += v;
  }
  CHECK(std::abs(sum / a.size() - 0.5) < 0.02);
  notenoise::fill(c, 1000, 0, false);
  notenoise::fill(d, 1000, 0, false);
  CHECK(c != d); // not fixed: drawn anew, as the model drew it

  analysisparallel::rmvpeChunks = 1;
  analysisparallel::gameChunks = 1;
  std::printf("AnalysisParallelTests: all passed\n");
  return 0;
}
