#pragma once

#include "../JuceHeader.h"
#include "Components/StyledWidgets.h"
#include "Workspace/PanelContent.h"
#include "../Utils/Localization.h"

#include <functional>
#include <memory>
#include <vector>

/**
 * Content of the left side panel in the standalone (spec section 15, the
 * track list): the session's tracks, one row each - the track that is tuned
 * first, then the reference tracks that are only heard beside it - each with
 * its name, mute, solo and level; under them the row that adds a track, and
 * the way into the key and auto-tune wizard.
 *
 * (In the plug-in the left panel lists the host's tracks, TrackListPanel:
 * the host plays them there.)
 *
 * The panel holds no session: it shows the State it is given and says what
 * the user did - a row pressed, a fader moved, files dropped on a row. The
 * window puts that on the session and the playback engine.
 */
class MixerPanel : public juce::Component, public PanelContent, public juce::FileDragAndDropTarget
{
public:
    enum class Status
    {
        ready,
        loading, // its file is being read
        missing  // its file was not found
    };

    struct Row
    {
        juce::String id;
        bool editable = false;   // the track that is tuned; else a reference track
        juce::String name;       // empty: "Track N", by its place in the list
        juce::String fileName;   // the file it is, named when it was not found
        bool hasContent = false; // editable: a recording is open; reference: it has a file
        Status status = Status::ready;
        float gainDb = 0.0f;
        bool muted = false;
        bool solo = false;
        bool heard = true;         // as every track's mute and solo leave it
        bool instrumental = false; // the wizard finds the key from it
        int colour = 1;            // 1..kColourCount
        // The leads (multi-lead plan, section 2.6):
        bool editing = false;     // the lead on the canvas ("Editing"; the others "Tuned")
        bool removable = false;   // a lead with others beside it can go (a reference always can)
        bool notesToggle = false; // a lead put aside: its faint notes can be hidden
        bool showNotes = true;
    };

    struct State
    {
        std::vector<Row> rows;
        juce::String selectedId;
    };

    /** Where files were dropped on the panel. */
    struct DropPlace
    {
        bool onRow = false; // else on a button that adds a track, or the room around the rows
        juce::String rowId;
        bool onAddLead = false; // on "+ Lead"
    };

    static constexpr double kMinDb = -60.0, kMaxDb = 12.0, kStepDb = 0.5;
    static constexpr float kEditableDefaultDb = 0.0f, kReferenceDefaultDb = -6.0f;
    static constexpr int kColourCount = 8;

    MixerPanel();
    ~MixerPanel() override;

    void setState(const State& newState);
    const State& getState() const { return state; }

    int getPreferredHeight() const override;
    void paint(juce::Graphics& g) override;
    void resized() override;

    std::function<void(const juce::String& id)> onSelect;
    std::function<void()> onAddLead;      // "+ Lead"
    std::function<void()> onAddReference; // "+ Reference"
    std::function<void(const juce::String& id, bool shown)> onShowNotesChanged;
    std::function<void(const juce::String& id)> onRemoveTrack;
    std::function<void(const juce::String& id, const juce::String& name)> onRename;
    std::function<void(const juce::String& id, float dB)> onGainChanged; // while dragging too
    std::function<void(const juce::String& id, bool muted)> onMuteChanged;
    std::function<void(const juce::String& id, bool solo)> onSoloChanged;
    /** A file for the track: an empty row pressed, or "Change file…". */
    std::function<void(const juce::String& id)> onChooseFile;
    /** Where the file that was not found is now ("Locate…"). */
    std::function<void(const juce::String& id)> onLocateFile;
    std::function<void(const juce::String& id)> onRevealFile;
    std::function<void(const juce::String& id, bool on)> onSetInstrumental;
    std::function<void(const juce::StringArray& files, const DropPlace& place)> onFilesDropped;
    std::function<void()> onOpenWizard; // "Key / auto-tune…", under the tracks
    std::function<void()> onPreferredHeightChanged;

    /** "-6.0 dB", or "-∞ dB" at the fader's bottom. */
    static juce::String levelText(float dB);
    static juce::Colour colourFor(int colour);
    /** The name a row shows: its own, or "Track N" by its place (from 1). */
    static juce::String shownName(const Row& row, int place);

    // Files dragged over the panel (juce::FileDragAndDropTarget): audio, a
    // track file or a session file. The row under them lights up.
    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void fileDragEnter(const juce::StringArray& files, int x, int y) override;
    void fileDragMove(const juce::StringArray& files, int x, int y) override;
    void fileDragExit(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;
    /** Where a drop at a point of the panel goes. */
    DropPlace placeAt(juce::Point<int> point) const;

    // For tests and screenshots: the parts by name (null when the row has none).
    int rowCount() const { return static_cast<int>(rows.size()); }
    juce::Component* rowComponent(const juce::String& id);
    juce::Rectangle<int> rowBounds(const juce::String& id) const;
    juce::Rectangle<int> nameBounds(const juce::String& id) const; // in the row's own space
    juce::Slider* fader(const juce::String& id);
    juce::Button* muteButton(const juce::String& id);
    juce::Button* soloButton(const juce::String& id);
    /** Whether the row's menu offers to take the track away, and that, as
     *  the menu does it. */
    bool canRemove(const juce::String& id) const;
    void removeTrack(const juce::String& id);
    juce::Button* locateButton(const juce::String& id);
    juce::TextEditor* renameEditor(const juce::String& id); // null unless the name is being edited
    juce::Button& addLeadButton();
    juce::Button& addReferenceButton();
    juce::Button* notesButton(const juce::String& id);
    juce::Button& wizardEntry() { return wizardButton; }
    /** The row files are held over: its id, "+" for the row that adds, or empty. */
    juce::String dropHighlight() const { return dropTarget; }

private:
    class TrackRow;
    class AddRow;

    TrackRow* find(const juce::String& id);
    const TrackRow* find(const juce::String& id) const;
    int placeOf(const juce::String& id) const;
    void refreshLocalisedText();
    void applyState(bool rebuilt);
    void setDropTarget(const juce::String& target);
    void showMenuFor(const juce::String& id);

    State state;
    std::vector<std::unique_ptr<TrackRow>> rows;
    std::unique_ptr<AddRow> addLeadRow, addReferenceRow;
    CompactSelectionButton wizardButton;
    juce::String dropTarget;
    int lastHeight = 0;

    LocalisationWatcher languageWatcher{[this] { refreshLocalisedText(); }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MixerPanel)
};
