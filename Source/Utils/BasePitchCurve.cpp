#include "BasePitchCurve.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>

// Local constants (to avoid JUCE dependency from Constants.h)
namespace {
constexpr int SAMPLE_RATE = 44100;
constexpr int HOP_SIZE = 512;
constexpr int MIDI_A4 = 69;
constexpr float FREQ_A4 = 440.0f;

inline float midiToFreq(float midi) {
  return FREQ_A4 * std::pow(2.0f, (midi - MIDI_A4) / 12.0f);
}

inline float freqToMidi(float freq) {
  if (freq <= 0.0f)
    return 0.0f;
  return 12.0f * std::log2(freq / FREQ_A4) + MIDI_A4;
}

// The curves worked out last, kept (2026-12-03: a note's edge dragged by
// hand rebuilt the whole song's curve four times at every step of the
// pointer - 10 ms each for a 4 minute song, 40 ms a step, 11 frames a
// second - though a step moves one note's edge). A list of notes that
// differs from a kept one along a short stretch has only that stretch,
// and a kernel's reach either side, convolved again: each millisecond of the
// curve is the same sum of the same values as when all of it is worked out,
// so the curve is the same to the bit.
struct KeptCurve {
  std::vector<double> steps;    // the notes' step function, a value a millisecond
  std::vector<double> smoothed; // convolved with the kernel
  std::uint64_t usedAt = 0;
};
// A step of an edit goes between a few lists (the notes as they were, as
// they are, with every note at its unedited pitch), each a short stretch
// from itself a step ago.
constexpr size_t kKeptCurves = 4;
std::mutex keptLock;
std::vector<KeptCurve> keptCurves;
std::uint64_t keptUses = 0;
bool keepingCurves = true;

// The first and last millisecond where two step functions of one length
// differ; first > last when they are the same.
void differingStretch(const std::vector<double> &a, const std::vector<double> &b,
                      int &first, int &last) {
  const int size = static_cast<int>(a.size());
  constexpr int chunk = 1024;
  first = 0;
  while (first + chunk <= size &&
         std::memcmp(a.data() + first, b.data() + first, chunk * sizeof(double)) == 0)
    first += chunk;
  while (first < size && a[static_cast<size_t>(first)] == b[static_cast<size_t>(first)])
    ++first;
  if (first >= size) {
    last = -1;
    first = 0;
    return;
  }
  last = size;
  while (last - chunk > first &&
         std::memcmp(a.data() + last - chunk, b.data() + last - chunk, chunk * sizeof(double)) == 0)
    last -= chunk;
  --last;
  while (last > first && a[static_cast<size_t>(last)] == b[static_cast<size_t>(last)])
    --last;
}

// Milliseconds [from, to] of the step function convolved with the kernel
// (past either end the step function goes on at its end's value).
void convolve(const std::vector<double> &steps, const std::vector<double> &kernel,
              std::vector<double> &smoothed, int from, int to) {
  const int totalMs = static_cast<int>(steps.size());
  const int kernelSize = static_cast<int>(kernel.size());
  for (int i = from; i <= to; ++i) {
    double sum = 0.0;
    for (int j = 0; j < kernelSize; ++j) {
      int srcIdx = std::max(0, std::min(i - kernelSize / 2 + j, totalMs - 1));
      sum += steps[static_cast<size_t>(srcIdx)] * kernel[static_cast<size_t>(j)];
    }
    smoothed[static_cast<size_t>(i)] = sum;
  }
}
} // namespace

void BasePitchCurve::keepCurves(bool keep) {
  const std::lock_guard<std::mutex> lock(keptLock);
  keepingCurves = keep;
  keptCurves.clear();
}

std::vector<double> BasePitchCurve::createCosineKernel() {
  std::vector<double> kernel(KERNEL_SIZE);
  double sum = 0.0;

  for (int i = 0; i < KERNEL_SIZE; ++i) {
    const double time = 0.001 * (i - KERNEL_SIZE / 2); // Time offset in seconds
    kernel[i] = std::cos(M_PI * time / SMOOTH_WINDOW);
    sum += kernel[i];
  }

  // Normalize
  for (auto &value : kernel)
    value /= sum;

  return kernel;
}

const std::vector<double>& BasePitchCurve::getCosineKernel() {
  static const std::vector<double> kernel = createCosineKernel();
  return kernel;
}

