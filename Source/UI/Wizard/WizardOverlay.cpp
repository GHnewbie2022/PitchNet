#include "WizardOverlay.h"
#include "../../Utils/AppLogger.h"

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
constexpr int kMessageLineHeight = 18;
constexpr int kFooterHeight = 34;
constexpr int kGap = 12;
constexpr int kRowLabelWidth = 124; // "Accompaniment"
constexpr int kChooseWidth = 92;
constexpr int kCardsHeight = 104;
constexpr int kWaitHeight = 90;
constexpr int kScrollWidth = 8;
constexpr int kDropHeight = 64;      // the box to drop every track in
constexpr int kBigDropHeight = 250;  // ... before any file: all the page has
constexpr int kNoteHeight = 26;      // the reminder under it
constexpr int kPreviewButton = 40;   // ▶／■
constexpr int kSingerHeight = 28;    // a singer's name above their rows
constexpr int kNameLineY = 18;       // ... its line, from the top (the name's middle)
constexpr int kBackingGap = kSingerHeight; // the accompaniment's line above it, as spaced
constexpr int kIndent = 14;          // a singer's rows, under their name
constexpr int kTidyGap = 6;          // "tidy track names" over the buttons
constexpr int kCancelWidth = 96, kStartWidth = 130, kButtonGap = 10; // with no tick over them, and their shares
constexpr int kMinButtonsWidth = 170; // the two, under ticks narrower than that
// The items of a row's menu.
constexpr int kMenuLead = 1, kMenuHarmony = 2, kMenuAddLead = 3, kMenuAddHarmony = 4, kMenuRemove = 5,
              kMenuNewSinger = 6, kMenuDubbing = 7, kMenuAddDubbing = 8;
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
    chooseFiles.onClick = [this]
    {
        if (onChooseFiles)
            onChooseFiles();
    };
    preview.onClick = [this]
    {
        if (onPreviewPlayStop)
            onPreviewPlayStop();
        refresh();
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
    alignedToggle.onClick = [this]
    {
        // Said of the accompaniment there is: Start follows at once.
        model.aligned = alignedToggle.getToggleState() && model.hasBacking();
        refresh();
        if (onAligned)
            onAligned(model.aligned);
    };
    tidyToggle.onClick = [this] { setTidy(tidyToggle.getToggleState()); };
    manual.onClick = [this]
    {
        if (onManual)
            onManual();
    };
    automatic.setEnabled(false); // the rules are not written yet
    keyCheck.setModel(&model);
    for (auto* child : std::initializer_list<juce::Component*>{&chooseFiles, &preview, &voiceScroll,
                                                               &chooseBacking, &cancel, &start, &alignedToggle, &tidyToggle,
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
    tidyToggle.setTitle(tidyTitle(model));
    manual.setTexts(TR("wizard.manual"), TR("wizard.manual_detail"));
    automatic.setTexts(TR("wizard.auto"), TR("wizard.auto_detail"));
    refresh();
}

int WizardOverlay::cardHeight() const
{
    switch (model.page)
    {
    case wizard::Page::files:
        if (emptyStart())
            // The box, the reminder, the buttons: nothing kept empty under
            // them (the user, 2026-11-28: it sat high, a gap below); a
            // message, when there is one, under the reminder.
            return kPad + filesHeading() + kBigDropHeight + kNoteHeight +
                   (shownMessage().isEmpty() ? 0 : messageHeight()) + kGap + ticksHeight() + kFooterHeight + kPad;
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

int WizardOverlay::hintHeight() const { return takesDrops() ? 0 : kHintHeight; }

// A new project's page has no title: the box says what to do, and its
// button is "Choose files…" already (the user, 2026-11-28). An open
// project's page keeps its title and hint.
int WizardOverlay::filesHeading() const { return takesDrops() ? 0 : kTitleHeight + hintHeight() + kGap; }

int WizardOverlay::filesFixedHeight() const
{
    return kPad + filesHeading() + (takesDrops() ? kDropHeight + kGap : 0) + kBackingGap +
           kRowHeight + kGap + messageHeight() + kGap + ticksHeight() + kFooterHeight + kPad;
}

// The ticks, one over the other right over "Start" - "tidy track names",
// then "they start together" - as an "I agree" over a sign-up's button (the
// user, 2026-12-01: up by the box, they were out of place; ticked, the
// button beside them lights). An open project's page: its one tick, there too.
int WizardOverlay::tickRows() const
{
    if (model.page != wizard::Page::files)
        return 0;
    return (takesDrops() ? 1 : 0) + (emptyStart() ? 0 : 1);
}

int WizardOverlay::ticksHeight() const { return tickRows() == 0 ? 0 : tickRows() * kTickHeight + kTidyGap; }

// The buttons together, and the ticks over them: as wide as the widest tick
// and its words, so the two are one block (the user, 2026-12-01: narrower
// words over the buttons looked untidy) - never too narrow for the buttons.
int WizardOverlay::buttonsWidth() const
{
    int widest = 0;
    if (model.page == wizard::Page::files && takesDrops())
        widest = tidyToggle.idealWidth();
    if (model.page == wizard::Page::files && !emptyStart())
        widest = std::max(widest, alignedToggle.idealWidth());
    return widest > 0 ? std::max(kMinButtonsWidth, widest) : kCancelWidth + kButtonGap + kStartWidth;
}

juce::Rectangle<int> WizardOverlay::ticksArea() const
{
    auto area = card.reduced(kPad);
    area.removeFromBottom(kFooterHeight + kTidyGap);
    area = area.removeFromBottom(tickRows() * kTickHeight);
    return area.removeFromRight(std::min(area.getWidth(), buttonsWidth()));
}

juce::String WizardOverlay::shownMessage() const
{
    auto shown = message;
    const auto add = [&](const juce::String& note)
    {
        if (note.isNotEmpty() && !shown.contains(note))
            shown = shown.isEmpty() ? note : shown + "\n" + note;
    };
    if (model.existingProject && leadUnsaved)
        for (size_t i = 0; i < model.replacements.size(); ++i)
            if (model.replacements[i] != juce::File{} && leadUnsaved(static_cast<int>(i)))
                add(TR("wizard.voice_unsaved").replace("{n}", juce::String(static_cast<int>(i) + 1)));
    add(liveNote);
    return shown;
}

int WizardOverlay::messageHeight() const
{
    const auto shown = shownMessage();
    const int width = std::max(100, std::min(kWidth, getWidth() - 40) - 2 * kPad);
    if (width != heightWidth || shown != heightOf)
    {
        int count = 0;
        for (const auto& line : juce::StringArray::fromLines(shown))
            count += std::max(1, static_cast<int>(std::ceil(
                                     juce::GlyphArrangement::getStringWidth(AppFont::getFont(12.5f), line) / width)));
        heightOf = shown;
        heightWidth = width;
        heightLines = count;
    }
    return std::max(kMessageHeight, heightLines * kMessageLineHeight);
}

void WizardOverlay::setTidy(bool tidy)
{
    model.tidyTrackNames = tidy;
    tidyToggle.setToggleState(tidy, juce::dontSendNotification);
    repaint();
    if (onTidyNames)
        onTidyNames(tidy);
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
    const int room = linesHeight();
    int shown = 0, used = 0;
    for (size_t line = static_cast<size_t>(std::max(0, firstLine)); line < all.size() && shown < kLinesShown; ++line)
    {
        used += lineHeight(all[line]);
        if (used > room)
            break;
        ++shown;
    }
    return shown;
}

int WizardOverlay::maxFirstLine() const
{
    const auto all = lines();
    const int room = linesHeight();
    int first = static_cast<int>(all.size()), used = 0, count = 0;
    while (first > 0 && count < kLinesShown && used + lineHeight(all[static_cast<size_t>(first - 1)]) <= room)
    {
        used += lineHeight(all[static_cast<size_t>(--first)]);
        ++count;
    }
    return first;
}

juce::Rectangle<int> WizardOverlay::filesTop() const
{
    auto area = card.reduced(kPad);
    area.removeFromTop(filesHeading());
    return area;
}


juce::Rectangle<int> WizardOverlay::dropBoxBounds() const
{
    if (!takesDrops())
        return {};
    return filesTop().removeFromTop(emptyStart() ? kBigDropHeight : kDropHeight);
}

juce::Rectangle<int> WizardOverlay::alignNoteBounds() const
{
    if (!emptyStart())
        return {};
    auto area = filesTop();
    area.removeFromTop(kBigDropHeight);
    return area.removeFromTop(kNoteHeight);
}

double WizardOverlay::previewLength() const
{
    double longest = 0.0;
    for (const auto& file : model.previewFiles())
        if (const auto found = model.peaks.find(file.getFullPathName()); found != model.peaks.end())
            longest = std::max(longest, static_cast<double>(found->second.size()) / referenceaudio::kPeaksPerSecond);
    return longest;
}

// The bar's columns: the loudest of the accompaniment, and of the voices,
// in each - made again only when the files, their peaks or the bar change.
void WizardOverlay::rebuildWave()
{
    const auto files = model.previewFiles();
    juce::String key = juce::String(previewBar.getWidth());
    for (const auto& file : files)
    {
        const auto found = model.peaks.find(file.getFullPathName());
        key << "|" << file.getFullPathName() << ":" << (found == model.peaks.end() ? 0 : (int) found->second.size());
    }
    if (key == waveFor)
        return;
    waveFor = key;
    const int columns = std::max(0, previewBar.getWidth());
    waveBand.assign(static_cast<size_t>(columns), 0.0f);
    waveVoices.assign(static_cast<size_t>(columns), 0.0f);
    const double length = previewLength();
    if (columns == 0 || length <= 0.0)
        return;
    const double perColumn = length * referenceaudio::kPeaksPerSecond / columns;
    for (const auto& file : files)
    {
        const auto found = model.peaks.find(file.getFullPathName());
        if (found == model.peaks.end())
            continue;
        auto& into = file == model.backing ? waveBand : waveVoices;
        const auto& p = found->second;
        for (int c = 0; c < columns; ++c)
        {
            const auto from = static_cast<size_t>(c * perColumn);
            const auto to = std::min(p.size(), static_cast<size_t>((c + 1) * perColumn) + 1);
            for (size_t i = from; i < to; ++i)
                into[static_cast<size_t>(c)] = std::max(into[static_cast<size_t>(c)], p[i]);
        }
    }
}

juce::Rectangle<int> WizardOverlay::voicesArea() const
{
    auto area = filesTop();
    if (takesDrops())
        area.removeFromTop(kDropHeight + kGap);
    if (emptyStart())
        return area.withHeight(0);
    return area.removeFromTop(linesHeight());
}

juce::Rectangle<int> WizardOverlay::lineBounds(int line) const
{
    if (emptyStart())
        return {}; // no rows yet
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
    if (emptyStart())
        return -1; // no rows shown yet
    const auto all = lines();
    for (int line = firstLine; line < firstLine + linesShown(); ++line)
        if (all[static_cast<size_t>(line)].voice >= 0 && lineBounds(line).contains(position))
            return all[static_cast<size_t>(line)].voice;
    return -1;
}

juce::Rectangle<int> WizardOverlay::backingRow() const
{
    if (emptyStart())
        return {};
    const auto voices = voicesArea();
    return voices.withY(voices.getBottom() + kBackingGap).withHeight(kRowHeight);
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

void WizardOverlay::setDropped(const juce::Array<juce::File>& leftOut)
{
    sortedRows = rowsOf(model);
    droppedLeftOut = leftOut;
    refresh();
}

void WizardOverlay::clearDropped()
{
    sortedRows.reset();
    droppedLeftOut.clear();
    refresh();
}

void WizardOverlay::refresh()
{
    const auto page = model.page;
    const auto note = !model.existingProject && sortedRows
                          ? filesNote(model, rowsOf(model) == *sortedRows, droppedLeftOut)
                          : juce::String();
    if (note != liveNote && note.isNotEmpty())
        LOG("wizard: said under the files - " + note.replace("\n", " | "));
    liveNote = note;
    const bool files = page == wizard::Page::files;
    // An open project's leads are the project's: nothing to choose.
    firstLine = juce::jlimit(0, maxFirstLine(), firstLine);
    const auto all = lines();
    for (int row = 0; row < kLinesShown; ++row)
    {
        const auto line = static_cast<size_t>(firstLine + row);
        // An open project's leads too: one chosen again is analysed anew
        // (the user, 2026-11-27). A singer's name has none.
        chooseVoices[row]->setVisible(files && !emptyStart() && row < linesShown() && all[line].voice >= 0 &&
                                      (!model.existingProject || !model.existingVoiceNames.empty()));
    }
    chooseFiles.setVisible(files && takesDrops());
    const bool scrolling = files && !emptyStart() && scrolls();
    voiceScroll.setVisible(scrolling);
    if (scrolling)
    {
        voiceScroll.setRangeLimits(0.0, lineCount(), juce::dontSendNotification);
        voiceScroll.setCurrentRange(firstLine, linesShown(), juce::dontSendNotification);
    }
    chooseBacking.setVisible(files && !emptyStart());
    // The tick: an open project's, and a new one's once files are in (the
    // user, 2026-12-01: back, beside "tidy track names").
    alignedToggle.setVisible(files && !emptyStart());
    // A new project's tracks are named here: tidied, or as their files.
    tidyToggle.setVisible(files && takesDrops());
    tidyToggle.setTitle(tidyTitle(model));
    tidyToggle.setToggleState(model.tidyTrackNames, juce::dontSendNotification);
    preview.setVisible(files && previews());
    if (files && onPreviewSync)
        onPreviewSync();
    shownPlaying = previewIsPlaying && previewIsPlaying();
    preview.setButtonText(juce::String::fromUTF8(shownPlaying ? "\xe2\x96\xa0" : "\xe2\x96\xb6"));
    preview.setTitle(TR(shownPlaying ? "wizard.preview_stop" : "wizard.preview_play"));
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
    if (isShowing() && (model.page == wizard::Page::keyCheck || (model.page == wizard::Page::files && previews())))
        startTimerHz(20);
    else
        stopTimer();
}

void WizardOverlay::timerCallback()
{
    if (model.page == wizard::Page::files)
    {
        // The files heard together: where they are, and ▶ once they end.
        const bool playing = previewIsPlaying && previewIsPlaying();
        if (playing != shownPlaying)
            refresh();
        else if (playing)
            repaint(previewBar.getUnion(previewTime).expanded(4));
        return;
    }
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
        if (takesDrops())
        {
            // "Choose files…" in the box, under its words.
            auto box = dropBoxBounds().reduced(0, 10);
            if (emptyStart())
                chooseFiles.setBounds(box.withSizeKeepingCentre(170, 32).translated(0, 15));
            else
            {
                box.removeFromTop(box.getHeight() / 2);
                chooseFiles.setBounds(box.withSizeKeepingCentre(150, std::min(box.getHeight(), 28)));
            }
        }
        voiceScroll.setBounds(voicesArea().removeFromRight(kScrollWidth));
        chooseBacking.setBounds(backingRow().removeFromRight(kChooseWidth).reduced(0, 4));
        referenceBox.setBounds(backingWell());
        auto footer = card.reduced(kPad).removeFromBottom(kFooterHeight);
        {
            // "Cancel" and "Start" as wide as the ticks over them, together
            // (the user, 2026-12-01: ticks and buttons of one width).
            const int buttons = buttonsWidth();
            const int startWidth = juce::roundToInt((buttons - kButtonGap) * static_cast<double>(kStartWidth) /
                                                    (kStartWidth + kCancelWidth));
            start.setBounds(footer.removeFromRight(startWidth));
            footer.removeFromRight(kButtonGap);
            cancel.setBounds(footer.removeFromRight(buttons - kButtonGap - startWidth));
        }
        footer.removeFromRight(18);
        previewBar = previewTime = {};
        {
            auto ticks = ticksArea();
            const auto tick = [&](wizardui::TickBox& box)
            { box.setBounds(ticks.removeFromTop(kTickHeight).withWidth(std::min(ticks.getWidth(), box.idealWidth()))); };
            if (takesDrops())
                tick(tidyToggle);
            if (!emptyStart())
                tick(alignedToggle);
        }
        if (takesDrops())
        {
            if (!previews())
                break; // nothing to hear yet
            // The files heard together: ▶, the song's waveform, the time.
            preview.setBounds(footer.removeFromLeft(kPreviewButton).withSizeKeepingCentre(kPreviewButton, kPreviewButton - 6));
            footer.removeFromLeft(10);
            previewTime = footer.removeFromRight(96);
            footer.removeFromRight(6);
            previewBar = footer.reduced(0, 2);
            rebuildWave();
        }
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
        g.setColour(wizardui::kText());
        g.setFont(AppFont::getBoldFont(17.0f));
        g.drawText(text, area.removeFromTop(kTitleHeight), juce::Justification::centredLeft, true);
    };
    switch (model.page)
    {
    case wizard::Page::files:
    {
        if (!takesDrops())
            title(TR("wizard.files_title"));
        g.setColour(APP_COLOR_TEXT_MUTED);
        g.setFont(AppFont::getFont(12.5f));
        if (hintHeight() > 0)
            g.drawFittedText(TR("wizard.files_hint_project"), area.removeFromTop(hintHeight()),
                             juce::Justification::centredLeft, 1, 0.85f);
        const auto row = [&](juce::Rectangle<int> bounds, const juce::String& label, const juce::String& name,
                             const juce::String& empty, bool chooser, bool listed = false, int indent = 0)
        {
            g.setColour(wizardui::kText());
            g.setFont(AppFont::getFont(14.0f));
            g.drawFittedText(label, bounds.removeFromLeft(kRowLabelWidth).withTrimmedRight(8).withTrimmedLeft(indent),
                             juce::Justification::centredLeft, 1, 0.8f);
            if (listed)
                return; // the list of reference tracks is there instead
            if (chooser)
                bounds.removeFromRight(kChooseWidth + 10);
            const auto well = bounds.reduced(0, 4);
            g.setColour(wizardui::kInset());
            g.fillRoundedRectangle(well.toFloat(), 6.0f);
            g.setColour(name.isEmpty() ? APP_COLOR_TEXT_MUTED : wizardui::kText());
            g.setFont(AppFont::getFont(13.0f));
            g.drawText(name.isEmpty() ? empty : name, well.reduced(10, 0), juce::Justification::centredLeft, true);
        };
        if (takesDrops())
        {
            // The box to drop every track in: dashed, lit while files are
            // dragged over the window.
            const auto box = dropBoxBounds().toFloat().reduced(1.0f);
            if (dragOver)
            {
                g.setColour(wizardui::kChosen().withAlpha(0.10f));
                g.fillRoundedRectangle(box, wizardui::kCorner);
            }
            juce::Path edge, dashed;
            edge.addRoundedRectangle(box, wizardui::kCorner);
            const float dashes[] = {6.0f, 5.0f};
            juce::PathStrokeType(dragOver ? 2.0f : 1.4f).createDashedStroke(dashed, edge, dashes, 2);
            g.setColour(dragOver ? wizardui::kChosen() : wizardui::kOutline().brighter(0.25f));
            g.fillPath(dashed);
            auto words = dropBoxBounds().reduced(12, 10);
            g.setColour(dragOver ? wizardui::kChosen() : wizardui::kText());
            if (emptyStart())
            {
                g.setFont(AppFont::getFont(17.0f));
                g.drawFittedText(TR("wizard.drop_all"), words.withSizeKeepingCentre(words.getWidth(), 26).translated(0, -25),
                                 juce::Justification::centred, 1, 0.85f);
                // Before anything is dropped: they must start together.
                g.setColour(APP_COLOR_ALERT_WARNING);
                g.setFont(AppFont::getFont(14.0f));
                g.drawFittedText(TR("wizard.must_align"), alignNoteBounds().withTrimmedTop(6),
                                 juce::Justification::centred, 1, 0.85f);
            }
            else
            {
                g.setFont(AppFont::getFont(14.5f));
                g.drawFittedText(TR("wizard.drop_all"), words.removeFromTop(words.getHeight() / 2),
                                 juce::Justification::centred, 1, 0.85f);
            }
        }
        if (emptyStart())
        {
            area.setTop(alignNoteBounds().getBottom());
            g.setColour(APP_COLOR_ALERT_WARNING);
            g.setFont(AppFont::getFont(12.5f));
            const int height = messageHeight();
            g.drawFittedText(shownMessage(), area.removeFromTop(height), juce::Justification::centred,
                             height / kMessageLineHeight, 0.9f);
            break;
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
                g.setColour(singer < 0 ? APP_COLOR_ALERT_WARNING : wizardui::kText());
                const auto text = bounds.withTrimmedTop(kNameLineY - 10).withHeight(20);
                const int width = std::min(text.getWidth() - 20,
                                           static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(font, name))) + 2);
                g.drawText(name, text.withWidth(width), juce::Justification::centredLeft, true);
                g.setColour(wizardui::kOutline());
                g.fillRect(juce::Rectangle<int>(text.getX() + width + 10, bounds.getY() + kNameLineY,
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
        // A line between the voices and the accompaniment, spaced as a
        // singer's name line is (the user, 2026-11-28).
        g.setColour(wizardui::kOutline());
        g.fillRect(backingRow().withHeight(1).withY(backingRow().getY() - kBackingGap + kNameLineY));
        row(backingRow(), TR("wizard.backing"), model.backing.getFileName(),
            model.existingProject ? TR("wizard.no_backing") : TR("wizard.drop_here"), true,
            model.offersReferences);
        area.setTop(backingRow().getBottom() + kGap);
        g.setColour(APP_COLOR_ALERT_WARNING);
        g.setFont(AppFont::getFont(12.5f));
        {
            const int height = messageHeight();
            g.drawFittedText(shownMessage(), area.removeFromTop(height), juce::Justification::centredLeft,
                             height / kMessageLineHeight, 0.9f);
        }
        if (!previewBar.isEmpty())
        {
            // The song's waveform: the accompaniment grey, the voices over
            // it; where it plays from; the time.
            g.setColour(wizardui::kInset());
            g.fillRoundedRectangle(previewBar.toFloat(), 6.0f);
            const float mid = static_cast<float>(previewBar.getCentreY());
            const float half = previewBar.getHeight() * 0.5f - 3.0f;
            const auto column = [&](const std::vector<float>& wave, juce::Colour colour)
            {
                g.setColour(colour);
                for (size_t c = 0; c < wave.size(); ++c)
                {
                    const float h = std::max(0.5f, std::min(1.0f, std::sqrt(wave[c])) * half);
                    g.fillRect(juce::Rectangle<float>(static_cast<float>(previewBar.getX() + static_cast<int>(c)), mid - h, 1.0f, h * 2.0f));
                }
            };
            column(waveBand, wizardui::kOutline().brighter(0.35f));
            column(waveVoices, wizardui::kChosen().withAlpha(0.85f));
            const double length = previewLength();
            const double now = previewSeconds ? previewSeconds() : 0.0;
            if (length > 0.0)
            {
                const int x = previewBar.getX() + juce::roundToInt(previewBar.getWidth() * juce::jlimit(0.0, 1.0, now / length));
                g.setColour(wizardui::kText());
                g.fillRect(x, previewBar.getY(), 2, previewBar.getHeight());
            }
            const auto clock = [](double t)
            {
                const int whole = static_cast<int>(t);
                return juce::String(whole / 60) + ":" + juce::String(whole % 60).paddedLeft('0', 2);
            };
            g.setColour(APP_COLOR_TEXT_MUTED);
            g.setFont(AppFont::getFont(12.5f));
            g.drawText(clock(now) + " / " + clock(length), previewTime, juce::Justification::centredLeft, false);
        }
        break;
    }
    case wizard::Page::analysing:
    {
        g.setColour(wizardui::kText());
        g.setFont(AppFont::getFont(15.0f));
        const auto step = progressStep.isNotEmpty() ? progressStep : TR("wizard.analysing");
        if (progressFraction < 0.0)
        {
            g.drawText(step, area, juce::Justification::centred, true);
            break;
        }
        // The step, and under it the bar of the whole, as the app's own
        // progress box draws it.
        auto inner = area.withSizeKeepingCentre(area.getWidth(), 56);
        g.drawText(step, inner.removeFromTop(24), juce::Justification::centred, true);
        inner.removeFromTop(12);
        const auto bar = inner.removeFromTop(20).withSizeKeepingCentre(juce::jmin(420, inner.getWidth()), 20).toFloat();
        g.setColour(theme::grey(0xFF191717u));
        g.fillRoundedRectangle(bar, bar.getHeight() * 0.5f);
        const auto room = bar.reduced(2.0f);
        const auto fill = room.withWidth(room.getWidth() * static_cast<float>(progressFraction));
        if (fill.getWidth() > 0.0f)
        {
            g.setColour(theme::grey(0xFF9A9A9Au));
            g.fillRoundedRectangle(fill, room.getHeight() * 0.5f);
        }
        g.setColour(theme::grey(0xFFEFEFEFu));
        g.setFont(juce::Font(juce::FontOptions(12.0f)).boldened());
        g.drawText(juce::String(juce::roundToInt(progressFraction * 100.0)) + "%", bar.toNearestInt(),
                   juce::Justification::centred, false);
        break;
    }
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
    // The space bar is the transport's, on the key check too; on a new
    // project's files page, it plays the files together.
    if (key == juce::KeyPress::spaceKey && model.page == wizard::Page::keyCheck)
    {
        if (keyCheck.onPlayStop)
            keyCheck.onPlayStop();
        return true;
    }
    if (key == juce::KeyPress::spaceKey && model.page == wizard::Page::files && previews())
    {
        if (onPreviewPlayStop)
            onPreviewPlayStop();
        refresh();
        return true;
    }
    return true; // nothing under the overlay takes the keyboard
}

juce::String WizardOverlay::rowName(int index) const
{
    if (model.existingProject)
        return static_cast<int>(model.existingVoiceNames.size()) <= 1 ? TR("wizard.voice") : TR("wizard.voice_n").replace("{n}", juce::String(index + 1));
    const auto role = model.roleOf(index);
    auto name = TR(role == wizard::VoiceRole::harmony   ? "wizard.harmony"
                   : role == wizard::VoiceRole::dubbing ? "wizard.dubbing"
                                                        : "wizard.lead");
    if (model.countInRole(index) > 1)
        name << " " << juce::String(model.numberInRole(index));
    return name;
}

juce::String WizardOverlay::tidyTitle(const wizard::Model& model)
{
    juce::StringArray examples;
    if (!model.existingProject)
    {
        const auto names = wizard::tidyNames(model);
        for (int i = 0; i < model.voiceCount() && examples.size() < 2; ++i)
            if (model.voices[static_cast<size_t>(i)] != juce::File{})
                examples.add(names[static_cast<size_t>(i)]);
    }
    return TR("wizard.tidy_names")
        .replace("{example}", examples.isEmpty() ? juce::String("Lead_rei") : examples.joinIntoString(TR("wizard.sep")));
}

juce::String WizardOverlay::filesNote(const wizard::Model& model, bool asSorted, const juce::Array<juce::File>& leftOut)
{
    const int singers = std::max(1, model.singerCount());
    const auto nameOf = [&](int singer)
    {
        const auto& name = model.singerNames[static_cast<size_t>(singer)];
        return name.isNotEmpty() ? name : TR("wizard.singer_n").replace("{n}", juce::String(singer + 1));
    };
    // The rows with a recording; those of another song, by their names.
    juce::StringArray voiceNames;
    std::vector<int> rowOf;
    for (int i = 0; i < model.voiceCount(); ++i)
        if (model.voices[static_cast<size_t>(i)] != juce::File{})
        {
            voiceNames.add(model.voices[static_cast<size_t>(i)].getFileNameWithoutExtension());
            rowOf.push_back(i);
        }
    juce::String title;
    std::vector<int> others;
    for (const int n : wizard::otherSongVoices(voiceNames,
                                               model.hasBacking() ? model.backing.getFileNameWithoutExtension()
                                                                  : juce::String(),
                                               &title))
        others.push_back(rowOf[static_cast<size_t>(n)]);
    const auto ofOtherSong = [&](int i) { return std::find(others.begin(), others.end(), i) != others.end(); };

    juce::StringArray summary, after;
    for (int singer = 0; singer < singers; ++singer)
    {
        int leads = 0, harmonies = 0, dubbings = 0;
        for (const int i : rowOf)
            if (model.singerOf(i) == singer)
                (model.roleOf(i) == wizard::VoiceRole::lead      ? leads
                 : model.roleOf(i) == wizard::VoiceRole::dubbing ? dubbings
                                                                 : harmonies) += 1;
        juce::StringArray parts;
        if (leads > 0)
            parts.add(TR("wizard.sorted_leads").replace("{n}", juce::String(leads)));
        if (dubbings > 0)
            parts.add(TR("wizard.sorted_dubbings").replace("{n}", juce::String(dubbings)));
        if (harmonies > 0)
            parts.add(TR("wizard.sorted_harmonies").replace("{n}", juce::String(harmonies)));
        const auto joined = parts.joinIntoString(TR("wizard.sep"));
        if (singers >= 2 && joined.isNotEmpty())
            summary.add(TR("wizard.sorted_singer").replace("{name}", nameOf(singer)).replace("{parts}", joined));
        else if (joined.isNotEmpty())
            summary.add(joined);
        if (leads == 0 && (singers >= 2 || !rowOf.empty()))
            after.add(TR("wizard.sorted_no_lead").replace("{name}", singers >= 2 ? nameOf(singer) : TR("wizard.lead")));
    }
    summary.add(model.hasBacking() ? TR("wizard.sorted_band") : TR("wizard.sorted_no_band"));
    auto said = TR(asSorted ? "wizard.sorted" : "wizard.sorted_now")
                    .replace("{summary}", summary.joinIntoString(TR("wizard.sep_major")));
    // A file of another song: of no one known (where a drop puts it), or in
    // a singer's row (chosen there).
    juce::StringArray unplacedOthers, placedOthers;
    int unknown = 0;
    for (const int i : rowOf)
    {
        const auto name = model.voices[static_cast<size_t>(i)].getFileName();
        if (ofOtherSong(i))
            (model.singerOf(i) < 0 ? unplacedOthers : placedOthers).add(name);
        else if (model.singerOf(i) < 0)
            ++unknown;
    }
    if (!unplacedOthers.isEmpty())
        after.add(TR("wizard.sorted_other_song")
                      .replace("{files}", unplacedOthers.joinIntoString(", "))
                      .replace("{title}", title));
    if (!placedOthers.isEmpty())
        after.add(TR("wizard.other_song_placed")
                      .replace("{files}", placedOthers.joinIntoString(", "))
                      .replace("{title}", title));
    if (unknown > 0)
        after.add(TR("wizard.sorted_unknown").replace("{n}", juce::String(unknown)));
    juce::StringArray stillOut;
    for (const auto& file : leftOut)
        if (file != model.backing && std::find(model.voices.begin(), model.voices.end(), file) == model.voices.end())
            stillOut.add(file.getFileName());
    if (!stillOut.isEmpty())
        after.add(TR("wizard.sorted_left_out").replace("{files}", stillOut.joinIntoString(", ")));
    // A line each (the user, 2026-11-30: one line was too long).
    for (const auto& line : after)
        said << "\n" << line;
    return said;
}

juce::Rectangle<int> WizardOverlay::voiceLabelBounds(int index) const
{
    if (model.existingProject || emptyStart())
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

void WizardOverlay::seekTo(int x)
{
    const double length = previewLength();
    if (length <= 0.0 || previewBar.getWidth() <= 0 || !onPreviewSeek)
        return;
    onPreviewSeek(length * juce::jlimit(0.0, 1.0, (x - previewBar.getX()) / static_cast<double>(previewBar.getWidth())));
    repaint(previewBar.getUnion(previewTime).expanded(4));
}

void WizardOverlay::mouseDown(const juce::MouseEvent& event)
{
    seeking = model.page == wizard::Page::files && previewBar.contains(event.getPosition());
    if (seeking)
        seekTo(event.x);
}

void WizardOverlay::mouseDrag(const juce::MouseEvent& event)
{
    if (seeking)
        seekTo(event.x);
}

void WizardOverlay::mouseUp(const juce::MouseEvent& event)
{
    if (seeking)
    {
        seeking = false;
        return;
    }
    if (model.page != wizard::Page::files || model.existingProject)
        return;
    for (const auto& line : lines())
        if (line.voice >= 0 && voiceLabelBounds(line.voice).contains(event.getPosition()))
        {
            if (opensRowMenu(line.voice))
                showRowMenu(line.voice);
            return;
        }
}

juce::PopupMenu WizardOverlay::rowMenu(int index) const
{
    juce::PopupMenu menu;
    using Kind = RowChoice::Kind;
    const auto offered = [&](Kind kind, int singer = -1) { return model.canChoose(index, {kind, singer}); };
    const auto role = model.roleOf(index);
    const auto item = [&](int id, const char* key, wizard::VoiceRole itsRole, Kind kind)
    { menu.addItem(id, TR(key), role == itsRole || offered(kind), role == itsRole); };
    item(kMenuLead, "wizard.lead", wizard::VoiceRole::lead, Kind::lead);
    item(kMenuHarmony, "wizard.harmony", wizard::VoiceRole::harmony, Kind::harmony);
    item(kMenuDubbing, "wizard.dubbing", wizard::VoiceRole::dubbing, Kind::dubbing);
    // Whose: the singers, and a new one (a song nobody is named in, split).
    menu.addSeparator();
    menu.addSectionHeader(TR("wizard.menu_singer"));
    for (int singer = 0; singer < model.singerCount(); ++singer)
    {
        const auto& name = model.singerNames[static_cast<size_t>(singer)];
        menu.addItem(kMenuSinger + singer,
                     name.isNotEmpty() ? name : TR("wizard.singer_n").replace("{n}", juce::String(singer + 1)), true,
                     model.singerOf(index) == singer);
    }
    menu.addItem(kMenuNewSinger, TR("wizard.new_singer"), offered(Kind::newSinger));
    menu.addSeparator();
    menu.addItem(kMenuAddLead, TR("wizard.add_lead"), offered(Kind::addLead));
    menu.addItem(kMenuAddHarmony, TR("wizard.add_harmony"), offered(Kind::addHarmony));
    menu.addItem(kMenuAddDubbing, TR("wizard.add_dubbing"), offered(Kind::addDubbing));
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
    case kMenuDubbing: return RowChoice{Kind::dubbing, -1};
    case kMenuAddLead: return RowChoice{Kind::addLead, -1};
    case kMenuAddHarmony: return RowChoice{Kind::addHarmony, -1};
    case kMenuAddDubbing: return RowChoice{Kind::addDubbing, -1};
    case kMenuRemove: return RowChoice{Kind::remove, -1};
    case kMenuNewSinger: return RowChoice{Kind::newSinger, -1};
    default: break;
    }
    if (itemId >= kMenuSinger)
        return RowChoice{Kind::singer, itemId - kMenuSinger};
    return std::nullopt;
}

bool WizardOverlay::opensRowMenu(int index) const
{
    return !(index == closedMenuRow && juce::Time::getMillisecondCounter() - closedMenuAt < kReopenAfterMs);
}

void WizardOverlay::menuClosed(int index)
{
    closedMenuRow = index;
    closedMenuAt = juce::Time::getMillisecondCounter();
}

void WizardOverlay::showRowMenu(int index)
{
    const auto where = voiceLabelBounds(index);
    juce::Component::SafePointer<WizardOverlay> safeThis(this);
    rowMenu(index).showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(localAreaToGlobal(where)),
                                 [safeThis, index](int itemId)
                                 {
                                     if (safeThis == nullptr)
                                         return;
                                     if (itemId == 0)
                                         safeThis->menuClosed(index);
                                     if (!safeThis->onRowChoice)
                                         return;
                                     if (const auto choice = choiceForMenuItem(itemId))
                                         safeThis->onRowChoice(index, *choice);
                                 });
}

void WizardOverlay::setDragOver(bool over)
{
    over = over && model.page == wizard::Page::files && takesDrops();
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
        // One file on a row is that row's; anything else is sorted (and
        // everything, before there are rows).
        if (files.size() == 1 && !emptyStart() && (rowAt(position) >= 0 || backingRow().contains(position)))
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
