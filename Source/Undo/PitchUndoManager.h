#pragma once

#include "UndoableAction.h"
#include <vector>
#include <memory>
#include <functional>
#include <algorithm>

/**
 * Simple undo manager for the pitch editor.
 */
class PitchUndoManager
{
public:
    PitchUndoManager(size_t maxHistory = 100) : maxHistory(maxHistory) {}
    
    void addAction(std::unique_ptr<UndoableAction> action)
    {
        if (decorateAction) action = decorateAction(std::move(action));
        if (!action) return;
        if (nextSerial) action->serial = nextSerial();
        // Clear redo stack when new action is added
        redoStack.clear();
        redoStack.shrink_to_fit();

        const auto name = action->getName();
        undoStack.push_back(std::move(action));
        if (onSoundStepAdded)
            onSoundStepAdded(*undoStack.back());
        if (onHistoryEvent)
            onHistoryEvent("apply", name);

        // Limit history size
        while (undoStack.size() > maxHistory)
        {
            undoStack.erase(undoStack.begin());
        }

        if (onHistoryChanged)
            onHistoryChanged();
        if (onActionAdded)
            onActionAdded();
    }

    /** The serial of the step undo would take back, of the step redo would
     *  do again; 0 when there is none (or no one numbers them). */
    std::uint64_t undoSerial() const { return undoStack.empty() ? 0 : undoStack.back()->serial; }
    std::uint64_t redoSerial() const { return redoStack.empty() ? 0 : redoStack.back()->serial; }

    /** What could be done again is let go (a new step done elsewhere). */
    void clearRedo()
    {
        if (redoStack.empty())
            return;
        redoStack.clear();
        redoStack.shrink_to_fit();
        if (onHistoryChanged)
            onHistoryChanged();
    }
    
    /** The step undo would take back (0), the one under it (1)...; nullptr past the end. */
    UndoableAction* undoAt(size_t fromTop) const
    {
        return fromTop < undoStack.size() ? undoStack[undoStack.size() - 1 - fromTop].get() : nullptr;
    }
    /** The step redo would do again (0), the one after it (1)...; nullptr past the end. */
    UndoableAction* redoAt(size_t fromTop) const
    {
        return fromTop < redoStack.size() ? redoStack[redoStack.size() - 1 - fromTop].get() : nullptr;
    }
    size_t undoCount() const { return undoStack.size(); }
    size_t redoCount() const { return redoStack.size(); }

    bool canUndo() const { return !undoStack.empty(); }
    bool canRedo() const { return !redoStack.empty(); }
    
    bool undo()
    {
        if (undoStack.empty()) return false;
        
        auto action = std::move(undoStack.back());
        undoStack.pop_back();
        
        const bool requiresResynthesis = action->requiresAudioResynthesis();
        action->undo();
        if (onHistoryEvent)
            onHistoryEvent("undo", action->getName());
        redoStack.push_back(std::move(action));
        
        if (onHistoryChanged)
            onHistoryChanged();

        return requiresResynthesis;
    }
    
    bool redo()
    {
        if (redoStack.empty()) return false;
        
        auto action = std::move(redoStack.back());
        redoStack.pop_back();
        
        const bool requiresResynthesis = action->requiresAudioResynthesis();
        action->redo();
        if (onHistoryEvent)
            onHistoryEvent("redo", action->getName());
        undoStack.push_back(std::move(action));
        
        if (onHistoryChanged)
            onHistoryChanged();

        return requiresResynthesis;
    }
    
    void clear()
    {
        undoStack.clear();
        undoStack.shrink_to_fit();
        redoStack.clear();
        redoStack.shrink_to_fit();

        if (onHistoryChanged)
            onHistoryChanged();
    }
    
    juce::String getUndoName() const
    {
        return undoStack.empty() ? "" : undoStack.back()->getName();
    }
    
    juce::String getRedoName() const
    {
        return redoStack.empty() ? "" : redoStack.back()->getName();
    }
    
    void removeContext(const juce::String& key)
    {
        const auto remove = [&key](auto& stack) {
            stack.erase(std::remove_if(stack.begin(), stack.end(), [&key](const auto& action)
                { return action->belongsToContext(key); }), stack.end());
        };
        remove(undoStack);
        remove(redoStack);
        if (onHistoryChanged) onHistoryChanged();
    }
    std::function<std::unique_ptr<UndoableAction>(std::unique_ptr<UndoableAction>)> decorateAction;
    std::function<void()> onHistoryChanged;
    // Several histories in one order (the standalone's leads and the song,
    // LeadTracks): each new step takes the next serial, and the others are
    // told a step was added. Not set in the plug-in: nothing changes there.
    std::function<std::uint64_t()> nextSerial;
    std::function<void()> onActionAdded;
    // Each step as it happens - "apply" (an action added, already done),
    // "undo" or "redo" - with the action's name (the debug recording).
    std::function<void(const juce::String& kind, const juce::String& name)> onHistoryEvent;
    // A step added, after it is on the stack (the sound history, SoundHistory.h).
    std::function<void(UndoableAction&)> onSoundStepAdded;
    
private:
    std::vector<std::unique_ptr<UndoableAction>> undoStack;
    std::vector<std::unique_ptr<UndoableAction>> redoStack;
    size_t maxHistory;
};
