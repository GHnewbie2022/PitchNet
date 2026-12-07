#include "ParameterPanel.h"
#include "../Audio/IO/MidiExporter.h"
#include "../Utils/Localization.h"
#include <array>
#include <cmath>

namespace
{
constexpr bool kShowPitchCard = true;

// =========================================================================
// LAYOUT METRICS
//
// resized() lays the cards out strictly top down at these fixed sizes, so the
// height the panel needs is a sum of them rather than a function of the space
// it is given. kPreferredPanelHeight is that sum; the hosting panel uses it to
// decide when to scroll. resized() asserts the two agree, so changing a row
// height here without updating the sum is caught in a debug build.
// =========================================================================
constexpr int kCardPadX = 5;   // horizontal padding outside cards
constexpr int kCardPadY = 6;   // vertical padding outside cards
constexpr int kCardGap = 6;    // gap between cards
constexpr int kInnerPadX = 10; // padding inside each card
constexpr int kInnerPadY = 8;  // padding inside each card
constexpr int kRowGap = 5;
constexpr int kColumnGap = 6;

constexpr int kSectionLabelHeight = 20;
constexpr int kSectionLabelGap = kRowGap + 2;
constexpr int kRadioRowHeight = 22;         // Rendering / Pitch mode toggles
constexpr int kTimelineModeRowHeight = 24;  // Time, then Beats, a row each
constexpr int kControlRowHeight = 26;       // label + control rows
constexpr int kLanguageRowHeight = 26;          // language selector row
constexpr int kMidiButtonHeight = 28;
constexpr int kMidiExportRowGap = kRowGap + 1;

// The Rendering card holds only the inference device row: the engine choice
// (AI resynthesis or classic PSOLA) left the panel when PSOLA did (spec Q12,
// 2026-11-21). So the card, and the gap after it, are there only while that
// row is.
constexpr int kSynthesisCardHeight =
    kInnerPadY + kSectionLabelHeight + kSectionLabelGap + kControlRowHeight + kInnerPadY;
// One item a row, as the user laid it out (2026-12-02): Time, Beats, the
// signature, the grid, the tempo (and, 2026-12-06, the first bar's
// place). What snaps to the grid is the toolbar's
// Snap (J), so the card has no snap switches.
constexpr int kTimeCardHeight =
    kInnerPadY + kSectionLabelHeight + kSectionLabelGap +
    kTimelineModeRowHeight * 2 + kRowGap +
    ((kRowGap + 1) + kControlRowHeight) * 4 + kInnerPadY;
constexpr int kPitchCardHeight =
    kInnerPadY + kSectionLabelHeight + kSectionLabelGap + kRadioRowHeight +
    ((kRowGap + 1) + kControlRowHeight) * 3 + kInnerPadY;
constexpr int kUiCardHeight =
    kInnerPadY + kSectionLabelHeight + kSectionLabelGap +
    kControlRowHeight * 3 + kRowGap * 2 + kInnerPadY;
constexpr int kLanguageCardHeight =
    kInnerPadY + kSectionLabelHeight + kSectionLabelGap + kLanguageRowHeight + kInnerPadY;
constexpr int kMidiReferenceCardHeight =
    kInnerPadY * 2 + kSectionLabelHeight + kSectionLabelGap +
    kMidiButtonHeight * 2 + kControlRowHeight + kMidiExportRowGap + kRowGap;

// The five cards always present, with a gap between each (the Rendering
// card adds itself and its gap while it shows).
constexpr int kPreferredPanelHeight =
    kCardPadY * 2 + kCardGap * 4 + kLanguageCardHeight +
    kTimeCardHeight + kPitchCardHeight + kMidiReferenceCardHeight + kUiCardHeight;

// "System default" sits above the real languages in the picker.
constexpr int kLanguageMenuAutoId = 7601;
constexpr int kLanguageMenuBaseId = 7602;
constexpr int kColourSchemeMenuBaseId = 7701;
constexpr int kRenderDeviceMenuBaseId = 7501;



struct TimelineBeatOption
{
    int numerator = 4;
    int denominator = 4;
    const char* label = "4/4";
};

struct TimelineGridOption
{
    TimelineGridDivision division = TimelineGridDivision::Quarter;
    const char* label = "1/4";
};

constexpr std::array<TimelineBeatOption, 6> kTimelineBeatOptions {{
    { 3, 4, "3/4" },
    { 4, 4, "4/4" },
    { 5, 4, "5/4" },
    { 6, 8, "6/8" },
    { 7, 8, "7/8" },
    { 12, 8, "12/8" }
}};

constexpr std::array<TimelineGridOption, 7> kTimelineGridOptions {{
    { TimelineGridDivision::Whole, "1/1" },
    { TimelineGridDivision::Half, "1/2" },
    { TimelineGridDivision::Quarter, "1/4" },
    { TimelineGridDivision::Eighth, "1/8" },
    { TimelineGridDivision::Sixteenth, "1/16" },
    { TimelineGridDivision::ThirtySecond, "1/32" },
    { TimelineGridDivision::SixtyFourth, "1/64" }
}};

int normalizeTimelineBeatDenominator(int denominator)
{
    denominator = juce::jlimit(1, 32, denominator);
    int normalized = 1;
    while (normalized < denominator)
        normalized <<= 1;
    const int lower = normalized >> 1;
    if (lower >= 1 && (denominator - lower) < (normalized - denominator))
        normalized = lower;
    return juce::jlimit(1, 32, normalized);
}

juce::String getTimelineBeatLabel(int numerator, int denominator)
{
    const int normalizedNumerator = juce::jlimit(1, 32, numerator);
    const int normalizedDenominator = normalizeTimelineBeatDenominator(denominator);
    return juce::String(normalizedNumerator) + "/" + juce::String(normalizedDenominator);
}

// An adaptive step as the grid button names it: 1/8, or 2 bars.
juce::String adaptiveStepLabel(adaptiveGrid::Step step)
{
    if (step.bars > 0)
        return TR("param.grid_bars_" + juce::String(step.bars));
    return "1/" + juce::String(juce::roundToInt(4.0 / step.quarterNotes));
}

juce::String getTimelineGridLabel(TimelineGridDivision division)
{
    for (const auto& option : kTimelineGridOptions)
        if (option.division == division)
            return option.label;
    return "1/4";
}

juce::String getDragSnapModeLabel(DragSnapMode mode)
{
    return mode == DragSnapMode::Scale ? TR("param.scale") : TR("param.chromatic");
}

juce::String getDoubleClickSnapModeLabel(DoubleClickSnapMode mode)
{
    switch (mode)
    {
        case DoubleClickSnapMode::PitchCenter: return TR("quantize.pitch_center");
        case DoubleClickSnapMode::Scale: return TR("param.scale");
        case DoubleClickSnapMode::MidiReference: return TR("param.midi_ref");
    }
    return {};
}

juce::String getMidiReferenceTrackLabel(const MidiReference::Track& track)
{
    auto label = TR("param.midi_reference_track") + " " + juce::String(track.number);
    if (track.name.isNotEmpty())
        label += "  " + track.name;
    return label;
}

// Device names arrive provider-tagged ("Radeon RX 7900 XT (DirectML)") because
// the Settings list mixes providers. In this card they never do - the provider
// is fixed - so the tag is dead weight in a 150px button. Strip it here rather
// than at the source, so Settings keeps the disambiguation it needs.
juce::String getRenderDeviceLabel(const juce::String& deviceName)
{
    const int suffixStart = deviceName.lastIndexOfChar('(');
    if (suffixStart > 0 && deviceName.trimEnd().endsWithChar(')'))
        return deviceName.substring(0, suffixStart).trimEnd();
    return deviceName;
}

class PitchPopupLookAndFeel final : public juce::LookAndFeel_V4,
                                    private theme::Listener
{
public:
    PitchPopupLookAndFeel() { colourSchemeChanged(); }

    // Its colours, in the scheme in force (again after a change).
    void colourSchemeChanged() override
    {
        setColour(juce::PopupMenu::backgroundColourId, juce::Colours::transparentBlack);
        setColour(juce::PopupMenu::textColourId, APP_COLOR_TEXT_PRIMARY);
        setColour(juce::PopupMenu::highlightedBackgroundColourId,
                  theme::grey(0xFF171717u));
        setColour(juce::PopupMenu::highlightedTextColourId, APP_COLOR_TEXT_PRIMARY);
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

    void drawResizableFrame(juce::Graphics&, int, int,
                            const juce::BorderSize<int>&) override
    {
        // PopupMenu draws this frame when a parent component is provided.
        // The default implementation is a square outline that breaks rounded corners.
    }
};

PitchPopupLookAndFeel& getPitchPopupLookAndFeel()
{
    static PitchPopupLookAndFeel lookAndFeel;
    return lookAndFeel;
}

class HoverMenuItemComponent final : public juce::PopupMenu::CustomComponent
{
public:
    HoverMenuItemComponent(juce::String text, bool selected, std::function<void()> hoverCallback = {})
        : juce::PopupMenu::CustomComponent(true),
          itemText(std::move(text)),
          isSelected(selected),
          onHover(std::move(hoverCallback))
    {
        setOpaque(false);
    }

    void getIdealSize(int& idealWidth, int& idealHeight) override
    {
        const int textWidth = juce::GlyphArrangement::getStringWidthInt(
            AppFont::getFont(14.0f), itemText);
        idealWidth = textWidth + 44; // matching 22 px left/right insets
        idealHeight = 26;
    }

    void paint(juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();
        if (isItemHighlighted())
        {
            g.setColour(theme::grey(0xFF171717u));
            g.fillRoundedRectangle(area.reduced(2.0f, 1.0f), 5.0f);
        }

        if (isSelected)
        {
            g.setColour(theme::grey(0xFFEFEFEFu));
            g.fillEllipse(8.0f, area.getCentreY() - 3.5f, 7.0f, 7.0f);
        }

        g.setColour(APP_COLOR_TEXT_PRIMARY);
        g.setFont(AppFont::getFont(14.0f));
        g.drawText(itemText, getLocalBounds().withTrimmedLeft(22),
                   juce::Justification::centredLeft, true);
    }

    void mouseEnter(const juce::MouseEvent& e) override
    {
        juce::PopupMenu::CustomComponent::mouseEnter(e);
        if (onHover)
            onHover();
    }

    void mouseMove(const juce::MouseEvent& e) override
    {
        juce::PopupMenu::CustomComponent::mouseMove(e);
        if (onHover)
            onHover();
    }

private:
    juce::String itemText;
    bool isSelected = false;
    std::function<void()> onHover;
};
}

ParameterPanel::ParameterPanel()
{
    addAndMakeVisible(pitchSectionLabel);
    pitchSectionLabel.setFont(AppFont::getBoldFont(16.0f));
    addAndMakeVisible(doubleClickSnapLabel);
    doubleClickSnapLabel.setFont(AppFont::getFont(14.0f));
    doubleClickSnapLabel.setBorderSize({1, 5, 1, 0});
    addAndMakeVisible(doubleClickSnapBox);
    doubleClickSnapBox.setEnabled(false);
    doubleClickSnapBox.onClick = [this] { showDoubleClickSnapModeMenu(); };
    addAndMakeVisible(timeSectionLabel);
    timeSectionLabel.setFont(AppFont::getBoldFont(16.0f));
    // Shown with the inference device row, the only row its card has left.
    addChildComponent(synthesisSectionLabel);
    synthesisSectionLabel.setFont(AppFont::getBoldFont(16.0f));
    addAndMakeVisible(uiSectionLabel);
    uiSectionLabel.setFont(AppFont::getBoldFont(16.0f));

    addAndMakeVisible(midiReferenceSectionLabel);
    midiReferenceSectionLabel.setFont(AppFont::getBoldFont(16.0f));
    addAndMakeVisible(midiReferenceFileButton);
    midiReferenceFileButton.onClick = [this]
    {
        if (onOpenMidiReference)
            onOpenMidiReference();
    };
    addAndMakeVisible(midiReferenceTrackButton);
    midiReferenceTrackButton.onClick = [this] { showMidiReferenceTrackMenu(); };
    addAndMakeVisible(midiReferenceVisibilityToggle);
    midiReferenceVisibilityToggle.setClickingTogglesState(true);
    midiReferenceVisibilityToggle.onClick = [this]
    {
        if (!project)
            return;
        auto state = project->getMidiReference();
        state.visible = midiReferenceVisibilityToggle.getToggleState();
        editMidiReference(std::move(state));
    };

    // MIDI button: drag the notes straight into the DAW, or click to save.
    addAndMakeVisible(midiDragButton);
    midiDragButton.setEnabled(false);
    midiDragButton.onCreateDragFile = [this]
    {
        return onCreateMidiDragFile ? onCreateMidiDragFile() : juce::File{};
    };
    midiDragButton.onClick = [this]
    {
        if (onExportMidiClicked)
            onExportMidiClicked();
    };

    // Language card: always present, directly below Rendering.
    addAndMakeVisible(languageSectionLabel);
    languageSectionLabel.setFont(AppFont::getBoldFont(16.0f));
    addAndMakeVisible(languageSelectorButton);
    languageSelectorButton.addListener(this);
    selectedLanguageCode = Localization::getInstance().getPersistedLanguageCode();

    for (auto* toggle : { &snapToSemitonesToggle })
    {
        addAndMakeVisible(toggle);
        toggle->setClickingTogglesState(true);
        toggle->addListener(this);
    }

    for (auto* radio : { &chromaticToggle, &scaleToggle,
                         &beatsTimelineToggle, &timeTimelineToggle })
    {
        addAndMakeVisible(radio);
        radio->setClickingTogglesState(true);
        radio->addListener(this);
    }

    // The engine choice is kept but no longer shown (spec Q12): classic PSOLA
    // left the panel after the listening test of 2026-11-21, and the AI
    // resynthesis button alone would choose nothing. The engine still follows
    // the saved preference, the machine's default and the automatic
    // fallbacks to PSOLA (EditorController).
    for (auto* radio : { &vocoderEngineToggle, &psolaEngineToggle })
    {
        addChildComponent(radio);
        radio->setClickingTogglesState(true);
        radio->addListener(this);
    }

    // The button text stays plain language; the algorithm names live here, so
    // they are discoverable without putting "PC-NSF-HiFiGAN" in a 55px label.
    vocoderEngineToggle.setTooltip(TR(aiResynthesisAvailable ? "tooltip.engine_vocoder"
                                                             : "tooltip.engine_vocoder_unavailable"));
    psolaEngineToggle.setTooltip(TR("tooltip.engine_psola"));

    // Device row: added hidden. It appears only once the host tells us the
    // engine is AI Resynthesis and there is more than one device to run it on
    // (see setRenderDeviceOptions).
    addChildComponent(renderDeviceLabel);
    renderDeviceLabel.setFont(AppFont::getFont(15.0f));
    addChildComponent(renderDeviceButton);
    renderDeviceButton.addListener(this);

    for (auto* label : { &referenceLabel, &timelineBeatLabel,
                         &timelineTempoLabel, &timelineBarOneLabel, &timelineGridLabel, &brightnessLabel,
                         &uiScaleLabel, &colourSchemeLabel })
    {
        addAndMakeVisible(label);
        label->setFont(AppFont::getFont(16.0f));
    }
    referenceLabel.setFont(AppFont::getFont(15.0f));

    const std::array<juce::TextButton*, 3> textButtons {{
        &dragSnapModeButton, &timelineBeatButton, &timelineGridButton
    }};
    for (auto* button : textButtons)
    {
        setupTextButton(*button);
        addAndMakeVisible(button);
        button->addListener(this);
    }

    referenceSlider.setRange(420.0, 450.0, 1.0);
    referenceSlider.setValue(pitchReferenceHz, juce::dontSendNotification);
    referenceSlider.setNumDecimalPlacesToDisplay(0);
    referenceSlider.setTextValueSuffix(" Hz");
    referenceSlider.setHideSuffixWhileEditing(true);
    referenceSlider.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 64, 22);
    referenceSlider.onValueChange = [this]()
    {
        if (!isUpdating)
            setPitchReferenceInternal(
                static_cast<int>(std::round(referenceSlider.getValue())), true);
    };
    addAndMakeVisible(referenceSlider);

