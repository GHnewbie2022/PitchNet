#include "Project.h"
#include "../Utils/Constants.h"
#include "../Utils/PitchCurveProcessor.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>

namespace
{
    constexpr float twoPi = 6.2831853071795864769f;

    int normalizeBeatNumerator(int numerator)
    {
        return juce::jlimit(1, 32, numerator);
    }

    int normalizeBeatDenominator(int denominator)
    {
        denominator = juce::jlimit(1, 32, denominator);
        int normalized = 1;
        while (normalized < denominator)
            normalized <<= 1;
        const int lower = normalized >> 1;
        if (lower >= 1 && (denominator - lower) < (normalized - denominator))
            normalized = lower;
        return juce::jlimit(1, 32, normalized);
    }

    TimelineGridDivision normalizeGridDivision(TimelineGridDivision division)
    {
        switch (division)
        {
        case TimelineGridDivision::Adaptive:
        case TimelineGridDivision::Whole:
        case TimelineGridDivision::Half:
        case TimelineGridDivision::Quarter:
        case TimelineGridDivision::Eighth:
        case TimelineGridDivision::Sixteenth:
        case TimelineGridDivision::ThirtySecond:
        case TimelineGridDivision::SixtyFourth:
            return division;
        default:
            return TimelineGridDivision::Adaptive;
        }
    }
}

// --- EditPreferences: the user's for every project -------------------------

namespace
{
    struct EditPreferencesState
    {
        std::mutex lock;
        EditPreferences values;
        int nextId = 1;
        std::map<int, std::function<void()>> subscriptions;
    };

    EditPreferencesState& editPreferencesState()
    {
        static EditPreferencesState state;
        return state;
    }
}

EditPreferences EditPreferences::normalised() const
{
    EditPreferences result = *this;
    result.grid = normalizeGridDivision(grid);
    if (displayMode != TimelineDisplayMode::Time)
        result.displayMode = TimelineDisplayMode::Beats;
    if (dragSnapMode != DragSnapMode::Scale)
        result.dragSnapMode = DragSnapMode::Chromatic;
    if (doubleClickSnapMode != DoubleClickSnapMode::Scale &&
        doubleClickSnapMode != DoubleClickSnapMode::MidiReference)
        result.doubleClickSnapMode = DoubleClickSnapMode::PitchCenter;
    return result;
}

EditPreferences EditPreferences::current()
{
    auto& state = editPreferencesState();
    const std::lock_guard<std::mutex> guard(state.lock);
    return state.values;
}

void EditPreferences::set(const EditPreferences& next)
{
    auto& state = editPreferencesState();
    std::vector<std::function<void()>> told;
    {
        const std::lock_guard<std::mutex> guard(state.lock);
        const auto values = next.normalised();
        if (values == state.values)
            return;
        state.values = values;
        for (const auto& [id, subscription] : state.subscriptions)
            told.push_back(subscription);
    }
    for (const auto& subscription : told)
        subscription();
}

void EditPreferences::setGrid(TimelineGridDivision division)
{
    auto next = current();
    next.grid = division;
    set(next);
}

void EditPreferences::setDisplayMode(TimelineDisplayMode mode)
{
    auto next = current();
    next.displayMode = mode;
    set(next);
}

void EditPreferences::setSnapToSemitones(bool enabled)
{
    auto next = current();
    next.snapToSemitones = enabled;
    set(next);
}

void EditPreferences::setDragSnapMode(DragSnapMode mode)
{
    auto next = current();
    next.dragSnapMode = mode;
    set(next);
}

void EditPreferences::setDoubleClickSnapMode(DoubleClickSnapMode mode)
{
    auto next = current();
    next.doubleClickSnapMode = mode;
    set(next);
}

void EditPreferences::setTimelineSnap(bool enabled)
{
    auto next = current();
    next.timelineSnap = enabled;
    set(next);
}

juce::var EditPreferences::toJson() const
{
    auto* object = new juce::DynamicObject();
    object->setProperty("grid", static_cast<int>(grid));
    object->setProperty("displayMode", static_cast<int>(displayMode));
    object->setProperty("snapToSemitones", snapToSemitones);
    object->setProperty("dragSnapMode", static_cast<int>(dragSnapMode));
    object->setProperty("doubleClickSnapMode", static_cast<int>(doubleClickSnapMode));
    object->setProperty("timelineSnap", timelineSnap);
    return juce::var(object);
}

