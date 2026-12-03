#pragma once

#include "../../JuceHeader.h"
#include "../../Utils/UI/UiScale.h"

#include <functional>

/**
 * The plug-in's interface size (the user, 2026-12-03: the plug-in gets the
 * size the standalone has - 100, 150 or 200 % - "加，外掛自己一個值"). One
 * value for every PitchNet window in the host (one process), apart from the
 * standalone's: config.json keeps it as pluginUiScalePercent, the
 * standalone's as uiScalePercent. The window is the host's (Cubase's lower
 * zone): the editor keeps the size the host gives it and draws its
 * MainComponent that much larger inside it (fit).
 */
namespace pluginuiscale
{
/** The size in force, 100 at first. */
int current();

/** A new size (snapped to a choice); every subscription is told when it
 *  changes, at once, on the calling thread. */
void set(int percent);

/** Told of each change while it lives. */
class Subscription
{
public:
    explicit Subscription(std::function<void()> told);
    ~Subscription();
    Subscription(const Subscription&) = delete;
    Subscription& operator=(const Subscription&) = delete;

private:
    int id = 0;
};

/** `content` drawn at `percent` over `area` of its parent: the same area on
 *  screen, 1/scale as many points inside. */
void fit(juce::Component& content, juce::Rectangle<int> area, int percent);
} // namespace pluginuiscale
