#pragma once

#include "../JuceHeader.h"
#include "../Audio/SynthesisEngineType.h"
#include "../Audio/IO/MidiReference.h"
#include "../Models/Note.h"
#include "../Models/Project.h"
#include "../Undo/UndoActions.h"
#include "../Utils/Localization.h"
#include "../Utils/UI/Theme.h"
#include "IMainView.h"
#include "StyledComponents.h"
#include "Sliders.h"
#include "Components/MidiDragButton.h"
#include "Components/UiScaleChoice.h"
#include "PianoRoll/AdaptiveGrid.h"
#include "Workspace/PanelContent.h"
#include <optional>
#include <vector>

class ParameterPanel : public juce::Component,
                       public juce::Button::Listener,
                       public PanelContent,
                       private theme::Listener
{
public:
    ParameterPanel();
    ~ParameterPanel() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

    void buttonClicked(juce::Button* button) override;

    void setProject(Project* proj);
    void setPluginMode(bool pluginMode);
    /** The adaptive grid's step the canvas shows: the grid button reads
     *  "自適應（1/8）" while the grid is adaptive. */
    void setAdaptiveGridStep(adaptiveGrid::Step step);
    /** The grid button's text (for the tests too). */
    juce::String getGridButtonText() const { return timelineGridButton.getButtonText(); }
    /**
     * The standalone's (the user, 2026-11-28) and the plug-in's (the user,
     * 2026-11-29: the plug-in too; the window turns them on for both): the tempo, the A4 reference and the brightness take no
     * scroll wheel - a wheel over them scrolls the panel instead of changing
     * them by chance - and Cmd+click puts the brightness back to 100 %.
     */
    void setStandaloneControls(bool on);
    juce::Slider& tempoControl() { return timelineTempoSlider; }
    juce::Slider& barOneControl() { return timelineBarOneSlider; }
    juce::Slider& referenceControl() { return referenceSlider; }
    juce::Slider& brightnessControl() { return brightnessSlider; }
    juce::Button& colourSchemeControl() { return colourSchemeButton; } // tests

    /** Re-applies every caption and tooltip after a language change. */
    void refreshLocalisedText();

    void setUiBrightness(double brightnessPercent);
    /** Shows the interface size in use (100, 150 or 200), without a callback. */
    void setUiScale(int percent);
    /** Shows the colour scheme in force, without a callback. */
    void setColourScheme(theme::Scheme scheme);
    void setNoiseVisibility(bool show);
    void setDebugRecording(bool on);
    void setHostTimelineState(double bpm, int numerator, int denominator);
    void setUndoManager(PitchUndoManager* mgr) { juce::ignoreUnused(mgr); }
    void setSelectedNote(Note* note);
    void setSynthesisEngine(SynthesisEngineType type);
    SynthesisEngineType getSynthesisEngine() const { return synthesisEngine; }
    // Disables the AI Resynthesis radio on CPU-only machines.
    void setAiResynthesisAvailable(bool available);

    // ===== Rendering card: inference device =====
    // The row only earns its space when there is a choice to make, so it shows
    // only while AI Resynthesis is the engine and the execution provider
    // exposes more than one device. Pass a list of one - or none - to hide it.
    void setRenderDeviceOptions(const juce::StringArray& deviceNames,
                                int selectedIndex);
    void updateFromNote();
    void updateGlobalSliders();
    std::function<void(Project*)> onProjectBound;

    // Height the cards need at full size. The hosting panel scrolls the
    // content when it has less room than this instead of squeezing the cards.
    int getPreferredHeight() const override;

    std::function<void()> onParameterChanged;

    // Fired with the code to persist ("auto", "en", "zh-TW", ...) whenever the
    // language card changes. The panel applies the language itself; the owner
    // only has to write the code to its settings.
    std::function<void(const juce::String&)> onLanguageChanged;
    std::function<void()> onPreferredHeightChanged;
    std::function<void()> onParameterEditFinished;
    std::function<void(int)> onScaleRootChanged;
    std::function<void(ScaleMode)> onScaleModeChanged;
    std::function<void(bool)> onSnapToSemitonesChanged;
    std::function<void(DragSnapMode)> onDragSnapModeChanged;
    std::function<void()> onDoubleClickSnapModeChanged;
    std::function<void(int)> onPitchReferenceChanged;
    std::function<void(TimelineDisplayMode)> onTimelineDisplayModeChanged;
    std::function<void(int, int)> onTimelineBeatSignatureChanged;
    std::function<void(double)> onTimelineTempoChanged;
    // The first bar's place (seconds; the standalone): typed or dragged.
    std::function<void(double)> onTimelineBarOneChanged;
    // Shown again after it was set elsewhere (the command).
    void showTimelineBarOne(double seconds);
    std::function<void(TimelineGridDivision)> onTimelineGridDivisionChanged;
    std::function<void(int)> onUiScaleChanged;
    /** A colour scheme picked from the 介面 card (the window saves it and puts it in force). */
    std::function<void(theme::Scheme)> onColourSchemeChosen;
    std::function<void(double)> onUiBrightnessChanged;
    std::function<void(bool)> onNoiseVisibilityChanged;
    std::function<void(bool)> onDebugRecordingChanged;
    std::function<void(SynthesisEngineType)> onSynthesisEngineChanged;
    std::function<void(int)> onRenderDeviceChanged;

    // MIDI card. Dragging the button asks the owner for a freshly written
    // .mid file and hands it to the OS as a file drag; a click saves instead.
    std::function<juce::File()> onCreateMidiDragFile;
    std::function<void()> onExportMidiClicked;
    std::function<void()> onOpenMidiReference;
    std::function<void(const std::vector<MidiReference::Note>&, bool)> onMidiReferenceChanged;
    std::function<void()> onMidiReferenceEdited;
    void setMidiReference(juce::String filename, std::vector<MidiReference::Track> tracks);
    void refreshMidiReference();

private:
    void setupTextButton(juce::TextButton& button);
    // Its labels' and sliders' colours, in the scheme in force (again after a change).
    void applyColours();
    void colourSchemeChanged() override;
    void showColourSchemeMenu();
    void showLanguageMenu();
    void refreshLanguageButtonText();
    void applyLanguageSelection(const juce::String& languageCode);
    void showDragSnapModeMenu();
    void showDoubleClickSnapModeMenu();
    void showTimelineBeatMenu();
    void showTimelineGridMenu();
    void showMidiReferenceTrackMenu();
    void refreshMidiReferenceControls();
    void editMidiReference(MidiReference::State state);

    void setScaleRootInternal(int rootNote, bool notify);
    void setScaleModeInternal(ScaleMode mode, bool notify);
    void setSnapToSemitonesInternal(bool enabled, bool notify);
    void setDragSnapModeInternal(DragSnapMode mode, bool notify);
    void setPitchReferenceInternal(int hz, bool notify);
    void refreshModeToggles();
    void refreshSynthesisToggles();
    void refreshRenderDeviceRow();
    void showRenderDeviceMenu();
    void setSynthesisEngineInternal(SynthesisEngineType type, bool notify);
    void refreshTimelineModeToggles();
    void setTimelineDisplayModeInternal(TimelineDisplayMode mode, bool notify);
    void setTimelineBeatSignatureInternal(int numerator, int denominator, bool notify);
    void setTimelineTempoBpmInternal(double bpm, bool notify);
    void setTimelineGridDivisionInternal(TimelineGridDivision division, bool notify);
    juce::String gridButtonText() const;
    int gridButtonWidth() const;

    Project* project = nullptr;
    Note* selectedNote = nullptr;
    bool isUpdating = false;

    // Card titles and control captions all come from the string table; see
    // refreshLocalisedText(), which is also what a language change calls.
    juce::Label pitchSectionLabel;
    juce::Rectangle<int> pitchCardBounds;
    juce::Label timeSectionLabel;
    juce::Rectangle<int> timeCardBounds;
    juce::Label synthesisSectionLabel;
    juce::Rectangle<int> synthesisCardBounds;
    juce::Label languageSectionLabel;
    juce::Rectangle<int> languageCardBounds;
    juce::Label uiSectionLabel;
    juce::Rectangle<int> uiCardBounds;
    MidiDragButton midiDragButton;
    juce::Rectangle<int> midiReferenceCardBounds;
    juce::Label midiReferenceSectionLabel;
    MidiFileButton midiReferenceFileButton;
    ComboSelectionButton midiReferenceTrackButton;
    StyledToggleButton midiReferenceVisibilityToggle;
    unsigned midiReferenceRevision = 0;

    // Interface language. "auto" follows the system language; anything else is
    // an explicit choice. The selector is a button that opens a ticked
    // menu rather than a combo box.
    ComboSelectionButton languageSelectorButton;
    juce::String selectedLanguageCode { "auto" };

    RadioButton chromaticToggle;
    RadioButton scaleToggle;

    // How an edited region is rendered. Only one of these is resynthesis in
    // the analysis/resynthesis sense - the model turns a spectrum back into a
    // signal, while PSOLA never leaves the time domain and emits the original
    // samples, windowed and repositioned. Hence "Rendering" as the umbrella
    // and the asymmetric labels.
    //
    // Not ranked by quality: neither is better everywhere. The model wins on
    // large pitch moves, PSOLA returns untouched audio bit for bit. The member
    // names track the enum, the button text is what the user reads.
    //
    // Both are kept but no longer shown (spec Q12, 2026-11-21): PSOLA left the
    // panel after the listening tests, and the AI button alone would choose
    // nothing. The Rendering card now holds only the inference device row.
    RadioButton vocoderEngineToggle;
    RadioButton psolaEngineToggle;

    juce::Label renderDeviceLabel;
    ComboSelectionButton renderDeviceButton;

    juce::Label referenceLabel;
    SliderBox referenceSlider { "Pitch Reference" };

    StyledToggleButton snapToSemitonesToggle;
    CompactSelectionButton dragSnapModeButton;
    juce::Label doubleClickSnapLabel;
    CompactSelectionButton doubleClickSnapBox;

    RadioButton beatsTimelineToggle;
    RadioButton timeTimelineToggle;
    juce::Label timelineBeatLabel;
    CompactSelectionButton timelineBeatButton { "4/4" };
    juce::Label timelineTempoLabel;
    SliderBox timelineTempoSlider { "Tempo" };
    juce::Label timelineBarOneLabel;
    FineSecondsBox timelineBarOneSlider { "Bar 1" };
    double timelineBarOneSeconds = 0.0;
    juce::Label timelineGridLabel;
    CompactSelectionButton timelineGridButton { "1/4" };
    juce::Label brightnessLabel;
    FloatingZoomSliderLookAndFeel brightnessSliderLookAndFeel;
    juce::Slider brightnessSlider;
    // Interface size: standalone only (the plug-in's window belongs to the host).
    juce::Label uiScaleLabel;
    UiScaleChoice uiScaleChoice;
    // The colour scheme (editing-ui.md, 配色): a ticked menu, as the language's.
    juce::Label colourSchemeLabel;
    ComboSelectionButton colourSchemeButton;
    theme::Scheme shownScheme = theme::current(); // the one in force when made
    StyledToggleButton showBreathsAndSibilanceToggle;
    // Debug recording (DebugJournal.h): the project's journal on or off.
    StyledToggleButton debugRecordingToggle;

    int selectedScaleRootNote = 0;
    ScaleMode selectedScaleMode = ScaleMode::Chromatic;
    ScaleMode lastNonChromaticMode = ScaleMode::Major;
    bool snapToSemitones = false;
    DragSnapMode dragSnapMode = DragSnapMode::Chromatic;
    int pitchReferenceHz = 440;
    TimelineDisplayMode timelineDisplayMode = TimelineDisplayMode::Beats;
    int timelineBeatNumerator = 4;
    int timelineBeatDenominator = 4;
    double timelineTempoBpm = 120.0;
    TimelineGridDivision timelineGridDivision = TimelineGridDivision::Adaptive;
    adaptiveGrid::Step adaptiveStep{0, 1.0};
    double uiBrightnessPercent = 100.0;
    SynthesisEngineType synthesisEngine = defaultSynthesisEngineType();
    bool aiResynthesisAvailable = true;

    juce::StringArray renderDeviceNames;
    int renderDeviceIndex = 0;
    bool renderDeviceRowVisible = false;

    // Declared last so it is torn down before the widgets it refreshes.
    LocalisationWatcher languageWatcher{[this]
                                        {
                                            refreshLocalisedText();
                                            resized();
                                            repaint();
                                        }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ParameterPanel)
};