EditPreferences EditPreferences::fromJson(const juce::var& json)
{
    EditPreferences result;
    if (!json.isObject())
        return result;
    result.grid = static_cast<TimelineGridDivision>(
        static_cast<int>(json.getProperty("grid", static_cast<int>(result.grid))));
    result.displayMode = static_cast<TimelineDisplayMode>(
        static_cast<int>(json.getProperty("displayMode", static_cast<int>(result.displayMode))));
    result.snapToSemitones = static_cast<bool>(json.getProperty("snapToSemitones", result.snapToSemitones));
    result.dragSnapMode = static_cast<DragSnapMode>(
        static_cast<int>(json.getProperty("dragSnapMode", static_cast<int>(result.dragSnapMode))));
    result.doubleClickSnapMode = static_cast<DoubleClickSnapMode>(static_cast<int>(
        json.getProperty("doubleClickSnapMode", static_cast<int>(result.doubleClickSnapMode))));
    result.timelineSnap = static_cast<bool>(json.getProperty("timelineSnap", result.timelineSnap));
    return result.normalised();
}

EditPreferences::Subscription::Subscription(std::function<void()> told)
{
    auto& state = editPreferencesState();
    const std::lock_guard<std::mutex> guard(state.lock);
    id = state.nextId++;
    state.subscriptions[id] = std::move(told);
}

EditPreferences::Subscription::~Subscription()
{
    auto& state = editPreferencesState();
    const std::lock_guard<std::mutex> guard(state.lock);
    state.subscriptions.erase(id);
}

Project::Project()
    : macroParameters(std::make_shared<MacroParameters>())
{
}

void Project::addNote(Note note)
{
    // Timeline consumers (including note preview context) expect neighboring
    // notes to also be neighboring elements. A split creates its tail after
    // all existing notes, so appending it would break that invariant.
    const int startFrame = note.getStartFrame();
    const auto insertAt = std::upper_bound(
        notes.begin(), notes.end(), startFrame,
        [](int start, const Note &existing)
        {
            return start < existing.getStartFrame();
        });
    notes.insert(insertAt, std::move(note));
}

Note *Project::getNoteAtFrame(int frame)
{
    for (auto &note : notes)
    {
        if (note.containsFrame(frame))
            return &note;
    }
    return nullptr;
}

std::vector<Note *> Project::getNotesInRange(int startFrame, int endFrame)
{
    std::vector<Note *> result;
    for (auto &note : notes)
    {
        if (note.getStartFrame() < endFrame && note.getEndFrame() > startFrame)
            result.push_back(&note);
    }
    return result;
}

std::vector<Note *> Project::getSelectedNotes()
{
    std::vector<Note *> result;
    for (auto &note : notes)
    {
        if (note.isSelected())
            result.push_back(&note);
    }
    return result;
}

bool Project::removeNoteByStartFrame(int startFrame)
{
    for (auto it = notes.begin(); it != notes.end(); ++it)
    {
        if (it->getStartFrame() == startFrame)
        {
            notes.erase(it);
            return true;
        }
    }
    return false;
}

void Project::deselectAllNotes()
{
    for (auto &note : notes)
        note.setSelected(false);
}

void Project::selectAllNotes(bool includeRests)
{
    for (auto &note : notes)
    {
        if (!includeRests && note.isRest())
            continue;
        note.setSelected(true);
    }
}

std::vector<Note *> Project::getDirtyNotes()
{
    std::vector<Note *> result;
    for (auto &note : notes)
    {
        if (note.isDirty())
            result.push_back(&note);
    }
    return result;
}

void Project::clearAllDirty()
{
    for (auto &note : notes)
        note.clearDirty();
    // Also clear F0 dirty range
    f0DirtyStart = -1;
    f0DirtyEnd = -1;
}

bool Project::hasDirtyNotes() const
{
    for (const auto &note : notes)
    {
        if (note.isDirty())
            return true;
    }
    return false;
}

void Project::setF0DirtyRange(int startFrame, int endFrame)
{
    if (f0DirtyStart < 0 || startFrame < f0DirtyStart)
        f0DirtyStart = startFrame;
    if (f0DirtyEnd < 0 || endFrame > f0DirtyEnd)
        f0DirtyEnd = endFrame;
}

void Project::markNoteEditDirtyRange(int startFrame, int endFrame)
{
    if (startFrame > endFrame)
        return;

    // Covers the base-pitch glide into neighbouring notes (the 80 ms
    // smoothing window reaches ~4 frames past a note) and the splice fades
    // (~1 frame), with plenty of margin. The synthesiser extends the render
    // window to the surrounding voiced phrase on its own.
    constexpr int kPaddingFrames = 60;

    const int frameCount = static_cast<int>(audioData.f0.size());
    setF0DirtyRange(std::max(0, startFrame - kPaddingFrames),
                    std::min(frameCount, endFrame + kPaddingFrames));
}

