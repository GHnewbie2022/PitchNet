// Every handover between the render and the recording, checked
// (HandoverCheck.h): where the two are mixed they have to be the same sound.
#include "TestAssert.h"

#include "../Source/Audio/Synthesis/HandoverCheck.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr int kRate = 44100;
constexpr int kTotal = kRate / 2;

// A voice: `f0` with falling harmonics, `late` samples late.
std::vector<float> voice(double f0, double late = 0.0, double level = 0.1)
{
  std::vector<float> out(static_cast<size_t>(kTotal));
  for (int i = 0; i < kTotal; ++i)
  {
    double v = 0.0;
    for (int k = 1; k <= 8; ++k)
      v += std::sin(2 * kPi * f0 * k * (i - late) / kRate + 0.7 * k) / k;
    out[static_cast<size_t>(i)] = static_cast<float>(level * v);
  }
  return out;
}

std::vector<float> noise(float level, unsigned seed)
{
  std::vector<float> out(static_cast<size_t>(kTotal));
  unsigned state = seed;
  for (auto &sample : out)
  {
    state = state * 1664525u + 1013904223u;
    sample = level * (static_cast<float>(state >> 8) / 8388608.0f - 1.0f);
  }
  return out;
}

// The render's share: 0, up to 1 over [upFrom, upFrom + length), down again
// over [downFrom, downFrom + length).
std::vector<float> shareOf(int upFrom, int downFrom, int length)
{
  std::vector<float> share(static_cast<size_t>(kTotal), 0.0f);
  for (int i = upFrom; i < downFrom + length; ++i)
  {
    const float up = std::clamp(static_cast<float>(i - upFrom + 1) / (length + 1), 0.0f, 1.0f);
    const float down = std::clamp(static_cast<float>(downFrom + length - i) / (length + 1), 0.0f, 1.0f);
    share[static_cast<size_t>(i)] = std::min(up, down);
  }
  return share;
}

// 1. Where the render's share is between none and all, there is a handover:
// one where it comes in, one where it goes out.
void handoversAreWhereBothAreHeard()
{
  const auto share = shareOf(5000, 12000, 256);
  const auto spans = handover::spans(share, 0, kTotal);
  CHECK(spans.size() == 2);
  CHECK(spans[0].renderComesIn && !spans[1].renderComesIn);
  CHECK(spans[0].from >= 5000 && spans[0].from <= 5010);
  CHECK(spans[0].to >= 5246 && spans[0].to <= 5257);
  CHECK(spans[1].from >= 12000 && spans[1].to <= 12257);
  for (const auto &span : spans)
    for (int i = span.from; i < span.to; ++i)
      CHECK(share[static_cast<size_t>(i)] > 0.0f && share[static_cast<size_t>(i)] < 1.0f);
  // None outside what is asked for.
  CHECK(handover::spans(share, 6000, 11000).empty());
  std::printf("  spans: [%d, %d) in, [%d, %d) out\n", spans[0].from, spans[0].to, spans[1].from, spans[1].to);
}

