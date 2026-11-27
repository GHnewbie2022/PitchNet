#pragma once

#include "DropSort.h"
#include "../../Audio/KeyFinder/KeyFinder.h"
#include "../../Audio/WarpLayer.h"
#include "../../Models/Project.h"
#include "../../Models/Session.h"
#include "../../Undo/KeyChangeAction.h"
#include "../../Utils/Constants.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <tuple>
#include <utility>
#include <vector>

/**
 * The wizard (spec section 15), without its window: which files it has been
 * given and whether it may go on, the stretches of the key check with their
 * two candidates and the user's choice, and the key that is written to the
 * project when the user confirms. The overlay shows this and the window
 * acts on it; the tests drive it as they do.
 *
 * Entered two ways. Fresh (the welcome screen's guided mode): how many
 * leads the song has, a recording for each and the accompaniment are
 * chosen (multi-lead plan, section 2.7), and the user ticks that they start
 * at the same place - asked once a file, on the page the files are chosen on,
 * before anything is analysed (a length says nothing: 晚餐歌's two files are
 * 0.6 s apart in length and aligned). From a project that is open: the
 * recording is the project's; the accompaniment is the one it links, asked
 * about only if it was never confirmed, or none - then the key is found from
 * the voice alone.
 */
namespace wizard
{
enum class Page { files, analysing, keyCheck, nextStep };

/**
 * A stretch of the song in one key: the two likeliest keys, the one chosen,
 * and the mode it is read in. The keys are sets of seven notes, each named
 * by the root of its major scale (0 = C); the mode says which of those
 * notes is home - C major's notes in mixolydian are G mixolydian. Each
 * stretch has its own mode: a song in C major may pass through C mixolydian
 * (F major's notes) and come back.
 */
struct Stretch
{
    double startSeconds = 0.0, endSeconds = 0.0;
    int first = 0, second = 0; // major roots, 0 = C
    int chosen = 0;            // a major root
    ScaleMode mode = ScaleMode::Major;
};

/** Where a mode's tonic lies above the root of the major scale of the same
 *  notes: A minor is C major's notes from 9 up. The modes that are not a
 *  major scale's notes (harmonic and melodic minor, blues, phrygian
 *  dominant) are taken by the major scale nearest to them; whole tone has
 *  none and stays on the root. */
inline int tonicOffset(ScaleMode mode)
{
    switch (mode)
    {
    case ScaleMode::Minor:
    case ScaleMode::HarmonicMinor:
    case ScaleMode::MelodicMinor:
    case ScaleMode::MinorPentatonic:
    case ScaleMode::Blues: return 9;
    case ScaleMode::Dorian: return 2;
    case ScaleMode::Phrygian:
    case ScaleMode::PhrygianDominant: return 4;
    case ScaleMode::Lydian: return 5;
    case ScaleMode::Mixolydian: return 7;
    case ScaleMode::Locrian: return 11;
    default: return 0;
    }
}

class Model
{
public:
    /** A stretch's keys are the major roots of their seven notes; what is
     *  shown, heard and written to the project is its mode's tonic. The
     *  analysis says major or minor, for the whole song; any other mode is
     *  the user's choice, stretch by stretch. */
    static int tonicOf(int majorRoot, ScaleMode mode)
    {
        return ((majorRoot + tonicOffset(mode)) % 12 + 12) % 12;
    }
    static int majorRootOf(int tonic, ScaleMode mode)
    {
        return ((tonic - tonicOffset(mode)) % 12 + 12) % 12;
    }
    /** The tonic of the key a stretch is in. */
    static int tonicOf(const Stretch& stretch) { return tonicOf(stretch.chosen, stretch.mode); }

    /** No change of key nearer than this to another, or to either end. */
    static constexpr double kMinStretchSeconds = 1.0;

