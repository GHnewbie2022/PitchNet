#pragma once

#include "../JuceHeader.h"

class SliderBox : public juce::Slider
{
public:
    explicit SliderBox(juce::String helpText = {});
    ~SliderBox() override;

    double snapValue(double attemptedValue, DragMode dragMode) override;
    void setEnabled(bool shouldBeEnabled);
    void setHideSuffixWhileEditing(bool shouldHide);
    bool shouldHideSuffixWhileEditing() const;

private:
    bool hideSuffixWhileEditing = false;
};

class FloatingZoomSliderLookAndFeel final : public juce::LookAndFeel_V4
{
public:
  void drawLinearSlider(juce::Graphics &g,
                        int x,
                        int y,
                        int width,
                        int height,
                        float sliderPos,
                        float minSliderPos,
                        float maxSliderPos,
                        const juce::Slider::SliderStyle style,
                        juce::Slider &slider) override;

  // Lit while the pointer is over it or it is held (and it can be used).
  static bool sliderLit(const juce::Slider &slider)
  {
    return slider.isEnabled() && slider.isMouseOverOrDragging();
  }
  static constexpr juce::uint32 kTrack = 0xFF494949, kThumb = 0xFF9B9B9B;
  static constexpr juce::uint32 kLitTrack = 0xFF6E6E6E, kLitThumb = 0xFFEDEDED;
  static constexpr float kGlow = 3.0f; // the glow's reach past the knob
};
