#pragma once

#include "KeyCheckPage.h"
#include "WizardModel.h"
#include "WizardWidgets.h"
#include "../Components/StyledWidgets.h"
#include "../../Utils/Localization.h"

#include <functional>
#include <optional>
#include <vector>

/**
 * The wizard's window (spec section 15): an overlay in the main window, a
 * page for each step of wizard::Model.
 *
 *   files      a new project: a box to drop every track in (sorted:
 *              DropSort.h - who sings them from their names), then the
 *              singers' rows - each singer's name, their leads and
 *              harmonies, a row's name a menu (lead or harmony, whose, a new
 *              singer, another row, none) - an open
 *              project: its leads. A recording for each row and the
 *              accompaniment, each with a button to choose it (or dropped
 *              on its row) - lines that do not fit scroll - and the
 *              tick that they start at the same place;
 *   analysing  a line to wait by, while the accompaniment is read;
 *   keyCheck   KeyCheckPage;
 *   nextStep   tune by hand, or let the wizard tune (not on offer yet).
 *
 * It shows the model and says what was pressed; the window does the rest.
 */
class WizardOverlay : public juce::Component, private juce::Timer, private juce::ScrollBar::Listener
{
public:
    /** Lines of the rows (a singer's name, a recording's row) shown at
     *  most - fewer when the window is too low for them; more scroll. */
    static constexpr int kLinesShown = 7;

    using RowChoice = wizard::Model::RowChoice;

    explicit WizardOverlay(wizard::Model& modelToShow);
    ~WizardOverlay() override;

    /** After the model changed. */
    void refresh();
    /** A line under the files, when something went wrong. */
    void setMessage(const juce::String& text) { message = text; resized(); repaint(); } // the empty page grows for it

    KeyCheckPage& keyPage() { return keyCheck; }

    // The files page.
    std::function<void(int)> onChooseVoice;  // the row's (the voice's) index
    std::function<void()> onChooseFiles;     // the box's "Choose files…"
    /** A row's menu: what was chosen for the row (its voice's index). */
    std::function<void(int, RowChoice)> onRowChoice;
    /** A new project's files heard together (the user, 2026-11-28): ▶／■
     *  (or the space bar), and the bar of the song's waveform pressed or
     *  dragged (seconds); what plays is the window's (StemPreview). */
    std::function<void()> onPreviewPlayStop;
    std::function<void(double)> onPreviewSeek;
    std::function<bool()> previewIsPlaying;
    std::function<double()> previewSeconds;
    /** The page shows other files (asked at every refresh): what plays follows. */
    std::function<void()> onPreviewSync;
    std::function<void()> onChooseBacking, onStart, onCancel;
    std::function<void(bool)> onAligned;
    /** A new project's "tidy track names" switched (wizard::tidyNames; the
     *  user, 2026-11-28): kept for the next time. */
    std::function<void(bool)> onTidyNames;
    /** One of the session's reference tracks chosen as the accompaniment
     *  (its id), or none of them (an empty id). */
    std::function<void(const juce::String&)> onChooseReference;
    // The last page.
    std::function<void()> onManual;
    // Asked 20 times a second while the key check shows.
    std::function<void()> onTick;

    /** A file dropped on the files page: true when it was taken (the row
     *  under `position`, or the first row with none, else the
     *  accompaniment). */
    bool takeDroppedFile(const juce::File& file, juce::Point<int> position);
    /** Files dropped. A new project's: one on a row is that row's
     *  (takeDroppedFile); anything else - the box, several files - is
     *  sorted (onFilesDropped). An open project's: as takeDroppedFile. */
    bool takeDroppedFiles(const juce::Array<juce::File>& files, juce::Point<int> position);
    std::function<void(const juce::Array<juce::File>&)> onFilesDropped;
    /** Files dragged over the window (or not): the box is lit. */
    void setDragOver(bool over);

