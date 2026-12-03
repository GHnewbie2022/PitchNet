#pragma once

#include <functional>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../../JuceHeader.h"
#include "../../Models/Project.h"
#include "../../Utils/FryDetector.h"
#include "BodyImageCache.h"
#include "CoordinateMapper.h"

// Forward declarations to avoid header cycles. Implementations include the
// full handler headers in NoteRenderer.cpp.
class SelectHandler;
class SplitHandler;
class PitchEditor;
class PitchToolController;

/**
 * Draws note bodies (with inline waveform), selection outlines, delta-scale
 * and delta-offset handles, drag-position labels, and the split-guide marker.
 *
 * Coupled to the interaction state of the piano roll, which is supplied via
 * handler pointers rather than copied into a params struct.
 */
class NoteRenderer
{
public:
  enum class Pass
  {
    Body,
    Overlay,
    HoverShadow,
    HoveredBody
  };

  /**
   * How note bodies are coloured (the standalone's View menu, the user,
   * 2026-11-28): by how near the pitch is to a semitone (blue on it, red half
   * a semitone off - the plug-in's, always), in the track's own colour, or
   * by whether the note is in the key it is sung in (blue) or not (red).
   */
  enum class Colouring
  {
    accuracy,
    track,
    key
  };

  NoteRenderer() = default;

  void setColouring(Colouring mode, juce::Colour trackColour = {})
  {
    colouring = mode;
    ownColour = trackColour;
  }
  Colouring getColouring() const { return colouring; }
  /** For Colouring::key: whether a note is in its key; none: every note is. */
  void setInKey(std::function<bool(const Note &)> lookup) { inKeyOf = std::move(lookup); }
  /** Whether a pitch (MIDI, on the reference's grid) is in a key; a song
   *  with no key, or a chromatic one, has every pitch in it. */
  static bool inKey(float midi, int referenceHz, int root, ScaleMode mode);

  void setCoordinateMapper(CoordinateMapper *m) { coordMapper = m; }
  void setProject(Project *p) { project = p; }
  void setSelectHandler(SelectHandler *h) { selectHandler = h; }
  void setSplitHandler(SplitHandler *h) { splitHandler = h; }
  void setPitchEditor(PitchEditor *e) { pitchEditor = e; }
  void setPitchToolController(PitchToolController *c) { pitchToolController = c; }
  void setHoveredNote(Note *note) { hoveredNote = note; }
  void setShowNoteFramesDebug(bool show) { showNoteFramesDebug = show; }
  void setNoiseVisibility(bool show) { showBreathsAndSibilance = show; }
  // Inactive regions in Track mode: note bodies use a grey ramp (light along
  // the centre line, dark at the edges) instead of the pitch-accuracy colours.
  void setGreyscale(bool shouldUseGreyscale) { greyscale = shouldUseGreyscale; }
  // Pinned tracks: stroke each note body in this colour. Combine with
  // setFillBodies(false) to draw the outline on its own.
  void setOutlineColour(std::optional<juce::Colour> colour) { outlineColour = colour; }
  void setFillBodies(bool shouldFill) { fillBodies = shouldFill; }
  // A cached layer draws the same notes twice in a row, bodies and then
  // outlines (PianoRollComponent::drawPinnedPart): while this is on, the
  // waveform envelope worked out for a note is kept for the next pass, and
  // switching it off lets them go. Not while a gain handle is dragged.
  void keepEnvelopes(bool keep)
  {
    envelopesKept = keep;
    if (!keep)
      keptEnvelopes.clear();
  }
  /**
   * What of the notes the Body pass draws (2026-12-03, BodyLayer.h: the
   * edited lead's bodies are kept as one picture, and its lines drawn over
   * that picture at every paint).
   * - whole: each note's body and then its lines, note after note.
   * - bodies: the bodies alone - the fill, the kept fry and the hatch of the
   *   noise parts - straight into the graphics given (no image of its own
   *   for a body). Not the note being auditioned nor the notes being dragged
   *   (setLiveNotes): their bodies change at every paint, and are drawn with
   *   the lines.
   * - lines: what lies over the bodies - the outline in the track's colour,
   *   Rubber Band's yellow outline, the selection's box, the lock - and the
   *   bodies of the note being auditioned and of the notes being dragged.
   * - bodiesAsImages: the bodies alone, each filled as in `whole` (an image
   *   of its own). For tests: with `lines` after it, the picture of `whole`
   *   but for the order - what changing the order alone does.
   */
  enum class Parts
  {
    whole,
    bodies,
    lines,
    bodiesAsImages
  };
  void setParts(Parts what) { parts = what; }
  /**
   * The notes being dragged - an edge, or up and down (2026-12-03, the user,
   * 1.2 s in view, dragging a note's edge: at every step the note, some
   * twenty tiles wide and tall, was another picture of the whole view, 5.4
   * million pixels, and three refreshes went by). Left out of `bodies` and
   * filled with `lines`, each from an image of its own as before the bodies
   * were one picture.
   */
  void setLiveNotes(std::vector<const Note *> notes) { liveNotes = std::move(notes); }

