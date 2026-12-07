// The session in the window (spec section 15, the track list; standalone
// only): which tracks are open beside the project on the canvas, opening and
// saving the session file with its track file, whether anything is unsaved,
// the left panel's rows, and what files dropped on the window do.
//
//   - The session's own rules are Models/Session.h; what a save writes and
//     where is Models/SessionSave.h; the tracks as the playback engine plays
//     them are Main/SessionMixer.h. Here is only what needs the window: the
//     Open and Save panels, the questions, and what is shown.
//   - A project is shown at the end of several paths (a track file opened,
//     a recording analysed, another recording linked). Each ends in
//     adoptSessionForShownProject(), and sessionAdoption says what the
//     session is to be then.

#include "../MainComponent.h"

#include "../../Models/ProjectSerializer.h"
#include "../../Models/SessionSerializer.h"
#include "../../Undo/SongKeyEdits.h"
#include "../../Undo/SongActions.h"
#include "../../Audio/AccompanimentPick.h"
#include "../Wizard/DropSort.h"
#include "TrackKind.h"
#include "../../Utils/Constants.h"
#include "../../Utils/AudioFileTypes.h"
#include "../../Utils/Localization.h"

#include <cstdlib>

// ---------------------------------------------------------------------------
// The session and the project that is shown

juce::String MainComponent::sessionSnapshot() const { return sessionsave::snapshot(session); }

juce::File MainComponent::documentFile() const {
  if (!isPluginMode() && session.getFile() != juce::File{})
    return session.getFile();
  if (const auto *open = getProject())
    return open->getProjectFilePath() != juce::File{} ? open->getProjectFilePath() : open->getFilePath();
  return {};
}

bool MainComponent::hasUnsavedChanges() const {
  // The standalone: any lead changed (or never saved), or the session.
  if (!isPluginMode())
    return leadTracks.anyDirty() || savedSessionSnapshot != sessionSnapshot();
  const auto *project = getProject();
  const bool content = project != nullptr && sessionsave::hasContent(*project);
  const bool projectSaved = !content || (project->getProjectFilePath() != juce::File{} &&
                                         savedProjectSnapshot == projectSaveSnapshot());
  const bool sessionSaved = isPluginMode() || savedSessionSnapshot == sessionSnapshot();
  return !(projectSaved && sessionSaved);
}

void MainComponent::resetSessionForNewLoad() {
  // The same document shown again keeps its tracks; anything else begins
  // with the one editable track, until the project is shown.
  if (isPluginMode())
    return;
  leadTracks.canvasReplacing(); // the project going has met the song's key, not the next
  if (sessionAdoption == SessionAdoption::keep) {
    refreshMixerPanel(); // the lead's row is empty until its project is shown
    return;
  }
  session = Session();
  session.addTrack(SessionTrack::Kind::editable);
  sessionMixer.sessionReplaced();
  resetLeads();
  savedSessionSnapshot = sessionSnapshot();
  refreshMixerPanel();
}

void MainComponent::resetLeads() {
  if (isPluginMode())
    return;
  if (session.firstEditable() == nullptr)
    session.addTrack(SessionTrack::Kind::editable);
  const auto first = session.firstEditable()->id;
  pendingActivateId.clear();
  pendingHistoryStep = 0;
  // The old histories go with the leads: the window edits with the new one.
  leadTracks.reset(first);
  useUndoManager(&leadTracks.historyOf(first));
}

void MainComponent::adoptSessionForShownProject() {
  if (isPluginMode())
    return;
  ++shownProjects;
  auto *project = getProject();
  const bool fromDisk = std::exchange(shownFromDisk, false);
  // The lead on the canvas was replaced whole: its key and the song's meet
  // (songkey::mergeRule) - the session takes the lead's, or the lead is
  // given the session's and then differs from its file - and its history
  // begins anew.
  const auto meetKey = [this, fromDisk]() {
    leadTracks.shownProjectReplaced(fromDisk);
    refreshKeyDisplays();
  };
  const auto how = std::exchange(sessionAdoption, SessionAdoption::fromProject);
  if (how == SessionAdoption::keep) {
    // Its tracks as they are; the lead on the canvas is this project.
    if (auto *voice = session.find(leadTracks.activeId());
        voice != nullptr && voice->isEditable() && project != nullptr) {
      voice->file = project->getProjectFilePath();
      if (voice->name.isEmpty())
        voice->name = project->getFilePath().getFileNameWithoutExtension();
    }
    meetKey();
    sessionMixer.sync();
    refreshMixerPanel();
    return;
  }
  if (how == SessionAdoption::pending && pendingSession.has_value())
    session = std::move(*pendingSession);
  else
    session = project != nullptr ? SessionSerializer::fromProject(*project) : Session();
  pendingSession.reset();
  if (session.firstEditable() == nullptr)
    session.addTrack(SessionTrack::Kind::editable);
  sessionMixer.sessionReplaced();
  resetLeads();
  meetKey();
  // As opened: nothing of it is unsaved yet.
  savedSessionSnapshot = sessionSnapshot();
  refreshMixerPanel();
}

// ---------------------------------------------------------------------------
// Opening

void MainComponent::confirmThenOpen(const juce::File &file) {
  // The plug-in's project is the host's to keep: it opens as it always did.
  if (isPluginMode() || !hasUnsavedChanges()) {
    openDocument(file);
    return;
  }
  // What is open would go: asked as on closing (Save, Don't Save, Cancel).
  juce::Component::SafePointer<MainComponent> safeThis(this);
  requestClose([safeThis, file] {
    if (safeThis != nullptr)
      safeThis->openDocument(file);
  });
}

void MainComponent::openDocument(const juce::File &file) {
  if (!file.existsAsFile() || isLoadingAudio.load())
    return;
  dismissStartScreens();
  // Opened by itself, a file is a session of its own.
  sessionAdoption = SessionAdoption::fromProject;
  pendingSession.reset();
  if (!isPluginMode() && SessionSerializer::isSessionFile(file))
    openSessionFile(file);
  else if (file.hasFileExtension("pitchnet"))
    openProjectFile(file);
  else if (!isPluginMode())
    loadAudioFile(file);
}

void MainComponent::openSessionFile(const juce::File &file) {
  Session opened;
  if (!SessionSerializer::loadFromFile(opened, file)) {
    StyledMessageBox::show(this, TR("dialog.open_failed"),
                           TR("dialog.session_load_failed") + "\n" + file.getFullPathName(),
                           StyledMessageBox::WarningIcon);
    return;
  }
  addRecentFile(file);

  // The session's tracks at once; then each lead's track file opened as a
  // track file always is, one after another (continueLeadLoad).
  clearProjectForNewLoad();
  session = std::move(opened);
  if (session.firstEditable() == nullptr)
    session.addTrack(SessionTrack::Kind::editable);
  sessionMixer.sessionReplaced();
  resetLeads();
  savedSessionSnapshot = sessionSnapshot();
  refreshMixerPanel();
  leadLoadQueue = session.editableIds();
  leadLoadTotal = static_cast<int>(leadLoadQueue.size());
  shownLoadingProgress = 0.0;
  leadLoadMissing.clear();
  leadLoading.clear();
  leadLoadFiles.clear();
  leadLoadIsSession = true;
  leadTracks.setOpening(true);
  leadLoadFinallyActive = session.getActiveTrackId();
  memoryWarned = false;
  continueLeadLoad();
}

// ---------------------------------------------------------------------------
// Saving

// The session file when there is one to write, else the track file. A
// session file: under the song's name, from the leads' and the
// accompaniment's file names (wizard::songTitle). The Save panel offers it,
// and the whole's export before a save is named after it (the user,
// 2026-12-01: "error_合併", as once saved).
juce::File MainComponent::suggestedSaveFile() {
  juce::StringArray names;
  for (const auto &id : session.editableIds())
    if (const auto *lead = leadTracks.projectOf(id); lead != nullptr && lead->getFilePath() != juce::File{})
      names.add(lead->getFilePath().getFileNameWithoutExtension());
  juce::String band;
  if (const auto *accompaniment = session.instrumental(); accompaniment != nullptr && accompaniment->hasFile()) {
    band = accompaniment->file.getFileNameWithoutExtension();
    names.add(band);
  }
  return sessionsave::suggestedName(session, tracksToSave(), wizard::songTitle(names, band));
}

