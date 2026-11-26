#pragma once

#include "../Models/SongKey.h"
#include "UndoableAction.h"

#include <functional>

/**
 * Steps of the whole song's history (multi-lead plan, section 2.12; the
 * standalone): what belongs to no one lead. Each changes the song through
 * a function it is given (LeadTracks), not the window.
 */

/** The song's key: the session's and every lead's copy. No audio changes. */
class SongKeyAction final : public UndoableAction
{
public:
    using Apply = std::function<void(const SongKey&)>;

    SongKeyAction(Apply applyKey, SongKey keyBefore, SongKey keyAfter, juce::String actionName)
        : apply(std::move(applyKey)), before(std::move(keyBefore)), after(std::move(keyAfter)),
          name(std::move(actionName))
    {
    }

    void undo() override { apply(before); }
    void redo() override { apply(after); }
    juce::String getName() const override { return name; }
    bool requiresAudioResynthesis() const override { return false; }

private:
    Apply apply;
    SongKey before, after;
    juce::String name;
};
