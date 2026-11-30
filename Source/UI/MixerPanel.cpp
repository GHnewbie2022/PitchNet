#include "MixerPanel.h"
#include "Components/AppFont.h"
#include "../Models/SessionSerializer.h"
#include "../Utils/AudioFileTypes.h"
#include "../Utils/UI/Theme.h"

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
constexpr float kCorner = 6.0f;
constexpr float kBorder = 1.5f;
constexpr float kIdleBorderAlpha = 0.3f; // as the plug-in's track list draws a track that is not the active one

const juce::Colour selectedFill{0xFF353535u};
const juce::Colour titleColour{0xFFE6E6E6u};
const juce::Colour dimColour{0xFF7C7C7Cu};
const juce::Colour dashColour{0x66E6E6E6u};
const juce::Colour dropColour{0xFFFFFFFFu};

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
        const auto ink = (isMouseOver() ? titleColour : APP_COLOR_TEXT_MUTED).withAlpha(isMouseOver() ? 1.0f : 0.85f);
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
        g.setColour((isMouseOver() ? titleColour : APP_COLOR_TEXT_MUTED).withAlpha(isMouseOver() ? 1.0f : 0.8f));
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
        g.setColour(colour.withAlpha(alpha));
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
 *  wheel over it scrolls the list (it moved levels by chance). */
class LevelFader final : public MacroSlider
{
public:
    LevelFader()
    {
        setScrollWheelEnabled(false);
        setSliderSnapsToMousePosition(false); // the dot moved by as much as dragged
    }

    /** Pressed on the dot (the user, 2026-11-29: a press elsewhere on the
     *  bar moved the level by mistake). */
    bool onThumb(juce::Point<int> at) const
    {
        const float radius = static_cast<float>(getLookAndFeel().getSliderThumbRadius(const_cast<LevelFader&>(*this)));
        return std::abs(static_cast<float>(at.x) - getPositionOfValue(getValue())) <= radius + 2.0f;
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        ignoring = e.mods.isPopupMenu() || !e.mods.isLeftButtonDown()
                   || (!onThumb(e.getPosition()) && !e.mods.isCommandDown()); // Cmd+click: back to 0 dB, anywhere
        if (!ignoring)
            MacroSlider::mouseDown(e);
        else if (getParentComponent() != nullptr)
            getParentComponent()->mouseDown(e.getEventRelativeTo(getParentComponent()));
    }
    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (!ignoring)
            MacroSlider::mouseDrag(e);
    }
    void mouseUp(const juce::MouseEvent& e) override
    {
        if (!ignoring)
            MacroSlider::mouseUp(e);
        ignoring = false;
    }
    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        if (!ignoring && !e.mods.isPopupMenu())
            MacroSlider::mouseDoubleClick(e);
    }

    /** The dot follows the mouse: the whole range is the bar's length, not
     *  JUCE's 250 px (the user, 2026-11-30: dragged to the left end, the
     *  dot stopped just past the middle). */
    void resized() override
    {
        MacroSlider::resized();
        const int length = getLookAndFeel().getSliderLayout(*this).sliderBounds.getWidth();
        setMouseDragSensitivity(juce::jmax(1, length));
    }

private:
    bool ignoring = false;
};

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
        g.setColour(colourFor(colour));
        g.fillRoundedRectangle(box.reduced(colour == hovered ? 0.0f : 2.0f), 5.0f);
        if (colour == current)
        {
            g.setColour(juce::Colours::white);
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
        editor.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xFF1E1E1Eu));
        editor.setColour(juce::TextEditor::textColourId, titleColour);
        editor.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
        editor.setColour(juce::TextEditor::focusedOutlineColourId, juce::Colour(0x80E6E6E6u));
        editor.setIndents(3, 2);
        editor.onReturnKey = [this] { endRename(true); };
        editor.onEscapeKey = [this] { endRename(false); };
        editor.onFocusLost = [this] { endRename(true); };
        // The level typed (the user, 2026-11-28): its number pressed.
        levelEditor.setFont(AppFont::getFont(13.5f));
        levelEditor.setJustification(juce::Justification::centredRight);
        levelEditor.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xFF1E1E1Eu));
        levelEditor.setColour(juce::TextEditor::textColourId, titleColour);
        levelEditor.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
        levelEditor.setColour(juce::TextEditor::focusedOutlineColourId, juce::Colour(0x80E6E6E6u));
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
            auto text = getLocalBounds().withTrimmedLeft(kInsetX + kKindMarkWidth + kKindMarkGap).withTrimmedRight(kPadRight);
            g.setFont(AppFont::getFont(15.0f));
            g.setColour(titleColour);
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

        if (selected)
        {
            g.setColour(selectedFill);
            g.fillRoundedRectangle(area, kCorner);
        }
        g.setColour(dropHere ? dropColour : selected ? colour : colour.withAlpha(kIdleBorderAlpha));
        g.drawRoundedRectangle(area, kCorner, dropHere ? 2.0f : kBorder);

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
        // The lead on the canvas "Editing" (filled); the others nothing (the
        // user, 2026-11-27: two tags side by side confused).
        if (row.editable && row.editing)
            tag(TR("mixer.tag_editing"), true);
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
        rows[i]->set(state.rows[i], shownPlace(i), state.rows[i].id == state.selectedId);
    if (dropTarget.isNotEmpty() && dropTarget != "+" && find(dropTarget) == nullptr)
        dropTarget.clear();
    resized();
    repaint();
    heightMayHaveChanged();
}

int MixerPanel::getPreferredHeight() const
{
    return topInset + static_cast<int>(state.rows.size()) * (kRowHeight + kRowGap) + kAddHeight + kCardGap +
           kButtonHeight;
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
    int y = topInset;
    for (auto& row : rows)
    {
        row->setBounds(0, y, getWidth(), kRowHeight);
        y += kRowHeight + kRowGap;
    }
    addTrackRow->setBounds(0, y, getWidth(), kAddHeight);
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
