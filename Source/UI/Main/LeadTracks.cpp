#include "LeadTracks.h"

#include "../../Audio/SourceAudio.h"
#include "../../Audio/TailPad.h"
#include "../../Utils/Constants.h"
#include "../../Models/SessionSave.h"
#include "../../Undo/SongActions.h"
#include "../../Undo/SongKeyEdits.h"
#include "../../Undo/SongSettingsSync.h"

#include <algorithm>
#include <cmath>

LeadTracks::LeadTracks(Session& sessionToUse, SessionMixer& mixerToUse, Canvas& canvasToUse)
    : session(sessionToUse), mixer(mixerToUse), canvas(canvasToUse),
      song(std::make_unique<PitchUndoManager>(kHistorySteps))
{
    numbered(*song);
}

void LeadTracks::numbered(PitchUndoManager& history)
{
    history.nextSerial = [this] { return ++serial; };
    // A new step anywhere: what could be redone anywhere else goes too.
    history.onActionAdded = [this, added = &history]
    {
        if (song.get() != added)
            song->clearRedo();
        for (auto& [id, other] : entries)
            if (other.history != nullptr && other.history.get() != added)
                other.history->clearRedo();
    };
}

LeadTracks::HistoryStep LeadTracks::undoTarget() const
{
    HistoryStep best;
    std::uint64_t latest = 0;
    if (song->undoSerial() > latest)
    {
        latest = song->undoSerial();
        best = {song.get(), {}};
    }
    for (const auto& [id, lead] : entries)
        if (lead.history != nullptr && isLead(id) && lead.history->undoSerial() > latest)
        {
            latest = lead.history->undoSerial();
            best = {lead.history.get(), id};
        }
    return best;
}

LeadTracks::HistoryStep LeadTracks::redoTarget() const
{
    HistoryStep best;
    std::uint64_t earliest = 0;
    const auto consider = [&](PitchUndoManager& history, const juce::String& id)
    {
        const auto at = history.redoSerial();
        if (at != 0 && (earliest == 0 || at < earliest))
        {
            earliest = at;
            best = {&history, id};
        }
    };
    consider(*song, {});
    for (const auto& [id, lead] : entries)
        if (lead.history != nullptr && isLead(id))
            consider(*lead.history, id);
    return best;
}

int LeadTracks::contentFrames() const
{
    int frames = 0;
    for (const auto& id : session.editableIds())
        if (const auto* project = projectOf(id); project != nullptr && sessionsave::hasContent(*project))
            frames = std::max(frames, tailpad::minimumFrames(*project));
    if (const auto* band = session.instrumental(); band != nullptr && band->sampleRate > 0 && band->samples > 0)
        frames = std::max(frames, static_cast<int>(std::ceil(static_cast<double>(band->samples) / band->sampleRate *
                                                             SAMPLE_RATE / HOP_SIZE)));
    return frames;
}

int LeadTracks::timelineFrames() const
{
    const int set = static_cast<int>(std::ceil(session.getLengthSeconds() * SAMPLE_RATE / HOP_SIZE));
    int frames = std::max(contentFrames(), set);
    if (opening)
        for (const auto& id : session.editableIds())
            if (const auto* project = projectOf(id); project != nullptr && sessionsave::hasContent(*project))
                frames = std::max(frames, project->getAudioData().getNumFrames());
    return frames;
}

float LeadTracks::emptyTimelineSeconds() const
{
    return static_cast<float>(timelineFrames() * static_cast<double>(HOP_SIZE) / SAMPLE_RATE);
}

void LeadTracks::setOpening(bool on)
{
    if (opening == on)
        return;
    opening = on;
    if (!on)
        fitLengths();
}

