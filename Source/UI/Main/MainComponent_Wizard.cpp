// The welcome screen and the wizard (spec section 15, standalone only): what
// the window does when their buttons are pressed. The overlays themselves are
// in UI/Wizard; the wizard's state is wizard::Model.
//
//   welcome   free way: the screen goes. Guided way: the wizard, for a new
//             project. A project opened instead: the screen goes.
//   files     a new project's recording is loaded and analysed as any other
//             (loadAudioFile), its accompaniment a reference track (SessionMixer)
//             and marked aligned - the user's tick;
//   analysing the accompaniment is read again, off the message thread, for
//             its pitch classes (keyfinder::analyse); with the project's
//             notes they give the stretches and their two likeliest keys;
//   keyCheck  a key pressed is chosen and heard: the transport plays the
//             accompaniment from that stretch, the key's scale laid over it;
//   confirm   the project's key and its changes of key, one step of the
//             history (KeyChangeAction).

#include "../MainComponent.h"

#include "../../Audio/KeyFinder/AccompanimentChroma.h"
#include "../../Audio/KeyFinder/KeyFinder.h"
#include "../../Audio/KeyFinder/ScaleTone.h"
#include "../../Undo/KeyChangeAction.h"
#include "../../Undo/KeyFlagEdits.h"
#include "../../Utils/Localization.h"
#include "../../Utils/ScaleUtils.h"

#include <cstdlib>
#include <memory>

namespace {
// The scale of a key that is heard: 0.5 s of the accompaniment alone first,
// when the transport starts for it.
constexpr double kAuditionLeadSeconds = 0.5;
constexpr double kAuditionSeconds = kAuditionLeadSeconds + 8 * 0.4 + 0.3;
// A stretch is heard from a second before its first sung note.
constexpr double kAuditionBeforeVoice = 1.0;
constexpr int kToneRate = 48000;
} // namespace

// ---------------------------------------------------------------------------
// The welcome screen

void MainComponent::showWelcome() {
  if (isPluginMode() || hasAnalyzedProject() || isLoadingAudio.load())
    return;
  if (welcomeOverlay == nullptr) {
    welcomeOverlay = std::make_unique<WelcomeOverlay>();
    addChildComponent(*welcomeOverlay);
    welcomeOverlay->onFreeMode = [this] { hideWelcome(); };
    welcomeOverlay->onWizard = [this] { showWizard(true); };
    welcomeOverlay->onOpenFile = [this] { openFile(); }; // the screen goes when a file is chosen
    welcomeOverlay->onOpenRecent = [this](const juce::File &file) { openRecentFile(file); };
    welcomeOverlay->onClearRecent = [this] { clearRecentFiles(); };
    welcomeOverlay->onUiScaleChanged = [this](int percent) { chooseUiScale(percent); };
  }
  welcomeOverlay->setRecentFiles(recentFiles);
  welcomeOverlay->setUiScale(
      juce::roundToInt(juce::Desktop::getInstance().getGlobalScaleFactor() * 100.0f));
  layOutStartScreen(*welcomeOverlay, welcomeOverlay->naturalCardSize());
  welcomeOverlay->setVisible(true);
  welcomeOverlay->toFront(true);
  welcomeOverlay->grabKeyboardFocus();
}

// The wizard's widest and tallest card (the key check with 3 stretches shown).
static const juce::Point<int> kWizardCardSize{660, 528};

void MainComponent::layOutStartScreen(juce::Component &overlay, juce::Point<int> cardSize) {
  // The cards are drawn 1.3 times their own size whatever the window is, so
  // that the interface size alone decides how large they look (a card that
  // grew to fill the window came out the same at 150 % and 200 %). Smaller
  // only when the window cannot hold the card with a margin around it.
  constexpr float kStartScreenScale = 1.3f;
  constexpr float kMargin = 40.0f;
  const float scale = juce::jlimit(
      1.0f, kStartScreenScale,
      std::min(static_cast<float>(getWidth()) / (static_cast<float>(cardSize.x) + kMargin),
               static_cast<float>(getHeight()) / (static_cast<float>(cardSize.y) + kMargin)));
  overlay.setTransform(juce::AffineTransform::scale(scale));
  overlay.setBounds(0, 0, static_cast<int>(std::ceil(static_cast<float>(getWidth()) / scale)),
                    static_cast<int>(std::ceil(static_cast<float>(getHeight()) / scale)));
}

