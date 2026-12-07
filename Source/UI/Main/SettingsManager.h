#pragma once

#include <map>
#include "../../Audio/PitchDetectorType.h"
#include "../../Audio/SynthesisEngineType.h"
#include "../../Audio/Vocoder.h"
#include "../../JuceHeader.h"
#include "../../Models/Project.h"
#include "ExportHelper.h"
#include "../../Utils/PlatformPaths.h"
#include "../../Utils/UI/UiScale.h"
#include <functional>

/**
 * Manages application settings and configuration persistence.
 */
class SettingsManager
{
public:
  SettingsManager();
  ~SettingsManager() = default;

  void setVocoder(Vocoder *v) { vocoder = v; }

  void loadSettings();
  void applySettings();
  juce::String getDevice() const { return device; }
  void setDevice(const juce::String &d)
  {
    device = d;
    hasStoredDeviceSetting = true;
  }
  bool hasStoredDevice() const { return hasStoredDeviceSetting; }
  int getThreads() const { return threads; }
  void setThreads(int t) { threads = t; }
  PitchDetectorType getPitchDetectorType() const { return pitchDetectorType; }
  void setPitchDetectorType(PitchDetectorType t) { pitchDetectorType = t; }
  SynthesisEngineType getSynthesisEngineType() const { return synthesisEngineType; }
  void setSynthesisEngineType(SynthesisEngineType t) { synthesisEngineType = t; }
  // Resolved, not raw: with nothing stored this is the provider's default
  // device, which is not always device 0 (see GpuDeviceList).
  int getGPUDeviceId() const;
  void setGPUDeviceId(int id)
  {
    gpuDeviceId = id;
    hasStoredGpuDeviceIdSetting = true;
  }
  bool hasStoredGpuDeviceId() const { return hasStoredGpuDeviceIdSetting; }
  juce::String getLanguage() const { return language; }
  void setLanguage(const juce::String &lang) { language = lang; }

