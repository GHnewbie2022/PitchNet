#include "ToolbarComponent.h"
#include "../Utils/EditClock.h"
#include "../Utils/TimecodeParse.h"
#include "PianoRollComponent.h" // For EditMode enum
#include "StyledComponents.h"
#include "../Utils/Localization.h"
#include "../Utils/UI/TimecodeFont.h"
#include "BinaryData.h"
#include "Components/WarpToolIcon.h"
#include "Components/SnapIcon.h"
#include "Components/MoreIcon.h"
#include "Components/MetronomeControl.h"
#include "Components/PitchPopupMenu.h"

namespace
{
// The edit tools' group: four tools, then Snap after a wider gap (it is a
// switch, not a tool).
constexpr int kEditToolSlot = 22;
constexpr int kEditToolGap = 6;
constexpr int kSnapGap = 14;
constexpr int kEditToolPad = 15;
constexpr int kEditToolGroupWidth =
    kEditToolSlot * 5 + kEditToolGap * 3 + kSnapGap + kEditToolPad * 2;
} // namespace


ToolbarComponent::ToolbarComponent()
{
    auto loadImage = [](const void *data, int size)
    {
        return juce::ImageFileFormat::loadFrom(data, static_cast<size_t>(size));
    };

    recordButton.setImage(loadImage(BinaryData::record_png, BinaryData::record_pngSize));
    playButton.setImage(loadImage(BinaryData::play_png, BinaryData::play_pngSize));
    stopButton.setImage(loadImage(BinaryData::stop_png, BinaryData::stop_pngSize));
    loopButton.setImage(loadImage(BinaryData::cycle_png, BinaryData::cycle_pngSize));
    metronomeButton.setImage(metronomeIcon::makeToolbarSprite());
    quantizeButton.setImage(loadImage(BinaryData::quantize_png, BinaryData::quantize_pngSize));
    auditionButton.setImage(loadImage(BinaryData::audition_png, BinaryData::audition_pngSize));
    undoButton.setImage(loadImage(BinaryData::undo_png, BinaryData::undo_pngSize));
    redoButton.setImage(loadImage(BinaryData::redo_png, BinaryData::redo_pngSize));
    selectModeButton.setImage(loadImage(BinaryData::select_png, BinaryData::select_pngSize));
    splitModeButton.setImage(loadImage(BinaryData::split_png, BinaryData::split_pngSize));
    pitchShaperModeButton.setImage(loadImage(BinaryData::drawing_png, BinaryData::drawing_pngSize));
    warpModeButton.setImage(warpToolIcon::makeToolbarSprite());
    snapButton.setImage(snapIcon::makeToolbarSprite());
    moreButton.setImage(moreIcon::makeToolbarSprite());
    logoImage = loadImage(BinaryData::logo_png, BinaryData::logo_pngSize);

    followButton.setImage(loadImage(BinaryData::scroll_png, BinaryData::scroll_pngSize));
    parametersButton.setImage(loadImage(BinaryData::side_png, BinaryData::side_pngSize));
    leftPanelButton.setImage(loadImage(BinaryData::tracks_png, BinaryData::tracks_pngSize));
    // region.png: clip icon (off) / track icon (on), each with a hover frame.
    trackViewButton.setImage(loadImage(BinaryData::region_png, BinaryData::region_pngSize));

    // Configure buttons
    addChildComponent(recordButton);
    addAndMakeVisible(playButton);
    addAndMakeVisible(stopButton);
    addAndMakeVisible(loopButton);
    addChildComponent(metronomeButton); // the standalone's (setMetronomeShown)
    metronomeButton.onVolumeRequested = [this]
    {
        if (onMetronomeVolumeRequested)
            onMetronomeVolumeRequested(metronomeButton.getScreenBounds());
    };
    addAndMakeVisible(selectModeButton);
    addAndMakeVisible(splitModeButton);
    addAndMakeVisible(pitchShaperModeButton);
    addAndMakeVisible(warpModeButton);
    addAndMakeVisible(snapButton);
    addAndMakeVisible(followButton);
    addAndMakeVisible(scaleSelectionButton);
    addChildComponent(noteColourButton);
    noteColourButton.onChosen = [this](int mode)
    {
        if (onNoteColourChosen)
            onNoteColourChosen(mode);
    };
    addAndMakeVisible(quantizeButton);
    addAndMakeVisible(auditionButton);
    addAndMakeVisible(undoButton);
    addAndMakeVisible(redoButton);
    addChildComponent(moreButton); // a narrow window's (resized)
    addAndMakeVisible(parametersButton);
    addChildComponent(leftPanelButton); // shown only in ARA mode
    addChildComponent(trackViewButton); // shown only in ARA mode

    recordButton.addListener(this);
    playButton.addListener(this);
    stopButton.addListener(this);
    loopButton.addListener(this);
    metronomeButton.addListener(this);
    selectModeButton.addListener(this);
    splitModeButton.addListener(this);
    pitchShaperModeButton.addListener(this);
    warpModeButton.addListener(this);
    snapButton.addListener(this);
    followButton.addListener(this);
    quantizeButton.addListener(this);
    auditionButton.addListener(this);
    undoButton.addListener(this);
    redoButton.addListener(this);
    moreButton.onClick = [this]
    {
        moreMenu().showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&moreButton));
    };
    parametersButton.addListener(this);
    leftPanelButton.addListener(this);
    trackViewButton.addListener(this);

    scaleSelectionButton.onScaleRootChanged = [this](int rootNote)
    {
        if (onScaleRootChanged)
            onScaleRootChanged(rootNote);
    };
    scaleSelectionButton.onStretchRootChosen = [this](int stretch, int root)
    {
        if (onStretchRootChosen)
            onStretchRootChosen(stretch, root);
    };
    scaleSelectionButton.onStretchModeChosen = [this](int stretch, ScaleMode mode)
    {
        if (onStretchModeChosen)
            onStretchModeChosen(stretch, mode);
    };
    scaleSelectionButton.onScaleModeChanged = [this](ScaleMode mode)
    {
        if (onScaleModeChanged)
            onScaleModeChanged(mode);
    };
    scaleSelectionButton.onScaleRootPreviewChanged =
        [this](std::optional<int> rootNote)
    {
        if (onScaleRootPreviewChanged)
            onScaleRootPreviewChanged(rootNote);
    };
    scaleSelectionButton.onScaleModePreviewChanged =
        [this](std::optional<ScaleMode> mode)
    {
        if (onScaleModePreviewChanged)
            onScaleModePreviewChanged(mode);
    };
    scaleSelectionButton.onPreferredWidthChanged = [this]
    {
        resized();
    };

    // Tooltips and the zoom caption all come from the string table; they are
    // set here and re-set whenever the language changes.
    refreshLocalisedText();

    // Set default active states
    selectModeButton.setToggleState(true, juce::dontSendNotification);
    followButton.setToggleState(followPlayback, juce::dontSendNotification);
    auditionButton.setToggleState(false, juce::dontSendNotification);
    undoButton.setEnabled(false);
    redoButton.setEnabled(false);
    parametersButton.setToggleState(false, juce::dontSendNotification);
    leftPanelButton.setToggleState(false, juce::dontSendNotification);

    // Time label with app font (larger and bold for readability)
    addChildComponent(documentLabel);
    documentLabel.setJustificationType(juce::Justification::centredLeft);
    documentLabel.setFont(juce::FontOptions(13.0f));
    documentLabel.setMinimumHorizontalScale(1.0f); // elide rather than squash
    documentLabel.setInterceptsMouseClicks(true, false);

    addChildComponent(sourceLabel);
    sourceLabel.setJustificationType(juce::Justification::centredLeft);
    sourceLabel.setFont(juce::FontOptions(11.0f));
    sourceLabel.setMinimumHorizontalScale(1.0f);
    sourceLabel.setInterceptsMouseClicks(true, false);

    addAndMakeVisible(timeLabel);
    timeLabel.setText(juce::String(timecode::format(0.0)), juce::dontSendNotification);
    timeLabel.setJustificationType(juce::Justification::centredLeft);
    timeLabel.setFont(TimecodeFont::getBoldFont(17.0f).withHorizontalScale(0.92f));
    // Click to edit: the time is selected, ready to copy (Cmd+C) or to type
    // over. Return sets the playhead there; Escape or an unreadable time
    // puts the current time back.
    timeLabel.setEditable(true, false, true);
    timeLabel.setTooltip(TR("tooltip.playhead_time"));
    timeLabel.onEditorShow = [this]()
    {
        if (auto *editor = timeLabel.getCurrentTextEditor())
        {
            editor->setFont(timeLabel.getFont());
            editor->setJustification(juce::Justification::centredLeft);
            editor->setInputRestrictions(12, "0123456789:. ");
            editor->selectAll();
        }
    };
    timeLabel.onTextChange = [this]()
    {
        const auto typed =
            timecode::parse(timeLabel.getText().toStdString());
        if (typed && onTimeEntered)
            onTimeEntered(*typed);
        updateTimeDisplay();
    };

    // The left and right locators (setLocatorsShown): "L", "R" and each one's
    // time, a double click to type it (Return sets it, Escape keeps it).
    for (auto *tag : {&leftLocatorTag, &rightLocatorTag})
    {
        addChildComponent(*tag);
        tag->setFont(TimecodeFont::getBoldFont(11.5f));
        tag->setJustificationType(juce::Justification::centredLeft);
        tag->setInterceptsMouseClicks(false, false);
        tag->setBorderSize({0, 0, 0, 0}); // a letter: no room to spare
    }
    leftLocatorTag.setText("L", juce::dontSendNotification);
    rightLocatorTag.setText("R", juce::dontSendNotification);
    for (const bool right : {false, true})
    {
        auto &label = right ? rightLocatorLabel : leftLocatorLabel;
        addChildComponent(label);
        label.setFont(TimecodeFont::getBoldFont(12.5f).withHorizontalScale(0.92f));
        label.setJustificationType(juce::Justification::centredLeft);
        label.setEditable(false, true, true); // a double click
        label.onEditorShow = [&label]()
        {
            if (auto *editor = label.getCurrentTextEditor())
            {
                editor->setFont(label.getFont());
                editor->setJustification(juce::Justification::centredLeft);
                editor->setInputRestrictions(12, "0123456789:. ");
                editor->selectAll();
            }
        };
        label.onTextChange = [this, right, &label]()
        {
            const auto typed = timecode::parse(label.getText().toStdString());
            if (typed && onLocatorEntered)
                onLocatorEntered(right, *typed);
            refreshLocatorText();
        };
    }
    refreshLocatorText();

    // Zoom slider
    addAndMakeVisible(zoomLabel);
    addAndMakeVisible(zoomSlider);


    zoomSlider.setRange(MIN_PIXELS_PER_SECOND, MAX_PIXELS_PER_SECOND, 1.0);
    zoomSlider.setValue(100.0);
    zoomSlider.setSkewFactorFromMidPoint(200.0);
    zoomSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    zoomSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    zoomSlider.addListener(this);


    // Progress bar (hidden by default)
    addChildComponent(progressBar);
    addChildComponent(progressLabel);

    progressLabel.setVisible(false);
    applyColours();
}

