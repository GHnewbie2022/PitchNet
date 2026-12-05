// The pitch macro popup (Dialogs/QuantizePitchDialog.h): pressing the
// toolbar's macro button again while the popup is open cancels and closes
// it, like its Cancel button, instead of opening a new one.
#include "../Source/UI/Dialogs/QuantizePitchDialog.h"
#include "TestAssert.h"

#include <cstdio>

namespace
{
int completions = 0;
int accepted = 0;

void open(juce::Component& parent)
{
    QuantizePitchDialog::showPopup(&parent, { 300, 0, 40, 40 }, {}, 0.0f, {}, 0.0f, false,
                                   [](float, bool, bool, float, bool) {},
                                   [](bool ok) { ++completions; accepted += ok ? 1 : 0; },
                                   [] {});
}

int popupsIn(const juce::Component& parent) { return parent.getNumChildComponents(); }

void settle()
{
    // The popup is removed by a message after it finishes.
    juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
}
}

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    juce::Component parent;
    parent.setSize(800, 400);

    // Nothing open: nothing to close.
    CHECK(!QuantizePitchDialog::dismissIfShowing());
    CHECK(completions == 0);

    // Open, then the second press: cancelled once, and gone.
    open(parent);
    CHECK(popupsIn(parent) == 1);
    CHECK(QuantizePitchDialog::dismissIfShowing());
    CHECK(completions == 1 && accepted == 0);
    // Finished but not yet removed: a third press opens again instead.
    CHECK(!QuantizePitchDialog::dismissIfShowing());
    CHECK(completions == 1);
    settle();
    CHECK(popupsIn(parent) == 0);

    // Open again after closing: a fresh popup, closed the same way.
    open(parent);
    CHECK(popupsIn(parent) == 1);
    CHECK(QuantizePitchDialog::dismissIfShowing());
    CHECK(completions == 2 && accepted == 0);
    settle();
    CHECK(popupsIn(parent) == 0);

    std::puts("QuantizePitchDialogTests passed");
    return 0;
}
