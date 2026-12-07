// The welcome screen and the wizard's pages (spec section 15): they show the
// model they are given and say what the user did - through their own
// buttons, wired to the model as the App's window wires them
// (MainComponent_Wizard.cpp).
#include "../Source/UI/MixerPanel.h"
#include "../Source/UI/Wizard/WelcomeOverlay.h"
#include "../Source/UI/Components/Motion.h"
#include "../Source/UI/Wizard/WizardOverlay.h"
#include "TestAssert.h"

#include <cstdio>
#include <functional>
#include <map>
#include <vector>

namespace
{
void pump() { juce::MessageManager::getInstance()->runDispatchLoopUntil(50); }

juce::File tempFile(const juce::String& name)
{
    const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getChildFile("pitchnet_wizard_tests")
                          .getChildFile(name);
    file.create();
    return file;
}

bool chosen(juce::Button* button)
{
    auto* key = dynamic_cast<wizardui::KeyButton*>(button);
    return key != nullptr && key->isChosen();
}

void theWelcomeScreen()
{
    WelcomeOverlay welcome;
    welcome.setSize(1280, 800);
    int freeWay = 0, guided = 0, open = 0;
    std::vector<juce::File> recent;
    welcome.onFreeMode = [&] { ++freeWay; };
    welcome.onWizard = [&] { ++guided; };
    welcome.onOpenFile = [&] { ++open; };
    welcome.onOpenRecent = [&](const juce::File& file) { recent.push_back(file); };

    welcome.freeCard().triggerClick();
    welcome.wizardCard().triggerClick();
    welcome.openButton().triggerClick();
    pump();
    CHECK(freeWay == 1 && guided == 1 && open == 1);
    // Escape is the free way.
    CHECK(welcome.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
    CHECK(freeWay == 2);
    CHECK(!welcome.keyPressed(juce::KeyPress('z', juce::ModifierKeys::commandModifier, 0)));

    // Recent files: those that are still there, five at most, newest first.
    juce::StringArray paths;
    paths.add(tempFile("gone.pitchnet").getFullPathName());
    tempFile("gone.pitchnet").deleteFile();
    for (int i = 0; i < 7; ++i)
        paths.add(tempFile("song" + juce::String(i) + ".pitchnet").getFullPathName());
    welcome.setRecentFiles(paths);
    CHECK(welcome.recentCount() == WelcomeOverlay::kMaxRecent);
    CHECK(welcome.cardBounds().getBottom() <= 800 && welcome.cardBounds().getY() >= 0);
    // "Clear" is there with the list, inside the card, and says so when pressed.
    int cleared = 0;
    welcome.onClearRecent = [&] { ++cleared; };
    CHECK(welcome.clearButton().isVisible());
    CHECK(welcome.cardBounds().contains(welcome.clearButton().getBounds()));
    welcome.clearButton().triggerClick();
    pump();
    CHECK(cleared == 1);
    // "Clear" just right of the heading, left of "Open another file…".
    CHECK(welcome.clearButton().getX() < welcome.recentPanelBounds().getCentreX() &&
          welcome.clearButton().getRight() < welcome.openButton().getX());
    // When each was last opened, when known: shown for a recording too.
    {
        WelcomeOverlay timed;
        timed.setSize(1280, 800);
        std::map<juce::String, juce::Time> opened;
        opened[paths[1]] = juce::Time::getCurrentTime();
        const auto wav = tempFile("take.wav");
        juce::StringArray two{paths[1], wav.getFullPathName()};
        timed.setRecentFiles(two, opened);
        CHECK(timed.recentCount() == 2);
        CHECK(timed.recentWhen(0).startsWith(TR("welcome.today").upToFirstOccurrenceOf("{", false, false)));
        CHECK(timed.recentWhen(1).isEmpty()); // a recording not known to have been opened: nothing
        opened[wav.getFullPathName()] = juce::Time::getCurrentTime() - juce::RelativeTime::days(1);
        timed.setRecentFiles(two, opened);
        CHECK(timed.recentWhen(1).isNotEmpty());
    }
    // Each a row to press, inside the panel, "Open another file…" at its head.
    welcome.recentRow(2).triggerClick();
    pump();
    CHECK(recent.size() == 1 && recent[0].getFileName() == "song2.pitchnet");
    CHECK(welcome.recentPanelBounds().contains(welcome.recentRow(4).getBounds()));
    CHECK(welcome.recentPanelBounds().contains(welcome.openButton().getBounds()));
    CHECK(welcome.recentRow(0).getBottom() <= welcome.recentRow(1).getY());
    // What each is, and when it changed as words.
    CHECK(WelcomeOverlay::kindOf(juce::File("/a/b.pitchnetproj")) == WelcomeOverlay::Kind::session);
    CHECK(WelcomeOverlay::kindOf(juce::File("/a/b.pitchnet")) == WelcomeOverlay::Kind::track);
    CHECK(WelcomeOverlay::kindOf(juce::File("/a/b.wav")) == WelcomeOverlay::Kind::audio);
    const juce::Time now(2026, 10, 27, 17, 0); // 27 November 2026
    CHECK(WelcomeOverlay::whenText(juce::Time(2026, 10, 27, 9, 5), now) ==
          TR("welcome.today").replace("{time}", "09:05"));
    CHECK(WelcomeOverlay::whenText(juce::Time(2026, 10, 26, 23, 59), now) ==
          TR("welcome.yesterday").replace("{time}", "23:59"));
    CHECK(WelcomeOverlay::whenText(juce::Time(2026, 0, 3, 8, 0), now) == "1/3");
    CHECK(WelcomeOverlay::whenText(juce::Time(2025, 11, 31, 8, 0), juce::Time(2026, 0, 1, 8, 0)) == "2025/12/31");
    welcome.setRecentFiles({});
    CHECK(welcome.recentCount() == 0);
    CHECK(!welcome.clearButton().isVisible());
    // None: the panel says so, and the button to open one is still there.
    CHECK(welcome.openButton().isVisible() && welcome.recentPanelBounds().contains(welcome.openButton().getBounds()));

    // The interface size, top right of the card: shown as given, said when picked.
    std::vector<int> sizes;
    welcome.onUiScaleChanged = [&](int percent) { sizes.push_back(percent); };
    auto& picker = welcome.uiScaleChoice();
    CHECK(picker.isVisible() && welcome.cardBounds().contains(picker.getBounds()));
    CHECK(!picker.getBounds().intersects(welcome.freeCard().getBounds()));
    welcome.setUiScale(150);
    CHECK(picker.getPercent() == 150 && sizes.empty());
    const auto at = picker.segmentBounds(2).getCentre().toFloat();
    const juce::MouseEvent press(juce::Desktop::getInstance().getMainMouseSource(), at,
                                 juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 1.0f, 0, 0, 0, 0,
                                 &picker, &picker, juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(),
                                 1, false);
    picker.mouseUp(press);
    // Told once the highlight has slid there (the user, 2026-12-05).
    for (int i = 0; i < 40 && picker.isSliding(); ++i)
        picker.advance(16.0);
    pump();
    CHECK(sizes == std::vector<int>{200} && picker.getPercent() == 200);
}

// The files page of a new project (the user, 2026-11-28): before any file,
// a large box and the reminder that every track must start together; once
// there are files, the rows, the accompaniment under a line, and the files
// heard together where the tick was - no tick to go on.
void theFilesOfANewProject()
{
    auto model = wizard::Model::fresh();
    WizardOverlay overlay(model);
    overlay.setSize(1280, 800);
    overlay.setVisible(true);
    int started = 0, cancelled = 0, voiceAsked = 0, backingAsked = 0, played = 0;
    std::vector<double> seeks;
    overlay.onStart = [&] { ++started; };
    overlay.onCancel = [&] { ++cancelled; };
    overlay.onChooseVoice = [&](int index) { voiceAsked += index == 0 ? 1 : 100; };
    overlay.onChooseBacking = [&] { ++backingAsked; };
    overlay.onPreviewPlayStop = [&] { ++played; };
    overlay.onPreviewSeek = [&](double seconds) { seeks.push_back(seconds); };
    // As the window does.
    overlay.onFileDropped = [&](const juce::File& file, int voice)
    {
        if (voice >= 0)
            model.setVoice(voice, file);
        else
            model.setBacking(file);
        overlay.refresh();
    };
    overlay.refresh();

    // Before any file: the box, large, and the reminder under it; no rows,
    // nothing to hear, no tick; no title over the box (the user, 2026-11-28:
    // its button says it).
    const auto big = overlay.dropBoxBounds();
    CHECK(big.getY() == overlay.cardBounds().getY() + 24);
    CHECK(big.getHeight() >= 200 && !overlay.alignNoteBounds().isEmpty() &&
          overlay.alignNoteBounds().getY() >= big.getBottom());
    // ... nothing empty under it: the buttons straight after (the user,
    // 2026-11-28: it sat high); "tidy track names", a tick, right over
    // "Start", its right edge Start's (the user, 2026-12-01: the ticks over
    // the button, as "I agree" over a sign-up's); a message makes room.
    const auto tidy = overlay.tidyNamesSwitch().getBounds();
    // ... the tick and its words as wide as the two buttons under it (the
    // user, 2026-12-01): from "Cancel"'s left to "Start"'s right.
    CHECK(overlay.tidyNamesSwitch().isVisible() && tidy.getBottom() + 6 == overlay.startButton().getY() &&
          tidy.getX() == overlay.cancelButton().getX() && tidy.getRight() <= overlay.startButton().getRight() &&
          tidy.getY() >= overlay.alignNoteBounds().getBottom());
    CHECK(overlay.startButton().getRight() - overlay.cancelButton().getX() ==
          std::max(170, dynamic_cast<wizardui::TickBox&>(overlay.tidyNamesSwitch()).idealWidth()));
    CHECK(tidy.getRight() == overlay.startButton().getRight()); // one block, as wide

    CHECK(overlay.startButton().getY() - overlay.alignNoteBounds().getBottom() <= 12 + 28 + 6);
    CHECK(tidy.contains(overlay.tidyNamesTextBounds()) && !overlay.tidyNamesTextBounds().isEmpty());
    CHECK(dynamic_cast<wizardui::TickBox*>(&overlay.tidyNamesSwitch()) != nullptr);
    // On, as last left (the model's); ticked or its words pressed: said, kept.
    {
        std::vector<bool> said;
        overlay.onTidyNames = [&](bool tidyOn) { said.push_back(tidyOn); };
        CHECK(model.tidyTrackNames && overlay.tidyNamesSwitch().getToggleState());
        overlay.tidyNamesSwitch().setToggleState(false, juce::dontSendNotification);
        overlay.tidyNamesSwitch().onClick();
        CHECK(!model.tidyTrackNames && said == std::vector<bool>({false}));
        const auto words = overlay.tidyNamesTextBounds().getCentre();
        CHECK(overlay.getComponentAt(words) == &overlay.tidyNamesSwitch());
        overlay.tidyNamesSwitch().triggerClick();
        pump();
        CHECK(model.tidyTrackNames && overlay.tidyNamesSwitch().getToggleState() && said.size() == 2 && said[1]);
    }
    {
        const int before = overlay.cardBounds().getHeight();
        overlay.setMessage("x");
        CHECK(overlay.cardBounds().getHeight() == before + 36);
        overlay.setMessage({});
        CHECK(overlay.cardBounds().getHeight() == before);
    }
    CHECK(!overlay.chooseVoiceButton().isVisible() && !overlay.chooseBackingButton().isVisible());
    CHECK(overlay.voiceRowBounds(0).isEmpty() && overlay.backingRowBounds().isEmpty() &&
          overlay.voiceLabelBounds(0).isEmpty());
    CHECK(!overlay.previewButton().isVisible() && overlay.previewBarBounds().isEmpty());
    CHECK(!overlay.alignedSwitch().isVisible() && !overlay.startButton().isEnabled());
    CHECK(overlay.chooseFilesButton().isVisible() && big.contains(overlay.chooseFilesButton().getBounds()));
    CHECK(overlay.keyPressed(juce::KeyPress(juce::KeyPress::spaceKey)) && played == 0); // nothing to hear

    // A file: the rows, the box small again, the reminder gone; the files
    // heard together where the tick was.
    const auto voice = tempFile("voice.wav"), backing = tempFile("backing.wav"), other = tempFile("other.wav");
    CHECK(overlay.takeDroppedFile(voice, overlay.cardBounds().getBottomLeft().translated(8, -8)));
    CHECK(model.voices[0] == voice);
    CHECK(overlay.dropBoxBounds().getHeight() < 100 && overlay.alignNoteBounds().isEmpty());
    CHECK(overlay.dropBoxBounds().getY() == overlay.cardBounds().getY() + 24);
    CHECK(overlay.chooseVoiceButton().isVisible() && overlay.chooseBackingButton().isVisible());
    CHECK(overlay.previewButton().isVisible() && !overlay.previewBarBounds().isEmpty());
    // The tick back (the user, 2026-12-01): under "tidy track names", both
    // right over "Start" and lined up at the left, one under the other;
    // off until there is an accompaniment.
    CHECK(overlay.alignedSwitch().isVisible() && !overlay.alignedSwitch().isEnabled() &&
          !overlay.alignedSwitch().getToggleState());
    {
        const auto tidyTick = overlay.tidyNamesSwitch().getBounds(), alignTick = overlay.alignedSwitch().getBounds();
        const auto startAt = overlay.startButton().getBounds();
        CHECK(tidyTick.getBottom() == alignTick.getY() && alignTick.getBottom() + 6 == startAt.getY());
        CHECK(tidyTick.getX() == alignTick.getX() && tidyTick.getX() == overlay.cancelButton().getX() &&
              std::max(tidyTick.getRight(), alignTick.getRight()) == startAt.getRight());
        CHECK(tidyTick.getY() > overlay.backingRowBounds().getBottom());
        // The buttons as wide as the widest words over them (these are
        // wider than the buttons were): not the words cut to the buttons.
        const int wide = std::max(dynamic_cast<wizardui::TickBox&>(overlay.alignedSwitch()).idealWidth(),
                                  dynamic_cast<wizardui::TickBox&>(overlay.tidyNamesSwitch()).idealWidth());
        CHECK(wide > 96 + 10 + 130 && overlay.startButton().getRight() - overlay.cancelButton().getX() == wide);
        CHECK(std::max(tidyTick.getWidth(), alignTick.getWidth()) == wide);
    }
    CHECK(overlay.getComponentAt(overlay.alignedTextBounds().getCentre()) == &overlay.alignedSwitch());
    CHECK(overlay.previewBarBounds().getCentreY() == overlay.startButton().getBounds().getCentreY() ||
          std::abs(overlay.previewBarBounds().getCentreY() - overlay.startButton().getBounds().getCentreY()) <= 2);
    CHECK(overlay.previewBarBounds().getRight() < overlay.cancelButton().getX());
    CHECK(!overlay.startButton().isEnabled()); // no accompaniment yet
    // "Tidy track names" still there, under the rows, the message too.
    CHECK(overlay.tidyNamesSwitch().isVisible() &&
          overlay.tidyNamesSwitch().getBounds().getY() >= overlay.voicesBounds().getBottom() &&
          overlay.tidyNamesSwitch().getBounds().getBottom() <= overlay.startButton().getY());
    overlay.chooseVoiceButton().triggerClick();
    overlay.chooseBackingButton().triggerClick();
    pump();
    CHECK(voiceAsked == 1 && backingAsked == 1);
    // The accompaniment: Start waits for the tick.
    CHECK(overlay.takeDroppedFile(backing, overlay.backingRowBounds().getCentre()));
    CHECK(model.backing == backing && !overlay.startButton().isEnabled() && overlay.alignedSwitch().isEnabled());
    overlay.alignedSwitch().triggerClick();
    pump();
    CHECK(model.aligned && overlay.startButton().isEnabled());
    overlay.startButton().triggerClick();
    pump();
    CHECK(started == 1);

    // Heard together: ▶ and the space bar; the bar pressed and dragged puts
    // it there, by the song's length from the files' peaks (60 s here).
    overlay.previewButton().triggerClick();
    pump();
    CHECK(overlay.keyPressed(juce::KeyPress(juce::KeyPress::spaceKey)) && played == 2);
    CHECK(overlay.previewLength() == 0.0);
    overlay.mouseDown(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(),
                                       overlay.previewBarBounds().getCentre().toFloat(), {}, 1.0f, 0, 0, 0, 0, &overlay,
                                       &overlay, juce::Time::getCurrentTime(),
                                       overlay.previewBarBounds().getCentre().toFloat(), juce::Time::getCurrentTime(), 1,
                                       false));
    CHECK(seeks.empty()); // no peaks yet: no length to go by
    model.keepPeaks(voice, std::vector<float>(static_cast<size_t>(referenceaudio::kPeaksPerSecond * 60), 0.5f));
    model.keepPeaks(backing, std::vector<float>(static_cast<size_t>(referenceaudio::kPeaksPerSecond * 40), 0.2f));
    overlay.refresh();
    CHECK(std::abs(overlay.previewLength() - 60.0) < 1e-9);
    const auto bar = overlay.previewBarBounds();
    const auto press = [&](juce::Point<int> at, bool drag)
    {
        const juce::MouseEvent event(juce::Desktop::getInstance().getMainMouseSource(), at.toFloat(), {}, 1.0f, 0, 0, 0,
                                     0, &overlay, &overlay, juce::Time::getCurrentTime(), bar.getCentre().toFloat(),
                                     juce::Time::getCurrentTime(), 1, drag);
        if (drag)
            overlay.mouseDrag(event);
        else
            overlay.mouseDown(event);
    };
    press(bar.getCentre(), false);
    CHECK(seeks.size() == 1 && std::abs(seeks[0] - 30.0) < 60.0 / bar.getWidth() + 1e-9);
    press({bar.getRight() + 40, bar.getCentreY()}, true); // dragged past the end: the end
    CHECK(seeks.size() == 2 && std::abs(seeks[1] - 60.0) < 1e-9);
    overlay.mouseUp(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), bar.getCentre().toFloat(), {},
                                     1.0f, 0, 0, 0, 0, &overlay, &overlay, juce::Time::getCurrentTime(),
                                     bar.getCentre().toFloat(), juce::Time::getCurrentTime(), 1, false));
    press({bar.getX() + 5, bar.getY() - 30}, true); // a drag not begun on the bar
    CHECK(seeks.size() == 2);

    // Another accompaniment: the tick asked again, as an open project's.
    CHECK(overlay.takeDroppedFile(other, overlay.backingRowBounds().getCentre()));
    CHECK(model.backing == other && !model.aligned && !overlay.alignedSwitch().getToggleState() &&
          !overlay.startButton().isEnabled());
    overlay.alignedSwitch().triggerClick();
    pump();
    CHECK(overlay.startButton().isEnabled());

    // The keyboard: escape cancels; the menu's shortcuts are let through;
    // nothing else reaches what is under the overlay.
    CHECK(overlay.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)) && cancelled == 1);
    CHECK(!overlay.keyPressed(juce::KeyPress('q', juce::ModifierKeys::commandModifier, 0)));
    CHECK(overlay.keyPressed(juce::KeyPress('a')));
    overlay.cancelButton().triggerClick();
    pump();
    CHECK(cancelled == 2);

    // Not on this page: a drop is the window's (it opens the file).
    model.page = wizard::Page::analysing;
    overlay.refresh();
    CHECK(!overlay.takeDroppedFile(voice, overlay.cardBounds().getCentre()));
    CHECK(!overlay.startButton().isVisible() && !overlay.keyPage().isVisible());
    CHECK(overlay.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)) && cancelled == 2); // it waits
}