std::vector<float> BasePitchCurve::generateForNote(int startFrame, int endFrame,
                                                   float midiNote,
                                                   int totalFrames) {
  std::vector<NoteSegment> notes = {{startFrame, endFrame, midiNote}};
  return generateForNotes(notes, totalFrames);
}

std::vector<float>
BasePitchCurve::generateForNotes(const std::vector<NoteSegment> &notes,
                                 int totalFrames) {
  if (notes.empty() || totalFrames <= 0)
    return {};

  auto sortedNotes = notes;
  std::sort(sortedNotes.begin(), sortedNotes.end(),
            [](const NoteSegment &a, const NoteSegment &b) {
              if (a.startFrame != b.startFrame)
                return a.startFrame < b.startFrame;
              return a.endFrame < b.endFrame;
            });

  // Convert frames to milliseconds (at ~86 fps, each frame is ~11.6ms)
  // We'll work at 1ms resolution for smoothing, then resample
  double msPerFrame = 1000.0 * HOP_SIZE / SAMPLE_RATE; // ~11.6ms

  // Calculate total duration in seconds, add padding for convolution kernel
  int lastEndFrame = 0;
  for (const auto &n : sortedNotes)
    lastEndFrame = std::max(lastEndFrame, n.endFrame);
  double lastNoteEndSec = lastEndFrame * msPerFrame / 1000.0;
  int totalMs =
      static_cast<int>(std::round(1000.0 * (lastNoteEndSec + SMOOTH_WINDOW))) +
      1;

  // Create initial step function values at 1ms resolution
  // This matches ds-editor-lite's BasePitchCurve::Convolve algorithm
  std::vector<double> initValues(totalMs, 0.0);

  // Convert note segments from frames to seconds for step function
  struct NoteInSeconds {
    double start;
    double end;
    float midiNote;
  };
  std::vector<NoteInSeconds> noteArray;
  for (const auto &note : sortedNotes) {
    double startSec = (static_cast<double>(note.startFrame) + note.startOffset) * msPerFrame / 1000.0;
    double endSec = (static_cast<double>(note.endFrame) + note.endOffset) * msPerFrame / 1000.0;
    noteArray.push_back({startSec, endSec, note.midiNote});
  }

  if (noteArray.empty())
    return {};

  // Create step function: each millisecond gets the semitone value of its note
  // At note boundaries, switch at the midpoint (matching ds-editor-lite):
  // a millisecond has its note's value, and the note after it is the next
  // one once its time (0.001 * i) is past
  // 0.5 * (current_note_end + next_note_start) - one note on a millisecond
  // at the most. Written a note's run at a time (2026-12-03: a millisecond
  // at a time, with the comparison at each, it was a fifth of a step of a
  // dragged edge); the same comparison finds where a run ends, so the
  // values are the same to the bit (BasePitchCurveTests has the loop as it
  // was).
  const int lastNote = static_cast<int>(noteArray.size()) - 1;
  int noteIndex = 0;
  for (int i = 0; i < totalMs;) {
    const double value = noteArray[static_cast<size_t>(noteIndex)].midiNote;
    if (noteIndex >= lastNote) {
      std::fill(initValues.begin() + i, initValues.end(), value);
      break;
    }
    const double switchAt = 0.5 * (noteArray[static_cast<size_t>(noteIndex)].end +
                                   noteArray[static_cast<size_t>(noteIndex) + 1].start);
    // The first millisecond from i on whose time is past switchAt: the last
    // of this note's run (the whole of the rest when there is none).
    int last = static_cast<int>(
        std::min(std::max(std::floor(switchAt * 1000.0), static_cast<double>(i)),
                 static_cast<double>(totalMs)));
    while (last > i && 0.001 * (last - 1) > switchAt)
      --last;
    while (last < totalMs && !(0.001 * last > switchAt))
      ++last;
    const int runEnd = std::min(last + 1, totalMs);
    std::fill(initValues.begin() + i, initValues.begin() + runEnd, value);
    i = runEnd;
    ++noteIndex;
  }

  // Resample back to frame resolution
  std::vector<float> result(totalFrames);
  const auto resample = [&](const std::vector<double> &smoothedMs) {
    for (int frame = 0; frame < totalFrames; ++frame) {
      double ms = frame * msPerFrame;
      int msIdx = static_cast<int>(ms);
      double frac = ms - msIdx;

      if (msIdx + 1 < totalMs)
        result[frame] = static_cast<float>(smoothedMs[msIdx] * (1.0 - frac) +
                                           smoothedMs[msIdx + 1] * frac);
      else if (msIdx < totalMs)
        result[frame] = static_cast<float>(smoothedMs[msIdx]);
      else
        result[frame] = static_cast<float>(smoothedMs.back());
    }
  };

  // Apply cosine kernel convolution: all of it, or - from a curve kept for
  // a step function that differs along a stretch - that stretch and what a
  // kernel reaches of it either side (KeptCurve). The kept curve is read
  // where it is kept, not copied out first.
  const auto &kernel = getCosineKernel();
  bool resampled = false;
  {
    std::unique_lock<std::mutex> lock(keptLock, std::try_to_lock);
    if (lock.owns_lock() && keepingCurves) {
      KeptCurve *nearest = nullptr;
      int nearestFirst = 0, nearestLast = -1;
      for (auto &kept : keptCurves) {
        if (static_cast<int>(kept.steps.size()) != totalMs)
          continue;
        int first = 0, last = -1;
        differingStretch(kept.steps, initValues, first, last);
        if (nearest == nullptr || last - first < nearestLast - nearestFirst) {
          nearest = &kept;
          nearestFirst = first;
          nearestLast = last;
        }
        if (last < first)
          break; // the same notes
      }
      // A stretch of an eighth of the song at the most: past that the
      // curve is one of another list (every note at its unedited pitch
      // against the notes as edited), kept beside this one.
      if (nearest != nullptr && nearestLast - nearestFirst < totalMs / 8) {
        if (nearestLast >= nearestFirst) {
          std::copy(initValues.begin() + nearestFirst, initValues.begin() + nearestLast + 1,
                    nearest->steps.begin() + nearestFirst);
          convolve(nearest->steps, kernel, nearest->smoothed,
                   std::max(0, nearestFirst - KERNEL_SIZE), std::min(totalMs - 1, nearestLast + KERNEL_SIZE));
        }
      } else {
        if (keptCurves.size() < kKeptCurves)
          keptCurves.emplace_back();
        nearest = &*std::min_element(keptCurves.begin(), keptCurves.end(),
                                     [](const KeptCurve &a, const KeptCurve &b) { return a.usedAt < b.usedAt; });
        nearest->smoothed.assign(static_cast<size_t>(totalMs), 0.0);
        convolve(initValues, kernel, nearest->smoothed, 0, totalMs - 1);
        nearest->steps.swap(initValues);
      }
      nearest->usedAt = ++keptUses;
      resample(nearest->smoothed);
      resampled = true;
    }
  }
  if (!resampled) {
    // (Another thread is at the kept curves, or they are off.)
    std::vector<double> smoothedMs(static_cast<size_t>(totalMs), 0.0);
    convolve(initValues, kernel, smoothedMs, 0, totalMs - 1);
    resample(smoothedMs);
  }

  return result;
}