void MainComponent::saveProject(bool saveAs, std::function<void(bool)> onComplete) {
  if (!juce::MessageManager::getInstance()->isThisTheMessageThread()) {
    juce::Component::SafePointer<MainComponent> safeThis(this);
    juce::MessageManager::callAsync([safeThis, saveAs, onComplete]() {
      if (safeThis != nullptr)
        safeThis->saveProject(saveAs, onComplete);
    });
    return;
  }

  auto *project = getProject();
  if (!project) {
    if (onComplete)
      onComplete(false);
    return;
  }

  project->uiWidth = getWidth();
  project->uiHeight = getHeight();
  rememberViewInProject(*project);
  followSongKey();
  if (!isPluginMode()) {
    leadTracks.syncSettingsFromCanvas();
    leadTracks.syncLocatorsFromCanvas();
  }

  if (!sessionsave::needsName(session, tracksToSave(), saveAs)) {
    finishSave(saveAs, {}, std::move(onComplete));
    return;
  }

  // UI tests only: PITCHNET_SAVE_FILE names the file, so the save runs
  // without the system's Save panel (which cannot be driven in the
  // background). What is written is the same.
  if (const char *named = std::getenv("PITCHNET_SAVE_FILE")) {
    finishSave(saveAs, juce::File(juce::String::fromUTF8(named)), std::move(onComplete));
    return;
  }

  // Prevent re-triggering while a dialog is open.
  if (fileChooser != nullptr) {
    if (onComplete)
      onComplete(false);
    return;
  }

  const auto suggested = suggestedSaveFile();
  const auto pattern = "*." + sessionsave::nameExtension(session);

#if JUCE_WINDOWS && JUCE_MODAL_LOOPS_PERMITTED
  juce::FileChooser chooser(TR("dialog.save_project"), suggested, pattern, true, false, this);
  if (!chooser.browseForFileToSave(true) || chooser.getResult() == juce::File{}) {
    if (onComplete)
      onComplete(false);
    return;
  }
  finishSave(saveAs, chooser.getResult(), std::move(onComplete));
#else
  fileChooser = std::make_unique<juce::FileChooser>(TR("dialog.save_project"), suggested, pattern);
  juce::Component::SafePointer<MainComponent> safeThis(this);
  fileChooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles |
                               juce::FileBrowserComponent::warnAboutOverwriting,
                           [safeThis, saveAs, onComplete](const juce::FileChooser &fc) {
                             if (safeThis == nullptr)
                               return;
                             const auto file = fc.getResult();
                             safeThis->fileChooser.reset(); // must be after getResult
                             if (file == juce::File{}) {
                               if (onComplete)
                                 onComplete(false);
                               return;
                             }
                             safeThis->finishSave(saveAs, file, onComplete);
                           });
#endif
}

void MainComponent::finishSave(bool saveAs, const juce::File &named, std::function<void(bool)> onComplete) {
  auto *project = getProject();
  if (!project) {
    if (onComplete)
      onComplete(false);
    return;
  }
  const auto tracks = tracksToSave();
  const auto target = sessionsave::target(session, tracks, saveAs, named);
  const auto overwritten = sessionsave::anotherFileOverwritten(target, tracks);
  if (overwritten == juce::File{}) {
    writeDocument(target, std::move(onComplete));
    return;
  }
  // The track file goes beside the session file under its name, and
  // something else is there: the Save panel asked about the session file
  // alone.
  juce::Component::SafePointer<MainComponent> safeThis(this);
  juce::AlertWindow::showOkCancelBox(
      juce::AlertWindow::WarningIcon, TR("dialog.track_file_exists_title"),
      TR("dialog.track_file_exists") + "\n" + overwritten.getFullPathName(), TR("dialog.overwrite"),
      TR("dialog.cancel"), this,
      juce::ModalCallbackFunction::create([safeThis, target, onComplete](int result) {
        if (safeThis == nullptr)
          return;
        if (result == 0) {
          if (onComplete)
            onComplete(false);
          return;
        }
        safeThis->writeDocument(target, onComplete);
      }));
}

void MainComponent::writeDocument(const sessionsave::Target &target, std::function<void(bool)> onComplete) {
  auto *project = getProject();
  if (!project) {
    if (onComplete)
      onComplete(false);
    return;
  }
  toolbar.showProgress(TR("progress.saving"));
  toolbar.setProgress(-1.0f);

  const auto written = sessionsave::write(session, tracksToSave(), target);
  const bool ok = written.ok;
  // Each lead written is as its file has it, whether the rest was or not.
  if (!isPluginMode())
    for (const auto &id : written.written)
      leadTracks.markSaved(id);
  if (ok) {
    savedProjectSnapshot = projectSaveSnapshot();
    savedSessionSnapshot = sessionSnapshot();
    // What is opened next time: the session file when there is one.
    if (!isPluginMode())
      addRecentFile(target.sessionFile != juce::File{}
                        ? target.sessionFile
                        : (target.tracks.empty() ? juce::File{} : target.tracks.front().file));
  }

  toolbar.hideProgress();
  if (!ok && !written.failed.empty() && !isPluginMode()) {
    // Which track files could not be written: the session file was not either.
    juce::String list;
    for (const auto &id : written.failed) {
      const auto *track = session.find(id);
      const auto *where = target.find(id);
      list << "\n" << (track != nullptr ? track->name : id) << "  "
           << (where != nullptr ? where->file.getFullPathName() : juce::String());
    }
    StyledMessageBox::show(this, TR("dialog.save_failed"), TR("dialog.tracks_not_saved") + list,
                           StyledMessageBox::WarningIcon);
  } else if (!ok)
    StyledMessageBox::show(this, TR("dialog.save_failed"), TR("dialog.project_save_failed"),
                           StyledMessageBox::WarningIcon);
  if (onComplete)
    onComplete(ok);
}

void MainComponent::followSongKey() {
  if (isPluginMode())
    return;
  if (leadTracks.syncKeyFromCanvas() == songkey::Followed::leadReplaced) {
    refreshKeyDisplays();
    pianoRoll.repaint();
  }
}

sessionsave::Tracks MainComponent::tracksToSave() {
  if (!isPluginMode()) {
    // Every lead; the one on the canvas is written whatever it holds.
    sessionsave::Tracks tracks;
    for (const auto &id : session.editableIds())
      if (auto *project = leadTracks.projectOf(id))
        tracks.push_back({id, project, project->getProjectFilePath() == juce::File{} || leadTracks.isDirty(id),
                          id == leadTracks.activeId()});
    return tracks;
  }
  auto *project = getProject();
  if (project == nullptr)
    return {};
  const bool dirty = project->getProjectFilePath() == juce::File{} ||
                     savedProjectSnapshot != projectSaveSnapshot();
  return {{juce::String(), project, dirty, true}};
}

// ---------------------------------------------------------------------------
// The leads: switching, and a session's leads opened one after another

Project *MainComponent::LeadCanvas::shown() { return owner.getProject(); }

std::unique_ptr<Project> MainComponent::LeadCanvas::take() {
  // Nothing of it is left playing or being heard.
  owner.finishPreviewRegion(false);
  owner.finishDraggedNoteAudition();
  owner.finishPianoKeyAudition();
  if (auto *project = owner.getProject())
    owner.rememberViewInProject(*project);
  return owner.editorController != nullptr ? owner.editorController->takeProject() : nullptr;
}

void MainComponent::LeadCanvas::show(std::unique_ptr<Project> project, PitchUndoManager &history) {
  owner.showLead(std::move(project), history);
}

void MainComponent::showLead(std::unique_ptr<Project> project, PitchUndoManager &history) {
  if (editorController == nullptr)
    return;
  // Playback stays where it was, in seconds; the view does not move.
  const double at = pianoRoll.getPlayheadTime();
  editorController->setProject(std::move(project));
  auto *shown = getProject();
  pianoRoll.setProject(shown);
  pianoRollView.setProject(shown);
  parameterPanel.setProject(shown);
  parameterPanel.setSelectedNote(nullptr);
  toolbar.setProject(shown);
  useUndoManager(&history);
  if (shown == nullptr)
    return;
  // With no recording it is as long as the project (LeadTracks::fitLengths
  // keeps it so from here on).
  if (!isPluginMode() && !sessionsave::hasContent(*shown))
    shown->getAudioData().emptyTimelineSeconds = leadTracks.emptyTimelineSeconds();
  const auto &audio = shown->getAudioData();
  if (auto *engine = editorController->getAudioEngine()) {
    try {
      engine->loadProjectAudio(audio);
      engine->setVolumeDb(shown->getVolume());
      const auto &loopRange = shown->getLoopRange();
      if (loopRange.enabled)
        engine->setLoopRange(loopRange.startSeconds, loopRange.endSeconds);
      engine->setLoopEnabled(loopRange.enabled);
    } catch (...) {
    }
  }
  toolbar.setTotalTime(audio.getDuration());
  toolbar.setLoopEnabled(shown->getLoopRange().enabled);
  // Nothing to play only when the project has no length: a lead with nothing
  // in it still plays the accompaniment and the other leads (the user,
  // 2026-12-04).
  toolbar.setTransportEnabled(audio.getDuration() > 0.0f);
  refreshKeyDisplays();
  setPlayhead(juce::jlimit(0.0, static_cast<double>(audio.getDuration()), at), false);
  pianoRoll.invalidateWaveformCache();
  pianoRollView.refreshOverview();
  repaint();
  if (commandManager)
    commandManager->commandStatusChanged();
}