  // Config (config.json - window state, last file)
  void loadConfig();
  void saveConfig();
  void setLastFilePath(const juce::File &file) { lastFilePath = file; }
  juce::File getLastFilePath() const { return lastFilePath; }
  void setRecentFiles(const juce::StringArray &files) { recentFiles = files; }
  const juce::StringArray &getRecentFiles() const { return recentFiles; }
  // When each recent file was last opened (the welcome screen says so); kept
  // for the files in the list only.
  void setRecentOpened(const juce::String &path, juce::Time when) { recentOpened[path] = when.toMilliseconds(); }
  std::map<juce::String, juce::Time> getRecentOpened() const
  {
    std::map<juce::String, juce::Time> times;
    for (const auto &[path, ms] : recentOpened)
      if (recentFiles.contains(path))
        times[path] = juce::Time(ms);
    return times;
  }
  void setWindowSize(int w, int h)
  {
    windowWidth = w;
    windowHeight = h;
  }
  int getWindowWidth() const { return windowWidth; }
  int getWindowHeight() const { return windowHeight; }
  bool getFollowSystemAudioOutput() const { return followSystemAudioOutput; }
  void setFollowSystemAudioOutput(bool follow)
  {
    followSystemAudioOutput = follow;
  }
  juce::String getPreferredAudioOutputDevice() const
  {
    return preferredAudioOutputDevice;
  }
  void setPreferredAudioOutputDevice(const juce::String &name)
  {
    preferredAudioOutputDevice = name;
  }
  // Serialised juce::AudioDeviceManager state (device type, device names,
  // sample rate, buffer size). Restored at launch so the standalone app comes
  // back on the device the user picked, not the platform default.
  juce::String getAudioDeviceState() const { return audioDeviceState; }
  void setAudioDeviceState(const juce::String &xml) { audioDeviceState = xml; }
  juce::String getSkippedUpdateVersion() const { return skippedUpdateVersion; }
  void setSkippedUpdateVersion(const juce::String &version)
  {
    skippedUpdateVersion = version;
  }
  double getUiBrightnessPercent() const { return uiBrightnessPercent; }
  void setUiBrightnessPercent(double percent)
  {
    uiBrightnessPercent = juce::jlimit(75.0, 200.0, percent);
  }
  // The interface size the user picked: 100, 150 or 200 (UiScale.h).
  int getUiScalePercent() const { return uiScalePercent; }
  void setUiScalePercent(int percent)
  {
    uiScalePercent = uiscale::snapped(percent);
    uiScaleChosenHere = true;
  }
  // The plug-in's, a value of its own (the user, 2026-12-03; PluginUiScale.h).
  int getPluginUiScalePercent() const { return pluginUiScalePercent; }
  void setPluginUiScalePercent(int percent)
  {
    pluginUiScalePercent = uiscale::snapped(percent);
    pluginUiScaleChosenHere = true;
  }
  /** The size saved under `key`: the one chosen here, else the one in the
   *  file now (the standalone and the plug-in's host each read the file once
   *  and save all of it; the other may have chosen its size since), else
   *  `mine`. */
  static int sizeToSave(bool chosenHere, int mine, const juce::var &stored, const juce::Identifier &key);
  /** The same for the colour scheme: the one chosen here, else the file's, else `mine`. */
  static juce::String schemeToSave(bool chosenHere, const juce::String &mine, const juce::var &stored);
  /** The welcome screen's backdrop (WelcomeBackdrop.h: plain, indigo,
   *  fuji, harbor, lowtide; the user, 2026-12-05: plain by default). */
  juce::String getWelcomeBackdrop() const { return welcomeBackdrop; }
  void setWelcomeBackdrop(const juce::String &name) { welcomeBackdrop = name; }
  /** The colour scheme (Theme.h's keys: default, aizome, ...; the user,
   *  2026-12-05: one for the standalone and the plug-in alike). */
  juce::String getColourScheme() const { return colourScheme; }
  /** The user chose it here: saved from now on (else what the file holds is
   *  kept, as the other may have chosen one since; see sizeToSave). */
  void setColourScheme(const juce::String &key)
  {
    colourScheme = key;
    colourSchemeChosenHere = true;
  }
  /** Chosen in another window of this process: what this one saves, if it chose one. */
  void followColourScheme(const juce::String &key) { colourScheme = key; }
  /** The scheme config.json holds now, before anything else is read (the
   *  splash, the plug-in's editor). */
  static juce::String readColourScheme();
  bool getShowBreathsAndSibilance() const { return showBreathsAndSibilance; }
  void setNoiseVisibility(bool show) { showBreathsAndSibilance = show; }
  bool getLiveAuditionEnabled() const { return liveAuditionEnabled; }
  void setLiveAuditionEnabled(bool enabled) { liveAuditionEnabled = enabled; }
  /** How notes are coloured (NoteRenderer::Colouring: 0 pitch accuracy,
   *  1 track colour, 2 in the key or not; the standalone's View menu). */
  int getNoteColouring() const { return noteColouring; }
  void setNoteColouring(int mode) { noteColouring = juce::jlimit(0, 2, mode); }
  /** The wizard's "tidy track names" tick, as last left (the files page). */
  /** The standalone's metronome volume (dB, metronome::kMinDb to kMaxDb;
   *  the right-click slider on its button). */
  float getMetronomeVolumeDb() const { return metronomeVolumeDb; }
  void setMetronomeVolumeDb(float dB) { metronomeVolumeDb = dB; }
  bool getTidyTrackNames() const { return tidyTrackNames; }
  void setTidyTrackNames(bool tidy) { tidyTrackNames = tidy; }
  /** The standalone's track list, as wide as last dragged (the user,
   *  2026-11-30). */
  int getTrackListWidth() const { return trackListWidth; }
  void setTrackListWidth(int width) { trackListWidth = width; }
  bool getFollowPlayback() const { return followPlayback; }
  void setFollowPlayback(bool follow) { followPlayback = follow; }

  const std::optional<ExportHelper::ExportSettings> &getExportSettings() const
  {
    return exportSettings;
  }
  void setExportSettings(const ExportHelper::ExportSettings &settings)
  {
    exportSettings = settings;
  }

