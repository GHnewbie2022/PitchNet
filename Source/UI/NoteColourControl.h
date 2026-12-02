#pragma once

#include "../JuceHeader.h"
#include "../Utils/Localization.h"
#include "Components/AppFont.h"
#include "Components/StyledWidgets.h"

#include <functional>

/**
 * How notes are coloured, on the toolbar beside the key (the user,
 * 2026-11-28: the View menu was not found). Shows a swatch of the way in
 * use and "Note colour"; pressed, the three to choose from, the one in use
 * ticked: 0 pitch accuracy, 1 the track's colour, 2 in the key or not
 * (NoteRenderer::Colouring). The standalone's only.
 */
class NoteColourControl final : public CompactSelectionButton
{
public:
    NoteColourControl();

    void setMode(int mode, juce::Colour trackColour);
    int getMode() const { return mode; }
    int getPreferredWidth() const;
    /** Its dot and arrow alone (a narrow window; the user, 2026-12-02);
     *  its tip says what it is either way. */
    void setCompact(bool shouldBeCompact);
    bool isCompact() const { return compact; }
    static int getPreferredWidthWhenCompact();

    /** The menu as pressed shows it; an item chosen from it. */
    juce::PopupMenu menu() const;
    void choose(int menuItemId);
    static constexpr int kFirstItem = 1; // + the mode

    std::function<void(int mode)> onChosen;

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override;

private:
    int mode = 0;
    juce::Colour trackColour{0xFF7FA7C9u};
    bool compact = false;
};