void ToolbarComponent::applyColours()
{
    documentLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY.withAlpha(0.6f));
    sourceLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY.withAlpha(0.42f));
    timeLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
    // Typing a time or a locator: on a dark well, an accent edge.
    for (auto *label : {&timeLabel, &leftLocatorLabel, &rightLocatorLabel})
    {
        label->setColour(juce::Label::textWhenEditingColourId, juce::Colour(APP_COLOR_TEXT_PRIMARY));
        label->setColour(juce::Label::backgroundWhenEditingColourId, theme::dark().withAlpha(0.35f));
        label->setColour(juce::Label::outlineWhenEditingColourId, theme::palette().accent.withAlpha(0.6f));
    }
    for (auto *tag : {&leftLocatorTag, &rightLocatorTag})
        tag->setColour(juce::Label::textColourId, theme::grey(0xFF9A9A9Au)); // the loop strip's grey
    zoomLabel.setColour(juce::Label::textColourId, APP_COLOR_TEXT_PRIMARY);
    zoomSlider.setColour(juce::Slider::backgroundColourId, APP_COLOR_SURFACE_ALT);
    zoomSlider.setColour(juce::Slider::trackColourId, APP_COLOR_PRIMARY.withAlpha(0.75f));
    zoomSlider.setColour(juce::Slider::thumbColourId, APP_COLOR_PRIMARY);
    progressBar.setColours(theme::palette().accent, juce::Colours::transparentBlack);
}

void ToolbarComponent::colourSchemeChanged()
{
    applyColours();
    refreshLocatorText();
    repaint();
}

ToolbarComponent::~ToolbarComponent() = default;