void LeadTracks::fitLengths()
{
    if (!tailpad::isEnabled())
        return;
    const int frames = timelineFrames();
    bool canvasChanged = false;
    // The canvas's lead with nothing in it: as long as the project, so what
    // there is - the accompaniment, the other leads - can be played.
    if (auto* shown = canvas.shown(); shown != nullptr && !sessionsave::hasContent(*shown))
    {
        const float seconds = emptyTimelineSeconds();
        if (shown->getAudioData().emptyTimelineSeconds != seconds)
        {
            shown->getAudioData().emptyTimelineSeconds = seconds;
            if (onCanvasAudioChanged)
                onCanvasAudioChanged();
        }
    }
    for (const auto& id : session.editableIds())
    {
        auto* project = projectOf(id);
        // A project just put on the canvas gives its own length first
        // (shownProjectReplaced): until then it is not fitted.
        if (id == active && project != keyMet)
            continue;
        if (project == nullptr || !sessionsave::hasContent(*project) || !tailpad::setTimelineFrames(*project, frames))
            continue;
        if (id == active)
            canvasChanged = true;
        else
            giveLayer(id);
    }
    if (canvasChanged)
    {
        metCanvas(); // its warp map changed with its length: not a stretch
        if (onCanvasAudioChanged)
            onCanvasAudioChanged();
    }
}

void LeadTracks::applyLength(double seconds)
{
    session.setLengthSeconds(seconds);
    fitLengths();
    changed();
}

void LeadTracks::setProjectLength(double seconds, const juce::String& name)
{
    const double content = contentFrames() * static_cast<double>(HOP_SIZE) / SAMPLE_RATE;
    // Shorter than what is in it is not cut: it is as long as its content.
    const double after = seconds <= content ? 0.0 : seconds;
    const double before = session.getLengthSeconds();
    if (after == before)
        return;
    song->addAction(std::make_unique<ProjectLengthAction>([this](double s) { applyLength(s); }, before, after,
                                                          name));
    applyLength(after);
}

void LeadTracks::recordSongKeyStep(const juce::String& name)
{
    syncKeyFromCanvas();
    const auto now = session.getKey();
    if (now == keyAtLastStep)
        return;
    song->addAction(std::make_unique<SongKeyAction>([this](const SongKey& key) { applySongKey(key); },
                                                    keyAtLastStep, now, name));
    keyAtLastStep = now;
}

void LeadTracks::applySongKey(const SongKey& key)
{
    session.setKey(key);
    for (const auto& id : session.editableIds())
        if (auto* project = projectOf(id); project != nullptr && sessionsave::hasContent(*project))
            songkey::applyTo(key, *project);
    keyAtLastStep = key;
    metCanvas();
    if (onSongKeyApplied)
        onSongKeyApplied();
}

void LeadTracks::changed()
{
    if (onChanged)
        onChanged();
}

bool LeadTracks::isLead(const juce::String& id) const
{
    const auto* track = session.find(id);
    return track != nullptr && track->isEditable();
}

LeadTracks::Entry& LeadTracks::entry(const juce::String& id)
{
    auto& found = entries[id];
    if (found.history == nullptr)
    {
        found.history = std::make_unique<PitchUndoManager>(kHistorySteps);
        numbered(*found.history);
    }
    return found;
}

const LeadTracks::Entry* LeadTracks::find(const juce::String& id) const
{
    const auto found = entries.find(id);
    return found != entries.end() ? &found->second : nullptr;
}

Project* LeadTracks::projectOf(const juce::String& id) const
{
    if (!isLead(id))
        return nullptr;
    if (id == active)
        return canvas.shown();
    const auto* found = find(id);
    return found != nullptr ? found->project.get() : nullptr;
}

LeadTracks::Status LeadTracks::status(const juce::String& id) const
{
    if (const auto* found = find(id); found != nullptr && found->missing)
        return Status::missing;
    const auto* project = projectOf(id);
    return project != nullptr && sessionsave::hasContent(*project) ? Status::ready : Status::empty;
}

std::vector<std::pair<juce::String, const Project*>> LeadTracks::projectsWithContent() const
{
    std::vector<std::pair<juce::String, const Project*>> out;
    for (const auto& id : session.editableIds())
        if (const auto* project = projectOf(id); project != nullptr && sessionsave::hasContent(*project))
            out.emplace_back(id, project);
    return out;
}

