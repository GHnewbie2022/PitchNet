// Hover tips (Components/DarkLookAndFeel): a pale yellow label below the
// pointer, to its right or, when the right has no room, to its left; above
// it only at the bottom of the screen. Never under the arrow itself.
#include "../Source/UI/Components/DarkLookAndFeel.h"
#include "../Source/UI/PianoRollWorkspaceView.h"
#include "../Source/Utils/Localization.h"
#include "TestAssert.h"

#include <cstdio>

namespace
{
using LnF = DarkLookAndFeel;

const juce::Rectangle<int> screen(0, 0, 1920, 1080);

// What the macOS arrow covers for a pointer at p (see kTipBelow).
juce::Rectangle<int> arrowAt(juce::Point<int> p) { return {p.x, p.y, 10, 16}; }

void belowAndToTheRight()
{
    const juce::Point<int> p(500, 400);
    const auto tip = LnF::tooltipPlace(p, 120, 30, screen);
    CHECK(tip.getX() == 512 && tip.getY() == 420);
    CHECK(tip.getWidth() == 120 && tip.getHeight() == 30);
    CHECK(! tip.intersects(arrowAt(p)));
}

void toTheLeftWhenTheRightHasNoRoom()
{
    const juce::Point<int> p(1850, 400);
    const auto tip = LnF::tooltipPlace(p, 120, 30, screen);
    CHECK(tip.getRight() == 1846 && tip.getY() == 420);
    CHECK(! tip.intersects(arrowAt(p)));

    // Just fitting on the right keeps it there.
    const auto fits = LnF::tooltipPlace({1920 - 12 - 120, 400}, 120, 30, screen);
    CHECK(fits.getX() == 1920 - 120 && fits.getY() == 420);
    // One point more and it goes left.
    const auto over = LnF::tooltipPlace({1920 - 12 - 120 + 1, 400}, 120, 30, screen);
    CHECK(over.getRight() == 1920 - 12 - 120 + 1 - 4);
}

void aboveOnlyAtTheBottomOfTheScreen()
{
    // Room for it below, to the last point.
    const auto fits = LnF::tooltipPlace({500, 1080 - 20 - 30}, 120, 30, screen);
    CHECK(fits.getY() == 1080 - 30);
    // No room: above the pointer, still to the right.
    const juce::Point<int> p(500, 1060);
    const auto tip = LnF::tooltipPlace(p, 120, 30, screen);
    CHECK(tip.getBottom() == 1060 - 6 && tip.getX() == 512);
    CHECK(! tip.intersects(arrowAt(p)));
    // In the bottom right corner it goes above and to the left.
    const auto corner = LnF::tooltipPlace({1900, 1070}, 120, 30, screen);
    CHECK(corner.getRight() == 1896 && corner.getBottom() == 1064);
}

void onAnotherScreen()
{
    // A second screen to the right of the first: its own edges count.
    const juce::Rectangle<int> second(1920, 0, 1440, 900);
    const auto tip = LnF::tooltipPlace({1920 + 1400, 300}, 120, 30, second);
    CHECK(tip.getRight() == 1920 + 1400 - 4 && tip.getY() == 320);
    const auto left = LnF::tooltipPlace({1930, 300}, 120, 30, second);
    CHECK(left.getX() == 1942);
}

void tooWideForEitherSide()
{
    // A 300 point wide area and a 200 point tip in the middle: neither side
    // holds it, so it stays inside the area, still below the pointer.
    const juce::Rectangle<int> narrow(0, 0, 300, 600);
    const auto tip = LnF::tooltipPlace({150, 100}, 200, 30, narrow);
    CHECK(narrow.contains(tip));
    CHECK(tip.getX() == 0 && tip.getY() == 120);
}

void atAnInterfaceSizeOf200()
{
    // Coordinates in half points: the pointer's reach (12, 20 screen
    // points) is 6, 10 of them.
    const juce::Rectangle<int> half(0, 15, 1280, 705);
    const auto tip = LnF::tooltipPlace({500, 400}, 120, 30, half, 2.0f);
    CHECK(tip.getX() == 506 && tip.getY() == 410);
    const auto left = LnF::tooltipPlace({1250, 400}, 120, 30, half, 2.0f);
    CHECK(left.getRight() == 1248 && left.getY() == 410);
    const auto above = LnF::tooltipPlace({500, 710}, 120, 30, half, 2.0f);
    CHECK(above.getBottom() == 707);
}

// What JUCE's TooltipWindow does with a pointer at `mouse` (screen points)
// when the global scale is `global` and the window says its scale is
// `windowScale` (displayTipInternal, ScalingHelpers), and where the tip
// then lands on screen, in screen points.
juce::Rectangle<int> landsOnScreen(juce::Point<int> mouse, float global, float windowScale,
                                   juce::Rectangle<int> userAreaPoints, const juce::String& text)
{
    juce::Desktop::getInstance().setGlobalScaleFactor(global);
    const auto screenPos = (mouse.toFloat() / global).roundToInt();         // the mouse, in global units
    const auto physical = screenPos.toFloat() * global;                     // scaledScreenPosToUnscaled
    const auto scaledPos = (physical / windowScale).roundToInt();           // ... ToScaled(*this, ...)
    const auto area = (userAreaPoints.toFloat() / global).getLargestIntegerWithin(); // userBounds
    const auto tip = LnF::getInstance().getTooltipBounds(text, scaledPos, area);
    juce::Desktop::getInstance().setGlobalScaleFactor(1.0f);
    return (tip.toFloat() * windowScale).toNearestInt();
}

void theReportedSpot()
{
    // 2026-12-01: interface size 200 %, a 2560 x 1440 point screen (menu bar
    // 30 points), the pointer on a note's tilt pivot at 1596, 814 points.
    // JUCE's own window scale there is 1 (the main window's 2 divided by
    // the global 2); the tip landed with its right edge at 1280 and its
    // bottom at 720 points, far up and to the left.
    const juce::Rectangle<int> screenArea(0, 30, 2560, 1410);
    const juce::Point<int> mouse(1596, 814);
    const auto text = juce::String::fromUTF8("設定傾斜／旋轉支點（Option 點擊：重設）");

    const auto before = landsOnScreen(mouse, 2.0f, LnF::tooltipWindowScale(false, 2.0f, 1.0f),
                                      screenArea, text);
    CHECK(before.getRight() <= 1280 && before.getBottom() <= 720);

    // The App keeps the tip in the global scale: below and right of the arrow.
    const float app = LnF::tooltipWindowScale(true, 2.0f, 1.0f);
    CHECK(app == 2.0f);
    const auto after = landsOnScreen(mouse, 2.0f, app, screenArea, text);
    CHECK(after.getX() == mouse.x + 12 && after.getY() == mouse.y + 20);
    CHECK(! after.intersects(arrowAt(mouse)));

    // Near the right edge of the screen: below and left of it.
    const juce::Point<int> nearEdge(2500, 814);
    const auto left = landsOnScreen(nearEdge, 2.0f, app, screenArea, text);
    CHECK(left.getRight() == nearEdge.x - 4 && left.getY() == nearEdge.y + 20);

    // At 150 % too.
    const auto mid = landsOnScreen(mouse, 1.5f, LnF::tooltipWindowScale(true, 1.5f, 1.0f),
                                   screenArea, text);
    CHECK(std::abs(mid.getX() - (mouse.x + 12)) <= 2 && std::abs(mid.getY() - (mouse.y + 20)) <= 2);
    CHECK(! mid.intersects(arrowAt(mouse)));

    // The plugin (global scale 1) keeps JUCE's answer, so nothing changes there.
    CHECK(LnF::tooltipWindowScale(false, 1.0f, 1.0f) == 1.0f);
    CHECK(LnF::tooltipWindowScale(false, 1.0f, 1.5f) == 1.5f);
    const auto plugin = landsOnScreen(mouse, 1.0f, 1.0f, screenArea, text);
    CHECK(plugin.getX() == mouse.x + 12 && plugin.getY() == mouse.y + 20);
}

// 2026-12-02 (M3): of the five controls in the piano roll's corner, the two
// zoom sliders and the overview button had no tip. Every slider and button
// the workspace lays over the roll has one now; the headphones say 試聽.
void everyCornerControlHasATip()
{
    Localization::getInstance().setLanguage("zh-TW");
    PianoRollComponent roll;
    PianoRollWorkspaceView workspace{roll};
    int sliders = 0, buttons = 0;
    for (auto *child : workspace.getChildren())
    {
        auto *tip = dynamic_cast<juce::SettableTooltipClient *>(child);
        if (dynamic_cast<juce::Slider *>(child) != nullptr)
        {
            ++sliders;
            CHECK(tip != nullptr && tip->getTooltip().isNotEmpty());
        }
        else if (dynamic_cast<juce::Button *>(child) != nullptr)
        {
            ++buttons;
            CHECK(tip != nullptr && tip->getTooltip().isNotEmpty());
            if (tip != nullptr && tip->getTooltip().isEmpty())
                std::printf("  no tip: %s\n", child->getName().toRawUTF8());
        }
    }
    std::printf("  corner: %d sliders, %d buttons, all with tips\n", sliders, buttons);
    CHECK(sliders == 3 && buttons >= 2);
    CHECK(TR("tooltip.context_audition") == juce::String::fromUTF8("試聽"));
    CHECK(TR("tooltip.horizontal_zoom") == juce::String::fromUTF8("水平縮放"));
}

// 2026-12-02 (M1): the headphones on a note never take over playback. While
// the song plays they are dimmed, their tip says why, and a click asks for
// nothing; stopped, they play the note again.
void theHeadphonesWhilePlaying()
{
    Localization::getInstance().setLanguage("zh-TW");
    Project project;
    auto &audio = project.getAudioData();
    audio.sampleRate = SAMPLE_RATE;
    audio.melSpectrogram.resize(200);
    audio.denseF0.assign(200, 261.63f);
    audio.f0 = audio.denseF0;
    audio.voicedMask.assign(200, true);
    project.addNote(Note(20, 50, 60.0f));
    PianoRollComponent roll;
    roll.setProject(&project);
    int asked = 0;
    roll.onPreviewRegionRequested = [&asked](int start, int end)
    {
        ++asked;
        CHECK(start == 20 && end == 50);
    };
    juce::Button *headphones = nullptr;
    for (auto *child : roll.getChildren())
        if (auto *button = dynamic_cast<juce::Button *>(child))
            if (button->getTooltip() == TR("tooltip.context_audition"))
                headphones = button;
    CHECK(headphones != nullptr);
    if (headphones == nullptr)
        return;

    roll.triggerPreviewForNote(project.getNotes()[0]);
    CHECK(asked == 1 && roll.canAuditionNow());

    roll.setPlaybackActive(true);
    CHECK(!roll.canAuditionNow());
    roll.triggerPreviewForNote(project.getNotes()[0]);
    CHECK(asked == 1);
    CHECK(headphones->getAlpha() < 0.5f);
    CHECK(headphones->getTooltip() == TR("tooltip.audition_while_playing"));
    CHECK(TR("tooltip.audition_while_playing").contains(juce::String::fromUTF8("播放中不能試聽")));

    roll.setPlaybackActive(false);
    CHECK(headphones->getAlpha() == 1.0f);
    CHECK(headphones->getTooltip() == juce::String::fromUTF8("試聽"));
    roll.triggerPreviewForNote(project.getNotes()[0]);
    CHECK(asked == 2);
    roll.setProject(nullptr);
}

// 2026-12-03 (Q3): the Snap tip had a sentence too long for the label, which
// broke it in the middle (「…位置都對齊 / 右側「格線」的間隔」). Now one thing a
// line, as the warp tool's tip, none wider than the label in any language,
// and it names the panel's own words: its header (橫軸), Grid and Beats.
void theSnapTipKeepsItsLines()
{
    auto& lnf = LnF::getInstance();
    // The check can see a broken line: one too long for the label breaks.
    CHECK(lnf.tooltipLayout(juce::String::repeatedString(juce::String::fromUTF8("格線"), 40),
                            juce::Colours::black).getNumLines() > 1);
    for (const auto& code : Localization::getKnownLanguageCodes())
    {
        Localization::getInstance().setLanguage(code);
        const auto tip = TR("tooltip.snap");
        const int lines = juce::StringArray::fromLines(tip).size();
        const int laidOut = lnf.tooltipLayout(tip, juce::Colours::black).getNumLines();
        if (laidOut != lines)
            std::printf("  %s: %d lines laid out as %d\n", code.toRawUTF8(), lines, laidOut);
        CHECK(lines >= 5 && laidOut == lines);
        CHECK(tip.contains(TR("param.grid").substring(0, 4)) && tip.contains(TR("param.beats")));
    }
    Localization::getInstance().setLanguage("zh-TW");
    CHECK(TR("panel.time") == juce::String::fromUTF8("橫軸"));
    CHECK(TR("tooltip.snap").contains(juce::String::fromUTF8("「橫軸」選「節拍」")));
    CHECK(TR("tooltip.snap").contains(juce::String::fromUTF8("「格線」")));
}

void theLabel()
{
    auto& lnf = LnF::getInstance();
    // Larger text than JUCE's 13 point tips.
    const auto small = lnf.tooltipLayout("情境試聽", juce::Colours::black);
    CHECK(small.getHeight() >= LnF::kTooltipFontSize);
    const auto box = lnf.getTooltipBounds("情境試聽", {500, 400}, screen);
    CHECK(box.getX() == 512 && box.getY() == 420);
    CHECK(box.getHeight() >= (int) LnF::kTooltipFontSize + 2 * LnF::kTooltipPadY);
    CHECK(box.getWidth() >= (int) std::ceil(small.getWidth()) + 2 * LnF::kTooltipPadX);

    // Two lines make it taller.
    const auto two = lnf.getTooltipBounds("伸縮工具（快速鍵：4）\n單擊：放錨點", {500, 400}, screen);
    CHECK(two.getHeight() > box.getHeight() + (int) LnF::kTooltipFontSize / 2);

    // Pale yellow paper, dark text.
    const auto paper = lnf.findColour(juce::TooltipWindow::backgroundColourId);
    const auto ink = lnf.findColour(juce::TooltipWindow::textColourId);
    CHECK(paper.getBrightness() > 0.9f && paper.getRed() > paper.getBlue() + 40
          && paper.getGreen() > paper.getBlue() + 40);
    CHECK(ink.getBrightness() < 0.3f);
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    belowAndToTheRight();
    toTheLeftWhenTheRightHasNoRoom();
    aboveOnlyAtTheBottomOfTheScreen();
    onAnotherScreen();
    tooWideForEitherSide();
    atAnInterfaceSizeOf200();
    theReportedSpot();
    everyCornerControlHasATip();
    theHeadphonesWhilePlaying();
    theSnapTipKeepsItsLines();
    theLabel();
    std::printf("TooltipTests: all passed\n");
    return 0;
}
