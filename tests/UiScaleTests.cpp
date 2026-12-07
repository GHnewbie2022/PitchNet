// The interface size (Utils/UI/UiScale.h): which sizes there are, which one
// a screen can hold, what the picker in the parameter panel says when
// clicked, and that the setting comes back from config.json's value.
#include "../Source/UI/Components/UiScaleChoice.h"
#include "../Source/UI/Components/Motion.h"
#include "../Source/UI/Components/FadeVeil.h"
#include "../Source/UI/Components/CardMorph.h"
#include "../Source/UI/Components/CardDrop.h"
#include "../Source/UI/Main/SettingsManager.h"
#include "../Source/UI/Main/PluginUiScale.h"
#include "../Source/UI/ParameterPanel.h"
#include "../Source/UI/Main/SharedControls.h"
#include "../Source/UI/IMainView.h"
#include "../Source/Utils/PlatformUtils.h"
#include "../Source/UI/Main/WindowTitle.h"
#include "../Source/Utils/UI/WindowSizing.h"
#include "../Source/UI/ToolbarComponent.h"
#include "../Source/Utils/Localization.h"
#include "../Source/UI/Components/AppFont.h"
#include "TestAssert.h"

#include <cstdio>
#include <string>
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

// A picker's highlight slides first; the size is told once it lands (the
// user, 2026-12-05): finish the slide and let the message loop run.
void landed(UiScaleChoice& choice)
{
    for (int i = 0; i < 40 && choice.isSliding(); ++i)
        choice.advance(16.0);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
}

void thePicker()
{
    motion::stillWanted() = [] { return false; };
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
        landed(choice);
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

    // The slide: nothing told until it lands; the highlight leading edge
    // first; turned on the way, only where it lands is told.
    choice.setPercent(100);
    const auto segmentAt = [&](int index) { return choice.segmentBounds(index).toFloat().reduced(2.0f); };
    CHECK(choice.highlightBounds() == segmentAt(0));
    heard.clear();
    choice.choose(200);
    CHECK(choice.isSliding() && heard.empty() && choice.getPercent() == 200);
    choice.advance(UiScaleChoice::kSlideMs * 0.4);
    CHECK(choice.highlightBounds().getWidth() > segmentAt(0).getWidth() + 4.0f); // stretched
    CHECK(heard.empty());
    choice.choose(150); // turned on the way
    landed(choice);
    CHECK(heard == std::vector<int>{150} && choice.highlightBounds() == segmentAt(1));
    // Reduce Motion: told at once, the highlight there.
    motion::stillWanted() = [] { return true; };
    choice.choose(100);
    CHECK((heard == std::vector<int>{150, 100}) && !choice.isSliding() && choice.highlightBounds() == segmentAt(0));
    motion::stillWanted() = [] { return false; };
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
    landed(*picker);
    CHECK(heard == std::vector<int>{200});

    panel.setUiScale(150);
    CHECK(picker->getPercent() == 150 && heard.size() == 1);

    // The plug-in has the row too (the user, 2026-12-03: its own size;
    // until then it had none), in the same place.
    const int withRow = panel.getPreferredHeight();
    const auto where = picker->getBounds();
    panel.setPluginMode(true);
    CHECK(picker->isVisible() && panel.getPreferredHeight() == withRow && picker->getBounds() == where);
    panel.setPluginMode(false);
    CHECK(picker->isVisible() && panel.getPreferredHeight() == withRow);
}

// The plug-in's own interface size (the user, 2026-12-03: "加，外掛自己一個
// 值"; Main/PluginUiScale.h): one for every PitchNet window in the host,
// told to each; the window stays the host's size and the view inside is
// drawn larger; saved apart from the standalone's, neither writing back an
// older value of the other's.
void thePluginsOwnSize()
{
    CHECK(pluginuiscale::current() == 100);
    int told = 0;
    {
        pluginuiscale::Subscription a([&told] { ++told; });
        pluginuiscale::Subscription b([&told] { told += 10; });
        pluginuiscale::set(150);
        CHECK(pluginuiscale::current() == 150 && told == 11);
        pluginuiscale::set(150);
        pluginuiscale::set(140); // the nearest choice: the same
        CHECK(told == 11);
        pluginuiscale::set(260);
        CHECK(pluginuiscale::current() == 200 && told == 22);
    }
    pluginuiscale::set(100);
    CHECK(told == 22); // gone with the subscriptions

    // Drawn larger in the same space: the host's 1000 x 628 holds 667 x 419
    // points at 150 %, reaching every edge; a click lands where it shows.
    juce::Component window, view;
    window.setSize(1000, 628);
    window.addAndMakeVisible(view);
    pluginuiscale::fit(view, window.getLocalBounds(), 150);
    CHECK(view.getWidth() == 667 && view.getHeight() == 419);
    CHECK(view.getBoundsInParent().contains(window.getLocalBounds()));
    CHECK(view.getLocalPoint(&window, juce::Point<int>(300, 150)) == juce::Point<int>(200, 100));
    pluginuiscale::fit(view, window.getLocalBounds(), 200);
    CHECK(view.getWidth() == 500 && view.getHeight() == 314);
    CHECK(view.getBoundsInParent() == window.getLocalBounds());
    window.setSize(1001, 629); // odd: rounded up, never short of the edge
    pluginuiscale::fit(view, window.getLocalBounds(), 200);
    CHECK(view.getWidth() == 501 && view.getHeight() == 315);
    CHECK(view.getBoundsInParent().contains(window.getLocalBounds()));
    pluginuiscale::fit(view, window.getLocalBounds(), 100);
    CHECK(!view.isTransformed() && view.getBounds() == window.getLocalBounds());

    // Kept apart from the standalone's.
    SettingsManager settings; // as config.json has them: read, never saved here
    const int standalones = settings.getUiScalePercent();
    settings.setPluginUiScalePercent(standalones == 150 ? 200 : 150);
    CHECK(settings.getPluginUiScalePercent() == (standalones == 150 ? 200 : 150) &&
          settings.getUiScalePercent() == standalones);
    settings.setPluginUiScalePercent(230);
    CHECK(settings.getPluginUiScalePercent() == 200);
    // On saving: the one chosen here; else the file's - the other App may
    // have chosen it since this one read the file - else this one's.
    const auto stored = juce::JSON::parse(R"({"uiScalePercent": 200, "pluginUiScalePercent": 190})");
    CHECK(SettingsManager::sizeToSave(false, 100, stored, "uiScalePercent") == 200);
    CHECK(SettingsManager::sizeToSave(true, 150, stored, "uiScalePercent") == 150);
    CHECK(SettingsManager::sizeToSave(false, 100, stored, "pluginUiScalePercent") == 200);
    CHECK(SettingsManager::sizeToSave(false, 150, juce::var(), "pluginUiScalePercent") == 150);
    CHECK(SettingsManager::sizeToSave(false, 150, juce::JSON::parse("{}"), "uiScalePercent") == 150);
}

