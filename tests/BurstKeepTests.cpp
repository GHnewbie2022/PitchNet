// A burst plays as the warp layer lays it out, from top to bottom
// (BurstKeep.h): where the bursts are found, how far each reaches, and how
// much of the recording each sample takes.
#include "TestAssert.h"

#include "../Source/Audio/Synthesis/BurstKeep.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
constexpr int kRate = 44100;
constexpr double kPitch = 220.0;
int ms(double t) { return static_cast<int>(std::lround(t * kRate / 1000.0)); }
double period(int) { return kRate / kPitch; }

// A voice with harmonics up to 5 kHz over [from, to) (ms).
void voice(std::vector<float> &x, double from, double to, double topHz = 5000.0)
{
  for (int i = ms(from); i < ms(to) && i < static_cast<int>(x.size()); ++i)
    for (int h = 1; h * kPitch <= topHz; ++h)
      x[static_cast<size_t>(i)] +=
          static_cast<float>(0.02 * std::sin(2 * 3.14159265358979 * h * kPitch * i / kRate));
}
void noise(std::vector<float> &x, double from, double to, double level, unsigned seed = 7u)
{
  unsigned state = seed;
  for (int i = ms(from); i < ms(to) && i < static_cast<int>(x.size()); ++i)
  {
    state = state * 1664525u + 1013904223u;
    x[static_cast<size_t>(i)] += static_cast<float>(level * (static_cast<double>(state >> 8) / 8388608.0 - 1.0));
  }
}
// The stretches that start after the first 100 ms (a voice that starts at
// sample 0 is a hard attack there, and a burst by rights) where the
// recording is taken above 1 kHz (`whole` false) or under it as well.
std::vector<burstkeep::Burst> later(std::vector<burstkeep::Burst> bursts, bool whole = false)
{
  std::vector<burstkeep::Burst> out;
  for (const auto &burst : bursts)
    if (burst.from > ms(100) && burst.whole == whole)
      out.push_back(burst);
  return out;
}
std::vector<float> blank(double length) { return std::vector<float>(static_cast<size_t>(ms(length)), 0.0f); }
} // namespace