juce::Rectangle<int> ToolbarComponent::getLogoBounds() const
{
    if (!logoImage.isValid())
        return {};

    const int logoW = logoWidth();
    const int logoH = (logoImage.getHeight() + 1) / 2;
    return {17, (getHeight() - logoH) / 2, logoW, logoH};
}

int ToolbarComponent::logoWidth() const
{
    if (!logoImage.isValid())
        return 0;
    return ((compactLogo ? kLogoMarkPixels : logoImage.getWidth()) + 1) / 2;
}

// Where the left side ends: the logo, the left panel's button, the
// transport (as resized() lays them out).
int ToolbarComponent::leftSideRight() const { return leftSideRight(metronomeFolded); }

int ToolbarComponent::leftSideRight(bool withoutMetronome) const
{
    constexpr int transportSlotSize = 30, transportPad = 9, transportSlotStride = 28;
    const int numTransport = 4 + (recordButton.isVisible() ? 1 : 0) +
                             (metronomeShown && !withoutMetronome ? 1 : 0);
    const int transportW = transportSlotSize + (numTransport - 1) * transportSlotStride + transportPad * 2 + 6;
    const int leftGroupW = leftPanelAvailable ? (transportSlotSize + transportPad * 2 + 6 - 15) + 6 : 0;
    return 17 + logoWidth() + 19 + leftGroupW + transportW;
}

int ToolbarComponent::minimumWidth() const
{
    // The narrowest stage: the logo's mark, the note colour's dot, the tools
    // between the sides. What is right of the tools keeps its distance from
    // the toolbar's right edge whatever the width.
    constexpr int toolsWidth = kEditToolGroupWidth;
    // (The metronome's button is in the "more" menu then.)
    const int markLeftEnd = 17 + (logoImage.isValid() ? (kLogoMarkPixels + 1) / 2 : 0)
                            + (leftSideRight(true) - 17 - logoWidth());
    // The last stage: no note colour, the key narrowed, the buttons folded.
    const int keyFromRight = getWidth() - layOutRightSide(true, true).key.getX();
    return markLeftEnd + kToolsGap + toolsWidth + kToolsGap + keyFromRight;
}

ToolbarComponent::RightSide ToolbarComponent::layOutRightSide(bool folded, bool compactKey) const
{
    // As resized() measures the toolbar.
    const auto bounds = getLocalBounds().reduced(12, 0);
    const int contentH = bounds.getHeight() - 2;
    const int capsuleH = contentH - 10;
    const int capsuleY = 1 + (contentH - capsuleH) / 2;
    constexpr int size = 30; // a button's
    const int y = capsuleY + (capsuleH - size) / 2;
    const auto slot = [&](juce::Rectangle<int>& section, int shift)
    {
        const auto area = section.removeFromRight(size + 2);
        return juce::Rectangle<int>(area.getRight() - size - shift, y, size, size);
    };

    RightSide side;
    auto section = bounds.withLeft(bounds.getRight() - 250);
    // The side panel's button, rightmost.
    const auto parametersArea = section.removeFromRight(size + 6);
    side.parameters = {parametersArea.getRight() - size, y, size, size};
    // Everything left of it sits 5 px further right.
    section.setRight(section.getRight() + 5);
    // Clip / Track (ARA only), next to it.
    if (trackViewAvailable)
        side.trackView = slot(section, 0);
    int keyRight = 0;
    if (folded)
    {
        side.more = slot(section, 4);
        keyRight = side.more.getX();
    }
    else
    {
        side.redo = slot(section, 0);
        side.undo = slot(section, 0);
        side.audition = slot(section, 4);
        side.quantize = slot(section, 8);
        keyRight = side.quantize.getX();
    }
    const int preferred = scaleSelectionButton.getPreferredWidth();
    const int keyWidth = compactKey ? std::min(preferred, kCompactKeyWidth) : preferred;
    constexpr int keyGap = 11;
    side.key = {keyRight - keyGap - keyWidth, capsuleY + (capsuleH - 26) / 2, keyWidth, 26};
    return side;
}

juce::PopupMenu ToolbarComponent::moreMenu()
{
    // The folded buttons, in their order on the toolbar; each does what its
    // button does.
    juce::PopupMenu menu;
    menu.setLookAndFeel(&pitchPopupMenu::getLookAndFeel());
    // The metronome's, folded with them (the user, 2026-12-05: the window's
    // minimum stays 640).
    if (metronomeShown && metronomeFolded)
    {
        juce::PopupMenu::Item metronome(TR("command.metronome"));
        metronome.setTicked(metronomeButton.getToggleState());
        metronome.setAction([this]
        {
            const bool on = !metronomeButton.getToggleState();
            metronomeButton.setToggleState(on, juce::dontSendNotification);
            if (onToggleMetronome)
                onToggleMetronome(on);
        });
        menu.addItem(metronome);
        menu.addSeparator();
    }
    juce::PopupMenu::Item quantize(TR("tooltip.quantize_macro"));
    quantize.setEnabled(quantizeButton.isEnabled());
    quantize.setAction([this] { if (onCorrectPitchCenter) onCorrectPitchCenter(); });
    menu.addItem(quantize);
    juce::PopupMenu::Item audition(TR("tooltip.live_audition"));
    audition.setTicked(auditionButton.getToggleState());
    audition.setAction([this]
    {
        const bool on = !auditionButton.getToggleState();
        auditionButton.setToggleState(on, juce::dontSendNotification);
        if (onToggleAudition)
            onToggleAudition(on);
    });
    menu.addItem(audition);
    menu.addSeparator();
    juce::PopupMenu::Item undo(undoButton.getTooltip());
    undo.setEnabled(undoButton.isEnabled());
    undo.setAction([this] { if (onUndo) onUndo(); });
    menu.addItem(undo);
    juce::PopupMenu::Item redo(redoButton.getTooltip());
    redo.setEnabled(redoButton.isEnabled());
    redo.setAction([this] { if (onRedo) onRedo(); });
    menu.addItem(redo);
    return menu;
}

juce::String ToolbarComponent::getTooltip()
{
    if (!getLogoBounds().contains(getMouseXYRelative()))
        return {};

#if defined(JUCE_APPLICATION_VERSION_STRING)
    const juce::String version = JUCE_APPLICATION_VERSION_STRING;
#elif defined(JucePlugin_VersionString)
    const juce::String version = JucePlugin_VersionString;
#elif defined(PITCHNET_VERSION_STRING)
    const juce::String version = PITCHNET_VERSION_STRING;
#else
    const juce::String version = "0.8.1";
#endif
    return "PitchNet v" + version;
}