  // View settings
  bool getOverviewVisible() const { return overviewVisible; }
  void setOverviewVisible(bool visible) { overviewVisible = visible; }
  // ARA editor: Track mode (whole track) vs Clip mode (selected clip's source).
  bool getTrackViewMode() const { return trackViewMode; }
  void setTrackViewMode(bool track) { trackViewMode = track; }
  // Track list: colour rows with the DAW's track colour, or the default.
  bool getUseDawTrackColour() const { return useDawTrackColour; }
  void setUseDawTrackColour(bool use) { useDawTrackColour = use; }
  void setShowDeltaPitch(bool show) { showDeltaPitch = show; }
  void setShowBasePitch(bool show) { showBasePitch = show; }
  void setShowSegmentsDebug(bool show) { showSegmentsDebug = show; }
  void setShowGameValuesDebug(bool show) { showGameValuesDebug = show; }
  void setShowNoteFramesDebug(bool show) { showNoteFramesDebug = show; }
  void setShowUvInterpolationDebug(bool show) { showUvInterpolationDebug = show; }
  void setShowActualF0Debug(bool show) { showActualF0Debug = show; }
  void setShowCleanedF0Debug(bool show) { showCleanedF0Debug = show; }
  void setShowVocoderF0Debug(bool show) { showVocoderF0Debug = show; }
  bool getShowDeltaPitch() const { return showDeltaPitch; }
  bool getShowBasePitch() const { return showBasePitch; }
  bool getShowSegmentsDebug() const { return showSegmentsDebug; }
  bool getShowGameValuesDebug() const { return showGameValuesDebug; }
  bool getShowNoteFramesDebug() const { return showNoteFramesDebug; }
  bool getShowUvInterpolationDebug() const { return showUvInterpolationDebug; }
  bool getShowActualF0Debug() const { return showActualF0Debug; }
  bool getShowCleanedF0Debug() const { return showCleanedF0Debug; }
  bool getShowVocoderF0Debug() const { return showVocoderF0Debug; }
  // The right panel's settings kept for every project (EditPreferences):
  // the grid, the ruler, the snapping, Snap (J).
  EditPreferences getEditPreferences() const { return editPreferences; }
  void setEditPreferences(const EditPreferences &preferences) { editPreferences = preferences; }

  // Callbacks
  std::function<void()> onSettingsChanged;

private:
  static juce::File getSettingsFile();
  static juce::File getConfigFile();

  Vocoder *vocoder = nullptr;

  // Settings
  juce::String device = "CPU";
  bool hasStoredDeviceSetting = false;
  int threads = 0;
  PitchDetectorType pitchDetectorType = PitchDetectorType::Ensemble;
  SynthesisEngineType synthesisEngineType = defaultSynthesisEngineType();
  int gpuDeviceId = 0;
  bool hasStoredGpuDeviceIdSetting = false;
  // "auto" follows the system language until the user picks one.
  juce::String language = "auto";

  // Config
  std::optional<ExportHelper::ExportSettings> exportSettings;
  juce::File lastFilePath;
  juce::StringArray recentFiles;
  std::map<juce::String, juce::int64> recentOpened; // path -> ms since 1970
  int windowWidth = 1000;
  int windowHeight = 628;
  bool overviewVisible = false;
  // ARA starts in Track mode unless the user saved a different preference.
  bool trackViewMode = true;
  bool useDawTrackColour = true;
  EditPreferences editPreferences;
  bool showDeltaPitch = true;
  bool showBasePitch = false;
  bool showSegmentsDebug = false;
  bool showGameValuesDebug = false;
  bool showNoteFramesDebug = false;
  bool showUvInterpolationDebug = false;
  bool showActualF0Debug = false;
  bool showCleanedF0Debug = false;
  bool showVocoderF0Debug = false;
  bool followSystemAudioOutput = true;
  juce::String preferredAudioOutputDevice;
  juce::String audioDeviceState;
  juce::String skippedUpdateVersion;
  double uiBrightnessPercent = 100.0;
  juce::String welcomeBackdrop{"plain"};
  juce::String colourScheme{"default"};
  bool colourSchemeChosenHere = false;
  int uiScalePercent = uiscale::kDefault;
  int pluginUiScalePercent = uiscale::kDefault;
  bool uiScaleChosenHere = false;
  bool pluginUiScaleChosenHere = false;
  bool showBreathsAndSibilance = true;
  bool liveAuditionEnabled = false;
  bool followPlayback = true;
  int noteColouring = 0;
  bool tidyTrackNames = true;
  float metronomeVolumeDb = -6.0f; // metronome::kDefaultDb
  int trackListWidth = 250;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SettingsManager)
};