    /** A row's menu (its name pressed) and what an item of it chooses. */
    juce::PopupMenu rowMenu(int voiceIndex) const;
    static std::optional<RowChoice> choiceForMenuItem(int itemId);
    /** How a row is named: "Lead", "Lead 2", "Harmony" (a new project's),
     *  "Lead 2" (an open one's) - for messages about it. */
    juce::String rowName(int voiceIndex) const;
    /** The line said under the rows after a drop was sorted: each singer's
     *  leads and harmonies, the accompaniment, and what is left to do. */
    static juce::String sortedMessage(const std::vector<wizard::DroppedFile>& files, const wizard::DropSorted& sorted);
    /** The lead's index, or -1: the accompaniment. */
    std::function<void(const juce::File&, int voiceIndex)> onFileDropped;

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;
    void visibilityChanged() override;
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;
    void mouseUp(const juce::MouseEvent& event) override;
    void mouseMove(const juce::MouseEvent& event) override;
    void mouseDown(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;

    // For tests and screenshots.
    /** The "Choose…" of lead `index` (shown when its row is). */
    juce::Button& chooseVoiceButton(int index = 0);
    juce::Button& chooseFilesButton() { return chooseFiles; }
    juce::ScrollBar& voiceScrollBar() { return voiceScroll; }
    /** The first line shown; scrolled to `first` (held to the lines). */
    int firstLineShown() const { return firstLine; }
    void scrollLinesTo(int first);
    /** The box to drop every track in (a new project's); empty otherwise.
     *  Before any file, it is all the page has, large, with the reminder
     *  under it that every track must start together. */
    juce::Rectangle<int> dropBoxBounds() const;
    juce::Rectangle<int> alignNoteBounds() const; // the reminder; empty once there are files
    /** The new project's files played together: its button, and the bar of
     *  the song's waveform (empty before any file, and for an open project,
     *  which has the tick instead). */
    juce::Button& previewButton() { return preview; }
    juce::Rectangle<int> previewBarBounds() const { return previewBar; }
    /** The song's length the bar is drawn for (seconds): its files' peaks. */
    double previewLength() const;
    bool dragIsOver() const { return dragOver; }
    /** One line of the rows: a singer's name (voice -1), or a row. */
    struct Line
    {
        int voice = -1;
        int singer = 0; // its singer (-1: not known)
    };
    std::vector<Line> lines() const;
    juce::Button& chooseBackingButton() { return chooseBacking; }
    juce::Button& alignedSwitch() { return alignedToggle; }
    juce::Rectangle<int> alignedTextBounds() const { return alignedText; }
    juce::Button& tidyNamesSwitch() { return tidyToggle; }
    juce::Rectangle<int> tidyNamesTextBounds() const { return tidyText; }
    /** The list of the session's reference tracks, shown when the model offers them. */
    juce::ComboBox& referenceChoice() { return referenceBox; }
    juce::Button& startButton() { return start; }
    juce::Button& cancelButton() { return cancel; }
    juce::Button& manualCard() { return manual; }
    juce::Button& autoCard() { return automatic; }
    juce::Rectangle<int> cardBounds() const { return card; }
    /** Row `index`'s line (empty when it is scrolled away); the accompaniment's. */
    juce::Rectangle<int> voiceRowBounds(int index) const { return voiceRow(index); }
    /** Where a row's name is (pressed: its menu); a new project's only. */
    juce::Rectangle<int> voiceLabelBounds(int index) const;
    /** The line of singer `singer`'s name (-1: those not known), if shown. */
    juce::Rectangle<int> singerLineBounds(int singer) const;
    juce::Rectangle<int> backingRowBounds() const { return backingRow(); }
    juce::Rectangle<int> voicesBounds() const { return voicesArea(); }

private:
    void timerCallback() override;
    void scrollBarMoved(juce::ScrollBar*, double newRangeStart) override;
    void refreshLocalisedText();
    int cardHeight() const;
    int lineCount() const { return static_cast<int>(lines().size()); }
    static int lineHeight(const Line& line);
    int hintHeight() const;      // an open project's hint (a new one's box says it)
    int filesHeading() const;    // the files page's title, hint and gap (an open project's)
    int filesFixedHeight() const; // the files page but its lines
    int linesHeight() const;      // the lines': as many as fit, kLinesShown rows' worth at most
    int linesShown() const;       // from firstLine, whole
    int maxFirstLine() const;
    bool scrolls() const { return maxFirstLine() > 0; }
    bool takesDrops() const { return !model.existingProject; } // the box to drop every track in
    bool emptyStart() const { return takesDrops() && !model.hasFiles(); }
    bool previews() const { return takesDrops() && model.hasFiles(); }
    void rebuildWave();
    void seekTo(int x);
    /** A singer's name above their rows: two or more singers, or rows of no
     *  one known. */
    bool namesSingers() const;
    juce::Rectangle<int> filesTop() const; // below the title and the hint
    juce::Rectangle<int> voicesArea() const;
    juce::Rectangle<int> lineBounds(int line) const; // empty when scrolled away
    juce::Rectangle<int> voiceRow(int index) const;
    juce::Rectangle<int> backingRow() const;
    int rowAt(juce::Point<int> position) const; // the voice whose row it is on; -1
    void showRowMenu(int voiceIndex);

    wizard::Model& model;
    juce::String message;
    juce::Rectangle<int> card;
    juce::Rectangle<int> alignedText; // the tick's words, beside the buttons
    juce::Rectangle<int> tidyText;    // "tidy track names", beside its switch
    int tidyHeight() const;           // its line over the buttons: a new project's
    void setTidy(bool tidy);
    void paintTidyText(juce::Graphics& g) const;
    juce::Rectangle<int> previewBar, previewTime;
    int firstLine = 0;
    bool dragOver = false;
    bool seeking = false;       // pressed on the bar: drags move it
    bool shownPlaying = false;  // as the button shows it
    std::vector<float> waveBand, waveVoices; // a column each of previewBar
    juce::String waveFor;       // what the columns were made of

    juce::OwnedArray<wizardui::PillButton> chooseVoices; // kLinesShown: for the lines shown
    wizardui::PillButton chooseFiles, preview;
    juce::ScrollBar voiceScroll{true};
    wizardui::PillButton chooseBacking, cancel, start{true};
    StyledToggleButton alignedToggle, tidyToggle;
    StyledComboBox referenceBox;
    juce::Rectangle<int> backingWell() const;
    KeyCheckPage keyCheck;
    wizardui::ChoiceCard manual, automatic;

    LocalisationWatcher languageWatcher{[this] { refreshLocalisedText(); }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WizardOverlay)
};
