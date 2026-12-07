#include "WorkspaceComponent.h"

#include <algorithm>
#include <cmath>

WorkspaceComponent::WorkspaceComponent()
{
    setOpaque(true);

    mainCard.setPadding(0);
    mainCard.setCornerRadius(0.0f);
    mainCard.setBorderColour([] { return APP_COLOR_BORDER_SUBTLE.withAlpha(0.35f); });
    addAndMakeVisible(mainCard);
    addAndMakeVisible(panelContainer);
    addChildComponent(leftPanelContainer);

    // Initially hide panel container (no panels visible)
    panelContainer.setVisible(false);
}

void WorkspaceComponent::SlideAnimation::start(bool visible, float wholeMs)
{
    startProgress = progress;
    targetVisible = visible;
    elapsed = 0.0f;
    // Turned round part way: the rest of the way in its share of the time
    // (not less than a third of it, as the cards).
    const float distance = std::abs((visible ? 1.0f : 0.0f) - progress);
    total = std::max(1.0f, wholeMs * std::max(0.35f, distance)) * motion::slowedBy();
    active = true;
}

bool WorkspaceComponent::SlideAnimation::advance(float stepMs)
{
    if (!active)
        return false;

    const float target = targetVisible ? 1.0f : 0.0f;
    elapsed += stepMs;
    const float t = juce::jlimit(0.0f, 1.0f, elapsed / total);
    progress = startProgress + (target - startProgress) * motion::ease(t);

    if (t < 1.0f)
        return false;

    progress = target; // the end exactly (motion.md section 2 item 8)
    active = false;
    return true;
}

bool WorkspaceComponent::SlideAnimation::finish()
{
    if (!active)
        return false;
    progress = targetVisible ? 1.0f : 0.0f;
    active = false;
    return true;
}

void WorkspaceComponent::paint(juce::Graphics& g)
{
    // Clean flat background
    g.fillAll(APP_COLOR_BACKGROUND);
}

void WorkspaceComponent::resized()
{
    auto bounds = getLocalBounds();
    const int margin = 0;
    const int topMargin = 0;
    const int panelGap = 0; // Side panel sits flush against the main view

    // Apply top margin first so sidebar aligns with content
    bounds.removeFromTop(topMargin);
    bounds.removeFromRight(margin); // Outer right padding

    // Apply left/bottom margins
    bounds.removeFromLeft(margin);
    bounds.removeFromBottom(margin);

    // Left panel: slides in from the left edge and pushes the main view. The
    // container keeps its full width and is positioned partly off-screen while
    // animating, so its content never reflows mid-slide.
    const float leftProgress = juce::jlimit(0.0f, 1.0f, leftPanelSlide.progress);
    if (leftProgress > 0.001f)
    {
        const int animatedLeftWidth = static_cast<int>(
            std::round(static_cast<float>(leftPanelWidth) * leftProgress));
        const auto fullBounds = bounds;

        bounds.removeFromLeft(animatedLeftWidth);
        leftPanelContainer.setBounds(fullBounds.getX() + animatedLeftWidth - leftPanelWidth,
                                     fullBounds.getY(),
                                     leftPanelWidth,
                                     fullBounds.getHeight());
    }
    else
    {
        leftPanelContainer.setBounds({});
    }
    // Its edge, over the seam with the main view, once it is all out.
    const bool edgeShown = leftMaxWidth > 0 && leftProgress >= 0.999f;
    leftEdge.setVisible(edgeShown);
    if (edgeShown)
    {
        leftEdge.setBounds(leftPanelContainer.getRight() - 3, leftPanelContainer.getY(), 6,
                           leftPanelContainer.getHeight());
        leftEdge.toFront(false);
    }

    const float progress = juce::jlimit(0.0f, 1.0f, rightPanelSlide.progress);
    if (progress > 0.001f)
    {
        const int animatedPanelWidth = static_cast<int>(
            std::round(static_cast<float>(panelContainerWidth) * progress));
        const int animatedGap = static_cast<int>(
            std::round(static_cast<float>(panelGap) * progress));
        const auto fullBounds = bounds;

        bounds.removeFromRight(animatedPanelWidth + animatedGap);
        panelContainer.setBounds(fullBounds.getRight() - animatedPanelWidth,
                                 fullBounds.getY(),
                                 panelContainerWidth,
                                 fullBounds.getHeight());
    }
    else
    {
        panelContainer.setBounds({});
    }

    // Main content card
    mainCard.setBounds(bounds);

    if (stillVeil != nullptr)
        stillVeil->setBounds(getLocalBounds());
}