void MainComponent::hideWelcome() {
  if (welcomeOverlay == nullptr || !welcomeOverlay->isVisible())
    return;
  welcomeOverlay->setVisible(false);
  grabKeyboardFocus();
}

void MainComponent::dismissStartScreens() {
  hideWelcome();
  if (wizardIsShowing() || afterAudioLoaded != nullptr)
    closeWizard(false);
}

// ---------------------------------------------------------------------------
// The wizard: opening, closing, its files

void MainComponent::showWizard(bool fromWelcome) {
  if (isPluginMode() || isLoadingAudio.load() || wizardIsShowing())
    return;
  hideWelcome();
  const auto *project = getProject();
  const bool existing = project != nullptr && hasAnalyzedProject();
  wizardModel = existing ? wizard::Model::forSession(session) : wizard::Model::fresh();
  wizardFromWelcome = fromWelcome;

  if (wizardOverlay == nullptr) {
    wizardOverlay = std::make_unique<WizardOverlay>(wizardModel);
    addChildComponent(*wizardOverlay);
    wizardOverlay->onChooseVoice = [this] { wizardChooseFile(true); };
    wizardOverlay->onChooseBacking = [this] { wizardChooseFile(false); };
    wizardOverlay->onFileDropped = [this](const juce::File &file, bool forVoice) {
      wizardTakeFile(file, forVoice);
    };
    wizardOverlay->onChooseReference = [this](const juce::String &id) {
      // One of the session's reference tracks, or (an empty id) none.
      if (id.isEmpty())
        wizardModel.chooseNone();
      else
        wizardModel.chooseReference(id);
      wizardOverlay->setMessage({});
      wizardOverlay->refresh();
    };
    wizardOverlay->onAligned = [this](bool on) {
      wizardModel.aligned = on && wizardModel.hasBacking();
      wizardOverlay->refresh();
    };
    wizardOverlay->onStart = [this] { wizardStart(); };
    wizardOverlay->onCancel = [this] { closeWizard(true); };
    wizardOverlay->onManual = [this] { closeWizard(false); };
    wizardOverlay->onTick = [this] { wizardTick(); };

    auto &keys = wizardOverlay->keyPage();
    keys.onKey = [this](int stretch, int root) {
      wizardModel.choose(stretch, root);
      wizardAudition(stretch, root);
      wizardOverlay->refresh();
    };
    keys.onMode = [this](int stretch, ScaleMode mode) {
      // That stretch's seven notes read from another tonic: its name
      // changes, what is chosen in it stays - and so do the other stretches.
      wizardModel.setMode(stretch, mode);
      wizardOverlay->refresh();
    };
    keys.onPlayStop = [this] { wizardPlayStop(); };
    keys.onSeek = [this](double seconds) {
      if (auto *engine = editorController ? editorController->getAudioEngine() : nullptr)
        engine->stopOverlay();
      setPlayhead(seconds, false);
    };
    keys.onAddChange = [this] {
      auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
      const double now = isPlaying && engine != nullptr ? engine->getPosition()
                                                        : pianoRoll.getPlayheadTime();
      if (wizardModel.addChangeAt(now))
        wizardOverlay->refresh();
    };
    keys.onRemoveChange = [this](int stretch) {
      if (wizardModel.removeChange(stretch))
        wizardOverlay->refresh();
    };
    keys.onVoiceToo = [this](bool on) {
      wizardVoiceToo = on;
      wizardApplyMonitor();
    };
    keys.onScaleLevel = [this](float dB) {
      wizardScaleDb = dB;
      if (auto *engine = editorController ? editorController->getAudioEngine() : nullptr)
        engine->setOverlayGainDb(dB);
    };
    keys.onBack = [this] {
      wizardLeaveKeyCheck();
      showWizardPage(wizard::Page::files);
    };
    keys.onConfirm = [this] { wizardConfirm(); };
  }

  wizardOverlay->setVoiceName(existing ? project->getFilePath().getFileName()
                                       : juce::String());
  // Confirmed before, and the engine has it: nothing to ask.
  const auto *linked = session.instrumental();
  if (wizardModel.nothingToAsk() && linked != nullptr && linked->file == wizardModel.backing &&
      sessionMixer.status(linked->id) == SessionMixer::Status::ready) {
    wizardAnalyse();
    return;
  }
  showWizardPage(wizard::Page::files);
}

