#include "SessionMixer.h"

#include <algorithm>

SessionMixer::SessionMixer(Session& sessionToPlay) : session(sessionToPlay) {}

void SessionMixer::setEngine(AudioEngine* engineToUse)
{
    engine = engineToUse;
}

void SessionMixer::changed()
{
    if (onChanged)
        onChanged();
}

SessionMixer::Status SessionMixer::status(const juce::String& id) const
{
    const auto found = entries.find(id);
    return found != entries.end() ? found->second.status : Status::none;
}

bool SessionMixer::isReading() const
{
    return std::any_of(entries.begin(), entries.end(),
                       [](const auto& entry) { return entry.second.status == Status::loading; });
}

void SessionMixer::applyLevels()
{
    if (engine == nullptr)
        return;
    // The editable track is the project's own audio in the engine.
    const auto* voice = session.firstEditable();
    engine->setVoiceGainDb(voice != nullptr ? voice->gainDb : Session::kEditableDefaultDb);
    engine->setVoiceAudible(auditioning ? auditionVoice : voice == nullptr || session.isAudible(*voice));
    for (const auto& track : session.getTracks())
        if (track.isReference())
        {
            engine->setLayerGainDb(track.id, track.gainDb);
            engine->setLayerAudible(track.id, heard(track));
        }
}

bool SessionMixer::heard(const SessionTrack& track) const
{
    return auditioning ? track.id == auditionId : session.isAudible(track);
}

void SessionMixer::audition(const juce::String& onlyReferenceId, bool voiceToo)
{
    auditioning = true;
    auditionId = onlyReferenceId;
    auditionVoice = voiceToo;
    applyLevels();
}

void SessionMixer::endAudition()
{
    if (!auditioning)
        return;
    auditioning = false;
    auditionId.clear();
    applyLevels();
}

juce::String SessionMixer::addEmptyReference()
{
    const auto id = session.addTrack(SessionTrack::Kind::reference);
    entries[id] = {};
    changed();
    return id;
}

void SessionMixer::sessionReplaced()
{
    loader.cancelAll();
    if (engine != nullptr)
        engine->clearLayers();
    entries.clear();
    auditioning = false;
    auditionId.clear();
    sync();
}

void SessionMixer::sync()
{
    if (engine == nullptr)
        return;

    // What the engine or the loader has of tracks that are gone.
    for (auto entry = entries.begin(); entry != entries.end();)
    {
        const auto* track = session.find(entry->first);
        if (track == nullptr || !track->isReference())
        {
            loader.cancel(entry->first);
            engine->removeLayer(entry->first);
            entry = entries.erase(entry);
        }
        else
        {
            ++entry;
        }
    }

    for (const auto& track : session.getTracks())
    {
        if (!track.isReference())
            continue;
        auto& entry = entries[track.id];
        if (!track.hasFile())
        {
            loader.cancel(track.id);
            engine->removeLayer(track.id);
            entry = {};
            continue;
        }
        if (entry.status == Status::loading)
            continue; // on its way
        if (entry.file == track.file)
        {
            if (entry.status == Status::missing)
                continue; // not asked for again until another file is given
            if (entry.status == Status::ready && engine->hasLayer(track.id) &&
                engine->getLayerRate(track.id) == engine->getDeviceRate())
                continue;
        }
        read(track.id, track.file, Reading::linked, {});
    }
    applyLevels();
    changed();
}

void SessionMixer::read(const juce::String& id, const juce::File& file, Reading how, Done done)
{
    if (engine == nullptr)
    {
        if (done)
            done(false);
        return;
    }
    entries[id].status = Status::loading;
    loader.request(id, file, engine->getDeviceRate(),
                   [this, id, file, how, done](std::shared_ptr<referenceaudio::Loaded> loaded)
                   { answered(id, file, how, done, std::move(loaded)); });
}

