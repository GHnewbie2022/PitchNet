#include "MixerPanel.h"
#include "Components/AppFont.h"
#include "../Models/SessionSerializer.h"
#include "../Utils/AudioFileTypes.h"
#include "../Utils/UI/Theme.h"
#include "Components/Motion.h"

#include <cmath>

namespace
{
constexpr int kRowGap = 6;
constexpr int kAddHeight = 34;
constexpr int kCardGap = 10;
constexpr int kButtonHeight = 28;
constexpr int kInsetX = 13;     // past the colour strip
constexpr int kPadRight = 8;
constexpr int kLineOneY = 7, kLineOneHeight = 22;
constexpr int kLineTwoY = 32, kLineTwoHeight = 20;
constexpr int kMarkWidth = 22, kMarkHeight = 20, kMarkGap = 3;
constexpr int kLevelWidth = 62; // "-60.0 dB"
constexpr int kLocateWidth = 66;
constexpr int kTagPad = 5;
// What only the start has is gone by 30 % of a move; what only the end has
// comes from half way (motion.md section 2 item 2).
constexpr float kLeaveBy = 0.3f, kArriveFrom = 0.5f;
constexpr float kCorner = 6.0f;
constexpr float kBorder = 1.5f;
constexpr float kIdleBorderAlpha = 0.3f; // as the plug-in's track list draws a track that is not the active one

// In the scheme in force (Theme.h): the default's greys, as drawn there.
juce::Colour selectedFill() { return theme::grey(0xFF353535u); }
juce::Colour titleColour() { return theme::grey(0xFFE6E6E6u); }
juce::Colour dimColour() { return theme::grey(0xFF7C7C7Cu); }
juce::Colour dashColour() { return theme::grey(0x66E6E6E6u); }
juce::Colour dropColour() { return theme::grey(0xFFFFFFFFu); }

// Low saturation, 16 (the user, 2026-11-28). The first, white, is the
// accompaniment's; next to each other, hues apart (given in this order).
const juce::uint32 kPalette[MixerPanel::kColourCount] = {
    0xFFE6E6E6u, 0xFF7FA7C9u, 0xFFD0A87Eu, 0xFF9CB380u, 0xFFC98686u, 0xFFA994C9u, 0xFF7FB8B0u, 0xFFCFC08Au,
    0xFFC98FB0u, 0xFF8E95C9u, 0xFFB5A58Cu, 0xFF86B59Au, 0xFFD09A85u, 0xFF9FB8D0u, 0xFFB08FA0u, 0xFF9A9A9Au};
static_assert(MixerPanel::kColourCount == Session::kColourCount);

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

juce::Font tagFont() { return AppFont::getFont(12.0f); }

/** A tag beside a row's name: "Editing" filled in the track's colour, the
 *  others outlined. The row draws its own; the moving "Editing" tag too. */
void drawTag(juce::Graphics& g, juce::Rectangle<float> box, const juce::String& text, juce::Colour colour, bool filled,
             float opacity = 1.0f)
{
    if (filled)
    {
        g.setColour(colour.withAlpha(0.85f * opacity));
        g.fillRoundedRectangle(box.reduced(0.5f), 4.0f);
        g.setColour(theme::inkOn(colour, 0xFF101418u).withMultipliedAlpha(opacity));
    }
    else
    {
        g.setColour(colour.withAlpha(0.55f * opacity));
        g.drawRoundedRectangle(box.reduced(0.5f), 4.0f, 1.0f);
        g.setColour(colour.withAlpha(0.9f * opacity));
    }
    g.setFont(tagFont());
    g.drawText(text, box, juce::Justification::centred, false);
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
        // Lit: its colour as a track's is drawn (M's orange, S's yellow, ♪ the track's).
        auto fill = on ? theme::track(lit) : theme::grey(0xFF30302Eu);
        if (down)
            fill = fill.brighter(0.12f);
        else if (highlighted)
            fill = fill.brighter(0.06f);
        g.setColour(fill.withMultipliedAlpha(isEnabled() ? 1.0f : 0.45f));
        g.fillRoundedRectangle(getLocalBounds().toFloat(), 4.0f);
        g.setColour((on ? theme::inkOn(fill, 0xFF1B1B1Bu) : titleColour()).withMultipliedAlpha(isEnabled() ? 1.0f : 0.45f));
        g.setFont(AppFont::getBoldFont(12.5f));
        g.drawText(mark, getLocalBounds(), juce::Justification::centred, false);
    }

    /** Lit in another colour (♪: its track's, the user 2026-11-29). */
    void setLit(juce::Colour colour)
    {
        if (colour != lit)
        {
            lit = colour;
            repaint();
        }
    }

private:
    juce::String mark;
    juce::Colour lit;
};

/** A row's recording, as a small wave beside its name: the full path on
 *  hover (the user, 2026-11-30: the toolbar's shortened path said nothing;
 *  the project's name went to the title bar). */
/** A small mark on a row that only has a tooltip: a press on it is the
 *  row's (selected, its menu). */
class RowMark : public juce::Component, public juce::SettableTooltipClient
{
public:
    RowMark() { setRepaintsOnMouseActivity(true); }

    void mouseDown(const juce::MouseEvent& e) override { pass(e, &juce::Component::mouseDown); }
    void mouseUp(const juce::MouseEvent& e) override { pass(e, &juce::Component::mouseUp); }
    void mouseDoubleClick(const juce::MouseEvent& e) override { pass(e, &juce::Component::mouseDoubleClick); }

private:
    void pass(const juce::MouseEvent& e, void (juce::Component::*to)(const juce::MouseEvent&))
    {
        if (auto* parent = getParentComponent())
            (parent->*to)(e.getEventRelativeTo(parent));
    }
};

/** What kind of track a row is, at its left before the name (the user,
 *  2026-11-30: told at a glance): a microphone for a vocal track, piano
 *  keys for a reference track (an instrument, the accompaniment). */
class KindMark final : public RowMark
{
public:
    void setVocal(bool isVocal)
    {
        if (vocal != isVocal)
        {
            vocal = isVocal;
            repaint();
        }
    }
    bool isVocal() const { return vocal; }

