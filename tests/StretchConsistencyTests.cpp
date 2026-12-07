// The stretched voice's level back (StretchConsistency.h): every frame of the
// stretch brought back to the recording's magnitude at the place the map
// reads it, by Griffin-Lim rounds started from signalsmith's phases.
#include "TestAssert.h"

#include "../Source/Audio/Synthesis/StretchConsistency.h"
#include "../Source/Audio/Synthesis/WarpedSource.h"
#include "../Source/Audio/WarpMap.h"

#include <cstring>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kRate = 44100.0;
constexpr int kHop = 512;

// A sung tone: 330 Hz with a wide vibrato, ±150 cents at 6 Hz, harmonics up
// to 15 kHz falling as 1/k^0.7 - where the pitch moves, as in a voice.
std::vector<float> vibratoVoice(int samples)
{
  std::vector<float> out(static_cast<size_t>(samples));
  double phase = 0.0;
  for (int i = 0; i < samples; ++i)
  {
    const double t = i / kRate;
    const double f0 = 330.0 * std::pow(2.0, 1.5 / 12.0 * std::sin(2 * kPi * 6.0 * t));
    phase += 2 * kPi * f0 / kRate;
    double v = 0.0;
    for (int k = 1; k * f0 < 15000.0; ++k)
      v += std::sin(k * phase + 0.3 * k) / std::pow(k, 0.7);
    out[static_cast<size_t>(i)] = static_cast<float>(0.05 * v);
  }
  return out;
}

struct Noise
{
  std::uint32_t state = 777u;
  float next()
  {
    state = state * 1664525u + 1013904223u;
    return static_cast<float>(state >> 8) / 8388608.0f - 1.0f;
  }
};

// Mean power per sample between `low` and `high` Hz over [from, to), in dB.
double bandDb(const std::vector<float> &x, int from, int to, double low, double high)
{
  constexpr int kOrder = 11, kSize = 1 << kOrder;
  juce::dsp::FFT fft(kOrder);
  std::vector<float> buffer(2 * kSize);
  double energy = 0.0;
  int frames = 0;
  for (int at = from; at + kSize <= to; at += kSize / 4, ++frames)
  {
    std::fill(buffer.begin(), buffer.end(), 0.0f);
    for (int i = 0; i < kSize; ++i)
      buffer[static_cast<size_t>(i)] =
          x[static_cast<size_t>(at + i)] *
          static_cast<float>(0.5 - 0.5 * std::cos(2 * kPi * i / kSize));
    fft.performFrequencyOnlyForwardTransform(buffer.data());
    for (int k = 0; k <= kSize / 2; ++k)
    {
      const double hz = k * kRate / kSize;
      if (hz >= low && hz < high)
        energy += static_cast<double>(buffer[static_cast<size_t>(k)]) * buffer[static_cast<size_t>(k)];
    }
  }
  return 10.0 * std::log10(energy / std::max(1, frames) + 1.0e-30);
}

// The voice 1.0 .. 3.0 s stretched to 1.0 .. 3.5 s (1.25x).
warp::WarpMap stretchedMap(int samples)
{
  const double second = kRate / kHop;
  warp::WarpMap map(static_cast<double>(samples) / kHop);
  map.addAnchorAtSource(1.0 * second);
  const int k = map.addAnchorAtSource(3.0 * second);
  map.moveAnchor(k, 3.5 * second);
  return map;
}

std::vector<float> render(const std::vector<float> &source, const warp::WarpMap &map, int rounds,
                          int outputSamples)
{
  warp::WarpedSourceSettings settings;
  settings.consistencyRounds = rounds;
  std::vector<float> out(static_cast<size_t>(outputSamples));
  warp::renderWarpedSource(source.data(), static_cast<int>(source.size()), map, out.data(),
                           outputSamples, settings);
  return out;
}