// 2026-12-02 (L16): the time card one item a row, as the user wrote it -
// Time, Beats, the signature [4/4], the grid [1/4], the tempo - with the
// values in one column; no snap switches (the toolbar's Snap does it).
void theTimeCardARowEach()
{
    for (const char* language : {"zh-TW", "zh", "ja", "en", "ko", "es", "pt", "ru"})
    {
        Localization::getInstance().setLanguage(language);
        ParameterPanel panel;
        panel.setSize(210, panel.getPreferredHeight()); // the right panel's content width
        juce::Component *time = nullptr, *beats = nullptr, *signature = nullptr, *grid = nullptr,
                        *tempo = nullptr;
        std::vector<juce::Label*> labels;
        for (auto* child : panel.getChildren())
        {
            if (!child->isVisible())
                continue;
            if (auto* button = dynamic_cast<juce::Button*>(child))
            {
                const auto text = button->getButtonText();
                if (text == TR("param.time_mode")) time = child;
                else if (text == TR("param.beats")) beats = child;
                else if (text == "4/4") signature = child;
                else if (text == panel.getGridButtonText()) grid = child;
            }
            else if (auto* slider = dynamic_cast<juce::Slider*>(child))
            {
                if (slider->getName() == TR("param.tempo")) tempo = child;
            }
            else if (auto* label = dynamic_cast<juce::Label*>(child))
            {
                const auto text = label->getText();
                if (text == TR("param.beat") || text == TR("param.grid") || text == TR("param.tempo"))
                    labels.push_back(label);
            }
        }
        CHECK(time && beats && signature && grid && tempo && labels.size() == 3);
        if (!(time && beats && signature && grid && tempo))
            continue;
        // Top to bottom, a row each.
        CHECK(time->getBottom() <= beats->getY() && beats->getBottom() <= signature->getY() &&
              signature->getBottom() <= grid->getY() && grid->getBottom() <= tempo->getY());
        CHECK(signature->getX() == grid->getX() && grid->getX() == tempo->getX());
        // Each label whole, left of its value.
        for (auto* label : labels)
        {
            const int need = juce::GlyphArrangement::getStringWidthInt(label->getFont(), label->getText());
            CHECK(label->getWidth() >= need && label->getRight() <= signature->getX());
        }
        for (auto* c : {time, beats, signature, grid, tempo})
            CHECK(panel.getLocalBounds().contains(c->getBounds()));
        // No switch in the panel snaps to the grid any more (std::string:
        // juce::String::contains mismatches UTF-8 text, see accompaniment::nameHas).
        for (auto* child : panel.getChildren())
            if (auto* button = dynamic_cast<juce::Button*>(child))
            {
                const auto text = button->getButtonText().toStdString();
                CHECK(!button->getButtonText().containsIgnoreCase("grid") &&
                      text.find("格線") == std::string::npos && text.find("网格") == std::string::npos &&
                      text.find("吸附格") == std::string::npos);
            }
        // 2026-12-03: the grid adapts to the zoom by default; the button
        // names the step shown, and keeps one width for every step so it
        // does not jump while zooming. Each text fits it (3 points a side,
        // CompactSelectionButton), and it fits the panel.
        const int adaptiveWidth = grid->getWidth();
        CHECK(adaptiveWidth > 40);
        for (const auto step : {adaptiveGrid::Step{0, 0.0625}, adaptiveGrid::Step{0, 0.125},
                                adaptiveGrid::Step{0, 0.5},
                                adaptiveGrid::Step{1, 4.0}, adaptiveGrid::Step{2, 8.0},
                                adaptiveGrid::Step{4, 16.0}})
        {
            panel.setAdaptiveGridStep(step);
            const auto text = panel.getGridButtonText();
            CHECK(static_cast<juce::Button*>(grid)->getButtonText() == text);
            CHECK(grid->getWidth() == adaptiveWidth);
            const int need = juce::GlyphArrangement::getStringWidthInt(AppFont::getFont(13.0f), text) + 6;
            if (need > grid->getWidth())
                std::printf("  %s: \"%s\" needs %d points, the button is %d (room %d)\n", language,
                            text.toRawUTF8(), need, grid->getWidth(),
                            panel.getWidth() - grid->getX());
            CHECK(need <= grid->getWidth());
        }
        CHECK(panel.getLocalBounds().contains(grid->getBounds()));
        if (juce::String(language) == "zh-TW")
        {
            panel.setAdaptiveGridStep({0, 0.5});
            CHECK(panel.getGridButtonText() == juce::String::fromUTF8("自適應（1/8）"));
            panel.setAdaptiveGridStep({2, 8.0});
            CHECK(panel.getGridButtonText() == juce::String::fromUTF8("自適應（2 小節）"));
        }
        // A fixed grid: the narrow button and its value. The grid is the
        // user's for every project (EditPreferences): the same with a new
        // project open and with none.
        // (1/64, the finest since 2026-12-04, is one of them)
        EditPreferences::setGrid(TimelineGridDivision::SixtyFourth);
        panel.updateGlobalSliders();
        CHECK(static_cast<juce::Button*>(grid)->getButtonText() == "1/64" && grid->getWidth() == 40);
        if (juce::String(language) == "zh-TW")
        {
            panel.setAdaptiveGridStep({0, 0.0625}); // (shown when adaptive)
            EditPreferences::setGrid(TimelineGridDivision::Adaptive);
            panel.updateGlobalSliders();
            CHECK(panel.getGridButtonText() == juce::String::fromUTF8("自適應（1/64）"));
        }
        EditPreferences::setGrid(TimelineGridDivision::Quarter);
        panel.updateGlobalSliders();
        CHECK(static_cast<juce::Button*>(grid)->getButtonText() == "1/4" && grid->getWidth() == 40);
        {
            Project project;
            panel.setProject(&project);
            CHECK(static_cast<juce::Button*>(grid)->getButtonText() == "1/4" && grid->getWidth() == 40);
            panel.setProject(nullptr);
            CHECK(static_cast<juce::Button*>(grid)->getButtonText() == "1/4");
        }
        EditPreferences::setGrid(TimelineGridDivision::Adaptive);
        panel.updateGlobalSliders();
        CHECK(grid->getWidth() == adaptiveWidth);
        std::printf("  %s: values at x %d; the adaptive grid button %d points\n", language,
                    signature->getX(), adaptiveWidth);
    }
    Localization::getInstance().setLanguage("zh-TW");
}