PitchUndoManager& LeadTracks::historyOf(const juce::String& id)
{
    return *entry(id).history;
}

void LeadTracks::reset(const juce::String& firstId)
{
    if (onAboutToChange)
        onAboutToChange();
    entries.clear(); // what was put aside, with its history
    song->clear();
    removedHeld.clear();
    opening = false;
    keyAtLastStep = session.getKey();
    active = firstId;
    keyMet = nullptr;
    keyLaidOutFor = {};
    for (const auto& id : session.editableIds())
        entry(id);
    mixer.setVoiceTrack(firstId);
    changed();
}

void LeadTracks::giveLayer(const juce::String& id)
{
    const auto* found = find(id);
    if (found == nullptr || found->project == nullptr || !sessionsave::hasContent(*found->project))
        return;
    // The same audio it plays as the voice: the recording with its edits.
    auto playback = sourceaudio::build(found->project->getAudioData());
    mixer.setLeadAudio(id, std::move(playback.audio), playback.sampleRate, found->project->getVolume());
}

void LeadTracks::keyToLeadsAside()
{
    for (auto& [id, aside] : entries)
        if (id != active && aside.project != nullptr && sessionsave::hasContent(*aside.project))
            songkey::applyTo(session.getKey(), *aside.project);
}

void LeadTracks::metCanvas()
{
    const auto* shown = canvas.shown();
    keyMet = shown;
    keyLaidOutFor = shown != nullptr ? shown->getAudioData().warpMap : warp::WarpMap{};
}

songkey::Followed LeadTracks::syncKeyFromCanvas()
{
    auto* shown = canvas.shown();
    // An empty lead has no key of its own to give; one not met yet neither.
    if (shown == nullptr || shown != keyMet || !sessionsave::hasContent(*shown))
        return songkey::Followed::nothing;
    const auto followed = songkey::follow(session, *shown, keyLaidOutFor);
    if (followed == songkey::Followed::sessionTook)
        keyToLeadsAside();
    return followed;
}

bool LeadTracks::syncSettingsFromCanvas()
{
    auto* shown = canvas.shown();
    if (shown == nullptr || shown != keyMet || !sessionsave::hasContent(*shown))
        return false;
    const auto candidate = songsettings::fromProject(*shown);
    if (songsettings::same(session.getSettings(), candidate))
        return false;
    session.setSettings(candidate);
    for (auto& [id, aside] : entries)
        if (id != active && aside.project != nullptr && sessionsave::hasContent(*aside.project))
            songsettings::applyTo(candidate, *aside.project);
    return true;
}

namespace
{
SongLocators locatorsOf(const Project& project)
{
    const auto& loop = project.getLoopRange();
    SongLocators locators;
    locators.set = loop.endSeconds > loop.startSeconds || loop.enabled;
    locators.left = loop.startSeconds;
    locators.right = loop.endSeconds;
    locators.cycle = loop.enabled;
    return locators;
}

// The lead's loop range as the song's locators say; whether it changed.
bool giveLocators(const SongLocators& locators, Project& project)
{
    if (!locators.set || locatorsOf(project) == locators)
        return false;
    project.setLoopRange(locators.left, locators.right);
    project.setLoopEnabled(locators.cycle);
    return true;
}
} // namespace

bool LeadTracks::syncLocatorsFromCanvas()
{
    auto* shown = canvas.shown();
    if (shown == nullptr || shown != keyMet || !sessionsave::hasContent(*shown))
        return false;
    const auto candidate = locatorsOf(*shown);
    if (!candidate.set || candidate == session.getLocators())
        return false;
    session.setLocators(candidate);
    for (auto& [id, aside] : entries)
        if (id != active && aside.project != nullptr && sessionsave::hasContent(*aside.project))
            giveLocators(candidate, *aside.project);
    return true;
}

