// Main.cpp - Cross-platform entry point (macOS uses native menu inside
// MainComponent)

#include "JuceHeader.h"
#include "UI/MainComponent.h"
#include "UI/Main/SettingsManager.h"
#include "UI/StyledComponents.h"
#include "Utils/AppLogger.h"
#include "Utils/Constants.h"
#include "Utils/Localization.h"
#include "Utils/PlatformUtils.h"
#include "Utils/UI/Theme.h"
#include "Utils/UI/WindowSizing.h"
#include "Utils/UI/TimecodeFont.h"

#include <iostream>

#if JUCE_WINDOWS
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

namespace {
void configureWindowsTitleBarColour(HWND hwnd) {
  if (hwnd == nullptr)
    return;

  const DWORD useImmersiveDarkMode = theme::palette().light ? 0 : 1;
  DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/,
                        &useImmersiveDarkMode, sizeof(useImmersiveDarkMode));

  constexpr DWORD windowCornerPreferenceRound = 2; // DWMWCP_ROUND
  DwmSetWindowAttribute(hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/,
                        &windowCornerPreferenceRound,
                        sizeof(windowCornerPreferenceRound));

  const auto bar = theme::palette().titleBar; // the default's #232323
  const COLORREF titleBarColour = RGB(bar.getRed(), bar.getGreen(), bar.getBlue());
  DwmSetWindowAttribute(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &titleBarColour,
                        sizeof(titleBarColour));
  DwmSetWindowAttribute(hwnd, 34 /*DWMWA_BORDER_COLOR*/, &titleBarColour,
                        sizeof(titleBarColour));

  const auto text = theme::hue(0xFFECEFF5u);
  const COLORREF titleTextColour = RGB(text.getRed(), text.getGreen(), text.getBlue());
  DwmSetWindowAttribute(hwnd, 36 /*DWMWA_TEXT_COLOR*/, &titleTextColour,
                        sizeof(titleTextColour));
}
} // namespace
#endif

namespace {
// Resolves the first non-option argument to a file the app should open.
// Options (anything starting with '-') are skipped so future flags don't get
// mistaken for a path. Relative paths resolve against the working directory.
juce::File findFileArgument(juce::String &unreadablePath) {
  for (const auto &arg : juce::JUCEApplication::getCommandLineParameterArray()) {
    const auto path = arg.unquoted().trim();
    if (path.isEmpty() || path.startsWithChar('-'))
      continue;

    const auto file =
        juce::File::getCurrentWorkingDirectory().getChildFile(path);
    if (file.existsAsFile())
      return file;

    unreadablePath = path;
    return {};
  }

  return {};
}
} // namespace

class SplashComponent : public juce::Component, private juce::Timer {
public:
  SplashComponent() { startTimerHz(30); }

  void paint(juce::Graphics &g) override {
    auto bounds = getLocalBounds().toFloat();
    juce::ColourGradient background(
        juce::Colour(APP_COLOR_BACKGROUND).brighter(0.12f),
        bounds.getTopLeft(),
        juce::Colour(APP_COLOR_BACKGROUND).darker(0.12f),
        bounds.getBottomRight(),
        false);
    g.setGradientFill(background);
    g.fillAll();

    const auto titleFont = AppFont::getBoldFont(34.0f);
    const auto subtitleFont = AppFont::getFont(15.0f);

    g.setColour(theme::palette().inkMax);
    g.setFont(titleFont);
    g.drawText("PitchNet", getLocalBounds().reduced(24, 20),
               juce::Justification::centredTop);

    g.setColour(juce::Colour(APP_COLOR_PRIMARY));
    g.setFont(subtitleFont);
    g.drawText(TR("progress.loading"), 0, 150, getWidth(), 24,
               juce::Justification::centredTop);

    const float dotRadius = 5.0f;
    const float dotSpacing = 14.0f;
    const float baseY = 190.0f;
    const float startX = (getWidth() - dotSpacing * 2.0f) * 0.5f;

    for (int i = 0; i < 3; ++i) {
      const int phase = (tick / 6 + i) % 3;
      const float alpha = (phase == 0 ? 1.0f : (phase == 1 ? 0.6f : 0.35f));
      g.setColour(juce::Colour(APP_COLOR_PRIMARY).withAlpha(alpha));
      g.fillEllipse(startX + dotSpacing * static_cast<float>(i),
                    baseY - dotRadius, dotRadius * 2.0f, dotRadius * 2.0f);
    }
  }

private:
  void timerCallback() override {
    ++tick;
    repaint();
  }