// The standalone's fields (the user, 2026-11-28): the tempo, the A4
// reference and the brightness take no wheel there - it changed them by
// chance - and Cmd+click puts the brightness back to 100 %. The plug-in's
// as before: the wheel turns them, Alt+click resets the brightness.
void theFieldsAndTheWheel()
{
    ParameterPanel panel;
    panel.setSize(250, panel.getPreferredHeight());
    int wheels = 0; // each its own time: JUCE drops a wheel event at the time of the one before
    const auto wheelOver = [&wheels](juce::Slider& field)
    {
        const double before = field.getValue();
        const auto at = field.getLocalBounds().getCentre().toFloat();
        const auto when = juce::Time::getCurrentTime() + juce::RelativeTime::milliseconds(++wheels * 10);
        juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys(), 1.0f, 0, 0,
                           0, 0, &field, &field, when, at, when, 0, false);
        juce::MouseWheelDetails wheel{0.0f, 0.5f, false, false, false};
        field.mouseWheelMove(e, wheel);
        const bool moved = field.getValue() != before;
        field.setValue(before, juce::dontSendNotification);
        return moved;
    };
    const auto press = [](juce::Slider& field, int modifier)
    {
        const auto at = juce::Point<float>(4.0f, static_cast<float>(field.getHeight()) * 0.5f);
        juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(), at,
                           juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | modifier), 1.0f, 0, 0, 0, 0,
                           &field, &field, juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1, false);
        field.mouseDown(e);
        field.mouseUp(e);
    };
    auto& brightness = panel.brightnessControl();

    // As the plug-in has them.
    for (auto* field : {&panel.tempoControl(), &panel.referenceControl(), &brightness})
        CHECK(wheelOver(*field));
    // The first bar's place takes no wheel anywhere (the user, 2026-12-06: a
    // step of it is a share of a range of hours - bar 1 flew off).
    CHECK(!wheelOver(panel.barOneControl()));
    brightness.setValue(150.0, juce::dontSendNotification);
    press(brightness, juce::ModifierKeys::altModifier);
    CHECK(brightness.getValue() == 100.0);

    // The standalone's.
    panel.setStandaloneControls(true);
    for (auto* field : {&panel.tempoControl(), &panel.referenceControl(), &brightness})
        CHECK(!wheelOver(*field));
    brightness.setValue(150.0, juce::dontSendNotification);
    press(brightness, juce::ModifierKeys::commandModifier);
    CHECK(brightness.getValue() == 100.0);
    // A plain press is no reset (it is where the thumb goes).
    brightness.setValue(150.0, juce::dontSendNotification);
    press(brightness, 0);
    CHECK(brightness.getValue() != 100.0);
    CHECK(!wheelOver(panel.barOneControl()));
    panel.setStandaloneControls(false);
    CHECK(wheelOver(panel.tempoControl()));
    CHECK(!wheelOver(panel.barOneControl()));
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

