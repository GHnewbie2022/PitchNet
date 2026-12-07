#include "QuantizePitchDialog.h"
#include "../Components/AppFont.h"
#include "../Components/DarkLookAndFeel.h"
#include "../Components/StyledWidgets.h"
#include "../../Utils/Localization.h"
#include "../../Utils/UI/Theme.h"
#include "../Components/Motion.h"
#include <algorithm>
#include <memory>
#include <utility>

namespace QuantizePitchDialog {
namespace {
bool slidesWhenHidden = false;

class Content final : public juce::Component
{
public:
  Content(juce::Range<float> pitchCenterRange, float initialPitchCenter,
          juce::Range<float> pitchDriftRange, float initialPitchDrift,
          bool initialSnapToScale,
          std::function<void(float, bool, bool, float, bool)> preview,
          std::function<void(bool)> completed, std::function<void()> refreshPreview)
      : onPreview(std::move(preview)), onComplete(std::move(completed)),
        onRefreshPreview(std::move(refreshPreview))
  {
    pitchCenterLabel.setText(TR("quantize.pitch_center"), juce::dontSendNotification);
    pitchCenterLabel.setFont(AppFont::getFont(15.0f));
    pitchCenterLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);

    pitchCenter.setRange(0.0, 100.0, 1.0);
    pitchCenter.setTextValueSuffix(" %");
    // Plain read-only value label, as in Melodyne's macro dialog.
    pitchCenter.setTextBoxStyle(juce::Slider::TextBoxRight, true, valueBoxWidth, 22);
    pitchCenter.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    pitchCenter.setValue(initialPitchCenter, juce::dontSendNotification);
    pitchCenter.setMixedRange(pitchCenterRange.getStart(), pitchCenterRange.getEnd());
    pitchCenter.onDragStart = [this] { sliderDragging = true; };
    pitchCenter.onDragEnd = [this] { sliderDragging = false; refreshCorrection(); };
    pitchCenter.onValueChange = [this] { centerEdited = true; previewCorrection(); };

    pitchDriftLabel.setText(TR("quantize.pitch_drift"), juce::dontSendNotification);
    pitchDriftLabel.setFont(AppFont::getFont(15.0f));
    pitchDriftLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
    pitchDrift.setRange(0.0, 100.0, 1.0);
    pitchDrift.setTextValueSuffix(" %");
    // Plain read-only value label, as in Melodyne's macro dialog.
    pitchDrift.setTextBoxStyle(juce::Slider::TextBoxRight, true, valueBoxWidth, 22);
    pitchDrift.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    pitchDrift.setValue(initialPitchDrift, juce::dontSendNotification);
    pitchDrift.setMixedRange(pitchDriftRange.getStart(), pitchDriftRange.getEnd());
    pitchDrift.onDragStart = [this] { sliderDragging = true; };
    pitchDrift.onDragEnd = [this] { sliderDragging = false; refreshCorrection(); };
    pitchDrift.onValueChange = [this] { driftEdited = true; previewCorrection(); };

    snapToScale.setToggleState(initialSnapToScale, juce::dontSendNotification);
    snapToScale.onClick = [this] { previewCorrection(); };

    snapToScale.setButtonText(TR("quantize.snap_to_scale"));

    setupButton(cancelButton, TR("dialog.cancel"));
    setupButton(okButton, TR("dialog.ok"));
    cancelButton.onClick = [this] { finish(false); };
    okButton.onClick = [this] { finish(true); };

    addAndMakeVisible(pitchCenterLabel);
    addAndMakeVisible(pitchCenter);
    addAndMakeVisible(pitchDriftLabel);
    addAndMakeVisible(pitchDrift);
    addAndMakeVisible(snapToScale);
    addAndMakeVisible(cancelButton);
    addAndMakeVisible(okButton);
  }

  ~Content() override
  {
    // Covers Escape/window dismissal as well as the explicit Cancel button.
    if (!finished && onComplete)
      onComplete(false);
  }

  void cancel() { finish(false); }

  /** Placed at `rest` (in its parent), coming in from out of sight. */
  void comeIn(juce::Rectangle<int> rest)
  {
    restBounds = rest;
    still = motion::stillWanted()();
    if (!moves())
    {
      shown = 1.0f;
      place();
      return;
    }
    shown = 0.0f;
    place();
    runTo(1.0f);
  }

  float shownNow() const { return shown; }