int main()
{
  // 1. vowel, a silent closure, a 5 ms burst, vowel: one burst, back
  //    through the closure and not on into the vowel; under 1 kHz the
  //    recording's too, from inside the closure to the vowel.
  {
    auto x = blank(500);
    voice(x, 0, 200);
    noise(x, 250, 255, 0.3);
    voice(x, 255, 500);
    const auto found = burstkeep::find(x, kRate, period);
    const auto bursts = later(found), under = later(found, true);
    CHECK(bursts.size() == 1 && under.size() == 1);
    CHECK(bursts[0].from <= ms(240) && bursts[0].from >= ms(200));
    CHECK(bursts[0].to >= ms(254) && bursts[0].to <= ms(263));
    CHECK(under[0].from >= ms(200) && under[0].from <= ms(250));
    CHECK(under[0].to >= ms(254) && under[0].to <= ms(263));
  }
  // 1b. the vowel's lows go on 20 ms into the closure: under 1 kHz the
  //     recording starts after them, where the closure is quiet.
  {
    auto x = blank(500);
    voice(x, 0, 200);
    voice(x, 200, 220, 500.0);
    noise(x, 250, 255, 0.3);
    voice(x, 255, 500);
    const auto found = burstkeep::find(x, kRate, period);
    const auto bursts = later(found), under = later(found, true);
    CHECK(bursts.size() == 1 && under.size() == 1);
    CHECK(bursts[0].from <= ms(225));
    CHECK(under[0].from >= ms(220) && under[0].from <= ms(250));
  }
  // 1c. the closure is quietest 15 to 30 ms before the burst, with a faint
  //     hiss after that: under 1 kHz the recording starts in the quiet.
  {
    auto x = blank(500);
    voice(x, 0, 200);
    voice(x, 200, 220, 500.0);
    noise(x, 235, 250, 0.0001, 31u); // under what is heard: no burst of its own
    noise(x, 250, 255, 0.3);
    voice(x, 255, 500);
    const auto under = later(burstkeep::find(x, kRate, period), true);
    CHECK(under.size() == 1);
    CHECK(under[0].from >= ms(220) && under[0].from <= ms(236));
  }
  // 2. a voice under 1 kHz going on through the closure and the burst,
  //    louder down there than the burst is: only what lies above it is the
  //    recording's.
  {
    auto x = blank(500);
    voice(x, 0, 200);
    for (int times = 0; times < 4; ++times)
      voice(x, 200, 255, 500.0);
    noise(x, 250, 255, 0.3);
    voice(x, 255, 500);
    const auto found = burstkeep::find(x, kRate, period);
    CHECK(later(found).size() == 1 && later(found, true).empty());
  }
  // 2b. a murmur under the closure, 30 dB under the burst's own lows: the
  //     burst is the recording's at every frequency all the same.
  {
    auto x = blank(500);
    voice(x, 0, 200);
    for (int i = ms(200); i < ms(255); ++i)
      x[static_cast<size_t>(i)] += static_cast<float>(0.0005 * std::sin(2 * 3.14159265358979 * kPitch * i / kRate));
    noise(x, 250, 255, 0.3);
    voice(x, 255, 500);
    const auto found = burstkeep::find(x, kRate, period);
    CHECK(later(found).size() == 1 && later(found, true).size() == 1);
  }
  // 2c. a vowel opening out of an "m": the murmur under 500 Hz, then the
  //     whole voice, 12 dB louder under 1 kHz than the murmur was. It rises
  //     like a burst above 1 kHz and is that voice going on: under 1 kHz
  //     nothing is the recording's (the user, 2026-12-14: the head of the
  //     vowel broke where it was).
  {
    auto x = blank(500);
    voice(x, 0, 250, 500.0);
    for (int times = 0; times < 4; ++times)
      voice(x, 250, 500);
    const auto found = burstkeep::find(x, kRate, period);
    std::printf("  m into a: %zu above, %zu whole\n", later(found).size(), later(found, true).size());
    CHECK(later(found).size() == 1 && later(found, true).empty());
  }
  // 2d. the same rise with noise under it in place of the voice going on
  //     (a "t" after a murmur as loud as that "m"): the lows are the
  //     recording's.
  {
    auto x = blank(500);
    voice(x, 0, 250, 500.0);
    noise(x, 250, 262, 0.3);
    voice(x, 262, 500);
    const auto found = burstkeep::find(x, kRate, period);
    std::printf("  t after a murmur: %zu above, %zu whole\n", later(found).size(), later(found, true).size());
    CHECK(later(found, true).size() == 1);
  }
  // 2e. a vowel's own first periods after a "t": the voice starts two
  //     periods before its highs rise. The burst's lows are the recording's,
  //     the vowel's are not.
  {
    auto x = blank(500);
    voice(x, 0, 200);
    noise(x, 240, 245, 0.3);
    voice(x, 260, 270, 500.0);
    for (int times = 0; times < 4; ++times)
      voice(x, 270, 500);
    const auto under = later(burstkeep::find(x, kRate, period), true);
    std::printf("  ta: %zu whole", under.size());
    for (const auto &u : under)
      std::printf(" [%.1f, %.1f) ms", u.from * 1000.0 / kRate, u.to * 1000.0 / kRate);
    std::printf("\n");
    CHECK(under.size() == 1);
    CHECK(under[0].to <= ms(264));
  }
  // 3. a held vowel has none: each of its pulses rises as fast as a burst
  //    does, and was there one period ago.
  {
    auto x = blank(500);
    voice(x, 0, 500);
    CHECK(later(burstkeep::find(x, kRate, period)).empty());
  }
  // 4. a hard attack straight into a vowel is the rise and no more.
  {
    auto x = blank(500);
    voice(x, 250, 500);
    const auto bursts = later(burstkeep::find(x, kRate, period));
    CHECK(bursts.size() == 1);
    CHECK(bursts[0].to > ms(250) && bursts[0].to <= ms(262));
  }
  // 5. two bursts with 8 ms of voice between them are one; with 35 ms of
  //    voice and a closure, two.
  {
    auto x = blank(600);
    voice(x, 0, 200);
    noise(x, 250, 255, 0.3);
    voice(x, 255, 263);
    noise(x, 263, 268, 0.3, 11u);
    voice(x, 268, 600);
    CHECK(later(burstkeep::find(x, kRate, period)).size() == 1);
    auto y = blank(600);
    voice(y, 0, 200);
    noise(y, 250, 255, 0.3);
    voice(y, 255, 290);
    noise(y, 330, 335, 0.3, 11u);
    voice(y, 335, 600);
    CHECK(later(burstkeep::find(y, kRate, period)).size() == 2);
  }
  // 5b. the joining itself: 8 ms apart are one, 20 ms apart two.
  {
    std::vector<burstkeep::Burst> bursts;
    burstkeep::add(bursts, {ms(100), ms(110), false}, kRate);
    burstkeep::add(bursts, {ms(118), ms(125), false}, kRate);
    CHECK(bursts.size() == 1 && bursts[0].from == ms(100) && bursts[0].to == ms(125));
    burstkeep::add(bursts, {ms(145), ms(150), false}, kRate);
    CHECK(bursts.size() == 2);
  }
  // 6. a burst reaches as far as the render is not the recording: the
  //    render's own burst 8 ms early is taken with it, and where the two are
  //    the same nothing moves.
  {
    auto recorded = blank(500);
    voice(recorded, 0, 500, 900.0);
    noise(recorded, 250, 255, 0.3);
    auto render = recorded;
    noise(render, 240, 246, 0.2, 23u);
    std::vector<burstkeep::Burst> bursts{{ms(249), ms(256), false}};
    burstkeep::widen(bursts, render, recorded, kRate, 6000.0, period);
    CHECK(bursts.size() == 1);
    CHECK(bursts[0].from <= ms(241));
    CHECK(bursts[0].to == ms(256));
    std::vector<burstkeep::Burst> same{{ms(249), ms(256), false}};
    burstkeep::widen(same, recorded, recorded, kRate, 6000.0, period);
    CHECK(same[0].from == ms(249) && same[0].to == ms(256));
  }
  // 7. the weights: all of the recording inside a record, in the weight
  //    that is the record's kind, none a fade away - 1 ms above 1 kHz, 4 ms
  //    where it is under it as well.
  {
    std::vector<float> whole, upper;
    burstkeep::weights({{ms(100), ms(110), true}, {ms(200), ms(210), false}}, ms(300), kRate, whole, upper);
    CHECK(whole[static_cast<size_t>(ms(105))] == 1.0f && upper[static_cast<size_t>(ms(105))] == 0.0f);
    CHECK(upper[static_cast<size_t>(ms(205))] == 1.0f && whole[static_cast<size_t>(ms(205))] == 0.0f);
    CHECK(upper[static_cast<size_t>(ms(200))] == 1.0f && upper[static_cast<size_t>(ms(210) - 1)] == 1.0f);
    CHECK(upper[static_cast<size_t>(ms(198))] == 0.0f && upper[static_cast<size_t>(ms(212))] == 0.0f);
    CHECK(upper[static_cast<size_t>(ms(200) - 10)] > 0.0f && upper[static_cast<size_t>(ms(200) - 10)] < 1.0f);
    CHECK(whole[static_cast<size_t>(ms(98))] > 0.0f && whole[static_cast<size_t>(ms(98))] < 1.0f);
    CHECK(whole[static_cast<size_t>(ms(95))] == 0.0f && whole[static_cast<size_t>(ms(115))] == 0.0f);
  }
  // 8. the render's share gives way to the bursts kept at every frequency,
  //    and a sliver of render left between one and a stretch of recording
  //    goes with it; one long enough to be a voice stays, and so does a
  //    sliver no burst is at.
  {
    std::vector<float> share(static_cast<size_t>(ms(400)), 1.0f), whole(share.size(), 0.0f);
    for (int i = ms(110); i < ms(150); ++i)
      share[static_cast<size_t>(i)] = 0.0f; // kept as recorded
    for (int i = ms(100); i < ms(104); ++i)
      whole[static_cast<size_t>(i)] = 1.0f; // 6 ms of render after it, then the recording
    for (int i = ms(200); i < ms(210); ++i)
      whole[static_cast<size_t>(i)] = 1.0f;
    for (int i = ms(300); i < ms(320); ++i)
      share[static_cast<size_t>(i)] = 0.0f;
    for (int i = ms(325); i < ms(340); ++i)
      share[static_cast<size_t>(i)] = 0.0f; // 5 ms of render between two stretches, no burst there
    auto yielded = share;
    burstkeep::yield(yielded, whole, kRate);
    CHECK(yielded[static_cast<size_t>(ms(102))] == 0.0f);
    CHECK(yielded[static_cast<size_t>(ms(107))] == 0.0f);
    CHECK(yielded[static_cast<size_t>(ms(205))] == 0.0f);
    CHECK(yielded[static_cast<size_t>(ms(180))] == 1.0f && yielded[static_cast<size_t>(ms(215))] == 1.0f);
    CHECK(yielded[static_cast<size_t>(ms(322))] == 1.0f);
    CHECK(yielded[static_cast<size_t>(ms(50))] == 1.0f);
  }
  std::printf("BurstKeepTests passed\n");
  return 0;
}
