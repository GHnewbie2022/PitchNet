// The standalone's left panel (spec section 15, the track list): it shows
// the rows it is given and says what the user did - through its own
// buttons, faders and mouse calls, and the file-drop calls JUCE makes, as
// the App's window wires them.
#include <algorithm>
#include "../Source/UI/MixerPanel.h"
#include "../Source/UI/Workspace/WorkspaceComponent.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
void pump() { juce::MessageManager::getInstance()->runDispatchLoopUntil(50); }

juce::MouseEvent mouse(juce::Component& on, juce::Point<int> point, int clicks = 1,
                       int modifiers = juce::ModifierKeys::leftButtonModifier)
{
    const auto p = point.toFloat();
    return {juce::Desktop::getInstance().getMainMouseSource(), p, juce::ModifierKeys(modifiers), 1.0f, 0, 0, 0, 0,
            &on, &on, juce::Time::getCurrentTime(), p, juce::Time::getCurrentTime(), clicks, false};
}

// A press and release on a row, as the window gets them.
void click(juce::Component& row, juce::Point<int> point, int clicks = 1)
{
    row.mouseDown(mouse(row, point, clicks));
    row.mouseUp(mouse(row, point, clicks));
    if (clicks == 2)
        row.mouseDoubleClick(mouse(row, point, clicks));
}

MixerPanel::Row row(const juce::String& id, const juce::String& name, bool editable = false)
{
    MixerPanel::Row r;
    r.id = id;
    r.name = name;
    r.fileName = name + ".wav";
    r.editable = editable;
    r.hasContent = true;
    r.gainDb = editable ? 0.0f : -6.0f;
    r.colour = editable ? 1 : 2;
    return r;
}

MixerPanel::State threeTracks()
{
    MixerPanel::State state;
    state.rows = {row("v", "voice", true), row("a", "backing"), row("b", "demo")};
    state.selectedId = "v";
    return state;
}

// Everything the panel says, noted in order.
struct Heard
{
    std::vector<juce::String> said;
    juce::StringArray dropped;
    MixerPanel::DropPlace place;
    int heights = 0;

    explicit Heard(MixerPanel& panel)
    {
        panel.onSelect = [this](const juce::String& id) { said.push_back("select " + id); };
        panel.onAddTrack = [this] { said.push_back("add"); };
        panel.onShowNotesChanged = [this](const juce::String& id, bool on)
        { said.push_back("notes " + id + (on ? " on" : " off")); };
        panel.onRemoveTrack = [this](const juce::String& id) { said.push_back("remove " + id); };
        panel.onRename = [this](const juce::String& id, const juce::String& name)
        { said.push_back("rename " + id + " " + name); };
        panel.onGainChanged = [this](const juce::String& id, float dB)
        { said.push_back("gain " + id + " " + juce::String(dB, 1)); };
        panel.onMuteChanged = [this](const juce::String& id, bool on)
        { said.push_back("mute " + id + (on ? " on" : " off")); };
        panel.onSoloChanged = [this](const juce::String& id, bool on)
        { said.push_back("solo " + id + (on ? " on" : " off")); };
        panel.onChooseFile = [this](const juce::String& id) { said.push_back("choose " + id); };
        panel.onLocateFile = [this](const juce::String& id) { said.push_back("locate " + id); };
        panel.onOpenWizard = [this] { said.push_back("wizard"); };
        panel.onFilesDropped = [this](const juce::StringArray& files, const MixerPanel::DropPlace& where)
        {
            dropped = files;
            place = where;
            said.push_back(where.onRow ? "drop on " + where.rowId : juce::String("drop to add"));
        };
        panel.onPreferredHeightChanged = [this] { ++heights; };
    }

    bool only(const juce::String& what)
    {
        const bool ok = said.size() == 1 && said[0] == what;
        if (!ok)
            for (const auto& s : said)
                std::printf("  said: %s\n", s.toRawUTF8());
        said.clear();
        return ok;
    }
};

