#pragma once

#include "../JuceHeader.h"
#include "Project.h"
#include "Session.h"

/**
 * A session to and from its own file (spec section 15, the track list): the
 * file that strings the tracks together. It is small - links and levels. An
 * editable track's notes stay in its track file (.pitchnet,
 * ProjectSerializer), which the plug-in opens as it always did.
 *
 * Every link is written twice: the path from the session file's folder, and
 * the absolute path. Read back, the first is tried first - a folder moved
 * whole (the session with its tracks and audio) still finds everything -
 * then the second, which finds what stayed put when only the session file
 * moved.
 */
class SessionSerializer
{
public:
    // 1: tracks (id, kind, name, the two paths, level, mute, solo, colour;
    // a reference track's rate, channels, length and "aligned") and the
    // wizard's accompaniment ("instrumental").
    // 2: the song's key ("key": root, mode, confirmed, changes in seconds on
    // the timeline; not written while no track has given one) and the lead
    // edited last ("activeTrack"); the A4 reference, tempo, time signature,
    // grid and ruler's count ("settings", written once a lead has given
    // them); the project's length as the user set it ("lengthSeconds", not
    // written while it follows the content). A format 1 file reads with
    // none of these. The left and right locators and the cycle ("locators",
    // once set).
    static constexpr int FORMAT_VERSION = 2;

    /** The session file's extension, without the dot. */
    static juce::String extension() { return "pitchnetproj"; }
    static bool isSessionFile(const juce::File& file) { return file.hasFileExtension(extension()); }

    /**
     * `folder` is where the session file is (or will be): links are written
     * relative to it. With none given - a session not saved yet, compared
     * with itself to see whether it changed - only the absolute paths are.
     */
    static juce::var toJson(const Session& session, const juce::File& folder);

    /** False for what is not a session, or one a later build wrote. */
    static bool fromJson(Session& session, const juce::var& json, const juce::File& folder);

    static bool saveToFile(const Session& session, const juce::File& file);

    /** Reads the file and remembers it as the session's own. */
    static bool loadFromFile(Session& session, const juce::File& file);

    /**
     * Where a link points now: the relative path under `folder` if a file
     * is there, else the absolute path if a file is there. With neither
     * found, where it was last known to be (the absolute path, or the
     * relative one when that is all there is) - the caller sees it missing.
     */
    static juce::File resolve(const juce::String& relativePath, const juce::String& absolutePath,
                              const juce::File& folder);

    /** `file` from `folder`, with forward slashes; empty when either is not given. */
    static juce::String relativeLink(const juce::File& file, const juce::File& folder);

    /**
     * A track file opened by itself: a session not saved yet, with that one
     * editable track. A project written before the track list kept its
     * accompaniment in the track file; it becomes a reference track - level,
     * "aligned" and all, muted where it did not play along - and the
     * wizard's accompaniment.
     */
    static Session fromProject(const Project& project);
};