/** `count` singers, each an empty lead row (as a drop the names gave so many
 *  people would). */
void giveSingers(wizard::Model& model, int count)
{
    wizard::DropSorted sorted;
    std::vector<wizard::DroppedFile> files(static_cast<size_t>(count));
    for (int k = 0; k < count; ++k)
    {
        sorted.voices.push_back(k);
        sorted.roles.push_back(wizard::VoiceRole::lead);
        sorted.singers.push_back(k);
        sorted.singerNames.push_back({});
    }
    model.takeSorted(files, sorted);
}

// Singers (the user, 2026-11-28: nobody says how many - the names do): a
// box to drop every track in, right under the title; each singer's name over
// their rows when there are two or more; lines that do not fit - in the
// card, in the window - scroll; a file dropped on a row is that row's,
// anything else is sorted; a row's name is a menu; an open project's leads
// are named.
void severalLeadsOnTheFilesPage()
{
    using Kind = wizard::Model::RowChoice::Kind;
    auto model = wizard::Model::fresh();
    WizardOverlay overlay(model);
    overlay.setSize(1280, 800);
    overlay.setVisible(true);
    std::vector<int> chosen;
    // As the window wires it.
    overlay.onChooseVoice = [&](int index) { chosen.push_back(index); };
    int dropped = -2, choseFiles = 0, sortings = 0;
    overlay.onFileDropped = [&](const juce::File& file, int voice)
    {
        dropped = voice;
        if (voice >= 0)
            model.setVoice(voice, file);
        else
            model.setBacking(file);
        overlay.refresh();
    };
    overlay.onChooseFiles = [&] { ++choseFiles; };
    juce::Array<juce::File> sortedFiles;
    overlay.onFilesDropped = [&](const juce::Array<juce::File>& files)
    {
        sortedFiles = files;
        ++sortings;
    };
    std::vector<int> picked;
    overlay.onRowChoice = [&](int index, WizardOverlay::RowChoice choice)
    {
        picked.push_back(index);
        model.applyRowChoice(index, choice);
        overlay.refresh();
    };
    model.setBacking(tempFile("band.wav")); // a file: the rows show (before any, the box alone)
    overlay.refresh();
    const int oneHigh = overlay.cardBounds().getHeight();
    // The box: right under the title, above the rows, with its button.
    const auto box = overlay.dropBoxBounds();
    CHECK(!box.isEmpty() && box.getY() - overlay.cardBounds().getY() < 90 &&
          box.getBottom() <= overlay.voiceRowBounds(0).getY());
    CHECK(overlay.chooseFilesButton().isVisible() && box.contains(overlay.chooseFilesButton().getBounds()));
    overlay.chooseFilesButton().triggerClick();
    pump();
    CHECK(choseFiles == 1);
    CHECK(overlay.singerLineBounds(0).isEmpty()); // one singer: no name over the rows
    CHECK(overlay.voiceRowBounds(1).isEmpty());
    // A row's menu: a lead more, then that one to a new singer.
    overlay.onRowChoice(0, *WizardOverlay::choiceForMenuItem(3));
    overlay.onRowChoice(1, *WizardOverlay::choiceForMenuItem(6));
    CHECK(picked == std::vector<int>({0, 1}) && model.singerCount() == 2 && model.voiceCount() == 2);
    // Each singer's name over their row, a line lower than a row.
    const auto first = overlay.singerLineBounds(0), second = overlay.singerLineBounds(1);
    CHECK(!first.isEmpty() && !second.isEmpty());
    CHECK(first.getBottom() <= overlay.voiceRowBounds(0).getY() && overlay.voiceRowBounds(0).getBottom() <= second.getY() &&
          second.getBottom() <= overlay.voiceRowBounds(1).getY());
    CHECK(first.getHeight() < overlay.voiceRowBounds(0).getHeight());
    CHECK(overlay.backingRowBounds().getY() >= overlay.voiceRowBounds(1).getBottom());
    // The accompaniment's line spaced as a singer's name line (the user, 2026-11-28).
    CHECK(overlay.backingRowBounds().getY() - overlay.voiceRowBounds(1).getBottom() == first.getHeight());
    CHECK(overlay.cardBounds().getHeight() > oneHigh);
    CHECK(overlay.chooseVoiceButton(1).isVisible() &&
          overlay.voiceRowBounds(1).contains(overlay.chooseVoiceButton(1).getBounds().getCentre()));
    overlay.chooseVoiceButton(1).triggerClick();
    pump();
    CHECK(chosen == std::vector<int>{1});
    // One file on row 2: its, though row 1 has none.
    CHECK(overlay.takeDroppedFiles({tempFile("second.wav")}, overlay.voiceRowBounds(1).getCentre()));
    CHECK(dropped == 1 && model.voices[1] == tempFile("second.wav") && model.voices[0] == juce::File{});
    // One file on the box, or several on a row: sorted.
    CHECK(overlay.takeDroppedFiles({tempFile("first.wav")}, box.getCentre()));
    CHECK(sortings == 1 && sortedFiles.size() == 1 && model.voices[0] == juce::File{});
    CHECK(overlay.takeDroppedFiles({tempFile("a.wav"), tempFile("b.wav")}, overlay.voiceRowBounds(0).getCentre()));
    CHECK(sortings == 2 && sortedFiles.size() == 2);
    // Lit while files are dragged over the window; a drop puts it out.
    overlay.setDragOver(true);
    CHECK(overlay.dragIsOver());
    overlay.takeDroppedFiles({tempFile("c.wav")}, box.getCentre());
    CHECK(!overlay.dragIsOver());
    // The second singer's row back to the first: one singer again.
    overlay.onRowChoice(1, *WizardOverlay::choiceForMenuItem(100));
    CHECK(model.singerCount() == 1 && model.voiceCount() == 2 && model.voices[1] == tempFile("second.wav") &&
          overlay.singerLineBounds(0).isEmpty());

    // 9 singers (18 lines): the card no higher than kWizardCardSize, a
    // scroll bar, the last ones scrolled to.
    giveSingers(model, 9);
    overlay.refresh();
    CHECK(overlay.cardBounds().getHeight() <= 612 && overlay.voiceScrollBar().isVisible()); // MainComponent::kWizardCardHeight
    const int last = model.voiceCount() - 1;
    CHECK(overlay.voiceRowBounds(last).isEmpty() && !overlay.voiceRowBounds(0).isEmpty());
    overlay.scrollLinesTo(100); // held to the lines
    CHECK(overlay.firstLineShown() > 0 && !overlay.voiceRowBounds(last).isEmpty() && overlay.voiceRowBounds(0).isEmpty());
    CHECK(overlay.voiceRowBounds(last).getBottom() <= overlay.voicesBounds().getBottom());
    const int scrolledTo = overlay.firstLineShown();
    overlay.chooseVoiceButton(last).triggerClick();
    pump();
    CHECK(chosen.back() == last);
    CHECK(overlay.takeDroppedFiles({tempFile("ninth.wav")}, overlay.voiceRowBounds(last).getCentre()));
    CHECK(dropped == last && model.voices[static_cast<size_t>(last)] == tempFile("ninth.wav"));
    // The wheel over the list scrolls it.
    const auto at = overlay.voiceRowBounds(last).getCentre().toFloat();
    const juce::MouseEvent wheel(juce::Desktop::getInstance().getMainMouseSource(), at, {}, 1.0f, 0.0f, 0.0f, 0.0f,
                                 0.0f, &overlay, &overlay, juce::Time::getCurrentTime(), at,
                                 juce::Time::getCurrentTime(), 1, false);
    juce::MouseWheelDetails up{};
    up.deltaY = 0.5f;
    overlay.mouseWheelMove(wheel, up);
    CHECK(overlay.firstLineShown() == scrolledTo - 1);
    // A low window: fewer lines, the card in it.
    overlay.setSize(1280, 520);
    overlay.refresh();
    CHECK(overlay.cardBounds().getBottom() <= 520 && overlay.cardBounds().getY() >= 0);
    CHECK(overlay.backingRowBounds().getBottom() <= overlay.cardBounds().getBottom());
    overlay.setSize(1280, 800);
    // Fewer again: scrolled back within them.
    giveSingers(model, 2);
    overlay.refresh();
    CHECK(overlay.firstLineShown() == 0 && !overlay.voiceScrollBar().isVisible());

    // A row's name is a menu (the user, 2026-11-27: not a switch): lead or
    // harmony, whose (a new singer), another row, none.
    picked.clear();
    const int lastRow = model.voiceCount() - 1; // the second singer's only row
    const auto label = overlay.voiceLabelBounds(lastRow);
    CHECK(!label.isEmpty() && overlay.voiceRowBounds(lastRow).contains(label));
    struct Item
    {
        bool enabled, ticked;
    };
    std::map<int, Item> items;
    // A press on the name that shut its menu does not open it again (the
    // user, 2026-12-01); another row's does, and so does that one's later.
    CHECK(overlay.opensRowMenu(lastRow) && overlay.opensRowMenu(0));
    overlay.menuClosed(lastRow);
    CHECK(!overlay.opensRowMenu(lastRow) && overlay.opensRowMenu(0));
    juce::Thread::sleep(400);
    CHECK(overlay.opensRowMenu(lastRow));
    const auto menu = overlay.rowMenu(lastRow); // the iterator keeps a pointer to it
    for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
        if (it.getItem().itemID != 0)
            items[it.getItem().itemID] = {it.getItem().isEnabled, it.getItem().isTicked};
    CHECK(items.size() == 10);
    CHECK(items[1].enabled && items[1].ticked);   // lead, as it is
    CHECK(!items[2].enabled && !items[2].ticked); // harmony: its singer's only lead
    CHECK(!items[7].enabled && !items[7].ticked); // dubbing (the user, 2026-11-30): the same
    CHECK(items[100].enabled && !items[100].ticked && items[101].ticked);
    CHECK(!items[6].enabled);                                        // a new singer: it is its singer's only row
    CHECK(items[3].enabled && items[4].enabled && items[5].enabled); // add a lead, a harmony; removed
    CHECK(items[8].enabled);                                         // add a dubbing
    CHECK(WizardOverlay::choiceForMenuItem(2)->kind == Kind::harmony);
    CHECK(WizardOverlay::choiceForMenuItem(7)->kind == Kind::dubbing &&
          WizardOverlay::choiceForMenuItem(8)->kind == Kind::addDubbing);
    // What a drop was sorted into, a line each (the user, 2026-11-30: one
    // line was too long): the summary; a file of another song, by name.
    {
        wizard::Model sortedModel;
        sortedModel.voices = {juce::File("/s/error - Lead vocal - rei.wav"), juce::File("/s/error - Harmo Rei.wav"),
                              juce::File(juce::String::fromUTF8("/s/少女レイ lead vocal.wav"))};
        sortedModel.roles = {wizard::VoiceRole::lead, wizard::VoiceRole::harmony, wizard::VoiceRole::lead};
        sortedModel.singers = {0, 0, -1};
        sortedModel.singerNames = {"Rei"};
        sortedModel.backing = juce::File("/s/error - Inst.wav");
        const auto said = juce::StringArray::fromLines(WizardOverlay::filesNote(sortedModel, true, {}));
        CHECK(said.size() == 3);
        CHECK(said[2] == TR("wizard.sorted_other_song")
                             .replace("{files}", juce::String::fromUTF8("少女レイ lead vocal.wav"))
                             .replace("{title}", "error"));
        // (the summary, what to do, that file: not said again as no one known's)
    }
    // In English, whatever the language (the user, 2026-11-30).
    CHECK(TR("wizard.lead") == "Lead Vocal" && TR("wizard.harmony") == "Harmonies" && TR("wizard.dubbing") == "Dubbing");
    CHECK(WizardOverlay::choiceForMenuItem(6)->kind == Kind::newSinger);
    CHECK(WizardOverlay::choiceForMenuItem(101)->kind == Kind::singer && WizardOverlay::choiceForMenuItem(101)->singer == 1);
    CHECK(!WizardOverlay::choiceForMenuItem(0).has_value());
    overlay.onRowChoice(lastRow, *WizardOverlay::choiceForMenuItem(4)); // add a harmony
    CHECK(model.voiceCount() == lastRow + 2 && model.roleOf(lastRow + 1) == wizard::VoiceRole::harmony &&
          overlay.rowName(lastRow + 1) == TR("wizard.harmony"));
    overlay.onRowChoice(lastRow, *WizardOverlay::choiceForMenuItem(3)); // and a lead: "Lead 1", "Lead 2"
    CHECK(overlay.rowName(lastRow) == TR("wizard.lead") + " 1" && overlay.rowName(lastRow + 1) == TR("wizard.lead") + " 2");
    CHECK(picked.size() == 2);

    // An open project: its leads by name, no count, no "Choose…".
    wizard::Model open;
    open.existingProject = true;
    open.existingVoiceNames = {"Lead A", "Lead B"};
    WizardOverlay shown(open);
    shown.setSize(1280, 800);
    shown.setVisible(true);
    shown.refresh();
    CHECK(!shown.chooseFilesButton().isVisible() && shown.dropBoxBounds().isEmpty());
    CHECK(!shown.tidyNamesSwitch().isVisible() && shown.tidyNamesTextBounds().isEmpty()); // its leads are named
    // ... its title and hint over the rows.
    CHECK(shown.voiceRowBounds(0).getY() >= shown.cardBounds().getY() + 24 + 28 + 22);
    // Each one can be chosen again (the user, 2026-11-27), by its button or
    // a file dropped on its row; dropped anywhere else, the accompaniment.
    CHECK(!shown.voiceRowBounds(1).isEmpty() && shown.chooseVoiceButton(1).isVisible());
    int openDropped = -2;
    shown.onFileDropped = [&](const juce::File&, int voice) { openDropped = voice; };
    CHECK(shown.takeDroppedFile(tempFile("again.wav"), shown.voiceRowBounds(1).getCentre()));
    CHECK(openDropped == 1);
    CHECK(shown.takeDroppedFile(tempFile("band.wav"), shown.cardBounds().getBottomLeft().translated(8, -8)));
    CHECK(openDropped == -1);
    open.replaceVoice(1, tempFile("again.wav"));
    shown.refresh(); // the row names the file it will be (drawn)

    // A lead chosen again with edits not saved: said under the files
    // whatever else is said after (the user, 2026-11-30: choosing the
    // accompaniment took it away), till it is no longer chosen again.
    {
        const auto unsaved = TR("wizard.voice_unsaved").replace("{n}", "2");
        std::vector<int> dirty{1};
        shown.leadUnsaved = [&](int index) { return std::find(dirty.begin(), dirty.end(), index) != dirty.end(); };
        shown.setMessage({});
        CHECK(shown.shownMessage() == unsaved);
        const int withOne = shown.cardBounds().getHeight();
        shown.setMessage("x");
        CHECK(shown.shownMessage() == "x\n" + unsaved);
        shown.setMessage(unsaved); // said once only
        CHECK(shown.shownMessage() == unsaved);
        // Three lines: the page grows for the third.
        shown.setMessage("x\ny");
        CHECK(shown.cardBounds().getHeight() == withOne + 18);
        dirty.clear();
        shown.setMessage({});
        CHECK(shown.shownMessage().isEmpty());
        dirty = {1};
        open.replacements.clear();
        CHECK(shown.shownMessage().isEmpty());
        // A lead with edits not saved that keeps its recording: nothing to say.
        dirty = {0};
        open.replaceVoice(1, tempFile("again.wav"));
        CHECK(shown.shownMessage().isEmpty());
        dirty = {1};
        open.replacements.clear();
        open.replaceVoice(1, tempFile("again.wav"));
        shown.leadUnsaved = nullptr;
        shown.refresh();
    }

    // An open project's tick, right over the button it lets go, where a new
    // project's is (the user, 2026-12-01: the two pages alike); no files to
    // hear together. A tick, its words pressed as it (the user, 2026-11-30).
    const auto tick = shown.alignedSwitch().getBounds();
    CHECK(shown.alignedSwitch().isVisible() && !shown.previewButton().isVisible() &&
          !shown.tidyNamesSwitch().isVisible());
    CHECK(tick.getBottom() + 6 == shown.startButton().getY() && tick.getRight() == shown.startButton().getRight() &&
          tick.getX() == shown.cancelButton().getX());
    CHECK(tick.contains(shown.alignedTextBounds()) && !shown.alignedTextBounds().isEmpty());
    CHECK(dynamic_cast<wizardui::TickBox*>(&shown.alignedSwitch()) != nullptr);
    CHECK(shown.getComponentAt(shown.alignedTextBounds().getCentre()) == &shown.alignedSwitch());
}