  // The view's own notes: a body's image is drawn from the one kept at an
  // earlier paint when it is the very same (BodyImageCache.h). None for
  // what is drawn into an image of its own (the cached layers).
  void setBodyImageCache(bodyimage::Cache *cache) { bodyImages = cache; }
  void setPreviewPlaybackState(bool active, int startFrame, int endFrame,
                               double currentTime)
  {
    previewPlaybackActive = active;
    previewStartFrame = startFrame;
    previewEndFrame = endFrame;
    previewCurrentTime = currentTime;
  }

  void draw(juce::Graphics &g, Pass pass, bool splitModeActive,
            int componentWidth);

  /** The main colour a note's body is drawn in (its gradient's centre). */
  juce::Colour bodyColour(const Note &note) const;
  /** Its gradient: the centre line's colour, the edges'. */
  std::pair<juce::Colour, juce::Colour> gradientOf(const Note &note) const;

private:
  // What a note on Auto is rendered with (spec Q12), for its outline.
  CoordinateMapper *coordMapper = nullptr;
  Project *project = nullptr;
  SelectHandler *selectHandler = nullptr;
  SplitHandler *splitHandler = nullptr;
  PitchEditor *pitchEditor = nullptr;
  PitchToolController *pitchToolController = nullptr;
  Note *hoveredNote = nullptr;
  bool showNoteFramesDebug = false;
  bool showBreathsAndSibilance = true;
  bool greyscale = false;
  Colouring colouring = Colouring::accuracy;
  juce::Colour ownColour;
  std::function<bool(const Note &)> inKeyOf;
  std::optional<juce::Colour> outlineColour;
  bool fillBodies = true;
  Parts parts = Parts::whole;
  std::vector<const Note *> liveNotes;
  struct KeptEnvelope
  {
    const float *samples = nullptr;
    int totalSamples = 0, start = 0, end = 0, points = 0;
    float width = 0.0f, pixelsPerSecond = 0.0f;
    double sampleRate = 0.0;
    std::vector<float> values;
    bool sameInputs(const KeptEnvelope &o) const
    {
      return samples == o.samples && totalSamples == o.totalSamples && start == o.start &&
             end == o.end && points == o.points && width == o.width &&
             pixelsPerSecond == o.pixelsPerSecond && sampleRate == o.sampleRate;
    }
  };
  bodyimage::Cache *bodyImages = nullptr;
  bool envelopesKept = false;
  std::unordered_map<const Note *, KeptEnvelope> keptEnvelopes;
  bool previewPlaybackActive = false;
  int previewStartFrame = 0;
  int previewEndFrame = 0;
  double previewCurrentTime = 0.0;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoteRenderer)
};