    void paint(juce::Graphics& g) override
    {
        const auto box = getLocalBounds().toFloat().withSizeKeepingCentre(16.0f, 16.0f);
        const auto ink = (isMouseOver() ? titleColour() : APP_COLOR_TEXT_MUTED).withAlpha(isMouseOver() ? 1.0f : 0.85f);
        g.setColour(ink);
        if (vocal)
        {
            // A microphone: its head, the cradle round it, the stand and its foot.
            const auto head = juce::Rectangle<float>(box.getCentreX() - 3.5f, box.getY() + 0.5f, 7.0f, 10.0f);
            g.fillRoundedRectangle(head, 3.5f);
            juce::Path cradle;
            cradle.addCentredArc(box.getCentreX(), box.getY() + 6.5f, 5.5f, 5.0f, 0.0f,
                                 juce::MathConstants<float>::halfPi, juce::MathConstants<float>::halfPi * 3.0f, true);
            g.strokePath(cradle, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.drawLine(box.getCentreX(), box.getY() + 11.5f, box.getCentreX(), box.getBottom() - 1.0f, 1.4f);
            g.drawLine(box.getCentreX() - 3.5f, box.getBottom() - 0.7f, box.getCentreX() + 3.5f, box.getBottom() - 0.7f,
                       1.4f);
        }
        else
        {
            // Piano keys: three white keys, two black ones between.
            const auto keys = box.reduced(0.5f, 2.0f);
            g.drawRoundedRectangle(keys, 1.5f, 1.3f);
            const float third = keys.getWidth() / 3.0f;
            for (int i = 1; i < 3; ++i)
                g.drawLine(keys.getX() + third * static_cast<float>(i), keys.getY() + keys.getHeight() * 0.55f,
                           keys.getX() + third * static_cast<float>(i), keys.getBottom(), 1.1f);
            for (int i = 1; i < 3; ++i)
                g.fillRect(juce::Rectangle<float>(keys.getX() + third * static_cast<float>(i) - 1.8f, keys.getY(), 3.6f,
                                                  keys.getHeight() * 0.58f));
        }
    }

private:
    bool vocal = true;
};
constexpr int kKindMarkWidth = 18, kKindMarkGap = 5;

class SourceMark final : public RowMark
{
public:

    void paint(juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat().reduced(1.0f, 3.0f);
        g.setColour((isMouseOver() ? titleColour() : APP_COLOR_TEXT_MUTED).withAlpha(isMouseOver() ? 1.0f : 0.8f));
        // Five bars of a waveform, the middle tallest.
        const float heights[] = {0.35f, 0.7f, 1.0f, 0.6f, 0.3f};
        const float step = area.getWidth() / 5.0f;
        for (int i = 0; i < 5; ++i)
        {
            const float h = area.getHeight() * heights[i];
            g.fillRoundedRectangle(area.getX() + step * static_cast<float>(i) + step * 0.2f, area.getCentreY() - h * 0.5f,
                                   step * 0.6f, h, step * 0.3f);
        }
    }
};
constexpr int kSourceMarkWidth = 16;

/** A row's colour strip, at its left edge: pressed, the colours to choose
 *  from (the user, 2026-11-28: no menu between). Wider while pointed at. */
class ColourStrip final : public juce::Component, public juce::SettableTooltipClient
{
public:
    ColourStrip()
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        setRepaintsOnMouseActivity(true);
    }

    void set(juce::Colour newColour, float newAlpha)
    {
        colour = newColour;
        alpha = newAlpha;
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        const bool over = isMouseOver();
        const float x = over ? 4.0f : 5.0f, width = over ? 5.0f : 3.0f;
        g.setColour(theme::track(colour).withAlpha(alpha));
        g.fillRoundedRectangle(x, 9.0f, width, static_cast<float>(getHeight()) - 18.0f, width * 0.5f);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() && getParentComponent() != nullptr)
            getParentComponent()->mouseDown(e.getEventRelativeTo(getParentComponent())); // the row's menu
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (!e.mods.isPopupMenu() && getLocalBounds().contains(e.getPosition()) && onPress)
            onPress();
    }

    std::function<void()> onPress;

private:
    juce::Colour colour;
    float alpha = 1.0f;
};

/** A row's level: moved with the left button only (the user, 2026-11-28);
 *  a right press (or Ctrl+click) is the row's, its menu. No wheel either: a
 *  wheel over it scrolls the list (it moved levels by chance). Moved by its
 *  dot only, the dot following the mouse and lit under the pointer: the
 *  shared DotFader (StyledWidgets.h), the key page's scale level too. */
using LevelFader = DotFader;

} // namespace

// ---------------------------------------------------------------------------
// The colours to choose from

MixerPanel::ColourGrid::ColourGrid(int currentColour, std::function<void(int)> picked)
    : current(currentColour), onPicked(std::move(picked))
{
    const int rows = (kColourCount + kColumns - 1) / kColumns;
    setSize(2 * kPad + kColumns * kSwatch + (kColumns - 1) * kGap, 2 * kPad + rows * kSwatch + (rows - 1) * kGap);
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
}

juce::Rectangle<int> MixerPanel::ColourGrid::swatchBounds(int colour) const
{
    if (colour < 1 || colour > kColourCount)
        return {};
    const int i = colour - 1;
    return {kPad + (i % kColumns) * (kSwatch + kGap), kPad + (i / kColumns) * (kSwatch + kGap), kSwatch, kSwatch};
}

int MixerPanel::ColourGrid::colourAt(juce::Point<int> point) const
{
    for (int colour = 1; colour <= kColourCount; ++colour)
        if (swatchBounds(colour).expanded(kGap / 2).contains(point))
            return colour;
    return 0;
}

void MixerPanel::ColourGrid::paint(juce::Graphics& g)
{
    for (int colour = 1; colour <= kColourCount; ++colour)
    {
        const auto box = swatchBounds(colour).toFloat();
        g.setColour(theme::track(colourFor(colour)));
        g.fillRoundedRectangle(box.reduced(colour == hovered ? 0.0f : 2.0f), 5.0f);
        if (colour == current)
        {
            g.setColour(theme::palette().inkMax);
            g.drawRoundedRectangle(box.expanded(3.0f), 7.0f, 2.0f);
        }
    }
}

void MixerPanel::ColourGrid::mouseMove(const juce::MouseEvent& e)
{
    const int at = colourAt(e.getPosition());
    if (at != hovered)
    {
        hovered = at;
        repaint();
    }
}

void MixerPanel::ColourGrid::mouseExit(const juce::MouseEvent&)
{
    hovered = 0;
    repaint();
}