// An open project: its recording is the voice, an accompaniment is optional.
void theFilesOfAnOpenProject()
{
    wizard::Model model;
    model.existingProject = true;
    WizardOverlay overlay(model);
    overlay.setSize(1280, 800);
    overlay.setVisible(true);
    overlay.onFileDropped = [&](const juce::File& file, int voice)
    {
        CHECK(voice < 0); // there is no voice to choose
        model.setBacking(file);
        overlay.refresh();
    };
    overlay.refresh();
    CHECK(!overlay.chooseVoiceButton().isVisible());
    CHECK(overlay.startButton().isEnabled()); // by the voice alone
    CHECK(overlay.takeDroppedFile(tempFile("backing.wav"), overlay.voiceRowBounds(0).getCentre()));
    CHECK(model.hasBacking() && !overlay.startButton().isEnabled()); // now the tick is asked
}

// An open project with reference tracks to choose from: the list on the
// accompaniment's row, and what choosing in it says.
void theReferenceTracksOnTheFilesPage()
{
    Session session;
    session.addTrack(SessionTrack::Kind::editable);
    const auto band = session.addTrack(SessionTrack::Kind::reference, tempFile("band.wav"));
    const auto demo = session.addTrack(SessionTrack::Kind::reference, tempFile("demo.wav"), "Demo");
    session.find(band)->aligned = true;
    session.setInstrumental(band);

    // One track, the session's own: no list, as before.
    Session one;
    one.addTrack(SessionTrack::Kind::editable);
    one.setInstrumental(one.addTrack(SessionTrack::Kind::reference, tempFile("band.wav")));
    {
        auto model = wizard::Model::forSession(one);
        WizardOverlay overlay(model);
        overlay.setSize(1280, 800);
        overlay.setVisible(true);
        overlay.refresh();
        CHECK(!overlay.referenceChoice().isVisible());
    }

    auto model = wizard::Model::forSession(session);
    WizardOverlay overlay(model);
    overlay.setSize(1280, 800);
    overlay.setVisible(true);
    std::vector<juce::String> said;
    // As the window wires it (MainComponent_Wizard.cpp).
    overlay.onChooseReference = [&](const juce::String& id)
    {
        said.push_back(id);
        if (id.isEmpty())
            model.chooseNone();
        else
            model.chooseReference(id);
        overlay.refresh();
    };
    overlay.onFileDropped = [&](const juce::File& file, int)
    {
        model.setBacking(file);
        overlay.refresh();
    };
    overlay.refresh();

    auto& list = overlay.referenceChoice();
    CHECK(list.isVisible() && list.getNumItems() == 3);
    CHECK(list.getItemText(0) == "band" && list.getItemText(1) == "Demo" && list.getItemText(2) == TR("wizard.no_backing"));
    CHECK(list.getSelectedId() == 1 && overlay.alignedSwitch().getToggleState() && overlay.startButton().isEnabled());
    // Where the file's name was, beside "Choose…".
    CHECK(overlay.backingRowBounds().contains(list.getBounds()) &&
          list.getRight() < overlay.chooseBackingButton().getX());
    CHECK(said.empty()); // showing it says nothing

    // The other track: said by its id; it was never said to be aligned, so the tick is asked.
    list.setSelectedId(2, juce::sendNotificationSync);
    CHECK(said.size() == 1 && said[0] == demo && model.backingTrackId == demo);
    CHECK(list.getSelectedId() == 2 && !overlay.alignedSwitch().getToggleState() && !overlay.startButton().isEnabled());
    // None of them: the voice alone, which may go on.
    list.setSelectedId(3, juce::sendNotificationSync);
    CHECK(said.size() == 2 && said[1].isEmpty() && !model.hasBacking());
    CHECK(list.getSelectedId() == 3 && overlay.startButton().isEnabled() && !overlay.alignedSwitch().isEnabled());
    // Back to the first: confirmed before.
    list.setSelectedId(1, juce::sendNotificationSync);
    CHECK(said.size() == 3 && said[2] == band && overlay.startButton().isEnabled());

    // A file of the user's own (dropped, or from "Choose…"): listed last, selected; the tracks stay to go back to.
    CHECK(overlay.takeDroppedFile(tempFile("another.wav"), overlay.backingRowBounds().getCentre()));
    CHECK(list.getNumItems() == 4 && list.getSelectedId() == 4 && list.getItemText(3) == "another.wav");
    CHECK(model.backingTrackId.isEmpty() && !overlay.startButton().isEnabled());
    list.setSelectedId(2, juce::sendNotificationSync);
    CHECK(list.getNumItems() == 3 && model.backingTrackId == demo);
    // A file that one of the tracks already is, is that track.
    CHECK(overlay.takeDroppedFile(tempFile("band.wav"), overlay.backingRowBounds().getCentre()));
    CHECK(list.getNumItems() == 3 && list.getSelectedId() == 1 && model.backingTrackId == band);

    // Off the files page the list is gone.
    model.page = wizard::Page::analysing;
    overlay.refresh();
    CHECK(!list.isVisible());
}

