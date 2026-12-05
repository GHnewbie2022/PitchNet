#include "NoteColourControl.h"
#include "Components/PitchPopupMenu.h"
#include "../Utils/UI/Theme.h"

namespace
{
const char* const kModeKeys[] = {"menu.note_colour_accuracy", "menu.note_colour_track", "menu.note_colour_key"};
constexpr int kSwatch = 12, kPad = 10, kGap = 6, kChevron = 8;
} // namespace

NoteColourControl::NoteColourControl()
{
    setButtonText(TR("menu.note_colour"));
    onClick = [this]
    {
        juce::Component::SafePointer<NoteColourControl> safeThis(this);
        menu().showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMinimumWidth(getWidth()),
                             [safeThis](int chosen)
                             {
                                 if (safeThis != nullptr)
                                     safeThis->choose(chosen);
                             });
    };
}

void NoteColourControl::setMode(int newMode, juce::Colour newTrackColour)
{
    newMode = juce::jlimit(0, 2, newMode);
    setButtonText(TR("menu.note_colour")); // the language may have changed
    setTooltip(TR("menu.note_colour") + ": " + TR(kModeKeys[newMode]));
    if (newMode == mode && newTrackColour == trackColour)
        return;
    mode = newMode;
    trackColour = newTrackColour;
    repaint();
}

void NoteColourControl::setCompact(bool shouldBeCompact)
{
    if (compact == shouldBeCompact)
        return;
    compact = shouldBeCompact;
    repaint(); // its tip names it and the mode already (setMode)
}

int NoteColourControl::getPreferredWidthWhenCompact() { return kPad + kSwatch + kGap + kChevron + kPad; }

int NoteColourControl::getPreferredWidth() const
{
    if (compact)
        return getPreferredWidthWhenCompact();
    return kPad + kSwatch + kGap +
           juce::GlyphArrangement::getStringWidthInt(AppFont::getFont(13.0f), getButtonText()) + kGap + kChevron + kPad;
}

juce::PopupMenu NoteColourControl::menu() const
{
    juce::PopupMenu items;
    items.setLookAndFeel(&pitchPopupMenu::getLookAndFeel());
    for (int i = 0; i < 3; ++i)
        items.addCustomItem(kFirstItem + i,
                            std::make_unique<pitchPopupMenu::MenuItemComponent>(TR(kModeKeys[i]), i == mode), nullptr,
                            TR(kModeKeys[i]));
    return items;
}

void NoteColourControl::choose(int menuItemId)
{
    const int chosen = menuItemId - kFirstItem;
    if (chosen < 0 || chosen > 2)
        return; // dismissed
    setMode(chosen, trackColour);
    if (onChosen)
        onChosen(chosen);
}

void NoteColourControl::paintButton(juce::Graphics& g, bool highlighted, bool down)
{
    auto colour = theme::grey(0xFF30302Eu);
    if (down)
        colour = colour.brighter(0.10f);
    else if (highlighted)
        colour = colour.brighter(0.05f);
    g.setColour(colour);
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 5.0f);

    // The swatch: blue to red (accuracy), the track's colour, blue and red halves (the key).
    auto area = getLocalBounds().reduced(kPad, 0);
    const auto swatch = area.removeFromLeft(kSwatch).withSizeKeepingCentre(kSwatch, kSwatch).toFloat();
    // The notes' own in-tune and far-off colours, and the track's as drawn.
    const juce::Colour blue = theme::palette().noteCentre[0], red = theme::palette().noteCentre[3];
    if (mode == 1)
        g.setColour(theme::track(trackColour));
    else if (mode == 2)
        g.setGradientFill(juce::ColourGradient(blue, swatch.getCentreX(), swatch.getY(), red, swatch.getCentreX(),
                                               swatch.getBottom(), false));
    else
        g.setGradientFill(juce::ColourGradient(blue, swatch.getX(), swatch.getCentreY(), red, swatch.getRight(),
                                               swatch.getCentreY(), false));
    if (mode == 2)
    {
        // Two halves, not a blend.
        g.setColour(blue);
        g.fillEllipse(swatch);
        juce::Graphics::ScopedSaveState state(g);
        g.reduceClipRegion(swatch.withTrimmedTop(swatch.getHeight() * 0.5f).getSmallestIntegerContainer());
        g.setColour(red);
        g.fillEllipse(swatch);
    }
    else
        g.fillEllipse(swatch);

    area.removeFromLeft(kGap);
    const auto chevron = area.removeFromRight(kChevron).toFloat();
    g.setColour(theme::grey(0xFFE6E6E6u).withMultipliedAlpha(isEnabled() ? 1.0f : 0.5f));
    g.setFont(AppFont::getFont(13.0f));
    if (!compact)
        g.drawFittedText(getButtonText(), area, juce::Justification::centredLeft, 1);
    juce::Path arrow;
    const float cx = chevron.getCentreX(), cy = chevron.getCentreY();
    arrow.addTriangle(cx - 4.0f, cy - 2.0f, cx + 4.0f, cy - 2.0f, cx, cy + 3.0f);
    g.fillPath(arrow);
}
