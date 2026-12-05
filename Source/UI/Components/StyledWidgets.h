#pragma once

#include "../../JuceHeader.h"
#include "../../Utils/UI/Theme.h"
#include "DarkLookAndFeel.h"
#include "AppFont.h"
#include <cmath>
#include <algorithm>

/**
 * Pre-styled slider with premium dark theme colors.
 */
class StyledSlider : public juce::Slider
{
public:
    StyledSlider()
    {
        setSliderStyle(juce::Slider::LinearHorizontal);
        setTextBoxStyle(juce::Slider::TextBoxRight, false, 58, 20);
        applyStyle();
    }

    void applyStyle()
    {
        theme::keep(*this, [](juce::Component& c)
                    {
                        c.setColour(juce::Slider::backgroundColourId, APP_COLOR_SURFACE);
                        c.setColour(juce::Slider::trackColourId, APP_COLOR_PRIMARY.withAlpha(0.65f));
                        c.setColour(juce::Slider::thumbColourId, APP_COLOR_PRIMARY);
                        c.setColour(juce::Slider::textBoxTextColourId, APP_COLOR_TEXT_PRIMARY);
                        c.setColour(juce::Slider::textBoxBackgroundColourId, APP_COLOR_SURFACE);
                        c.setColour(juce::Slider::textBoxOutlineColourId, APP_COLOR_BORDER_SUBTLE);
                    });
    }
};

/**
 * Thin horizontal slider used by macro controls and compact side-panel cards.
 */
class MacroSliderLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    void drawLabel(juce::Graphics& g, juce::Label& label) override
    {
        if (label.getComponentID() == "macroSliderValueBox")
        {
            const auto bounds = label.getLocalBounds().toFloat();
            g.setColour(label.findColour(juce::Label::backgroundColourId));
            g.fillRoundedRectangle(bounds, 5.0f);
            g.setColour(label.findColour(juce::Label::textColourId));
            g.setFont(label.getFont());
            g.drawFittedText(label.getText(), label.getLocalBounds(),
                             label.getJustificationType(), 1);
            return;
        }

        juce::LookAndFeel_V4::drawLabel(g, label);
    }

    juce::Label* createSliderTextBox(juce::Slider& slider) override
    {
        auto* label = juce::LookAndFeel_V4::createSliderTextBox(slider);
        label->setComponentID("macroSliderValueBox");
        label->onEditorShow = [label]
        {
            if (auto* editor = label->getCurrentTextEditor())
            {
                const auto textColour =
                    editor->findColour(juce::TextEditor::textColourId);
                editor->setColour(juce::TextEditor::highlightColourId,
                                  theme::grey(0xFF7A7D8Bu));
                editor->setColour(juce::TextEditor::outlineColourId,
                                  theme::grey(0xFF3C3C3Cu));
                editor->setColour(juce::TextEditor::focusedOutlineColourId,
                                  theme::grey(0xFF3C3C3Cu));
                editor->setColour(juce::CaretComponent::caretColourId, textColour);
            }
        };
        return label;
    }

    void drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPos, float, float,
                          juce::Slider::SliderStyle, juce::Slider& slider) override
    {
        const auto bounds = juce::Rectangle<float>(
            static_cast<float>(x), static_cast<float>(y),
            static_cast<float>(width), static_cast<float>(height));
        const auto track = juce::Rectangle<float>(
            bounds.getX(), bounds.getCentreY() - 1.0f, bounds.getWidth(), 2.0f);
        g.setColour(theme::grey(0xFF494949u));
        g.fillRoundedRectangle(track, 1.0f);

        constexpr float thumbRadius = 4.5f;
        const auto thumbX = juce::jlimit(track.getX() + thumbRadius,
                                         track.getRight() - thumbRadius,
                                         sliderPos);
        // A DotFader's dot lights up under the pointer or while dragged.
        const bool lit = dotLit != nullptr && dotLit(slider);
        if (lit)
        {
            g.setColour(theme::grey(kLitDot).withAlpha(0.22f));
            g.fillEllipse(thumbX - thumbRadius - 3.0f, bounds.getCentreY() - thumbRadius - 3.0f,
                          (thumbRadius + 3.0f) * 2.0f, (thumbRadius + 3.0f) * 2.0f);
        }
        g.setColour(theme::grey(lit ? kLitDot : kDot));
        g.fillEllipse(thumbX - thumbRadius, bounds.getCentreY() - thumbRadius,
                      thumbRadius * 2.0f, thumbRadius * 2.0f);
    }

    static constexpr juce::uint32 kDot = 0xFF9B9B9Bu, kLitDot = 0xFFEDEDEDu;
    // Set by DotFader (declared below): whether a slider's dot is lit.
    static inline bool (*dotLit)(const juce::Slider&) = nullptr;

    static MacroSliderLookAndFeel& getInstance()
    {
        static MacroSliderLookAndFeel instance;
        return instance;
    }
};