    bool existingProject = false; // the voices are the open project's leads
    /** A new project's recordings, one a lead: as many as the song has. */
    std::vector<juce::File> voices{juce::File{}};
    /** Each one's role (several files dropped at once are sorted; the user
     *  can change it on the page): only how its row is named. */
    std::vector<VoiceRole> roles{VoiceRole::lead};
    /** The open project's leads (those with something in them), by name. */
    std::vector<juce::String> existingVoiceNames;
    /** A recording chosen for one of them, to be analysed into it in place
     *  of what it has (the user, 2026-11-27); none: it stays. */
    std::vector<juce::File> replacements;

    void replaceVoice(int index, const juce::File& file)
    {
        if (index < 0 || index >= static_cast<int>(existingVoiceNames.size()))
            return;
        replacements.resize(existingVoiceNames.size());
        replacements[static_cast<size_t>(index)] = file;
    }
    bool replacesAny() const
    {
        return std::any_of(replacements.begin(), replacements.end(),
                           [](const juce::File& file) { return file != juce::File{}; });
    }
    juce::File backing;           // the accompaniment; none: the voice alone
    bool aligned = false;         // the user's tick for these two files
    Page page = Page::files;

    /** A reference track of the session that may be the accompaniment. */
    struct Reference
    {
        juce::String id;
        juce::String name;
        juce::File file;
        bool aligned = false; // said of it before
    };
    std::vector<Reference> references; // those that have a file, in the list's order
    juce::String backingTrackId;       // the one of them that is the accompaniment; empty: a file chosen here, or none
    bool offersReferences = false;     // the files page lists them to choose from

    static Model fresh() { return {}; }

    /**
     * For the project that is open: its voice is the session's editable
     * track; its accompaniment is the reference track the session names,
     * with what was said of that track's alignment. The reference tracks
     * are offered to choose from when there are two or more - or one that
     * the session does not name.
     */
    static Model forSession(const Session& session)
    {
        Model model;
        model.existingProject = true;
        for (const auto& track : session.getTracks())
        {
            if (track.isReference() && track.hasFile())
                model.references.push_back({track.id,
                                            track.name.isNotEmpty() ? track.name
                                                                    : track.file.getFileNameWithoutExtension(),
                                            track.file, track.aligned});
        }
        if (const auto* instrumental = session.instrumental(); instrumental != nullptr && instrumental->hasFile())
            model.chooseReference(instrumental->id);
        model.offersReferences = model.references.size() >= 2 ||
                                 (model.references.size() == 1 && model.backingTrackId.isEmpty());
        return model;
    }

    int voiceCount() const { return static_cast<int>(voices.size()); }

    /** The song has `count` leads (1 or more): those chosen stay, as far as
     *  they go. */
    void setVoiceCount(int count)
    {
        voices.resize(static_cast<size_t>(std::max(1, count)));
        roles.resize(voices.size(), VoiceRole::lead);
    }

    VoiceRole roleOf(int index) const
    {
        return index >= 0 && index < static_cast<int>(roles.size()) ? roles[static_cast<size_t>(index)]
                                                                      : VoiceRole::lead;
    }
    void toggleRole(int index)
    {
        if (index >= 0 && index < static_cast<int>(roles.size()))
            roles[static_cast<size_t>(index)] =
                roles[static_cast<size_t>(index)] == VoiceRole::lead ? VoiceRole::harmony : VoiceRole::lead;
    }
    /** Its row's number among those of its role (lead 1, lead 2, harmony 1). */
    int numberInRole(int index) const
    {
        int number = 0;
        for (int i = 0; i <= index && i < static_cast<int>(roles.size()); ++i)
            number += roles[static_cast<size_t>(i)] == roleOf(index) ? 1 : 0;
        return number;
    }

    /** Several files dropped at once, sorted (DropSort.h): the leads and
     *  harmonies in their rows, the accompaniment (none: as it was). */
    void takeSorted(const std::vector<DroppedFile>& files, const DropSorted& sorted)
    {
        if (!sorted.voices.empty())
        {
            voices.clear();
            roles = sorted.roles;
            for (const int i : sorted.voices)
                voices.push_back(files[static_cast<size_t>(i)].file);
        }
        if (sorted.accompaniment >= 0)
            setBacking(files[static_cast<size_t>(sorted.accompaniment)].file);
    }

