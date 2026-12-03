#pragma once

#include "Project.h"

/**
 * What the whole song shares besides its key (multi-lead plan, section
 * 2.11): the A4 reference, the tempo and the time signature. Kept in the
 * session file; each lead's Project keeps a copy (its MacroParameters),
 * which everything that reads them reads as before (songsettings,
 * SongSettingsSync.h). Not part of the history. What stays each lead's own:
 * its MIDI reference, the grid's on/off (the scale shading). The grid, how
 * the ruler counts and the snapping were here and each lead's until
 * 2026-12-03; they are the user's for every project now (EditPreferences).
 */
struct SongSettings
{
    bool set = false; // no lead has given them yet
    int pitchReferenceHz = 440;
    double tempoBpm = 120.0;
    int beatNumerator = 4;
    int beatDenominator = 4;

    bool operator==(const SongSettings& other) const
    {
        return set == other.set && pitchReferenceHz == other.pitchReferenceHz && tempoBpm == other.tempoBpm &&
               beatNumerator == other.beatNumerator && beatDenominator == other.beatDenominator;
    }
    bool operator!=(const SongSettings& other) const { return !(*this == other); }
};
