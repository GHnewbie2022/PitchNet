#pragma once

#include "../../JuceHeader.h"
#include "../Wizard/DropSort.h"

#include <vector>

/**
 * What a file given to "+ Add track" becomes (the user, 2026-11-29: one
 * button for both, a voice and an instrumental told apart by the file): a
 * track file (.pitchnet) or a voice is a vocal track - melody or harmony
 * alike - and an accompaniment a reference track, by the wizard's rule
 * (wizard::isAccompaniment: the name, else how seldom it is quiet over the
 * song). Every voice is a vocal track; none is a reference.
 */
namespace trackkind
{
struct Sorted
{
    juce::Array<juce::File> vocals;         // in the order given
    juce::Array<juce::File> accompaniments; // in the order given
};

/** `files` as given, each audio file read (wizard::measure; a track file
 *  as it is, unread); `songBlocks`: the song's length in half seconds
 *  (0: none yet), so that a short file is not taken for an accompaniment
 *  for being one of short files given together. */
inline Sorted sort(const std::vector<wizard::DroppedFile>& files, size_t songBlocks)
{
    size_t longest = songBlocks;
    for (const auto& file : files)
        longest = std::max(longest, file.active.size());
    Sorted sorted;
    for (const auto& file : files)
    {
        const bool trackFile = file.file.hasFileExtension("pitchnet");
        (!trackFile && wizard::isAccompaniment(file, longest) ? sorted.accompaniments : sorted.vocals).add(file.file);
    }
    return sorted;
}
} // namespace trackkind