void WorkspaceComponent::setMainContent(juce::Component* content)
{
    mainContent = content;
    mainCard.setContentComponent(content);
}

void WorkspaceComponent::addPanel(const juce::String& id, const juce::String& title,
                                   juce::Component* content,
                                   bool initiallyVisible)
{
    // Set content size before adding to panel
    if (content != nullptr)
        content->setSize(panelContainerWidth - 40, 520);

    // Create draggable panel wrapper
    auto panel = std::make_unique<DraggablePanel>(id, title);
    panel->setContentComponent(content);

    // Add to panel container
    panelContainer.addPanel(std::move(panel));
    requestedPanelVisibility[id] = initiallyVisible;

    // Set initial visibility
    if (initiallyVisible)
    {
        panelContainer.showPanel(id, true);
        rightPanelSlide.progress = 1.0f;
        rightPanelSlide.targetVisible = true;
        updatePanelContainerVisibility();

        if (onPanelVisibilityChanged)
            onPanelVisibilityChanged(id, true);
    }
}

void WorkspaceComponent::refreshPanelContentHeight(const juce::String& id)
{
    if (auto* panel = panelContainer.getPanel(id))
        panel->refreshContentPreferredHeight();
}

void WorkspaceComponent::showPanel(const juce::String& id, bool show)
{
    requestedPanelVisibility[id] = show;

    bool hasRequestedPanels = false;
    for (const auto& [panelId, requestedVisible] : requestedPanelVisibility)
    {
        juce::ignoreUnused(panelId);
        hasRequestedPanels = hasRequestedPanels || requestedVisible;
    }

    if (show || hasRequestedPanels)
        panelContainer.showPanel(id, show);

    startPanelAnimation(hasRequestedPanels);

    if (onPanelVisibilityChanged)
        onPanelVisibilityChanged(id, show);
}

bool WorkspaceComponent::isPanelVisible(const juce::String& id) const
{
    const auto it = requestedPanelVisibility.find(id);
    return it != requestedPanelVisibility.end() && it->second;
}

void WorkspaceComponent::updatePanelContainerVisibility()
{
    bool hasPanels = false;
    for (const auto& id : panelContainer.getPanelOrder())
    {
        if (panelContainer.isPanelVisible(id))
        {
            hasPanels = true;
            break;
        }
    }

    panelContainer.setVisible(hasPanels);
    resized();
}

void WorkspaceComponent::setLeftPanelContent(const juce::String& id,
                                             const juce::String& title,
                                             juce::Component* content)
{
    if (leftPanelId.isNotEmpty())
        leftPanelContainer.removePanel(leftPanelId);

    if (content != nullptr)
        content->setSize(leftPanelWidth - 40, 520);

    auto panel = std::make_unique<DraggablePanel>(id, title);
    panel->setContentComponent(content);
    panel->setExtraTopPadding(5); // left panel sits 5px lower than the right
    leftPanelContainer.addPanel(std::move(panel));
    leftPanelContainer.showPanel(id, true);
    leftPanelId = id;
}

void WorkspaceComponent::setLeftPanelWidth(int width)
{
    leftPanelWidth = juce::jmax(120, width);
    if (leftMaxWidth > 0)
        leftPanelWidth = juce::jlimit(leftMinWidth, leftMaxWidth, leftPanelWidth);
    resized();
    if (onLayoutAnimationUpdated)
        onLayoutAnimationUpdated(); // what is laid out beside it follows
}

