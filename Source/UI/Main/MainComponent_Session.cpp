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
  songKeyLead = nullptr; // the project going has met the song's key, not the next
  if (isPluginMode())
    return;
  if (sessionAdoption == SessionAdoption::keep) {
    refreshMixerPanel(); // the editable track's row is empty until its project is shown
    return;
  }
  session = Session();
  session.addTrack(SessionTrack::Kind::editable);
  sessionMixer.sessionReplaced();
  savedSessionSnapshot = sessionSnapshot();
  refreshMixerPanel();
}

void MainComponent::adoptSessionForShownProject() {
  if (isPluginMode())
    return;
  auto *project = getProject();
  // The song's key and this lead's meet (songkey::mergeRule): the session
  // takes the lead's, or the lead is given the session's - it then differs
  // from its file, and shows as changed.
  const auto meetKey = [this, project]() {
    if (project == nullptr)
      return;
    if (songkey::adopt(session, *project))
      refreshKeyDisplays();
    songKeyLaidOutFor = project->getAudioData().warpMap;
    songKeyLead = project;
  };
  const auto how = std::exchange(sessionAdoption, SessionAdoption::fromProject);
  if (how == SessionAdoption::keep) {
    // Its tracks as they are; the editable one is this project.
    if (auto *voice = session.firstEditable(); voice != nullptr && project != nullptr) {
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
  meetKey();
  sessionMixer.sessionReplaced();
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

  const auto *voice = opened.firstEditable();
  const juce::File trackFile = voice != nullptr ? voice->file : juce::File{};
  if (trackFile.existsAsFile()) {
    // The editable track is opened as a track file always is; the session
    // read here is taken when its project is shown.
    pendingSession = std::move(opened);
    sessionAdoption = SessionAdoption::pending;
    openProjectFile(trackFile, false);
    return;
  }

  // No track file to open (none saved, or not where it was): the session's
  // other tracks, beside an empty project.
  clearProjectForNewLoad();
  pendingSession = std::move(opened);
  sessionAdoption = SessionAdoption::pending;
  adoptSessionForShownProject();
  if (trackFile != juce::File{})
    StyledMessageBox::show(this, TR("dialog.open_failed"),
                           TR("dialog.track_file_missing") + "\n" + trackFile.getFullPathName(),
                           StyledMessageBox::WarningIcon);
}

// ---------------------------------------------------------------------------
// Saving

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

  // The session file when there is one to write, else the track file.
  const auto suggested = sessionsave::suggestedName(session, tracksToSave());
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
  if (!ok)
    StyledMessageBox::show(this, TR("dialog.save_failed"), TR("dialog.project_save_failed"),
                           StyledMessageBox::WarningIcon);
  if (onComplete)
    onComplete(ok);
}

void MainComponent::followSongKey() {
  if (isPluginMode())
    return;
  auto *project = getProject();
  if (project == nullptr || project != songKeyLead)
    return;
  if (songkey::follow(session, *project, songKeyLaidOutFor) == songkey::Followed::leadReplaced) {
    refreshKeyDisplays();
    pianoRoll.repaint();
  }
}

sessionsave::Tracks MainComponent::tracksToSave() {
  auto *project = getProject();
  if (project == nullptr)
    return {};
  const auto *voice = isPluginMode() ? nullptr : session.firstEditable();
  const bool dirty = project->getProjectFilePath() == juce::File{} ||
                     savedProjectSnapshot != projectSaveSnapshot();
  return {{voice != nullptr ? voice->id : juce::String(), project, dirty, true}};
}

// ---------------------------------------------------------------------------
// The left panel: the session's tracks

void MainComponent::refreshMixerPanel() {
  if (isPluginMode())
    return;
  // The selected track is one of the session's: the editable one when the
  // one that was selected is gone.
  if (session.find(selectedTrackId) == nullptr)
    selectedTrackId = session.firstEditable() != nullptr ? session.firstEditable()->id : juce::String();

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
      // Its audio is the project on the canvas.
      row.hasContent = hasProject;
      if (hasProject) {
        row.fileName = getProject()->getFilePath().getFileName();
        if (row.name.isEmpty())
          row.name = getProject()->getFilePath().getFileNameWithoutExtension();
      }
    } else {
      row.hasContent = track.hasFile();
      row.fileName = track.file.getFileName();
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
      addEmptyTrack();
  };
  mixerPanel.onRemoveTrack = [this](const juce::String &id) { removeTrackAsked(id); };
  mixerPanel.onRename = [this](const juce::String &id, const juce::String &name) {
    if (auto *track = session.find(id)) {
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
    const auto file = track->isEditable() && getProject() != nullptr ? getProject()->getFilePath() : track->file;
    if (file.existsAsFile())
      file.revealToUser();
  };
  mixerPanel.onSetInstrumental = [this](const juce::String &id, bool on) {
    session.setInstrumental(on ? id : juce::String());
    refreshMixerPanel();
  };
  mixerPanel.onFilesDropped = [this](const juce::StringArray &files, const MixerPanel::DropPlace &place) {
    handleDroppedFiles(files, place.onRow ? trackdrop::Place::row : trackdrop::Place::addRow, place.rowId, {});
  };
  mixerPanel.onOpenWizard = [this] { showWizard(); };
  mixerPanel.onPreferredHeightChanged = [this] { workspace.refreshLeftPanelContentHeight(); };
}

void MainComponent::selectTrack(const juce::String &id) {
  if (session.find(id) != nullptr)
    selectedTrackId = id;
  refreshMixerPanel();
}

void MainComponent::addEmptyTrack() {
  if (isPluginMode())
    return;
  selectTrack(sessionMixer.addEmptyReference());
}

void MainComponent::removeTrackAsked(const juce::String &id) {
  const auto *track = session.find(id);
  // The track that is tuned stays: the canvas edits it.
  if (isPluginMode() || track == nullptr || track->isEditable())
    return;
  juce::Component::SafePointer<MainComponent> safeThis(this);
  const auto remove = [safeThis, id] {
    if (safeThis == nullptr)
      return;
    safeThis->sessionMixer.removeTrack(id);
    safeThis->refreshMixerPanel();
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
  input.editableHasContent = hasAnalyzedProject();
  const auto action = trackdrop::decide(input, session, files);
  if (action.kind == trackdrop::Action::Kind::toWizard) {
    wizardOverlay->takeDroppedFile(action.files.getFirst(), wizardOverlay->getLocalPoint(this, windowPoint));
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

  case Kind::addReferences: {
    juce::String last;
    for (const auto &audio : action.files)
      last = sessionMixer.addReference(audio);
    selectTrack(last);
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
            .withButton(TR("dialog.replace"))
            .withButton(TR("dialog.to_new_track"))
            .withButton(TR("dialog.cancel"))
            .withAssociatedComponent(this),
        [safeThis, id, file](int button) {
          if (safeThis == nullptr)
            return;
          if (button == 0)
            safeThis->putFileOnReference(id, file);
          else if (button == 1)
            safeThis->selectTrack(safeThis->sessionMixer.addReference(file));
        });
    return;
  }

  case Kind::setEditable: {
    if (isLoadingAudio.load() || closePromptActive)
      return;
    if (!action.replaces) {
      loadIntoEditableTrack(file);
      return;
    }
    // What is on the canvas would go. With changes not saved: save first,
    // go on without saving, or leave it.
    const auto message = TR("dialog.track_replace_editable").replace("{new}", file.getFileName());
    if (!hasUnsavedChanges()) {
      juce::NativeMessageBox::showAsync(juce::MessageBoxOptions()
                                            .withIconType(juce::MessageBoxIconType::QuestionIcon)
                                            .withTitle(TR("dialog.track_has_edits_title"))
                                            .withMessage(message)
                                            .withButton(TR("dialog.replace"))
                                            .withButton(TR("dialog.cancel"))
                                            .withAssociatedComponent(this),
                                        [safeThis, file](int button) {
                                          if (safeThis != nullptr && button == 0)
                                            safeThis->loadIntoEditableTrack(file);
                                        });
      return;
    }
    closePromptActive = true;
    juce::NativeMessageBox::showAsync(
        juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::WarningIcon)
            .withTitle(TR("dialog.track_has_edits_title"))
            .withMessage(message + "\n" + TR("dialog.unsaved_will_be_lost"))
            .withButton(TR("dialog.save_then_replace"))
            .withButton(TR("dialog.replace_without_saving"))
            .withButton(TR("dialog.cancel"))
            .withAssociatedComponent(this),
        [safeThis, file](int button) {
          if (safeThis == nullptr)
            return;
          safeThis->closePromptActive = false;
          if (button == 1) {
            safeThis->loadIntoEditableTrack(file);
          } else if (button == 0) {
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
  if (session.referenceCount() == 0 && session.getFile() == juce::File{}) {
    openDocument(file);
    return;
  }
  // The session stays - its reference tracks, its file - and its editable
  // track becomes this recording or track file.
  sessionAdoption = SessionAdoption::keep;
  pendingSession.reset();
  if (auto *voice = session.firstEditable()) {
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