void MainComponent::showWizardPage(wizard::Page page, const juce::String &message) {
  if (wizardOverlay == nullptr)
    return;
  wizardModel.page = page;
  wizardOverlay->setMessage(message);
  layOutStartScreen(*wizardOverlay, kWizardCardSize);
  wizardOverlay->setVisible(true);
  wizardOverlay->toFront(true);
  wizardOverlay->refresh();
  wizardOverlay->grabKeyboardFocus();
}

void MainComponent::closeWizard(bool cancelled) {
  ++wizardGeneration; // what is on its way is for a wizard that is gone
  afterAudioLoaded = nullptr;
  wizardLeaveKeyCheck();
  if (wizardOverlay != nullptr)
    wizardOverlay->setVisible(false);
  // Cancelled before anything was opened: back to where it was started.
  if (cancelled && wizardFromWelcome && !hasAnalyzedProject() && !isLoadingAudio.load())
    showWelcome();
  else
    grabKeyboardFocus();
}

void MainComponent::wizardChooseFile(bool forVoice) {
  if (fileChooser != nullptr)
    return;
  // UI tests only: the files are named, so the choice runs without the
  // system's Open panel (which cannot be driven in the background).
  // Everything after the choice is the same.
  if (const char *named = std::getenv(forVoice ? "PITCHNET_WIZARD_VOICE_FILE"
                                               : "PITCHNET_WIZARD_BACKING_FILE")) {
    wizardTakeFile(juce::File(juce::String::fromUTF8(named)), forVoice);
    return;
  }
  // Beside the other file, most likely.
  juce::File start = forVoice ? wizardModel.backing : wizardModel.voice;
  if (start == juce::File{} && getProject() != nullptr)
    start = getProject()->getFilePath();
  fileChooser = std::make_unique<juce::FileChooser>(
      forVoice ? TR("dialog.select_audio") : TR("dialog.select_backing"),
      start == juce::File{} ? juce::File{} : start.getParentDirectory(),
      "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.m4a;*.ogg");
  juce::Component::SafePointer<MainComponent> safeThis(this);
  fileChooser->launchAsync(
      juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
      [safeThis, forVoice](const juce::FileChooser &chooser) {
        if (safeThis == nullptr)
          return;
        const auto selected = chooser.getResult();
        safeThis->fileChooser.reset();
        safeThis->wizardTakeFile(selected, forVoice);
      });
}

void MainComponent::wizardTakeFile(const juce::File &file, bool forVoice) {
  if (!file.existsAsFile() || wizardOverlay == nullptr ||
      wizardModel.page != wizard::Page::files)
    return;
  if (forVoice && !wizardModel.existingProject)
    wizardModel.setVoice(file);
  else
    wizardModel.setBacking(file);
  wizardOverlay->setMessage({});
  wizardOverlay->refresh();
}

// ---------------------------------------------------------------------------
// From the files to the keys

void MainComponent::wizardStart() {
  if (!wizardModel.canAnalyse() || isLoadingAudio.load())
    return;
  if (wizardModel.existingProject) {
    wizardLinkBacking();
    return;
  }
  if (wizardModel.voice == wizardModel.backing) {
    showWizardPage(wizard::Page::files, TR("wizard.same_file"));
    return;
  }
  // The recording is loaded and analysed as one opened from the menu; the
  // wizard waits behind the progress, and goes on when the project shows.
  wizardOverlay->setVisible(false);
  const int generation = ++wizardGeneration;
  afterAudioLoaded = [this, generation](bool shown) {
    if (generation != wizardGeneration)
      return;
    if (!shown || !hasAnalyzedProject()) {
      showWizardPage(wizard::Page::files, TR("wizard.voice_failed"));
      return;
    }
    wizardModel.existingProject = true;
    wizardOverlay->setVoiceName(wizardModel.voice.getFileName());
    wizardLinkBacking();
  };
  // A new project: a session of its own, whatever was open.
  sessionAdoption = SessionAdoption::fromProject;
  pendingSession.reset();
  loadAudioFile(wizardModel.voice);
}

