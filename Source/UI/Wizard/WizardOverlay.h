#pragma once

#include "KeyCheckPage.h"
#include "WizardModel.h"
#include "WizardWidgets.h"
#include "../Components/StyledWidgets.h"
#include "../../Utils/Localization.h"

#include <functional>

/**
 * The wizard's window (spec section 15): an overlay in the main window, a
 * page for each step of wizard::Model.
 *
 *   files      how many leads (a new project: − and ＋), a recording for
 *              each and the accompaniment, each with a button to choose it
 *              (or dropped on its row) - more than kVoiceRowsShown leads
 *              scroll - and the tick that they start at the same place;
 *   analysing  a line to wait by, while the accompaniment is read;
 *   keyCheck   KeyCheckPage;
 *   nextStep   tune by hand, or let the wizard tune (not on offer yet).
 *
 * It shows the model and says what was pressed; the window does the rest.
 */
class WizardOverlay : public juce::Component, private juce::Timer, private juce::ScrollBar::Listener
{
public:
    /** Rows of leads shown at once; more scroll. */
    static constexpr int kVoiceRowsShown = 6;

    explicit WizardOverlay(wizard::Model& modelToShow);
    ~WizardOverlay() override;

    /** After the model changed. */
    void refresh();
    /** A line under the files, when something went wrong. */
    void setMessage(const juce::String& text) { message = text; repaint(); }

    KeyCheckPage& keyPage() { return keyCheck; }

    // The files page.
    std::function<void(int)> onChooseVoice; // the lead's index
    std::function<void(int)> onVoiceCount;  // − or ＋: the count asked for
    std::function<void()> onChooseBacking, onStart, onCancel;
    std::function<void(bool)> onAligned;
    /** One of the session's reference tracks chosen as the accompaniment
     *  (its id), or none of them (an empty id). */
    std::function<void(const juce::String&)> onChooseReference;
    // The last page.
    std::function<void()> onManual;
    // Asked 20 times a second while the key check shows.
    std::function<void()> onTick;

    /** A file dropped on the files page: true when it was taken (the row
     *  under `position`, or the first lead with none, else the
     *  accompaniment). */
    bool takeDroppedFile(const juce::File& file, juce::Point<int> position);
    /** Several at once, for a new project: all of them to be sorted
     *  (onFilesDropped); one, or an open project's, as takeDroppedFile. */
    bool takeDroppedFiles(const juce::Array<juce::File>& files, juce::Point<int> position);
    std::function<void(const juce::Array<juce::File>&)> onFilesDropped;
    /** A lead's name on its row clicked: lead <-> harmony. */
    std::function<void(int voiceIndex)> onToggleRole;
    /** The lead's index, or -1: the accompaniment. */
    std::function<void(const juce::File&, int voiceIndex)> onFileDropped;

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;
    void visibilityChanged() override;
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;
    void mouseUp(const juce::MouseEvent& event) override;

    // For tests and screenshots.
    /** The "Choose…" of lead `index` (shown when its row is). */
    juce::Button& chooseVoiceButton(int index = 0);
    juce::Button& fewerVoicesButton() { return fewerVoices; }
    juce::Button& moreVoicesButton() { return moreVoices; }
    juce::ScrollBar& voiceScrollBar() { return voiceScroll; }
    /** The first lead shown; scrolled to `first` (held to the leads). */
    int firstVoiceShown() const { return firstVoice; }
    void scrollVoicesTo(int first);
    juce::Button& chooseBackingButton() { return chooseBacking; }
    juce::Button& alignedSwitch() { return alignedToggle; }
    juce::Rectangle<int> alignedTextBounds() const { return alignedText; }
    /** The list of the session's reference tracks, shown when the model offers them. */
    juce::ComboBox& referenceChoice() { return referenceBox; }
    juce::Button& startButton() { return start; }
    juce::Button& cancelButton() { return cancel; }
    juce::Button& manualCard() { return manual; }
    juce::Button& autoCard() { return automatic; }
    juce::Rectangle<int> cardBounds() const { return card; }
    /** Lead `index`'s row (empty when it is scrolled away); the accompaniment's. */
    juce::Rectangle<int> voiceRowBounds(int index) const { return voiceRow(index); }
    /** Where a lead's name is on its row (clicked: lead <-> harmony). */
    juce::Rectangle<int> voiceLabelBounds(int index) const;
    juce::Rectangle<int> backingRowBounds() const { return backingRow(); }
    juce::Rectangle<int> voicesBounds() const { return voicesArea(); }

private:
    void timerCallback() override;
    void scrollBarMoved(juce::ScrollBar*, double newRangeStart) override;
    void refreshLocalisedText();
    int cardHeight() const;
    /** Leads listed: the new project's count, or the open one's leads. */
    int voiceRows() const;
    int voiceRowsShown() const { return std::min(voiceRows(), kVoiceRowsShown); }
    bool asksCount() const { return !model.existingProject; }
    juce::Rectangle<int> filesTop() const; // below the title and the hint
    juce::Rectangle<int> countRow() const;
    juce::Rectangle<int> voicesArea() const;
    juce::Rectangle<int> voiceRow(int index) const;
    juce::Rectangle<int> backingRow() const;

    wizard::Model& model;
    juce::String message;
    juce::Rectangle<int> card;
    juce::Rectangle<int> alignedText; // the tick's words, beside the buttons
    int firstVoice = 0;

    juce::OwnedArray<wizardui::PillButton> chooseVoices; // kVoiceRowsShown: for the rows shown
    wizardui::PillButton fewerVoices, moreVoices;
    juce::ScrollBar voiceScroll{true};
    wizardui::PillButton chooseBacking, cancel, start{true};
    StyledToggleButton alignedToggle;
    StyledComboBox referenceBox;
    juce::Rectangle<int> backingWell() const;
    KeyCheckPage keyCheck;
    wizardui::ChoiceCard manual, automatic;

    LocalisationWatcher languageWatcher{[this] { refreshLocalisedText(); }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WizardOverlay)
};