// The key check: a key pressed is said, with its stretch; the answer shown
// is the model's.
// 2026-12-02 (L8): the scale's level on the key page is moved by its dot
// only - a press elsewhere on the bar leaves it - and the dot lights up
// under the pointer and while dragged.
void theScaleLevelByItsDot()
{
    wizard::Model model;
    model.existingProject = true;
    keyfinder::Result found;
    found.hasBacking = true;
    found.stretches.push_back({0.0, 100.0, 8, 1, 3.0});
    model.setResult(found);
    model.page = wizard::Page::keyCheck;
    WizardOverlay overlay(model);
    overlay.setSize(1280, 800);
    overlay.setVisible(true);
    auto& keys = overlay.keyPage();
    DotFader* fader = nullptr;
    std::function<void(juce::Component&)> find = [&](juce::Component& c)
    {
        for (auto* child : c.getChildren())
        {
            if (auto* f = dynamic_cast<DotFader*>(child))
                fader = f;
            find(*child);
        }
    };
    find(keys);
    CHECK(fader != nullptr);
    if (fader == nullptr)
        return;
    float heard = 99.0f;
    keys.onScaleLevel = [&](float dB) { heard = dB; };
    const auto event = [&](juce::Point<int> at, int mods)
    {
        const auto p = at.toFloat();
        return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p,
                                juce::ModifierKeys(mods), 1.0f, 0, 0, 0, 0, fader, fader,
                                juce::Time::getCurrentTime(), p, juce::Time::getCurrentTime(), 1, false);
    };
    const int y = fader->getHeight() / 2;
    const int dot = juce::roundToInt(fader->getPositionOfValue(fader->getValue()));
    const double before = fader->getValue();
    const int left = juce::ModifierKeys::leftButtonModifier;

    // Off the dot: a press and a drag leave the level.
    const juce::Point<int> off(dot - 40, y);
    fader->mouseDown(event(off, left));
    fader->mouseDrag(event(off.translated(-20, 0), left));
    fader->mouseUp(event(off.translated(-20, 0), 0));
    CHECK(fader->getValue() == before && heard == 99.0f);

    // Under the pointer the dot is lit; beside it, not.
    fader->mouseMove(event({dot, y}, 0));
    CHECK(fader->isDotLit());
    fader->mouseMove(event(off, 0));
    CHECK(!fader->isDotLit());

    // From the dot: dragged left, the level goes down; lit while dragged.
    fader->mouseDown(event({dot, y}, left));
    fader->mouseDrag(event({dot - 30, y}, left));
    CHECK(fader->isDotLit());
    fader->mouseUp(event({dot - 30, y}, 0));
    CHECK(fader->getValue() < before && heard < 0.0f);
}

