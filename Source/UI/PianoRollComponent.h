#pragma once

#include "../JuceHeader.h"
#include "../Utils/UI/Theme.h"
#include "../Audio/IO/MidiReference.h"
#include "../Models/Project.h"
#include "../Utils/Constants.h"
#include "../Utils/Localization.h"
#include "../Utils/BasePitchPreview.h"
#include "../Undo/UndoActions.h"
#include "Commands.h"
#include "PianoRoll/AdaptiveGrid.h"
#include "PianoRoll/BodyLayer.h"
#include "PianoRoll/BoxSelector.h"
#include "PianoRoll/CoordinateMapper.h"
#include "PianoRoll/GridRenderer.h"
#include "PianoRoll/NoteRenderer.h"
#include "PianoRoll/NoteSplitter.h"
#include "PianoRoll/PianoKeysRenderer.h"
#include "PianoRoll/PitchCurveRenderer.h"
#include "PianoRoll/PitchEditor.h"
#include "PianoRoll/TimelineRenderer.h"
#include "PianoRoll/WaveformBackgroundRenderer.h"
#include "PianoRoll/PitchToolController.h"
#include "PianoRoll/PitchToolHandles.h"
#include "PianoRoll/PianoRollViewState.h"
#include "PianoRoll/ScrollZoomController.h"
#include "PianoRoll/ViewGlide.h"
#include "Components/FadeVeil.h"
#include "Buttons.h"
#include "RegionPreview.h"

#include <memory>
#include <optional>

class PitchUndoManager;
struct KeyState;
class PianoRollInteractionContext;

// Interaction handler forward declarations
class InteractionHandler;
class LoopDragHandler;
class SelectHandler;
class SplitHandler;
class PitchShaperHandler;
class WarpHandler;
class FrameMonitor;

/**
 * Piano roll component for displaying and editing notes.
 * Supports DPI-aware scaling for multi-monitor setups.
 */