  int tick = 0;
};

class SplashWindow : public juce::DocumentWindow {
public:
  SplashWindow()
      : juce::DocumentWindow("",
                             juce::Colour(APP_COLOR_BACKGROUND),
                             juce::DocumentWindow::closeButton,
                             false) {
    setUsingNativeTitleBar(false);
    setTitleBarButtonsRequired(0, false);
    setResizable(false, false);
    setAlwaysOnTop(true);
    setOpaque(true);

    auto *content = new SplashComponent();
    setContentOwned(content, true);
    setSize(420, 230);
    centreWithSize(getWidth(), getHeight());
    setVisible(true);
  }

  void closeButtonPressed() override {}
};

class PitchNetApplication : public juce::JUCEApplication {
public:
  PitchNetApplication() {}

  const juce::String getApplicationName() override { return "PitchNet"; }

  const juce::String getApplicationVersion() override { return "0.8.1"; }

  bool moreThanOneInstanceAllowed() override { return true; }

  void initialise(const juce::String &commandLine) override {
    juce::ignoreUnused(commandLine);
    // Before the run loop starts, where AppKit restores windows (K9).
    PlatformUtils::ignoreSavedWindowState();
    AppLogger::init();
    LOG("========== APP STARTING ==========");
    LOG("Initializing fonts...");
    AppFont::initialize();
    TimecodeFont::initialize();
    LOG("Loading localization...");
    Localization::loadFromSettings();
    // The colour scheme the user chose (config.json), before anything is drawn.
    theme::setCurrent(theme::schemeFromKey(SettingsManager::readColourScheme()));
    LOG("Localization loaded, showing splash...");
#if JUCE_STANDALONE_APPLICATION
    splashWindow = std::make_unique<SplashWindow>();
#endif

    juce::String unreadablePath;
    const auto fileToOpen = findFileArgument(unreadablePath);
    if (unreadablePath.isNotEmpty()) {
      LOG("Command line file not found: " + unreadablePath);
      std::cerr << "PitchNet: file not found: " << unreadablePath << std::endl;
    } else if (fileToOpen != juce::File{}) {
      LOG("Command line file: " + fileToOpen.getFullPathName());
    }

    juce::MessageManager::callAsync([this, fileToOpen]() {
      LOG("Creating MainWindow...");
      mainWindow = std::make_unique<MainWindow>(getApplicationName());
      splashWindow = nullptr;
      LOG("MainWindow created and visible");

      // Opened by itself, with no file: the two ways to begin (spec
      // section 15). A file Finder hands over later takes the screen away.
      if (fileToOpen != juce::File{})
        mainWindow->openFile(fileToOpen);
      else if (pendingOpenFile != juce::File{})
        mainWindow->openFile(pendingOpenFile);
      else
        mainWindow->showWelcome();
      pendingOpenFile = juce::File{};
    });
  }

  void shutdown() override {
    mainWindow = nullptr;
    TimecodeFont::shutdown();
    AppFont::shutdown(); // Release font resources before JUCE shuts down
  }

  void systemRequestedQuit() override {
    if (mainWindow != nullptr)
      mainWindow->requestClose([this] { quit(); });
    else
      quit();
  }

  // macOS hands a document opened from Finder (double-click, Open With, a
  // drop on the Dock icon) here, as a quoted path - also at launch, possibly
  // before the main window exists.
  void anotherInstanceStarted(const juce::String &commandLine) override {
    juce::StringArray args;
    args.addTokens(commandLine, true);
    for (const auto &arg : args) {
      const auto path = arg.unquoted().trim();
      if (path.isEmpty() || path.startsWithChar('-') ||
          !juce::File::isAbsolutePath(path))
        continue;
      const juce::File file(path);
      if (!file.existsAsFile())
        continue;
      LOG("Open document: " + file.getFullPathName());
      if (mainWindow != nullptr)
        mainWindow->openFile(file);
      else
        pendingOpenFile = file;
      return;
    }
  }

