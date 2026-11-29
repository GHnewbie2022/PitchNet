#pragma once

#include "../../JuceHeader.h"

/**
 * The standalone window's title (the user, 2026-11-30: the project's name in
 * the title bar - the toolbar had grown too full to show it whole): the
 * multi-track project file's name with its extension (the user, the same
 * day: which kind of file it is); else the track file's; a recording open
 * but not saved yet: `untitled`; nothing open: nothing.
 */
namespace windowtitle
{
inline juce::String text(const juce::File &sessionFile, const juce::File &trackFile, bool somethingOpen,
                         const juce::String &untitled)
{
  if (sessionFile != juce::File{})
    return sessionFile.getFileName();
  if (trackFile != juce::File{} && trackFile.hasFileExtension("pitchnet"))
    return trackFile.getFileName();
  return somethingOpen ? untitled : juce::String();
}
} // namespace windowtitle