class PianoRollComponent : public juce::Component,
                           public juce::ScrollBar::Listener,
                           public juce::KeyListener,
                           public juce::TooltipClient,
                           private theme::Listener
{
  friend class PianoRollInteractionContext;

public:
  using juce::Component::keyPressed;

  static constexpr int pianoKeysWidth = 30;
  static constexpr int timelineHeight = 18;
  static constexpr int loopTimelineHeight = 16;
  static constexpr int loopStripBottom = timelineHeight + loopTimelineHeight;
  // Where the notes begin: below the accompaniment's lane, when there is one
  // (CoordinateMapper::setLaneHeight).
  static inline int &headerHeight = CoordinateMapper::headerHeight;
  // A drag with the main tool repaints at most this often (ms between two):
  // every refresh of a 120 Hz screen. (16 until 2026-12-03, "~60fps max":
  // measured on the user's song, a note dragged up and down 51 frames a
  // second and 92 to 94 with 7, an edge 59 and 76 to 79, no more refreshes
  // missed. To measure: PITCHNET_DRAG_REPAINT_MS.)
  static inline juce::int64 minDragRepaintInterval = 7;

  PianoRollComponent();
  ~PianoRollComponent() override;

  void paint(juce::Graphics &g) override;
  void setMidiReferenceNotes(const std::vector<MidiReference::Note>& notes, bool visible = true);
  void resized() override;
  void mouseDown(const juce::MouseEvent &e) override;
  void mouseDrag(const juce::MouseEvent &e) override;
  void mouseUp(const juce::MouseEvent &e) override;
  void mouseMove(const juce::MouseEvent &e) override;
  void mouseEnter(const juce::MouseEvent &e) override;
  void mouseExit(const juce::MouseEvent &e) override;
  juce::String getTooltip() override;
  void mouseDoubleClick(const juce::MouseEvent &e) override;
  void mouseWheelMove(const juce::MouseEvent &e,
                      const juce::MouseWheelDetails &wheel) override;
  void mouseMagnify(const juce::MouseEvent &e, float scaleFactor) override;
  void modifierKeysChanged(const juce::ModifierKeys &modifiers) override;

  // Focus handling - re-grab focus when lost (important for plugin mode)
  void focusLost(FocusChangeType cause) override;
  void focusGained(FocusChangeType cause) override;

  // KeyListener
  bool keyPressed(const juce::KeyPress &key) override;
  bool keyPressed(const juce::KeyPress &key,
                  juce::Component *originatingComponent) override;

  void requestCanvasKeyboardFocus();

  // ScrollBar::Listener
  // The view takes on the scroll bars' positions now, not at their next
  // notice (before a zoom, which counts from the view).
  void followScrollBarsNow();
  void scrollBarMoved(juce::ScrollBar *scrollBar,
                      double newRangeStart) override;

  // Project
  void setProject(Project *proj);
  void beginLiveRecordingWaveform(double sampleRate,
                                  double timelineOffsetSeconds);
  void appendLiveRecordingWaveform(const juce::AudioBuffer<float> &buffer);
  // Extends the plugin canvas to include the furthest host playhead position.
  bool extendTimelineTo(double endSeconds);
  Project *getProject() const { return project; }
  std::vector<Note *> getSelectedNotes() const;
  PianoRollInteractionContext &getInteractionContext()
  {
    return *interactionContext;
  }

  // Undo Manager
  void setUndoManager(PitchUndoManager *manager);
  PitchUndoManager *getUndoManager() const { return undoManager; }

  // Cursor
  void setCursorTime(double time);
  void setPlaybackActive(bool active);
  // What has been changed on a note, as the restore menu offers it (the
  // separation of a split needs the roll's splitter and is asked apart).
  struct NoteEdits
  {
    bool pitch = false, formant = false, amplitude = false;
    bool any() const { return pitch || formant || amplitude; }
  };
  static NoteEdits editsOf(const Note& note);
  // Which pitch fields differ from the analysis's (a diagnostic).
  static juce::StringArray pitchEditFields(const Note& note);
  // A note's audition (the headphones on a hovered note): the note alone, from
  // start to end. Not while the song plays: it never takes over playback, so
  // the headphones are dimmed then and do nothing (2026-12-02, the user's
  // choice: the plugin would have to stop and restart Cubase).
  void triggerPreviewForNote(Note &note);
  bool canAuditionNow() const { return !playbackActive; }
  // The restore button under a hovered note: dimmed, and its menu not
  // opened, when nothing on the note (or the selection it stands for) has
  // been changed (the user, 2026-12-02). Updated when the hovered note
  // changes and after an edit or an undo (the window calls it).
  bool canRestore(Note &note) const;
  void updateResetAvailability();
  // Where playback starts (MainComponent::setPlayhead). Drawn as a marker on
  // the ruler once set; reset to 0 when another project is shown.
  void setPlayheadTime(double time);
  double getPlayheadTime() const { return playheadTime; }
  double getCursorTime() const { return cursorTime; }

  // Zoom with optional center point
  void setPixelsPerSecond(float pps, bool centerOnCursor = false);
  void setPixelsPerSemitone(float pps, float anchorContentY = -1.0f);

  // Keyboard zoom (G out / H in, Shift+G / Shift+H, Shift+S, Shift+F).
  // Horizontal zoom keeps the playhead in place while it is on screen,
  // otherwise the middle of the view.
  void zoomHorizontallyBy(float factor);
  void zoomVerticallyBy(float factor);
  // Fits the selected notes in both directions. With none selected, zooms
  // in one horizontal step centred on the playhead instead.
  bool zoomToNotes();
  void zoomToFullLength();
  // The same as the keys do them (Shift+S, Shift+F): the view glides there
  // (motion.md section 3, ViewGlide); Reduce Motion: there at once, the old
  // view faded off it; unseen, there at once. The two above jump (scripts).
  bool glideToNotes();
  void glideToFullLength();
  bool viewGliding() const { return viewGlide.active; }
  // Its zoom at the end (now, when not gliding).
  float viewGoingToPixelsPerSecond() const { return viewGlide.active ? viewGlideEnd.pixelsPerSecond : pixelsPerSecond; }
  // Where it is: the glide stops (the user's own scroll, zoom or click).
  void stopViewGlide();
  // One step of `ms` (the screen's frames; tests).
  void advanceViewGlide(float ms);
  // Tests: glide with no window.
  void setViewGlideWhenHidden(bool run) { viewGlideWhenHidden = run; }
  // The Reduce Motion fade (tests).
  FadeVeil *zoomFade() const { return zoomVeil.get(); }
  ViewGlide::View currentView() const;
  float getPixelsPerSecond() const { return pixelsPerSecond; }
  float getPixelsPerSemitone() const { return pixelsPerSemitone; }

  // Visual height multiplier for note waveform blobs (1.0 = default).
  void setBlobHeightScale(float scale);
  float getBlobHeightScale() const;

  // Scale-grid visualization
  void setScaleMode(ScaleMode mode);
  void setScaleRootNote(int noteInOctave);
  void refreshScaleFromProject();

  // The changes of key on the time ruler (spec section 15; in
  // PianoRoll/PianoRollKeyFlags.cpp): a flag for each stretch once the song
  // has a change of key. A flag is dragged along the ruler; its menu
  // (right-click) gives the stretch another key or takes the change away; a
  // right-click on the bare ruler adds one. Each is one history step.
  struct KeyFlag
  {
    int stretch = 0;               // 0: up to the first change of key
    int root = 0;
    ScaleMode mode = ScaleMode::Major;
    juce::Rectangle<float> bounds; // its label, in the component
    float x = 0.0f;                // where the stretch starts (the label is pinned
    bool atOwnPlace = true;        //   to the left edge when that is out of view)
  };
  std::vector<KeyFlag> keyFlags() const;
  int keyFlagAt(juce::Point<float> position) const; // the stretch, or -1
  bool setStretchKey(int stretch, int root);
  bool setStretchMode(int stretch, ScaleMode mode); // that stretch alone
  bool removeKeyChange(int changeIndex); // 0: the first change of key
  bool addKeyChangeAt(double seconds, int root);
  std::function<void()> onKeyChangesEdited; // also while a flag is dragged
  // A key edit done (a flag let go, a key chosen; already applied). Given,
  // the edit is the window's to keep as a step (the standalone keeps the
  // song's key in the song's history); not given, it is kept in this
  // piano roll's history as a KeyChangeAction (the plug-in).
  std::function<void(const KeyState &before, const KeyState &after, const juce::String &name)>
      onKeyEditCommitted;

  // The project's end on the ruler (the standalone's project length): drawn,
  // and dragged, only once shown. Let go, the seconds it was dragged to.
  void setProjectEnd(double seconds, bool shown);
  std::function<void(double seconds)> onProjectEndDragged;
  bool isProjectEndDragging() const { return projectEndDragging; }

  // The loop strip's range as the song's left and right locators (the
  // standalone; Cubase's): its ends and the whole of it dragged whether the
  // cycle is on or off, never turning it on. Off (the plug-in): editable
  // only while the loop button is on, as before.
  void setLocatorsFreeOfCycle(bool free);

  // Pinned previews (other tracks' notes, faint, never clickable) are drawn
  // in Track mode only - the plug-in's track list. Switched on, they are
  // drawn on the plain canvas too: the standalone's other leads.
  void setPinnedPreviewsOutsideTrackView(bool shown);
  bool areLocatorsFreeOfCycle() const { return viewState.locatorsFreeOfCycle; }

  // The accompaniment as a clip in a lane under the loop strip (the user,
  // 2026-11-27; Cubase's): its waveform where it plays. A click on it
  // selects it; P with it selected puts the locators at its two ends.
  // Drawn only while CoordinateMapper::laneHeight is set (the standalone).
  struct LaneClip
  {
    juce::String name;
    juce::Colour colour;
    double startSeconds = 0.0, lengthSeconds = 0.0;
    std::vector<float> peaks; // the loudest |sample| of each 1/kLanePeaksPerSecond s
    std::vector<float> detail; // lowest, highest ... of each 1/kLaneDetailPerSecond s
  };
  static constexpr double kLanePeaksPerSecond = 200.0;
  static constexpr double kLaneDetailPerSecond = 2000.0;
  void setLaneClip(std::optional<LaneClip> clip);
  bool isLaneClipSelected() const { return laneClipSelected; }
  std::function<void()> onLaneClipSelectionChanged; // the Edit menu's item follows
  /** P: the locators at the selected clip's two ends; false with none selected. */
  bool locatorsToLaneClip();
  /** P: the locators at the selected clip's two ends, else at the selected
      notes' (the first one's start to the last one's end); the cycle as it
      was; false with nothing selected. A click among the notes deselects the
      clip, so the last thing clicked is the one P takes. */
  bool locatorsToSelection();
  bool hasSelectionForLocators() const;
  juce::Rectangle<int> laneClipBounds() const; // empty with none
  std::function<void()> onLockChanged;

  // A note locked: the wizard leaves it as it is (spec section 15). The
  // lock under a note, or L, locks the selection - or unlocks it, when all
  // of it is locked. One history step.
  bool toggleLock(const std::vector<Note *> &notes);
  bool toggleLockOnSelection();
  juce::Button &lockButtonForTests() { return lockButton; }
  void setScaleRootPreview(std::optional<int> noteInOctave);
  void setScaleModePreview(std::optional<ScaleMode> mode);
  void setSnapToSemitoneDrag(bool enabled);
  void setDragSnapMode(DragSnapMode mode);
  void setPitchReferenceHz(int hz);
  void setTimelineDisplayMode(TimelineDisplayMode mode);

  // Where the drawn content currently sits on the host timeline. Display only:
  // nothing in the project moves. May be negative. See CoordinateMapper.
  void setTimelineDisplayOffset(double seconds);
  double projectToTimeline(double projectSeconds) const;
  double timelineToProject(double timelineSeconds) const;
  void setTimelineBeatSignature(int numerator, int denominator);
  void setTimelineTempoBpm(double bpm);
  // The standalone: the ruler, the grid and the snapping count bars from the
  // project's first bar (Project::getTimelineBarOneSeconds) while the ruler
  // shows beats - the display offset is then minus that; in seconds it is 0.
  // The plug-in leaves the offset to the host (off).
  void setBarOneFromProject(bool on);
  void setTimelineBarOneSeconds(double seconds);
  void applyBarOneOffset();
  void setTimelineGridDivision(TimelineGridDivision division);
  // The adaptive grid's step at the present zoom (AdaptiveGrid.h); the
  // grid in use when the division is Adaptive.
  adaptiveGrid::Step getAdaptiveGridStep() const;
  // Told, after the canvas is drawn, when the adaptive grid shown there
  // has another step (the zoom or the tempo changed it).
  std::function<void(adaptiveGrid::Step)> onAdaptiveGridChanged;
  // Snap (the toolbar's magnet, J): everything placed on the time grid - the
  // loop range and the warp anchors - snaps to it, as one switch (Cubase's).
  void setTimelineSnap(bool enabled);
  bool isTimelineSnapOn() const { return timelineSnap; }
  /** The grid, the ruler's mode, the snapping and Snap (J) read again from
   *  EditPreferences (changed outside this view). */
  void refreshEditPreferences();
  void toggleTimelineSnap() { setTimelineSnap(!timelineSnap); }
  std::function<void(bool)> onTimelineSnapChanged;

  // Enable/disable cycle (loop) range editing on the timeline strip.
  // Turned off in non-ARA plugin mode, where the host transport is not ours
  // to drive.
  void setCycleEditEnabled(bool enabled);
  bool isCycleEditEnabled() const { return cycleEditEnabled; }
  void setLoopEditEnabled(bool enabled);

  // Scroll
  void setScrollX(double x);
  double getScrollX() const { return scrollX; }
  // What the kept note bodies did since this was last asked, and what they
  // take (tests).
  bodyimage::Cache::Work takeBodyImageWork() { return bodyImages.takeWork(); }
  size_t bodyImageBytes() const { return bodyImages.keptBytes(); }
  /** What the picture of the bodies did since the roll was made (BodyLayer.h). */
  const bodylayer::Layer::Work &bodyLayerWork() const { return bodyLayer.workInAll(); }
  size_t bodyLayerBytes() const { return bodyLayer.keptBytes(); }
  size_t bodyLayerTiles() const { return bodyLayer.keptTiles(); }
  bool bodyLayerHasSnapshot() const { return bodyLayer.hasSnapshot(); }
  // Where a scroll is going: the scroll bars' positions. The wheel moves
  // them, and the view takes them on at their next (asynchronous) notice.
  juce::Point<double> getScrollTarget() const
  {
    return {horizontalScrollBar.getCurrentRangeStart(), verticalScrollBar.getCurrentRangeStart()};
  }
  void setScrollY(double y);
  double getScrollY() const { return scrollY; }
  // End of the scrollable timeline, in the canvas's (project) time.
  double getTimelineDuration() const;
  // Start of the scrollable timeline: 0 in Clip mode; the host's time zero,
  // expressed in project time, in Track mode (may be negative).
  double getTimelineStart() const;
  double getTimelineLength() const;
  // Host-timeline seconds at the left edge of the view.
  double getHostScrollSeconds() const;

  // Track mode (ARA): show the whole track on the host timeline. The canvas
  // stays in the active modification's time; only its scrollable range
  // widens to the song, the active take is clipped to its region, and the
  // other regions (setRegionPreviews) are drawn and clickable. Clip mode is
  // the plain source view.
  void setTrackViewMode(bool shouldShowTrack);
  bool isTrackViewMode() const { return trackViewMode; }
  void centerOnPitchRange(float minMidi, float maxMidi);
  bool centerOnCurrentPitchRange();
  void fitPitchRangeToView(float minMidi, float maxMidi);
  int getVisibleContentWidth() const;
  int getVisibleContentHeight() const;
  void setHorizontalScrollBarVisible(bool shouldShow);

  // The frame monitor (PianoRoll/FrameMonitor.h, for tests): while shown,
  // its box sits in the view's top right corner and counts this view's
  // paints.
  void setFrameMonitorShown(bool shown);
  bool isFrameMonitorShown() const { return frameMonitor != nullptr; }
  FrameMonitor *getFrameMonitor() const { return frameMonitor.get(); }
  // Where the notes in view are, in this component's coordinates: each
  // body's centre, left to right. For a test that moves a pointer over them
  // (Main/FrameRateScript.h).
  std::vector<juce::Point<float>> noteCentresInView() const;
  // (tests) The body's box of the widest note wholly in view, in the
  // component's points; empty without one.
  juce::Rectangle<float> widestNoteBoxInView() const;
  const Note *getHoveredNote() const { return hoveredNote; }
  // How many times a cached layer (pinned leads, inactive regions) was
  // drawn again: a scroll inside its area only places it (tests).
  int getLayerDraws() const { return layerDraws; }

  // Edit mode
  void setEditMode(EditMode mode);

  // The restore menu's actions (also used by tests).
  enum class NoteRestoreMode { Pitch, Formant, Amplitude, All, Edges };
  void resetNoteEdits(Note &note, NoteRestoreMode mode = NoteRestoreMode::Pitch);
  EditMode getEditMode() const { return editMode; }

  // Cancel any transient pitch edit before undo/redo changes project history.
  void cancelPitchShaperPreview();

  // View settings
  void setNoiseVisibility(bool show);
  void setShowDeltaPitch(bool show)
  {
    showDeltaPitch = show;
    repaint();
  }
  void setShowBasePitch(bool show)
  {
    showBasePitch = show;
    repaint();
  }
  void setShowSegmentsDebug(bool show)
  {
    showSegmentsDebug = show;
    repaint();
  }
  void setShowGameValuesDebug(bool show)
  {
    showGameValuesDebug = show;
    repaint();
  }
  void setShowNoteFramesDebug(bool show)
  {
    showNoteFramesDebug = show;
    repaint();
  }
  void setShowUvInterpolationDebug(bool show)
  {
    showUvInterpolationDebug = show;
    repaint();
  }
  void setShowActualF0Debug(bool show)
  {
    showActualF0Debug = show;
    repaint();
  }
  void setShowCleanedF0Debug(bool show)
  {
    showCleanedF0Debug = show;
    repaint();
  }
  void setShowVocoderF0Debug(bool show)
  {
    showVocoderF0Debug = show;
    repaint();
  }
  bool getShowDeltaPitch() const { return showDeltaPitch; }
  bool getShowBasePitch() const { return showBasePitch; }

  // Callbacks
  std::function<void(EditMode)> onEditModeRequested;
  std::function<void()> onUndoRequested;
  std::function<void()> onRedoRequested;
  std::function<void(Note *)> onNoteSelected;
  std::function<void()> onPitchEdited;
  std::function<void()> onPitchEditFinished; // Called when dragging ends
  std::function<void()> onAmplitudeEdited; // Gain commit, undo, or redo
  // Restore actions are applied here and then handed to the host exactly as
  // an undo/redo is: same UI refresh, same resynthesis trigger, nothing sent
  // to the plugin before the render lands. The argument mirrors
  // UndoableAction::requiresAudioResynthesis().
  std::function<void(bool requiresResynthesis)> onHistoryActionApplied;
  // A press on the canvas, before it edits anything (the sound history takes
  // the sound an edit starts from, SoundHistory.h).
  std::function<void()> onEditGestureStart;
  std::function<void()> onPitchPreviewRenderRequested;
  std::function<void()> onPitchEditCommitted;
  std::function<void(const Note &)> onNoteDragAudition;
  std::function<void()> onNoteDragAuditionFinished;
  std::function<void(int midiNote)> onPianoKeyAudition;
  std::function<void()> onPianoKeyAuditionFinished;
  std::function<void()> onCursorMoved;
  std::function<void(double)> onSeek;
  // The playhead moved (setPlayheadTime, or a new project).
  std::function<void(double)> onPlayheadChanged;
  // Ruler click or Shift + Alt + click: move the playhead only. While playing, playback
  // keeps going; falls back to onSeek when unset.
  std::function<void(double)> onSetPlayhead;
  // Invoked for a double-click on unoccupied canvas space. The owner seeks
  // before toggling transport so playback starts or stops at that position.
  std::function<void(double)> onCanvasEmptyDoubleClick;
  std::function<void(float)> onZoomChanged;
  std::function<void(double)> onScrollChanged;
  std::function<void(const LoopRange &)> onLoopRangeChanged;
  std::function<void(int, int)> onPreviewRegionRequested;
  std::function<void(int, int)>
      onReinterpolateUV; // Called to re-infer UV regions (startFrame, endFrame)

  void setPreviewPlaybackState(bool active, int startFrame, int endFrame);
  void setPreviewPlaybackPosition(double timeSeconds);

  // ARA: every region of the track, drawn behind the editable project. The
  // active entry keeps the region backdrop; the others are dimmed read-only
  // previews. A click inside an inactive region fires onInactiveRegionClicked
  // so the owner can make it active; if the owner swaps the project in
  // synchronously, the same click continues into the new region (selecting
  // or dragging the note under the pointer).
  void setRegionPreviews(MainViewRegionPreviewList previews);
  /** How notes are coloured (NoteRenderer::Colouring; the standalone's View
   *  menu): in track colouring the edited lead's in `activeTrack`, the other
   *  leads' faint ones in their own (their outline colour). */
  void setNoteColouring(NoteRenderer::Colouring mode, juce::Colour activeTrack);
  NoteRenderer::Colouring getNoteColouring() const { return noteColouring; }
  /** The key the song is in at a time of the timeline: the first stretch's is
   *  the one the toolbar shows (or previews); -1 root: none. */
  std::pair<int, ScaleMode> keyAt(double seconds) const;
  /** The colour the edited lead's note is drawn in (its gradient's centre). */
  juce::Colour noteBodyColour(const Note &note) const;
  std::function<void(const juce::String &)> onInactiveRegionClicked;

private:
  enum class NoteRenderPass
  {
    Body,
    Overlay,
    HoverShadow,
    HoveredBody
  };

  void drawBackgroundWaveform(juce::Graphics &g,
                              const juce::Rectangle<int> &visibleArea);
  void drawGrid(juce::Graphics &g, bool drawRowBackgrounds = true,
                bool drawGridLines = true);
  void drawTimeline(juce::Graphics &g);
  void drawLoopTimeline(juce::Graphics &g);
  void drawNotes(juce::Graphics &g, NoteRenderPass pass);
  void drawPitchCurves(juce::Graphics &g);
  void drawPianoKeys(juce::Graphics &g);
  void drawSelectionRect(juce::Graphics &g); // Box selection rectangle
  void drawAudioSourceRegionOverlay(juce::Graphics &g);
  void drawRegionPreviews(juce::Graphics &g);
  // Track mode: inactive regions' notes and pitch curves, drawn with the same
  // renderers as the active region and then greyed.
  // Notes of pinned tracks: inactive-region bodies, outlined in track colour.
  void drawPinnedTrackNotes(juce::Graphics &g,
                            const juce::Rectangle<int> &mainArea);
  void drawInactiveRegionEdits(juce::Graphics &g,
                               const juce::Rectangle<int> &mainArea);
  const MainViewRegionPreview *findActiveRegionPreview() const;
  bool previewContains(const MainViewRegionPreview &region,
                       double projectSeconds) const;
  // The view's exact zoom and scroll (a glide's ends).
  struct ViewPlace
  {
    float pixelsPerSecond = 0.0f, pixelsPerSemitone = 0.0f;
    double scrollX = 0.0, scrollY = 0.0;
  };
  ViewPlace viewPlace() const;
  void putView(const ViewPlace &place);
  void putView(const ViewGlide::View &view);
  void viewMoved();
  template <typename Jump> bool glideBy(Jump jump);
  ViewGlide viewGlide;
  ViewPlace viewGlideEnd;
  std::unique_ptr<juce::VBlankAttachment> viewGlideFrames;
  double viewGlideLastMs = 0.0;
  bool viewGlideWhenHidden = false;
  std::unique_ptr<FadeVeil> zoomVeil;
  double clampScrollX(double x) const;
  // The active region's span in project time, only in Track mode.
  std::optional<std::pair<double, double>> getTrackModeActiveSpan() const;
  const MainViewRegionPreview* findTrackRegionAtPointer(juce::Point<float>, bool notesOnly = false) const;
  bool prepareTrackPointer(juce::Point<float>, bool notesOnly = false);
  void drawLoopOverlay(juce::Graphics &g);
  void drawGameChunksDebugOverlay(juce::Graphics &g);
  void drawBreathNotes(juce::Graphics &g);
  void drawMidiReference(juce::Graphics &g) const;
  std::pair<double, double> getMidiReferenceSpan() const;
  float getDoubleClickSnapTarget(const Note& note) const;
  void drawGameValuesDebugOverlay(juce::Graphics &g);
  void updatePitchToolHandlesFromSelection();

  float midiToY(float midiNote) const;
  float yToMidi(float y) const;
  float timeToX(double time) const;
  double xToTime(float x) const;
  double getTimelineQuarterNoteSeconds() const;
  double getTimelineBeatSeconds() const;
  double getTimelineBarSeconds() const;
  double getTimelineGridSeconds() const;
  bool shouldSnapCycleToGrid() const;
  double snapTimeToTimelineGrid(double timeSeconds) const;
  bool shouldSnapWarpToGrid() const;
  double snapWarpFrameToGrid(double frame) const;
  bool isCanvasPoint(const juce::MouseEvent &e) const;
  bool isModifierZoomDrag(const juce::MouseEvent &e) const;
  // No note, handle, anchor or breath at this world point.
  bool isEmptyCanvasAt(float worldX, float worldY) const;
  void applyModifierZoomDrag(const juce::MouseEvent &e);
  void updateMouseCursorForEditMode();

  Note *findNoteAt(float x, float y);
  Note *findPreviewButtonNoteAt(float x, float y) const;

  // Breath notes (breathnotes, BreathNotes.h): the one at a world position
  // (its key, or -1). They are not selected: a press on one starts dragging
  // its level, and a double-click resets it.
  int findBreathAt(float x, float y) const;
  void beginBreathDrag(int key, float worldY);
  void dragBreaths(float worldY);
  void releaseBreaths();
  bool isDraggingBreaths() const { return breathDragging; }
  void resetBreathLevel(int key);
  juce::Rectangle<float> getPreviewButtonBounds(const Note &note) const;
  juce::Rectangle<float> getNoteHoverShadowBounds(const Note &note) const;
  PitchToolHandles::KeepMarks keepMarksFor(const Note &note) const;
  // The scissors' target: the note whose coloured blob (or row) is under
  // (x, y), within the note's own time span. `top`/`bottom` get the blob's
  // vertical extent, for the guide line.
  Note *findNoteForSplitAt(float x, float y, float *top = nullptr,
                           float *bottom = nullptr);
  juce::Rectangle<float> getResetButtonBounds(const Note &note) const;
  // The synthesis menu (spec Q12), right of the restore button.
  juce::Rectangle<float> getSynthButtonBounds(const Note &note) const;
  juce::Rectangle<int> getSynthButtonLocalBounds(const Note &note) const;
  juce::Rectangle<float> getPreviewHoverBounds(const Note &note) const;
  juce::Rectangle<int> getPreviewButtonLocalBounds(const Note &note) const;
  juce::Rectangle<float> getLockButtonBounds(const Note &note) const;
  juce::Rectangle<int> getLockButtonLocalBounds(const Note &note) const;
  juce::Rectangle<int> getResetButtonLocalBounds(const Note &note) const;
  void updatePreviewButtonBounds();
  void updatePreviewAvailability();
  std::vector<Note *> getResetTargetNotes(Note &note) const;
  // Recuts the note (and the selected notes) the way the analysis cut them.
  std::unique_ptr<UndoableAction> createRestoreSeparationAction(Note &note);
  /** "Restore edges" for the note (the selected notes when it is one of
   *  several): each one's ends back where the analysis put them
   *  (NoteSplitter::restoredEdgesFor). Null when none has moved. */
  std::unique_ptr<UndoableAction> createRestoreEdgesAction(Note &note);
  // Runs a Restore action, records it, and reports it via
  // onHistoryActionApplied so it is processed like undo/redo.
  void applyRestoreAction(std::unique_ptr<UndoableAction> action);
  void showResetMenu(Note &note);
  // How the note (and the selected notes) are rendered (spec Q12): the menu
  // of synthMenuFor(), shown.
  void showSynthMenu(Note &note);
  void setHoveredNote(Note *note);
  void updateScrollBars();
  bool nudgeSelectedNotesBySemitones(int semitoneDelta);
  bool deleteSelectedNotes();
  void reapplyBasePitchForNote(
      Note *note); // Recalculate F0 from base pitch + delta after undo/redo

  Project *project = nullptr;
  std::vector<MidiReference::Note> midiReferenceNotes;
  bool midiReferenceVisible = false;
  PitchUndoManager *undoManager = nullptr;

  // New modular components
  std::unique_ptr<CoordinateMapper> coordMapper;
  std::unique_ptr<PianoKeysRenderer> pianoKeysRenderer;
  std::unique_ptr<GridRenderer> gridRenderer;
  std::unique_ptr<TimelineRenderer> timelineRenderer;
  std::unique_ptr<WaveformBackgroundRenderer> waveformBackgroundRenderer;
  double liveTimelineEndSeconds = 0.0;
  double hostTimelineEndSeconds = 0.0;
  double liveRecordingSampleRate = 0.0;
  std::unique_ptr<NoteRenderer> noteRenderer;
  std::unique_ptr<PitchCurveRenderer> pitchCurveRenderer;
  std::unique_ptr<NoteRenderer> previewNoteRenderer;
  std::unique_ptr<PitchCurveRenderer> previewCurveRenderer;
  // What a cached layer (inactive regions, pinned leads) was drawn for. Not
  // the scroll position: the layer covers an area of the canvas around the
  // view (LayerStrip.h), and a scroll inside it only places it elsewhere.
  struct InactiveLayerKey
  {
    double displayOffset = 0.0;
    float pixelsPerSecond = 0.0f, pixelsPerSemitone = 0.0f;
    float blobHeightScale = 1.0f;
    int width = 0, height = 0;
    const void *previews = nullptr;
    bool showDeltaPitch = false, showBasePitch = false;
    juce::uint32 colours = 0; // the colour scheme's generation (Theme.h)
    bool operator==(const InactiveLayerKey &o) const
    {
      return colours == o.colours && displayOffset == o.displayOffset &&
             pixelsPerSecond == o.pixelsPerSecond &&
             pixelsPerSemitone == o.pixelsPerSemitone &&
             blobHeightScale == o.blobHeightScale && width == o.width &&
             height == o.height && previews == o.previews &&
             showDeltaPitch == o.showDeltaPitch &&
             showBasePitch == o.showBasePitch;
    }
  };
  struct InactiveMacroPreview {
    struct Binding {
      Note* display;
      const Note* source;
      float originalMidi, originalDrift;
    };
    std::shared_ptr<Project> project;
    std::function<bool()> isValid;
    std::vector<Binding> bindings;
    std::unique_ptr<PitchCurveRenderer> renderer;
  };
  std::vector<InactiveMacroPreview> inactiveMacroPreviews;
  double lastInactiveMacroUpdate = 0.0;
  struct TrackGestureNote {
    Note* note;
    Project* owner;
    float midi, finalMidi;
  };
  bool trackGestureActive = false, trackBoxSelecting = false;
  juce::Point<float> trackGestureStart, trackGestureEnd;
  std::vector<TrackPitchMacroTarget> trackGestureTargets;
  std::vector<TrackGestureNote> trackGestureNotes;
  std::vector<const Note*> trackBoxInitialSelection;
  std::vector<juce::Rectangle<float>> trackNoteBounds(const Note&, const Project&) const;
  void syncTrackPreviewSelection();
  InactiveLayerKey inactiveLayerKey;
  juce::Image inactiveLayer;
  juce::Rectangle<int> inactiveLayerArea; // world pixels the image covers
  juce::Point<double> inactiveLayerScroll; // the scroll it was drawn at
  bool inactiveLayerStrips = false;        // drawn with strips on
  InactiveLayerKey pinnedLayerKey;
  // This lead's note bodies, kept from paint to paint (BodyImageCache.h).
  bodyimage::Cache bodyImages;
  // The same bodies as one picture, a tile at a time (BodyLayer.h): what a
  // paint draws on a screen of whole pixels a point. The images above are
  // then for the hovered body alone, drawn again over its shadow.
  bodylayer::Layer bodyLayer;
  // The bodies over the rows in view from that picture, then the lines.
  void drawNoteBodiesKept(juce::Graphics &g, bool splitModeActive);
  float bodiesPaintedAtPixelsPerSecond = -1.0f; // the zoom of the last paint
  float bodiesPaintedAtPixelsPerSemitone = -1.0f;
  juce::Image pinnedLayer;
  juce::Rectangle<int> pinnedLayerArea;
  juce::Point<double> pinnedLayerScroll;
  bool pinnedLayerStrips = false;
  // What of pinnedLayerArea holds the pinned leads (layerstrip::partsToDraw).
  juce::RectangleList<int> pinnedLayerDrawn;
  int layerDraws = 0;
  // The pinned leads drawn into `target` - its (0, 0) at world `origin` -
  // within `part` (target pixels): bodies dimmed, outlines on top. The
  // renderers leave out what lies past `part` by more than `cullMargin`,
  // `cullWidth` wide from there.
  void drawPinnedPart(juce::Image &target, juce::Point<double> origin,
                      juce::Rectangle<int> part, double cullMargin, int cullWidth);
  // The rows' height in world pixels.
  int layerContentHeight() const;
  // How a cached layer is laid out in its image (LayerStrip.h).
  struct LayerPlacement
  {
    juce::Rectangle<int> area; // world pixels it covers, placed at its corner
    double originX = 0.0, originY = 0.0; // the world point at its (0, 0)
    double cullMargin = 0.0; // drawn past the area, for outlines reaching in
    int cullWidth = 0;       // the renderers' width from originX - cullMargin
  };
  // The view in world pixels, where paint() places the scrolled content.
  juce::Rectangle<int> viewInWorld(const juce::Rectangle<int> &mainArea) const;
  // The view moved off what the layer covers (or strips were switched since).
  bool layerMovedOff(const juce::Rectangle<int> &area, juce::Point<double> drawnAt,
                     bool drawnWithStrips, const juce::Rectangle<int> &view) const;
  // Where to draw a layer again: the view alone for another zoom or edit
  // (it may change again on the next step), around it when only the view
  // moved off the last one. Strips off, the view at the scroll position
  // itself, as before 2026-12-03.
  LayerPlacement placeLayer(const juce::Rectangle<int> &mainArea,
                            bool contentChanged) const;
  std::unique_ptr<ScrollZoomController> scrollZoomController;
  std::unique_ptr<PitchEditor> pitchEditor;
  std::unique_ptr<BoxSelector> boxSelector;
  std::unique_ptr<NoteSplitter> noteSplitter;
  std::unique_ptr<PitchToolHandles> pitchToolHandles;
  std::unique_ptr<PitchToolController> pitchToolController;

  std::unique_ptr<PianoRollInteractionContext> interactionContext;

  PianoRollViewState viewState;
  int &hoveredPitchToolHandle = viewState.hoveredPitchToolHandle;
  Note *hoveredNote = nullptr;
  // Breath notes: selected and hovered keys, and a level drag in progress.
  struct BreathDragItem
  {
    int key = -1;
    int sourceFirst = 0;
    int sourceLast = 0;
    int firstSample = 0;
    int lastSample = 0;
    float startDb = 0.0f;
    float db = 0.0f;
  };
  bool showBreathsAndSibilance = true;
  int hoveredBreath = -1;
  // While a breath's level is dragged: the gain the drag will apply to the
  // rendered audio, per sample, for the background waveform (worked out once
  // per drag step).
  const VisualWaveformEnvelope::GainCurve *breathGainPreview() const;
  mutable VisualWaveformEnvelope::GainCurve breathPreview;
  mutable bool breathPreviewValid = false;
  bool breathDragging = false;
  float breathDragStartY = 0.0f;
  int breathDragGrabbed = -1;
  std::vector<BreathDragItem> breathDragItems;
  Button previewButton;
  Button resetButton;
  Button synthButton;
  Button lockButton;
  // The lock's three states, drawn in the colour scheme (again when it changes).
  void paintLockSheet();
  void colourSchemeChanged() override;
  int lockButtonWidth = 28;
  int lockButtonHeight = 28;
  // The accompaniment's lane (PianoRollAccompanimentLane.cpp).
  std::optional<LaneClip> laneClip;
  NoteRenderer::Colouring noteColouring = NoteRenderer::Colouring::accuracy;
  juce::Colour activeTrackColour;
  bool laneClipSelected = false;
  float lanePeakScale = 1.0f; // the loudest peak drawn full height
  void drawAccompanimentLane(juce::Graphics &g);
  bool laneMouseDown(const juce::MouseEvent &e);
  bool pinnedOutsideTrackView = false;
  // The project's end on the ruler (PianoRollProjectEnd.cpp).
  double projectEndSeconds = 0.0;
  bool projectEndShown = false;
  bool projectEndDragging = false;
  double projectEndDragSeconds = 0.0;
  float projectEndX() const;
  void drawProjectEnd(juce::Graphics &g);
  bool projectEndMouseDown(const juce::MouseEvent &e);
  void projectEndMouseDrag(const juce::MouseEvent &e);
  void projectEndMouseUp();
  // The flags on the ruler.
  void drawKeyFlags(juce::Graphics &g);
  bool keyFlagMouseDown(const juce::MouseEvent &e);
  void keyFlagMouseDrag(const juce::MouseEvent &e);
  void keyFlagMouseUp();
  void showKeyFlagMenu(int stretch, juce::Point<int> screenPosition);
  void showAddKeyChangeMenu(double seconds, juce::Point<int> screenPosition);
  bool commitKeyEdit(const KeyState &before, const KeyState &after, const juce::String &name);
  int keyRootAtViewLeft() const;
  ScaleMode keyModeAtViewLeft() const;
  int keyFlagDragIndex = -1; // the change being dragged, or -1
  float keyFlagDragGrab = 0.0f;
  std::vector<KeyChange> keyFlagDragBefore;
  int previewButtonWidth = 28;
  int previewButtonHeight = 28;
  int resetButtonWidth = 28;
  int resetButtonHeight = 28;
  int synthButtonWidth = 28;
  int synthButtonHeight = 28;
  bool previewPlaybackActive = false;
  int previewPlaybackStartFrame = 0;
  int previewPlaybackEndFrame = 0;
  double previewPlaybackCurrentTime = 0.0;

  float &pixelsPerSecond = viewState.pixelsPerSecond;
  float &pixelsPerSemitone = viewState.pixelsPerSemitone;

  double &cursorTime = viewState.cursorTime;
  bool playbackActive = false;
  double playheadTime = 0.0;
  bool playheadMarkerVisible = false;
  void drawPlayheadMarker(juce::Graphics &g);
  double &scrollX = viewState.scrollX;
  double &scrollY = viewState.scrollY;

  // Edit mode
  EditMode &editMode = viewState.editMode;
  juce::MouseCursor splitMouseCursor;
  juce::MouseCursor mergeMouseCursor;
  juce::MouseCursor zoomMouseCursor;

  // View settings
  bool &showDeltaPitch = viewState.showDeltaPitch;
  bool &showBasePitch = viewState.showBasePitch;
  bool &showSegmentsDebug = viewState.showSegmentsDebug;
  bool &showGameValuesDebug = viewState.showGameValuesDebug;
  bool &showNoteFramesDebug = viewState.showNoteFramesDebug;
  bool &showUvInterpolationDebug = viewState.showUvInterpolationDebug;
  bool &showActualF0Debug = viewState.showActualF0Debug;
  bool &showCleanedF0Debug = viewState.showCleanedF0Debug;
  bool &showVocoderF0Debug = viewState.showVocoderF0Debug;
  bool &snapToSemitoneDrag = viewState.snapToSemitoneDrag;
  DragSnapMode &dragSnapMode = viewState.dragSnapMode;
  int &pitchReferenceHz = viewState.pitchReferenceHz;
  TimelineDisplayMode &timelineDisplayMode = viewState.timelineDisplayMode;
  int &timelineBeatNumerator = viewState.timelineBeatNumerator;
  int &timelineBeatDenominator = viewState.timelineBeatDenominator;
  double &timelineTempoBpm = viewState.timelineTempoBpm;
  TimelineGridDivision &timelineGridDivision = viewState.timelineGridDivision;
  // The adaptive step last told to onAdaptiveGridChanged.
  std::optional<adaptiveGrid::Step> toldAdaptiveStep;
  void tellAdaptiveGridStep();
  bool &timelineSnap = viewState.timelineSnap;
  bool &cycleEditEnabled = viewState.cycleEditEnabled;
  ScaleMode &selectedScaleMode = viewState.selectedScaleMode;
  int &selectedScaleRootNote = viewState.selectedScaleRootNote;
  std::optional<int> &previewScaleRootNote = viewState.previewScaleRootNote;
  std::optional<ScaleMode> &previewScaleMode = viewState.previewScaleMode;

  // Interaction handlers (state machine pattern)
  std::unique_ptr<LoopDragHandler> loopDragHandler_;
  std::unique_ptr<SelectHandler> selectHandler_;
  std::unique_ptr<SplitHandler> splitHandler_;
  std::unique_ptr<PitchShaperHandler> pitchShaperHandler_;
  std::unique_ptr<WarpHandler> warpHandler_;
  InteractionHandler *currentHandler_ = nullptr;


  // Scrollbars
  juce::ScrollBar horizontalScrollBar{false};
  juce::ScrollBar verticalScrollBar{true};
  bool showHorizontalScrollBar = true;

  std::unique_ptr<FrameMonitor> frameMonitor;
  void placeFrameMonitor();

public:
  void invalidateWaveformCache();
  void invalidateBasePitchCache();
  // The synthesis menu as it opens on this note (and the selected notes):
  // its three ways, marked with a ring where the detector decides and a dot
  // where the user chose, and "Back to Automatic". Public for the tool that
  // draws it (WarpRender --synth-menu-shot): a popup closes by itself when
  // the App is driven in the background, so it cannot be captured there.
  juce::PopupMenu synthMenuFor(Note &note);
  // What choosing an entry of that menu does: the way of rendering for this
  // note (and the selected notes), as one history step (SynthChoiceAction.h).
  // Public so that the tests and the tools make the choice the App makes.
  void chooseSynthEngine(Note &note, Note::SynthEngine engine);
  void chooseHighsCrossover(double hz);
  void beginMacroCurvePreview(const std::vector<Note*>& notes);
  void endMacroCurvePreview();
  std::function<std::vector<TrackPitchMacroTarget>()> getTrackEditTargets;
  bool beginTrackGesture(const juce::MouseEvent&);
  void updateTrackGesture(const juce::MouseEvent&);
  void finishTrackGesture();
  void beginInactiveMacroPreview(const std::vector<TrackPitchMacroTarget>& targets);

private:
  // Mouse drag throttling
  juce::int64 lastDragRepaintTime = 0;
  bool modifierZoomDragActive = false;
  juce::Point<float> modifierZoomLastPosition;
  bool pianoKeyAuditionMouseDown = false;
  bool middleButtonScrubActive = false;
  MainViewRegionPreviewList regionPreviews;
  bool trackViewMode = false;
  bool barOneFromProject = false;
  double regionPreviewsEndSeconds = 0.0;
  // Set when a click only activated another region (its project was not
  // ready yet), so the rest of that gesture must not edit anything.
  bool swallowGestureUntilMouseUp = false;
  // Shift + Alt + drag: the playhead follows the pointer and is set on
  // release.
  bool playheadDragActive = false;
  double playheadDragTime = 0.0;
  void previewPlayheadDrag(double time);

  // Re-applies the hover-button tooltips after a language change; the menus
  // and handle labels are built on demand, so they need nothing here.
  void refreshLocalisedText();

  LocalisationWatcher languageWatcher{[this] { refreshLocalisedText(); }};

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PianoRollComponent)
};
