#include "WizardOverlay.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr int kWidth = 660;
constexpr int kPad = 24;
constexpr int kTitleHeight = 28;
constexpr int kHintHeight = 22;
constexpr int kRowHeight = 38;
constexpr int kTickHeight = 28;
constexpr int kMessageHeight = 22;
constexpr int kFooterHeight = 34;
constexpr int kGap = 12;
constexpr int kRowLabelWidth = 124; // "Accompaniment"
constexpr int kChooseWidth = 92;
constexpr int kCardsHeight = 104;
constexpr int kWaitHeight = 90;
constexpr int kCountWidth = 44;      // the number between − and ＋
constexpr int kStepWidth = 34;       // − and ＋
constexpr int kScrollWidth = 8;
} // namespace

WizardOverlay::WizardOverlay(wizard::Model& modelToShow) : model(modelToShow)
{
    setWantsKeyboardFocus(true);
    for (int row = 0; row < kVoiceRowsShown; ++row)
    {
        auto* button = chooseVoices.add(new wizardui::PillButton());
        button->onClick = [this, row]
        {
            if (onChooseVoice)
                onChooseVoice(firstVoice + row);
        };
        addChildComponent(button);
    }
    fewerVoices.setButtonText(juce::String::fromUTF8("\u2212"));
    moreVoices.setButtonText("+");
    fewerVoices.onClick = [this]
    {
        if (onVoiceCount && model.voiceCount() > 1)
            onVoiceCount(model.voiceCount() - 1);
    };
    moreVoices.onClick = [this]
    {
        if (onVoiceCount)
            onVoiceCount(model.voiceCount() + 1);
    };
    voiceScroll.setAutoHide(false);
    voiceScroll.addListener(this);
    chooseBacking.onClick = [this]
    {
        if (onChooseBacking)
            onChooseBacking();
    };
    cancel.onClick = [this]
    {
        if (onCancel)
            onCancel();
    };
    start.onClick = [this]
    {
        if (onStart)
            onStart();
    };
    referenceBox.onChange = [this]
    {
        // The reference tracks in order, then "no accompaniment"; a file
        // chosen here, when it is none of them, is the last and stays.
        const int chosen = referenceBox.getSelectedId();
        const int count = static_cast<int>(model.references.size());
        if (!onChooseReference)
            return;
        if (chosen >= 1 && chosen <= count)
            onChooseReference(model.references[static_cast<size_t>(chosen - 1)].id);
        else if (chosen == count + 1)
            onChooseReference({});
    };
    alignedToggle.setClickingTogglesState(true);
    alignedToggle.onClick = [this]
    {
        if (onAligned)
            onAligned(alignedToggle.getToggleState());
    };
    manual.onClick = [this]
    {
        if (onManual)
            onManual();
    };
    automatic.setEnabled(false); // the rules are not written yet
    keyCheck.setModel(&model);
    for (auto* child : std::initializer_list<juce::Component*>{&fewerVoices, &moreVoices, &voiceScroll,
                                                               &chooseBacking, &cancel, &start, &alignedToggle,
                                                               &referenceBox, &keyCheck, &manual, &automatic})
        addChildComponent(child);
    refreshLocalisedText();
}

WizardOverlay::~WizardOverlay() { stopTimer(); }

void WizardOverlay::refreshLocalisedText()
{
    for (auto* button : chooseVoices)
        button->setButtonText(TR("wizard.choose"));
    chooseBacking.setButtonText(TR("wizard.choose"));
    cancel.setButtonText(TR("dialog.cancel"));
    start.setButtonText(TR("wizard.start"));
    alignedToggle.setTitle(TR("wizard.aligned"));
    manual.setTexts(TR("wizard.manual"), TR("wizard.manual_detail"));
    automatic.setTexts(TR("wizard.auto"), TR("wizard.auto_detail"));
    refresh();
}