// 1. What it shows: one row a track, by what the track is.
void whatItShows()
{
    MixerPanel panel;
    Heard heard(panel);
    panel.setSize(210, 600);
    // Nothing given: the row that adds, and the way into the wizard.
    CHECK(panel.rowCount() == 0);
    const int bare = panel.getPreferredHeight();
    CHECK(panel.addTrackButton().isVisible() && panel.wizardEntry().isVisible());
    CHECK(panel.addTrackButton().getBottom() < panel.wizardEntry().getY());

    // Nothing open: the track that is tuned is an empty place for a recording.
    MixerPanel::State state;
    MixerPanel::Row empty;
    empty.id = "v";
    empty.editable = true;
    state.rows = {empty};
    state.selectedId = "v";
    panel.setState(state);
    CHECK(panel.rowCount() == 1 && heard.heights == 1);
    CHECK(panel.fader("v") == nullptr && panel.muteButton("v") == nullptr && panel.soloButton("v") == nullptr);
    CHECK(!panel.canRemove("v")); // the track that is tuned stays
    CHECK(MixerPanel::shownName(empty, 1) == TR("mixer.track_n").replace("{n}", "1"));
    const int one = panel.getPreferredHeight();
    CHECK(one > bare);

    // Three tracks: each its fader at its level, its M and S, and - but for the first - its ×.
    state = threeTracks();
    state.rows[1].gainDb = -9.5f;
    state.rows[2].muted = true;
    state.rows[2].heard = false;
    panel.setState(state);
    CHECK(panel.rowCount() == 3 && heard.heights == 2);
    CHECK(panel.getPreferredHeight() - one == 2 * (one - bare)); // every row as tall as the next
    CHECK(panel.fader("v")->getValue() == 0.0 && panel.fader("a")->getValue() == -9.5);
    CHECK(panel.fader("v")->isEnabled() && panel.muteButton("a")->isEnabled() && panel.soloButton("a")->isEnabled());
    CHECK(panel.muteButton("b")->getToggleState() && !panel.muteButton("a")->getToggleState());
    CHECK(!panel.canRemove("v") && panel.canRemove("a"));
    CHECK(panel.locateButton("a") == nullptr);
    // In the order given, one under the other; the row that adds under them.
    CHECK(panel.rowBounds("v").getBottom() < panel.rowBounds("a").getY());
    CHECK(panel.rowBounds("a").getBottom() < panel.rowBounds("b").getY());
    CHECK(panel.rowBounds("b").getBottom() < panel.addTrackButton().getY());
    // Cmd+click (or a double click) puts a fader back to 0 dB, any track's.
    CHECK(panel.fader("v")->getDoubleClickReturnValue() == 0.0);
    CHECK(panel.fader("a")->getDoubleClickReturnValue() == 0.0);
    {
        auto* fader = panel.fader("a");
        const auto at = fader->getLocalBounds().getCentre().toFloat().translated(-30.0f, 0.0f);
        const auto mods = juce::ModifierKeys(juce::ModifierKeys::commandModifier | juce::ModifierKeys::leftButtonModifier);
        const juce::MouseEvent click(juce::Desktop::getInstance().getMainMouseSource(), at, mods, 1.0f, 0, 0, 0, 0,
                                     fader, fader, juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1,
                                     false);
        heard.said.clear();
        fader->mouseDown(click);
        fader->mouseUp(click.withNewPosition(at));
        pump();
        CHECK(fader->getValue() == 0.0);
        CHECK(heard.only("gain a 0.0"));
        panel.setState(state); // back as the session has it
    }
    // The same rows given again: nothing is said of the height.
    panel.setState(state);
    CHECK(heard.heights == 2);

    // Its file not found: no fader, M and S off, and "Locate…". Being read: neither.
    state.rows[1].status = MixerPanel::Status::missing;
    state.rows[2].status = MixerPanel::Status::loading;
    panel.setState(state);
    CHECK(panel.fader("a") == nullptr && panel.locateButton("a") != nullptr);
    CHECK(!panel.muteButton("a")->isEnabled() && !panel.soloButton("a")->isEnabled());
    CHECK(panel.fader("b") == nullptr && panel.locateButton("b") == nullptr && !panel.muteButton("b")->isEnabled());
    CHECK(panel.canRemove("a")); // it can still be taken away

    // A reference track with no file yet: a place for one, named by where it is.
    MixerPanel::Row place;
    place.id = "e";
    state = threeTracks();
    state.rows.push_back(place);
    panel.setState(state);
    CHECK(panel.rowCount() == 4 && panel.fader("e") == nullptr && panel.muteButton("e") == nullptr);
    CHECK(panel.canRemove("e"));
    CHECK(MixerPanel::shownName(place, 4) == TR("mixer.track_n").replace("{n}", "4"));

    // Twelve: twelve rows, and the panel asks for the height of them all.
    state.rows.clear();
    for (int i = 0; i < 12; ++i)
        state.rows.push_back(row("t" + juce::String(i), "track " + juce::String(i), i == 0));
    panel.setState(state);
    CHECK(panel.rowCount() == 12 && panel.getPreferredHeight() == bare + 12 * (one - bare));
    CHECK(heard.said.empty()); // being given a state says nothing back but the height

    CHECK(MixerPanel::levelText(-6.0f) == "-6.0 dB");
    CHECK(MixerPanel::levelText(0.0f) == "0.0 dB");
    CHECK(MixerPanel::levelText(-60.0f).startsWith("-") && !MixerPanel::levelText(-60.0f).contains("60"));
    CHECK(MixerPanel::colourFor(1) != MixerPanel::colourFor(2));
    CHECK(MixerPanel::colourFor(99) == MixerPanel::colourFor(MixerPanel::kColourCount));
}

