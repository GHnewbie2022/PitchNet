// The interface size (Utils/UI/UiScale.h): which sizes there are, which one
// a screen can hold, what the picker in the parameter panel says when
// clicked, and that the setting comes back from config.json's value.
#include "../Source/UI/Components/UiScaleChoice.h"
#include "../Source/UI/Main/SettingsManager.h"
#include "../Source/UI/ParameterPanel.h"
#include "TestAssert.h"

#include <cstdio>
#include <vector>

namespace
{
juce::MouseEvent mouse(juce::Component& on, juce::Point<int> point)
{
    const auto p = point.toFloat();
    return {juce::Desktop::getInstance().getMainMouseSource(), p,
            juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 1.0f, 0, 0, 0, 0, &on, &on,
            juce::Time::getCurrentTime(), p, juce::Time::getCurrentTime(), 1, false};
}

void theSizes()
{
    CHECK(uiscale::kChoices.size() == 3);
    CHECK(uiscale::snapped(100) == 100 && uiscale::snapped(150) == 150 && uiscale::snapped(200) == 200);
    // Anything else stored or typed lands on the nearest one.
    CHECK(uiscale::snapped(0) == 100 && uiscale::snapped(124) == 100 && uiscale::snapped(126) == 150);
    CHECK(uiscale::snapped(180) == 200 && uiscale::snapped(900) == 200 && uiscale::snapped(-50) == 100);
    CHECK(uiscale::factor(100) == 1.0f && uiscale::factor(150) == 1.5f && uiscale::factor(200) == 2.0f);
}

void whatAScreenHolds()
{
    // A 2560 x 1440 screen: 200 % leaves 1280 x 720, enough for the 960 x 600 window.
    CHECK(uiscale::fitting(200, 2560, 1440, 960, 600) == 200);
    CHECK(uiscale::fitting(150, 2560, 1440, 960, 600) == 150);
    CHECK(uiscale::fitting(100, 2560, 1440, 960, 600) == 100);
    // 1920 x 1080: 200 % leaves 960 x 540, too short; 150 % leaves 1280 x 720.
    CHECK(uiscale::fitting(200, 1920, 1080, 960, 600) == 150);
    // Exactly enough is enough.
    CHECK(uiscale::fitting(200, 1920, 1200, 960, 600) == 200);
    CHECK(uiscale::fitting(200, 1919, 1200, 960, 600) == 150);
    // 1440 x 900: 150 % leaves 960 x 600.
    CHECK(uiscale::fitting(200, 1440, 900, 960, 600) == 150);
    CHECK(uiscale::fitting(200, 1439, 900, 960, 600) == 100);
    // Never larger than asked, and 100 % when nothing fits.
    CHECK(uiscale::fitting(150, 5120, 2880, 960, 600) == 150);
    CHECK(uiscale::fitting(200, 800, 500, 960, 600) == 100);
}

void thePicker()
{
    UiScaleChoice choice;
    choice.setBounds(0, 0, 168, 24);
    std::vector<int> heard;
    choice.onChosen = [&heard](int percent) { heard.push_back(percent); };

    CHECK(choice.getPercent() == 100);
    // The three segments tile the control, left to right.
    CHECK(choice.segmentBounds(0).getX() == 0 && choice.segmentBounds(2).getRight() == 168);
    CHECK(choice.segmentBounds(0).getRight() == choice.segmentBounds(1).getX());
    CHECK(choice.segmentBounds(1).getRight() == choice.segmentBounds(2).getX());

    const auto press = [&choice](int index)
    {
        const auto at = choice.segmentBounds(index).getCentre();
        choice.mouseDown(mouse(choice, at));
        choice.mouseUp(mouse(choice, at));
    };
    press(1);
    CHECK(heard == std::vector<int>{150} && choice.getPercent() == 150);
    press(2);
    CHECK((heard == std::vector<int>{150, 200}) && choice.getPercent() == 200);
    // The one already chosen says nothing.
    press(2);
    CHECK(heard.size() == 2);
    press(0);
    CHECK(heard.back() == 100 && heard.size() == 3);
    // Shown from outside: no callback.
    choice.setPercent(150);
    CHECK(choice.getPercent() == 150 && heard.size() == 3);
    choice.setPercent(171);
    CHECK(choice.getPercent() == 150);
    // A release outside the control is not a choice.
    choice.mouseUp(mouse(choice, {200, 12}));
    CHECK(choice.getPercent() == 150 && heard.size() == 3);
}

UiScaleChoice* pickerIn(juce::Component& parent)
{
    for (auto* child : parent.getChildren())
        if (auto* found = dynamic_cast<UiScaleChoice*>(child))
            return found;
    return nullptr;
}

void inThePanel()
{
    ParameterPanel panel;
    panel.setSize(250, panel.getPreferredHeight());
    std::vector<int> heard;
    panel.onUiScaleChanged = [&heard](int percent) { heard.push_back(percent); };

    auto* picker = pickerIn(panel);
    CHECK(picker != nullptr && picker->isVisible());
    CHECK(picker->getWidth() >= 132 && picker->getHeight() >= 20);
    CHECK(panel.getLocalBounds().contains(picker->getBounds()));

    const auto at = picker->segmentBounds(2).getCentre();
    picker->mouseDown(mouse(*picker, at));
    picker->mouseUp(mouse(*picker, at));
    CHECK(heard == std::vector<int>{200});

    panel.setUiScale(150);
    CHECK(picker->getPercent() == 150 && heard.size() == 1);

    // The plug-in has no such row, and the panel is that much shorter.
    const int withRow = panel.getPreferredHeight();
    panel.setPluginMode(true);
    CHECK(!picker->isVisible());
    CHECK(panel.getPreferredHeight() < withRow);
    panel.setPluginMode(false);
    CHECK(picker->isVisible() && panel.getPreferredHeight() == withRow);
}

void theSetting()
{
    SettingsManager settings;
    settings.setUiScalePercent(150);
    CHECK(settings.getUiScalePercent() == 150);
    settings.setUiScalePercent(210);
    CHECK(settings.getUiScalePercent() == 200);
    settings.setUiScalePercent(3);
    CHECK(settings.getUiScalePercent() == 100);
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    theSizes();
    whatAScreenHolds();
    thePicker();
    inThePanel();
    theSetting();
    std::printf("UiScaleTests: all passed\n");
    return 0;
}
