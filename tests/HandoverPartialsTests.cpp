// What one shift and one angle leave between the render and what it hands
// over to, taken up partial by partial (HandoverPartials.h).
#include "TestAssert.h"

#include "../Source/Audio/Synthesis/HandoverPartials.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr int kRate = 44100;
constexpr int kTotal = kRate / 2;
constexpr double kF0 = 200.0;
constexpr int kPartials = 8;
constexpr double kMostGlide = 0.01, kMostTurnHz = 4.0; // the alignment's own limits
// How far each partial of the other voice is turned from the render's.
constexpr double kApart[kPartials] = {1.0, -1.5, 0.9, 0.1, -0.4, 1.0, -2.5, 2.0};
constexpr int kFrom = kTotal / 2 - 212, kTo = kTotal / 2 + 212; // a handover of 9.6 ms

std::vector<float> voice(bool turned)
{
  std::vector<float> out(static_cast<size_t>(kTotal));
  for (int i = 0; i < kTotal; ++i)
  {
    double v = 0.0;
    for (int k = 1; k <= kPartials; ++k)
      v += std::sin(2 * kPi * kF0 * k * i / kRate + 0.7 * k + (turned ? kApart[k - 1] : 0.0)) / k;
    out[static_cast<size_t>(i)] = static_cast<float>(0.1 * v);
  }
  return out;
}

std::vector<float> noise(unsigned seed)
{
  std::vector<float> out(static_cast<size_t>(kTotal));
  unsigned state = seed;
  for (auto &sample : out)
  {
    state = state * 1664525u + 1013904223u;
    sample = 0.1f * (static_cast<float>(state >> 8) / 8388608.0f - 1.0f);
  }
  return out;
}

// The phase of partial `k` over two periods centred on `centre`.
double phaseAt(const std::vector<float> &x, int centre, int k = 1)
{
  const int half = static_cast<int>(std::lround(kRate / kF0));
  std::complex<double> sum = 0.0;
  for (int i = centre - half; i < centre + half; ++i)
  {
    const double w = 0.5 + 0.5 * std::cos(kPi * (i - centre) / half);
    sum += w * static_cast<double>(x[static_cast<size_t>(i)]) *
           std::exp(std::complex<double>(0.0, -2 * kPi * kF0 * k * i / kRate));
  }
  return std::arg(sum);
}

double wrapped(double angle)
{
  while (angle > kPi)
    angle -= 2 * kPi;
  while (angle < -kPi)
    angle += 2 * kPi;
  return angle;
}

// The most the fundamental is off its pitch between `from` and `to`, Hz,
// taken a period at a time.
double mostOffPitch(const std::vector<float> &x, int from, int to)
{
  const int period = static_cast<int>(std::lround(kRate / kF0));
  double most = 0.0;
  for (int at = from; at + period < to; at += period)
    most = std::max(most, std::abs(wrapped(phaseAt(x, at + period) - phaseAt(x, at))) /
                              (2 * kPi * period / kRate));
  return most;
}

int binOf(int partial, int size) { return static_cast<int>(std::lround(partial * kF0 * size / kRate)); }

double difference(const std::vector<float> &a, const std::vector<float> &b, int from, int to)
{
  double off = 0.0, all = 0.0;
  for (int i = from; i < to; ++i)
  {
    const double d = a[static_cast<size_t>(i)] - b[static_cast<size_t>(i)];
    off += d * d;
    all += static_cast<double>(b[static_cast<size_t>(i)]) * b[static_cast<size_t>(i)];
  }
  return std::sqrt(off / all);
}

// 1. Each partial's own angle is found.
void everyPartialHasItsOwnAngle()
{
  const auto render = voice(false), other = voice(true);
  const auto residual = handoverpartials::measure(other.data(), render.data(), kTotal, kFrom, kTo, kRate / kF0);
  CHECK(residual.order == 10); // four periods of 220 samples
  for (int k = 1; k <= kPartials; ++k)
    CHECK(std::abs(residual.angle[static_cast<size_t>(binOf(k, 1024))] - kApart[k - 1]) < 0.15);
}