// 2. What it says: a row pressed, the faders, M and S, ×, the row that adds, the wizard.
void whatItSays()
{
    MixerPanel panel;
    Heard heard(panel);
    panel.setSize(210, 600);
    panel.setState(threeTracks());
    heard.said.clear();

    // A row pressed is selected - on its name or anywhere on it that is not a control.
    auto* second = panel.rowComponent("a");
    CHECK(second != nullptr);
    click(*second, panel.nameBounds("a").getCentre());
    CHECK(heard.only("select a"));
    click(*second, {second->getWidth() - 4, second->getHeight() - 3});
    CHECK(heard.only("select a"));
    // Released off the row, or after a drag: nothing.
    second->mouseDown(mouse(*second, {20, 10}));
    second->mouseUp(mouse(*second, {20, -30}));
    CHECK(heard.said.empty());

    // The faders, in half dB steps, between -60 and +12.
    panel.fader("v")->setValue(-7.26, juce::sendNotificationSync);
    CHECK(heard.only("gain v -7.5"));
    panel.fader("a")->setValue(-100.0, juce::sendNotificationSync);
    CHECK(heard.only("gain a -60.0"));
    panel.fader("a")->setValue(40.0, juce::sendNotificationSync);
    CHECK(heard.only("gain a 12.0"));
    CHECK(panel.getState().rows[1].gainDb == -6.0f); // the state is the window's to give

    // M and S.
    panel.muteButton("b")->triggerClick();
    pump();
    CHECK(heard.only("mute b on"));
    panel.muteButton("b")->triggerClick();
    pump();
    CHECK(heard.only("mute b off"));
    panel.soloButton("v")->triggerClick();
    pump();
    CHECK(heard.only("solo v on"));

    // Taking a track away (from the row's menu), the row that adds, the way into the wizard.
    panel.removeTrack("b"); // the row's menu (no × on the row)
    panel.addTrackButton().triggerClick();
    panel.wizardEntry().triggerClick();
    pump();
    CHECK(heard.said.size() == 3 && heard.said[0] == "remove b" && heard.said[1] == "add" &&
          heard.said[2] == "wizard");
    heard.said.clear();

    // "Locate…" on a track whose file was not found.
    auto state = threeTracks();
    state.rows[1].status = MixerPanel::Status::missing;
    panel.setState(state);
    panel.locateButton("a")->triggerClick();
    pump();
    CHECK(heard.only("locate a"));

    // An empty row pressed: selected, and a file is asked for it.
    MixerPanel::Row place;
    place.id = "e";
    state = threeTracks();
    state.rows.push_back(place);
    panel.setState(state);
    click(*panel.rowComponent("e"), {40, 20});
    CHECK(heard.said.size() == 2 && heard.said[0] == "select e" && heard.said[1] == "choose e");
    heard.said.clear();
    // ...the empty track that is tuned too.
    MixerPanel::State nothingOpen;
    MixerPanel::Row voice;
    voice.id = "v";
    voice.editable = true;
    nothingOpen.rows = {voice};
    panel.setState(nothingOpen);
    click(*panel.rowComponent("v"), {40, 20});
    CHECK(heard.said.size() == 2 && heard.said[1] == "choose v");
}

// 3. A name is changed by a double click on it.
void aNameChanged()
{
    MixerPanel panel;
    Heard heard(panel);
    panel.setSize(210, 600);
    panel.setState(threeTracks());
    auto* second = panel.rowComponent("a");
    CHECK(panel.renameEditor("a") == nullptr);

    // Outside the name: no editor.
    click(*second, {second->getWidth() - 4, second->getHeight() - 3}, 2);
    CHECK(panel.renameEditor("a") == nullptr);

    click(*second, panel.nameBounds("a").getCentre(), 2);
    auto* editor = panel.renameEditor("a");
    CHECK(editor != nullptr && editor->getText() == "backing");
    heard.said.clear();
    editor->setText("  Band  ", false);
    editor->onReturnKey();
    CHECK(panel.renameEditor("a") == nullptr);
    CHECK(heard.only("rename a Band"));

    // Escape, an empty name, the same name: nothing is said.
    click(*second, panel.nameBounds("a").getCentre(), 2);
    heard.said.clear(); // the press selected the row
    panel.renameEditor("a")->setText("other", false);
    panel.renameEditor("a")->onEscapeKey();
    CHECK(panel.renameEditor("a") == nullptr && heard.said.empty());
    click(*second, panel.nameBounds("a").getCentre(), 2);
    panel.renameEditor("a")->setText("   ", false);
    panel.renameEditor("a")->onReturnKey();
    click(*second, panel.nameBounds("a").getCentre(), 2);
    panel.renameEditor("a")->onReturnKey();
    for (auto& s : heard.said)
        CHECK(!s.startsWith("rename"));

    // An empty row has no name of its own to change.
    MixerPanel::Row place;
    place.id = "e";
    auto state = threeTracks();
    state.rows.push_back(place);
    panel.setState(state);
    panel.rowComponent("e")->mouseDoubleClick(mouse(*panel.rowComponent("e"), {40, 14}, 2));
    CHECK(panel.renameEditor("e") == nullptr);
}