    void setVoice(int index, const juce::File& file)
    {
        if (index >= 0 && index < voiceCount())
            voices[static_cast<size_t>(index)] = file;
    }

    /** Two leads given the same file, or one the accompaniment's (a new
     *  project's leads, or those chosen for an open one's). */
    bool voicesClash() const
    {
        const auto& chosen = existingProject ? replacements : voices;
        for (size_t i = 0; i < chosen.size(); ++i)
        {
            if (chosen[i] == juce::File{})
                continue;
            if (chosen[i] == backing)
                return true;
            for (size_t j = i + 1; j < chosen.size(); ++j)
                if (chosen[j] == chosen[i])
                    return true;
        }
        return false;
    }

    /** The first lead with no recording yet; -1 with every one chosen. */
    int firstVoiceMissing() const
    {
        for (size_t i = 0; i < voices.size(); ++i)
            if (voices[i] == juce::File{})
                return static_cast<int>(i);
        return -1;
    }

    /** One of the session's reference tracks as the accompaniment: what was
     *  said of its alignment comes with it. */
    bool chooseReference(const juce::String& id)
    {
        for (const auto& reference : references)
            if (reference.id == id)
            {
                backing = reference.file;
                aligned = reference.aligned;
                backingTrackId = id;
                return true;
            }
        return false;
    }

    /** No accompaniment: the key is found from the voice alone. */
    void chooseNone()
    {
        backing = juce::File{};
        aligned = false;
        backingTrackId.clear();
    }

    /** A file chosen here. One a reference track already is, is that track;
     *  another has not been said to be aligned. */
    void setBacking(const juce::File& file)
    {
        if (file == backing)
            return;
        for (const auto& reference : references)
            if (reference.file == file)
            {
                chooseReference(reference.id);
                return;
            }
        backing = file;
        aligned = false;
        backingTrackId.clear();
    }

    bool hasBacking() const { return backing != juce::File{}; }

    /** The files page may go on. A new project needs every lead's
     *  recording - none twice, none the accompaniment - the accompaniment
     *  and the tick; an open one needs the tick only if it has an
     *  accompaniment. */
    bool canAnalyse() const
    {
        if (existingProject)
            return !voicesClash() && (!hasBacking() || aligned);
        return firstVoiceMissing() < 0 && !voicesClash() && hasBacking() && aligned;
    }

    /** An open project whose accompaniment was confirmed before: there is
     *  nothing to ask, and the wizard goes straight to the analysis. */
    bool nothingToAsk() const { return existingProject && hasBacking() && aligned; }

    // ---- the key check

    void setResult(const keyfinder::Result& found)
    {
        result = found;
        const auto mode = found.minor ? ScaleMode::Minor : ScaleMode::Major;
        stretches.clear();
        for (const auto& s : found.stretches)
            stretches.push_back({s.startSeconds, s.endSeconds, s.key, s.second, s.key, mode});
    }

    const keyfinder::Result& getResult() const { return result; }
    const std::vector<Stretch>& getStretches() const { return stretches; }
    double duration() const { return stretches.empty() ? 0.0 : stretches.back().endSeconds; }

    int stretchAt(double seconds) const
    {
        for (size_t i = 0; i < stretches.size(); ++i)
            if (seconds < stretches[i].endSeconds)
                return static_cast<int>(i);
        return static_cast<int>(stretches.size()) - 1;
    }

    /** A stretch of a key confirmed before: where it starts (seconds), the
     *  tonic and the mode. */
    struct Span
    {
        double startSeconds = 0.0;
        int root = 0;
        ScaleMode mode = ScaleMode::Major;
    };