void ToolbarComponent::paint(juce::Graphics &g)
{
    auto bounds = getLocalBounds().toFloat();

    // Flat surface background
    g.setColour(theme::palette().toolbar);
    g.fillRect(bounds);

    if (logoImage.isValid())
    {
        const auto logo = getLogoBounds();
        g.drawImage(theme::picture(logoImage), logo.getX(), logo.getY(),
                    logo.getWidth(), logo.getHeight(),
                    0, 0, compactLogo ? kLogoMarkPixels : logoImage.getWidth(), logoImage.getHeight());
    }

    // Left-panel group background
    if (!leftPanelCapsuleBounds.isEmpty())
    {
        g.setColour(theme::palette().capsule);
        g.fillRoundedRectangle(leftPanelCapsuleBounds.toFloat(), 8.0f);
    }

    // Transport capsule background
    if (!transportCapsuleBounds.isEmpty())
    {
        auto capsule = transportCapsuleBounds.toFloat();
        g.setColour(theme::palette().capsule);
        g.fillRoundedRectangle(capsule, 8.0f);
    }

    // Edit tools form their own capsule, matching the transport group.
    if (!toolContainerBounds.isEmpty())
    {
        g.setColour(theme::palette().capsule);
        g.fillRoundedRectangle(toolContainerBounds.toFloat(), 8.0f);
    }

    ToggleButton::paintGlows(g, *this);
}