// What the plug-in has as the standalone has it (the user, 2026-11-29:
// "the plug-in lacks things"): sharedcontrols::setUp, as the window calls it
// in both - the note colouring on the toolbar, no wheel on tempo, A4 and
// brightness with Cmd+click resetting the brightness, zoomed out to a whole
// song. "By track colour" in the plug-in: the host's colour of the track edited.
void thePluginHasThemToo()
{
    ParameterPanel panel;
    panel.setPluginMode(true);
    panel.setSize(250, panel.getPreferredHeight());
    ToolbarComponent toolbar;
    toolbar.setPluginMode(true);
    toolbar.setSize(1400, 52);
    CoordinateMapper::setMinPixelsPerSecond(20.0f); // as it was
    CHECK(!toolbar.noteColourControl().isVisible());
    sharedcontrols::setUp(toolbar, panel);

    CHECK(toolbar.noteColourControl().isVisible());
    CHECK(toolbar.noteColourControl().getRight() <= toolbar.scaleControl().getX());
    CHECK(CoordinateMapper::minPixelsPerSecond == 1.0f);
    int wheels = 100;
    const auto wheelOver = [&wheels](juce::Slider& field)
    {
        const double before = field.getValue();
        const auto at = field.getLocalBounds().getCentre().toFloat();
        const auto when = juce::Time::getCurrentTime() + juce::RelativeTime::milliseconds(++wheels * 10);
        juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys(), 1.0f, 0, 0,
                           0, 0, &field, &field, when, at, when, 0, false);
        field.mouseWheelMove(e, juce::MouseWheelDetails{0.0f, 0.5f, false, false, false});
        const bool moved = field.getValue() != before;
        field.setValue(before, juce::dontSendNotification);
        return moved;
    };
    for (auto* field : {&panel.referenceControl(), &panel.brightnessControl()})
        CHECK(!wheelOver(*field));
    auto& brightness = panel.brightnessControl();
    brightness.setValue(150.0, juce::dontSendNotification);
    const auto at = juce::Point<float>(4.0f, static_cast<float>(brightness.getHeight()) * 0.5f);
    juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(), at,
                       juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::commandModifier),
                       1.0f, 0, 0, 0, 0, &brightness, &brightness, juce::Time::getCurrentTime(), at,
                       juce::Time::getCurrentTime(), 1, false);
    brightness.mouseDown(e);
    brightness.mouseUp(e);
    CHECK(brightness.getValue() == 100.0);

    // The host's track colour for "by track colour".
    const juce::Colour red(0xffcc3333), blue(0xff3366cc);
    const std::vector<MainViewTrackEntry> tracks{{"a", "Vocal", red, true, false}, {"b", "Harmony", blue, true, false},
                                                 {"c", "No colour", {}, false, false}};
    CHECK(activeTrackColour(tracks, "b", true) == blue);
    CHECK(activeTrackColour(tracks, "a", true) == red);
    CHECK(activeTrackColour(tracks, "b", false) == juce::Colour(kDefaultTrackColour)); // "Use DAW Track Color" off
    CHECK(activeTrackColour(tracks, "c", true) == juce::Colour(kDefaultTrackColour));  // the host sent none
    CHECK(activeTrackColour(tracks, "gone", true) == juce::Colour(kDefaultTrackColour));
}

// The title bar double-clicked fills the screen's usable area (the user,
// 2026-11-30: at 200 % it grew to 1920 x 1200 of a 2560 x 1410 screen -
// JUCE works the size out in scaled points against a screen in points).
// The standalone window takes the frame AppKit offers.
void theTitleBarZooms()
{
    // The title: the multi-track project's name, else the track file's; a
    // recording open, not saved yet: untitled; nothing open: nothing.
    const juce::File session(juce::String::fromUTF8("/tmp/song/error二重唱.pitchnetproj")), track("/tmp/song/error - Lead_rei.pitchnet"),
        wav("/tmp/song/error - Lead vocal - rei.wav");
    CHECK(windowtitle::text(session, track, true, "Untitled") == juce::String::fromUTF8("error二重唱.pitchnetproj"));
    CHECK(windowtitle::text({}, track, true, "Untitled") == "error - Lead_rei.pitchnet");
    CHECK(windowtitle::text({}, wav, true, "Untitled") == "Untitled");
    CHECK(windowtitle::text({}, {}, true, "Untitled") == "Untitled");
    CHECK(windowtitle::text({}, {}, false, "Untitled").isEmpty());
#if JUCE_MAC
    auto& desktop = juce::Desktop::getInstance();
    const float scaleBefore = desktop.getGlobalScaleFactor();
    desktop.setGlobalScaleFactor(2.0f);
    {
        juce::DocumentWindow window("zoom", juce::Colours::black, juce::DocumentWindow::allButtons, false);
        window.setUsingNativeTitleBar(true);
        window.setResizable(true, true);
        window.setResizeLimits(300, 200, 640, 360); // the screen's usable area, scaled
        window.addToDesktop();
        window.setBounds(100, 100, 400, 300);
        auto* peer = window.getPeer();
        CHECK(peer != nullptr);
        const std::array<double, 4> offered{0.0, 30.0, 1280.0, 720.0};
        CHECK(PlatformUtils::zoomedFrame(peer->getNativeHandle(), offered) != offered); // JUCE's own answer
        PlatformUtils::configureStandaloneTitleBar(peer->getNativeHandle());
        CHECK(PlatformUtils::zoomedFrame(peer->getNativeHandle(), offered) == offered);
        // The project's name in the title bar (the user, 2026-11-30).
        PlatformUtils::showTitle(peer->getNativeHandle(), "error二重唱");
        CHECK(PlatformUtils::titleOf(peer->getNativeHandle()) == "error二重唱");
        // Centred across the bar, larger than the system's 13 pt (the user,
        // 2026-11-30: small at the left, unnoticed).
        const auto place = PlatformUtils::titlePlace(peer->getNativeHandle());
        CHECK(place[1] > 0.0 && std::abs(place[0] - place[1] * 0.5) < 1.0 && place[2] >= 14.0);
        window.setSize(600, 300); // wider: still centred
        PlatformUtils::showTitle(peer->getNativeHandle(), "error二重唱");
        const auto wider = PlatformUtils::titlePlace(peer->getNativeHandle());
        CHECK(wider[1] > place[1] && std::abs(wider[0] - wider[1] * 0.5) < 1.0);
        window.removeFromDesktop();
    }
    desktop.setGlobalScaleFactor(scaleBefore);
#endif
}

