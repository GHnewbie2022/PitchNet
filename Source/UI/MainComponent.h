#pragma once

#include "Main/LeadLoadProgress.h"
#include "../Audio/EditorController.h"
#include "../Audio/ReferenceAudio.h"
#include "../Models/Session.h"
#include "../Models/SessionSave.h"
#include "Main/SessionMixer.h"
#include "Main/LeadTracks.h"
#include "Main/TrackDrop.h"
#include "IMainView.h"
#include "../Audio/IO/AudioFileManager.h"
#include "../JuceHeader.h"
#include "../Models/Project.h"
#include "../Utils/AppLogger.h"
#include "../Undo/UndoActions.h"
#include "CustomMenuBarLookAndFeel.h"
#include "CustomTitleBar.h"
#include "Commands.h"
#include "Components/AppFont.h"
#include "Components/FadeVeil.h"
#include "Components/CardMorph.h"
#include "Components/CardDrop.h"
#include "Main/MenuHandler.h"
#include "Main/FrameRateScript.h"
#include "Main/SettingsManager.h"
#include "Main/PluginUiScale.h"
#include "Main/PlayheadClock.h"
#include "ParameterPanel.h"
#include "TrackListPanel.h"
#include "MixerPanel.h"
#include "PianoRollComponent.h"
#include "PianoRollWorkspaceView.h"
#include "SettingsOverlay.h"
#include "ToolbarComponent.h"
#include "Wizard/WelcomeOverlay.h"
#include "Wizard/WizardOverlay.h"
#include "Wizard/StemPreview.h"
#include "Workspace/WorkspaceComponent.h"

#include <atomic>
#include <cstdint>
#include <cmath>
#include <thread>
#include <map>
#include <vector>

class PolyLabWindow;

class AnalysisBackdrop : public juce::Component {
public:
  AnalysisBackdrop() {
    setInterceptsMouseClicks(true, true);
  }

  void paint(juce::Graphics &g) override {
    g.fillAll(theme::dark().withAlpha(0.40f));
  }
};

class AnalysisProgressPopup : public juce::Component {
public:
  // Empty title shows the default analysis title.
  void setTitle(const juce::String &newTitle) {
    title = newTitle;
    repaint();
  }
  void setProgress(double newProgress) {
    progress = juce::jlimit(0.0, 1.0, newProgress);
    repaint();
  }

  void paint(juce::Graphics &g) override {
    // Seen at all? (K9: opened from Finder at launch, none was seen.)
    if (!paintedSinceShown) {
      paintedSinceShown = true;
      LOG("progress: first painted at " + juce::String(juce::roundToInt(progress * 100.0)) + "%, bounds " +
          getBounds().toString() + ", window on screen " +
          juce::String(getPeer() != nullptr && getTopLevelComponent()->isOnDesktop() ? "yes" : "no"));
    }
    auto bounds = getLocalBounds().toFloat();
    g.setColour(theme::grey(0xFF333333u));
    g.fillRoundedRectangle(bounds, 7.0f);

    g.setColour(theme::grey(0xFFEFEFEFu));
    g.setFont(AppFont::getFont(16.0f));
    g.drawText(title.isNotEmpty() ? title : TR("progress.analyzing_title"),
               getLocalBounds().withHeight(44).translated(0, 4),
               juce::Justification::centred, false);

    auto bar = juce::Rectangle<float>(29.0f, 53.0f, bounds.getWidth() - 58.0f, 20.0f);
    const auto barRadius = bar.getHeight() * 0.5f;
    g.setColour(theme::grey(0xFF191717u));
    g.fillRoundedRectangle(bar, barRadius);

    auto fillBounds = bar.reduced(2.0f);
    auto fill = fillBounds.withWidth(fillBounds.getWidth() * static_cast<float>(progress));
    if (fill.getWidth() > 0.0f) {
      g.setColour(theme::grey(0xFF9A9A9Au));
      g.fillRoundedRectangle(fill, fillBounds.getHeight() * 0.5f);
    }

    g.setColour(theme::grey(0xFFEFEFEFu));
    g.setFont(juce::Font(juce::FontOptions(12.0f)).boldened());
    g.drawText(juce::String(static_cast<int>(std::round(progress * 100.0))) + "%",
               bar.toNearestInt(), juce::Justification::centred, false);
  }

  void visibilityChanged() override {
    paintedSinceShown = false;
    LOG(juce::String("progress: ") + (isVisible() ? "shown" : "hidden") + ", window showing " +
        (isShowing() ? "yes" : "no") + ", bounds " + getBounds().toString());
  }

private:
  double progress = 0.0;
  juce::String title;
  bool paintedSinceShown = false;
};