void MainComponent::requestActivate(const juce::String &id) {
  const auto *track = session.find(id);
  if (isPluginMode() || track == nullptr || !track->isEditable() || id == leadTracks.activeId())
    return;
  // Not while a file is read or analysed, nor under the wizard.
  if (isLoadingAudio.load() || wizardIsShowing())
    return;
  // A render running: the switch waits for it, so the render goes into the
  // lead it was made for.
  if (!toolGroupEnabled || pendingIncrementalResynth.load() || dragRenderInFlight) {
    pendingActivateId = id;
    return;
  }
  pendingActivateId.clear();
  if (isPlaying)
    pause(); // stays paused where it was
  LOG("leads: edit " + track->name);
  veilTheLeadSwitch(); // (before: the picture is of the lead left)
  leadTracks.activate(id);
  refreshMixerPanel();
}

void MainComponent::activatePending() {
  if (pendingActivateId.isEmpty() || pendingIncrementalResynth.load() || !toolGroupEnabled)
    return;
  const auto id = std::exchange(pendingActivateId, juce::String());
  const int step = std::exchange(pendingHistoryStep, 0);
  requestActivate(id);
  // An undo or redo that waited for its lead: now.
  if (step != 0 && leadTracks.activeId() == id)
    historyStep(step == 1);
}

void MainComponent::publishLeadPreviews() {
  if (isPluginMode())
    return;
  auto list = std::make_shared<std::vector<MainViewRegionPreview>>();
  for (const auto &id : session.editableIds()) {
    const auto *track = session.find(id);
    if (id == leadTracks.activeId() || track == nullptr || !track->showNotes)
      continue;
    auto *project = leadTracks.projectOf(id);
    if (project == nullptr || !sessionsave::hasContent(*project))
      continue;
    MainViewRegionPreview preview;
    preview.key = id;
    preview.name = track->name;
    preview.pinned = true;
    preview.hasContent = true;
    preview.startSeconds = 0.0;
    preview.endSeconds = project->getAudioData().getDuration();
    preview.projectHostOffsetSeconds = 0.0;
    preview.outlineColour = MixerPanel::colourFor(track->colour);
    // Not owned: LeadTracks keeps it, and lets the previews go first
    // whenever it moves or lets go of a Project (onAboutToChange).
    preview.project = std::shared_ptr<Project>(project, [](Project *) {});
    list->push_back(std::move(preview));
  }
  pianoRoll.setRegionPreviews(list->empty() ? nullptr : MainViewRegionPreviewList(std::move(list)));
}

void MainComponent::reloadCanvasAudio() {
  auto *project = getProject();
  if (project == nullptr || isPluginMode())
    return;
  if (auto *engine = editorController != nullptr ? editorController->getAudioEngine() : nullptr) {
    try {
      engine->loadProjectAudio(project->getAudioData(), true);
    } catch (...) {
    }
  }
  toolbar.setTotalTime(project->getAudioData().getDuration());
  toolbar.setTransportEnabled(project->getAudioData().getDuration() > 0.0f);
  pianoRoll.invalidateWaveformCache();
  pianoRollView.refreshOverview();
  refreshProjectEnd();
  repaint();
}

void MainComponent::refreshProjectEnd() {
  if (isPluginMode())
    return;
  pianoRoll.setProjectEnd(leadTracks.timelineFrames() * static_cast<double>(HOP_SIZE) / SAMPLE_RATE,
                          getProject() != nullptr && leadTracks.hasLength());
}