  /** One step of `ms` (the screen's frames; tests). */
  void advance(float ms)
  {
    if (!sliding)
      return;
    elapsed += ms;
    const float f = juce::jlimit(0.0f, 1.0f, elapsed / total);
    shown = from + (to - from) * (still ? f : motion::ease(f));
    if (f >= 1.0f)
    {
      shown = to; // the end exactly (motion.md section 2 item 8)
      sliding = false;
    }
    place();
    if (sliding)
      return;
    // Off the frame's own call (it is the attachment's).
    juce::MessageManager::callAsync([safeThis = juce::Component::SafePointer<Content>(this)]
    {
      if (auto *content = safeThis.getComponent(); content != nullptr && !content->sliding)
      {
        content->frames.reset();
        if (content->finished && content->shown <= 0.0f)
          removeAndDelete(content);
      }
    });
  }

  static void removeAndDelete(Content *content)
  {
    if (auto *parent = content->getParentComponent())
      parent->removeChildComponent(content);
    delete content;
  }
  // Removal comes a moment after finishing, so a finished popup may still
  // be on screen; it no longer counts as open.
  bool isOpen() const { return !finished; }
  bool isFinished() const { return finished; }

  void paint(juce::Graphics &g) override
  {
    g.setColour(theme::grey(0xFF181818u));
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 10.0f);
    g.setColour(APP_COLOR_BORDER.withAlpha(0.55f));
    g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 10.0f, 1.0f);
  }

  void resized() override
  {
    auto area = getLocalBounds().reduced(16, 10);
    auto row = area.removeFromTop(32);
    pitchCenterLabel.setBounds(row.removeFromLeft(94));
    pitchCenter.setBounds(row);
    area.removeFromTop(6);
    row = area.removeFromTop(32);
    pitchDriftLabel.setBounds(row.removeFromLeft(94));
    pitchDrift.setBounds(row);
    area.removeFromTop(10);
    auto actionRow = area.removeFromTop(24);
    snapToScale.setBounds(actionRow.removeFromLeft(148));
    auto buttons = actionRow.removeFromRight(160).translated(1, 0);
    cancelButton.setBounds(buttons.removeFromLeft(75));
    buttons.removeFromLeft(10);
    okButton.setBounds(buttons);
  }

private:
  static void setupButton(juce::TextButton &button, const juce::String &text)
  {
    button.setButtonText(text);
    button.setLookAndFeel(&DarkLookAndFeel::getInstance());
    button.setColour(juce::TextButton::buttonColourId, theme::grey(0xFF5B5B5Bu));
    button.setColour(juce::TextButton::buttonOnColourId, theme::grey(0xFF3E3E3Eu));
    button.setColour(juce::TextButton::textColourOffId, theme::grey(0xFFEFEFEFu));
    button.setMouseCursor(juce::MouseCursor::PointingHandCursor);
  }

  void finish(bool accepted)
  {
    if (finished)
      return;
    if (accepted) refreshCorrection();
    finished = true;
    if (onComplete)
      onComplete(accepted);
    if (moves() && shown > 0.0f)
    {
      // Back up out of sight, then gone; it takes no clicks on the way.
      setInterceptsMouseClicks(false, false);
      runTo(0.0f);
      return;
    }
    auto safeThis = juce::Component::SafePointer<Content>(this);
    juce::MessageManager::callAsync([safeThis]
    {
      if (auto *content = safeThis.getComponent())
      {
        if (auto *parent = content->getParentComponent())
          parent->removeChildComponent(content);
        delete content;
      }
    });
  }

  bool moves() const
  {
    auto *parent = getParentComponent();
    return parent != nullptr && (parent->isShowing() || slidesWhenHidden);
  }

  void runTo(float target)
  {
    from = shown;
    to = target;
    elapsed = 0.0f;
    // From part way: its share of the time (not less than a third of it).
    const float whole = still ? kStillMs : kSlideMs;
    total = std::max(1.0f, whole * std::max(0.35f, std::abs(target - shown))) * motion::slowedBy();
    sliding = true;
    if (frames == nullptr)
    {
      lastFrameMs = juce::Time::getMillisecondCounterHiRes();
      frames = std::make_unique<juce::VBlankAttachment>(this, [this]
      {
        const double now = juce::Time::getMillisecondCounterHiRes();
        advance(static_cast<float>(juce::jlimit(0.0, 50.0, now - lastFrameMs)));
        lastFrameMs = now;
      });
    }
  }

  // Where it is now: moved up by what is not yet in (Reduce Motion: in
  // place, as transparent as it is not in).
  void place()
  {
    if (still)
    {
      setBounds(restBounds);
      setAlpha(shown);
      return;
    }
    setAlpha(1.0f);
    const int up = juce::roundToInt(static_cast<float>(restBounds.getBottom()) * (1.0f - shown));
    setBounds(restBounds.translated(0, -up));
  }

  void previewCorrection()
  {
    if (finished)
      return;
    if (onPreview)
      onPreview(static_cast<float>(pitchCenter.getValue()), centerEdited,
                snapToScale.getToggleState(),
                static_cast<float>(pitchDrift.getValue()), driftEdited);
    previewPending = true;
    if (!sliderDragging)
      refreshCorrection();
  }

  void refreshCorrection()
  {
    if (!previewPending || finished)
      return;
    previewPending = false;
    if (onRefreshPreview)
      onRefreshPreview();
  }

  std::function<void(float, bool, bool, float, bool)> onPreview;
  std::function<void(bool)> onComplete;
  std::function<void()> onRefreshPreview;
  bool sliderDragging = false;
  bool previewPending = false;
  juce::Label pitchCenterLabel;
  MacroSlider pitchCenter;
  juce::Label pitchDriftLabel;
  MacroSlider pitchDrift;
  bool centerEdited = false;
  bool driftEdited = false;
  static constexpr int valueBoxWidth = 88;
  StyledToggleButton snapToScale;
  juce::TextButton cancelButton, okButton;
  bool finished = false;
  juce::Rectangle<int> restBounds;
  float shown = 1.0f, from = 0.0f, to = 1.0f, elapsed = 0.0f, total = 1.0f;
  bool sliding = false, still = false;
  std::unique_ptr<juce::VBlankAttachment> frames;
  double lastFrameMs = 0.0;
};