void MainComponent::wizardLinkBacking() {
  auto *project = getProject();
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  if (project == nullptr || engine == nullptr) {
    closeWizard(false);
    return;
  }
  if (!wizardModel.hasBacking()) {
    // By its voice alone. Chosen so among the reference tracks: the session
    // names none of them.
    if (wizardModel.offersReferences && session.getInstrumentalId().isNotEmpty()) {
      session.setInstrumental({});
      refreshMixerPanel();
    }
    wizardAnalyse();
    return;
  }
  showWizardPage(wizard::Page::analysing);
  // One of the session's reference tracks was chosen: it is the one the
  // session names from here on.
  if (wizardModel.backingTrackId.isNotEmpty() && session.find(wizardModel.backingTrackId) != nullptr)
    session.setInstrumental(wizardModel.backingTrackId);
  // The tick on the files page is the user's word that the two start at the
  // same place; the session keeps it with the track.
  const auto markAligned = [this] {
    if (const auto *track = session.instrumental())
      if (!track->aligned) {
        session.find(track->id)->aligned = true;
        sessionMixer.setMuted(track->id, false); // given to the wizard to be heard with the voice
      }
    refreshMixerPanel();
  };
  const auto *linked = session.instrumental();
  if (linked != nullptr && linked->file == wizardModel.backing &&
      sessionMixer.status(linked->id) == SessionMixer::Status::ready) {
    markAligned();
    wizardAnalyse();
    return;
  }
  const int generation = ++wizardGeneration;
  const auto whenRead = [this, generation, markAligned](bool read) {
    if (generation != wizardGeneration)
      return;
    if (!read) {
      showWizardPage(wizard::Page::files, TR("dialog.backing_unreadable"));
      return;
    }
    markAligned();
    wizardAnalyse();
  };
  // The accompaniment is a reference track. One of the session's, chosen on
  // the files page, is read again if the engine does not have it. A file
  // chosen here becomes a new track, which the session then names - but
  // takes the place of the one it named when that one's file is not there.
  const bool chosenTrack = linked != nullptr && wizardModel.backingTrackId == linked->id;
  const bool takesItsPlace = linked != nullptr && wizardModel.backingTrackId.isEmpty() &&
                             (!linked->hasFile() ||
                              sessionMixer.status(linked->id) == SessionMixer::Status::missing);
  if (chosenTrack || takesItsPlace)
    sessionMixer.replaceReference(linked->id, wizardModel.backing, whenRead);
  else
    session.setInstrumental(sessionMixer.addReference(wizardModel.backing, whenRead));
  refreshMixerPanel();
}

void MainComponent::wizardAnalyse() {
  showWizardPage(wizard::Page::analysing);
  const int generation = ++wizardGeneration;
  const juce::File file = wizardModel.backing;
  juce::Component::SafePointer<MainComponent> safeThis(this);
  juce::Thread::launch([safeThis, file, generation]() {
    // The accompaniment as it is on disk, for its pitch classes: the engine
    // has it at the device's rate, and a song takes a second or two here.
    auto chroma = std::make_shared<keyfinder::Chroma>();
    if (file != juce::File{}) {
      juce::AudioFormatManager formats;
      formats.registerBasicFormats();
      std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
      if (reader != nullptr && reader->lengthInSamples > 0 && reader->sampleRate > 0.0) {
        juce::AudioBuffer<float> audio(juce::jlimit(1, 2, static_cast<int>(reader->numChannels)),
                                       static_cast<int>(reader->lengthInSamples));
        reader->read(&audio, 0, audio.getNumSamples(), 0, true, true);
        *chroma = keyfinder::analyse(audio, reader->sampleRate);
      }
    }
    juce::MessageManager::callAsync([safeThis, generation, chroma]() {
      if (safeThis != nullptr && generation == safeThis->wizardGeneration)
        safeThis->wizardShowKeys(*chroma);
    });
  });
}

void MainComponent::wizardShowKeys(const keyfinder::Chroma &chroma) {
  const auto *project = getProject();
  if (project == nullptr || wizardOverlay == nullptr) {
    closeWizard(false);
    return;
  }
  const auto notes = keyfinder::vocalNotes(*project);
  const auto found = keyfinder::find(notes, chroma.empty() ? nullptr : &chroma);
  if (found.stretches.empty()) {
    showWizardPage(wizard::Page::files, TR("wizard.nothing_found"));
    return;
  }
  wizardModel.setResult(found);
  // Confirmed before: that key and its changes are what is chosen to begin
  // with (the candidates are still this analysis's) - the song's, in
  // seconds, where there is a session; the project's own in the plug-in.
  const auto &songKey = session.getKey();
  if (!isPluginMode() && songKey.set && songKey.confirmed) {
    std::vector<wizard::Model::Span> spans{{0.0, songKey.root, songKey.mode}};
    for (const auto &change : songKey.changes)
      spans.push_back({change.seconds, change.root, change.mode});
    wizardModel.adopt(spans);
  } else if (project->isKeyConfirmed()) {
    std::vector<wizard::Model::Span> spans;
    for (const auto &stretch : keyflags::stretches(*project))
      if (stretch.root >= 0)
        spans.push_back({stretch.startSeconds, stretch.root, stretch.mode});
    wizardModel.adopt(spans);
  }

  // The scale is played in the octave the voice sings in.
  double weight = 0.0, sum = 0.0;
  for (const auto &note : notes) {
    weight += note.weight;
    sum += note.weight * note.pitch;
  }
  wizardAroundMidi = weight > 0.0 ? sum / weight : 64.0;

  auto &keys = wizardOverlay->keyPage();
  // With no accompaniment the voice is all there is to hear the scale over.
  keys.setVoiceToo(wizardVoiceToo || !found.hasBacking, found.hasBacking);
  keys.setScaleLevelDb(wizardScaleDb);
  keys.setSounding(-1, 0);
  wizardSounding = false;
  wizardEnterKeyCheck();
  showWizardPage(wizard::Page::keyCheck);
  wizardTick();
}

