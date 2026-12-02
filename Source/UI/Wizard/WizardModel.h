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
#include <optional>
#include <cmath>
#include <tuple>
#include <utility>
#include <map>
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

    /** The locators of a project the wizard made, once its accompaniment
     *  of `samples` at `rate` is read: that, end to end (the user,
     *  2026-11-30: no selecting it and pressing P). None for a project
     *  that was open - its locators are the user's - or no accompaniment. */
    static std::optional<std::pair<double, double>> locatorsFor(bool madeNew, juce::int64 samples, double rate)
    {
        if (!madeNew || samples <= 0 || !(rate > 0.0))
            return std::nullopt;
        return std::make_pair(0.0, static_cast<double>(samples) / rate);
    }

    /** The two keys a stretch's buttons offer: its likeliest, and the second
     *  likeliest - the key chosen in the first's place when it is neither
     *  (from the lists: the user, 2026-11-30, saw A# chosen under two
     *  buttons of C and F; 2026-12-01: the left one, not the right). */
    static std::pair<int, int> shownKeys(const Stretch& stretch)
    {
        if (stretch.chosen == stretch.first || stretch.chosen == stretch.second)
            return {stretch.first, stretch.second};
        return {stretch.chosen, stretch.second};
    }

    /** No change of key nearer than this to another, or to either end. */
    static constexpr double kMinStretchSeconds = 1.0;

    bool existingProject = false; // the voices are the open project's leads
    /** A new project's recordings, each a lead track of the song: singer by
     *  singer (the rows of the files page), their leads, then their
     *  harmonies; those of no one known last. */
    std::vector<juce::File> voices{juce::File{}};
    /** Each one's role: lead, harmony or dubbing (how its row and its track are named). */
    std::vector<VoiceRole> roles{VoiceRole::lead};
    /** Each one's singer, an index into singerNames; -1: not known. */
    std::vector<int> singers{0};
    /** The people who sing the song, each with as many leads and harmonies
     *  as they have, by the name the files gave (empty: none - a song nobody
     *  is named in, or a singer made on the page). Nobody says how many:
     *  the files do (the user, 2026-11-28). */
    std::vector<juce::String> singerNames{juce::String()};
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
    bool tidyTrackNames = true;   // a new project's tracks named by tidyNames (the files page's tick)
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
    int singerCount() const { return static_cast<int>(singerNames.size()); }

    VoiceRole roleOf(int index) const
    {
        return index >= 0 && index < static_cast<int>(roles.size()) ? roles[static_cast<size_t>(index)]
                                                                      : VoiceRole::lead;
    }
    int singerOf(int index) const
    {
        return index >= 0 && index < static_cast<int>(singers.size()) ? singers[static_cast<size_t>(index)] : -1;
    }
    /** Rows whose singer is not known (a drop the names could not place). */
    bool hasUnplaced() const { return std::find(singers.begin(), singers.end(), -1) != singers.end(); }
    /** Its number among its singer's rows of its role (lead 1, lead 2). */
    int numberInRole(int index) const
    {
        int number = 0;
        for (int i = 0; i <= index && i < voiceCount(); ++i)
            number += singerOf(i) == singerOf(index) && roleOf(i) == roleOf(index) ? 1 : 0;
        return number;
    }
    /** How many rows its singer has of its role. */
    int countInRole(int index) const
    {
        int count = 0;
        for (int i = 0; i < voiceCount(); ++i)
            count += singerOf(i) == singerOf(index) && roleOf(i) == roleOf(index) ? 1 : 0;
        return count;
    }
    int rowsOfSinger(int singer) const
    {
        return static_cast<int>(std::count(singers.begin(), singers.end(), singer));
    }

    /** What a row's menu offers (its name, pressed: the user, 2026-11-27). */
    struct RowChoice
    {
        enum class Kind { lead, harmony, dubbing, singer, newSinger, addLead, addHarmony, addDubbing, remove };
        Kind kind = Kind::lead;
        int singer = -1; // Kind::singer: the one it goes to
    };

    bool canChoose(int index, RowChoice choice) const
    {
        if (existingProject || index < 0 || index >= voiceCount())
            return false;
        const int singer = singerOf(index);
        switch (choice.kind)
        {
        case RowChoice::Kind::lead:
            return roleOf(index) != VoiceRole::lead;
        case RowChoice::Kind::harmony:
        case RowChoice::Kind::dubbing:
            // A singer's only lead stays one.
            return roleOf(index) != (choice.kind == RowChoice::Kind::harmony ? VoiceRole::harmony : VoiceRole::dubbing) &&
                   (roleOf(index) != VoiceRole::lead || singer < 0 || countInRole(index) > 1);
        case RowChoice::Kind::singer:
            return choice.singer >= 0 && choice.singer < singerCount() && choice.singer != singer;
        case RowChoice::Kind::newSinger:
            // Not a singer's only row: that would be the same singer again.
            return singer < 0 || rowsOfSinger(singer) > 1;
        case RowChoice::Kind::addLead:
        case RowChoice::Kind::addHarmony:
        case RowChoice::Kind::addDubbing:
            return singer >= 0;
        case RowChoice::Kind::remove:
            return voiceCount() > 1; // the page keeps a row
        }
        return false;
    }

    /** False, and nothing changes, when it is not on offer. A singer left
     *  with no row is no longer one. */
    bool applyRowChoice(int index, RowChoice choice)
    {
        if (!canChoose(index, choice))
            return false;
        const auto i = static_cast<size_t>(index);
        switch (choice.kind)
        {
        case RowChoice::Kind::lead: roles[i] = VoiceRole::lead; break;
        case RowChoice::Kind::harmony: roles[i] = VoiceRole::harmony; break;
        case RowChoice::Kind::dubbing: roles[i] = VoiceRole::dubbing; break;
        case RowChoice::Kind::singer: singers[i] = choice.singer; break;
        case RowChoice::Kind::newSinger:
            singerNames.push_back({});
            singers[i] = singerCount() - 1;
            break;
        case RowChoice::Kind::addLead:
        case RowChoice::Kind::addHarmony:
        case RowChoice::Kind::addDubbing:
            voices.push_back({});
            roles.push_back(choice.kind == RowChoice::Kind::addLead      ? VoiceRole::lead
                            : choice.kind == RowChoice::Kind::addHarmony ? VoiceRole::harmony
                                                                         : VoiceRole::dubbing);
            singers.push_back(singers[i]);
            break;
        case RowChoice::Kind::remove: eraseRow(i); break;
        }
        settle();
        return true;
    }

    /** Several files dropped at once, sorted (DropSort.h): the rows are
     *  theirs, and the accompaniment (none: as it was). A singer with no
     *  lead among them is given an empty lead row to fill. */
    void takeSorted(const std::vector<DroppedFile>& files, const DropSorted& sorted)
    {
        for (const auto& file : files)
            keepPeaks(file.file, file.peaks);
        singerNames = sorted.singerNames;
        if (singerNames.empty())
            singerNames.resize(1);
        voices.clear();
        roles.clear();
        singers.clear();
        for (size_t n = 0; n < sorted.voices.size(); ++n)
        {
            voices.push_back(files[static_cast<size_t>(sorted.voices[n])].file);
            roles.push_back(sorted.roles[n]);
            singers.push_back(sorted.singers[n]);
        }
        for (int k = 0; k < singerCount(); ++k)
        {
            bool lead = false;
            for (size_t n = 0; n < voices.size(); ++n)
                lead = lead || (singers[n] == k && roles[n] == VoiceRole::lead);
            if (!lead)
            {
                voices.push_back({});
                roles.push_back(VoiceRole::lead);
                singers.push_back(k);
            }
        }
        if (sorted.accompaniment >= 0)
            setBacking(files[static_cast<size_t>(sorted.accompaniment)].file);
        settle();
    }

    /** The accompaniment chosen by hand (its row's "Choose…", a file dropped
     *  on it). */
    void chooseBacking(const juce::File& file) { setBacking(file); }

    /** A row's recording chosen by hand. */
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

    /** A new project's page has a file yet (a row's, the accompaniment). */
    bool hasFiles() const
    {
        return hasBacking() || std::any_of(voices.begin(), voices.end(), [](const juce::File& f) { return f != juce::File{}; });
    }

    /** What the page plays together (the user, 2026-11-28: heard to be sure
     *  they start together): every row's recording, then the accompaniment. */
    juce::Array<juce::File> previewFiles() const
    {
        juce::Array<juce::File> files;
        for (const auto& voice : voices)
            if (voice != juce::File{})
                files.addIfNotAlreadyThere(voice);
        if (hasBacking())
            files.addIfNotAlreadyThere(backing);
        return files;
    }

    /** Each file read so far, its peaks (referenceaudio::peaksOf), by its
     *  full path: the page draws the song's waveform from them. */
    std::map<juce::String, std::vector<float>> peaks;
    void keepPeaks(const juce::File& file, std::vector<float> filePeaks)
    {
        if (!filePeaks.empty())
            peaks[file.getFullPathName()] = std::move(filePeaks);
    }

    /** The files page may go on. A new project needs every row's recording
     *  - none twice, none the accompaniment - the accompaniment and the
     *  tick; an open one needs the tick only if it has an accompaniment. */
    bool canAnalyse() const
    {
        if (existingProject)
            return !voicesClash() && (!hasBacking() || aligned);
        // A new project's files: heard together on the page, and ticked as
        // starting together (the user, 2026-12-01: the tick back).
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

    /** Stretch `index` in `mode` on the tonic it has: A# major made minor
     *  is A# minor (the user, 2026-12-01: the tonic and the mode chosen
     *  apart, neither changing the other). The other stretches are not
     *  touched. */
    void setMode(int index, ScaleMode mode)
    {
        if (index < 0 || index >= static_cast<int>(stretches.size()) || mode == ScaleMode::None ||
            mode == ScaleMode::Chromatic)
            return;
        auto& stretch = stretches[static_cast<size_t>(index)];
        const int tonic = tonicOf(stretch);
        stretch.mode = mode;
        stretch.chosen = majorRootOf(tonic, mode);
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
    void eraseRow(size_t i)
    {
        voices.erase(voices.begin() + static_cast<long>(i));
        roles.erase(roles.begin() + static_cast<long>(i));
        singers.erase(singers.begin() + static_cast<long>(i));
    }

    /** The rows in their order (singer by singer, leads first; those of no
     *  one known last). A singer with no row left is no longer one (one
     *  singer always is); a song whose one singer has no name has no one
     *  unknown; the page keeps a row. */
    void settle()
    {
        for (int k = singerCount() - 1; k >= 0 && singerCount() > 1; --k)
            if (rowsOfSinger(k) == 0)
            {
                singerNames.erase(singerNames.begin() + k);
                for (auto& singer : singers)
                    singer -= singer > k ? 1 : 0;
            }
        if (singerNames.empty())
            singerNames.push_back({});
        if (singerCount() == 1 && singerNames[0].isEmpty())
            std::fill(singers.begin(), singers.end(), 0);
        if (voices.empty())
        {
            voices.push_back({});
            roles.push_back(VoiceRole::lead);
            singers.push_back(0);
        }
        std::vector<size_t> order(voices.size());
        for (size_t i = 0; i < order.size(); ++i)
            order[i] = i;
        const auto rank = [this](size_t i)
        {
            const int singer = singers[i] < 0 ? singerCount() : singers[i];
            // Its leads, its dubbings, its harmonies.
            return singer * 3 + (roles[i] == VoiceRole::lead ? 0 : roles[i] == VoiceRole::dubbing ? 1 : 2);
        };
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return rank(a) < rank(b); });
        std::vector<juce::File> v;
        std::vector<VoiceRole> r;
        std::vector<int> g;
        for (const auto i : order)
        {
            v.push_back(voices[i]);
            r.push_back(roles[i]);
            g.push_back(singers[i]);
        }
        voices = std::move(v);
        roles = std::move(r);
        singers = std::move(g);
    }

    keyfinder::Result result;
    std::vector<Stretch> stretches;
};