void theKeyCheck()
{
    wizard::Model model;
    model.existingProject = true;
    keyfinder::Result found;
    found.hasBacking = true;
    found.stretches.push_back({0.0, 100.0, 8, 1, 3.0});
    found.stretches.push_back({100.0, 200.0, 9, 2, 3.0});
    model.setResult(found);
    model.page = wizard::Page::keyCheck;

    WizardOverlay overlay(model);
    overlay.setSize(1280, 800);
    overlay.setVisible(true);
    auto& keys = overlay.keyPage();
    std::vector<std::pair<int, int>> pressed;
    std::vector<int> removed;
    int confirmed = 0, playStop = 0, added = 0, cancelled = 0;
    // As the window does.
    keys.onKey = [&](int stretch, int root)
    {
        pressed.push_back({stretch, root});
        model.choose(stretch, root);
        overlay.refresh();
    };
    std::vector<std::pair<int, ScaleMode>> modes;
    keys.onMode = [&](int stretch, ScaleMode mode)
    {
        modes.push_back({stretch, mode});
        model.setMode(stretch, mode);
        overlay.refresh();
    };
    keys.onRemoveChange = [&](int stretch)
    {
        removed.push_back(stretch);
        if (model.removeChange(stretch))
            overlay.refresh();
    };
    keys.onConfirm = [&] { ++confirmed; };
    keys.onPlayStop = [&] { ++playStop; };
    keys.onAddChange = [&] { ++added; };
    overlay.onCancel = [&] { ++cancelled; };
    overlay.refresh();

    CHECK(keys.isVisible() && keys.rowCount() == 2);
    CHECK(overlay.cardBounds().getHeight() <= 800);
    // The likeliest key of each stretch is the answer until another is pressed.
    CHECK(chosen(keys.keyButton(0, 8, false)) && !chosen(keys.keyButton(0, 1, false)));
    CHECK(chosen(keys.keyButton(1, 9, false)) && keys.tonicList(1)->getSelectedId() == 9 + 1);
    // The two are named by tonic and mode; the lists hold every other key.
    CHECK(keys.keyButton(0, 8, false)->getTitle() == juce::String("G# ") + wizardui::modeName(ScaleMode::Major) && keys.keyButton(0, 8, true) == nullptr);
    CHECK(keys.tonicList(0)->getNumItems() == 12 && keys.modeList(0)->getNumItems() == 14);
    CHECK(keys.modeList(0)->getText() == wizardui::modeName(ScaleMode::Major));
    // Only a change of key can be taken away: not the first stretch.
    CHECK(!keys.removeButton(0)->isVisible() && keys.removeButton(1)->isVisible());

    // The second of the two.
    keys.keyButton(1, 2, false)->triggerClick();
    pump();
    CHECK(pressed.size() == 1 && pressed[0] == std::make_pair(1, 2));
    CHECK(chosen(keys.keyButton(1, 2, false)) && keys.tonicList(1)->getSelectedId() == 2 + 1);
    CHECK(!chosen(keys.keyButton(1, 9, false)));
    CHECK(chosen(keys.keyButton(0, 8, false))); // the other stretch keeps its own
    // One of the twelve that is neither.
    keys.tonicList(0)->setSelectedId(5 + 1, juce::sendNotificationSync); // F, from the list
    pump();
    CHECK(pressed.size() == 2 && pressed[1] == std::make_pair(0, 5));
    CHECK(model.getStretches()[0].chosen == 5 && keys.tonicList(0)->getSelectedId() == 5 + 1);
    // It takes the first button's place, lit, so the key chosen is one to
    // hear (the user, 2026-11-30: A# chosen under C and F; 2026-12-01: on
    // the left); the second likeliest stays on the right.
    CHECK(chosen(keys.keyButton(0, 5, false)) && keys.keyButton(0, 8, false) == nullptr);
    CHECK(keys.keyButton(0, 5, false)->getTitle() == juce::String("F ") + wizardui::modeName(ScaleMode::Major));
    CHECK(keys.keyButton(0, 1, false) != nullptr && !chosen(keys.keyButton(0, 1, false)));
    CHECK(wizard::Model::shownKeys(model.getStretches()[0]) == std::make_pair(5, 1));
    CHECK(keys.keyButton(0, 5, false)->getX() < keys.keyButton(0, 1, false)->getX());
    // The likeliest chosen again (from the list): it is back on the left.
    keys.tonicList(0)->setSelectedId(8 + 1, juce::sendNotificationSync);
    pump();
    CHECK(chosen(keys.keyButton(0, 8, false)) && keys.keyButton(0, 1, false) != nullptr && keys.keyButton(0, 5, false) == nullptr);
    CHECK(!chosen(keys.keyButton(0, 1, false)));
    CHECK(keys.keyButton(0, 8, false)->getX() < keys.keyButton(0, 1, false)->getX());
    // The second likeliest pressed: both stay where they are.
    keys.keyButton(0, 1, false)->triggerClick();
    pump();
    CHECK(chosen(keys.keyButton(0, 1, false)) && keys.keyButton(0, 8, false) != nullptr);
    CHECK(wizard::Model::shownKeys(model.getStretches()[0]) == std::make_pair(8, 1));
    keys.tonicList(0)->setSelectedId(5 + 1, juce::sendNotificationSync);
    pump();
    CHECK(pressed.size() == 5 && model.getStretches()[0].chosen == 5);

    // The mode from the list is that stretch's alone, on the tonic it has
    // (the user, 2026-12-01: choosing the mode changed the tonic). The
    // second stretch's D major made minor is D minor; the first stays F major.
    modes.clear();
    keys.modeList(1)->setSelectedId(2, juce::sendNotificationSync); // Minor
    pump();
    CHECK(modes.size() == 1 && modes[0] == std::make_pair(1, ScaleMode::Minor));
    CHECK(model.getStretches()[1].mode == ScaleMode::Minor && model.getStretches()[0].mode == ScaleMode::Major);
    CHECK(wizard::Model::tonicOf(model.getStretches()[1]) == 2 && keys.tonicList(1)->getSelectedId() == 2 + 1);
    CHECK(keys.keyButton(1, model.getStretches()[1].chosen, false)->getTitle() ==
          juce::String("D ") + wizardui::modeName(ScaleMode::Minor));
    CHECK(keys.modeList(1)->getText() == wizardui::modeName(ScaleMode::Minor));
    CHECK(model.getStretches()[0].chosen == 5 && keys.tonicList(0)->getSelectedId() == 5 + 1);
    CHECK(keys.modeList(0)->getText() == wizardui::modeName(ScaleMode::Major));
    // F chosen from the list is on the left; the second likeliest on the right.
    CHECK(keys.keyButton(0, 8, false) == nullptr);
    CHECK(keys.keyButton(0, 1, false)->getTitle() == juce::String("C# ") + wizardui::modeName(ScaleMode::Major));
    // The first in mixolydian: F mixolydian. The second is still D minor.
    int mixolydian = 0;
    for (size_t i = 0; i < wizardui::modes().size(); ++i)
        if (wizardui::modes()[i].first == ScaleMode::Mixolydian)
            mixolydian = static_cast<int>(i) + 1;
    keys.modeList(0)->setSelectedId(mixolydian, juce::sendNotificationSync);
    pump();
    CHECK(modes.size() == 2 && modes[1] == std::make_pair(0, ScaleMode::Mixolydian));
    CHECK(model.getStretches()[0].mode == ScaleMode::Mixolydian && wizard::Model::tonicOf(model.getStretches()[0]) == 5);
    CHECK(keys.tonicList(0)->getSelectedId() == 5 + 1);
    CHECK(keys.modeList(0)->getText() == wizardui::modeName(ScaleMode::Mixolydian));
    CHECK(model.getStretches()[1].mode == ScaleMode::Minor && keys.tonicList(1)->getSelectedId() == 2 + 1);
    CHECK(keys.modeList(1)->getText() == wizardui::modeName(ScaleMode::Minor));
    // A tonic chosen in a stretch is in that stretch's mode: A in the minor
    // one is C major's notes, and so is G in the mixolydian one.
    keys.tonicList(1)->setSelectedId(9 + 1, juce::sendNotificationSync);
    keys.tonicList(0)->setSelectedId(7 + 1, juce::sendNotificationSync);
    pump();
    CHECK(model.getStretches()[1].chosen == 0 && wizard::Model::tonicOf(model.getStretches()[1]) == 9);
    CHECK(model.getStretches()[0].chosen == 0 && wizard::Model::tonicOf(model.getStretches()[0]) == 7);
    keys.modeList(0)->setSelectedId(1, juce::sendNotificationSync); // Major again, each
    keys.modeList(1)->setSelectedId(1, juce::sendNotificationSync);
    keys.tonicList(0)->setSelectedId(5 + 1, juce::sendNotificationSync);
    pump();
    CHECK(model.getStretches()[0].mode == ScaleMode::Major && model.getStretches()[1].mode == ScaleMode::Major);
    CHECK(model.getStretches()[0].chosen == 5);
    CHECK(!chosen(keys.keyButton(0, 8, false)) && chosen(keys.keyButton(0, 5, false)));

    // The transport, the footer, the keyboard.
    keys.playButton().triggerClick();
    keys.addChangeButton().triggerClick();
    pump();
    CHECK(playStop == 1 && added == 1);
    CHECK(overlay.keyPressed(juce::KeyPress(juce::KeyPress::spaceKey)) && playStop == 2);
    CHECK(overlay.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)) && cancelled == 1);

    // The change of key taken away: one stretch, in the first one's key. The
    // row goes after the click has returned.
    keys.removeButton(1)->triggerClick();
    pump();
    CHECK(removed.size() == 1 && removed[0] == 1);
    CHECK(keys.rowCount() == 1 && model.getStretches().size() == 1);
    CHECK(model.getStretches()[0].endSeconds == 200.0 && model.getStretches()[0].chosen == 5);

    // No "Back" (the user, 2026-12-01): the project is made by now.
    keys.confirmButton().triggerClick();
    pump();
    CHECK(confirmed == 1);
    // The footer: "Add a change of key" and "Confirm", nothing else.
    for (auto* child : keys.getChildren())
        if (auto* button = dynamic_cast<juce::Button*>(child);
            button != nullptr && button->isVisible() &&
            button->getBounds().getCentreY() == keys.confirmButton().getBounds().getCentreY())
            CHECK(button == &keys.confirmButton() || button == &keys.addChangeButton());
}