void ToolbarComponent::resized()
{
    auto bounds = getLocalBounds().reduced(12, 0);
    const auto fullToolbarBounds = bounds;
    const int contentH = bounds.getHeight() - 2; // leave 1px top/bottom margin + 1px for separator
    const int yOffset = 1;

    // The right side (the panel's button, the key, the buttons between) is
    // laid out at each stage of folding below.
    const auto applyRightSide = [this](bool folded, bool compactKey)
    {
        rightFolded = folded;
        const auto side = layOutRightSide(folded, compactKey);
        parametersButton.setBounds(side.parameters);
        if (trackViewAvailable)
            trackViewButton.setBounds(side.trackView);
        redoButton.setBounds(side.redo);
        undoButton.setBounds(side.undo);
        auditionButton.setBounds(side.audition);
        quantizeButton.setBounds(side.quantize);
        for (juce::Component* button : {static_cast<juce::Component*>(&redoButton), static_cast<juce::Component*>(&undoButton),
                                        static_cast<juce::Component*>(&auditionButton), static_cast<juce::Component*>(&quantizeButton)})
            button->setVisible(!folded);
        moreButton.setBounds(side.more);
        moreButton.setVisible(folded);
        scaleSelectionButton.setBounds(side.key);
    };
    const auto placeNoteColour = [this](bool compact, bool hidden)
    {
        noteColourButton.setCompact(compact);
        noteColourFolded = hidden;
        noteColourButton.setVisible(noteColourShown && !hidden);
        if (!noteColourShown || hidden)
            return;
        const int noteColourWidth = noteColourButton.getPreferredWidth();
        noteColourButton.setBounds(scaleSelectionButton.getX() - 8 - noteColourWidth, scaleSelectionButton.getY(),
                                   noteColourWidth, 26);
    };

    // The edit tools in the toolbar's centre. A narrow window (the user,
    // 2026-12-02: it could not be made smaller; then: down to about half the
    // screen) folds in stages, keeping the most it can: the tools between
    // the two sides instead of at the centre; then the note colour as its
    // dot; then the logo as its mark; then the note colour gone (the View
    // menu has it) and the key's button narrowed (its name whole in the
    // tooltip); then the quantize, audition, undo and redo buttons in the
    // "more" button's menu.
    const int editToolGap = kEditToolGap;
    const int editToolPad = kEditToolPad;
    const int editToolSlotSize = kEditToolSlot;
    const int editToolGroupHeight = 38;
    const int editToolGroupWidth = kEditToolGroupWidth;
    const int centredToolsX = fullToolbarBounds.getCentreX()
                              - editToolGroupWidth / 2;
    int editToolGroupX = centredToolsX;
    for (int stage = 0; stage < 5; ++stage)
    {
        applyRightSide(stage >= 4, stage >= 3);
        metronomeFolded = stage >= 4;
        placeNoteColour(stage >= 1, stage >= 3);
        compactLogo = stage >= 2;
        const int leftEnd = leftSideRight() + kToolsGap;
        const int rightStart = freeRight() - kToolsGap;
        if (centredToolsX >= leftEnd && centredToolsX + editToolGroupWidth <= rightStart)
        {
            editToolGroupX = centredToolsX;
            break;
        }
        if (rightStart - leftEnd >= editToolGroupWidth)
        {
            editToolGroupX = leftEnd + (rightStart - leftEnd - editToolGroupWidth) / 2;
            break;
        }
        editToolGroupX = leftEnd; // narrower than minimumWidth()
    }
    const int logoRight = 17 + logoWidth();
    const int editToolGroupY = yOffset + (contentH - editToolGroupHeight) / 2;
    toolContainerBounds = {editToolGroupX, editToolGroupY,
                           editToolGroupWidth, editToolGroupHeight};
    int editToolX = toolContainerBounds.getX() + editToolPad;

    selectModeButton.setVisible(true);
    selectModeButton.setBounds(editToolX,
                               toolContainerBounds.getCentreY() - editToolSlotSize / 2,
                               editToolSlotSize, editToolSlotSize);
    editToolX += editToolSlotSize + editToolGap;
    splitModeButton.setVisible(true);
    splitModeButton.setBounds(editToolX,
                              toolContainerBounds.getCentreY() - editToolSlotSize / 2,
                              editToolSlotSize, editToolSlotSize);
    editToolX += editToolSlotSize + editToolGap;
    pitchShaperModeButton.setVisible(true);
    pitchShaperModeButton.setBounds(editToolX,
                               toolContainerBounds.getCentreY() - editToolSlotSize / 2,
                               editToolSlotSize, editToolSlotSize);
    editToolX += editToolSlotSize + editToolGap;
    warpModeButton.setVisible(true);
    warpModeButton.setBounds(editToolX,
                             toolContainerBounds.getCentreY() - editToolSlotSize / 2,
                             editToolSlotSize, editToolSlotSize);
    editToolX += editToolSlotSize + kSnapGap;
    snapButton.setBounds(editToolX,
                         toolContainerBounds.getCentreY() - editToolSlotSize / 2,
                         editToolSlotSize, editToolSlotSize);

    // Hide the remaining controls that have been removed from the toolbar.
    zoomLabel.setVisible(false);
    zoomSlider.setVisible(false);
    timeCapsuleBounds = {};

    playButton.setVisible(true);
    stopButton.setVisible(true);
    loopButton.setVisible(true);
    followButton.setVisible(true);

    // Keep transport beside the logo. In plugin mode these buttons request
    // host transport changes through MainComponent.
    const int transportSlotSize = 30;
    const int transportPad = 9;
    const int transportSlotStride = 28;
    const bool metronomeOnBar = metronomeShown && !metronomeFolded;
    const int numTransport = 4 + (recordButton.isVisible() ? 1 : 0) + (metronomeOnBar ? 1 : 0);
    const int capsuleW = transportSlotSize
                         + (numTransport - 1) * transportSlotStride
                         + transportPad * 2 + 6;
    const int transportCapsuleH = 38;
    const int transportCapsuleY = yOffset + (contentH - transportCapsuleH) / 2;

    // Left-panel group (ARA only): its own capsule between the logo and the
    // transport. When hidden it takes no space and the transport sits beside
    // the logo.
    const int firstGroupX = logoRight + 19;
    int capsuleX = firstGroupX;
    if (leftPanelAvailable)
    {
        constexpr int groupGap = 6;
        const int leftGroupW = transportSlotSize + transportPad * 2 + 6 - 15;
        leftPanelCapsuleBounds = {firstGroupX, transportCapsuleY,
                                  leftGroupW, transportCapsuleH};
        leftPanelButton.setBounds(leftPanelCapsuleBounds.getCentreX() - transportSlotSize / 2,
                                  leftPanelCapsuleBounds.getCentreY() - transportSlotSize / 2,
                                  transportSlotSize, transportSlotSize);
        capsuleX = leftPanelCapsuleBounds.getRight() + groupGap;
    }
    else
    {
        leftPanelCapsuleBounds = {};
    }
    transportCapsuleBounds = juce::Rectangle<int>(capsuleX, transportCapsuleY, capsuleW, transportCapsuleH);
    if (showingProgress)
        progressBar.setBounds(toolContainerBounds.getX(),
                              toolContainerBounds.getBottom() - 2,
                              toolContainerBounds.getWidth(), 2);

    auto setButtonInSlot = [&](juce::Button &button, int slotX)
    {
        const int buttonW = button.getWidth() > 0 ? button.getWidth() : transportSlotSize;
        const int buttonH = button.getHeight() > 0 ? button.getHeight() : transportSlotSize;
        button.setBounds(slotX + (transportSlotSize - buttonW) / 2,
                         transportCapsuleY + (transportCapsuleH - buttonH) / 2,
                         buttonW, buttonH);
    };

    int slotX = capsuleX + transportPad;
    if (recordButton.isVisible()) {
        setButtonInSlot(recordButton, slotX);
        slotX += transportSlotStride;
    }
    setButtonInSlot(stopButton, slotX);
    slotX += transportSlotStride;
    setButtonInSlot(playButton, slotX);
    slotX += transportSlotStride;
    setButtonInSlot(loopButton, slotX);
    slotX += transportSlotStride;
    metronomeButton.setVisible(metronomeOnBar);
    if (metronomeOnBar)
    {
        setButtonInSlot(metronomeButton, slotX);
        slotX += transportSlotStride;
    }
    setButtonInSlot(followButton, slotX);
    followButton.setBounds(followButton.getBounds().translated(5, 0));

    // The playhead's time (the cursor's in plugin mode), to the millisecond,
    // in the gap between the transport and the edit tools.
    {
        const int left = transportCapsuleBounds.getRight() + 14;
        const int right = toolContainerBounds.getX() - 10;
        // Room for hh:mm:ss.mmm whole, or not shown.
        const int needed = static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(
                               timeLabel.getFont(), "00:00:00.000"))) + 10;
        const int width = std::min(needed + 12, right - left);
        timeLabel.setVisible(width >= needed);
        timeLabel.setBounds(left, transportCapsuleY, std::max(0, width),
                            transportCapsuleH);
    }

    // The locators right of the edit tools, one over the other; the file
    // name after them.
    int afterLocators = toolContainerBounds.getRight() + 14;
    {
        constexpr int tagWidth = 12;
        const int locatorWidth = tagWidth + 8 + static_cast<int>(std::ceil(
            juce::GlyphArrangement::getStringWidth(leftLocatorLabel.getFont(), "00:00:00.000")));
        const int locatorLeft = afterLocators;
        const bool locatorsFit = locatorsShown && locatorLeft + locatorWidth <= freeRight() - 12;
        const int half = transportCapsuleH / 2;
        for (const bool rightOne : {false, true})
        {
            auto &tag = rightOne ? rightLocatorTag : leftLocatorTag;
            auto &label = rightOne ? rightLocatorLabel : leftLocatorLabel;
            const int y = transportCapsuleY + (rightOne ? half : 0);
            tag.setVisible(locatorsFit);
            label.setVisible(locatorsFit);
            tag.setBounds(locatorLeft, y, tagWidth, half);
            label.setBounds(locatorLeft + tagWidth, y, locatorWidth - tagWidth, half);
        }
        if (locatorsFit)
            afterLocators += locatorWidth + 10;
    }

    // The open project's file name, between the edit tools and the scale.
    {
        const int left = afterLocators;
        const int right = freeRight() - 12;
        const int width = std::max(0, right - left);
        const bool showName = documentFile != juce::File{} && width >= 60;
        const bool showSource = showName && sourceFile != juce::File{};
        // With a recording to name, the project's name moves to the upper
        // half and the recording's path takes the lower.
        const int nameH = showSource ? transportCapsuleH / 2 + 2 : transportCapsuleH;
        documentLabel.setBounds(left, transportCapsuleY, width, nameH);
        documentLabel.setVisible(showName);
        sourceLabel.setBounds(left, transportCapsuleY + nameH - 3, width,
                              transportCapsuleH - nameH + 3);
        sourceLabel.setVisible(showSource);
        if (showSource)
        {
            // The whole path if it fits; else "…" and as many of its last
            // folders as do, the file's name always among them.
            const auto font = sourceLabel.getFont();
            const float room = static_cast<float>(
                sourceLabel.getBorderSize().subtractedFrom(sourceLabel.getLocalBounds()).getWidth());
            juce::String shown = sourceFile.getFullPathName();
            const auto separator = juce::File::getSeparatorString();
            while (juce::GlyphArrangement::getStringWidth(font, shown) > room)
            {
                const auto rest = shown.startsWith(juce::String::fromUTF8("\xe2\x80\xa6"))
                                      ? shown.substring(1 + separator.length())
                                      : shown.substring(separator.length());
                const int next = rest.indexOf(separator);
                if (next < 0)
                    break; // only the name is left: the label elides it
                shown = juce::String::fromUTF8("\xe2\x80\xa6") + rest.substring(next);
            }
            sourceLabel.setText(shown, juce::dontSendNotification);
        }
    }
}

