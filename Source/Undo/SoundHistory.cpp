#include "SoundHistory.h"

#include "../Models/Project.h"
#include "PitchUndoManager.h"
#include "UndoableAction.h"

#include <algorithm>
#include <atomic>
#include <cstring>

namespace soundhistory
{

std::size_t BufferPatch::bytes() const
{
    std::size_t total = 0;
    for (const auto& channel : fromSamples)
        total += channel.size() * sizeof(float);
    for (const auto& channel : toSamples)
        total += channel.size() * sizeof(float);
    return total;
}

std::size_t Patch::bytes() const
{
    std::size_t total = composite.bytes() + warped.bytes() + warpedSource.bytes();
    for (const auto* layout : {&fromLayout, &toLayout})
        total += (layout->map.anchors().size() + layout->compositeMap.anchors().size()) *
                 sizeof(warp::Anchor);
    return total + (fromNotes.size() + toNotes.size()) * sizeof(NoteState);
}

Slot::Slot() = default;
Slot::~Slot() = default;
Slot::Slot(const Slot&) {}
Slot& Slot::operator=(const Slot& other)
{
    if (this != &other)
        ledger.reset();
    return *this;
}
Slot::Slot(Slot&&) noexcept = default;
Slot& Slot::operator=(Slot&&) noexcept = default;

Ledger& Slot::get()
{
    if (!ledger)
        ledger = std::make_unique<Ledger>();
    return *ledger;
}

std::uint64_t newToken()
{
    static std::atomic<std::uint64_t> next{1};
    return next.fetch_add(1);
}

std::vector<Range> differingRanges(const juce::AudioBuffer<float>& a,
                                   const juce::AudioBuffer<float>& b, int mergeGap)
{
    std::vector<Range> ranges;
    const int channels = std::min(a.getNumChannels(), b.getNumChannels());
    const int total = std::min(a.getNumSamples(), b.getNumSamples());
    if (channels <= 0 || total <= 0)
        return ranges;

    auto differsAt = [&](int i)
    {
        for (int ch = 0; ch < channels; ++ch)
            if (std::memcmp(a.getReadPointer(ch) + i, b.getReadPointer(ch) + i, sizeof(float)) != 0)
                return true;
        return false;
    };

    constexpr int kBlock = 4096;
    int runStart = -1;
    int runEnd = -1;
    for (int block = 0; block < total; block += kBlock)
    {
        const int length = std::min(kBlock, total - block);
        bool same = true;
        for (int ch = 0; ch < channels && same; ++ch)
            same = std::memcmp(a.getReadPointer(ch) + block, b.getReadPointer(ch) + block,
                               static_cast<size_t>(length) * sizeof(float)) == 0;
        if (same)
            continue;
        for (int i = block; i < block + length; ++i)
        {
            if (!differsAt(i))
                continue;
            if (runStart >= 0 && i - runEnd <= mergeGap)
            {
                runEnd = i + 1;
                continue;
            }
            if (runStart >= 0)
                ranges.push_back({runStart, runEnd});
            runStart = i;
            runEnd = i + 1;
        }
    }
    if (runStart >= 0)
        ranges.push_back({runStart, runEnd});
    return ranges;
}

static bool sameShape(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    return a.getNumChannels() == b.getNumChannels() && a.getNumSamples() == b.getNumSamples();
}

BufferPatch makeBufferPatch(const juce::AudioBuffer<float>& before,
                            const juce::AudioBuffer<float>& after)
{
    BufferPatch patch;
    patch.fromChannels = before.getNumChannels();
    patch.fromLength = before.getNumSamples();
    patch.toChannels = after.getNumChannels();
    patch.toLength = after.getNumSamples();
    const auto keep = [](const juce::AudioBuffer<float>& buffer,
                         std::vector<std::vector<float>>& into, const std::vector<Range>& ranges)
    {
        into.resize(static_cast<size_t>(buffer.getNumChannels()));
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            for (const auto& range : ranges)
                into[static_cast<size_t>(ch)].insert(into[static_cast<size_t>(ch)].end(),
                                                      buffer.getReadPointer(ch) + range.start,
                                                      buffer.getReadPointer(ch) + range.end);
    };
    if (!sameShape(before, after))
    {
        patch.resized = true;
        keep(before, patch.fromSamples, {{0, before.getNumSamples()}});
        keep(after, patch.toSamples, {{0, after.getNumSamples()}});
        return patch;
    }
    patch.ranges = differingRanges(before, after);
    keep(before, patch.fromSamples, patch.ranges);
    keep(after, patch.toSamples, patch.ranges);
    return patch;
}

// Whether the patch can be written onto a buffer of `channels` x `length`,
// and the size it leaves there.
static bool fits(int& channels, int& length, const BufferPatch& patch, bool forward)
{
    if (patch.resized)
    {
        if (channels != (forward ? patch.fromChannels : patch.toChannels) ||
            length != (forward ? patch.fromLength : patch.toLength))
            return false;
        const auto& side = forward ? patch.toSamples : patch.fromSamples;
        const int newChannels = forward ? patch.toChannels : patch.fromChannels;
        const int newLength = forward ? patch.toLength : patch.fromLength;
        if (static_cast<int>(side.size()) != newChannels)
            return false;
        for (const auto& channel : side)
            if (static_cast<int>(channel.size()) != newLength)
                return false;
        channels = newChannels;
        length = newLength;
        return true;
    }
    if (patch.ranges.empty())
        return true;
    if (static_cast<int>(patch.fromSamples.size()) != channels ||
        patch.toSamples.size() != patch.fromSamples.size())
        return false;
    std::size_t total = 0;
    for (const auto& range : patch.ranges)
    {
        if (range.start < 0 || range.end > length || range.end < range.start)
            return false;
        total += static_cast<std::size_t>(range.end - range.start);
    }
    for (size_t ch = 0; ch < patch.fromSamples.size(); ++ch)
        if (patch.fromSamples[ch].size() != total || patch.toSamples[ch].size() != total)
            return false;
    return true;
}

bool write(juce::AudioBuffer<float>& dest, const BufferPatch& patch, bool forward)
{
    int channels = dest.getNumChannels();
    int length = dest.getNumSamples();
    if (!fits(channels, length, patch, forward))
        return false;
    const auto& source = forward ? patch.toSamples : patch.fromSamples;
    if (patch.resized)
    {
        dest.setSize(channels, length, false, false, true);
        for (int ch = 0; ch < channels; ++ch)
            if (length > 0)
                std::memcpy(dest.getWritePointer(ch), source[static_cast<size_t>(ch)].data(),
                            static_cast<size_t>(length) * sizeof(float));
        return true;
    }
    for (int ch = 0; ch < static_cast<int>(source.size()); ++ch)
    {
        const float* read = source[static_cast<size_t>(ch)].data();
        for (const auto& range : patch.ranges)
        {
            const int count = range.end - range.start;
            std::memcpy(dest.getWritePointer(ch) + range.start, read,
                        static_cast<size_t>(count) * sizeof(float));
            read += count;
        }
    }
    return true;
}

// Makes `dest` equal to `source`, writing only where they differ.
static void catchUp(juce::AudioBuffer<float>& dest, const juce::AudioBuffer<float>& source)
{
    if (!sameShape(dest, source))
    {
        dest.makeCopyOf(source);
        return;
    }
    for (const auto& range : differingRanges(dest, source, 0))
        for (int ch = 0; ch < dest.getNumChannels(); ++ch)
            std::memcpy(dest.getWritePointer(ch) + range.start,
                        source.getReadPointer(ch) + range.start,
                        static_cast<size_t>(range.end - range.start) * sizeof(float));
}

static bool sameAudio(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    return sameShape(a, b) && differingRanges(a, b, 0).empty();
}

Layout captureLayout(const AudioData& audio, const Layout* like)
{
    Layout layout;
    layout.map = audio.warpMap;
    layout.compositeMap = audio.compositeMap;
    layout.compositeMapKnown = audio.compositeMapKnown;
    layout.referenceFromRecording = audio.warpReferenceFromRecording;
    if (like != nullptr && like->kinds && *like->kinds == audio.stretchKinds)
        layout.kinds = like->kinds;
    else
        layout.kinds = std::make_shared<const std::vector<std::uint8_t>>(audio.stretchKinds);
    return layout;
}

bool sameLayout(const Layout& a, const Layout& b)
{
    const bool sameKinds = a.kinds == b.kinds ||
                           (a.kinds && b.kinds && *a.kinds == *b.kinds) ||
                           ((!a.kinds || a.kinds->empty()) && (!b.kinds || b.kinds->empty()));
    return a.map == b.map && a.compositeMap == b.compositeMap &&
           a.compositeMapKnown == b.compositeMapKnown &&
           a.referenceFromRecording == b.referenceFromRecording && sameKinds;
}

NoteStates capture(const Project& project)
{
    NoteStates states;
    states.reserve(project.getNotes().size());
    for (const auto& note : project.getNotes())
        states.push_back({note.getUid(), note.hasRenderedEdit(), note.getRenderedStartFrame(),
                          note.getRenderedEndFrame(), note.isSynthDirty()});
    std::sort(states.begin(), states.end(),
              [](const NoteState& a, const NoteState& b) { return a.uid < b.uid; });
    return states;
}

static const NoteState* findState(const NoteStates& states, std::uint64_t uid)
{
    const auto it = std::lower_bound(states.begin(), states.end(), uid,
                                     [](const NoteState& s, std::uint64_t u) { return s.uid < u; });
    return it != states.end() && it->uid == uid ? &*it : nullptr;
}

static bool coversNotes(const Project& project, const NoteStates& states)
{
    for (const auto& note : project.getNotes())
        if (findState(states, note.getUid()) == nullptr)
            return false;
    return true;
}

bool restore(Project& project, const NoteStates& states)
{
    if (!coversNotes(project, states))
        return false;
    for (auto& note : project.getNotes())
    {
        const auto* state = findState(states, note.getUid());
        note.setRenderedEdit(state->renderedEdit);
        note.setRenderedFrames(state->renderedStart, state->renderedEnd);
        note.setSynthDirty(state->synthDirty);
    }
    return true;
}

bool sameRenderState(const NoteStates& a, const NoteStates& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].uid != b[i].uid || a[i].renderedEdit != b[i].renderedEdit ||
            a[i].synthDirty != b[i].synthDirty)
            return false;
    return true;
}

