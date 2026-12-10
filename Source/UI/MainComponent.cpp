#include "../Audio/SourceAudio.h"
#include "../Audio/AuditionShape.h"
#include "../Audio/TailPad.h"
#include "MainComponent.h"
#include "../Utils/EditClock.h"
#include "../Models/BarOne.h"
#include "PianoRoll/VisualWaveformEnvelope.h"
#include "PianoRoll/States/SelectHandler.h"
#include "PianoRoll/LayerStrip.h"
#include "GpuDeviceList.h"
#include "Main/ExportHelper.h"
#include "Main/MacMenuIconHelper.h"
#include "Polyphonic/PolyLab.h"
#include "Components/DarkLookAndFeel.h"
#include "../Audio/RealtimePitchProcessor.h"
#include "../Audio/IO/MidiExporter.h"
#include "../Models/ProjectSerializer.h"
#include "../Models/SessionSerializer.h"
#include "../Models/ProjectTimelineOffset.h"
#include "../Utils/AppLogger.h"
#include "../Utils/AudioFileTypes.h"
#include "../Utils/Constants.h"
#include "../Utils/UI/Theme.h"
#include "../Utils/Localization.h"
#include "../Utils/OnnxRuntime.h"
#include "../Utils/OnnxRuntimeLoader.h"
#include "../Utils/PlatformPaths.h"
#include "Main/SharedControls.h"
#include "Main/WindowTitle.h"
#include "../Utils/PlatformUtils.h"
#include "../Utils/Requantize.h"
#include "../Utils/SHA256Utils.h"
#include "../Utils/UI/WindowSizing.h"
#include "../Utils/UI/UiScale.h"
#include "BinaryData.h"
#include <cstdlib>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <iostream>
#include <limits>
#include <optional>
#include <thread>

namespace
{
class EditorTooltipWindow final : public juce::TooltipWindow
{
public:
  juce::String getTipFor(juce::Component &component) override
  {
    for (auto *ancestor = &component; ancestor != nullptr;
         ancestor = ancestor->getParentComponent())
      if (dynamic_cast<MainComponent *>(ancestor) != nullptr)
        return juce::TooltipWindow::getTipFor(component);

    return {};
  }

  float getDesktopScaleFactor() const override
  {
    return DarkLookAndFeel::tooltipWindowScale(
        juce::JUCEApplicationBase::isStandaloneApp(),
        juce::Desktop::getInstance().getGlobalScaleFactor(),
        juce::TooltipWindow::getDesktopScaleFactor());
  }
};

std::shared_ptr<juce::TooltipWindow> getEditorTooltipWindow()
{
  // Share one native window across plugin instances in the host process.
  static std::weak_ptr<juce::TooltipWindow> sharedWindow;
  auto window = sharedWindow.lock();
  if (window == nullptr)
  {
    window = std::make_shared<EditorTooltipWindow>();
    window->setLookAndFeel(&DarkLookAndFeel::getInstance());
    sharedWindow = window;
  }
  return window;
}

constexpr float updateSubtitleFontSize = 14.0f;
constexpr float aboutNoticesFontSize = 12.0f;
juce::Colour updateLogScrollbarTrack() { return theme::grey(0xFF0D0B0Bu); }
juce::Colour updateLogScrollbarThumb() { return theme::grey(0xFF565656u); }

struct UpdateInfo
{
  juce::String version;
  juce::String releaseNotes;
};

juce::String normalizeVersionString(juce::String version)
{
  version = version.trim();
  if (version.startsWithIgnoreCase("v"))
    version = version.substring(1);
  return version;
}

juce::String getCurrentApplicationVersion()
{
#if defined(JUCE_APPLICATION_VERSION_STRING)
  return JUCE_APPLICATION_VERSION_STRING;
#elif defined(JucePlugin_VersionString)
  return JucePlugin_VersionString;
#else
  return "0.8.1";
#endif
}

std::array<int, 4> parseVersionParts(const juce::String &version)
{
  std::array<int, 4> parts{};
  juce::StringArray tokens;
  tokens.addTokens(normalizeVersionString(version), ".", "");

  for (int i = 0; i < juce::jmin(tokens.size(), static_cast<int>(parts.size())); ++i)
    parts[static_cast<size_t>(i)] = tokens[i].getIntValue();

  return parts;
}

int compareVersions(const juce::String &lhs, const juce::String &rhs)
{
  const auto left = parseVersionParts(lhs);
  const auto right = parseVersionParts(rhs);

  for (size_t i = 0; i < left.size(); ++i)
  {
    if (left[i] < right[i])
      return -1;
    if (left[i] > right[i])
      return 1;
  }

  return 0;
}

std::optional<UpdateInfo> fetchLatestUpdateInfo(juce::WebInputStream &request)
{
  if (!request.connect(nullptr))
    return std::nullopt;

  const auto response = request.readEntireStreamAsString();
  auto parsed = juce::JSON::parse(response);
  auto data = parsed.getProperty("data", {});

  if (!data.isArray())
    return std::nullopt;

  for (const auto &product : *data.getArray())
  {
    if (product.getProperty("appId", "").toString() != "PitchNet")
      continue;

    const auto latestVersion =
        normalizeVersionString(product.getProperty("version", "").toString());

    if (latestVersion.isEmpty() ||
        compareVersions(latestVersion, getCurrentApplicationVersion()) <= 0)
      return std::nullopt;

    UpdateInfo info;
    info.version = latestVersion;
    info.releaseNotes = product.getProperty("log", "").toString();
    return info;
  }

  return std::nullopt;
}

void styleUpdateButton(juce::TextButton &button)
{
  button.setLookAndFeel(&DarkLookAndFeel::getInstance());
  button.setColour(juce::TextButton::buttonColourId, theme::grey(0xFF5B5B5Bu));
  button.setColour(juce::TextButton::buttonOnColourId, theme::grey(0xFF3E3E3Eu));
  button.setColour(juce::TextButton::textColourOffId, theme::grey(0xFFEFEFEFu));
  button.setColour(juce::TextButton::textColourOnId, theme::grey(0xFFEFEFEFu));
  button.setMouseCursor(juce::MouseCursor::PointingHandCursor);
}

// Match the analysis overlay: dimmed editor and a compact, rounded grey card.
class UnsavedProjectPopup final : public juce::Component,
                                  private juce::ComponentListener
{
public:
  explicit UnsavedProjectPopup(juce::Component &parent)
      : owner(&parent), saveButton(TR("dialog.save")),
        discardButton(TR("dialog.dont_save")), cancelButton(TR("dialog.cancel"))
  {
    setWantsKeyboardFocus(true);
    for (auto *button : {&saveButton, &discardButton, &cancelButton})
    {
      styleUpdateButton(*button);
      addAndMakeVisible(*button);
    }
    saveButton.onClick = [this] { exitModalState(1); };
    discardButton.onClick = [this] { exitModalState(2); };
    cancelButton.onClick = [this] { exitModalState(0); };
    parent.addAndMakeVisible(this);
    setBounds(parent.getLocalBounds());
    parent.addComponentListener(this);
    toFront(false);
  }

  ~UnsavedProjectPopup() override
  {
    if (owner != nullptr)
      owner->removeComponentListener(this);
    for (auto *button : {&saveButton, &discardButton, &cancelButton})
      button->setLookAndFeel(nullptr);
  }

  void paint(juce::Graphics &g) override
  {
    g.fillAll(theme::dark().withAlpha(0.40f));
    const auto card = cardBounds();
    g.setColour(theme::grey(0xFF333333u));
    g.fillRoundedRectangle(card.toFloat(), 7.0f);
    g.setColour(theme::grey(0xFFEFEFEFu));
    g.setFont(AppFont::getFont(18.0f));
    g.drawFittedText(TR("dialog.unsaved_message"), card.getX() + padding,
                     card.getY() + padding, card.getWidth() - padding * 2,
                     descriptionHeight,
                     juce::Justification::centred, 2);
  }

  void resized() override
  {
    auto row = cardBounds().reduced(padding);
    row.removeFromTop(descriptionHeight + padding);
    const int width = (row.getWidth() - 20) / 3;
    for (auto *button : {&saveButton, &discardButton, &cancelButton})
    {
      button->setBounds(row.removeFromLeft(width).withHeight(buttonHeight));
      row.removeFromLeft(10);
    }
  }

  bool keyPressed(const juce::KeyPress &key) override
  {
    if (key == juce::KeyPress::escapeKey)
    {
      exitModalState(0);
      return true;
    }
    return false;
  }

private:
  static constexpr int padding = 24;
  static constexpr int descriptionHeight = 44;
  static constexpr int buttonHeight = 30;

  juce::Rectangle<int> cardBounds() const
  {
    return getLocalBounds().withSizeKeepingCentre(
        juce::jmin(460, getWidth()),
        padding * 3 + descriptionHeight + buttonHeight);
  }

  void componentMovedOrResized(juce::Component &component, bool, bool) override
  {
    setBounds(component.getLocalBounds());
  }

  juce::Component::SafePointer<juce::Component> owner;
  juce::TextButton saveButton, discardButton, cancelButton;
};

void styleUpdateLogScrollBars(juce::Component &component)
{
  if (auto *scrollBar = dynamic_cast<juce::ScrollBar *>(&component))
  {
    scrollBar->setLookAndFeel(&DarkLookAndFeel::getInstance());
    scrollBar->setColour(juce::ScrollBar::backgroundColourId, updateLogScrollbarTrack());
    scrollBar->setColour(juce::ScrollBar::trackColourId, updateLogScrollbarTrack());
    scrollBar->setColour(juce::ScrollBar::thumbColourId, updateLogScrollbarThumb());
  }

  for (int i = 0; i < component.getNumChildComponents(); ++i)
    if (auto *child = component.getChildComponent(i))
      styleUpdateLogScrollBars(*child);
}

class UpdateAvailableContent : public juce::Component
{
public:
  UpdateAvailableContent(const juce::String &latestVersion,
                         const juce::String &currentVersion,
                         const juce::String &releaseNotes)
      : latest(latestVersion),
        current(currentVersion),
        cancelButton(TR("update.ask_later")),
        skipButton(TR("update.skip_version")),
        downloadButton(TR("update.download_now"))
  {
    releaseNotesEditor.setMultiLine(true);
    releaseNotesEditor.setReadOnly(true);
    releaseNotesEditor.setScrollbarsShown(true);
    releaseNotesEditor.setScrollBarThickness(8);
    releaseNotesEditor.setCaretVisible(false);
    releaseNotesEditor.setPopupMenuEnabled(false);
    releaseNotesEditor.setText(releaseNotes, juce::dontSendNotification);
    releaseNotesEditor.applyFontToAllText(AppFont::getFont(updateSubtitleFontSize));
    releaseNotesEditor.setColour(juce::TextEditor::backgroundColourId,
                                 theme::grey(0xFF191717u));
    releaseNotesEditor.setColour(juce::TextEditor::textColourId,
                                 APP_COLOR_TEXT_PRIMARY);
    releaseNotesEditor.setColour(juce::TextEditor::outlineColourId,
                                 juce::Colours::transparentBlack);
    releaseNotesEditor.setColour(juce::TextEditor::focusedOutlineColourId,
                                 juce::Colours::transparentBlack);
    releaseNotesEditor.setColour(juce::TextEditor::shadowColourId,
                                 juce::Colours::transparentBlack);
    releaseNotesEditor.setColour(juce::ScrollBar::backgroundColourId,
                                 updateLogScrollbarTrack());
    releaseNotesEditor.setColour(juce::ScrollBar::trackColourId,
                                 updateLogScrollbarTrack());
    releaseNotesEditor.setColour(juce::ScrollBar::thumbColourId,
                                 updateLogScrollbarThumb());
    releaseNotesEditor.setLookAndFeel(&DarkLookAndFeel::getInstance());
    styleUpdateLogScrollBars(releaseNotesEditor);
    addAndMakeVisible(releaseNotesEditor);

    for (auto *button : {&cancelButton, &skipButton, &downloadButton})
    {
      styleUpdateButton(*button);
      addAndMakeVisible(*button);
    }

    setSize(550, 386);
  }

  ~UpdateAvailableContent() override
  {
    releaseNotesEditor.setLookAndFeel(nullptr);
    cancelButton.setLookAndFeel(nullptr);
    skipButton.setLookAndFeel(nullptr);
    downloadButton.setLookAndFeel(nullptr);
  }

  void resized() override
  {
    auto bounds = getLocalBounds().reduced(24, 20);
    bounds.removeFromTop(36);
    bounds.removeFromTop(40);
    releaseNotesEditor.setBounds(bounds.removeFromTop(231));
    styleUpdateLogScrollBars(releaseNotesEditor);

    auto buttonRow = getLocalBounds().removeFromBottom(46);
    const int buttonY = buttonRow.getY() + 5;
    const int buttonH = 26;
    const int gap = 12;
    const int cancelW = 150;
    const int skipW = 150;
    const int downloadW = 150;
    const int totalW = cancelW + skipW + downloadW + gap * 2;
    int x = (getWidth() - totalW) / 2;

    downloadButton.setBounds(x, buttonY, downloadW, buttonH);
    x += downloadW + gap;
    cancelButton.setBounds(x, buttonY, cancelW, buttonH);
    x += cancelW + gap;
    skipButton.setBounds(x, buttonY, skipW, buttonH);
  }

  void paint(juce::Graphics &g) override
  {
    auto bounds = getLocalBounds().toFloat();
    g.setColour(theme::grey(0xFF333333u));
    g.fillRoundedRectangle(bounds, 7.0f);

    g.setColour(theme::grey(0xFFEFEFEFu));
    g.setFont(AppFont::getFont(16.0f));
    g.drawText(TR("update.title"), 24, 24, getWidth() - 48, 24,
               juce::Justification::centred, false);

    g.setFont(juce::Font(juce::FontOptions(updateSubtitleFontSize)).boldened());
    juce::ignoreUnused(latest, current);
    g.drawFittedText(TR("update.message"),
                     24, 54, getWidth() - 48, 34,
                     juce::Justification::centred, 2);
  }

  std::function<void()> onCancel;
  std::function<void()> onSkip;
  std::function<void()> onDownload;

  juce::TextButton cancelButton;
  juce::TextButton skipButton;
  juce::TextButton downloadButton;

private:
  juce::String latest;
  juce::String current;
  juce::TextEditor releaseNotesEditor;
};

class UpdateAvailableDialog : public juce::DialogWindow
{
public:
  UpdateAvailableDialog(juce::Component *parent,
                        const juce::String &latestVersion,
                        const juce::String &releaseNotes,
                        std::function<void()> onSkipVersion,
                        std::function<void()> onDownloadUpdate)
      : juce::DialogWindow("", APP_COLOR_BACKGROUND, true, true,
                           uiscale::factor(pluginuiscale::current())),
        skipCallback(std::move(onSkipVersion)),
        downloadCallback(std::move(onDownloadUpdate))
  {
    setOpaque(false);
    setUsingNativeTitleBar(false);
    setTitleBarHeight(0);
    setResizable(false, false);
    setTitleBarButtonsRequired(0, false);

    auto *content = new UpdateAvailableContent(latestVersion,
                                               getCurrentApplicationVersion(),
                                               releaseNotes);
    content->onCancel = [this] { closeButtonPressed(); };
    content->onSkip = [this]
    {
      if (skipCallback)
        skipCallback();
      closeButtonPressed();
    };
    content->onDownload = [this]
    {
      if (downloadCallback)
        downloadCallback();
      closeButtonPressed();
    };
    content->cancelButton.onClick = content->onCancel;
    content->skipButton.onClick = content->onSkip;
    content->downloadButton.onClick = content->onDownload;

    setContentOwned(content, true);
    setSize(550, 386);

    if (parent != nullptr)
      centreAroundComponent(parent, getWidth(), getHeight());
    else
      centreWithSize(getWidth(), getHeight());
  }

  void closeButtonPressed() override
  {
    exitModalState(0);
  }

  void paint(juce::Graphics &g) override
  {
    juce::ignoreUnused(g);
  }

private:
  std::function<void()> skipCallback;
  std::function<void()> downloadCallback;
};

// Keep the editor's dark styling while drawing its scrollbar like the side panel.
class AboutLookAndFeel : public DarkLookAndFeel
{
public:
  void drawScrollbar(juce::Graphics &g, juce::ScrollBar &scrollBar,
                     int x, int y, int width, int height, bool isVertical,
                     int thumbStart, int thumbSize, bool isMouseOver,
                     bool isMouseDown) override
  {
    g.fillAll(APP_COLOR_SCROLLBAR_TRACK);
    juce::LookAndFeel_V4::drawScrollbar(g, scrollBar, x, y, width, height,
                                      isVertical, thumbStart, thumbSize,
                                      isMouseOver, isMouseDown);
  }
};

void styleAboutScrollBars(juce::Component &component)
{
  if (auto *scrollBar = dynamic_cast<juce::ScrollBar *>(&component))
    styleCanvasScrollBar(*scrollBar);

  for (int i = 0; i < component.getNumChildComponents(); ++i)
    if (auto *child = component.getChildComponent(i))
      styleAboutScrollBars(*child);
}

class AboutContent : public juce::Component
{
public:
  AboutContent()
      : closeButton(TR("dialog.close"))
  {
    noticesEditor.setMultiLine(true);
    noticesEditor.setReadOnly(true);
    noticesEditor.setScrollbarsShown(true);
    noticesEditor.setScrollBarThickness(APP_SCROLLBAR_THICKNESS);
    noticesEditor.setCaretVisible(false);
    noticesEditor.setPopupMenuEnabled(false);
    noticesEditor.setText(
        juce::String::fromUTF8(BinaryData::THIRD_PARTY_NOTICES_txt,
                               BinaryData::THIRD_PARTY_NOTICES_txtSize),
        juce::dontSendNotification);
    noticesEditor.applyFontToAllText(AppFont::getFont(aboutNoticesFontSize));
    noticesEditor.setColour(juce::TextEditor::backgroundColourId,
                            theme::grey(0xFF191717u));
    noticesEditor.setColour(juce::TextEditor::textColourId,
                            APP_COLOR_TEXT_PRIMARY);
    noticesEditor.setColour(juce::TextEditor::outlineColourId,
                            juce::Colours::transparentBlack);
    noticesEditor.setColour(juce::TextEditor::focusedOutlineColourId,
                            juce::Colours::transparentBlack);
    noticesEditor.setColour(juce::TextEditor::shadowColourId,
                            juce::Colours::transparentBlack);
    noticesEditor.setColour(juce::ScrollBar::backgroundColourId,
                            APP_COLOR_SCROLLBAR_TRACK);
    noticesEditor.setColour(juce::ScrollBar::trackColourId,
                            APP_COLOR_SCROLLBAR_TRACK);
    noticesEditor.setColour(juce::ScrollBar::thumbColourId,
                            APP_COLOR_SCROLLBAR_THUMB);
    noticesEditor.setLookAndFeel(&lookAndFeel);
    styleAboutScrollBars(noticesEditor);
    addAndMakeVisible(noticesEditor);

    styleUpdateButton(closeButton);
    addAndMakeVisible(closeButton);

    setSize(550, 386);
  }

  ~AboutContent() override
  {
    noticesEditor.setLookAndFeel(nullptr);
    closeButton.setLookAndFeel(nullptr);
  }

  void resized() override
  {
    auto bounds = getLocalBounds().reduced(24, 20);
    noticesEditor.setBounds(bounds.removeFromTop(311));
    styleAboutScrollBars(noticesEditor);

    auto buttonRow = getLocalBounds().removeFromBottom(46);
    const int buttonW = 150;
    const int buttonH = 26;
    closeButton.setBounds((getWidth() - buttonW) / 2, buttonRow.getY() + 5,
                          buttonW, buttonH);
  }

  void paint(juce::Graphics &g) override
  {
    auto bounds = getLocalBounds().toFloat();
    g.setColour(theme::grey(0xFF333333u));
    g.fillRoundedRectangle(bounds, 7.0f);
  }

  std::function<void()> onClose;
  juce::TextButton closeButton;

private:
  AboutLookAndFeel lookAndFeel;
  juce::TextEditor noticesEditor;
};

class AboutDialog : public juce::DialogWindow
{
public:
  // At the plug-in's interface size in the plug-in (the standalone's
  // applies to every window).
  explicit AboutDialog(juce::Component *parent)
      : juce::DialogWindow("", APP_COLOR_BACKGROUND, true, true,
                           uiscale::factor(pluginuiscale::current()))
  {
    setOpaque(false);
    setUsingNativeTitleBar(false);
    setTitleBarHeight(0);
    setResizable(false, false);
    setTitleBarButtonsRequired(0, false);

    auto *content = new AboutContent();
    content->onClose = [this] { closeButtonPressed(); };
    content->closeButton.onClick = content->onClose;

    setContentOwned(content, true);
    setSize(550, 386);

    if (parent != nullptr)
      centreAroundComponent(parent, getWidth(), getHeight());
    else
      centreWithSize(getWidth(), getHeight());
  }

  void closeButtonPressed() override
  {
    exitModalState(0);
  }

  void paint(juce::Graphics &g) override
  {
    juce::ignoreUnused(g);
  }
};
} // namespace

namespace
{
// UI brightness is drawn as a translucent overlay on top of the window rather
// than with a per-pixel juce::ImageEffectFilter. A component effect makes JUCE
// re-render the entire window into an offscreen image on every repaint, no
// matter how small the dirty area, and with the Direct2D renderer the image
// also round-trips through the GPU. That cost grew with window size (issue
// #20). The old filter also had no visible result on Windows, because its
// edited pixels were only flushed back to the GPU after being drawn.
//
// The overlay is painted in paintOverChildren(), clipped to the dirty area, so
// it costs one fill per repaint.
//  - Darker: black at alpha (1 - f) gives exactly c * f.
//  - Brighter: JUCE has no multiply/additive blend, so white at alpha a gives
//    c + a * (1 - c). a is chosen so the app background brightens by exactly
//    f; lighter colours lift slightly less than a true multiply would.
juce::Colour getUiBrightnessOverlayColour(float factor)
{
  if (factor < 1.0f)
    return juce::Colours::black.withAlpha(juce::jlimit(0.0f, 1.0f, 1.0f - factor));

  const float base = APP_COLOR_BACKGROUND.getBrightness();
  if (base >= 1.0f)
    return juce::Colours::transparentBlack;

  const float target = juce::jmin(1.0f, base * factor);
  return juce::Colours::white.withAlpha(
      juce::jlimit(0.0f, 1.0f, (target - base) / (1.0f - base)));
}
} // namespace