// 4. Files dragged over the panel and dropped on it: the calls JUCE makes.
void filesDropped()
{
    MixerPanel panel;
    Heard heard(panel);
    panel.setSize(210, 600);
    panel.setState(threeTracks());
    heard.said.clear();

    // What it takes: audio, a track file, a session file.
    CHECK(panel.isInterestedInFileDrag({"/tmp/song.wav"}));
    CHECK(panel.isInterestedInFileDrag({"/tmp/notes.txt", "/tmp/Song.FLAC"}));
    CHECK(panel.isInterestedInFileDrag({"/tmp/song.pitchnet"}) && panel.isInterestedInFileDrag({"/tmp/a.pitchnetproj"}));
    CHECK(!panel.isInterestedInFileDrag({"/tmp/notes.txt"}) && !panel.isInterestedInFileDrag({}));

    const juce::StringArray one{"/tmp/song.wav"};
    const auto onA = panel.rowBounds("a").getCentre();
    const auto onAdd = panel.addTrackButton().getBounds().getCentre();
    const int below = panel.wizardEntry().getBottom() + 40;

    // Held over a row, that row is lit; over anything else, the row that adds.
    panel.fileDragEnter(one, onA.x, onA.y);
    CHECK(panel.dropHighlight() == "a");
    panel.fileDragMove(one, onAdd.x, onAdd.y);
    CHECK(panel.dropHighlight() == "+");
    panel.fileDragMove(one, 30, below);
    CHECK(panel.dropHighlight() == "+");
    panel.fileDragMove(one, 5, panel.rowBounds("v").getY() + 2);
    CHECK(panel.dropHighlight() == "v");
    panel.fileDragExit(one);
    CHECK(panel.dropHighlight().isEmpty() && heard.said.empty());

    // Dropped on a row: that row. On the row that adds, or the room around the rows: a new track.
    panel.fileDragEnter(one, onA.x, onA.y);
    panel.filesDropped(one, onA.x, onA.y);
    CHECK(heard.only("drop on a") && heard.dropped == one && panel.dropHighlight().isEmpty());
    const juce::StringArray three{"/tmp/1.wav", "/tmp/2.wav", "/tmp/3.wav"};
    panel.filesDropped(three, onAdd.x, onAdd.y);
    CHECK(heard.only("drop to add") && heard.dropped.size() == 3);
    panel.filesDropped(one, 30, below);
    CHECK(heard.only("drop to add"));
    // Between two rows is not on a row.
    panel.filesDropped(one, 30, panel.rowBounds("a").getBottom() + 2);
    CHECK(heard.only("drop to add"));
    panel.filesDropped({}, onA.x, onA.y);
    CHECK(heard.said.empty());

    // The row lit is gone with its track.
    panel.fileDragEnter(one, onA.x, onA.y);
    auto state = threeTracks();
    state.rows.erase(state.rows.begin() + 1);
    panel.setState(state);
    CHECK(panel.dropHighlight().isEmpty());
}
} // namespace

