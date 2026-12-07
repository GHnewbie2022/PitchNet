#pragma once

#include "../JuceHeader.h"
#include "Components/StyledWidgets.h"
#include "Workspace/PanelContent.h"
#include "../Utils/Localization.h"

#include <functional>
#include <memory>
#include <optional>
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
        juce::String sourcePath; // its recording's full path: a wave mark beside the name says it on hover
        bool analysing = false;  // status loading, a lead: its recording analysed (else its track file read)
        bool hasContent = false; // editable: a recording is open; reference: it has a file
        Status status = Status::ready;
        float gainDb = 0.0f;
        bool muted = false;
        bool solo = false;
        bool heard = true;         // as every track's mute and solo leave it
        bool instrumental = false; // the accompaniment: first in the list (the user, 2026-11-28)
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
        bool onRow = false; // else on "+ Add track", or the room around the rows
        juce::String rowId;
    };

    static constexpr double kMinDb = -60.0, kMaxDb = 12.0, kStepDb = 0.5;
    static constexpr float kEditableDefaultDb = 0.0f, kReferenceDefaultDb = -6.0f;
    static constexpr int kColourCount = 16; // Session::kColourCount
    static constexpr int kRowHeight = 60;   // the accompaniment lane's too (the user, 2026-11-28)

    /**
     * The colours a track can have, 4 by 4, the one it has ringed: one
     * pressed is chosen (the row's colour strip pressed, the user,
     * 2026-11-28). It closes the box it is shown in.
     */
    class ColourGrid final : public juce::Component
    {
    public:
        static constexpr int kColumns = 4, kSwatch = 26, kGap = 8, kPad = 12;
        ColourGrid(int current, std::function<void(int colour)> picked);
        /** A colour's swatch (1..kColourCount); and the colour at a point (0: none). */
        juce::Rectangle<int> swatchBounds(int colour) const;
        int colourAt(juce::Point<int> point) const;
        int currentColour() const { return current; }

        void paint(juce::Graphics& g) override;
        void mouseMove(const juce::MouseEvent& e) override;
        void mouseExit(const juce::MouseEvent& e) override;
        void mouseUp(const juce::MouseEvent& e) override;

    private:
        int current = 1, hovered = 0;
        std::function<void(int)> onPicked;
    };

    MixerPanel();
    ~MixerPanel() override;

    void setState(const State& newState);
    const State& getState() const { return state; }

    int getPreferredHeight() const override;
    /** Room above the first row: the window puts it level with the
     *  accompaniment lane of the canvas, as high as a row (the user,
     *  2026-11-28). The inset to give, from where each begins in the
     *  window: never less than nothing. */
    void setTopInset(int pixels);
    int getTopInset() const { return topInset; }
    static int insetToMeet(int laneTop, int listTop) { return std::max(0, laneTop - listTop); }
    void paint(juce::Graphics& g) override;
    void resized() override;

    std::function<void(const juce::String& id)> onSelect;
    std::function<void()> onAddTrack; // "+ Add track"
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
    std::function<void(const juce::String& id, int colour)> onColourChanged; // a swatch of ColourGrid
    /** Where the colours are shown: a call-out box by the strip pressed,
     *  unless this is set (tests: the grid is handed over). */
    std::function<void(std::unique_ptr<ColourGrid> grid, juce::Rectangle<int> screenArea)> showColours;
    std::function<void(const juce::StringArray& files, const DropPlace& place)> onFilesDropped;
    std::function<void()> onOpenWizard; // "Key / auto-tune…", under the tracks
    std::function<void()> onPreferredHeightChanged;

    /** "-6.0 dB", or "-∞ dB" at the fader's bottom. */
    static juce::String levelText(float dB);
    /** A level typed over the number (the user, 2026-11-28): "-3.5",
     *  "-3.5 dB", "+2", "-inf"; held to the fader's range, to 0.1 dB. None:
     *  not a number (nothing changes). */
    static std::optional<float> typedLevel(const juce::String& text);
    /** The level's number on a row (in the row's space; empty when it has
     *  none to type over), and its editor while typed in (else null). */
    juce::Rectangle<int> levelBounds(const juce::String& id) const;
    juce::TextEditor* levelEditor(const juce::String& id);
    static juce::Colour colourFor(int colour);
    /** The name a row shows: its own, or "Track N" by its place (from 1). */
    static juce::String shownName(const Row& row, int place);
    /** What a row with nothing in it says under its name: where a file goes;
     *  being read in, "Analysing…" or "Loading…" (the user, 2026-11-30). */
    static juce::String emptyHint(const Row& row);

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
    juce::Button& addTrackButton();
    juce::Button* notesButton(const juce::String& id);
    /** A row's recording mark (its tooltip the full path); null when the row
     *  shows none. */
    juce::Component* sourceMark(const juce::String& id);
    /** A row's kind at its left (a microphone: a vocal track; piano keys: a
     *  reference track); its tooltip names the kind. */
    juce::Component* kindMark(const juce::String& id);
    bool showsVocalMark(const juce::String& id);
    juce::Button& wizardEntry() { return wizardButton; }
    /** A row's colour strip: pressed, the colours to choose from. */
    juce::Component* colourStrip(const juce::String& id);
    void showColoursFor(const juce::String& id);
    /** The row files are held over: its id, "+" for the row that adds, or empty. */
    juce::String dropHighlight() const { return dropTarget; }
    /** The "Editing" tag on a row, and the selected row's frame, in the
     *  panel's space (empty: none there). */
    juce::Rectangle<float> editingTagBox(const juce::String& id) const;
    juce::Rectangle<float> selectionFrameBox(const juce::String& id) const;
    /** The "Editing" tag moving to the lead put on the canvas, and the
     *  frame to the row selected (motion.md section 3): whether each is,
     *  where it is now and in what colour; a step of both (tests; the
     *  screen's frames move them). */
    bool tagMoving() const;
    juce::Rectangle<float> movingTagBox() const;
    juce::Colour movingTagColour() const;
    bool frameMoving() const;
    juce::Rectangle<float> movingFrameBox() const;
    juce::Colour movingFrameColour() const;
    void advanceMoves(float ms);
    void paintOverChildren(juce::Graphics& g) override;
    /** Rows come or gone (motion.md section 3): the others slide to their
     *  new places, a new one fades in where the room opened, one taken away
     *  fades out where it was. Only on screen (tests: also hidden). */
    bool rowsMoving() const { return rowsMove.active; }
    int rowsLeaving() const { return static_cast<int>(rowsMove.leaving.size()); }
    float leavingOpacity(int index) const;
    const juce::Image& leavingPicture(int index) const { return rowsMove.leaving[static_cast<size_t>(index)].picture; }
    void setMovesWhenHidden(bool moves) { movesWhenHidden = moves; }

