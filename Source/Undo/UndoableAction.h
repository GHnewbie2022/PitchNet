#pragma once

#include "../JuceHeader.h"
#include <atomic>
#include <cstdint>
#include <memory>

namespace soundhistory { struct Patch; }

/**
 * Base class for undoable actions.
 */
class UndoableAction
{
public:
    virtual ~UndoableAction() = default;
    virtual void undo() = 0;
    virtual void redo() = 0;
    virtual juce::String getName() const = 0;
    virtual bool ownsProjectContext() const { return false; }
    virtual bool belongsToContext(const juce::String&) const { return false; }

    // Most edits alter rendered audio. Layout-only actions can override this
    // so undo/redo mirrors the original action's processing behaviour.
    virtual bool requiresAudioResynthesis() const { return true; }

    // When it was done among every history of the standalone's session
    // (PitchUndoManager::nextSerial): undo takes the latest of them all,
    // whichever lead's it is. 0 where no one numbers them (the plug-in).
    std::uint64_t serial = 0;

    // Who this step is to the sound history (SoundHistory.h), never reused,
    // and the sound it changed once that has settled.
    const std::uint64_t soundId = nextSoundId();
    std::shared_ptr<const soundhistory::Patch> soundPatch;

private:
    static std::uint64_t nextSoundId()
    {
        static std::atomic<std::uint64_t> next{1};
        return next.fetch_add(1);
    }
};