class MacroSlider : public juce::Slider
{
public:
    MacroSlider()
    {
        setSliderStyle(juce::Slider::LinearHorizontal);
        setTextBoxStyle(juce::Slider::TextBoxRight, false, 54, 22);
        setLookAndFeel(&MacroSliderLookAndFeel::getInstance());
        theme::keep(*this, [](juce::Component& c)
                    {
                        c.setColour(juce::Slider::textBoxTextColourId, theme::grey(0xFFE6E6E6u));
                        c.setColour(juce::Slider::textBoxBackgroundColourId, theme::grey(0xFF30302Eu));
                        c.setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
                        c.setColour(juce::Slider::textBoxHighlightColourId, theme::grey(0xFF7A7D8Bu));
                    });
    }

    ~MacroSlider() override
    {
        setLookAndFeel(nullptr);
    }

    // Shows "low % - high %" for targets with differing values, like Melodyne,
    // until the user changes the value. Equal bounds show a single value.
    void setMixedRange(double low, double high)
    {
        mixedLow = low;
        mixedHigh = high;
        mixed = high - low > 0.0001;
        updateText();
    }
    bool isMixed() const { return mixed; }

    juce::String getTextFromValue(double value) override
    {
        if (mixed)
            return juce::Slider::getTextFromValue(mixedLow) + " - " +
                   juce::Slider::getTextFromValue(mixedHigh);
        return juce::Slider::getTextFromValue(value);
    }

    void valueChanged() override
    {
        if (!mixed)
            return;
        mixed = false;
        updateText();
    }

private:
    double mixedLow = 0.0, mixedHigh = 0.0;
    bool mixed = false;
};

/** A level moved by its dot only (the track list's, the user 2026-11-29: a
 *  press elsewhere on the bar moved the level by mistake; the key page's
 *  scale level, 2026-12-02): a press off the dot goes to the parent, the
 *  dot moves by as much as it is dragged and follows the mouse over the
 *  bar's whole length (2026-11-30: JUCE's 250 px left it just past the
 *  middle at the left end), no wheel, and the dot lights up under the
 *  pointer and while dragged (2026-12-02). Cmd+click anywhere still takes
 *  the slider's way back to its default. */
class DotFader : public MacroSlider
{
public:
    DotFader()
    {
        setScrollWheelEnabled(false);
        setSliderSnapsToMousePosition(false);
        MacroSliderLookAndFeel::dotLit = [](const juce::Slider& slider)
        {
            const auto* fader = dynamic_cast<const DotFader*>(&slider);
            return fader != nullptr && fader->isDotLit();
        };
    }

    bool onThumb(juce::Point<int> at) const
    {
        const float radius = static_cast<float>(
            getLookAndFeel().getSliderThumbRadius(const_cast<DotFader&>(*this)));
        return std::abs(static_cast<float>(at.x) - getPositionOfValue(getValue())) <= radius + 2.0f;
    }
    bool isDotLit() const { return isEnabled() && (overDot || dragging); }

    void mouseMove(const juce::MouseEvent& e) override
    {
        setOverDot(onThumb(e.getPosition()));
        MacroSlider::mouseMove(e);
    }
    void mouseExit(const juce::MouseEvent& e) override
    {
        setOverDot(false);
        MacroSlider::mouseExit(e);
    }
    void mouseDown(const juce::MouseEvent& e) override
    {
        ignoring = e.mods.isPopupMenu() || !e.mods.isLeftButtonDown()
                   || (!onThumb(e.getPosition()) && !e.mods.isCommandDown());
        if (!ignoring)
        {
            dragging = true;
            repaint();
            MacroSlider::mouseDown(e);
        }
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
        dragging = false;
        setOverDot(onThumb(e.getPosition()) && getLocalBounds().contains(e.getPosition()));
        repaint();
    }
    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        if (!ignoring && !e.mods.isPopupMenu())
            MacroSlider::mouseDoubleClick(e);
    }
    void resized() override
    {
        MacroSlider::resized();
        const int length = getLookAndFeel().getSliderLayout(*this).sliderBounds.getWidth();
        setMouseDragSensitivity(juce::jmax(1, length));
    }