void MixerPanel::ColourGrid::mouseUp(const juce::MouseEvent& e)
{
    const int at = colourAt(e.getPosition());
    if (at == 0)
        return;
    current = at;
    repaint();
    // The box goes (later: it is closed from the message loop), the choice is said.
    if (auto* box = findParentComponentOfClass<juce::CallOutBox>())
        box->dismiss();
    if (onPicked)
        onPicked(at);
}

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
        // The name and the level typed: their wells, in the scheme in force.
        for (auto* field : {&editor, &levelEditor})
            theme::keep(*field, [](juce::Component& c)
                        {
                            c.setColour(juce::TextEditor::backgroundColourId, theme::grey(0xFF1E1E1Eu));
                            c.setColour(juce::TextEditor::textColourId, titleColour());
                            c.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
                            c.setColour(juce::TextEditor::focusedOutlineColourId, theme::grey(0x80E6E6E6u));
                        });
        editor.setIndents(3, 2);
        editor.onReturnKey = [this] { endRename(true); };
        editor.onEscapeKey = [this] { endRename(false); };
        editor.onFocusLost = [this] { endRename(true); };
        // The level typed (the user, 2026-11-28): its number pressed.
        levelEditor.setFont(AppFont::getFont(13.5f));
        levelEditor.setJustification(juce::Justification::centredRight);
        levelEditor.setIndents(3, 1);
        levelEditor.onReturnKey = [this] { endLevelEdit(true); };
        levelEditor.onEscapeKey = [this] { endLevelEdit(false); };
        levelEditor.onFocusLost = [this] { endLevelEdit(true); };
        strip.onPress = [this] { owner.showColoursFor(row.id); };
        for (auto* child : std::initializer_list<juce::Component*>{&strip, &slider, &mute, &solo, &locate, &notes, &source, &kind})
            addAndMakeVisible(child);
        addChildComponent(editor);
        addChildComponent(levelEditor);
    }

    void set(const Row& newRow, int newPlace, bool isSelected)
    {
        if (renaming && newRow.id != row.id)
            endRename(false);
        row = newRow;
        place = newPlace;
        selected = isSelected;
        applying = true;
        // Cmd+click (or a double click) puts it back to 0 dB (the user,
        // 2026-11-27; Cubase's).
        slider.setDoubleClickReturnValue(true, 0.0, juce::ModifierKeys::commandModifier);
        slider.setValue(row.gainDb, juce::dontSendNotification);
        mute.setToggleState(row.muted, juce::dontSendNotification);
        solo.setToggleState(row.solo, juce::dontSendNotification);
        notes.setToggleState(row.showNotes, juce::dontSendNotification);
        notes.setLit(colourFor(row.colour)); // ♪ lit in the track's colour
        applying = false;

        const bool playable = row.hasContent && row.status == Status::ready;
        slider.setVisible(row.hasContent && row.status == Status::ready);
        slider.setEnabled(playable);
        mute.setVisible(row.hasContent);
        solo.setVisible(row.hasContent);
        mute.setEnabled(playable);
        solo.setEnabled(playable);
        notes.setVisible(row.hasContent && row.notesToggle);
        notes.setTooltip(TR("mixer.show_notes"));
        locate.setVisible(row.hasContent && row.status == Status::missing);
        locate.setButtonText(TR("mixer.locate"));
        strip.set(colourFor(row.colour), row.hasContent ? 1.0f : 0.8f);
        strip.setTooltip(TR("mixer.colour"));
        kind.setVocal(row.editable);
        kind.setTooltip(TR(row.editable ? "mixer.add_lead" : "mixer.add_reference"));
        source.setVisible(showsSource());
        source.setTooltip(row.status == Status::missing ? row.sourcePath + "\n" + TR("mixer.source_missing")
                                                        : row.sourcePath);
        mute.setTooltip(TR("mixer.mute"));
        solo.setTooltip(TR("mixer.solo"));
        setMouseCursor(row.hasContent || row.status == Status::loading ? juce::MouseCursor::NormalCursor
                                                                       : juce::MouseCursor::PointingHandCursor);
        resized();
        repaint();
    }

    const Row& get() const { return row; }

    /** The room the name has on the first line. */
    juce::Rectangle<int> nameArea() const
    {
        auto line = juce::Rectangle<int>(kInsetX, kLineOneY, getWidth() - kInsetX - kPadRight, kLineOneHeight);
        line.removeFromLeft(kKindMarkWidth + kKindMarkGap);
        if (row.hasContent)
            line.removeFromRight(marksWidth() + 6);
        if (showsSource())
            line.removeFromRight(kSourceMarkWidth + 4);
        line.removeFromRight(tagsWidth());
        return line;
    }

    bool showsSource() const { return row.hasContent && row.sourcePath.isNotEmpty(); }
    SourceMark source;
    KindMark kind;

    void resized() override
    {
        strip.setBounds(0, 0, kInsetX - 1, getHeight());
        auto line = juce::Rectangle<int>(kInsetX, kLineOneY, getWidth() - kInsetX - kPadRight, kLineOneHeight);
        kind.setBounds(line.removeFromLeft(kKindMarkWidth).withSizeKeepingCentre(kKindMarkWidth, kMarkHeight));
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
        source.setBounds(line.removeFromRight(kSourceMarkWidth).withSizeKeepingCentre(kSourceMarkWidth, kMarkHeight));

        auto second = juce::Rectangle<int>(kInsetX, kLineTwoY, getWidth() - kInsetX - kPadRight, kLineTwoHeight);
        locate.setBounds(second.removeFromRight(kLocateWidth));
        slider.setBounds(juce::Rectangle<int>(kInsetX - 4, kLineTwoY - 2,
                                              getWidth() - kInsetX - kPadRight - kLevelWidth + 2, kLineTwoHeight + 4));
        editor.setBounds(nameArea().expanded(3, 1));
        levelEditor.setBounds(levelArea().expanded(2, 1));
    }

    void paint(juce::Graphics& g) override
    {
        const auto colour = theme::track(colourFor(row.colour)); // as drawn in the scheme
        const auto area = getLocalBounds().toFloat().reduced(kBorder * 0.5f);
        const bool dropHere = owner.dropTarget == row.id;

        if (!row.hasContent)
        {
            // An empty track: where a file goes.
            if (selected)
            {
                g.setColour(selectedFill());
                g.fillRoundedRectangle(area, kCorner);
            }
            dashedRound(g, area, dropHere ? dropColour() : selected ? colour : dashColour());
            auto text = getLocalBounds().withTrimmedLeft(kInsetX + kKindMarkWidth + kKindMarkGap).withTrimmedRight(kPadRight);
            g.setFont(AppFont::getFont(15.0f));
            g.setColour(titleColour());
            g.drawText(shownName(row, place), text.removeFromTop(kLineOneY + kLineOneHeight).withTrimmedTop(kLineOneY),
                       juce::Justification::centredLeft, true);
            g.setFont(AppFont::getFont(13.0f));
            g.setColour(APP_COLOR_TEXT_MUTED);
            g.drawFittedText(emptyHint(row),
                             juce::Rectangle<int>(kInsetX, kLineTwoY - 2, getWidth() - kInsetX - kPadRight,
                                                  kLineTwoHeight + 4),
                             juce::Justification::centredLeft, 1, 0.7f);
            return;
        }

        // (Its frame on its way to or from this row: drawn by the panel.)
        const bool framed = selected && !owner.frameGlide.active;
        if (framed)
        {
            g.setColour(selectedFill());
            g.fillRoundedRectangle(area, kCorner);
        }
        g.setColour(dropHere ? dropColour() : framed ? colour : colour.withAlpha(kIdleBorderAlpha));
        g.drawRoundedRectangle(area, kCorner, dropHere ? 2.0f : kBorder);

        // The name, dimmed when the track is not heard; then its tags.
        const bool playable = row.status == Status::ready;
        if (!renaming)
        {
            g.setFont(AppFont::getFont(15.0f));
            g.setColour(row.heard && playable ? titleColour() : dimColour());
            g.drawText(shownName(row, place), nameArea(), juce::Justification::centredLeft, true);
        }
        int tagX = nameArea().getRight();
        const auto tag = [&](const juce::String& text, bool filled, bool drawn = true)
        {
            const int width = widthOf(tagFont(), text) + 2 * kTagPad;
            if (drawn)
                drawTag(g, juce::Rectangle<int>(tagX + 4, kLineOneY + 2, width, kLineOneHeight - 4).toFloat(), text,
                        colour, filled);
            tagX += width + 4;
        };
        // The lead on the canvas "Editing" (filled); the others nothing (the
        // user, 2026-11-27: two tags side by side confused). While it moves
        // to another row it is drawn over the rows, not here (its room kept).
        if (row.editable && row.editing)
            tag(TR("mixer.tag_editing"), true, !owner.tagGlide.active);
        if (row.instrumental)
            tag(TR("mixer.tag_instrumental"), false);

        // The second line: the level beside the fader, or what is the matter with the file.
        auto second = juce::Rectangle<int>(kInsetX, kLineTwoY, getWidth() - kInsetX - kPadRight, kLineTwoHeight);
        if (row.status == Status::ready)
        {
            // While it is typed over, the editor is where the number was.
            if (!typingLevel)
            {
                g.setFont(AppFont::getFont(13.5f));
                g.setColour(APP_COLOR_TEXT_MUTED);
                g.drawText(levelText(row.gainDb), second.removeFromRight(kLevelWidth),
                           juce::Justification::centredRight, false);
            }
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
        if (canTypeLevel() && levelArea().contains(e.getPosition()))
        {
            beginLevelEdit();
            return;
        }
        // An empty row is where a file is chosen for it.
        if (!row.hasContent && row.status != Status::loading && e.getNumberOfClicks() < 2 && owner.onChooseFile)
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

    juce::TextEditor* editorIfShown() { return renaming ? &editor : nullptr; }
    juce::TextEditor* levelEditorIfShown() { return typingLevel ? &levelEditor : nullptr; }

    /** Where the level's number is, beside the fader. */
    juce::Rectangle<int> levelArea() const
    {
        return juce::Rectangle<int>(kInsetX, kLineTwoY, getWidth() - kInsetX - kPadRight, kLineTwoHeight)
            .removeFromRight(kLevelWidth);
    }
    bool canTypeLevel() const { return row.hasContent && row.status == Status::ready; }

    void beginLevelEdit()
    {
        if (typingLevel)
            return;
        typingLevel = true;
        levelEditor.setText(juce::String(row.gainDb, 1), false);
        levelEditor.setVisible(true);
        levelEditor.grabKeyboardFocus();
        levelEditor.selectAll();
        repaint();
    }

    void endLevelEdit(bool keep)
    {
        if (!typingLevel)
            return;
        typingLevel = false; // first: hiding the editor loses the focus
        const auto typed = levelEditor.getText();
        levelEditor.setVisible(false);
        repaint();
        if (!keep)
            return;
        const auto level = typedLevel(typed);
        if (!level || std::abs(*level - row.gainDb) < 1.0e-4f)
            return;
        row.gainDb = *level;
        applying = true;
        slider.setValue(row.gainDb, juce::dontSendNotification);
        applying = false;
        repaint();
        if (owner.onGainChanged)
            owner.onGainChanged(row.id, row.gainDb);
    }

    ColourStrip strip;
    LevelFader slider;
    MarkButton mute{"M", juce::Colour(0xFFE8A33Du)}, solo{"S", juce::Colour(0xFFE9DC5Au)};
    CompactSelectionButton locate;
    MarkButton notes{juce::String::fromUTF8("\xe2\x99\xaa"), juce::Colour(0xFF8FC7FFu)};

    /** A reference can go; a lead, while another lead is beside it - from
     *  the row's menu (no × on the row: the user, 2026-11-27, against a
     *  click by mistake). */
    bool removable() const { return !row.editable || row.removable; }
    int marksWidth() const { return (row.notesToggle ? 3 : 2) * kMarkWidth + (row.notesToggle ? 2 : 1) * kMarkGap; }

    // How it looked with its recording, taken when it lost it: a lead taken
    // away is first given without its notes, then gone; what fades out where
    // it was is this (not the empty row of that moment).
    juce::Image lastFull;
    double lastFullAt = 0.0;

    /** Where the "Editing" tag is, in the row's space (empty: it has none). */
    juce::Rectangle<float> editingTagBox() const
    {
        if (!row.hasContent || !row.editable || !row.editing)
            return {};
        const int width = widthOf(tagFont(), TR("mixer.tag_editing")) + 2 * kTagPad;
        return juce::Rectangle<int>(nameArea().getRight() + 4, kLineOneY + 2, width, kLineOneHeight - 4).toFloat();
    }
    juce::Colour tagColour() const { return theme::track(colourFor(row.colour)); }

private:
    int tagsWidth() const
    {
        const auto font = AppFont::getFont(12.0f);
        int width = 0;
        if (row.editable && row.editing)
            width += widthOf(font, TR("mixer.tag_editing")) + 2 * kTagPad + 4;
        if (row.instrumental)
            width += widthOf(font, TR("mixer.tag_instrumental")) + 2 * kTagPad + 4;
        return width > 0 ? width + 4 : 0;
    }


    MixerPanel& owner;
    Row row;
    int place = 1;
    bool selected = false;
    bool applying = false;
    bool renaming = false;
    juce::TextEditor editor;
    bool typingLevel = false;
    juce::TextEditor levelEditor;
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
                    dropHere ? dropColour() : highlighted ? titleColour().withAlpha(0.7f) : dashColour());
        g.setFont(AppFont::getFont(15.0f));
        g.setColour(dropHere || highlighted ? titleColour() : APP_COLOR_TEXT_MUTED);
        g.drawFittedText(juce::String::fromUTF8("\xef\xbc\x8b ") + TR(label),
                         getLocalBounds().reduced(kInsetX / 2, 0), juce::Justification::centred, 1, 0.7f);
    }

    const juce::String& getLabelKey() const { return label; }