bool LeadTracks::clearLocators()
{
    bool changedAny = session.getLocators() != SongLocators{};
    session.setLocators({});
    const auto clear = [&changedAny](Project& project)
    {
        const auto& loop = project.getLoopRange();
        if (loop.startSeconds == 0.0 && loop.endSeconds == 0.0 && !loop.enabled)
            return;
        project.setLoopRange(0.0, 0.0);
        project.setLoopEnabled(false);
        changedAny = true;
    };
    if (auto* shown = canvas.shown())
        clear(*shown);
    for (auto& [id, aside] : entries)
        if (aside.project != nullptr)
            clear(*aside.project);
    return changedAny;
}

bool LeadTracks::activate(const juce::String& id)
{
    if (!isLead(id) || id == active)
        return false;
    if (onAboutToChange)
        onAboutToChange();

    syncKeyFromCanvas();
    syncSettingsFromCanvas();
    syncLocatorsFromCanvas();

    // The lead going: put aside, as it is.
    const auto going = active;
    auto taken = canvas.take();
    if (isLead(going) && taken != nullptr && sessionsave::hasContent(*taken))
    {
        for (auto& note : taken->getNotes())
            note.setSelected(false);
        entry(going).project = std::move(taken);
    }
    taken.reset();

    // The voice first: the mixer plays no layer for the lead that is the voice.
    active = id;
    mixer.setVoiceTrack(id);
    mixer.clearLeadAudio(id);
    if (isLead(going))
        giveLayer(going);

    // The lead coming: the song's key, then onto the canvas with its history.
    auto& coming = entry(id);
    auto project = std::move(coming.project);
    if (project == nullptr)
        project = std::make_unique<Project>();
    else
    {
        songkey::applyTo(session.getKey(), *project);
        songsettings::applyTo(session.getSettings(), *project);
        if (tailpad::isEnabled())
            tailpad::setTimelineFrames(*project, timelineFrames());
        giveLocators(session.getLocators(), *project);
    }
    canvas.show(std::move(project), *coming.history);
    metCanvas();
    changed();
    return true;
}

void LeadTracks::shownProjectReplaced(bool savedOnDisk)
{
    auto& shown = entry(active);
    shown.missing = false;
    shown.missingFile = juce::File();
    shown.history->clear();
    if (auto* lead = canvas.shown(); tailpad::isEnabled() && lead != nullptr && sessionsave::hasContent(*lead))
    {
        // Saved longer than what is in it (a track file alone keeps the
        // project's length as its own): that is the project's length.
        const int own = lead->getAudioData().getNumFrames();
        if (session.getLengthSeconds() <= 0.0 && own > contentFrames())
            session.setLengthSeconds(own * static_cast<double>(HOP_SIZE) / SAMPLE_RATE);
        // Held at the project's length as it is opened: no change of its own.
        if (tailpad::setTimelineFrames(*lead, timelineFrames()) && onCanvasAudioChanged)
            onCanvasAudioChanged();
    }
    const auto* project = canvas.shown();
    shown.savedSnapshot =
        savedOnDisk && project != nullptr ? sessionsave::trackSnapshot(*project) : juce::String();
    if (auto* lead = canvas.shown(); lead != nullptr && sessionsave::hasContent(*lead))
    {
        const auto before = session.getKey();
        songkey::adopt(session, *lead);
        if (!(session.getKey() == before))
            keyToLeadsAside();
        // The A4 reference, tempo and grid: the session's if it has them.
        const bool hadSettings = session.getSettings().set;
        songsettings::adopt(session, *lead);
        if (!hadSettings)
            for (auto& [id, aside] : entries)
                if (id != active && aside.project != nullptr && sessionsave::hasContent(*aside.project))
                    songsettings::applyTo(session.getSettings(), *aside.project);
    }
    keyAtLastStep = session.getKey(); // a key met on opening is no step
    fitLengths(); // a longer lead makes the others as long
    // The locators: the session's if it has them, else this lead's.
    if (auto* lead = canvas.shown(); lead != nullptr && sessionsave::hasContent(*lead))
    {
        if (session.getLocators().set)
            giveLocators(session.getLocators(), *lead);
        else if (locatorsOf(*lead).set)
        {
            session.setLocators(locatorsOf(*lead));
            for (auto& [id, aside] : entries)
                if (id != active && aside.project != nullptr && sessionsave::hasContent(*aside.project))
                    giveLocators(session.getLocators(), *aside.project);
        }
    }
    metCanvas();
    changed();
}