// 2026-12-02 (L17): a project's remembered window size is given to the
// standalone's window only; in the plug-in the host decides (a track file
// saved by the standalone left the rest of Cubase's lower zone black).
void aRememberedSizeInTheStandaloneOnly()
{
    const auto standalone = WindowSizing::rememberedSizeToApply(false, 1180, 740);
    CHECK(standalone && standalone->x == 1180 && standalone->y == 740);
    CHECK(!WindowSizing::rememberedSizeToApply(true, 1180, 740));
    CHECK(!WindowSizing::rememberedSizeToApply(false, 0, 740));
    CHECK(!WindowSizing::rememberedSizeToApply(false, 1180, 0));
    // 2026-12-04: nor a track of a song's (each of its track files remembers
    // the window of the day it was saved - the user's song: 640 x 689, then
    // 1280 x 689, and the window jumped from one to the other as they were
    // read). A track file opened on its own still brings its window.
    CHECK(!WindowSizing::rememberedSizeToApply(false, true, 640, 689));
    CHECK(!WindowSizing::rememberedSizeToApply(false, true, 1280, 689));
    const auto alone = WindowSizing::rememberedSizeToApply(false, false, 1280, 689);
    CHECK(alone && alone->x == 1280 && alone->y == 689);
    CHECK(!WindowSizing::rememberedSizeToApply(true, false, 1280, 689));
    CHECK(!WindowSizing::rememberedSizeToApply(false, false, 0, 689));
}

// 2026-12-05 (the user: "150 跟 200 一樣大"): a larger interface size chosen
// on a start screen left the window as large on screen, the card shrank to
// fit it, and at 150 % and 200 % it came out 910 screen points high both
// times. The window grows to hold the card at 1.3, as far as the screen goes.
void theStartScreenWindowGrows()
{
    using WindowSizing::grownToHold;
    using WindowSizing::startScreenRoom;
    const juce::Point<int> card{620, 492}; // the welcome card, 5 recent files
    const auto room = startScreenRoom(card);
    CHECK(room.x == 858 && room.y == 692);
    // That room holds the card at its full 1.3.
    CHECK(static_cast<float>(room.x) / (620.0f + WindowSizing::kStartScreenMargin) >= 1.3f);
    CHECK(static_cast<float>(room.y) / (492.0f + WindowSizing::kStartScreenMargin) >= 1.3f);

    // The user's window at 200 %: 752 x 492 points, the screen 1280 x 693
    // under the title bar. It grows around its centre to 858 x 692.
    const juce::Rectangle<int> screen{0, 14, 1280, 693};
    const auto at200 = grownToHold({264, 114, 752, 492}, room, screen);
    CHECK(at200.getWidth() == 858 && at200.getHeight() == 692);
    CHECK(screen.contains(at200));
    CHECK(std::abs(at200.getCentreX() - juce::Rectangle<int>(264, 114, 752, 492).getCentreX()) <= 1);
    // At 150 % the same window is 1003 x 656: only its height grows.
    const auto at150 = grownToHold({100, 100, 1003, 656}, room, {0, 19, 1706, 924});
    CHECK(at150.getWidth() == 1003 && at150.getHeight() == 692);
    // So on screen the card is 1.3 x 2 x 492 at 200 % and 1.3 x 1.5 x 492 at
    // 150 %: no longer the same.

    // Never smaller, and untouched when it already holds the card.
    const juce::Rectangle<int> big{10, 20, 1200, 800};
    CHECK(grownToHold(big, room, {0, 0, 2560, 1400}) == big);
    // A screen too small: as large as the screen, inside it.
    const auto small = grownToHold({0, 0, 700, 400}, room, {0, 10, 800, 600});
    CHECK(small.getWidth() == 800 && small.getHeight() == 600 && small.getY() == 10);
    // Moved back inside when growing pushed it off the screen.
    const auto edge = grownToHold({1000, 600, 700, 400}, room, {0, 0, 1920, 1080});
    CHECK(edge.getRight() <= 1920 && edge.getBottom() <= 1080);
    CHECK(edge.getWidth() == 858 && edge.getHeight() == 692);
}