private:
    MixerPanel& owner;
    juce::String label, target;
};

// ---------------------------------------------------------------------------
// The row frame and the "Editing" tag moving (motion.md section 3): the
// selected row's frame (its fill and its border in the track's colour) to
// the row selected, the tag to the lead put on the canvas. Each slides from
// where it was to its place on the other row on the shared curve, its
// colour going from one track's to the other's; the frame under the rows
// (MixerPanel::paint), the tag over them (paintOverChildren); the rows do
// not draw them while they move. Turned to a third row on the way, each goes
// on from where it is. Reduce Motion: they do not move; the one fades out
// where it was as the other fades in, 150 ms.

float MixerPanel::Glide::fraction() const { return total > 0.0f ? juce::jmin(1.0f, elapsed / total) : 1.0f; }
bool MixerPanel::Glide::done() const { return elapsed >= total; }

juce::Rectangle<float> MixerPanel::Glide::boxNow() const
{
    if (still)
        return to;
    const float e = done() ? 1.0f : motion::ease(fraction());
    return {from.getX() + (to.getX() - from.getX()) * e, from.getY() + (to.getY() - from.getY()) * e,
            from.getWidth() + (to.getWidth() - from.getWidth()) * e,
            from.getHeight() + (to.getHeight() - from.getHeight()) * e};
}

