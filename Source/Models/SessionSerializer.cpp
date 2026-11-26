#include "SessionSerializer.h"

#include <algorithm>

namespace
{
const char* const kType = "pitchnet-session";

juce::String kindName(SessionTrack::Kind kind)
{
    return kind == SessionTrack::Kind::editable ? "editable" : "reference";
}

// A mode a key can be in; anything else read back is major.
ScaleMode keyMode(const juce::var& value)
{
    const int mode = static_cast<int>(value);
    if (mode < static_cast<int>(ScaleMode::Major) || mode > static_cast<int>(ScaleMode::WholeTone))
        return ScaleMode::Major;
    return static_cast<ScaleMode>(mode);
}

int pitchClass(const juce::var& value) { return (static_cast<int>(value) % 12 + 12) % 12; }

juce::var keyToJson(const SongKey& key)
{
    auto* object = new juce::DynamicObject();
    object->setProperty("root", key.root);
    object->setProperty("mode", static_cast<int>(key.mode));
    object->setProperty("confirmed", key.confirmed);
    juce::Array<juce::var> changes;
    for (const auto& change : key.changes)
    {
        auto* entry = new juce::DynamicObject();
        entry->setProperty("seconds", change.seconds);
        entry->setProperty("root", change.root);
        entry->setProperty("mode", static_cast<int>(change.mode));
        changes.add(juce::var(entry));
    }
    object->setProperty("changes", changes);
    return juce::var(object);
}

juce::var settingsToJson(const SongSettings& settings)
{
    auto* object = new juce::DynamicObject();
    object->setProperty("pitchReferenceHz", settings.pitchReferenceHz);
    object->setProperty("tempoBpm", settings.tempoBpm);
    object->setProperty("beatNumerator", settings.beatNumerator);
    object->setProperty("beatDenominator", settings.beatDenominator);
    object->setProperty("gridDivision", static_cast<int>(settings.gridDivision));
    object->setProperty("displayMode", static_cast<int>(settings.displayMode));
    return juce::var(object);
}

// Read back through a Project's own setters, which keep each in its range.
SongSettings settingsFromJson(const juce::var& json)
{
    SongSettings settings;
    if (!json.isObject())
        return settings;
    Project bounds;
    bounds.setPitchReferenceHz(static_cast<int>(json.getProperty("pitchReferenceHz", 440)));
    bounds.setTimelineTempoBpm(static_cast<double>(json.getProperty("tempoBpm", 120.0)));
    bounds.setTimelineBeatSignature(static_cast<int>(json.getProperty("beatNumerator", 4)),
                                    static_cast<int>(json.getProperty("beatDenominator", 4)));
    bounds.setTimelineGridDivision(static_cast<TimelineGridDivision>(
        static_cast<int>(json.getProperty("gridDivision", static_cast<int>(TimelineGridDivision::Quarter)))));
    bounds.setTimelineDisplayMode(static_cast<int>(json.getProperty("displayMode", 0)) == 1
                                      ? TimelineDisplayMode::Time
                                      : TimelineDisplayMode::Beats);
    settings.set = true;
    settings.pitchReferenceHz = bounds.getPitchReferenceHz();
    settings.tempoBpm = bounds.getTimelineTempoBpm();
    settings.beatNumerator = bounds.getTimelineBeatNumerator();
    settings.beatDenominator = bounds.getTimelineBeatDenominator();
    settings.gridDivision = bounds.getTimelineGridDivision();
    settings.displayMode = bounds.getTimelineDisplayMode();
    return settings;
}

// No "key" (format 1, or none given yet): not set.
SongKey keyFromJson(const juce::var& json)
{
    SongKey key;
    if (!json.isObject())
        return key;
    key.set = true;
    key.root = pitchClass(json.getProperty("root", 0));
    key.mode = keyMode(json.getProperty("mode", static_cast<int>(ScaleMode::Major)));
    key.confirmed = static_cast<bool>(json.getProperty("confirmed", false));
    if (const auto* changes = json.getProperty("changes", juce::var()).getArray())
        for (const auto& saved : *changes)
        {
            const double seconds = static_cast<double>(saved.getProperty("seconds", 0.0));
            if (!(seconds > 0.0))
                continue;
            key.changes.push_back({seconds, pitchClass(saved.getProperty("root", 0)),
                                   keyMode(saved.getProperty("mode", static_cast<int>(ScaleMode::Major)))});
        }
    std::stable_sort(key.changes.begin(), key.changes.end(),
                     [](const SongKeyChange& a, const SongKeyChange& b) { return a.seconds < b.seconds; });
    return key;
}
} // namespace