void stretchedVoiceKeepsItsHighBand()
{
  const auto source = vibratoVoice(static_cast<int>(4.0 * kRate));
  const auto map = stretchedMap(static_cast<int>(source.size()));
  const int outputSamples = static_cast<int>(4.5 * kRate);
  const auto plain = render(source, map, 0, outputSamples);
  const auto restored = render(source, map, stretchconsistency::kRounds, outputSamples);

  // The source 1.2 .. 2.8 s is what plays at 1.25 .. 3.25 s.
  const int sourceFrom = static_cast<int>(1.2 * kRate), sourceTo = static_cast<int>(2.8 * kRate);
  const int outFrom = static_cast<int>(1.25 * kRate), outTo = static_cast<int>(3.25 * kRate);
  for (const auto band : {std::pair<double, double>{4000.0, 8000.0}, {8000.0, 15000.0}})
  {
    const double want = bandDb(source, sourceFrom, sourceTo, band.first, band.second);
    const double before = bandDb(plain, outFrom, outTo, band.first, band.second) - want;
    const double after = bandDb(restored, outFrom, outTo, band.first, band.second) - want;
    std::printf("%5.0f - %5.0f Hz off the recording: signalsmith %+.2f dB, restored %+.2f dB\n",
                band.first, band.second, before, after);
    CHECK(before < -0.2);               // the loss being restored is there
    CHECK(std::abs(after) < 0.15);      // and gone
    CHECK(std::abs(after) < std::abs(before) * 0.5);
  }
  // The low band, where nothing was lost, stays.
  const double want = bandDb(source, sourceFrom, sourceTo, 200.0, 2000.0);
  const double after = bandDb(restored, outFrom, outTo, 200.0, 2000.0) - want;
  std::printf("  200 -  2000 Hz off the recording: restored %+.2f dB\n", after);
  CHECK(std::abs(after) < 0.15);
}

void unstretchedFramesAreTheRecording()
{
  // The map reads the recording as it is: whatever was rendered, the
  // result away from the ends is the recording itself.
  const auto source = vibratoVoice(static_cast<int>(1.0 * kRate));
  std::vector<float> rendered(source.size());
  Noise noise;
  for (auto &v : rendered)
    v = 0.1f * noise.next();
  const int count = static_cast<int>(rendered.size());
  stretchconsistency::restore(rendered.data(), 0, count, source.data(), count,
                              [](double n) { return n; }, kRate);
  const int size = 1 << stretchconsistency::orderFor(kRate);
  double worst = 0.0;
  for (int i = size; i < count - size; ++i)
    worst = std::max(worst, static_cast<double>(std::abs(rendered[static_cast<size_t>(i)] -
                                                         source[static_cast<size_t>(i)])));
  std::printf("ratio 1: largest difference from the recording %.2e\n", worst);
  CHECK(worst < 1.0e-4);
}

void noRoundsLeavesTheRenderAsItIs()
{
  const auto source = vibratoVoice(static_cast<int>(1.0 * kRate));
  auto rendered = source;
  Noise noise;
  for (auto &v : rendered)
    v += 0.1f * noise.next();
  const auto before = rendered;
  const int count = static_cast<int>(rendered.size());
  stretchconsistency::restore(rendered.data(), 0, count, source.data(), count,
                              [](double n) { return n; }, kRate, 0);
  CHECK(rendered == before);
}