void MainComponent::askProjectLength() {
  if (isPluginMode() || !leadTracks.hasLength())
    return;
  const auto set = [this](const juce::String &text) {
    // Seconds, or minutes:seconds.
    const auto trimmed = text.trim();
    double seconds = trimmed.containsChar(':')
                         ? trimmed.upToFirstOccurrenceOf(":", false, false).getDoubleValue() * 60.0 +
                               trimmed.fromFirstOccurrenceOf(":", false, false).getDoubleValue()
                         : trimmed.getDoubleValue();
    if (!(seconds >= 0.0))
      return;
    leadTracks.setProjectLength(seconds, TR("command.project_length"));
    refreshProjectEnd();
  };
  // UI tests only: PITCHNET_PROJECT_LENGTH gives the answer (the window's
  // text box cannot be typed into in the background).
  if (const char *answer = std::getenv("PITCHNET_PROJECT_LENGTH")) {
    set(juce::String::fromUTF8(answer));
    return;
  }
  const double now = leadTracks.timelineFrames() * static_cast<double>(HOP_SIZE) / SAMPLE_RATE;
  auto *window = new juce::AlertWindow(TR("dialog.project_length_title"), TR("dialog.project_length_prompt"),
                                       juce::MessageBoxIconType::NoIcon, this);
  window->addTextEditor("length", juce::String(now, 2));
  window->addButton(TR("dialog.ok"), 1, juce::KeyPress(juce::KeyPress::returnKey));
  window->addButton(TR("dialog.cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
  juce::Component::SafePointer<MainComponent> safeThis(this);
  window->enterModalState(true, juce::ModalCallbackFunction::create([safeThis, window, set](int result) {
                            if (safeThis != nullptr && result == 1)
                              set(window->getTextEditorContents("length"));
                          }),
                          true);
}

void MainComponent::runLeadScript() {
  static const auto path = juce::SystemStats::getEnvironmentVariable("PITCHNET_LEAD_SCRIPT", {});
  if (path.isEmpty() || isPluginMode())
    return;
  const juce::File script(path);
  const auto text = script.loadFileAsString().trim();
  if (text.isEmpty())
    return;
  script.replaceWithText({});
  // "remove N": the Nth lead taken away as the menu does, without asking;
  // "undo", "redo": a step of the history (the tests of rows coming and going).
  if (text.startsWith("remove ")) {
    const auto ids = session.editableIds();
    const int index = text.fromFirstOccurrenceOf(" ", false, false).getIntValue() - 1;
    if (index >= 0 && index < static_cast<int>(ids.size()) && session.editableCount() > 1 && !isLoadingAudio.load()) {
      leadTracks.removeAsStep(ids[static_cast<size_t>(index)], TR("mixer.delete_track"));
      refreshMixerPanel();
    }
    return;
  }
  if (text == "undo" || text == "redo") {
    historyStep(text == "undo");
    return;
  }
  // "left", "right": the left or right panel opened or closed (as the
  // toolbar's buttons do; the tests of their sliding).
  // "full": Shift+F; "notes": Shift+S with the notes within 2 s of the
  // view's middle selected first (the tests of the view gliding).
  // "overview": the overview under the piano roll opened or closed.
  if (text == "overview") {
    pianoRollView.showOverview(!pianoRollView.isOverviewShown());
    return;
  }
  if (text == "full") {
    pianoRoll.glideToFullLength();
    return;
  }
  if (text == "notes") {
    if (auto *project = getProject()) {
      const double middle = (pianoRoll.getScrollX() + pianoRoll.getVisibleContentWidth() * 0.5) /
                            pianoRoll.getPixelsPerSecond();
      for (auto &note : project->getNotes()) {
        const double at = note.getStartFrame() * static_cast<double>(HOP_SIZE) / SAMPLE_RATE;
        note.setSelected(!note.isRest() && std::abs(at - middle) < 2.0);
      }
    }
    pianoRoll.glideToNotes();
    return;
  }
  // "macro": the pitch macro popup opened, or (open) cancelled, as the
  // toolbar's button does (the tests of its sliding).
  if (text == "macro") {
    pianoRollView.togglePitchCenterPopup();
    return;
  }
  if (text == "left" || text == "right") {
    if (text == "left") {
      workspace.showLeftPanel(!workspace.isLeftPanelVisible());
      toolbar.setLeftPanelVisible(workspace.isLeftPanelVisible());
    } else
      workspace.showPanel("parameters", !workspace.isPanelVisible("parameters"));
    return;
  }
  const auto ids = session.editableIds();
  const int number = text.getIntValue();
  if (number >= 1 && number <= static_cast<int>(ids.size()))
    selectTrack(ids[static_cast<size_t>(number - 1)]);
}

juce::String MainComponent::loadingProjectTitle() const {
  if (leadLoadTotal > 1)
    return TR("progress.loading_project_n")
        .replace("{n}", juce::String(leadLoadTotal - static_cast<int>(leadLoadQueue.size())))
        .replace("{total}", juce::String(leadLoadTotal));
  return TR("progress.loading_project_title");
}

double MainComponent::leadLoadBar(double done) const {
  // The one being opened has left the queue; between two, none is.
  const int left = static_cast<int>(leadLoadQueue.size()) + (leadLoading.isNotEmpty() ? 1 : 0);
  const int finished = leadLoadTotal - left;
  return leadload::bar(finished, leadLoadTotal, leadLoading.isNotEmpty() ? leadLoadPhase : leadload::kWhole,
                       leadLoading.isNotEmpty() ? done : 0.0);
}

void MainComponent::continueLeadLoad() {
  if (leadLoading.isNotEmpty()) {
    // Its track file is still being opened: read, linked, or a question or
    // a render on the way. (A failure is said in a window first.)
    const juce::String waitingFor =
        juce::String(isLoadingAudio.load() ? "reading " : "") + (fileChooser != nullptr ? "a file chooser " : "") +
        (!toolGroupEnabled ? "a render " : "") + (pendingIncrementalResynth.load() ? "a render to start " : "") +
        (juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0 ? "a window " : "") +
        (openQuestionsPending > 0 ? "a question " : "");
    if (waitingFor.isNotEmpty()) {
      // Said once each time what it waits for changes (a lead load that
      // never ended: 2026-12-02, the user's L14).
      if (waitingFor != leadLoadWaitingFor)
        LOG("leads: waiting for " + waitingFor.trim());
      leadLoadWaitingFor = waitingFor;
      return;
    }
    leadLoadWaitingFor.clear();
    const auto *shown = getProject();
    if (shown == nullptr || shownProjects == leadLoadShownBefore || !sessionsave::hasContent(*shown)) {
      LOG("leads: could not open " + leadLoading);
      if (const auto *track = session.find(leadLoading)) {
        leadTracks.setMissing(leadLoading, track->file);
        leadLoadMissing.push_back(leadLoading);
      }
    }
    leadLoading.clear();
  }
  while (!leadLoadQueue.empty()) {
    const auto id = leadLoadQueue.front();
    leadLoadQueue.erase(leadLoadQueue.begin());
    const auto *track = session.find(id);
    if (track == nullptr || !track->isEditable())
      continue;
    if (id != leadTracks.activeId())
      leadTracks.activate(id);
    const auto given = leadLoadFiles.find(id);
    const juce::File file = given != leadLoadFiles.end() ? given->second : track->file;
    if (given != leadLoadFiles.end())
      leadLoadFiles.erase(given);
    if (!file.existsAsFile()) {
      if (file != juce::File{}) {
        LOG("leads: not found " + track->file.getFullPathName());
        leadTracks.setMissing(id, track->file);
        leadLoadMissing.push_back(id);
      }
      continue;
    }
    leadLoading = id;
    leadLoadingFile = file;
    refreshMixerPanel(); // its card: "Analysing…" (or "Loading…")
    leadLoadShownBefore = shownProjects;
    sessionAdoption = SessionAdoption::keep;
    LOG("leads: open " + file.getFullPathName());
    leadLoadPhase = file.hasFileExtension("pitchnet") ? leadload::kReadTrackFile : leadload::kWhole;
    loadingProgress = 0.0;
    if (file.hasFileExtension("pitchnet"))
      openProjectFile(file, false);
    else
      loadAudioFile(file);
    return;
  }
  // All read: back to the lead edited last, as opened (or the first added).
  leadLoadTotal = 0;
  leadLoadFiles.clear();
  LOG("leads: all opened, " + juce::String(static_cast<int>(leadLoadMissing.size())) + " not found");
  const auto *last = session.find(leadLoadFinallyActive.isNotEmpty() ? leadLoadFinallyActive
                                                                     : session.getActiveTrackId());
  const auto target = last != nullptr && last->isEditable() ? last->id : session.firstEditable()->id;
  if (target != leadTracks.activeId())
    leadTracks.activate(target);
  leadLoadFinallyActive.clear();
  leadTracks.setOpening(false); // as long as all of them make it
  sessionAdoption = SessionAdoption::fromProject;
  if (std::exchange(leadLoadIsSession, false)) {
    savedSessionSnapshot = sessionSnapshot();
    // Where the lead edited last was left, as saved: each lead read in
    // turn showed its own, and the last read was another's (the user,
    // 2026-11-30: saved at 0:18, reopened at 0:00); bringing it back keeps
    // the view as it is.
    restoreViewFromProject();
    LOG("leads: view from " + juce::String(pianoRoll.getScrollX() / std::max(1.0f, pianoRoll.getPixelsPerSecond()), 2) +
        " s, playhead " + juce::String(pianoRoll.getPlayheadTime(), 2) + " s");
  }
  refreshMixerPanel();
  warnOfMemory();
  if (!leadLoadMissing.empty()) {
    // A track file not opened, or one opened whose recording was not found
    // (and not given): said as what it is.
    juce::String files, recordings;
    for (const auto &id : leadLoadMissing)
      if (const auto *track = session.find(id)) {
        if (const auto recording = leadRecordingMissing.find(id); recording != leadRecordingMissing.end())
          recordings << "\n" << track->name << "  " << recording->second.getFullPathName();
        else
          files << "\n" << track->name << "  " << track->file.getFullPathName();
      }
    leadLoadMissing.clear();
    leadRecordingMissing.clear();
    juce::String message;
    if (files.isNotEmpty())
      message << TR("dialog.tracks_missing") << files;
    if (recordings.isNotEmpty())
      message << (message.isNotEmpty() ? "\n\n" : "") << TR("dialog.recordings_missing") << recordings;
    StyledMessageBox::show(this, TR("dialog.open_failed"), message, StyledMessageBox::WarningIcon);
  }
}

// ---------------------------------------------------------------------------
// The left panel: the session's tracks

void MainComponent::publishLaneClip() {
  static_assert(PianoRollComponent::kLanePeaksPerSecond == referenceaudio::kPeaksPerSecond);
  static_assert(PianoRollComponent::kLaneDetailPerSecond == referenceaudio::kDetailPerSecond);
  const auto *band = session.instrumental();
  if (band == nullptr || sessionMixer.status(band->id) != SessionMixer::Status::ready || band->sampleRate <= 0 ||
      band->samples <= 0) {
    pianoRoll.setLaneClip(std::nullopt);
    return;
  }
  PianoRollComponent::LaneClip clip;
  clip.name = band->name.isNotEmpty() ? band->name : band->file.getFileNameWithoutExtension();
  clip.colour = MixerPanel::colourFor(band->colour);
  clip.startSeconds = 0.0; // the accompaniment plays from the timeline's start
  clip.lengthSeconds = static_cast<double>(band->samples) / band->sampleRate;
  clip.peaks = sessionMixer.peaksOf(band->id);
  clip.detail = sessionMixer.detailOf(band->id);
  pianoRoll.setLaneClip(std::move(clip));
}

void MainComponent::setLocatorTyped(bool right, double seconds) {
  auto *project = getProject();
  if (project == nullptr || isPluginMode())
    return;
  // Never past the other one (a frame short of it), as when it is dragged.
  const auto loop = project->getLoopRange();
  const auto made = locators::typed(loop.startSeconds, loop.endSeconds, loop.endSeconds > loop.startSeconds, right,
                                    seconds, static_cast<double>(HOP_SIZE) / SAMPLE_RATE);
  if (!made)
    return;
  if (made->second <= made->first) {
    // The right one at 0: cleared, every lead's and the song's.
    leadTracks.clearLocators();
  } else {
    project->setLoopRange(made->first, made->second);
    project->setLoopEnabled(loop.enabled); // the cycle as it was
    leadTracks.syncLocatorsFromCanvas();
  }
  if (pianoRoll.onLoopRangeChanged)
    pianoRoll.onLoopRangeChanged(project->getLoopRange());
  refreshToolbarLocators();
}

void MainComponent::refreshToolbarLocators() {
  const auto *project = getProject();
  if (project == nullptr || isPluginMode())
    return;
  const auto &loop = project->getLoopRange();
  toolbar.setLocators(loop.startSeconds, loop.endSeconds, loop.endSeconds > loop.startSeconds);
}

void MainComponent::alignTrackListToLane() {
  if (isPluginMode())
    return;
  const auto *list = mixerPanel.getParentComponent(); // the panel's viewport: where the list begins, unscrolled
  if (list == nullptr)
    return;
  const int laneTop = getLocalPoint(&pianoRoll, juce::Point<int>(0, PianoRollComponent::loopStripBottom)).y;
  mixerPanel.setTopInset(MixerPanel::insetToMeet(laneTop, getLocalPoint(list, juce::Point<int>()).y));
}

void MainComponent::trackColoursChanged() {
  refreshMixerPanel();
  publishLeadPreviews();
  pianoRoll.repaint();
}

void MainComponent::applyNoteColouring() {
  if (settingsManager == nullptr)
    return;
  // The edited lead's colour; in the plug-in, the host's for its track.
  const auto *lead = isPluginMode() ? nullptr : session.find(leadTracks.activeId());
  const auto colour = isPluginMode() ? hostNoteColour : MixerPanel::colourFor(lead != nullptr ? lead->colour : 1);
  pianoRoll.setNoteColouring(static_cast<NoteRenderer::Colouring>(settingsManager->getNoteColouring()), colour);
  toolbar.setNoteColour(settingsManager->getNoteColouring(), colour);
}

void MainComponent::toggleEditedTrack(bool solo)
{
  const auto id = leadTracks.activeId();
  const auto *track = isPluginMode() ? nullptr : session.find(id);
  if (track == nullptr)
    return;
  if (solo)
    sessionMixer.setSolo(id, !track->solo);
  else
    sessionMixer.setMuted(id, !track->muted);
  refreshMixerPanel();
  if (commandManager)
    commandManager->commandStatusChanged(); // the menu's tick
}

void MainComponent::refreshMixerPanel() {
  if (isPluginMode())
    return;
  publishLaneClip();
  wizardApplyLocators(); // a new project's accompaniment, read only now
  // An accompaniment come or gone changes the project's length.
  leadTracks.fitLengths();
  refreshProjectEnd();
  // The selected track is one of the session's: the editable one when the
  // one that was selected is gone.
  if (session.find(selectedTrackId) == nullptr)
    selectedTrackId = session.firstEditable() != nullptr ? session.firstEditable()->id : juce::String();
  // Another lead come onto the canvas (a lead read in, an undo on another
  // lead, one removed): the selection goes with it, as a click on its row
  // does - not left on the row of the lead edited before.
  if (leadTracks.activeId() != selectedLeadShown) {
    selectedLeadShown = leadTracks.activeId();
    if (session.find(selectedLeadShown) != nullptr)
      selectedTrackId = selectedLeadShown;
  }

  applyNoteColouring(); // another lead on the canvas: its colour

  MixerPanel::State state;
  state.selectedId = selectedTrackId;
  const bool hasProject = hasAnalyzedProject();
  for (const auto &track : session.getTracks()) {
    MixerPanel::Row row;
    row.id = track.id;
    row.editable = track.isEditable();
    row.name = track.name;
    row.gainDb = track.gainDb;
    row.muted = track.muted;
    row.solo = track.solo;
    row.heard = session.isAudible(track);
    row.colour = track.colour;
    if (track.isEditable()) {
      row.editing = track.id == leadTracks.activeId();
      row.removable = session.editableCount() > 1;
      row.showNotes = track.showNotes;
      // Its audio is its project's: on the canvas, or put aside.
      const auto *lead = leadTracks.projectOf(track.id);
      const bool content = track.id == leadTracks.activeId() ? hasProject
                                                             : lead != nullptr && sessionsave::hasContent(*lead);
      row.hasContent = content;
      if (content) {
        row.fileName = lead->getFilePath().getFileName();
        row.sourcePath = lead->getFilePath().getFullPathName();
        if (row.name.isEmpty())
          row.name = lead->getFilePath().getFileNameWithoutExtension();
      }
      row.notesToggle = !row.editing && content;
      // Being read in, or waiting its turn: said so, not "drop a recording here".
      if (!content) {
        const auto opening = leadload::opening(track.id, leadLoading, leadLoadingFile, leadLoadQueue,
                                               leadLoadFiles, track.file);
        if (opening != leadload::Opening::none) {
          row.status = MixerPanel::Status::loading;
          row.analysing = opening == leadload::Opening::analysing;
        }
      }
      if (leadTracks.status(track.id) == LeadTracks::Status::missing) {
        row.hasContent = true; // a file it should have: "not found, locate..."
        row.status = MixerPanel::Status::missing;
        row.fileName = leadTracks.missingFile(track.id).getFileName();
        row.sourcePath = leadTracks.missingFile(track.id).getFullPathName();
      }
    } else {
      row.hasContent = track.hasFile();
      row.fileName = track.file.getFileName();
      row.sourcePath = track.hasFile() ? track.file.getFullPathName() : juce::String();
      row.instrumental = track.id == session.getInstrumentalId();
      const auto status = sessionMixer.status(track.id);
      row.status = status == SessionMixer::Status::missing   ? MixerPanel::Status::missing
                   : status == SessionMixer::Status::loading ? MixerPanel::Status::loading
                                                             : MixerPanel::Status::ready;
    }
    state.rows.push_back(std::move(row));
  }
  mixerPanel.setState(state);
}

void MainComponent::connectMixerPanel() {
  mixerPanel.onSelect = [this](const juce::String &id) { selectTrack(id); };
  mixerPanel.onAddTrack = [this] {
    if (!runTestDrop())
      chooseFilesForNewTracks();
  };
  mixerPanel.onShowNotesChanged = [this](const juce::String &id, bool shown) {
    if (auto *track = session.find(id); track != nullptr && track->isEditable()) {
      track->showNotes = shown;
      publishLeadPreviews();
      refreshMixerPanel();
    }
  };
  mixerPanel.onRemoveTrack = [this](const juce::String &id) { removeTrackAsked(id); };
  mixerPanel.onRename = [this](const juce::String &id, const juce::String &name) {
    if (auto *track = session.find(id); track != nullptr && track->name != name) {
      // A step of the song's history.
      const auto before = track->name;
      const auto rename = [this, id](const juce::String &to) {
        if (auto *renamed = session.find(id)) {
          renamed->name = to;
          refreshMixerPanel();
        }
      };
      leadTracks.songHistory().addAction(std::make_unique<SongStepAction>(
          [rename, before] { rename(before); }, [rename, name] { rename(name); }, TR("mixer.menu_rename")));
      track->name = name;
      refreshMixerPanel();
    }
  };
  mixerPanel.onGainChanged = [this](const juce::String &id, float dB) { sessionMixer.setGainDb(id, dB); };
  // A mute or a solo changes which of the other tracks are heard too.
  mixerPanel.onMuteChanged = [this](const juce::String &id, bool muted) {
    sessionMixer.setMuted(id, muted);
    refreshMixerPanel();
  };
  mixerPanel.onSoloChanged = [this](const juce::String &id, bool solo) {
    sessionMixer.setSolo(id, solo);
    refreshMixerPanel();
  };
  mixerPanel.onChooseFile = [this](const juce::String &id) { chooseFileForTrack(id, false); };
  mixerPanel.onLocateFile = [this](const juce::String &id) { chooseFileForTrack(id, true); };
  mixerPanel.onRevealFile = [this](const juce::String &id) {
    const auto *track = session.find(id);
    if (track == nullptr)
      return;
    const auto *lead = track->isEditable() ? leadTracks.projectOf(id) : nullptr;
    const auto file = lead != nullptr ? lead->getFilePath() : track->file;
    if (file.existsAsFile())
      file.revealToUser();
  };
  mixerPanel.onSetInstrumental = [this](const juce::String &id, bool on) {
    if (on)
      session.setAccompaniment(id);
    else
      session.setInstrumental({});
    refreshMixerPanel();
  };
  // A colour chosen for a track: a step of the song's history, as a rename.
  mixerPanel.onColourChanged = [this](const juce::String &id, int colour) {
    const auto *track = session.find(id);
    if (track == nullptr || track->colour == colour)
      return;
    const int before = track->colour;
    const auto paint = [this, id](int to) {
      if (session.setColour(id, to))
        trackColoursChanged();
    };
    leadTracks.songHistory().addAction(std::make_unique<SongStepAction>(
        [paint, before] { paint(before); }, [paint, colour] { paint(colour); }, TR("mixer.colour")));
    paint(colour);
  };
  mixerPanel.onFilesDropped = [this](const juce::StringArray &files, const MixerPanel::DropPlace &place) {
    handleDroppedFiles(files,
                       place.onRow ? trackdrop::Place::row : trackdrop::Place::addRow,
                       place.rowId, {});
  };
  mixerPanel.onOpenWizard = [this] { showWizard(); };
  // The leads put aside are given to the engine again at a new device rate;
  // a change among the leads is shown.
  sessionMixer.onLeadAudioNeeded = [this] { leadTracks.rebuildLeadLayers(); };
  leadTracks.onChanged = [this] {
    refreshMixerPanel();
    publishLeadPreviews();
  };
  mixerPanel.onPreferredHeightChanged = [this] { workspace.refreshLeftPanelContentHeight(); };
}

void MainComponent::selectTrack(const juce::String &id) {
  const auto *track = session.find(id);
  if (track != nullptr)
    selectedTrackId = id;
  // A lead's row: that lead onto the canvas.
  if (track != nullptr && track->isEditable())
    requestActivate(id);
  refreshMixerPanel();
}

void MainComponent::chooseFilesForNewTracks() {
  if (isPluginMode() || isLoadingAudio.load() || fileChooser != nullptr)
    return;
  // UI tests only: PITCHNET_TRACK_FILE names the file, so the choice runs
  // without the system's Open panel. Everything after the choice is the same.
  if (const char *named = std::getenv("PITCHNET_TRACK_FILE")) {
    addTracksFor({juce::File(juce::String::fromUTF8(named))});
    return;
  }
  juce::File start;
  if (getProject() != nullptr && getProject()->getFilePath() != juce::File{})
    start = getProject()->getFilePath().getParentDirectory();
  juce::Component::SafePointer<MainComponent> safeThis(this);
  fileChooser = std::make_unique<juce::FileChooser>(TR("dialog.select_track_files"), start,
                                                    audiofiles::patterns() + ";*.pitchnet");
  fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles |
                               juce::FileBrowserComponent::canSelectMultipleItems,
                           [safeThis](const juce::FileChooser &chooser) {
                             if (safeThis == nullptr)
                               return;
                             const auto chosen = chooser.getResults();
                             safeThis->fileChooser.reset();
                             safeThis->addTracksFor(chosen);
                           });
}

void MainComponent::addTracksFor(const juce::Array<juce::File> &files) {
  if (isPluginMode() || isLoadingAudio.load() || files.isEmpty())
    return;
  // Each recording read in the background, then told apart (TrackKind.h):
  // an instrumental a reference track, a voice or a track file a vocal track.
  const auto songBlocks = static_cast<size_t>(
      std::max(0.0, std::ceil(leadTracks.timelineFrames() * static_cast<double>(HOP_SIZE) / SAMPLE_RATE * 2.0)));
  juce::Component::SafePointer<MainComponent> safeThis(this);
  juce::Thread::launch([safeThis, files, songBlocks]() {
    std::vector<wizard::DroppedFile> read;
    for (const auto &file : files)
      read.push_back(file.hasFileExtension("pitchnet") ? wizard::DroppedFile{file, 0.0, false, {}, {}}
                                                       : wizard::measure(file));
    const auto sorted = trackkind::sort(read, songBlocks);
    juce::MessageManager::callAsync([safeThis, sorted]() {
      if (safeThis == nullptr)
        return;
      LOG("add tracks: " + juce::String(sorted.vocals.size()) + " vocal, " +
          juce::String(sorted.accompaniments.size()) + " reference");
      safeThis->addReferencesFor(sorted.accompaniments);
      safeThis->addLeadsFor(sorted.vocals);
    });
  });
}

void MainComponent::addReferencesFor(const juce::Array<juce::File> &files) {
  if (files.isEmpty())
    return;
  // With no accompaniment yet: one file is it at once (white from the
  // start); of several, the longest and fullest once they are read.
  const bool now = accompaniment::knownBeforeReading(session.instrumental() != nullptr,
                                                     static_cast<size_t>(files.size()));
  const bool pick = !now && session.instrumental() == nullptr;
  juce::String last;
  for (const auto &audio : files) {
    last = sessionMixer.addReference(audio);
    if (now)
      session.setAccompaniment(last);
    if (pick)
      pickAccompanimentFrom.push_back(last);
  }
  selectTrack(last);
}

void MainComponent::addLeadsFor(const juce::Array<juce::File> &files) {
  if (isPluginMode() || isLoadingAudio.load() || files.isEmpty())
    return;
  // One lead each, analysed (a recording) or opened (a track file) in turn.
  std::vector<juce::String> ids;
  for (const auto &file : files) {
    const auto id = leadTracks.addLeadAsStep(TR("mixer.add_lead"));
    if (auto *track = session.find(id))
      track->name = file.getFileNameWithoutExtension();
    leadLoadFiles[id] = file;
    ids.push_back(id);
  }
  leadLoadQueue = ids;
  leadLoadTotal = static_cast<int>(ids.size());
  shownLoadingProgress = 0.0;
  leadLoadMissing.clear();
  leadLoading.clear();
  leadLoadIsSession = false;
  leadLoadFinallyActive = ids.front();
  refreshMixerPanel();
  continueLeadLoad();
}

void MainComponent::warnOfMemory() {
  if (isPluginMode() || memoryWarned)
    return;
  const double half = juce::SystemStats::getMemorySizeInMegabytes() * 1024.0 * 1024.0 / 2.0;
  const auto used = static_cast<double>(leadTracks.estimatedBytes());
  if (half <= 0.0 || used <= half)
    return;
  memoryWarned = true;
  StyledMessageBox::show(this, TR("dialog.memory_title"),
                         TR("dialog.memory_warning")
                             .replace("{used}", juce::String(used / (1024.0 * 1024.0 * 1024.0), 1))
                             .replace("{total}", juce::String(2.0 * half / (1024.0 * 1024.0 * 1024.0), 1)),
                         StyledMessageBox::InfoIcon);
}

void MainComponent::pickAccompanimentIfRead() {
  if (pickAccompanimentFrom.empty() || sessionMixer.isReading())
    return;
  const auto ids = std::exchange(pickAccompanimentFrom, {});
  if (session.instrumental() != nullptr)
    return; // one came meanwhile
  std::vector<accompaniment::Candidate> candidates;
  std::vector<juce::String> read;
  for (const auto &id : ids)
    if (const auto *track = session.find(id); track != nullptr && track->sampleRate > 0 && track->samples > 0) {
      candidates.push_back({static_cast<double>(track->samples) / track->sampleRate, sessionMixer.rmsOf(id)});
      read.push_back(id);
    }
  const int picked = accompaniment::pick(candidates);
  if (picked >= 0) {
    session.setAccompaniment(read[static_cast<size_t>(picked)]);
    refreshMixerPanel();
  }
}

void MainComponent::removeTrackAsked(const juce::String &id) {
  const auto *track = session.find(id);
  if (isPluginMode() || track == nullptr)
    return;
  juce::Component::SafePointer<MainComponent> safeThis(this);
  if (track->isEditable()) {
    // A lead: at least one stays. Its files stay where they are; what was
    // not saved goes - said, and asked once. Undone, it is all back.
    if (session.editableCount() <= 1 || isLoadingAudio.load())
      return;
    const auto name = track->name.isNotEmpty() ? track->name : TR("mixer.track_n").replace("{n}", "");
    auto message = TR("dialog.delete_lead").replace("{track}", name);
    if (leadTracks.isDirty(id))
      message << "\n" << TR("dialog.delete_lead_unsaved");
    juce::NativeMessageBox::showAsync(juce::MessageBoxOptions()
                                          .withIconType(juce::MessageBoxIconType::QuestionIcon)
                                          .withTitle(TR("mixer.delete_track"))
                                          .withMessage(message)
                                          .withButton(TR("dialog.delete"))
                                          .withButton(TR("dialog.cancel"))
                                          .withAssociatedComponent(this),
                                      [safeThis, id](int button) {
                                        if (safeThis == nullptr || button != 0)
                                          return;
                                        if (safeThis->isPlaying)
                                          safeThis->pause();
                                        safeThis->leadTracks.removeAsStep(id, TR("mixer.delete_track"));
                                        safeThis->refreshMixerPanel();
                                      });
    return;
  }
  const auto remove = [safeThis, id] {
    if (safeThis == nullptr)
      return;
    auto &self = *safeThis;
    const auto *gone = self.session.find(id);
    if (gone == nullptr)
      return;
    // A step of the song's history: undone, the track (its link, its level)
    // comes back where it was and its file is read again.
    auto kept = std::make_shared<std::pair<SessionTrack, int>>(*gone, self.session.indexOf(id));
    const bool wasAccompaniment = self.session.getInstrumentalId() == id;
    self.sessionMixer.removeTrack(id);
    self.leadTracks.songHistory().addAction(std::make_unique<SongStepAction>(
        [safeThis, kept, wasAccompaniment] {
          if (safeThis == nullptr || !safeThis->session.insertTrack(kept->first, kept->second))
            return;
          if (wasAccompaniment && safeThis->session.instrumental() == nullptr)
            safeThis->session.setInstrumental(kept->first.id);
          safeThis->sessionMixer.sync();
          safeThis->refreshMixerPanel();
        },
        [safeThis, kept] {
          if (safeThis == nullptr || safeThis->session.find(kept->first.id) == nullptr)
            return;
          safeThis->sessionMixer.removeTrack(kept->first.id);
          safeThis->refreshMixerPanel();
        },
        TR("mixer.delete_track")));
    self.refreshMixerPanel();
  };
  if (!track->hasFile()) {
    // Nothing in it. (Not from inside the press of its own button.)
    juce::MessageManager::callAsync(remove);
    return;
  }
  // The link goes, not the audio: said, and asked once.
  const auto name = track->name.isNotEmpty() ? track->name : track->file.getFileNameWithoutExtension();
  juce::NativeMessageBox::showAsync(juce::MessageBoxOptions()
                                        .withIconType(juce::MessageBoxIconType::QuestionIcon)
                                        .withTitle(TR("mixer.delete_track"))
                                        .withMessage(TR("dialog.delete_track").replace("{track}", name))
                                        .withButton(TR("dialog.delete"))
                                        .withButton(TR("dialog.cancel"))
                                        .withAssociatedComponent(this),
                                    [remove](int button) {
                                      if (button == 0)
                                        remove();
                                    });
}

void MainComponent::chooseFileForTrack(const juce::String &id, bool locating) {
  const auto *track = session.find(id);
  if (isPluginMode() || track == nullptr || fileChooser != nullptr)
    return;
  juce::Component::SafePointer<MainComponent> safeThis(this);
  const auto take = [safeThis, id, locating](const juce::File &file) {
    if (safeThis == nullptr || !file.existsAsFile())
      return;
    const auto *chosenFor = safeThis->session.find(id);
    if (chosenFor == nullptr)
      return;
    if (chosenFor->isEditable()) {
      // Its track file is there and its recording was not: the recording
      // chosen, the track file opened with it - its edits, its name, the
      // session's other tracks as they are (2026-12-02, the user's L14: it
      // was taken as a new recording, analysed anew and named after it).
      if (locating && chosenFor->file.hasFileExtension("pitchnet") && chosenFor->file.existsAsFile() &&
          !file.hasFileExtension("pitchnet")) {
        safeThis->relinkLeadRecording(id, chosenFor->file, file);
        return;
      }
      // As a file dropped on its row: asked first when a recording is open.
      trackdrop::Action action;
      action.kind = trackdrop::Action::Kind::setEditable;
      action.files.add(file);
      action.trackId = id;
      action.replaces = safeThis->hasAnalyzedProject();
      safeThis->performTrackDrop(action);
    } else if (locating) {
      // Where the file not found is now: the same audio, if it reads as it did.
      safeThis->sessionMixer.relocateReference(id, file);
    } else {
      // The user's own choice of another file: not asked again.
      safeThis->putFileOnReference(id, file);
    }
  };
  // UI tests only: PITCHNET_TRACK_FILE names the file, so the choice runs
  // without the system's Open panel (which cannot be driven in the
  // background). Everything after the choice is the same.
  if (const char *named = std::getenv("PITCHNET_TRACK_FILE")) {
    take(juce::File(juce::String::fromUTF8(named)));
    return;
  }
  const bool editable = track->isEditable();
  juce::File start;
  if (track->hasFile())
    start = track->file.getParentDirectory();
  else if (getProject() != nullptr && getProject()->getFilePath() != juce::File{})
    start = getProject()->getFilePath().getParentDirectory();
  fileChooser = std::make_unique<juce::FileChooser>(
      editable ? TR("dialog.select_audio") : TR("dialog.select_track_audio"), start,
      editable ? audiofiles::patterns() + ";*.pitchnet" : audiofiles::patterns());
  fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                           [safeThis, take](const juce::FileChooser &fc) {
                             if (safeThis == nullptr)
                               return;
                             const auto selected = fc.getResult();
                             safeThis->fileChooser.reset();
                             take(selected);
                           });
}