namespace
{
// 6. Several leads (multi-lead plan, stage 7): the one being edited and the
// others; a × on each while there are two; the faint notes' switch on a lead
// put aside; "+ Lead" and "+ Reference" side by side, each saying its own.
void severalLeads()
{
    MixerPanel panel;
    panel.setSize(250, 600);
    Heard heard(panel);
    MixerPanel::State state;
    MixerPanel::Row a, b, band;
    a.id = "a";
    a.editable = true;
    a.hasContent = true;
    a.editing = true;
    a.removable = true;
    b = a;
    b.id = "b";
    b.editing = false;
    b.notesToggle = true;
    b.showNotes = true;
    band.id = "r";
    band.hasContent = true;
    state.rows = {a, b, band};
    state.selectedId = "a";
    panel.setState(state);
    CHECK(panel.canRemove("a") && panel.canRemove("b"));
    // Only the lead being edited has a tag ("Editing"): the other's name has
    // that room. No × on any row (the menu takes a track away).
    b.notesToggle = false;
    state.rows = {a, b, band};
    panel.setState(state);
    CHECK(panel.nameBounds("b").getWidth() > panel.nameBounds("a").getWidth());
    for (auto* id : {"a", "b", "r"})
        for (auto* child : panel.rowComponent(id)->getChildren())
            CHECK(!(child->isVisible() && child->getName() == "remove"));
    b.notesToggle = true;
    state.rows = {a, b, band};
    panel.setState(state);
    CHECK(panel.notesButton("a") == nullptr && panel.notesButton("b") != nullptr);
    // ♪ lit in its track's colour (the user, 2026-11-29: all light blue
    // said nothing); another colour, another light.
    {
        const auto litWith = [&](int colour) {
            b.colour = colour;
            state.rows = {a, b, band};
            panel.setState(state);
            auto* button = panel.notesButton("b");
            const auto image = button->createComponentSnapshot(button->getLocalBounds(), true, 1.0f);
            return image.getPixelAt(3, image.getHeight() / 2); // beside the ♪, inside the corners
        };
        CHECK(litWith(3) == MixerPanel::colourFor(3));
        CHECK(litWith(9) == MixerPanel::colourFor(9));
    }
    // Each track's recording: a wave beside the name, the full path on hover
    // (the user, 2026-11-30); none on a row with nothing in it; a press on it
    // is the row's.
    {
        b.sourcePath = "/Songs/error/error - Lead vocal - rei.wav";
        band.sourcePath = "/Songs/error/error - Inst.wav";
        state.rows = {a, b, band};
        panel.setState(state);
        auto* mark = panel.sourceMark("b");
        CHECK(mark != nullptr && panel.sourceMark("a") == nullptr); // a: no path given
        auto* tip = dynamic_cast<juce::SettableTooltipClient*>(mark);
        CHECK(tip != nullptr && tip->getTooltip() == b.sourcePath);
        CHECK(panel.sourceMark("r") != nullptr);
        const auto markInRow = mark->getBoundsInParent();
        CHECK(!markInRow.intersects(panel.nameBounds("b")) && markInRow.getRight() <= panel.notesButton("b")->getX());
        CHECK(mark->getWidth() >= 12 && mark->getHeight() >= 12);
        auto missing = b;
        missing.status = MixerPanel::Status::missing;
        state.rows = {a, missing, band};
        panel.setState(state);
        tip = dynamic_cast<juce::SettableTooltipClient*>(panel.sourceMark("b"));
        CHECK(tip != nullptr && tip->getTooltip().startsWith(b.sourcePath) && tip->getTooltip().contains("\n"));
        auto empty = band;
        empty.hasContent = false;
        state.rows = {a, b, empty};
        panel.setState(state);
        CHECK(panel.sourceMark("r") == nullptr);
        state.rows = {a, b, band};
        panel.setState(state);
        heard.said.clear();
        auto* onRow = panel.sourceMark("b");
        const auto centre = onRow->getLocalBounds().getCentre();
        onRow->mouseDown(mouse(*onRow, centre));
        onRow->mouseUp(mouse(*onRow, centre));
        pump();
        CHECK(heard.said.size() == 1 && heard.said[0] == "select b");
        heard.said.clear();
    }
    // Each row's kind at its left, before the name (the user, 2026-11-30):
    // a microphone for a vocal track, piano keys for a reference track;
    // empty rows too. A press on it is the row's.
    {
        CHECK(panel.kindMark("a") != nullptr && panel.kindMark("r") != nullptr);
        CHECK(panel.showsVocalMark("a") && !panel.showsVocalMark("r"));
        auto* vocal = dynamic_cast<juce::SettableTooltipClient*>(panel.kindMark("a"));
        auto* band = dynamic_cast<juce::SettableTooltipClient*>(panel.kindMark("r"));
        CHECK(vocal != nullptr && vocal->getTooltip() == TR("mixer.add_lead"));
        CHECK(band != nullptr && band->getTooltip() == TR("mixer.add_reference"));
        const auto mark = panel.kindMark("a")->getBoundsInParent();
        CHECK(mark.getX() >= 12 && mark.getRight() <= panel.nameBounds("a").getX());
        CHECK(panel.kindMark("a")->isVisible() && mark.getWidth() >= 16);
        heard.said.clear();
        auto* onMark = panel.kindMark("b");
        const auto centre = onMark->getLocalBounds().getCentre();
        onMark->mouseDown(mouse(*onMark, centre));
        onMark->mouseUp(mouse(*onMark, centre));
        pump();
        CHECK(heard.said.size() == 1 && heard.said[0] == "select b");
        heard.said.clear();
    }
    // A lead being read in says so, not "drop a recording here" (the user,
    // 2026-11-30); a press on it chooses nothing meanwhile.
    {
        MixerPanel::Row waiting;
        waiting.id = "w";
        waiting.editable = true;
        CHECK(MixerPanel::emptyHint(waiting) == TR("mixer.empty_voice"));
        waiting.status = MixerPanel::Status::loading;
        waiting.analysing = true;
        CHECK(MixerPanel::emptyHint(waiting) == TR("mixer.analysing"));
        waiting.analysing = false;
        CHECK(MixerPanel::emptyHint(waiting) == TR("mixer.loading"));
        waiting.analysing = true;
        state.rows = {a, b, band, waiting};
        panel.setState(state);
        heard.said.clear();
        auto* row = panel.rowComponent("w");
        const auto at = row->getLocalBounds().getCentre();
        row->mouseDown(mouse(*row, at));
        row->mouseUp(mouse(*row, at));
        pump();
        CHECK(std::none_of(heard.said.begin(), heard.said.end(), [](const juce::String& w) { return w.startsWith("choose"); }));
        state.rows = {a, b, band};
        panel.setState(state);
        heard.said.clear();
    }
    panel.notesButton("b")->triggerClick();
    panel.addTrackButton().triggerClick();
    pump();
    CHECK(heard.said.size() == 2 && heard.said[0] == "notes b off" && heard.said[1] == "add");
    heard.said.clear();
    // One "+ Add track", as wide as the rows, under them (the user,
    // 2026-11-29: not "+ Lead" and "+ Reference" side by side): files held
    // over it light it; dropped there, they are given to add, whatever they are.
    CHECK(panel.addTrackButton().getX() == 0 && panel.addTrackButton().getWidth() == panel.getWidth());
    CHECK(panel.rowBounds("r").getBottom() < panel.addTrackButton().getY());
    CHECK(panel.addTrackButton().getTitle() == TR("mixer.add_track"));
    const auto onAddTrack = panel.addTrackButton().getBounds().getCentre();
    panel.fileDragMove({"/tmp/song.wav"}, onAddTrack.x, onAddTrack.y);
    CHECK(panel.dropHighlight() == "+");
    panel.filesDropped({"/tmp/song.wav", "/tmp/two.wav", "/tmp/lead.pitchnet"}, onAddTrack.x, onAddTrack.y);
    CHECK(heard.only("drop to add") && !heard.place.onRow && heard.dropped.size() == 3);
    // One lead left: the menu does not offer to take it away.
    a.removable = false;
    state.rows = {a, band};
    panel.setState(state);
    CHECK(!panel.canRemove("a") && panel.canRemove("r"));
}

// 6. Colours (the user, 2026-11-28): the strip at a row's left edge pressed,
// sixteen to choose from, the one it has ringed; a swatch pressed is said.
// The accompaniment first in the list, whatever the order given, and not
// counted in "Track N".
void coloursAndTheAccompaniment()
{
    MixerPanel panel;
    panel.setSize(210, 600);
    std::vector<std::pair<juce::String, int>> chosen;
    panel.onColourChanged = [&](const juce::String& id, int colour) { chosen.push_back({id, colour}); };
    std::unique_ptr<MixerPanel::ColourGrid> shown;
    juce::Rectangle<int> shownBy;
    panel.showColours = [&](std::unique_ptr<MixerPanel::ColourGrid> grid, juce::Rectangle<int> area)
    {
        shown = std::move(grid);
        shownBy = area;
    };
    int selected = 0;
    panel.onSelect = [&](const juce::String&) { ++selected; };

    auto band = row("band", "error - Inst");
    band.instrumental = true;
    band.colour = 1;
    auto lead = row("lead", "", true);
    lead.colour = 6;
    auto demo = row("demo", "demo");
    MixerPanel::State state;
    state.rows = {lead, demo, band};
    state.selectedId = "lead";
    panel.setState(state);
    CHECK(panel.getState().rows.front().id == "band" && panel.getState().rows[1].id == "lead" &&
          panel.getState().rows[2].id == "demo");
    CHECK(panel.rowBounds("band").getY() == 0 && panel.rowBounds("lead").getY() > panel.rowBounds("band").getY());
    // The first lead, unnamed, is still "Track 1".
    auto* leadRow = panel.rowComponent("lead");
    CHECK(leadRow != nullptr);
    click(*leadRow, panel.nameBounds("lead").getCentre(), 2);
    CHECK(panel.renameEditor("lead") != nullptr &&
          panel.renameEditor("lead")->getText() == TR("mixer.track_n").replace("{n}", "1"));
    panel.renameEditor("lead")->onEscapeKey();
    selected = 0;

    // The strip: at the left edge, the row's full height, a hand over it.
    auto* strip = panel.colourStrip("lead");
    CHECK(strip != nullptr && strip->getX() == 0 && strip->getWidth() >= 10 &&
          strip->getHeight() == leadRow->getHeight());
    CHECK(strip->getMouseCursor() == juce::MouseCursor(juce::MouseCursor::PointingHandCursor));
    click(*strip, {5, 30});
    CHECK(shown != nullptr && shown->currentColour() == 6 && selected == 0 && chosen.empty());
    // 16, 4 by 4, each apart; a press between them is nothing.
    for (int colour = 1; colour <= MixerPanel::kColourCount; ++colour)
    {
        CHECK(!shown->swatchBounds(colour).isEmpty() && shown->getLocalBounds().contains(shown->swatchBounds(colour)));
        CHECK(shown->colourAt(shown->swatchBounds(colour).getCentre()) == colour);
        for (int other = 1; other < colour; ++other)
            CHECK(!shown->swatchBounds(colour).intersects(shown->swatchBounds(other)));
        CHECK(MixerPanel::colourFor(colour) != MixerPanel::colourFor(colour == 1 ? 2 : colour - 1));
        // Of low saturation; the first white (the accompaniment's).
        CHECK(MixerPanel::colourFor(colour).getSaturation() <= 0.42f);
    }
    CHECK(MixerPanel::colourFor(1).getSaturation() < 0.02f && MixerPanel::colourFor(1).getBrightness() > 0.85f);
    CHECK(shown->swatchBounds(5).getY() > shown->swatchBounds(4).getY()); // a row of 4
    CHECK(shown->colourAt({0, 0}) == 0);
    shown->mouseUp(mouse(*shown, {0, 0}));
    CHECK(chosen.empty());
    shown->mouseUp(mouse(*shown, shown->swatchBounds(9).getCentre()));
    CHECK(chosen.size() == 1 && chosen.front().first == "lead" && chosen.front().second == 9);
    // A right press on the strip: the row's menu, not the colours.
    shown.reset();
    strip->mouseDown(mouse(*strip, {5, 30}, 1, juce::ModifierKeys::rightButtonModifier));
    strip->mouseUp(mouse(*strip, {5, 30}, 1, juce::ModifierKeys::rightButtonModifier));
    CHECK(shown == nullptr && selected == 1);
    pump();
    juce::PopupMenu::dismissAllActiveMenus();
    pump();
    // Room above the first row, level with the canvas's accompaniment
    // lane: the rows lower by it, the panel higher by it; never less than none.
    const int high = panel.getPreferredHeight();
    const int bandTop = panel.rowBounds("band").getY();
    panel.setTopInset(MixerPanel::insetToMeet(150, 130));
    CHECK(panel.getTopInset() == 20 && panel.rowBounds("band").getY() == bandTop + 20 &&
          panel.getPreferredHeight() == high + 20);
    CHECK(panel.rowBounds("band").getHeight() == MixerPanel::kRowHeight);
    CHECK(MixerPanel::insetToMeet(100, 130) == 0);
    panel.setTopInset(0);
    CHECK(panel.rowBounds("band").getY() == bandTop && panel.getPreferredHeight() == high);
    // An empty row has its strip too.
    auto empty = row("empty", "", true);
    empty.hasContent = false;
    state.rows = {lead, empty, band};
    panel.setState(state);
    CHECK(panel.colourStrip("empty") != nullptr);
    click(*panel.colourStrip("empty"), {5, 30});
    CHECK(shown != nullptr);
}

// 7. A row's level (the user, 2026-11-28): the fader moves with the left
// button only - a right press is the row's menu - and its number pressed
// takes a typed level: held to the range, to 0.1 dB; what is no number
// changes nothing; Escape keeps it.
void theLevelByHand()
{
    CHECK(MixerPanel::typedLevel("-3.25") == -3.3f || MixerPanel::typedLevel("-3.25") == -3.2f);
    CHECK(MixerPanel::typedLevel(" -3.5 dB ") == -3.5f && MixerPanel::typedLevel("+2") == 2.0f);
    CHECK(MixerPanel::typedLevel("20") == 12.0f && MixerPanel::typedLevel("-90") == -60.0f);
    CHECK(MixerPanel::typedLevel("-inf") == -60.0f && MixerPanel::typedLevel("-1,5") == -1.5f);
    CHECK(!MixerPanel::typedLevel("abc").has_value() && !MixerPanel::typedLevel("").has_value() &&
          !MixerPanel::typedLevel("-").has_value());

    MixerPanel panel;
    panel.setSize(210, 600);
    std::vector<std::pair<juce::String, float>> levels;
    panel.onGainChanged = [&](const juce::String& id, float dB) { levels.push_back({id, dB}); };
    int selected = 0;
    panel.onSelect = [&](const juce::String&) { ++selected; };
    MixerPanel::State state;
    state.rows = {row("v", "voice", true), row("a", "backing")};
    panel.setState(state);

    // A right press on the fader: not moved, the row's (selected, its menu).
    auto* fader = panel.fader("a");
    CHECK(fader != nullptr);
    const double before = fader->getValue();
    const juce::Point<int> nearEnd(fader->getWidth() - 4, fader->getHeight() / 2);
    fader->mouseDown(mouse(*fader, nearEnd, 1, juce::ModifierKeys::rightButtonModifier));
    fader->mouseDrag(mouse(*fader, nearEnd.translated(-40, 0), 1, juce::ModifierKeys::rightButtonModifier));
    fader->mouseUp(mouse(*fader, nearEnd.translated(-40, 0), 1, juce::ModifierKeys::rightButtonModifier));
    CHECK(fader->getValue() == before && levels.empty() && selected == 1);
    pump();
    juce::PopupMenu::dismissAllActiveMenus();
    pump();
    // A left press on the bar away from the dot: not moved, not even dragged
    // (the user, 2026-11-29: by mistake).
    fader->setValue(-6.0, juce::dontSendNotification);
    const double atSix = fader->getValue();
    const int dot = juce::roundToInt(fader->getPositionOfValue(atSix));
    const juce::Point<int> away(dot + 40, fader->getHeight() / 2);
    fader->mouseDown(mouse(*fader, away));
    fader->mouseDrag(mouse(*fader, away.translated(20, 0)));
    fader->mouseUp(mouse(*fader, away.translated(20, 0)));
    CHECK(fader->getValue() == atSix && levels.empty());
    // The dot pressed: no jump; dragged: moved by as much.
    const juce::Point<int> onDot(dot + 3, fader->getHeight() / 2);
    fader->mouseDown(mouse(*fader, onDot));
    CHECK(fader->getValue() == atSix);
    fader->mouseDrag(mouse(*fader, onDot.translated(-30, 0)));
    fader->mouseUp(mouse(*fader, onDot.translated(-30, 0)));
    CHECK(fader->getValue() < atSix && !levels.empty() && levels.back().first == "a");
    // ... by as much as the mouse went: the dot under it (the user,
    // 2026-11-30: dragged to the left end, it stopped past the middle).
    CHECK(std::abs(fader->getPositionOfValue(fader->getValue()) - (fader->getPositionOfValue(atSix) - 30.0f)) <= 1.0f);
    {
        const double was = fader->getValue();
        const int from = juce::roundToInt(fader->getPositionOfValue(was));
        const juce::Point<int> press(from, fader->getHeight() / 2);
        fader->mouseDown(mouse(*fader, press));
        fader->mouseDrag(mouse(*fader, juce::Point<int>(-200, press.y)));
        fader->mouseUp(mouse(*fader, juce::Point<int>(-200, press.y)));
        CHECK(fader->getValue() == fader->getMinimum());
        fader->setValue(was, juce::sendNotificationSync); // the row's level as before
    }
    levels.clear();

    // No wheel (the user, 2026-11-28: it moved levels by chance).
    {
        const double moved = fader->getValue();
        fader->setValue(-6.0, juce::dontSendNotification); // room both ways
        const double was = fader->getValue();
        const auto at = fader->getLocalBounds().getCentre().toFloat();
        const auto when = juce::Time::getCurrentTime() + juce::RelativeTime::seconds(1.0);
        fader->mouseWheelMove(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at,
                                               juce::ModifierKeys(), 1.0f, 0, 0, 0, 0, fader, fader, when, at, when,
                                               0, false),
                              juce::MouseWheelDetails{0.0f, 0.5f, false, false, false});
        CHECK(fader->getValue() == was && levels.empty());
        fader->setValue(moved, juce::dontSendNotification);
    }