void Project::clearF0DirtyRange()
{
    f0DirtyStart = -1;
    f0DirtyEnd = -1;
}

bool Project::hasF0DirtyRange() const
{
    return f0DirtyStart >= 0 && f0DirtyEnd >= 0;
}

std::pair<int, int> Project::getF0DirtyRange() const
{
    return {f0DirtyStart, f0DirtyEnd};
}

std::pair<int, int> Project::getDirtyFrameRange() const
{
    int minStart = -1;
    int maxEnd = -1;

    // Check dirty notes
    for (const auto &note : notes)
    {
        if (note.isDirty())
        {
            if (minStart < 0 || note.getStartFrame() < minStart)
                minStart = note.getStartFrame();
            if (maxEnd < 0 || note.getEndFrame() > maxEnd)
                maxEnd = note.getEndFrame();
        }
    }

    // Also include the F0 dirty range from pitch-curve edits
    if (f0DirtyStart >= 0)
    {
        if (minStart < 0 || f0DirtyStart < minStart)
            minStart = f0DirtyStart;
    }
    if (f0DirtyEnd >= 0)
    {
        if (maxEnd < 0 || f0DirtyEnd > maxEnd)
            maxEnd = f0DirtyEnd;
    }

    return {minStart, maxEnd};
}

std::vector<float> Project::getAdjustedF0() const
{
    if (audioData.basePitch.empty() || audioData.deltaPitch.empty())
        return {};

    // Compose base + delta as dense curve; UV blending is handled downstream
    // by synthesis masks, so we do not zero F0 here.
    std::vector<float> adjustedF0 = PitchCurveProcessor::composeF0(*this,
                                                                   /*applyUvMask=*/false,
                                                                   globalPitchOffset);

    return adjustedF0;
}

std::vector<float> Project::getAdjustedF0ForRange(int startFrame, int endFrame) const
{
    if (audioData.basePitch.empty() || audioData.deltaPitch.empty())
        return {};

    // Clamp range
    startFrame = std::max(0, startFrame);
    endFrame = std::min(endFrame, static_cast<int>(audioData.basePitch.size()));

    if (startFrame >= endFrame)
        return {};

    const int rangeSize = endFrame - startFrame;
    std::vector<float> adjustedF0(static_cast<size_t>(rangeSize), 0.0f);

    for (int i = 0; i < rangeSize; ++i)
    {
        const int globalIdx = startFrame + i;
        const float base = audioData.basePitch[static_cast<size_t>(globalIdx)];
        const float delta = (globalIdx < static_cast<int>(audioData.deltaPitch.size()))
                                ? audioData.deltaPitch[static_cast<size_t>(globalIdx)]
                                : 0.0f;
        float midi = base + delta + globalPitchOffset;
        adjustedF0[static_cast<size_t>(i)] = midiToFreq(midi);
    }

    return adjustedF0;
}

void Project::setLoopRange(double startSeconds, double endSeconds)
{
    if (startSeconds > endSeconds)
        std::swap(startSeconds, endSeconds);

    const double duration = audioData.getDuration();
    if (duration > 0.0)
    {
        startSeconds = juce::jlimit(0.0, duration, startSeconds);
        endSeconds = juce::jlimit(0.0, duration, endSeconds);
    }

    loopRange.startSeconds = startSeconds;
    loopRange.endSeconds = endSeconds;
    loopRange.enabled = loopRange.endSeconds > loopRange.startSeconds;
}

void Project::setLoopEnabled(bool enabled)
{
    if (enabled && loopRange.endSeconds <= loopRange.startSeconds)
        loopRange.enabled = false;
    else
        loopRange.enabled = enabled;
}

void Project::clearLoopRange()
{
    loopRange = {};
}

void Project::setUseProjectKey(bool inherit)
{
    if (useProjectKey == inherit) return;
    if (!inherit) {
        scaleRootNote = getScaleRootNote();
        preferredScaleMode = getPreferredScaleMode();
    }
    useProjectKey = inherit;
    modified = true;
}

