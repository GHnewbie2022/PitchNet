#include "MixerPanel.h"
#include "Components/AppFont.h"
#include "../Models/SessionSerializer.h"
#include "../Utils/AudioFileTypes.h"
#include "../Utils/UI/Theme.h"

#include <cmath>

namespace
{
constexpr int kRowHeight = 60;
constexpr int kRowGap = 6;
constexpr int kAddHeight = 34;
constexpr int kCardGap = 10;
constexpr int kButtonHeight = 28;
constexpr int kInsetX = 13;     // past the colour strip
constexpr int kPadRight = 8;
constexpr int kLineOneY = 7, kLineOneHeight = 22;
constexpr int kLineTwoY = 32, kLineTwoHeight = 20;
constexpr int kMarkWidth = 22, kMarkHeight = 20, kMarkGap = 3;
constexpr int kCloseSize = 16;
constexpr int kLevelWidth = 62; // "-60.0 dB"
constexpr int kLocateWidth = 66;
constexpr int kTagPad = 5;
constexpr float kCorner = 6.0f;
constexpr float kBorder = 1.5f;
constexpr float kIdleBorderAlpha = 0.3f; // as the plug-in's track list draws a track that is not the active one

const juce::Colour selectedFill{0xFF353535u};
const juce::Colour titleColour{0xFFE6E6E6u};
const juce::Colour dimColour{0xFF7C7C7Cu};
const juce::Colour dashColour{0x66E6E6E6u};
const juce::Colour dropColour{0xFFFFFFFFu};

const juce::uint32 kPalette[MixerPanel::kColourCount] = {0xFFE6E6E6u, 0xFF5BC0EBu, 0xFFF4A259u, 0xFF9BC53Du,
                                                        0xFFE56B6Fu, 0xFFB392F0u, 0xFF4ECDC4u, 0xFFF2D45Cu};

void dashedRound(juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour)
{
    juce::Path outline, dashed;
    outline.addRoundedRectangle(area, kCorner);
    const float lengths[] = {4.0f, 3.0f};
    juce::PathStrokeType(1.2f).createDashedStroke(dashed, outline, lengths, 2);
    g.setColour(colour);
    g.fillPath(dashed);
}

int widthOf(const juce::Font& font, const juce::String& text)
{
    return static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(font, text)));
}

/** M and S: a letter in a small square, lit when on. */
class MarkButton final : public juce::Button
{
public:
    MarkButton(const juce::String& letter, juce::Colour onColour) : juce::Button(letter), mark(letter), lit(onColour)
    {
        setClickingTogglesState(true);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override
    {
        const bool on = getToggleState();
        auto fill = on ? lit : juce::Colour(0xFF30302Eu);
        if (down)
            fill = fill.brighter(0.12f);
        else if (highlighted)
            fill = fill.brighter(0.06f);
        g.setColour(fill.withMultipliedAlpha(isEnabled() ? 1.0f : 0.45f));
        g.fillRoundedRectangle(getLocalBounds().toFloat(), 4.0f);
        g.setColour((on ? juce::Colour(0xFF1B1B1Bu) : titleColour).withMultipliedAlpha(isEnabled() ? 1.0f : 0.45f));
        g.setFont(AppFont::getBoldFont(12.5f));
        g.drawText(mark, getLocalBounds(), juce::Justification::centred, false);
    }

private:
    juce::String mark;
    juce::Colour lit;
};

/** The × that takes a track away: drawn only while its row is hovered. */
class CloseButton final : public juce::Button
{
public:
    CloseButton() : juce::Button("remove") { setMouseCursor(juce::MouseCursor::PointingHandCursor); }

    bool shown = false;

    void paintButton(juce::Graphics& g, bool highlighted, bool) override
    {
        if (!shown)
            return;
        const auto area = getLocalBounds().toFloat().reduced(4.5f);
        g.setColour(highlighted ? juce::Colours::white : juce::Colour(0xFFB0B0B0u));
        g.drawLine(area.getX(), area.getY(), area.getRight(), area.getBottom(), 1.4f);
        g.drawLine(area.getRight(), area.getY(), area.getX(), area.getBottom(), 1.4f);
    }
};
} // namespace

// ---------------------------------------------------------------------------
// One track's row