/**
 * The names a new project's tracks take with the files page's "tidy track
 * names" ticked (the user, 2026-11-28: no song name in them, it is the
 * project's): [part]_[number]_[singer] - Lead, Harmo, or a dubbing's word
 * in its file's name (the user, 2026-11-30: 8vb_Itsuki, Double_Itsuki;
 * Dub when it has none); a number only when the singer has two or more of
 * that part (a dubbing: of that word); the singer as the files name them,
 * left out when nobody is named: Lead_rei, Lead_1_rei, Lead_2_rei,
 * Harmo_Itsuki, Lead. Two alike: the later ones _2, _3. One a voice, in
 * the rows' order.
 */
inline std::vector<juce::String> tidyNames(const Model& model)
{
    const auto partOf = [&model](int i) -> juce::String
    {
        switch (model.roleOf(i))
        {
        case VoiceRole::harmony: return "Harmo";
        case VoiceRole::dubbing:
        {
            const auto word = dubbingWord(model.voices[static_cast<size_t>(i)].getFileNameWithoutExtension());
            return word.isNotEmpty() ? word : juce::String("Dub");
        }
        case VoiceRole::lead: break;
        }
        return "Lead";
    };
    std::vector<juce::String> names;
    for (int i = 0; i < model.voiceCount(); ++i)
    {
        juce::StringArray parts{partOf(i)};
        int count = 0, number = 0;
        for (int j = 0; j < model.voiceCount(); ++j)
            if (model.singerOf(j) == model.singerOf(i) && model.roleOf(j) == model.roleOf(i) && partOf(j) == parts[0])
            {
                ++count;
                number += j <= i ? 1 : 0;
            }
        if (count > 1)
            parts.add(juce::String(number));
        const int singer = model.singerOf(i);
        if (singer >= 0 && singer < model.singerCount())
            if (const auto name = model.singerNames[static_cast<size_t>(singer)].trim(); name.isNotEmpty())
                parts.add(name);
        auto name = parts.joinIntoString("_");
        const auto taken = [&names](const juce::String& candidate)
        { return std::find(names.begin(), names.end(), candidate) != names.end(); };
        for (int n = 2; taken(name); ++n)
            name = parts.joinIntoString("_") + "_" + juce::String(n);
        names.push_back(name);
    }
    return names;
}

