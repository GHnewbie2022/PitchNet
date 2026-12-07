#pragma once

#include "WarpMap.h"
#include "../Models/Project.h"

#include "../Utils/NoteGainCurve.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

/**
 * The warp layer's glue to the project (the map itself is WarpMap.h).
 *
 * Time lives in the warp layer only. Notes keep the source frames they were
 * detected at; their timeline frames are derived from the map, so moving an
 * anchor moves the notes, their pitch curves and their audio together.
 *
 * Audio: the recording laid out by the map (AudioData::warpedOriginal, see
 * WarpedSource.h) is the reference everything else is blended onto. Where a
 * note's pitch is unchanged the composite is that reference; where it is
 * changed the vocoder renders the note from the mel and pitch read through
 * the same map, and its unvoiced stretches, breaths and sibilants fall back
 * to the reference - the recording where it is not stretched, signalsmith
 * where it is.
 */
namespace warp
{
/** Keeps the map spanning the analysis grid. */
void fitToProject(AudioData &audioData);

/** Derives every note's timeline frames from its source frames. */
void syncNotes(Project &project);

/** Where between two timeline frames a note's edges are, from where between
 *  two recorded frames they were put (Note::getSrcStartOffset): the place
 *  the map takes that point of the recording to, past the note's timeline
 *  frame. An edge on a whole recorded frame stays on its whole timeline
 *  frame, as every edge was. */
void placeEdgeOffsets(const WarpMap &map, Note &note);

/** Records which map the composite is laid out for, the first time the map
 *  is about to change (until then the composite matches warpMap). Call
 *  before writing warpMap. */
void rememberCompositeMap(AudioData &audioData);

/** True when the composite is laid out for a different map than warpMap:
 *  the piano roll then draws it re-laid out (relayout()). */
bool compositeLagsMap(const AudioData &audioData);

/** Sets a new map: notes follow, the pitch curves are rebuilt, edited notes
 *  are queued for rendering and the composite is marked to be laid out. */
void apply(Project &project, const WarpMap &map);

/** The recording laid out on the timeline: warpedOriginal, or the
 *  recording itself while nothing is warped. */
const juce::AudioBuffer<float> &reference(const AudioData &audioData);

/** warpedOriginal converted again from warpedSourceAudio only where it
 *  differs from `convertedFrom` (what warpedOriginal was converted from), a
 *  piece at a time on whole periods of the two rates. False, and nothing
 *  written, when the two do not match in shape. */
bool convertAgainWhereChanged(AudioData &audioData, const juce::AudioBuffer<float> &convertedFrom);

/** The same on buffers: `out` (shaped as the recording at the analysis rate,
 *  `outSamples` x `outChannels`) converted again from `now` (at `rate`)
 *  where it differs from `convertedFrom`. */
bool convertAgainWhereChanged(const juce::AudioBuffer<float> &now,
                              const juce::AudioBuffer<float> &convertedFrom, int rate,
                              juce::AudioBuffer<float> &out, int outSamples, int outChannels);

/** Rebuilds warpedOriginal from originalWaveform and the map. */
void rebuildReference(AudioData &audioData);

/**
 * Lays the composite (AudioData::waveform) out again after the map changed:
 * the reference with every gain edit applied, and every note whose pitch is
 * edited queued for rendering at its new place - only where something
 * changed (relayoutMask): elsewhere the composite, renders and all, stays.
 * Clears warpLayoutPending.
 */
void layOut(Project &project);

/**
 * layOut in three steps, so the stretching can run off the message thread
 * and the editor goes on while it does (the user, 2026-12-07, after waiting
 * on every timing edit with the window frozen):
 *
 *   1. prepareLayout (message thread): copies everything the layout reads.
 *   2. computeLayout (any thread): the stretch, the reference and the new
 *      composite, from those copies alone.
 *   3. commitLayout (message thread): writes them back - only if the project
 *      still holds what was copied (an undo, a recording changed, a render
 *      committed meanwhile: false, nothing written, and the layout is still
 *      to do). A map changed meanwhile does not stop it: the result is the
 *      layout for the map it was made for, and warpLayoutPending stays set
 *      for the newer one.
 *
 * layOut is the three in a row.
 */
struct LayoutJob
{
  // What the layout is made from, copied from the project.
  WarpMap map;      // the map laid out for
  WarpMap previous; // the map the composite was laid out for, if `known`
  bool known = false;
  std::vector<std::uint8_t> kinds;
  bool fromRecording = true;
  juce::AudioBuffer<float> sourceAudio;
  int sourceRate = 0;
  std::shared_ptr<const juce::AudioBuffer<float>> analysisSource;
  int analysisSourceRate = 0;
  juce::AudioBuffer<float> original;
  int sampleRate = 0;
  bool previousConverted = false;
  juce::AudioBuffer<float> previousWarpedSource; // only when previousConverted
  juce::AudioBuffer<float> previousWarpedOriginal;
  juce::AudioBuffer<float> compositeIn;
  std::vector<NoteGainCurve::Region> gainRegions;
  std::pair<int, int> dirty{-1, -1};
  std::shared_ptr<RunCaches> caches;

  // What computeLayout made.
  juce::AudioBuffer<float> warpedSource;
  juce::AudioBuffer<float> warpedOriginal;
  bool converted = false;
  bool compositeBuilt = false;
  juce::AudioBuffer<float> composite;
  bool everything = true;                     // every note to be rendered again
  std::vector<std::pair<int, int>> redo;      // else: composite samples laid out again
};

std::unique_ptr<LayoutJob> prepareLayout(Project &project);
/** `progress`: 0 to 1, from the thread this runs on. */
void computeLayout(LayoutJob &job, const std::function<void(double)> &progress = {});
bool commitLayout(Project &project, LayoutJob &job);

/**
 * Which samples of the composite layOut lays out again (1) and which it
 * keeps (0): where the reference changed (`before` -> `after`), where the
 * map reads another place of the recording (`previous` -> `now`), and the
 * edit's dirty frames; each such stretch widened to where the composite is
 * the old reference (with the gain `gainAt` gives a sample; none: 1) for 10 ms, so the kept composite and the
 * reference laid in meet with no seam. Everything when the references do
 * not match in shape.
 */
std::vector<std::uint8_t> relayoutMask(const juce::AudioBuffer<float> &composite,
                                       const juce::AudioBuffer<float> &before,
                                       const juce::AudioBuffer<float> &after,
                                       const std::function<float(int)> &gainAt,
                                       const WarpMap &previous,
                                       const WarpMap &now, int dirtyStartFrame, int dirtyEndFrame,
                                       int hop);

/** Analysis data of the audio that plays at timeline frame `frame`. */
bool voicedAt(const AudioData &audioData, int frame);
std::uint8_t labelAt(const AudioData &audioData, int frame);

/** Source frame (whole) that plays at timeline frame `frame`. */
int sourceFrameAt(const AudioData &audioData, int frame);
} // namespace warp