MainComponent::MainComponent(bool enableAudioDevice)
    : enableAudioDeviceFlag(enableAudioDevice), pianoRollView(pianoRoll)
{
  OnnxRuntimeLoader::ensureLoadedFromLocalDirectory();

  juce::String onnxRuntimeError;
  if (!OnnxRuntime::initialise(&onnxRuntimeError))
  {
    DBG("PitchNet: failed to initialise ONNX Runtime: " + onnxRuntimeError);
    jassertfalse;
  }

  LOG("MainComponent: constructor start");
  setSize(WindowSizing::kDefaultWidth, WindowSizing::kDefaultHeight);
  setOpaque(true); // Required for native title bar

  tooltipWindow = getEditorTooltipWindow();

  LOG("MainComponent: creating core components...");
  // Initialize components
  if (enableAudioDeviceFlag)
  {
    ownedEditorController = std::make_unique<EditorController>(true);
    editorController = ownedEditorController.get();
    // An undo pressed while a render ran gets its sound once that render
    // has ended (SoundHistory.h).
    juce::Component::SafePointer<MainComponent> safeSelf(this);
    ownedEditorController->beforeIncrementalRender = [safeSelf](Project &project)
    {
      if (safeSelf != nullptr)
        safeSelf->applyDeferredSound(project);
    };
    // The render's bar fills as far as the render has come.
    ownedEditorController->onRenderFraction = [safeSelf](RenderFraction fraction)
    {
      if (safeSelf != nullptr)
        safeSelf->setRenderProgress(fraction);
    };

  }
  if (!isPluginMode())
  {
    // The accompaniment's lane under the ruler (the plug-in has none).
    CoordinateMapper::setLaneHeight(kAccompanimentLaneHeight);
    pianoRoll.onLaneClipSelectionChanged = [this] {
      if (commandManager)
        commandManager->commandStatusChanged();
    };
    // The locators' times beside the playhead's; one typed is set as a
    // triangle dragged there would be.
    toolbar.setLocatorsShown(true);
    toolbar.onLocatorEntered = [this](bool right, double seconds) { setLocatorTyped(right, seconds); };
    // Each lead has its own history (LeadTracks); the canvas edits the
    // first lead's to begin with.
    if (session.firstEditable() == nullptr)
      session.addTrack(SessionTrack::Kind::editable);
    leadTracks.reset(session.firstEditable()->id);
    undoManager = &leadTracks.historyOf(session.firstEditable()->id);
    // A key edit is a step of the song's history (Cubase's order).
    pianoRoll.onKeyEditCommitted = [this](const KeyState &, const KeyState &, const juce::String &name)
    {
      if (auto *edited = getProject())
        edited->setKeyConfirmed(true);
      leadTracks.recordSongKeyStep(name);
    };
    leadTracks.onSongKeyApplied = [this]()
    {
      refreshKeyDisplays();
      parameterPanel.updateGlobalSliders();
      pianoRoll.repaint();
    };
    leadTracks.songHistory().onHistoryChanged = [this]() { refreshUndoButtons(); };
    // A lead can be longer than its recording, up to the project's length.
    tailpad::setEnabled(true);
    leadTracks.onCanvasAudioChanged = [this]() { reloadCanvasAudio(); };
    pianoRoll.setLocatorsFreeOfCycle(true); // the loop strip is the song's left and right locators
    pianoRoll.setPinnedPreviewsOutsideTrackView(true); // the other leads' notes, faint
    leadTracks.onAboutToChange = [this]() { pianoRoll.setRegionPreviews(nullptr); };
    pianoRoll.onProjectEndDragged = [this](double seconds)
    {
      leadTracks.setProjectLength(seconds, TR("command.project_length"));
      refreshProjectEnd();
    };
    wireDebugJournal(&leadTracks.songHistory());
  }
  commandManager = std::make_unique<juce::ApplicationCommandManager>();
  if (undoManager)
  {
    undoManager->onHistoryChanged = [this]() { refreshUndoButtons(); };
    wireDebugJournal(undoManager);
  }

  // Initialize new modular components
  fileManager = std::make_unique<AudioFileManager>();
  settingsManager = std::make_unique<SettingsManager>();
  // The colour scheme saved (the standalone has put it in force already).
  theme::setCurrent(theme::schemeFromKey(settingsManager->getColourScheme()));
  // The user's grid, ruler and snapping (EditPreferences) as last saved;
  // saved again whenever they change (the user, 2026-12-03: global, not the
  // project's).
  EditPreferences::set(settingsManager->getEditPreferences());
  editPreferencesWatch = std::make_unique<EditPreferences::Subscription>(
      [safeThis = juce::Component::SafePointer<MainComponent>(this)]
      {
        juce::MessageManager::callAsync([safeThis]
        {
          if (safeThis != nullptr)
            safeThis->editPreferencesChanged();
        });
      });
  // The plug-in's interface size, its own (PluginUiScale.h): every PitchNet
  // window in the host has the one last saved, and shows a change made in
  // another (saving it too, so none writes back an older one).
  if (isPluginMode())
  {
    pluginuiscale::set(settingsManager->getPluginUiScalePercent());
    pluginUiScaleWatch = std::make_unique<pluginuiscale::Subscription>(
        [safeThis = juce::Component::SafePointer<MainComponent>(this)]
        {
          juce::MessageManager::callAsync([safeThis]
          {
            if (safeThis != nullptr)
              safeThis->showUiScale(pluginuiscale::current());
          });
        });
  }
  if (!isPluginMode())
    menuHandler = std::make_unique<MenuHandler>();

  LOG("MainComponent: loading ONNX models...");
  if (editorController)
  {
    editorController->setPitchDetectorType(
        settingsManager->getPitchDetectorType());
    editorController->setSynthesisEngineType(
        settingsManager->getSynthesisEngineType());
    editorController->setDeviceConfig(settingsManager->getDevice(),
                                      settingsManager->getGPUDeviceId());
    // Recordings analysed once are not analysed again (AnalysisCache.h).
    if (!isPluginMode())
    {
      editorController->setAnalysisCacheFolder(PlatformPaths::getAnalysisCacheDirectory());
    }
    editorController->onSynthesisEngineFallback =
        [safeThis = juce::Component::SafePointer<MainComponent>(this)](
            SynthesisEngineType type)
    {
      if (safeThis != nullptr)
        safeThis->parameterPanel.setSynthesisEngine(type);
    };
    editorController->reloadInferenceModels(false);
  }

  LOG("MainComponent: wiring up components...");
  recentFiles = settingsManager->getRecentFiles();
  if (menuHandler)
  {
    menuHandler->setUndoManager(undoManager);
    menuHandler->setCommandManager(commandManager.get());
    menuHandler->setPluginMode(false);
    refreshRecentFilesMenu();
    menuHandler->setOnRecentFileSelected(
        [this](const juce::File &file)
        { openRecentFile(file); });
    menuHandler->noteColouring = [this] { return settingsManager->getNoteColouring(); };
    menuHandler->onNoteColouringChosen = [this](int mode) {
      settingsManager->setNoteColouring(mode);
      settingsManager->saveConfig();
      applyNoteColouring();
    };
  }
  // The note colouring on the toolbar, left of the key (the user,
  // 2026-11-28; shown in both, SharedControls.h).
  toolbar.onNoteColourChosen = [this](int mode) {
    settingsManager->setNoteColouring(mode);
    settingsManager->saveConfig();
    applyNoteColouring();
  };
  settingsManager->setVocoder(editorController ? editorController->getVocoder()
                                               : nullptr);

  // Load vocoder settings
  settingsManager->applySettings();

  LOG("MainComponent: initializing audio device...");
  // Initialize audio (standalone app only)
  if (auto *audioEngine = editorController
                              ? editorController->getAudioEngine()
                              : nullptr)
    audioEngine->initializeAudio(
        settingsManager->getAudioDeviceState(),
        settingsManager->getFollowSystemAudioOutput());
  LOG("MainComponent: audio initialized");

  LOG("MainComponent: setting up callbacks...");

  // Initialize view state from settings
  pianoRollView.setOverviewVisible(settingsManager->getOverviewVisible());
  pianoRollView.onOverviewVisibilityChanged = [this](bool visible)
  {
    if (auto *project = getProject())
      project->thumbnailVisible = visible;
    settingsManager->setOverviewVisible(visible);
    settingsManager->saveConfig();
  };
  toolbar.onTrackViewModeChanged = [this](bool track)
  {
    pianoRollView.setTrackViewMode(track);
    toolbar.setTrackViewMode(track);
    settingsManager->setTrackViewMode(track);
    settingsManager->saveConfig();
    if (onTrackViewModeChanged)
      onTrackViewModeChanged(track);
  };
  pianoRoll.setShowDeltaPitch(settingsManager->getShowDeltaPitch());
  pianoRoll.setShowBasePitch(settingsManager->getShowBasePitch());
  pianoRoll.setShowSegmentsDebug(
      settingsManager->getShowSegmentsDebug());
  pianoRoll.setShowGameValuesDebug(
      settingsManager->getShowGameValuesDebug());
  pianoRoll.setShowNoteFramesDebug(
      settingsManager->getShowNoteFramesDebug());
  pianoRoll.setShowUvInterpolationDebug(
      settingsManager->getShowUvInterpolationDebug());
  pianoRoll.setShowActualF0Debug(
      settingsManager->getShowActualF0Debug());
  pianoRoll.setShowCleanedF0Debug(
      settingsManager->getShowCleanedF0Debug());
  pianoRoll.setShowVocoderF0Debug(
      settingsManager->getShowVocoderF0Debug());
  pianoRollView.setShowSegmentsDebug(
      settingsManager->getShowSegmentsDebug());
  dragAuditionEnabled = settingsManager->getLiveAuditionEnabled();
  toolbar.setAuditionEnabled(dragAuditionEnabled);
  toolbar.setFollowPlayback(settingsManager->getFollowPlayback());
  pianoRollView.onAutoZoomRequested = [this]()
  {
    if (auto *project = getProject())
      fitAnalyzedPitchRangeToView(*project);
  };

  // Add child components - standalone uses menus; plugin instances do not.
#if JUCE_MAC
#else
  if (!isPluginMode() && menuHandler)
  {
    menuBar.setModel(menuHandler.get());
    menuBar.setLookAndFeel(&menuBarLookAndFeel);
    addAndMakeVisible(menuBar);
  }
#endif
  addAndMakeVisible(toolbar);
  addAndMakeVisible(workspace);
  addChildComponent(analysisBackdrop);
  addChildComponent(analysisProgressPopup);

  // Setup workspace with stacked piano roll + overview cards
  workspace.setMainContent(&pianoRollView);
  workspace.getMainCard().setBackgroundColour(juce::Colours::transparentBlack);
  workspace.getMainCard().setBorderColour(juce::Colours::transparentBlack);

  // Add parameter panel to workspace.
  workspace.addPanel("parameters", TR("panel.parameters"), &parameterPanel,
                     false);

  // Left side panel (slides in from the left, same width as the right panel):
  // the host's tracks in the plug-in, the session's own tracks in the
  // standalone (MixerPanel).
  if (isPluginMode())
  {
    workspace.setLeftPanelContent("tracks", TR("panel.tracks"), &trackListPanel);
  }
  else
  {
    // As wide as the right panel: a track's name, its marks and its level
    // need the room.
    workspace.setLeftPanelWidth(250);
    // Wider by its edge, as last left (the user, 2026-11-30).
    workspace.setLeftPanelResizable(kTrackListMinWidth, kTrackListMaxWidth);
    workspace.onLeftPanelWidthChosen = [this](int width) {
      if (settingsManager != nullptr) {
        settingsManager->setTrackListWidth(width);
        settingsManager->saveConfig();
      }
    };
    workspace.setLeftPanelContent("mixer", TR("panel.tracks"), &mixerPanel);
    toolbar.setLeftPanelAvailable(true);
    // The panel's rows are the session's tracks; it begins with the one that
    // is tuned, selected (the lead LeadTracks began with: one, not a second).
    selectedTrackId = session.firstEditable() != nullptr ? session.firstEditable()->id
                                                         : session.addTrack(SessionTrack::Kind::editable);
    savedSessionSnapshot = sessionSnapshot();
    connectMixerPanel();
  }
  trackListPanel.onPreferredHeightChanged = [this]()
  {
    workspace.refreshLeftPanelContentHeight();
  };
  trackListPanel.setUseDawTrackColour(settingsManager->getUseDawTrackColour());
  trackListPanel.onUseDawTrackColourChanged = [this](bool use)
  {
    settingsManager->setUseDawTrackColour(use);
    settingsManager->saveConfig();
    hostNoteColour = activeTrackColour(hostTracks, hostActiveTrack, use);
    applyNoteColouring();
    // Pinned notes are outlined in the track colour; redraw them.
    if (onTrackColourModeChanged)
      onTrackColourModeChanged();
  };

  // Configure toolbar for plugin mode
  if (isPluginMode())
    toolbar.setPluginMode(true);
  toolbar.setTransportEnabled(isPluginMode());
  // The metronome: the standalone's (the plug-in leaves it to the host's).
  if (!isPluginMode())
  {
    pianoRoll.setBarOneFromProject(true);
    parameterPanel.onTimelineBarOneChanged = [this](double seconds) { setBarOneSeconds(seconds); };
    toolbar.setMetronomeShown(true);
    toolbar.onToggleMetronome = [this](bool on) { setMetronomeOn(on); };
    toolbar.onMetronomeVolumeRequested = [this](juce::Rectangle<int> area)
    {
      showMetronomeVolume(area);
    };
  }

  // Set undo manager for piano roll
  pianoRoll.setUndoManager(undoManager);
  parameterPanel.setUndoManager(undoManager);
  parameterPanel.setPluginMode(isPluginMode());
  // What the standalone and the plug-in have alike (the user, 2026-11-29).
  sharedcontrols::setUp(toolbar, parameterPanel);
  parameterPanel.setUiBrightness(settingsManager->getUiBrightnessPercent());
  applyUiBrightness(settingsManager->getUiBrightnessPercent());
  if (enableAudioDeviceFlag && !isPluginMode())
    applyUiScale(settingsManager->getUiScalePercent());
  else if (isPluginMode())
    parameterPanel.setUiScale(pluginuiscale::current());
  parameterPanel.setColourScheme(theme::current());
  // Test switches: PITCHNET_FPS=1 shows the frame monitor from the start;
  // PITCHNET_FPS_SCRIPT=1 runs the frame rate test once a project with notes
  // is open (polled each second for 3 minutes, then 3 s for it to settle).
  if (enableAudioDeviceFlag && !isPluginMode())
  {
    if (juce::SystemStats::getEnvironmentVariable("PITCHNET_FPS", {}).isNotEmpty())
      pianoRoll.setFrameMonitorShown(true);
    // Measured as before 2026-12-03 (PianoRoll/LayerStrip.h): the cached
    // layers hold the view alone and are drawn again at every scroll step.
    if (juce::SystemStats::getEnvironmentVariable("PITCHNET_NO_LAYER_STRIPS", {}).isNotEmpty())
      layerstrip::enabled() = false;
    // Measured as before 2026-12-03 (PianoRoll/BodyImageCache.h): every
    // note body drawn from an image made at that paint.
    if (juce::SystemStats::getEnvironmentVariable("PITCHNET_NO_BODY_CACHE", {}).isNotEmpty())
      bodyimage::enabled() = false;
    // Measured as before the evening of 2026-12-03 (PianoRoll/BodyLayer.h):
    // the edited lead's bodies drawn one by one, each followed by its lines.
    if (juce::SystemStats::getEnvironmentVariable("PITCHNET_NO_BODY_LAYER", {}).isNotEmpty())
      bodylayer::enabled() = false;
    // The bodies' pictures filled by JUCE's own renderer (to measure against
    // the system's, which fills them as the window was).
    if (juce::SystemStats::getEnvironmentVariable("PITCHNET_BODY_LAYER_SOFTWARE", {}).isNotEmpty())
      bodylayer::filledBySystem() = false;
    // Measured as until the night of 2026-12-03: the notes being dragged
    // in the bodies' one picture.
    if (juce::SystemStats::getEnvironmentVariable("PITCHNET_BODY_LAYER_DRAGGED_IN", {}).isNotEmpty())
      bodylayer::liveNotesApart() = false;
    // Measured as until 2026-12-03: a dragged edge going frame by frame.
    if (juce::SystemStats::getEnvironmentVariable("PITCHNET_WHOLE_FRAME_EDGES", {}).isNotEmpty())
      SelectHandler::wholeFrameEdges() = true;
    // (measuring) The least time between two repaints of a drag.
    if (const auto ms = juce::SystemStats::getEnvironmentVariable("PITCHNET_DRAG_REPAINT_MS", {}); ms.isNotEmpty())
      PianoRollComponent::minDragRepaintInterval = ms.getLargeIntValue();
    // Measured as before 2026-12-03 (VisualWaveformEnvelope::BlockSums):
    // every note sums its own stretch of the recording at every repaint.
    if (juce::SystemStats::getEnvironmentVariable("PITCHNET_NO_SHARED_SUMS", {}).isNotEmpty())
      VisualWaveformEnvelope::sharing() = false;
    if (juce::SystemStats::getEnvironmentVariable("PITCHNET_FPS_SCRIPT", {}).isNotEmpty())
    {
      auto waitForNotes = std::make_shared<std::function<void(int)>>();
      *waitForNotes = [safeThis = juce::Component::SafePointer<MainComponent>(this),
                       weakWait = std::weak_ptr<std::function<void(int)>>(waitForNotes)](int triesLeft)
      {
        if (safeThis == nullptr || triesLeft <= 0)
          return;
        auto *project = safeThis->getProject();
        if (project != nullptr && !project->getNotes().empty())
        {
          LOG("frame rate test: a project with notes is open; starting in 3 s");
          juce::Timer::callAfterDelay(3000, [safeThis]
                                      {
                                        if (safeThis != nullptr)
                                          safeThis->startFrameRateTest();
                                      });
          return;
        }
        if (auto wait = weakWait.lock())
          juce::Timer::callAfterDelay(1000, [wait, triesLeft] { (*wait)(triesLeft - 1); });
      };
      frameRateTestWait = waitForNotes;
      juce::Timer::callAfterDelay(1000, [waitForNotes] { (*waitForNotes)(180); });
    }
  }
  // Test switch: PITCHNET_UI_SCALE_SCRIPT="150,200,100" picks those sizes one
  // after another (the first 4 s after launch, then every 2 s), by the road
  // the picker's click takes - a window covered by another App cannot be clicked.
  if (enableAudioDeviceFlag && !isPluginMode())
  {
    juce::StringArray steps;
    steps.addTokens(juce::SystemStats::getEnvironmentVariable("PITCHNET_UI_SCALE_SCRIPT", {}), ",", {});
    steps.removeEmptyStrings();
    for (int i = 0; i < steps.size(); ++i)
      juce::Timer::callAfterDelay(
          4000 + i * 2000,
          [safeThis = juce::Component::SafePointer<MainComponent>(this), percent = steps[i].getIntValue()]
          {
            if (safeThis != nullptr)
              safeThis->chooseUiScale(percent);
          });
  }
  const bool showBreathsAndSibilance = settingsManager->getShowBreathsAndSibilance();
  parameterPanel.setNoiseVisibility(showBreathsAndSibilance);
  pianoRoll.setNoiseVisibility(showBreathsAndSibilance);
  parameterPanel.onProjectBound = [this](Project* project)
  {
    toolbar.setProject(project);
    // A project opened with debug recording on: mark where this session's
    // steps begin (DebugJournal.h).
    if (project != nullptr && project != debugJournalProject)
      project->getDebugJournal().resume(project->getNotes(), pianoRoll.getCursorTime());
    debugJournalProject = project;
    if (isPluginMode())
      applyEffectiveHostTimelineState();
  };
  // The Regions card changes the panel's natural height when it appears, and
  // that height is what the side panel scrolls against.
  parameterPanel.onPreferredHeightChanged = [this]()
  {
    workspace.refreshPanelContentHeight("parameters");
  };
  parameterPanel.onUiBrightnessChanged = [this](double brightnessPercent)
  {
    settingsManager->setUiBrightnessPercent(brightnessPercent);
    applyUiBrightness(brightnessPercent);
  };
  parameterPanel.onUiScaleChanged = [this](int percent) { chooseUiScale(percent); };
  parameterPanel.onColourSchemeChosen = [this](theme::Scheme scheme) { chooseColourScheme(scheme); };
  parameterPanel.onDebugRecordingChanged = [this](bool on)
  {
    auto *project = getProject();
    if (project == nullptr)
    {
      parameterPanel.setDebugRecording(false);
      return;
    }
    auto &journal = project->getDebugJournal();
    if (on)
      journal.start(project->getNotes(), pianoRoll.getCursorTime());
    else
      journal.stop();
    LOG(juce::String("debug recording ") + (on ? "on" : "off"));
    project->setModified(true);
    if (commandManager)
      commandManager->commandStatusChanged();
  };
  parameterPanel.onNoiseVisibilityChanged = [this](bool show)
  {
    settingsManager->setNoiseVisibility(show);
    pianoRoll.setNoiseVisibility(show);
    settingsManager->saveConfig();
  };
  parameterPanel.onCreateMidiDragFile = [this]() { return createMidiDragFile(); };
  parameterPanel.onExportMidiClicked = [this]() { exportMidiFile(); };
  parameterPanel.onOpenMidiReference = [this] { openMidiReference(); };
  parameterPanel.onMidiReferenceChanged = [this](const auto& notes, bool visible)
  { pianoRoll.setMidiReferenceNotes(notes, visible); };
  parameterPanel.onMidiReferenceEdited = [this] { notifyProjectDataChanged(); };
  parameterPanel.onLanguageChanged = [this](const juce::String &languageCode)
  {
    // The panel has already switched the language; this only records it.
    if (settingsManager == nullptr)
      return;
    settingsManager->setLanguage(languageCode);
    settingsManager->saveConfig();
  };
  parameterPanel.setSynthesisEngine(settingsManager->getSynthesisEngineType());
  parameterPanel.onSynthesisEngineChanged = [this](SynthesisEngineType type)
  {
    settingsManager->setSynthesisEngineType(type);
    settingsManager->saveConfig();
    if (editorController)
      editorController->setSynthesisEngineType(type);
  };
  parameterPanel.setAiResynthesisAvailable(GpuDeviceList::hasGpuInference());
  refreshRenderDeviceOptions();
  parameterPanel.onRenderDeviceChanged = [this](int deviceId)
  {
    if (settingsManager == nullptr)
      return;

    // Same rule the Settings dialog enforces: swapping the device out from
    // under a running inference is what the guard is there to prevent. Put the
    // button back on the device still in use.
    if (isInferenceBusy())
    {
      refreshRenderDeviceOptions();
      return;
    }

    settingsManager->setGPUDeviceId(deviceId);
    settingsManager->saveConfig();
    settingsManager->applySettings();
    reloadInferenceModels(true);

    // The Settings dialog, if it has been opened, is showing the old device.
    if (settingsOverlay != nullptr &&
        settingsOverlay->getSettingsComponent() != nullptr)
      settingsOverlay->getSettingsComponent()->loadSettings();
  };

  // Setup toolbar callbacks
  toolbar.onPlay = [this]()
  { play(); };
  toolbar.onPause = [this]()
  { pause(); };
  toolbar.onStop = [this]()
  { stop(); };
  toolbar.onZoomChanged = [this](float pps)
  { onZoomChanged(pps); };
  pianoRoll.onEditModeRequested = [this](EditMode mode)
  { setEditMode(mode); };
  // A flag on the ruler edited the key (spec section 15): the toolbar shows
  // the first stretch's, and the host is told the project changed.
  toolbar.onStretchRootChosen = [this](int stretch, int root)
  {
    pianoRoll.setStretchKey(stretch, root); // one history step, as from the flag's menu
  };
  toolbar.onStretchModeChosen = [this](int stretch, ScaleMode mode)
  {
    pianoRoll.setStretchMode(stretch, mode); // that stretch's mode alone
  };
  pianoRoll.onKeyChangesEdited = [this]()
  {
    if (auto *edited = getProject())
      edited->setKeyConfirmed(true);
    followSongKey(); // the song's key is the session's (standalone)
    toolbar.setProject(getProject());
    refreshToolbarKey();
    parameterPanel.updateGlobalSliders();
    notifyProjectDataChanged();
    if (commandManager)
      commandManager->commandStatusChanged();
  };
  pianoRoll.onLockChanged = [this]()
  {
    notifyProjectDataChanged();
    if (commandManager)
      commandManager->commandStatusChanged();
  };
  toolbar.onEditModeChanged = [this](EditMode mode)
  { setEditMode(mode); };
  // Snap (J): one switch for everything placed on the time grid (the user,
  // 2026-12-02). The piano roll holds it; the toolbar's magnet shows it.
  toolbar.onSnapChanged = [this](bool on)
  {
    pianoRoll.setTimelineSnap(on); // the user's, every project (EditPreferences)
  };
  pianoRoll.onTimelineSnapChanged = [this](bool on)
  {
    toolbar.setSnapOn(on);
    if (commandManager)
      commandManager->commandStatusChanged();
  };
  toolbar.onScaleRootChanged = [this](int)
  {
    pianoRoll.refreshScaleFromProject();
    parameterPanel.updateGlobalSliders();
    notifyProjectDataChanged();
  };
  toolbar.onScaleRootPreviewChanged = [this](std::optional<int> rootNote)
  {
    pianoRoll.setScaleRootPreview(rootNote);
  };
  toolbar.onScaleModeChanged = [this](ScaleMode)
  {
    pianoRoll.refreshScaleFromProject();
    parameterPanel.updateGlobalSliders();
    notifyProjectDataChanged();
  };
  toolbar.onScaleModePreviewChanged =
      [this](std::optional<ScaleMode> mode)
  {
    pianoRoll.setScaleModePreview(mode);
  };
  toolbar.onLoopButtonState = [this](bool on)
  { pianoRoll.setLoopEditEnabled(on); };
  toolbar.onToggleLoop = [this](bool enabled)
  {
    if (auto *project = getProject())
    {
      project->setLoopEnabled(enabled);
      const auto &range = project->getLoopRange();
      const bool hasValidRange = range.endSeconds > range.startSeconds;
      toolbar.setLoopEnabled(enabled);
      pianoRoll.repaint();

      if (isPluginMode() && onRequestHostLoopRange)
        onRequestHostLoopRange(pianoRoll.projectToTimeline(range.startSeconds),
                               pianoRoll.projectToTimeline(range.endSeconds),
                               range.enabled, hasValidRange);

      if (auto *audioEngine = editorController ? editorController->getAudioEngine() : nullptr)
      {
        if (hasValidRange)
          audioEngine->setLoopRange(range.startSeconds, range.endSeconds);
        audioEngine->setLoopEnabled(range.enabled);
      }
    }
    else
    {
      toolbar.setLoopEnabled(false);
      pianoRoll.repaint();
    }
  };
  toolbar.onToggleParameters = [this](bool visible)
  {
    workspace.showPanel("parameters", visible);
  };
  toolbar.onToggleLeftPanel = [this](bool visible)
  {
    workspace.showLeftPanel(visible);
  };
  pianoRoll.onUndoRequested = [this]() { undo(); };
  pianoRoll.onRedoRequested = [this]() { redo(); };
  toolbar.onUndo = [this]() { undo(); };
  toolbar.onRedo = [this]() { redo(); };
  toolbar.onToggleRecord = [this](bool armed) {
    if (onRecordArmChanged)
      onRecordArmChanged(armed);
  };
  toolbar.onToggleAudition = [this](bool enabled)
  {
    dragAuditionEnabled = enabled;
    if (settingsManager)
    {
      settingsManager->setLiveAuditionEnabled(enabled);
      settingsManager->saveConfig();
    }
    if (!dragAuditionEnabled)
      finishDraggedNoteAudition();
  };
  toolbar.onFollowPlaybackChanged = [this](bool follow)
  {
    if (settingsManager)
    {
      settingsManager->setFollowPlayback(follow);
      settingsManager->saveConfig();
    }
  };
  toolbar.onCorrectPitchCenter = [this]
  {
    pianoRollView.togglePitchCenterPopup();
  };
  toolbar.setUndoRedoEnabled(historyCanUndo(), historyCanRedo());

  // Removed onRender callback - Melodyne-style: edits automatically trigger
  // real-time processing

  // Setup piano roll callbacks
  pianoRoll.onInactiveRegionClicked = [this](const juce::String &regionKey)
  {
    if (!onRegionActivationRequested)
      return;
    const bool wasFromCanvas = regionActivationFromCanvas;
    regionActivationFromCanvas = true;
    onRegionActivationRequested(regionKey);
    regionActivationFromCanvas = wasFromCanvas;
  };
  pianoRoll.onSeek = [this](double time)
  { setPlayhead(time); };
  pianoRoll.onPlayheadChanged = [this](double time)
  { toolbar.setPlayheadTime(time); };
  // A time typed into the toolbar sets the playhead like Shift + Alt + click.
  toolbar.onTimeEntered = [this](double time)
  {
    double end = time;
    if (auto *project = getProject())
      end = project->getAudioData().getDuration();
    if (pianoRoll.onSetPlayhead)
      pianoRoll.onSetPlayhead(juce::jlimit(0.0, std::max(0.0, end), time));
  };
  pianoRoll.onSetPlayhead = [this](double time)
  {
    // While playing, only the start point moves; playback carries on and
    // returns here when stopped.
    if (isPlaying && !isPluginMode())
      pianoRoll.setPlayheadTime(std::max(0.0, time));
    else
      setPlayhead(time);
  };
  pianoRoll.onCanvasEmptyDoubleClick = [this](double time)
  {
    setPlayhead(time);
    if (isPlaying)
      pause();
    else
      play();
  };
  pianoRoll.onPreviewRegionRequested = [this](int startFrame, int endFrame)
  { previewNoteRegion(startFrame, endFrame); };
  pianoRoll.onNoteSelected = [this](Note *note)
  { onNoteSelected(note); };
  pianoRoll.onPitchEdited = [this]()
  { onPitchEdited(); };
  pianoRoll.onAmplitudeEdited = [this]()
  {
    if (auto* project = getProject())
    {
      if (!isPluginMode() && editorController)
        if (auto* engine = editorController->getAudioEngine())
          engine->loadProjectAudio(project->getAudioData(), true);
      onPitchEdited();
      notifyProjectDataChanged();
    }
  };
  pianoRoll.onHistoryActionApplied = [this](bool requiresResynthesis)
  { afterHistoryChange(requiresResynthesis); };
  pianoRoll.onEditGestureStart = [this]()
  {
    // The sound the first edit starts from, if none was taken yet (a
    // project that has not rendered since it opened).
    if (auto *project = getProject(); project != nullptr && !project->getSoundLedger().hasReference())
      trySettleSound();
  };
  pianoRoll.onPitchEditFinished = [this]()
  {
    editclock::letGo("pitch drag"); // only a drag that moved (EditClock.h)
    resynthesizeIncremental();
    // Melodyne-style: trigger real-time processor update in plugin mode
    notifyProjectDataChanged();
    if (isPluginMode() && onPitchEditFinished)
      onPitchEditFinished();
  };
  pianoRoll.onPitchPreviewRenderRequested = [this]()
  {
    resynthesizeIncremental();
  };
  pianoRoll.onPitchEditCommitted = [this]()
  {
    notifyProjectDataChanged();
    if (isPluginMode() && onPitchEditFinished)
      onPitchEditFinished();
  };
  pianoRoll.onNoteDragAudition = [this](const Note &note)
  { auditionDraggedNote(note); };
  pianoRoll.onNoteDragAuditionFinished = [this]()
  { finishDraggedNoteAudition(); };
  pianoRoll.onPianoKeyAudition = [this](int midiNote)
  { auditionPianoKey(midiNote); };
  pianoRoll.onPianoKeyAuditionFinished = [this]()
  { finishPianoKeyAudition(); };
  pianoRoll.onZoomChanged = [this](float pps)
  {
    onZoomChanged(pps);
    pianoRollView.repaintOverviewViewport();
  };
  pianoRoll.onScrollChanged = [this](double x)
  {
    juce::ignoreUnused(x);
    pianoRollView.repaintOverviewViewport();
  };
  pianoRoll.onLoopRangeChanged = [this](const LoopRange &range)
  {
    toolbar.setLoopEnabled(range.enabled);
    pianoRoll.repaint();
    if (isPluginMode() && onRequestHostLoopRange)
      onRequestHostLoopRange(pianoRoll.projectToTimeline(range.startSeconds),
                             pianoRoll.projectToTimeline(range.endSeconds),
                             range.enabled,
                             range.endSeconds > range.startSeconds);

    if (auto *audioEngine = editorController
                                ? editorController->getAudioEngine()
                                : nullptr)
    {
      audioEngine->setLoopRange(range.startSeconds, range.endSeconds);
      audioEngine->setLoopEnabled(range.enabled);
    }
  };

  // Setup parameter panel callbacks
  parameterPanel.onParameterChanged = [this]()
  {
    onPitchEdited();
    notifyProjectDataChanged();
  };
  parameterPanel.onParameterEditFinished = [this]()
  {
    resynthesizeIncremental();
    // Melodyne-style: trigger real-time processor update in plugin mode
    notifyProjectDataChanged();
    if (isPluginMode() && onPitchEditFinished)
      onPitchEditFinished();
  };
  parameterPanel.onScaleRootChanged = [this](int rootNote)
  {
    pianoRoll.setScaleRootNote(rootNote);
  };
  parameterPanel.onScaleModeChanged = [this](ScaleMode mode)
  {
    pianoRoll.setScaleMode(mode);
  };
  parameterPanel.onSnapToSemitonesChanged = [this](bool enabled)
  {
    pianoRoll.setSnapToSemitoneDrag(enabled);
  };
  // The snapping, the ruler's mode and the grid are the user's for every
  // project (EditPreferences): no project changes with them.
  parameterPanel.onDragSnapModeChanged = [this](DragSnapMode mode)
  {
    pianoRoll.setDragSnapMode(mode);
  };
  parameterPanel.onPitchReferenceChanged = [this](int hz)
  {
    pianoRoll.setPitchReferenceHz(hz);
    notifyProjectDataChanged();
  };
  parameterPanel.onTimelineDisplayModeChanged =
      [this](TimelineDisplayMode mode)
  {
    pianoRoll.setTimelineDisplayMode(mode);
  };
  parameterPanel.onTimelineBeatSignatureChanged =
      [this](int numerator, int denominator)
  {
    pianoRoll.setTimelineBeatSignature(numerator, denominator);
    notifyProjectDataChanged();
    syncMetronome();
  };
  parameterPanel.onTimelineTempoChanged = [this](double bpm)
  {
    pianoRoll.setTimelineTempoBpm(bpm);
    notifyProjectDataChanged();
    syncMetronome();
  };
  parameterPanel.onTimelineGridDivisionChanged =
      [this](TimelineGridDivision division)
  {
    pianoRoll.setTimelineGridDivision(division);
  };
  // The adaptive grid's present step, on the panel's grid button.
  pianoRoll.onAdaptiveGridChanged = [this](adaptiveGrid::Step step)
  { parameterPanel.setAdaptiveGridStep(step); };
  parameterPanel.setProject(getProject());

  // Sync toolbar toggle with panel visibility
  toolbar.setParametersVisible(workspace.isPanelVisible("parameters"));
  workspace.onPanelVisibilityChanged = [this](const juce::String &id, bool visible)
  {
    if (id == "parameters")
      toolbar.setParametersVisible(visible);
  };
  // The standalone opens with its left panel (the two tracks and the
  // wizard's door) showing.
  if (!isPluginMode())
    workspace.showLeftPanel(true);
  toolbar.setLeftPanelVisible(workspace.isLeftPanelVisible());
  workspace.onLeftPanelVisibilityChanged = [this](bool visible)
  {
    toolbar.setLeftPanelVisible(visible);
  };
  workspace.onLayoutAnimationUpdated = [this]()
  {
    repaint(0, toolbar.getBottom(), getWidth(), 1);
  };

  // Setup audio engine callbacks
  if (auto *audioEngine = editorController
                              ? editorController->getAudioEngine()
                              : nullptr)
  {
    juce::Component::SafePointer<MainComponent> safeThis(this);

    audioEngine->setPositionCallback([safeThis](double position)
                                     {
      if (safeThis == nullptr)
        return;
      safeThis->heardPosition(position); });

    // The session's tracks are played by this engine (SessionMixer).
    sessionMixer.setEngine(audioEngine);
    sessionMixer.onChanged = [this]() {
      refreshMixerPanel();
      pickAccompanimentIfRead(); // a batch read with no accompaniment yet
    };
    refreshMixerPanel();
    sessionMixer.onUnreadable = [this](const juce::File &file)
    {
      StyledMessageBox::show(this, TR("dialog.open_failed"),
                             TR("dialog.backing_unreadable") + "\n" + file.getFullPathName(),
                             StyledMessageBox::WarningIcon);
    };
    sessionMixer.onMissing = [this](const std::vector<juce::String> &ids)
    {
      askForMissingReferences(ids);
    };
    audioEngine->onDeviceRateChanged = [safeThis](int)
    {
      if (safeThis != nullptr)
        safeThis->sessionMixer.deviceRateChanged();
    };

    audioEngine->setFinishCallback([safeThis]()
                                   {
      if (safeThis == nullptr)
        return;
      safeThis->isPlaying = false;
      safeThis->toolbar.setPlaying(false);
      safeThis->pianoRoll.setPlaybackActive(false);
      // Back to the playhead. With Auto Scroll off, don't move the view.
      safeThis->seek(safeThis->pianoRoll.getPlayheadTime(),
                     safeThis->toolbar.isFollowPlayback()); });
  }

  // Set initial project
  pianoRoll.setProject(getProject());
  pianoRollView.setProject(getProject());
  // Standalone owns its transport: show the playhead from the start.
  if (!isPluginMode())
    pianoRoll.setPlayheadTime(0.0);

  // Register commands with the command manager
  commandManager->registerAllCommandsForTarget(this);
  commandManager->setFirstCommandTarget(this);

  if (menuHandler)
    menuHandler->setApplicationCommandManagerToWatch(commandManager.get());

#if JUCE_MAC
  if (!isPluginMode() && menuHandler)
  {
    macExtraAppleMenuItems = menuHandler->getMacExtraAppleMenu();
    juce::MenuBarModel::setMacMainMenu(menuHandler.get(), &macExtraAppleMenuItems);
    MacMenuIconHelper::applySettingsMenuIcon(TR("command.settings"));
  }
#endif

  // Add command manager key mappings as a KeyListener
  // This enables automatic keyboard shortcut dispatch
  addKeyListener(commandManager->getKeyMappings());
  setWantsKeyboardFocus(true);

  // Load config
  if (enableAudioDeviceFlag)
    settingsManager->loadConfig();
  if (!isPluginMode())
    workspace.setLeftPanelWidth(settingsManager->getTrackListWidth());

  LOG("MainComponent: starting timer...");
  // Start timer for UI updates
  startTimerHz(60);
  // The playhead moves at every refresh of the screen (PlayheadClock.h).
  playheadFrames = std::make_unique<juce::VBlankAttachment>(
      this, [this](double)
      {
        lastScreenRefreshMs = juce::Time::getMillisecondCounterHiRes();
        playheadFrame();
      });

  // No update check at launch: this fork has gone its own way, and the original
  // PitchNet's releases (sessionloops.com) are a different app.

  applyNoteColouring(); // as chosen last (the plug-in: before any track is known)
  LOG("MainComponent: constructor complete");
}