void WorkspaceComponent::setLeftPanelResizable(int minWidth, int maxWidth)
{
    leftMinWidth = juce::jmax(120, minWidth);
    leftMaxWidth = juce::jmax(leftMinWidth, maxWidth);
    if (leftEdge.getParentComponent() == nullptr)
        addChildComponent(leftEdge);
    setLeftPanelWidth(leftPanelWidth);
}

void WorkspaceComponent::refreshLeftPanelContentHeight()
{
    if (auto* panel = leftPanelContainer.getPanel(leftPanelId))
        panel->refreshContentPreferredHeight();
}

void WorkspaceComponent::showLeftPanel(bool show)
{
    if (show == leftPanelSlide.targetVisible && !leftPanelSlide.active)
        return;

    leftPanelSlide.start(show, kSlideMs);
    if (show)
        leftPanelContainer.setVisible(true);

    runSlides();
    resized();
    repaint();

    if (onLayoutAnimationUpdated)
        onLayoutAnimationUpdated();

    if (onLeftPanelVisibilityChanged)
        onLeftPanelVisibilityChanged(show);
}

void WorkspaceComponent::startPanelAnimation(bool visible)
{
    rightPanelSlide.start(visible, kSlideMs);

    if (visible)
        panelContainer.setVisible(true);

    runSlides();
    resized();
    repaint();

    if (onLayoutAnimationUpdated)
        onLayoutAnimationUpdated();
}

void WorkspaceComponent::runSlides()
{
    const bool still = motion::stillWanted()();
    if (still || (!isShowing() && !slidesWhenHidden))
    {
        // Reduce Motion: the layout as it is about to be, the old one faded
        // off it over 150 ms (FadeVeil); unseen, nothing to show.
        if (still && isShowing() && getWidth() > 0 && getHeight() > 0)
        {
            stillVeil = std::make_unique<FadeVeil>(*this);
            stillVeil->setBounds(getLocalBounds());
            addAndMakeVisible(*stillVeil);
            stillVeil->onDone = [this] { stillVeil.reset(); };
            stillVeil->start();
        }
        slideFrames.reset();
        const bool right = rightPanelSlide.finish();
        const bool left = leftPanelSlide.finish();
        slidesStepped(right, left);
        return;
    }
    if (slideFrames == nullptr)
    {
        lastFrameMs = juce::Time::getMillisecondCounterHiRes();
        slideFrames = std::make_unique<juce::VBlankAttachment>(this, [this] {
            const double now = juce::Time::getMillisecondCounterHiRes();
            advanceSlides(static_cast<float>(juce::jlimit(0.0, 50.0, now - lastFrameMs)));
            lastFrameMs = now;
        });
    }
}

void WorkspaceComponent::advanceSlides(float ms)
{
    if (!rightPanelSlide.active && !leftPanelSlide.active)
        return;
    const bool right = rightPanelSlide.advance(ms);
    const bool left = leftPanelSlide.advance(ms);
    slidesStepped(right, left);
    if (!rightPanelSlide.active && !leftPanelSlide.active)
        // Off the frame's own call (it is the attachment's).
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<WorkspaceComponent>(this)] {
            if (safe != nullptr && !safe->slidesMoving())
                safe->slideFrames.reset();
        });
}

void WorkspaceComponent::slidesStepped(bool rightEnded, bool leftEnded)
{
    if (rightEnded && !rightPanelSlide.targetVisible)
    {
        for (const auto& [id, requestedVisible] : requestedPanelVisibility)
            if (!requestedVisible)
                panelContainer.showPanel(id, false);

        panelContainer.setVisible(false);
    }

    if (leftEnded && !leftPanelSlide.targetVisible)
        leftPanelContainer.setVisible(false);

    resized();
    repaint();

    if (onLayoutAnimationUpdated)
        onLayoutAnimationUpdated();
}
