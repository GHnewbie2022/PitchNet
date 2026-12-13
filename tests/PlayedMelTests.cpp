// The vocoder's input where the recording is warped (PlayedMel.h): the mel
// of what plays, each frame the one a whole-track analysis gives.
#include "TestAssert.h"

#include "../Source/Audio/Synthesis/PlayedMel.h"
#include "../Source/Utils/Constants.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
constexpr int kRate = 44100;
constexpr int kHop = 512;
constexpr int kFft = 2048;

// A held voice with a 5 ms burst of noise at `burstAt` (samples).
std::vector<float> voiceWithBurst(int total, int burstAt)
{
  std::vector<float> out(static_cast<size_t>(total));
  unsigned state = 7u;
  for (int i = 0; i < total; ++i)
  {
    double v = 0.05 * std::sin(2 * 3.14159265358979 * 220.0 * i / kRate);
    state = state * 1664525u + 1013904223u;
    if (i >= burstAt && i < burstAt + kRate / 200)
      v += 0.5 * (static_cast<double>(state >> 8) / 8388608.0 - 1.0);
    out[static_cast<size_t>(i)] = static_cast<float>(v);
  }
  return out;
}

bool same(const std::vector<float> &a, const std::vector<float> &b)
{
  if (a.size() != b.size())
    return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (std::abs(a[i] - b[i]) > 1.0e-4f)
      return false;
  return true;
}

// Whatever range is asked for, each frame is the one the whole track's
// analysis gives: at the track's start, in its middle, at its end.
void aRangeReadsTheWholeTracksFrames()
{
  const int total = kHop * 200 + 137;
  const auto played = voiceWithBurst(total, kHop * 100 + 60);
  MelSpectrogram mel(kRate, kFft, kHop, NUM_MELS, FMIN, FMAX);
  const auto whole = mel.compute(played.data(), total);
  const int ranges[][2] = {{0, 12}, {1, 9}, {90, 111}, {99, 101}, {180, 201}, {150, 230}};
  for (const auto &range : ranges)
  {
    const int count = range[1] - range[0];
    std::vector<std::vector<float>> frames(static_cast<size_t>(count),
                                           std::vector<float>(1, -123.0f));
    playedmel::read(mel, played.data(), total, range[0], range[1], kHop, kFft, frames);
    for (int k = 0; k < count; ++k)
    {
      const int frame = range[0] + k;
      if (frame < static_cast<int>(whole.size()))
        CHECK(same(frames[static_cast<size_t>(k)], whole[static_cast<size_t>(frame)]));
      else // past what plays: left as it was given
        CHECK(frames[static_cast<size_t>(k)].size() == 1);
    }
  }
}

// The burst stays where it plays: its frame is the loudest of the range in
// the upper bands, not one frame to either side.
void theBurstIsInItsOwnFrame()
{
  const int total = kHop * 200;
  const int burstFrame = 120;
  const auto played = voiceWithBurst(total, kHop * burstFrame - kRate / 400);
  MelSpectrogram mel(kRate, kFft, kHop, NUM_MELS, FMIN, FMAX);
  std::vector<std::vector<float>> frames(20);
  playedmel::read(mel, played.data(), total, 110, 130, kHop, kFft, frames);
  int loudest = 0;
  float most = -1.0e9f;
  for (int k = 0; k < 20; ++k)
  {
    CHECK(frames[static_cast<size_t>(k)].size() == static_cast<size_t>(NUM_MELS));
    float sum = 0.0f;
    for (int bin = NUM_MELS / 2; bin < NUM_MELS; ++bin)
      sum += frames[static_cast<size_t>(k)][static_cast<size_t>(bin)];
    if (sum > most)
    {
      most = sum;
      loudest = k;
    }
  }
  CHECK(110 + loudest == burstFrame);
}

void nothingToReadLeavesTheFramesAlone()
{
  MelSpectrogram mel(kRate, kFft, kHop, NUM_MELS, FMIN, FMAX);
  std::vector<std::vector<float>> frames(4, std::vector<float>(1, 5.0f));
  playedmel::read(mel, nullptr, 0, 0, 4, kHop, kFft, frames);
  const std::vector<float> played(100, 0.1f);
  playedmel::read(mel, played.data(), 100, 40, 44, kHop, kFft, frames);
  for (const auto &frame : frames)
    CHECK(frame.size() == 1 && frame[0] == 5.0f);
  CHECK(playedmel::leadFrames(2048, 512) == 2);
  CHECK(playedmel::leadFrames(2048, 600) == 2);
  CHECK(playedmel::leadFrames(1024, 512) == 1);
}
} // namespace

int main()
{
  aRangeReadsTheWholeTracksFrames();
  theBurstIsInItsOwnFrame();
  nothingToReadLeavesTheFramesAlone();
  std::printf("PlayedMelTests passed\n");
  return 0;
}