    timelineTempoSlider.setRange(20.0, 300.0, 0.01);
    timelineTempoSlider.setValue(timelineTempoBpm, juce::dontSendNotification);
    timelineTempoSlider.setNumDecimalPlacesToDisplay(2);
    timelineTempoSlider.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 54, 22);
    timelineTempoSlider.onValueChange = [this]()
    {
        if (!isUpdating)
            setTimelineTempoBpmInternal(timelineTempoSlider.getValue(), true);
    };
    addAndMakeVisible(timelineTempoSlider);

    timelineBarOneSlider.setRange(-kTimelineBarOneLimitSeconds, kTimelineBarOneLimitSeconds, 0.001);
    timelineBarOneSlider.setValue(timelineBarOneSeconds, juce::dontSendNotification);
    timelineBarOneSlider.setNumDecimalPlacesToDisplay(3);
    timelineBarOneSlider.setTextValueSuffix(" s");
    timelineBarOneSlider.setHideSuffixWhileEditing(true);
    timelineBarOneSlider.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 54, 22);
    // Never the wheel: it scrolls the panel (the user, 2026-12-06: a turn of
    // the wheel over it sent bar 1 flying).
    timelineBarOneSlider.setScrollWheelEnabled(false);
    timelineBarOneSlider.onValueChange = [this]()
    {
        if (isUpdating)
            return;
        const double seconds = timelineBarOneSlider.getValue();
        if (std::abs(seconds - timelineBarOneSeconds) < 1.0e-9)
            return;
        timelineBarOneSeconds = seconds;
        if (onTimelineBarOneChanged)
            onTimelineBarOneChanged(seconds);
    };
    addAndMakeVisible(timelineBarOneSlider);

    brightnessSlider.setRange(75.0, 200.0, 1.0);
    brightnessSlider.setValue(uiBrightnessPercent, juce::dontSendNotification);
    brightnessSlider.setNumDecimalPlacesToDisplay(0);
    brightnessSlider.setTextValueSuffix(" %");
    brightnessSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    brightnessSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    brightnessSlider.setLookAndFeel(&brightnessSliderLookAndFeel);
    brightnessSlider.setDoubleClickReturnValue(true, 100.0);
    setStandaloneControls(false);
    brightnessSlider.onValueChange = [this]()
    {
        if (isUpdating)
            return;

        uiBrightnessPercent = brightnessSlider.getValue();
        if (onUiBrightnessChanged)
            onUiBrightnessChanged(uiBrightnessPercent);
    };
    addAndMakeVisible(brightnessSlider);

    addAndMakeVisible(uiScaleChoice);
    uiScaleChoice.onChosen = [this](int percent)
    {
        if (onUiScaleChanged)
            onUiScaleChanged(percent);
    };

    addAndMakeVisible(colourSchemeButton);
    colourSchemeButton.addListener(this);

    addAndMakeVisible(showBreathsAndSibilanceToggle);
    showBreathsAndSibilanceToggle.setClickingTogglesState(true);
    showBreathsAndSibilanceToggle.setToggleState(true, juce::dontSendNotification);
    showBreathsAndSibilanceToggle.onClick = [this]()
    {
        if (onNoiseVisibilityChanged)
            onNoiseVisibilityChanged(showBreathsAndSibilanceToggle.getToggleState());
    };

    addAndMakeVisible(debugRecordingToggle);
    debugRecordingToggle.setClickingTogglesState(true);
    debugRecordingToggle.setToggleState(false, juce::dontSendNotification);
    debugRecordingToggle.onClick = [this]()
    {
        if (onDebugRecordingChanged)
            onDebugRecordingChanged(debugRecordingToggle.getToggleState());
    };

    timelineBeatButton.setButtonText(getTimelineBeatLabel(timelineBeatNumerator, timelineBeatDenominator));
    timelineGridButton.setButtonText(gridButtonText());
    dragSnapModeButton.setButtonText(getDragSnapModeLabel(dragSnapMode));
    dragSnapModeButton.setEnabled(snapToSemitones);

    const std::array<juce::Component*, 9> pitchComponents {{
        &pitchSectionLabel, &chromaticToggle, &scaleToggle,
        &referenceLabel, &referenceSlider,
        &snapToSemitonesToggle, &dragSnapModeButton, &doubleClickSnapLabel, &doubleClickSnapBox
    }};
    for (auto* component : pitchComponents)
        component->setVisible(kShowPitchCard);

    refreshModeToggles();
    refreshTimelineModeToggles();
    refreshSynthesisToggles();

    // Every caption above is a translated string, applied in one place.
    refreshLocalisedText();
    applyColours();
}

