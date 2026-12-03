// The right panel's settings the user keeps for every project
// (EditPreferences, in Models/Project.h): the grid, the ruler in time or
// beats, drag snapping and its mode, double-click snapping, Snap (J).
//
// 2026-12-03, the user: "右側面板的參數尤其是格線應該是要 global 才對" - a
// grid changed in a project and not saved came back as the file's 1/4 on
// reopening. One set every project reads and writes; not in project or
// session files; config.json keeps it (SettingsManager, through toJson and
// fromJson). The song's own settings (tempo, signature, A4, key) stay each
// project's.
#include "../Source/Models/Project.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/Undo/SongSettingsSync.h"
#include "TestAssert.h"

#include <cstdio>

namespace
{
using Grid = TimelineGridDivision;

// Two projects - two leads, two plug-in instances - one set.
void oneForEveryProject()
{
    Project a, b;
    a.setModified(false);
    b.setModified(false);
    a.setTimelineGridDivision(Grid::Eighth);
    a.setTimelineDisplayMode(TimelineDisplayMode::Time);
    a.setSnapToSemitones(true);
    a.setDragSnapMode(DragSnapMode::Scale);
    a.setDoubleClickSnapMode(DoubleClickSnapMode::Scale);
    a.setTimelineSnap(true);
    CHECK(b.getTimelineGridDivision() == Grid::Eighth);
    CHECK(b.getTimelineDisplayMode() == TimelineDisplayMode::Time);
    CHECK(b.getSnapToSemitones() && b.getDragSnapMode() == DragSnapMode::Scale);
    CHECK(b.getDoubleClickSnapMode() == DoubleClickSnapMode::Scale && b.getTimelineSnap());
    Project later; // one made afterwards too
    CHECK(later.getTimelineGridDivision() == Grid::Eighth && later.getTimelineSnap());
    // Not the project's: none is marked modified (nothing to save).
    CHECK(!a.isModified() && !b.isModified());
    // The song's own stay each project's.
    a.setTimelineTempoBpm(90.0);
    a.setTimelineBeatSignature(3, 4);
    a.setPitchReferenceHz(442);
    CHECK(b.getTimelineTempoBpm() == 120.0 && b.getTimelineBeatNumerator() == 4 &&
          b.getPitchReferenceHz() == 440);
    EditPreferences::set({});
}

// Not in the project file; a file that has them (before 2026-12-03) opens
// without changing them.
void notInTheFile()
{
    Project project;
    project.setTimelineGridDivision(Grid::Sixteenth);
    project.setTimelineSnap(true);
    const auto text = juce::JSON::toString(ProjectSerializer::toJson(project));
    for (const char *key : {"snapToSemitones", "dragSnapMode", "doubleClickSnapMode", "timelineDisplayMode",
                            "timelineGridDivision", "timelineSnap"})
        CHECK(!text.contains(juce::String("\"") + key + "\""));
    // The user's report: a file saved with 1/4.
    auto older = juce::JSON::parse(text);
    CHECK(older.getDynamicObject() != nullptr);
    if (auto *object = older.getDynamicObject())
    {
        object->setProperty("timelineGridDivision", 4);
        object->setProperty("timelineDisplayMode", 1);
        object->setProperty("timelineSnap", false);
        object->setProperty("snapToSemitones", true);
        object->setProperty("dragSnapMode", 1);
        object->setProperty("doubleClickSnapMode", 2);
    }
    const auto before = EditPreferences::current();
    Project reopened;
    CHECK(ProjectSerializer::fromJson(reopened, older));
    CHECK(EditPreferences::current() == before);
    CHECK(reopened.getTimelineGridDivision() == Grid::Sixteenth && reopened.getTimelineSnap());
    // The song's settings move between leads without them.
    Project lead;
    auto song = songsettings::fromProject(project);
    song.tempoBpm = 100.0;
    CHECK(songsettings::applyTo(song, lead));
    CHECK(lead.getTimelineTempoBpm() == 100.0 && EditPreferences::current() == before);
    EditPreferences::set({});
}

// Told after each change, once, while subscribed: MainComponent saves
// config.json and shows the change (another plug-in instance's too).
void told()
{
    int count = 0;
    {
        EditPreferences::Subscription subscription([&] { ++count; });
        EditPreferences::setGrid(Grid::Eighth);
        CHECK(count == 1);
        EditPreferences::setGrid(Grid::Eighth); // the same: not told
        CHECK(count == 1);
        Project project;
        project.setTimelineSnap(true); // through a project
        CHECK(count == 2);
        EditPreferences::Subscription second([&] { count += 10; });
        EditPreferences::setGrid(Grid::Adaptive);
        CHECK(count == 13);
    }
    EditPreferences::setTimelineSnap(false);
    CHECK(count == 13); // gone with the subscriptions
    EditPreferences::set({});
}

// As config.json keeps it.
void theConfig()
{
    EditPreferences preferences;
    preferences.grid = Grid::ThirtySecond;
    preferences.displayMode = TimelineDisplayMode::Time;
    preferences.snapToSemitones = true;
    preferences.dragSnapMode = DragSnapMode::Scale;
    preferences.doubleClickSnapMode = DoubleClickSnapMode::MidiReference;
    preferences.timelineSnap = true;
    const auto text = juce::JSON::toString(preferences.toJson());
    CHECK(EditPreferences::fromJson(juce::JSON::parse(text)) == preferences);
    // 1/64 (2026-12-04) is kept too; a value that is no grid is the default.
    preferences.grid = Grid::SixtyFourth;
    CHECK(EditPreferences::fromJson(preferences.toJson()).grid == Grid::SixtyFourth);
    {
        auto odd = preferences.toJson();
        odd.getDynamicObject()->setProperty("grid", 128);
        CHECK(EditPreferences::fromJson(odd).grid == Grid::Adaptive);
    }
    preferences.grid = Grid::ThirtySecond;
    // None saved yet: the defaults - the adaptive grid, beats, snapping off.
    CHECK(EditPreferences::fromJson({}) == EditPreferences{});
    CHECK(EditPreferences::fromJson(juce::JSON::parse("{}")) == EditPreferences{});
    CHECK(EditPreferences{}.grid == Grid::Adaptive && EditPreferences{}.displayMode == TimelineDisplayMode::Beats &&
          !EditPreferences{}.snapToSemitones && !EditPreferences{}.timelineSnap);
    // Out of range: each in its range.
    const auto odd = EditPreferences::fromJson(juce::JSON::parse(
        R"({"grid": 3, "displayMode": 7, "dragSnapMode": 9, "doubleClickSnapMode": -1})"));
    CHECK(odd.grid == Grid::Adaptive && odd.displayMode == TimelineDisplayMode::Beats &&
          odd.dragSnapMode == DragSnapMode::Chromatic && odd.doubleClickSnapMode == DoubleClickSnapMode::PitchCenter);
    EditPreferences unknownGrid;
    unknownGrid.grid = static_cast<Grid>(5);
    EditPreferences::set(unknownGrid);
    CHECK(EditPreferences::current().grid == Grid::Adaptive);
}
} // namespace

int main()
{
    oneForEveryProject();
    notInTheFile();
    told();
    theConfig();
    std::printf("EditPreferencesTests: all passed\n");
    return 0;
}
