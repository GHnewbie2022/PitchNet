#include "AnalysisCache.h"

#include "../Models/ProjectSerializer.h"

#include <algorithm>

namespace analysiscache
{
juce::File fileFor(const juce::File &folder, const juce::String &audioSha256, const juce::String &settings)
{
  // The recording's hash, then the settings' (any change gives another).
  const auto settingsKey = settings + "|format " + juce::String(kFormat);
  const auto settingsHash = juce::String::toHexString(static_cast<juce::int64>(settingsKey.hashCode64()));
  return folder.getChildFile(audioSha256.toLowerCase() + "-" + settingsHash + ".pitchnet");
}

bool store(const Project &project, const juce::File &file)
{
  if (!project.getRecordingFingerprint().isValid())
    return false; // it would embed the audio
  if (!file.getParentDirectory().createDirectory())
    return false;
  const auto written = file.replaceWithText(juce::JSON::toString(ProjectSerializer::toSavedJson(project), true));
  if (written)
    prune(file.getParentDirectory());
  return written;
}

std::unique_ptr<Project> load(const juce::File &file, const juce::File &recording,
                              const recordingchange::Progress &progress)
{
  if (!file.existsAsFile() || !recording.existsAsFile())
    return nullptr;
  auto project = std::make_unique<Project>();
  if (!ProjectSerializer::loadFromFile(*project, file) || !project->linksRecording())
    return nullptr;
  // The recording is the one analysed (its hash names the file): nothing
  // to detect again.
  const recordingchange::Detect none = [](const float *, int, int, std::vector<float> &, std::vector<bool> &) {
    return false;
  };
  const auto opened = recordingchange::openLinked(*project, recording, none, progress);
  if (opened.result != recordingchange::Opened::Result::opened || opened.changed)
    return nullptr;
  // As just analysed: no project file, nothing to save yet.
  project->setProjectFilePath({});
  project->setLinksRecording(false);
  project->setModified(false);
  file.setLastModificationTime(juce::Time::getCurrentTime()); // opened last
  return project;
}

void prune(const juce::File &folder, int kept)
{
  auto files = folder.findChildFiles(juce::File::findFiles, false, "*.pitchnet");
  if (files.size() <= kept)
    return;
  std::sort(files.begin(), files.end(), [](const juce::File &a, const juce::File &b) {
    return a.getLastModificationTime() > b.getLastModificationTime();
  });
  for (int i = kept; i < files.size(); ++i)
    files.getReference(i).deleteFile();
}
} // namespace analysiscache