/** The accompaniment's name, tidied the same way. */
inline juce::String tidyAccompanimentName() { return "Inst"; }

/** The scale of a key on the key check page, heard (spec, 15-5「試聽怎麼播」):
 *  0.5 s of the song alone first when the transport starts for it, then 8
 *  notes of 0.4 s. */
constexpr double kAuditionLeadSeconds = 0.5;
constexpr double kAuditionSeconds = kAuditionLeadSeconds + 8 * 0.4 + 0.3;
constexpr double kAuditionBeforeVoice = 1.0;

/** Where a stretch's scale is heard from. Playing, inside the stretch, with
 *  room for the scale: where it is (carryOn, the transport goes on). Anything
 *  else - stopped wherever the playhead stands too - a second before the
 *  stretch's first sung note (firstSung; the stretch's start when it has
 *  none), kept inside the stretch. Until 2026-12-02 a stopped playhead
 *  inside the stretch was played from; after the analysis it stands at
 *  0:00, so the first key pressed started in the intro (the user's L7). */
struct AuditionStart
{
    double seconds = 0.0;
    bool carryOn = false;
};
inline AuditionStart auditionStart(bool playing, double now, const Stretch& span,
                                   std::optional<double> firstSung)
{
    if (playing && now >= span.startSeconds &&
        now + kAuditionSeconds - kAuditionLeadSeconds <= span.endSeconds)
        return {now, true};
    double start = span.startSeconds;
    if (firstSung)
        start = std::max(span.startSeconds, *firstSung - kAuditionBeforeVoice);
    start = std::max(span.startSeconds, std::min(start, span.endSeconds - kAuditionSeconds));
    return {start, false};
}
} // namespace wizard
