#pragma once

#include "Project.h"

/**
 * What the whole song shares besides its key (multi-lead plan, section
 * 2.11): the A4 reference, the tempo, the time signature, the grid and how
 * the ruler counts. Kept in the session file; each lead's Project keeps a
 * copy (its MacroParameters), which everything that reads them reads as
 * before (songsettings, SongSettingsSync.h). Not part of the history.
 * What stays each lead's own: its MIDI reference, its snapping, the grid's
 * on/off (the scale shading).
 */
struct SongSettings
{
    bool set = false; // no lead has given them yet
    int pitchReferenceHz = 440;
    double tempoBpm = 120.0;
    int beatNumerator = 4;
    int beatDenominator = 4;
    TimelineGridDivision gridDivision = TimelineGridDivision::Quarter;
    TimelineDisplayMode displayMode = TimelineDisplayMode::Beats;

    bool operator==(const SongSettings& other) const
    {
        return set == other.set && pitchReferenceHz == other.pitchReferenceHz && tempoBpm == other.tempoBpm &&
               beatNumerator == other.beatNumerator && beatDenominator == other.beatDenominator &&
               gridDivision == other.gridDivision && displayMode == other.displayMode;
    }
    bool operator!=(const SongSettings& other) const { return !(*this == other); }
};