juce::Component::SafePointer<Content> activePopup;
// The one last shown, also while it goes (a new one replaces it at once).
juce::Component::SafePointer<Content> newestPopup;
} // namespace

void dismissPopup()
{
  if (auto *content = activePopup.getComponent())
    content->cancel();
}

bool dismissIfShowing()
{
  auto *content = activePopup.getComponent();
  if (content == nullptr || !content->isOpen())
    return false;
  content->cancel();
  return true;
}

void showPopup(juce::Component *parent, juce::Rectangle<int> anchorBounds,
               juce::Range<float> pitchCenterRange, float initialPitchCenter,
               juce::Range<float> pitchDriftRange, float initialPitchDrift,
               bool initialSnapToScale,
               std::function<void(float, bool, bool, float, bool)> onPreview,
               std::function<void(bool)> onComplete,
               std::function<void()> onRefreshPreview)
{
  if (parent == nullptr)
    return;

  dismissPopup();
  // One still on its way out goes now: the new one comes in where it was.
  if (auto *going = newestPopup.getComponent(); going != nullptr && going->isFinished())
    Content::removeAndDelete(going);

  constexpr int width = 374;
  constexpr int height = 124;
  auto *content = new Content(pitchCenterRange, initialPitchCenter,
                              pitchDriftRange, initialPitchDrift, initialSnapToScale,
                              std::move(onPreview), std::move(onComplete),
                              std::move(onRefreshPreview));
  content->setSize(width, height);
  const auto bounds = parent->getLocalBounds();
  const int x = juce::jlimit(8, juce::jmax(8, bounds.getWidth() - width - 8),
                             anchorBounds.getRight() - width);
  const int y = juce::jlimit(0, juce::jmax(0, bounds.getHeight() - height),
                             anchorBounds.getY());
  parent->addAndMakeVisible(content);
  content->toFront(false);
  content->comeIn({x, y, width, height});
  activePopup = content;
  newestPopup = content;
}

juce::Component *lastPopup() { return newestPopup.getComponent(); }

float lastPopupShown()
{
  auto *content = newestPopup.getComponent();
  return content != nullptr ? content->shownNow() : 0.0f;
}

void advanceLastPopup(float ms)
{
  if (auto *content = newestPopup.getComponent())
    content->advance(ms);
}

void setSlidesWhenHidden(bool run) { slidesWhenHidden = run; }

} // namespace QuantizePitchDialog