juce::Colour MixerPanel::Glide::colourNow() const
{
    return still ? toTint : fromTint.interpolatedWith(toTint, done() ? 1.0f : motion::ease(fraction()));
}

bool MixerPanel::tagMoving() const { return tagGlide.active; }
juce::Rectangle<float> MixerPanel::movingTagBox() const { return tagGlide.active ? tagGlide.boxNow() : juce::Rectangle<float>(); }
juce::Colour MixerPanel::movingTagColour() const { return tagGlide.active ? tagGlide.colourNow() : juce::Colour(); }
bool MixerPanel::frameMoving() const { return frameGlide.active; }
juce::Rectangle<float> MixerPanel::movingFrameBox() const { return frameGlide.active ? frameGlide.boxNow() : juce::Rectangle<float>(); }
juce::Colour MixerPanel::movingFrameColour() const { return frameGlide.active ? frameGlide.colourNow() : juce::Colour(); }

juce::Rectangle<float> MixerPanel::editingTagBox(const juce::String& id) const
{
    const auto* row = find(id);
    if (row == nullptr)
        return {};
    const auto box = row->editingTagBox();
    return box.isEmpty() ? box : box.translated(static_cast<float>(row->getX()), static_cast<float>(row->getY()));
}

juce::Rectangle<float> MixerPanel::selectionFrameBox(const juce::String& id) const
{
    const auto* row = find(id);
    if (row == nullptr || id != state.selectedId || !row->get().hasContent)
        return {};
    return row->getBounds().toFloat().reduced(kBorder * 0.5f);
}

void MixerPanel::advanceMoves(float ms)
{
    bool ended = false;
    if (rowsMove.active && rowsMove.elapsed < rowsMove.total)
    {
        rowsMove.elapsed = std::min(rowsMove.total, rowsMove.elapsed + ms);
        placeRows();
        repaint();
        ended = rowsMove.elapsed >= rowsMove.total;
    }
    for (auto* glide : {&frameGlide, &tagGlide})
    {
        if (!glide->active || glide->done())
            continue;
        const auto before = glide->boxNow();
        glide->elapsed = std::min(glide->total, glide->elapsed + ms);
        // Where it goes, as that row slides now.
        const auto there = glide == &frameGlide ? selectionFrameBox(glide->toId) : editingTagBox(glide->toId);
        if (!there.isEmpty())
            glide->to = there;
        repaint(before.getUnion(glide->boxNow()).expanded(3.0f).getSmallestIntegerContainer());
        ended = ended || glide->done();
    }
    if (!ended)
        return;
    // Ended off the frame's own call: the rows draw them again.
    juce::MessageManager::callAsync([safe = juce::Component::SafePointer<MixerPanel>(this)] {
        if (safe == nullptr)
            return;
        if (safe->rowsMove.active && safe->rowsMove.elapsed >= safe->rowsMove.total)
            safe->endRowsMove();
        for (auto* glide : {&safe->frameGlide, &safe->tagGlide})
            if (glide->active && glide->done())
                safe->endMove(*glide);
    });
}

void MixerPanel::startMoveFrames()
{
    if (moveFrames != nullptr)
        return;
    moveLast = juce::Time::getMillisecondCounterHiRes();
    moveFrames = std::make_unique<juce::VBlankAttachment>(this, [this] {
        const double t = juce::Time::getMillisecondCounterHiRes();
        advanceMoves(static_cast<float>(juce::jlimit(0.0, 50.0, t - moveLast)));
        moveLast = t;
    });
}

float MixerPanel::leavingOpacity(int index) const
{
    if (index < 0 || index >= rowsLeaving())
        return 0.0f;
    const float f = rowsMove.fraction();
    const float gone = rowsMove.still ? f : juce::jlimit(0.0f, 1.0f, f / kLeaveBy);
    return rowsMove.leaving[static_cast<size_t>(index)].from * (1.0f - gone * gone * (3.0f - 2.0f * gone));
}

// Each part between where it was and where it goes, on the shared curve;
// what arrives coming in over the second half (Reduce Motion: in place, a
// fade over all of it). At the end exactly where it goes.
void MixerPanel::placeRows()
{
    const float f = rowsMove.fraction();
    const bool atEnd = !rowsMove.active || f >= 1.0f;
    const float e = atEnd || rowsMove.still ? 1.0f : motion::ease(f);
    for (const auto& path : rowsMove.paths)
    {
        const auto& a = path.from;
        const auto& b = path.to;
        const auto mix = [e](int x, int y) { return juce::roundToInt(static_cast<float>(x) + (y - x) * e); };
        path.what->setBounds(mix(a.getX(), b.getX()), mix(a.getY(), b.getY()), mix(a.getWidth(), b.getWidth()),
                             mix(a.getHeight(), b.getHeight()));
    }
    for (const auto& coming : rowsMove.arriving)
    {
        if (coming.what == nullptr)
            continue;
        float shown = 1.0f;
        if (!atEnd)
        {
            const float x = rowsMove.still ? f : juce::jlimit(0.0f, 1.0f, (f - kArriveFrom) / (1.0f - kArriveFrom));
            shown = coming.from + (1.0f - coming.from) * x * x * (3.0f - 2.0f * x);
        }
        coming.what->setAlpha(shown);
    }
}

