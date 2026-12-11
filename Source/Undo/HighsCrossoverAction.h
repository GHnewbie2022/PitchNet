#pragma once

#include "../Models/Project.h"
#include "UndoableAction.h"

/**
 * The track's own choice of where the recording is put back from over an
 * edited note (HighsCrossover.h; the synthesis menu's last entry), as one
 * history step. 0 hands it back to what was found from the recording.
 *
 * Where that moves the frequency in use, every edited note is rendered
 * again: the project is laid out anew, as one rendered by older rules is
 * when it is opened (ProjectSerializer, SYNTH_RULES).
 */
class HighsCrossoverAction final : public UndoableAction
{
public:
    HighsCrossoverAction(Project& projectToChange, double choiceBefore, double choiceAfter)
        : project(projectToChange), before(choiceBefore), after(choiceAfter) {}

    void undo() override { apply(before); }
    void redo() override { apply(after); }
    juce::String getName() const override { return "Set Recorded Highs"; }

private:
    void apply(double choice)
    {
        const double used = project.highsCrossoverHz();
        project.setHighsCrossoverChoice(choice);
        project.setModified(true);
        if (project.highsCrossoverHz() != used)
            project.getAudioData().warpLayoutPending = true;
    }

    Project& project;
    double before = 0.0;
    double after = 0.0;
};
