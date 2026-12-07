#pragma once

#include "../JuceHeader.h"
#include "../Utils/Constants.h"
#include "../Utils/Localization.h"
#include "../Utils/UI/Theme.h"
#include "Buttons.h"
#include "ScaleSelectionControl.h"
#include "NoteColourControl.h"
#include "Components/MetronomeControl.h"
#include "Components/ProgressLine.h"
#include "../Audio/Synthesis/RenderProgress.h"
#include <optional>

// Forward declaration - EditMode is defined in PianoRollComponent.h
enum class EditMode;

// Tool button with hover and active states
class ToolButton : public juce::DrawableButton
{
public:
    ToolButton(const juce::String &name) : juce::DrawableButton(name, juce::DrawableButton::ImageFitted) {}

    void setActive(bool active)
    {
        isActive = active;
        repaint();
    }
    bool getActive() const { return isActive; }

    void paint(juce::Graphics &g) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(2.0f);
        auto corner = 6.0f;

        if (isActive)
        {
            // Solid primary fill with subtle inner brightness
            g.setColour(APP_COLOR_PRIMARY.withAlpha(0.85f));
            g.fillRoundedRectangle(bounds, corner);

            // Soft inner highlight along top edge
            g.setColour(theme::light().withAlpha(static_cast<juce::uint8>(0x18)));
            g.fillRoundedRectangle(bounds.removeFromTop(bounds.getHeight() * 0.45f), corner);
        }
        else if (isMouseOver())
        {
            g.setColour(APP_COLOR_SURFACE_RAISED.brighter(0.06f));
            g.fillRoundedRectangle(bounds, corner);
            g.setColour(APP_COLOR_BORDER.withAlpha(0.5f));
            g.drawRoundedRectangle(bounds, corner, 0.75f);
        }

        juce::DrawableButton::paint(g);
    }

private:
    bool isActive = false;
};

