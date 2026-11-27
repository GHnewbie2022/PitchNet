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
constexpr int kMessageHeight = 36; // two lines
constexpr int kFooterHeight = 34;
constexpr int kGap = 12;
constexpr int kRowLabelWidth = 124; // "Accompaniment"
constexpr int kChooseWidth = 92;
constexpr int kCardsHeight = 104;
constexpr int kWaitHeight = 90;
constexpr int kCountWidth = 44;      // the number between − and ＋
constexpr int kStepWidth = 34;       // − and ＋
constexpr int kScrollWidth = 8;
constexpr int kDropHeight = 64;      // the box to drop every track in
constexpr int kSingerHeight = 28;    // a singer's name above their rows
constexpr int kIndent = 14;          // a singer's rows, under their name
// The items of a row's menu.
constexpr int kMenuLead = 1, kMenuHarmony = 2, kMenuAddLead = 3, kMenuAddHarmony = 4, kMenuRemove = 5;
constexpr int kMenuSinger = 100; // + the singer's index
} // namespace

WizardOverlay::WizardOverlay(wizard::Model& modelToShow) : model(modelToShow)
{
    setWantsKeyboardFocus(true);
    for (int row = 0; row < kLinesShown; ++row)
    {
        auto* button = chooseVoices.add(new wizardui::PillButton());
        button->onClick = [this, row]
        {
            const auto shown = lines();
            const auto line = static_cast<size_t>(firstLine + row);
            if (onChooseVoice && line < shown.size() && shown[line].voice >= 0)
                onChooseVoice(shown[line].voice);
        };
        addChildComponent(button);
    }
    fewerVoices.setButtonText(juce::String::fromUTF8("\u2212"));
    moreVoices.setButtonText("+");
    fewerVoices.onClick = [this]
    {
        if (onSingerCount && model.singerCount() > 1)
            onSingerCount(model.singerCount() - 1);
    };
    moreVoices.onClick = [this]
    {
        if (onSingerCount)
            onSingerCount(model.singerCount() + 1);
    };
    chooseFiles.onClick = [this]
    {
        if (onChooseFiles)
            onChooseFiles();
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
    for (auto* child : std::initializer_list<juce::Component*>{&fewerVoices, &moreVoices, &chooseFiles, &voiceScroll,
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
    chooseFiles.setButtonText(TR("wizard.choose_files"));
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
        return filesFixedHeight() + linesHeight();
    case wizard::Page::analysing:
        return kPad + kWaitHeight + kPad;
    case wizard::Page::keyCheck:
        return kPad + keyCheck.getPreferredHeight() + kPad;
    case wizard::Page::nextStep:
        return kPad + kTitleHeight + kGap + kCardsHeight + kPad;
    }
    return 200;
}

bool WizardOverlay::namesSingers() const
{
    return !model.existingProject && (model.singerCount() >= 2 || model.hasUnplaced());
}

std::vector<WizardOverlay::Line> WizardOverlay::lines() const
{
    std::vector<Line> all;
    if (model.existingProject)
    {
        const int rows = std::max(1, static_cast<int>(model.existingVoiceNames.size()));
        for (int index = 0; index < rows; ++index)
            all.push_back({index, 0});
        return all;
    }
    // The rows are singer by singer (wizard::Model keeps them so).
    int singer = -2;
    for (int index = 0; index < model.voiceCount(); ++index)
    {
        if (namesSingers() && model.singerOf(index) != singer)
        {
            singer = model.singerOf(index);
            all.push_back({-1, singer});
        }
        all.push_back({index, model.singerOf(index)});
    }
    return all;
}

int WizardOverlay::lineHeight(const Line& line) { return line.voice < 0 ? kSingerHeight : kRowHeight; }

int WizardOverlay::hintHeight() const { return asksCount() ? 0 : kHintHeight; }

int WizardOverlay::filesFixedHeight() const
{
    return kPad + kTitleHeight + hintHeight() + kGap + (asksCount() ? kRowHeight + kDropHeight + kGap : 0) +
           kRowHeight + kGap + kMessageHeight + kGap + kFooterHeight + kPad;
}

int WizardOverlay::linesHeight() const
{
    int total = 0;
    for (const auto& line : lines())
        total += lineHeight(line);
    const int room = std::max(kRowHeight, std::min(kRowHeight * kLinesShown, getHeight() - 24 - filesFixedHeight()));
    return std::min(total, room);
}

int WizardOverlay::linesShown() const
{
    const auto all = lines();
    int shown = 0, used = 0;
    for (size_t line = static_cast<size_t>(std::max(0, firstLine)); line < all.size() && shown < kLinesShown; ++line)
    {
        used += lineHeight(all[line]);
        if (used > linesHeight())
            break;
        ++shown;
    }
    return shown;
}

int WizardOverlay::maxFirstLine() const
{
    const auto all = lines();
    int first = static_cast<int>(all.size()), used = 0, count = 0;
    while (first > 0 && count < kLinesShown && used + lineHeight(all[static_cast<size_t>(first - 1)]) <= linesHeight())
    {
        used += lineHeight(all[static_cast<size_t>(--first)]);
        ++count;
    }
    return first;
}

juce::Rectangle<int> WizardOverlay::filesTop() const
{
    auto area = card.reduced(kPad);
    area.removeFromTop(kTitleHeight + hintHeight() + kGap);
    return area;
}

juce::Rectangle<int> WizardOverlay::countRow() const
{
    return asksCount() ? filesTop().removeFromTop(kRowHeight) : juce::Rectangle<int>();
}

juce::Rectangle<int> WizardOverlay::dropBoxBounds() const
{
    if (!asksCount())
        return {};
    auto area = filesTop();
    area.removeFromTop(kRowHeight);
    return area.removeFromTop(kDropHeight);
}

juce::Rectangle<int> WizardOverlay::voicesArea() const
{
    auto area = filesTop();
    if (asksCount())
        area.removeFromTop(kRowHeight + kDropHeight + kGap);
    return area.removeFromTop(linesHeight());
}

juce::Rectangle<int> WizardOverlay::lineBounds(int line) const
{
    if (line < firstLine || line >= firstLine + linesShown())
        return {};
    const auto all = lines();
    auto area = voicesArea();
    if (scrolls())
        area.removeFromRight(kScrollWidth + 4);
    for (int above = firstLine; above < line; ++above)
        area.removeFromTop(lineHeight(all[static_cast<size_t>(above)]));
    return area.withHeight(lineHeight(all[static_cast<size_t>(line)]));
}

juce::Rectangle<int> WizardOverlay::voiceRow(int index) const
{
    const auto all = lines();
    for (size_t line = 0; line < all.size(); ++line)
        if (all[line].voice == index && index >= 0)
            return lineBounds(static_cast<int>(line));
    return {};
}

juce::Rectangle<int> WizardOverlay::singerLineBounds(int singer) const
{
    const auto all = lines();
    for (size_t line = 0; line < all.size(); ++line)
        if (all[line].voice < 0 && all[line].singer == singer)
            return lineBounds(static_cast<int>(line));
    return {};
}

int WizardOverlay::rowAt(juce::Point<int> position) const
{
    const auto all = lines();
    for (int line = firstLine; line < firstLine + linesShown(); ++line)
        if (all[static_cast<size_t>(line)].voice >= 0 && lineBounds(line).contains(position))
            return all[static_cast<size_t>(line)].voice;
    return -1;
}

juce::Rectangle<int> WizardOverlay::backingRow() const
{
    const auto voices = voicesArea();
    return voices.withY(voices.getBottom()).withHeight(kRowHeight);
}

juce::Button& WizardOverlay::chooseVoiceButton(int index)
{
    const auto all = lines();
    for (size_t line = 0; line < all.size(); ++line)
        if (all[line].voice == index)
            return *chooseVoices[juce::jlimit(0, kLinesShown - 1, static_cast<int>(line) - firstLine)];
    return *chooseVoices[0];
}

void WizardOverlay::scrollLinesTo(int first)
{
    first = juce::jlimit(0, maxFirstLine(), first);
    if (first == firstLine)
        return;
    firstLine = first;
    refresh();
}

void WizardOverlay::scrollBarMoved(juce::ScrollBar*, double newRangeStart)
{
    scrollLinesTo(static_cast<int>(std::lround(newRangeStart)));
}

void WizardOverlay::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    if (model.page == wizard::Page::files && scrolls() &&
        voicesArea().contains(event.getPosition()) && wheel.deltaY != 0.0f)
    {
        scrollLinesTo(firstLine + (wheel.deltaY < 0.0f ? 1 : -1));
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
    firstLine = juce::jlimit(0, maxFirstLine(), firstLine);
    const auto all = lines();
    for (int row = 0; row < kLinesShown; ++row)
    {
        const auto line = static_cast<size_t>(firstLine + row);
        // An open project's leads too: one chosen again is analysed anew
        // (the user, 2026-11-27). A singer's name has none.
        chooseVoices[row]->setVisible(files && row < linesShown() && all[line].voice >= 0 &&
                                      (!model.existingProject || !model.existingVoiceNames.empty()));
    }
    fewerVoices.setVisible(files && asksCount());
    moreVoices.setVisible(files && asksCount());
    chooseFiles.setVisible(files && asksCount());
    fewerVoices.setEnabled(model.singerCount() > 1);
    const bool scrolling = files && scrolls();
    voiceScroll.setVisible(scrolling);
    if (scrolling)
    {
        voiceScroll.setRangeLimits(0.0, lineCount(), juce::dontSendNotification);
        voiceScroll.setCurrentRange(firstLine, linesShown(), juce::dontSendNotification);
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
        for (int row = 0; row < kLinesShown; ++row)
            chooseVoices[row]->setBounds(lineBounds(firstLine + row).removeFromRight(kChooseWidth).reduced(0, 4));
        if (asksCount())
        {
            auto count = countRow();
            count.removeFromLeft(kRowLabelWidth);
            fewerVoices.setBounds(count.removeFromLeft(kStepWidth).reduced(0, 4));
            count.removeFromLeft(kCountWidth);
            moreVoices.setBounds(count.removeFromLeft(kStepWidth).reduced(0, 4));
            // "Choose files…" in the box, under its words.
            auto box = dropBoxBounds().reduced(0, 10);
            box.removeFromTop(box.getHeight() / 2);
            chooseFiles.setBounds(box.withSizeKeepingCentre(150, std::min(box.getHeight(), 28)));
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
        if (hintHeight() > 0)
            g.drawFittedText(TR("wizard.files_hint_project"), area.removeFromTop(hintHeight()),
                             juce::Justification::centredLeft, 1, 0.85f);
        const auto row = [&](juce::Rectangle<int> bounds, const juce::String& label, const juce::String& name,
                             const juce::String& empty, bool chooser, bool listed = false, int indent = 0)
        {
            g.setColour(wizardui::kText);
            g.setFont(AppFont::getFont(14.0f));
            g.drawFittedText(label, bounds.removeFromLeft(kRowLabelWidth).withTrimmedRight(8).withTrimmedLeft(indent),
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
            g.drawFittedText(TR("wizard.singer_count"), count.removeFromLeft(kRowLabelWidth).withTrimmedRight(8),
                             juce::Justification::centredLeft, 1, 0.8f);
            count.removeFromLeft(kStepWidth);
            g.setFont(AppFont::getBoldFont(15.0f));
            g.drawText(juce::String(model.singerCount()), count.removeFromLeft(kCountWidth),
                       juce::Justification::centred, false);
            // The box to drop every track in: dashed, lit while files are
            // dragged over the window.
            const auto box = dropBoxBounds().toFloat().reduced(1.0f);
            if (dragOver)
            {
                g.setColour(wizardui::kChosen.withAlpha(0.10f));
                g.fillRoundedRectangle(box, wizardui::kCorner);
            }
            juce::Path edge, dashed;
            edge.addRoundedRectangle(box, wizardui::kCorner);
            const float dashes[] = {6.0f, 5.0f};
            juce::PathStrokeType(dragOver ? 2.0f : 1.4f).createDashedStroke(dashed, edge, dashes, 2);
            g.setColour(dragOver ? wizardui::kChosen : wizardui::kOutline.brighter(0.25f));
            g.fillPath(dashed);
            auto words = dropBoxBounds().reduced(12, 10);
            g.setColour(dragOver ? wizardui::kChosen : wizardui::kText);
            g.setFont(AppFont::getFont(14.5f));
            g.drawFittedText(TR("wizard.drop_all"), words.removeFromTop(words.getHeight() / 2),
                             juce::Justification::centred, 1, 0.85f);
        }
        const auto all = lines();
        const bool chooser = !model.existingProject || !model.existingVoiceNames.empty();
        for (int line = firstLine; line < firstLine + linesShown(); ++line)
        {
            const auto [index, singer] = all[static_cast<size_t>(line)];
            auto bounds = lineBounds(line);
            if (index < 0)
            {
                // A singer's name, a line after it.
                const auto name = singer < 0 ? TR("wizard.singer_unknown")
                                  : model.singerNames[static_cast<size_t>(singer)].isNotEmpty()
                                      ? model.singerNames[static_cast<size_t>(singer)]
                                      : TR("wizard.singer_n").replace("{n}", juce::String(singer + 1));
                const auto font = AppFont::getBoldFont(14.0f);
                g.setFont(font);
                g.setColour(singer < 0 ? APP_COLOR_ALERT_WARNING : wizardui::kText);
                const auto text = bounds.withTrimmedTop(8);
                const int width = std::min(text.getWidth() - 20,
                                           static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(font, name))) + 2);
                g.drawText(name, text.withWidth(width), juce::Justification::centredLeft, true);
                g.setColour(wizardui::kOutline);
                g.fillRect(juce::Rectangle<int>(text.getX() + width + 10, text.getCentreY(),
                                                std::max(0, text.getRight() - (text.getX() + width + 10)), 1));
                continue;
            }
            juce::String name;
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
            // A new project's rows: "Lead", "Lead 2", "Harmony"... and ▾:
            // the name is a menu.
            auto label = rowName(index);
            if (!model.existingProject)
                label << juce::String::fromUTF8(" \xe2\x96\xbe");
            row(bounds, label, name, TR("wizard.drop_here"), chooser, false, namesSingers() ? kIndent : 0);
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
        g.drawFittedText(message, area.removeFromTop(kMessageHeight), juce::Justification::centredLeft, 2, 0.9f);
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

juce::String WizardOverlay::rowName(int index) const
{
    if (model.existingProject)
        return static_cast<int>(model.existingVoiceNames.size()) <= 1 ? TR("wizard.voice") : TR("wizard.voice_n").replace("{n}", juce::String(index + 1));
    auto name = TR(model.roleOf(index) == wizard::VoiceRole::harmony ? "wizard.harmony" : "wizard.lead");
    if (model.countInRole(index) > 1)
        name << " " << juce::String(model.numberInRole(index));
    return name;
}

juce::String WizardOverlay::sortedMessage(const std::vector<wizard::DroppedFile>& files,
                                         const wizard::DropSorted& sorted)
{
    const int singers = std::max(1, static_cast<int>(sorted.singerNames.size()));
    const auto nameOf = [&](int singer)
    {
        const auto& name = sorted.singerNames[static_cast<size_t>(singer)];
        return name.isNotEmpty() ? name : TR("wizard.singer_n").replace("{n}", juce::String(singer + 1));
    };
    juce::StringArray summary, after;
    int unknown = 0;
    for (const int singer : sorted.singers)
        unknown += singer < 0 ? 1 : 0;
    for (int singer = 0; singer < singers; ++singer)
    {
        int leads = 0, harmonies = 0;
        for (size_t n = 0; n < sorted.singers.size(); ++n)
            if (sorted.singers[n] == singer)
                (sorted.roles[n] == wizard::VoiceRole::lead ? leads : harmonies) += 1;
        juce::StringArray parts;
        if (leads > 0)
            parts.add(TR("wizard.sorted_leads").replace("{n}", juce::String(leads)));
        if (harmonies > 0)
            parts.add(TR("wizard.sorted_harmonies").replace("{n}", juce::String(harmonies)));
        const auto joined = parts.joinIntoString(TR("wizard.sep"));
        if (singers >= 2 && joined.isNotEmpty())
            summary.add(TR("wizard.sorted_singer").replace("{name}", nameOf(singer)).replace("{parts}", joined));
        else if (joined.isNotEmpty())
            summary.add(joined);
        if (leads == 0 && (singers >= 2 || !sorted.voices.empty()))
            after.add(TR("wizard.sorted_no_lead").replace("{name}", singers >= 2 ? nameOf(singer) : TR("wizard.lead")));
    }
    summary.add(sorted.accompaniment >= 0 ? TR("wizard.sorted_band") : TR("wizard.sorted_no_band"));
    auto said = TR("wizard.sorted").replace("{summary}", summary.joinIntoString(TR("wizard.sep_major")));
    if (unknown > 0)
        after.add(TR("wizard.sorted_unknown").replace("{n}", juce::String(unknown)));
    if (!sorted.morePeople.empty())
    {
        juce::StringArray names;
        for (const auto& name : sorted.morePeople)
            names.add(name);
        after.add(TR("wizard.sorted_more_people")
                      .replace("{n}", juce::String(static_cast<int>(sorted.morePeople.size())))
                      .replace("{names}", names.joinIntoString(TR("wizard.sep"))));
    }
    if (!sorted.leftOut.empty())
    {
        juce::StringArray names;
        for (const int i : sorted.leftOut)
            names.add(files[static_cast<size_t>(i)].file.getFileName());
        after.add(TR("wizard.sorted_left_out").replace("{files}", names.joinIntoString(", ")));
    }
    for (const auto& line : after)
        said << " " << line;
    return said;
}

juce::Rectangle<int> WizardOverlay::voiceLabelBounds(int index) const
{
    if (model.existingProject)
        return {};
    auto row = voiceRow(index);
    if (row.isEmpty())
        return row;
    if (namesSingers())
        row.removeFromLeft(kIndent);
    // The name and its ▾, as wide as they are.
    const auto label = rowName(index) + juce::String::fromUTF8(" \xe2\x96\xbe");
    const int width = static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(AppFont::getFont(14.0f), label)));
    return row.removeFromLeft(std::min(kRowLabelWidth - 8 - (namesSingers() ? kIndent : 0), width + 6)).reduced(0, 6);
}

void WizardOverlay::mouseMove(const juce::MouseEvent& event)
{
    bool onName = false;
    if (model.page == wizard::Page::files && !model.existingProject)
        for (const auto& line : lines())
            onName = onName || (line.voice >= 0 && voiceLabelBounds(line.voice).contains(event.getPosition()));
    setMouseCursor(onName ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

void WizardOverlay::mouseUp(const juce::MouseEvent& event)
{
    if (model.page != wizard::Page::files || model.existingProject)
        return;
    for (const auto& line : lines())
        if (line.voice >= 0 && voiceLabelBounds(line.voice).contains(event.getPosition()))
        {
            showRowMenu(line.voice);
            return;
        }
}

juce::PopupMenu WizardOverlay::rowMenu(int index) const
{
    juce::PopupMenu menu;
    using Kind = RowChoice::Kind;
    const auto offered = [&](Kind kind, int singer = -1) { return model.canChoose(index, {kind, singer}); };
    const bool lead = model.roleOf(index) == wizard::VoiceRole::lead;
    menu.addItem(kMenuLead, TR("wizard.lead"), lead || offered(Kind::lead), lead);
    menu.addItem(kMenuHarmony, TR("wizard.harmony"), !lead || offered(Kind::harmony), !lead);
    if (model.singerCount() >= 2)
    {
        menu.addSeparator();
        menu.addSectionHeader(TR("wizard.menu_singer"));
        for (int singer = 0; singer < model.singerCount(); ++singer)
        {
            const auto& name = model.singerNames[static_cast<size_t>(singer)];
            menu.addItem(kMenuSinger + singer,
                         name.isNotEmpty() ? name : TR("wizard.singer_n").replace("{n}", juce::String(singer + 1)),
                         true, model.singerOf(index) == singer);
        }
    }
    menu.addSeparator();
    menu.addItem(kMenuAddLead, TR("wizard.add_lead"), offered(Kind::addLead));
    menu.addItem(kMenuAddHarmony, TR("wizard.add_harmony"), offered(Kind::addHarmony));
    menu.addItem(kMenuRemove, TR("wizard.remove_row"), offered(Kind::remove));
    return menu;
}

std::optional<WizardOverlay::RowChoice> WizardOverlay::choiceForMenuItem(int itemId)
{
    using Kind = RowChoice::Kind;
    switch (itemId)
    {
    case kMenuLead: return RowChoice{Kind::lead, -1};
    case kMenuHarmony: return RowChoice{Kind::harmony, -1};
    case kMenuAddLead: return RowChoice{Kind::addLead, -1};
    case kMenuAddHarmony: return RowChoice{Kind::addHarmony, -1};
    case kMenuRemove: return RowChoice{Kind::remove, -1};
    default: break;
    }
    if (itemId >= kMenuSinger)
        return RowChoice{Kind::singer, itemId - kMenuSinger};
    return std::nullopt;
}

void WizardOverlay::showRowMenu(int index)
{
    const auto where = voiceLabelBounds(index);
    juce::Component::SafePointer<WizardOverlay> safeThis(this);
    rowMenu(index).showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(localAreaToGlobal(where)),
                                 [safeThis, index](int itemId)
                                 {
                                     if (safeThis == nullptr || !safeThis->onRowChoice)
                                         return;
                                     if (const auto choice = choiceForMenuItem(itemId))
                                         safeThis->onRowChoice(index, *choice);
                                 });
}

void WizardOverlay::setDragOver(bool over)
{
    over = over && model.page == wizard::Page::files && asksCount();
    if (over == dragOver)
        return;
    dragOver = over;
    repaint();
}

bool WizardOverlay::takeDroppedFiles(const juce::Array<juce::File>& files, juce::Point<int> position)
{
    setDragOver(false);
    if (model.page != wizard::Page::files || files.isEmpty())
        return false;
    if (!model.existingProject && onFilesDropped)
    {
        // One file on a row is that row's; anything else is sorted.
        if (files.size() == 1 && (rowAt(position) >= 0 || backingRow().contains(position)))
            return takeDroppedFile(files.getFirst(), position);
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
        // A new project's: the first row with none, unless on a row.
        // An open project's: only on a lead's row (it would replace it).
        if (!model.existingProject)
            voice = model.firstVoiceMissing();
        if (const int under = rowAt(position); under >= 0 && (!model.existingProject || !model.existingVoiceNames.empty()))
            voice = under;
    }
    onFileDropped(file, voice);
    return true;
}