void LeadTracks::remove(const juce::String& id)
{
    if (!isLead(id) || session.editableCount() <= 1)
        return;
    if (onAboutToChange)
        onAboutToChange();
    if (id == active)
    {
        const auto ids = session.editableIds();
        const auto at = std::find(ids.begin(), ids.end(), id) - ids.begin();
        const auto& other = at > 0 ? ids[static_cast<size_t>(at - 1)] : ids[static_cast<size_t>(at + 1)];
        activate(other);
    }
    mixer.clearLeadAudio(id);
    mixer.removeTrack(id);
    entries.erase(id);
    changed();
}

bool LeadTracks::removeAsStep(const juce::String& id, const juce::String& name)
{
    if (!isLead(id) || session.editableCount() <= 1)
        return false;
    if (onAboutToChange)
        onAboutToChange();
    if (id == active)
    {
        const auto ids = session.editableIds();
        const auto at = std::find(ids.begin(), ids.end(), id) - ids.begin();
        activate(at > 0 ? ids[static_cast<size_t>(at - 1)] : ids[static_cast<size_t>(at + 1)]);
    }
    auto removed = std::make_shared<Removed>();
    removed->track = *session.find(id);
    removed->index = session.indexOf(id);
    removed->entry = std::move(entry(id));
    entries.erase(id);
    mixer.clearLeadAudio(id);
    mixer.removeTrack(id);
    const auto restore = [this, lead = removed]()
    {
        if (lead == nullptr || session.find(lead->track.id) != nullptr)
            return;
        if (onAboutToChange)
            onAboutToChange();
        session.insertTrack(lead->track, lead->index);
        entries[lead->track.id] = std::move(lead->entry);
        if (session.getActiveTrackId().isEmpty())
            session.setActiveTrack(active);
        mixer.sync();
        giveLayer(lead->track.id);
        changed();
    };
    const auto takeAgain = [this, lead = removed]()
    {
        if (lead == nullptr || session.find(lead->track.id) == nullptr)
            return;
        if (lead->track.id == active)
            return; // shown again by then: left as it is
        if (onAboutToChange)
            onAboutToChange();
        lead->track = *session.find(lead->track.id);
        lead->index = session.indexOf(lead->track.id);
        lead->entry = std::move(entry(lead->track.id));
        entries.erase(lead->track.id);
        mixer.clearLeadAudio(lead->track.id);
        mixer.removeTrack(lead->track.id);
        changed();
    };
    removedHeld.push_back(removed);
    song->addAction(std::make_unique<SongStepAction>(restore, takeAgain, name));
    changed();
    return true;
}