// 2026-12-02 (L15): the window could not be made narrower than 960 points
// of the interface (1920 screen points at 200 %). The toolbar folds as it
// narrows - the tools off the centre, the note colour as its dot, the logo
// as its mark - and the window's minimum is what the folded toolbar needs
// with the longest key name, in every language. Nothing overlaps there.
void theToolbarFoldsWhenNarrow()
{
    int widest = 0;
    for (const char* language : {"zh-TW", "zh", "ja", "en", "ko", "es", "pt", "ru"})
    {
        Localization::getInstance().setLanguage(language);
        ToolbarComponent toolbar;
        toolbar.setLocatorsShown(true);
        toolbar.setNoteColourShown(true);
        toolbar.setLeftPanelAvailable(true);
        toolbar.setMetronomeShown(true); // the standalone's
        Project project;
        toolbar.setProject(&project);
        toolbar.setKeyStretch(1, 1, ScaleMode::PhrygianDominant); // "C# Phrygian Dominant"
        toolbar.setSize(1400, 60);
        CHECK(!toolbar.isLogoCompact() && !toolbar.isNoteColourCompact());
        const int minimum = toolbar.minimumWidth();
        widest = std::max(widest, minimum);
        std::printf("  %s: %d\n", language, minimum);
        CHECK(minimum <= WindowSizing::Constraints().minWidth);

        // At the window's minimum: folded, and no two buttons (or a button
        // and the logo) overlap.
        toolbar.setSize(WindowSizing::Constraints().minWidth, 60);
        CHECK(toolbar.isLogoCompact() || toolbar.isNoteColourCompact() || minimum <= 900);
        std::vector<juce::Rectangle<int>> taken{toolbar.logoBounds()};
        for (auto* child : toolbar.getChildren())
            if (dynamic_cast<juce::Button*>(child) != nullptr && child->isVisible() && !child->getBounds().isEmpty())
                taken.push_back(child->getBounds());
        for (size_t i = 0; i < taken.size(); ++i)
            for (size_t j = i + 1; j < taken.size(); ++j)
                CHECK(!taken[i].intersects(taken[j]));
        for (const auto& r : taken)
            CHECK(r.getX() >= 0 && r.getRight() <= toolbar.getWidth());

        // 2026-12-02 (L15, down to half the screen): at the window's minimum
        // the quantize, audition, undo and redo buttons are in the "more"
        // menu, each item doing what its button does.
        if (minimum > 700)
        {
            CHECK(toolbar.areButtonsFolded());
        }
        int quantized = 0, undone = 0, redone = 0;
        std::vector<bool> auditions, metronome;
        toolbar.onToggleMetronome = [&metronome](bool on) { metronome.push_back(on); };
        toolbar.onCorrectPitchCenter = [&quantized] { ++quantized; };
        toolbar.onToggleAudition = [&auditions](bool on) { auditions.push_back(on); };
        toolbar.onUndo = [&undone] { ++undone; };
        toolbar.onRedo = [&redone] { ++redone; };
        toolbar.setUndoRedoEnabled(true, false);
        auto menu = toolbar.moreMenu();
        std::vector<juce::PopupMenu::Item*> items;
        for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
            if (!it.getItem().isSeparator)
                items.push_back(&it.getItem());
        // (The metronome's first, when it is folded too: the last stage.)
        CHECK(toolbar.isMetronomeFolded() == toolbar.areButtonsFolded());
        if (toolbar.isMetronomeFolded())
        {
            CHECK(items.size() == 5 && !items[0]->isTicked);
            items[0]->action();
            CHECK(metronome == std::vector<bool>{true} && toolbar.isMetronomeOn());
            items.erase(items.begin());
        }
        CHECK(items.size() == 4);
        CHECK(items[0]->isEnabled && !items[1]->isTicked && items[2]->isEnabled && !items[3]->isEnabled);
        items[0]->action();
        items[1]->action();
        items[2]->action();
        CHECK(quantized == 1 && auditions == std::vector<bool>{true} && undone == 1 && redone == 0);
        CHECK(toolbar.moreMenu().containsAnyActiveItems());
        // Wide again: the buttons back.
        toolbar.setSize(1400, 60);
        CHECK(!toolbar.areButtonsFolded());
        toolbar.setProject(nullptr);
    }
    std::printf("  the folded toolbar needs %d points at most; the window's minimum is %d\n", widest,
                WindowSizing::Constraints().minWidth);
    Localization::getInstance().setLanguage("zh-TW");
}