void MainComponent::relinkLeadRecording(const juce::String &id, const juce::File &trackFile,
                                        const juce::File &recording) {
  if (isPluginMode() || isLoadingAudio.load() || !trackFile.existsAsFile() || !recording.existsAsFile())
    return;
  if (id != leadTracks.activeId()) {
    requestActivate(id);
    if (leadTracks.activeId() != id)
      return; // not now (a render running, a file being read)
  }
  LOG("leads: " + id + " relinked to " + recording.getFullPathName());
  sessionAdoption = SessionAdoption::keep; // the session's tracks stay; this lead is its track file
  pendingSession.reset();
  relinkTrackFile = trackFile;
  relinkRecording = recording;
  openProjectFile(trackFile, false);
}

void MainComponent::putFileOnReference(const juce::String &id, const juce::File &file) {
  // The track takes the file once it has been read; one that cannot be read
  // changes nothing (SessionMixer).
  sessionMixer.replaceReference(id, file);
  refreshMixerPanel();
}

// ---------------------------------------------------------------------------
// Files dropped on the window or the panel

void MainComponent::handleDroppedFiles(const juce::StringArray &files, trackdrop::Place place,
                                       const juce::String &rowId, juce::Point<int> windowPoint) {
  trackdrop::Input input;
  input.pluginMode = isPluginMode();
  input.wizardFilesPage = wizardIsShowing() && wizardModel.page == wizard::Page::files;
  input.place = place;
  input.rowId = rowId;
  input.selectedId = selectedTrackId;
  input.activeId = leadTracks.activeId();
  for (const auto &lead : leadTracks.projectsWithContent())
    input.editableWithContent.push_back(lead.first);
  input.tellAccompaniment = true;
  const auto action = trackdrop::decide(input, session, files);
  if (action.kind == trackdrop::Action::Kind::toWizard) {
    wizardOverlay->takeDroppedFiles(action.files, wizardOverlay->getLocalPoint(this, windowPoint));
    return;
  }
  // The wizard is past its files (analysing, checking the key): what is
  // under it is not changed by a drop. A session file is still opened.
  if (wizardIsShowing() && wizardModel.page != wizard::Page::files &&
      action.kind != trackdrop::Action::Kind::openSession && action.kind != trackdrop::Action::Kind::openProject)
    return;
  performTrackDrop(action);
}