static bool allSafeAdds(const std::vector<Transition>& open)
{
    return std::all_of(open.begin(), open.end(), [](const Transition& t)
                       { return t.safe && t.kind == Transition::Kind::add; });
}

// The open adds, oldest first, are the top of the undo stack in the same
// order (the latest on top).
static bool addsOnTop(const std::vector<Transition>& adds, const PitchUndoManager& history)
{
    for (size_t i = 0; i < adds.size(); ++i)
    {
        const auto* action = history.undoAt(i);
        if (action == nullptr || action->soundId != adds[adds.size() - 1 - i].action)
            return false;
    }
    return true;
}

void recordAdd(Ledger& ledger, const UndoableAction& action, bool safe)
{
    // A step done while an answer waited: the answer no longer describes
    // where the history is. Its undo stays recorded as not pasteable.
    if (ledger.deferred)
        ledger.deferred.reset();
    ledger.open.push_back({Transition::Kind::add, action.soundId, safe && ledger.hasReference()});
}

std::optional<Answer> answerFor(Ledger& ledger, bool redo, const UndoableAction& action,
                                const PitchUndoManager& history, bool safe)
{
    const auto kind = redo ? Transition::Kind::redo : Transition::Kind::undo;
    // Rendered as before. Where the render starts from this step's own
    // sound, what it leaves becomes the step's patch the other way (settle).
    auto record = [&](bool renderSafe = true) -> std::optional<Answer>
    {
        ledger.open.push_back({kind, action.soundId, renderSafe});
        return std::nullopt;
    };
    if (!safe || !ledger.hasReference() || ledger.deferred)
    {
        ledger.deferred.reset();
        return record(false);
    }

    if (!redo && !ledger.open.empty())
    {
        // Undone before its sound settled (still rendering, or rendered
        // together with the steps under it): back to the reference, and the
        // steps under it that are still open rendered from there.
        if (!allSafeAdds(ledger.open) || ledger.open.back().action != action.soundId)
            return record();
        Answer answer;
        answer.openAfter.assign(ledger.open.begin(), ledger.open.end() - 1);
        if (!addsOnTop(answer.openAfter, history))
            return record();
        for (size_t i = 0; i < answer.openAfter.size(); ++i)
            answer.rerender.push_back(history.undoAt(i));
        return answer;
    }
    if (!ledger.open.empty())
        return record();

    const auto patch = action.soundPatch;
    if (!patch)
        return record();

    Answer answer;
    if (!redo)
    {
        if (patch->to != ledger.token)
            return record();
        answer.chain.push_back({patch, false});
        if (patch->steps > 1)
        {
            // Rendered together with the steps under it: those never had a
            // sound of their own. The one right under it may have one since
            // (it was undone to before): otherwise render it from here.
            const auto middle = patch->middle;
            for (size_t i = 0; i < middle.size(); ++i)
            {
                const auto* under = history.undoAt(i);
                if (under == nullptr || under->soundId != middle[i])
                    return record();
            }
            const auto* below = history.undoAt(0);
            const auto belowPatch = below != nullptr ? below->soundPatch : nullptr;
            if (belowPatch && belowPatch->from == patch->from &&
                belowPatch->steps == patch->steps - 1)
            {
                answer.chain.push_back({belowPatch, true});
            }
            else
            {
                for (size_t i = 0; i < middle.size(); ++i)
                {
                    answer.rerender.push_back(history.undoAt(i));
                    answer.openAfter.insert(answer.openAfter.begin(),
                                            {Transition::Kind::add, middle[i], true});
                }
            }
        }
        return answer;
    }

    if (patch->from == ledger.token)
    {
        answer.chain.push_back({patch, true});
        return answer;
    }
    // Redone onto the sound the step under it was given after the two had
    // been rendered together: back to the sound under both, then this one.
    const auto* below = history.undoAt(1);
    const auto belowPatch = below != nullptr ? below->soundPatch : nullptr;
    if (belowPatch && belowPatch->to == ledger.token && belowPatch->from == patch->from)
    {
        answer.chain.push_back({belowPatch, false});
        answer.chain.push_back({patch, true});
        return answer;
    }
    return record();
}