// The size changed: how the window looked fades out over the new layout
// (the user, 2026-12-05): all there at first, gone after 180 ms (150 with
// Reduce Motion), clicks through it all along, done said once.
void theVeilOverTheChange()
{
    struct Filled : juce::Component
    {
        void paint(juce::Graphics& g) override { g.fillAll(juce::Colours::red); }
    } under;
    under.setSize(120, 80);
    for (const bool still : {false, true})
    {
        motion::stillWanted() = [still] { return still; };
        FadeVeil veil(under);
        int done = 0;
        veil.onDone = [&done] { ++done; };
        under.addAndMakeVisible(veil);
        veil.setBounds(under.getLocalBounds());
        bool self = true, children = true;
        veil.getInterceptsMouseClicks(self, children);
        CHECK(!self && !children);
        CHECK(veil.opacity() == 1.0f && !veil.done());
        const float total = still ? FadeVeil::kStillFadeMs : FadeVeil::kFadeMs;
        veil.advance(total * 0.5);
        CHECK(veil.opacity() > 0.0f && veil.opacity() < 1.0f && !veil.done());
        veil.advance(total * 0.5);
        CHECK(veil.done() && veil.opacity() == 0.0f);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        CHECK(done == 1);
        veil.advance(16.0);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        CHECK(done == 1);
        under.removeChildComponent(&veil);
    }
    motion::stillWanted() = [] { return false; };
    // Another lead put on the canvas (the user, 2026-12-07, trying: 200 ms on
    // the shared curve, 400 ms evenly, 300 ms between, now 150 ms linear):
    // each curve a quarter of the way through.
    {
        const auto left = [&](FadeVeil::Curve curve, float ms, double at) {
            FadeVeil veil(under, ms, curve);
            veil.advance(at);
            return veil.opacity();
        };
        using C = FadeVeil::Curve;
        const float shared = left(C::shared, 300.0f, 75.0), even = left(C::even, 300.0f, 75.0);
        const float between = left(C::between, 300.0f, 75.0), linear = left(C::linear, 150.0f, 37.5);
        std::printf("  a quarter of the way: shared %.3f, even %.3f, between %.3f, linear %.3f left\n", shared,
                    even, between, linear);
        CHECK(std::abs(shared - (1.0f - motion::ease(0.25f))) < 1e-4f); // most gone already
        CHECK(std::abs(even - 0.84375f) < 1e-4f);                       // 1 - smoothstep(0.25)
        CHECK(std::abs(between - (shared + even) * 0.5f) < 1e-4f);
        CHECK(std::abs(linear - 0.75f) < 1e-4f);
        CHECK(std::abs(left(C::linear, 150.0f, 112.5) - 0.25f) < 1e-4f);
        FadeVeil veil(under, 150.0f, C::linear);
        veil.advance(149.0);
        CHECK(!veil.done() && veil.opacity() > 0.0f);
        veil.advance(1.0);
        CHECK(veil.done() && veil.opacity() == 0.0f);
    }
    motion::stillWanted() = [] { return false; };
}

// 2026-12-06: the welcome screen's "guided" card opens into the wizard and,
// cancelled, closes into it (CardMorph.h; motion.md section 3). The ends are
// the screens as they are; what was on the card it leaves is gone by 30 %
// of the time, what is on the card it goes to comes after 50 %; turned
// round half way it goes back from where it is; it takes no clicks.
void theCardOpening()
{
    const auto plain = [](juce::Colour c) {
        juce::Image image(juce::Image::ARGB, 100, 100, true);
        juce::Graphics(image).fillAll(c);
        return image;
    };
    const auto frame = [](CardMorph& morph) {
        juce::Image image(juce::Image::ARGB, 100, 100, true);
        juce::Graphics g(image);
        morph.paintEntireComponent(g, false);
        return image;
    };
    const auto same = [](const juce::Image& x, const juce::Image& y) {
        for (int py = 0; py < 100; ++py)
            for (int px = 0; px < 100; ++px)
                if (x.getPixelAt(px, py) != y.getPixelAt(px, py))
                    return false;
        return true;
    };
    CardMorph::Ends ends;
    ends.clean = plain(juce::Colours::black);
    ends.small = plain(juce::Colours::red);
    ends.large = plain(juce::Colours::blue);
    ends.smallCard = {10.0f, 10.0f, 20.0f, 20.0f};
    ends.largeCard = {20.0f, 20.0f, 60.0f, 60.0f};
    ends.surface = juce::Colours::grey;
    ends.shadow = juce::Colours::black.withAlpha(0.5f);
    juce::Component owner;
    owner.setSize(100, 100);
    CardMorph morph(ends, 0.0f);
    owner.addAndMakeVisible(morph);
    morph.setBounds(owner.getLocalBounds());
    bool self = true, children = true;
    morph.getInterceptsMouseClicks(self, children);
    CHECK(!self && !children);
    int done = 0;
    morph.onDone = [&done] { ++done; };

    const float ms = CardMorph::kOpenMs;
    morph.runTo(1.0f, ms);
    CHECK(same(frame(morph), ends.small)); // the first frame: the screen as it was
    morph.advance(ms * 0.3f + 0.5f);
    CHECK(morph.smallShown() == 0.0f && morph.largeShown() == 0.0f);
    CHECK(morph.position() > 0.3f && morph.position() < 1.0f);
    morph.advance(ms * 0.19f);
    CHECK(morph.largeShown() == 0.0f); // nothing of the wizard before half way
    morph.advance(ms * 0.1f);
    CHECK(morph.largeShown() > 0.0f && morph.largeShown() < 1.0f);
    morph.advance(ms);
    CHECK(morph.done() && morph.position() == 1.0f && morph.largeShown() == 1.0f);
    CHECK(same(frame(morph), ends.large)); // the last: the wizard as it is
    CHECK(morph.cardNow() == ends.largeCard);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    CHECK(done == 1);

    // Closing, turned round at 40 %: back from where it is, never a jump.
    morph.runTo(0.0f, ms);
    morph.advance(ms * 0.4f);
    const float turnedAt = morph.position();
    const float smallAt = morph.smallShown(), largeAt = morph.largeShown();
    CHECK(turnedAt > 0.0f && turnedAt < 1.0f && largeAt == 0.0f);
    morph.runTo(1.0f, ms);
    morph.advance(0.0f);
    CHECK(std::abs(morph.position() - turnedAt) < 1e-6f && morph.smallShown() == smallAt);
    morph.advance(16.0f);
    CHECK(morph.position() > turnedAt);
    // Done, and turned round again before the end is told: not told.
    morph.advance(ms);
    CHECK(morph.done());
    morph.runTo(0.0f, ms);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    CHECK(done == 1 && !morph.done());
    for (int i = 0; i < 60; ++i)
        morph.advance(16.0f);
    CHECK(morph.done() && morph.position() == 0.0f && morph.smallShown() == 1.0f && morph.largeShown() == 0.0f);
    CHECK(same(frame(morph), ends.small));
    CHECK(morph.cardNow() == ends.smallCard);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    CHECK(done == 2);
    owner.removeChildComponent(&morph);
    std::printf("  card opening: ok\n");
}