juce::String LeadTracks::addLeadAsStep(const juce::String& name)
{
    const auto id = session.addTrack(SessionTrack::Kind::editable);
    entry(id);
    auto added = std::make_shared<Removed>();
    removedHeld.push_back(added);
    const auto takeAway = [this, id, lead = added]()
    {
        if (lead == nullptr || session.find(id) == nullptr || session.editableCount() <= 1)
            return;
        if (onAboutToChange)
            onAboutToChange();
        if (id == active)
        {
            const auto ids = session.editableIds();
            const auto at = std::find(ids.begin(), ids.end(), id) - ids.begin();
            activate(at > 0 ? ids[static_cast<size_t>(at - 1)] : ids[static_cast<size_t>(at + 1)]);
        }
        lead->track = *session.find(id);
        lead->index = session.indexOf(id);
        lead->entry = std::move(entry(id));
        entries.erase(id);
        mixer.clearLeadAudio(id);
        mixer.removeTrack(id);
        changed();
    };
    const auto putBack = [this, id, lead = added]()
    {
        if (lead == nullptr || session.find(id) != nullptr || lead->track.id.isEmpty())
            return;
        if (onAboutToChange)
            onAboutToChange();
        session.insertTrack(lead->track, lead->index);
        entries[id] = std::move(lead->entry);
        mixer.sync();
        giveLayer(id);
        changed();
    };
    song->addAction(std::make_unique<SongStepAction>(takeAway, putBack, name));
    changed();
    return id;
}

juce::String LeadTracks::addLead()
{
    const auto id = session.addTrack(SessionTrack::Kind::editable);
    entry(id);
    changed();
    return id;
}

juce::int64 LeadTracks::estimatedBytes() const
{
    const auto bytesOf = [](const Project& project)
    {
        const auto& a = project.getAudioData();
        const auto buffer = [](const juce::AudioBuffer<float>& b)
        { return static_cast<juce::int64>(b.getNumChannels()) * b.getNumSamples() * 4; };
        juce::int64 bytes = buffer(a.waveform) + buffer(a.originalWaveform) + buffer(a.sourceAudio) +
                            buffer(a.warpedOriginal) + buffer(a.warpedSourceAudio);
        bytes += static_cast<juce::int64>(a.melSpectrogram.size()) * (NUM_MELS * 4 + 24);
        bytes += static_cast<juce::int64>(a.f0.size()) * 4 * 8;
        return bytes;
    };
    juce::int64 total = 0;
    for (const auto& id : session.editableIds())
        if (const auto* project = projectOf(id); project != nullptr && sessionsave::hasContent(*project))
        {
            total += bytesOf(*project);
            if (id != active) // its layer: the recording with its edits, at the device's rate
                total += static_cast<juce::int64>(project->getAudioData().sourceAudio.getNumChannels()) *
                         project->getAudioData().sourceAudio.getNumSamples() * 4;
        }
    for (const auto& kept : removedHeld)
        if (const auto held = kept.lock(); held != nullptr && held->entry.project != nullptr)
            total += bytesOf(*held->entry.project);
    return total;
}

void LeadTracks::setMissing(const juce::String& id, const juce::File& file)
{
    if (!isLead(id))
        return;
    auto& missing = entry(id);
    missing.missing = true;
    missing.missingFile = file;
    changed();
}

juce::File LeadTracks::missingFile(const juce::String& id) const
{
    const auto* found = find(id);
    return found != nullptr ? found->missingFile : juce::File();
}

void LeadTracks::rebuildLeadLayers()
{
    for (const auto& id : session.editableIds())
        if (id != active)
            giveLayer(id);
}

juce::String LeadTracks::snapshotOf(const juce::String& id) const
{
    const auto* project = projectOf(id);
    return project != nullptr && sessionsave::hasContent(*project) ? sessionsave::trackSnapshot(*project)
                                                                    : juce::String();
}

bool LeadTracks::isDirty(const juce::String& id) const
{
    const auto snapshot = snapshotOf(id);
    if (snapshot.isEmpty())
        return false;
    const auto* found = find(id);
    return found == nullptr || found->savedSnapshot.isEmpty() || found->savedSnapshot != snapshot;
}

bool LeadTracks::anyDirty() const
{
    const auto ids = session.editableIds();
    return std::any_of(ids.begin(), ids.end(), [this](const juce::String& id) { return isDirty(id); });
}

void LeadTracks::markSaved(const juce::String& id)
{
    if (isLead(id))
        entry(id).savedSnapshot = snapshotOf(id);
}

void LeadTracks::markUnsaved(const juce::String& id)
{
    if (isLead(id))
        entry(id).savedSnapshot.clear();
}