void SessionMixer::answered(const juce::String& id, const juce::File& file, Reading how, const Done& done,
                            std::shared_ptr<referenceaudio::Loaded> loaded)
{
    auto* track = session.find(id);
    if (track == nullptr || engine == nullptr)
    {
        entries.erase(id);
        if (done)
            done(false);
        return;
    }
    // The device changed rate while it was read: again, for the rate there is now.
    if (loaded->ok() && loaded->rate != engine->getDeviceRate())
    {
        read(id, file, how, done);
        return;
    }

    auto& entry = entries[id];
    if (!loaded->ok())
    {
        if (how == Reading::added)
        {
            // Nothing was there before it: the track goes again.
            session.removeTrack(id);
            entries.erase(id);
        }
        else if (how == Reading::replacing || how == Reading::relocating)
        {
            // The track keeps what it had.
            entry.status = engine->hasLayer(id) ? Status::ready
                                                : track->hasFile() ? Status::missing : Status::none;
        }
        else
        {
            entry.status = Status::missing;
            entry.file = file;
            engine->removeLayer(id);
        }
        if (how != Reading::linked && !done && onUnreadable)
            onUnreadable(file);
        changed();
        if (done)
            done(false);
        tellOfMissing();
        return;
    }

    // What the session says of the file. One chosen now, or one that no
    // longer reads as it did when it was linked (edited, or another file
    // under the name), is not known to be aligned: the wizard asks.
    const bool sameShape = track->sampleRate == loaded->fileRate &&
                           track->channels == loaded->fileChannels && track->samples == loaded->fileSamples;
    const bool asLinked = track->file == file && sameShape;
    if (!asLinked)
    {
        // A track still named after the file it had takes the new file's name.
        if (track->file != file && track->name == track->file.getFileNameWithoutExtension())
            track->name = file.getFileNameWithoutExtension();
        track->file = file;
        track->sampleRate = loaded->fileRate;
        track->channels = loaded->fileChannels;
        track->samples = loaded->fileSamples;
        // Found again elsewhere and reading as it did: the same audio.
        if (!(how == Reading::relocating && sameShape))
            track->aligned = false;
    }
    const int rate = loaded->rate;
    engine->setLayer(id, std::move(loaded->audio), rate);
    engine->setLayerGainDb(id, track->gainDb);
    engine->setLayerAudible(id, heard(*track));
    entry.status = Status::ready;
    entry.file = file;
    entry.missingTold = false;
    changed();
    if (done)
        done(true);
    tellOfMissing();
}

void SessionMixer::tellOfMissing()
{
    if (isReading() || !onMissing)
        return;
    std::vector<juce::String> ids;
    for (const auto& track : session.getTracks())
    {
        const auto found = entries.find(track.id);
        if (found != entries.end() && found->second.status == Status::missing && !found->second.missingTold)
        {
            found->second.missingTold = true;
            ids.push_back(track.id);
        }
    }
    if (!ids.empty())
        onMissing(ids);
}

juce::String SessionMixer::addReference(const juce::File& file, Done done)
{
    const auto id = session.addTrack(SessionTrack::Kind::reference, file);
    read(id, file, Reading::added, std::move(done));
    changed();
    return id;
}

void SessionMixer::replaceReference(const juce::String& id, const juce::File& file, Done done)
{
    const auto* track = session.find(id);
    if (track == nullptr || !track->isReference())
    {
        if (done)
            done(false);
        return;
    }
    read(id, file, Reading::replacing, std::move(done));
    changed();
}

void SessionMixer::relocateReference(const juce::String& id, const juce::File& file, Done done)
{
    const auto* track = session.find(id);
    if (track == nullptr || !track->isReference())
    {
        if (done)
            done(false);
        return;
    }
    read(id, file, Reading::relocating, std::move(done));
    changed();
}

void SessionMixer::removeTrack(const juce::String& id)
{
    if (!session.removeTrack(id))
        return;
    loader.cancel(id);
    if (engine != nullptr)
        engine->removeLayer(id);
    entries.erase(id);
    applyLevels(); // a soloed track gone lets the others be heard again
    changed();
}

void SessionMixer::setGainDb(const juce::String& id, float dB)
{
    if (auto* track = session.find(id))
    {
        track->gainDb = juce::jlimit(-60.0f, 12.0f, dB);
        applyLevels();
    }
}

void SessionMixer::setMuted(const juce::String& id, bool muted)
{
    if (auto* track = session.find(id))
    {
        track->muted = muted;
        applyLevels();
    }
}

void SessionMixer::setSolo(const juce::String& id, bool solo)
{
    if (auto* track = session.find(id))
    {
        track->solo = solo;
        applyLevels();
    }
}

void SessionMixer::deviceRateChanged()
{
    if (engine == nullptr)
        return;
    // What the engine holds is at the rate the device had, and is not heard
    // until it is given again. A read on its way sees the new rate itself
    // when it is answered.
    for (const auto& track : session.getTracks())
    {
        const auto found = entries.find(track.id);
        if (track.isReference() && track.hasFile() && found != entries.end() &&
            found->second.status == Status::ready)
            read(track.id, track.file, Reading::linked, {});
    }
    changed();
}