class MixerPanel::TrackRow final : public juce::Component
{
public:
    explicit TrackRow(MixerPanel& ownerPanel) : owner(ownerPanel)
    {
        slider.setRange(kMinDb, kMaxDb, kStepDb);
        slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        slider.setMouseCursor(juce::MouseCursor::PointingHandCursor);
        slider.onValueChange = [this]
        {
            if (applying)
                return;
            row.gainDb = static_cast<float>(slider.getValue());
            repaint();
            if (owner.onGainChanged)
                owner.onGainChanged(row.id, row.gainDb);
        };
        mute.onClick = [this]
        {
            if (applying)
                return;
            row.muted = mute.getToggleState();
            if (owner.onMuteChanged)
                owner.onMuteChanged(row.id, row.muted);
        };
        solo.onClick = [this]
        {
            if (applying)
                return;
            row.solo = solo.getToggleState();
            if (owner.onSoloChanged)
                owner.onSoloChanged(row.id, row.solo);
        };
        remove.onClick = [this]
        {
            if (owner.onRemoveTrack)
                owner.onRemoveTrack(row.id);
        };
        locate.onClick = [this]
        {
            if (owner.onLocateFile)
                owner.onLocateFile(row.id);
        };
        notes.onClick = [this]
        {
            if (applying)
                return;
            row.showNotes = notes.getToggleState();
            if (owner.onShowNotesChanged)
                owner.onShowNotesChanged(row.id, row.showNotes);
        };
        editor.setFont(AppFont::getFont(15.0f));
        editor.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xFF1E1E1Eu));
        editor.setColour(juce::TextEditor::textColourId, titleColour);
        editor.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
        editor.setColour(juce::TextEditor::focusedOutlineColourId, juce::Colour(0x80E6E6E6u));
        editor.setIndents(3, 2);
        editor.onReturnKey = [this] { endRename(true); };
        editor.onEscapeKey = [this] { endRename(false); };
        editor.onFocusLost = [this] { endRename(true); };
        for (auto* child : std::initializer_list<juce::Component*>{&slider, &mute, &solo, &remove, &locate, &notes})
        {
            addAndMakeVisible(child);
            child->addMouseListener(&hoverWatcher, false);
        }
        addChildComponent(editor);
    }

    ~TrackRow() override
    {
        for (auto* child : std::initializer_list<juce::Component*>{&slider, &mute, &solo, &remove, &locate, &notes})
            child->removeMouseListener(&hoverWatcher);
    }

    void set(const Row& newRow, int newPlace, bool isSelected)
    {
        if (renaming && newRow.id != row.id)
            endRename(false);
        row = newRow;
        place = newPlace;
        selected = isSelected;
        applying = true;
        slider.setDoubleClickReturnValue(true, row.editable ? kEditableDefaultDb : kReferenceDefaultDb);
        slider.setValue(row.gainDb, juce::dontSendNotification);
        mute.setToggleState(row.muted, juce::dontSendNotification);
        solo.setToggleState(row.solo, juce::dontSendNotification);
        notes.setToggleState(row.showNotes, juce::dontSendNotification);
        applying = false;

        const bool playable = row.hasContent && row.status == Status::ready;
        slider.setVisible(row.hasContent && row.status == Status::ready);
        slider.setEnabled(playable);
        mute.setVisible(row.hasContent);
        solo.setVisible(row.hasContent);
        mute.setEnabled(playable);
        solo.setEnabled(playable);
        // A reference can go; a lead, while another lead is beside it.
        remove.setVisible(showsRemove());
        notes.setVisible(row.hasContent && row.notesToggle);
        notes.setTooltip(TR("mixer.show_notes"));
        locate.setVisible(row.hasContent && row.status == Status::missing);
        locate.setButtonText(TR("mixer.locate"));
        mute.setTooltip(TR("mixer.mute"));
        solo.setTooltip(TR("mixer.solo"));
        remove.setTooltip(TR("mixer.delete_track"));
        setMouseCursor(row.hasContent ? juce::MouseCursor::NormalCursor : juce::MouseCursor::PointingHandCursor);
        resized();
        repaint();
    }

    const Row& get() const { return row; }

    /** The room the name has on the first line. */
    juce::Rectangle<int> nameArea() const
    {
        auto line = juce::Rectangle<int>(kInsetX, kLineOneY, getWidth() - kInsetX - kPadRight, kLineOneHeight);
        if (row.hasContent)
            line.removeFromRight(marksWidth() + 6);
        if (showsRemove())
            line.removeFromRight(kCloseSize + 2);
        line.removeFromRight(tagsWidth());
        return line;
    }

    void resized() override
    {
        auto line = juce::Rectangle<int>(kInsetX, kLineOneY, getWidth() - kInsetX - kPadRight, kLineOneHeight);
        if (row.hasContent)
        {
            auto marks = line.removeFromRight(marksWidth()).withSizeKeepingCentre(marksWidth(), kMarkHeight);
            if (row.notesToggle)
            {
                notes.setBounds(marks.removeFromLeft(kMarkWidth));
                marks.removeFromLeft(kMarkGap);
            }
            mute.setBounds(marks.withWidth(kMarkWidth));
            solo.setBounds(marks.withTrimmedLeft(kMarkWidth + kMarkGap));
            line.removeFromRight(6);
        }
        if (showsRemove())
            remove.setBounds(line.removeFromRight(kCloseSize).withSizeKeepingCentre(kCloseSize, kCloseSize));

        auto second = juce::Rectangle<int>(kInsetX, kLineTwoY, getWidth() - kInsetX - kPadRight, kLineTwoHeight);
        locate.setBounds(second.removeFromRight(kLocateWidth));
        slider.setBounds(juce::Rectangle<int>(kInsetX - 4, kLineTwoY - 2,
                                              getWidth() - kInsetX - kPadRight - kLevelWidth + 2, kLineTwoHeight + 4));
        editor.setBounds(nameArea().expanded(3, 1));
    }

    void paint(juce::Graphics& g) override
    {
        const auto colour = colourFor(row.colour);
        const auto area = getLocalBounds().toFloat().reduced(kBorder * 0.5f);
        const bool dropHere = owner.dropTarget == row.id;

        if (!row.hasContent)
        {
            // An empty track: where a file goes.
            if (selected)
            {
                g.setColour(selectedFill);
                g.fillRoundedRectangle(area, kCorner);
            }
            dashedRound(g, area, dropHere ? dropColour : selected ? colour : dashColour);
            g.setColour(colour.withAlpha(0.8f));
            g.fillRoundedRectangle(5.0f, 9.0f, 3.0f, static_cast<float>(getHeight()) - 18.0f, 1.5f);
            auto text = getLocalBounds().withTrimmedLeft(kInsetX).withTrimmedRight(
                kPadRight + (showsRemove() ? kCloseSize + 2 : 0));
            g.setFont(AppFont::getFont(15.0f));
            g.setColour(titleColour);
            g.drawText(shownName(row, place), text.removeFromTop(kLineOneY + kLineOneHeight).withTrimmedTop(kLineOneY),
                       juce::Justification::centredLeft, true);
            g.setFont(AppFont::getFont(13.0f));
            g.setColour(APP_COLOR_TEXT_MUTED);
            g.drawFittedText(TR(row.editable ? "mixer.empty_voice" : "mixer.empty_track"),
                             juce::Rectangle<int>(kInsetX, kLineTwoY - 2, getWidth() - kInsetX - kPadRight,
                                                  kLineTwoHeight + 4),
                             juce::Justification::centredLeft, 1, 0.7f);
            return;
        }

        if (selected)
        {
            g.setColour(selectedFill);
            g.fillRoundedRectangle(area, kCorner);
        }
        g.setColour(dropHere ? dropColour : selected ? colour : colour.withAlpha(kIdleBorderAlpha));
        g.drawRoundedRectangle(area, kCorner, dropHere ? 2.0f : kBorder);
        g.setColour(colour);
        g.fillRoundedRectangle(5.0f, 9.0f, 3.0f, static_cast<float>(getHeight()) - 18.0f, 1.5f);

        // The name, dimmed when the track is not heard; then its tags.
        const bool playable = row.status == Status::ready;
        if (!renaming)
        {
            g.setFont(AppFont::getFont(15.0f));
            g.setColour(row.heard && playable ? titleColour : dimColour);
            g.drawText(shownName(row, place), nameArea(), juce::Justification::centredLeft, true);
        }
        int tagX = nameArea().getRight();
        const auto tag = [&](const juce::String& text, bool filled)
        {
            const auto font = AppFont::getFont(12.0f);
            const int width = widthOf(font, text) + 2 * kTagPad;
            const auto box = juce::Rectangle<int>(tagX + 4, kLineOneY + 2, width, kLineOneHeight - 4).toFloat();
            if (filled)
            {
                g.setColour(colour.withAlpha(0.85f));
                g.fillRoundedRectangle(box.reduced(0.5f), 4.0f);
                g.setColour(juce::Colour(0xFF101418u));
            }
            else
            {
                g.setColour(colour.withAlpha(0.55f));
                g.drawRoundedRectangle(box.reduced(0.5f), 4.0f, 1.0f);
                g.setColour(colour.withAlpha(0.9f));
            }
            g.setFont(font);
            g.drawText(text, box, juce::Justification::centred, false);
            tagX += width + 4;
        };
        // The lead on the canvas "Editing" (filled); the others "Tuned".
        if (row.editable)
            tag(TR(row.editing ? "mixer.tag_editing" : "mixer.tag_editable"), row.editing);
        if (row.instrumental)
            tag(TR("mixer.tag_instrumental"), false);

        // The second line: the level beside the fader, or what is the matter with the file.
        auto second = juce::Rectangle<int>(kInsetX, kLineTwoY, getWidth() - kInsetX - kPadRight, kLineTwoHeight);
        if (row.status == Status::ready)
        {
            g.setFont(AppFont::getFont(13.5f));
            g.setColour(APP_COLOR_TEXT_MUTED);
            g.drawText(levelText(row.gainDb), second.removeFromRight(kLevelWidth), juce::Justification::centredRight,
                       false);
        }
        else
        {
            const bool missing = row.status == Status::missing;
            if (missing)
                second.removeFromRight(kLocateWidth + 6);
            g.setFont(AppFont::getFont(13.5f));
            g.setColour(missing ? APP_COLOR_ALERT_WARNING : APP_COLOR_TEXT_MUTED);
            g.drawFittedText(TR(missing ? "mixer.missing" : "mixer.loading"), second,
                             juce::Justification::centredLeft, 1, 0.8f);
        }
    }

    void mouseEnter(const juce::MouseEvent&) override { setHovered(true); }
    void mouseExit(const juce::MouseEvent&) override { setHovered(isMouseOver(true)); }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            if (owner.onSelect)
                owner.onSelect(row.id);
            owner.showMenuFor(row.id);
        }
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() || e.mouseWasDraggedSinceMouseDown() || !getLocalBounds().contains(e.getPosition()))
            return;
        if (owner.onSelect)
            owner.onSelect(row.id);
        // An empty row is where a file is chosen for it.
        if (!row.hasContent && e.getNumberOfClicks() < 2 && owner.onChooseFile)
            owner.onChooseFile(row.id);
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        if (row.hasContent && nameArea().contains(e.getPosition()))
            beginRename();
    }

    void beginRename()
    {
        if (renaming)
            return;
        renaming = true;
        editor.setText(shownName(row, place), false);
        editor.setVisible(true);
        editor.grabKeyboardFocus();
        editor.selectAll();
        repaint();
    }

    void endRename(bool keep)
    {
        if (!renaming)
            return;
        renaming = false; // first: hiding the editor loses the focus
        const auto typed = editor.getText().trim();
        editor.setVisible(false);
        repaint();
        if (keep && typed.isNotEmpty() && typed != shownName(row, place) && owner.onRename)
            owner.onRename(row.id, typed);
    }

    void setHovered(bool over)
    {
        if (remove.shown == over)
            return;
        remove.shown = over;
        remove.repaint();
    }

    juce::TextEditor* editorIfShown() { return renaming ? &editor : nullptr; }

    MacroSlider slider;
    MarkButton mute{"M", juce::Colour(0xFFE8A33Du)}, solo{"S", juce::Colour(0xFFE9DC5Au)};
    CloseButton remove;
    CompactSelectionButton locate;
    MarkButton notes{juce::String::fromUTF8("\xe2\x99\xaa"), juce::Colour(0xFF8FC7FFu)};

    bool showsRemove() const { return !row.editable || row.removable; }
    int marksWidth() const { return (row.notesToggle ? 3 : 2) * kMarkWidth + (row.notesToggle ? 2 : 1) * kMarkGap; }