void ToolbarComponent::refreshLocalisedText()
{
    timeLabel.setTooltip(TR("tooltip.playhead_time"));
    selectModeButton.setTooltip(TR("tooltip.select_tool"));
    splitModeButton.setTooltip(TR("tooltip.split_tool"));
    pitchShaperModeButton.setTooltip(TR("tooltip.pitch_shaper_tool"));
    warpModeButton.setTooltip(TR("tooltip.warp_tool"));
    snapButton.setTooltip(TR("tooltip.snap"));
    moreButton.setTooltip(TR("tooltip.more_buttons"));
    followButton.setTooltip(TR("tooltip.auto_scroll"));
    quantizeButton.setTooltip(TR("tooltip.quantize_macro"));
    auditionButton.setTooltip(TR("tooltip.live_audition"));
    recordButton.setTooltip(TR("tooltip.capture"));
    playButton.setTooltip(TR("toolbar.play"));
    stopButton.setTooltip(TR("toolbar.stop"));
    loopButton.setTooltip(TR("toolbar.loop"));
    metronomeButton.setTooltip(TR("tooltip.metronome"));
    parametersButton.setTooltip(TR("panel.parameters"));
    leftPanelButton.setTooltip(TR("panel.tracks"));
    refreshTrackViewTooltip();
#if JUCE_MAC
    undoButton.setTooltip(TR("command.undo") + " (\u2318Z)");
    redoButton.setTooltip(TR("command.redo") + " (\u21e7\u2318Z)");
#else
    undoButton.setTooltip(TR("command.undo") + " (Ctrl+Z)");
    redoButton.setTooltip(TR("command.redo") + " (Ctrl+Y)");
#endif

    zoomLabel.setText(TR("toolbar.zoom"), juce::dontSendNotification);
}

void ToolbarComponent::buttonClicked(juce::Button *button)
{
    if (button == &recordButton)
    {
        if (onToggleRecord)
            onToggleRecord(recordButton.getToggleState());
    }
    else if (button == &playButton)
    {
        if (isPlaying)
        {
            if (onPause)
                onPause();
        }
        else
        {
            if (onPlay)
                onPlay();
        }
    }
    else if (button == &stopButton && onStop)
        onStop();
    else if (button == &loopButton)
    {
        loopEnabled = !loopEnabled;
        loopButton.setToggleState(loopEnabled, juce::dontSendNotification);
        if (onLoopButtonState)
            onLoopButtonState(loopEnabled);
        if (onToggleLoop)
            onToggleLoop(loopEnabled);
    }
    else if (button == &metronomeButton)
    {
        if (onToggleMetronome)
            onToggleMetronome(metronomeButton.getToggleState());
    }
    else if (button == &selectModeButton)
    {
        setEditMode(EditMode::Select);
        if (onEditModeChanged)
            onEditModeChanged(EditMode::Select);
    }
    else if (button == &splitModeButton)
    {
        setEditMode(EditMode::Split);
        if (onEditModeChanged)
            onEditModeChanged(EditMode::Split);
    }
    else if (button == &pitchShaperModeButton)
    {
        setEditMode(EditMode::PitchShaper);
        if (onEditModeChanged)
            onEditModeChanged(EditMode::PitchShaper);
    }
    else if (button == &warpModeButton)
    {
        setEditMode(EditMode::Warp);
        if (onEditModeChanged)
            onEditModeChanged(EditMode::Warp);
    }
    else if (button == &snapButton)
    {
        if (onSnapChanged)
            onSnapChanged(snapButton.getToggleState());
    }
    else if (button == &followButton)
    {
        followPlayback = followButton.getToggleState();
        if (onFollowPlaybackChanged)
            onFollowPlaybackChanged(followPlayback);
    }
    else if (button == &auditionButton)
    {
        if (onToggleAudition)
            onToggleAudition(auditionButton.getToggleState());
    }
    else if (button == &quantizeButton)
    {
        if (onCorrectPitchCenter)
            onCorrectPitchCenter();
    }
    else if (button == &undoButton && onUndo)
        onUndo();
    else if (button == &redoButton && onRedo)
        onRedo();
    else if (button == &parametersButton)
    {
        parametersVisible = parametersButton.getToggleState();
        if (onToggleParameters)
            onToggleParameters(parametersVisible);
    }
    else if (button == &leftPanelButton)
    {
        if (onToggleLeftPanel)
            onToggleLeftPanel(leftPanelButton.getToggleState());
    }
    else if (button == &trackViewButton)
    {
        refreshTrackViewTooltip();
        if (onTrackViewModeChanged)
            onTrackViewModeChanged(trackViewButton.getToggleState());
    }
}

void ToolbarComponent::sliderValueChanged(juce::Slider *slider)
{
    if (slider == &zoomSlider && onZoomChanged)
        onZoomChanged(static_cast<float>(slider->getValue()));
}

void ToolbarComponent::setPlaying(bool playing)
{
    isPlaying = playing;
    playButton.setToggleState(playing, juce::dontSendNotification);
}

void ToolbarComponent::setTransportEnabled(bool enabled)
{
    transportEnabled = enabled;

    // Capture is driven by the plugin itself, so it only follows `enabled`.
    recordButton.setEnabled(enabled);

    // Play / stop / cycle command the host transport. Without a host link
    // (non-ARA plugin mode) they cannot do anything, so keep them disabled.
    const bool hostControls = enabled && hostTransportAvailable;
    stopButton.setEnabled(hostControls);
    playButton.setEnabled(hostControls);
    loopButton.setEnabled(hostControls);
}

void ToolbarComponent::setHostTransportAvailable(bool available)
{
    if (hostTransportAvailable == available)
        return;

    hostTransportAvailable = available;

    if (!available)
    {
        isPlaying = false;
        playButton.setToggleState(false, juce::dontSendNotification);
    }

    setTransportEnabled(transportEnabled);
    repaint();
}