// After the key: by hand, or - not on offer yet - by the wizard.
void theNextStep()
{
    wizard::Model model;
    model.existingProject = true;
    model.page = wizard::Page::nextStep;
    WizardOverlay overlay(model);
    overlay.setSize(1280, 800);
    overlay.setVisible(true);
    int byHand = 0;
    overlay.onManual = [&] { ++byHand; };
    overlay.refresh();
    CHECK(overlay.manualCard().isVisible() && overlay.manualCard().isEnabled());
    CHECK(overlay.autoCard().isVisible() && !overlay.autoCard().isEnabled());
    CHECK(!overlay.startButton().isVisible() && !overlay.keyPage().isVisible());
    overlay.manualCard().triggerClick();
    pump();
    CHECK(byHand == 1);
}

// 2026-12-07: from "Start" to the key, one bar on the analysing page (the
// app's own progress box no longer comes between the wizard's pages): the
// step said over it, how far the whole has come in it.
void theAnalysingBar()
{
    wizard::Model model;
    model.page = wizard::Page::analysing;
    WizardOverlay overlay(model);
    overlay.setSize(1280, 800);
    overlay.setVisible(true);
    overlay.refresh();
    const auto shot = [&] { return overlay.createComponentSnapshot(overlay.cardBounds(), true, 1.0f); };
    const auto differs = [](const juce::Image& x, const juce::Image& y) {
        for (int py = 0; py < x.getHeight(); ++py)
            for (int px = 0; px < x.getWidth(); ++px)
                if (x.getPixelAt(px, py) != y.getPixelAt(px, py))
                    return true;
        return false;
    };
    const auto none = shot(); // no bar yet: the words alone
    overlay.setProgress("Reading 1 / 4", 0.2);
    CHECK(overlay.progressTitle() == "Reading 1 / 4" && std::abs(overlay.progressShown() - 0.2) < 1e-9);
    const auto low = shot();
    overlay.setProgress("Reading 1 / 4", 0.8);
    const auto high = shot();
    CHECK(differs(none, low) && differs(low, high));
    overlay.setProgress("Key", 1.7);
    CHECK(overlay.progressShown() == 1.0);
    overlay.setProgress("Key", -0.5);
    CHECK(overlay.progressShown() < 0.0);
    std::printf("  the analysing bar: ok\n");
}

// The wizard's door on the left panel: open with or without a project.
void theDoorOnTheLeftPanel()
{
    MixerPanel panel;
    panel.setSize(210, panel.getPreferredHeight());
    int opened = 0;
    panel.onOpenWizard = [&] { ++opened; };
    CHECK(panel.wizardEntry().isVisible() && panel.wizardEntry().isEnabled());
    CHECK(panel.wizardEntry().getBottom() <= panel.getPreferredHeight());
    CHECK(panel.wizardEntry().getY() >= panel.addTrackButton().getBottom());
    // Under the tracks, however many there are.
    MixerPanel::State state;
    for (int i = 0; i < 5; ++i)
    {
        MixerPanel::Row row;
        row.id = "t" + juce::String(i);
        row.hasContent = true;
        state.rows.push_back(row);
    }
    panel.setState(state);
    panel.setSize(210, panel.getPreferredHeight());
    CHECK(panel.wizardEntry().getY() >= panel.addTrackButton().getBottom());
    CHECK(panel.addTrackButton().getY() >= panel.rowBounds("t4").getBottom());
    CHECK(panel.wizardEntry().getBottom() <= panel.getPreferredHeight());
    panel.wizardEntry().triggerClick();
    pump();
    CHECK(opened == 1);
}

// The welcome screen's backdrop (WelcomeBackdrop.h; the user, 2026-12-05):
// the flat card by default; four gradients to choose at the bottom; a name
// that is not one of them is the flat card; the picker says what is chosen.
void theWelcomeBackdrop()
{
    using namespace welcomebackdrop;
    CHECK(choices() == juce::StringArray({"plain", "indigo", "fuji", "harbor", "lowtide"}));
    CHECK(known("plain") == "plain" && known("fuji") == "fuji" && known("lowtide") == "lowtide");
    CHECK(known("") == "plain" && known("cedar") == "plain" && known("kyoto") == "plain");
    CHECK(lookOf("plain") == nullptr && lookOf("indigo") != nullptr && lookOf("cedar") == nullptr);
    for (const auto& name : choices())
        if (name != "plain")
        {
            const auto* look = lookOf(name);
            CHECK(look != nullptr && look->stops.size() == 5 && look->vertical && !look->darkText);
        }
    CHECK(lookOf("fuji")->bands > 0);

    setCurrent("plain");
    WelcomeOverlay welcome;
    welcome.setSize(1000, 700);
    CHECK(welcomebackdrop::chosen() == nullptr); // the flat card
    CHECK(welcome.backdropPicker().getChosen() == "plain");
    const int flatHeight = welcome.naturalCardSize().y;
    const auto flatRow = welcome.backdropPicker().getBounds();
    // The row sits inside the card, under the panel.
    CHECK(welcome.cardBounds().contains(welcome.backdropPicker().getBounds()));
    CHECK(welcome.backdropPicker().getY() >= welcome.recentPanelBounds().getBottom());

    // Picked by its sample: told, and in use.
    juce::String told;
    welcome.onBackdropChanged = [&](const juce::String& name) { told = name; };
    auto& picker = welcome.backdropPicker();
    const auto at = picker.swatchBounds(2).getCentre(); // Fuji morning
    picker.choose(picker.indexAt(at));
    CHECK(told == "fuji" && current() == "fuji" && picker.getChosen() == "fuji" && welcomebackdrop::chosen() == lookOf("fuji"));
    CHECK(welcome.naturalCardSize().y == flatHeight); // the card keeps its size
    // The same again: nothing said.
    told = {};
    picker.choose(picker.indexAt(at));
    CHECK(told.isEmpty());
    // Shown from the saved preference, without a word; an unknown one is flat.
    welcome.setBackdrop("harbor");
    CHECK(current() == "harbor" && picker.getChosen() == "harbor" && told.isEmpty());
    // The samples stay where they were (the user, 2026-12-05: they moved).
    CHECK(picker.getBounds() == flatRow);
    welcome.setBackdrop("cedar");
    CHECK(current() == "plain" && picker.getChosen() == "plain" && welcomebackdrop::chosen() == nullptr);
}