ParameterPanel::~ParameterPanel()
{
    brightnessSlider.setLookAndFeel(nullptr);
}

void ParameterPanel::applyColours()
{
    for (auto* label : { &pitchSectionLabel, &timeSectionLabel, &synthesisSectionLabel,
                         &uiSectionLabel, &midiReferenceSectionLabel, &languageSectionLabel })
        label->setColour(juce::Label::textColourId, theme::grey(0xFF9B9B9Bu));
    doubleClickSnapLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
    renderDeviceLabel.setColour(juce::Label::textColourId, theme::grey(0xFFE6E6E6u));
    for (auto* label : { &referenceLabel, &timelineBeatLabel,
                         &timelineTempoLabel, &timelineBarOneLabel, &timelineGridLabel, &brightnessLabel,
                         &uiScaleLabel, &colourSchemeLabel })
        label->setColour(juce::Label::textColourId, theme::grey(0xFFE6E6E6u));
    for (auto* slider : std::initializer_list<juce::Slider*>{ &referenceSlider, &timelineTempoSlider, &timelineBarOneSlider })
    {
        slider->setColour(juce::Slider::backgroundColourId, theme::grey(0xFF30302Eu));
        slider->setColour(juce::Slider::trackColourId, theme::grey(0xFF30302Eu));
        slider->setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
        slider->setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        slider->setColour(juce::Slider::textBoxTextColourId, theme::grey(0xFFE6E6E6u));
    }
    for (auto* button : std::initializer_list<juce::TextButton*>{ &dragSnapModeButton, &timelineBeatButton, &timelineGridButton })
        setupTextButton(*button);
}

void ParameterPanel::colourSchemeChanged()
{
    // Chosen here or in another window of this process: the name shown follows.
    if (shownScheme != theme::current())
        setColourScheme(theme::current());
    applyColours();
    repaint();
}

void ParameterPanel::setupTextButton(juce::TextButton& button)
{
    button.setColour(juce::TextButton::buttonColourId, APP_COLOR_SURFACE_ALT);
    button.setColour(juce::TextButton::buttonOnColourId, APP_COLOR_SURFACE_RAISED);
    button.setColour(juce::TextButton::textColourOffId, APP_COLOR_TEXT_PRIMARY);
    button.setColour(juce::TextButton::textColourOnId, APP_COLOR_TEXT_PRIMARY);
}

void ParameterPanel::paint(juce::Graphics& g)
{
    // Two separate cards for Pitch and Time sections
    const float radius = 8.0f;

    if (!pitchCardBounds.isEmpty())
    {
        auto pitchRect = pitchCardBounds.toFloat();
        g.setColour(theme::grey(0xFF171717u));
        g.fillRoundedRectangle(pitchRect, radius);
        g.setColour(APP_COLOR_BORDER.withAlpha(0.4f));
        g.drawRoundedRectangle(pitchRect.reduced(0.5f), radius, 0.75f);
    }

    if (!timeCardBounds.isEmpty())
    {
        auto timeRect = timeCardBounds.toFloat();
        g.setColour(theme::grey(0xFF171717u));
        g.fillRoundedRectangle(timeRect, radius);
        g.setColour(APP_COLOR_BORDER.withAlpha(0.4f));
        g.drawRoundedRectangle(timeRect.reduced(0.5f), radius, 0.75f);
    }

    if (!synthesisCardBounds.isEmpty())
    {
        auto synthesisRect = synthesisCardBounds.toFloat();
        g.setColour(theme::grey(0xFF171717u));
        g.fillRoundedRectangle(synthesisRect, radius);
        g.setColour(APP_COLOR_BORDER.withAlpha(0.4f));
        g.drawRoundedRectangle(synthesisRect.reduced(0.5f), radius, 0.75f);
    }

    if (!languageCardBounds.isEmpty())
    {
        auto languageRect = languageCardBounds.toFloat();
        g.setColour(theme::grey(0xFF171717u));
        g.fillRoundedRectangle(languageRect, radius);
        g.setColour(APP_COLOR_BORDER.withAlpha(0.4f));
        g.drawRoundedRectangle(languageRect.reduced(0.5f), radius, 0.75f);
    }

    if (!uiCardBounds.isEmpty())
    {
        auto uiRect = uiCardBounds.toFloat();
        g.setColour(theme::grey(0xFF171717u));
        g.fillRoundedRectangle(uiRect, radius);
        g.setColour(APP_COLOR_BORDER.withAlpha(0.4f));
        g.drawRoundedRectangle(uiRect.reduced(0.5f), radius, 0.75f);
    }

    if (!midiReferenceCardBounds.isEmpty())
    {
        const auto rect = midiReferenceCardBounds.toFloat();
        g.setColour(theme::grey(0xFF171717u));
        g.fillRoundedRectangle(rect, radius);
        g.setColour(APP_COLOR_BORDER.withAlpha(0.4f));
        g.drawRoundedRectangle(rect.reduced(0.5f), radius, 0.75f);
    }
}