juce::String SessionSerializer::relativeLink(const juce::File& file, const juce::File& folder)
{
    if (file == juce::File{} || folder == juce::File{})
        return {};
    return file.getRelativePathFrom(folder).replaceCharacter('\\', '/');
}

juce::File SessionSerializer::resolve(const juce::String& relativePath, const juce::String& absolutePath,
                                      const juce::File& folder)
{
    juce::File beside;
    if (relativePath.isNotEmpty() && folder != juce::File{})
    {
        // A link to another volume is written as the absolute path it is.
        beside = juce::File::isAbsolutePath(relativePath) ? juce::File(relativePath)
                                                           : folder.getChildFile(relativePath);
        if (beside.existsAsFile())
            return beside;
    }
    if (absolutePath.isNotEmpty() && juce::File::isAbsolutePath(absolutePath))
        return juce::File(absolutePath); // found, or where it was last known to be
    return beside;
}

juce::var SessionSerializer::toJson(const Session& session, const juce::File& folder)
{
    auto* root = new juce::DynamicObject();
    root->setProperty("type", kType);
    root->setProperty("formatVersion", FORMAT_VERSION);

    juce::Array<juce::var> list;
    for (const auto& track : session.getTracks())
    {
        auto* entry = new juce::DynamicObject();
        entry->setProperty("id", track.id);
        entry->setProperty("kind", kindName(track.kind));
        entry->setProperty("name", track.name);
        entry->setProperty("path", relativeLink(track.file, folder));
        entry->setProperty("absolutePath", track.hasFile() ? track.file.getFullPathName() : juce::String());
        if (track.isReference())
        {
            entry->setProperty("sampleRate", track.sampleRate);
            entry->setProperty("channels", track.channels);
            entry->setProperty("samples", track.samples);
            entry->setProperty("aligned", track.aligned);
        }
        entry->setProperty("gainDb", track.gainDb);
        entry->setProperty("muted", track.muted);
        entry->setProperty("solo", track.solo);
        entry->setProperty("colour", track.colour);
        if (track.isEditable() && !track.showNotes)
            entry->setProperty("showNotes", false);
        list.add(juce::var(entry));
    }
    root->setProperty("tracks", list);
    root->setProperty("instrumental", session.getInstrumentalId());
    if (session.getKey().set)
        root->setProperty("key", keyToJson(session.getKey()));
    if (session.getSettings().set)
        root->setProperty("settings", settingsToJson(session.getSettings()));
    if (session.getLengthSeconds() > 0.0)
        root->setProperty("lengthSeconds", session.getLengthSeconds());
    if (session.getLocators().set)
    {
        auto* locators = new juce::DynamicObject();
        locators->setProperty("left", session.getLocators().left);
        locators->setProperty("right", session.getLocators().right);
        locators->setProperty("cycle", session.getLocators().cycle);
        root->setProperty("locators", juce::var(locators));
    }
    root->setProperty("activeTrack", session.getActiveTrackId());
    return juce::var(root);
}

