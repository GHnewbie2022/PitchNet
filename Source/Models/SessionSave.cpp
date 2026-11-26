#include "SessionSave.h"

#include "../Utils/SHA256Utils.h"
#include "ProjectSerializer.h"
#include "SessionSerializer.h"

namespace sessionsave
{
namespace
{
const char* const kTrackExtension = "pitchnet";
}

juce::String snapshot(const Session& session)
{
    return juce::JSON::toString(SessionSerializer::toJson(session, {}), true);
}

bool hasContent(const Project& project)
{
    return project.getAudioData().waveform.getNumSamples() > 0 || !project.getNotes().empty();
}

bool needsSessionFile(const Session& session)
{
    return session.referenceCount() > 0 || session.getFile() != juce::File{};
}

bool needsName(const Session& session, const Project& project, bool saveAs)
{
    if (saveAs)
        return true;
    return needsSessionFile(session) ? session.getFile() == juce::File{}
                                     : project.getProjectFilePath() == juce::File{};
}

juce::String nameExtension(const Session& session)
{
    return needsSessionFile(session) ? SessionSerializer::extension() : juce::String(kTrackExtension);
}

juce::File suggestedName(const Session& session, const Project& project)
{
    const auto extension = nameExtension(session);
    if (needsSessionFile(session) && session.getFile() != juce::File{})
        return session.getFile();
    if (project.getProjectFilePath() != juce::File{})
        return project.getProjectFilePath().withFileExtension(extension);
    if (project.getFilePath().existsAsFile())
        return project.getFilePath().withFileExtension(extension);
    return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
        .getChildFile("Untitled." + extension);
}

Target target(const Session& session, const Project& project, bool saveAs, const juce::File& named)
{
    Target result;
    const bool content = hasContent(project);
    const bool anew = needsName(session, project, saveAs);
    if (!needsSessionFile(session))
    {
        if (content)
            result.trackFile = anew ? named.withFileExtension(kTrackExtension) : project.getProjectFilePath();
        return result;
    }
    result.sessionFile = anew ? named.withFileExtension(SessionSerializer::extension()) : session.getFile();
    if (content)
        result.trackFile = !saveAs && project.getProjectFilePath() != juce::File{}
                               ? project.getProjectFilePath()
                               : result.sessionFile.withFileExtension(kTrackExtension);
    return result;
}

bool wouldOverwriteAnotherTrackFile(const Target& target, const Project& project)
{
    return target.trackFile != juce::File{} && target.trackFile.existsAsFile() &&
           target.trackFile != project.getProjectFilePath();
}

bool write(Session& session, Project& project, const Target& target)
{
    if (target.trackFile == juce::File{} && target.sessionFile == juce::File{})
        return false;
    if (target.trackFile != juce::File{})
    {
        // What the recording is, for the project to know it by when it is opened.
        const auto recording = project.getFilePath();
        if (recording.existsAsFile())
            project.setAudioSha256(SHA256Utils::fileSHA256(recording));
        if (!ProjectSerializer::saveToFile(project, target.trackFile))
            return false;
        project.setProjectFilePath(target.trackFile);
        if (auto* editable = session.editable())
            editable->file = target.trackFile;
    }
    if (target.sessionFile != juce::File{})
    {
        if (!SessionSerializer::saveToFile(session, target.sessionFile))
            return false;
        session.setFile(target.sessionFile);
    }
    return true;
}
} // namespace sessionsave