private:
    void setOverDot(bool over)
    {
        if (over == overDot)
            return;
        overDot = over;
        repaint();
    }
    bool ignoring = false, overDot = false, dragging = false;
};

/**
 * Pre-styled combo box with rounded, modern appearance.
 */
class SidePanelComboLookAndFeel : public DarkLookAndFeel
{
public:
    SidePanelComboLookAndFeel()
    {
        applySideColours();
    }

    void colourSchemeChanged() override
    {
        DarkLookAndFeel::colourSchemeChanged();
        applySideColours();
    }

    void applySideColours()
    {
        setColour(juce::PopupMenu::backgroundColourId, juce::Colours::transparentBlack);
        setColour(juce::PopupMenu::textColourId, APP_COLOR_TEXT_PRIMARY);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, theme::grey(0xFF171717u));
        setColour(juce::PopupMenu::highlightedTextColourId, APP_COLOR_TEXT_PRIMARY);

        setColour(juce::ComboBox::backgroundColourId, theme::grey(0xFF30302Eu));
        setColour(juce::ComboBox::textColourId, theme::grey(0xFFE6E6E6u));
        setColour(juce::ComboBox::outlineColourId, juce::Colours::transparentBlack);
        setColour(juce::ComboBox::arrowColourId, theme::grey(0xFFE6E6E6u));
        setColour(juce::ComboBox::focusedOutlineColourId, theme::grey(0xFF3E3E3Eu));
    }

    juce::Font getComboBoxFont(juce::ComboBox&) override
    {
        return AppFont::getFont(13.0f);
    }

    juce::Font getPopupMenuFont() override
    {
        return AppFont::getFont(14.0f);
    }

    void drawComboBox(juce::Graphics& g, int width, int height, bool isButtonDown,
                      int, int, int, int, juce::ComboBox& box) override
    {
        auto colour = box.findColour(juce::ComboBox::backgroundColourId);
        if (isButtonDown)
            colour = colour.brighter(0.10f);
        else if (box.isMouseOver())
            colour = colour.brighter(0.05f);

        const auto bounds = box.getLocalBounds().toFloat();
        g.setColour(colour.withMultipliedAlpha(box.isEnabled() ? 1.0f : 0.5f));
        g.fillRoundedRectangle(bounds, 5.0f);

        if (box.hasKeyboardFocus(true))
        {
            g.setColour(box.findColour(juce::ComboBox::focusedOutlineColourId));
            g.drawRoundedRectangle(bounds.reduced(0.5f), 5.0f, 1.0f);
        }

        auto arrowZone = juce::Rectangle<float>(
            static_cast<float>(width) - 20.0f, 0.0f, 14.0f, static_cast<float>(height));
        juce::Path arrow;
        const auto cx = arrowZone.getCentreX();
        const auto cy = arrowZone.getCentreY();
        arrow.startNewSubPath(cx - 3.5f, cy - 1.5f);
        arrow.lineTo(cx, cy + 2.0f);
        arrow.lineTo(cx + 3.5f, cy - 1.5f);

        g.setColour(box.findColour(juce::ComboBox::arrowColourId)
                        .withMultipliedAlpha(box.isEnabled() ? 1.0f : 0.5f));
        g.strokePath(arrow, juce::PathStrokeType(1.35f, juce::PathStrokeType::curved,
                                                 juce::PathStrokeType::rounded));
    }

    void drawPopupMenuBackground(juce::Graphics& g, int width, int height) override
    {
        const auto bounds = juce::Rectangle<float>(
            0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height));
        const auto area = bounds.reduced(0.5f);
        juce::Path shape;
        shape.addRoundedRectangle(area, 9.0f);

        g.setColour(theme::grey(0xFF30302Eu));
        g.fillPath(shape);
        g.setColour(theme::grey(0xFF3E3E3Eu));
        g.strokePath(shape, juce::PathStrokeType(1.0f));
    }

    void drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area,
                           bool isSeparator, bool isActive, bool isHighlighted,
                           bool isTicked, bool hasSubMenu,
                           const juce::String& text, const juce::String& shortcutKeyText,
                           const juce::Drawable* icon,
                           const juce::Colour* textColour) override
    {
        juce::ignoreUnused(hasSubMenu, icon, textColour);

        if (isSeparator)
        {
            g.setColour(theme::grey(0xFF3E3E3Eu));
            g.fillRect(area.reduced(10, 0).withHeight(1).withY(area.getCentreY()));
            return;
        }

        const auto itemArea = area.toFloat();
        if (isHighlighted && isActive)
        {
            g.setColour(theme::grey(0xFF171717u));
            g.fillRoundedRectangle(itemArea.reduced(2.0f, 1.0f), 5.0f);
        }

        if (isTicked)
        {
            g.setColour(theme::grey(0xFFEFEFEFu));
            g.fillEllipse(8.0f, itemArea.getCentreY() - 3.5f, 7.0f, 7.0f);
        }

        g.setColour((isActive ? APP_COLOR_TEXT_PRIMARY : APP_COLOR_TEXT_MUTED)
                        .withMultipliedAlpha(isActive ? 1.0f : 0.5f));
        g.setFont(getPopupMenuFont());

        auto textArea = area.withTrimmedLeft(22).withTrimmedRight(10);
        g.drawText(text, textArea, juce::Justification::centredLeft, true);

        if (shortcutKeyText.isNotEmpty())
        {
            g.setColour(APP_COLOR_TEXT_MUTED.withAlpha(0.6f));
            g.drawText(shortcutKeyText, textArea, juce::Justification::centredRight, true);
        }
    }

    void drawResizableFrame(juce::Graphics&, int, int,
                            const juce::BorderSize<int>&) override {}

    static SidePanelComboLookAndFeel& getInstance()
    {
        static SidePanelComboLookAndFeel instance;
        return instance;
    }
};