int WizardOverlay::cardHeight() const
{
    switch (model.page)
    {
    case wizard::Page::files:
        return kPad + kTitleHeight + kHintHeight + kGap + (asksCount() ? kRowHeight : 0) +
               kRowHeight * (voiceRowsShown() + 1) + kGap + kMessageHeight + kGap + kFooterHeight +
               kPad;
    case wizard::Page::analysing:
        return kPad + kWaitHeight + kPad;
    case wizard::Page::keyCheck:
        return kPad + keyCheck.getPreferredHeight() + kPad;
    case wizard::Page::nextStep:
        return kPad + kTitleHeight + kGap + kCardsHeight + kPad;
    }
    return 200;
}

int WizardOverlay::voiceRows() const
{
    return model.existingProject ? std::max(1, static_cast<int>(model.existingVoiceNames.size()))
                                 : model.voiceCount();
}

juce::Rectangle<int> WizardOverlay::filesTop() const
{
    auto area = card.reduced(kPad);
    area.removeFromTop(kTitleHeight + kHintHeight + kGap);
    return area;
}

juce::Rectangle<int> WizardOverlay::countRow() const
{
    return asksCount() ? filesTop().removeFromTop(kRowHeight) : juce::Rectangle<int>();
}

juce::Rectangle<int> WizardOverlay::voicesArea() const
{
    auto area = filesTop();
    if (asksCount())
        area.removeFromTop(kRowHeight);
    return area.removeFromTop(kRowHeight * voiceRowsShown());
}

juce::Rectangle<int> WizardOverlay::voiceRow(int index) const
{
    const int row = index - firstVoice;
    if (index < 0 || index >= voiceRows() || row < 0 || row >= voiceRowsShown())
        return {};
    auto area = voicesArea();
    if (voiceRows() > kVoiceRowsShown)
        area.removeFromRight(kScrollWidth + 4);
    return area.withHeight(kRowHeight).translated(0, row * kRowHeight);
}

juce::Rectangle<int> WizardOverlay::backingRow() const
{
    const auto voices = voicesArea();
    return voices.withY(voices.getBottom()).withHeight(kRowHeight);
}

juce::Button& WizardOverlay::chooseVoiceButton(int index)
{
    return *chooseVoices[juce::jlimit(0, kVoiceRowsShown - 1, index - firstVoice)];
}

void WizardOverlay::scrollVoicesTo(int first)
{
    first = juce::jlimit(0, std::max(0, voiceRows() - kVoiceRowsShown), first);
    if (first == firstVoice)
        return;
    firstVoice = first;
    refresh();
}

void WizardOverlay::scrollBarMoved(juce::ScrollBar*, double newRangeStart)
{
    scrollVoicesTo(static_cast<int>(std::lround(newRangeStart)));
}

void WizardOverlay::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    if (model.page == wizard::Page::files && voiceRows() > kVoiceRowsShown &&
        voicesArea().contains(event.getPosition()) && wheel.deltaY != 0.0f)
    {
        scrollVoicesTo(firstVoice + (wheel.deltaY < 0.0f ? 1 : -1));
        return;
    }
    juce::Component::mouseWheelMove(event, wheel);
}

// Where the accompaniment is named: between its label and "Choose…".
juce::Rectangle<int> WizardOverlay::backingWell() const
{
    auto bounds = backingRow();
    bounds.removeFromLeft(kRowLabelWidth);
    bounds.removeFromRight(kChooseWidth + 10);
    return bounds.reduced(0, 4);
}

