// Where a track's recording is put back from over an edited note
// (HighsCrossover.h): found from how far up the voice has a pitch, the
// track's own choice over that, and what a change of it sets off.
#include "TestAssert.h"

#include "../Source/Audio/Synthesis/HighBandRestore.h"
#include "../Source/Audio/Synthesis/HighsCrossover.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/Undo/HighsCrossoverAction.h"

#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr int kRate = 44100;

// 6 seconds of a 220 Hz voice whose harmonics reach `harmonicsToHz`, with
// noise as loud as they are from there up.
std::vector<float> voice(double harmonicsToHz, bool noiseAbove = true)
{
  const int n = 6 * kRate;
  std::vector<double> x(static_cast<size_t>(n), 0.0);
  const double hz = 220.0;
  for (int h = 1; h * hz < harmonicsToHz; ++h)
    for (int i = 0; i < n; ++i)
      x[static_cast<size_t>(i)] += 0.01 * std::cos(2 * kPi * hz * h * i / kRate + 1.3 * h * h);
  if (noiseAbove)
  {
    // White noise, high-passed at harmonicsToHz by taking out a sinc low-pass.
    std::mt19937 random(7);
    std::normal_distribution<double> normal(0.0, 0.05);
    std::vector<double> white(static_cast<size_t>(n));
    for (auto &v : white)
      v = normal(random);
    const int half = 128;
    std::vector<double> kernel(static_cast<size_t>(2 * half + 1));
    const double fc = harmonicsToHz / kRate;
    for (int k = -half; k <= half; ++k)
    {
      const double sinc = k == 0 ? 2 * fc : std::sin(2 * kPi * fc * k) / (kPi * k);
      kernel[static_cast<size_t>(k + half)] = sinc * (0.5 + 0.5 * std::cos(kPi * k / half));
    }
    for (int i = half; i < n - half; ++i)
    {
      double low = 0.0;
      for (int k = -half; k <= half; ++k)
        low += kernel[static_cast<size_t>(k + half)] * white[static_cast<size_t>(i - k)];
      x[static_cast<size_t>(i)] += white[static_cast<size_t>(i)] - low;
    }
  }
  return std::vector<float>(x.begin(), x.end());
}

double found(const std::vector<float> &x)
{
  return highscrossover::detect(x.data(), static_cast<int>(x.size()), kRate);
}

// The recording comes back from where the voice stops having a pitch.
void foundWhereThePitchEnds()
{
  CHECK(found(voice(5000.0)) == 6000.0);  // never below 6 kHz
  CHECK(found(voice(8000.0)) == 8000.0);
  CHECK(found(voice(12000.0)) == 10000.0); // a pitch all the way: as it was
}

// Nothing to go by: as it was.
void tenKilohertzWithNothingSung()
{
  std::vector<float> silence(static_cast<size_t>(6 * kRate), 0.0f);
  CHECK(found(silence) == 10000.0);
  std::vector<float> brief = voice(5000.0);
  brief.resize(static_cast<size_t>(kRate / 2));
  CHECK(found(brief) == 10000.0);
  CHECK(highscrossover::fromLikeness({}) == 10000.0);
}

// A band with a pitch above pitchless ones keeps everything under it.
void neverUnderABandWithAPitch()
{
  CHECK(highscrossover::fromLikeness({0.4, 0.4, 0.7, 0.4, 0.4, 0.4, 0.4, 0.4}) == 7500.0);
  CHECK(highscrossover::fromLikeness({0.4, 0.4, 0.4, 0.4, 0.4, 0.4, 0.4, 0.7}) == 10000.0);
  CHECK(highscrossover::fromLikeness({0.59, 0.4, 0.4, 0.4, 0.4, 0.4, 0.4, 0.4}) == 6000.0);
  CHECK(highscrossover::fromLikeness({0.61, 0.4, 0.4, 0.4, 0.4, 0.4, 0.4, 0.4}) == 6500.0);
}

// The track's own choice goes over what was found; 0 hands it back.
void theChoiceGoesOverWhatWasFound()
{
  Project project;
  CHECK(project.highsCrossoverHz() == 10000.0);
  project.setHighsCrossoverFound(6000.0);
  CHECK(project.highsCrossoverHz() == 6000.0);
  project.setHighsCrossoverChoice(8000.0);
  CHECK(project.highsCrossoverHz() == 8000.0);
  project.setHighsCrossoverChoice(0.0);
  CHECK(project.highsCrossoverHz() == 6000.0);
}

// A choice that moves the frequency renders every edit again; one that
// does not leaves them, and undo puts the choice back.
void aChangeRendersAgain()
{
  Project project;
  project.setHighsCrossoverFound(6000.0);
  auto &pending = project.getAudioData().warpLayoutPending;
  HighsCrossoverAction same(project, 0.0, 6000.0); // what was found, chosen by hand
  same.redo();
  CHECK(project.getHighsCrossoverChoice() == 6000.0);
  CHECK(!pending);
  HighsCrossoverAction other(project, 6000.0, 10000.0);
  other.redo();
  CHECK(project.highsCrossoverHz() == 10000.0);
  CHECK(pending);
  pending = false;
  other.undo();
  CHECK(project.getHighsCrossoverChoice() == 6000.0);
  CHECK(pending);
}

// Both are kept with the project.
void keptWithTheProject()
{
  Project project;
  project.setHighsCrossoverFound(6500.0);
  project.setHighsCrossoverChoice(9000.0);
  Project restored;
  CHECK(ProjectSerializer::fromJson(restored, ProjectSerializer::toJson(project)));
  CHECK(restored.getHighsCrossoverFound() == 6500.0);
  CHECK(restored.getHighsCrossoverChoice() == 9000.0);
}

// Above the crossover it is the recording, below it the render.
void theRecordingFromTheCrossoverUp()
{
  const int n = kRate;
  std::vector<float> render(static_cast<size_t>(n)), recording(render.size()), weight(render.size(), 1.0f);
  for (int i = 0; i < n; ++i)
  {
    render[static_cast<size_t>(i)] = static_cast<float>(0.2 * std::sin(2 * kPi * 8000.0 * i / kRate));
    recording[static_cast<size_t>(i)] = static_cast<float>(0.2 * std::sin(2 * kPi * 3000.0 * i / kRate));
  }
  const auto energy = [n](const std::vector<float> &x)
  {
    double sum = 0.0;
    for (int i = n / 4; i < 3 * n / 4; ++i)
      sum += static_cast<double>(x[static_cast<size_t>(i)]) * x[static_cast<size_t>(i)];
    return sum;
  };
  auto atSix = render;
  CHECK(highband::restore(atSix, recording, weight, kRate, nullptr, 6000.0));
  CHECK(energy(atSix) < 1.0e-4 * energy(render)); // the render's 8 kHz gone, the recording has none
  auto atTen = render;
  CHECK(highband::restore(atTen, recording, weight, kRate));
  CHECK(energy(atTen) > 0.99 * energy(render)); // 8 kHz is the render's still
}
} // namespace

int main()
{
  foundWhereThePitchEnds();
  tenKilohertzWithNothingSung();
  neverUnderABandWithAPitch();
  theChoiceGoesOverWhatWasFound();
  aChangeRendersAgain();
  keptWithTheProject();
  theRecordingFromTheCrossoverUp();
  std::printf("HighsCrossoverTests passed\n");
  return 0;
}