// 2. Noise against noise holds no angle: little is left of what one frame
// would call one.
void noiseIsLeftAlone()
{
  const auto a = noise(1), b = noise(2);
  const auto residual = handoverpartials::measure(a.data(), b.data(), kTotal, kFrom, kTo, kRate / kF0);
  double sum = 0.0;
  int count = 0;
  for (size_t k = 2; k + 2 < residual.angle.size(); ++k, ++count)
    sum += std::abs(residual.angle[k]);
  CHECK(sum / count < 0.8); // an angle taken as it comes averages pi / 2
}

// 3. The render arrives at the handover as the other voice, lets go of that
// going back no faster than the limits, and is untouched before.
void theRenderArrivesInPhase()
{
  const auto was = voice(false), other = voice(true);
  auto render = was;
  const auto residual = handoverpartials::measure(other.data(), render.data(), kTotal, kFrom, kTo, kRate / kF0);
  const int reach = handoverpartials::apply(render, residual, kFrom, kTo, -1, 9000, kRate, kMostGlide, kMostTurnHz);
  // The longest to let go: the 7th partial, 2.5 radians at 4 Hz, 99 ms (the
  // fundamental's radian at 2 Hz, 17 cents of 200 Hz, takes 80), and half a
  // window more.
  CHECK(reach > 4700 && reach < 5100);
  CHECK(difference(render, other, kFrom, kTo) < 0.1);
  CHECK(difference(was, other, kFrom, kTo) > 0.8);
  for (int i = 0; i < kFrom - reach; ++i)
    CHECK(render[static_cast<size_t>(i)] == was[static_cast<size_t>(i)]);
  for (int i = kTo; i < kTotal; ++i)
    CHECK(render[static_cast<size_t>(i)] == was[static_cast<size_t>(i)]);
  CHECK(mostOffPitch(render, kFrom - reach, kFrom) < 2.6);
  CHECK(std::abs(wrapped(phaseAt(render, kFrom + 100) - phaseAt(was, kFrom + 100)) - kApart[0]) < 0.15);
  // And the two crossfaded: the fundamental slid a radian in 10 ms, 16 Hz.
  const auto mixed = [&](const std::vector<float> &ours) {
    std::vector<float> out(ours.size());
    for (int i = 0; i < kTotal; ++i)
    {
      const float share = std::clamp(static_cast<float>(kTo - i) / (kTo - kFrom), 0.0f, 1.0f);
      out[static_cast<size_t>(i)] = share * ours[static_cast<size_t>(i)] + (1.0f - share) * other[static_cast<size_t>(i)];
    }
    return out;
  };
  CHECK(mostOffPitch(mixed(was), kFrom - 441, kTo + 441) > 8.0);
  CHECK(mostOffPitch(mixed(render), kFrom - 441, kTo + 441) < 2.6);
}

// 4. With little room a partial is turned by what the room allows.
void littleRoomTurnsLittle()
{
  const auto was = voice(false), other = voice(true);
  auto render = was;
  const auto residual = handoverpartials::measure(other.data(), render.data(), kTotal, kFrom, kTo, kRate / kF0);
  const int reach = handoverpartials::apply(render, residual, kFrom, kTo, -1, 441 + 512, kRate, kMostGlide, kMostTurnHz);
  CHECK(reach > 0 && reach <= 441 + 512 + 1); // rounded up
  // 2 Hz for 10 ms: 0.126 radians of the fundamental's 1.
  const double turned = wrapped(phaseAt(render, kFrom + 100) - phaseAt(was, kFrom + 100));
  CHECK(turned > 0.06 && turned < 0.2);
  for (int i = 0; i < kFrom - reach; ++i)
    CHECK(render[static_cast<size_t>(i)] == was[static_cast<size_t>(i)]);
  auto untouched = was;
  // Half a frame is all the room there is: nothing fits.
  CHECK(handoverpartials::apply(untouched, residual, kFrom, kTo, -1, 512, kRate, kMostGlide, kMostTurnHz) == 0);
  CHECK(untouched == was);
}

