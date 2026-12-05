#include "SettingsOverlay.h"
#include "Main/PluginUiScale.h"
#include "../Utils/Localization.h"
#include "../Utils/UI/Theme.h"

//==============================================================================
// SettingsOverlay
//==============================================================================

SettingsOverlay::SettingsOverlay(SettingsManager *settingsManager,
                                 juce::AudioDeviceManager *audioDeviceManager) {
  setOpaque(false);
  setInterceptsMouseClicks(true, true);
  setWantsKeyboardFocus(true);

  settingsComponent =
      std::make_unique<SettingsComponent>(settingsManager, audioDeviceManager);
  addAndMakeVisible(settingsComponent.get());
  naturalSize = {settingsComponent->getWidth(), settingsComponent->getHeight()};

  theme::keep(closeButton, [](juce::Component &c)
              {
                c.setColour(juce::TextButton::buttonColourId, APP_COLOR_SURFACE);
                c.setColour(juce::TextButton::textColourOffId, APP_COLOR_TEXT_PRIMARY);
                c.setColour(juce::TextButton::buttonOnColourId, APP_COLOR_SURFACE_RAISED);
                c.setColour(juce::TextButton::textColourOnId, theme::grey(0xFFFFFFFFu));
              });
  closeButton.setLookAndFeel(&DarkLookAndFeel::getInstance());
  closeButton.setMouseCursor(juce::MouseCursor::PointingHandCursor);
  closeButton.onClick = [this]() { closeIfPossible(); };
  addAndMakeVisible(closeButton);
}

SettingsOverlay::~SettingsOverlay() { closeButton.setLookAndFeel(nullptr); }

void SettingsOverlay::paint(juce::Graphics &g) {
  g.fillAll(APP_COLOR_OVERLAY_DIM);

  if (!contentBounds.isEmpty()) {
    juce::DropShadow shadow(APP_COLOR_OVERLAY_SHADOW, 24, {0, 8});
    shadow.drawForRectangle(g, contentBounds);
  }
}

void SettingsOverlay::resized() {
  auto bounds = getLocalBounds();

  if (settingsComponent != nullptr) {
    // Laid out as in a window of at least kLayoutWindow (the smallest window
    // until 2026-12-02), then the whole page made smaller in a smaller
    // window (down to half the screen) instead of cut off.
    const int layoutWidth = juce::jmax(bounds.getWidth(), kLayoutWindow.x);
    const int layoutHeight = juce::jmax(bounds.getHeight(), kLayoutWindow.y);
    const float scale = juce::jmin(1.0f,
                                   static_cast<float>(bounds.getWidth()) / static_cast<float>(layoutWidth),
                                   static_cast<float>(bounds.getHeight()) / static_cast<float>(layoutHeight));
    const int maxWidth = juce::jmax(420, layoutWidth - 80);
    const int maxHeight = juce::jmax(320, layoutHeight - 80);
    const int contentWidth = juce::jmin(naturalSize.x, maxWidth);
    const int contentHeight = juce::jmin(naturalSize.y, maxHeight);
    settingsComponent->setBounds(0, 0, contentWidth, contentHeight);
    contentBounds = juce::Rectangle<float>(static_cast<float>(contentWidth) * scale,
                                           static_cast<float>(contentHeight) * scale)
                        .withCentre(bounds.getCentre().toFloat())
                        .toNearestInt();
    settingsComponent->setTransform(juce::AffineTransform::scale(scale).translated(
        static_cast<float>(contentBounds.getX()), static_cast<float>(contentBounds.getY())));

    const int buttonSize = 24;
    closeButton.setBounds(contentBounds.getRight() - buttonSize - 10,
                          contentBounds.getY() + 8, buttonSize, buttonSize);
  }
}

void SettingsOverlay::mouseDown(const juce::MouseEvent &e) {
  if (!contentBounds.contains(e.getPosition()))
    closeIfPossible();
}

bool SettingsOverlay::keyPressed(const juce::KeyPress &key) {
  if (key == juce::KeyPress::escapeKey) {
    closeIfPossible();
    return true;
  }
  return false;
}

void SettingsOverlay::closeIfPossible() {
  if (onClose)
    onClose();
}

//==============================================================================
// SettingsDialog
//==============================================================================

SettingsDialog::SettingsDialog(SettingsManager *settingsManager,
                               juce::AudioDeviceManager *audioDeviceManager)
    // At the plug-in's interface size in the plug-in (PluginUiScale.h; the
    // standalone's applies to every window).
    : DialogWindow(TR("settings.title"), APP_COLOR_BACKGROUND, true, true,
                   uiscale::factor(pluginuiscale::current())) {
  // Set opaque before any other operations - this must be done first
  setOpaque(true);

  // Create and configure content component
  settingsComponent =
      std::make_unique<SettingsComponent>(settingsManager, audioDeviceManager);

  // Ensure content component is also opaque before setting it
  if (settingsComponent)
    settingsComponent->setOpaque(true);

  // Set content before native title bar
  setContentOwned(settingsComponent.get(), false);

  // Now set native title bar after content is set and opaque
  setUsingNativeTitleBar(true);

  // Set window properties
  setResizable(false, false);

  int dialogWidth = 460;
  int dialogHeight = audioDeviceManager != nullptr ? 600 : 320;
  if (settingsComponent != nullptr) {
    dialogWidth = settingsComponent->getWidth();
    dialogHeight = settingsComponent->getHeight();
  }
  centreWithSize(dialogWidth, dialogHeight);
}

void SettingsDialog::closeButtonPressed() { setVisible(false); }

void SettingsDialog::paint(juce::Graphics &g) {
  g.fillAll(APP_COLOR_BACKGROUND);
}