private:
    int tagsWidth() const
    {
        const auto font = AppFont::getFont(12.0f);
        int width = 0;
        if (row.editable)
            width += widthOf(font, TR(row.editing ? "mixer.tag_editing" : "mixer.tag_editable")) + 2 * kTagPad + 4;
        if (row.instrumental)
            width += widthOf(font, TR("mixer.tag_instrumental")) + 2 * kTagPad + 4;
        return width > 0 ? width + 4 : 0;
    }

    // Over a child is still over the row.
    struct HoverWatcher final : public juce::MouseListener
    {
        explicit HoverWatcher(TrackRow& rowToTell) : target(rowToTell) {}
        void mouseEnter(const juce::MouseEvent&) override { target.setHovered(true); }
        void mouseExit(const juce::MouseEvent&) override { target.setHovered(target.isMouseOver(true)); }
        TrackRow& target;
    };

    MixerPanel& owner;
    Row row;
    int place = 1;
    bool selected = false;
    bool applying = false;
    bool renaming = false;
    juce::TextEditor editor;
    HoverWatcher hoverWatcher{*this};
};

// ---------------------------------------------------------------------------
// The row that adds a track

class MixerPanel::AddRow final : public juce::Button
{
public:
    AddRow(MixerPanel& ownerPanel, juce::String labelKey, juce::String targetName)
        : juce::Button("add"), owner(ownerPanel), label(std::move(labelKey)), target(std::move(targetName))
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void paintButton(juce::Graphics& g, bool highlighted, bool) override
    {
        const bool dropHere = owner.dropTarget == target;
        dashedRound(g, getLocalBounds().toFloat().reduced(kBorder * 0.5f),
                    dropHere ? dropColour : highlighted ? titleColour.withAlpha(0.7f) : dashColour);
        g.setFont(AppFont::getFont(15.0f));
        g.setColour(dropHere || highlighted ? titleColour : APP_COLOR_TEXT_MUTED);
        g.drawFittedText(juce::String::fromUTF8("\xef\xbc\x8b ") + TR(label),
                         getLocalBounds().reduced(kInsetX / 2, 0), juce::Justification::centred, 1, 0.7f);
    }