class StyledComboBox : public juce::ComboBox
{
public:
    StyledComboBox()
    {
        applyStyle();
    }

    void applyStyle()
    {
        theme::keep(*this, [](juce::Component& c)
                    {
                        c.setColour(juce::ComboBox::backgroundColourId, theme::grey(0xFF30302Eu));
                        c.setColour(juce::ComboBox::textColourId, theme::grey(0xFFE6E6E6u));
                        c.setColour(juce::ComboBox::outlineColourId, juce::Colours::transparentBlack);
                        c.setColour(juce::ComboBox::arrowColourId, theme::grey(0xFFE6E6E6u));
                        c.setColour(juce::ComboBox::focusedOutlineColourId, theme::grey(0xFF3E3E3Eu));
                    });
        setLookAndFeel(&SidePanelComboLookAndFeel::getInstance());
    }

    ~StyledComboBox() override
    {
        setLookAndFeel(nullptr);
    }
};

/**
 * Pre-styled toggle button with modern checkbox rendering.
 */
class StyledToggleButton : public juce::ToggleButton
{
public:
    StyledToggleButton(const juce::String& buttonText = {}) : juce::ToggleButton(buttonText)
    {
        applyStyle();
    }

    void applyStyle()
    {
        theme::keep(*this, [](juce::Component& c)
                    { c.setColour(juce::ToggleButton::textColourId, APP_COLOR_TEXT_PRIMARY); });
        setLookAndFeel(&DarkLookAndFeel::getInstance());
    }

    // Only allow clicks on the switch area, not the label text
    bool hitTest(int x, int /*y*/) override
    {
        const float h = static_cast<float>(getHeight());
        const float switchH = std::floor(std::min(h * 0.75f, 16.0f));
        const float switchW = switchH * 1.75f;
        const float switchX = 4.0f;
        return x >= 0 && x <= static_cast<int>(switchX + switchW + 4.0f);
    }

    ~StyledToggleButton() override
    {
        setLookAndFeel(nullptr);
    }
};

/**
 * Compact radio button matching VocalNet's selector rendering.
 */
class RadioButton : public juce::ToggleButton
{
public:
    explicit RadioButton(const juce::String& buttonText = {})
        : juce::ToggleButton(buttonText)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void paintButton(juce::Graphics& g, bool highlighted, bool /*down*/) override
    {
        constexpr float diameter = 16.0f;
        const juce::Rectangle<float> circle(
            4.0f, (static_cast<float>(getHeight()) - diameter) * 0.5f + 1.0f,
            diameter, diameter);

        const bool selected = getToggleState();
        g.setColour(selected ? theme::grey(0xFFFFFFFFu)
                             : theme::grey(highlighted ? 0xFF9B9B9Bu : 0xFF515151u));
        g.drawEllipse(circle, 1.0f);
        if (selected)
            g.fillEllipse(circle.reduced(3.0f));

        g.setColour(selected ? theme::grey(0xFFE6E6E6u)
                             : theme::grey(highlighted ? 0xFF9B9B9Bu : 0xFF515151u));
        g.setFont(AppFont::getFont(15.0f));
        if (!isEnabled())
            g.setOpacity(0.5f);

        g.drawFittedText(getButtonText(),
                         getLocalBounds().withTrimmedLeft(30).withTrimmedRight(2),
                         juce::Justification::centredLeft, 1);
    }
};