void ToolbarComponent::setToolGroupEnabled(bool enabled)
{
    selectModeButton.setEnabled(enabled);
    splitModeButton.setEnabled(enabled);
    pitchShaperModeButton.setEnabled(enabled);
    warpModeButton.setEnabled(enabled);
}

void ToolbarComponent::setProject(Project* project)
{
    if (!pluginMode && project != nullptr)
        project->setUseProjectKey(true);
    // Bind the new project first: setProjectKeyScope() redraws the label
    // from the bound project, and when a project replaces another the old
    // one has already been deleted.
    scaleSelectionButton.setProject(project);
    scaleSelectionButton.setProjectKeyScope(!pluginMode || trackViewButton.getToggleState());
}

void ToolbarComponent::setCurrentTime(double time)
{
    currentTime = time;
    if (pluginMode)
        updateTimeDisplay();
}

void ToolbarComponent::setPlayheadTime(double time)
{
    playheadTime = time;
    updateTimeDisplay();
}

void ToolbarComponent::setTotalTime(double time)
{
    totalTime = time;
    updateTimeDisplay();
}

void ToolbarComponent::setEditMode(EditMode mode)
{
    currentEditModeInt = static_cast<int>(mode);
    selectModeButton.setToggleState(mode == EditMode::Select,
                                    juce::dontSendNotification);
    splitModeButton.setToggleState(mode == EditMode::Split,
                                   juce::dontSendNotification);
    pitchShaperModeButton.setToggleState(mode == EditMode::PitchShaper,
                                    juce::dontSendNotification);
    warpModeButton.setToggleState(mode == EditMode::Warp,
                                  juce::dontSendNotification);
    resized();
}

void ToolbarComponent::setZoom(float pixelsPerSecond)
{
    // Update slider without triggering callback
    zoomSlider.setValue(pixelsPerSecond, juce::dontSendNotification);
}

void ToolbarComponent::setLoopEnabled(bool enabled)
{
    loopEnabled = enabled;
    loopButton.setToggleState(loopEnabled, juce::dontSendNotification);
    if (onLoopButtonState)
        onLoopButtonState(loopEnabled);
}

void ToolbarComponent::setAuditionEnabled(bool enabled)
{
    auditionButton.setToggleState(enabled, juce::dontSendNotification);
}

void ToolbarComponent::setFollowPlayback(bool follow)
{
    followPlayback = follow;
    followButton.setToggleState(follow, juce::dontSendNotification);
}

void ToolbarComponent::setParametersVisible(bool visible)
{
    parametersVisible = visible;
    parametersButton.setToggleState(parametersVisible, juce::dontSendNotification);
}

void ToolbarComponent::setLeftPanelAvailable(bool available)
{
    if (leftPanelAvailable == available)
        return;
    leftPanelAvailable = available;
    leftPanelButton.setVisible(available);
    resized();
    repaint();
}

void ToolbarComponent::setLeftPanelVisible(bool visible)
{
    leftPanelButton.setToggleState(visible, juce::dontSendNotification);
}

void ToolbarComponent::setTrackViewAvailable(bool available)
{
    if (trackViewAvailable == available)
        return;
    trackViewAvailable = available;
    trackViewButton.setVisible(available);
    resized();
}

void ToolbarComponent::setTrackViewMode(bool track)
{
    scaleSelectionButton.setProjectKeyScope(!pluginMode || track);
    trackViewButton.setToggleState(track, juce::dontSendNotification);
    refreshTrackViewTooltip();
}

void ToolbarComponent::refreshTrackViewTooltip()
{
    trackViewButton.setTooltip(TR(trackViewButton.getToggleState()
                                      ? "tooltip.region_view_track"
                                      : "tooltip.region_view_clip"));
}

void ToolbarComponent::setUndoRedoEnabled(bool undoEnabled, bool redoEnabled)
{
    undoButton.setEnabled(undoEnabled);
    redoButton.setEnabled(redoEnabled);
}

void ToolbarComponent::showProgress(const juce::String &message)
{
    juce::ignoreUnused(message);
    ++progressShown;
    showingProgress = true;
    progressHiding = false;
    progressLabel.setVisible(false);
    progressBar.setValue(-1.0); // unknown until setProgress says
    progressBar.setVisible(true);
    resized();
    repaint();
}

void ToolbarComponent::hideProgress()
{
    // A wait with a known amount ends drawn full, so the bar is seen to
    // reach the end rather than vanish part way.
    // It goes once the full bar was drawn, at the next look (16 ms on): a
    // busy message thread can draw it late, and hiding a fixed time after
    // asking hid it before it was drawn. Or after 1.5 s if it is never drawn
    // (the window hidden). It used to stay up 150 ms after being drawn full,
    // by then the sound long updated (the user, 2026-12-07: "畫滿一格就收").
    if (showingProgress && progressBar.getValue() >= 0.0)
    {
        progressHiding = true;
        progressBar.fill(); // full at the next paint, not eased there (ProgressLine)
        const int shown = progressShown;
        const double asked = juce::Time::getMillisecondCounterHiRes();
        juce::Component::SafePointer<ToolbarComponent> safeThis(this);
        auto check = std::make_shared<std::function<void()>>();
        *check = [safeThis, shown, asked, check]() {
            if (safeThis == nullptr || safeThis->progressShown != shown)
                return;
            const double t = juce::Time::getMillisecondCounterHiRes();
            const double full = safeThis->progressBar.fullShownAt();
            if (full > 0.0 || t - asked >= 1500.0)
            {
                safeThis->hideProgressNow();
                return;
            }
            juce::Timer::callAfterDelay(16, [check]() { (*check)(); });
        };
        juce::Timer::callAfterDelay(16, [check]() { (*check)(); });
        return;
    }
    hideProgressNow();
}

void ToolbarComponent::hideProgressNow()
{
    editclock::finish("bar gone");
    ++progressShown; // a check still waiting to hide it stops
    showingProgress = false;
    progressHiding = false;
    progressLabel.setVisible(false);
    progressBar.setVisible(false);
    resized();
    repaint();
}

void ToolbarComponent::setProgress(float progress)
{
    progressBar.setValue(progress < 0.0f ? -1.0 : static_cast<double>(progress));
}