// 5. The render coming in: the same, the other way round.
void theRenderComingIn()
{
  const auto was = voice(false), other = voice(true);
  auto render = was;
  const auto residual = handoverpartials::measure(other.data(), render.data(), kTotal, kFrom, kTo, kRate / kF0);
  const int reach = handoverpartials::apply(render, residual, kTo, kFrom, 1, 9000, kRate, kMostGlide, kMostTurnHz);
  CHECK(reach > 4700 && reach < 5100);
  CHECK(difference(render, other, kFrom, kTo) < 0.1);
  for (int i = 0; i < kFrom; ++i)
    CHECK(render[static_cast<size_t>(i)] == was[static_cast<size_t>(i)]);
  for (int i = kTo + reach; i < kTotal; ++i)
    CHECK(render[static_cast<size_t>(i)] == was[static_cast<size_t>(i)]);
  CHECK(mostOffPitch(render, kTo, kTo + reach) < 2.6);
}

// 6. Measured on what is mixed only: next to the handover the other voice is
// something else (here the same voice half a period late and louder), and taken as it
// is around the handover the angle comes out wrong.
void onlyWhatIsMixedIsMeasured()
{
  const auto render = voice(false);
  auto other = voice(true);
  const int period = static_cast<int>(std::lround(kRate / kF0));
  for (int i = kFrom - 1; i >= period; --i) // before the handover: something else
    other[static_cast<size_t>(i)] = 3.0f * other[static_cast<size_t>(i - period / 2)];
  std::vector<float> weight(static_cast<size_t>(kTotal), 0.0f);
  for (int i = kFrom; i < kTo; ++i)
  {
    const double share = static_cast<double>(kTo - i) / (kTo - kFrom);
    weight[static_cast<size_t>(i)] = static_cast<float>(std::sqrt(4.0 * share * (1.0 - share)));
  }
  const auto asTheyAre = handoverpartials::measure(other.data(), render.data(), kTotal, kFrom, kTo, kRate / kF0);
  const auto mixed = handoverpartials::measure(other.data(), render.data(), kTotal, kFrom, kTo, kRate / kF0,
                                               weight.data());
  const auto bin = static_cast<size_t>(binOf(1, 1024));
  // The fundamental stands apart from its neighbours in two periods, more
  // or less: within 0.35 of its radian. As they are, it is far off.
  CHECK(std::abs(mixed.angle[bin] - kApart[0]) < 0.35);
  CHECK(std::abs(asTheyAre.angle[bin] - kApart[0]) > 0.5);
}

// 7. One sound has one period: within a quarter of a turn across the window.
void twoPeriodsAreNotOneSound()
{
  CHECK(handoverpartials::onePeriod(207.0, 210.0)); // 25 cents
  CHECK(handoverpartials::onePeriod(100.0, 106.0));
  CHECK(!handoverpartials::onePeriod(100.0, 107.0)); // over a semitone
  CHECK(!handoverpartials::onePeriod(194.0, 488.0));
  CHECK(!handoverpartials::onePeriod(458.0, 93.0));
  CHECK(!handoverpartials::onePeriod(0.0, 93.0));
}
} // namespace

int main()
{
  everyPartialHasItsOwnAngle();
  noiseIsLeftAlone();
  theRenderArrivesInPhase();
  littleRoomTurnsLittle();
  theRenderComingIn();
  onlyWhatIsMixedIsMeasured();
  twoPeriodsAreNotOneSound();
  std::printf("HandoverPartialsTests passed\n");
  return 0;
}
