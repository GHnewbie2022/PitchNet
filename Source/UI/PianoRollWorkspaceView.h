#pragma once

#include "Sliders.h"

#include "../JuceHeader.h"
#include "../Models/Project.h"
#include "../Utils/Localization.h"
#include "Buttons.h"
#include "PianoRollComponent.h"
#include "PianoRoll/OverviewPanel.h"
#include "Workspace/RoundedCard.h"
#include <functional>

class PianoRollWorkspaceView : public juce::Component, private juce::Timer {
public:
  explicit PianoRollWorkspaceView(PianoRollComponent &pianoRoll);
  ~PianoRollWorkspaceView() override;

  void paint(juce::Graphics &g) override;
  void resized() override;
  void timerCallback() override;

  void setProject(Project *project);
  void dismissPitchCenterPopup();
  void showPitchCenterPopup();
  // Opens the pitch macro popup, or cancels and closes it when it is open.
  void togglePitchCenterPopup();
  std::function<std::vector<TrackPitchMacroTarget>()> getTrackPitchMacroTargets;
  void refreshOverview();
  void repaintOverviewViewport();
  void setOverviewVisible(bool visible);
  std::function<void(bool)> onOverviewVisibilityChanged;
  void setRegionPreviews(MainViewRegionPreviewList previews);
  // Clip / Track mode (ARA only). The toggle itself lives in the toolbar.
  void setTrackViewModeAvailable(bool available);
  void setTrackViewMode(bool track);
  bool isTrackViewMode() const { return pianoRoll.isTrackViewMode(); }
  void setShowSegmentsDebug(bool show);
  PianoRollComponent &getPianoRoll() { return pianoRoll; }
  std::function<void()> onAutoZoomRequested;

  // The overview under the piano roll opened or closed, as its button does
  // (motion.md section 3): it slides up and back, kOverviewSlideMs on the
  // shared curve, stepped by the screen's frames; turned round part way,
  // from where it is. Reduce Motion: no slide, the change faded over 150 ms.
  // Unseen (no window): there at once.
  static constexpr float kOverviewSlideMs = 300.0f;
  void showOverview(bool show);
  bool isOverviewShown() const { return overviewVisible; }
  float overviewProgress() const { return overviewAnimationProgress; }
  bool overviewMoving() const { return overviewAnimationActive; }
  // One step of `ms` (the screen's frames; tests).
  void advanceOverview(float ms);
  // Tests: let it move with no window.
  void setOverviewSlidesWhenHidden(bool run) { overviewSlidesWhenHidden = run; }
  FadeVeil *overviewFade() const { return overviewVeil.get(); }

private:
  class FloatingControlBackground final : public juce::Component
  {
  public:
    void paint(juce::Graphics &g) override;
  };

  void updateOverviewVisibility();
  PianoRollComponent &pianoRoll;
  OverviewPanel overviewPanel;

  RoundedCard pianoCard;
  RoundedCard overviewCard;

  Button autoZoomButton;
  ToggleButton overviewToggleButton;
  bool trackViewModeAvailable = false;
  bool overviewVisible = false;
  bool pitchCenterSnapToScale = false;

  FloatingZoomSliderLookAndFeel floatingZoomSliderLookAndFeel;
  FloatingControlBackground zoomXBackground;
  FloatingControlBackground zoomYBackground;
  FloatingControlBackground blobHeightBackground;
  juce::Slider zoomXSlider;
  juce::Slider zoomYSlider;
  juce::Slider blobHeightSlider;
  juce::Rectangle<float> zoomXBg;
  juce::Rectangle<float> zoomYBg;
  juce::Rectangle<float> toggleBg;
  double lastOverviewCursorTime = -1.0;
  float overviewAnimationProgress = 0.0f;
  float overviewAnimationStartProgress = 0.0f;
  float overviewAnimationElapsed = 0.0f, overviewAnimationTotal = 1.0f;
  bool overviewAnimationActive = false;
  bool overviewSlidesWhenHidden = false;
  std::unique_ptr<juce::VBlankAttachment> overviewFrames;
  double overviewLastFrameMs = 0.0;
  std::unique_ptr<FadeVeil> overviewVeil;
  void overviewSlideEnded();

  static constexpr int overviewHeight = 84;
  static constexpr int thumbnailOuterHorizontalPadding = 7;
  static constexpr int thumbnailOuterBottomPadding = 6;
  static constexpr int cardGap = 6;
  static constexpr int thumbnailButtonSize = 21;
  static constexpr int autoZoomButtonSize = 23;
  static constexpr int floatingControlInset = 15;
  static constexpr int floatingSliderThickness = 16;
  static constexpr int zoomSliderWidth = floatingSliderThickness;
  static constexpr int zoomSliderHeight = 88;
  static constexpr int zoomSliderLength = 110;
  static constexpr int blobHeightSliderHeight = 62;
  static constexpr int overlayControlGap = 12;
  static constexpr int overlayVerticalGap = overlayControlGap - 4;

  void refreshLocalisedText();

  LocalisationWatcher languageWatcher{[this] { refreshLocalisedText(); }};

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PianoRollWorkspaceView)
};