void WizardOverlay::refresh()
{
    const auto page = model.page;
    const bool files = page == wizard::Page::files;
    // An open project's leads are the project's: nothing to choose.
    firstVoice = juce::jlimit(0, std::max(0, voiceRows() - kVoiceRowsShown), firstVoice);
    for (int row = 0; row < kVoiceRowsShown; ++row)
        // An open project's leads too: one chosen again is analysed anew
        // (the user, 2026-11-27).
        chooseVoices[row]->setVisible(files && row < voiceRowsShown() &&
                                      (!model.existingProject || !model.existingVoiceNames.empty()));
    fewerVoices.setVisible(files && asksCount());
    moreVoices.setVisible(files && asksCount());
    fewerVoices.setEnabled(model.voiceCount() > 1);
    const bool scrolls = files && voiceRows() > kVoiceRowsShown;
    voiceScroll.setVisible(scrolls);
    if (scrolls)
    {
        voiceScroll.setRangeLimits(0.0, voiceRows(), juce::dontSendNotification);
        voiceScroll.setCurrentRange(firstVoice, kVoiceRowsShown, juce::dontSendNotification);
    }
    chooseBacking.setVisible(files);
    alignedToggle.setVisible(files);
    alignedToggle.setEnabled(model.hasBacking());
    alignedToggle.setToggleState(model.aligned, juce::dontSendNotification);
    // The session's reference tracks, to choose the accompaniment from.
    const bool listed = files && model.offersReferences;
    referenceBox.setVisible(listed);
    if (listed)
    {
        referenceBox.clear(juce::dontSendNotification);
        int id = 1, selected = 0;
        for (const auto& reference : model.references)
        {
            referenceBox.addItem(reference.name, id);
            if (reference.id == model.backingTrackId)
                selected = id;
            ++id;
        }
        referenceBox.addItem(TR("wizard.no_backing"), id);
        if (!model.hasBacking())
            selected = id;
        else if (model.backingTrackId.isEmpty())
        {
            referenceBox.addItem(model.backing.getFileName(), id + 1);
            selected = id + 1;
        }
        referenceBox.setSelectedId(selected, juce::dontSendNotification);
    }
    cancel.setVisible(files);
    start.setVisible(files);
    start.setEnabled(model.canAnalyse());
    keyCheck.setVisible(page == wizard::Page::keyCheck);
    manual.setVisible(page == wizard::Page::nextStep);
    automatic.setVisible(page == wizard::Page::nextStep);
    if (page == wizard::Page::keyCheck)
        keyCheck.refresh();
    visibilityChanged();
    resized();
    repaint();
}

void WizardOverlay::visibilityChanged()
{
    if (isShowing() && model.page == wizard::Page::keyCheck)
        startTimerHz(20);
    else
        stopTimer();
}

void WizardOverlay::timerCallback()
{
    if (onTick)
        onTick();
}

void WizardOverlay::resized()
{
    card = getLocalBounds().withSizeKeepingCentre(juce::jmin(kWidth, getWidth() - 40),
                                                  juce::jmin(cardHeight(), getHeight() - 24));
    auto area = card.reduced(kPad);
    switch (model.page)
    {
    case wizard::Page::files:
    {
        for (int row = 0; row < kVoiceRowsShown; ++row)
            chooseVoices[row]->setBounds(voiceRow(firstVoice + row).removeFromRight(kChooseWidth).reduced(0, 4));
        if (asksCount())
        {
            auto count = countRow();
            count.removeFromLeft(kRowLabelWidth);
            fewerVoices.setBounds(count.removeFromLeft(kStepWidth).reduced(0, 4));
            count.removeFromLeft(kCountWidth);
            moreVoices.setBounds(count.removeFromLeft(kStepWidth).reduced(0, 4));
        }
        voiceScroll.setBounds(voicesArea().removeFromRight(kScrollWidth));
        chooseBacking.setBounds(backingRow().removeFromRight(kChooseWidth).reduced(0, 4));
        referenceBox.setBounds(backingWell());
        // The tick beside the buttons it lets go (the user, 2026-11-27: where
        // the eye already is when about to start).
        auto footer = card.reduced(kPad).removeFromBottom(kFooterHeight);
        start.setBounds(footer.removeFromRight(130));
        footer.removeFromRight(10);
        cancel.setBounds(footer.removeFromRight(96));
        footer.removeFromRight(18);
        const int textWidth = juce::jmin(footer.getWidth() - 44,
                                         static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(
                                             AppFont::getFont(13.5f), TR("wizard.aligned")))) + 4);
        alignedText = footer.removeFromRight(std::max(0, textWidth));
        footer.removeFromRight(4);
        alignedToggle.setBounds(footer.removeFromRight(40).withSizeKeepingCentre(40, kTickHeight));
        break;
    }
    case wizard::Page::keyCheck:
        keyCheck.setBounds(area);
        break;
    case wizard::Page::nextStep:
    {
        area.removeFromTop(kTitleHeight + kGap);
        auto cards = area.removeFromTop(kCardsHeight);
        const int each = (cards.getWidth() - kGap) / 2;
        manual.setBounds(cards.removeFromLeft(each));
        cards.removeFromLeft(kGap);
        automatic.setBounds(cards);
        break;
    }
    case wizard::Page::analysing:
        break;
    }
}

