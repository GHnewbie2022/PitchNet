#pragma once

#include <functional>
#include <optional>
#include <utility>

#include "../../JuceHeader.h"
#include "../../Models/Project.h"
#include "../../Utils/FryDetector.h"
#include "CoordinateMapper.h"

// Forward declarations to avoid header cycles. Implementations include the
// full handler headers in NoteRenderer.cpp.
class SelectHandler;
class SplitHandler;
class PitchEditor;
class BoxSelector;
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
  void setBoxSelector(BoxSelector *b) { boxSelector = b; }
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
  BoxSelector *boxSelector = nullptr;
  Note *hoveredNote = nullptr;
  bool showNoteFramesDebug = false;
  bool showBreathsAndSibilance = true;
  bool greyscale = false;
  Colouring colouring = Colouring::accuracy;
  juce::Colour ownColour;
  std::function<bool(const Note &)> inKeyOf;
  std::optional<juce::Colour> outlineColour;
  bool fillBodies = true;
  bool previewPlaybackActive = false;
  int previewStartFrame = 0;
  int previewEndFrame = 0;
  double previewCurrentTime = 0.0;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoteRenderer)
};
