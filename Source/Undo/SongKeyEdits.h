#pragma once

#include "KeyFlagEdits.h"
#include "../Models/SongKey.h"

#include <algorithm>
#include <cmath>
#include <vector>

/**
 * The song's key (SongKey, in seconds on the timeline) and a lead's copy of
 * it (its Project, in frames of its own recording): the one made from the
 * other, and which wins when they meet (multi-lead plan, section 2.1).
 */
namespace songkey
{
/** One frame on the timeline, in seconds (11.61 ms). */
inline double frameSeconds() { return static_cast<double>(HOP_SIZE) / SAMPLE_RATE; }

/** The key `project` holds, its changes where they play on the timeline.
 *  A project with no tonic gives none (set false). */
inline SongKey fromProject(const Project& project)
{
    SongKey key;
    if (project.getScaleRootNote() < 0)
        return key;
    key.set = true;
    key.confirmed = project.isKeyConfirmed();
    key.root = project.getScaleRootNote();
    key.mode = project.getPreferredScaleMode();
    for (const auto& change : project.getKeyChanges())
        key.changes.push_back({keyflags::secondsOfSourceFrame(project.getAudioData(), change.sourceFrame),
                               change.root, change.mode});
    return key;
}

/** The changes of `key` in frames of `project`'s recording. A change within
 *  a frame of one the project has already (same root and mode) keeps that
 *  one's frame, so going to seconds and back does not drift; one past the
 *  end of where this recording plays is left out (it is not sung there). */
inline std::vector<KeyChange> framesFor(const SongKey& key, const Project& project)
{
    const auto& audio = project.getAudioData();
    const int frames = keyflags::sourceFrames(audio);
    const double end = keyflags::secondsOfSourceFrame(audio, frames);
    std::vector<KeyChange> out;
    for (const auto& change : key.changes)
    {
        if (change.seconds >= end)
            continue;
        int frame = -1;
        for (const auto& had : project.getKeyChanges())
            if (had.root == change.root && had.mode == change.mode &&
                std::abs(keyflags::secondsOfSourceFrame(audio, had.sourceFrame) - change.seconds) <=
                    frameSeconds())
            {
                frame = had.sourceFrame;
                break;
            }
        if (frame < 0)
        {
            // Rounded in the recording itself: through a whole timeline frame
            // first, a stretched lead would be off by more than a frame.
            const double timeline = change.seconds / frameSeconds();
            frame = static_cast<int>(std::lround(
                audio.warpMap.isIdentity() ? timeline : audio.warpMap.sourceAt(timeline)));
        }
        const int low = keyflags::kMinGapFrames;
        const int high = std::max(low, frames - keyflags::kMinGapFrames);
        out.push_back({std::clamp(frame, low, high), change.root, change.mode});
    }
    return out;
}

/** Gives `project` the song's key. Returns whether the project changed:
 *  one already in that key is left as it is (and not marked modified). */
inline bool applyTo(const SongKey& key, Project& project)
{
    if (!key.set)
        return false;
    const auto state = KeyState::confirmed(project, key.root, framesFor(key, project), key.mode);
    // KeyState::applyTo marks the project modified even when nothing differs.
    if (state == KeyState::of(project) && project.isKeyConfirmed() == key.confirmed)
        return false;
    state.applyTo(project);
    project.setKeyConfirmed(key.confirmed);
    return true;
}

/** The same key: tonic, mode, confirmed, and each change's key with its
 *  place within a frame. (A lead stretched to more than its length plays
 *  a frame of its recording over more than one timeline frame: going to
 *  its frames and back can move a change by most of a frame.) */
inline bool same(const SongKey& a, const SongKey& b)
{
    if (a.set != b.set)
        return false;
    if (!a.set)
        return true;
    if (a.root != b.root || a.mode != b.mode || a.confirmed != b.confirmed ||
        a.changes.size() != b.changes.size())
        return false;
    for (size_t i = 0; i < a.changes.size(); ++i)
        if (a.changes[i].root != b.changes[i].root || a.changes[i].mode != b.changes[i].mode ||
            std::abs(a.changes[i].seconds - b.changes[i].seconds) > frameSeconds())
            return false;
    return true;
}

enum class Merge
{
    takeProject, // the session takes the key of the project coming in
    keepSession  // the project coming in takes the session's
};

/** A project joins a session (opened, analysed, dropped in): the session
 *  takes its key if it has none yet, or if only the project's was
 *  confirmed; otherwise the session's stands. */
inline Merge mergeRule(const SongKey& sessionKey, const Project& incoming)
{
    if (!sessionKey.set)
        return Merge::takeProject;
    if (!sessionKey.confirmed && incoming.isKeyConfirmed())
        return Merge::takeProject;
    return Merge::keepSession;
}
} // namespace songkey
