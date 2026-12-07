// The pitch macro popup (Dialogs/QuantizePitchDialog.h): pressing the
// toolbar's macro button again while the popup is open cancels and closes
// it, like its Cancel button, instead of opening a new one.
#include "../Source/UI/Dialogs/QuantizePitchDialog.h"
#include "../Source/UI/Components/Motion.h"
#include "TestAssert.h"

#include <cmath>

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

    // Sliding (motion.md section 3): down from above its parent's top on
    // the shared curve over 300 ms, back up the same way, then gone.
    QuantizePitchDialog::setSlidesWhenHidden(true);
    const float near = 0.002f;
    open(parent);
    auto* popup = QuantizePitchDialog::lastPopup();
    CHECK(popup != nullptr && QuantizePitchDialog::lastPopupShown() == 0.0f);
    CHECK(popup->getBottom() <= 0); // out of sight above the parent's top
    QuantizePitchDialog::advanceLastPopup(75.0f);
    CHECK(std::abs(QuantizePitchDialog::lastPopupShown() - motion::ease(0.25f)) < near);
    CHECK(popup->getY() < 0 && popup->getBottom() > 0);
    QuantizePitchDialog::advanceLastPopup(224.0f);
    CHECK(QuantizePitchDialog::lastPopupShown() < 1.0f);
    QuantizePitchDialog::advanceLastPopup(1.0f);
    CHECK(QuantizePitchDialog::lastPopupShown() == 1.0f && popup->getY() == 0 && popup->getHeight() == 124);
    settle();
    // Closed: said at once, still there while it goes up, then removed.
    CHECK(QuantizePitchDialog::dismissIfShowing());
    CHECK(completions == 3 && popupsIn(parent) == 1);
    QuantizePitchDialog::advanceLastPopup(150.0f);
    CHECK(std::abs(QuantizePitchDialog::lastPopupShown() - (1.0f - motion::ease(0.5f))) < near);
    QuantizePitchDialog::advanceLastPopup(150.0f);
    CHECK(QuantizePitchDialog::lastPopupShown() == 0.0f);
    settle();
    CHECK(popupsIn(parent) == 0);

    // Closed half way in: back up from where it is, in its share of the time.
    open(parent);
    QuantizePitchDialog::advanceLastPopup(45.0f);
    const float there = QuantizePitchDialog::lastPopupShown();
    CHECK(there > 0.35f && there < 0.9f);
    CHECK(QuantizePitchDialog::dismissIfShowing());
    QuantizePitchDialog::advanceLastPopup(0.5f);
    CHECK(std::abs(QuantizePitchDialog::lastPopupShown() - there) < 0.02f); // no jump
    QuantizePitchDialog::advanceLastPopup(there * 300.0f - 2.0f);
    CHECK(QuantizePitchDialog::lastPopupShown() > 0.0f);
    QuantizePitchDialog::advanceLastPopup(2.0f);
    CHECK(QuantizePitchDialog::lastPopupShown() == 0.0f);
    settle();
    CHECK(popupsIn(parent) == 0);
    // Opened again while it goes: the old one gone at once, one popup.
    open(parent);
    QuantizePitchDialog::advanceLastPopup(300.0f);
    QuantizePitchDialog::dismissPopup();
    QuantizePitchDialog::advanceLastPopup(30.0f);
    open(parent);
    CHECK(popupsIn(parent) == 1 && completions == 5);
    QuantizePitchDialog::advanceLastPopup(300.0f);
    settle();
    CHECK(popupsIn(parent) == 1 && QuantizePitchDialog::lastPopupShown() == 1.0f);
    QuantizePitchDialog::dismissPopup();
    QuantizePitchDialog::advanceLastPopup(300.0f);
    settle();
    CHECK(popupsIn(parent) == 0);

    // Reduce Motion: in place, faded in and out over 150 ms.
    motion::stillWanted() = [] { return true; };
    open(parent);
    popup = QuantizePitchDialog::lastPopup();
    CHECK(popup->getY() == 0 && popup->getAlpha() == 0.0f);
    QuantizePitchDialog::advanceLastPopup(75.0f);
    CHECK(popup->getY() == 0 && std::abs(popup->getAlpha() - 0.5f) < 0.01f);
    QuantizePitchDialog::advanceLastPopup(75.0f);
    CHECK(popup->getAlpha() == 1.0f);
    QuantizePitchDialog::dismissPopup();
    QuantizePitchDialog::advanceLastPopup(150.0f);
    settle();
    CHECK(popupsIn(parent) == 0);
    motion::stillWanted() = [] { return false; };
    QuantizePitchDialog::setSlidesWhenHidden(false);

    std::puts("QuantizePitchDialogTests passed");
    return 0;
}