void MixerPanel::endRowsMove()
{
    if (!rowsMove.active)
        return;
    rowsMove.elapsed = rowsMove.total;
    placeRows();
    rowsMove = {};
    for (const auto& [what, target] : layoutTargets)
        what->setBounds(target);
    if (!frameGlide.active && !tagGlide.active)
        moveFrames.reset();
    repaint();
    heightMayHaveChanged(); // the room the rows gone had
}

void MixerPanel::endMove(Glide& glide)
{
    if (!glide.active)
        return;
    glide.active = false;
    if (!frameGlide.active && !tagGlide.active && !rowsMove.active)
        moveFrames.reset();
    repaint();
    for (auto& row : rows) // drawn by their rows again, where the move ended
        row->repaint();
}

void MixerPanel::follow(Glide& glide, Shown& shown, const juce::String& nowId, juce::Rectangle<float> nowBox,
                        juce::Colour nowColour)
{
    const double now = juce::Time::getMillisecondCounterHiRes();
    if (nowId.isEmpty())
    {
        if (shown.goneAt <= 0.0)
            shown.goneAt = now;
        endMove(glide);
        return;
    }
    const double goneFor = shown.goneAt > 0.0 ? now - shown.goneAt : 0.0;
    shown.goneAt = 0.0;
    if (nowId == shown.id)
    {
        shown.box = nowBox; // (the same row: laid out again, perhaps)
        shown.colour = nowColour;
        return;
    }
    // From where it is (moving), else from where it was last drawn - not
    // from long ago (a track taken away, another read in much later).
    juce::Rectangle<float> fromBox;
    juce::Colour fromColour;
    if (glide.active)
    {
        fromBox = glide.boxNow();
        fromColour = glide.colourNow();
    }
    else if (shown.id.isNotEmpty() && goneFor < kMoveMemoryMs)
    {
        fromBox = shown.box;
        fromColour = shown.colour;
    }
    shown.id = nowId;
    shown.box = nowBox;
    shown.colour = nowColour;
    if (fromBox.isEmpty() || getWidth() <= 0)
    {
        endMove(glide);
        return;
    }
    glide.from = fromBox;
    glide.to = nowBox;
    glide.fromTint = fromColour;
    glide.toTint = nowColour;
    glide.still = motion::stillWanted()();
    glide.elapsed = 0.0f;
    glide.total = (glide.still ? Glide::kStillMs : Glide::kMs) * motion::slowedBy();
    glide.active = true;
    glide.toId = nowId;
    moveWidth = getWidth();
    startMoveFrames();
    repaint();
    for (auto& row : rows) // no longer drawn by their rows while they move
        row->repaint();
}

namespace
{
void drawFrame(juce::Graphics& g, juce::Rectangle<float> box, juce::Colour colour, float opacity)
{
    g.setColour(selectedFill().withMultipliedAlpha(opacity));
    g.fillRoundedRectangle(box, kCorner);
    g.setColour(colour.withMultipliedAlpha(opacity));
    g.drawRoundedRectangle(box, kCorner, kBorder);
}
} // namespace

// ---------------------------------------------------------------------------
// The panel