void MainComponent::checkForUpdatesOnLaunch()
{
  if (updateCheckThread.joinable())
    return;

  const auto skippedVersion = settingsManager
                                  ? settingsManager->getSkippedUpdateVersion()
                                  : juce::String();
  juce::Component::SafePointer<MainComponent> safeThis(this);

  updateRequest = std::make_unique<juce::WebInputStream>(
      juce::URL("https://sessionloops.com/api/app/getApps"), false);
  updateRequest->withConnectionTimeout(3000);

  updateCheckThread = std::thread([this, safeThis, skippedVersion]
  {
    auto updateInfo = fetchLatestUpdateInfo(*updateRequest);
    if (stoppingUpdateCheck.load() || !updateInfo.has_value())
      return;

    if (updateInfo->version == skippedVersion)
      return;

    juce::MessageManager::callAsync([safeThis,
                                     latestVersion = updateInfo->version,
                                     releaseNotes = updateInfo->releaseNotes]
    {
      if (safeThis != nullptr)
        safeThis->showUpdateAvailablePopup(latestVersion, releaseNotes);
    });
  });
}

void MainComponent::showUpdateAvailablePopup(const juce::String &latestVersion,
                                             const juce::String &releaseNotes)
{
  juce::Component::SafePointer<MainComponent> safeThis(this);
  auto *dialog = new UpdateAvailableDialog(
      this,
      latestVersion,
      releaseNotes,
      [safeThis, latestVersion]
      {
        if (safeThis != nullptr)
          safeThis->skipUpdateVersion(latestVersion);
      },
      []
      {
        juce::Process::openDocument("https://sessionloops.com/pitchnet#downloads", "");
      });

  dialog->setVisible(true);
  dialog->toFront(true);
  dialog->enterModalState(true, nullptr, true);
}

void MainComponent::showAboutPopup()
{
  auto *dialog = new AboutDialog(this);
  dialog->setVisible(true);
  dialog->toFront(true);
  dialog->enterModalState(true, nullptr, true);
}

void MainComponent::skipUpdateVersion(const juce::String &version)
{
  if (settingsManager == nullptr)
    return;

  settingsManager->setSkippedUpdateVersion(version);
  settingsManager->saveConfig();
}

void MainComponent::bindBackendController(EditorController *controller)
{
  if (!isPluginMode())
    return;

  editorController = controller;

  if (settingsManager)
  {
    settingsManager->setVocoder(editorController
                                    ? editorController->getVocoder()
                                    : nullptr);
    if (editorController)
    {
      editorController->setPitchDetectorType(
          settingsManager->getPitchDetectorType());
      editorController->setSynthesisEngineType(
          settingsManager->getSynthesisEngineType());
      editorController->setDeviceConfig(settingsManager->getDevice(),
                                        settingsManager->getGPUDeviceId());
      editorController->onSynthesisEngineFallback =
          [safeThis = juce::Component::SafePointer<MainComponent>(this)](
              SynthesisEngineType type)
      {
        if (safeThis != nullptr)
          safeThis->parameterPanel.setSynthesisEngine(type);
      };
      // Async: this runs on the message thread while the host opens the
      // editor, and a synchronous load froze the host for seconds.
      if (!editorController->isSelectedPitchDetectorLoaded())
        editorController->reloadInferenceModels(true);
      settingsManager->applySettings();
      refreshRenderDeviceOptions();
    }
  }

  auto *project = getProject();
  pianoRoll.setProject(project);
  pianoRollView.setProject(project);
  parameterPanel.setProject(project);
  if (project)
  {
    toolbar.setTotalTime(project->getAudioData().getDuration());
    toolbar.setLoopEnabled(project->getLoopRange().enabled);
  }
}

void MainComponent::bindUndoManager(PitchUndoManager *manager)
{
  if (!isPluginMode())
    return;
  useUndoManager(manager);
}

void MainComponent::useUndoManager(PitchUndoManager *manager)
{
  if (undoManager && undoManager != manager)
  {
    undoManager->onHistoryChanged = nullptr;
    undoManager->onSoundStepAdded = nullptr;
  }

  undoManager = manager;
  pianoRoll.setUndoManager(undoManager);
  parameterPanel.setUndoManager(undoManager);
  if (menuHandler)
    menuHandler->setUndoManager(undoManager);

  if (undoManager)
  {
    juce::Component::SafePointer<MainComponent> safeThis(this);
    undoManager->onHistoryChanged = [safeThis]()
    {
      if (safeThis != nullptr)
        safeThis->refreshUndoButtons();
    };
    undoManager->onSoundStepAdded = [safeThis](UndoableAction &action)
    {
      if (safeThis != nullptr)
        safeThis->soundStepAdded(action);
    };
    wireDebugJournal(undoManager);
    // The sound the history's first step starts from.
    if (auto *project = getProject(); project != nullptr && !project->getSoundLedger().hasReference())
      trySettleSound();
  }
  refreshUndoButtons();
}

bool MainComponent::historyCanUndo() const
{
  if (!isPluginMode())
    return leadTracks.canUndo();
  return undoManager != nullptr && undoManager->canUndo();
}

bool MainComponent::historyCanRedo() const
{
  if (!isPluginMode())
    return leadTracks.canRedo();
  return undoManager != nullptr && undoManager->canRedo();
}

void MainComponent::refreshUndoButtons()
{
  if (commandManager)
    commandManager->commandStatusChanged();
  toolbar.setUndoRedoEnabled(historyCanUndo(), historyCanRedo());
}

void MainComponent::historyStep(bool back)
{
  if (pendingHistoryStep != 0)
    return; // one is waiting for its lead already
  const auto step = back ? leadTracks.undoTarget() : leadTracks.redoTarget();
  if (step.history == nullptr)
    return;
  if (step.leadId.isNotEmpty() && step.leadId != leadTracks.activeId())
  {
    requestActivate(step.leadId);
    if (leadTracks.activeId() != step.leadId)
    {
      if (pendingActivateId == step.leadId)
        pendingHistoryStep = back ? 1 : 2; // once the render running is done
      return;
    }
  }
  LOG(juce::String("history: ") + (back ? "undo " + step.history->getUndoName()
                                        : "redo " + step.history->getRedoName()) +
      (step.leadId.isEmpty() ? " (song)" : ""));
  bool requiresResynthesis = back ? step.history->undo() : step.history->redo();
  requiresResynthesis = soundAfterStep(*step.history, !back) || requiresResynthesis;
  afterHistoryChange(requiresResynthesis);
  refreshUndoButtons();
}

std::unique_ptr<Project>
MainComponent::exchangeProject(std::unique_ptr<Project> newProject)
{
  if (!isPluginMode() || editorController == nullptr)
    return newProject;

  auto previousProject = editorController->takeProject();
  editorController->setProject(std::move(newProject));

  auto *project = getProject();
  pianoRoll.setProject(project);
  pianoRollView.setProject(project);
  parameterPanel.setProject(project);
  toolbar.setProject(project);
  if (project)
  {
    toolbar.setTotalTime(project->getAudioData().getDuration());
    toolbar.setTransportEnabled(true);
    toolbar.setLoopEnabled(project->getLoopRange().enabled);
    applyCachedHostLoopRange();
    if (hasAnalyzedProject() && !regionActivationFromCanvas &&
        (!pianoRoll.isTrackViewMode() || autoZoomOnFirstProject))
      fitAnalyzedPitchRangeToView(*project);
  }
  repaint();
  return previousProject;
}

void MainComponent::rememberViewInProject(Project &project) const
{
  const auto state = getViewportState();
  project.viewSaved = true;
  project.viewScrollX = state.scrollX;
  project.viewScrollY = state.scrollY;
  project.viewPixelsPerSecond = state.pixelsPerSecond;
  project.viewPixelsPerSemitone = state.pixelsPerSemitone;
  project.playheadSeconds = isPluginMode() ? 0.0 : pianoRoll.getPlayheadTime();
}

void MainComponent::restoreViewFromProject()
{
  auto *project = getProject();
  if (project == nullptr || !project->viewSaved)
    return;
  MainViewViewportState state;
  state.scrollX = project->viewScrollX;
  state.scrollY = project->viewScrollY;
  state.pixelsPerSecond = project->viewPixelsPerSecond;
  state.pixelsPerSemitone = project->viewPixelsPerSemitone;
  state.valid = true;
  restoreViewportState(state);
  // The host owns the transport in plugin mode.
  if (!isPluginMode())
    setPlayhead(juce::jlimit(0.0,
                             static_cast<double>(
                                 project->getAudioData().getDuration()),
                             project->playheadSeconds),
                false);
}

MainViewViewportState MainComponent::getViewportState() const
{
  MainViewViewportState state;
  state.scrollX = pianoRoll.getScrollX();
  state.scrollY = pianoRoll.getScrollY();
  state.pixelsPerSecond = pianoRoll.getPixelsPerSecond();
  state.pixelsPerSemitone = pianoRoll.getPixelsPerSemitone();
  state.valid = true;
  return state;
}

void MainComponent::restoreViewportState(
    const MainViewViewportState &state)
{
  if (!state.valid)
    return;

  // Reopening the editor within a session restores the user's own viewport;
  // do not let a deferred first-project auto-zoom override it.
  autoZoomOnFirstProject = false;
  autoZoomPendingLayout = false;

  pianoRoll.setPixelsPerSecond(state.pixelsPerSecond, false);
  pianoRoll.setPixelsPerSemitone(state.pixelsPerSemitone, 0.0f);
  pianoRoll.setScrollX(state.scrollX);
  pianoRoll.setScrollY(state.scrollY);
  toolbar.setZoom(pianoRoll.getPixelsPerSecond());
  pianoRollView.refreshOverview();
}

void MainComponent::reloadInferenceModels(bool async)
{
  if (!settingsManager || !editorController)
    return;

  editorController->setDeviceConfig(settingsManager->getDevice(),
                                    settingsManager->getGPUDeviceId());
  editorController->reloadInferenceModels(async);
}

void MainComponent::refreshRenderDeviceOptions()
{
  if (settingsManager == nullptr)
    return;

  const auto executionDevice = settingsManager->getDevice();
  parameterPanel.setRenderDeviceOptions(
      GpuDeviceList::getDeviceNames(executionDevice),
      settingsManager->getGPUDeviceId());
}

bool MainComponent::isInferenceBusy() const
{
  if (isLoadingAudio.load())
    return true;
  if (editorController && editorController->isLoading())
    return true;
  if (editorController && editorController->isInferenceBusy())
    return true;
  return false;
}

MainComponent::~MainComponent()
{
  playheadFrames.reset();
  dropLeadVeil();
  pianoRollView.removeMouseListener(&leadVeilBreaker);
  // Finish the network worker before JUCE tears down its networking state.
  stoppingUpdateCheck.store(true);
  if (updateRequest != nullptr)
    updateRequest->cancel();
  if (updateCheckThread.joinable())
    updateCheckThread.join();
  updateRequest.reset();

  noteDragAuditionActive = false;
#if JUCE_MAC
  if (!isPluginMode() && menuHandler)
    juce::MenuBarModel::setMacMainMenu(nullptr);
#else
  if (!isPluginMode() && menuHandler)
  {
    menuBar.setModel(nullptr);
    menuBar.setLookAndFeel(nullptr);
  }
#endif
  removeKeyListener(commandManager->getKeyMappings());
  stopTimer();

  // The Lab plays through the audio device: close it while the device exists.
  polyLabWindow.reset();

  if (auto *audioEngine = editorController
                              ? editorController->getAudioEngine()
                              : nullptr)
  {
    audioEngine->clearCallbacks();
    audioEngine->shutdownAudio();
  }

  if (enableAudioDeviceFlag)
    settingsManager->saveConfig();
}

juce::Point<int> MainComponent::getSavedWindowSize() const
{
  if (settingsManager)
    return {settingsManager->getWindowWidth(),
            settingsManager->getWindowHeight()};
  return {WindowSizing::kDefaultWidth, WindowSizing::kDefaultHeight};
}

void MainComponent::paint(juce::Graphics &g)
{
  g.fillAll(APP_COLOR_BACKGROUND);
}

void MainComponent::paintOverChildren(juce::Graphics &g)
{
  const bool settingsOverlayVisible =
      settingsOverlay != nullptr && settingsOverlay->isVisible();
  // Nor across the welcome screen's or the wizard's card: painted over the
  // children, the line under the toolbar crossed them (the user, 2026-11-27:
  // "looks like a broken picture").
  const bool startScreenVisible = (welcomeOverlay != nullptr && welcomeOverlay->isVisible()) || wizardIsShowing();

  constexpr int scrollBarWidth = 8;
  const int y = toolbar.getBottom();
  if (!settingsOverlayVisible && !startScreenVisible && y < getHeight())
  {
    const int viewLeft = workspace.getX() + workspace.getMainViewX();
    const int viewRight = workspace.getX() + workspace.getMainViewRight();
    g.setColour(theme::grey(0xFF3C3C3Cu));
    g.fillRect(viewLeft, y,
               juce::jmax(0, viewRight - scrollBarWidth - viewLeft), 1);
  }

  // Last, so it covers everything in the window, the settings overlay included.
  if (std::abs(uiBrightnessFactor - 1.0f) > 0.0001f)
  {
    g.setColour(getUiBrightnessOverlayColour(uiBrightnessFactor));
    g.fillAll();
  }
}

void MainComponent::applyUiBrightness(double brightnessPercent)
{
  const auto factor = static_cast<float>(
      juce::jlimit(75.0, 200.0, brightnessPercent) / 100.0);
  if (std::abs(factor - uiBrightnessFactor) < 0.0001f)
    return;

  uiBrightnessFactor = factor;
  repaint();
}

void MainComponent::chooseUiScale(int percent)
{
  if (isPluginMode())
  {
    // The plug-in's own size (the user, 2026-12-03), saved apart from the
    // standalone's. The editor draws this window that much larger in the
    // space the host gives it, after this click has finished (the picker
    // under the mouse changes size); so does every other PitchNet window.
    settingsManager->setPluginUiScalePercent(percent);
    settingsManager->saveConfig();
    veilTheSizeChange();
    showUiScale(settingsManager->getPluginUiScalePercent());
    pluginuiscale::set(percent);
    return;
  }
  settingsManager->setUiScalePercent(percent);
  settingsManager->saveConfig();
  // After this click has finished: the button under the mouse is about to
  // change size.
  juce::MessageManager::callAsync(
      [safeThis = juce::Component::SafePointer<MainComponent>(this), percent]
      {
        if (safeThis == nullptr)
          return;
        safeThis->veilTheSizeChange();
        safeThis->applyUiScale(percent);
      });
}

void MainComponent::chooseColourScheme(theme::Scheme scheme)
{
  settingsManager->setColourScheme(theme::keyOf(scheme));
  settingsManager->saveConfig();
  // After the menu's click has finished: the window as it looks now laid
  // over the new colours and faded out, no hard cut (motion.md).
  juce::MessageManager::callAsync(
      [safeThis = juce::Component::SafePointer<MainComponent>(this), scheme]
      {
        if (safeThis == nullptr)
          return;
        safeThis->veilTheSizeChange();
        theme::setCurrent(scheme);
      });
}

void MainComponent::colourSchemeChanged()
{
  // Chosen in this window or another of this process (two plug-ins): what
  // this one saves, if it ever chose one, is the scheme in force.
  if (settingsManager != nullptr)
    settingsManager->followColourScheme(theme::keyOf(theme::current()));
  repaint();
}

void MainComponent::veilTheSizeChange()
{
  if (getWidth() <= 0 || getHeight() <= 0)
    return;
  sizeVeil = std::make_unique<FadeVeil>(*this);
  sizeVeil->onDone = [this] { sizeVeil.reset(); };
  addAndMakeVisible(*sizeVeil);
  sizeVeil->setBounds(getLocalBounds());
  sizeVeil->start();
  dropStartScreenMotion(); // (the veil holds its frame; the layout changes under it)
}

void MainComponent::veilTheLeadSwitch()
{
  dropLeadVeil();
  if (pianoRollView.getWidth() <= 0 || pianoRollView.getHeight() <= 0 || !pianoRollView.isShowing())
    return;
  // (Test switch: none, to measure the switch without it.)
  static const bool off = juce::SystemStats::getEnvironmentVariable("PITCHNET_NO_LEAD_VEIL", {}) == "1";
  if (off)
    return;
  const double began = juce::Time::getMillisecondCounterHiRes();
  leadVeil = std::make_unique<FadeVeil>(pianoRollView, kLeadSwitchMs, kLeadSwitchCurve);
  LOG("leads: switch picture " + juce::String(juce::Time::getMillisecondCounterHiRes() - began, 1) + " ms");
  leadVeil->onDone = [this] { dropLeadVeil(); };
  pianoRollView.addAndMakeVisible(*leadVeil);
  leadVeil->setBounds(pianoRollView.getLocalBounds());
  leadVeil->start();
  if (!leadVeilBreaker.broken)
  {
    leadVeilBreaker.broken = [this] { dropLeadVeil(); };
    pianoRollView.addMouseListener(&leadVeilBreaker, true);
  }
}

void MainComponent::dropLeadVeil()
{
  if (leadVeil == nullptr)
    return;
  pianoRollView.removeChildComponent(leadVeil.get());
  leadVeil.reset();
}

void MainComponent::clearRecentFiles()
{
  recentFiles.clear();
  if (settingsManager)
  {
    settingsManager->setRecentFiles(recentFiles);
    settingsManager->saveConfig();
  }
  refreshRecentFilesMenu();
  if (welcomeOverlay != nullptr)
  {
    welcomeOverlay->setRecentFiles(recentFiles, settingsManager ? settingsManager->getRecentOpened() : std::map<juce::String, juce::Time>{});
    layOutStartScreen(*welcomeOverlay, welcomeOverlay->naturalCardSize());
  }
}

int MainComponent::shownUiScalePercent() const
{
  if (isPluginMode())
    return pluginuiscale::current();
  return juce::roundToInt(juce::Desktop::getInstance().getGlobalScaleFactor() * 100.0f);
}

void MainComponent::showUiScale(int percent)
{
  if (isPluginMode() && settingsManager != nullptr)
    settingsManager->setPluginUiScalePercent(percent);
  parameterPanel.setUiScale(percent);
  if (welcomeOverlay != nullptr)
    welcomeOverlay->setUiScale(percent);
}

