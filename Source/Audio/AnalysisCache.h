#pragma once

#include "../JuceHeader.h"
#include "../Models/Project.h"
#include "RecordingChange.h"

#include <memory>

/**
 * A recording's analysis kept, so it is not done again (the user,
 * 2026-11-29: a WAV opened from the recent files took 10 s, a track file
 * under 1 s). Standalone only (EditorController::setAnalysisCacheFolder;
 * the plug-in never sets a folder).
 *
 * Each analysis is a track file that links its recording, as the App saves
 * one (ProjectSerializer::saveToFile): no audio, about 1.6 MB for a
 * 4-minute lead. It is named by the recording's SHA-256 and what the
 * analysis depends on (`settings`: the pitch detector, the device, this
 * cache's format and the App's build), so a recording changed, another
 * detector or another build analyses again. Opened as a track file is
 * (recordingchange::openLinked), it is the project the analysis gave, not
 * yet saved anywhere.
 */
namespace analysiscache
{
/** Bumped when what is kept changes. */
inline constexpr int kFormat = 1;
/** Analyses kept; the ones opened longest ago go first. */
inline constexpr int kKept = 100;

/** Where the analysis of the recording with `audioSha256` is kept. */
juce::File fileFor(const juce::File &folder, const juce::String &audioSha256, const juce::String &settings);

/** Keeps `project` (just analysed, its recording known) at `file`; then
 *  no more than kKept in its folder. False if it could not be written. */
bool store(const Project &project, const juce::File &file);

/** The analysis kept at `file` for `recording`, opened as a track file is;
 *  null when there is none, it cannot be read, or it does not fit the
 *  recording as it is now. `progress` as recordingchange::openLinked. */
std::unique_ptr<Project> load(const juce::File &file, const juce::File &recording,
                              const recordingchange::Progress &progress = {});

/** Keeps the `kept` opened last in `folder`. */
void prune(const juce::File &folder, int kept = kKept);
} // namespace analysiscache