MixerPanel::MixerPanel()
{
    setOpaque(false);
    // One "+ Add track": what is added is told by the files (the user,
    // 2026-11-29: a voice and an instrumental are easy to tell apart).
    addTrackRow = std::make_unique<AddRow>(*this, "mixer.add_track", "+");
    addTrackRow->onClick = [this]
    {
        if (onAddTrack)
            onAddTrack();
    };
    addAndMakeVisible(*addTrackRow);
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

std::optional<float> MixerPanel::typedLevel(const juce::String& text)
{
    auto typed = text.trim().toLowerCase().replace("db", "").trim();
    if (typed == "-inf" || typed == juce::String::fromUTF8("-\xe2\x88\x9e"))
        return static_cast<float>(kMinDb);
    if (!typed.containsAnyOf("0123456789") || !typed.containsOnly("+-.,0123456789"))
        return std::nullopt;
    const double level = juce::jlimit(kMinDb, kMaxDb, typed.replaceCharacter(',', '.').getDoubleValue());
    return static_cast<float>(std::round(level * 10.0) / 10.0);
}

juce::TextEditor* MixerPanel::levelEditor(const juce::String& id)
{
    auto* row = find(id);
    return row != nullptr ? row->levelEditorIfShown() : nullptr;
}

juce::Rectangle<int> MixerPanel::levelBounds(const juce::String& id) const
{
    const auto* row = find(id);
    return row != nullptr && row->canTypeLevel() ? row->levelArea() : juce::Rectangle<int>();
}

juce::Colour MixerPanel::colourFor(int colour)
{
    return juce::Colour(kPalette[static_cast<size_t>(juce::jlimit(1, kColourCount, colour) - 1)]);
}

juce::String MixerPanel::emptyHint(const Row& row)
{
    if (row.status == Status::loading)
        return TR(row.analysing ? "mixer.analysing" : "mixer.loading");
    return TR(row.editable ? "mixer.empty_voice" : "mixer.empty_track");
}

juce::String MixerPanel::shownName(const Row& row, int place)
{
    return row.name.isNotEmpty() ? row.name : TR("mixer.track_n").replace("{n}", juce::String(place));
}

void MixerPanel::refreshLocalisedText()
{
    wizardButton.setButtonText(TR("mixer.wizard"));
    addTrackRow->setTitle(TR("mixer.add_track"));
    for (size_t i = 0; i < rows.size() && i < state.rows.size(); ++i)
        rows[i]->set(state.rows[i], shownPlace(i), state.rows[i].id == state.selectedId);
    repaint();
}

void MixerPanel::setState(const State& given)
{
    // The accompaniment first, whatever the session's order (the user,
    // 2026-11-28: at the top, beside the accompaniment lane); the rest as given.
    auto newState = given;
    std::stable_partition(newState.rows.begin(), newState.rows.end(), [](const Row& row) { return row.instrumental; });
    bool sameRows = newState.rows.size() == state.rows.size();
    for (size_t i = 0; sameRows && i < newState.rows.size(); ++i)
        sameRows = newState.rows[i].id == state.rows[i].id;
    state = std::move(newState);
    applyState(!sameRows);

    // The "Editing" tag and the selected row's frame now, where the rows
    // draw them. A lead coming onto the canvas is given first without its
    // notes (no tag, no frame on its row yet): they move when the row has
    // them, from where they were last drawn.
    juce::String tagId, frameId;
    juce::Rectangle<float> tagBox, frameBox;
    juce::Colour tagColour, frameColour;
    for (const auto& row : state.rows)
    {
        const auto colour = theme::track(colourFor(row.colour));
        if (row.editable && row.editing)
            if (const auto box = editingTagBox(row.id); !box.isEmpty())
            {
                tagId = row.id;
                tagBox = box;
                tagColour = colour;
            }
        if (const auto box = selectionFrameBox(row.id); !box.isEmpty())
        {
            frameId = row.id;
            frameBox = box;
            frameColour = colour;
        }
    }
    follow(frameGlide, frameShown, frameId, frameBox, frameColour);
    follow(tagGlide, tagShown, tagId, tagBox, tagColour);
}

void MixerPanel::applyState(bool rebuilt)
{
    // Rows come or gone, on screen, to a list that had some: a move from
    // where each part is now (motion.md section 3).
    const bool moves = rebuilt && !rows.empty() && getWidth() > 0 && (isShowing() || movesWhenHidden);
    std::vector<std::pair<juce::Component*, juce::Rectangle<int>>> before;
    std::vector<RowsMove::Leaving> leaving;
    if (moves)
    {
        for (auto& row : rows)
            before.push_back({row.get(), row->getBounds()});
        before.push_back({addTrackRow.get(), addTrackRow->getBounds()});
        before.push_back({&wizardButton, wizardButton.getBounds()});
        for (auto& row : rows)
        {
            bool stays = false;
            for (const auto& given : state.rows)
                stays = stays || given.id == row->get().id;
            if (!stays && !row->getBounds().isEmpty())
            {
                const bool justEmptied = row->lastFull.isValid() &&
                                         juce::Time::getMillisecondCounterHiRes() - row->lastFullAt < kMoveMemoryMs;
                leaving.push_back({justEmptied ? row->lastFull
                                               : row->createComponentSnapshot(
                                                     row->getLocalBounds(), true,
                                                     juce::Component::getApproximateScaleFactorForComponent(row.get())),
                                   row->getBounds(), row->getAlpha()});
            }
        }
        // (Ones still fading out from a move before: on from where they are.)
        for (int i = 0; i < rowsLeaving(); ++i)
            leaving.push_back({rowsMove.leaving[static_cast<size_t>(i)].picture, rowsMove.leaving[static_cast<size_t>(i)].at,
                               leavingOpacity(i)});
    }
    if (!moves && (rebuilt || rows.size() != state.rows.size()))
        endRowsMove(); // (before any row it moves is gone)
    if (rebuilt || rows.size() != state.rows.size())
    {
        // The rows that stay are the same rows (they move); the others go.
        std::vector<std::unique_ptr<TrackRow>> kept;
        for (const auto& given : state.rows)
        {
            std::unique_ptr<TrackRow> row;
            for (auto& old : rows)
                if (old != nullptr && old->get().id == given.id)
                {
                    row = std::move(old);
                    break;
                }
            if (row == nullptr)
            {
                row = std::make_unique<TrackRow>(*this);
                addAndMakeVisible(*row);
            }
            kept.push_back(std::move(row));
        }
        rows = std::move(kept);
    }
    for (size_t i = 0; i < rows.size(); ++i)
    {
        auto& row = *rows[i];
        if (row.get().hasContent && !state.rows[i].hasContent && row.get().id == state.rows[i].id &&
            !row.getBounds().isEmpty() && (isShowing() || movesWhenHidden))
        {
            row.lastFull = row.createComponentSnapshot(row.getLocalBounds(), true,
                                                       juce::Component::getApproximateScaleFactorForComponent(&row));
            row.lastFullAt = juce::Time::getMillisecondCounterHiRes();
        }
        row.set(state.rows[i], shownPlace(i), state.rows[i].id == state.selectedId);
    }
    if (dropTarget.isNotEmpty() && dropTarget != "+" && find(dropTarget) == nullptr)
        dropTarget.clear();
    if (moves)
    {
        const int heldHeight = rowsMove.active ? rowsMove.heldHeight : lastHeight;
        std::vector<juce::Component*> wasArriving;
        std::vector<float> wasAt;
        for (const auto& coming : rowsMove.arriving)
            if (coming.what != nullptr)
            {
                wasArriving.push_back(coming.what.getComponent());
                wasAt.push_back(coming.what->getAlpha());
            }
        rowsMove = {};
        rowsMove.heldHeight = heldHeight;
        resized(); // (the places they go: layoutTargets)
        for (const auto& [what, target] : layoutTargets)
        {
            bool was = false;
            for (const auto& [old, at] : before)
                if (old == what)
                {
                    was = true;
                    if (at != target)
                        rowsMove.paths.push_back({what, at, target});
                }
            if (!was)
                rowsMove.arriving.push_back({what, 0.0f});
        }
        for (size_t i = 0; i < wasArriving.size(); ++i) // half in from a move before: on from there
        {
            bool listed = false;
            for (const auto& coming : rowsMove.arriving)
                listed = listed || coming.what == wasArriving[i];
            bool stays = false;
            for (const auto& [what, target] : layoutTargets)
                stays = stays || what == wasArriving[i];
            if (!listed && stays)
                rowsMove.arriving.push_back({wasArriving[i], wasAt[i]});
        }
        rowsMove.leaving = std::move(leaving);
        rowsMove.still = motion::stillWanted()();
        rowsMove.total = (rowsMove.still ? RowsMove::kStillMs : RowsMove::kMs) * motion::slowedBy();
        rowsMove.active = !rowsMove.paths.empty() || !rowsMove.arriving.empty() || !rowsMove.leaving.empty();
        if (rowsMove.active)
        {
            moveWidth = getWidth();
            placeRows();
            startMoveFrames();
        }
    }
    else
        resized();
    repaint();
    heightMayHaveChanged();
}

int MixerPanel::getPreferredHeight() const
{
    const int height = topInset + static_cast<int>(state.rows.size()) * (kRowHeight + kRowGap) + kAddHeight +
                       kCardGap + kButtonHeight;
    // Rows gone: the room kept till the ones below have slid up into it.
    return rowsMove.active ? std::max(height, rowsMove.heldHeight) : height;
}

void MixerPanel::setTopInset(int pixels)
{
    pixels = std::max(0, pixels);
    if (pixels == topInset)
        return;
    topInset = pixels;
    resized();
    heightMayHaveChanged();
}

void MixerPanel::heightMayHaveChanged()
{
    const int height = getPreferredHeight();
    if (height != lastHeight)
    {
        lastHeight = height;
        if (onPreferredHeightChanged)
            onPreferredHeightChanged();
    }
}

void MixerPanel::resized()
{
    if (getWidth() != moveWidth) // (their places were in the old layout)
    {
        endMove(frameGlide);
        endMove(tagGlide);
        endRowsMove();
    }
    layoutTargets.clear();
    int y = topInset;
    for (auto& row : rows)
    {
        layoutTargets.push_back({row.get(), {0, y, getWidth(), kRowHeight}});
        y += kRowHeight + kRowGap;
    }
    layoutTargets.push_back({addTrackRow.get(), {0, y, getWidth(), kAddHeight}});
    layoutTargets.push_back({&wizardButton, {0, y + kAddHeight + kCardGap, getWidth(), kButtonHeight}});
    for (const auto& [what, target] : layoutTargets)
    {
        bool moving = false;
        for (auto& path : rowsMove.paths)
            if (path.what == what)
            {
                path.to = target; // (laid out again on the way: where it goes now)
                moving = true;
            }
        if (!moving || !rowsMove.active)
            what->setBounds(target);
    }
    if (rowsMove.active)
        placeRows();
    if (const auto box = editingTagBox(tagShown.id); !box.isEmpty())
        tagShown.box = box;
    if (const auto box = selectionFrameBox(frameShown.id); !box.isEmpty())
        frameShown.box = box;
}

void MixerPanel::paint(juce::Graphics& g)
{
    // Rows taken away, fading where they were (under the rows sliding up).
    for (int i = 0; i < rowsLeaving(); ++i)
    {
        const auto& gone = rowsMove.leaving[static_cast<size_t>(i)];
        g.setOpacity(leavingOpacity(i));
        g.drawImage(gone.picture, gone.at.toFloat());
    }
    g.setOpacity(1.0f);
    // The selected row's frame on its way (under the rows).
    if (!frameGlide.active)
        return;
    if (frameGlide.still)
    {
        const float f = frameGlide.fraction();
        drawFrame(g, frameGlide.from, frameGlide.fromTint, 1.0f - f);
        drawFrame(g, frameGlide.to, frameGlide.toTint, f);
        return;
    }
    drawFrame(g, frameGlide.boxNow(), frameGlide.colourNow(), 1.0f);
}

void MixerPanel::paintOverChildren(juce::Graphics& g)
{
    // The "Editing" tag on its way (over the rows).
    if (!tagGlide.active)
        return;
    const auto text = TR("mixer.tag_editing");
    if (tagGlide.still)
    {
        const float f = tagGlide.fraction();
        drawTag(g, tagGlide.from, text, tagGlide.fromTint, true, 1.0f - f);
        drawTag(g, tagGlide.to, text, tagGlide.toTint, true, f);
        return;
    }
    drawTag(g, tagGlide.boxNow(), text, tagGlide.colourNow(), true);
}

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
            return shownPlace(i);
    return 0;
}