void MainComponent::applyUiScale(int percent)
{
  if (isPluginMode())
    return;

  auto &desktop = juce::Desktop::getInstance();
  const WindowSizing::Constraints constraints;
  auto *window = dynamic_cast<juce::ResizableWindow *>(getTopLevelComponent());

  // The screen in points at 100 %: JUCE reports it divided by the scale in use.
  int fitted = uiscale::snapped(percent);
  {
    const float before = desktop.getGlobalScaleFactor();
    const auto *display = window != nullptr ? WindowSizing::getDisplayForComponent(window)
                                            : WindowSizing::getPrimaryDisplay();
    if (display != nullptr)
      fitted = uiscale::fitting(
          fitted, juce::roundToInt(static_cast<float>(display->userArea.getWidth()) * before),
          juce::roundToInt(static_cast<float>(display->userArea.getHeight()) * before),
          constraints.minWidth, constraints.minHeight);
  }

  // Where the window is on screen, in screen points, before anything moves.
  const float scaleBefore = desktop.getGlobalScaleFactor();
  const auto onScreen = window != nullptr ? window->getBounds().toFloat() * scaleBefore
                                          : juce::Rectangle<float>();

  desktop.setGlobalScaleFactor(uiscale::factor(fitted));
  parameterPanel.setUiScale(fitted);
  if (welcomeOverlay != nullptr)
    welcomeOverlay->setUiScale(fitted);
  LOG("MainComponent: interface size " + juce::String(fitted) + "% (asked " +
      juce::String(percent) + "%)");

  // The window stays where it is on screen, so it now holds fewer (or more)
  // points: keep it no smaller than the layout needs and inside the screen.
  if (window == nullptr)
    return;
  const auto *display = WindowSizing::getDisplayForComponent(window);
  if (display == nullptr)
    return;
  const auto maxBounds = WindowSizing::getMaxBounds(*display);
  window->setResizeLimits(juce::jmin(constraints.minWidth, maxBounds.getWidth()),
                          juce::jmin(constraints.minHeight, maxBounds.getHeight()),
                          maxBounds.getWidth(), maxBounds.getHeight());
  // Back to the same place on screen. setResizeLimits has just re-fitted the
  // window through JUCE's constrainer, which counts the native title bar in
  // screen points against a screen measured in scaled points: at 150 % and
  // 200 % that pushed a window filling the screen down and made it shorter.
  auto bounds = (onScreen / uiscale::factor(fitted)).toNearestInt();
  bounds.setSize(juce::jlimit(juce::jmin(constraints.minWidth, maxBounds.getWidth()),
                              maxBounds.getWidth(), bounds.getWidth()),
                 juce::jlimit(juce::jmin(constraints.minHeight, maxBounds.getHeight()),
                              maxBounds.getHeight(), bounds.getHeight()));
  // A start screen showing: grow the window so its card keeps its full size,
  // as far as the screen allows (the content, under the title bar).
  std::optional<juce::Point<int>> card;
  if (welcomeOverlay != nullptr && welcomeOverlay->isVisible())
    card = welcomeOverlay->naturalCardSize();
  else if (wizardIsShowing())
    card = juce::Point<int>(kWizardCardWidth, kWizardCardHeight);
  auto limit = maxBounds;
  if (card.has_value())
    if (auto *peer = window->getPeer())
      if (const auto frame = peer->getFrameSizeIfPresent()) // in screen points
        limit = limit.withTrimmedTop(juce::roundToInt(static_cast<float>(frame->getTop()) /
                                                      uiscale::factor(fitted)));
  if (card.has_value())
    bounds = WindowSizing::grownToHold(bounds, WindowSizing::startScreenRoom(*card), limit);
  window->setBounds(bounds.constrainedWithin(maxBounds));
}

void MainComponent::resized()
{
  if (sizeVeil != nullptr) // over the whole window, whatever its size in points now
    sizeVeil->setBounds(getLocalBounds());
  dropStartScreenMotion(); // its pictures are of the old layout
  dropLeadVeil();
  if (auto *project = getProject(); project && getWidth() > 0 && getHeight() > 0)
  {
    project->uiWidth = getWidth();
    project->uiHeight = getHeight();
  }
  auto bounds = getLocalBounds();

#if !JUCE_MAC
  // Menu bar at top for non-mac platforms
  if (!isPluginMode() && menuHandler)
    menuBar.setBounds(bounds.removeFromTop(24));
#endif

  // Toolbar
  toolbar.setBounds(bounds.removeFromTop(60));

  // Workspace takes remaining space (includes piano roll, panels, and sidebar)
  workspace.setBounds(bounds);

  if (settingsOverlay)
    settingsOverlay->setBounds(getLocalBounds());
  if (welcomeOverlay)
    layOutStartScreen(*welcomeOverlay, welcomeOverlay->naturalCardSize());
  if (wizardOverlay)
    layOutStartScreen(*wizardOverlay, juce::Point<int>(kWizardCardWidth, kWizardCardHeight));

  analysisBackdrop.setBounds(getLocalBounds());
  analysisProgressPopup.setBounds(getLocalBounds().withSizeKeepingCentre(399, 98));

  if (enableAudioDeviceFlag && settingsManager)
    settingsManager->setWindowSize(getWidth(), getHeight());

  alignTrackListToLane();

  // Plug-in editors attach their project before the host gives them a size,
  // so an auto-zoom requested then is applied on the first real layout.
  if (autoZoomPendingLayout && pianoRoll.getVisibleContentHeight() > 0)
  {
    autoZoomPendingLayout = false;
    if (auto *project = getProject())
      fitAnalyzedPitchRangeToView(*project);
  }
}

void MainComponent::mouseDown(const juce::MouseEvent &e)
{
  juce::ignoreUnused(e);
}

void MainComponent::mouseDrag(const juce::MouseEvent &e)
{
  juce::ignoreUnused(e);
}

void MainComponent::mouseDoubleClick(const juce::MouseEvent &e)
{
  juce::ignoreUnused(e);
}

void MainComponent::runTooltipScript()
{
  static auto points = juce::StringArray::fromTokens(
      juce::SystemStats::getEnvironmentVariable("PITCHNET_TOOLTIP_AT", {}), " ", "");
  points.removeEmptyStrings();
  if (points.isEmpty() || isPluginMode() || tooltipWindow == nullptr || !isShowing())
    return;
  const auto xy = juce::StringArray::fromTokens(points[0], ",", "");
  points.remove(0);
  const juce::Point<float> pointer(xy[0].getFloatValue(), xy[1].getFloatValue());
  const float global = juce::Desktop::getInstance().getGlobalScaleFactor();
  // The mouse as JUCE reports it: in the global scale.
  tooltipWindow->displayTip((pointer / global).roundToInt(), TR("handle.tilt_pivot"));
  const float scale = tooltipWindow->getDesktopScaleFactor();
  const auto landed = tooltipWindow->getBounds().toFloat() * scale;
  juce::String peer = "none";
  if (auto *p = tooltipWindow->getPeer())
    peer = p->getBounds().toString();
  LOG("tooltip check: pointer " + pointer.toString() + " -> tip " + landed.toString() +
      " (screen points; window scale " + juce::String(scale) + ", global " + juce::String(global) +
      ", peer " + peer + ")");
}

void MainComponent::runAuditionScript()
{
  static auto range = juce::StringArray::fromTokens(
      juce::SystemStats::getEnvironmentVariable("PITCHNET_AUDITION_CHECK", {}), ",", "");
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  if (range.size() < 2 || isPluginMode() || engine == nullptr || getProject() == nullptr ||
      engine->getDuration() <= 0.0 || isPlaying || previewRegionActive)
    return;
  const double start = range[0].getDoubleValue(), end = range[1].getDoubleValue();
  const juce::String then = range.size() > 2 ? range[2] : juce::String();
  range.clear();
  // A cursor position kept from before, past the stretch's end: what used to
  // finish an audition as soon as it began.
  pendingCursorTime.store(end + 5.0);
  hasPendingCursorUpdate.store(true);
  LOG("audition check: " + juce::String(start, 3) + "-" + juce::String(end, 3) +
      " s with a stale cursor at " + juce::String(end + 5.0, 3) + " s");
  previewNoteRegion(secondsToFrames(static_cast<float>(start)),
                    secondsToFrames(static_cast<float>(end)));
  if (then.isEmpty())
    return;

  // What the window and the engine are at, at a moment of the check.
  juce::Component::SafePointer<MainComponent> safe(this);
  const auto say = [safe](const juce::String &when) {
    auto *audio = safe != nullptr && safe->editorController
                      ? safe->editorController->getAudioEngine()
                      : nullptr;
    if (audio == nullptr)
      return;
    LOG("audition check: " + when + ": transport " +
        juce::String(safe->isPlaying ? "playing" : "stopped") + ", engine " +
        juce::String(audio->isPlaying() ? "playing" : "paused") + ", stretch " +
        juce::String(audio->isPlayingRange() ? "sounding" : "over") + ", audition " +
        juce::String(safe->previewRegionActive ? "on" : "off") + ", held note " +
        juce::String(safe->noteDragAuditionActive ? "on" : "off") + ", engine at " +
        juce::String(audio->getPosition(), 3) + " s");
  };
  const auto after = [](int ms, std::function<void()> step) {
    juce::Timer::callAfterDelay(ms, std::move(step));
  };
  after(150, [safe, say, then, start] {
    if (safe == nullptr)
      return;
    say("before " + then);
    if (then == "play")
    {
      // As the space bar (CommandIDs::playPause).
      if (safe->isPlaying)
        safe->pause();
      else
        safe->play();
    }
    else if (then == "hold" && safe->getProject() != nullptr)
    {
      // As a note pressed and held, 400 ms.
      const int from = secondsToFrames(static_cast<float>(start));
      for (const auto &note : safe->getProject()->getNotes())
        if (!note.isRest() && note.getEndFrame() > from)
        {
          LOG("audition check: holding the note at frames " +
              juce::String(note.getStartFrame()) + "-" + juce::String(note.getEndFrame()) +
              (safe->dragAuditionEnabled ? "" : " (live audition is off: nothing sounds)"));
          safe->auditionDraggedNote(note);
          break;
        }
      juce::Timer::callAfterDelay(400, [safe, say] {
        if (safe == nullptr)
          return;
        say("held");
        safe->finishDraggedNoteAudition();
        say("let go");
      });
    }
    say("right after " + then);
  });
  after(250, [say, then] { say("100 ms after " + then); });
  after(650, [say, then] { say("500 ms after " + then); });
  after(1400, [say, then] {
    say("at the end of " + then);
    LOG("audition check: done");
  });
}

// PITCHNET_PLAYHEAD_TIMER=1: the playhead as it moved until 2026-12-03, put
// on the last reported position by the 60 Hz timer. For measuring one
// against the other; nothing in the App sets it.
static bool playheadByTimer()
{
  static const bool on =
      juce::SystemStats::getEnvironmentVariable("PITCHNET_PLAYHEAD_TIMER", {}).isNotEmpty();
  return on;
}

bool MainComponent::transportRunning() const
{
  if (isPluginMode())
    return isPlaying;
  // A note held and dragged loops on its own (beginAuditionLoop): the
  // engine plays, the song's position stands still and is not reported.
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  return engine != nullptr && engine->isPlaying() && !engine->isAuditioning();
}

void MainComponent::heardPosition(double seconds)
{
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  // The engine's position as it is now: one posted before a jump, a stop or
  // the end of the song, and heard after it, is not where playback is.
  if (!isPluginMode() && engine != nullptr)
    seconds = engine->getPosition();
  pendingCursorTime.store(seconds);
  if (playheadByTimer() || !transportRunning())
  {
    // Not playing: the cursor is put there by the timer, as it is.
    playheadClock.hold();
    hasPendingCursorUpdate.store(true);
    return;
  }
  // Playing: the frames move the cursor, from this report on.
  playheadClock.report(seconds, juce::Time::getMillisecondCounterHiRes());
}

void MainComponent::playheadFrame()
{
  if (playheadByTimer())
    return;
  if (!transportRunning())
  {
    playheadClock.hold();
    return;
  }
  if (!playheadClock.running())
    return; // nothing heard since it began: the cursor is where it was put
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  if (!isPluginMode() && engine != nullptr)
    playheadClock.setEnd(engine->getPlaybackEnd());
  pendingCursorTime.store(playheadClock.at(juce::Time::getMillisecondCounterHiRes()));
  hasPendingCursorUpdate.store(true);
  (void)applyCursorUpdate();
}

bool MainComponent::applyCursorUpdate()
{
  if (hasPendingCursorUpdate.load())
  {
    double position = pendingCursorTime.load();
    hasPendingCursorUpdate.store(false);

    if (previewRegionActive)
    {
      if (isPluginMode())
      {
        // ARA editor preview is driven locally below; host stopped/position
        // updates should not interrupt or move that preview.
      }
      else if (!previewStillPlaying())
      {
        // The engine stops on the stretch's end (playRangeOnce). Asked of
        // the engine, not of the position: a position kept from before the
        // audition began could be past its end and finish it at once.
        finishPreviewRegion(true);
        return true;
      }
      else
      {
        pianoRoll.setPreviewPlaybackPosition(position);
        if (playheadWatched)
          previewSeen.see(position);
        return true;
      }
    }

    if (!previewRegionActive || !isPluginMode())
    {
      pianoRoll.setCursorTime(position);
      if (playheadWatched)
        playheadSeen.see(position);
      // The plug-in's toolbar shows this time, to the millisecond: while the
      // frames move the cursor it is written at the timer's rate, as it was.
      if (!isPluginMode() || !playheadClock.running())
        toolbar.setCurrentTime(position);

      // Follow playback: scroll to keep cursor visible
      const bool suppressPlaybackFollow =
          juce::Time::getMillisecondCounterHiRes() <
          suppressPlaybackFollowUntilMs;
      if (isPlaying && toolbar.isFollowPlayback() && !suppressPlaybackFollow)
      {
        float cursorX =
            static_cast<float>(position * pianoRoll.getPixelsPerSecond());
        float viewWidth =
            static_cast<float>(pianoRoll.getVisibleContentWidth());
        float scrollX = static_cast<float>(pianoRoll.getScrollX());

        // If cursor is outside visible area, scroll to center it
        if (cursorX < scrollX || cursorX > scrollX + viewWidth)
        {
          double newScrollX =
              std::max(0.0, static_cast<double>(cursorX - viewWidth * 0.3f));
          pianoRoll.setScrollX(newScrollX);
        }
      }
    }
  }

  return false;
}

void MainComponent::timerCallback()
{
  alignTrackListToLane(); // the panels slide and fold without telling the window
  refreshToolbarKey();
  refreshToolbarLocators(); // dragged on the ruler, set with P, or another lead's
  if (leadLoadTotal > 0)
    continueLeadLoad(); // a session's leads, one after another
  if (++leadScriptTicks >= 30)
  {
    leadScriptTicks = 0;
    runLeadScript();
    runWizardScript();
    runTooltipScript();
    runAuditionScript();
    // The A4 reference, tempo, time signature and grid are the song's: the
    // panel and the ruler set them on the lead on the canvas.
    if (!isPluginMode())
    {
      leadTracks.syncSettingsFromCanvas();
      leadTracks.syncLocatorsFromCanvas();
    }
  }
  dispatchPendingDragAudition();
  runPlayheadScript();

  // Debug recording: a new render swapped in while playing (AudioEngine).
  if (auto *engine = editorController ? editorController->getAudioEngine() : nullptr)
  {
    const auto swap = engine->getSwapReport();
    if (swap.count != lastJournalSwapCount)
    {
      lastJournalSwapCount = swap.count;
      if (auto *project = getProject())
        project->getDebugJournal().recordEvent(
            "swap", "new audio swapped in while playing", swap.positionSeconds,
            juce::String::formatted("waited %.2f s for the playhead to leave the re-rendered part%s",
                                    swap.waitedSeconds,
                                    swap.forcedInside ? "; gave up, crossfaded inside it" : ""));
    }
  }

  // The open project's name: the standalone's in its title bar (the user,
  // 2026-11-30: the toolbar had no room; each track's recording is on its
  // card), the plug-in's on the toolbar as before.
  if (isPluginMode())
  {
    toolbar.setDocumentName(documentFile());
    toolbar.setSourceFile({}); // the host's audio has no path
  }
  else
  {
    toolbar.setDocumentName({});
    toolbar.setSourceFile({});
    const auto *open = getProject();
    const auto title = windowtitle::text(session.getFile(), open != nullptr ? open->getProjectFilePath() : juce::File{},
                                         hasAnalyzedProject(), TR("title.untitled"));
    if (auto *peer = getTopLevelComponent() != nullptr ? getTopLevelComponent()->getPeer() : nullptr)
      PlatformUtils::showTitle(peer->getNativeHandle(), title.toRawUTF8());
  }

  // The cursor on a position waiting for it. While it plays the frames move
  // it (playheadFrame); when none come - the window hidden, a host that
  // sends none - this timer does, as it always did.
  if (juce::Time::getMillisecondCounterHiRes() - lastScreenRefreshMs > 50.0)
    playheadFrame();
  if (isPluginMode() && playheadClock.running())
    toolbar.setCurrentTime(pianoRoll.getCursorTime());
  if (applyCursorUpdate())
    return;

  if (previewRegionActive && isPluginMode())
  {
    const double elapsedSeconds =
        (juce::Time::getMillisecondCounterHiRes() -
         previewRegionWallClockStartMs) /
        1000.0;
    const double previewDuration =
        std::max(0.0, previewRegionEndTime - previewRegionStartTime);
    // The host began to play (its own space bar: the window is only told):
    // the audition is over, and the playback goes on (AuditionShape.h).
    if (auditionshape::hostTookOver(
            isPlaying, previewRegionWasProjectPlaying,
            (juce::Time::getMillisecondCounterHiRes() - hostPlayingSinceMs) / 1000.0))
    {
      finishPreviewRegion(false);
    }
    else if (previewDuration > 0.0)
    {
      if (elapsedSeconds >= previewDuration)
      {
        pianoRoll.setPreviewPlaybackPosition(previewRegionEndTime);
        // The host began to play it a little after it was asked to: stopped
        // on the note's length alone, its end was cut off (2026-12-04, the
        // user in Cubase: the headphone audition ended with a hard cut).
        const bool sounding =
            onIsBackendPreviewSounding && onIsBackendPreviewSounding();
        if (auditionshape::onceOver(elapsedSeconds, previewDuration, sounding))
          finishPreviewRegion(true);
      }
      else
      {
        pianoRoll.setPreviewPlaybackPosition(previewRegionStartTime +
                                            elapsedSeconds);
      }
    }
  }

  // A session's leads: the bar stays up between two of them (it flashed
  // for each), unless a window asks something.
  const bool betweenLeads = !isLoadingAudio.load() && showingLeadLoad() && fileChooser == nullptr &&
                            juce::ModalComponentManager::getInstance()->getNumModalComponents() == 0;
  if (isLoadingAudio.load() || betweenLeads)
  {
    const double target = showingLeadLoad() ? leadLoadBar(loadingProgress.load()) : loadingProgress.load();
    if (target < shownLoadingProgress)
      shownLoadingProgress = target;
    else
      shownLoadingProgress += (target - shownLoadingProgress) * 0.2;
    const auto progress = static_cast<float>(shownLoadingProgress);

    juce::String msg;
    {
      const juce::ScopedLock sl(loadingMessageLock);
      msg = loadingMessage;
    }

    toolbar.hideProgress();
    if (showingLeadLoad())
      analysisProgressPopup.setTitle(loadingProjectTitle()); // between two as well
    showAnalysisProgress(progress);
    lastLoadingMessage = msg.isNotEmpty() ? msg : juce::String("…");

    return;
  }

  if (lastLoadingMessage.isNotEmpty())
  {
    toolbar.hideProgress();
    hideAnalysisProgress();
    lastLoadingMessage.clear();
  }
}

bool MainComponent::keyPressed(const juce::KeyPress &key,
                               juce::Component * /*originatingComponent*/)
{
  // All keyboard shortcuts are now handled by ApplicationCommandManager
  // This method is kept for potential future non-command keyboard handling
  juce::ignoreUnused(key);
  return false;
}

juce::String MainComponent::projectSaveSnapshot() const
{
  auto *project = getProject();
  if (!project)
    return {};
  return sessionsave::trackSnapshot(*project);
}

void MainComponent::requestClose(std::function<void()> onClose)
{
  if (closePromptActive || fileChooser != nullptr || isLoadingAudio.load())
    return;

  if (!hasUnsavedChanges())
  {
    onClose();
    return;
  }
  closePromptActive = true;
  juce::Component::SafePointer<MainComponent> safeThis(this);
  auto handleResult = [safeThis, onClose = std::move(onClose)](int result) {
            if (safeThis == nullptr)
              return;
            if (result == 1)
            {
              safeThis->saveProject(false, [safeThis, onClose](bool success) {
                if (safeThis == nullptr)
                  return;
                safeThis->closePromptActive = false;
                if (success)
                  onClose();
              });
            }
            else
            {
              safeThis->closePromptActive = false;
              if (result == 2)
                onClose();
            }
          };

#if JUCE_MAC
  // JUCE presents an NSAlert sheet attached to the standalone window.
  // NativeMessageBox returns button indices; the custom popup uses 1/2/0.
  juce::NativeMessageBox::showAsync(
      juce::MessageBoxOptions()
          .withIconType(juce::MessageBoxIconType::QuestionIcon)
          .withTitle(TR("dialog.unsaved_title"))
          .withMessage(TR("dialog.unsaved_message"))
          .withButton(TR("dialog.save"))
          .withButton(TR("dialog.dont_save"))
          .withButton(TR("dialog.cancel"))
          .withAssociatedComponent(this),
      [handleResult = std::move(handleResult)](int buttonIndex) {
        handleResult(buttonIndex == 0 ? 1 : buttonIndex == 1 ? 2 : 0);
      });
#else
  auto *popup = new UnsavedProjectPopup(*this);
  popup->enterModalState(
      true, juce::ModalCallbackFunction::create(std::move(handleResult)), true);
#endif
}

// saveProject is in Main/MainComponent_Session.cpp.

void MainComponent::openFile()
{
  if (!juce::MessageManager::getInstance()->isThisTheMessageThread())
  {
    juce::Component::SafePointer<MainComponent> safeThis(this);
    juce::MessageManager::callAsync([safeThis]()
                                    {
      if (safeThis != nullptr)
        safeThis->openFile(); });
    return;
  }

  // Prevent re-triggering while dialog is open
  if (fileChooser != nullptr)
    return;

  // The plugin takes its audio from the host, so it opens projects only.
  fileChooser = std::make_unique<juce::FileChooser>(
      TR("dialog.select_audio"), juce::File{},
      isPluginMode() ? juce::String("*.pitchnet")
                     : "*." + SessionSerializer::extension() + ";*.pitchnet;" + audiofiles::patterns());

  auto chooserFlags = juce::FileBrowserComponent::openMode |
                      juce::FileBrowserComponent::canSelectFiles;

  juce::Component::SafePointer<MainComponent> safeThis(this);
  fileChooser->launchAsync(
      chooserFlags, [safeThis](const juce::FileChooser &fc)
      {
        if (safeThis == nullptr)
          return;

        auto file = fc.getResult();
        safeThis->fileChooser.reset(); // Allow next dialog to open
        if (file.existsAsFile()) {
          if (safeThis->isPluginMode() && !file.hasFileExtension("pitchnet"))
            return;
          safeThis->confirmThenOpen(file);
        } });
}

void MainComponent::openMidiReference()
{
  if (fileChooser != nullptr)
    return;

  fileChooser = std::make_unique<juce::FileChooser>(
      TR("dialog.open_midi_reference"), juce::File{}, "*.mid;*.midi");
  const auto flags = juce::FileBrowserComponent::openMode |
                     juce::FileBrowserComponent::canSelectFiles;
  fileChooser->launchAsync(flags,
      [safeThis = juce::Component::SafePointer<MainComponent>(this)](const juce::FileChooser& chooser)
      {
        if (!safeThis)
          return;

        const auto file = chooser.getResult();
        safeThis->fileChooser.reset();
        if (file == juce::File{})
          return;

        juce::FileInputStream input(file);
        auto tracks = input.openedOk() ? MidiReference::readTracks(input)
                                      : std::vector<MidiReference::Track>{};
        if (tracks.empty())
        {
          StyledMessageBox::show(safeThis.getComponent(), TR("dialog.open_failed"),
              TR("dialog.midi_reference_read_failed"), StyledMessageBox::WarningIcon);
          return;
        }

        safeThis->parameterPanel.setMidiReference(file.getFileName(), std::move(tracks));
      });
}

void MainComponent::refreshRecentFilesMenu()
{
  if (menuHandler)
    menuHandler->setRecentFiles(recentFiles);
  if (menuHandler)
    menuHandler->menuItemsChanged();
}

void MainComponent::addRecentFile(const juce::File &file)
{
  if (!file.existsAsFile())
    return;

  const auto fullPath = file.getFullPathName();
  recentFiles.removeString(fullPath);
  recentFiles.insert(0, fullPath);

  constexpr int kMaxRecentFiles = 10;
  while (recentFiles.size() > kMaxRecentFiles)
    recentFiles.remove(recentFiles.size() - 1);

  if (settingsManager)
  {
    settingsManager->setLastFilePath(file);
    settingsManager->setRecentFiles(recentFiles);
    settingsManager->setRecentOpened(fullPath, juce::Time::getCurrentTime());
    settingsManager->saveConfig();
  }
  refreshRecentFilesMenu();
}

void MainComponent::refreshLocalisedText()
{
  // Command names and categories are read back from the string table every
  // time JUCE asks for them, so the menus only need to be told to reread.
  if (commandManager)
    commandManager->commandStatusChanged();

  if (menuHandler)
  {
    menuHandler->menuItemsChanged();

#if JUCE_MAC
    if (!isPluginMode())
    {
      macExtraAppleMenuItems = menuHandler->getMacExtraAppleMenu();
      juce::MenuBarModel::setMacMainMenu(menuHandler.get(),
                                         &macExtraAppleMenuItems);
    }
#endif
  }

  resized();
  repaint();
}

void MainComponent::openRecentFile(const juce::File &file)
{
  if (!file.existsAsFile())
  {
    StyledMessageBox::show(this, TR("dialog.recent_missing"),
                           TR("dialog.file_not_found") + "\n" +
                               file.getFullPathName(),
                           StyledMessageBox::WarningIcon);
    recentFiles.removeString(file.getFullPathName());
    if (settingsManager)
    {
      settingsManager->setRecentFiles(recentFiles);
      settingsManager->saveConfig();
    }
    refreshRecentFilesMenu();
    if (welcomeOverlay != nullptr && welcomeOverlay->isVisible())
      welcomeOverlay->setRecentFiles(recentFiles, settingsManager ? settingsManager->getRecentOpened() : std::map<juce::String, juce::Time>{});
    return;
  }

  confirmThenOpen(file);
}

// openProjectFile and loadAudioFile implementations are in Main/MainComponent_ProjectIO.cpp

void MainComponent::analyzeAudio()
{
  auto *project = getProject();
  if (!project || !editorController)
    return;

  juce::Component::SafePointer<MainComponent> safeThis(this);
  editorController->analyzeAudioAsync(
      [safeThis](Project &projectRef)
      {
        if (safeThis == nullptr)
          return;
        safeThis->pianoRoll.setProject(&projectRef);
        safeThis->pianoRollView.setProject(&projectRef);
        safeThis->fitAnalyzedPitchRangeToView(projectRef);
        safeThis->pianoRoll.repaint();

        // Analysis may have fallen back to CPU inference and taken the
        // synthesis engine with it. Keep the panel in step with whatever is
        // actually rendering (the device row shows only for the vocoder).
        if (safeThis->editorController != nullptr)
          safeThis->parameterPanel.setSynthesisEngine(
              safeThis->editorController->getSynthesisEngineType());
      },
      [safeThis]()
      {
        if (safeThis == nullptr)
          return;
        safeThis->notifyProjectDataChanged();
      });
}

void MainComponent::analyzeAudio(
    Project &targetProject,
    const std::function<void(double, const juce::String &)> &onProgress,
    std::function<void()> onComplete)
{
  if (editorController)
  {
    editorController->analyzeAudio(targetProject, onProgress, onComplete);
  }
}