void ParameterPanel::resized()
{
    auto outerBounds = getLocalBounds();

    // Metrics live at the top of this file so getPreferredHeight() can sum them.
    constexpr int cardPadY = kCardPadY;
    constexpr int cardGap = kCardGap;
    constexpr int innerPadX = kInnerPadX;
    constexpr int innerPadY = kInnerPadY;
    constexpr int rowGap = kRowGap;
    constexpr int columnGap = kColumnGap;

    auto cardArea = outerBounds.reduced(kCardPadX, cardPadY);
    // =========================================================================
    // SYNTHESIS CARD
    // =========================================================================
    // Only while the inference device row shows; otherwise the language card
    // starts at the top.
    const int synthesisCardStart = cardArea.getY();
    int synthesisCardBottom = synthesisCardStart - cardGap;
    synthesisCardBounds = {};
    auto bounds = juce::Rectangle<int>(cardArea.getX() + innerPadX,
                                       synthesisCardStart + innerPadY,
                                       cardArea.getWidth() - innerPadX * 2,
                                       cardArea.getBottom() - synthesisCardStart - innerPadY * 2);
    if (renderDeviceRowVisible)
    {
        synthesisSectionLabel.setBounds(bounds.removeFromTop(kSectionLabelHeight));
        bounds.removeFromTop(kSectionLabelGap);
        auto deviceRow = bounds.removeFromTop(kControlRowHeight);
        renderDeviceLabel.setBounds(deviceRow.removeFromLeft(52));
        renderDeviceButton.setBounds(deviceRow.reduced(0, 2));

        synthesisCardBottom = bounds.getY() + innerPadY;
        synthesisCardBounds = juce::Rectangle<int>(
            cardArea.getX(), synthesisCardStart, cardArea.getWidth(),
            synthesisCardBottom - synthesisCardStart);
    }

    // =========================================================================
    // LANGUAGE CARD
    //
    // Sits directly below Rendering (or at the top when that card is not
    // shown) and is always present, so its height is part of
    // kPreferredPanelHeight.
    // =========================================================================
    const int languageCardStart = synthesisCardBottom + cardGap;
    bounds = juce::Rectangle<int>(cardArea.getX() + innerPadX,
                                  languageCardStart + innerPadY,
                                  cardArea.getWidth() - innerPadX * 2,
                                  cardArea.getBottom() - languageCardStart - innerPadY * 2);

    languageSectionLabel.setBounds(bounds.removeFromTop(kSectionLabelHeight));
    bounds.removeFromTop(kSectionLabelGap);
    languageSelectorButton.setBounds(bounds.removeFromTop(kLanguageRowHeight));

    const int languageCardBottom = bounds.getY() + innerPadY;
    languageCardBounds = juce::Rectangle<int>(cardArea.getX(), languageCardStart,
                                              cardArea.getWidth(),
                                              languageCardBottom - languageCardStart);

    // =========================================================================
    // TIME CARD
    // =========================================================================
    const int timeCardStart = languageCardBottom + cardGap;
    bounds = juce::Rectangle<int>(cardArea.getX() + innerPadX, timeCardStart + innerPadY,
                                   cardArea.getWidth() - innerPadX * 2, cardArea.getBottom() - timeCardStart - innerPadY * 2);

    timeSectionLabel.setBounds(bounds.removeFromTop(kSectionLabelHeight));
    bounds.removeFromTop(kSectionLabelGap);

    // One item a row (the user, 2026-12-02): Time, Beats, then the
    // signature, the grid and the tempo, their values in one column after
    // the widest label.
    timeTimelineToggle.setBounds(bounds.removeFromTop(kTimelineModeRowHeight));
    bounds.removeFromTop(rowGap);
    beatsTimelineToggle.setBounds(bounds.removeFromTop(kTimelineModeRowHeight));

    int timeLabelWidth = 38;
    for (auto* label : { &timelineBeatLabel, &timelineGridLabel, &timelineTempoLabel, &timelineBarOneLabel })
        timeLabelWidth = std::max(timeLabelWidth,
                                  juce::GlyphArrangement::getStringWidthInt(
                                      label->getFont(), label->getText()) + 10);

    bounds.removeFromTop(rowGap + 1);
    auto beatRow = bounds.removeFromTop(kControlRowHeight);
    timelineBeatLabel.setBounds(beatRow.removeFromLeft(timeLabelWidth));
    timelineBeatButton.setBounds(beatRow.removeFromLeft(40).withSizeKeepingCentre(40, 22));

    bounds.removeFromTop(rowGap + 1);
    auto gridRow = bounds.removeFromTop(kControlRowHeight);
    timelineGridLabel.setBounds(gridRow.removeFromLeft(timeLabelWidth));
    {
        const int width = std::min(gridButtonWidth(), gridRow.getWidth());
        timelineGridButton.setBounds(gridRow.removeFromLeft(width).withSizeKeepingCentre(width, 22));
    }

    bounds.removeFromTop(rowGap + 1);
    auto tempoRow = bounds.removeFromTop(kControlRowHeight);
    timelineTempoLabel.setBounds(tempoRow.removeFromLeft(timeLabelWidth));
    timelineTempoSlider.setBounds(tempoRow.reduced(0, 2));

    bounds.removeFromTop(rowGap + 1);
    auto barOneRow = bounds.removeFromTop(kControlRowHeight);
    timelineBarOneLabel.setBounds(barOneRow.removeFromLeft(timeLabelWidth));
    timelineBarOneSlider.setBounds(barOneRow.reduced(0, 2));

    int timeCardBottom = bounds.getY() + innerPadY;
    timeCardBounds = juce::Rectangle<int>(cardArea.getX(), timeCardStart,
                                           cardArea.getWidth(), timeCardBottom - timeCardStart);

    // =========================================================================
    // PITCH CARD
    // =========================================================================
    const int pitchCardStart = timeCardBottom + cardGap;
    bounds = juce::Rectangle<int>(cardArea.getX() + innerPadX, pitchCardStart + innerPadY,
                                  cardArea.getWidth() - innerPadX * 2,
                                  cardArea.getBottom() - pitchCardStart - innerPadY * 2);

    pitchSectionLabel.setBounds(bounds.removeFromTop(kSectionLabelHeight));
    bounds.removeFromTop(kSectionLabelGap);

    // Mode toggles: Chromatic | Scale
    auto modeRow = bounds.removeFromTop(kRadioRowHeight);
    auto chromaticArea = modeRow.removeFromLeft((modeRow.getWidth() - columnGap) / 2);
    modeRow.removeFromLeft(columnGap);
    chromaticToggle.setBounds(chromaticArea);
    scaleToggle.setBounds(modeRow);

    bounds.removeFromTop(rowGap + 1);

    constexpr int pitchLabelWidth = 120;
    constexpr int pitchControlOffsetX = 1;

    // Reference row
    auto referenceRow = bounds.removeFromTop(kControlRowHeight);
    referenceLabel.setBounds(referenceRow.removeFromLeft(pitchLabelWidth));
    referenceSlider.setBounds(referenceRow.translated(pitchControlOffsetX, 0).reduced(0, 2));

    bounds.removeFromTop(rowGap + 1);
    auto dragSnapRow = bounds.removeFromTop(kControlRowHeight);
    snapToSemitonesToggle.setBounds(dragSnapRow.removeFromLeft(pitchLabelWidth));
    dragSnapModeButton.setBounds(dragSnapRow.translated(pitchControlOffsetX, 0));

    bounds.removeFromTop(rowGap + 1);
    auto doubleClickRow = bounds.removeFromTop(kControlRowHeight);
    doubleClickSnapLabel.setBounds(doubleClickRow.removeFromLeft(pitchLabelWidth));
    doubleClickSnapBox.setBounds(doubleClickRow.translated(pitchControlOffsetX, 0));

    const int pitchCardBottom = bounds.getY() + innerPadY;
    pitchCardBounds = kShowPitchCard
        ? juce::Rectangle<int>(cardArea.getX(), pitchCardStart,
                               cardArea.getWidth(), pitchCardBottom - pitchCardStart)
        : juce::Rectangle<int>();

    const int midiReferenceTop = pitchCardBottom + cardGap;
    midiReferenceCardBounds = {cardArea.getX(), midiReferenceTop,
                               cardArea.getWidth(), kMidiReferenceCardHeight};
    bounds = midiReferenceCardBounds.reduced(innerPadX, innerPadY);
    midiReferenceSectionLabel.setBounds(bounds.removeFromTop(kSectionLabelHeight));
    bounds.removeFromTop(kSectionLabelGap);

    midiDragButton.setBounds(bounds.removeFromTop(kMidiButtonHeight));
    bounds.removeFromTop(kMidiExportRowGap);

    auto midiFileRow = bounds.removeFromTop(kMidiButtonHeight);
    const int importWidth = (midiFileRow.getWidth() - columnGap) * 3 / 5;
    midiReferenceFileButton.setBounds(midiFileRow.removeFromLeft(importWidth));
    midiFileRow.removeFromLeft(columnGap);
    midiReferenceTrackButton.setBounds(midiFileRow);

    bounds.removeFromTop(rowGap);
    midiReferenceVisibilityToggle.setBounds(bounds.removeFromTop(kControlRowHeight));

    // =========================================================================
    // UI CARD
    // =========================================================================
    const int uiCardStart = midiReferenceCardBounds.getBottom() + cardGap;
    bounds = juce::Rectangle<int>(cardArea.getX() + innerPadX,
                                  uiCardStart + innerPadY,
                                  cardArea.getWidth() - innerPadX * 2,
                                  cardArea.getBottom() - uiCardStart - innerPadY * 2);

    uiSectionLabel.setBounds(bounds.removeFromTop(kSectionLabelHeight));
    bounds.removeFromTop(kSectionLabelGap);
    showBreathsAndSibilanceToggle.setBounds(bounds.removeFromTop(kControlRowHeight));
    bounds.removeFromTop(rowGap);
    debugRecordingToggle.setBounds(bounds.removeFromTop(kControlRowHeight));
    bounds.removeFromTop(rowGap);

    auto brightnessRow = bounds.removeFromTop(kControlRowHeight);
    constexpr int minBrightnessSliderWidth = 64;
    const int brightnessLabelWidth = juce::GlyphArrangement::getStringWidthInt(
        brightnessLabel.getFont(), brightnessLabel.getText()) + 12;
    const int labelSpace = juce::jmax(0, brightnessRow.getWidth() - minBrightnessSliderWidth);
    brightnessLabel.setBounds(brightnessRow.removeFromLeft(
        juce::jmin(brightnessLabelWidth, labelSpace)));
    brightnessSlider.setBounds(brightnessRow.reduced(0, 2));

    // The interface size: the standalone's, or the plug-in's own (the user,
    // 2026-12-03; until then the plug-in had no such row).
    {
        bounds.removeFromTop(rowGap);
        auto scaleRow = bounds.removeFromTop(kControlRowHeight);
        constexpr int minScaleChoiceWidth = 132;
        const int scaleLabelWidth = juce::GlyphArrangement::getStringWidthInt(
            uiScaleLabel.getFont(), uiScaleLabel.getText()) + 12;
        uiScaleLabel.setBounds(scaleRow.removeFromLeft(
            juce::jmin(scaleLabelWidth, juce::jmax(0, scaleRow.getWidth() - minScaleChoiceWidth))));
        uiScaleChoice.setBounds(scaleRow.removeFromRight(
            juce::jmin(scaleRow.getWidth(), 168)).reduced(0, 1));
    }

    // The colour scheme (the user, 2026-12-05: here, with the brightness and the size).
    {
        bounds.removeFromTop(rowGap);
        auto schemeRow = bounds.removeFromTop(kControlRowHeight);
        constexpr int minSchemeButtonWidth = 132;
        const int schemeLabelWidth = juce::GlyphArrangement::getStringWidthInt(
            colourSchemeLabel.getFont(), colourSchemeLabel.getText()) + 12;
        colourSchemeLabel.setBounds(schemeRow.removeFromLeft(
            juce::jmin(schemeLabelWidth, juce::jmax(0, schemeRow.getWidth() - minSchemeButtonWidth))));
        colourSchemeButton.setBounds(schemeRow.removeFromRight(
            juce::jmin(schemeRow.getWidth(), 168)).reduced(0, 1));
    }

    const int uiCardBottom = bounds.getY() + innerPadY;
    uiCardBounds = juce::Rectangle<int>(
        cardArea.getX(), uiCardStart, cardArea.getWidth(),
        uiCardBottom - uiCardStart);

    // The stack is laid out at fixed sizes, so given at least the height it
    // asks for its bottom edge must land exactly where getPreferredHeight()
    // says it will - that value is what the hosting panel scrolls against. A
    // shorter panel is not checked: removeFromTop clamps once the space runs
    // out, which is the very case the scrolling exists to avoid.
    const int preferredHeight = getPreferredHeight();
    jassert(outerBounds.getHeight() < preferredHeight ||
            uiCardBottom + cardPadY - outerBounds.getY() ==
                preferredHeight);
    juce::ignoreUnused(preferredHeight);
}