// UI tests only: files cannot be dragged onto a window that is driven in the
// background, so PITCHNET_DROP_SCRIPT names a text file that says what is
// "dropped" when the row that adds a track is pressed - its first line the
// place ("add", "elsewhere", or "row N" for the Nth row of the list), each
// line after it a file. Everything after the drop is the same
// (handleDroppedFiles is what a real drop calls). Without the variable the
// row adds a track, as ever.
bool MainComponent::runTestDrop() {
  const char *named = std::getenv("PITCHNET_DROP_SCRIPT");
  if (named == nullptr)
    return false;
  juce::StringArray lines;
  juce::File(juce::String::fromUTF8(named)).readLines(lines);
  lines.removeEmptyStrings();
  if (lines.size() < 2)
    return false;
  const auto where = lines[0].trim();
  lines.remove(0);
  auto place = trackdrop::Place::elsewhere;
  juce::String rowId;
  if (where == "add")
    place = trackdrop::Place::addRow;
  else if (where.startsWith("row ")) {
    const int index = where.fromFirstOccurrenceOf(" ", false, false).getIntValue() - 1;
    const auto &tracks = session.getTracks();
    if (index < 0 || index >= static_cast<int>(tracks.size()))
      return false;
    place = trackdrop::Place::row;
    rowId = tracks[static_cast<size_t>(index)].id;
  }
  handleDroppedFiles(lines, place, rowId, getLocalBounds().getCentre());
  return true;
}

