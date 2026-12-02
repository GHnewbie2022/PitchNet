#pragma once

#include "../JuceHeader.h"
#include "../Models/Project.h"
#include "../Utils/Localization.h"
#include "Components/StyledWidgets.h"
#include <functional>
#include <optional>

class ScaleSelectionControl : public CompactSelectionButton
{
public:
    ScaleSelectionControl();

    void setProject(Project* projectToUse);
    void showPopup();
    // Narrowed in a narrow toolbar, the key's name whole here.
    juce::String getTooltip() override
    {
        return getWidth() < getPreferredWidth() ? getButtonText() : juce::Button::getTooltip();
    }
    void setProjectKeyScope(bool value) { projectKeyScope = value; refreshLabel(); }
    Project* getProject() const { return project; }
    void setScaleRoot(int rootNote);
    /** In a song that changes key (spec section 15): the stretch the
     *  playhead is in, and its root. The label shows that root, and a root
     *  chosen from the menu is that stretch's (said through
     *  onStretchRootChosen). 0: the first stretch, the project's own key. */
    void setStretch(int index, int root, ScaleMode mode = ScaleMode::Major);
    std::function<void(int stretch, int root)> onStretchRootChosen;
    /** ...and a mode chosen from the menu is that stretch's alone. */
    std::function<void(int stretch, ScaleMode mode)> onStretchModeChosen;
    void setScaleMode(ScaleMode mode);
    int getPreferredWidth() const;

    std::function<void(int)> onScaleRootChanged;
    std::function<void(ScaleMode)> onScaleModeChanged;
    std::function<void(std::optional<int>)> onScaleRootPreviewChanged;
    std::function<void(std::optional<ScaleMode>)> onScaleModePreviewChanged;
    std::function<void()> onPreferredWidthChanged;

    void previewScaleRoot(std::optional<int> rootNote);
    void previewScaleMode(std::optional<ScaleMode> mode);

    /** Re-reads the scale name after a language change. */
    void refreshLocalisedText();

private:
    void refreshLabel();

    Project* project = nullptr;
    bool projectKeyScope = false;
    int stretchIndex = 0, stretchRoot = 0;
    ScaleMode stretchMode = ScaleMode::Major;

    LocalisationWatcher languageWatcher{[this] { refreshLocalisedText(); }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ScaleSelectionControl)
};