// ---------------------------------------------------------------------------
// The key check: what is heard

void MainComponent::wizardEnterKeyCheck() {
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  if (engine == nullptr || wizardKeyCheckActive)
    return;
  if (isPlaying)
    pause();
  wizardKeyCheckActive = true;
  // A stretch is heard through, wherever the project's loop is.
  engine->setLoopEnabled(false);
  wizardApplyMonitor();
}

void MainComponent::wizardLeaveKeyCheck() {
  if (!wizardKeyCheckActive)
    return;
  wizardKeyCheckActive = false;
  wizardSounding = false;
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  if (engine == nullptr)
    return;
  if (isPlaying)
    pause();
  engine->stopOverlay();
  // Back to what the session says of each track - its level, mute, solo -
  // and the project's loop.
  if (const auto *project = getProject())
    engine->setLoopEnabled(project->getLoopRange().enabled);
  sessionMixer.endAudition();
  sessionMixer.sync();
}

void MainComponent::wizardApplyMonitor() {
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  if (engine == nullptr || !wizardKeyCheckActive)
    return;
  // What the key was found from is what is heard: the accompaniment the
  // session names, alone of the reference tracks, whatever is muted or
  // soloed in the list; the voice with it or not.
  const auto *linked = session.instrumental();
  const bool hasBacking = wizardModel.getResult().hasBacking && linked != nullptr &&
                          sessionMixer.status(linked->id) == SessionMixer::Status::ready;
  sessionMixer.audition(hasBacking ? linked->id : juce::String(), !hasBacking || wizardVoiceToo);
}

void MainComponent::wizardPlayFrom(double seconds) {
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  if (engine == nullptr || getProject() == nullptr)
    return;
  wizardApplyMonitor();
  setPlayhead(seconds, false);
  isPlaying = true;
  toolbar.setPlaying(true);
  pianoRoll.setPlaybackActive(true);
  engine->play();
}

void MainComponent::wizardPlayStop() {
  if (!wizardKeyCheckActive)
    return;
  if (isPlaying) {
    pause(); // the scale ends with the transport
    return;
  }
  wizardPlayFrom(pianoRoll.getPlayheadTime());
}