void MainComponent::performTrackDrop(const trackdrop::Action &action) {
  using Kind = trackdrop::Action::Kind;
  juce::Component::SafePointer<MainComponent> safeThis(this);
  const juce::File file = action.files.isEmpty() ? juce::File{} : action.files.getFirst();
  const juce::String id = action.trackId;

  switch (action.kind) {
  case Kind::none:
  case Kind::toWizard:
    return;

  case Kind::openProject:
  case Kind::openSession:
    openFileFromPath(file);
    return;

  case Kind::addTracks:
    addTracksFor(action.files);
    return;

  case Kind::sortFirst: {
    // Read, then told apart (TrackKind.h): an accompaniment a reference
    // track; the voices go where a recording dropped there always went.
    if (isLoadingAudio.load())
      return;
    const auto songBlocks = static_cast<size_t>(
        std::max(0.0, std::ceil(leadTracks.timelineFrames() * static_cast<double>(HOP_SIZE) / SAMPLE_RATE * 2.0)));
    const auto files = action.files;
    juce::Thread::launch([safeThis, files, songBlocks]() {
      std::vector<wizard::DroppedFile> read;
      for (const auto &dropped : files)
        read.push_back(wizard::measure(dropped));
      const auto sorted = trackkind::sort(read, songBlocks);
      juce::MessageManager::callAsync([safeThis, sorted]() {
        if (safeThis == nullptr)
          return;
        LOG("drop on the canvas: " + juce::String(sorted.vocals.size()) + " vocal, " +
            juce::String(sorted.accompaniments.size()) + " reference");
        safeThis->addReferencesFor(sorted.accompaniments);
        if (sorted.vocals.isEmpty())
          return;
        juce::StringArray voices;
        for (const auto &voice : sorted.vocals)
          voices.add(voice.getFullPathName());
        trackdrop::Input again;
        again.place = trackdrop::Place::elsewhere;
        // A lead selected in the list: that lead; anything else (a reference
        // track, the accompaniment just added): the lead on the canvas.
        if (const auto *selected = safeThis->session.find(safeThis->selectedTrackId);
            selected != nullptr && selected->isEditable())
          again.selectedId = selected->id;
        again.activeId = safeThis->leadTracks.activeId();
        for (const auto &lead : safeThis->leadTracks.projectsWithContent())
          again.editableWithContent.push_back(lead.first);
        safeThis->performTrackDrop(trackdrop::decide(again, safeThis->session, voices));
      });
    });
    return;
  }

  case Kind::refuse:
    StyledMessageBox::show(this, TR("dialog.reference_needs_audio_title"),
                           TR("dialog.reference_needs_audio") + "\n" + file.getFileName(),
                           StyledMessageBox::WarningIcon);
    return;

  case Kind::setReference: {
    const auto *track = session.find(id);
    if (track == nullptr)
      return;
    if (!action.replaces) {
      putFileOnReference(id, file);
      return;
    }
    // It has a file already: replaced, put on a track of its own, or left.
    const auto name = track->name.isNotEmpty() ? track->name : track->file.getFileNameWithoutExtension();
    juce::NativeMessageBox::showAsync(
        juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::QuestionIcon)
            .withTitle(TR("dialog.track_has_content_title"))
            .withMessage(TR("dialog.track_replace_reference")
                             .replace("{track}", name)
                             .replace("{old}", track->file.getFileName())
                             .replace("{new}", file.getFileName()))
            // A track of its own first: the default (blue, Return) is the
            // first button of a native alert (the user, 2026-12-05).
            .withButton(TR("dialog.to_new_track"))
            .withButton(TR("dialog.replace"))
            .withButton(TR("dialog.cancel"))
            .withAssociatedComponent(this),
        [safeThis, id, file](int button) {
          if (safeThis == nullptr)
            return;
          if (button == 0)
            safeThis->addTracksFor(juce::Array<juce::File>{file}); // told apart: a voice is a vocal track
          else if (button == 1)
            safeThis->putFileOnReference(id, file);
        });
    return;
  }

  case Kind::setEditable: {
    if (isLoadingAudio.load() || closePromptActive)
      return;
    // Into the lead it was meant for: that lead onto the canvas first.
    if (!isPluginMode() && id.isNotEmpty() && id != leadTracks.activeId()) {
      requestActivate(id);
      if (leadTracks.activeId() != id)
        return; // not now (a render running, a file being read)
    }
    const bool replaces = isPluginMode() ? action.replaces : hasAnalyzedProject();
    if (!replaces) {
      loadIntoEditableTrack(file);
      return;
    }
    // What is on the canvas would go. With changes not saved: save first,
    // go on without saving, or leave it. (Only this lead's changes count.)
    const auto message = TR("dialog.track_replace_editable").replace("{new}", file.getFileName());
    const bool unsaved = isPluginMode() ? hasUnsavedChanges() : leadTracks.isDirty(leadTracks.activeId());
    // A track of its own, first: the default (blue, Return) of a native
    // alert, and what is wanted most often (the user, 2026-12-05). Told
    // apart as "+ Add track" does. The plug-in has no track list: not there.
    const bool offerNewTrack = !isPluginMode();
    const int first = offerNewTrack ? 1 : 0; // the buttons after it
    if (!unsaved) {
      auto options = juce::MessageBoxOptions()
                         .withIconType(juce::MessageBoxIconType::QuestionIcon)
                         .withTitle(TR("dialog.track_has_edits_title"))
                         .withMessage(message)
                         .withAssociatedComponent(this);
      if (offerNewTrack)
        options = options.withButton(TR("dialog.to_new_track"));
      options = options.withButton(TR("dialog.replace")).withButton(TR("dialog.cancel"));
      juce::NativeMessageBox::showAsync(options, [safeThis, file, offerNewTrack, first](int button) {
        if (safeThis == nullptr)
          return;
        if (offerNewTrack && button == 0)
          safeThis->addTracksFor(juce::Array<juce::File>{file});
        else if (button == first)
          safeThis->loadIntoEditableTrack(file);
      });
      return;
    }
    closePromptActive = true;
    auto options = juce::MessageBoxOptions()
                       .withIconType(juce::MessageBoxIconType::WarningIcon)
                       .withTitle(TR("dialog.track_has_edits_title"))
                       .withMessage(message + "\n" + TR("dialog.unsaved_will_be_lost"))
                       .withAssociatedComponent(this);
    if (offerNewTrack)
      options = options.withButton(TR("dialog.to_new_track"));
    options = options.withButton(TR("dialog.save_then_replace"))
                  .withButton(TR("dialog.replace_without_saving"))
                  .withButton(TR("dialog.cancel"));
    juce::NativeMessageBox::showAsync(
        options,
        [safeThis, file, offerNewTrack, first](int button) {
          if (safeThis == nullptr)
            return;
          safeThis->closePromptActive = false;
          if (offerNewTrack && button == 0) {
            safeThis->addTracksFor(juce::Array<juce::File>{file});
          } else if (button == first + 1) {
            safeThis->loadIntoEditableTrack(file);
          } else if (button == first) {
            safeThis->saveProject(false, [safeThis, file](bool saved) {
              if (safeThis != nullptr && saved)
                safeThis->loadIntoEditableTrack(file);
            });
          }
        });
    return;
  }
  }
}

