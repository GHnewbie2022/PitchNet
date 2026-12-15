#pragma once

#include <cmath>
#include <vector>

// The pitch curve between notes. Inside a note the curve is the note's pitch
// with the recording's own movement on it; outside any note it is flat, the
// pitch of the note as it is named. A voice does not end where its note is
// drawn to end: the breath a word dies into goes on for 50 ms and more, still
// rendered while the render hands over to the recording, and the curve fell
// there from where the voice was to the note's name in one frame - 137 cents
// at the end of "na" (晚餐歌 0:19.33 at 1.40x), where the vocoder, on a voice
// at -50 dB, went 2.5 semitones down and 6 up in seven periods (the user,
// 2026-12-15: "尾音有抖抖的感覺，原始錄音沒有"). 69 of that song's 678 notes
// ended on such a step of 50 cents or more.
//
// Outside the notes the curve goes on as the recording does, from where the
// note left it: the note's last pitch, moved as the recording moves from
// there (and the same before a note, back from its first pitch). Between two
// notes the two meet half way, each fading into the other.
namespace gappitch {

// curve, recorded: Hz per frame, 0 where there is none. inNote: the frame is
// inside a note that is no rest.
inline std::vector<float> through(const std::vector<float> &curve, const std::vector<float> &recorded,
                                  const std::vector<char> &inNote) {
  std::vector<float> out = curve;
  const int count = static_cast<int>(curve.size());
  if (static_cast<int>(recorded.size()) < count || static_cast<int>(inNote.size()) < count)
    return out;
  const auto has = [&](int k) { return curve[static_cast<size_t>(k)] > 0.0f && recorded[static_cast<size_t>(k)] > 0.0f; };
  int a = 0;
  while (a < count) {
    if (inNote[static_cast<size_t>(a)]) {
      ++a;
      continue;
    }
    int b = a;
    while (b < count && !inNote[static_cast<size_t>(b)])
      ++b;
    // The gap [a, b). From the note before it, as far as the recording has a
    // pitch; from the note after it, back as far.
    const bool before = a > 0 && has(a - 1), after = b < count && has(b);
    int reachedFrom = a, reachedBack = b;
    if (before)
      while (reachedFrom < b && recorded[static_cast<size_t>(reachedFrom)] > 0.0f && curve[static_cast<size_t>(reachedFrom)] > 0.0f)
        ++reachedFrom;
    if (after)
      while (reachedBack > a && recorded[static_cast<size_t>(reachedBack - 1)] > 0.0f && curve[static_cast<size_t>(reachedBack - 1)] > 0.0f)
        --reachedBack;
    for (int k = a; k < b; ++k) {
      const bool f = before && k < reachedFrom, r = after && k >= reachedBack;
      if (!f && !r)
        continue;
      const double rec = recorded[static_cast<size_t>(k)];
      const double fromBefore = f ? static_cast<double>(curve[static_cast<size_t>(a - 1)]) * rec / recorded[static_cast<size_t>(a - 1)] : 0.0;
      const double fromAfter = r ? static_cast<double>(curve[static_cast<size_t>(b)]) * rec / recorded[static_cast<size_t>(b)] : 0.0;
      double value = f ? fromBefore : fromAfter;
      if (f && r) {
        // Both reach: the one nearer its own note counts for more.
        const double along = (k - a + 1.0) / (b - a + 1.0);
        value = fromBefore * std::pow(fromAfter / fromBefore, along);
      }
      out[static_cast<size_t>(k)] = static_cast<float>(value);
    }
    a = b;
  }
  return out;
}

} // namespace gappitch