/** Compact borderless selector used for beat and grid values. */
class CompactSelectionButton : public juce::TextButton
{
public:
    explicit CompactSelectionButton(const juce::String& buttonText = {})
        : juce::TextButton(buttonText)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void setEnabled(bool shouldBeEnabled)
    {
        juce::TextButton::setEnabled(shouldBeEnabled);
        setMouseCursor(shouldBeEnabled ? juce::MouseCursor::PointingHandCursor
                                       : juce::MouseCursor::NormalCursor);
        repaint();
    }

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override
    {
        auto colour = theme::grey(0xFF30302Eu);
        if (down)
            colour = colour.brighter(0.10f);
        else if (highlighted)
            colour = colour.brighter(0.05f);

        g.setColour(colour);
        g.fillRoundedRectangle(getLocalBounds().toFloat(), 5.0f);
        g.setColour(theme::grey(0xFFE6E6E6u)
                        .withMultipliedAlpha(isEnabled() ? 1.0f : 0.5f));
        g.setFont(AppFont::getFont(13.0f));
        g.drawFittedText(getButtonText(), getLocalBounds().reduced(3, 0),
                         juce::Justification::centred, 1);
    }
};

/**
 * Full-width selector that reads as a combo box: the current value on the
 * left, a chevron on the right. Same surface and hover response as
 * CompactSelectionButton, but sized for names rather than short values.
 */
class ComboSelectionButton : public juce::TextButton
{
public:
    explicit ComboSelectionButton(const juce::String& buttonText = {})
        : juce::TextButton(buttonText)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void setEnabled(bool shouldBeEnabled)
    {
        juce::TextButton::setEnabled(shouldBeEnabled);
        setMouseCursor(shouldBeEnabled ? juce::MouseCursor::PointingHandCursor
                                       : juce::MouseCursor::NormalCursor);
        repaint();
    }

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override
    {
        auto colour = theme::grey(0xFF30302Eu);
        if (down)
            colour = colour.brighter(0.10f);
        else if (highlighted)
            colour = colour.brighter(0.05f);

        const auto bounds = getLocalBounds().toFloat();
        g.setColour(colour);
        g.fillRoundedRectangle(bounds, 5.0f);

        const float alpha = isEnabled() ? 1.0f : 0.5f;

        constexpr float chevronWidth = 8.0f;
        constexpr float chevronHeight = 4.5f;
        const float chevronX = bounds.getRight() - 9.0f - chevronWidth;
        const float chevronY = bounds.getCentreY() - chevronHeight * 0.5f;
        juce::Path chevron;
        chevron.startNewSubPath(chevronX, chevronY);
        chevron.lineTo(chevronX + chevronWidth * 0.5f, chevronY + chevronHeight);
        chevron.lineTo(chevronX + chevronWidth, chevronY);
        g.setColour(theme::grey(0xFF9B9B9Bu).withMultipliedAlpha(alpha));
        g.strokePath(chevron, juce::PathStrokeType(1.2f));

        g.setColour(theme::grey(0xFFE6E6E6u).withMultipliedAlpha(alpha));
        g.setFont(AppFont::getFont(13.0f));
        g.drawFittedText(getButtonText(),
                         getLocalBounds().withTrimmedLeft(9).withTrimmedRight(
                             static_cast<int>(chevronWidth) + 16),
                         juce::Justification::centredLeft, 1);
    }
};

/**
 * Pre-styled label — muted secondary text.
 */
class StyledLabel : public juce::Label
{
public:
    StyledLabel(const juce::String& text = {})
    {
        setText(text, juce::dontSendNotification);
        theme::keep(*this, [](juce::Component& c)
                    { c.setColour(juce::Label::textColourId, APP_COLOR_TEXT_MUTED); });
        setFont(AppFont::getFont(13.0f));
    }
};

/**
 * Section header label — accent-coloured, semi-bold, with subtle underline.
 */
class SectionLabel : public juce::Label
{
public:
    SectionLabel(const juce::String& text = {})
    {
        setText(text, juce::dontSendNotification);
        theme::keep(*this, [](juce::Component& c)
                    { c.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY); });
        setFont(AppFont::getBoldFont(13.0f));
    }

    void paint(juce::Graphics& g) override
    {
        // Draw the label text
        juce::Label::paint(g);

        // Subtle accent underline
        auto bounds = getLocalBounds().toFloat();
        g.setColour(APP_COLOR_PRIMARY.withAlpha(0.35f));
        g.fillRect(bounds.getX(), bounds.getBottom() - 1.0f,
                   bounds.getWidth() * 0.4f, 1.0f);
    }
};