// Held down, a control on a frosted pane lifts (the user, 2026-12-05): 5 %
// larger, pulled toward the pointer by 6 points at most; let go, back from
// wherever it is; with Reduce Motion, still. Its pane follows where it is
// drawn.
void aHeldControlLifts()
{
    using wizardui::PressLift;
    PressLift::stillWanted() = [] { return false; };
    const juce::Rectangle<float> local(0, 0, 200, 60);
    CHECK(PressLift::pullToward(local.getCentre(), local).isOrigin());
    CHECK(PressLift::pullToward({200, 60}, local) == juce::Point<float>(6.0f, 1.8f)); // (100, 30) * 0.06
    CHECK(PressLift::pullToward({1000, -1000}, local) == juce::Point<float>(6.0f, -6.0f)); // at most 6

    juce::Component parent;
    parent.setSize(400, 200);
    wizardui::ChoiceCard card;
    parent.addAndMakeVisible(card);
    card.setBounds(100, 70, 200, 60);
    card.setGlass(true);
    // Not one of the welcome screen's: held, it stays (the wizard's cards).
    {
        static_cast<juce::Component&>(card).mouseDown(juce::MouseEvent(
            juce::Desktop::getInstance().getMainMouseSource(), {200, 30}, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &card,
            &card, juce::Time::getCurrentTime(), {200, 30}, juce::Time::getCurrentTime(), 1, false));
        for (int i = 0; i < 30; ++i)
            card.lift().advance(16.0);
        CHECK(card.lift().currentScale() == 1.0f);
        static_cast<juce::Component&>(card).mouseUp(juce::MouseEvent(
            juce::Desktop::getInstance().getMainMouseSource(), {500, 500}, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &card,
            &card, juce::Time::getCurrentTime(), {200, 30}, juce::Time::getCurrentTime(), 1, false));
    }
    card.setLiftOnPress(true);
    auto& lift = card.lift();
    const auto resting = wizardui::drawnBounds(card);
    lift.press({200, 60});
    for (int i = 0; i < 60; ++i)
        lift.advance(16.0);
    CHECK(std::abs(lift.currentScale() - 1.05f) < 0.001f);
    CHECK(lift.currentOffset().getDistanceFrom({6.0f, 1.8f}) < 0.05f);
    const auto lifted = wizardui::drawnBounds(card);
    CHECK(std::abs(lifted.getWidth() - 210.0f) < 0.2f && std::abs(lifted.getHeight() - 63.0f) < 0.2f);
    CHECK(std::abs(lifted.getCentreX() - (resting.getCentreX() + 6.0f)) < 0.1f);
    // Moved while held: follows.
    lift.drag({0, 0});
    for (int i = 0; i < 60; ++i)
        lift.advance(16.0);
    CHECK(lift.currentOffset().getDistanceFrom({-6.0f, -1.8f}) < 0.05f);
    // Dragged out of it, still held: back to rest, as its light goes out;
    // dragged back in: up again.
    lift.drag({-40, 30});
    for (int i = 0; i < 60; ++i)
        lift.advance(16.0);
    CHECK(lift.currentScale() == 1.0f && lift.currentOffset().isOrigin() && card.getTransform().isIdentity());
    lift.drag({150, 30});
    for (int i = 0; i < 60; ++i)
        lift.advance(16.0);
    CHECK(std::abs(lift.currentScale() - 1.05f) < 0.001f);
    // Let go half way up: from there, back to rest, and still.
    lift.release();
    lift.press({100, 30});
    lift.advance(16.0);
    const float midway = lift.currentScale();
    lift.release();
    lift.advance(16.0);
    CHECK(lift.currentScale() < midway); // turned at once, not after the rise
    for (int i = 0; i < 60; ++i)
        lift.advance(16.0);
    CHECK(lift.currentScale() == 1.0f && lift.currentOffset().isOrigin() && !lift.moving());
    CHECK(card.getTransform().isIdentity() && wizardui::drawnBounds(card) == resting);
    // Reduce Motion: held, it stays as it is.
    PressLift::stillWanted() = [] { return true; };
    lift.press({200, 60});
    lift.advance(16.0);
    CHECK(lift.currentScale() == 1.0f && card.getTransform().isIdentity());
    PressLift::stillWanted() = [] { return false; };
}

// A recent file's row lifts too when held (the user, 2026-12-05), 2 % (a
// wide row: 5 % would reach past the panel), on the flat card as on a
// backdrop.
void aRecentRowLifts()
{
    using wizardui::PressLift;
    PressLift::stillWanted() = [] { return false; };
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("pitchnet_lift_rows");
    folder.createDirectory();
    const auto take = folder.getChildFile("take.wav");
    take.replaceWithText("x");
    for (const char* backdrop : {"harbor", "plain"})
    {
        welcomebackdrop::setCurrent(backdrop);
        WelcomeOverlay welcome;
        welcome.setSize(1000, 720);
        welcome.setRecentFiles({take.getFullPathName()});
        CHECK(welcome.recentCount() == 1);
        auto& row = welcome.recentRow(0);
        const auto resting = wizardui::drawnBounds(row);
        const auto at = row.getLocalBounds().getCentre().toFloat();
        static_cast<juce::Component&>(row).mouseDown(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at, {}, 0.0f, 0.0f, 0.0f,
                                       0.0f, 0.0f, &row, &row, juce::Time::getCurrentTime(), at,
                                       juce::Time::getCurrentTime(), 1, false));
        for (int i = 0; i < 60; ++i)
            welcome.recentLift(0).advance(16.0);
        CHECK(std::abs(welcome.recentLift(0).currentScale() - 1.02f) < 0.001f); // on either
        CHECK(wizardui::drawnBounds(row) != resting);
        welcome.recentLift(0).release();
        for (int i = 0; i < 60; ++i)
            welcome.recentLift(0).advance(16.0);
        CHECK(wizardui::drawnBounds(row) == resting);
    }
    welcomebackdrop::setCurrent("plain");
    folder.deleteRecursively();
}

// On the flat card too, the welcome screen's controls lift when held (the
// user, 2026-12-05: the flat card had none of it).
void theFlatCardLifts()
{
    motion::stillWanted() = [] { return false; };
    welcomebackdrop::setCurrent("plain");
    WelcomeOverlay welcome;
    welcome.setSize(1000, 720);
    for (auto* button : {&welcome.freeCard(), &welcome.wizardCard(), &welcome.openButton()})
    {
        const auto resting = wizardui::drawnBounds(*button);
        const auto at = button->getLocalBounds().getCentre().toFloat();
        static_cast<juce::Component&>(*button).mouseDown(juce::MouseEvent(
            juce::Desktop::getInstance().getMainMouseSource(), at, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, button, button,
            juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1, false));
        auto* card = dynamic_cast<wizardui::ChoiceCard*>(button);
        auto* pill = dynamic_cast<wizardui::PillButton*>(button);
        auto& lift = card != nullptr ? card->lift() : pill->lift();
        for (int i = 0; i < 60; ++i)
            lift.advance(16.0);
        CHECK(std::abs(lift.currentScale() - 1.05f) < 0.001f && wizardui::drawnBounds(*button) != resting);
        lift.release();
        for (int i = 0; i < 60; ++i)
            lift.advance(16.0);
        CHECK(wizardui::drawnBounds(*button) == resting);
    }
}

// A change of backdrop is worked out on a thread of its own (the user,
// 2026-12-05: switching lagged): the first paint at once; after a change the
// picture there was stays until the new one is ready, then a repaint is asked.
void theBackdropWorkedOutAside()
{
    using namespace welcomebackdrop;
    motion::stillWanted() = [] { return false; };
    welcomebackdrop::Cache cache;
    int asked = 0, frames = 0;
    cache.onReady = [&] { ++asked; };
    cache.onFrameWanted = [&] { ++frames; };
    juce::Image canvas(juce::Image::ARGB, 200, 120, true);
    const juce::Rectangle<int> area(0, 0, 200, 120);
    const auto pixel = [&] { return canvas.getPixelAt(100, 2); };
    const auto paint = [&] {
        canvas.clear(canvas.getBounds());
        juce::Graphics g(canvas);
        return cache.draw(g, area, 10.0f);
    };

    // What is there at first is just there: at once, no fade.
    setCurrent("indigo");
    CHECK(paint());
    CHECK(!cache.busy() && !cache.fading() && asked == 0 && frames == 0);
    const auto indigoTop = pixel();
    // Another: worked out aside, the old one shown meanwhile.
    setCurrent("lowtide");
    CHECK(paint());
    CHECK(cache.busy() && pixel() == indigoTop);
    for (int i = 0; i < 100 && (cache.busy() || asked == 0); ++i)
        pump();
    CHECK(!cache.busy() && asked == 1);
    // Ready: it fades in over the old one (frames asked), then is all there.
    CHECK(paint());
    CHECK(cache.fading() && frames == 1 && pixel() == indigoTop); // the fade's first frame
    cache.advanceFade(Cache::kFadeMs * 0.5);
    CHECK(paint());
    const auto halfway = pixel();
    CHECK(halfway != indigoTop);
    cache.advanceFade(Cache::kFadeMs);
    CHECK(!cache.fading());
    CHECK(paint());
    const auto lowtideTop = pixel();
    CHECK(lowtideTop != indigoTop && lowtideTop != halfway);
    // The same again: nothing worked out, nothing faded.
    CHECK(paint());
    CHECK(!cache.busy() && !cache.fading() && asked == 1 && frames == 1);
    // The flat card: the last one fades out over it.
    setCurrent("plain");
    CHECK(!paint());
    CHECK(cache.fading() && frames == 2);
    cache.advanceFade(Cache::kFadeMs * 0.5);
    CHECK(!paint());
    CHECK(pixel().getAlpha() > 0 && pixel().getAlpha() < 255); // half gone
    cache.advanceFade(Cache::kFadeMs);
    CHECK(!paint());
    CHECK(!cache.fading() && pixel().getAlpha() == 0);
    // Reduce Motion: a shorter fade only.
    motion::stillWanted() = [] { return true; };
    setCurrent("lowtide");
    paint();
    for (int i = 0; i < 100 && cache.busy(); ++i)
        pump();
    paint();
    CHECK(cache.fading());
    cache.advanceFade(Cache::kStillFadeMs);
    CHECK(!cache.fading());
    motion::stillWanted() = [] { return false; };
    setCurrent("plain");
}