void ToolbarComponent::beginRenderWait()
{
    // Up already, with room left: the drag asks for one render after the
    // one reporting (it is cancelled and run again, or, done, followed by
    // the drag's own; drags meanwhile all go into that one). What is left of
    // the bar is shared by the two, the reporting render's rest and a whole
    // one, so each goes at the same pace (a render that was done and then
    // ran again left the bar full the whole rerun, 2026-12-07).
    const double aim = progressBar.getAim();
    const bool roomLeft = (1.0 - aim) * progressBar.getWidth() >= 1.0; // a pixel or more
    if (showingProgress && !progressHiding && aim >= 0.0 && roomLeft)
    {
        renderBase = aim;
        renderFrom = renderLastTold;
        renderScale = (1.0 - aim) / (2.0 - renderLastTold);
        return;
    }
    // Down, going, or full (the render reporting has told it is done, or
    // gone there on its glide): this render's wait, from 0.
    showProgress({});
    progressBar.setValue(0.0);
    renderBase = 0.0;
    renderFrom = 0.0;
    renderScale = 1.0;
    renderLastTold = 0.0;
}

void ToolbarComponent::setRenderProgress(RenderFraction fraction)
{
    if (!showingProgress || progressHiding)
        return;
    // Each render only rises: one that tells less than the last began
    // since, and fills what is left of the bar from where it is.
    if (fraction.value < renderLastTold)
    {
        renderBase = progressBar.getAim();
        renderFrom = 0.0;
        renderScale = 1.0 - renderBase;
    }
    renderLastTold = fraction.value;
    const auto within = [this](double v) { return renderBase + (v - renderFrom) * renderScale; };
    progressBar.setTarget(within(fraction.value), within(fraction.glideTo), fraction.glideMs);
}

void ToolbarComponent::endRenderWait()
{
    hideProgress();
}

void ToolbarComponent::setStatusMessage(const juce::String &message)
{
    juce::ignoreUnused(message);
}

int ToolbarComponent::freeRight() const
{
    return noteColourShown && !noteColourFolded ? noteColourButton.getX() : scaleSelectionButton.getX();
}

void ToolbarComponent::setNoteColourShown(bool shown)
{
    if (noteColourShown == shown)
        return;
    noteColourShown = shown;
    resized();
}

void ToolbarComponent::setNoteColour(int mode, juce::Colour trackColour)
{
    noteColourButton.setMode(mode, trackColour);
}

void ToolbarComponent::setLocatorsShown(bool shown)
{
    if (locatorsShown == shown)
        return;
    locatorsShown = shown;
    resized();
}

void ToolbarComponent::setLocators(double leftSeconds, double rightSeconds, bool set)
{
    if (locatorSeconds[0] == leftSeconds && locatorSeconds[1] == rightSeconds && locatorsSet == set)
        return;
    locatorSeconds[0] = leftSeconds;
    locatorSeconds[1] = rightSeconds;
    locatorsSet = set;
    refreshLocatorText();
}

void ToolbarComponent::refreshLocatorText()
{
    for (const bool right : {false, true})
    {
        auto &label = right ? rightLocatorLabel : leftLocatorLabel;
        if (label.isBeingEdited())
            continue; // not over what is being typed
        label.setText(formatTime(locatorSeconds[right ? 1 : 0]), juce::dontSendNotification);
        label.setColour(juce::Label::textColourId,
                        locatorsSet ? APP_COLOR_TEXT_PRIMARY : juce::Colour(APP_COLOR_TEXT_MUTED));
        label.setTooltip(TR(right ? "tooltip.right_locator" : "tooltip.left_locator"));
    }
}

void ToolbarComponent::updateTimeDisplay()
{
    // Don't overwrite a time being typed.
    if (timeLabel.isBeingEdited())
        return;
    timeLabel.setText(formatTime(pluginMode ? currentTime : playheadTime),
                      juce::dontSendNotification);
}

juce::String ToolbarComponent::formatTime(double seconds)
{
    // hh:mm:ss.mmm, as iZotope RX writes a time.
    return juce::String(timecode::format(seconds));
}

void ToolbarComponent::mouseDown(const juce::MouseEvent &e)
{
#if JUCE_MAC
    // Standalone only: the toolbar doubles as the window's drag handle.
    // In plugin mode getTopLevelComponent() is the AudioProcessorEditor itself,
    // which lives inside the host's view - dragging it would move the editor
    // component within that view and leave the UI clipped/offset.
    if (!pluginMode)
    {
        if (auto *window = getTopLevelComponent())
            dragger.startDraggingComponent(window, e.getEventRelativeTo(window));
    }
    else
    {
        juce::ignoreUnused(e);
    }
#else
    juce::ignoreUnused(e);
#endif
}

void ToolbarComponent::mouseDrag(const juce::MouseEvent &e)
{
#if JUCE_MAC
    // See mouseDown(): never drag the top-level component in plugin mode.
    if (!pluginMode)
    {
        if (auto *window = getTopLevelComponent())
            dragger.dragComponent(window, e.getEventRelativeTo(window), nullptr);
    }
    else
    {
        juce::ignoreUnused(e);
    }
#else
    juce::ignoreUnused(e);
#endif
}

void ToolbarComponent::mouseDoubleClick(const juce::MouseEvent &e)
{
    juce::ignoreUnused(e);
}

void ToolbarComponent::setPluginMode(bool isPlugin)
{
    pluginMode = isPlugin;
    scaleSelectionButton.setProjectKeyScope(!pluginMode || trackViewButton.getToggleState());

    playButton.setVisible(true);
    stopButton.setVisible(true);
    loopButton.setVisible(true);

    resized();
}

void ToolbarComponent::setRecordControlVisible(bool visible)
{
    recordButton.setVisible(visible);
    if (!visible)
        recordButton.setToggleState(false, juce::dontSendNotification);
    resized();
    repaint();
}

void ToolbarComponent::setRecordArmed(bool armed)
{
    recordButton.setToggleState(armed, juce::dontSendNotification);
}

void ToolbarComponent::setDocumentName(const juce::File& file)
{
    if (file == documentFile)
        return;
    documentFile = file;
    documentLabel.setText(file.getFileNameWithoutExtension(), juce::dontSendNotification);
    documentLabel.setTooltip(file.getFullPathName());
    resized();
}

void ToolbarComponent::setSourceFile(const juce::File& file)
{
    if (file == sourceFile)
        return;
    sourceFile = file;
    sourceLabel.setTooltip(file.getFullPathName());
    resized();
}

void ToolbarComponent::setMetronomeShown(bool shown)
{
    if (metronomeShown == shown)
        return;
    metronomeShown = shown;
    resized();
    repaint();
}

void ToolbarComponent::setMetronomeOn(bool on)
{
    metronomeButton.setToggleState(on, juce::dontSendNotification);
}

bool ToolbarComponent::isMetronomeOn() const { return metronomeButton.getToggleState(); }
