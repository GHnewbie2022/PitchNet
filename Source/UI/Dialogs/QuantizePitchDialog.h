#pragma once

#include "../../JuceHeader.h"
#include <functional>

namespace QuantizePitchDialog {

// The ranges are the lowest/highest values across the target notes; a
// non-empty range is shown as "low % - high %" until that slider is changed.
// The initial values (the targets' average) position the thumbs.
// Preview arguments: pitch center %, center edited, snap to scale,
// pitch drift %, drift edited. Drift is correction strength: 0% original
// (default), 100% removed. An unedited slider keeps each note's own value.
// The completion callback receives true only when the user explicitly
// confirms the edit. onPreview updates note positions during dragging;
// onRefreshPreview rebuilds curves and requests audio after release (or a non-drag edit).
void showPopup(juce::Component *parent,
               juce::Rectangle<int> anchorBounds,
               juce::Range<float> pitchCenterRange, float initialPitchCenter,
               juce::Range<float> pitchDriftRange, float initialPitchDrift,
               bool initialSnapToScale,
               std::function<void(float, bool, bool, float, bool)> onPreview,
               std::function<void(bool)> onComplete,
               std::function<void()> onRefreshPreview);

// Cancels the active preview, if any, and removes its popup.
void dismissPopup();

// Cancels and closes the popup if one is open and not yet finished, as its
// Cancel button does; returns whether it did. The toolbar's macro button
// uses it so a second press closes the popup instead of reopening it.
bool dismissIfShowing();

// How it comes and goes (motion.md section 3): it slides down from under
// the toolbar (its parent's top edge cuts it) and back up, kSlideMs on the
// shared curve, stepped by the screen's frames; turned round part way, from
// where it is. Reduce Motion: it fades in and out over kStillMs instead.
// Unseen (its parent on no window), it is at its end at once.
constexpr float kSlideMs = 300.0f, kStillMs = 150.0f;
// The popup last shown, open or on its way out (tests).
juce::Component *lastPopup();
// How far it is in: 0 gone, 1 in place (tests).
float lastPopupShown();
// One step of `ms` for the popup last shown (the screen's frames; tests).
void advanceLastPopup(float ms);
// Tests: let it move with its parent on no window.
void setSlidesWhenHidden(bool run);

} // namespace QuantizePitchDialog