void Project::setKeyChanges(std::vector<KeyChange> changes)
{
    for (auto &change : changes)
    {
        change.root = (change.root % 12 + 12) % 12;
        if (change.mode == ScaleMode::None || change.mode == ScaleMode::Chromatic)
            change.mode = ScaleMode::Major;
    }
    // In order of frame, the later of two on one frame after the earlier.
    std::stable_sort(changes.begin(), changes.end(),
                     [](const KeyChange &a, const KeyChange &b) { return a.sourceFrame < b.sourceFrame; });
    std::vector<KeyChange> kept;
    for (const auto &change : changes)
    {
        if (change.sourceFrame <= 0)
            continue;
        if (!kept.empty() && kept.back().sourceFrame == change.sourceFrame)
            kept.back() = change;
        else
            kept.push_back(change);
    }
    if (kept == keyChanges)
        return;
    keyChanges = std::move(kept);
    modified = true;
}

ScaleMode Project::keyModeAt(int sourceFrame) const
{
    ScaleMode mode = getPreferredScaleMode();
    for (const auto &change : keyChanges)
    {
        if (change.sourceFrame > sourceFrame)
            break;
        mode = change.mode;
    }
    return mode;
}

int Project::keyRootAt(int sourceFrame) const
{
    int root = getScaleRootNote();
    for (const auto &change : keyChanges)
    {
        if (change.sourceFrame > sourceFrame)
            break;
        root = change.root;
    }
    return root;
}

void Project::setProjectKey(int root, ScaleMode mode)
{
    macroParameters->projectKeyRoot = juce::jlimit(0, 11, root);
    if (mode >= ScaleMode::Major && mode <= ScaleMode::WholeTone)
        macroParameters->projectKeyMode = mode;
    macroParameters->projectKeyInitialized = true;
    modified = true;
}

void Project::setScaleMode(ScaleMode mode)
{
    bool changed = false;
    if (mode != ScaleMode::None && mode != ScaleMode::Chromatic &&
        preferredScaleMode != mode)
    {
        preferredScaleMode = mode;
        changed = true;
    }

    if (macroParameters->scaleMode != mode)
    {
        macroParameters->scaleMode = mode;
        changed = true;
    }

    if (changed)
        modified = true;
}

void Project::setPreferredScaleMode(ScaleMode mode)
{
    setUseProjectKey(false);
    if (mode == ScaleMode::None || mode == ScaleMode::Chromatic ||
        preferredScaleMode == mode)
        return;

    preferredScaleMode = mode;
    modified = true;
}

void Project::setScaleRootNote(int noteInOctave)
{
    setUseProjectKey(false);
    const int normalized = juce::jlimit(-1, 11, noteInOctave);
    if (scaleRootNote == normalized)
        return;

    scaleRootNote = normalized;
    modified = true;
}

void Project::setPitchReferenceHz(int hz)
{
    const int normalized = juce::jlimit(420, 450, hz);
    if (macroParameters->pitchReferenceHz == normalized)
        return;

    macroParameters->pitchReferenceHz = normalized;
    modified = true;
}

bool Project::setMidiReference(MidiReference::State state)
{
    if (!state.guide || state.guide->tracks.empty())
        state = {};
    else if (state.selectedTrack >= state.guide->tracks.size())
        state.selectedTrack = 0;

    auto& current = macroParameters->midiReference;
    if (current.guide == state.guide && current.selectedTrack == state.selectedTrack
        && current.visible == state.visible)
        return false;

    current = std::move(state);
    modified = true;
    return true;
}

void Project::setTimelineBeatSignature(int numerator, int denominator)
{
    const int normalizedNumerator = normalizeBeatNumerator(numerator);
    const int normalizedDenominator = normalizeBeatDenominator(denominator);

    if (macroParameters->timelineBeatNumerator == normalizedNumerator &&
        macroParameters->timelineBeatDenominator == normalizedDenominator)
        return;

    macroParameters->timelineBeatNumerator = normalizedNumerator;
    macroParameters->timelineBeatDenominator = normalizedDenominator;
    modified = true;
}

void Project::setTimelineTempoBpm(double bpm)
{
    const double normalized = juce::jlimit(20.0, 300.0, bpm);
    if (std::abs(macroParameters->timelineTempoBpm - normalized) < 1.0e-6)
        return;

    macroParameters->timelineTempoBpm = normalized;
    modified = true;
}

void Project::setTimelineBarOneSeconds(double seconds)
{
    if (!std::isfinite(seconds))
        return;
    const double normalized = juce::jlimit(-kTimelineBarOneLimitSeconds, kTimelineBarOneLimitSeconds, seconds);
    if (std::abs(macroParameters->timelineBarOneSeconds - normalized) < 1.0e-9)
        return;

    macroParameters->timelineBarOneSeconds = normalized;
    modified = true;
}

void Project::setMacroParameters(std::shared_ptr<MacroParameters> parameters)
{
    if (parameters)
        macroParameters = std::move(parameters);
}