// 2026-12-07: "free mode" - the welcome screen's card goes down and out,
// the dim lifting off the editor (CardDrop.h; motion.md section 3). The
// first frame is the screen as it was; the card is gone by 35 % of the
// time, the dim at the end; it takes no clicks. Reduce Motion: no fall,
// 150 ms.
void theCardGoingDown()
{
    juce::Image screen(juce::Image::ARGB, 100, 100, true);
    juce::Graphics(screen).fillAll(juce::Colours::red);
    juce::Component owner;
    owner.setSize(100, 100);
    for (const bool still : {false, true})
    {
        CardDrop::Picture what;
        what.screen = screen;
        what.card = {20.0f, 20.0f, 60.0f, 40.0f};
        what.fall = 40.0f;
        what.dim = juce::Colours::black.withAlpha(0.5f);
        what.shadow = juce::Colours::black.withAlpha(0.5f);
        const float ms = still ? CardDrop::kStillMs : CardDrop::kMs;
        CardDrop drop(what, ms, still);
        owner.addAndMakeVisible(drop);
        drop.setBounds(owner.getLocalBounds());
        bool self = true, children = true;
        drop.getInterceptsMouseClicks(self, children);
        CHECK(!self && !children);
        int done = 0;
        drop.onDone = [&done] { ++done; };
        juce::Image first(juce::Image::ARGB, 100, 100, true);
        {
            juce::Graphics g(first);
            drop.paintEntireComponent(g, false);
        }
        CHECK(first.getPixelAt(50, 50) == screen.getPixelAt(50, 50) && first.getPixelAt(5, 5) == screen.getPixelAt(5, 5));
        CHECK(drop.cardShown() == 1.0f && drop.dimShown() == 1.0f && drop.fallen() == 0.0f);
        drop.advance(ms * 0.2f);
        if (still)
            CHECK(drop.fallen() == 0.0f && drop.cardShown() > 0.0f);
        else
            CHECK(drop.fallen() > 0.0f && drop.fallen() < what.fall && drop.cardShown() > 0.0f && drop.cardShown() < 1.0f);
        drop.advance(ms * (0.35f - 0.2f) + 0.5f); // gone by 35 % (motion.md section 2 item 2)
        if (!still)
            CHECK(drop.cardShown() == 0.0f);
        CHECK(drop.dimShown() > 0.0f && !drop.done());
        drop.advance(ms);
        CHECK(drop.done() && drop.dimShown() == 0.0f && drop.cardShown() == 0.0f);
        CHECK(drop.fallen() == (still ? 0.0f : what.fall));
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        CHECK(done == 1);
        drop.advance(16.0f);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        CHECK(done == 1);
        owner.removeChildComponent(&drop);
    }
    std::printf("  card going down: ok\n");
}

// 2026-12-07: the wizard's pages turn (CardMorph with a slide; motion.md
// section 3): the page left moves away as it fades (gone, and 64 points
// over, by 30 %), the next one comes from the right - the one before from
// the left - from half way, in place at the end.
void theWizardPageTurning()
{
    for (const float slide : {64.0f, -64.0f})
    {
        CardMorph::Ends ends;
        juce::Image picture(juce::Image::ARGB, 100, 100, true);
        ends.clean = ends.small = ends.large = picture;
        ends.smallCard = {10.0f, 10.0f, 80.0f, 60.0f};
        ends.largeCard = {10.0f, 5.0f, 80.0f, 80.0f};
        ends.smallShadow = true;
        ends.slide = slide;
        CardMorph turn(ends, 0.0f);
        const float ms = CardMorph::kPageMs;
        turn.runTo(1.0f, ms);
        turn.advance(0.0f);
        CHECK(turn.smallOffset() == 0.0f && turn.largeOffset() == slide);
        turn.advance(ms * 0.15f);
        CHECK(turn.smallOffset() * slide < 0.0f && std::abs(turn.smallOffset()) < std::abs(slide));
        turn.advance(ms * 0.15f + 0.5f);
        CHECK(turn.smallOffset() == -slide && turn.smallShown() == 0.0f); // gone, moved away
        turn.advance(ms * 0.19f);
        CHECK(turn.largeOffset() == slide && turn.largeShown() == 0.0f); // not yet
        turn.advance(ms * 0.2f);
        CHECK(turn.largeOffset() * slide > 0.0f && std::abs(turn.largeOffset()) < std::abs(slide));
        CHECK(turn.largeShown() > 0.0f);
        turn.advance(ms);
        CHECK(turn.done() && turn.largeOffset() == 0.0f && turn.largeShown() == 1.0f);
        CHECK(turn.cardNow() == ends.largeCard);
    }
    std::printf("  wizard page turning: ok\n");
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    aRememberedSizeInTheStandaloneOnly();
    theStartScreenWindowGrows();
    theTimeCardARowEach();
    theToolbarFoldsWhenNarrow();
    theSizes();
    whatAScreenHolds();
    thePicker();
    theVeilOverTheChange();
    theCardOpening();
    theCardGoingDown();
    theWizardPageTurning();
    inThePanel();
    thePluginsOwnSize();
    theFieldsAndTheWheel();
    thePluginHasThemToo();
    theTitleBarZooms();
    theSetting();
    std::printf("UiScaleTests: all passed\n");
    return 0;
}