int ParameterPanel::getPreferredHeight() const
{
    return kPreferredPanelHeight +
           (renderDeviceRowVisible ? kSynthesisCardHeight + kCardGap : 0) +
           (kRowGap + kControlRowHeight) * 2; // the interface size and the colour scheme
}

void ParameterPanel::buttonClicked(juce::Button* button)
{
    if (isUpdating)
        return;

    if (button == &timelineBeatButton)
    {
        showTimelineBeatMenu();
        return;
    }
    if (button == &timelineGridButton)
    {
        showTimelineGridMenu();
        return;
    }
    if (button == &dragSnapModeButton)
    {
        showDragSnapModeMenu();
        return;
    }
    if (button == &languageSelectorButton)
    {
        showLanguageMenu();
        return;
    }
    if (button == &colourSchemeButton)
    {
        showColourSchemeMenu();
        return;
    }
    if (button == &renderDeviceButton)
    {
        showRenderDeviceMenu();
        return;
    }
    if (button == &beatsTimelineToggle)
    {
        if (beatsTimelineToggle.getToggleState())
        {
            setTimelineDisplayModeInternal(TimelineDisplayMode::Beats, true);
        }
        else if (!timeTimelineToggle.getToggleState())
        {
            setTimelineDisplayModeInternal(TimelineDisplayMode::Time, true);
        }
        return;
    }
    if (button == &timeTimelineToggle)
    {
        if (timeTimelineToggle.getToggleState())
        {
            setTimelineDisplayModeInternal(TimelineDisplayMode::Time, true);
        }
        else if (!beatsTimelineToggle.getToggleState())
        {
            setTimelineDisplayModeInternal(TimelineDisplayMode::Beats, true);
        }
        return;
    }

    if (button == &vocoderEngineToggle || button == &psolaEngineToggle)
    {
        auto picked = synthesisEngine;
        if (button == &vocoderEngineToggle && vocoderEngineToggle.getToggleState())
            picked = SynthesisEngineType::Vocoder;
        else if (button == &psolaEngineToggle && psolaEngineToggle.getToggleState())
            picked = SynthesisEngineType::Psola;

        // Clicking the active one toggles it off; put it back rather than
        // leaving the group with nothing selected.
        if (picked != synthesisEngine)
            setSynthesisEngineInternal(picked, true);
        else
            refreshSynthesisToggles();
        return;
    }

    if (button == &snapToSemitonesToggle)
    {
        setSnapToSemitonesInternal(snapToSemitonesToggle.getToggleState(), true);
        if (onParameterChanged)
            onParameterChanged();
        return;
    }
    if (button == &chromaticToggle)
    {
        if (chromaticToggle.getToggleState())
        {
            setScaleModeInternal(ScaleMode::Chromatic, true);
        }
        else
            refreshModeToggles();

        if (onParameterChanged)
            onParameterChanged();
        return;
    }
    if (button == &scaleToggle)
    {
        if (scaleToggle.getToggleState())
        {
            ScaleMode target = selectedScaleMode;
            if (target == ScaleMode::None || target == ScaleMode::Chromatic)
                target = (lastNonChromaticMode == ScaleMode::None ||
                          lastNonChromaticMode == ScaleMode::Chromatic)
                             ? ScaleMode::Major
                             : lastNonChromaticMode;
            if (selectedScaleRootNote < 0)
                setScaleRootInternal(0, true);
            setScaleModeInternal(target, true);
        }
        else
            refreshModeToggles();

        if (onParameterChanged)
            onParameterChanged();
    }
}

void ParameterPanel::setProject(Project* proj)
{
    project = proj;
    // The project's own debug recording state (saved with it).
    debugRecordingToggle.setToggleState(project != nullptr && project->getDebugJournal().isEnabled(),
                                        juce::dontSendNotification);
    refreshMidiReference();
    updateGlobalSliders();
    updateFromNote();
    if (onProjectBound)
        onProjectBound(project);
}

void ParameterPanel::refreshLocalisedText()
{
    languageSectionLabel.setText(TR("panel.language"), juce::dontSendNotification);
    refreshLanguageButtonText();

    pitchSectionLabel.setText(TR("panel.pitch"), juce::dontSendNotification);
    timeSectionLabel.setText(TR("panel.time"), juce::dontSendNotification);
    synthesisSectionLabel.setText(TR("panel.rendering"), juce::dontSendNotification);
    uiSectionLabel.setText(TR("panel.ui"), juce::dontSendNotification);
    brightnessLabel.setText(TR("param.brightness"), juce::dontSendNotification);
    brightnessSlider.setName(TR("param.brightness"));
    uiScaleLabel.setText(TR("param.ui_scale"), juce::dontSendNotification);
    colourSchemeLabel.setText(TR("param.colour_scheme"), juce::dontSendNotification);
    colourSchemeButton.setButtonText(TR(theme::nameKey(shownScheme)));
    showBreathsAndSibilanceToggle.setButtonText(TR("param.show_breaths_and_sibilance"));
    debugRecordingToggle.setButtonText(TR("param.debug_recording"));
    midiDragButton.setButtonText(TR("param.midi_drag"));
    midiDragButton.setTooltip(TR("tooltip.midi_drag"));
    midiReferenceSectionLabel.setText(TR("panel.midi"), juce::dontSendNotification);
    midiReferenceVisibilityToggle.setButtonText(TR("param.show_midi_reference"));
    refreshMidiReferenceControls();

    chromaticToggle.setButtonText(TR("param.chromatic"));
    scaleToggle.setButtonText(TR("param.scale"));

    vocoderEngineToggle.setButtonText(TR("param.engine_vocoder"));
    psolaEngineToggle.setButtonText(TR("param.engine_psola"));
    vocoderEngineToggle.setTooltip(TR(aiResynthesisAvailable ? "tooltip.engine_vocoder"
                                                             : "tooltip.engine_vocoder_unavailable"));
    psolaEngineToggle.setTooltip(TR("tooltip.engine_psola"));

    renderDeviceLabel.setText(TR("param.device"), juce::dontSendNotification);

    referenceLabel.setText(TR("param.reference_a4"), juce::dontSendNotification);
    referenceSlider.setName(TR("param.pitch_reference"));

    snapToSemitonesToggle.setButtonText(TR("param.drag_snap"));

    beatsTimelineToggle.setButtonText(TR("param.beats"));
    timeTimelineToggle.setButtonText(TR("param.time_mode"));
    timelineBeatLabel.setText(TR("param.beat"), juce::dontSendNotification);
    timelineTempoLabel.setText(TR("param.tempo"), juce::dontSendNotification);
    timelineTempoSlider.setName(TR("param.tempo"));
    timelineBarOneLabel.setText(TR("param.bar_one"), juce::dontSendNotification);
    timelineBarOneSlider.setName(TR("param.bar_one"));
    timelineBarOneSlider.setTooltip(TR("tooltip.bar_one"));
    timelineGridLabel.setText(TR("param.grid"), juce::dontSendNotification);
    timelineGridButton.setButtonText(gridButtonText());

    // Values whose text is itself a translated word.
    dragSnapModeButton.setButtonText(getDragSnapModeLabel(dragSnapMode));
    const auto doubleClickSnapText = TR("param.double_click_snap");
    doubleClickSnapLabel.setText(doubleClickSnapText, juce::dontSendNotification);
    doubleClickSnapBox.setTitle(doubleClickSnapText);
    doubleClickSnapBox.setButtonText(getDoubleClickSnapModeLabel(
        EditPreferences::current().doubleClickSnapMode));
    refreshRenderDeviceRow();
    if (!getLocalBounds().isEmpty())
        resized();
}

void ParameterPanel::setMidiReference(juce::String filename,
                                      std::vector<MidiReference::Track> tracks)
{
    auto guide = std::make_shared<MidiReference::Guide>(
        MidiReference::Guide{ std::move(filename), std::move(tracks) });
    editMidiReference({ std::move(guide), 0, true });
}

void ParameterPanel::editMidiReference(MidiReference::State state)
{
    if (!project || !project->setMidiReference(std::move(state)))
        return;

    refreshMidiReference();
    if (onMidiReferenceEdited)
        onMidiReferenceEdited();
}

void ParameterPanel::refreshMidiReferenceControls()
{
    const auto state = project ? project->getMidiReference() : MidiReference::State{};
    const bool loaded = state.guide != nullptr;
    midiReferenceFileButton.setEnabled(project != nullptr);
    midiReferenceFileButton.setButtonText(
        loaded ? state.guide->filename : TR("param.midi_reference_import"));
    midiReferenceFileButton.setTooltip(midiReferenceFileButton.getButtonText());
    midiReferenceTrackButton.setEnabled(loaded);
    midiReferenceVisibilityToggle.setEnabled(loaded);
    midiReferenceVisibilityToggle.setToggleState(state.visible, juce::dontSendNotification);

    const auto trackName = loaded
        ? getMidiReferenceTrackLabel(state.guide->tracks[state.selectedTrack])
        : juce::String{};
    midiReferenceTrackButton.setButtonText(trackName);
    midiReferenceTrackButton.setTooltip(trackName);
}