    const juce::String& getLabelKey() const { return label; }

private:
    MixerPanel& owner;
    juce::String label, target;
};

// ---------------------------------------------------------------------------
// The panel

MixerPanel::MixerPanel()
{
    setOpaque(false);
    addLeadRow = std::make_unique<AddRow>(*this, "mixer.add_lead", "+lead");
    addLeadRow->onClick = [this]
    {
        if (onAddLead)
            onAddLead();
    };
    addAndMakeVisible(*addLeadRow);
    addReferenceRow = std::make_unique<AddRow>(*this, "mixer.add_reference", "+");
    addReferenceRow->onClick = [this]
    {
        if (onAddReference)
            onAddReference();
    };
    addAndMakeVisible(*addReferenceRow);
    wizardButton.onClick = [this]
    {
        if (onOpenWizard)
            onOpenWizard();
    };
    addAndMakeVisible(wizardButton);
    refreshLocalisedText();
    applyState(true);
}

MixerPanel::~MixerPanel() = default;

juce::String MixerPanel::levelText(float dB)
{
    if (dB <= static_cast<float>(kMinDb))
        return juce::String::fromUTF8("-\xe2\x88\x9e dB");
    return juce::String(dB, 1) + " dB";
}

juce::Colour MixerPanel::colourFor(int colour)
{
    return juce::Colour(kPalette[static_cast<size_t>(juce::jlimit(1, kColourCount, colour) - 1)]);
}

