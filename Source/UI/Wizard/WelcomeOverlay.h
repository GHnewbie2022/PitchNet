#pragma once

#include "WizardWidgets.h"
#include "../Components/UiScaleChoice.h"
#include "../../Utils/Localization.h"
#include "WelcomeBackdrop.h"

#include <functional>
#include <map>
#include <memory>
#include <vector>

/**
 * What the standalone shows when it is opened by itself, with no file
 * (spec section 15): the two ways to begin - free, an empty project the user
 * drops a recording into; guided, the wizard, which asks for the recording
 * and its accompaniment and finds the key - and, under them, a panel of the
 * files opened lately (the user, 2026-11-27: the list had no weight): each
 * a row to press, with what it is (a project of several tracks, a project,
 * a recording), its folder and when it last changed; "Open another file…"
 * and "Clear" at the panel's head. A file opened by any other road (Finder, a drop, the menu)
 * takes the screen away.
 */
class WelcomeOverlay : public juce::Component
{
public:
    static constexpr int kMaxRecent = 5;

    WelcomeOverlay();
    ~WelcomeOverlay() override; // where RecentRow is whole

    /** The newest first; those that are still there are listed, kMaxRecent
     *  at most; `opened`: when each was last opened, as far as known (else a
     *  project's last save is shown, a recording's nothing). */
    void setRecentFiles(const juce::StringArray& paths, const std::map<juce::String, juce::Time>& opened = {});

    /** A recent file's row: what it is, and when it changed as words
     *  ("Today 16:21", "Yesterday 09:05", "11/26"; `now` given for tests). */
    enum class Kind { session, track, audio };
    static Kind kindOf(const juce::File& file);
    static juce::String whenText(juce::Time changed, juce::Time now);

    std::function<void()> onFreeMode;
    std::function<void()> onWizard;
    std::function<void()> onOpenFile;
    std::function<void(const juce::File&)> onOpenRecent;
    /** "Clear", beside the list of recent files, was pressed. */
    std::function<void()> onClearRecent;
    /** Another interface size (100, 150, 200) was picked, top right. */
    std::function<void(int percent)> onUiScaleChanged;

    /** Another backdrop was picked, at the bottom (WelcomeBackdrop.h). */
    std::function<void(const juce::String& name)> onBackdropChanged;
    /** Shows the backdrop in use, without a callback. */
    void setBackdrop(const juce::String& name);
    welcomebackdrop::Choice& backdropPicker() { return backdropChoice; }
    bool backdropFading() const { return backdrop.fading(); } // tests

    /** Shows the interface size in use, without a callback. */
    void setUiScale(int percent) { scaleChoice.setPercent(percent); }

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

    // For tests and screenshots.
    juce::Button& freeCard() { return freeModeCard; }
    juce::Button& wizardCard() { return guidedCard; }
    juce::Button& openButton() { return openFileButton; }
    juce::Button& recentRow(int index);
    wizardui::PressLift& recentLift(int index); // how a row lifts when held (tests)
    juce::String recentWhen(int index) const; // the time a row shows
    juce::Rectangle<int> recentPanelBounds() const { return panel; }
    juce::Button& clearButton() { return clearRecentButton; }
    UiScaleChoice& uiScaleChoice() { return scaleChoice; }
    int recentCount() const { return static_cast<int>(recentButtons.size()); }
    juce::Rectangle<int> cardBounds() const { return card; }
    /** The card's size when nothing squeezes it: what the window must hold. */
    juce::Point<int> naturalCardSize() const;

private:
    void refreshLocalisedText();
    int cardHeight() const;
    int headingWidth() const; // "Recent", as painted
    int backdropLabelWidth() const; // "Background", as painted
    juce::Rectangle<int> footerPill() const; // the glass under "Background" and its samples

    class RecentRow;
    wizardui::ChoiceCard freeModeCard, guidedCard;
    wizardui::PillButton openFileButton;
    wizardui::LinkButton clearRecentButton;
    UiScaleChoice scaleChoice;
    welcomebackdrop::Choice backdropChoice;
    std::vector<std::unique_ptr<RecentRow>> recentButtons;
    std::vector<juce::File> recentFiles;
    juce::Rectangle<int> card, panel, footer;
    welcomebackdrop::Cache backdrop; // the card's gradient (WelcomeBackdrop.h)
    std::unique_ptr<juce::VBlankAttachment> fadeFrames; // while the backdrop fades
    double fadeLast = 0.0;

    LocalisationWatcher languageWatcher{[this] { refreshLocalisedText(); }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WelcomeOverlay)
};