void ParameterPanel::refreshMidiReference()
{
    ++midiReferenceRevision;
    refreshMidiReferenceControls();
    if (!onMidiReferenceChanged)
        return;

    const auto state = project ? project->getMidiReference() : MidiReference::State{};
    if (state.guide)
        onMidiReferenceChanged(state.guide->tracks[state.selectedTrack].notes, state.visible);
    else
        onMidiReferenceChanged({}, false);
}

void ParameterPanel::showMidiReferenceTrackMenu()
{
    const auto state = project ? project->getMidiReference() : MidiReference::State{};
    if (!state.guide)
        return;

    juce::PopupMenu menu;
    menu.setLookAndFeel(&getPitchPopupLookAndFeel());
    for (size_t index = 0; index < state.guide->tracks.size(); ++index)
    {
        const auto label = getMidiReferenceTrackLabel(state.guide->tracks[index]);
        menu.addCustomItem(static_cast<int>(index) + 1,
                           std::make_unique<HoverMenuItemComponent>(
                               label, index == state.selectedTrack),
                           nullptr, label);
    }
    menu.showMenuAsync(juce::PopupMenu::Options()
                           .withTargetComponent(&midiReferenceTrackButton)
                           .withMinimumWidth(midiReferenceTrackButton.getWidth()),
        [safeThis = juce::Component::SafePointer<ParameterPanel>(this),
         revision = midiReferenceRevision](int result)
        {
            if (!safeThis || revision != safeThis->midiReferenceRevision || result <= 0)
                return;

            auto selection = safeThis->project->getMidiReference();
            const auto trackIndex = static_cast<size_t>(result - 1);
            if (!selection.guide || trackIndex >= selection.guide->tracks.size())
                return;

            selection.selectedTrack = trackIndex;
            safeThis->editMidiReference(std::move(selection));
        });
}

void ParameterPanel::refreshLanguageButtonText()
{
    juce::String text = TR("lang.system_default");

    if (selectedLanguageCode != "auto")
    {
        for (const auto& lang : Localization::getInstance().getAvailableLanguages())
        {
            if (lang.code == selectedLanguageCode)
            {
                text = lang.nativeName;
                break;
            }
        }
    }

    languageSelectorButton.setButtonText(text);
}

void ParameterPanel::showLanguageMenu()
{
    const auto& langs = Localization::getInstance().getAvailableLanguages();

    juce::PopupMenu menu;
    menu.setLookAndFeel(&getPitchPopupLookAndFeel());

    const auto autoText = TR("lang.system_default");
    menu.addCustomItem(kLanguageMenuAutoId,
                       std::make_unique<HoverMenuItemComponent>(
                           autoText, selectedLanguageCode == "auto"),
                       nullptr, autoText);

    for (int i = 0; i < static_cast<int>(langs.size()); ++i)
    {
        const auto& lang = langs[static_cast<size_t>(i)];
        menu.addCustomItem(kLanguageMenuBaseId + i,
                           std::make_unique<HoverMenuItemComponent>(
                               lang.nativeName, lang.code == selectedLanguageCode),
                           nullptr, lang.nativeName);
    }

    menu.showMenuAsync(
        juce::PopupMenu::Options()
            .withTargetComponent(&languageSelectorButton)
            .withParentComponent(this)
            .withMinimumWidth(languageSelectorButton.getWidth()),
        [safeThis = juce::Component::SafePointer<ParameterPanel>(this)](int result)
        {
            if (safeThis == nullptr || result == 0)
                return;

            if (result == kLanguageMenuAutoId)
            {
                safeThis->applyLanguageSelection("auto");
                return;
            }

            const auto index = static_cast<size_t>(result - kLanguageMenuBaseId);
            const auto& available =
                Localization::getInstance().getAvailableLanguages();
            if (index < available.size())
                safeThis->applyLanguageSelection(available[index].code);
        });
}

void ParameterPanel::applyLanguageSelection(const juce::String& languageCode)
{
    if (languageCode == selectedLanguageCode)
        return;

    selectedLanguageCode = languageCode;

    if (languageCode == "auto")
        Localization::detectSystemLanguage();
    else
        Localization::getInstance().setLanguage(languageCode);

    // Localization broadcasts the change, so this panel and every other
    // listening component re-read their strings. The owner only persists it.
    if (onLanguageChanged)
        onLanguageChanged(languageCode);
}

void ParameterPanel::setStandaloneControls(bool on)
{
    for (auto* field : std::initializer_list<juce::Slider*>{&timelineTempoSlider, &referenceSlider, &brightnessSlider})
        field->setScrollWheelEnabled(!on);
    // A double click puts it back either way; Cmd+click too in the standalone.
    brightnessSlider.setDoubleClickReturnValue(true, 100.0,
                                               on ? juce::ModifierKeys::commandModifier : juce::ModifierKeys::altModifier);
}

void ParameterPanel::setPluginMode(bool pluginMode)
{
    timelineBeatButton.setEnabled(!pluginMode);
    timelineTempoSlider.setEnabled(!pluginMode);
    // The plug-in's bars are the host's.
    timelineBarOneSlider.setEnabled(!pluginMode);
    timelineGridButton.setEnabled(true);
}

void ParameterPanel::setUiScale(int percent)
{
    uiScaleChoice.setPercent(percent);
}

void ParameterPanel::setColourScheme(theme::Scheme scheme)
{
    shownScheme = scheme;
    colourSchemeButton.setButtonText(TR(theme::nameKey(scheme)));
}

void ParameterPanel::showColourSchemeMenu()
{
    juce::PopupMenu menu;
    menu.setLookAndFeel(&getPitchPopupLookAndFeel());
    for (int i = 0; i < theme::kSchemeCount; ++i)
    {
        const auto scheme = theme::schemeAt(i);
        const auto name = TR(theme::nameKey(scheme));
        menu.addCustomItem(kColourSchemeMenuBaseId + i,
                           std::make_unique<HoverMenuItemComponent>(name, scheme == shownScheme),
                           nullptr, name);
    }
    menu.showMenuAsync(
        juce::PopupMenu::Options()
            .withTargetComponent(&colourSchemeButton)
            .withParentComponent(this)
            .withMinimumWidth(colourSchemeButton.getWidth()),
        [safeThis = juce::Component::SafePointer<ParameterPanel>(this)](int result)
        {
            if (safeThis == nullptr || result < kColourSchemeMenuBaseId ||
                result >= kColourSchemeMenuBaseId + theme::kSchemeCount)
                return;
            const auto scheme = theme::schemeAt(result - kColourSchemeMenuBaseId);
            if (scheme == safeThis->shownScheme)
                return;
            safeThis->setColourScheme(scheme);
            if (safeThis->onColourSchemeChosen)
                safeThis->onColourSchemeChosen(scheme);
        });
}

void ParameterPanel::setUiBrightness(double brightnessPercent)
{
    uiBrightnessPercent = juce::jlimit(75.0, 200.0, brightnessPercent);
    brightnessSlider.setValue(uiBrightnessPercent, juce::dontSendNotification);
}

void ParameterPanel::setNoiseVisibility(bool show)
{
    showBreathsAndSibilanceToggle.setToggleState(show, juce::dontSendNotification);
}

void ParameterPanel::setDebugRecording(bool on)
{
    debugRecordingToggle.setToggleState(on, juce::dontSendNotification);
}

void ParameterPanel::setHostTimelineState(double bpm, int numerator, int denominator)
{
    setTimelineTempoBpmInternal(bpm, false);
    setTimelineBeatSignatureInternal(numerator, denominator, false);
}

void ParameterPanel::setSelectedNote(Note* note)
{
    selectedNote = note;
    updateFromNote();
}

void ParameterPanel::updateFromNote()
{
    midiDragButton.setEnabled(project != nullptr &&
                              MidiExporter::hasExportableNotes(project->getNotes()));
}

void ParameterPanel::updateGlobalSliders()
{
    isUpdating = true;
    doubleClickSnapBox.setEnabled(project != nullptr);
    doubleClickSnapBox.setButtonText(getDoubleClickSnapModeLabel(
        EditPreferences::current().doubleClickSnapMode));
    lastNonChromaticMode = ScaleMode::Major;

    if (project != nullptr)
    {
        selectedScaleRootNote = project->getScaleRootNote();
        if (selectedScaleRootNote < 0)
        {
            selectedScaleRootNote = 0;
            project->setScaleRootNote(selectedScaleRootNote);
        }
        selectedScaleMode = project->getScaleMode();
        if (selectedScaleMode == ScaleMode::None)
        {
            selectedScaleMode = ScaleMode::Chromatic;
            project->setScaleMode(selectedScaleMode);
        }
        lastNonChromaticMode = project->getPreferredScaleMode();
        snapToSemitones = project->getSnapToSemitones();
        dragSnapMode = project->getDragSnapMode();
        pitchReferenceHz = project->getPitchReferenceHz();
        timelineDisplayMode = project->getTimelineDisplayMode();
        timelineBeatNumerator = project->getTimelineBeatNumerator();
        timelineBeatDenominator = project->getTimelineBeatDenominator();
        timelineTempoBpm = project->getTimelineTempoBpm();
        timelineBarOneSeconds = project->getTimelineBarOneSeconds();
        timelineGridDivision = project->getTimelineGridDivision();
    }
    else
    {
        selectedScaleRootNote = 0;
        selectedScaleMode = ScaleMode::Chromatic;
        pitchReferenceHz = 440;
        timelineBeatNumerator = 4;
        timelineBeatDenominator = 4;
        timelineTempoBpm = 120.0;
        timelineBarOneSeconds = 0.0;
        // The user's for every project, with none open too (EditPreferences).
        const auto preferences = EditPreferences::current();
        snapToSemitones = preferences.snapToSemitones;
        dragSnapMode = preferences.dragSnapMode;
        timelineDisplayMode = preferences.displayMode;
        timelineGridDivision = preferences.grid;
    }

    referenceSlider.setValue(pitchReferenceHz, juce::dontSendNotification);
    snapToSemitonesToggle.setToggleState(snapToSemitones, juce::dontSendNotification);
    dragSnapModeButton.setButtonText(getDragSnapModeLabel(dragSnapMode));
    dragSnapModeButton.setEnabled(snapToSemitones);
    timelineBeatButton.setButtonText(
        getTimelineBeatLabel(timelineBeatNumerator, timelineBeatDenominator));
    timelineTempoSlider.setValue(timelineTempoBpm, juce::dontSendNotification);
    timelineBarOneSlider.setValue(timelineBarOneSeconds, juce::dontSendNotification);
    timelineGridButton.setButtonText(gridButtonText());

    refreshModeToggles();
    refreshTimelineModeToggles();
    isUpdating = false;
    if (!getLocalBounds().isEmpty())
        resized(); // the grid button's width follows the project's grid
}

