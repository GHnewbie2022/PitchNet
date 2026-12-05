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
    if (const auto lead = leads.find(id); lead != leads.end())
        return lead->second.status;
    const auto found = entries.find(id);
    return found != entries.end() ? found->second.status : Status::none;
}

double SessionMixer::rmsOf(const juce::String& id) const
{
    const auto found = entries.find(id);
    return found != entries.end() ? found->second.rms : 0.0;
}

const std::vector<float>& SessionMixer::peaksOf(const juce::String& id) const
{
    static const std::vector<float> none;
    const auto found = entries.find(id);
    return found != entries.end() ? found->second.peaks : none;
}

const std::vector<float>& SessionMixer::detailOf(const juce::String& id) const
{
    static const std::vector<float> none;
    const auto found = entries.find(id);
    return found != entries.end() ? found->second.detail : none;
}

bool SessionMixer::isReading() const
{
    return std::any_of(entries.begin(), entries.end(),
                       [](const auto& entry) { return entry.second.status == Status::loading; }) ||
           std::any_of(leads.begin(), leads.end(),
                       [](const auto& lead) { return lead.second.status == Status::loading; });
}

const SessionTrack* SessionMixer::voiceTrack() const
{
    const auto* track = session.find(voiceTrackId);
    return track != nullptr && track->isEditable() ? track : session.firstEditable();
}

void SessionMixer::setVoiceTrack(const juce::String& id)
{
    voiceTrackId = id;
    applyLevels();
}

void SessionMixer::setLeadAudio(const juce::String& id, juce::AudioBuffer<float> audio, int rate,
                                float projectVolumeDb)
{
    const auto* track = session.find(id);
    if (engine == nullptr || track == nullptr || !track->isEditable() || track == voiceTrack())
        return;
    auto& lead = leads[id];
    lead.projectVolumeDb = projectVolumeDb;
    if (rate == engine->getDeviceRate())
    {
        loader.cancel(id);
        engine->setLayer(id, std::move(audio), rate);
        lead.status = Status::ready;
        applyLevels();
        changed();
        return;
    }
    // Brought to the device's rate first; until then the lead is not heard.
    engine->removeLayer(id);
    lead.status = Status::loading;
    loader.request(id, std::move(audio), rate, engine->getDeviceRate(),
                   [this, id](std::shared_ptr<referenceaudio::Loaded> loaded) { leadConverted(id, std::move(loaded)); });
    changed();
}

void SessionMixer::leadConverted(const juce::String& id, std::shared_ptr<referenceaudio::Loaded> loaded)
{
    const auto found = leads.find(id);
    const auto* track = session.find(id);
    if (found == leads.end() || engine == nullptr || track == nullptr || track == voiceTrack())
        return;
    if (!loaded->ok() || loaded->rate != engine->getDeviceRate())
    {
        // The device changed rate meanwhile: the window gives it again.
        found->second.status = Status::none;
        changed();
        if (loaded->ok() && onLeadAudioNeeded)
            onLeadAudioNeeded();
        return;
    }
    const int rate = loaded->rate;
    engine->setLayer(id, std::move(loaded->audio), rate);
    found->second.status = Status::ready;
    applyLevels();
    changed();
}

juce::String SessionMixer::describeLeads() const
{
    juce::String text;
    const auto* voice = voiceTrack();
    text << "voice " << (voice != nullptr ? voice->name + " (" + voice->id + ")" : juce::String("none"));
    if (engine != nullptr)
        text << ", device " << engine->getDeviceRate() << " Hz, voice heard "
             << (voice == nullptr || session.isAudible(*voice) ? "yes" : "no");
    if (auditioning)
        text << ", key check";
    for (const auto& track : session.getTracks())
    {
        if (!track.isEditable() || &track == voice)
            continue;
        const auto lead = leads.find(track.id);
        text << "; " << track.name << " (" << track.id << "): ";
        if (lead == leads.end())
        {
            text << "no layer given";
            continue;
        }
        text << (lead->second.status == Status::ready     ? "ready"
                 : lead->second.status == Status::loading ? "converting"
                                                          : "none");
        if (engine == nullptr || !engine->hasLayer(track.id))
        {
            text << ", not in the engine";
            continue;
        }
        text << ", heard " << (engine->isLayerAudible(track.id) ? "yes" : "no") << ", "
             << juce::String(engine->getLayerGainDb(track.id), 1) << " dB, " << engine->getLayerRate(track.id)
             << " Hz, muted " << (track.muted ? "yes" : "no") << ", solo " << (track.solo ? "yes" : "no");
    }
    return text;
}

void SessionMixer::clearLeadAudio(const juce::String& id)
{
    loader.cancel(id);
    if (engine != nullptr && leads.count(id) > 0)
        engine->removeLayer(id);
    if (leads.erase(id) > 0)
        changed();
}

void SessionMixer::applyLevels()
{
    if (engine == nullptr)
        return;
    // The lead on the canvas is the project's own audio in the engine.
    const auto* voice = voiceTrack();
    engine->setVoiceGainDb(voice != nullptr ? voice->gainDb : Session::kEditableDefaultDb);
    engine->setVoiceAudible(auditioning ? auditionVoice : voice == nullptr || session.isAudible(*voice));
    for (const auto& track : session.getTracks())
        if (track.isReference())
        {
            engine->setLayerGainDb(track.id, track.gainDb);
            engine->setLayerAudible(track.id, heard(track));
        }
        else if (const auto lead = leads.find(track.id); lead != leads.end() && engine->hasLayer(track.id))
        {
            // As loud as when it is the voice: its level and its project's own volume.
            engine->setLayerGainDb(track.id, track.gainDb + lead->second.projectVolumeDb);
            engine->setLayerAudible(track.id, heard(track));
        }
}

bool SessionMixer::heard(const SessionTrack& track) const
{
    if (auditioning)
        return track.isEditable() ? auditionVoice : track.id == auditionId;
    return session.isAudible(track);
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
    leads.clear();
    voiceTrackId.clear();
    auditioning = false;
    auditionId.clear();
    sync();
}

void SessionMixer::sync()
{
    if (engine == nullptr)
        return;

    // Leads gone, or now on the canvas: their layers go.
    for (auto lead = leads.begin(); lead != leads.end();)
    {
        const auto* track = session.find(lead->first);
        if (track == nullptr || !track->isEditable() || track == voiceTrack())
        {
            loader.cancel(lead->first);
            engine->removeLayer(lead->first);
            lead = leads.erase(lead);
        }
        else
        {
            ++lead;
        }
    }

    // What the engine or the loader has of reference tracks that are gone.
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
    entry.rms = loaded->rms;
    entry.peaks = std::move(loaded->peaks);
    entry.detail = std::move(loaded->detail);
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
    leads.erase(id);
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
    // The leads put aside: their audio is the window's to give again. Until
    // it is, what the engine holds at the old rate is not heard.
    if (!leads.empty() && onLeadAudioNeeded)
        onLeadAudioNeeded();
    changed();
}