    // The number pressed: typed over, Return keeps it. Nothing else of the
    // row drawn differently meanwhile (it said "Loading…" under the fader).
    auto* backing = panel.rowComponent("a");
    const auto number = panel.levelBounds("a");
    CHECK(!number.isEmpty() && !number.intersects(fader->getBounds()));
    const auto picture = [&] { return backing->createComponentSnapshot(backing->getLocalBounds(), true, 1.0f); };
    const auto idle = picture();
    click(*backing, number.getCentre());
    {
        const auto typed = picture();
        const auto editorArea = panel.levelEditor("a")->getBounds().expanded(2);
        int differing = 0;
        for (int y = 0; y < idle.getHeight(); ++y)
            for (int x = 0; x < idle.getWidth(); ++x)
                if (!editorArea.contains(x, y) && idle.getPixelAt(x, y) != typed.getPixelAt(x, y))
                    ++differing;
        CHECK(differing == 0);
    }
    auto* typing = panel.levelEditor("a");
    CHECK(typing != nullptr && typing->isVisible() && typing->getText() == juce::String(static_cast<float>(fader->getValue()), 1));
    typing->setText("-3.2");
    typing->onReturnKey();
    CHECK(panel.levelEditor("a") == nullptr && levels.size() == 1 && levels[0].first == "a" &&
          std::abs(levels[0].second + 3.2f) < 1.0e-5f);
    // Not a number, or Escape: nothing.
    click(*backing, number.getCentre());
    panel.levelEditor("a")->setText("loud");
    panel.levelEditor("a")->onReturnKey();
    click(*backing, number.getCentre());
    panel.levelEditor("a")->setText("-9");
    panel.levelEditor("a")->onEscapeKey();
    CHECK(levels.size() == 1 && panel.levelEditor("a") == nullptr);
    // A row with no file has no number to type over.
    auto empty = row("e", "", true);
    empty.hasContent = false;
    state.rows.push_back(empty);
    panel.setState(state);
    CHECK(panel.levelBounds("e").isEmpty());
}
} // namespace