    /**
     * The key the project was confirmed in before, in place of the
     * analysis's own stretches: `spans` in order (the first from 0). Each
     * keeps the two candidates the evidence gives for its span; its own key
     * and mode are what is chosen. A stretch too short to stand is left out.
     */
    void adopt(const std::vector<Span>& spans)
    {
        if (spans.empty() || stretches.empty())
            return;
        const double end = duration();
        std::vector<Stretch> adopted;
        for (size_t i = 0; i < spans.size(); ++i)
        {
            const double start = i == 0 ? 0.0 : spans[i].startSeconds;
            const double stop = i + 1 < spans.size() ? spans[i + 1].startSeconds : end;
            if (stop - start < kMinStretchSeconds)
                continue;
            const auto like = stretches[static_cast<size_t>(stretchAt(start))];
            const auto two = candidates(start, stop, like);
            // The root given is the mode's tonic. A mode that is no scale: major.
            const auto mode = spans[i].mode == ScaleMode::None || spans[i].mode == ScaleMode::Chromatic
                                  ? ScaleMode::Major
                                  : spans[i].mode;
            adopted.push_back({start, stop, two.first, two.second, majorRootOf(spans[i].root, mode), mode});
        }
        if (!adopted.empty())
        {
            adopted.front().startSeconds = 0.0;
            adopted.back().endSeconds = end;
            for (size_t i = 0; i + 1 < adopted.size(); ++i)
                adopted[i].endSeconds = adopted[i + 1].startSeconds;
            stretches = std::move(adopted);
        }
    }

    void choose(int index, int root)
    {
        if (index >= 0 && index < static_cast<int>(stretches.size()))
            stretches[static_cast<size_t>(index)].chosen = (root % 12 + 12) % 12;
    }

    /** Stretch `index` read in `mode`: its seven notes stay, its tonic is
     *  the mode's. The other stretches are not touched. */
    void setMode(int index, ScaleMode mode)
    {
        if (index >= 0 && index < static_cast<int>(stretches.size()) && mode != ScaleMode::None &&
            mode != ScaleMode::Chromatic)
            stretches[static_cast<size_t>(index)].mode = mode;
    }

    /** Stretch `index` in the key on `tonic`, in the mode it has. */
    void chooseTonic(int index, int tonic)
    {
        if (index >= 0 && index < static_cast<int>(stretches.size()))
            choose(index, majorRootOf(tonic, stretches[static_cast<size_t>(index)].mode));
    }

    /**
     * The two keys the evidence likes best between two times: the windows
     * whose middle lies there, their costs added (KeyFinder.h). With no
     * window there, the stretch `like` is of.
     */
    std::pair<int, int> candidates(double startSeconds, double endSeconds, const Stretch& like) const
    {
        std::array<double, 12> cost{};
        int windows = 0;
        for (size_t i = 0; i < result.windows.size(); ++i)
        {
            const double start = result.windows[i].startSeconds;
            const double end = i + 1 < result.windows.size() ? result.windows[i + 1].startSeconds
                                                             : start + keyfinder::kWindowSeconds;
            const double middle = 0.5 * (start + end);
            if (middle < startSeconds || middle >= endSeconds)
                continue;
            for (size_t r = 0; r < 12; ++r)
                cost[r] += result.windows[i].cost[r];
            ++windows;
        }
        if (windows == 0)
            return {like.first, like.second};
        int first = 0;
        for (int r = 1; r < 12; ++r)
            if (cost[static_cast<size_t>(r)] < cost[static_cast<size_t>(first)])
                first = r;
        int second = first == 0 ? 1 : 0;
        for (int r = 0; r < 12; ++r)
            if (r != first && cost[static_cast<size_t>(r)] < cost[static_cast<size_t>(second)])
                second = r;
        return {first, second};
    }