// 2. The same voice half a period late is out of phase, and the check says
// where it would agree; lined up it passes.
void aVoiceHalfAPeriodOffIsOutOfPhase()
{
  const double f0 = 380.0, period = kRate / f0;
  const auto recorded = voice(f0);
  const auto share = shareOf(5000, 12000, 247);
  const auto span = handover::spans(share, 0, kTotal).front();

  const auto late = voice(f0, period / 2.0);
  const auto off = handover::measure(late.data(), recorded.data(), share, kTotal, span, kRate, kRate / 140);
  std::printf("  half a period late: agree %+.2f, best %+.2f at %+d (period %.0f), alike %.2f / %.2f\n",
              off.agreement, off.best, off.bestLag, period, off.renderPeriodic, off.recordedPeriodic);
  CHECK(off.agreement < 0.0);
  CHECK(off.best > 0.9);
  CHECK(std::abs(std::abs(off.bestLag) - period / 2.0) <= 2.0);
  CHECK(off.renderPeriodic > 0.9 && off.recordedPeriodic > 0.9);
  CHECK(std::abs(off.renderPeriod - period) <= 2.0);
  CHECK(handover::verdict(off).outOfPhase);
  CHECK(!handover::verdict(off).outOfLevel);

  // The same two under what is heard: nothing to call out of phase, and
  // nothing to line up (the shift would be carried by all the render that
  // follows).
  {
    auto faintLate = late, faintRecorded = recorded;
    for (auto &v : faintLate)
      v *= 0.002f;
    for (auto &v : faintRecorded)
      v *= 0.002f;
    const auto faint = handover::measure(faintLate.data(), faintRecorded.data(), share, kTotal, span, kRate, kRate / 140);
    std::printf("  the same, faint: render %.1f dB, recording %.1f dB\n", faint.renderDb, faint.recordedDb);
    CHECK(faint.best > 0.9 && faint.agreement < 0.0);
    CHECK(!handover::bothHeard(faint));
    CHECK(!handover::verdict(faint).outOfPhase);
    CHECK(handover::bothHeard(off));
  }

  const auto in = handover::measure(recorded.data(), recorded.data(), share, kTotal, span, kRate, kRate / 140);
  CHECK(in.agreement > 0.99);
  CHECK(handover::verdict(in).ok());

  // A twentieth of a period off is let through (with eight harmonics the
  // high ones part first: an eighth of a period agrees 0.37).
  const auto near = voice(f0, period / 20.0);
  const auto slight = handover::measure(near.data(), recorded.data(), share, kTotal, span, kRate, kRate / 140);
  std::printf("  a twentieth of a period late: agree %+.2f\n", slight.agreement);
  CHECK(slight.agreement > handover::kInPhase);
  CHECK(handover::verdict(slight).ok());
}

// 3. Noise against noise agrees at no shift and has nothing to line up; a
// voice against noise neither.
void whatCannotBeLinedUpIsNotOutOfPhase()
{
  const auto share = shareOf(5000, 12000, 247);
  const auto span = handover::spans(share, 0, kTotal).front();
  const auto a = noise(0.05f, 3), b = noise(0.05f, 11);
  const auto hiss = handover::measure(a.data(), b.data(), share, kTotal, span, kRate, kRate / 140);
  std::printf("  noise against noise: agree %+.2f, best %+.2f, alike %.2f / %.2f\n", hiss.agreement,
              hiss.best, hiss.renderPeriodic, hiss.recordedPeriodic);
  CHECK(hiss.agreement < handover::kInPhase);
  CHECK(!handover::verdict(hiss).outOfPhase);

  const auto sung = voice(300.0, 0.0, 0.03);
  const auto apart = handover::measure(sung.data(), b.data(), share, kTotal, span, kRate, kRate / 140);
  std::printf("  a voice against noise: agree %+.2f, best %+.2f\n", apart.agreement, apart.best);
  CHECK(apart.best < handover::kAlignable);
  CHECK(!handover::verdict(apart).outOfPhase);

  // A voice against a faint one half a period off under noise: more alike
  // at another shift, but not alike enough to be the same voice.
  auto buried = noise(0.07f, 21);
  const auto faint = voice(300.0, kRate / 300.0 / 2.0, 0.02);
  for (size_t i = 0; i < buried.size(); ++i)
    buried[i] += faint[i];
  const auto under = handover::measure(sung.data(), buried.data(), share, kTotal, span, kRate, kRate / 140);
  std::printf("  a voice against a faint one under noise: agree %+.2f, best %+.2f\n", under.agreement, under.best);
  CHECK(under.agreement < handover::kInPhase);
  CHECK(under.best - under.agreement >= handover::kToGain);
  CHECK(under.best < handover::kAlignable);
  CHECK(!handover::verdict(under).outOfPhase);
}

