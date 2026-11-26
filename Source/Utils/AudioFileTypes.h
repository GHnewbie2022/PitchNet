#pragma once

#include "../JuceHeader.h"

/**
 * The audio files the standalone opens - as the voice, as a reference
 * track, from an Open panel or dropped on the window: one list for all of
 * them.
 */
namespace audiofiles
{
inline juce::StringArray extensions()
{
    return {"wav", "aif", "aiff", "flac", "mp3", "m4a", "ogg"};
}

/** For a file chooser: "*.wav;*.aif;..." */
inline juce::String patterns()
{
    juce::StringArray result;
    for (const auto& extension : extensions())
        result.add("*." + extension);
    return result.joinIntoString(";");
}

inline bool isAudioFile(const juce::File& file)
{
    for (const auto& extension : extensions())
        if (file.hasFileExtension(extension))
            return true;
    return false;
}
} // namespace audiofiles