void MainComponent::fitAnalyzedPitchRangeToView()
{
  if (auto *project = getProject(); project != nullptr && hasAnalyzedProject())
    fitAnalyzedPitchRangeToView(*project);
}

void MainComponent::fitAnalyzedPitchRangeToView(Project &project)
{
  autoZoomOnFirstProject = false;
  if (pianoRoll.getVisibleContentHeight() <= 0)
  {
    autoZoomPendingLayout = true;
    return;
  }
  autoZoomPendingLayout = false;

  float minMidi = std::numeric_limits<float>::max();
  float maxMidi = std::numeric_limits<float>::lowest();

  for (const auto &note : project.getNotes())
  {
    if (note.isRest())
      continue;

    const float midi = note.getAdjustedMidiNote();
    if (!std::isfinite(midi))
      continue;

    minMidi = std::min(minMidi, midi);
    maxMidi = std::max(maxMidi, midi);
  }

  if (minMidi == std::numeric_limits<float>::max())
  {
    const auto &f0 = project.getAudioData().f0;
    for (float freq : f0)
    {
      if (freq <= 50.0f || !std::isfinite(freq))
        continue;

      const float midi = freqToMidi(freq);
      if (!std::isfinite(midi))
        continue;

      minMidi = std::min(minMidi, midi);
      maxMidi = std::max(maxMidi, midi);
    }
  }

  if (minMidi != std::numeric_limits<float>::max() && maxMidi >= minMidi)
  {
    maxMidi = std::min(maxMidi + 1.0f, static_cast<float>(MAX_MIDI_NOTE));
    pianoRoll.fitPitchRangeToView(minMidi, maxMidi);
  }
}

// What an export is named after, and the folder it is first offered in: the
// project's own file once there is one, its recording until then. It used
// to be the recording first - a project named for its edit ("v18 + fixes")
// exported under the recording's name, and a WAV export was offered over
// the recording itself.
static juce::File exportNamedAfter(const Project &project)
{
  if (project.getProjectFilePath().existsAsFile())
    return project.getProjectFilePath();
  if (project.getFilePath().existsAsFile())
    return project.getFilePath();
  return {};
}

void MainComponent::exportFile()
{
  if (!juce::MessageManager::getInstance()->isThisTheMessageThread())
  {
    juce::Component::SafePointer<MainComponent> safeThis(this);
    juce::MessageManager::callAsync([safeThis]()
                                    {
      if (safeThis != nullptr)
        safeThis->exportFile(); });
    return;
  }

  auto *project = getProject();
  if (!project)
    return;

  // Prevent re-triggering while dialog is open
  if (fileChooser != nullptr)
    return;

  const auto &exportAudio = project->getAudioData();
  const int inputSampleRate = exportAudio.sourceSampleRate > 0
                                  ? exportAudio.sourceSampleRate
                                  : exportAudio.sampleRate;
  juce::Component::SafePointer<MainComponent> safeThis(this);
  // With reference tracks beside the voice (the standalone), the dialog
  // asks which track: the voice, one of them, or all as they play together.
  const auto exportReferences = [safeThis]() {
    std::vector<ExportHelper::ExportReference> references;
    if (safeThis == nullptr || safeThis->isPluginMode())
      return references;
    int place = 0;
    for (const auto &track : safeThis->session.getTracks())
    {
      ++place;
      if (!track.isReference() || !track.hasFile())
        continue;
      ExportHelper::ExportReference reference;
      reference.id = track.id;
      reference.name = track.name.isNotEmpty() ? track.name : TR("mixer.track_n").replace("{n}", juce::String(place));
      reference.file = track.file;
      reference.gainDb = track.gainDb;
      reference.heard = safeThis->session.isAudible(track);
      references.push_back(std::move(reference));
    }
    return references;
  };
  // The leads with something in them (the standalone), in the list's order.
  const auto exportLeads = [safeThis]() {
    std::vector<ExportHelper::ExportLead> leads;
    if (safeThis == nullptr || safeThis->isPluginMode())
      return leads;
    for (const auto &[id, project] : safeThis->leadTracks.projectsWithContent())
    {
      const auto *track = safeThis->session.find(id);
      leads.push_back({id,
                       track != nullptr && track->name.isNotEmpty() ? track->name
                                                                    : project->getFilePath().getFileNameWithoutExtension(),
                       id == safeThis->leadTracks.activeId()});
    }
    return leads;
  };
  ExportHelper::ExportChoices choices;
  choices.references = exportReferences();
  choices.leads = exportLeads();
  if (!isPluginMode())
  {
    const auto &locators = session.getLocators();
    choices.offerRange = true;
    choices.locatorsUsable = locators.set && locators.right > locators.left;
  }
  ExportHelper::showExportSettingsDialogAsync(
      this, inputSampleRate, settingsManager->getExportSettings(),
      [safeThis, exportReferences, exportLeads](std::optional<ExportHelper::ExportSettings> exportSettings)
      {
        if (safeThis == nullptr || !exportSettings.has_value())
          return;

        safeThis->settingsManager->setExportSettings(*exportSettings);
        safeThis->settingsManager->saveConfig();

        auto performExport = [safeThis, exportSettings, exportReferences](const juce::File &targetFile)
        {
          if (safeThis == nullptr)
            return;

          auto *activeProject = safeThis->getProject();
          if (!activeProject)
            return;

          auto file = targetFile;
          const auto extension = ExportHelper::getFormatExtension(exportSettings->format);
          if (file.getFileExtension().isEmpty())
            file = file.withFileExtension(extension);

          // Each lead asked for: its recording at its own rate with the
          // edits in (spec Q5), so exporting at the recording's rate
          // converts nothing unedited - the one asked for alone, or every
          // lead for the whole (none for a reference track alone).
          std::vector<std::unique_ptr<juce::AudioBuffer<float>>> voiceBuffers;
          std::vector<ExportHelper::ExportVoice> voices;
          const auto addVoice = [&](const juce::String &id, const Project &project, bool active) {
            ExportHelper::ExportVoice voice;
            voice.id = id;
            voice.active = active;
            const auto *track = safeThis->isPluginMode() || id.isEmpty() ? nullptr : safeThis->session.find(id);
            voice.gainDb = track != nullptr ? track->gainDb : 0.0f;
            voice.heard = track == nullptr || safeThis->session.isAudible(*track);
            const bool wanted =
                exportSettings->track == ExportHelper::ExportTrack::mix ||
                (exportSettings->track == ExportHelper::ExportTrack::voice &&
                 (exportSettings->trackId.isEmpty() ? active : exportSettings->trackId == id));
            if (wanted)
            {
              auto playback = sourceaudio::build(project.getAudioData());
              voiceBuffers.push_back(std::make_unique<juce::AudioBuffer<float>>(std::move(playback.audio)));
              voice.audio = voiceBuffers.back().get();
              voice.rate = playback.sampleRate;
            }
            voices.push_back(std::move(voice));
          };
          const auto leads = safeThis->isPluginMode()
                                 ? std::vector<std::pair<juce::String, const Project *>>{}
                                 : safeThis->leadTracks.projectsWithContent();
          if (leads.empty())
            addVoice(safeThis->isPluginMode() ? juce::String() : safeThis->leadTracks.activeId(), *activeProject, true);
          for (const auto &[id, project] : leads)
            addVoice(id, *project, id == safeThis->leadTracks.activeId());
          // The reference tracks and every fader, mute and solo, as they are
          // now: for one track alone or the whole.
          const auto references = exportReferences();
          const auto &locators = safeThis->session.getLocators();
          const double rangeStart = safeThis->isPluginMode() ? 0.0 : locators.left;
          const double rangeEnd = safeThis->isPluginMode() ? 0.0 : locators.right;

          safeThis->toolbar.showProgress(TR("progress.exporting_audio"));
          safeThis->toolbar.setProgress(-1.0f);
          safeThis->toolbar.setEnabled(false);

          std::thread([safeThis, settings = *exportSettings, file = std::move(file),
                       voiceBuffers = std::move(voiceBuffers), voices, references, rangeStart, rangeEnd]() mutable
                      {
            juce::String error;
            bool success = false;

            do {
              // The track asked for, at the channels and rate asked for
              // (ExportHelper::buildExportAudio).
              auto built = ExportHelper::buildExportAudio(settings, voices, references, rangeStart, rangeEnd);
              if (built.error.isNotEmpty())
              {
                error = built.error;
                break;
              }
              juce::AudioBuffer<float> exportBuffer = std::move(built.audio);

              if (file.existsAsFile() && !file.deleteFile()) {
                error = TR("dialog.failed_delete") + "\n" + file.getFullPathName();
                break;
              }

              auto fileStream = std::make_unique<juce::FileOutputStream>(file);
              if (!fileStream || !fileStream->openedOk()) {
                error = TR("dialog.failed_open") + "\n" + file.getFullPathName();
                break;
              }
              std::unique_ptr<juce::OutputStream> outputStream = std::move(fileStream);

              juce::AudioFormatManager formatManager;
              formatManager.registerBasicFormats();
              auto *format = ExportHelper::findFormatForExtension(
                  formatManager, ExportHelper::getFormatExtension(settings.format));
              if (!format) {
                error = TR("error.no_exporter") + " " +
                        ExportHelper::getFormatDisplayName(settings.format);
                break;
              }

              auto writerOptions = juce::AudioFormatWriterOptions{}
                                       .withSampleRate(settings.sampleRate)
                                       .withNumChannels(exportBuffer.getNumChannels())
                                       .withBitsPerSample(settings.bitsPerSample);
              constexpr int ogg192KbpsQualityOption = 6;
              if (settings.format == ExportHelper::ExportFormat::ogg)
                writerOptions = writerOptions.withQualityOptionIndex(
                    ogg192KbpsQualityOption);

              auto writer = format->createWriterFor(outputStream, writerOptions);
              if (!writer) {
                error = TR("dialog.failed_create_writer") + "\n" +
                        file.getFullPathName();
                break;
              }

              // Rounded to the file's own steps, with TPDF dither at 16
              // bits (Utils/Requantize.h).
              success = requantize::write(*writer, exportBuffer, settings.bitsPerSample);
              writer->flush();
              writer.reset();
              if (!success) {
                error = TR("dialog.failed_write") + "\n" + file.getFullPathName();
                break;
              }
            } while (false);

            juce::MessageManager::callAsync([safeThis, success, error]() {
              if (safeThis == nullptr)
                return;
              safeThis->toolbar.setEnabled(true);
              safeThis->toolbar.hideProgress();
              if (!success) {
                StyledMessageBox::show(
                    safeThis.getComponent(), TR("dialog.export_failed"), error,
                    StyledMessageBox::WarningIcon);
              }
            }); })
              .detach();
        };

        if (safeThis->fileChooser != nullptr)
          return;

        juce::File defaultFile;
        if (!safeThis->isPluginMode())
        {
          if (auto *activeProject = safeThis->getProject())
          {
            defaultFile = exportNamedAfter(*activeProject);

            // Save dialogs need a full file path to initialise both the folder
            // and filename consistently across native platform backends.
            // A reference track and the whole go under their own names, not
            // offered over the voice's export.
            defaultFile = ExportHelper::exportFileFor(defaultFile, *exportSettings, exportReferences(), exportLeads(),
                                                      safeThis->session.getFile().existsAsFile()
                                                          ? safeThis->session.getFile()
                                                          : safeThis->suggestedSaveFile());
            // Another lead with a track file of its own: under its own name.
            if (exportSettings->track == ExportHelper::ExportTrack::voice && exportSettings->trackId.isNotEmpty())
              if (const auto *lead = safeThis->leadTracks.projectOf(exportSettings->trackId);
                  lead != nullptr && lead != activeProject && exportNamedAfter(*lead) != juce::File{})
                defaultFile = exportNamedAfter(*lead).withFileExtension(
                    ExportHelper::getFormatExtension(exportSettings->format));
          }
        }

        safeThis->fileChooser = std::make_unique<juce::FileChooser>(
            TR("dialog.save_audio"), defaultFile,
            ExportHelper::getFormatWildcard(exportSettings->format));

        auto chooserFlags = juce::FileBrowserComponent::saveMode |
                            juce::FileBrowserComponent::canSelectFiles |
                            juce::FileBrowserComponent::warnAboutOverwriting;

        safeThis->fileChooser->launchAsync(
            chooserFlags, [safeThis, performExport](const juce::FileChooser &fc)
            {
              if (safeThis == nullptr)
                return;
              const auto file = fc.getResult();
              safeThis->fileChooser.reset();
              if (file == juce::File{})
                return;
              performExport(file); });
      },
      choices);
}

void MainComponent::exportMidiFile()
{
  if (!juce::MessageManager::getInstance()->isThisTheMessageThread())
  {
    juce::Component::SafePointer<MainComponent> safeThis(this);
    juce::MessageManager::callAsync([safeThis]()
                                    {
      if (safeThis != nullptr)
        safeThis->exportMidiFile(); });
    return;
  }

  auto *project = getProject();
  if (!project)
    return;

  // Prevent re-triggering while dialog is open
  if (fileChooser != nullptr)
    return;

  const auto &notes = project->getNotes();
  if (!MidiExporter::hasExportableNotes(notes))
  {
    StyledMessageBox::show(this, TR("dialog.export_failed"),
                           TR("dialog.no_notes_to_export"),
                           StyledMessageBox::WarningIcon);
    return;
  }

  // Suggest the project's name (the recording's until it is saved).
  juce::File defaultFile = exportNamedAfter(*project);
  if (defaultFile != juce::File{})
    defaultFile = defaultFile.withFileExtension("mid");

#if JUCE_WINDOWS && JUCE_MODAL_LOOPS_PERMITTED
  juce::FileChooser chooser(TR("dialog.export_midi"), defaultFile,
                            "*.mid;*.midi", true, false, this);
  if (!chooser.browseForFileToSave(true))
    return;

  auto file = chooser.getResult();
  if (file == juce::File{})
    return;

  // Ensure .mid extension
  if (file.getFileExtension().isEmpty())
    file = file.withFileExtension("mid");

  // Show progress
  toolbar.showProgress(TR("progress.exporting_midi"));
  toolbar.setProgress(0.3f);

  // Configure export options
  MidiExporter::ExportOptions options;
  options.tempo = static_cast<float>(project->getTimelineTempoBpm());
  options.ticksPerQuarterNote = 480;
  options.velocity = 100;
  options.quantizePitch = true; // Round to nearest semitone

  toolbar.setProgress(0.6f);

  // Export using adjusted pitch data (includes user edits)
  bool success = MidiExporter::exportToFile(project->getNotes(), file, options);

  toolbar.setProgress(1.0f);
  toolbar.hideProgress();

  if (!success)
  {
    StyledMessageBox::show(
        this, TR("dialog.export_failed"),
        TR("dialog.failed_write_midi") + "\n" + file.getFullPathName(),
        StyledMessageBox::WarningIcon);
  }
#else
  fileChooser = std::make_unique<juce::FileChooser>(
      TR("dialog.export_midi"), defaultFile, "*.mid;*.midi");

  auto chooserFlags = juce::FileBrowserComponent::saveMode |
                      juce::FileBrowserComponent::canSelectFiles |
                      juce::FileBrowserComponent::warnAboutOverwriting;

  juce::Component::SafePointer<MainComponent> safeThis(this);
  fileChooser->launchAsync(
      chooserFlags, [safeThis](const juce::FileChooser &fc)
      {
        if (safeThis == nullptr)
          return;

        auto file = fc.getResult();
        safeThis->fileChooser
            .reset(); // Allow next dialog to open (must be after getResult)

        if (file == juce::File{})
          return;

        // Ensure .mid extension
        if (file.getFileExtension().isEmpty())
          file = file.withFileExtension("mid");

        // Show progress
        safeThis->toolbar.showProgress(TR("progress.exporting_midi"));
        safeThis->toolbar.setProgress(0.3f);

        auto *project = safeThis ? safeThis->getProject() : nullptr;
        if (!project)
          return;

        // Configure export options
        MidiExporter::ExportOptions options;
        options.tempo = static_cast<float>(project->getTimelineTempoBpm());
        options.ticksPerQuarterNote = 480;
        options.velocity = 100;
        options.quantizePitch = true; // Round to nearest semitone

        safeThis->toolbar.setProgress(0.6f);

        // Export using adjusted pitch data (includes user edits)
        bool success =
            MidiExporter::exportToFile(project->getNotes(), file, options);

        safeThis->toolbar.setProgress(1.0f);
        safeThis->toolbar.hideProgress();

        if (!success) {
          StyledMessageBox::show(
              safeThis.getComponent(), TR("dialog.export_failed"),
              TR("dialog.failed_write_midi") + "\n" + file.getFullPathName(),
              StyledMessageBox::WarningIcon);
        } });
#endif
}

juce::File MainComponent::createMidiDragFile()
{
  auto *project = getProject();
  if (project == nullptr || !MidiExporter::hasExportableNotes(project->getNotes()))
    return {};

  // Name the clip as an export is named (exportNamedAfter), so it reads
  // sensibly in the DAW: the project, or its recording where there is no
  // project file (the plug-in).
  juce::String baseName = exportNamedAfter(*project).getFileNameWithoutExtension();
  if (baseName.isEmpty())
    baseName = project->getFilePath().getFileNameWithoutExtension();
  if (baseName.isEmpty())
    baseName = project->getName();
  baseName = juce::File::createLegalFileName(baseName.trim());
  if (baseName.isEmpty())
    baseName = "PitchNet";

  // A fixed temp folder: each drag overwrites the previous file, so nothing
  // piles up. The DAW imports (copies) the MIDI on drop.
  auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                 .getChildFile("PitchNet MIDI");
  if (!dir.createDirectory())
    return {};

  auto file = dir.getChildFile(baseName + ".mid");

  MidiExporter::ExportOptions options;
  options.tempo = static_cast<float>(project->getTimelineTempoBpm());
  options.ticksPerQuarterNote = 480;
  options.velocity = 100;
  options.quantizePitch = true; // Round to nearest semitone

  if (!MidiExporter::exportToFile(project->getNotes(), file, options))
  {
    AppLogger::log("MIDI drag export failed: " + file.getFullPathName());
    return {};
  }

  return file;
}

void MainComponent::play()
{
  auto *project = getProject();
  // What is heard of the leads (the user, 2026-11-27: the others fell
  // silent at some point; this says why, the next time).
  if (!isPluginMode() && session.editableCount() > 1)
    LOG("play: " + sessionMixer.describeLeads());

  // Over an audition from the headphones: that one ends here, where it is,
  // and the playback begins. Left on, the standalone's playback was paused
  // again by the audition's own end a moment later - the toolbar said
  // "playing" and nothing played (found 2026-12-04 with
  // PITCHNET_AUDITION_CHECK=…,play) - and the plug-in's went on sounding on
  // top of the host's playback.
  if (previewRegionActive)
    finishPreviewRegion(false);

  // In plugin mode, playback is controlled by the host. Update immediately for
  // responsiveness; host/ARA callbacks will keep the state in sync.
  if (isPluginMode())
  {
    if (onRequestHostPlayState)
      onRequestHostPlayState(true);
    isPlaying = true;
    toolbar.setPlaying(true);
    pianoRoll.setPlaybackActive(true);
    return;
  }

  if (!project || project->getAudioData().getDuration() <= 0.0f)
  {
    isPlaying = false;
    toolbar.setPlaying(false);
    pianoRoll.setPlaybackActive(false);
    return;
  }

  // Standalone mode: use AudioEngine for playback
  auto *audioEngine = editorController ? editorController->getAudioEngine() : nullptr;
  if (!audioEngine)
    return;

  // Playback always starts at the playhead (or the loop start when the
  // playhead lies outside an active loop).
  double start = pianoRoll.getPlayheadTime();
  const auto &loopRange = project->getLoopRange();
  if (loopRange.isValid() &&
      (start < loopRange.startSeconds || start >= loopRange.endSeconds))
    start = loopRange.startSeconds;
  audioEngine->seek(start);
  playheadClock.moveTo(start, juce::Time::getMillisecondCounterHiRes());
  pianoRoll.setCursorTime(start);
  toolbar.setCurrentTime(start);

  isPlaying = true;
  toolbar.setPlaying(true);
  pianoRoll.setPlaybackActive(true);
  syncMetronome();
  audioEngine->play();
}

void MainComponent::setMetronomeOn(bool on)
{
  if (isPluginMode())
    return;
  metronomeOn = on;
  toolbar.setMetronomeOn(on);
  syncMetronome();
  if (commandManager != nullptr)
    commandManager->commandStatusChanged();
}

void MainComponent::syncMetronome()
{
  if (isPluginMode())
    return;
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  if (engine == nullptr)
    return;
  engine->setMetronomeGainDb(settingsManager->getMetronomeVolumeDb());
  if (auto *project = getProject())
    engine->setMetronomeTiming(project->getTimelineTempoBpm(),
                               project->getTimelineBeatNumerator(),
                               project->getTimelineBeatDenominator(),
                               project->getTimelineBarOneSeconds());
  engine->setMetronomeEnabled(metronomeOn);
}

void MainComponent::setBarOneSeconds(double seconds)
{
  auto *project = getProject();
  if (isPluginMode() || project == nullptr)
    return;
  pianoRoll.setTimelineBarOneSeconds(seconds);
  parameterPanel.showTimelineBarOne(project->getTimelineBarOneSeconds());
  notifyProjectDataChanged();
  syncMetronome();
}