void piecesJoinWithoutASeam()
{
  // A long stretch (1.2x across 12 s of voice) as signalsmith renders it,
  // restored a piece at a time; done in one piece is the reference the
  // joined pieces should match.
  const auto source = vibratoVoice(static_cast<int>(16.0 * kRate));
  const double second = kRate / kHop;
  warp::WarpMap map(static_cast<double>(source.size()) / kHop);
  map.addAnchorAtSource(1.0 * second);
  const int k = map.addAnchorAtSource(13.0 * second);
  map.moveAnchor(k, 15.4 * second);
  const int count = static_cast<int>(17.0 * kRate);
  const auto rendered = render(source, map, 0, count);
  const auto inputAt = [&map](double n) { return map.sourceAt(n / kHop) * kHop; };

  auto pieces = rendered;
  const auto started = std::chrono::steady_clock::now();
  stretchconsistency::restore(pieces.data(), 0, count, source.data(),
                              static_cast<int>(source.size()), inputAt, kRate);
  std::printf("%d rounds over %.0f s: %.0f ms\n", stretchconsistency::kRounds, count / kRate,
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
  const stretchconsistency::detail::Frames f(stretchconsistency::orderFor(kRate));
  juce::dsp::FFT fft(f.order);
  const auto whole = stretchconsistency::detail::chunk(
      rendered.data(), 0, count, source.data(), static_cast<int>(source.size()), inputAt, 0,
      count, stretchconsistency::kRounds, f, fft);
  // Around joins (every 3 s) and between them: the difference against the
  // level there.
  for (const double seconds : {3.0, 4.5, 6.0, 7.5, 9.0, 12.0, 13.5})
  {
    const int at = static_cast<int>(seconds * kRate);
    double difference = 0.0, level = 0.0;
    for (int i = at - 2 * f.size; i < at + 3 * f.size; ++i)
    {
      const double d = pieces[static_cast<size_t>(i)] - whole[static_cast<size_t>(i)];
      difference += d * d;
      level += static_cast<double>(whole[static_cast<size_t>(i)]) * whole[static_cast<size_t>(i)];
    }
    const double db = 10.0 * std::log10(difference / level + 1.0e-30);
    const double across = bandDb(pieces, at - f.size / 2, at + 3 * f.size / 2, 4000.0, 15000.0);
    const double wholeAcross = bandDb(whole, at - f.size / 2, at + 3 * f.size / 2, 4000.0, 15000.0);
    std::printf("join at %.1f s: %.1f dB off the result in one piece; 4 - 15 kHz across it %+.2f dB\n",
                seconds, db, across - wholeAcross);
    CHECK(db < -50.0);
  }
}
// A chunk's frames spread over any number of threads: the same bits as on
// one (the frames are added up in their order whatever thread made them).
// Frames at ratio 1 (before 1 s) and stretched ones both.
void anyNumberOfThreadsGivesTheSameBits()
{
  const auto source = vibratoVoice(static_cast<int>(6.0 * kRate));
  const double second = kRate / kHop;
  warp::WarpMap map(static_cast<double>(source.size()) / kHop);
  map.addAnchorAtSource(1.0 * second);
  const int k = map.addAnchorAtSource(4.0 * second);
  map.moveAnchor(k, 4.6 * second);
  const int count = static_cast<int>(6.0 * kRate);
  const auto rendered = render(source, map, 0, count);
  const auto inputAt = [&map](double n) { return map.sourceAt(n / kHop) * kHop; };
  const stretchconsistency::detail::Frames f(stretchconsistency::orderFor(kRate));
  const auto onThreads = [&](int threads) {
    juce::dsp::FFT fft(f.order);
    const auto started = std::chrono::steady_clock::now();
    auto out = stretchconsistency::detail::chunk(
        rendered.data(), 0, count, source.data(), static_cast<int>(source.size()), inputAt,
        static_cast<int>(0.5 * kRate), static_cast<int>(3.0 * kRate), 8, f, fft, {}, threads);
    std::printf("  %d thread(s): %.1f ms\n", threads,
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
    return out;
  };
  const auto one = onThreads(1);
  for (const int threads : {2, 3, 4, 7})
  {
    const auto many = onThreads(threads);
    CHECK(many.size() == one.size());
    CHECK(std::memcmp(many.data(), one.data(), one.size() * sizeof(float)) == 0);
  }
}

// The pieces restore() cuts a run into stay inside it, whatever its length
// - also when the last one is shorter than the overlap, where the one before
// it used to keep, and read, past the end (2026-12-07: two blocks restored
// side by side then wrote into each other) - and their weights add up to 1
// at every sample.
void piecesStayInsideTheRun()
{
  const stretchconsistency::detail::Frames f(stretchconsistency::orderFor(kRate));
  const int margin = 2 * f.size, overlap = f.size;
  const int step = (std::max(4 * f.size, static_cast<int>(stretchconsistency::kChunkSeconds * kRate)) /
                    f.hop) * f.hop;
  int checked = 0;
  for (const int count : {4 * f.size, step - 1, step, step + 1, step + overlap / 2, step + overlap - 1,
                          step + overlap, 2 * step + 7, 3 * step + overlap / 3, 5 * step + 1})
  {
    const int first = 1000, last = first + count;
    const auto plan = stretchconsistency::detail::pieces(first, count, step, overlap, margin);
    std::vector<double> sum(static_cast<size_t>(count), 0.0);
    for (const auto &piece : plan)
    {
      CHECK(piece.from >= first && piece.to <= last && piece.from <= piece.a);
      CHECK(piece.keepTo <= last && piece.keepTo <= piece.to); // kept: computed, and inside
      for (int n = piece.a; n < piece.keepTo; ++n)
        sum[static_cast<size_t>(n - first)] += stretchconsistency::detail::weightAt(piece, n, overlap);
    }
    for (int i = 0; i < count; ++i)
      CHECK(std::abs(sum[static_cast<size_t>(i)] - 1.0) < 1.0e-9);
    ++checked;
  }
  std::printf("pieces inside the run and adding up to 1: %d lengths\n", checked);
}
} // namespace

int main()
{
  piecesStayInsideTheRun();
  anyNumberOfThreadsGivesTheSameBits();
  stretchedVoiceKeepsItsHighBand();
  unstretchedFramesAreTheRecording();
  noRoundsLeavesTheRenderAsItIs();
  piecesJoinWithoutASeam();
  std::printf("StretchConsistencyTests passed\n");
  return 0;
}