// Picked on the welcome screen itself (the user, 2026-12-05: the ring did
// not slide - the screen set the ring again, at once, as it changed the
// backdrop): the ring slides, and the new backdrop, once worked out, fades in.
void theRingSlidesOnTheScreen()
{
    motion::stillWanted() = [] { return false; };
    welcomebackdrop::setCurrent("indigo");
    WelcomeOverlay welcome;
    welcome.setSize(1000, 720);
    welcome.setBackdrop("indigo");
    juce::String told;
    welcome.onBackdropChanged = [&](const juce::String& name) { told = name; };
    welcome.createComponentSnapshot(welcome.getLocalBounds()); // its first paint
    auto& picker = welcome.backdropPicker();
    picker.choose(4);
    CHECK(told == "lowtide" && welcomebackdrop::current() == "lowtide");
    CHECK(picker.isSliding()); // not set again at once
    welcome.createComponentSnapshot(welcome.getLocalBounds()); // asks for it
    bool faded = false;
    for (int i = 0; i < 100 && !faded; ++i)
    {
        pump();
        welcome.createComponentSnapshot(welcome.getLocalBounds());
        faded = welcome.backdropFading();
    }
    CHECK(faded);
    welcomebackdrop::setCurrent("plain");
}

// The shared curve (motion.md): cubic-bezier(0.32, 0.72, 0, 1).
void theEasingCurve()
{
    CHECK(motion::ease(0.0f) == 0.0f && motion::ease(1.0f) == 1.0f);
    CHECK(motion::ease(-1.0f) == 0.0f && motion::ease(2.0f) == 1.0f);
    float last = 0.0f;
    for (int i = 1; i <= 100; ++i)
    {
        const float now = motion::ease(i / 100.0f);
        CHECK(now >= last);
        last = now;
    }
    // Quick away, a long soft landing: well past half by a third of the way.
    CHECK(motion::ease(1.0f / 3.0f) > 0.7f && motion::ease(0.5f) > 0.85f);
}

// The backdrop's ring slides to a sample pressed (the user, 2026-12-05):
// its leading edge first, so it stretches into a pill on the way, at most
// 15 % less tall; it ends round on the new sample; pressed on the way, it
// goes on from where it is; with Reduce Motion it is there at once.
void theRingSlides()
{
    using welcomebackdrop::Choice;
    motion::stillWanted() = [] { return false; };
    Choice picker;
    picker.setSize(picker.widthNeeded(), 26);
    picker.setChosen("plain");
    const auto ringAt = [&](int index) { return picker.swatchBounds(index).expanded(Choice::kRing); };
    CHECK(picker.ringBounds() == ringAt(0));
    picker.choose(3); // rightward
    CHECK(picker.isSliding() && picker.getChosen() == "harbor");
    picker.advance(Choice::kSlideMs * 0.4);
    auto ring = picker.ringBounds();
    const float base = ringAt(0).getWidth();
    CHECK(ring.getWidth() > base + 4.0f);           // stretched
    CHECK(ring.getRight() > ringAt(1).getRight());  // the leading edge well on
    CHECK(ring.getHeight() < base && ring.getHeight() >= base * (1.0f - Choice::kSqueeze) - 0.01f);
    // Pressed on the way, back leftward: from where it is.
    const auto midway = picker.ringBounds();
    picker.choose(1);
    picker.advance(16.0);
    ring = picker.ringBounds();
    CHECK(std::abs(ring.getRight() - midway.getRight()) < 12.0f); // no jump
    CHECK(ring.getX() < midway.getX());                            // the left edge leads now
    picker.advance(Choice::kSlideMs);
    CHECK(!picker.isSliding() && picker.ringBounds() == ringAt(1));
    // Reduce Motion: there at once.
    motion::stillWanted() = [] { return true; };
    picker.choose(4);
    CHECK(!picker.isSliding() && picker.ringBounds() == ringAt(4));
    motion::stillWanted() = [] { return false; };
}
} // namespace

// What the rows are is said under them from a drop on, as they are now (the
// user, 2026-12-01: a file chosen for a row took it away; kept, it was out
// of date): "Sorted" while as sorted, "Now" once changed, a file of
// another song wherever it is. What else is said goes over it. Until the
// next drop; an open project's page has none.
void theFilesNoteFollowsTheRows()
{
    auto model = wizard::Model::fresh();
    WizardOverlay overlay(model);
    overlay.setSize(1280, 800);
    overlay.setVisible(true);
    model.voices = {juce::File("/s/error - Lead vocal - Itsuki.wav"), juce::File("/s/error - 8vb Itsuki.wav"),
                    juce::File("/s/error - Lead vocal - rei.wav"), juce::File("/s/error - Harmo Rei.wav")};
    model.roles = {wizard::VoiceRole::lead, wizard::VoiceRole::dubbing, wizard::VoiceRole::lead,
                   wizard::VoiceRole::harmony};
    model.singers = {0, 0, 1, 1};
    model.singerNames = {"Itsuki", "Rei"};
    model.backing = juce::File("/s/error - Inst.wav");
    overlay.refresh();
    CHECK(overlay.shownMessage().isEmpty()); // nothing dropped yet
    // "Tidy track names (e.g. …)": the names the first two rows would take.
    CHECK(WizardOverlay::tidyTitle(model) ==
          TR("wizard.tidy_names").replace("{example}", "Lead_Itsuki" + TR("wizard.sep") + "8vb_Itsuki"));
    CHECK(overlay.tidyNamesSwitch().getTitle() == WizardOverlay::tidyTitle(model));
    CHECK(WizardOverlay::tidyTitle(wizard::Model::fresh()) == TR("wizard.tidy_names").replace("{example}", "Lead_rei"));
    overlay.setDropped({});
    const auto sortedNote = WizardOverlay::filesNote(model, true, {});
    CHECK(overlay.shownMessage() == sortedNote);
    CHECK(sortedNote.startsWith(TR("wizard.sorted").upToFirstOccurrenceOf("{", false, false)));
    CHECK(juce::StringArray::fromLines(sortedNote).size() == 2); // the summary, what to do
    // Another song's file chosen for Itsuki's lead: said so, and "Now".
    const auto other = juce::File(juce::String::fromUTF8("/s/少女レイ lead vocal.wav"));
    model.setVoice(0, other);
    overlay.refresh();
    const auto now = juce::StringArray::fromLines(overlay.shownMessage());
    CHECK(now.size() == 2 && now[0].startsWith(TR("wizard.sorted_now").upToFirstOccurrenceOf("{", false, false)));
    CHECK(now[1] == TR("wizard.other_song_placed")
                        .replace("{files}", other.getFileName())
                        .replace("{title}", "error"));
    // A row's role changed: the counts follow.
    model.setVoice(0, juce::File("/s/error - Lead vocal - Itsuki.wav"));
    CHECK(model.applyRowChoice(1, {wizard::Model::RowChoice::Kind::harmony}));
    overlay.refresh();
    const auto said = overlay.shownMessage();
    CHECK(said.contains(TR("wizard.sorted_harmonies").replace("{n}", "1")) &&
          !said.contains(TR("wizard.sorted_dubbings").replace("{n}", "1")));
    CHECK(!said.contains(TR("wizard.other_song_placed").upToFirstOccurrenceOf("{", false, false).trim() + "error"));
    // Back as sorted: "Sorted" again.
    CHECK(model.applyRowChoice(1, {wizard::Model::RowChoice::Kind::dubbing}));
    overlay.refresh();
    CHECK(overlay.shownMessage() == sortedNote);
    // Something else said goes over it.
    overlay.setMessage("same file");
    CHECK(overlay.shownMessage() == "same file\n" + sortedNote);
    overlay.setMessage({});
    // The files a drop left out, said while it is.
    const juce::File inst2("/s/error - Inst 2.wav");
    overlay.setDropped({inst2});
    CHECK(overlay.shownMessage().contains(TR("wizard.sorted_left_out").replace("{files}", "error - Inst 2.wav")));
    // ... chosen as the accompaniment after: not said left out (the user, 2026-12-01).
    const auto band = model.backing;
    model.chooseBacking(inst2);
    overlay.refresh();
    CHECK(!overlay.shownMessage().contains(TR("wizard.sorted_left_out").upToFirstOccurrenceOf("{", false, false)));
    model.chooseBacking(band);
    overlay.refresh();
    // Another drop on its way: nothing said of the rows.
    overlay.clearDropped();
    CHECK(overlay.shownMessage().isEmpty());
    overlay.setDropped({});
    model.existingProject = true;
    overlay.refresh();
    CHECK(overlay.shownMessage().isEmpty());
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    theWelcomeScreen();
    theAnalysingBar();
    theWelcomeBackdrop();
    theBackdropWorkedOutAside();
    theEasingCurve();
    theRingSlides();
    theRingSlidesOnTheScreen();
    aHeldControlLifts();
    aRecentRowLifts();
    theFlatCardLifts();
    theFilesNoteFollowsTheRows();
    theFilesOfANewProject();
    severalLeadsOnTheFilesPage();
    theFilesOfAnOpenProject();
    theReferenceTracksOnTheFilesPage();
    theScaleLevelByItsDot();
    theKeyCheck();
    theNextStep();
    theDoorOnTheLeftPanel();
    juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("pitchnet_wizard_tests")
        .deleteRecursively();
    std::printf("WizardOverlayTests: all passed\n");
    return 0;
}
