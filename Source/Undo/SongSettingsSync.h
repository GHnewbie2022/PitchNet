#pragma once

#include "../Models/Session.h"
#include "../Models/SongSettings.h"

#include <cmath>

/** The song's settings (SongSettings) and a lead's copy of them. */
namespace songsettings
{
inline SongSettings fromProject(const Project& project)
{
    SongSettings settings;
    settings.set = true;
    settings.pitchReferenceHz = project.getPitchReferenceHz();
    settings.tempoBpm = project.getTimelineTempoBpm();
    settings.beatNumerator = project.getTimelineBeatNumerator();
    settings.beatDenominator = project.getTimelineBeatDenominator();
    settings.gridDivision = project.getTimelineGridDivision();
    settings.displayMode = project.getTimelineDisplayMode();
    return settings;
}

/** The same settings (the tempo within a millionth of a beat per minute). */
inline bool same(const SongSettings& a, const SongSettings& b)
{
    if (a.set != b.set)
        return false;
    if (!a.set)
        return true;
    return a.pitchReferenceHz == b.pitchReferenceHz && std::abs(a.tempoBpm - b.tempoBpm) < 1.0e-6 &&
           a.beatNumerator == b.beatNumerator && a.beatDenominator == b.beatDenominator &&
           a.gridDivision == b.gridDivision && a.displayMode == b.displayMode;
}

/** Gives `project` the song's settings; whether it changed (a project
 *  already with them is not marked modified). */
inline bool applyTo(const SongSettings& settings, Project& project)
{
    if (!settings.set || same(settings, fromProject(project)))
        return false;
    project.setPitchReferenceHz(settings.pitchReferenceHz);
    project.setTimelineTempoBpm(settings.tempoBpm);
    project.setTimelineBeatSignature(settings.beatNumerator, settings.beatDenominator);
    project.setTimelineGridDivision(settings.gridDivision);
    project.setTimelineDisplayMode(settings.displayMode);
    return true;
}

/** A lead joins the session: the session's settings if it has any, else
 *  the lead's become the session's. Whether the lead changed. */
inline bool adopt(Session& session, Project& project)
{
    if (!session.getSettings().set)
    {
        session.setSettings(fromProject(project));
        return false;
    }
    return applyTo(session.getSettings(), project);
}
} // namespace songsettings