std::vector<float>
BasePitchCurve::calculateDeltaPitch(const std::vector<float> &f0Values,
                                    const std::vector<float> &basePitch,
                                    int startFrame) {
  std::vector<float> deltaPitch(f0Values.size(), 0.0f);

  for (size_t i = 0; i < f0Values.size(); ++i) {
    int globalFrame = startFrame + static_cast<int>(i);
    if (globalFrame < 0 || globalFrame >= static_cast<int>(basePitch.size()))
      continue;

    float f0 = f0Values[i];
    if (f0 > 0.0f) {
      // Convert F0 to MIDI
      float f0Midi = freqToMidi(f0);
      // Delta = actual - base
      deltaPitch[i] = f0Midi - basePitch[globalFrame];
    }
  }

  return deltaPitch;
}

std::vector<float>
BasePitchCurve::applyBasePitchChange(const std::vector<float> &deltaPitch,
                                     float newBaseMidi, int numFrames) {
  std::vector<float> newF0(numFrames, 0.0f);

  for (int i = 0; i < numFrames && i < static_cast<int>(deltaPitch.size());
       ++i) {
    // New MIDI = new base + delta
    float newMidi = newBaseMidi + deltaPitch[i];
    // Convert back to Hz
    newF0[i] = midiToFreq(newMidi);
  }

  return newF0;
}