class ToolbarComponent : public juce::Component,
                         public juce::Button::Listener,
                         public juce::Slider::Listener,
                         public juce::TooltipClient,
                         private theme::Listener
{
public:
    ToolbarComponent();
    ~ToolbarComponent() override;

    void paint(juce::Graphics &g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent &e) override;
    void mouseDrag(const juce::MouseEvent &e) override;
    void mouseDoubleClick(const juce::MouseEvent &e) override;

    void buttonClicked(juce::Button *button) override;

    /** Re-applies every tooltip and caption after a language change. */
    void refreshLocalisedText();
    void sliderValueChanged(juce::Slider *slider) override;

    /** Shows the app version while the mouse is over the logo. */
    juce::String getTooltip() override;

    void setPlaying(bool playing);
    void setTransportEnabled(bool enabled);
    // False when the plugin cannot drive the host transport (non-ARA plugin
    // mode): play / stop / cycle stay disabled, only capture remains usable.
    void setHostTransportAvailable(bool available);
    bool isHostTransportAvailable() const { return hostTransportAvailable; }
    void setToolGroupEnabled(bool enabled);
    void setCurrentTime(double time);
    // The left and right locators beside the time (the standalone; the user,
    // 2026-11-27, as Cubase's transport shows them): each double-clicked to
    // type a time. `set` false: none yet (shown dim).
    void setLocatorsShown(bool shown);
    // How notes are coloured, left of the key (the standalone; the user,
    // 2026-11-28): NoteColourControl. Hidden until shown (the plug-in).
    void setNoteColourShown(bool shown);
    void setNoteColour(int mode, juce::Colour trackColour);
    std::function<void(int mode)> onNoteColourChosen;
    NoteColourControl& noteColourControl() { return noteColourButton; }
    ScaleSelectionControl& scaleControl() { return scaleSelectionButton; }
    void setLocators(double leftSeconds, double rightSeconds, bool set);
    std::function<void(bool right, double seconds)> onLocatorEntered;
    juce::Label& locatorLabel(bool right) { return right ? rightLocatorLabel : leftLocatorLabel; }
    // The open project's file name (tooltip: its full path); empty hides it.
    void setDocumentName(const juce::File& file);
    // The project's recording, its full path on a line under the name (which
    // file the project plays and renders from, after Relink Recording above
    // all). Too long for the space, it loses folders from the front and keeps
    // the file's name; the tooltip always holds all of it. Empty hides it:
    // the plug-in's recording is the host's and has no path.
    void setSourceFile(const juce::File& file);
    // Where playback starts (standalone); shown beside the transport.
    void setPlayheadTime(double time);
    void setTotalTime(double time);
    void setEditMode(EditMode mode);
    // Snap (J): the magnet after the tools; shows the piano roll's state.
    void setSnapOn(bool on) { snapButton.setToggleState(on, juce::dontSendNotification); }
    bool isSnapOn() const { return snapButton.getToggleState(); }
    juce::Rectangle<int> snapButtonBounds() const { return snapButton.getBounds(); }
    void setZoom(float pixelsPerSecond); // Update zoom slider without triggering callback
    void setLoopEnabled(bool enabled);
    // The metronome (the standalone; spec editing-ui.md): its button after
    // the loop's, hidden until shown. A click: onToggleMetronome; a
    // right-click: onMetronomeVolumeRequested with the button's place on
    // the screen.
    void setMetronomeShown(bool shown);
    void setMetronomeOn(bool on);
    bool isMetronomeOn() const;
    bool isMetronomeFolded() const { return metronomeShown && metronomeFolded; }
    std::function<void(bool)> onToggleMetronome;
    std::function<void(juce::Rectangle<int>)> onMetronomeVolumeRequested;
    void setAuditionEnabled(bool enabled);
    void setFollowPlayback(bool follow);
    void setParametersVisible(bool visible);
    void setLeftPanelVisible(bool visible);
    // Left-panel group is ARA only; hidden (and takes no space) otherwise.
    void setLeftPanelAvailable(bool available);
    /** The narrowest the toolbar lays out without anything overlapping (the
     *  logo's mark, the note colour's dot); a window narrower than its own
     *  toolbar's minimum is not allowed (MainComponent). Laid out first. */
    int minimumWidth() const;
    // The last stages of folding: the quantize, audition, undo and redo
    // buttons in the "more" button's menu, the menu as it would open.
    bool areButtonsFolded() const { return rightFolded; }
    juce::PopupMenu moreMenu();
    bool isLogoCompact() const { return compactLogo; }
    juce::Rectangle<int> logoBounds() const { return getLogoBounds(); }
    bool isNoteColourCompact() const { return noteColourButton.isCompact(); }
    void setUndoRedoEnabled(bool undoEnabled, bool redoEnabled);
    void setProject(Project* project);
    // The stretch of the song the playhead is in, for the key shown and
    // edited (ScaleSelectionControl::setStretch).
    void setKeyStretch(int index, int root, ScaleMode mode = ScaleMode::Major)
    {
        scaleSelectionButton.setStretch(index, root, mode);
    }
    std::function<void(int stretch, int root)> onStretchRootChosen;
    std::function<void(int stretch, ScaleMode mode)> onStretchModeChosen;
    bool isFollowPlayback() const { return followPlayback; }
    bool isLoopEnabled() const { return loopEnabled; }

    // Plugin mode
    void setPluginMode(bool isPlugin);
    void setRecordControlVisible(bool visible);
    void setRecordArmed(bool armed);

    // Progress bar control
    void showProgress(const juce::String &message);
    void hideProgress();
    void hideProgressNow();
    void setProgress(float progress); // 0.0 to 1.0, or -1 for indeterminate
    /** A render's wait: the bar from 0, or, while another render's bar is
     *  still up, on from where it is (it never goes back while it is up),
     *  what is left of it shared by the running render's rest and one
     *  render after it. */
    void beginRenderWait();
    /** How far the render has come (RenderProgress.h), within this wait. */
    void setRenderProgress(RenderFraction fraction);
    /** Rendering is over: the bar is drawn full, then goes. Whether it is
     *  over is the caller's to say (MainComponent::endRenderWaitWhenIdle). */
    void endRenderWait();
    float getProgress() const { return static_cast<float>(progressBar.getValue()); }
    bool isShowingProgress() const { return showingProgress; }

    void setStatusMessage(const juce::String &message);

    std::function<void()> onPlay;
    // A time typed into the time field, in seconds.
    std::function<void(double)> onTimeEntered;
    std::function<void()> onPause;
    std::function<void()> onStop;
    std::function<void(float)> onZoomChanged;
    std::function<void(EditMode)> onEditModeChanged;
    std::function<void(bool)> onSnapChanged;
    std::function<void(bool)> onToggleLoop;
    // Whenever the loop button's shown state changes, by click or from code.
    std::function<void(bool)> onLoopButtonState;
    std::function<void()> onUndo;
    std::function<void()> onRedo;
    std::function<void(bool)> onToggleRecord;
    std::function<void(bool)> onToggleAudition;
    std::function<void(bool)> onFollowPlaybackChanged;
    std::function<void()> onCorrectPitchCenter;
    std::function<void(int)> onScaleRootChanged;
    std::function<void(ScaleMode)> onScaleModeChanged;
    std::function<void(std::optional<int>)> onScaleRootPreviewChanged;
    std::function<void(std::optional<ScaleMode>)> onScaleModePreviewChanged;

    std::function<void(bool)> onToggleParameters; // Called with new visibility state
    std::function<void(bool)> onToggleLeftPanel;  // Called with new left-panel visibility
    // Clip / Track view toggle (ARA only). Hidden until made available.
    void setTrackViewAvailable(bool available);
    void setTrackViewMode(bool track);
    std::function<void(bool)> onTrackViewModeChanged; // true = Track mode
    // Note: Removed onRender - Melodyne-style: edits automatically trigger real-time processing

private:
    // The labels' and slider's colours, in the scheme in force (again after a change).
    void applyColours();
    void colourSchemeChanged() override;
    void updateTimeDisplay();
    juce::String formatTime(double seconds);

    ToggleButton recordButton;
    ToggleButton playButton;
    Button stopButton;
    ToggleButton loopButton;
    MetronomeButton metronomeButton;
    bool metronomeShown = false;
    bool metronomeFolded = false; // in the "more" menu (the last stage of folding)
    juce::Image logoImage;
    juce::Rectangle<int> getLogoBounds() const;

    bool pluginMode = false;
    bool hostTransportAvailable = true;
    bool transportEnabled = false;
    // Note: Removed renderButton - Melodyne-style: automatic real-time processing

    // Edit mode buttons
    ToggleButton selectModeButton;
    ToggleButton splitModeButton;
    ToggleButton pitchShaperModeButton;
    ToggleButton warpModeButton;
    ToggleButton snapButton;
    ToggleButton followButton;
    ScaleSelectionControl scaleSelectionButton;
    NoteColourControl noteColourButton;
    bool noteColourShown = false;
    int freeRight() const; // where what is left of the key (and the note colour) must end
    struct RightSide
    {
        juce::Rectangle<int> parameters, trackView, redo, undo, audition, quantize, more, key;
    };
    // The right side at a stage of folding: `folded`, the four buttons in
    // the "more" menu; `compactKey`, the key's button no wider than
    // kCompactKeyWidth.
    RightSide layOutRightSide(bool folded, bool compactKey) const;
    static constexpr int kCompactKeyWidth = 92;
    bool rightFolded = false;
    bool noteColourFolded = false; // gone at the narrowest stages
    Button moreButton;
    int logoWidth() const;
    int leftSideRight() const;
    int leftSideRight(bool withoutMetronome) const;
    bool compactLogo = false; // the logo's mark alone (a narrow window)
    static constexpr int kLogoMarkPixels = 38; // logo.png's mark, before "PitchNet" (at 2x)
    static constexpr int kToolsGap = 12;
    Button quantizeButton;
    ToggleButton auditionButton;
    Button undoButton;
    Button redoButton;
    ToggleButton parametersButton;
    ToggleButton leftPanelButton; // sits in its own group between logo and transport
    bool leftPanelAvailable = false;
    ToggleButton trackViewButton;
    bool trackViewAvailable = false;
    void refreshTrackViewTooltip();
    juce::Rectangle<int> toolContainerBounds;    // For drawing container background
    juce::Rectangle<int> transportCapsuleBounds; // For drawing transport capsule background
    juce::Rectangle<int> leftPanelCapsuleBounds; // For drawing the left-panel group background
    juce::Rectangle<int> timeCapsuleBounds;      // For drawing centered time capsule

    juce::Label timeLabel;
    juce::Label leftLocatorTag, rightLocatorTag, leftLocatorLabel, rightLocatorLabel;
    bool locatorsShown = false;
    double locatorSeconds[2] = {0.0, 0.0};
    bool locatorsSet = false;
    void refreshLocatorText();
    juce::Label documentLabel;
    juce::File documentFile;
    juce::Label sourceLabel;
    juce::File sourceFile;

    juce::Slider zoomSlider;
    juce::Label zoomLabel;

    // Progress components
    ProgressLine progressBar;
    // Each showProgress; a hide waiting to happen is dropped if another
    // came since.
    int progressShown = 0;
    // A render's fraction v is drawn at renderBase + (v - renderFrom) * renderScale.
    double renderBase = 0.0;  // where the bar was when this mapping began
    double renderFrom = 0.0;  // the fraction the render had told then
    double renderScale = 1.0; // the bar per fraction
    double renderLastTold = 0.0; // the last fraction a render told (each render's only rise)
    bool progressHiding = false; // drawn full, about to go
    juce::Label progressLabel;
    bool showingProgress = false;

    bool parametersVisible = false;

    double currentTime = 0.0;
    double playheadTime = 0.0;
    double totalTime = 0.0;
    bool isPlaying = false;
    bool followPlayback = true;
    bool loopEnabled = false;
    int currentEditModeInt = 0;

#if JUCE_MAC
    juce::ComponentDragger dragger;
#endif

    // Declared last so it is torn down before the widgets it refreshes.
    LocalisationWatcher languageWatcher{[this]
                                        {
                                            refreshLocalisedText();
                                            resized();
                                            repaint();
                                        }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ToolbarComponent)
};