  class MainWindow : public juce::DocumentWindow, private theme::Listener {
  public:
    MainWindow(juce::String name)
        : DocumentWindow(name, juce::Colour(APP_COLOR_BACKGROUND),
                         DocumentWindow::allButtons,
                         false) // Don't add to desktop yet
    {
      LOG("MainWindow: constructor start");
      setName({});

      // Ensure window is opaque - this must be set before any
      // transparency-related operations
      setOpaque(true);

      LOG("MainWindow: creating MainComponent...");
      // Set content first, ensuring it's also opaque
      auto *content = new MainComponent();
      LOG("MainWindow: MainComponent created");
      content->setOpaque(true);
      setContentOwned(content, true);
      mainComponent = content;

      // Now set native title bar after content is set
      setUsingNativeTitleBar(true);

      setResizable(true, true);

      // Ensure window is still opaque before adding to desktop
      // (some operations might affect opacity state)
      setOpaque(true);

      LOG("MainWindow: adding to desktop...");
      // Now add to desktop after all properties are set
      addToDesktop();

      auto *display = WindowSizing::getDisplayForComponent(this);
      auto constraints = WindowSizing::Constraints();
      auto desiredSize = content->getSavedWindowSize();
      if (desiredSize.x <= 0 || desiredSize.y <= 0)
        desiredSize = {WindowSizing::kDefaultWidth, WindowSizing::kDefaultHeight};

      if (display != nullptr) {
        auto initialBounds = WindowSizing::getInitialBounds(
            desiredSize.x, desiredSize.y, *display, constraints);
        auto maxBounds = WindowSizing::getMaxBounds(*display);
        setBounds(initialBounds);
        setResizeLimits(constraints.minWidth, constraints.minHeight,
                        maxBounds.getWidth(), maxBounds.getHeight());
      } else {
        setSize(desiredSize.x, desiredSize.y);
        centreWithSize(getWidth(), getHeight());
      }

      LOG("MainWindow: initial size " + juce::String(getWidth()) + "x" +
          juce::String(getHeight()));
      setVisible(true);
      LOG("MainWindow: setVisible(true) done");

#if JUCE_WINDOWS
      if (auto *peer = getPeer()) {
        configureWindowsTitleBarColour(
            reinterpret_cast<HWND>(peer->getNativeHandle()));
      }
#elif JUCE_MAC
      // Configure native macOS title bar chrome.
      configureMacTitleBar();
      juce::Component::SafePointer<MainWindow> safeThis(this);
      juce::Timer::callAfterDelay(100, [safeThis]() {
        if (safeThis != nullptr)
          safeThis->configureMacTitleBar();
      });
#endif
    }

    void closeButtonPressed() override {
      JUCEApplication::getInstance()->systemRequestedQuit();
    }

    void requestClose(std::function<void()> onClose) {
      if (mainComponent != nullptr)
        mainComponent->requestClose(std::move(onClose));
      else
        onClose();
    }

    void openFile(const juce::File &file) {
      if (mainComponent != nullptr)
        mainComponent->openFileFromPath(file);
    }

    void showWelcome() {
      if (mainComponent != nullptr)
        mainComponent->showWelcome();
    }

  private:
    MainComponent *mainComponent = nullptr;

    // A change of scheme: the window's own ground and the title bar.
    void colourSchemeChanged() override {
      setBackgroundColour(APP_COLOR_BACKGROUND);
#if JUCE_WINDOWS
      if (auto *peer = getPeer())
        configureWindowsTitleBarColour(reinterpret_cast<HWND>(peer->getNativeHandle()));
#elif JUCE_MAC
      if (auto *peer = getPeer())
        showTitleBarLook(peer->getNativeHandle());
#endif
    }

#if JUCE_MAC
    void configureMacTitleBar() {
      setName({});

      if (auto *peer = getPeer()) {
        showTitleBarLook(peer->getNativeHandle());
        PlatformUtils::configureStandaloneTitleBar(peer->getNativeHandle());
      }
    }

    static void showTitleBarLook(void *nativeHandle) {
      const auto &p = theme::palette();
      const auto rgb = [](juce::Colour c) {
        return std::array<double, 3>{c.getRed() / 255.0, c.getGreen() / 255.0,
                                     c.getBlue() / 255.0};
      };
      // The title as it was in the default (white at 86 %), else the scheme's.
      const auto title = theme::isDefault()
                             ? std::array<double, 3>{0.86, 0.86, 0.86}
                             : rgb(theme::grey(0xFFDBDBDBu));
      PlatformUtils::setTitleBarLook(nativeHandle, p.light, rgb(p.titleBar), title);
    }
#endif

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainWindow)
  };

private:
  std::unique_ptr<MainWindow> mainWindow;
  juce::File pendingOpenFile; // opened from Finder before the window exists
#if JUCE_STANDALONE_APPLICATION
  std::unique_ptr<SplashWindow> splashWindow;
#endif
};

START_JUCE_APPLICATION(PitchNetApplication)
