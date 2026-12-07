// The welcome screen and the wizard (spec section 15, standalone only): what
// the window does when their buttons are pressed. The overlays themselves are
// in UI/Wizard; the wizard's state is wizard::Model.
//
//   welcome   free way: the screen goes. Guided way: the wizard, for a new
//             project. A project opened instead: the screen goes.
//   files     a new project's recordings are loaded and analysed as any other
//             (loadAudioFile), one lead each, in turn; its accompaniment a
//             reference track (SessionMixer) and marked aligned - the user's
//             tick;
//   analysing the accompaniment is read again, off the message thread, for
//             its pitch classes (keyfinder::analyse); with every lead's
//             notes they give the stretches and their two likeliest keys;
//   keyCheck  a key pressed is chosen and heard: the transport plays the
//             accompaniment from that stretch, the key's scale laid over it;
//   confirm   the project's key and its changes of key, one step of the
//             history (KeyChangeAction).

#include "../../Utils/UI/WindowSizing.h"
#include "../MainComponent.h"

#include "../../Audio/AccompanimentPick.h"
#include "../../Audio/KeyFinder/AccompanimentChroma.h"
#include "../../Audio/ReferenceAudio.h"
#include "../../Audio/KeyFinder/KeyFinder.h"
#include "../../Audio/KeyFinder/ScaleTone.h"
#include "../../Undo/KeyChangeAction.h"
#include "../../Undo/KeyFlagEdits.h"
#include "../../Utils/Localization.h"
#include "../../Utils/ScaleUtils.h"

#include <cstdlib>
#include <memory>
#include "../../Utils/AudioFileTypes.h"

namespace {
// The scale of a key that is heard (wizard::auditionStart for where from).
using wizard::kAuditionLeadSeconds;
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
    welcomeOverlay->onFreeMode = [this] { leaveWelcomeFree(); };
    welcomeOverlay->onWizard = [this] { showWizard(true); };
    welcomeOverlay->onOpenFile = [this] { openFile(); }; // the screen goes when a file is chosen
    welcomeOverlay->onOpenRecent = [this](const juce::File &file) { openRecentFile(file); };
    welcomeOverlay->onClearRecent = [this] { clearRecentFiles(); };
    welcomeOverlay->onUiScaleChanged = [this](int percent) { chooseUiScale(percent); };
    // The backdrop picked at the bottom, kept with the other preferences.
    welcomeOverlay->onBackdropChanged = [this](const juce::String &name) {
      if (settingsManager == nullptr)
        return;
      settingsManager->setWelcomeBackdrop(name);
      settingsManager->saveConfig();
    };
  }
  if (startScreenDrop != nullptr) // (back before the last one had gone)
    dropStartScreenMotion();
  if (settingsManager != nullptr)
    welcomeOverlay->setBackdrop(settingsManager->getWelcomeBackdrop());
  welcomeOverlay->setRecentFiles(recentFiles, settingsManager ? settingsManager->getRecentOpened()
                                                              : std::map<juce::String, juce::Time>{});
  welcomeOverlay->setUiScale(shownUiScalePercent());
  layOutStartScreen(*welcomeOverlay, welcomeOverlay->naturalCardSize());
  welcomeOverlay->setVisible(true);
  welcomeOverlay->toFront(true);
  welcomeOverlay->grabKeyboardFocus();
}

// The wizard's widest and tallest card (the key check with 3 stretches shown).
// The files page at its highest (WizardOverlay: 7 lines, with "tidy track
// names" over the buttons since 2026-11-28).
static const juce::Point<int> kWizardCardSize{MainComponent::kWizardCardWidth, MainComponent::kWizardCardHeight};