void MainComponent::loadIntoEditableTrack(const juce::File &file) {
  if (isPluginMode() || !file.existsAsFile() || isLoadingAudio.load())
    return;
  dismissStartScreens();
  // Nothing but the one track, and no session file: a file opened by itself,
  // as from the menu (a track file's own accompaniment, if an old one names
  // one, comes with it).
  if (session.referenceCount() == 0 && session.getFile() == juce::File{} && session.editableCount() <= 1) {
    openDocument(file);
    return;
  }
  // The session stays - its reference tracks, its file - and the lead on
  // the canvas becomes this recording or track file.
  sessionAdoption = SessionAdoption::keep;
  pendingSession.reset();
  if (auto *voice = session.find(leadTracks.activeId()); voice != nullptr && voice->isEditable()) {
    voice->file = juce::File{};
    voice->name.clear(); // named after the recording when it is shown
  }
  if (file.hasFileExtension("pitchnet"))
    openProjectFile(file);
  else
    loadAudioFile(file);
}

void MainComponent::askForMissingReferences(const std::vector<juce::String> &ids) {
  juce::String list;
  juce::String first;
  for (const auto &id : ids)
    if (const auto *track = session.find(id)) {
      if (first.isEmpty())
        first = id;
      list << "\n" << track->name << juce::String::fromUTF8("\xef\xbc\x9a") << track->file.getFullPathName();
    }
  if (first.isEmpty())
    return;
  juce::Component::SafePointer<MainComponent> safeThis(this);
  juce::AlertWindow::showOkCancelBox(
      juce::AlertWindow::WarningIcon, TR("dialog.references_missing_title"),
      TR("dialog.references_missing") + list, TR("dialog.locate_audio"), TR("dialog.skip_backing"), this,
      juce::ModalCallbackFunction::create([safeThis, ids, first](int result) {
        if (safeThis == nullptr || result == 0 || safeThis->fileChooser != nullptr)
          return;
        const auto *track = safeThis->session.find(first);
        if (track == nullptr)
          return;
        safeThis->fileChooser = std::make_unique<juce::FileChooser>(
            TR("dialog.select_backing") + " " + track->file.getFileName(), track->file.getParentDirectory(),
            audiofiles::patterns());
        safeThis->fileChooser->launchAsync(
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [safeThis, ids, first](const juce::FileChooser &fc) {
              if (safeThis == nullptr)
                return;
              const auto selected = fc.getResult();
              safeThis->fileChooser.reset();
              if (!selected.existsAsFile())
                return;
              // The others not found are looked for beside the one located,
              // under their own names.
              for (const auto &id : ids) {
                const auto *missing = safeThis->session.find(id);
                if (missing == nullptr)
                  continue;
                if (id == first) {
                  safeThis->sessionMixer.relocateReference(id, selected);
                  continue;
                }
                const auto beside = selected.getSiblingFile(missing->file.getFileName());
                if (beside.existsAsFile())
                  safeThis->sessionMixer.relocateReference(id, beside);
              }
            });
      }));
}