void WizardOverlay::paint(juce::Graphics& g)
{
    wizardui::paintCard(g, getLocalBounds(), card);
    auto area = card.reduced(kPad);
    const auto title = [&](const juce::String& text)
    {
        g.setColour(wizardui::kText);
        g.setFont(AppFont::getBoldFont(17.0f));
        g.drawText(text, area.removeFromTop(kTitleHeight), juce::Justification::centredLeft, true);
    };
    switch (model.page)
    {
    case wizard::Page::files:
    {
        title(TR("wizard.files_title"));
        g.setColour(APP_COLOR_TEXT_MUTED);
        g.setFont(AppFont::getFont(12.5f));
        g.drawFittedText(model.existingProject ? TR("wizard.files_hint_project") : TR("wizard.files_hint"),
                         area.removeFromTop(kHintHeight), juce::Justification::centredLeft, 1, 0.85f);
        const auto row = [&](juce::Rectangle<int> bounds, const juce::String& label, const juce::String& name,
                             const juce::String& empty, bool chooser, bool listed = false)
        {
            g.setColour(wizardui::kText);
            g.setFont(AppFont::getFont(14.0f));
            g.drawFittedText(label, bounds.removeFromLeft(kRowLabelWidth).withTrimmedRight(8),
                             juce::Justification::centredLeft, 1, 0.8f);
            if (listed)
                return; // the list of reference tracks is there instead
            if (chooser)
                bounds.removeFromRight(kChooseWidth + 10);
            const auto well = bounds.reduced(0, 4);
            g.setColour(wizardui::kInset);
            g.fillRoundedRectangle(well.toFloat(), 6.0f);
            g.setColour(name.isEmpty() ? APP_COLOR_TEXT_MUTED : wizardui::kText);
            g.setFont(AppFont::getFont(13.0f));
            g.drawText(name.isEmpty() ? empty : name, well.reduced(10, 0), juce::Justification::centredLeft, true);
        };
        if (asksCount())
        {
            auto count = countRow();
            g.setColour(wizardui::kText);
            g.setFont(AppFont::getFont(14.0f));
            g.drawFittedText(TR("wizard.voice_count"), count.removeFromLeft(kRowLabelWidth).withTrimmedRight(8),
                             juce::Justification::centredLeft, 1, 0.8f);
            count.removeFromLeft(kStepWidth);
            g.setFont(AppFont::getBoldFont(15.0f));
            g.drawText(juce::String(model.voiceCount()), count.removeFromLeft(kCountWidth),
                       juce::Justification::centred, false);
        }
        const int leads = voiceRows();
        for (int index = firstVoice; index < firstVoice + voiceRowsShown(); ++index)
        {
            // A new project's rows: "Lead 1", "Harmony 1"... by role, the
            // name pressed to change it (▾).
            juce::String label;
            if (model.existingProject)
                label = leads == 1 ? TR("wizard.voice") : TR("wizard.voice_n").replace("{n}", juce::String(index + 1));
            else if (leads == 1)
                label = TR("wizard.voice");
            else
                label = TR(model.roleOf(index) == wizard::VoiceRole::harmony ? "wizard.harmony_n" : "wizard.voice_n")
                            .replace("{n}", juce::String(model.numberInRole(index))) +
                        juce::String::fromUTF8(" \xe2\x96\xbe");
            juce::String name;
            const bool chooser = !model.existingProject || !model.existingVoiceNames.empty();
            if (model.existingProject)
            {
                const auto i = static_cast<size_t>(index);
                // One chosen again: the file it will be, marked as such.
                if (i < model.replacements.size() && model.replacements[i] != juce::File{})
                    name = TR("wizard.voice_replaced").replace("{file}", model.replacements[i].getFileName());
                else
                    name = i < model.existingVoiceNames.size() ? model.existingVoiceNames[i] : juce::String();
            }
            else
                name = model.voices[static_cast<size_t>(index)].getFileName();
            row(voiceRow(index), label, name, TR("wizard.drop_here"), chooser);
        }
        row(backingRow(), TR("wizard.backing"), model.backing.getFileName(),
            model.existingProject ? TR("wizard.no_backing") : TR("wizard.drop_here"), true,
            model.offersReferences);
        area.setTop(backingRow().getBottom() + kGap);
        g.setColour(model.hasBacking() ? wizardui::kText : APP_COLOR_TEXT_MUTED);
        g.setFont(AppFont::getFont(13.5f));
        g.drawFittedText(TR("wizard.aligned"), alignedText, juce::Justification::centredLeft, 1, 0.85f);
        g.setColour(APP_COLOR_ALERT_WARNING);
        g.setFont(AppFont::getFont(12.5f));
        g.drawFittedText(message, area.removeFromTop(kMessageHeight), juce::Justification::centredLeft, 1, 0.85f);
        break;
    }
    case wizard::Page::analysing:
        g.setColour(wizardui::kText);
        g.setFont(AppFont::getFont(15.0f));
        g.drawText(TR("wizard.analysing"), area, juce::Justification::centred, true);
        break;
    case wizard::Page::nextStep:
        title(TR("wizard.next_title"));
        break;
    case wizard::Page::keyCheck:
        break;
    }
}

