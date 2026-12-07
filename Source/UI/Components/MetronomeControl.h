#pragma once

#include "../../JuceHeader.h"
#include "../../Audio/Metronome.h"
#include "../../Utils/Localization.h"
#include "../../Utils/UI/Theme.h"
#include "../Buttons.h"
#include "../Sliders.h"

#include <functional>

// The standalone's metronome on the toolbar (spec editing-ui.md, "播放時的
// 節拍聲"): the button (C, as in Cubase) and, on a right-click, its volume.
namespace metronomeIcon
{
// A metronome - the case narrowing to the top, the arm leaning right - in a
// 36 x 30 box at 2x, the transport's row height.
inline void draw(juce::Graphics& g, juce::Colour colour,
                 const juce::AffineTransform& transform = {})
{
    g.setColour(colour);
    // The case, solid, with a window the arm swings in.
    juce::Path body;
    body.setUsingNonZeroWinding(false);
    body.startNewSubPath(11.5f, 2.5f);
    body.lineTo(18.5f, 2.5f);
    body.lineTo(25.5f, 27.5f);
    body.lineTo(4.5f, 27.5f);
    body.closeSubPath();
    body.startNewSubPath(13.2f, 7.0f);
    body.lineTo(16.8f, 7.0f);
    body.lineTo(20.2f, 19.5f);
    body.lineTo(9.8f, 19.5f);
    body.closeSubPath();
    g.fillPath(body, transform);
    // The arm, from the pivot out past the case to the right.
    juce::Path arm;
    arm.startNewSubPath(15.0f, 21.0f);
    arm.lineTo(26.5f, 4.0f);
    juce::Path armStroke;
    juce::PathStrokeType(3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded)
        .createStrokedPath(armStroke, arm);
    g.fillPath(armStroke, transform);
    g.fillEllipse(juce::Rectangle<float>(18.5f, 10.0f, 5.5f, 5.5f).transformedBy(transform));
}

// The toolbar sprite: four 30 px rows at 2x (off, off hovered, on, on
// hovered), in the colours of the other transport buttons.
inline juce::Image makeToolbarSprite()
{
    constexpr int width = 32, row = 30;
    juce::Image image(juce::Image::ARGB, width, row * 4, true);
    juce::Graphics g(image);
    const juce::Colour colours[] = { juce::Colour(0xFF9A9A9Au), juce::Colour(0xFFFFFFFFu),
                                     juce::Colour(0xFFFF5600u), juce::Colour(0xFFF9855Du) };
    for (int i = 0; i < 4; ++i)
        draw(g, colours[i],
             juce::AffineTransform::translation(1.0f, static_cast<float>(i * row)));
    return image;
}
} // namespace metronomeIcon

// The button: a click turns the metronome on or off; a right-click (or
// Ctrl-click) asks for its volume instead and leaves it as it is.
class MetronomeButton : public ToggleButton
{
public:
    std::function<void()> onVolumeRequested;

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            if (onVolumeRequested)
                onVolumeRequested();
            return;
        }
        ToggleButton::mouseDown(e);
    }
    void mouseUp(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            return;
        ToggleButton::mouseUp(e);
    }
};

// The volume, in a call-out under the button: metronome::kMinDb (silent)
// to kMaxDb, the value beside it. Double-click: back to kDefaultDb.
class MetronomeVolumePanel final : public juce::Component
{
public:
    MetronomeVolumePanel(float dB, std::function<void(float)> changed)
        : onChange(std::move(changed))
    {
        title.setText(TR("metronome.volume"), juce::dontSendNotification);
        title.setFont(juce::FontOptions(13.0f));
        title.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
        addAndMakeVisible(title);

        slider.setSliderStyle(juce::Slider::LinearHorizontal);
        slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        slider.setRange(metronome::kMinDb, metronome::kMaxDb, 0.5);
        slider.setValue(dB, juce::dontSendNotification);
        slider.setDoubleClickReturnValue(true, metronome::kDefaultDb);
        slider.setLookAndFeel(&look);
        slider.onValueChange = [this]
        {
            showValue();
            if (onChange)
                onChange(static_cast<float>(slider.getValue()));
        };
        addAndMakeVisible(slider);

        value.setFont(juce::FontOptions(13.0f));
        value.setJustificationType(juce::Justification::centredRight);
        value.setColour(juce::Label::textColourId, APP_COLOR_TEXT_MUTED);
        addAndMakeVisible(value);
        showValue();
        setSize(240, 62);
    }
    ~MetronomeVolumePanel() override
    {
        slider.setLookAndFeel(nullptr);
        if (onClosed)
            onClosed();
    }

    // When the call-out is dismissed (the volume is then saved).
    std::function<void()> onClosed;

    void resized() override
    {
        auto area = getLocalBounds().reduced(10, 6);
        auto top = area.removeFromTop(22);
        value.setBounds(top.removeFromRight(70));
        title.setBounds(top);
        slider.setBounds(area);
    }

    juce::Slider& getSlider() { return slider; }

private:
    void showValue()
    {
        const double dB = slider.getValue();
        value.setText(dB <= metronome::kMinDb ? juce::String(juce::CharPointer_UTF8("-\xe2\x88\x9e dB"))
                                              : juce::String(dB, 1) + " dB",
                      juce::dontSendNotification);
    }

    std::function<void(float)> onChange;
    FloatingZoomSliderLookAndFeel look;
    juce::Label title, value;
    juce::Slider slider;
};
