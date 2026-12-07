#pragma once

#include "../JuceHeader.h"
#include "Synthesis/RenderProgress.h"
#include "AudioEngine.h"
#include "Engine/PlaybackController.h"
#include "FCPEPitchDetector.h"
#include "SwiftF0PitchDetector.h"
#include "PitchDetectorType.h"
#include <array>
#include "RMVPEPitchDetector.h"
#include "GAMEDetector.h"
#include "Synthesis/IncrementalSynthesizer.h"
#include "SynthesisEngineType.h"
#include "Vocoder.h"
#include "../Models/Project.h"
#include "../Utils/AppLogger.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

struct SharedInferenceModels;

class EditorController
{
public:
  explicit EditorController(bool enableAudioDevice);
  ~EditorController();

  // Signal cancellation without waiting; safe to repeat before destruction.
  void requestShutdown();

  Project *getProject() const { return project.get(); }
  std::unique_ptr<Project> takeProject() { return std::move(project); }
  void setProject(std::unique_ptr<Project> newProject);

  AudioEngine *getAudioEngine() const { return audioEngine.get(); }
  Vocoder *getVocoder() const { return vocoder.get(); }
  IncrementalSynthesizer *getIncrementalSynth() const
  {
    return incrementalSynth.get();
  }
  PlaybackController *getPlaybackController() const
  {
    return playbackController.get();
  }

  void setPitchDetectorType(PitchDetectorType type)
  {
    pitchDetectorType = type;
  }

  void setSynthesisEngineType(SynthesisEngineType type)
  {
    synthesisEngineType = type;
    if (incrementalSynth)
      incrementalSynth->setSynthesisEngine(type);
  }

  SynthesisEngineType getSynthesisEngineType() const
  {
    return synthesisEngineType;
  }

  // Called on the message thread when a render failure forced the engine
  // from the AI vocoder to classic (PSOLA), so the UI can follow.
  std::function<void(SynthesisEngineType)> onSynthesisEngineFallback;

  void setDeviceConfig(const juce::String &deviceName, int gpuDeviceId)
  {
    device = deviceName;
    deviceId = gpuDeviceId;
  }

  void reloadInferenceModels(bool async);
  // The vocoder's model loaded on a thread of its own, once (it is called
  // with the pitch models' load): the first edit would otherwise load it on
  // the message thread, about 74 ms.
  void preloadVocoder();
  bool isSelectedPitchDetectorLoaded() const;
  // Diagnostics: RMVPE, FCPE and SwiftF0 F0 on their own frame grids, from
  // the last Ensemble analysis (empty after a single-detector one).
  const std::array<std::vector<float>, 3> &getLastEnsembleSource() const
  {
    return lastEnsembleSource;
  }
  bool isInferenceBusy() const;
  /// An incremental render is running (it writes the project's composite).
  bool isRenderBusy() const;
  /** Nothing renders and nothing waits to (`pendingRerun` as given to
   *  resynthesizeIncrementalAsync). A request made while a render runs
   *  starts none of its own: it cancels that render, which runs again and
   *  ends with the first request's callback - so that callback, not the
   *  later request's, is when the wait is over, and only if this holds
   *  then. */
  bool renderingIsOver(const std::atomic<bool> &pendingRerun) const
  {
    return !isRenderBusy() && !pendingRerun.load();
  }
  /// Called as an incremental render is about to start, with nothing running
  /// (the standalone hands a waiting undo its sound here, SoundHistory.h).
  std::function<void(Project &)> beforeIncrementalRender;
  // How far the render resynthesizeIncrementalAsync started has come, 0 to
  // 1, on the message thread (IncrementalSynthesizer::setFractionListener,
  // RenderProgress.h). Reruns after a newer edit start again from 0.
  std::function<void(RenderFraction)> onRenderFraction;
  bool isLoading() const { return isLoadingAudio.load(); }

  using ProgressCallback =
      std::function<void(double, const juce::String &)>;
  using LoadCompleteCallback =
      std::function<void(const juce::AudioBuffer<float> &)>;
  using CancelCallback = std::function<void()>;

  void loadAudioFileAsync(const juce::File &file,
                          const ProgressCallback &onProgress,
                          const LoadCompleteCallback &onComplete,
                          const CancelCallback &onCancelled);
  void setHostAudioAsync(const juce::AudioBuffer<float> &buffer,
                         double sampleRate,
                         const ProgressCallback &onProgress,
                         const LoadCompleteCallback &onComplete);
  void requestCancelLoading();

  /** Where recordings' analyses are kept (AnalysisCache.h); none (the
   *  default, and the plug-in's): analysed every time. */
  void setAnalysisCacheFolder(const juce::File &folder);
  juce::File getAnalysisCacheFolder() const;
  /** What an analysis depends on besides the recording. */
  juce::String analysisSettings() const;