// 4. A voice in the render where the recording has none yet is out of level;
// both too quiet to hear are not.
void aVoiceOnOneSideOnlyIsOutOfLevel()
{
  const auto share = shareOf(5000, 12000, 247);
  const auto span = handover::spans(share, 0, kTotal).front();
  const auto sung = voice(380.0, 0.0, 0.01);     // about -45 dB under 1 kHz
  const auto hiss = noise(0.0005f, 5);           // about -75 dB
  const auto early = handover::measure(sung.data(), hiss.data(), share, kTotal, span, kRate, kRate / 140);
  std::printf("  voice against hiss: under 1 kHz %.1f and %.1f dB\n", early.renderLowDb, early.recordedLowDb);
  CHECK(early.renderLowDb - early.recordedLowDb > 20.0);
  CHECK(handover::verdict(early).outOfLevel);
  // The other way round as well.
  const auto lateOne = handover::measure(hiss.data(), sung.data(), share, kTotal, span, kRate, kRate / 140);
  CHECK(handover::verdict(lateOne).outOfLevel);

  const auto faint = voice(380.0, 0.0, 0.00002); // about -100 dB
  const auto silence = std::vector<float>(static_cast<size_t>(kTotal), 0.0f);
  const auto unheard = handover::measure(faint.data(), silence.data(), share, kTotal, span, kRate, kRate / 140);
  CHECK(unheard.renderLowDb < handover::kHeardDb);
  CHECK(!handover::verdict(unheard).outOfLevel);

  // 5 dB apart is the same sound; 8 dB is not.
  const auto louder = voice(380.0, 0.0, 0.01 * std::pow(10.0, 5.0 / 20.0));
  const auto more = voice(380.0, 0.0, 0.01 * std::pow(10.0, 8.0 / 20.0));
  CHECK(!handover::verdict(handover::measure(louder.data(), sung.data(), share, kTotal, span, kRate, kRate / 140)).outOfLevel);
  CHECK(handover::verdict(handover::measure(more.data(), sung.data(), share, kTotal, span, kRate, kRate / 140)).outOfLevel);
}

// 5. Measured as if the handover lay later: the levels are those there.
void movedMeasuresThere()
{
  // The recording's voice starts at 8000; the render's is there all along.
  auto recorded = voice(380.0, 0.0, 0.01);
  for (int i = 0; i < 8000; ++i)
    recorded[static_cast<size_t>(i)] = 0.0f;
  const auto render = voice(380.0, 0.0, 0.01);
  const auto share = shareOf(5000, 16000, 247);
  const auto span = handover::spans(share, 0, kTotal).front();
  const auto here = handover::measure(render.data(), recorded.data(), share, kTotal, span, kRate, 0, 0);
  const auto there = handover::measure(render.data(), recorded.data(), share, kTotal, span, kRate, 0, 4000);
  CHECK(handover::verdict(here).outOfLevel);
  CHECK(handover::verdict(there).ok());
  CHECK(there.agreement > 0.99);
}