void MainComponent::askBarAtPlayhead()
{
  auto *project = getProject();
  if (isPluginMode() || project == nullptr)
    return;
  double at = pianoRoll.getPlayheadTime();
  if (isPlaying)
    if (auto *engine = editorController ? editorController->getAudioEngine() : nullptr)
      at = engine->getPosition();
  const double bar = barone::barSeconds(project->getTimelineTempoBpm(),
                                        project->getTimelineBeatNumerator(),
                                        project->getTimelineBeatDenominator());
  juce::Component::SafePointer<MainComponent> safeThis(this);
  const auto set = [safeThis, at, bar](const juce::String &text) {
    const int number = text.trim().getIntValue();
    if (safeThis == nullptr || text.trim().isEmpty())
      return;
    safeThis->setBarOneSeconds(barone::barOneFor(at, number, bar));
  };
  // UI tests only: PITCHNET_BAR_AT_PLAYHEAD gives the answer (the window's
  // text box cannot be typed into in the background).
  if (const char *answer = std::getenv("PITCHNET_BAR_AT_PLAYHEAD")) {
    set(juce::String::fromUTF8(answer));
    return;
  }
  const int nearest = barone::nearestBar(at, project->getTimelineBarOneSeconds(), bar);
  auto *window = new juce::AlertWindow(TR("dialog.bar_at_playhead_title"),
                                       TR("dialog.bar_at_playhead_prompt"),
                                       juce::MessageBoxIconType::NoIcon, this);
  window->addTextEditor("bar", juce::String(std::max(1, nearest)));
  window->addButton(TR("dialog.ok"), 1, juce::KeyPress(juce::KeyPress::returnKey));
  window->addButton(TR("dialog.cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
  window->enterModalState(true, juce::ModalCallbackFunction::create([window, set](int result) {
                            if (result == 1)
                              set(window->getTextEditorContents("bar"));
                          }),
                          true);
}

void MainComponent::showMetronomeVolume(juce::Rectangle<int> screenArea)
{
  juce::Component::SafePointer<MainComponent> safeThis(this);
  auto panel = std::make_unique<MetronomeVolumePanel>(
      settingsManager->getMetronomeVolumeDb(),
      [safeThis](float dB)
      {
        if (safeThis == nullptr)
          return;
        safeThis->settingsManager->setMetronomeVolumeDb(dB);
        if (auto *engine = safeThis->editorController
                               ? safeThis->editorController->getAudioEngine()
                               : nullptr)
          engine->setMetronomeGainDb(dB);
      });
  panel->onClosed = [safeThis]
  {
    if (safeThis != nullptr)
      safeThis->settingsManager->saveConfig();
  };
  juce::CallOutBox::launchAsynchronously(std::move(panel), screenArea, nullptr);
}

void MainComponent::pause()
{
  if (previewRegionActive)
  {
    finishPreviewRegion(true);
    return;
  }

  // In plugin mode, playback is controlled by the host
  if (isPluginMode())
  {
    if (onRequestHostPlayState)
      onRequestHostPlayState(false);
    isPlaying = false;
    toolbar.setPlaying(false);
    pianoRoll.setPlaybackActive(false);
    return;
  }

  // Standalone mode: use AudioEngine for playback
  auto *audioEngine = editorController ? editorController->getAudioEngine() : nullptr;
  if (!audioEngine)
    return;
  isPlaying = false;
  toolbar.setPlaying(false);
  pianoRoll.setPlaybackActive(false);
  audioEngine->pause();
  // The playback position returns to the playhead; the view stays put.
  seek(pianoRoll.getPlayheadTime(), false);
}

void MainComponent::stop()
{
  if (previewRegionActive)
  {
    finishPreviewRegion(false);
  }

  // In plugin mode, playback is controlled by the host
  if (isPluginMode())
  {
    if (onRequestHostStop)
      onRequestHostStop();
    isPlaying = false;
    toolbar.setPlaying(false);
    pianoRoll.setPlaybackActive(false);
    seek(0.0);
    return;
  }

  // Standalone mode: use AudioEngine for playback
  auto *audioEngine = editorController ? editorController->getAudioEngine() : nullptr;
  if (!audioEngine)
    return;
  isPlaying = false;
  toolbar.setPlaying(false);
  pianoRoll.setPlaybackActive(false);
  audioEngine->stop();
  // Back to the playhead. With Auto Scroll off, don't move the view.
  seek(pianoRoll.getPlayheadTime(), toolbar.isFollowPlayback());
}

void MainComponent::setPlayhead(double time, bool scrollToCursor)
{
  if (!isPluginMode())
    pianoRoll.setPlayheadTime(std::max(0.0, time));
  seek(time, scrollToCursor);
}

void MainComponent::seek(double time, bool scrollToCursor)
{
  // In plugin mode, request a host seek when the host supports it and update
  // the UI cursor immediately for responsiveness.
  if (isPluginMode())
  {
    // 'time' is project time; the host expects its own timeline.
    if (onRequestHostSeek)
      onRequestHostSeek(pianoRoll.projectToTimeline(time));
    pendingCursorTime.store(time);
    playheadClock.moveTo(time, juce::Time::getMillisecondCounterHiRes());
    pianoRoll.setCursorTime(time);
    toolbar.setCurrentTime(time);
    return;
  }

  // Standalone mode: use AudioEngine for seeking
  auto *audioEngine = editorController ? editorController->getAudioEngine() : nullptr;
  if (!audioEngine)
    return;
  audioEngine->seek(time);
  pendingCursorTime.store(time);
  playheadClock.moveTo(time, juce::Time::getMillisecondCounterHiRes());
  pianoRoll.setCursorTime(time);
  toolbar.setCurrentTime(time);

  if (!scrollToCursor)
    return;

  // Scroll view to make cursor visible
  float cursorX = static_cast<float>(time * pianoRoll.getPixelsPerSecond());
  float viewWidth = static_cast<float>(pianoRoll.getVisibleContentWidth());
  float scrollX = static_cast<float>(pianoRoll.getScrollX());

  // If cursor is outside visible area, scroll to show it
  if (cursorX < scrollX || cursorX > scrollX + viewWidth)
  {
    // Center cursor in view, or scroll to start if time is 0
    double newScrollX;
    if (time < 0.001)
    {
      newScrollX = 0.0; // Go to start
    }
    else
    {
      newScrollX =
          std::max(0.0, static_cast<double>(cursorX - viewWidth * 0.3));
    }
    pianoRoll.setScrollX(newScrollX);
  }
}

void MainComponent::previewNoteRegion(int startFrame, int endFrame)
{
  if (endFrame <= startFrame)
    return;

  const double startTime = framesToSeconds(startFrame);
  const double endTime = framesToSeconds(endFrame);
  if (endTime <= startTime)
    return;

  if (isPluginMode())
  {
    previewRegionActive = true;
    previewRegionStartTime = startTime;
    previewRegionEndTime = endTime;
    previewRegionReturnTime = pianoRoll.getCursorTime();
    previewRegionWallClockStartMs = juce::Time::getMillisecondCounterHiRes();
    previewRegionWasProjectPlaying = isPlaying;
    pianoRoll.setPreviewPlaybackState(true, startFrame, endFrame);
    pianoRoll.setPreviewPlaybackPosition(startTime);

    if (auto *project = getProject(); project && onRequestBackendPreview)
      onRequestBackendPreview(*project, startFrame, endFrame);

    return;
  }

  auto *audioEngine = editorController ? editorController->getAudioEngine() : nullptr;
  if (!audioEngine)
    return;

  previewRegionActive = true;
  previewRegionStartTime = startTime;
  previewRegionEndTime = endTime;
  previewRegionReturnTime = pianoRoll.getCursorTime();
  previewRegionWallClockStartMs = juce::Time::getMillisecondCounterHiRes();
  previewRegionWasProjectPlaying = isPlaying;
  pianoRoll.setPreviewPlaybackState(true, startFrame, endFrame);
  pianoRoll.setPreviewPlaybackPosition(startTime);

  // The note alone, as the plugin's preview through the host plays it: no
  // accompaniment or other leads, faded in and out, stopped on its end.
  hasPendingCursorUpdate.store(false); // a position from before it is not its
  playheadClock.moveTo(startTime, juce::Time::getMillisecondCounterHiRes());
  audioEngine->playRangeOnce(startTime, endTime);
  LOG("audition: " + juce::String(startTime, 3) + "-" + juce::String(endTime, 3) + " s");
}

bool MainComponent::previewStillPlaying() const
{
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  return engine != nullptr && engine->isPlayingRange();
}

void MainComponent::finishPreviewRegion(bool restorePosition)
{
  if (!previewRegionActive)
    return;

  const double returnTime = previewRegionReturnTime;
  const bool shouldResumeProjectPlayback =
      previewRegionWasProjectPlaying && restorePosition;
  previewRegionActive = false;
  previewRegionStartTime = 0.0;
  previewRegionWallClockStartMs = 0.0;
  previewRegionWasProjectPlaying = false;
  pianoRoll.setPreviewPlaybackState(false, 0, 0);

  if (isPluginMode())
  {
    if (onStopBackendPreview)
      onStopBackendPreview();

    juce::ignoreUnused(shouldResumeProjectPlayback);
    hasPendingCursorUpdate.store(false);
    return;
  }

  if (auto *audioEngine = editorController ? editorController->getAudioEngine() : nullptr)
  {
    LOG("audition finished: engine at " + juce::String(audioEngine->getPosition(), 3) +
        " s, back to " + juce::String(returnTime, 3) + " s");
    audioEngine->pause();
    if (restorePosition)
      audioEngine->seek(returnTime);
    if (shouldResumeProjectPlayback)
      audioEngine->play();
  }

  pendingCursorTime.store(returnTime);
  playheadClock.moveTo(returnTime, juce::Time::getMillisecondCounterHiRes());
  hasPendingCursorUpdate.store(false);
}

void MainComponent::auditionDraggedNote(const Note &note)
{
  if (!dragAuditionEnabled || note.isRest())
    return;

  // Play the note itself, whole, as the synthesizer renders it at the pitch
  // it is dragged to - what playback will sound like - looping while the
  // mouse is held. The plugin does the same; only the output differs (the
  // host's preview path instead of the app's audio engine).
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  if (!getProject() || !editorController || (!isPluginMode() && !engine))
    return;

  const float midi = note.getAdjustedMidiNote();
  if (!noteDragAuditionActive)
  {
    // An audition from the headphones still sounding: over, before the
    // note's loop begins. Left on, the two sounded together in the plug-in,
    // and the audition's end later stopped the loop under the finger; in
    // the standalone the playback set off from where the audition had got
    // to when the note was let go (2026-12-04, the user: the headphones,
    // then a note held at once).
    if (previewRegionActive)
      finishPreviewRegion(true);
    noteDragAuditionActive = true;
    noteDragAuditionBackendPreviewStarted = false;
    noteDragAuditionPending = false;
    noteDragAuditionWasPlaying = engine != nullptr && engine->isPlaying();
    noteDragAuditionReturnTime = engine != nullptr ? engine->getPosition() : 0.0;
    dragRenderTouched = false;
    resynthRequestedDuringDrag = false;
    noteDragAuditionStartFrame = note.getStartFrame();
    noteDragAuditionEndFrame = note.getEndFrame();
    // At mouse down the note sounds as it is now.
    dragAuditionRenderedMidi = midi;
    playDraggedNoteFromComposite(false);
    return;
  }

  // Multi-note drag: the pointer moved onto another of the dragged notes.
  if (note.getStartFrame() != noteDragAuditionStartFrame ||
      note.getEndFrame() != noteDragAuditionEndFrame)
  {
    noteDragAuditionStartFrame = note.getStartFrame();
    noteDragAuditionEndFrame = note.getEndFrame();
    if (!dragRenderInFlight)
      playDraggedNoteFromComposite(false);
  }

  if (!noteDragAuditionPending &&
      std::abs(midi - dragAuditionRenderedMidi) < 1.0e-4f)
    return;
  pendingNoteDragAuditionMidiNote = midi;
  noteDragAuditionLastInputMs = juce::Time::currentTimeMillis();
  noteDragAuditionPending = true;
}

void MainComponent::startDragRender()
{
  auto *project = getProject();
  if (!project || !editorController)
    return;

  // The drag keeps its notes dirty and the pitch curve current, so the
  // ordinary incremental render renders exactly the dragged notes.
  dragRenderInFlight = true;
  dragRenderTouched = true;
  const float requested = pendingNoteDragAuditionMidiNote;
  juce::Component::SafePointer<MainComponent> safeThis(this);
  editorController->resynthesizeIncrementalAsync(
      *project, nullptr,
      [safeThis, requested](bool success)
      {
        auto finish = [safeThis, requested, success]()
        {
          if (safeThis == nullptr)
            return;
          safeThis->dragRenderInFlight = false;
          if (success)
          {
            safeThis->pianoRoll.invalidateWaveformCache();
            safeThis->pianoRoll.repaint();
            if (safeThis->noteDragAuditionActive)
            {
              safeThis->dragAuditionRenderedMidi = requested;
              safeThis->playDraggedNoteFromComposite(true);
            }
          }
          if (safeThis->resynthAfterDragRender)
          {
            // The edit asked for its render while ours ran, and our commit
            // then cleared every dirty mark - the edit's too. Mark the
            // dragged notes again so its render finds them.
            safeThis->resynthAfterDragRender = false;
            safeThis->markDraggedNotesDirty();
            safeThis->resynthesizeIncremental();
          }
        };
        if (juce::MessageManager::getInstance()->isThisTheMessageThread())
          finish();
        else
          juce::MessageManager::callAsync(finish);
      },
      dragRenderRerun, false);
}

void MainComponent::markDraggedNotesDirty()
{
  auto *project = getProject();
  if (!project)
    return;
  int first = noteDragAuditionStartFrame;
  int last = noteDragAuditionEndFrame;
  for (auto &n : project->getNotes())
  {
    if (n.isRest())
      continue;
    const bool dragged =
        n.isSelected() || (n.getStartFrame() == noteDragAuditionStartFrame &&
                           n.getEndFrame() == noteDragAuditionEndFrame);
    if (!dragged)
      continue;
    n.markDirty();
    n.markSynthDirty();
    first = std::min(first, n.getStartFrame());
    last = std::max(last, n.getEndFrame());
  }
  project->markNoteEditDirtyRange(first, last);
}

void MainComponent::playDraggedNoteFromComposite(bool keepPosition)
{
  auto *project = getProject();
  auto *engine = editorController ? editorController->getAudioEngine() : nullptr;
  if (!project || (!isPluginMode() && !engine))
    return;

  const auto &audioData = project->getAudioData();
  const auto &waveform = audioData.waveform;
  const int total = waveform.getNumSamples();
  if (total <= 0 || waveform.getNumChannels() <= 0)
    return;
  const int start =
      juce::jlimit(0, total, noteDragAuditionStartFrame * HOP_SIZE);
  const int end =
      juce::jlimit(start, total, noteDragAuditionEndFrame * HOP_SIZE);
  if (end - start < 64)
    return;

  const int sampleRate =
      audioData.sampleRate > 0 ? audioData.sampleRate : SAMPLE_RATE;
  const int noteSamples = end - start;
  // Half a second of silence after each pass, so the loop reads as the note
  // played again rather than a stuck record.
  const int gapSamples = juce::roundToInt(0.5 * sampleRate);
  juce::AudioBuffer<float> clip(1, noteSamples + gapSamples);
  clip.clear();
  clip.copyFrom(0, 0, waveform, 0, start, noteSamples);
  // A few milliseconds of fade at each end so the note does not click.
  const int fade =
      std::min(noteSamples / 4, juce::roundToInt(0.005 * sampleRate));
  if (fade > 1)
  {
    clip.applyGainRamp(0, 0, fade, 0.0f, 1.0f);
    clip.applyGainRamp(0, noteSamples - fade, fade, 1.0f, 0.0f);
  }
  // The loop join falls inside the silence: no crossfade needed.
  if (isPluginMode())
  {
    // The take first, then (once) the host's preview signal flow for the
    // note's region. The other way round the render thread found a region
    // selected and no take yet - converting the take to the host's rate
    // takes a while - and played the region's own preview until the take
    // came: the note's beginning twice (2026-12-04, the user in Cubase:
    // "卡卡爆音" as the note is pressed, at times).
    if (onRequestDragAudition)
      onRequestDragAudition(clip, sampleRate, keepPosition, 1);
    if (!noteDragAuditionBackendPreviewStarted && onRequestBackendPreview)
    {
      onRequestBackendPreview(*project, noteDragAuditionStartFrame,
                              noteDragAuditionEndFrame);
      noteDragAuditionBackendPreviewStarted = true;
    }
    return;
  }
  engine->beginAuditionLoop(clip, sampleRate, keepPosition, 1);
}

void MainComponent::dispatchPendingDragAudition()
{
  if (!noteDragAuditionActive || !noteDragAuditionPending)
    return;

  // One render at a time, and never on top of an edit's own render.
  if (dragRenderInFlight)
    return;
  if (juce::Time::currentTimeMillis() - noteDragAuditionLastInputMs <
      noteDragAuditionDebounceMs)
    return;
  auto *synth =
      editorController ? editorController->getIncrementalSynth() : nullptr;
  if (!synth || synth->isSynthesizing())
    return;
  noteDragAuditionPending = false;
  startDragRender();
}

void MainComponent::finishDraggedNoteAudition()
{
  if (!noteDragAuditionActive)
    return;

  noteDragAuditionPending = false;

  if (isPluginMode())
  {
    if (onStopDragAudition)
      onStopDragAudition();
  }
  else if (auto *engine = editorController ? editorController->getAudioEngine()
                                           : nullptr)
  {
    engine->endAuditionLoop();
    if (noteDragAuditionWasPlaying)
      engine->play();
    else
      engine->pause();
  }

  // The drag rendered the note at pitches along the way but ended without an
  // edit (let go where it started): nothing else will render it, so render
  // it back the way it sounds.
  if (dragRenderTouched && !resynthRequestedDuringDrag)
  {
    if (getProject())
    {
      markDraggedNotesDirty();
      noteDragAuditionActive = false;
      resynthesizeIncremental();
    }
  }
  dragRenderTouched = false;
  resynthRequestedDuringDrag = false;

  noteDragAuditionActive = false;
  noteDragAuditionBackendPreviewStarted = false;
  noteDragAuditionWasPlaying = false;
}

void MainComponent::auditionPianoKey(int midiNote)
{
  constexpr double bufferDurationSeconds = 1.0;
  constexpr double fallbackSampleRate = 44100.0;
  constexpr float amplitude = 0.18f;
  constexpr int fadeSamples = 256;
  constexpr int loopOverlap = 8192;

  const double sampleRate =
      getProject() && getProject()->getAudioData().sampleRate > 0
          ? static_cast<double>(getProject()->getAudioData().sampleRate)
          : fallbackSampleRate;
  const double frequency = 440.0 * std::pow(2.0, (midiNote - 69) / 12.0);
  // A tone that loops without a seam: held, it sounds on steadily
  // (2026-12-04, the user: a held key was louder and quieter in turns - the
  // tone faded out at its end and was crossfaded into its head at whatever
  // phase the two were).
  const auto tone = auditionshape::makeLoopTone(frequency, sampleRate,
                                                bufferDurationSeconds, loopOverlap,
                                                amplitude, fadeSamples);

  // (As a note held: auditionDraggedNote.)
  if (previewRegionActive)
    finishPreviewRegion(true);

  if (isPluginMode())
  {
    // The tone first, then the host preview signal flow for a range (as
    // playDraggedNoteFromComposite: the other way round the range's own
    // preview could sound before the tone).
    if (onRequestDragAudition)
      onRequestDragAudition(tone, sampleRate, false, loopOverlap);
    if (auto *project = getProject(); project && onRequestBackendPreview)
      onRequestBackendPreview(*project, 0, 1);
  }
  else if (auto *engine = editorController ? editorController->getAudioEngine()
                                            : nullptr)
  {
    pianoKeyAuditionWasPlaying = engine->isPlaying();
    pianoKeyAuditionReturnTime = engine->getPosition();
    engine->beginAuditionLoop(tone, static_cast<int>(sampleRate), false, loopOverlap);
  }
  else
  {
    return;
  }

  pianoKeyAuditionActive = true;
}

void MainComponent::finishPianoKeyAudition()
{
  if (!pianoKeyAuditionActive)
    return;

  if (isPluginMode())
  {
    if (onStopDragAudition)
      onStopDragAudition();
  }
  else if (auto *engine = editorController ? editorController->getAudioEngine()
                                            : nullptr)
  {
    engine->endAuditionLoop();
    if (pianoKeyAuditionWasPlaying)
      engine->play();
    else
    {
      engine->pause();
      engine->seek(pianoKeyAuditionReturnTime);
    }
  }

  pianoKeyAuditionActive = false;
  pianoKeyAuditionWasPlaying = false;
}

void MainComponent::jumpTransport(bool forward)
{
  auto *project = getProject();
  if (!project)
    return;

  double currentTime = pendingCursorTime.load();
  if (!isPluginMode())
  {
    if (auto *audioEngine = editorController ? editorController->getAudioEngine() : nullptr)
      currentTime = audioEngine->getPosition();
  }

  const double duration = project->getAudioData().getDuration();
  double targetTime = currentTime;

  if (project->getTimelineDisplayMode() == TimelineDisplayMode::Beats)
  {
    const double bpm = juce::jlimit(20.0, 300.0, project->getTimelineTempoBpm());
    const int numerator = juce::jmax(1, project->getTimelineBeatNumerator());
    const int denominator = juce::jmax(1, project->getTimelineBeatDenominator());
    const double beatSeconds = (60.0 / bpm) * (4.0 / static_cast<double>(denominator));
    const double barSeconds = beatSeconds * static_cast<double>(numerator);

    if (barSeconds > 1.0e-6)
    {
      constexpr double epsilon = 1.0e-6;
      const double barPosition = currentTime / barSeconds;
      targetTime = forward
                       ? (std::floor(barPosition + epsilon) + 1.0) * barSeconds
                       : (std::ceil(barPosition - epsilon) - 1.0) * barSeconds;
    }
  }
  else
  {
    constexpr double epsilon = 1.0e-6;
    targetTime = forward
                     ? (std::floor(currentTime / 2.0 + epsilon) + 1.0) * 2.0
                     : (std::ceil(currentTime / 2.0 - epsilon) - 1.0) * 2.0;
  }

  setPlayhead(juce::jlimit(0.0, duration, targetTime));
}

void MainComponent::resynthesizeIncremental()
{

  auto *project = getProject();
  if (!project || !editorController)
  {
    return;
  }
  // A stretch let go: the flags go back to where the song's key is.
  followSongKey();

  // A note drag that renders as it goes: an edit's render then follows it
  // rather than cancelling it (a cancelled job hands its rerun to whoever
  // started it).
  if (noteDragAuditionActive)
    resynthRequestedDuringDrag = true;
  if (dragRenderInFlight)
  {
    resynthAfterDragRender = true;
    return;
  }

  editclock::mark("render asked");
  // Filled as the render comes on (onRenderFraction); on from where it is
  // if an earlier render's bar is still up.
  toolbar.beginRenderWait();
  setToolGroupEnabled(false);

  if (isPluginMode() && onRequestBackendRender)
  {
    onRequestBackendRender(*project);
    // The backend took its own copy, which hands the pasted sound on.
    project->getAudioData().compositePasted = false;
    return;
  }

  juce::Component::SafePointer<MainComponent> safeThis(this);
  editorController->resynthesizeIncrementalAsync(
      *project,
      nullptr, // the bar shows how far, not what (onRenderFraction)
      [safeThis](bool success)
      {
        if (safeThis == nullptr)
          return;

        safeThis->setToolGroupEnabled(true);
        safeThis->endRenderWaitWhenIdle();

        if (!success)
        {
          safeThis->trySettleSound();
          safeThis->activatePending();
          return;
        }

        safeThis->pianoRoll.invalidateWaveformCache();
        safeThis->pianoRoll.repaint();
        if (safeThis->isPluginMode())
          safeThis->notifyProjectDataChanged();
        safeThis->trySettleSound();
        // Another lead asked for while this rendered: now.
        safeThis->activatePending();
      },
      pendingIncrementalResynth,
      isPluginMode());
}

void MainComponent::endRenderWaitWhenIdle()
{
  if (editorController != nullptr && !editorController->renderingIsOver(pendingIncrementalResynth))
    return; // still rendering, or about to: its own end takes the bar down
  toolbar.endRenderWait();
}

void MainComponent::onNoteSelected(Note *note)
{
  parameterPanel.setSelectedNote(note);
}

void MainComponent::onPitchEdited()
{
  pianoRoll.updateResetAvailability(); // the restore button follows what is changed
  pianoRoll.repaint();
  pianoRollView.refreshOverview();
  parameterPanel.updateFromNote();
}

void MainComponent::onZoomChanged(float pixelsPerSecond)
{
  if (isSyncingZoom)
    return;

  isSyncingZoom = true;

  // Update all components with zoom centered on cursor
  pianoRoll.setPixelsPerSecond(pixelsPerSecond, true);
  toolbar.setZoom(pixelsPerSecond);
  pianoRollView.repaintOverviewViewport();

  isSyncingZoom = false;
}

void MainComponent::editPreferencesChanged()
{
  if (settingsManager != nullptr)
  {
    settingsManager->setEditPreferences(EditPreferences::current());
    settingsManager->saveConfig();
  }
  pianoRoll.refreshEditPreferences();
  parameterPanel.updateGlobalSliders();
  if (commandManager)
    commandManager->commandStatusChanged();
}

void MainComponent::notifyProjectDataChanged()
{
  followSongKey();
  if (!isPluginMode())
    leadTracks.syncSettingsFromCanvas();
  if (onProjectDataChanged)
    onProjectDataChanged();
}

void MainComponent::undo()
{
  // End any drawn curve first: its steps are in the history already.
  pianoRoll.cancelPitchShaperPreview();

  if (!isPluginMode())
  {
    historyStep(true);
    return;
  }
  if (undoManager && undoManager->canUndo())
  {
    LOG("history: undo " + undoManager->getUndoName());
    const bool requiresResynthesis = undoManager->undo();
    afterHistoryChange(soundAfterStep(*undoManager, false) || requiresResynthesis);
  }
}

void MainComponent::redo()
{
  // End any drawn curve first: its steps are in the history already.
  pianoRoll.cancelPitchShaperPreview();

  if (!isPluginMode())
  {
    historyStep(false);
    return;
  }
  if (undoManager && undoManager->canRedo())
  {
    LOG("history: redo " + undoManager->getRedoName());
    const bool requiresResynthesis = undoManager->redo();
    afterHistoryChange(soundAfterStep(*undoManager, true) || requiresResynthesis);
  }
}

void MainComponent::afterHistoryChange(bool requiresResynthesis)
{
  pianoRoll.updateResetAvailability(); // the restore button follows what is changed
  parameterPanel.updateFromNote();
  pianoRoll.invalidateBasePitchCache(); // Refresh cache after note split etc.
  followSongKey(); // a key undone, or a stretch undone (the flags stay put)
  refreshKeyDisplays(); // the key the wizard confirmed is a step of the history
  pianoRoll.repaint();
  pianoRollView.refreshOverview();

  if (requiresResynthesis && getProject())
  {
    // Don't mark all notes as dirty - the action marked the notes it changed
    // and set any F0 dirty range. This avoids synthesizing the entire project.
    resynthesizeIncremental();
  }
  else
  {
    trySettleSound(); // a step with no render: its sound is already there
  }

  // Update command states (undo/redo availability changed)
  if (commandManager)
    commandManager->commandStatusChanged();
}

void MainComponent::setEditMode(EditMode mode)
{
  pianoRoll.setEditMode(mode);
  toolbar.setEditMode(mode);

  // Update command states (draw mode toggle state changed)
  if (commandManager)
    commandManager->commandStatusChanged();
}

void MainComponent::setToolGroupEnabled(bool enabled)
{
  toolGroupEnabled = enabled;
  toolbar.setToolGroupEnabled(enabled);

  if (commandManager)
    commandManager->commandStatusChanged();
}

void MainComponent::segmentIntoNotes()
{
  auto *project = getProject();
  if (!project || !editorController)
    return;

  juce::Component::SafePointer<MainComponent> safeThis(this);
  editorController->segmentIntoNotesAsync(
      [safeThis](Project &projectRef)
      {
        if (safeThis == nullptr)
          return;
        safeThis->pianoRoll.setProject(&projectRef);
        safeThis->pianoRollView.setProject(&projectRef);
        safeThis->parameterPanel.updateFromNote();
      },
      [safeThis]()
      {
        if (safeThis == nullptr)
          return;
        safeThis->pianoRoll.invalidateBasePitchCache();
        safeThis->pianoRoll.repaint();
      });
}

void MainComponent::segmentIntoNotes(Project &targetProject)
{
  if (editorController)
  {
    editorController->segmentIntoNotes(targetProject, [this]()
                                       {
      pianoRoll.invalidateBasePitchCache();
      pianoRoll.repaint(); },
                                       [this](double progress)
                                       { showAnalysisProgress(progress); });
    hideAnalysisProgress();
  }
}

void MainComponent::showAnalysisProgress(double progress)
{
  pianoRollView.dismissPitchCenterPopup();
  // The wizard reading its recordings: on its own page, not in this box.
  if (wizardDrivesProgress())
  {
    wizardShowProgress(progress);
    if (analysisProgressPopup.isVisible())
      analysisProgressPopup.setVisible(false);
    if (analysisBackdrop.isVisible())
      analysisBackdrop.setVisible(false);
    return;
  }
  analysisProgressPopup.setProgress(progress);
  if (!analysisBackdrop.isVisible())
    analysisBackdrop.setVisible(true);
  analysisBackdrop.toFront(false);

  if (!analysisProgressPopup.isVisible())
    analysisProgressPopup.setVisible(true);
  analysisProgressPopup.toFront(false);
}

void MainComponent::hideAnalysisProgress()
{
  // A session's leads: one bar until the last, unless a window asks
  // something (the timer takes it down then).
  if (showingLeadLoad() && fileChooser == nullptr &&
      juce::ModalComponentManager::getInstance()->getNumModalComponents() == 0)
    return;
  if (analysisProgressPopup.isVisible())
    analysisProgressPopup.setVisible(false);
  if (analysisBackdrop.isVisible())
    analysisBackdrop.setVisible(false);
}

void MainComponent::finishBackendRender(bool success)
{
  setToolGroupEnabled(true);
  toolbar.hideProgress();

  if (success)
  {
    pianoRoll.invalidateWaveformCache();
    pianoRoll.repaint();
  }
  trySettleSound();
}

bool MainComponent::canvasRenderIdle() const
{
  // Only these write the canvas's composite from another thread: the
  // standalone's renders, and a note drag rendering as it goes. The
  // plug-in renders a copy and merges it here on the message thread.
  if (dragRenderInFlight || noteDragAuditionActive)
    return false;
  return isPluginMode() || editorController == nullptr || !editorController->isRenderBusy();
}

void MainComponent::soundStepAdded(UndoableAction &action)
{
  auto *project = getProject();
  if (project == nullptr)
    return;
  auto &ledger = project->getSoundLedger();
  const bool safe = !action.ownsProjectContext();
  soundhistory::recordAdd(ledger, action, safe);
  if (!action.requiresAudioResynthesis())
    trySettleSound(); // a volume edit: already in the composite
}

bool MainComponent::soundAfterStep(PitchUndoManager &history, bool redo)
{
  auto *project = getProject();
  auto *action = redo ? history.undoAt(0) : history.redoAt(0);
  if (project == nullptr || action == nullptr)
    return false;
  auto &ledger = project->getSoundLedger();
  const bool safe = &history == undoManager && !action->ownsProjectContext() &&
                    !noteDragAuditionActive &&
                    !dragRenderInFlight;
  auto answer = soundhistory::answerFor(ledger, redo, *action, history, safe);
  if (!answer)
    return false;

  const auto kind = redo ? soundhistory::Transition::Kind::redo
                         : soundhistory::Transition::Kind::undo;
  if (!canvasRenderIdle())
  {
    // The render running writes the composite: the sound waits for it to
    // end (applyDeferredSound, as the next render starts). Recorded as not
    // pasteable meanwhile, in case another step comes first.
    ledger.open.push_back({kind, action->soundId, false});
    ledger.deferred = std::move(*answer);
    LOG("sound history: " + juce::String(redo ? "redo" : "undo") +
        " waits for the render running");
    return true;
  }
  if (!soundhistory::apply(*project, ledger, *answer, !answer->chain.empty()))
  {
    // Something changed the composite outside the history since it last
    // settled: rendered, and that render is no step's sound.
    ledger.open.push_back({kind, action->soundId, false});
    LOG("sound history: " + juce::String(redo ? "redo" : "undo") +
        " rendered (the sound did not fit)");
    return false;
  }
  if (answer->rerender.empty())
    project->getAudioData().compositePasted = true;
  LOG("sound history: " + juce::String(redo ? "redo" : "undo") + " pasted" +
      (answer->rerender.empty()
           ? juce::String()
           : ", rendering " + juce::String(static_cast<int>(answer->rerender.size())) +
                 " step(s) under it") +
      " (" + juce::String(static_cast<double>(soundhistory::bytesHeld(ledger, history)) /
                              (1024.0 * 1024.0), 1) + " MB held)");
  return true;
}

void MainComponent::applyDeferredSound(Project &project)
{
  if (isPluginMode() || &project != getProject())
    return;
  auto &ledger = project.getSoundLedger();
  if (!ledger.deferred)
    return;
  const auto answer = std::move(*ledger.deferred);
  ledger.deferred.reset();
  if (!soundhistory::apply(project, ledger, answer, false))
  {
    LOG("sound history: the waiting step is rendered (the sound did not fit)");
    return; // its undo's dirty marks stay: rendered as before
  }
  if (answer.rerender.empty())
    project.getAudioData().compositePasted = true;
  LOG("sound history: the waiting step pasted");
}

void MainComponent::trySettleSound()
{
  auto *project = getProject();
  if (project == nullptr || undoManager == nullptr)
    return;
  auto &ledger = project->getSoundLedger();
  const auto &audio = project->getAudioData();
  if (ledger.deferred || project->hasDirtyNotes() || project->hasF0DirtyRange() ||
      audio.warpLayoutPending || audio.compositePasted || !canvasRenderIdle() ||
      pendingIncrementalResynth.load() ||
      (isPluginMode() && onIsBackendRenderBusy && onIsBackendRenderBusy()))
    return;
  soundhistory::settle(*project, ledger, undoManager);
}

void MainComponent::showSettings()
{
  if (!settingsOverlay)
  {
    // Pass AudioDeviceManager only in standalone mode
    juce::AudioDeviceManager *deviceMgr = nullptr;
    if (!isPluginMode() && editorController &&
        editorController->getAudioEngine())
      deviceMgr = &editorController->getAudioEngine()->getDeviceManager();

    settingsOverlay =
        std::make_unique<SettingsOverlay>(settingsManager.get(), deviceMgr);
    addAndMakeVisible(settingsOverlay.get());
    settingsOverlay->setVisible(false);
    settingsOverlay->onClose = [this]()
    {
      if (settingsOverlay)
        settingsOverlay->setVisible(false);
    };

    settingsOverlay->getSettingsComponent()->onSettingsChanged = [this]()
    {
      settingsManager->applySettings();
      reloadInferenceModels(true);
      // Execution provider or device may have changed; both decide what the
      // Rendering card's device row offers.
      refreshRenderDeviceOptions();
    };
    settingsOverlay->getSettingsComponent()->canChangeDevice = [this]()
    {
      return !isInferenceBusy();
    };
    settingsOverlay->getSettingsComponent()->onPitchDetectorChanged =
        [this](PitchDetectorType type)
    {
      if (editorController)
        editorController->setPitchDetectorType(type);
    };
    settingsOverlay->getSettingsComponent()->onShowSegmentsDebugChanged =
        [this](bool show)
    {
      if (settingsManager)
      {
        settingsManager->setShowSegmentsDebug(show);
        settingsManager->saveConfig();
      }
      pianoRoll.setShowSegmentsDebug(show);
      pianoRollView.setShowSegmentsDebug(show);
      pianoRollView.refreshOverview();
      pianoRoll.repaint();
    };
    settingsOverlay->getSettingsComponent()->onShowGameValuesDebugChanged =
        [this](bool show)
    {
      if (settingsManager)
      {
        settingsManager->setShowGameValuesDebug(show);
        settingsManager->saveConfig();
      }
      pianoRoll.setShowGameValuesDebug(show);
      pianoRoll.repaint();
    };
    settingsOverlay->getSettingsComponent()->onShowNoteFramesDebugChanged =
        [this](bool show)
    {
      if (settingsManager)
      {
        settingsManager->setShowNoteFramesDebug(show);
        settingsManager->saveConfig();
      }
      pianoRoll.setShowNoteFramesDebug(show);
      pianoRoll.repaint();
    };
    settingsOverlay->getSettingsComponent()->onShowUvInterpolationDebugChanged =
        [this](bool show)
    {
      if (settingsManager)
      {
        settingsManager->setShowUvInterpolationDebug(show);
        settingsManager->saveConfig();
      }
      pianoRoll.setShowUvInterpolationDebug(show);
      pianoRoll.repaint();
    };
    settingsOverlay->getSettingsComponent()->onShowActualF0DebugChanged =
        [this](bool show)
    {
      if (settingsManager)
      {
        settingsManager->setShowActualF0Debug(show);
        settingsManager->saveConfig();
      }
      pianoRoll.setShowActualF0Debug(show);
      pianoRoll.repaint();
    };
    settingsOverlay->getSettingsComponent()->onShowCleanedF0DebugChanged =
        [this](bool show)
    {
      if (settingsManager)
      {
        settingsManager->setShowCleanedF0Debug(show);
        settingsManager->saveConfig();
      }
      pianoRoll.setShowCleanedF0Debug(show);
      pianoRoll.repaint();
    };
    settingsOverlay->getSettingsComponent()->onShowVocoderF0DebugChanged =
        [this](bool show)
    {
      if (settingsManager)
      {
        settingsManager->setShowVocoderF0Debug(show);
        settingsManager->saveConfig();
      }
      pianoRoll.setShowVocoderF0Debug(show);
      pianoRoll.repaint();
    };
  }

  settingsOverlay->setBounds(getLocalBounds());
  settingsOverlay->setVisible(true);
  settingsOverlay->toFront(true);
  settingsOverlay->grabKeyboardFocus();
}

bool MainComponent::isInterestedInFileDrag(const juce::StringArray &files)
{
  // The plugin takes its audio from the host: only .pitchnet projects can be
  // dropped on it, opened the same way as Cmd+O.
  if (isPluginMode())
  {
    for (const auto &file : files)
      if (file.endsWithIgnoreCase(".pitchnet"))
        return true;
    return false;
  }

  for (const auto &file : files)
  {
    const juce::File dropped(file);
    if (dropped.hasFileExtension("pitchnet") || SessionSerializer::isSessionFile(dropped) ||
        audiofiles::isAudioFile(dropped))
      return true;
  }
  return false;
}

// Files dragged over the window: the wizard's box to drop every track in is
// lit while its files page shows.
void MainComponent::fileDragEnter(const juce::StringArray &files, int x, int y) { fileDragMove(files, x, y); }

void MainComponent::fileDragMove(const juce::StringArray &, int, int)
{
  if (wizardOverlay != nullptr)
    wizardOverlay->setDragOver(wizardIsShowing());
}

void MainComponent::fileDragExit(const juce::StringArray &)
{
  if (wizardOverlay != nullptr)
    wizardOverlay->setDragOver(false);
}

void MainComponent::filesDropped(const juce::StringArray &files, int x, int y)
{
  if (wizardOverlay != nullptr)
    wizardOverlay->setDragOver(false);
  if (files.isEmpty())
    return;

  // What the files do is trackdrop::decide's to say (Main/TrackDrop.h).
  // Dropped on the track list's own rows they reach the panel instead
  // (MixerPanel::filesDropped); left of the canvas with the panel open is
  // the room under the list: a new track for each.
  const bool startScreen = wizardIsShowing() || (welcomeOverlay != nullptr && welcomeOverlay->isVisible());
  const bool underList = !isPluginMode() && workspace.isLeftPanelVisible() && !startScreen &&
                         x < workspace.getX() + workspace.getMainViewX() && y >= workspace.getY();
  handleDroppedFiles(files, underList ? trackdrop::Place::addRow : trackdrop::Place::elsewhere, {},
                     juce::Point<int>(x, y));
}

void MainComponent::openFileFromPath(const juce::File &file)
{
  if (isPluginMode() && !file.hasFileExtension("pitchnet"))
    return;

  if (!file.existsAsFile())
    return;

  if (!juce::MessageManager::getInstance()->isThisTheMessageThread())
  {
    juce::Component::SafePointer<MainComponent> safeThis(this);
    juce::MessageManager::callAsync([safeThis, file]()
                                    {
      if (safeThis != nullptr)
        safeThis->openFileFromPath(file); });
    return;
  }

  confirmThenOpen(file);
}

void MainComponent::setHostAudio(const juce::AudioBuffer<float> &buffer,
                                 double sampleRate,
                                 double timelineOffsetSeconds)
{
  if (!isPluginMode())
    return;

  if (!editorController)
    return;

  showAnalysisProgress(0.0);

  juce::Component::SafePointer<MainComponent> safeThis(this);
  editorController->setHostAudioAsync(
      buffer, sampleRate,
      [safeThis](double p, const juce::String &msg)
      {
        if (safeThis == nullptr)
          return;
        juce::MessageManager::callAsync([safeThis, p, msg]()
                                        {
          if (safeThis == nullptr)
            return;

          safeThis->toolbar.hideProgress();
          safeThis->showAnalysisProgress(p); });
      },
      [safeThis, timelineOffsetSeconds](const juce::AudioBuffer<float> &original)
      {
        if (safeThis == nullptr)
          return;

        if (safeThis->undoManager)
          safeThis->undoManager->clear();

        auto *project = safeThis->getProject();
        if (!project)
          return;

        project->getAudioData().timelineOffsetSeconds =
            std::max(0.0, timelineOffsetSeconds);

        safeThis->pianoRoll.setProject(project);
        safeThis->pianoRollView.setProject(project);
        safeThis->parameterPanel.setProject(project);
        safeThis->toolbar.setTotalTime(project->getAudioData().getDuration());
        safeThis->toolbar.setTransportEnabled(true);
        safeThis->applyCachedHostLoopRange();

        safeThis->fitAnalyzedPitchRangeToView(*project);

        auto *vocoder = safeThis->editorController
                            ? safeThis->editorController->getVocoder()
                            : nullptr;
        if (vocoder && !vocoder->isLoaded())
        {
          auto modelPath = PlatformPaths::getVocoderModelFile();
          if (modelPath.exists())
          {
            if (!vocoder->ensureLoaded(modelPath))
            {
              juce::AlertWindow::showMessageBoxAsync(
                  juce::AlertWindow::WarningIcon, TR("error.inference_failed"),
                  TR("error.vocoder_load_failed") + "\n" +
                      modelPath.getFullPathName() + "\n\n" +
                      TR("error.check_model_install"));
              safeThis->toolbar.hideProgress();
              return;
            }
          }
          else
          {
            juce::AlertWindow::showMessageBoxAsync(
                juce::AlertWindow::WarningIcon, TR("error.missing_model"),
                TR("error.vocoder_not_found") + "\n" +
                    modelPath.getFullPathName() + "\n\n" +
                    TR("error.install_models"));
            safeThis->toolbar.hideProgress();
            return;
          }
        }

        safeThis->repaint();

        safeThis->notifyProjectDataChanged();

        safeThis->hideAnalysisProgress();
        safeThis->toolbar.hideProgress();
      });
}

void MainComponent::beginLiveRecording(double sampleRate,
                                       double timelineOffsetSeconds)
{
  if (!isPluginMode())
    return;
  liveRecordingActive = true;
  pianoRoll.beginLiveRecordingWaveform(sampleRate, timelineOffsetSeconds);
}

void MainComponent::appendLiveRecordingAudio(
    const juce::AudioBuffer<float> &buffer)
{
  if (!isPluginMode())
    return;
  pianoRoll.appendLiveRecordingWaveform(buffer);
}

void MainComponent::setTimelineDisplayOffset(double seconds)
{
  // Switching active modifications changes project-time coordinates, not the
  // host transport. Preserve both the drawn cursor and any queued host update
  // in host time so the next timer tick cannot restore the old coordinates.
  const bool preserveTrackCursor = pianoRoll.isTrackViewMode();
  const double cursorHostTime =
      pianoRoll.projectToTimeline(pianoRoll.getCursorTime());
  const double pendingHostTime =
      pianoRoll.projectToTimeline(pendingCursorTime.load());

  pianoRoll.setTimelineDisplayOffset(seconds);

  if (preserveTrackCursor)
  {
    const double cursorTime = pianoRoll.timelineToProject(cursorHostTime);
    pianoRoll.setCursorTime(cursorTime);
    pendingCursorTime.store(pianoRoll.timelineToProject(pendingHostTime));
    playheadClock.moveTo(pendingCursorTime.load(), juce::Time::getMillisecondCounterHiRes());
    toolbar.setCurrentTime(cursorTime);
  }

  // pianoRoll's own setter skips repainting when the offset is unchanged,
  // which a right-edge-only resize never changes (the offset is purely
  // start-derived). This is the only signal PluginProcessor sends on ANY
  // active-region property update though, so the highlighted region's
  // extent - which does change on a right-edge resize - would otherwise
  // stay stale until the region is deselected and reselected.
  pianoRoll.repaint();

  // The cached loop range is host timeline seconds, mapped to project time
  // through this same offset - a moved region invalidates that mapping until
  // it is recomputed here.
  applyCachedHostLoopRange();
  // Track mode places every other region through this offset.
  if (pianoRoll.isTrackViewMode())
    pianoRollView.refreshOverview();
}

void MainComponent::updateHostAudioTimelineOffset(double timelineOffsetSeconds)
{
  if (!isPluginMode())
    return;

  auto *project = getProject();
  if (!project)
    return;

  auto &audioData = project->getAudioData();
  if (!repadProjectToTimelineOffset(*project, timelineOffsetSeconds))
    return;
  toolbar.setTotalTime(audioData.getDuration());
  pianoRoll.setProject(project);
  pianoRollView.setProject(project);
  parameterPanel.setProject(project);
  repaint();
  notifyProjectDataChanged();
}

void MainComponent::clearHostAudio()
{
  if (!isPluginMode())
    return;

  clearProjectForNewLoad();
  hideAnalysisProgress();
  toolbar.hideProgress();
  notifyProjectDataChanged();
}

void MainComponent::focusTimelineRange(double startSeconds, double endSeconds)
{
  const double start = std::max(pianoRoll.getTimelineStart(), startSeconds);
  const double end = std::max(start, endSeconds);
  const double pixelsPerSecond = pianoRoll.getPixelsPerSecond();
  const int visibleWidth = pianoRoll.getVisibleContentWidth();
  if (pixelsPerSecond <= 0.0 || visibleWidth <= 0)
    return;

  const double rangeWidth = (end - start) * pixelsPerSecond;
  double newScrollX = start * pixelsPerSecond;

  if (rangeWidth > 0.0 && rangeWidth < static_cast<double>(visibleWidth) * 0.75)
    newScrollX += rangeWidth * 0.5 - static_cast<double>(visibleWidth) * 0.5;
  else
    newScrollX -= static_cast<double>(visibleWidth) * 0.12;

  pianoRoll.setScrollX(newScrollX); // clamps to the timeline start/end
  pianoRollView.repaintOverviewViewport();

  // Let a host selection visually win over the playback follow cursor for a
  // short moment, even if the transport is running elsewhere.
  suppressPlaybackFollowUntilMs =
      juce::Time::getMillisecondCounterHiRes() + 1200.0;
}

void MainComponent::updatePlaybackPosition(double timeSeconds)
{
  if (!isPluginMode())
    return;

  // The host reports transport position on ITS timeline; everything below is
  // in project time. Convert here, at the boundary. Do not clamp before the
  // conversion - with a negative display offset a valid host position maps to
  // a valid project position that a zero clamp would destroy.
  // Track mode may show host time before the active take's own zero, i.e. a
  // negative project time; the canvas's timeline start is the true floor.
  double displayTime = std::max(pianoRoll.getTimelineStart(),
                                pianoRoll.timelineToProject(timeSeconds));

  // The host playhead can continue past the active ARA region. Retain that
  // furthest position as part of the timeline so follow-playback can scroll
  // there instead of stopping at the region's audio end.
  if (pianoRoll.extendTimelineTo(displayTime))
    pianoRollView.refreshOverview();

  // Update cursor position using the same mechanism as AudioEngine
  heardPosition(displayTime);
}

void MainComponent::updateHostPlaybackState(bool hostIsPlaying)
{
  if (!isPluginMode())
    return;

  // For an audition from the headphones (timerCallback): since when the
  // host has played; one begun while it played gives way the next time.
  if (hostIsPlaying && !isPlaying)
    hostPlayingSinceMs = juce::Time::getMillisecondCounterHiRes();
  if (!hostIsPlaying)
    previewRegionWasProjectPlaying = false;

  isPlaying = hostIsPlaying;
  toolbar.setPlaying(hostIsPlaying);
  pianoRoll.setPlaybackActive(hostIsPlaying);
}

void MainComponent::updateHostTimelineState(double bpm, int numerator,
                                            int denominator)
{
  if (!isPluginMode())
    return;

  hasCachedHostTimelineState = true;
  cachedHostTempoBpm = bpm;
  cachedHostBeatNumerator = numerator;
  cachedHostBeatDenominator = denominator;
  applyEffectiveHostTimelineState();
}

void MainComponent::updateHostMusicalTimeline(bool available, double bpm,
                                              int numerator, int denominator,
                                              bool hasSignature)
{
  if (!isPluginMode())
    return;

  hasAraMusicalTimeline = available && std::isfinite(bpm) && bpm > 0.0;
  if (hasAraMusicalTimeline)
  {
    araMusicalTempoBpm = bpm;
    araMusicalHasSignature = hasSignature && numerator > 0 && denominator > 0;
    if (araMusicalHasSignature)
    {
      araMusicalBeatNumerator = numerator;
      araMusicalBeatDenominator = denominator;
    }
  }
  applyEffectiveHostTimelineState();
}

void MainComponent::applyEffectiveHostTimelineState()
{
  // The ARA musical context is authoritative when the host provides one: in
  // Pro Tools the playhead seen by the editor's instance keeps reporting the
  // 120 BPM default (#30). The playhead still supplies the meter if the
  // context has no bar signatures.
  if (hasAraMusicalTimeline)
  {
    applyHostTimelineState(
        araMusicalTempoBpm,
        araMusicalHasSignature ? araMusicalBeatNumerator : cachedHostBeatNumerator,
        araMusicalHasSignature ? araMusicalBeatDenominator
                               : cachedHostBeatDenominator);
    return;
  }

  if (hasCachedHostTimelineState)
    applyHostTimelineState(cachedHostTempoBpm, cachedHostBeatNumerator,
                           cachedHostBeatDenominator);
}

void MainComponent::applyHostTimelineState(double bpm, int numerator,
                                           int denominator)
{
  // Analysis and project restoration can replace timeline settings without a
  // host tempo change. Reapply the host values whenever a project is bound.
  if (auto *project = getProject())
  {
    project->setTimelineTempoBpm(bpm);
    project->setTimelineBeatSignature(numerator, denominator);
  }
  parameterPanel.setHostTimelineState(bpm, numerator, denominator);
  pianoRoll.setTimelineTempoBpm(bpm);
  pianoRoll.setTimelineBeatSignature(numerator, denominator);
}

void MainComponent::updateHostLoopRange(double startSeconds, double endSeconds,
                                        bool enabled, bool hasRange)
{
  hasCachedHostLoopRange = true;
  cachedHostLoopStartSeconds = startSeconds;
  cachedHostLoopEndSeconds = endSeconds;
  cachedHostLoopEnabled = enabled;
  cachedHostLoopHasRange = hasRange;

  applyCachedHostLoopRange();
}

void MainComponent::applyCachedHostLoopRange()
{
  if (!hasCachedHostLoopRange)
    return;

  auto *project = getProject();
  if (!project)
    return;

  if (cachedHostLoopHasRange &&
      cachedHostLoopEndSeconds > cachedHostLoopStartSeconds)
  {
    // Cached values are host timeline seconds; the project's loop range is
    // stored in project (modification) time, same as everything else drawn.
    project->setLoopRange(
        pianoRoll.timelineToProject(cachedHostLoopStartSeconds),
        pianoRoll.timelineToProject(cachedHostLoopEndSeconds));
    project->setLoopEnabled(cachedHostLoopEnabled);
  }
  else
  {
    if (cachedHostLoopHasRange)
      project->clearLoopRange();
    else
      project->setLoopEnabled(false);
  }

  toolbar.setLoopEnabled(cachedHostLoopEnabled);
  pianoRoll.repaint();
}

bool MainComponent::hasAnalyzedProject() const
{
  if (auto *project = getProject())
  {
    auto &audioData = project->getAudioData();
    return audioData.waveform.getNumSamples() > 0 && !audioData.f0.empty();
  }
  return false;
}

void MainComponent::bindRealtimeProcessor(RealtimePitchProcessor &processor)
{
  processor.setProject(getProject());
}

juce::String MainComponent::serializeProjectJson() const
{
  if (auto *project = getProject())
  {
    auto json = ProjectSerializer::toJson(*project);
    return juce::JSON::toString(json, false);
  }
  return {};
}

bool MainComponent::restoreProjectJson(const juce::String &jsonString)
{
  if (jsonString.isEmpty())
    return false;
  if (auto *project = getProject())
  {
    auto json = juce::JSON::parse(jsonString);
    if (json.isObject())
    {
      if (!ProjectSerializer::fromJson(*project, json))
        return false;

      pianoRoll.setProject(project);
      pianoRollView.setProject(project);
      restoreProjectPresentation();
      parameterPanel.setProject(project);
      toolbar.setTotalTime(project->getAudioData().getDuration());
      toolbar.setTransportEnabled(true);
      toolbar.setLoopEnabled(project->getLoopRange().enabled);
      applyCachedHostLoopRange();
      if (hasAnalyzedProject())
        fitAnalyzedPitchRangeToView(*project);
      repaint();
      notifyProjectDataChanged();
      return true;
    }
  }
  return false;
}

bool MainComponent::restoreProjectSnapshot(const Project &snapshot)
{
  liveRecordingActive = false;
  if (auto *project = getProject())
  {
    const auto macroParameters =
        isPluginMode() ? project->getMacroParameters() : nullptr;
    *project = snapshot;
    if (macroParameters)
    {
      macroParameters->midiReference = snapshot.getMidiReference();
      project->setMacroParameters(macroParameters);
    }
    pianoRoll.setProject(project);
    pianoRollView.setProject(project);
    restoreProjectPresentation();
    parameterPanel.setProject(project);
    toolbar.setTotalTime(project->getAudioData().getDuration());
    toolbar.setTransportEnabled(true);
    toolbar.setLoopEnabled(project->getLoopRange().enabled);
    applyCachedHostLoopRange();
    if (hasAnalyzedProject())
      fitAnalyzedPitchRangeToView(*project);
    repaint();
    notifyProjectDataChanged();
    return true;
  }
  return false;
}

void MainComponent::notifyHostStopped()
{
  if (!isPluginMode())
    return;

  if (previewRegionActive)
    return;

  updateHostPlaybackState(false);
}

void MainComponent::triggerResynthesis()
{
  if (!isPluginMode())
    return;

  // Triggered by DAW parameter automation (pitch offset, formant shift).
  // These parameters affect the complete render and do not dirty a particular
  // note, so explicitly request a full-range incremental pass.
  if (auto *project = getProject())
  {
    const int totalFrames = static_cast<int>(
        project->getAudioData().melSpectrogram.size());
    if (totalFrames > 0)
      project->setF0DirtyRange(0, totalFrames);
  }
  resynthesizeIncremental();
  notifyProjectDataChanged();
  if (onPitchEditFinished)
    onPitchEditFinished();
}

void MainComponent::setTrackViewModeAvailable(bool available) {
  toolbar.setTrackViewAvailable(available);
  // The left side panel is ARA only, like the Clip / Track toggle.
  toolbar.setLeftPanelAvailable(available);
  if (!available)
    workspace.showLeftPanel(false);
  pianoRollView.setTrackViewModeAvailable(available);
  const bool track = available && settingsManager != nullptr &&
                     settingsManager->getTrackViewMode();
  pianoRollView.setTrackViewMode(track);
  toolbar.setTrackViewMode(track);
}

void MainComponent::updateRegionPreviews(MainViewRegionPreviewList previews) {
  pianoRoll.setRegionPreviews(previews);
  pianoRollView.setRegionPreviews(std::move(previews));
}

void MainComponent::updateTrackList(
    const std::vector<MainViewTrackEntry> &tracks,
    const juce::String &activeKey) {
  trackListPanel.setTracks(tracks, activeKey);
  // "By track colour": the host's colour of the track edited.
  hostTracks = tracks;
  hostActiveTrack = activeKey;
  hostNoteColour = activeTrackColour(tracks, activeKey, trackListPanel.getUseDawTrackColour());
  applyNoteColouring();
}

void MainComponent::setHostTransportControlAvailable(bool available)
{
  hostTransportControlAvailable = available;

  // Play / stop / cycle only make sense when the host transport is reachable
  // (ARA). In non-ARA plugin mode the plugin cannot move the host playhead, so
  // those controls - and cycle-range editing on the timeline - stay inert.
  toolbar.setHostTransportAvailable(available);
  pianoRoll.setCycleEditEnabled(available);

  if (!available)
  {
    isPlaying = false;
    toolbar.setPlaying(false);
  }

  if (commandManager)
    commandManager->commandStatusChanged();
}

bool MainComponent::isARAModeActive() const
{
  // Check if we're in plugin mode and have project data from ARA
  // ARA mode is indicated by having project data but no manual capture
  // In ARA mode, audio comes from ARA document controller, not from
  // processBlock
  if (!isPluginMode())
    return false;

  // If we have project data and it wasn't captured manually, it's likely from
  // ARA This is a heuristic - in a real implementation, we'd track this
  // explicitly
  if (auto *project = getProject();
      project && project->getAudioData().waveform.getNumSamples() > 0)
  {
    // Check if we're not currently capturing (which would indicate non-ARA
    // mode) Note: This requires access to PluginProcessor, which we don't have
    // here A better approach would be to set a flag when ARA audio is received
    return true; // Assume ARA if we have project data in plugin mode
  }

  return false;
}

// ApplicationCommandTarget interface implementations
juce::ApplicationCommandTarget *MainComponent::getNextCommandTarget()
{
  return nullptr;
}

void MainComponent::getAllCommands(juce::Array<juce::CommandID> &commands)
{
  // Register all application commands that MainComponent handles
  const juce::CommandID commandArray[] = {
      // File commands
      CommandIDs::openFile,
      CommandIDs::saveProject,
      CommandIDs::saveProjectAs,
      CommandIDs::relinkRecording,
      CommandIDs::showWizard,
      CommandIDs::projectLength,
      CommandIDs::exportAudio,
      CommandIDs::exportMidi,
      CommandIDs::quit,

      // Edit commands
      CommandIDs::undo,
      CommandIDs::redo,
      CommandIDs::selectAll,
      CommandIDs::locatorsToClip,
      CommandIDs::toggleSnap,
      CommandIDs::soloEditedTrack,
      CommandIDs::muteEditedTrack,
      CommandIDs::toggleMetronome,
      CommandIDs::barAtPlayhead,

      // View commands
      CommandIDs::showSettings,
      CommandIDs::showAbout,
      CommandIDs::showPolyphonicLab,
      CommandIDs::showDeltaPitch,
      CommandIDs::showBasePitch,

      // Transport commands
      CommandIDs::playPause,
      CommandIDs::stop,
      CommandIDs::goToStart,
      CommandIDs::goToEnd,

      // Edit mode commands
      CommandIDs::activateMainTool,
      CommandIDs::activateSplitTool,
      CommandIDs::activatePitchShaperTool,
      CommandIDs::activateWarpTool,

      // View commands
      CommandIDs::zoomInHorizontal,
      CommandIDs::zoomOutHorizontal,
      CommandIDs::zoomInVertical,
      CommandIDs::zoomOutVertical,
      CommandIDs::zoomToSelection,
      CommandIDs::zoomToFullLength,

      // Debug recording
      CommandIDs::debugMark,

      // The frame monitor and its test
      CommandIDs::frameMonitor,
      CommandIDs::frameRateTest};

  commands.addArray(commandArray, sizeof(commandArray) / sizeof(commandArray[0]));
}

void MainComponent::getCommandInfo(juce::CommandID commandID,
                                   juce::ApplicationCommandInfo &result)
{
  const auto primaryModifier =
#if JUCE_MAC
      juce::ModifierKeys::commandModifier;
#else
      juce::ModifierKeys::ctrlModifier;
#endif
  auto *project = getProject();
  switch (commandID)
  {
  // File commands
  case CommandIDs::openFile:
    result.setInfo(TR("command.open_audio"), TR("command.open_audio.desp"), TR("menu.file"), 0);
    result.addDefaultKeypress('o', primaryModifier);
    break;

  case CommandIDs::saveProject:
    result.setInfo(TR("command.save_project"), TR("command.save_project.desp"), TR("menu.file"), 0);
    result.addDefaultKeypress('s', primaryModifier);
    result.setActive(project != nullptr);
    break;

  case CommandIDs::saveProjectAs:
    result.setInfo(TR("command.save_project_as"), TR("command.save_project_as.desp"),
                   TR("menu.file"), 0);
    result.addDefaultKeypress('s', primaryModifier | juce::ModifierKeys::shiftModifier);
    result.setActive(project != nullptr);
    break;

  case CommandIDs::relinkRecording:
    result.setInfo(TR("command.relink_recording"), TR("command.relink_recording.desp"),
                   TR("menu.file"), 0);
    // The plug-in's recording is the host's.
    result.setActive(project != nullptr && !isPluginMode() &&
                     project->getRecordingFingerprint().isValid());
    break;
  case CommandIDs::projectLength:
    result.setInfo(TR("command.project_length"), TR("command.project_length.desp"), TR("menu.file"), 0);
    result.setActive(!isPluginMode() && !isLoadingAudio.load() && leadTracks.hasLength());
    break;
  case CommandIDs::showWizard:
    result.setInfo(TR("command.wizard"), TR("command.wizard.desp"), TR("menu.file"), 0);
    // The plug-in has no wizard (spec section 15).
    result.setActive(!isPluginMode() && !isLoadingAudio.load());
    break;

  case CommandIDs::exportAudio:
    result.setInfo(TR("command.export_audio"), TR("command.export_audio.desp"), TR("menu.file"), 0);
    result.addDefaultKeypress('e', primaryModifier);
    result.setActive(project != nullptr &&
                     project->getAudioData().waveform.getNumSamples() > 0);
    break;

  case CommandIDs::exportMidi:
    result.setInfo(TR("command.export_midi"), TR("command.export_midi.desp"), TR("menu.file"), 0);
    result.setActive(project != nullptr && !project->getNotes().empty());
    break;

  case CommandIDs::quit:
    result.setInfo(TR("command.quit"), TR("command.quit.desp"), TR("menu.file"), 0);
    result.addDefaultKeypress('q', primaryModifier);
    result.setActive(!isPluginMode());
    break;

  // Edit commands
  case CommandIDs::undo:
    result.setInfo(TR("command.undo"), TR("command.undo.desp"), TR("menu.edit"), 0);
    result.addDefaultKeypress('z', primaryModifier);
    result.setActive(isPluginMode() || historyCanUndo());
    break;

  case CommandIDs::redo:
    result.setInfo(TR("command.redo"), TR("command.redo.desp"), TR("menu.edit"), 0);
#if JUCE_MAC
    result.addDefaultKeypress('z', primaryModifier | juce::ModifierKeys::shiftModifier);
#else
    result.addDefaultKeypress('y', primaryModifier);
#endif
    result.setActive(isPluginMode() || historyCanRedo());
    break;

  case CommandIDs::selectAll:
    result.setInfo(TR("command.select_all"), TR("command.select_all.desp"), TR("menu.edit"), 0);
    result.addDefaultKeypress('a', primaryModifier);
    result.setActive(project != nullptr);
    break;
  case CommandIDs::locatorsToClip:
    // P, wherever the keyboard focus is (Cubase's); the plug-in has no lane.
    result.setInfo(TR("command.locators_to_clip"), TR("command.locators_to_clip.desp"), TR("menu.edit"), 0);
    if (!isPluginMode())
      result.addDefaultKeypress('p', juce::ModifierKeys::noModifiers);
    result.setActive(!isPluginMode() && pianoRoll.hasSelectionForLocators());
    break;
  case CommandIDs::toggleSnap:
    // J, as in Cubase; the plug-in's too (its toolbar has the same magnet).
    result.setInfo(TR("command.snap"), TR("command.snap.desp"), TR("menu.edit"), 0);
    result.addDefaultKeypress('j', juce::ModifierKeys::noModifiers);
    result.setTicked(pianoRoll.isTimelineSnapOn());
    break;
  case CommandIDs::soloEditedTrack:
  case CommandIDs::muteEditedTrack:
  {
    // S and M, as in Cubase (the user, 2026-12-03): the track being edited,
    // as a click on its S or M in the track list. The plug-in has no tracks.
    const bool solo = commandID == CommandIDs::soloEditedTrack;
    const auto *edited = isPluginMode() ? nullptr : session.find(leadTracks.activeId());
    result.setInfo(TR(solo ? "command.solo_track" : "command.mute_track"),
                   TR(solo ? "command.solo_track.desp" : "command.mute_track.desp"), TR("menu.edit"), 0);
    if (!isPluginMode())
      result.addDefaultKeypress(solo ? 's' : 'm', juce::ModifierKeys::noModifiers);
    result.setActive(edited != nullptr);
    result.setTicked(edited != nullptr && (solo ? edited->solo : edited->muted));
    break;
  }
  case CommandIDs::toggleMetronome:
    // C, as in Cubase (the user, 2026-12-04). The plug-in has none.
    result.setInfo(TR("command.metronome"), TR("command.metronome.desp"), TR("menu.edit"), 0);
    if (!isPluginMode())
      result.addDefaultKeypress('c', juce::ModifierKeys::noModifiers);
    result.setActive(!isPluginMode());
    result.setTicked(metronomeOn);
    break;
  case CommandIDs::barAtPlayhead:
    result.setInfo(TR("command.bar_at_playhead"), TR("command.bar_at_playhead.desp"), TR("menu.edit"), 0);
    result.setActive(!isPluginMode() && project != nullptr);
    break;

  // View commands
  case CommandIDs::showSettings:
    result.setInfo(TR("command.settings"), TR("command.settings.desp"), TR("menu.view"), 0);
    result.addDefaultKeypress(',', primaryModifier);
    break;

  case CommandIDs::showAbout:
    result.setInfo(TR("command.about"), TR("command.about.desp"), TR("menu.view"), 0);
    break;

  case CommandIDs::showPolyphonicLab:
    result.setInfo(TR("command.polyphonic_lab"), TR("command.polyphonic_lab.desp"),
                   TR("menu.view"), 0);
    result.setActive(!isPluginMode());
    break;

  case CommandIDs::showDeltaPitch:
    result.setInfo(TR("command.show_delta_pitch"), TR("command.show_delta_pitch.desp"), TR("menu.view"), 0);
    result.addDefaultKeypress('d', primaryModifier | juce::ModifierKeys::shiftModifier);
    result.setTicked(settingsManager->getShowDeltaPitch());
    break;

  case CommandIDs::showBasePitch:
    result.setInfo(TR("command.show_base_pitch"), TR("command.show_base_pitch.desp"), TR("menu.view"), 0);
    result.addDefaultKeypress('b', primaryModifier | juce::ModifierKeys::shiftModifier);
    result.setTicked(settingsManager->getShowBasePitch());
    break;

  // Transport commands
  case CommandIDs::playPause:
    result.setInfo(TR("command.play_pause"), TR("command.play_pause.desp"), TR("category.transport"), 0);
    // In plugin mode space is normally left to the host. JUCE's Windows peer
    // forwards unhandled keys to the host window, but the Linux X11 peer does
    // not, so a focused editor would swallow space. Bind it on Linux; the
    // setActive() guard below keeps it inert without ARA transport control.
   #if JUCE_LINUX || JUCE_BSD
    result.addDefaultKeypress(juce::KeyPress::spaceKey, juce::ModifierKeys::noModifiers);
   #else
    if (!isPluginMode())
      result.addDefaultKeypress(juce::KeyPress::spaceKey, juce::ModifierKeys::noModifiers);
   #endif
    // Non-ARA plugin mode has no host transport to drive.
    result.setActive(project != nullptr && hostTransportControlAvailable);
    break;

  case CommandIDs::stop:
    result.setInfo(TR("command.stop"), TR("command.stop.desp"), TR("category.transport"), 0);
    result.addDefaultKeypress(juce::KeyPress::escapeKey, juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr && isPlaying &&
                     hostTransportControlAvailable);
    break;

  case CommandIDs::goToStart:
    result.setInfo(TR("command.go_to_start"), TR("command.go_to_start.desp"), TR("category.transport"), 0);
    result.addDefaultKeypress(juce::KeyPress::homeKey, juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr);
    break;

  case CommandIDs::goToEnd:
    result.setInfo(TR("command.go_to_end"), TR("command.go_to_end.desp"), TR("category.transport"), 0);
    result.addDefaultKeypress(juce::KeyPress::endKey, juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr);
    break;

  // Edit mode commands
  case CommandIDs::activateMainTool:
    result.setInfo(TR("command.main_tool"), TR("command.main_tool.desp"),
                   TR("category.edit_mode"), 0);
    result.addDefaultKeypress('1', juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr && toolGroupEnabled);
    result.setTicked(pianoRoll.getEditMode() == EditMode::Select);
    break;

  case CommandIDs::activateSplitTool:
    result.setInfo(TR("command.split_tool"), TR("command.split_tool.desp"),
                   TR("category.edit_mode"), 0);
    result.addDefaultKeypress('2', juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr && toolGroupEnabled);
    result.setTicked(pianoRoll.getEditMode() == EditMode::Split);
    break;

  case CommandIDs::activatePitchShaperTool:
    result.setInfo(TR("command.pitch_shaper_tool"), TR("command.pitch_shaper_tool.desp"),
                   TR("category.edit_mode"), 0);
    result.addDefaultKeypress('3', juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr && toolGroupEnabled);
    result.setTicked(pianoRoll.getEditMode() == EditMode::PitchShaper);
    break;

  case CommandIDs::activateWarpTool:
    result.setInfo(TR("command.warp_tool"), TR("command.warp_tool.desp"),
                   TR("category.edit_mode"), 0);
    result.addDefaultKeypress('4', juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr && toolGroupEnabled);
    result.setTicked(pianoRoll.getEditMode() == EditMode::Warp);
    break;

  // View commands
  case CommandIDs::zoomInHorizontal:
    result.setInfo(TR("command.zoom_in_horizontal"), TR("command.zoom_in_horizontal.desp"),
                   TR("category.view"), 0);
    result.addDefaultKeypress('h', juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr);
    break;

  case CommandIDs::zoomOutHorizontal:
    result.setInfo(TR("command.zoom_out_horizontal"), TR("command.zoom_out_horizontal.desp"),
                   TR("category.view"), 0);
    result.addDefaultKeypress('g', juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr);
    break;

  case CommandIDs::zoomInVertical:
    result.setInfo(TR("command.zoom_in_vertical"), TR("command.zoom_in_vertical.desp"),
                   TR("category.view"), 0);
    result.addDefaultKeypress('h', juce::ModifierKeys::shiftModifier);
    result.setActive(project != nullptr);
    break;

  case CommandIDs::zoomOutVertical:
    result.setInfo(TR("command.zoom_out_vertical"), TR("command.zoom_out_vertical.desp"),
                   TR("category.view"), 0);
    result.addDefaultKeypress('g', juce::ModifierKeys::shiftModifier);
    result.setActive(project != nullptr);
    break;

  case CommandIDs::zoomToSelection:
    result.setInfo(TR("command.zoom_to_selection"), TR("command.zoom_to_selection.desp"),
                   TR("category.view"), 0);
    result.addDefaultKeypress('s', juce::ModifierKeys::shiftModifier);
    result.setActive(project != nullptr);
    break;

  case CommandIDs::zoomToFullLength:
    result.setInfo(TR("command.zoom_to_full_length"), TR("command.zoom_to_full_length.desp"),
                   TR("category.view"), 0);
    result.addDefaultKeypress('f', juce::ModifierKeys::shiftModifier);
    result.setActive(project != nullptr);
    break;

  case CommandIDs::debugMark:
    result.setInfo(TR("command.debug_mark"), TR("command.debug_mark.desp"),
                   TR("category.view"), 0);
    // (Shift+M since 2026-12-03: M alone mutes the track being edited.)
    result.addDefaultKeypress('m', juce::ModifierKeys::shiftModifier);
    result.setActive(project != nullptr && project->getDebugJournal().isEnabled());
    break;

  case CommandIDs::frameMonitor:
    result.setInfo(TR("command.frame_monitor"), TR("command.frame_monitor.desp"),
                   TR("menu.view"), 0);
    result.addDefaultKeypress('f', primaryModifier | juce::ModifierKeys::altModifier);
    result.setTicked(pianoRoll.isFrameMonitorShown());
    break;

  case CommandIDs::frameRateTest:
    result.setInfo(TR("command.frame_rate_test"), TR("command.frame_rate_test.desp"),
                   TR("menu.view"), 0);
    result.setActive(!isPluginMode() && project != nullptr &&
                     !(frameRateScript != nullptr && frameRateScript->isRunning()));
    break;

  default:
    break;
  }
}

bool MainComponent::perform(const ApplicationCommandTarget::InvocationInfo &info)
{
  // While the wizard shows, the project under it is not edited: only the
  // commands that open, save, set up or leave get through, and the space bar
  // is the key check's.
  if (wizardIsShowing())
  {
    switch (info.commandID)
    {
    case CommandIDs::openFile:
    case CommandIDs::saveProject:
    case CommandIDs::saveProjectAs:
    case CommandIDs::showSettings:
    case CommandIDs::showAbout:
    case CommandIDs::quit:
      break;
    case CommandIDs::playPause:
      if (wizardModel.page == wizard::Page::keyCheck)
        wizardPlayStop();
      return true;
    default:
      return true;
    }
  }

  switch (info.commandID)
  {
  case CommandIDs::debugMark:
    markDebugJournal();
    return true;

  case CommandIDs::frameMonitor:
    pianoRoll.setFrameMonitorShown(!pianoRoll.isFrameMonitorShown());
    commandManager->commandStatusChanged();
    return true;

  case CommandIDs::frameRateTest:
    startFrameRateTest();
    return true;

  // File commands
  case CommandIDs::openFile:
    this->openFile();
    return true;

  case CommandIDs::saveProject:
    this->saveProject();
    return true;

  case CommandIDs::saveProjectAs:
    this->saveProject(true);
    return true;

  case CommandIDs::relinkRecording:
    relinkProjectRecording();
    return true;

  case CommandIDs::projectLength:
    askProjectLength();
    return true;

  case CommandIDs::showWizard:
    showWizard();
    return true;

  case CommandIDs::exportAudio:
    exportFile();
    return true;

  case CommandIDs::exportMidi:
    exportMidiFile();
    return true;

  case CommandIDs::quit:
    juce::JUCEApplication::getInstance()->systemRequestedQuit();
    return true;

  // Edit commands
  case CommandIDs::undo:
    if (isPluginMode())
    {
      if (undoManager != nullptr && undoManager->canUndo())
        this->undo();
      return true; // Consume in plugin mode to avoid host-level undo conflicts
    }
    this->undo();
    return true;

  case CommandIDs::redo:
    if (isPluginMode())
    {
      if (undoManager != nullptr && undoManager->canRedo())
        this->redo();
      return true; // Consume in plugin mode to avoid host-level redo conflicts
    }
    this->redo();
    return true;

  case CommandIDs::locatorsToClip:
    pianoRoll.locatorsToSelection();
    return true;
  case CommandIDs::toggleSnap:
    pianoRoll.toggleTimelineSnap();
    notifyProjectDataChanged();
    return true;
  case CommandIDs::soloEditedTrack:
  case CommandIDs::muteEditedTrack:
    toggleEditedTrack(info.commandID == CommandIDs::soloEditedTrack);
    return true;
  case CommandIDs::toggleMetronome:
    setMetronomeOn(!metronomeOn);
    return true;
  case CommandIDs::barAtPlayhead:
    askBarAtPlayhead();
    return true;
  case CommandIDs::selectAll:
    if (auto *project = getProject())
    {
      project->selectAllNotes();
      pianoRoll.repaint();
    }
    return true;

  // View commands
  case CommandIDs::showSettings:
    showSettings();
    return true;

  case CommandIDs::showAbout:
    showAboutPopup();
    return true;

  case CommandIDs::showPolyphonicLab:
    showPolyphonicLab();
    return true;

  case CommandIDs::showDeltaPitch:
  {
    bool newState = !settingsManager->getShowDeltaPitch();
    pianoRoll.setShowDeltaPitch(newState);
    settingsManager->setShowDeltaPitch(newState);
    settingsManager->saveConfig();
    commandManager->commandStatusChanged();
    return true;
  }

  case CommandIDs::showBasePitch:
  {
    bool newState = !settingsManager->getShowBasePitch();
    pianoRoll.setShowBasePitch(newState);
    settingsManager->setShowBasePitch(newState);
    settingsManager->saveConfig();
    commandManager->commandStatusChanged();
    return true;
  }

  // Transport commands
  case CommandIDs::playPause:
    if (isPlaying)
      pause();
    else
      play();
    return true;

  case CommandIDs::stop:
    this->stop();
    return true;

  case CommandIDs::goToStart:
    if (auto *project = getProject())
      setPlayhead(std::max(0.0, project->getAudioData().timelineOffsetSeconds));
    return true;

  case CommandIDs::goToEnd:
    if (auto *project = getProject())
    {
      setPlayhead(project->getAudioData().getDuration());
    }
    return true;

  // Edit mode commands
  case CommandIDs::activateMainTool:
    if (toolGroupEnabled)
      setEditMode(EditMode::Select);
    return true;

  case CommandIDs::activateSplitTool:
    if (toolGroupEnabled)
      setEditMode(EditMode::Split);
    return true;

  case CommandIDs::activatePitchShaperTool:
    if (toolGroupEnabled)
      setEditMode(EditMode::PitchShaper);
    return true;

  case CommandIDs::activateWarpTool:
    if (toolGroupEnabled)
      setEditMode(EditMode::Warp);
    return true;

  case CommandIDs::zoomInHorizontal:
    pianoRoll.zoomHorizontallyBy(1.5f);
    return true;

  case CommandIDs::zoomOutHorizontal:
    pianoRoll.zoomHorizontallyBy(1.0f / 1.5f);
    return true;

  case CommandIDs::zoomInVertical:
    pianoRoll.zoomVerticallyBy(1.25f);
    return true;

  case CommandIDs::zoomOutVertical:
    pianoRoll.zoomVerticallyBy(1.0f / 1.25f);
    return true;

  case CommandIDs::zoomToSelection:
    pianoRoll.glideToNotes();
    return true;

  case CommandIDs::zoomToFullLength:
  {
    // The user, 2026-11-27: Shift+F seemed to do nothing. Said, to tell a
    // key that never came from a zoom that came to nothing.
    const double before = pianoRoll.getPixelsPerSecond();
    pianoRoll.glideToFullLength();
    LOG("command: zoom to full length, " + juce::String(before, 2) + " -> " +
        juce::String(pianoRoll.viewGoingToPixelsPerSecond(), 2) + " px/s, timeline " +
        juce::String(pianoRoll.getTimelineLength(), 2) + " s, view " +
        juce::String(pianoRoll.getVisibleContentWidth()) + " px");
  }
    return true;

  default:
    return false;
  }
}

void MainComponent::showPolyphonicLab()
{
  // Experimental. The Lab plays through this window's audio device, so it is
  // standalone only, and it works on its own copy of the audio (PolyLab.h).
  if (isPluginMode())
    return;
  auto *audioEngine =
      editorController ? editorController->getAudioEngine() : nullptr;
  if (audioEngine == nullptr)
    return;

  if (polyLabWindow == nullptr)
  {
    juce::Component::SafePointer<MainComponent> safeThis(this);
    polyLabWindow = std::make_unique<PolyLabWindow>(
        audioEngine->getDeviceManager(),
        [safeThis](PolyLabSource &source)
        {
          auto *project = safeThis != nullptr ? safeThis->getProject() : nullptr;
          if (project == nullptr)
            return false;
          const auto &audio = project->getAudioData();
          const auto &buffer = audio.originalWaveform.getNumSamples() > 0
                                   ? audio.originalWaveform
                                   : audio.waveform;
          if (buffer.getNumSamples() == 0 || audio.sampleRate <= 0)
            return false;
          source.audio.makeCopyOf(buffer);
          source.sampleRate = audio.sampleRate;
          source.name = project->getFilePath().getFileNameWithoutExtension();
          if (source.name.isEmpty())
            source.name = project->getName();
          return true;
        });
  }
  polyLabWindow->open();
}

void MainComponent::restoreProjectPresentation()
{
  auto *project = getProject();
  if (project == nullptr)
    return;
  pianoRollView.setOverviewVisible(project->thumbnailVisible);
  // The window as the project remembers it: the standalone's only (the
  // plug-in's editor is the host's size).
  // Not a track of a song's: its tracks each remember another window.
  const bool trackOfSong =
      !isPluginMode() && (leadLoading.isNotEmpty() || sessionsave::needsSessionFile(session));
  const auto remembered = WindowSizing::rememberedSizeToApply(
      isPluginMode(), trackOfSong, project->uiWidth, project->uiHeight);
  if (!isPluginMode() && project->uiWidth > 0 && project->uiHeight > 0)
    LOG("window: the track file remembers " + juce::String(project->uiWidth) + " x " +
        juce::String(project->uiHeight) +
        (remembered ? ", taken" : ", not taken (a track of a song)") + "; the window is " +
        juce::String(getWidth()) + " x " + juce::String(getHeight()));
  if (!remembered)
    return;
  const int width = remembered->x;
  const int height = remembered->y;
  auto size = juce::Point<int>(width, height);
  if (auto *display = WindowSizing::getDisplayForComponent(this))
    size = WindowSizing::getClampedSize(width, height, *display,
                                       WindowSizing::Constraints());
  if (auto *window = findParentComponentOfClass<juce::DocumentWindow>())
  {
    window->setContentComponentSize(size.x, size.y);
    // The window grows from its top-left corner: bring it back inside the
    // screen when that pushed an edge off it (more likely at a larger
    // interface size, where the screen holds fewer points).
    if (auto *display = WindowSizing::getDisplayForComponent(window))
    {
      const auto maxBounds = WindowSizing::getMaxBounds(*display);
      auto bounds = window->getBounds();
      bounds.setSize(juce::jmin(bounds.getWidth(), maxBounds.getWidth()),
                     juce::jmin(bounds.getHeight(), maxBounds.getHeight()));
      window->setBounds(bounds.constrainedWithin(maxBounds));
    }
  }
  else
    setSize(size.x, size.y);
}


// Debug recording (DebugJournal.h): every history step goes into the
// project's journal with the notes it changed, while recording is on.
void MainComponent::wireDebugJournal(PitchUndoManager *manager)
{
  if (manager == nullptr)
    return;
  juce::Component::SafePointer<MainComponent> safeThis(this);
  manager->onHistoryEvent = [safeThis](const juce::String &kind, const juce::String &name)
  {
    if (safeThis == nullptr)
      return;
    if (auto *project = safeThis->getProject())
      project->getDebugJournal().recordHistory(project->getNotes(), kind, name,
                                               safeThis->pianoRoll.getCursorTime());
  };
}

// M while recording: where the user heard something, at the playhead.
void MainComponent::startFrameRateTest()
{
  if (isPluginMode() || getProject() == nullptr)
    return;
  if (frameRateScript != nullptr && frameRateScript->isRunning())
    return;
  if (isPlaying)
    pause();
  FrameRateScript::Hooks hooks;
  hooks.playhead = [this] { return pianoRoll.getCursorTime(); };
  hooks.setPlayhead = [this](double time) { setPlayhead(time, false); };
  hooks.setPlaying = [this](bool on)
  {
    if (on && !isPlaying)
      play();
    else if (!on && isPlaying)
      pause();
  };
  hooks.silence = [this](bool silenced)
  {
    if (auto *engine = editorController ? editorController->getAudioEngine() : nullptr)
      engine->setOutputSilenced(silenced);
  };
  hooks.finished = [this]
  {
    if (frameRateScript != nullptr)
      LOG("frame rate test: written to " + frameRateScript->getResultFile().getFullPathName());
    commandManager->commandStatusChanged();
  };
  frameRateScript = std::make_unique<FrameRateScript>(pianoRoll, std::move(hooks));
  // PITCHNET_FPS_REPLAY (tests): a log of the wheel by hand, played again
  // after the test's own moves; PITCHNET_FPS_REPLAY_ONLY=1: alone.
  const auto replayPath = juce::SystemStats::getEnvironmentVariable("PITCHNET_FPS_REPLAY", {});
  if (replayPath.isNotEmpty())
  {
    auto events = FrameRateScript::readReplay(juce::File(replayPath));
    LOG("frame rate test: replaying " + juce::String(static_cast<int>(events.size())) +
        " events of " + replayPath);
    frameRateScript->setReplay(
        std::move(events),
        juce::SystemStats::getEnvironmentVariable("PITCHNET_FPS_REPLAY_ONLY", {}).isNotEmpty());
  }
  LOG("frame rate test: started");
  frameRateScript->start();
  commandManager->commandStatusChanged();
}

void MainComponent::markDebugJournal()
{
  auto *project = getProject();
  if (project == nullptr || !project->getDebugJournal().isEnabled())
    return;
  const double at = pianoRoll.getCursorTime();
  project->getDebugJournal().recordMark(at);
  project->setModified(true);
  const int minutes = static_cast<int>(at / 60.0);
  const double seconds = at - minutes * 60.0;
  LOG(juce::String::formatted("debug mark at %d:%06.3f", minutes, seconds));
  toolbar.showProgress(TR("progress.debug_marked") +
                       juce::String::formatted(" %02d:%06.3f", minutes, seconds));
  juce::Component::SafePointer<MainComponent> safeThis(this);
  juce::Timer::callAfterDelay(1200, [safeThis]()
                              {
    if (safeThis != nullptr)
      safeThis->toolbar.hideProgress(); });
}