    /**
     * A change of key at `seconds`: the stretch there becomes two, each with
     * its own two candidates. The earlier keeps the key chosen; the later
     * starts on its own likeliest. False when it is too near another change
     * or an end.
     */
    bool addChangeAt(double seconds)
    {
        const int index = stretchAt(seconds);
        if (index < 0)
            return false;
        const Stretch whole = stretches[static_cast<size_t>(index)];
        if (seconds - whole.startSeconds < kMinStretchSeconds ||
            whole.endSeconds - seconds < kMinStretchSeconds)
            return false;
        Stretch earlier = whole, later = whole;
        earlier.endSeconds = seconds;
        later.startSeconds = seconds;
        std::tie(earlier.first, earlier.second) = candidates(earlier.startSeconds, earlier.endSeconds, whole);
        std::tie(later.first, later.second) = candidates(later.startSeconds, later.endSeconds, whole);
        later.chosen = later.first;
        stretches[static_cast<size_t>(index)] = earlier;
        stretches.insert(stretches.begin() + index + 1, later);
        return true;
    }

    /** The change of key stretch `index` starts with is taken away: it joins
     *  the stretch before, in that one's key. */
    bool removeChange(int index)
    {
        if (index < 1 || index >= static_cast<int>(stretches.size()))
            return false;
        Stretch joined = stretches[static_cast<size_t>(index - 1)];
        joined.endSeconds = stretches[static_cast<size_t>(index)].endSeconds;
        std::tie(joined.first, joined.second) = candidates(joined.startSeconds, joined.endSeconds, joined);
        stretches[static_cast<size_t>(index - 1)] = joined;
        stretches.erase(stretches.begin() + index);
        return true;
    }

    /** The change stretch `index` starts with, moved to `seconds`: held
     *  kMinStretchSeconds inside its two neighbours. Candidates follow. */
    bool moveChange(int index, double seconds)
    {
        if (index < 1 || index >= static_cast<int>(stretches.size()))
            return false;
        auto& before = stretches[static_cast<size_t>(index - 1)];
        auto& after = stretches[static_cast<size_t>(index)];
        const double low = before.startSeconds + kMinStretchSeconds;
        const double high = after.endSeconds - kMinStretchSeconds;
        if (high < low)
            return false;
        seconds = std::clamp(seconds, low, high);
        before.endSeconds = seconds;
        after.startSeconds = seconds;
        std::tie(before.first, before.second) = candidates(before.startSeconds, before.endSeconds, before);
        std::tie(after.first, after.second) = candidates(after.startSeconds, after.endSeconds, after);
        return true;
    }

    // ---- confirming

    /**
     * The key as the user left it, for `project`: the first stretch's key
     * and mode (KeyState::confirmed), and a change of key wherever a
     * stretch is in another key or mode than the one before it - each with
     * its own tonic and mode - at the frame of the
     * recording that plays where the stretch starts on the timeline (the
     * accompaniment is on the timeline, a change of key is kept on the
     * recording: KeyChange).
     */
    KeyState confirmed(const Project& project) const
    {
        std::vector<KeyChange> changes;
        for (size_t i = 1; i < stretches.size(); ++i)
        {
            if (stretches[i].chosen == stretches[i - 1].chosen && stretches[i].mode == stretches[i - 1].mode)
                continue;
            // The frame nearest to where the stretch starts: a change of
            // key read back from the project (adopt) and confirmed again
            // lands on the frame it was on.
            const int timelineFrame =
                static_cast<int>(std::lround(stretches[i].startSeconds * SAMPLE_RATE / HOP_SIZE));
            changes.push_back({warp::sourceFrameAt(project.getAudioData(), timelineFrame),
                               tonicOf(stretches[i]), stretches[i].mode});
        }
        if (stretches.empty())
            return KeyState::confirmed(project, project.getScaleRootNote(), std::move(changes),
                                       project.getPreferredScaleMode());
        return KeyState::confirmed(project, tonicOf(stretches.front()), std::move(changes),
                                   stretches.front().mode);
    }

private:
    keyfinder::Result result;
    std::vector<Stretch> stretches;
};
} // namespace wizard