bool apply(Project& project, Ledger& ledger, const Answer& answer, bool requireSettled)
{
    auto& audio = project.getAudioData();
    auto& composite = audio.waveform;
    if (!ledger.hasReference() || !sameShape(composite, ledger.reference))
        return false;
    if (requireSettled && (!sameAudio(ledger.reference, composite) ||
                           !sameAudio(ledger.referenceWarped, audio.warpedOriginal) ||
                           !sameAudio(ledger.referenceWarpedSource, audio.warpedSourceAudio)))
        return false;

    // Everything checked before anything is written.
    std::uint64_t token = ledger.token;
    const NoteStates* notes = &ledger.referenceNotes;
    const Layout* layout = &ledger.referenceLayout;
    struct Shape
    {
        int channels, length;
    };
    Shape shapes[3] = {{ledger.reference.getNumChannels(), ledger.reference.getNumSamples()},
                       {ledger.referenceWarped.getNumChannels(), ledger.referenceWarped.getNumSamples()},
                       {ledger.referenceWarpedSource.getNumChannels(),
                        ledger.referenceWarpedSource.getNumSamples()}};
    for (const auto& [patch, forward] : answer.chain)
    {
        if (!patch || (forward ? patch->from : patch->to) != token)
            return false;
        const BufferPatch* parts[3] = {&patch->composite, &patch->warped, &patch->warpedSource};
        for (int i = 0; i < 3; ++i)
            if (!fits(shapes[i].channels, shapes[i].length, *parts[i], forward))
                return false;
        token = forward ? patch->to : patch->from;
        notes = forward ? &patch->toNotes : &patch->fromNotes;
        layout = forward ? &patch->toLayout : &patch->fromLayout;
    }
    // The composite keeps its size; the rest of the project is laid out for
    // the map it has now.
    if (shapes[0].channels != composite.getNumChannels() ||
        shapes[0].length != composite.getNumSamples())
        return false;
    if (answer.rerender.empty() && !layout->map.sameMappingAs(audio.warpMap))
        return false;
    if (!coversNotes(project, *notes))
        return false;
    for (const auto* action : answer.rerender)
        if (action == nullptr)
            return false;

    for (const auto& [patch, forward] : answer.chain)
    {
        write(ledger.reference, patch->composite, forward);
        write(ledger.referenceWarped, patch->warped, forward);
        write(ledger.referenceWarpedSource, patch->warpedSource, forward);
    }
    const Layout target = *layout;
    ledger.token = token;
    ledger.referenceNotes = *notes;
    ledger.referenceLayout = target;
    catchUp(composite, ledger.reference);
    catchUp(audio.warpedOriginal, ledger.referenceWarped);
    audio.warpedOriginalConverted = false;
    catchUp(audio.warpedSourceAudio, ledger.referenceWarpedSource);
    audio.compositeMap = target.compositeMap;
    audio.compositeMapKnown = target.compositeMapKnown;
    audio.warpReferenceFromRecording = target.referenceFromRecording;
    audio.stretchKinds = target.kinds ? *target.kinds : std::vector<std::uint8_t>();
    audio.warpLayoutPending = false;
    restore(project, ledger.referenceNotes);
    project.clearAllDirty();

    // The steps to render from here: undone to the reference's settings and
    // done again, which marks what each of them changed (a warp step among
    // them lays everything out again).
    for (auto* action : answer.rerender)
        action->undo();
    for (auto it = answer.rerender.rbegin(); it != answer.rerender.rend(); ++it)
        (*it)->redo();
    if (!target.map.sameMappingAs(audio.warpMap))
        audio.warpLayoutPending = true;

    ledger.open = answer.openAfter;
    ledger.deferred.reset();
    return true;
}

