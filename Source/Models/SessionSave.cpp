#include "SessionSave.h"

#include "../Utils/SHA256Utils.h"
#include "ProjectSerializer.h"
#include "SessionSerializer.h"

#include <algorithm>
#include <limits>

namespace sessionsave
{
namespace
{
const char* const kTrackExtension = "pitchnet";

// The lead a save of one track file is about: the one on the canvas, else
// the first given.
const TrackToSave* primary(const Tracks& tracks)
{
    for (const auto& track : tracks)
        if (track.active && track.project != nullptr)
            return &track;
    for (const auto& track : tracks)
        if (track.project != nullptr)
            return &track;
    return nullptr;
}

const TrackToSave* findTrack(const Tracks& tracks, const juce::String& id)
{
    for (const auto& track : tracks)
        if (track.id == id)
            return &track;
    return nullptr;
}

// The leads with something to write, in the session's order (those the
// session does not list after, as given).
std::vector<const TrackToSave*> withContent(const Session& session, const Tracks& tracks)
{
    std::vector<const TrackToSave*> out;
    for (const auto& track : tracks)
        if (track.project != nullptr && hasContent(*track.project))
            out.push_back(&track);
    std::stable_sort(out.begin(), out.end(), [&session](const TrackToSave* a, const TrackToSave* b) {
        const int ia = session.indexOf(a->id), ib = session.indexOf(b->id);
        const int last = std::numeric_limits<int>::max();
        return (ia < 0 ? last : ia) < (ib < 0 ? last : ib);
    });
    return out;
}
} // namespace

juce::String snapshot(const Session& session)
{
    auto json = SessionSerializer::toJson(session, {});
    json.getDynamicObject()->removeProperty("activeTrack"); // a switch is no change
    return juce::JSON::toString(json, true);
}

juce::String trackSnapshot(const Project& project)
{
    auto json = ProjectSerializer::toJson(project);
    // Window geometry, the view and the playhead do not change the document's
    // edited content.
    json.getDynamicObject()->removeProperty("uiWidth");
    json.getDynamicObject()->removeProperty("uiHeight");
    json.getDynamicObject()->removeProperty("view");
    return juce::JSON::toString(json, true);
}

bool hasContent(const Project& project)
{
    return project.getAudioData().waveform.getNumSamples() > 0 || !project.getNotes().empty();
}

bool needsSessionFile(const Session& session)
{
    return session.referenceCount() > 0 || session.getFile() != juce::File{} || session.editableCount() > 1;
}

bool needsName(const Session& session, const Tracks& tracks, bool saveAs)
{
    if (saveAs)
        return true;
    if (needsSessionFile(session))
        return session.getFile() == juce::File{};
    const auto* track = primary(tracks);
    return track == nullptr || track->project->getProjectFilePath() == juce::File{};
}

juce::String nameExtension(const Session& session)
{
    return needsSessionFile(session) ? SessionSerializer::extension() : juce::String(kTrackExtension);
}

juce::String trackFileBase(const juce::String& sessionStem, const juce::String& trackName)
{
    // Letter by letter, in any case (never juce::String::startsWith on text
    // that is not ASCII: it compares bytes as many as there are letters).
    const auto lowered = [](const juce::String& from)
    {
        std::u32string out;
        for (auto c : from)
            out.push_back(static_cast<char32_t>(juce::CharacterFunctions::toLowerCase(c)));
        return out;
    };
    const auto stem = lowered(sessionStem.trim());
    const auto name = lowered(trackName);
    auto rest = trackName;
    if (!stem.empty() && name.size() > stem.size() && name.compare(0, stem.size(), stem) == 0)
    {
        // Only a whole word: "error - Harmo", not "errors".
        const auto next = name[stem.size()];
        if (juce::String(" -_.~").containsChar(static_cast<juce::juce_wchar>(next)) || next == 0x3000 ||
            next == 0x30FB)
        {
            auto after = trackName.substring(static_cast<int>(stem.size()));
            while (after.isNotEmpty() && (juce::String(" -_.~").containsChar(after[0]) || after[0] == 0x3000 ||
                                          after[0] == 0x30FB))
                after = after.substring(1);
            if (after.isNotEmpty())
                rest = after;
        }
    }
    return sessionStem + " - " + rest;
}

juce::File suggestedName(const Session& session, const Tracks& tracks, const juce::String& songTitle)
{
    const auto extension = nameExtension(session);
    if (needsSessionFile(session) && session.getFile() != juce::File{})
        return session.getFile();
    if (const auto title = juce::File::createLegalFileName(songTitle.trim()); needsSessionFile(session) &&
                                                                              title.isNotEmpty())
    {
        auto folder = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
        if (const auto* track = primary(tracks))
        {
            if (track->project->getProjectFilePath() != juce::File{})
                folder = track->project->getProjectFilePath().getParentDirectory();
            else if (track->project->getFilePath().existsAsFile())
                folder = track->project->getFilePath().getParentDirectory();
        }
        return folder.getChildFile(title + "." + extension);
    }
    if (const auto* track = primary(tracks))
    {
        if (track->project->getProjectFilePath() != juce::File{})
            return track->project->getProjectFilePath().withFileExtension(extension);
        if (track->project->getFilePath().existsAsFile())
            return track->project->getFilePath().withFileExtension(extension);
    }
    return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
        .getChildFile("Untitled." + extension);
}

Target target(const Session& session, const Tracks& tracks, bool saveAs, const juce::File& named)
{
    Target result;
    const bool anew = needsName(session, tracks, saveAs);
    if (!needsSessionFile(session))
    {
        const auto* track = primary(tracks);
        if (track != nullptr && hasContent(*track->project))
            result.tracks.push_back({track->id,
                                     anew ? named.withFileExtension(kTrackExtension)
                                          : track->project->getProjectFilePath(),
                                     true});
        return result;
    }
    result.sessionFile = anew ? named.withFileExtension(SessionSerializer::extension()) : session.getFile();

    const auto leads = withContent(session, tracks);
    const auto stem = result.sessionFile.getFileNameWithoutExtension();
    const auto folder = result.sessionFile.getParentDirectory();
    std::vector<juce::File> taken;
    for (const auto* lead : leads)
    {
        const auto own = lead->project->getProjectFilePath();
        const bool keep = !saveAs && own != juce::File{};
        TrackTarget track{lead->id, own, saveAs || !keep || lead->dirty || lead->active};
        if (!keep)
        {
            if (leads.size() == 1)
                track.file = result.sessionFile.withFileExtension(kTrackExtension);
            else
            {
                const auto* entry = session.find(lead->id);
                auto name = juce::File::createLegalFileName(entry != nullptr ? entry->name : juce::String());
                if (name.trim().isEmpty())
                    name = "Track";
                const auto base = trackFileBase(stem, name);
                for (int n = 1;; ++n)
                {
                    const auto candidate =
                        folder.getChildFile((n == 1 ? base : base + " " + juce::String(n)) + "." + kTrackExtension);
                    const bool clash = std::find(taken.begin(), taken.end(), candidate) != taken.end() ||
                                       (candidate.exists() && candidate != own);
                    if (!clash)
                    {
                        track.file = candidate;
                        break;
                    }
                }
            }
        }
        taken.push_back(track.file);
        result.tracks.push_back(std::move(track));
    }
    return result;
}

juce::File anotherFileOverwritten(const Target& target, const Tracks& tracks)
{
    for (const auto& track : target.tracks)
    {
        if (!track.write || track.file == juce::File{} || !track.file.existsAsFile())
            continue;
        const auto* lead = findTrack(tracks, track.id);
        if (lead == nullptr || lead->project == nullptr || track.file != lead->project->getProjectFilePath())
            return track.file;
    }
    return {};
}

bool wouldOverwriteAnotherTrackFile(const Target& target, const Tracks& tracks)
{
    return anotherFileOverwritten(target, tracks) != juce::File{};
}

WriteResult write(Session& session, const Tracks& tracks, const Target& target)
{
    WriteResult result;
    const bool anyTrack = std::any_of(target.tracks.begin(), target.tracks.end(),
                                      [](const TrackTarget& t) { return t.write && t.file != juce::File{}; });
    if (!anyTrack && target.sessionFile == juce::File{})
        return result;

    for (const auto& track : target.tracks)
    {
        if (!track.write || track.file == juce::File{})
            continue;
        const auto* lead = findTrack(tracks, track.id);
        if (lead == nullptr || lead->project == nullptr)
        {
            result.failed.push_back(track.id);
            continue;
        }
        auto& project = *lead->project;
        // What the recording is, for the project to know it by when it is opened.
        const auto recording = project.getFilePath();
        if (recording.existsAsFile())
            project.setAudioSha256(SHA256Utils::fileSHA256(recording));
        if (!ProjectSerializer::saveToFile(project, track.file))
        {
            result.failed.push_back(track.id);
            continue;
        }
        project.setProjectFilePath(track.file);
        if (auto* entry = session.find(track.id))
            entry->file = track.file;
        result.written.push_back(track.id);
    }

    if (target.sessionFile != juce::File{} && result.failed.empty())
    {
        for (const auto& lead : tracks)
            if (lead.active)
                session.setActiveTrack(lead.id);
        result.sessionWritten = SessionSerializer::saveToFile(session, target.sessionFile);
        if (result.sessionWritten)
            session.setFile(target.sessionFile);
    }
    result.ok = result.failed.empty() && (target.sessionFile == juce::File{} || result.sessionWritten);
    return result;
}
} // namespace sessionsave
