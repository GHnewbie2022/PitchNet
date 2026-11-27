// The welcome screen and the wizard's pages (spec section 15): they show the
// model they are given and say what the user did - through their own
// buttons, wired to the model as the App's window wires them
// (MainComponent_Wizard.cpp).
#include "../Source/UI/MixerPanel.h"
#include "../Source/UI/Wizard/WelcomeOverlay.h"
#include "../Source/UI/Wizard/WizardOverlay.h"
#include "TestAssert.h"

#include <cstdio>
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
    CHECK(sizes == std::vector<int>{200} && picker.getPercent() == 200);
}

// The files page of a new project: both files and the tick, then on.
void theFilesOfANewProject()
{
    auto model = wizard::Model::fresh();
    WizardOverlay overlay(model);
    overlay.setSize(1280, 800);
    overlay.setVisible(true);
    int started = 0, cancelled = 0, voiceAsked = 0, backingAsked = 0;
    overlay.onStart = [&] { ++started; };
    overlay.onCancel = [&] { ++cancelled; };
    overlay.onChooseVoice = [&](int index) { voiceAsked += index == 0 ? 1 : 100; };
    overlay.onChooseBacking = [&] { ++backingAsked; };
    // As the window does.
    overlay.onFileDropped = [&](const juce::File& file, int voice)
    {
        if (voice >= 0)
            model.setVoice(voice, file);
        else
            model.setBacking(file);
        overlay.refresh();
    };
    overlay.onAligned = [&](bool on)
    {
        model.aligned = on && model.hasBacking();
        overlay.refresh();
    };
    overlay.refresh();

    CHECK(overlay.chooseVoiceButton().isVisible() && overlay.chooseBackingButton().isVisible());
    CHECK(!overlay.startButton().isEnabled());
    CHECK(!overlay.alignedSwitch().isEnabled()); // nothing to be aligned yet
    overlay.chooseVoiceButton().triggerClick();
    overlay.chooseBackingButton().triggerClick();
    pump();
    CHECK(voiceAsked == 1 && backingAsked == 1);

    // Dropped on the accompaniment's row: the accompaniment, though the
    // voice's row is the first one empty.
    const auto voice = tempFile("voice.wav"), backing = tempFile("backing.wav"),
               other = tempFile("other.wav");
    CHECK(overlay.takeDroppedFile(backing, overlay.backingRowBounds().getCentre()));
    CHECK(model.backing == backing && model.voices[0] == juce::File{});
    // Dropped beside the rows: the first one empty.
    CHECK(overlay.takeDroppedFile(voice, overlay.cardBounds().getBottomLeft().translated(8, -8)));
    CHECK(model.voices[0] == voice);
    CHECK(!overlay.startButton().isEnabled()); // the tick is missing
    CHECK(overlay.alignedSwitch().isEnabled());

    overlay.alignedSwitch().triggerClick();
    pump();
    CHECK(model.aligned && overlay.startButton().isEnabled());
    overlay.startButton().triggerClick();
    pump();
    CHECK(started == 1);

    // Another accompaniment has not been said to be aligned.
    CHECK(overlay.takeDroppedFile(other, overlay.backingRowBounds().getCentre()));
    CHECK(model.backing == other && !model.aligned);
    CHECK(!overlay.startButton().isEnabled() && !overlay.alignedSwitch().getToggleState());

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

// Several leads (multi-lead plan, stage 8): − and ＋ ask for a count; a row
// each; more than kVoiceRowsShown scroll and the card grows no more; a file
// dropped on a lead's row is that lead's; an open project's leads are named.
void severalLeadsOnTheFilesPage()
{
    auto model = wizard::Model::fresh();
    WizardOverlay overlay(model);
    overlay.setSize(1280, 800);
    overlay.setVisible(true);
    std::vector<int> asked, chosen;
    // As the window wires it.
    overlay.onVoiceCount = [&](int count)
    {
        asked.push_back(count);
        model.setVoiceCount(count);
        overlay.refresh();
    };
    overlay.onChooseVoice = [&](int index) { chosen.push_back(index); };
    int dropped = -2;
    overlay.onFileDropped = [&](const juce::File& file, int voice)
    {
        dropped = voice;
        if (voice >= 0)
            model.setVoice(voice, file);
        else
            model.setBacking(file);
        overlay.refresh();
    };
    overlay.refresh();
    const int oneHigh = overlay.cardBounds().getHeight();
    CHECK(overlay.fewerVoicesButton().isVisible() && !overlay.fewerVoicesButton().isEnabled());
    CHECK(overlay.voiceRowBounds(1).isEmpty());
    overlay.moreVoicesButton().triggerClick();
    pump();
    CHECK(asked.size() == 1 && asked[0] == 2 && model.voiceCount() == 2);
    CHECK(!overlay.voiceRowBounds(1).isEmpty() && overlay.voiceRowBounds(1).getY() > overlay.voiceRowBounds(0).getY());
    CHECK(overlay.backingRowBounds().getY() >= overlay.voiceRowBounds(1).getBottom());
    CHECK(overlay.cardBounds().getHeight() > oneHigh && overlay.fewerVoicesButton().isEnabled());
    CHECK(overlay.chooseVoiceButton(1).isVisible());
    overlay.chooseVoiceButton(1).triggerClick();
    pump();
    CHECK(chosen.size() == 1 && chosen[0] == 1);
    // Dropped on lead 2's row: lead 2's, though lead 1 has none.
    CHECK(overlay.takeDroppedFile(tempFile("second.wav"), overlay.voiceRowBounds(1).getCentre()));
    CHECK(dropped == 1 && model.voices[1] == tempFile("second.wav") && model.voices[0] == juce::File{});
    // Beside the rows: the first lead with none.
    CHECK(overlay.takeDroppedFile(tempFile("first.wav"), overlay.cardBounds().getBottomLeft().translated(8, -8)));
    CHECK(dropped == 0 && model.voices[0] == tempFile("first.wav"));
    // Every lead has one: beside the rows is the accompaniment.
    CHECK(overlay.takeDroppedFile(tempFile("band.wav"), overlay.cardBounds().getBottomLeft().translated(8, -8)));
    CHECK(dropped == -1 && model.backing == tempFile("band.wav"));
    overlay.fewerVoicesButton().triggerClick();
    pump();
    CHECK(asked.back() == 1 && model.voiceCount() == 1 && overlay.cardBounds().getHeight() == oneHigh);

    // 6 rows, then 8: the card as high as for 6, a scroll bar, the last two
    // scrolled to.
    model.setVoiceCount(WizardOverlay::kVoiceRowsShown);
    overlay.refresh();
    const int sixHigh = overlay.cardBounds().getHeight();
    CHECK(!overlay.voiceScrollBar().isVisible());
    model.setVoiceCount(8);
    overlay.refresh();
    CHECK(overlay.cardBounds().getHeight() == sixHigh && overlay.voiceScrollBar().isVisible());
    CHECK(sixHigh <= 528); // the window's largest wizard card (kWizardCardSize)
    CHECK(overlay.voiceRowBounds(7).isEmpty() && !overlay.voiceRowBounds(5).isEmpty());
    overlay.scrollVoicesTo(10); // held to the leads
    CHECK(overlay.firstVoiceShown() == 2);
    CHECK(!overlay.voiceRowBounds(7).isEmpty() && overlay.voiceRowBounds(1).isEmpty());
    CHECK(overlay.voiceRowBounds(2).getY() == overlay.voicesBounds().getY());
    overlay.chooseVoiceButton(7).triggerClick();
    pump();
    CHECK(chosen.back() == 7);
    CHECK(overlay.takeDroppedFile(tempFile("eighth.wav"), overlay.voiceRowBounds(7).getCentre()));
    CHECK(dropped == 7 && model.voices[7] == tempFile("eighth.wav"));
    // The wheel over the list scrolls it.
    const auto at = overlay.voiceRowBounds(4).getCentre().toFloat();
    const juce::MouseEvent wheel(juce::Desktop::getInstance().getMainMouseSource(), at, {}, 1.0f, 0.0f, 0.0f, 0.0f,
                                 0.0f, &overlay, &overlay, juce::Time::getCurrentTime(), at,
                                 juce::Time::getCurrentTime(), 1, false);
    juce::MouseWheelDetails up{};
    up.deltaY = 0.5f;
    overlay.mouseWheelMove(wheel, up);
    CHECK(overlay.firstVoiceShown() == 1);
    // Fewer again: scrolled back within them.
    model.setVoiceCount(3);
    overlay.refresh();
    CHECK(overlay.firstVoiceShown() == 0 && !overlay.voiceScrollBar().isVisible());

    // Several files dropped at once (a new project): all of them said, to be
    // sorted; one: as before. The rows named by role, the name pressed to
    // change it.
    juce::Array<juce::File> manyDropped;
    overlay.onFilesDropped = [&](const juce::Array<juce::File>& files) { manyDropped = files; };
    model.setVoiceCount(2);
    overlay.refresh();
    CHECK(overlay.takeDroppedFiles({tempFile("a.wav"), tempFile("b.wav"), tempFile("c.wav")}, {}));
    CHECK(manyDropped.size() == 3);
    dropped = -2;
    CHECK(overlay.takeDroppedFiles({tempFile("one.wav")}, overlay.voiceRowBounds(1).getCentre()));
    CHECK(dropped == 1 && manyDropped.size() == 3);
    std::vector<int> toggled;
    overlay.onToggleRole = [&](int index)
    {
        toggled.push_back(index);
        model.toggleRole(index);
        overlay.refresh();
    };
    const auto label = overlay.voiceLabelBounds(1);
    CHECK(!label.isEmpty() && overlay.voiceRowBounds(1).contains(label));
    const juce::MouseEvent click(juce::Desktop::getInstance().getMainMouseSource(), label.getCentre().toFloat(), {},
                                 1.0f, 0, 0, 0, 0, &overlay, &overlay, juce::Time::getCurrentTime(),
                                 label.getCentre().toFloat(), juce::Time::getCurrentTime(), 1, false);
    overlay.mouseUp(click);
    CHECK(toggled == std::vector<int>{1} && model.roleOf(1) == wizard::VoiceRole::harmony);
    CHECK(model.numberInRole(0) == 1 && model.numberInRole(1) == 1); // lead 1, harmony 1
    overlay.mouseUp(click);
    CHECK(model.roleOf(1) == wizard::VoiceRole::lead && model.numberInRole(1) == 2);

    // An open project: its leads by name, no count, no "Choose…".
    wizard::Model open;
    open.existingProject = true;
    open.existingVoiceNames = {"Lead A", "Lead B"};
    WizardOverlay shown(open);
    shown.setSize(1280, 800);
    shown.setVisible(true);
    shown.refresh();
    CHECK(!shown.fewerVoicesButton().isVisible() && !shown.moreVoicesButton().isVisible());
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

    // The tick beside the buttons it lets go (the user, 2026-11-27).
    const auto tick = overlay.alignedSwitch().getBounds();
    CHECK(tick.getCentreY() == overlay.startButton().getBounds().getCentreY() ||
          std::abs(tick.getCentreY() - overlay.startButton().getBounds().getCentreY()) <= 1);
    CHECK(tick.getRight() < overlay.alignedTextBounds().getX() + 1 &&
          overlay.alignedTextBounds().getRight() < overlay.cancelButton().getX());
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
    int confirmed = 0, back = 0, playStop = 0, added = 0, cancelled = 0;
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
    keys.onBack = [&] { ++back; };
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

    // The mode from the list is that stretch's alone: the same seven notes
    // from another tonic. The second stretch's D major's are B minor's; the
    // first stays F major.
    modes.clear();
    keys.modeList(1)->setSelectedId(2, juce::sendNotificationSync); // Minor
    pump();
    CHECK(modes.size() == 1 && modes[0] == std::make_pair(1, ScaleMode::Minor));
    CHECK(model.getStretches()[1].mode == ScaleMode::Minor && model.getStretches()[0].mode == ScaleMode::Major);
    CHECK(model.getStretches()[1].chosen == 2 && keys.tonicList(1)->getSelectedId() == 11 + 1);
    CHECK(keys.keyButton(1, 2, false)->getTitle() == juce::String("B ") + wizardui::modeName(ScaleMode::Minor));
    CHECK(keys.modeList(1)->getText() == wizardui::modeName(ScaleMode::Minor));
    CHECK(model.getStretches()[0].chosen == 5 && keys.tonicList(0)->getSelectedId() == 5 + 1);
    CHECK(keys.modeList(0)->getText() == wizardui::modeName(ScaleMode::Major));
    CHECK(keys.keyButton(0, 8, false)->getTitle() == juce::String("G# ") + wizardui::modeName(ScaleMode::Major));
    // The first in mixolydian: F major's notes are C mixolydian. The second is still B minor.
    int mixolydian = 0;
    for (size_t i = 0; i < wizardui::modes().size(); ++i)
        if (wizardui::modes()[i].first == ScaleMode::Mixolydian)
            mixolydian = static_cast<int>(i) + 1;
    keys.modeList(0)->setSelectedId(mixolydian, juce::sendNotificationSync);
    pump();
    CHECK(modes.size() == 2 && modes[1] == std::make_pair(0, ScaleMode::Mixolydian));
    CHECK(model.getStretches()[0].mode == ScaleMode::Mixolydian && model.getStretches()[0].chosen == 5);
    CHECK(keys.tonicList(0)->getSelectedId() == 0 + 1);
    CHECK(keys.modeList(0)->getText() == wizardui::modeName(ScaleMode::Mixolydian));
    CHECK(model.getStretches()[1].mode == ScaleMode::Minor && keys.tonicList(1)->getSelectedId() == 11 + 1);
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
    CHECK(!chosen(keys.keyButton(0, 8, false)) && !chosen(keys.keyButton(0, 1, false)));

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

    keys.backButton().triggerClick();
    keys.confirmButton().triggerClick();
    pump();
    CHECK(back == 1 && confirmed == 1);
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

// The wizard's door on the left panel: open with or without a project.
void theDoorOnTheLeftPanel()
{
    MixerPanel panel;
    panel.setSize(210, panel.getPreferredHeight());
    int opened = 0;
    panel.onOpenWizard = [&] { ++opened; };
    CHECK(panel.wizardEntry().isVisible() && panel.wizardEntry().isEnabled());
    CHECK(panel.wizardEntry().getBottom() <= panel.getPreferredHeight());
    CHECK(panel.wizardEntry().getY() >= panel.addReferenceButton().getBottom());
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
    CHECK(panel.wizardEntry().getY() >= panel.addReferenceButton().getBottom());
    CHECK(panel.addReferenceButton().getY() >= panel.rowBounds("t4").getBottom());
    CHECK(panel.wizardEntry().getBottom() <= panel.getPreferredHeight());
    panel.wizardEntry().triggerClick();
    pump();
    CHECK(opened == 1);
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    theWelcomeScreen();
    theFilesOfANewProject();
    severalLeadsOnTheFilesPage();
    theFilesOfAnOpenProject();
    theReferenceTracksOnTheFilesPage();
    theKeyCheck();
    theNextStep();
    theDoorOnTheLeftPanel();
    juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("pitchnet_wizard_tests")
        .deleteRecursively();
    std::printf("WizardOverlayTests: all passed\n");
    return 0;
}