bool WizardOverlay::keyPressed(const juce::KeyPress& key)
{
    // The menu's shortcuts (quit, open, save) stay the menu's; the window
    // lets through those that do not touch the project under the wizard.
    if (key.getModifiers().isCommandDown())
        return false;
    if (key == juce::KeyPress::escapeKey && model.page != wizard::Page::analysing)
    {
        if (onCancel)
            onCancel();
        return true;
    }
    // The space bar is the transport's, on the key check too.
    if (key == juce::KeyPress::spaceKey && model.page == wizard::Page::keyCheck)
    {
        if (keyCheck.onPlayStop)
            keyCheck.onPlayStop();
        return true;
    }
    return true; // nothing under the overlay takes the keyboard
}

juce::Rectangle<int> WizardOverlay::voiceLabelBounds(int index) const
{
    if (model.existingProject || voiceRows() < 2)
        return {};
    auto row = voiceRow(index);
    return row.isEmpty() ? row : row.removeFromLeft(kRowLabelWidth);
}

void WizardOverlay::mouseUp(const juce::MouseEvent& event)
{
    if (model.page != wizard::Page::files || !onToggleRole)
        return;
    for (int index = firstVoice; index < firstVoice + voiceRowsShown(); ++index)
        if (voiceLabelBounds(index).contains(event.getPosition()))
        {
            onToggleRole(index);
            return;
        }
}

bool WizardOverlay::takeDroppedFiles(const juce::Array<juce::File>& files, juce::Point<int> position)
{
    if (model.page != wizard::Page::files || files.isEmpty())
        return false;
    if (files.size() > 1 && !model.existingProject && onFilesDropped)
    {
        onFilesDropped(files);
        return true;
    }
    return takeDroppedFile(files.getFirst(), position);
}

bool WizardOverlay::takeDroppedFile(const juce::File& file, juce::Point<int> position)
{
    if (model.page != wizard::Page::files || !onFileDropped)
        return false;
    int voice = -1; // the accompaniment
    if (!backingRow().contains(position))
    {
        // A new project's: the first lead with none, unless on a lead's row.
        // An open project's: only on a lead's row (it would replace it).
        if (!model.existingProject)
            voice = model.firstVoiceMissing();
        for (int index = firstVoice; index < firstVoice + voiceRowsShown(); ++index)
            if (voiceRow(index).contains(position) && (!model.existingProject || !model.existingVoiceNames.empty()))
                voice = index;
    }
    onFileDropped(file, voice);
    return true;
}