int MixerPanel::shownPlace(size_t index) const
{
    int place = 0;
    for (size_t i = 0; i <= index && i < state.rows.size(); ++i)
        place += state.rows[i].instrumental ? 0 : 1;
    return std::max(1, place);
}

juce::Component* MixerPanel::colourStrip(const juce::String& id)
{
    auto* row = find(id);
    return row != nullptr ? &row->strip : nullptr;
}

void MixerPanel::showColoursFor(const juce::String& id)
{
    auto* row = find(id);
    if (row == nullptr)
        return;
    juce::Component::SafePointer<MixerPanel> safeThis(this);
    auto grid = std::make_unique<ColourGrid>(row->get().colour,
                                             [safeThis, id](int colour)
                                             {
                                                 if (safeThis != nullptr && safeThis->onColourChanged)
                                                     safeThis->onColourChanged(id, colour);
                                             });
    const auto area = row->strip.getScreenBounds();
    if (showColours)
        showColours(std::move(grid), area);
    else
        juce::CallOutBox::launchAsynchronously(std::move(grid), area, nullptr);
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

bool MixerPanel::canRemove(const juce::String& id) const
{
    for (const auto& row : rows)
        if (row->get().id == id)
            return row->removable();
    return false;
}

void MixerPanel::removeTrack(const juce::String& id)
{
    if (canRemove(id) && onRemoveTrack)
        onRemoveTrack(id);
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

juce::Button& MixerPanel::addTrackButton() { return *addTrackRow; }

juce::Component* MixerPanel::kindMark(const juce::String& id)
{
    auto* row = find(id);
    return row != nullptr ? &row->kind : nullptr;
}

bool MixerPanel::showsVocalMark(const juce::String& id)
{
    auto* row = find(id);
    return row != nullptr && row->kind.isVocal();
}

juce::Component* MixerPanel::sourceMark(const juce::String& id)
{
    auto* row = find(id);
    return row != nullptr && row->source.isVisible() ? &row->source : nullptr;
}

juce::Button* MixerPanel::notesButton(const juce::String& id)
{
    auto* row = find(id);
    return row != nullptr && row->notes.isVisible() ? &row->notes : nullptr;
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
    if (row->removable())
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
                           else if (chosen == 5)
                               panel.removeTrack(id);
                       });
}

// ---- files dragged over the panel

MixerPanel::DropPlace MixerPanel::placeAt(juce::Point<int> point) const
{
    for (const auto& row : rows)
        if (row->getBounds().contains(point))
            return {true, row->get().id};
    return {};
}

void MixerPanel::setDropTarget(const juce::String& target)
{
    if (dropTarget == target)
        return;
    dropTarget = target;
    for (auto& row : rows)
        row->repaint();
    addTrackRow->repaint();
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
    setDropTarget(place.onRow ? place.rowId : juce::String("+"));
}

void MixerPanel::fileDragExit(const juce::StringArray&) { setDropTarget({}); }

void MixerPanel::filesDropped(const juce::StringArray& files, int x, int y)
{
    const auto place = placeAt({x, y});
    setDropTarget({});
    if (onFilesDropped && !files.isEmpty())
        onFilesDropped(files, place);
}