// The list's edge dragged (the user, 2026-11-30: a long name beside
// "Editing" was cut short): as wide as dragged, held to its bounds, said
// when let go - once, and not when it did not change.
void theListWidened()
{
    WorkspaceComponent workspace;
    workspace.setSize(1200, 700);
    juce::Component list;
    workspace.setLeftPanelWidth(250);
    workspace.setLeftPanelResizable(250, 560);
    workspace.setLeftPanelContent("mixer", "Tracks", &list);
    std::vector<int> chosen;
    workspace.onLeftPanelWidthChosen = [&](int width) { chosen.push_back(width); };
    workspace.showLeftPanel(true);
    for (int i = 0; i < 10 && !workspace.leftPanelEdge().isVisible(); ++i)
        pump();
    auto& edge = workspace.leftPanelEdge();
    CHECK(edge.isVisible() && std::abs(edge.getBounds().getCentreX() - 250) <= 1);
    const auto at = [&](juce::Point<int> point, juce::Point<int> down)
    {
        return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), point.toFloat(),
                                juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 1.0f, 0, 0, 0, 0, &edge,
                                &edge, juce::Time::getCurrentTime(), down.toFloat(), juce::Time::getCurrentTime(), 1,
                                false);
    };
    const juce::Point<int> press(3, 100);
    edge.mouseDown(at(press, press));
    edge.mouseDrag(at(press.translated(90, 0), press));
    CHECK(workspace.getLeftPanelWidth() == 340 && workspace.getMainViewX() == 340 && chosen.empty());
    edge.mouseUp(at(press.translated(90, 0), press));
    CHECK(chosen == std::vector<int>({340}) && std::abs(edge.getBounds().getCentreX() - 340) <= 1);
    // Held to its bounds.
    edge.mouseDown(at(press, press));
    edge.mouseDrag(at(press.translated(900, 0), press));
    CHECK(workspace.getLeftPanelWidth() == 560);
    edge.mouseDrag(at(press.translated(-900, 0), press));
    CHECK(workspace.getLeftPanelWidth() == 250);
    edge.mouseDrag(at(press, press));
    edge.mouseUp(at(press, press));
    CHECK(workspace.getLeftPanelWidth() == 340 && chosen.size() == 1); // back where it was: nothing said
    workspace.setLeftPanelWidth(1000); // as kept, held too
    CHECK(workspace.getLeftPanelWidth() == 560);
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    theListWidened();
    whatItShows();
    whatItSays();
    aNameChanged();
    filesDropped();
    severalLeads();
    coloursAndTheAccompaniment();
    theLevelByHand();
    std::printf("MixerPanelTests: all passed\n");
    return 0;
}