bool SessionSerializer::fromJson(Session& session, const juce::var& json, const juce::File& folder)
{
    if (!json.isObject() || json.getProperty("type", "").toString() != kType)
        return false;
    const int version = static_cast<int>(json.getProperty("formatVersion", 0));
    if (version < 1 || version > FORMAT_VERSION)
        return false;
    const auto* list = json.getProperty("tracks", juce::var()).getArray();
    if (list == nullptr)
        return false;

    Session read;
    for (const auto& saved : *list)
    {
        if (!saved.isObject())
            return false;
        const auto kind = saved.getProperty("kind", "").toString();
        if (kind != "editable" && kind != "reference")
            return false;

        SessionTrack track;
        track.kind = kind == "editable" ? SessionTrack::Kind::editable : SessionTrack::Kind::reference;
        track.id = saved.getProperty("id", "").toString();
        // An id is what everything names a track by: one missing, or met
        // already, is given anew.
        if (track.id.isEmpty() || read.indexOf(track.id) >= 0)
            track.id = read.newId();
        track.name = saved.getProperty("name", "").toString();
        track.file = resolve(saved.getProperty("path", "").toString(),
                             saved.getProperty("absolutePath", "").toString(), folder);
        if (track.isReference())
        {
            track.sampleRate = static_cast<int>(saved.getProperty("sampleRate", 0));
            track.channels = static_cast<int>(saved.getProperty("channels", 0));
            track.samples = static_cast<juce::int64>(saved.getProperty("samples", 0));
            track.aligned = static_cast<bool>(saved.getProperty("aligned", false));
        }
        track.gainDb = static_cast<float>(saved.getProperty(
            "gainDb", track.isEditable() ? Session::kEditableDefaultDb : Session::kReferenceDefaultDb));
        track.muted = static_cast<bool>(saved.getProperty("muted", false));
        track.solo = static_cast<bool>(saved.getProperty("solo", false));
        track.showNotes = static_cast<bool>(saved.getProperty("showNotes", true));
        track.colour = juce::jlimit(1, Session::kColourCount,
                                    static_cast<int>(saved.getProperty("colour", read.nextColour())));
        read.tracks.push_back(std::move(track));
    }
    // Editable tracks first, each kind in the order it was written.
    std::stable_partition(read.tracks.begin(), read.tracks.end(),
                          [](const SessionTrack& track) { return track.isEditable(); });
    read.setInstrumental(json.getProperty("instrumental", "").toString()); // one that is not there: none
    read.setKey(keyFromJson(json.getProperty("key", juce::var())));
    read.setSettings(settingsFromJson(json.getProperty("settings", juce::var())));
    read.setLengthSeconds(static_cast<double>(json.getProperty("lengthSeconds", 0.0)));
    if (const auto locators = json.getProperty("locators", juce::var()); locators.isObject())
    {
        SongLocators read_;
        read_.set = true;
        read_.left = std::max(0.0, static_cast<double>(locators.getProperty("left", 0.0)));
        read_.right = std::max(read_.left, static_cast<double>(locators.getProperty("right", 0.0)));
        read_.cycle = static_cast<bool>(locators.getProperty("cycle", false)) && read_.right > read_.left;
        read.setLocators(read_);
    }
    read.setActiveTrack(json.getProperty("activeTrack", "").toString()); // not a lead of this session: none

    read.setFile(session.getFile());
    session = std::move(read);
    return true;
}

bool SessionSerializer::saveToFile(const Session& session, const juce::File& file)
{
    const auto json = toJson(session, file.getParentDirectory());
    return file.replaceWithText(juce::JSON::toString(json, false));
}

bool SessionSerializer::loadFromFile(Session& session, const juce::File& file)
{
    const auto json = juce::JSON::parse(file.loadFileAsString());
    Session read;
    if (!fromJson(read, json, file.getParentDirectory()))
        return false;
    read.setFile(file);
    session = std::move(read);
    return true;
}

Session SessionSerializer::fromProject(const Project& project)
{
    Session session;
    // Named after the recording it tunes, as the track list shows it.
    const auto recording = project.getFilePath();
    const auto voiceId =
        session.addTrack(SessionTrack::Kind::editable, project.getProjectFilePath(),
                         recording != juce::File{} ? recording.getFileNameWithoutExtension() : juce::String());
    const auto& mix = project.getLegacyMix();
    session.find(voiceId)->gainDb = mix.vocalGainDb;

    if (mix.hasBacking())
    {
        const auto id = session.addTrack(SessionTrack::Kind::reference, mix.backingFile);
        auto* track = session.find(id);
        track->sampleRate = mix.backingSampleRate;
        track->channels = mix.backingChannels;
        track->samples = mix.backingSamples;
        track->aligned = mix.backingAligned;
        track->gainDb = mix.backingGainDb;
        track->muted = !mix.backingAudible;
        session.setInstrumental(id);
    }
    return session;
}