void ParameterPanel::refreshModeToggles()
{
    const bool isChromatic = selectedScaleMode == ScaleMode::Chromatic;
    const bool isScale =
        selectedScaleMode != ScaleMode::None && selectedScaleMode != ScaleMode::Chromatic;

    chromaticToggle.setToggleState(isChromatic, juce::dontSendNotification);
    scaleToggle.setToggleState(isScale, juce::dontSendNotification);
}

void ParameterPanel::setSynthesisEngine(SynthesisEngineType type)
{
    setSynthesisEngineInternal(type, false);
}

void ParameterPanel::setSynthesisEngineInternal(SynthesisEngineType type, bool notify)
{
    synthesisEngine = type;
    refreshSynthesisToggles();

    if (notify && onSynthesisEngineChanged)
        onSynthesisEngineChanged(synthesisEngine);
}

void ParameterPanel::refreshSynthesisToggles()
{
    vocoderEngineToggle.setToggleState(synthesisEngine == SynthesisEngineType::Vocoder,
                                       juce::dontSendNotification);
    psolaEngineToggle.setToggleState(synthesisEngine == SynthesisEngineType::Psola,
                                     juce::dontSendNotification);
    refreshRenderDeviceRow();
}

void ParameterPanel::setAiResynthesisAvailable(bool available)
{
    aiResynthesisAvailable = available;
    vocoderEngineToggle.setEnabled(available);
    vocoderEngineToggle.setTooltip(TR(available ? "tooltip.engine_vocoder"
                                                : "tooltip.engine_vocoder_unavailable"));
}

void ParameterPanel::setRenderDeviceOptions(const juce::StringArray& deviceNames,
                                            int selectedIndex)
{
    renderDeviceNames = deviceNames;
    renderDeviceIndex = juce::jlimit(0, juce::jmax(0, renderDeviceNames.size() - 1),
                                     selectedIndex);
    refreshRenderDeviceRow();
}

void ParameterPanel::refreshRenderDeviceRow()
{
    // Only PSOLA's counterpart runs a model, and a single-device machine has
    // nothing to pick between, so anything else leaves the row out entirely.
    const bool shouldShow = synthesisEngine == SynthesisEngineType::Vocoder &&
                            renderDeviceNames.size() > 1;

    renderDeviceButton.setButtonText(
        juce::isPositiveAndBelow(renderDeviceIndex, renderDeviceNames.size())
            ? getRenderDeviceLabel(renderDeviceNames[renderDeviceIndex])
            : TR("param.default_device"));

    if (shouldShow == renderDeviceRowVisible)
    {
        renderDeviceButton.repaint();
        return;
    }

    renderDeviceRowVisible = shouldShow;
    synthesisSectionLabel.setVisible(shouldShow);
    renderDeviceLabel.setVisible(shouldShow);
    renderDeviceButton.setVisible(shouldShow);

    resized();
    repaint();

    // The Rendering card just appeared or went, and the hosting panel caches the
    // stack height to decide when to scroll.
    if (onPreferredHeightChanged)
        onPreferredHeightChanged();
}

void ParameterPanel::showRenderDeviceMenu()
{
    if (renderDeviceNames.size() < 2)
        return;

    juce::PopupMenu menu;
    menu.setLookAndFeel(&getPitchPopupLookAndFeel());
    for (int i = 0; i < renderDeviceNames.size(); ++i)
    {
        const auto label = getRenderDeviceLabel(renderDeviceNames[i]);
        menu.addCustomItem(kRenderDeviceMenuBaseId + i,
                           std::make_unique<HoverMenuItemComponent>(
                               label, i == renderDeviceIndex),
                           nullptr, label);
    }

    menu.showMenuAsync(
        juce::PopupMenu::Options()
            .withTargetComponent(&renderDeviceButton)
            .withParentComponent(this)
            .withMinimumWidth(renderDeviceButton.getWidth()),
        [safeThis = juce::Component::SafePointer<ParameterPanel>(this)](int result)
        {
            if (safeThis == nullptr || result < kRenderDeviceMenuBaseId)
                return;

            const int index = result - kRenderDeviceMenuBaseId;
            if (!juce::isPositiveAndBelow(index, safeThis->renderDeviceNames.size()))
                return;
            if (index == safeThis->renderDeviceIndex)
                return;

            safeThis->renderDeviceIndex = index;
            safeThis->refreshRenderDeviceRow();
            if (safeThis->onRenderDeviceChanged)
                safeThis->onRenderDeviceChanged(index);
        });
}

void ParameterPanel::refreshTimelineModeToggles()
{
    const bool beatsMode = timelineDisplayMode == TimelineDisplayMode::Beats;
    beatsTimelineToggle.setToggleState(beatsMode, juce::dontSendNotification);
    timeTimelineToggle.setToggleState(!beatsMode, juce::dontSendNotification);
}

void ParameterPanel::setScaleRootInternal(int rootNote, bool notify)
{
    const int normalized = juce::jlimit(-1, 11, rootNote);
    const bool changed = selectedScaleRootNote != normalized;
    if (!changed && !notify)
        return;

    selectedScaleRootNote = normalized;
    if (project != nullptr && changed)
        project->setScaleRootNote(normalized);

    if (notify && changed && onScaleRootChanged)
        onScaleRootChanged(normalized);
}

void ParameterPanel::setScaleModeInternal(ScaleMode mode, bool notify)
{
    const bool changed = selectedScaleMode != mode;
    if (!changed && !notify)
        return;

    selectedScaleMode = mode;
    if (mode != ScaleMode::None && mode != ScaleMode::Chromatic)
        lastNonChromaticMode = mode;

    refreshModeToggles();
    if (project != nullptr && changed)
        project->setScaleMode(mode);

    if (notify && changed && onScaleModeChanged)
        onScaleModeChanged(mode);
}

void ParameterPanel::setSnapToSemitonesInternal(bool enabled, bool notify)
{
    const bool changed = snapToSemitones != enabled;
    snapToSemitones = enabled;
    snapToSemitonesToggle.setToggleState(enabled, juce::dontSendNotification);
    dragSnapModeButton.setEnabled(enabled);

    if (changed)
        EditPreferences::setSnapToSemitones(enabled); // the user's, every project

    if (notify && changed && onSnapToSemitonesChanged)
        onSnapToSemitonesChanged(enabled);
}

void ParameterPanel::setDragSnapModeInternal(DragSnapMode mode, bool notify)
{
    const bool changed = dragSnapMode != mode;
    dragSnapMode = mode;
    dragSnapModeButton.setButtonText(getDragSnapModeLabel(mode));

    if (changed)
        EditPreferences::setDragSnapMode(mode);

    if (notify && changed && onDragSnapModeChanged)
        onDragSnapModeChanged(mode);
}

void ParameterPanel::setPitchReferenceInternal(int hz, bool notify)
{
    const int normalized = juce::jlimit(420, 450, hz);
    const bool changed = pitchReferenceHz != normalized;
    pitchReferenceHz = normalized;
    referenceSlider.setValue(normalized, juce::dontSendNotification);

    if (project != nullptr && changed)
        project->setPitchReferenceHz(normalized);

    if (notify && changed && onPitchReferenceChanged)
        onPitchReferenceChanged(normalized);
}

void ParameterPanel::setTimelineDisplayModeInternal(TimelineDisplayMode mode, bool notify)
{
    const bool changed = timelineDisplayMode != mode;
    if (!changed && !notify)
        return;

    timelineDisplayMode = mode;
    refreshTimelineModeToggles();

    if (changed)
        EditPreferences::setDisplayMode(mode);

    if (notify && changed && onTimelineDisplayModeChanged)
        onTimelineDisplayModeChanged(mode);
}

void ParameterPanel::setTimelineBeatSignatureInternal(int numerator, int denominator, bool notify)
{
    const int normalizedNumerator = juce::jlimit(1, 32, numerator);
    const int normalizedDenominator = normalizeTimelineBeatDenominator(denominator);
    const bool changed = timelineBeatNumerator != normalizedNumerator ||
                         timelineBeatDenominator != normalizedDenominator;
    if (!changed && !notify)
        return;

    timelineBeatNumerator = normalizedNumerator;
    timelineBeatDenominator = normalizedDenominator;
    timelineBeatButton.setButtonText(
        getTimelineBeatLabel(timelineBeatNumerator, timelineBeatDenominator));

    if (project != nullptr && changed)
        project->setTimelineBeatSignature(normalizedNumerator, normalizedDenominator);

    if (notify && changed && onTimelineBeatSignatureChanged)
        onTimelineBeatSignatureChanged(normalizedNumerator, normalizedDenominator);
}