// 6. The fit: the shift at which a late render agrees, and of the shifts a
// period apart the one nearest what its neighbour has; within a range, the
// best there is in it.
void theFitFindsTheShiftNearestItsNeighbour()
{
  const double f0 = 380.0, period = kRate / f0; // 116 samples
  const auto recorded = voice(f0);
  // The render 37 samples early: read 37 samples earlier it agrees.
  const auto render = voice(f0, -37.0);
  std::vector<float> turned(render.size(), 0.0f); // no angle is asked for
  const int centre = 9000, half = 124;

  const auto free = handover::fit(recorded.data(), render.data(), turned.data(), kTotal, centre, half,
                                  -300.0, 300.0, 0.0, 0.0, 0.0, 0.0, 0.03);
  std::printf("  fit: lag %+.0f score %.3f\n", free.lag, free.score);
  CHECK(std::abs(free.lag - 37.0) <= 1.0);
  CHECK(free.score > 0.98);

  const auto near = handover::fit(recorded.data(), render.data(), turned.data(), kTotal, centre, half,
                                  -300.0, 300.0, 0.0, 0.0, 140.0, 0.0, 0.03);
  std::printf("  near 140: lag %+.0f score %.3f\n", near.lag, near.score);
  CHECK(std::abs(near.lag - (37.0 + period)) <= 1.5);
  CHECK(near.score > 0.98);

  const auto other = handover::fit(recorded.data(), render.data(), turned.data(), kTotal, centre, half,
                                   -300.0, 300.0, 0.0, 0.0, -90.0, 0.0, 0.03);
  CHECK(std::abs(other.lag - (37.0 - period)) <= 1.5);

  // Held to a range without any of them: the best in it, and it says so.
  const auto held = handover::fit(recorded.data(), render.data(), turned.data(), kTotal, centre, half,
                                  -10.0, 10.0, 0.0, 0.0, 0.0, 0.0, 0.03);
  std::printf("  held to +-10: lag %+.0f score %.3f\n", held.lag, held.score);
  CHECK(held.lag >= -10.0 && held.lag <= 10.0);
  CHECK(held.score < free.score - 0.3);

  // Silence on either side: nothing to fit, the neighbour's shift stands.
  const std::vector<float> silence(static_cast<size_t>(kTotal), 0.0f);
  const auto none = handover::fit(silence.data(), render.data(), turned.data(), kTotal, centre, half,
                                  -300.0, 300.0, 0.0, 0.0, 25.0, 0.0, 0.03);
  CHECK(none.lag == 25.0 && none.score == 0.0);

  // A vowel coming in, half as loud again each period, the render 20
  // samples early. Two periods earlier still it lines up as well and is more
  // than twice as loud as what it meets: by the correlation that shift is
  // as good (and, the nearer one to the neighbour's, was taken); by the mix
  // it is not.
  {
    const double grow = std::log(1.5) / period;
    auto rising = recorded, risingRender = render;
    const auto plain = voice(f0), early = voice(f0, -20.0);
    for (int i = 0; i < kTotal; ++i)
    {
      const double level = 0.05 * std::exp(grow * (i - centre));
      rising[static_cast<size_t>(i)] = static_cast<float>(level * plain[static_cast<size_t>(i)]);
      risingRender[static_cast<size_t>(i)] =
          static_cast<float>(0.05 * std::exp(grow * (i + 20 - centre)) * early[static_cast<size_t>(i)]);
    }
    const double wrong = 20.0 - 2.0 * period;
    const auto blind = handover::fit(rising.data(), risingRender.data(), turned.data(), kTotal, centre, half,
                                     -300.0, 300.0, 0.0, 0.0, wrong, 0.0, 0.03, true);
    const auto seeing = handover::fit(rising.data(), risingRender.data(), turned.data(), kTotal, centre, half,
                                      -300.0, 300.0, 0.0, 0.0, wrong, 0.0, 0.03);
    std::printf("  a vowel coming in: by the correlation lag %+.0f (%.3f), by the mix lag %+.0f (%.3f)\n",
                blind.lag, blind.score, seeing.lag, seeing.score);
    CHECK(std::abs(blind.lag - wrong) <= 1.5);
    CHECK(std::abs(seeing.lag - 20.0) <= 1.0);
    CHECK(seeing.score > 0.98);
  }
}

// 7. How far a shift is looked for: three quarters of a voice's period, all
// there is where there is no one period.
void reachFollowsTheVoice()
{
  CHECK(handover::reach(0.9, 100.0, 40, 320) == 77);
  CHECK(handover::reach(0.9, 40.0, 40, 320) == 40);
  CHECK(handover::reach(0.9, 600.0, 40, 320) == 320);
  CHECK(handover::reach(0.3, 100.0, 40, 320) == 320);
  CHECK(handover::reach(0.9, 0.0, 40, 320) == 320);
}
} // namespace

int main()
{
  handoversAreWhereBothAreHeard();
  aVoiceHalfAPeriodOffIsOutOfPhase();
  whatCannotBeLinedUpIsNotOutOfPhase();
  aVoiceOnOneSideOnlyIsOutOfLevel();
  movedMeasuresThere();
  theFitFindsTheShiftNearestItsNeighbour();
  reachFollowsTheVoice();
  std::printf("HandoverCheckTests passed\n");
  return 0;
}