void MainComponent::wizardAudition(int stretch, int root) {
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  const auto *project = getProject();
  const auto &stretches = wizardModel.getStretches();
  if (engine == nullptr || project == nullptr || !wizardKeyCheckActive || stretch < 0 ||
      stretch >= static_cast<int>(stretches.size()))
    return;
  const auto &span = stretches[static_cast<size_t>(stretch)];

  // Where the transport is, if the scale fits into this stretch from there;
  // otherwise a second before the stretch's first sung note.
  const double now = isPlaying ? engine->getPosition() : pianoRoll.getPlayheadTime();
  const bool carryOn = isPlaying && now >= span.startSeconds &&
                       now + kAuditionSeconds - kAuditionLeadSeconds <= span.endSeconds;
  double start = now;
  if (!carryOn && !(now >= span.startSeconds && now + kAuditionSeconds <= span.endSeconds)) {
    start = span.startSeconds;
    for (const auto &note : keyfinder::vocalNotes(*project))
      if (note.startSeconds >= span.startSeconds && note.startSeconds < span.endSeconds) {
        start = std::max(span.startSeconds, note.startSeconds - kAuditionBeforeVoice);
        break;
      }
    start = std::max(span.startSeconds, std::min(start, span.endSeconds - kAuditionSeconds));
  }

  const auto &found = wizardModel.getResult();
  const double tune = found.hasBacking ? found.tuneSemitones : found.vocalOffsetSemitones;
  // The scale of the mode this stretch is read in, from its tonic up to the octave.
  std::vector<int> degrees;
  for (int semitone = 0; semitone < 12; ++semitone)
    if (ScaleUtils::isPitchClassInScale(span.mode, semitone, 0))
      degrees.push_back(semitone);
  degrees.push_back(12);
  const auto tone = keyfinder::scaleTone(
      keyfinder::scaleRootNear(wizard::Model::tonicOf(root, span.mode), wizardAroundMidi), tune, kToneRate,
      keyfinder::kScalePeak, degrees);
  // Started for this: the song alone for a moment, then the scale.
  const int lead = carryOn ? 0 : static_cast<int>(kAuditionLeadSeconds * kToneRate);
  juce::AudioBuffer<float> sound(1, lead + tone.getNumSamples());
  sound.clear();
  sound.copyFrom(0, lead, tone, 0, 0, tone.getNumSamples());

  if (!carryOn)
    wizardPlayFrom(start);
  engine->setOverlayGainDb(wizardScaleDb);
  engine->playOverlay(sound, kToneRate);
  wizardSounding = true;
  wizardOverlay->keyPage().setSounding(stretch, root);
}

void MainComponent::wizardTick() {
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  if (engine == nullptr || wizardOverlay == nullptr || wizardModel.page != wizard::Page::keyCheck)
    return;
  auto &keys = wizardOverlay->keyPage();
  keys.setPlayback(isPlaying ? engine->getPosition() : pianoRoll.getPlayheadTime(), isPlaying);
  if (wizardSounding && !engine->isOverlayPlaying()) {
    wizardSounding = false;
    keys.setSounding(-1, 0);
  }
}

// ---------------------------------------------------------------------------
// The answer

void MainComponent::wizardConfirm() {
  auto *project = getProject();
  if (project == nullptr || wizardModel.getStretches().empty()) {
    closeWizard(false);
    return;
  }
  wizardLeaveKeyCheck();
  const auto before = KeyState::of(*project);
  const auto after = wizardModel.confirmed(*project);
  project->setKeyConfirmed(true);
  // The rows of the grid shaded by the scale (the panel's Grid switch), so
  // the key just confirmed - and each stretch's own - is seen at once.
  project->setScaleMode(after.useProjectKey ? after.projectMode : after.regionMode);
  parameterPanel.setProject(project);
  if (!(before == after)) {
    after.applyTo(*project);
    project->setModified(true);
    // The standalone: a step of the song's history (the session's key and
    // every lead's copy); the plug-in: of the project's.
    if (!isPluginMode())
      leadTracks.recordSongKeyStep(TR("wizard.confirm_key"));
    else if (undoManager)
      undoManager->addAction(
          std::make_unique<KeyChangeAction>(*project, before, after, TR("wizard.confirm_key")));
    refreshKeyDisplays();
    parameterPanel.updateGlobalSliders();
    pianoRoll.repaint();
    if (commandManager)
      commandManager->commandStatusChanged();
  }
  followSongKey(); // the session takes the key confirmed
  refreshKeyDisplays();
  pianoRoll.repaint();
  showWizardPage(wizard::Page::nextStep);
}

void MainComponent::refreshKeyDisplays() {
  auto *project = getProject();
  if (project == nullptr)
    return;
  pianoRoll.refreshScaleFromProject();
  toolbar.setProject(project); // its key label is read from the project
  refreshToolbarKey();
}

void MainComponent::refreshToolbarKey() {
  const auto *project = getProject();
  if (project == nullptr || project->getKeyChanges().empty()) {
    toolbar.setKeyStretch(0, 0);
    return;
  }
  // The change of key last passed where the playhead is on the recording.
  const int frame = keyflags::sourceFrameAtSeconds(project->getAudioData(),
                                                   std::max(0.0, pianoRoll.getCursorTime()));
  const auto &changes = project->getKeyChanges();
  int stretch = 0;
  while (stretch < static_cast<int>(changes.size()) &&
         changes[static_cast<size_t>(stretch)].sourceFrame <= frame)
    ++stretch;
  if (stretch > 0)
    toolbar.setKeyStretch(stretch, changes[static_cast<size_t>(stretch - 1)].root,
                          changes[static_cast<size_t>(stretch - 1)].mode);
  else
    toolbar.setKeyStretch(0, 0);
}