void ParameterPanel::setTimelineTempoBpmInternal(double bpm, bool notify)
{
    const double normalized = juce::jlimit(20.0, 300.0, bpm);
    const bool changed = std::abs(timelineTempoBpm - normalized) > 1.0e-6;
    timelineTempoBpm = normalized;
    timelineTempoSlider.setValue(normalized, juce::dontSendNotification);

    if (project != nullptr && changed)
        project->setTimelineTempoBpm(normalized);

    if (notify && changed && onTimelineTempoChanged)
        onTimelineTempoChanged(normalized);
}

void ParameterPanel::showTimelineBarOne(double seconds)
{
    timelineBarOneSeconds = seconds;
    timelineBarOneSlider.setValue(seconds, juce::dontSendNotification);
}

void ParameterPanel::setTimelineGridDivisionInternal(TimelineGridDivision division, bool notify)
{
    const bool changed = timelineGridDivision != division;
    if (!changed && !notify)
        return;

    timelineGridDivision = division;
    timelineGridButton.setButtonText(gridButtonText());

    if (changed)
        EditPreferences::setGrid(division);

    if (notify && changed && onTimelineGridDivisionChanged)
        onTimelineGridDivisionChanged(division);
    if (changed)
        resized(); // the button's width follows its text
}

juce::String ParameterPanel::gridButtonText() const
{
    if (timelineGridDivision == TimelineGridDivision::Adaptive)
        return TR("param.grid_adaptive_now").replace("{value}", adaptiveStepLabel(adaptiveStep));
    return getTimelineGridLabel(timelineGridDivision);
}

int ParameterPanel::gridButtonWidth() const
{
    // As wide as the widest text the adaptive grid can show, so the button
    // keeps its size while zooming; 40 points for 1/4 and the like.
    if (timelineGridDivision != TimelineGridDivision::Adaptive)
        return 40;
    const auto font = AppFont::getFont(13.0f); // CompactSelectionButton's
    int widest = 0;
    for (const auto step : {adaptiveGrid::Step{0, 0.0625}, adaptiveGrid::Step{0, 0.125},
                            adaptiveGrid::Step{0, 0.25},
                            adaptiveGrid::Step{1, 4.0}, adaptiveGrid::Step{2, 8.0},
                            adaptiveGrid::Step{4, 16.0}})
        widest = std::max(widest, juce::GlyphArrangement::getStringWidthInt(
            font, TR("param.grid_adaptive_now").replace("{value}", adaptiveStepLabel(step))));
    return std::max(40, widest + 16);
}

void ParameterPanel::setAdaptiveGridStep(adaptiveGrid::Step step)
{
    if (adaptiveStep == step)
        return;
    adaptiveStep = step;
    timelineGridButton.setButtonText(gridButtonText());
}

void ParameterPanel::showDragSnapModeMenu()
{
    constexpr int chromaticId = 7301;
    constexpr int scaleId = 7302;
    juce::PopupMenu menu;
    menu.setLookAndFeel(&getPitchPopupLookAndFeel());
    const auto chromaticText = TR("param.chromatic");
    const auto scaleText = TR("param.scale");
    menu.addCustomItem(
        chromaticId,
        std::make_unique<HoverMenuItemComponent>(
            chromaticText, dragSnapMode == DragSnapMode::Chromatic),
        nullptr, chromaticText);
    menu.addCustomItem(
        scaleId,
        std::make_unique<HoverMenuItemComponent>(
            scaleText, dragSnapMode == DragSnapMode::Scale),
        nullptr, scaleText);

    menu.showMenuAsync(
        juce::PopupMenu::Options()
            .withTargetComponent(&dragSnapModeButton)
            .withParentComponent(this)
            .withMinimumWidth(dragSnapModeButton.getWidth()),
        [safeThis = juce::Component::SafePointer<ParameterPanel>(this)](int result)
        {
            if (safeThis == nullptr)
                return;
            if (result == 7301)
                safeThis->setDragSnapModeInternal(
                    DragSnapMode::Chromatic, true);
            else if (result == 7302)
                safeThis->setDragSnapModeInternal(DragSnapMode::Scale, true);
        });
}

void ParameterPanel::showDoubleClickSnapModeMenu()
{
    if (project == nullptr)
        return;

    constexpr std::array modes{ DoubleClickSnapMode::PitchCenter, DoubleClickSnapMode::Scale,
                                DoubleClickSnapMode::MidiReference };
    juce::PopupMenu menu;
    menu.setLookAndFeel(&getPitchPopupLookAndFeel());
    const auto selectedMode = project->getDoubleClickSnapMode();
    for (size_t index = 0; index < modes.size(); ++index)
    {
        const auto text = getDoubleClickSnapModeLabel(modes[index]);
        menu.addCustomItem(static_cast<int>(index) + 1,
                           std::make_unique<HoverMenuItemComponent>(text, modes[index] == selectedMode),
                           nullptr, text);
    }

    menu.showMenuAsync(
        juce::PopupMenu::Options()
            .withTargetComponent(&doubleClickSnapBox)
            .withParentComponent(this)
            .withMinimumWidth(doubleClickSnapBox.getWidth()),
        [safeThis = juce::Component::SafePointer<ParameterPanel>(this),
         openedProject = project, modes](int result)
        {
            if (!safeThis || safeThis->project != openedProject ||
                !juce::isPositiveAndBelow(result - 1, static_cast<int>(modes.size())))
                return;

            const auto mode = modes[static_cast<size_t>(result - 1)];
            if (openedProject->getDoubleClickSnapMode() == mode)
                return;

            openedProject->setDoubleClickSnapMode(mode);
            safeThis->doubleClickSnapBox.setButtonText(getDoubleClickSnapModeLabel(mode));
            if (safeThis->onDoubleClickSnapModeChanged)
                safeThis->onDoubleClickSnapModeChanged();
        });
}

void ParameterPanel::showTimelineBeatMenu()
{
    constexpr int menuBaseId = 7500;
    juce::PopupMenu menu;
    menu.setLookAndFeel(&getPitchPopupLookAndFeel());

    for (size_t i = 0; i < kTimelineBeatOptions.size(); ++i)
    {
        const auto& option = kTimelineBeatOptions[i];
        const bool selected = timelineBeatNumerator == option.numerator &&
                              timelineBeatDenominator == option.denominator;
        menu.addCustomItem(menuBaseId + static_cast<int>(i),
                           std::make_unique<HoverMenuItemComponent>(
                               option.label, selected),
                           nullptr, option.label);
    }

    auto options = juce::PopupMenu::Options()
        .withTargetComponent(&timelineBeatButton)
        .withParentComponent(this)
        .withMinimumWidth(timelineBeatButton.getWidth());

    menu.showMenuAsync(options,
                       [safeThis = juce::Component::SafePointer<ParameterPanel>(this)](int result)
                       {
                           if (safeThis == nullptr || result == 0)
                               return;

                           constexpr int menuBaseId = 7500;
                           const int idx = result - menuBaseId;
                           if (idx >= 0 && idx < static_cast<int>(kTimelineBeatOptions.size()))
                           {
                               const auto& option = kTimelineBeatOptions[static_cast<size_t>(idx)];
                               safeThis->setTimelineBeatSignatureInternal(
                                   option.numerator, option.denominator, true);
                           }
                       });
}

void ParameterPanel::showTimelineGridMenu()
{
    constexpr int menuBaseId = 7600;
    juce::PopupMenu menu;
    menu.setLookAndFeel(&getPitchPopupLookAndFeel());

    for (size_t i = 0; i < kTimelineGridOptions.size(); ++i)
    {
        const auto& option = kTimelineGridOptions[i];
        menu.addCustomItem(menuBaseId + static_cast<int>(i),
                           std::make_unique<HoverMenuItemComponent>(
                               option.label, timelineGridDivision == option.division),
                           nullptr, option.label);
    }
    // Adapt to Zoom, as Cubase's: finer the more the view is zoomed in.
    const auto adaptive = TR("param.grid_adaptive");
    menu.addCustomItem(menuBaseId + static_cast<int>(kTimelineGridOptions.size()),
                       std::make_unique<HoverMenuItemComponent>(
                           adaptive, timelineGridDivision == TimelineGridDivision::Adaptive),
                       nullptr, adaptive);

    auto options = juce::PopupMenu::Options()
        .withTargetComponent(&timelineGridButton)
        .withParentComponent(this)
        .withMinimumWidth(timelineGridButton.getWidth());

    menu.showMenuAsync(options,
                       [safeThis = juce::Component::SafePointer<ParameterPanel>(this)](int result)
                       {
                           if (safeThis == nullptr || result == 0)
                               return;

                           constexpr int menuBaseId = 7600;
                           const int idx = result - menuBaseId;
                           if (idx >= 0 && idx < static_cast<int>(kTimelineGridOptions.size()))
                           {
                               safeThis->setTimelineGridDivisionInternal(
                                   kTimelineGridOptions[static_cast<size_t>(idx)].division, true);
                           }
                           else if (idx == static_cast<int>(kTimelineGridOptions.size()))
                           {
                               safeThis->setTimelineGridDivisionInternal(
                                   TimelineGridDivision::Adaptive, true);
                           }
                       });
}