class MainComponent : public juce::Component,
                      public juce::Timer,
                      public juce::KeyListener,
                      public juce::FileDragAndDropTarget,
                      public juce::ApplicationCommandTarget,
                      public IMainView,
                      private theme::Listener {
public:
  using juce::Component::keyPressed;
  explicit MainComponent(bool enableAudioDevice = true);
  ~MainComponent() override;

  void requestClose(std::function<void()> onClose);

  void paint(juce::Graphics &g) override;
  void paintOverChildren(juce::Graphics &g) override;
  void resized() override;

  void timerCallback() override;

  // KeyListener
  bool keyPressed(const juce::KeyPress &key,
                  juce::Component *originatingComponent) override;

  // ApplicationCommandTarget interface
  juce::ApplicationCommandTarget* getNextCommandTarget() override;
  void getAllCommands(juce::Array<juce::CommandID>& commands) override;
  void getCommandInfo(juce::CommandID commandID, juce::ApplicationCommandInfo& result) override;
  bool perform(const ApplicationCommandTarget::InvocationInfo& info) override;

  // Mouse handling for window dragging on macOS
  void mouseDown(const juce::MouseEvent &e) override;
  void mouseDrag(const juce::MouseEvent &e) override;
  void mouseDoubleClick(const juce::MouseEvent &e) override;

  // FileDragAndDropTarget
  bool isInterestedInFileDrag(const juce::StringArray &files) override;
  void filesDropped(const juce::StringArray &files, int x, int y) override;
  void fileDragEnter(const juce::StringArray &files, int x, int y) override;
  void fileDragMove(const juce::StringArray &files, int x, int y) override;
  void fileDragExit(const juce::StringArray &files) override;

  // Opens a project or audio file chosen outside the UI (command line, file
  // manager). Ignored in plugin mode and for files that no longer exist.
  void openFileFromPath(const juce::File &file);

  // The standalone opened by itself, with no file: the two ways to begin
  // (spec section 15). Anything opened afterwards takes the screen away.
  void showWelcome();
  // The wizard: for the project that is open, or - with none - for the two
  // files of a new one.
  void showWizard(bool fromWelcome = false);

  // Plugin mode
  bool isPluginMode() const { return !enableAudioDeviceFlag; }
  juce::Component *getComponent() override { return this; }
  Project *getProject() const override {
    return editorController ? editorController->getProject() : nullptr;
  }
  std::unique_ptr<Project>
  exchangeProject(std::unique_ptr<Project> project) override;
  Vocoder *getVocoder() const override {
    return editorController ? editorController->getVocoder() : nullptr;
  }
  void bindBackendController(EditorController *controller) override;
  void bindUndoManager(PitchUndoManager *manager) override;
  MainViewViewportState getViewportState() const override;
  void restoreViewportState(const MainViewViewportState &state) override;
  bool hasAnalyzedProject() const override;
  void bindRealtimeProcessor(RealtimePitchProcessor &processor) override;
  juce::String serializeProjectJson() const override;
  bool restoreProjectJson(const juce::String &json) override;
  bool restoreProjectSnapshot(const Project &project) override;
  void refreshMidiReference() override { parameterPanel.refreshMidiReference(); }
  void setStatusMessage(const juce::String &message) override {
    toolbar.setStatusMessage(message);
  }
  void showAnalysisProgress(double progress) override;
  void hideAnalysisProgress() override;
  void finishBackendRender(bool success) override;
  /** The render's bar goes once nothing is rendering and nothing is
   *  waiting to: a request made during a render starts no render of its
   *  own (EditorController::resynthesizeIncrementalAsync cancels the
   *  running one and runs again, ending with the first request's callback),
   *  so a bar tied to each request's own end stayed up at 100% for good
   *  (the user, 2026-12-07: a second drag before the bar was through). A
   *  render's end that comes after a newer one has started leaves that
   *  one's bar up. */
  void endRenderWaitWhenIdle();
  void setRenderProgress(RenderFraction fraction) override {
    toolbar.setRenderProgress(fraction);
  }
  void setTrackPitchMacroTargets(
      std::function<std::vector<TrackPitchMacroTarget>()> callback) override {
    pianoRoll.getTrackEditTargets = callback;
    pianoRollView.getTrackPitchMacroTargets = std::move(callback);
  }
  void setOnProjectDataChanged(std::function<void()> callback) override {
    onProjectDataChanged = std::move(callback);
  }
  void setOnPitchEditFinished(std::function<void()> callback) override {
    onPitchEditFinished = std::move(callback);
  }
  void setOnRequestBackendRender(
      std::function<void(const Project &)> callback) override {
    onRequestBackendRender = std::move(callback);
  }
  void setOnRequestBackendPreview(
      std::function<void(const Project &, int, int)> callback) override {
    onRequestBackendPreview = std::move(callback);
  }
  void setOnStopBackendPreview(std::function<void()> callback) override {
    onStopBackendPreview = std::move(callback);
  }
  void setOnIsBackendPreviewSounding(std::function<bool()> callback) override {
    onIsBackendPreviewSounding = std::move(callback);
  }
  void setOnIsBackendRenderBusy(std::function<bool()> callback) override {
    onIsBackendRenderBusy = std::move(callback);
  }
  void setOnRequestDragAudition(
      std::function<void(const juce::AudioBuffer<float> &, double, bool, int)> callback) override {
    onRequestDragAudition = std::move(callback);
  }
  void setOnStopDragAudition(std::function<void()> callback) override {
    onStopDragAudition = std::move(callback);
  }
  void setOnRequestHostPlayState(
      std::function<void(bool)> callback) override {
    onRequestHostPlayState = std::move(callback);
  }
  void setOnRequestHostStop(std::function<void()> callback) override {
    onRequestHostStop = std::move(callback);
  }
  void setOnRequestHostSeek(
      std::function<void(double)> callback) override {
    onRequestHostSeek = std::move(callback);
  }
  void setOnRequestHostLoopRange(
      std::function<void(double, double, bool, bool)> callback) override {
    onRequestHostLoopRange = std::move(callback);
  }
  void setOnRecordArmChanged(std::function<void(bool)> callback) override {
    onRecordArmChanged = std::move(callback);
  }
  void setRecordControlVisible(bool visible) override {
    toolbar.setRecordControlVisible(visible);
  }
  void updateTrackList(const std::vector<MainViewTrackEntry> &tracks,
                       const juce::String &activeKey) override;
  void setOnTrackSelected(
      std::function<void(const juce::String &)> callback) override {
    trackListPanel.onTrackSelected = std::move(callback);
  }
  void setOnTrackPinChanged(
      std::function<void(const juce::String &, bool)> callback) override {
    trackListPanel.onTrackPinChanged = std::move(callback);
  }
  bool getUseDawTrackColour() const override {
    return trackListPanel.getUseDawTrackColour();
  }
  void setOnTrackColourModeChanged(std::function<void()> callback) override {
    onTrackColourModeChanged = std::move(callback);
  }
  void updateRegionPreviews(MainViewRegionPreviewList previews) override;
  void setTrackViewModeAvailable(bool available) override;
  bool isTrackViewMode() const override {
    return pianoRollView.isTrackViewMode();
  }
  void setOnTrackViewModeChanged(std::function<void(bool)> callback) override {
    onTrackViewModeChanged = std::move(callback);
  }
  void setOnRegionActivationRequested(
      std::function<void(const juce::String &)> callback) override {
    onRegionActivationRequested = std::move(callback);
  }
  void setHostTransportControlAvailable(bool available) override;
  bool isHostTransportControlAvailable() const {
    return hostTransportControlAvailable;
  }
  void updateRecordArmState(bool armed) override {
    toolbar.setRecordArmed(armed);
  }
  void beginLiveRecording(double sampleRate,
                          double timelineOffsetSeconds) override;
  void appendLiveRecordingAudio(
      const juce::AudioBuffer<float> &buffer) override;
  juce::Point<int> getSavedWindowSize() const;

  // Check if ARA mode is active.
  bool isARAModeActive() const;

  // Plugin mode - host audio handling
  void setHostAudio(const juce::AudioBuffer<float> &buffer,
                    double sampleRate,
                    double timelineOffsetSeconds = 0.0) override;
  void updateHostAudioTimelineOffset(double timelineOffsetSeconds) override;
  void clearHostAudio() override;
  void focusTimelineRange(double startSeconds, double endSeconds) override;
  void fitAnalyzedPitchRangeToView() override;

  // Plugin mode callbacks
  std::function<void()>
      onProjectDataChanged; // Called when project data is ready or changed
  std::function<void()>
      onPitchEditFinished; // Called when pitch editing is finished
                           // (Melodyne-style: triggers real-time update)
  std::function<void(const Project &)> onRequestBackendRender;
  std::function<void(const Project &, int, int)> onRequestBackendPreview;
  std::function<void()> onStopBackendPreview;
  std::function<bool()> onIsBackendPreviewSounding;
  std::function<bool()> onIsBackendRenderBusy;
  std::function<void(const juce::AudioBuffer<float> &, double, bool, int)> onRequestDragAudition;
  std::function<void()> onStopDragAudition;

  // Plugin mode - request host transport control (optional; only works if host
  // supports it)
  std::function<void(bool shouldPlay)> onRequestHostPlayState;
  std::function<void()> onRequestHostStop;
  std::function<void(double timeInSeconds)> onRequestHostSeek;
  std::function<void(double startSeconds, double endSeconds, bool enabled,
                     bool hasRange)>
      onRequestHostLoopRange;
  std::function<void(bool armed)> onRecordArmChanged;

  // Plugin mode - update playback position from host
  void updatePlaybackPosition(double timeSeconds) override;
  void setTimelineDisplayOffset(double seconds) override;
  void updateHostPlaybackState(bool isPlaying) override;
  void updateHostTimelineState(double bpm, int numerator,
                               int denominator) override;
  void updateHostMusicalTimeline(bool available, double bpm, int numerator,
                                 int denominator, bool hasSignature) override;
  void updateHostLoopRange(double startSeconds, double endSeconds,
                           bool enabled, bool hasRange) override;
  void notifyHostStopped() override; // Called when host stops playback
  void triggerResynthesis() override; // Triggered by DAW parameter automation

private:
  void openFile();
  void exportFile();
  void exportMidiFile();
  void openMidiReference();
  // Writes the notes to a temp .mid for drag-and-drop into a DAW. Returns an
  // empty File when there is nothing to export or the write fails.
  juce::File createMidiDragFile();
  void play();
  void pause();
  // The standalone's metronome (spec editing-ui.md): on or off (the
  // toolbar's button, C), its volume (right-click), and the engine given
  // the song's tempo and signature.
  void setMetronomeOn(bool on);
  void syncMetronome();
  void showMetronomeVolume(juce::Rectangle<int> screenArea);
  // The standalone: the first bar's place - typed in the panel, or "bar N
  // starts here" at the playhead (asked which bar). Grid, ruler, snapping
  // and metronome follow; the audio does not move.
  void setBarOneSeconds(double seconds);
  void askBarAtPlayhead();
  bool metronomeOn = false;
  void stop();
  // scrollToCursor=false leaves the view where it is (used when stop/finish
  // rewinds the cursor while Auto Scroll is off).
  void seek(double time, bool scrollToCursor = true);
  // The playhead is where playback starts (standalone): set by a timeline
  // click, Shift+Alt+click on the canvas and the transport jumps. Playback
  // runs from it and returns to it on pause and stop; it does not follow
  // playback. Moves the playback position there too. In plugin mode the
  // host owns the transport, and this only seeks it.
  void setPlayhead(double time, bool scrollToCursor = true);
  void previewNoteRegion(int startFrame, int endFrame);
  void finishPreviewRegion(bool restorePosition);
  void auditionDraggedNote(const Note &note);
  void finishDraggedNoteAudition();
  void dispatchPendingDragAudition();
  // Plugin mode: a short resampled loop of the note's recording.
  // Standalone: the dragged note rendered by the real synthesizer at the
  // pitch it is dragged to, looped whole.
  void startDragRender();
  void playDraggedNoteFromComposite(bool keepPosition);
  // Marks the notes of the drag (the dragged note, and the selection of a
  // multi-note drag) dirty for a render.
  void markDraggedNotesDirty();
  void auditionPianoKey(int midiNote);
  void finishPianoKeyAudition();
  void jumpTransport(bool forward);
  void resynthesizeIncremental(); // Incremental synthesis on edit
  void showSettings();
  void showPolyphonicLab();
  void openRecentFile(const juce::File &file);
  void addRecentFile(const juce::File &file);
  void refreshRecentFilesMenu();

  void onNoteSelected(Note *note);
  void onPitchEdited();
  void onZoomChanged(float pixelsPerSecond);
  void reinterpolateUV(int startFrame,
                       int endFrame); // Re-infer UV regions using FCPE
  void notifyProjectDataChanged();
  void fitAnalyzedPitchRangeToView(Project &project);
  void applyUiBrightness(double brightnessPercent);
  // Standalone: draws the whole App at the chosen size (UiScale.h), stepping
  // down when the smallest window would not fit the screen.
  void applyUiScale(int percent);
  // The user picked a size (parameter panel or welcome screen): remembered, then applied.
  void chooseUiScale(int percent);
  // The user picked a colour scheme (parameter panel): saved, then the old
  // look faded out over the new (motion.md).
  void chooseColourScheme(theme::Scheme scheme);
  /** The interface size the pickers show: the plug-in's own in the plug-in. */
  int shownUiScalePercent() const;
  void showUiScale(int percent);
  // Welcome screen, "Clear": the list of recent files, emptied everywhere it shows.
  void clearRecentFiles();

  void reloadInferenceModels(bool async = false);
  bool isInferenceBusy() const;
  // Keeps the Rendering card's device row in step with the execution provider
  // chosen in Settings - the list is per-provider, and so is the default.
  void refreshRenderDeviceOptions();
  void applyCachedHostLoopRange();
  void checkForUpdatesOnLaunch();
  void showUpdateAvailablePopup(const juce::String &latestVersion,
                                const juce::String &releaseNotes);
  void skipUpdateVersion(const juce::String &version);
  void showAboutPopup();

  void loadAudioFile(const juce::File &file,
                     std::optional<MidiReference::State> reference = std::nullopt);
  void clearProjectForNewLoad(std::optional<MidiReference::State> reference = std::nullopt);
  // remember: listed among the recent files (not a session's track file,
  // opened through its session).
  void openProjectFile(const juce::File &file, bool remember = true);
  void openLoadedProject(const juce::File &file, std::shared_ptr<Project> loadedProject);
  // After a project is shown: one stretched before the stretch went by kind
  // (format 9) is laid out again and its edits rendered anew.
  void layOutProjectStretchedTheOldWay();
  // Shows an opened project (copied into the editor); findRecording looks
  // for the recording of an embedded project (spec Q5).
  void showOpenedProject(const juce::File &file, const Project &openedProject,
                         bool findRecording);
  // A project that links its recording (spec Q11): read it (asking for it
  // when missing), refuse another shape, analyse again where it changed.
  // `relinked`: the file was chosen with Relink Recording, so the project
  // differs from what is saved even where the audio is the same.
  void openLinkedProject(const juce::File &file, std::shared_ptr<Project> loadedProject,
                         const juce::File &chosen = {}, bool relinked = false);
  // File > Relink Recording (standalone): another file takes the place of
  // the project's recording - a copy cleaned in RX, or the same file after it
  // was overwritten. The project as a save would write it now is read back
  // and opened with that file (openLinkedProject): every edit and every
  // note's synthesis choice stays, and only where the audio differs is the
  // pitch detected again and the edited notes rendered again.
  void relinkProjectRecording();
  void relinkProjectRecording(const juce::File &recording);
  void analyzeAudio();
  void analyzeAudio(
      Project &targetProject,
      const std::function<void(double, const juce::String &)> &onProgress,
      std::function<void()> onComplete = nullptr);
  void segmentIntoNotes();
  void segmentIntoNotes(Project &targetProject);

  void saveProject(bool saveAs = false, std::function<void(bool)> onComplete = {});
  juce::String projectSaveSnapshot() const;
  juce::String savedProjectSnapshot; // the plug-in's project as last saved (the standalone's leads: LeadTracks)
  bool closePromptActive = false;
  void restoreProjectPresentation();
  // The view (scroll, zoom) and playhead saved with a project.
  void rememberViewInProject(Project &project) const;
  void restoreViewFromProject();

  void undo();
  void redo();
  // Shared by undo, redo and the note Restore menu, so all three process a
  // history change identically.
  void afterHistoryChange(bool requiresResynthesis);
  // The sound history (Undo/SoundHistory.h): a step undone or redone gets
  // its sound pasted back when it can (true: there is something to hand on).
  bool soundAfterStep(PitchUndoManager &history, bool redo);
  void soundStepAdded(UndoableAction &action);
  void applyDeferredSound(Project &project);
  bool canvasRenderIdle() const;
  void trySettleSound();
  void setEditMode(EditMode mode);
  void setToolGroupEnabled(bool enabled);

  std::unique_ptr<EditorController> ownedEditorController;
  EditorController *editorController = nullptr;
  // The history the window edits with: in the standalone the lead's on the
  // canvas (LeadTracks), in the plug-in the region's (bindUndoManager).
  void useUndoManager(PitchUndoManager *manager);
  // A lead onto the canvas (LeadCanvas::show).
  void showLead(std::unique_ptr<Project> project, PitchUndoManager &history);
  // The project's length (multi-lead plan, section 2.10; standalone): the
  // canvas's lead padded or unpadded is given to the engine again; the
  // ruler's end mark follows; the File menu asks for it.
  void reloadCanvasAudio();
  void refreshProjectEnd();
  // The other leads' notes, faint on the canvas (stage 6): one pinned
  // preview each, pointing at its Project without owning it.
  void publishLeadPreviews();
  void askProjectLength();
  // The loading window's title: "(2/3)" while a session's leads are opened.
  juce::String loadingProjectTitle() const;
  // Debug recording (DebugJournal.h).
  void wireDebugJournal(PitchUndoManager *manager);
  Project *debugJournalProject = nullptr; // the project the journal last saw opened
  int lastJournalSwapCount = 0;          // AudioEngine swaps already recorded
  void markDebugJournal();
  // The frame rate test (Main/FrameRateScript.h), the standalone's.
  std::unique_ptr<FrameRateScript> frameRateScript;
  void startFrameRateTest();
  // PITCHNET_FPS_SCRIPT's wait for a project with notes (it calls itself).
  std::shared_ptr<std::function<void(int)>> frameRateTestWait;
  PitchUndoManager *undoManager = nullptr;
  std::unique_ptr<juce::ApplicationCommandManager> commandManager;
  bool toolGroupEnabled = true;
  bool previewRegionActive = false;
  // Plug-in: since when the host has played (updateHostPlaybackState).
  double hostPlayingSinceMs = 0.0;
  double previewRegionEndTime = 0.0;
  double previewRegionReturnTime = 0.0;
  double previewRegionStartTime = 0.0;
  double previewRegionWallClockStartMs = 0.0;
  bool previewRegionWasProjectPlaying = false;
  bool dragAuditionEnabled = false;
  bool noteDragAuditionActive = false;
  bool noteDragAuditionBackendPreviewStarted = false;
  bool noteDragAuditionPending = false;
  bool noteDragAuditionWasPlaying = false;
  double noteDragAuditionReturnTime = 0.0;
  int noteDragAuditionStartFrame = 0;
  int noteDragAuditionEndFrame = 0;
  juce::int64 noteDragAuditionLastInputMs = 0;
  float pendingNoteDragAuditionMidiNote = 60.0f;
  static constexpr juce::int64 noteDragAuditionDebounceMs = 20;
  // Standalone drag audition through the real synthesizer.
  bool dragRenderInFlight = false;
  bool dragRenderTouched = false;      // a render committed during this drag
  bool resynthRequestedDuringDrag = false;
  bool resynthAfterDragRender = false; // an edit's render waits for ours
  float dragAuditionRenderedMidi = 0.0f;
  std::atomic<bool> dragRenderRerun{false};

  // New modular components
  std::unique_ptr<AudioFileManager> fileManager;
  std::unique_ptr<MenuHandler> menuHandler;
  std::unique_ptr<SettingsManager> settingsManager;
  // The right panel's settings kept for every project (EditPreferences):
  // saved to config.json and shown again whenever they change, here or in
  // another plug-in instance.
  std::unique_ptr<EditPreferences::Subscription> editPreferencesWatch;
  // The plug-in: its interface size, shown when another window changes it.
  std::unique_ptr<pluginuiscale::Subscription> pluginUiScaleWatch;
  void editPreferencesChanged();

  const bool enableAudioDeviceFlag;

  CustomMenuBarLookAndFeel menuBarLookAndFeel;
  juce::MenuBarComponent menuBar;
#if JUCE_MAC
  juce::PopupMenu macExtraAppleMenuItems;
#endif
  ToolbarComponent toolbar;
  WorkspaceComponent workspace;
  PianoRollComponent pianoRoll;
  PianoRollWorkspaceView pianoRollView;
  ParameterPanel parameterPanel;
  TrackListPanel trackListPanel; // content of the left side panel (the plug-in)
  MixerPanel mixerPanel;         // content of the left side panel (the standalone)
  std::function<void()> onTrackColourModeChanged;
  float uiBrightnessFactor = 1.0f; // 1.0 = unchanged, see applyUiBrightness()
  AnalysisBackdrop analysisBackdrop;
  AnalysisProgressPopup analysisProgressPopup;

  // Shared across editors so tooltips can extend beyond their native windows.
  std::shared_ptr<juce::TooltipWindow> tooltipWindow;

  std::unique_ptr<SettingsOverlay> settingsOverlay;
  // Experimental polyphonic test bench (standalone only), Source/UI/Polyphonic.
  std::unique_ptr<PolyLabWindow> polyLabWindow;

  // Spec Q5 for a project with embedded audio: find its recording (saved
  // path, or `chosen`, or one beside the project with its name) and load it.
  bool attachProjectRecording(Project &project, const juce::File &projectFile,
                              const juce::File &chosen = {});
  void askForProjectRecording();

  // The session (spec section 15, the track list; standalone only;
  // Main/MainComponent_Session.cpp): the tracks of what is open - the one
  // that is tuned (the project on the canvas, in its own track file) and
  // the reference tracks heard beside it - and the session file that
  // strings them together.
  Session session;
  SessionMixer sessionMixer{session}; // the tracks as the playback engine plays them
  juce::String savedSessionSnapshot;  // the session as it was opened or saved last
  // How the session follows the next project that is shown.
  enum class SessionAdoption
  {
    fromProject, // a track file or a recording opened by itself: a session of its own
    pending,     // a session file is being opened: pendingSession, read from it
    keep         // the same document shown again (another recording linked): as it is
  };
  SessionAdoption sessionAdoption = SessionAdoption::fromProject;
  std::optional<Session> pendingSession;
  // The leads (multi-lead plan; standalone only; Main/LeadTracks.h): each
  // its own Project and history, the one on the canvas edited, the others
  // put aside and heard as layers. The window is their canvas.
  struct LeadCanvas final : LeadTracks::Canvas {
    explicit LeadCanvas(MainComponent &window) : owner(window) {}
    Project *shown() override;
    std::unique_ptr<Project> take() override;
    void show(std::unique_ptr<Project> project, PitchUndoManager &history) override;
    MainComponent &owner;
  };
  LeadCanvas leadCanvas{*this};
  LeadTracks leadTracks{session, sessionMixer, leadCanvas};
  // The song's key kept with the lead on the canvas (LeadTracks::syncKeyFromCanvas).
  void followSongKey();
  // The session was replaced whole: the leads begin anew, the first on the canvas.
  void resetLeads();
  // The user asked for another lead: now, or once the render running ends.
  void requestActivate(const juce::String &id);
  void activatePending();
  juce::String pendingActivateId;
  // Undo and redo in the order of every history (LeadTracks): a step on
  // another lead shows that lead first - after a running render, the step
  // waiting here (one at most).
  void historyStep(bool back);
  int pendingHistoryStep = 0; // 1 undo, 2 redo, once the lead is shown
  bool historyCanUndo() const;
  bool historyCanRedo() const;
  void refreshUndoButtons();
  // The canvas's project was replaced by one read from its track file, as
  // it is on disk (shown by showOpenedProject): what adoption is told.
  bool shownFromDisk = false;
  // A session file's leads opened one after another (openSessionFile).
  void continueLeadLoad();
  std::vector<juce::String> leadLoadQueue;
  juce::String leadLoading;          // the lead whose track file is being opened
  juce::File leadLoadingFile;        // and the file it is being opened from
  // Projects shown on the canvas so far (adoptSessionForShownProject): a
  // lead's file is in once this has moved on. (Not the Project's address:
  // the one shown before is freed while loading, and the new one can take
  // its place in memory.)
  int shownProjects = 0;
  int leadLoadShownBefore = 0;
  juce::String leadLoadFinallyActive;
  int leadLoadTotal = 0;
  /** A session's leads: the step of the one being opened, and the one bar
   *  for all of them (LeadLoadProgress.h). */
  leadload::Phase leadLoadPhase = leadload::kWhole;
  double leadLoadBar(double done) const;
  bool showingLeadLoad() const { return leadLoadTotal > 1; }
  std::map<juce::String, juce::File> leadLoadFiles; // a file to put into a lead (else its track file)
  bool leadLoadIsSession = false; // opening a session (else leads added): saved once all are in
  // Leads added for files (on "+ Lead"): each analysed or opened in turn.
  void addLeadsFor(const juce::Array<juce::File> &files);
  /** "+ Add track": files chosen, then each made the track it is
   *  (TrackKind.h): addReferencesFor, addLeadsFor. */
  void chooseFilesForNewTracks();
  void addTracksFor(const juce::Array<juce::File> &files);
  void addReferencesFor(const juce::Array<juce::File> &files);
  // The memory the leads hold, warned of once past half the machine's.
  void warnOfMemory();
  bool memoryWarned = false;
  // A batch of reference tracks being read while there is no accompaniment:
  // once read, the longest and fullest becomes it (AccompanimentPick.h).
  std::vector<juce::String> pickAccompanimentFrom;
  void pickAccompanimentIfRead();
  std::vector<juce::String> leadLoadMissing;
  // Test switch PITCHNET_LEAD_SCRIPT=<file>: a lead's number written there
  // (1 is the first) is clicked in the list, by the road a click takes; the
  // file is emptied once read. A covered window's rows cannot be clicked.
  void runLeadScript();
  // Test switch PITCHNET_WIZARD_SCRIPT=<file>: the wizard's buttons pressed
  // by name, a line at a time, through the callbacks the buttons call - a
  // covered window's overlay (drawn 1.3 times its size) cannot be clicked.
  // Lines: "count N", "choose N" (lead N's Choose…), "backing", "aligned",
  // "start", "confirm" (it waits for the key check), "wait S"
  // (S seconds), "manual", "cancel", "drop <path>" (that file), "drop" (every file of
  // PITCHNET_WIZARD_VOICE_FILE dropped at once). A line waits while the wizard
  // is not showing or something loads; the file keeps what is left.
  void runWizardScript();
  // UI tests only: PITCHNET_TOOLTIP_AT="x,y x,y ..." (screen points). One
  // point per script tick: the tilt pivot's tip shown as for a pointer
  // there, and the log says where it landed, in screen points.
  void runTooltipScript();
  // UI tests only: PITCHNET_AUDITION_CHECK="start,end" (seconds): once a
  // project is open, that stretch auditioned as the headphones do, with a
  // cursor position from before it left waiting past its end. A third part,
  // "start,end,play" or "start,end,hold": 150 ms into it the space bar, or
  // a note pressed and held 400 ms; the log says what the window and the
  // engine were at along the way.
  void runAuditionScript();
  // UI tests only: PITCHNET_PLAYHEAD_CHECK=1 (Main/PlayheadCheck.cpp): the
  // playhead through playing, jumps, a pause, a loop, a stop, an audition,
  // the end of the song and new audio swapped in, each verdict to the log.
  void runPlayheadScript();
  // Every position the cursor (and an audition's progress) was put on while
  // that check watches.
  struct PlayheadSeen
  {
    bool any = false;
    double least = 0.0, most = 0.0, last = 0.0;
    int moves = 0, back = 0;
    double biggestStep = 0.0;
    double backFromLeast = 1.0e300, backToMost = -1.0e300;
    void see(double position);
  };
  PlayheadSeen playheadSeen, previewSeen;
  bool playheadWatched = false;
  // A note's audition still playing in the engine (standalone).
  bool previewStillPlaying() const;
  int leadScriptTicks = 0;
  juce::String leadLoadWaitingFor; // what a lead load last waited for (the log)
  // Questions put while a track file opens (its recording missing): the
  // lead load waits for their answers. A lead whose recording was not
  // found nor given: that recording, for the message.
  int openQuestionsPending = 0;
  std::map<juce::String, juce::File> leadRecordingMissing;
  // The row's Locate… on a lead whose track file is there but not its
  // recording: the track file opened with this recording.
  juce::File relinkTrackFile, relinkRecording;
  void relinkLeadRecording(const juce::String &id, const juce::File &trackFile, const juce::File &recording);
  void adoptSessionForShownProject();
  void resetSessionForNewLoad();
  juce::String sessionSnapshot() const;
  bool hasUnsavedChanges() const;
  // What the toolbar names: the session file, else the track file, else the recording.
  juce::File documentFile() const;
  // Opening a file, whatever it is: asked first when what is open is not saved.
  void confirmThenOpen(const juce::File &file);
  void openDocument(const juce::File &file);
  void openSessionFile(const juce::File &file);
  // Saving: sessionsave (Models/SessionSave.h) decides what is written where.
  void finishSave(bool saveAs, const juce::File &named, std::function<void(bool)> onComplete);
  void writeDocument(const sessionsave::Target &target, std::function<void(bool)> onComplete);
  // The leads a save is about: for now the one on the canvas.
  sessionsave::Tracks tracksToSave();
  juce::File suggestedSaveFile();
  // The left panel: the session's tracks, one row each (MixerPanel), and
  // what the user does there. Which track is selected is the window's alone:
  // it is where files dropped on the canvas go, and is not saved.
  juce::String selectedTrackId;
  juce::String selectedLeadShown; // the lead on the canvas when the panel last looked
  // As high as a row of the list, the accompaniment's beside it (the user,
  // 2026-11-28).
  static constexpr int kAccompanimentLaneHeight = MixerPanel::kRowHeight;
  // The track list's edge dragged: no narrower than it began, wide enough
  // for a long name beside "Editing".
  static constexpr int kTrackListMinWidth = 250, kTrackListMaxWidth = 560;

public:
  static constexpr int kWizardCardWidth = 660, kWizardCardHeight = 612; // the wizard's files page at its highest (two ticks over Start)

private:
  void alignTrackListToLane(); // the list's first row beside the lane
  void publishLaneClip(); // the accompaniment, to the piano roll's lane
  void setLocatorTyped(bool right, double seconds); // the toolbar's locator typed
  void refreshToolbarLocators();
  void refreshMixerPanel();
  // The track being edited soloed (or muted) or not, as a click on its S
  // (or M) in the track list.
  void toggleEditedTrack(bool solo);
  void trackColoursChanged(); // a track's colour chosen: the list, the lane, the leads' notes
  void applyNoteColouring();
  // The plug-in's tracks as the host gave them last, and the colour of the
  // one edited (IMainView.h activeTrackColour).
  std::vector<MainViewTrackEntry> hostTracks;
  juce::String hostActiveTrack;
  juce::Colour hostNoteColour{kDefaultTrackColour};  // the View menu's choice, with the edited lead's colour
  void connectMixerPanel();
  void selectTrack(const juce::String &id);
  void removeTrackAsked(const juce::String &id);
  void chooseFileForTrack(const juce::String &id, bool locating);
  void askForMissingReferences(const std::vector<juce::String> &ids);
  // Files dropped on the window or the panel: trackdrop::decide says what
  // they do (Main/TrackDrop.h), this asks what must be asked and does it.
  void handleDroppedFiles(const juce::StringArray &files, trackdrop::Place place, const juce::String &rowId,
                          juce::Point<int> windowPoint);
  void performTrackDrop(const trackdrop::Action &action);
  bool runTestDrop(); // UI tests only (PITCHNET_DROP_SCRIPT)
  void putFileOnReference(const juce::String &id, const juce::File &file);
  // The editable track takes another recording or track file; the reference
  // tracks stay as they are.
  void loadIntoEditableTrack(const juce::File &file);

  // The welcome screen and the wizard (spec section 15, standalone only;
  // Main/MainComponent_Wizard.cpp). The wizard's overlay shows wizardModel.
  void hideWelcome();
  // The welcome screen and the wizard fill the window, drawn larger in a
  // large window (up to 1.6 times): their cards are small on a big display.
  void layOutStartScreen(juce::Component &overlay, juce::Point<int> cardSize);
  void dismissStartScreens(); // a file is being opened by another road
  void closeWizard(bool cancelled);
  void showWizardPage(wizard::Page page, const juce::String &message = {});
  void wizardChooseFile(int voiceIndex); // -1: the accompaniment
  void wizardTakeFile(const juce::File &file, int voiceIndex);
  void wizardStart();
  void wizardLoadVoice(size_t index, int generation);
  void wizardNameVoices();
  std::vector<const Project *> wizardLeadProjects() const;
  void wizardLinkBacking();
  void wizardAnalyse();
  void wizardShowKeys(const keyfinder::Chroma &chroma);
  void wizardEnterKeyCheck();
  void wizardLeaveKeyCheck();
  void wizardApplyMonitor();
  void wizardPlayFrom(double seconds);
  void wizardPlayStop();
  void wizardAudition(int stretch, int root);
  void wizardTick();
  void wizardConfirm();
  bool wizardIsShowing() const { return wizardOverlay != nullptr && wizardOverlay->isVisible(); }
  // The toolbar's key and the piano roll's scale, after the project's key changed.
  void refreshKeyDisplays();
  // The toolbar's key is that of the stretch the playhead is in.
  void refreshToolbarKey();
  wizard::Model wizardModel;
  std::unique_ptr<WelcomeOverlay> welcomeOverlay;
  // How the window looked before the interface size changed, fading out
  // over the new layout (FadeVeil.h; the user, 2026-12-05).
  std::unique_ptr<FadeVeil> sizeVeil;
  // Another lead put on the canvas (motion.md section 3): how the canvas
  // looked laid over it and faded out, the faint notes of the new lead
  // coming solid and the old one's going faint. A click, the wheel or a
  // pinch on the canvas ends it at once (it would hide what they move).
  // The user's tries (2026-12-07): 200 ms on the shared curve, over before
  // it was seen; 400 ms evenly, too deliberate; 300 ms between them; then
  // "linear, straight to 150 ms" to try.
  static constexpr float kLeadSwitchMs = 150.0f;
  static constexpr FadeVeil::Curve kLeadSwitchCurve = FadeVeil::Curve::linear;
  std::unique_ptr<FadeVeil> leadVeil;
  void veilTheLeadSwitch();
  void dropLeadVeil();
  struct LeadVeilBreaker : juce::MouseListener {
    std::function<void()> broken;
    void mouseDown(const juce::MouseEvent &) override { if (broken) broken(); }
    void mouseWheelMove(const juce::MouseEvent &, const juce::MouseWheelDetails &) override { if (broken) broken(); }
    void mouseMagnify(const juce::MouseEvent &, float) override { if (broken) broken(); }
  } leadVeilBreaker;
  void veilTheSizeChange(); // the colour scheme's change too
  void colourSchemeChanged() override;
  std::unique_ptr<WizardOverlay> wizardOverlay;
  std::unique_ptr<StemPreview> wizardPreview; // a new project's files heard together (made at the first ▶)
  bool wizardFromWelcome = false;
  // The welcome screen's "guided" card opening into the wizard, and the
  // wizard closing into it when cancelled (CardMorph.h; motion.md section 3).
  std::unique_ptr<CardMorph> wizardMorph;
  juce::Image startScreenPicture(bool clean); // the window now (clean: the dim alone, no card)
  void morphWizard(bool open, juce::Image small, juce::Image large, juce::Image clean, float ms);
  // "Free mode", or the wizard left for the editor ("manual tuning"): the
  // card going down and out, the editor showing through (CardDrop.h).
  std::unique_ptr<CardDrop> startScreenDrop;
  void leaveWelcomeFree();
  // The picture taken now, with `overlay` still showing (hide it after).
  void dropCardOff(juce::Component &overlay, juce::Rectangle<int> card);
  void dropStartScreenMotion(); // any of them, at once
  // The wizard's page turned: the next from the right, the one before from
  // the left (CardMorph with a slide; motion.md section 3).
  std::unique_ptr<CardMorph> wizardSlide;
  // From "Start" to the key, one bar on the wizard's analysing page: a step
  // for each recording read, then one for the accompaniment and the key
  // (the user, 2026-12-07: the app's own progress box in between broke it up).
  int wizardVoiceSteps = 0; // recordings read in this run
  int wizardStepAt = 0;     // the step under way: 0 .. wizardVoiceSteps (the key)
  bool wizardDrivesProgress() const;
  void wizardShowProgress(double withinStep);
  bool wizardKeyCheckActive = false; // the engine is set up for the key check
  bool wizardVoiceToo = true;        // the key check plays the voice as well (on to begin with: the user, 2026-11-27)
  float wizardScaleDb = 0.0f;        // the scale's level over its -18 dBFS
  double wizardAroundMidi = 64.0;    // the voice's average pitch: the scale's octave
  bool wizardSounding = false;
  int wizardGeneration = 0; // an answer for a wizard that was closed is dropped
  std::vector<juce::String> wizardVoiceIds; // a new project's leads, one a recording
  std::vector<juce::String> wizardExistingIds; // an open project's leads, as the files page lists them
  std::vector<std::pair<juce::String, juce::File>> wizardLoads; // still to be read, in turn
  std::vector<juce::String> wizardCreatedIds; // leads this wizard added (taken away if never read)
  // A new project's tracks' names, by track id (tidied, or the files'), and
  // whether its accompaniment is named "Inst" (wizard::tidyNames).
  std::map<juce::String, juce::String> wizardTrackNames;
  bool wizardTidyBacking = false;
  // A project this wizard made: its locators are its accompaniment's once
  // that is read (wizard::Model::locatorsFor), pending till then.
  bool wizardNewProject = false;
  bool wizardLocatorsPending = false;
  void wizardApplyLocators();
  int wizardLoadsDoneBefore = 0; // read before wizardLoads (a new project's first)
  int wizardVoiceCheck = 0;      // the accompaniment chosen last, its check in the background
  void wizardCheckFile(const juce::File &file, int voiceIndex); // -1: the accompaniment
  void wizardTakeFiles(const juce::Array<juce::File> &files); // several dropped: sorted
  void wizardRowChoice(int index, wizard::Model::RowChoice choice);
  void wizardChooseFiles();
  void wizardPreviewPlayStop();
  void wizardPreviewSeek(double seconds);
  // Once, when loadAudioFile has shown its project (true) or given up.
  std::function<void(bool)> afterAudioLoaded;

  std::unique_ptr<juce::FileChooser> fileChooser;
  juce::StringArray recentFiles;

  bool isPlaying = false;
  bool hostTransportControlAvailable = true;
  std::function<void(const juce::String &)> onRegionActivationRequested;
  std::function<void(bool)> onTrackViewModeChanged;
  // True while a canvas click is switching the active region. The clicked
  // region is already on screen, so its project must not refit the view.
  bool regionActivationFromCanvas = false;
  // A newly opened editor frames the first analyzed project it shows, even in
  // track view (where region switches otherwise keep the current zoom).
  bool autoZoomOnFirstProject = true;
  // A fit was requested before the piano roll had a height; apply it once
  // the editor has been laid out.
  bool autoZoomPendingLayout = false;
  bool liveRecordingActive = false;
  bool pianoKeyAuditionActive = false;
  bool pianoKeyAuditionWasPlaying = false;
  double pianoKeyAuditionReturnTime = 0.0;

  // Sync flag to prevent infinite loops
  bool isSyncingZoom = false;

  // The update worker must finish before networking shuts down.
  std::unique_ptr<juce::WebInputStream> updateRequest;
  std::thread updateCheckThread;
  std::atomic<bool> stoppingUpdateCheck{false};

  // Async load state
  std::atomic<bool> isLoadingAudio{false};
  std::atomic<double> loadingProgress{0.0};
  // What the progress bar shows: eases toward loadingProgress, never past it.
  double shownLoadingProgress = 0.0;
  juce::CriticalSection loadingMessageLock;
  juce::String loadingMessage;
  juce::String lastLoadingMessage;

  // Async render state (plugin mode) is managed by EditorController
  // Incremental synthesis coalescing
  std::atomic<bool> pendingIncrementalResynth{false};

  // Cursor update throttling
  std::atomic<double> pendingCursorTime{0.0};
  std::atomic<bool> hasPendingCursorUpdate{false};
  // While it plays, the cursor is moved at every refresh of the screen to
  // where playback is at that moment: the last position the audio (the
  // engine, the host) reported, and the time since (PlayheadClock.h). Not
  // playing, it is put where it is told, by the timer as before.
  playhead::Clock playheadClock;
  std::unique_ptr<juce::VBlankAttachment> playheadFrames;
  double lastScreenRefreshMs = 0.0; // the timer moves it when none come
  // The engine is playing (the standalone), or the host (the plug-in).
  bool transportRunning() const;
  // A position from the audio: the engine's callback, the host's.
  void heardPosition(double seconds);
  // A refresh of the screen (and the timer, when none come).
  void playheadFrame();
  // The cursor and what follows it put on the pending position. True when
  // an audition ended or showed its progress instead (the timer's tick ends
  // there, as it did).
  bool applyCursorUpdate();

  bool hasCachedHostTimelineState = false;
  // ARA musical-context tempo; overrides the playhead tempo while set.
  bool hasAraMusicalTimeline = false;
  double araMusicalTempoBpm = 120.0;
  int araMusicalBeatNumerator = 4;
  int araMusicalBeatDenominator = 4;
  bool araMusicalHasSignature = false;
  void applyHostTimelineState(double bpm, int numerator, int denominator);
  void applyEffectiveHostTimelineState();
  double cachedHostTempoBpm = 120.0;
  int cachedHostBeatNumerator = 4;
  int cachedHostBeatDenominator = 4;

  bool hasCachedHostLoopRange = false;
  double cachedHostLoopStartSeconds = 0.0;
  double cachedHostLoopEndSeconds = 0.0;
  bool cachedHostLoopEnabled = false;
  bool cachedHostLoopHasRange = false;
  double suppressPlaybackFollowUntilMs = 0.0;
  juce::int64 lastCursorUpdateTime = 0;

#if JUCE_MAC
  juce::ComponentDragger dragger;
#endif

  // Rebuilds the menu bar and command names after a language change; the
  // child components refresh themselves through their own watchers.
  void refreshLocalisedText();

  // Declared last so it is torn down before what it refreshes.
  LocalisationWatcher languageWatcher{[this] { refreshLocalisedText(); }};

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainComponent)
};
