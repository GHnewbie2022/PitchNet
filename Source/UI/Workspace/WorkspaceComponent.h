#pragma once

#include "../../JuceHeader.h"
#include "RoundedCard.h"
#include "PanelContainer.h"
#include "DraggablePanel.h"
#include "../Components/FadeVeil.h"

#include <memory>

/**
 * Main workspace component that manages the layout of:
 * - Piano roll (main content area with rounded card)
 * - Panel container (right side panels)
 * - Left panel container (slides in from the left, same width as the right)
 */
class WorkspaceComponent : public juce::Component
{
public:
    WorkspaceComponent();
    ~WorkspaceComponent() override = default;

    void paint(juce::Graphics& g) override;
    void resized() override;

    void setMainContent(juce::Component* content);
    void addPanel(const juce::String& id, const juce::String& title,
                  juce::Component* content,
                  bool initiallyVisible = false);

    void showPanel(const juce::String& id, bool show);
    /** Re-measure one panel's content after its natural height changed. */
    void refreshPanelContentHeight(const juce::String& id);
    bool isPanelVisible(const juce::String& id) const;

    // Left side panel: a single panel that slides in from the left edge and
    // pushes the main view, mirroring the right-hand panel container.
    void setLeftPanelContent(const juce::String& id, const juce::String& title,
                             juce::Component* content);
    /** The left panel's width (the plug-in's default is two thirds of the
     *  right panel's, plus 15px). Before its content is set. */
    void setLeftPanelWidth(int width);
    int getLeftPanelWidth() const { return leftPanelWidth; }
    /** Its right edge dragged: as wide as `minWidth`..`maxWidth` (the
     *  standalone's track list: the user, 2026-11-30, a name with
     *  "Editing" beside it was cut short). Said when let go. */
    void setLeftPanelResizable(int minWidth, int maxWidth);
    std::function<void(int width)> onLeftPanelWidthChosen;
    /** The edge to drag (for tests): shown with the panel, when resizable. */
    juce::Component& leftPanelEdge() { return leftEdge; }
    void showLeftPanel(bool show);
    /** Re-measure the left panel's content after its natural height changed. */
    void refreshLeftPanelContentHeight();
    bool isLeftPanelVisible() const { return leftPanelSlide.targetVisible; }

    PanelContainer& getPanelContainer() { return panelContainer; }
    RoundedCard& getMainCard() { return mainCard; }
    int getMainViewRight() const { return mainCard.getRight(); }
    int getMainViewX() const { return mainCard.getX(); }

    std::function<void(const juce::String&, bool)> onPanelVisibilityChanged;
    std::function<void(bool)> onLeftPanelVisibilityChanged;
    std::function<void()> onLayoutAnimationUpdated;

    /** The side panels' slide (motion.md section 3): on the shared curve,
     *  kSlideMs for the whole way (less from part way), stepped by the
     *  screen's frames. Reduce Motion: no slide, the layout faded over. */
    static constexpr float kSlideMs = 300.0f;
    /** How far out each panel is now (0 shut, 1 out). */
    float leftSlideProgress() const { return leftPanelSlide.progress; }
    float rightSlideProgress() const { return rightPanelSlide.progress; }
    bool slidesMoving() const { return leftPanelSlide.active || rightPanelSlide.active; }
    /** One step of `ms` (the screen's frames; tests). */
    void advanceSlides(float ms);
    /** Unseen (no window), a slide ends at once; tests let it run. */
    void setSlidesWhenHidden(bool run) { slidesWhenHidden = run; }
    /** The Reduce Motion fade over the change (tests). */
    FadeVeil* stillFade() const { return stillVeil.get(); }

private:
    /** The left panel's right edge, a few pixels wide: dragged, its width. */
    class Edge : public juce::Component
    {
    public:
        explicit Edge(WorkspaceComponent& ownerToResize) : owner(ownerToResize)
        {
            setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
        }
        void mouseDown(const juce::MouseEvent&) override { widthAtPress = owner.leftPanelWidth; }
        void mouseDrag(const juce::MouseEvent& e) override
        {
            owner.setLeftPanelWidth(juce::jlimit(owner.leftMinWidth, owner.leftMaxWidth,
                                                 widthAtPress + e.getDistanceFromDragStartX()));
        }
        void mouseUp(const juce::MouseEvent&) override
        {
            if (owner.onLeftPanelWidthChosen && owner.leftPanelWidth != widthAtPress)
                owner.onLeftPanelWidthChosen(owner.leftPanelWidth);
        }
        void mouseDoubleClick(const juce::MouseEvent&) override {}

    private:
        WorkspaceComponent& owner;
        int widthAtPress = 0;
    };
    Edge leftEdge{*this};
    int leftMinWidth = 0, leftMaxWidth = 0; // 0: not resizable

    // Eased 0..1 open/close progress for one side panel.
    struct SlideAnimation
    {
        float progress = 0.0f;
        float startProgress = 0.0f;
        float elapsed = 0.0f, total = 1.0f;
        bool active = false;
        bool targetVisible = false;

        void start(bool visible, float wholeMs);
        /** Advances the animation; returns true when it just finished. */
        bool advance(float stepMs);
        /** Straight to where it is going (returns true if it was moving). */
        bool finish();
    };

    void updatePanelContainerVisibility();
    void startPanelAnimation(bool visible);
    /** Frames for a slide just started; unseen or Reduce Motion, its end now. */
    void runSlides();
    /** What a slide's end does (a hidden side's containers hidden), then the layout. */
    void slidesStepped(bool rightEnded, bool leftEnded);

    RoundedCard mainCard;
    PanelContainer panelContainer;
    PanelContainer leftPanelContainer;
    juce::String leftPanelId;

    juce::Component* mainContent = nullptr;
    int panelContainerWidth = 250;
    // Left panel: two thirds of the right one, plus 15px.
    int leftPanelWidth = panelContainerWidth * 2 / 3 + 15;
    std::map<juce::String, bool> requestedPanelVisibility;
    SlideAnimation rightPanelSlide;
    SlideAnimation leftPanelSlide;

    std::unique_ptr<juce::VBlankAttachment> slideFrames;
    double lastFrameMs = 0.0;
    bool slidesWhenHidden = false;
    std::unique_ptr<FadeVeil> stillVeil;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WorkspaceComponent)
};