  void resynthesizeIncrementalAsync(
      Project &project,
      const std::function<void(const juce::String &)> &onProgress,
      const std::function<void(bool)> &onComplete,
      std::atomic<bool> &pendingRerun,
      bool isPluginMode);

  void analyzeAudio(Project &targetProject,
                    const std::function<void(double, const juce::String &)>
                        &onProgress,
                    std::function<void()> onComplete = nullptr);

  // The pitch of part of the analysis audio (44.1 kHz mono), as
  // analyzeAudio detects it with the current detector: f0 (Hz, 0 =
  // unvoiced) and voicing over `frames` analysis frames from the first
  // sample. False when the detector is not loaded or fails. Used to analyse
  // again the parts of a recording edited outside (RecordingChange.h).
  bool detectPitch(const float *samples, int numSamples, int frames,
                   std::vector<float> &f0, std::vector<bool> &voiced);

  /** GAME's notes found already, from the audio alone, while the pitch was
   *  being found (analyzeAudio; the user, 2026-11-29: faster). */
  struct EarlyNotes
  {
    bool ran = false;
    std::vector<GAMEDetector::NoteEvent> notes;
    std::vector<GAMEDetector::ChunkRange> chunks;
    juce::String error;
  };

  void segmentIntoNotes(Project &targetProject,
                        std::function<void()> onStreamingUpdate = nullptr,
                        std::function<void(double)> onProgress = nullptr,
                        const EarlyNotes *early = nullptr);

  void analyzeAudioAsync(
      const std::function<void(Project &)> &onProjectReady,
      const std::function<void()> &onProjectChanged);

  void segmentIntoNotesAsync(
      const std::function<void(Project &)> &onProjectReady,
      const std::function<void()> &onNotesChanged);

private:
  // If the vocoder had to load on CPU, move an AI engine to classic (PSOLA)
  // and tell the UI. Returns true when it switched.
  bool switchToClassicIfVocoderOnCpu();

  // Unguarded bodies of analyzeAudio()/segmentIntoNotes(). The public
  // wrappers catch exceptions so a failure on a loader thread shows an
  // error instead of terminating the app.
  void analyzeAudioImpl(Project &targetProject,
                        const std::function<void(double, const juce::String &)>
                            &onProgress,
                        std::function<void()> onComplete);
  void segmentIntoNotesImpl(Project &targetProject,
                            std::function<void()> onStreamingUpdate,
                            std::function<void(double)> onProgress,
                            const EarlyNotes *early);
  static void reportAnalysisException(const juce::String &where,
                                      const juce::String &what);
  GPUProvider getProviderFromDevice(const juce::String &device) const;
  std::unique_ptr<Project> project;
  std::unique_ptr<AudioEngine> audioEngine;
  // Analysis models come from a SharedInferenceModels set (see the .cpp).
  // modelPtrMutex guards these pointers; analysis copies them first, so a
  // device switch never frees models that are still running.
  mutable std::mutex modelPtrMutex;
  std::shared_ptr<SharedInferenceModels> sharedModels;
  std::shared_ptr<FCPEPitchDetector> fcpePitchDetector;
  std::shared_ptr<RMVPEPitchDetector> rmvpePitchDetector;
  std::shared_ptr<SwiftF0PitchDetector> swiftF0PitchDetector;
  std::shared_ptr<GAMEDetector> gameDetector;
  // Generation of the installed set; an older load never replaces a newer one.
  std::uint64_t installedGeneration = 0;
  std::atomic<std::uint64_t> reloadGeneration{0};
  std::unique_ptr<Vocoder> vocoder;
  std::unique_ptr<IncrementalSynthesizer> incrementalSynth;
  std::unique_ptr<PlaybackController> playbackController;

  juce::File fcpeModelPath;
  juce::File melFilterbankPath;
  juce::File centTablePath;
  juce::File rmvpeModelPath;
  juce::File swiftF0ModelPath;
  juce::File gameModelDir;
  PitchDetectorType pitchDetectorType = PitchDetectorType::Ensemble;
  std::array<std::vector<float>, 3> lastEnsembleSource;
  SynthesisEngineType synthesisEngineType = defaultSynthesisEngineType();
  juce::String device = "CPU";
  int deviceId = 0;
  mutable std::mutex analysisCacheMutex;
  juce::File analysisCacheFolder;

  std::atomic<bool> shuttingDown{false};
  std::atomic<bool> isReloadingModels{false};
  std::mutex modelLoadMutex;
  std::mutex reloadRequestMutex;
  std::function<void()> pendingReload;
  std::condition_variable reloadFinished;
  std::thread modelReloadThread;
  std::thread vocoderPreloadThread;
  std::atomic<bool> vocoderPreloadStarted{false};

  // Async load state
  std::thread loaderThread;
  std::thread loaderJoinerThread;
  std::atomic<bool> isLoadingAudio{false};
  std::atomic<bool> cancelLoadingFlag{false};
  std::atomic<std::uint64_t> hostAnalysisJobId{0};

  // Async render state

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(EditorController)
};
