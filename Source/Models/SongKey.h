#pragma once

#include "Project.h"

#include <vector>

/**
 * The key of a whole song (multi-lead plan, spec section 15): one for every
 * lead track of a session, kept in the session file.
 *
 * A change of key stands on the timeline, in seconds - where the
 * accompaniment and every reference track are, and where it stays when a
 * lead is stretched. Each lead's Project keeps its own copy in frames of its
 * own recording (KeyChange::sourceFrame), which everything that reads a key
 * reads as before; songkey (SongKeyEdits.h) turns one into the other.
 */
struct SongKeyChange
{
    double seconds = 0.0; // on the timeline; > 0
    int root = 0;         // 0..11
    ScaleMode mode = ScaleMode::Major;

    bool operator==(const SongKeyChange& other) const
    {
        return seconds == other.seconds && root == other.root && mode == other.mode;
    }
    bool operator!=(const SongKeyChange& other) const { return !(*this == other); }
};

struct SongKey
{
    bool set = false;       // no track has given a key yet
    bool confirmed = false; // the user confirmed it (the wizard, or a flag)
    int root = 0;           // the first stretch's tonic, 0..11
    ScaleMode mode = ScaleMode::Major;
    std::vector<SongKeyChange> changes; // by seconds, rising

    bool operator==(const SongKey& other) const
    {
        return set == other.set && confirmed == other.confirmed && root == other.root &&
               mode == other.mode && changes == other.changes;
    }
    bool operator!=(const SongKey& other) const { return !(*this == other); }
};
