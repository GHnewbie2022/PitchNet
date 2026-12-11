// PSOLA (PsolaSynthesizer.cpp): where a stretch with no pitch meets a voiced
// one, nothing of the voice is left out.
#include "TestAssert.h"

#include "../Source/Audio/Synthesis/PsolaSynthesizer.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr int kRate = 44100;
constexpr int kHop = 512;
constexpr int kFrames = 80;

// A voice of `hz` all the way through (it never passes near nothing for
// long), frames [0, voicedFrom) marked as having no pitch.
PsolaSynthesizer::Request request(double hz, int voicedFrom, float ratio)
{
  PsolaSynthesizer::Request r;
  r.source.resize(static_cast<size_t>(kFrames * kHop));
  for (size_t i = 0; i < r.source.size(); ++i)
  {
    double v = 0.0;
    for (int h = 1; h <= 8; ++h)
      v += std::cos(2 * kPi * hz * h * static_cast<double>(i) / kRate + 0.7 * h) / h;
    r.source[i] = static_cast<float>(0.2 * v);
  }
  r.sourceStartSample = 0;
  r.hopSize = kHop;
  r.sampleRate = kRate;
  r.numOutputFrames = kFrames;
  for (int f = 0; f < kFrames; ++f)
  {
    r.sourceFrame.push_back(f);
    r.pitchRatio.push_back(ratio);
    r.sourceF0.push_back(static_cast<float>(hz));
    r.sourceVoiced.push_back(f >= voicedFrom ? 1 : 0);
  }
  return r;
}

// The longest run of samples that are exactly nothing, away from the ends.
int longestGap(const std::vector<float> &y)
{
  int longest = 0, run = 0;
  for (size_t i = 2048; i + 2048 < y.size(); ++i)
  {
    run = y[i] == 0.0f ? run + 1 : 0;
    longest = std::max(longest, run);
  }
  return longest;
}

// Wherever the voiced stretch starts and whatever the pitch moves by, the
// wide grain before it and the narrow one that starts it overlap: no span is
// left to the envelope floor (set to nothing, a hard edge each side).
void noHoleWhereTheVoiceStarts()
{
  for (const double hz : {220.0, 330.0, 466.0, 620.0})
    for (const float ratio : {1.0f, 1.19f, 0.84f})
      for (int from = 20; from < 28; ++from)
      {
        const auto y = PsolaSynthesizer::render(request(hz, from, ratio));
        CHECK(y.size() == static_cast<size_t>(kFrames * kHop));
        CHECK(longestGap(y) < 4);
      }
}

// Not moved, it is still the recording across the join.
void asRecordedWhenNotMoved()
{
  const auto r = request(466.0, 24, 1.0f);
  const auto y = PsolaSynthesizer::render(r);
  CHECK(y.size() == r.source.size());
  for (size_t i = 20 * kHop; i < 30 * kHop; ++i)
    CHECK(std::abs(y[i] - r.source[i]) < 1.0e-3f);
}
} // namespace

int main()
{
  noHoleWhereTheVoiceStarts();
  asRecordedWhenNotMoved();
  std::printf("PsolaSynthesizerTests passed\n");
  return 0;
}
