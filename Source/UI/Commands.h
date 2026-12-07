#pragma once

#include "../JuceHeader.h"

/**
 * Centralized command IDs for PitchNet.
 * 
 * IDs start at 0x2000 to avoid conflicts with JUCE's StandardApplicationCommandIDs.
 * JUCE reserves 0x0001-0x0FFF for internal use.
 */
namespace CommandIDs
{
    enum
    {
        // File Menu Commands (0x2000-0x200F)
        openFile            = 0x2001,
        saveProject         = 0x2002,
        saveProjectAs       = 0x2006,
        relinkRecording     = 0x2007,
        showWizard          = 0x2008,
        projectLength       = 0x2009,
        exportAudio         = 0x2003,
        exportMidi          = 0x2004,
        quit                = 0x2005,
        
        // Edit Menu Commands (0x2010-0x201F)
        undo                = 0x2010,
        redo                = 0x2011,
        selectAll           = 0x2012,
        locatorsToClip      = 0x2013, // the standalone: the locators to the accompaniment's clip (P)
        toggleSnap          = 0x2014, // Snap on or off: the loop range and warp anchors to the grid (J)
        soloEditedTrack     = 0x2015, // the standalone: the track being edited, soloed or not (S)
        muteEditedTrack     = 0x2016, // the standalone: the track being edited, muted or not (M)
        toggleMetronome     = 0x2017, // the standalone: the click while playing, on or off (C)
        barAtPlayhead       = 0x2018, // the standalone: bar N starts at the playhead (the grid moves)
        
        // View Menu Commands (0x2020-0x202F)
        showDeltaPitch      = 0x2020,
        showBasePitch       = 0x2021,
        showSettings        = 0x2022,
        showAbout           = 0x2023,
        showPolyphonicLab   = 0x2024,
        
        // Transport Commands (0x2030-0x203F)
        playPause           = 0x2030,
        stop                = 0x2031,
        goToStart           = 0x2032,
        goToEnd             = 0x2033,
        
        // Edit Mode Commands (0x2040-0x204F)
        activateMainTool    = 0x2042,
        activateSplitTool   = 0x2043,
        activatePitchShaperTool  = 0x2044,
        // 0x2045 was the Timing tool, folded into the Warp tool.
        activateWarpTool    = 0x2046,
        
        // Pitch Tool Commands (0x2050-0x205F)
        fourierFilter       = 0x2050,

        // View Commands (0x2060-0x206F)
        zoomInHorizontal    = 0x2060,
        zoomOutHorizontal   = 0x2061,
        zoomInVertical      = 0x2062,
        zoomOutVertical     = 0x2063,
        zoomToSelection     = 0x2064,
        zoomToFullLength    = 0x2065,

        // Debug recording (0x2070-0x207F)
        debugMark           = 0x2070,
        // The frame monitor and its test (FrameMonitor.h, FrameRateScript.h)
        frameMonitor        = 0x2071,
        frameRateTest       = 0x2072
    };
}
