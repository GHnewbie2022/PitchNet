#pragma once

#include "../../JuceHeader.h"
#include "../../Utils/UI/Theme.h"
#include "AppFont.h"

/**
 * Shared dark theme LookAndFeel for the application.
 *
 * Provides modern, rounded, shadow-rich rendering for popup menus,
 * tick boxes, progress bars, and all standard JUCE widgets.
 */
class DarkLookAndFeel : public juce::LookAndFeel_V4,
                        protected theme::Listener
{
public:
    DarkLookAndFeel();

    // ── Font overrides ────────────────────────────────────────────
    juce::Font getTextButtonFont(juce::TextButton&, int) override
    {
        return AppFont::getFont(15.0f);
    }

    juce::Font getLabelFont(juce::Label&) override
    {
        return AppFont::getFont(14.0f);
    }

    juce::Font getComboBoxFont(juce::ComboBox&) override
    {
        return AppFont::getFont(13.5f);
    }

    juce::Font getPopupMenuFont() override
    {
        return AppFont::getFont(13.5f);
    }

    // Tips look like a pale yellow sticky label and sit below the pointer:
    // to its right, or to its left when the right has no room. They go
    // above it only when the bottom of the screen leaves no room below.
    juce::Rectangle<int> getTooltipBounds(const juce::String& tipText,
                                          juce::Point<int> screenPos,
                                          juce::Rectangle<int> parentArea) override;
    void drawTooltip(juce::Graphics& g, const juce::String& text,
                     int width, int height) override;

    static constexpr float kTooltipFontSize = 16.0f;   // JUCE's own is 13
    static constexpr float kTooltipMaxWidth = 480.0f;  // JUCE's 400, grown with the font
    static constexpr int kTooltipPadX = 10, kTooltipPadY = 5;
    // The macOS arrow pointer reaches about 10 points right of its tip and
    // 16 below it (measured from NSCursor.arrow), so a tip starting 20 below
    // stays clear of it whichever side it is on.
    static constexpr int kTipRight = 12, kTipLeft = 4, kTipBelow = 20, kTipAbove = 6;

    // Where a tip of this size goes for a pointer at `pointer` inside `area`.
    // `scale`: screen points per unit of these coordinates (the interface
    // size, 2 at 200 %); the pointer's reach is in screen points.
    static juce::Rectangle<int> tooltipPlace(juce::Point<int> pointer, int width, int height,
                                             juce::Rectangle<int> area, float scale = 1.0f);

    // The scale the tip window is drawn and placed in. JUCE's own answer
    // (the scale of the component under the pointer divided by the global
    // scale) is relative, but JUCE uses it as the window's absolute scale
    // while measuring the screen with the global one. At an interface size
    // of 200 % that put the pointer in screen points and the screen in half
    // points, so tips were pushed into the screen's top-left quarter. The
    // App keeps its tips in the global scale, as the rest of its windows;
    // the plugin, whose global scale is 1, keeps JUCE's answer.
    static float tooltipWindowScale(bool standalone, float globalScale, float juceScale)
    {
        return standalone ? globalScale : juceScale;
    }
    juce::TextLayout tooltipLayout(const juce::String& text, juce::Colour colour) const;

    // ── Custom paint overrides ────────────────────────────────────
    void drawPopupMenuBackground(juce::Graphics& g, int width, int height) override;
    void drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area,
                          bool isSeparator, bool isActive, bool isHighlighted,
                          bool isTicked, bool hasSubMenu,
                          const juce::String& text, const juce::String& shortcutKeyText,
                          const juce::Drawable* icon, const juce::Colour* textColour) override;

    void drawTickBox(juce::Graphics& g, juce::Component& component,
                     float x, float y, float w, float h,
                     bool ticked, bool isEnabled, bool shouldDrawButtonAsHighlighted,
                     bool shouldDrawButtonAsDown) override;

    void drawToggleButton(juce::Graphics& g, juce::ToggleButton& button,
                          bool shouldDrawButtonAsHighlighted,
                          bool shouldDrawButtonAsDown) override;

    void drawProgressBar(juce::Graphics& g, juce::ProgressBar& bar,
                         int width, int height, double progress,
                         const juce::String& textToShow) override;

    void drawButtonBackground(juce::Graphics& g, juce::Button& button,
                              const juce::Colour& backgroundColour,
                              bool shouldDrawButtonAsHighlighted,
                              bool shouldDrawButtonAsDown) override;
    void drawButtonText(juce::Graphics& g, juce::TextButton& button,
                        bool shouldDrawButtonAsHighlighted,
                        bool shouldDrawButtonAsDown) override;

    void drawComboBox(juce::Graphics& g, int width, int height, bool isButtonDown,
                      int buttonX, int buttonY, int buttonW, int buttonH,
                      juce::ComboBox& box) override;

    // Suppress default square frame around rounded popup menus
    void drawResizableFrame(juce::Graphics&, int, int,
                            const juce::BorderSize<int>&) override {}

    // Rounded text editor rendering
    void fillTextEditorBackground(juce::Graphics& g, int width, int height,
                                  juce::TextEditor& editor) override;
    void drawTextEditorOutline(juce::Graphics& g, int width, int height,
                               juce::TextEditor& editor) override;

    void drawScrollbar(juce::Graphics& g, juce::ScrollBar& scrollbar,
                       int x, int y, int width, int height,
                       bool isScrollbarVertical, int thumbStartPosition,
                       int thumbSize, bool isMouseOver, bool isMouseDown) override;

    int getDefaultScrollbarWidth() override { return 8; }

    // ── Singleton ─────────────────────────────────────────────────
    static DarkLookAndFeel& getInstance()
    {
        static DarkLookAndFeel instance;
        return instance;
    }

protected:
    /** Its colours, in the scheme in force. A look that sets colours of its
     *  own over these overrides this, calling it first. */
    void colourSchemeChanged() override { applyDarkColours(); }

private:
    void applyDarkColours();
};