juce::String MixerPanel::shownName(const Row& row, int place)
{
    return row.name.isNotEmpty() ? row.name : TR("mixer.track_n").replace("{n}", juce::String(place));
}

void MixerPanel::refreshLocalisedText()
{
    wizardButton.setButtonText(TR("mixer.wizard"));
    addLeadRow->setTitle(TR("mixer.add_lead"));
    addReferenceRow->setTitle(TR("mixer.add_reference"));
    for (size_t i = 0; i < rows.size() && i < state.rows.size(); ++i)
        rows[i]->set(state.rows[i], static_cast<int>(i) + 1, state.rows[i].id == state.selectedId);
    repaint();
}

void MixerPanel::setState(const State& newState)
{
    bool sameRows = newState.rows.size() == state.rows.size();
    for (size_t i = 0; sameRows && i < newState.rows.size(); ++i)
        sameRows = newState.rows[i].id == state.rows[i].id;
    state = newState;
    applyState(!sameRows);
}

void MixerPanel::applyState(bool rebuilt)
{
    if (rebuilt || rows.size() != state.rows.size())
    {
        rows.clear();
        for (size_t i = 0; i < state.rows.size(); ++i)
        {
            rows.push_back(std::make_unique<TrackRow>(*this));
            addAndMakeVisible(*rows.back());
        }
    }
    for (size_t i = 0; i < rows.size(); ++i)
        rows[i]->set(state.rows[i], static_cast<int>(i) + 1, state.rows[i].id == state.selectedId);
    if (dropTarget.isNotEmpty() && dropTarget != "+" && dropTarget != "+lead" && find(dropTarget) == nullptr)
        dropTarget.clear();
    resized();
    repaint();
    const int height = getPreferredHeight();
    if (height != lastHeight)
    {
        lastHeight = height;
        if (onPreferredHeightChanged)
            onPreferredHeightChanged();
    }
}