private:
    class TrackRow;
    class AddRow;
    struct Glide
    {
        static constexpr float kMs = 280.0f, kStillMs = 150.0f;
        juce::Rectangle<float> from, to;
        juce::Colour fromTint, toTint;
        bool still = false, active = false;
        float elapsed = 0.0f, total = 1.0f;
        juce::String toId; // the row it goes to (it follows that row as the rows slide)
        float fraction() const;
        bool done() const;
        juce::Rectangle<float> boxNow() const;
        juce::Colour colourNow() const;
    };
    // Where a row last drew it (a move starts there), and since when no
    // row has (0: one does). Gone longer than kMoveMemoryMs, the next one
    // drawn does not come from there.
    struct Shown
    {
        juce::String id;
        juce::Rectangle<float> box;
        juce::Colour colour;
        double goneAt = 0.0;
    };
    static constexpr double kMoveMemoryMs = 1000.0;
    struct RowsMove
    {
        static constexpr float kMs = 300.0f, kStillMs = 150.0f;
        bool active = false, still = false;
        float elapsed = 0.0f, total = 1.0f;
        struct Path
        {
            juce::Component* what = nullptr;
            juce::Rectangle<int> from, to;
        };
        std::vector<Path> paths;
        struct Arriving
        {
            juce::Component::SafePointer<juce::Component> what;
            float from = 0.0f; // its opacity when this move began
        };
        std::vector<Arriving> arriving;
        struct Leaving
        {
            juce::Image picture;
            juce::Rectangle<int> at;
            float from = 1.0f;
        };
        std::vector<Leaving> leaving;
        int heldHeight = 0; // the list's height before: kept till the end (the rows below slide up into it)
        float fraction() const { return total > 0.0f ? juce::jmin(1.0f, elapsed / total) : 1.0f; }
    };
    RowsMove rowsMove;
    bool movesWhenHidden = false;
    std::vector<std::pair<juce::Component*, juce::Rectangle<int>>> layoutTargets;
    void placeRows();
    void endRowsMove();
    void startMoveFrames();
    Glide frameGlide, tagGlide;
    Shown frameShown, tagShown;
    int moveWidth = -1;
    std::unique_ptr<juce::VBlankAttachment> moveFrames;
    double moveLast = 0.0;
    void follow(Glide& glide, Shown& shown, const juce::String& nowId, juce::Rectangle<float> nowBox,
                juce::Colour nowColour);
    void endMove(Glide& glide);

    TrackRow* find(const juce::String& id);
    const TrackRow* find(const juce::String& id) const;
    int placeOf(const juce::String& id) const;
    int shownPlace(size_t index) const; // "Track N": the accompaniment, first, not counted
    void refreshLocalisedText();
    void applyState(bool rebuilt);
    void setDropTarget(const juce::String& target);
    void showMenuFor(const juce::String& id);

    State state;
    std::vector<std::unique_ptr<TrackRow>> rows;
    std::unique_ptr<AddRow> addTrackRow;
    CompactSelectionButton wizardButton;
    juce::String dropTarget;
    int lastHeight = 0;
    int topInset = 0;
    void heightMayHaveChanged();

    LocalisationWatcher languageWatcher{[this] { refreshLocalisedText(); }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MixerPanel)
};
