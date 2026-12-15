// The pitch curve between the notes goes on as the recording does
// (GapPitch.h).
#include "TestAssert.h"

#include "../Source/Audio/Synthesis/GapPitch.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
double cents(double a, double b) { return 1200.0 * std::log2(a / b); }

// A note on frames 0..9, sung 137 cents over its name and rising, the voice
// going on for 6 frames after the note is drawn to end.
void theCurveDoesNotStepWhereTheNoteEnds()
{
  std::vector<float> curve(30, 0.0f), recorded(30, 0.0f);
  std::vector<char> inNote(30, 0);
  const double named = 246.0;
  for (int k = 0; k < 30; ++k)
  {
    recorded[k] = k < 16 ? static_cast<float>(266.0 * std::pow(2.0, k * 0.002)) : 0.0f;
    inNote[k] = k < 10;
    // Inside the note the curve follows the recording 10 cents lower; outside
    // it is the note's name.
    curve[k] = k < 10 ? static_cast<float>(recorded[k] * std::pow(2.0, -10.0 / 1200.0)) : static_cast<float>(named);
  }
  CHECK(std::abs(cents(curve[10], curve[9])) > 100.0); // the step there was
  const auto out = gappitch::through(curve, recorded, inNote);
  for (int k = 0; k < 10; ++k)
    CHECK(out[k] == curve[k]); // a note is left as it is
  for (int k = 10; k < 16; ++k)
  {
    CHECK(std::abs(cents(out[k], out[k - 1])) < 5.0);        // no step
    CHECK(std::abs(cents(out[k], recorded[k]) + 10.0) < 0.5); // the recording's movement, the note's shift
  }
  for (int k = 16; k < 30; ++k)
    CHECK(out[k] == curve[k]); // where the recording has no pitch, as it was
}

// Before a note the same, back from its first frame.
void beforeANoteTheSame()
{
  std::vector<float> curve(20, 300.0f), recorded(20, 0.0f);
  std::vector<char> inNote(20, 0);
  for (int k = 6; k < 20; ++k)
    recorded[k] = static_cast<float>(330.0 - k);
  for (int k = 10; k < 20; ++k)
  {
    inNote[k] = 1;
    curve[k] = recorded[k] * 1.1f;
  }
  const auto out = gappitch::through(curve, recorded, inNote);
  for (int k = 6; k < 10; ++k)
    CHECK(std::abs(out[k] / recorded[k] - 1.1) < 1e-4);
  for (int k = 0; k < 6; ++k)
    CHECK(out[k] == 300.0f);
}

// Between two notes shifted differently the curve goes from the one's shift
// to the other's with no step at either end.
void betweenTwoNotesTheTwoMeet()
{
  std::vector<float> curve(30, 250.0f), recorded(30, 200.0f);
  std::vector<char> inNote(30, 0);
  for (int k = 0; k < 10; ++k) { inNote[k] = 1; curve[k] = 200.0f * 1.2f; }
  for (int k = 20; k < 30; ++k) { inNote[k] = 1; curve[k] = 200.0f * 0.9f; }
  const auto out = gappitch::through(curve, recorded, inNote);
  double most = 0.0;
  for (int k = 1; k < 30; ++k)
    most = std::max(most, std::abs(cents(out[k], out[k - 1])));
  CHECK(most < 60.0); // 498 cents over 11 steps
  CHECK(out[10] < out[9] && out[19] > out[20]);
  for (int k = 11; k < 20; ++k)
    CHECK(out[k] < out[k - 1]);
}

// A gap the recording has no pitch through, or a curve with none, is left.
void nothingToFollowLeavesTheCurve()
{
  std::vector<float> curve(12, 250.0f), recorded(12, 0.0f);
  std::vector<char> inNote(12, 0);
  for (int k = 0; k < 4; ++k) { inNote[k] = 1; recorded[k] = 260.0f; }
  CHECK(gappitch::through(curve, recorded, inNote) == curve);
  CHECK(gappitch::through(curve, std::vector<float>(3, 200.0f), inNote) == curve); // too short to read
  std::vector<char> none(12, 0);
  CHECK(gappitch::through(curve, std::vector<float>(12, 200.0f), none) == curve); // no note at all
}
} // namespace

int main()
{
  theCurveDoesNotStepWhereTheNoteEnds();
  beforeANoteTheSame();
  betweenTwoNotesTheTwoMeet();
  nothingToFollowLeavesTheCurve();
  std::printf("GapPitchTests passed\n");
  return 0;
}