int MixerPanel::getPreferredHeight() const
{
    return static_cast<int>(state.rows.size()) * (kRowHeight + kRowGap) + kAddHeight + kCardGap + kButtonHeight;
}

void MixerPanel::resized()
{
    int y = 0;
    for (auto& row : rows)
    {
        row->setBounds(0, y, getWidth(), kRowHeight);
        y += kRowHeight + kRowGap;
    }
    // "+ Lead" and "+ Reference" side by side.
    const int half = (getWidth() - kRowGap) / 2;
    addLeadRow->setBounds(0, y, half, kAddHeight);
    addReferenceRow->setBounds(getWidth() - half, y, half, kAddHeight);
    wizardButton.setBounds(0, y + kAddHeight + kCardGap, getWidth(), kButtonHeight);
}

void MixerPanel::paint(juce::Graphics&) {}

MixerPanel::TrackRow* MixerPanel::find(const juce::String& id)
{
    for (auto& row : rows)
        if (row->get().id == id)
            return row.get();
    return nullptr;
}

const MixerPanel::TrackRow* MixerPanel::find(const juce::String& id) const
{
    for (const auto& row : rows)
        if (row->get().id == id)
            return row.get();
    return nullptr;
}

int MixerPanel::placeOf(const juce::String& id) const
{
    for (size_t i = 0; i < state.rows.size(); ++i)
        if (state.rows[i].id == id)
            return static_cast<int>(i) + 1;
    return 0;
}

juce::Component* MixerPanel::rowComponent(const juce::String& id) { return find(id); }

juce::Rectangle<int> MixerPanel::rowBounds(const juce::String& id) const
{
    const auto* row = find(id);
    return row != nullptr ? row->getBounds() : juce::Rectangle<int>();
}

juce::Rectangle<int> MixerPanel::nameBounds(const juce::String& id) const
{
    const auto* row = find(id);
    return row != nullptr ? row->nameArea() : juce::Rectangle<int>();
}

juce::Slider* MixerPanel::fader(const juce::String& id)
{
    auto* row = find(id);
    return row != nullptr && row->slider.isVisible() ? &row->slider : nullptr;
}

juce::Button* MixerPanel::muteButton(const juce::String& id)
{
    auto* row = find(id);
    return row != nullptr && row->mute.isVisible() ? &row->mute : nullptr;
}

juce::Button* MixerPanel::soloButton(const juce::String& id)
{
    auto* row = find(id);
    return row != nullptr && row->solo.isVisible() ? &row->solo : nullptr;
}