void settle(Project& project, Ledger& ledger, const PitchUndoManager* history)
{
    auto& audio = project.getAudioData();
    const auto& composite = audio.waveform;
    auto notes = capture(project);
    auto layout = captureLayout(audio, ledger.hasReference() ? &ledger.referenceLayout : nullptr);
    ledger.deferred.reset();
    if (!ledger.hasReference() || !sameShape(ledger.reference, composite))
    {
        ledger.reference.makeCopyOf(composite);
        ledger.referenceWarped.makeCopyOf(audio.warpedOriginal);
        ledger.referenceWarpedSource.makeCopyOf(audio.warpedSourceAudio);
        ledger.referenceLayout = std::move(layout);
        ledger.referenceNotes = std::move(notes);
        ledger.token = newToken();
        ledger.open.clear();
        return;
    }

    const bool changed = !sameAudio(ledger.reference, composite) ||
                         !sameAudio(ledger.referenceWarped, audio.warpedOriginal) ||
                         !sameAudio(ledger.referenceWarpedSource, audio.warpedSourceAudio) ||
                         !sameRenderState(ledger.referenceNotes, notes) ||
                         !sameLayout(ledger.referenceLayout, layout);
    if (ledger.open.empty() && !changed)
        return;

    const auto token = newToken();
    if (!ledger.open.empty() && history != nullptr &&
        std::all_of(ledger.open.begin(), ledger.open.end(), [](const Transition& t) { return t.safe; }))
    {
        const auto& open = ledger.open;
        UndoableAction* owner = nullptr;
        bool forward = true;
        std::vector<std::uint64_t> middle;
        if (allSafeAdds(open) && addsOnTop(open, *history))
        {
            owner = history->undoAt(0);
            for (size_t i = 1; i < open.size(); ++i)
                middle.push_back(history->undoAt(i)->soundId);
        }
        else if (open.size() == 1 && open[0].kind == Transition::Kind::undo &&
                 history->redoAt(0) != nullptr && history->redoAt(0)->soundId == open[0].action)
        {
            // Undone by rendering: the step now goes from this sound to the
            // one it had.
            owner = history->redoAt(0);
            forward = false;
        }
        else if (open.size() == 1 && open[0].kind == Transition::Kind::redo &&
                 history->undoAt(0) != nullptr && history->undoAt(0)->soundId == open[0].action)
        {
            owner = history->undoAt(0);
        }

        if (owner != nullptr)
        {
            auto patch = std::make_shared<Patch>();
            const auto part = [forward](const juce::AudioBuffer<float>& then,
                                        const juce::AudioBuffer<float>& now)
            { return forward ? makeBufferPatch(then, now) : makeBufferPatch(now, then); };
            patch->composite = part(ledger.reference, composite);
            patch->warped = part(ledger.referenceWarped, audio.warpedOriginal);
            patch->warpedSource = part(ledger.referenceWarpedSource, audio.warpedSourceAudio);
            patch->from = forward ? ledger.token : token;
            patch->to = forward ? token : ledger.token;
            patch->fromNotes = forward ? ledger.referenceNotes : notes;
            patch->toNotes = forward ? notes : ledger.referenceNotes;
            patch->fromLayout = forward ? ledger.referenceLayout : layout;
            patch->toLayout = forward ? layout : ledger.referenceLayout;
            patch->steps = 1 + static_cast<int>(middle.size());
            patch->middle = std::move(middle);
            owner->soundPatch = std::move(patch);
        }
    }

    catchUp(ledger.reference, composite);
    catchUp(ledger.referenceWarped, audio.warpedOriginal);
    catchUp(ledger.referenceWarpedSource, audio.warpedSourceAudio);
    ledger.referenceLayout = std::move(layout);
    ledger.referenceNotes = std::move(notes);
    ledger.token = token;
    ledger.open.clear();
}

std::size_t bytesHeld(const Ledger& ledger, const PitchUndoManager& history)
{
    std::size_t total = 0;
    for (const auto* buffer : {&ledger.reference, &ledger.referenceWarped, &ledger.referenceWarpedSource})
        total += static_cast<std::size_t>(buffer->getNumChannels()) *
                 static_cast<std::size_t>(buffer->getNumSamples()) * sizeof(float);
    for (size_t i = 0; i < history.undoCount(); ++i)
        if (const auto& patch = history.undoAt(i)->soundPatch)
            total += patch->bytes();
    for (size_t i = 0; i < history.redoCount(); ++i)
        if (const auto& patch = history.redoAt(i)->soundPatch)
            total += patch->bytes();
    return total;
}

} // namespace soundhistory
