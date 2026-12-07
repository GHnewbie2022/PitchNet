#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// The standalone's click while the transport plays (spec editing-ui.md,
// "播放時的節拍聲"; audition-and-playback.md section 5c). The click is a
// function of the place on the transport: beat k starts on sample
// round((origin + k * beat) * rate), the first beat of each bar with the
// higher sound. Nothing is kept per block, so the voice, the loop, the
// limiter's read-ahead and the stop fade all read it the same way.
namespace metronome {

// The sounds and the beats, at one rate (the device's). Built on the
// message thread (AudioEngine::setMetronomeTiming), read on the audio
// thread.
struct Track {
  std::vector<float> accent; // the bar's first beat
  std::vector<float> beat;   // the others
  int rate = 0;
  double beatSamples = 0.0;   // one beat, in samples
  double originSamples = 0.0; // the first bar's first beat, in samples
  int beatsPerBar = 4;

  bool valid() const { return rate > 0 && beatSamples >= 1.0 && beatsPerBar > 0; }

  int64_t beatStart(int64_t k) const {
    return static_cast<int64_t>(std::llround(originSamples + static_cast<double>(k) * beatSamples));
  }
  bool isAccent(int64_t k) const {
    const int64_t m = ((k % beatsPerBar) + beatsPerBar) % beatsPerBar;
    return m == 0;
  }

  // What is heard at sample `at`: every click that has begun at or before
  // it and is not over, counting only clicks that begin in [from, until).
  // `from`: where this pass of the transport began (a click begun before
  // the playback started, or before the loop's start, is not heard from
  // half way - it would start with a cut). `until`: the loop's end (a beat
  // on the loop's end belongs to the next pass, at the loop's start).
  float valueAt(int64_t at, int64_t from, int64_t until) const {
    if (!valid() || at < from)
      return 0.0f;
    const int64_t longest = static_cast<int64_t>(std::max(accent.size(), beat.size()));
    const auto beatAt = [this](double sample) {
      return static_cast<int64_t>(std::floor((sample - originSamples) / beatSamples));
    };
    const int64_t first = beatAt(static_cast<double>(at - longest)) - 1;
    const int64_t last = beatAt(static_cast<double>(at)) + 1;
    float value = 0.0f;
    // (Nothing before the first bar: the grid and the ruler begin there too.)
    for (int64_t k = std::max<int64_t>(0, first); k <= last; ++k) {
      const int64_t start = beatStart(k);
      if (start > at || start < from || start >= until)
        continue;
      const auto &sound = isAccent(k) ? accent : beat;
      const int64_t offset = at - start;
      if (offset < static_cast<int64_t>(sound.size()))
        value += sound[static_cast<size_t>(offset)];
    }
    return value;
  }
};

// How long a beat is, as the ruler and the grid count it: the tempo held
// to 20-300 BPM, a beat being a 1/denominator note.
inline double beatSeconds(double bpm, int denominator) {
  const double held = std::clamp(bpm, 20.0, 300.0);
  return (60.0 / held) * (4.0 / static_cast<double>(std::max(1, denominator)));
}

// A seek or a loop's start lands up to this many samples after a beat it
// was meant to be on (seconds to samples, truncated): that beat's click is
// still heard.
inline constexpr int64_t kStartTolerance = 2;

// The level the click is set to (dB). Its own range, as the slider shows.
inline constexpr float kMinDb = -40.0f;
inline constexpr float kMaxDb = 0.0f;
inline constexpr float kDefaultDb = -6.0f;
inline float gainForDb(float dB) {
  if (dB <= kMinDb)
    return 0.0f;
  return std::pow(10.0f, std::min(dB, kMaxDb) / 20.0f);
}

} // namespace metronome