juce::Button* MixerPanel::removeButton(const juce::String& id)
{
    auto* row = find(id);
    return row != nullptr && row->remove.isVisible() ? &row->remove : nullptr;
}

juce::Button* MixerPanel::locateButton(const juce::String& id)
{
    auto* row = find(id);
    return row != nullptr && row->locate.isVisible() ? &row->locate : nullptr;
}

juce::TextEditor* MixerPanel::renameEditor(const juce::String& id)
{
    auto* row = find(id);
    return row != nullptr ? row->editorIfShown() : nullptr;
}

juce::Button& MixerPanel::addLeadButton() { return *addLeadRow; }
juce::Button& MixerPanel::addReferenceButton() { return *addReferenceRow; }

juce::Button* MixerPanel::notesButton(const juce::String& id)
{
    auto* row = find(id);
    return row != nullptr && row->notes.isVisible() ? &row->notes : nullptr;
}

void MixerPanel::showHover(const juce::String& id)
{
    if (auto* row = find(id))
        row->setHovered(true);
}

// ---- the menu of a row (everything in it can be done without it too)

void MixerPanel::showMenuFor(const juce::String& id)
{
    auto* row = find(id);
    if (row == nullptr)
        return;
    const auto& track = row->get();
    juce::PopupMenu menu;
    menu.addItem(1, TR("mixer.menu_rename"), track.hasContent);
    menu.addItem(2, TR("mixer.menu_change_file"));
    menu.addItem(3, TR("mixer.menu_reveal"), track.hasContent);
    if (!track.editable)
        menu.addItem(4, TR("mixer.menu_instrumental"), track.hasContent, track.instrumental);
    if (!track.editable || track.removable)
    {
        menu.addSeparator();
        menu.addItem(5, TR("mixer.delete_track"));
    }
    juce::Component::SafePointer<MixerPanel> safeThis(this);
    const bool instrumental = track.instrumental;
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(row).withMousePosition(),
                       [safeThis, id, instrumental](int chosen)
                       {
                           if (safeThis == nullptr)
                               return;
                           auto& panel = *safeThis;
                           if (chosen == 1)
                           {
                               if (auto* target = panel.find(id))
                                   target->beginRename();
                           }
                           else if (chosen == 2 && panel.onChooseFile)
                               panel.onChooseFile(id);
                           else if (chosen == 3 && panel.onRevealFile)
                               panel.onRevealFile(id);
                           else if (chosen == 4 && panel.onSetInstrumental)
                               panel.onSetInstrumental(id, !instrumental);
                           else if (chosen == 5 && panel.onRemoveTrack)
                               panel.onRemoveTrack(id);
                       });
}

// ---- files dragged over the panel

MixerPanel::DropPlace MixerPanel::placeAt(juce::Point<int> point) const
{
    for (const auto& row : rows)
        if (row->getBounds().contains(point))
            return {true, row->get().id, false};
    if (addLeadRow->getBounds().contains(point))
        return {false, {}, true};
    return {};
}

void MixerPanel::setDropTarget(const juce::String& target)
{
    if (dropTarget == target)
        return;
    dropTarget = target;
    for (auto& row : rows)
        row->repaint();
    addLeadRow->repaint();
    addReferenceRow->repaint();
}

bool MixerPanel::isInterestedInFileDrag(const juce::StringArray& files)
{
    for (const auto& path : files)
    {
        const juce::File file(path);
        if (audiofiles::isAudioFile(file) || file.hasFileExtension("pitchnet") ||
            SessionSerializer::isSessionFile(file))
            return true;
    }
    return false;
}

void MixerPanel::fileDragEnter(const juce::StringArray& files, int x, int y) { fileDragMove(files, x, y); }

void MixerPanel::fileDragMove(const juce::StringArray&, int x, int y)
{
    const auto place = placeAt({x, y});
    setDropTarget(place.onRow ? place.rowId : place.onAddLead ? juce::String("+lead") : juce::String("+"));
}

void MixerPanel::fileDragExit(const juce::StringArray&) { setDropTarget({}); }

void MixerPanel::filesDropped(const juce::StringArray& files, int x, int y)
{
    const auto place = placeAt({x, y});
    setDropTarget({});
    if (onFilesDropped && !files.isEmpty())
        onFilesDropped(files, place);
}
