#include "PluginUiScale.h"

#include <cmath>
#include <map>
#include <mutex>
#include <vector>

namespace pluginuiscale
{
namespace
{
struct State
{
    std::mutex lock;
    int percent = uiscale::kDefault;
    int nextId = 1;
    std::map<int, std::function<void()>> subscriptions;
};

State& state()
{
    static State instance;
    return instance;
}
} // namespace

int current()
{
    auto& s = state();
    std::lock_guard<std::mutex> guard(s.lock);
    return s.percent;
}

void set(int percent)
{
    auto& s = state();
    std::vector<std::function<void()>> toTell;
    {
        std::lock_guard<std::mutex> guard(s.lock);
        const int snapped = uiscale::snapped(percent);
        if (snapped == s.percent)
            return;
        s.percent = snapped;
        for (const auto& [id, told] : s.subscriptions)
            toTell.push_back(told);
    }
    for (const auto& told : toTell)
        told();
}

Subscription::Subscription(std::function<void()> told)
{
    auto& s = state();
    std::lock_guard<std::mutex> guard(s.lock);
    id = s.nextId++;
    s.subscriptions[id] = std::move(told);
}

Subscription::~Subscription()
{
    auto& s = state();
    std::lock_guard<std::mutex> guard(s.lock);
    s.subscriptions.erase(id);
}

void fit(juce::Component& content, juce::Rectangle<int> area, int percent)
{
    const float scale = uiscale::factor(percent);
    // Rounded up: the content reaches the area's far edges (the parent draws
    // nothing of its own there).
    const int width = static_cast<int>(std::ceil(static_cast<float>(area.getWidth()) / scale - 1.0e-4f));
    const int height = static_cast<int>(std::ceil(static_cast<float>(area.getHeight()) / scale - 1.0e-4f));
    content.setTransform(juce::AffineTransform::scale(scale).translated(
        static_cast<float>(area.getX()), static_cast<float>(area.getY())));
    content.setBounds(0, 0, width, height);
}
} // namespace pluginuiscale