void MainComponent::layOutStartScreen(juce::Component &overlay, juce::Point<int> cardSize) {
  // The cards are drawn 1.3 times their own size whatever the window is, so
  // that the interface size alone decides how large they look (a card that
  // grew to fill the window came out the same at 150 % and 200 %). Smaller
  // only when the window cannot hold the card with a margin around it - and
  // below its own size too, in a window down to half the screen (the user,
  // 2026-12-02), rather than cut off.
  // The window grows to hold them when the interface size is changed on
  // them (WindowSizing::grownToHold).
  using WindowSizing::kStartScreenMargin;
  constexpr float kSmallestScale = 0.4f;
  constexpr float kMargin = kStartScreenMargin;
  const float scale = juce::jlimit(
      kSmallestScale, WindowSizing::kStartScreenScale,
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
  dropStartScreenMotion();
  hideWelcome();
  if (wizardIsShowing() || afterAudioLoaded != nullptr)
    closeWizard(false);
}

// ---------------------------------------------------------------------------
// The wizard: opening, closing, its files

void MainComponent::showWizard(bool fromWelcome) {
  if (isPluginMode() || isLoadingAudio.load() || wizardIsShowing())
    return;
  // From the welcome screen's card: the card opens into the wizard
  // (motion.md section 3). Reduce Motion: the screens cross-fade instead.
  const bool fromCard = fromWelcome && welcomeOverlay != nullptr && welcomeOverlay->isVisible() &&
                        getWidth() > 0 && getHeight() > 0;
  const bool still = motion::stillWanted()();
  juce::Image smallPicture, cleanPicture;
  if (fromCard && still)
    veilTheSizeChange();
  else if (fromCard && wizardMorph == nullptr)
    smallPicture = startScreenPicture(false);
  hideWelcome();
  if (smallPicture.isValid())
    cleanPicture = startScreenPicture(true);
  const auto *project = getProject();
  const bool existing = project != nullptr && hasAnalyzedProject();
  wizardModel = existing ? wizard::Model::forSession(session) : wizard::Model::fresh();
  wizardModel.tidyTrackNames = settingsManager == nullptr || settingsManager->getTidyTrackNames();
  wizardFromWelcome = fromWelcome;
  wizardVoiceSteps = 0;
  wizardStepAt = 0;

  if (wizardOverlay == nullptr) {
    wizardOverlay = std::make_unique<WizardOverlay>(wizardModel);
    addChildComponent(*wizardOverlay);
    wizardOverlay->onChooseVoice = [this](int index) { wizardChooseFile(index); };
    wizardOverlay->onChooseBacking = [this] { wizardChooseFile(-1); };
    wizardOverlay->onChooseFiles = [this] { wizardChooseFiles(); };
    wizardOverlay->onRowChoice = [this](int index, wizard::Model::RowChoice choice) {
      wizardRowChoice(index, choice);
    };
    wizardOverlay->onFileDropped = [this](const juce::File &file, int index) {
      wizardTakeFile(file, index);
    };
    wizardOverlay->onFilesDropped = [this](const juce::Array<juce::File> &files) { wizardTakeFiles(files); };
    wizardOverlay->onPreviewPlayStop = [this] { wizardPreviewPlayStop(); };
    wizardOverlay->onPreviewSeek = [this](double seconds) { wizardPreviewSeek(seconds); };
    wizardOverlay->previewIsPlaying = [this] { return wizardPreview != nullptr && wizardPreview->isPlaying(); };
    wizardOverlay->previewSeconds = [this] { return wizardPreview != nullptr ? wizardPreview->position() : 0.0; };
    wizardOverlay->onPreviewSync = [this] {
      if (wizardPreview != nullptr)
        wizardPreview->setFiles(wizardModel.previewFiles());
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
    wizardOverlay->onTidyNames = [this](bool tidy) {
      if (settingsManager != nullptr) {
        settingsManager->setTidyTrackNames(tidy);
        settingsManager->saveConfig();
      }
    };
    wizardOverlay->onAligned = [this](bool on) {
      wizardModel.aligned = on && wizardModel.hasBacking();
      wizardOverlay->refresh();
    };
    wizardOverlay->onStart = [this] { wizardStart(); };
    wizardOverlay->leadUnsaved = [this](int index) {
      return index >= 0 && static_cast<size_t>(index) < wizardExistingIds.size() &&
             leadTracks.isDirty(wizardExistingIds[static_cast<size_t>(index)]);
    };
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
      // That stretch in another mode on the same tonic; the other
      // stretches stay.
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
    keys.onConfirm = [this] { wizardConfirm(); };
  }
  wizardOverlay->clearDropped(); // a wizard of its own: nothing sorted yet

  if (existing)
    wizardNameVoices();
  // Confirmed before, and the engine has it: nothing to ask.
  const auto *linked = session.instrumental();
  if (wizardModel.nothingToAsk() && linked != nullptr && linked->file == wizardModel.backing &&
      sessionMixer.status(linked->id) == SessionMixer::Status::ready) {
    dropStartScreenMotion();
    wizardAnalyse();
    return;
  }
  showWizardPage(wizard::Page::files);
  if (fromCard && !still) {
    if (wizardMorph != nullptr) // closing into the card: turned round
      wizardMorph->runTo(1.0f, CardMorph::kOpenMs);
    else
      morphWizard(true, smallPicture, startScreenPicture(false), cleanPicture, CardMorph::kOpenMs);
  } else {
    dropStartScreenMotion();
  }
}

juce::Image MainComponent::startScreenPicture(bool clean) {
  // (Without the card in motion, if there is one.)
  juce::Array<juce::Component *> hidden;
  for (juce::Component *motion : {static_cast<juce::Component *>(wizardMorph.get()),
                                  static_cast<juce::Component *>(wizardSlide.get())})
    if (motion != nullptr && motion->isVisible()) {
      motion->setVisible(false);
      hidden.add(motion);
    }
  auto picture = createComponentSnapshot(getLocalBounds(), true,
                                         juce::Component::getApproximateScaleFactorForComponent(this));
  for (auto *motion : hidden)
    motion->setVisible(true);
  if (clean) {
    // The dim both screens lay over the window (wizardui::paintCard).
    juce::Graphics g(picture);
    g.fillAll(APP_COLOR_OVERLAY_DIM);
  }
  return picture;
}

void MainComponent::morphWizard(bool open, juce::Image small, juce::Image large, juce::Image clean, float ms) {
  dropStartScreenMotion();
  if (welcomeOverlay == nullptr || wizardOverlay == nullptr || !small.isValid() || !large.isValid() ||
      !clean.isValid())
    return;
  // Both overlays are laid out (one of them hidden): where each card is
  // drawn, in this component's points.
  const float smallScale = welcomeOverlay->getTransform().mat00;
  const float largeScale = wizardOverlay->getTransform().mat00;
  CardMorph::Ends ends;
  ends.clean = std::move(clean);
  ends.small = std::move(small);
  ends.large = std::move(large);
  ends.smallCard = getLocalArea(welcomeOverlay.get(),
                                wizardui::drawnBounds(welcomeOverlay->wizardCard()).reduced(1.0f));
  ends.largeCard = getLocalArea(wizardOverlay.get(), wizardOverlay->cardBounds().toFloat());
  ends.smallCorner = wizardui::kCorner * smallScale;
  ends.largeCorner = wizardui::kCorner * largeScale;
  ends.surface = wizardui::kCard();
  ends.shadow = APP_COLOR_OVERLAY_SHADOW;
  ends.shadowRadius = 24.0f * largeScale;
  ends.shadowOffset = 8.0f * largeScale;
  wizardMorph = std::make_unique<CardMorph>(std::move(ends), open ? 0.0f : 1.0f);
  wizardMorph->onDone = [this] {
    if (wizardMorph != nullptr) {
      removeChildComponent(wizardMorph.get());
      wizardMorph.reset();
    }
  };
  addAndMakeVisible(*wizardMorph);
  wizardMorph->setBounds(getLocalBounds());
  wizardMorph->runTo(open ? 1.0f : 0.0f, ms);
}

void MainComponent::dropStartScreenMotion() {
  if (wizardSlide != nullptr) {
    removeChildComponent(wizardSlide.get());
    wizardSlide.reset();
  }
  if (wizardMorph != nullptr) {
    removeChildComponent(wizardMorph.get());
    wizardMorph.reset();
  }
  if (startScreenDrop != nullptr) {
    removeChildComponent(startScreenDrop.get());
    startScreenDrop.reset();
  }
}

void MainComponent::leaveWelcomeFree() {
  if (welcomeOverlay == nullptr || !welcomeOverlay->isVisible())
    return;
  dropStartScreenMotion();
  dropCardOff(*welcomeOverlay, welcomeOverlay->cardBounds());
  hideWelcome();
}

void MainComponent::dropCardOff(juce::Component &overlay, juce::Rectangle<int> cardBounds) {
  if (getWidth() <= 0 || getHeight() <= 0)
    return;
  const float scale = overlay.getTransform().mat00;
  CardDrop::Picture what;
  what.screen = startScreenPicture(false);
  what.card = getLocalArea(&overlay, cardBounds.toFloat());
  what.corner = wizardui::kCorner * scale;
  what.fall = 40.0f * scale;
  what.dim = APP_COLOR_OVERLAY_DIM;
  what.shadow = APP_COLOR_OVERLAY_SHADOW;
  what.shadowRadius = 24.0f * scale;
  what.shadowOffset = 8.0f * scale;
  const bool still = motion::stillWanted()();
  // Esc (the same way out): shorter than a click (motion.md section 2 item 5).
  const float ms = still ? CardDrop::kStillMs
                         : juce::KeyPress::isKeyCurrentlyDown(juce::KeyPress::escapeKey) ? CardDrop::kKeyMs
                                                                                         : CardDrop::kMs;
  startScreenDrop = std::make_unique<CardDrop>(std::move(what), ms, still);
  startScreenDrop->onDone = [this] {
    if (startScreenDrop != nullptr) {
      removeChildComponent(startScreenDrop.get());
      startScreenDrop.reset();
    }
  };
  addAndMakeVisible(*startScreenDrop);
  startScreenDrop->setBounds(getLocalBounds());
  startScreenDrop->start();
}

void MainComponent::showWizardPage(wizard::Page page, const juce::String &message) {
  if (wizardOverlay == nullptr)
    return;
  // Another page of a wizard on the screen: turned, the next one coming
  // from the right, the one before from the left (motion.md section 3).
  // Reduce Motion: the pages cross-fade.
  const wizard::Page before = wizardModel.page;
  const bool turned = wizardIsShowing() && page != before && getWidth() > 0 && getHeight() > 0;
  const bool still = motion::stillWanted()();
  juce::Image oldPicture, cleanPicture;
  juce::Rectangle<float> oldCard;
  if (turned) {
    dropStartScreenMotion(); // (a picture of the page before is of no use now)
    if (still) {
      veilTheSizeChange();
    } else {
      oldPicture = startScreenPicture(false);
      oldCard = getLocalArea(wizardOverlay.get(), wizardOverlay->cardBounds().toFloat());
      wizardOverlay->setVisible(false);
      cleanPicture = startScreenPicture(true);
    }
  }
  wizardModel.page = page;
  if (page != wizard::Page::files) {
    wizardPreview.reset(); // what was heard on the files page stops
    if (!turned)
      dropStartScreenMotion(); // (its picture is of the files page)
  }
  wizardOverlay->setMessage(message);
  layOutStartScreen(*wizardOverlay, kWizardCardSize);
  wizardOverlay->setVisible(true);
  wizardOverlay->toFront(true);
  wizardOverlay->refresh();
  wizardOverlay->grabKeyboardFocus();
  if (!oldPicture.isValid())
    return;
  const float scale = wizardOverlay->getTransform().mat00;
  CardMorph::Ends ends;
  ends.small = std::move(oldPicture);
  ends.clean = std::move(cleanPicture);
  ends.large = startScreenPicture(false);
  ends.smallCard = oldCard;
  ends.largeCard = getLocalArea(wizardOverlay.get(), wizardOverlay->cardBounds().toFloat());
  ends.smallCorner = ends.largeCorner = wizardui::kCorner * scale;
  ends.surface = wizardui::kCard();
  ends.shadow = APP_COLOR_OVERLAY_SHADOW;
  ends.shadowRadius = 24.0f * scale;
  ends.shadowOffset = 8.0f * scale;
  ends.smallShadow = true;
  const bool forward = static_cast<int>(page) > static_cast<int>(before);
  ends.slide = (forward ? 1.0f : -1.0f) * CardMorph::kPageSlide * scale;
  wizardSlide = std::make_unique<CardMorph>(std::move(ends), 0.0f);
  wizardSlide->onDone = [this] {
    if (wizardSlide != nullptr) {
      removeChildComponent(wizardSlide.get());
      wizardSlide.reset();
    }
  };
  addAndMakeVisible(*wizardSlide);
  wizardSlide->setBounds(getLocalBounds());
  wizardSlide->runTo(1.0f, CardMorph::kPageMs);
}

void MainComponent::closeWizard(bool cancelled) {
  ++wizardGeneration; // what is on its way is for a wizard that is gone
  wizardNewProject = false; // (locators pending stay: the accompaniment may still be read)
  afterAudioLoaded = nullptr;
  wizardPreview.reset();
  wizardLeaveKeyCheck();
  if (wizardSlide != nullptr) { // a page turning: done at once
    removeChildComponent(wizardSlide.get());
    wizardSlide.reset();
  }
  // Cancelled before anything was opened: back to where it was started,
  // the wizard closing into the welcome screen's card (motion.md section 3).
  const bool backToWelcome = cancelled && wizardFromWelcome && !hasAnalyzedProject() && !isLoadingAudio.load();
  const bool intoCard = backToWelcome && wizardIsShowing() && getWidth() > 0 && getHeight() > 0;
  const bool still = motion::stillWanted()();
  juce::Image largePicture;
  if (intoCard && still)
    veilTheSizeChange();
  else if (intoCard && wizardMorph == nullptr)
    largePicture = startScreenPicture(false);
  if (!backToWelcome) {
    // Into the editor ("manual tuning", or nothing left to ask): the card
    // goes down and out as "free mode" does (motion.md section 3).
    const bool dropOff = wizardIsShowing();
    dropStartScreenMotion();
    if (dropOff)
      dropCardOff(*wizardOverlay, wizardOverlay->cardBounds());
    if (wizardOverlay != nullptr)
      wizardOverlay->setVisible(false);
    grabKeyboardFocus();
    return;
  }
  if (wizardOverlay != nullptr)
    wizardOverlay->setVisible(false);
  const auto cleanPicture = largePicture.isValid() ? startScreenPicture(true) : juce::Image();
  showWelcome();
  if (!intoCard || still) {
    dropStartScreenMotion();
    return;
  }
  // Esc: shorter than a click (motion.md section 2 item 5).
  const float ms = juce::KeyPress::isKeyCurrentlyDown(juce::KeyPress::escapeKey) ? CardMorph::kKeyMs
                                                                                 : CardMorph::kOpenMs;
  if (wizardMorph != nullptr) // still opening: turned round
    wizardMorph->runTo(0.0f, ms);
  else
    morphWizard(false, startScreenPicture(false), largePicture, cleanPicture, ms);
}

// The open project's leads with something in them, by name, for the files page.
void MainComponent::wizardNameVoices() {
  wizardModel.existingVoiceNames.clear();
  wizardModel.replacements.clear();
  wizardExistingIds.clear();
  for (const auto &[id, project] : leadTracks.projectsWithContent()) {
    wizardExistingIds.push_back(id);
    const auto *track = session.find(id);
    wizardModel.existingVoiceNames.push_back(
        track != nullptr && track->name.isNotEmpty() ? track->name : project->getFilePath().getFileName());
  }
}

std::vector<const Project *> MainComponent::wizardLeadProjects() const {
  std::vector<const Project *> projects;
  for (const auto &[id, project] : leadTracks.projectsWithContent())
    projects.push_back(project);
  if (projects.empty() && getProject() != nullptr)
    projects.push_back(getProject());
  return projects;
}

void MainComponent::wizardChooseFile(int voiceIndex) {
  if (fileChooser != nullptr)
    return;
  const bool forVoice = voiceIndex >= 0;
  // UI tests only: the files are named, so the choice runs without the
  // system's Open panel (which cannot be driven in the background).
  // Everything after the choice is the same. The leads' file: a line each.
  if (const char *named = std::getenv(forVoice ? "PITCHNET_WIZARD_VOICE_FILE"
                                               : "PITCHNET_WIZARD_BACKING_FILE")) {
    auto lines = juce::StringArray::fromLines(juce::String::fromUTF8(named));
    lines.removeEmptyStrings();
    const int line = forVoice ? voiceIndex : 0;
    if (line < lines.size())
      wizardTakeFile(juce::File(lines[line].trim()), voiceIndex);
    return;
  }
  // Beside another file, most likely.
  juce::File start = forVoice ? wizardModel.backing : wizardModel.voices.front();
  for (const auto &voice : wizardModel.voices)
    if (start == juce::File{})
      start = voice;
  if (start == juce::File{} && getProject() != nullptr)
    start = getProject()->getFilePath();
  fileChooser = std::make_unique<juce::FileChooser>(
      forVoice ? TR("dialog.select_audio") : TR("dialog.select_backing"),
      start == juce::File{} ? juce::File{} : start.getParentDirectory(),
      audiofiles::patterns());
  juce::Component::SafePointer<MainComponent> safeThis(this);
  fileChooser->launchAsync(
      juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
      [safeThis, voiceIndex](const juce::FileChooser &chooser) {
        if (safeThis == nullptr)
          return;
        const auto selected = chooser.getResult();
        safeThis->fileChooser.reset();
        safeThis->wizardTakeFile(selected, voiceIndex);
      });
}

void MainComponent::wizardTakeFile(const juce::File &file, int voiceIndex) {
  if (!file.existsAsFile() || wizardOverlay == nullptr ||
      wizardModel.page != wizard::Page::files)
    return;
  juce::String said;
  if (voiceIndex >= 0) {
    if (!wizardModel.existingProject) {
      wizardModel.setVoice(voiceIndex, file);
    } else {
      // An open project's lead, to be analysed anew: its edits go (said
      // under the files while it is so: WizardOverlay::leadUnsaved).
      wizardModel.replaceVoice(voiceIndex, file);
    }
    // An accompaniment chosen as a lead: said by its name at once, by its
    // sound once it is read.
    if (accompaniment::nameSaysAccompaniment(file.getFileNameWithoutExtension()))
      said = TR("wizard.voice_inst_name")
                 .replace("{row}", wizardOverlay->rowName(voiceIndex))
                 .replace("{file}", file.getFileName());
    wizardCheckFile(file, voiceIndex);
  } else {
    wizardModel.chooseBacking(file);
    // A voice chosen as the accompaniment: said by its name at once, by
    // its sound once it is read (in the background).
    if (accompaniment::nameSaysVoice(file.getFileNameWithoutExtension()))
      said = TR("wizard.backing_vocal_name").replace("{file}", file.getFileName());
    wizardCheckFile(file, -1);
  }
  // A file twice, or a lead's the accompaniment's: said at once (Start stays off).
  if (wizardModel.voicesClash())
    said = TR("wizard.same_file");
  wizardOverlay->setMessage(said);
  wizardOverlay->refresh();
}

// Files dropped (or chosen) at once on a new project's files page: with
// those already in the rows, each read in the background for when it is
// heard, then sorted for the singers (wizard::sortDropped) into the rows,
// said in a line under them for the user to correct.
void MainComponent::wizardTakeFiles(const juce::Array<juce::File> &files) {
  if (wizardOverlay == nullptr || wizardModel.page != wizard::Page::files || wizardModel.existingProject)
    return;
  juce::Array<juce::File> all;
  for (const auto &file : files)
    all.addIfNotAlreadyThere(file);
  const auto fromThisDrop = static_cast<size_t>(all.size()); // first: an accompaniment just dropped wins
  for (const auto &voice : wizardModel.voices)
    if (voice != juce::File{})
      all.addIfNotAlreadyThere(voice);
  if (wizardModel.hasBacking())
    all.addIfNotAlreadyThere(wizardModel.backing);
  const int check = ++wizardVoiceCheck; // a single file's check, on its way, is let go
  wizardOverlay->clearDropped(); // said again once these are sorted
  wizardOverlay->setMessage(TR("wizard.sorting").replace("{n}", juce::String(all.size())));
  juce::Component::SafePointer<MainComponent> safeThis(this);
  juce::Thread::launch([safeThis, all, check, fromThisDrop]() {
    std::vector<wizard::DroppedFile> measured;
    for (const auto &file : all)
      measured.push_back(wizard::measure(file));
    juce::MessageManager::callAsync([safeThis, measured, check, fromThisDrop]() {
      if (safeThis == nullptr || check != safeThis->wizardVoiceCheck || safeThis->wizardOverlay == nullptr ||
          safeThis->wizardModel.page != wizard::Page::files || safeThis->wizardModel.existingProject)
        return;
      auto &model = safeThis->wizardModel;
      const auto sorted = wizard::sortDropped(measured, fromThisDrop);
      for (size_t n = 0; n < sorted.voices.size(); ++n) {
        const auto &file = measured[static_cast<size_t>(sorted.voices[n])];
        LOG("wizard: dropped " + file.file.getFileName() + " quiet " + juce::String(100.0 * file.quiet, 1) +
            "% alone " + juce::String(100.0 * wizard::soloShare(measured, sorted.voices, sorted.voices[n]), 1) +
            "% singer " + juce::String(sorted.singers[n]) +
            (sorted.roles[n] == wizard::VoiceRole::lead      ? " lead"
             : sorted.roles[n] == wizard::VoiceRole::dubbing ? " dubbing"
                                                             : " harmony"));
      }
      model.takeSorted(measured, sorted);
      // What the rows are is said under them from here, as they change
      // (WizardOverlay::filesNote); a file twice is said over it.
      juce::Array<juce::File> leftOut;
      for (const int i : sorted.leftOut)
        leftOut.add(measured[static_cast<size_t>(i)].file);
      safeThis->wizardOverlay->setDropped(leftOut);
      safeThis->wizardOverlay->setMessage(model.voicesClash() ? TR("wizard.same_file") : juce::String());
      safeThis->wizardOverlay->refresh();
    });
  });
}

// A row's menu: lead or harmony, whose (a new singer), another row, none.
void MainComponent::wizardRowChoice(int index, wizard::Model::RowChoice choice) {
  if (wizardOverlay == nullptr || !wizardModel.applyRowChoice(index, choice))
    return;
  wizardOverlay->setMessage(wizardModel.voicesClash() ? TR("wizard.same_file") : juce::String());
  wizardOverlay->refresh();
}

// The box's "Choose files…": several at once, sorted as if dropped.
void MainComponent::wizardChooseFiles() {
  if (fileChooser != nullptr)
    return;
  // UI tests only: the files are named (a line each), as for "Choose…".
  if (const char *named = std::getenv("PITCHNET_WIZARD_VOICE_FILE")) {
    juce::Array<juce::File> chosen;
    for (const auto &line : juce::StringArray::fromLines(juce::String::fromUTF8(named)))
      if (line.trim().isNotEmpty())
        chosen.add(juce::File(line.trim()));
    wizardTakeFiles(chosen);
    return;
  }
  juce::File start = wizardModel.backing;
  for (const auto &voice : wizardModel.voices)
    if (start == juce::File{})
      start = voice;
  fileChooser = std::make_unique<juce::FileChooser>(
      TR("dialog.select_audio"), start == juce::File{} ? juce::File{} : start.getParentDirectory(),
      audiofiles::patterns());
  juce::Component::SafePointer<MainComponent> safeThis(this);
  fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles |
                               juce::FileBrowserComponent::canSelectMultipleItems,
                           [safeThis](const juce::FileChooser &chooser) {
                             if (safeThis == nullptr)
                               return;
                             const auto chosen = chooser.getResults();
                             safeThis->fileChooser.reset();
                             if (!chosen.isEmpty())
                               safeThis->wizardTakeFiles(chosen);
                           });
}

// A new project's files heard together (the user, 2026-11-28: to be sure
// they start together): ▶／■ and the bar of the song's waveform. Played
// from disk beside the engine (StemPreview), made at the first ▶.
void MainComponent::wizardPreviewPlayStop() {
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  if (wizardOverlay == nullptr || engine == nullptr || wizardModel.page != wizard::Page::files ||
      wizardModel.existingProject)
    return;
  if (wizardPreview == nullptr)
    wizardPreview = std::make_unique<StemPreview>(&engine->getDeviceManager());
  wizardPreview->setFiles(wizardModel.previewFiles());
  if (wizardPreview->isPlaying()) {
    wizardPreview->stop();
    LOG("wizard preview: stop at " + juce::String(wizardPreview->position(), 2) + " s");
  } else {
    wizardPreview->play();
    LOG("wizard preview: play " + juce::String(wizardPreview->fileCount()) + " files from " +
        juce::String(wizardPreview->position(), 2) + " s of " + juce::String(wizardPreview->length(), 2));
  }
  wizardOverlay->refresh();
}

void MainComponent::wizardPreviewSeek(double seconds) {
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  if (wizardOverlay == nullptr || engine == nullptr || wizardModel.page != wizard::Page::files ||
      wizardModel.existingProject)
    return;
  if (wizardPreview == nullptr)
    wizardPreview = std::make_unique<StemPreview>(&engine->getDeviceManager());
  wizardPreview->setFiles(wizardModel.previewFiles());
  wizardPreview->seek(seconds);
  LOG("wizard preview: from " + juce::String(wizardPreview->position(), 2) + " s");
}

// The file just chosen, read in the background: an accompaniment quiet too
// often for one (`voiceIndex` -1), or a lead too seldom (accompaniment::quietShare).
void MainComponent::wizardCheckFile(const juce::File &file, int voiceIndex) {
  const int check = ++wizardVoiceCheck;
  juce::Component::SafePointer<MainComponent> safeThis(this);
  juce::Thread::launch([safeThis, file, check, voiceIndex]() {
    const auto read = referenceaudio::read(file, 0);
    auto peaks = read.ok() ? referenceaudio::peaksOf(read.audio, read.rate) : std::vector<float>{};
    const double quiet = read.ok() ? accompaniment::quietShare(peaks, referenceaudio::kPeaksPerSecond) : 0.0;
    juce::MessageManager::callAsync([safeThis, file, check, quiet, voiceIndex, peaks = std::move(peaks)]() mutable {
      if (safeThis == nullptr || safeThis->wizardOverlay == nullptr || safeThis->wizardModel.page != wizard::Page::files)
        return;
      // Its peaks for the page's waveform, whatever was chosen since.
      safeThis->wizardModel.keepPeaks(file, std::move(peaks));
      safeThis->wizardOverlay->refresh();
      if (check != safeThis->wizardVoiceCheck)
        return;
      auto &model = safeThis->wizardModel;
      // Still where it was chosen for.
      const auto i = static_cast<size_t>(voiceIndex);
      const bool stillThere =
          voiceIndex < 0 ? model.backing == file
          : model.existingProject ? i < model.replacements.size() && model.replacements[i] == file
                                  : i < model.voices.size() && model.voices[i] == file;
      if (!stillThere || model.voicesClash())
        return;
      LOG("wizard: " + juce::String(voiceIndex < 0 ? "accompaniment" : "lead " + juce::String(voiceIndex + 1)) +
          " quiet " + juce::String(100.0 * quiet, 1) + "% of the time");
      if (voiceIndex < 0 && quiet > accompaniment::kVoiceQuietShare)
        safeThis->wizardOverlay->setMessage(
            TR("wizard.backing_vocal_sound").replace("{pct}", juce::String(juce::roundToInt(100.0 * quiet))));
      else if (voiceIndex >= 0 && quiet <= accompaniment::kVoiceQuietShare)
        safeThis->wizardOverlay->setMessage(
            TR("wizard.voice_inst_sound")
                .replace("{row}", safeThis->wizardOverlay->rowName(voiceIndex))
                .replace("{pct}", juce::String(100.0 * quiet, 1)));
    });
  });
}

// ---------------------------------------------------------------------------
// From the files to the keys

void MainComponent::wizardStart() {
  if (!wizardModel.canAnalyse() || isLoadingAudio.load())
    return;
  if (wizardModel.existingProject) {
    if (wizardModel.voicesClash()) {
      showWizardPage(wizard::Page::files, TR("wizard.same_file"));
      return;
    }
    // An open project's leads given another recording: those analysed into
    // their own lead first, in turn, then on as ever.
    if (wizardModel.replacesAny()) {
      wizardVoiceIds = wizardExistingIds;
      wizardLoads.clear();
      wizardCreatedIds.clear();
      wizardLoadsDoneBefore = 0;
      for (size_t i = 0; i < wizardModel.replacements.size() && i < wizardExistingIds.size(); ++i)
        if (wizardModel.replacements[i] != juce::File{})
          wizardLoads.push_back({wizardExistingIds[i], wizardModel.replacements[i]});
      wizardModel.replacements.clear();
      wizardVoiceSteps = static_cast<int>(wizardLoads.size());
      wizardStepAt = 0;
      showWizardPage(wizard::Page::analysing);
      wizardShowProgress(0.0);
      wizardLoadVoice(0, ++wizardGeneration);
      return;
    }
    wizardTrackNames.clear(); // an open project's leads keep naming as ever
    wizardTidyBacking = false;
    wizardNewProject = false;
    wizardLinkBacking();
    return;
  }
  if (wizardModel.voicesClash()) {
    showWizardPage(wizard::Page::files, TR("wizard.same_file"));
    return;
  }
  // The first recording is loaded and analysed as one opened from the menu;
  // its progress is shown on the wizard's analysing page (one bar to the
  // key), and the wizard goes on when the project shows.
  wizardVoiceSteps = wizardModel.voiceCount();
  wizardStepAt = 0;
  showWizardPage(wizard::Page::analysing);
  wizardShowProgress(0.0);
  const int generation = ++wizardGeneration;
  afterAudioLoaded = [this, generation](bool shown) {
    if (generation != wizardGeneration)
      return;
    analysisProgressPopup.setTitle({});
    if (!shown || !hasAnalyzedProject()) {
      showWizardPage(wizard::Page::files, TR("wizard.voice_failed"));
      return;
    }
    // The other leads: in place at once (seen in the list), then each
    // recording into its own, in turn.
    wizardVoiceIds = {leadTracks.activeId()};
    wizardLoads.clear();
    wizardCreatedIds.clear();
    wizardLoadsDoneBefore = 1; // the first, read already
    // Named tidied (Lead_rei: the files page's switch) or as their files.
    std::vector<juce::String> names;
    for (const auto &voice : wizardModel.voices)
      names.push_back(voice.getFileNameWithoutExtension());
    if (wizardModel.tidyTrackNames)
      names = wizard::tidyNames(wizardModel);
    wizardTidyBacking = wizardModel.tidyTrackNames;
    wizardTrackNames.clear();
    wizardTrackNames[leadTracks.activeId()] = names.front();
    if (auto *first = session.find(leadTracks.activeId()))
      first->name = names.front();
    for (size_t i = 1; i < wizardModel.voices.size(); ++i) {
      // Part of how the new project begins: no step to undo.
      const auto id = leadTracks.addLead();
      wizardTrackNames[id] = names[i];
      if (auto *track = session.find(id))
        track->name = names[i];
      wizardVoiceIds.push_back(id);
      wizardCreatedIds.push_back(id);
      wizardLoads.push_back({id, wizardModel.voices[i]});
    }
    refreshMixerPanel();
    wizardLoadVoice(0, generation);
  };
  // A new project: a session of its own, whatever was open.
  sessionAdoption = SessionAdoption::fromProject;
  pendingSession.reset();
  wizardNewProject = true;
  loadAudioFile(wizardModel.voices.front());
  if (wizardModel.voiceCount() > 1)
    analysisProgressPopup.setTitle(TR("wizard.analysing_voice_n")
                                       .replace("{n}", "1")
                                       .replace("{total}", juce::String(wizardModel.voiceCount())));
}

// The leads still to be read (wizardLoads: a new project's second lead on,
// or an open project's leads given another recording), each analysed into
// its own lead in turn; after the last, back to the first lead and on to
// the accompaniment. One that fails or is cancelled stops it: the files
// page again, for the leads analysed so far; those a new project added and
// never reached are taken away.
void MainComponent::wizardLoadVoice(size_t index, int generation) {
  if (generation != wizardGeneration)
    return;
  if (index >= wizardLoads.size()) {
    if (!wizardVoiceIds.empty() && session.find(wizardVoiceIds.front()) != nullptr &&
        wizardVoiceIds.front() != leadTracks.activeId())
      leadTracks.activate(wizardVoiceIds.front());
    wizardModel.existingProject = true;
    wizardNameVoices();
    LOG("wizard: leads read - the session has " + juce::String(session.editableCount()) + " leads: " +
        juce::StringArray(wizardModel.existingVoiceNames.data(), static_cast<int>(wizardModel.existingVoiceNames.size()))
            .joinIntoString(", "));
    refreshMixerPanel();
    wizardLinkBacking();
    return;
  }
  const auto [id, file] = wizardLoads[index];
  wizardStepAt = static_cast<int>(index) + wizardLoadsDoneBefore;
  wizardShowProgress(0.0);
  if (id != leadTracks.activeId())
    leadTracks.activate(id);
  const int shownBefore = shownProjects;
  const int total = static_cast<int>(wizardLoads.size()) + wizardLoadsDoneBefore;
  afterAudioLoaded = [this, generation, index, shownBefore](bool shown) {
    if (generation != wizardGeneration)
      return;
    analysisProgressPopup.setTitle({});
    const auto *project = getProject();
    if (!shown || shownProjects == shownBefore || project == nullptr || !sessionsave::hasContent(*project)) {
      // Stopped here: the leads this wizard added and did not reach go, the first is shown.
      for (size_t i = index; i < wizardLoads.size(); ++i)
        if (std::find(wizardCreatedIds.begin(), wizardCreatedIds.end(), wizardLoads[i].first) !=
                wizardCreatedIds.end() &&
            session.find(wizardLoads[i].first) != nullptr && session.editableCount() > 1 &&
            leadTracks.projectOf(wizardLoads[i].first) == nullptr)
          leadTracks.remove(wizardLoads[i].first);
      if (!wizardVoiceIds.empty() && session.find(wizardVoiceIds.front()) != nullptr &&
          wizardVoiceIds.front() != leadTracks.activeId())
        leadTracks.activate(wizardVoiceIds.front());
      sessionAdoption = SessionAdoption::fromProject;
      wizardModel.existingProject = true;
      wizardNameVoices();
      refreshMixerPanel();
      showWizardPage(wizard::Page::files,
                     TR("wizard.voice_failed_n")
                         .replace("{n}", juce::String(static_cast<int>(index) + 1 + wizardLoadsDoneBefore)));
      return;
    }
    sessionAdoption = SessionAdoption::fromProject;
    wizardLoadVoice(index + 1, generation);
  };
  sessionAdoption = SessionAdoption::keep;
  LOG("wizard: lead " + juce::String(static_cast<int>(index) + 1 + wizardLoadsDoneBefore) + " " +
      file.getFullPathName());
  if (auto *track = session.find(id))
    track->name = wizardTrackNames.count(id) > 0 ? wizardTrackNames[id] : file.getFileNameWithoutExtension();
  loadAudioFile(file);
  if (total > 1)
    analysisProgressPopup.setTitle(
        TR("wizard.analysing_voice_n")
            .replace("{n}", juce::String(static_cast<int>(index) + 1 + wizardLoadsDoneBefore))
            .replace("{total}", juce::String(total)));
}

bool MainComponent::wizardDrivesProgress() const {
  return wizardIsShowing() && wizardModel.page == wizard::Page::analysing;
}

void MainComponent::wizardShowProgress(double withinStep) {
  if (wizardOverlay == nullptr)
    return;
  const int steps = wizardVoiceSteps + 1;
  const int at = juce::jlimit(0, wizardVoiceSteps, wizardStepAt);
  const auto step = at < wizardVoiceSteps ? TR("wizard.analysing_voice_n")
                                                .replace("{n}", juce::String(at + 1))
                                                .replace("{total}", juce::String(wizardVoiceSteps))
                                          : TR("wizard.analysing");
  wizardOverlay->setProgress(step, (at + juce::jlimit(0.0, 1.0, withinStep)) / steps);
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
  wizardStepAt = wizardVoiceSteps;
  wizardShowProgress(0.0);
  // One of the session's reference tracks was chosen: it is the one the
  // session names from here on.
  if (wizardModel.backingTrackId.isNotEmpty() && session.find(wizardModel.backingTrackId) != nullptr &&
      session.getInstrumentalId() != wizardModel.backingTrackId)
    session.setAccompaniment(wizardModel.backingTrackId);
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
  else {
    const auto id = sessionMixer.addReference(wizardModel.backing, whenRead);
    session.setAccompaniment(id);
    if (auto *track = session.find(id); track != nullptr && wizardTidyBacking)
      track->name = wizard::tidyAccompanimentName();
  }
  wizardTidyBacking = false;
  refreshMixerPanel();
}

void MainComponent::wizardAnalyse() {
  showWizardPage(wizard::Page::analysing);
  wizardStepAt = wizardVoiceSteps; // the last step: the accompaniment and the key
  wizardShowProgress(0.0);
  const int generation = ++wizardGeneration;
  const juce::File file = wizardModel.backing;
  juce::Component::SafePointer<MainComponent> safeThis(this);
  juce::Thread::launch([safeThis, file, generation]() {
    const auto tell = [safeThis, generation](double fraction) {
      juce::MessageManager::callAsync([safeThis, generation, fraction] {
        if (safeThis != nullptr && generation == safeThis->wizardGeneration)
          safeThis->wizardShowProgress(fraction);
      });
    };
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
        tell(0.1); // (read)
        *chroma = keyfinder::analyse(audio, reader->sampleRate,
                                     [&tell](double fraction) { tell(0.1 + 0.9 * fraction); });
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
  // Every lead's notes: the song's key is what all of them sing (each
  // singer's own offset taken out; keyfinder::vocalNotes). One lead: as before.
  const auto leads = isPluginMode() ? std::vector<const Project *>{project} : wizardLeadProjects();
  const auto notes = keyfinder::vocalNotes(leads);
  const auto found = keyfinder::find(leads, chroma.empty() ? nullptr : &chroma);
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
  // Analysed: a new project's locators are its accompaniment's.
  wizardLocatorsPending = wizardNewProject;
  wizardNewProject = false;
  wizardApplyLocators();
}

void MainComponent::wizardApplyLocators() {
  auto *project = getProject();
  const auto *band = session.instrumental();
  if (band == nullptr)
    wizardLocatorsPending = false; // none chosen: nothing to wait for
  if (!wizardLocatorsPending || project == nullptr || sessionMixer.status(band->id) != SessionMixer::Status::ready)
    return;
  wizardLocatorsPending = false;
  const auto span = wizard::Model::locatorsFor(true, band->samples, band->sampleRate);
  if (!span)
    return;
  const bool cycle = project->getLoopRange().enabled;
  project->setLoopRange(span->first, span->second);
  project->setLoopEnabled(cycle); // the cycle as it was
  leadTracks.syncLocatorsFromCanvas();
  if (pianoRoll.onLoopRangeChanged)
    pianoRoll.onLoopRangeChanged(project->getLoopRange());
  refreshToolbarLocators();
  pianoRoll.repaint();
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

  // Playing inside the stretch with room for the scale: where it is;
  // otherwise a second before the stretch's first sung note.
  const double now = isPlaying ? engine->getPosition() : pianoRoll.getPlayheadTime();
  std::optional<double> firstSung;
  const auto leads = isPluginMode() ? std::vector<const Project *>{project} : wizardLeadProjects();
  for (const auto &note : keyfinder::vocalNotes(leads))
    if (note.startSeconds >= span.startSeconds && note.startSeconds < span.endSeconds) {
      firstSung = note.startSeconds;
      break;
    }
  const auto from = wizard::auditionStart(isPlaying, now, span, firstSung);
  const bool carryOn = from.carryOn;
  const double start = from.seconds;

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

// ---------------------------------------------------------------------------
// UI tests only (PITCHNET_WIZARD_SCRIPT)

void MainComponent::runWizardScript() {
  static const auto path = juce::SystemStats::getEnvironmentVariable("PITCHNET_WIZARD_SCRIPT", {});
  if (path.isEmpty() || isPluginMode())
    return;
  const juce::File script(path);
  auto lines = juce::StringArray::fromLines(script.loadFileAsString());
  lines.trim();
  lines.removeEmptyStrings();
  // "open": the wizard opened as from the welcome screen.
  if (!lines.isEmpty() && lines[0] == "open" && !wizardIsShowing() && !isLoadingAudio.load()) {
    lines.remove(0);
    script.replaceWithText(lines.joinIntoString("\n"));
    LOG("wizard script: open");
    showWizard(true);
    return;
  }
  if (lines.isEmpty() || wizardOverlay == nullptr || !wizardOverlay->isVisible() || isLoadingAudio.load() ||
      fileChooser != nullptr || juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0)
    return;
  // "wait <seconds>": the next line after that long (a drop's sorting).
  static double resumeAt = 0.0;
  if (juce::Time::getMillisecondCounterHiRes() < resumeAt)
    return;
  const auto line = lines[0];
  // "confirm" is the key check's: it waits for it.
  if (line == "confirm" && wizardModel.page != wizard::Page::keyCheck)
    return;
  lines.remove(0);
  script.replaceWithText(lines.joinIntoString("\n"));
  const auto word = line.upToFirstOccurrenceOf(" ", false, false);
  const int number = line.fromFirstOccurrenceOf(" ", false, false).getIntValue();
  LOG("wizard script: " + line);
  auto &overlay = *wizardOverlay;
  if (word == "choosefiles" && overlay.onChooseFiles)
    overlay.onChooseFiles();
  else if (word == "preview" && overlay.onPreviewPlayStop)
    overlay.onPreviewPlayStop();
  else if (word == "seek" && overlay.onPreviewSeek)
    overlay.onPreviewSeek(line.fromFirstOccurrenceOf(" ", false, false).getDoubleValue());
  else if (word == "row" && overlay.onRowChoice) {
    // "row <n> lead|harmony|addlead|addharmony|remove|newsinger|singer <k>" (1-based):
    // what the row's menu would choose.
    const auto words = juce::StringArray::fromTokens(line, " ", "");
    using Kind = wizard::Model::RowChoice::Kind;
    const auto what = words[2];
    wizard::Model::RowChoice choice{what == "harmony" ? Kind::harmony
                                    : what == "addlead" ? Kind::addLead
                                    : what == "addharmony" ? Kind::addHarmony
                                    : what == "remove" ? Kind::remove
                                    : what == "singer" ? Kind::singer
                                    : what == "newsinger" ? Kind::newSinger
                                                       : Kind::lead,
                                    words[3].getIntValue() - 1};
    wizardRowChoice(number - 1, choice);
  }
  else if (word == "choose" && overlay.onChooseVoice)
    overlay.onChooseVoice(number - 1);
  else if (word == "backing" && overlay.onChooseBacking)
    overlay.onChooseBacking();
  else if (word == "drop") {
    // Every file of PITCHNET_WIZARD_VOICE_FILE dropped at once; "drop <path>": that one.
    juce::Array<juce::File> dropped;
    if (const auto one = line.fromFirstOccurrenceOf(" ", false, false).trim(); one.isNotEmpty())
      dropped.add(juce::File(one));
    else
      for (const auto &name : juce::StringArray::fromLines(juce::SystemStats::getEnvironmentVariable("PITCHNET_WIZARD_VOICE_FILE", {})))
        if (name.trim().isNotEmpty())
          dropped.add(juce::File(name.trim()));
    overlay.takeDroppedFiles(dropped, {});
  }
  else if (word == "aligned" && overlay.onAligned)
    overlay.onAligned(true);
  else if (word == "start" && overlay.onStart)
    overlay.onStart();
  else if (word == "wait")
    resumeAt = juce::Time::getMillisecondCounterHiRes() +
               1000.0 * line.fromFirstOccurrenceOf(" ", false, false).getDoubleValue();
  else if (word == "confirm" && overlay.keyPage().onConfirm)
    overlay.keyPage().onConfirm();
  else if (word == "manual" && overlay.onManual)
    overlay.onManual();
  else if (word == "cancel" && overlay.onCancel)
    overlay.onCancel();
}
