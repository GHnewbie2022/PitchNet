#pragma once
#include <array>

#include "../JuceHeader.h"
#include "../Models/Project.h"
#include "OutputLimiter.h"
#include "../Utils/BlockResampler.h"
#include "Metronome.h"
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

/**
 * Audio engine for playback and synthesis.
 */
class AudioEngine : public juce::AudioSource,
                    public juce::ChangeListener,
                    private juce::AsyncUpdater {
public:
  AudioEngine();
  ~AudioEngine() override;

  // AudioSource interface
  void prepareToPlay(int samplesPerBlockExpected, double sampleRate) override;
  void releaseResources() override;
  void
  getNextAudioBlock(const juce::AudioSourceChannelInfo &bufferToFill) override;

  // ChangeListener
  void changeListenerCallback(juce::ChangeBroadcaster *source) override;

  // Playback control
  void setProject(Project *proj) { project = proj; }
  void loadWaveform(const juce::AudioBuffer<float> &buffer, int sampleRate,
                    bool preservePosition = false);
  // The project's audio as it should be heard: the recording at its own rate
  // with edited ranges replaced (SourceAudio.h, spec Q5).
  void loadProjectAudio(const AudioData &audioData,
                        bool preservePosition = false);

  void play();
  void pause();
  void stop();
  void seek(double timeSeconds);

  // One stretch of the voice alone, played once (a note's audition, the
  // headphones on a hovered note): from start to end and then stopped, with
  // no accompaniment, other leads or loop, the voice heard even when its
  // track is muted, and faded in and out over kRangeFadeSeconds so it starts
  // and stops without a click. It stops on the sample: the position is then
  // the end, and the finish callback is not called. play(), pause(), stop()
  // and seek() end it.
  void playRangeOnce(double startSeconds, double endSeconds);
  // What plays is faded in where it begins, and faded out where it stops,
  // jumps or gives way (AuditionShape.h: kStartFadeSeconds, kStopFadeSeconds).
  // Always on in the app; the tests of other things turn it off to compare
  // the output with the audio sample for sample.
  void setEdgeFades(bool on) { edgeFades.store(on); }
  // The output limiter (OutputLimiter.h) on the transport as it plays: the
  // voice, the layers and the sound laid over, held at -0.1 dBFS with no
  // delay. Not on a stretch played once or a held note (the voice alone).
  // Always on in the app; tests of other things may turn it off.
  void setOutputLimiter(bool on) { limiterOn.store(on); }
  bool isPlayingRange() const { return rangeActive.load(); }
  static constexpr double kRangeFadeSeconds = 0.008; // = auditionshape::kOnceFadeSeconds

  // Loop control (seconds)
  void setLoopRange(double startSeconds, double endSeconds);
  void setLoopEnabled(bool enabled);
  void clearLoopRange();
  bool isLoopEnabled() const { return loopEnabled.load(); }
  // At the loop's end the transport goes back to its start through an
  // equal-power crossfade this long: what follows the end (voice and
  // layers, as heard) fades out while the start fades in, so the wrap has no
  // hard cut. At most half the loop.
  static constexpr double kLoopCrossfadeSeconds = 0.010;
  // Tests and listening comparisons only: another length, in samples (0: the
  // hard wrap there was before; -1: kLoopCrossfadeSeconds).
  void setLoopCrossfadeSamplesForTests(int samples) { loopCrossfadeOverride.store(samples); }

  // Temporary audition source. It loops independently of the project
  // transport, so previewing a note never moves the timeline playhead.
  // keepPosition: a new take of the same audio (the dragged note rendered
  // at a new pitch) carries on where the old one was, crossfaded, instead
  // of starting over. loopOverlapSamples: how much of the tail is
  // crossfaded into the head at the loop join.
  void beginAuditionLoop(const juce::AudioBuffer<float> &buffer,
                         int sampleRate, bool keepPosition = false,
                         int loopOverlapSamples = 8192);
  // Let go: what the loop goes on to is faded out over kAuditionReleaseSeconds
  // by the audio thread, whether or not the transport then plays (2026-12-03,
  // the user: a held note let go half way through clicked - it was cut
  // where it stood). The audition is over for the window at once.
  void endAuditionLoop();
  bool isAuditioning() const { return auditionActive.load() && auditionReleaseRemaining.load() == 0; }
  static constexpr double kAuditionReleaseSeconds = 0.012;

  // Reference tracks (spec section 15, the track list): audio heard beside
  // the project's own at the same place on the transport - through a seek,
  // a loop, to the end. One shorter than the project's audio is silent from
  // where it ends; the transport's length stays the project's.
  //
  // A layer is given at the device's rate (getDeviceRate): the engine does
  // not convert it - a song takes a second or two, which is for a thread
  // other than this one (ReferenceAudio.h). One at another rate stays in
  // place and is not heard. When the device changes rate the engine says so
  // (onDeviceRateChanged) and whoever gave the layers gives them again.
  //
  // A layer is named by an id of the caller's. A new one is not heard until
  // it is said to be; one given again under its id keeps its level and
  // whether it is heard. Not for the audio thread.
  void setLayer(const juce::String &id, juce::AudioBuffer<float> audio, int sampleRate);
  void removeLayer(const juce::String &id);
  void clearLayers();
  bool hasLayer(const juce::String &id) const { return findLayer(id) != nullptr; }
  int getNumLayers() const { return static_cast<int>(layers.size()); }
  int getLayerRate(const juce::String &id) const;
  void setLayerAudible(const juce::String &id, bool audible);
  bool isLayerAudible(const juce::String &id) const;
  // dB, -60 (silent) to +12.
  void setLayerGainDb(const juce::String &id, float dB);
  float getLayerGainDb(const juce::String &id) const;

  // What a layer has to be at to be heard.
  int getDeviceRate() const { return static_cast<int>(std::lround(currentSampleRate)); }
  // The device now runs at another rate (message thread, after the
  // project's own audio has been converted to it).
  std::function<void(int)> onDeviceRateChanged;

  // The project's own audio beside it: its level, and whether it is heard
  // at all (a key is checked against the accompaniment alone).
  void setVoiceGainDb(float dB);
  float getVoiceGainDb() const;
  void setVoiceAudible(bool audible) { voiceAudible.store(audible); }
  bool isVoiceAudible() const { return voiceAudible.load(); }

  // Everything at no level while set, the transport running as it does: the
  // frame rate test plays without being heard (FrameRateScript.h). With
  // PITCHNET_SILENT_OUTPUT it stays silent either way.
  void setOutputSilenced(bool silenced);

  // A sound played once over the transport, from its start to its end, while
  // the transport plays: the scale a key is confirmed with (ScaleTone.h). It
  // moves no playhead, and is gone when it ends or the transport stops.
  // (The audition loop above takes the transport's place; this is laid over.)
  void playOverlay(const juce::AudioBuffer<float> &buffer, int sampleRate);
  void stopOverlay();
  bool isOverlayPlaying() const { return overlayActive.load(); }
  void setOverlayGainDb(float dB);
  float getOverlayGainDb() const;

  // The click while the transport plays (the standalone's metronome,
  // Metronome.h): on the tempo and signature given, the bar's first beat
  // higher, heard with the voice and the layers through the loop and into
  // the output limiter; never on a stretch played once or a held note.
  // originSeconds: where the first bar begins on the transport. Message
  // thread; built again at the device's rate when that changes.
  void setMetronomeTiming(double bpm, int numerator, int denominator,
                          double originSeconds = 0.0);
  void setMetronomeEnabled(bool on) { metronomeOn.store(on); }
  bool isMetronomeEnabled() const { return metronomeOn.load(); }
  // metronome::kMinDb (silent) to kMaxDb.
  void setMetronomeGainDb(float dB);
  float getMetronomeGainDb() const { return metronomeDb.load(); }

  // The device changed rate: the project's audio is converted to it again,
  // and onDeviceRateChanged is called for the layers. Called by the engine
  // itself on the message thread; public for tests, which have no message
  // loop.
  void convertForDeviceRate();

  bool isPlaying() const { return playing; }
  double getPosition() const; // Returns position in seconds
  double getDuration() const;
  /** Where playback, going on as it is, stops or turns back: the end of the
   *  stretch played once, of the loop, or of the audio. Seconds. The window
   *  guesses the playhead no further than this (PlayheadClock.h). */
  double getPlaybackEnd() const;

  // Callbacks
  using PositionCallback = std::function<void(double)>;
  using FinishCallback = std::function<void()>;

  void setPositionCallback(PositionCallback callback) {
    std::atomic_store(&positionCallback,
                      std::make_shared<PositionCallback>(std::move(callback)));
  }
  void setFinishCallback(FinishCallback callback) {
    std::atomic_store(&finishCallback,
                      std::make_shared<FinishCallback>(std::move(callback)));
  }
  void clearCallbacks() {
    std::atomic_store(&positionCallback, std::shared_ptr<PositionCallback>{});
    std::atomic_store(&finishCallback, std::shared_ptr<FinishCallback>{});
  }

  // Audio device management
  juce::AudioDeviceManager &getDeviceManager() { return deviceManager; }
  /// Opens the output device. @p savedStateXml is the state previously
  /// captured with juce::AudioDeviceManager::createStateXml() (empty on first
  /// run); when @p followSystemDefault is set the restored state only supplies
  /// the device type and the output falls back to that type's current default
  /// device.
  void initializeAudio(const juce::String &savedStateXml = {},
                       bool followSystemDefault = true);
  void shutdownAudio();

  // Volume control (dB, -60 to +12)
  void setVolumeDb(float dB);
  float getVolumeDb() const;

private:
  struct PositionUpdateState {
    std::atomic<double> latestSeconds{0.0};
    std::atomic<bool> callbackPending{false};
  };

  juce::AudioDeviceManager deviceManager;
  juce::AudioSourcePlayer audioSourcePlayer;

  /// Publish a freshly rendered waveform for the audio thread to pick up.
  /// Called on the message thread; the swap itself happens in
  /// getNextAudioBlock() so playback is never gated on the copy.
  void publishWaveform(const juce::AudioBuffer<float> &buffer, int sampleRate);
  // Audio at another rate than the device is converted once with r8brain
  // (spec Q5 B) instead of interpolated while it plays. Message thread.
  juce::AudioBuffer<float> toDeviceRate(const juce::AudioBuffer<float> &buffer,
                                        int &sampleRate) const;
  // The device changed rate: convert the last waveform again.
  void handleAsyncUpdate() override;
  juce::AudioBuffer<float> deviceSourceWaveform; // last loadWaveform, as given
  // The project's audio to the device rate, block by block, the blocks an
  // edit did not reach taken from the last time (BlockResampler.h): whole,
  // it held the message thread 0.3 s after every edit (48 kHz recording,
  // 44.1 kHz device, 2026-12-07).
  BlockResampler waveformToDevice;
  int deviceSourceSampleRate = 0;

  /// Audio-thread side of the handoff: installs pendingWaveform and blends the
  /// outgoing samples into it across kWaveformSwapFadeSamples at the playhead.
  void applyPendingWaveformSwap();

  Project *project = nullptr;
  juce::AudioBuffer<float> currentWaveform;
  int waveformSampleRate = 44100;
  juce::AudioBuffer<float> auditionWaveform;
  int auditionSampleRate = 44100;
  // The held take as it was given (message thread): converted again when the
  // device changes rate.
  juce::AudioBuffer<float> auditionSource;
  int auditionSourceRate = 0;
  int auditionSourceOverlap = 8192;
  juce::AudioBuffer<float> previousAuditionWaveform;
  int previousAuditionSampleRate = 44100;
  int auditionLoopOverlap = 8192;
  int previousAuditionLoopOverlap = 8192;

  std::atomic<int64_t> currentPosition{0}; // Position in waveform samples
  std::atomic<int64_t> auditionPosition{0};
  std::atomic<double> auditionReadPosition{0.0};
  std::atomic<double> previousAuditionReadPosition{0.0};
  std::atomic<int> auditionTransitionSamplesRemaining{0};
  std::atomic<int> auditionTransitionSamplesTotal{0};
  std::atomic<bool> playing{false};
  std::atomic<bool> auditionActive{false};
  // Let go (endAuditionLoop): the output samples still to fade out over, and
  // how many the fade is long. The audio thread ends the audition at 0.
  std::atomic<int> auditionReleaseRemaining{0};
  std::atomic<int> auditionReleaseTotal{0};
  std::atomic<bool> shouldStop{false};

  std::shared_ptr<PositionCallback> positionCallback;
  std::shared_ptr<FinishCallback> finishCallback;

  std::shared_ptr<PositionUpdateState> positionUpdateState =
      std::make_shared<PositionUpdateState>();

  double currentSampleRate = 44100.0;


  // Thread safety for waveform updates
  juce::SpinLock waveformLock;

  // Deferred waveform handoff. An incremental resynthesis commit publishes the
  // new composite here instead of stopping playback and deep-copying under
  // waveformLock; the audio thread installs it between blocks and crossfades
  // the outgoing samples into it, so a render that lands mid-playback is
  // inaudible rather than a hard silence gap on both edges.
  static constexpr int kWaveformSwapFadeSamples = 512;

  juce::AudioBuffer<float> pendingWaveform;
  int pendingWaveformSampleRate = 44100;
  // Holds the outgoing buffer so its deallocation happens on the message
  // thread (in publishWaveform) rather than inside the audio callback.
  juce::AudioBuffer<float> retiredWaveform;
  juce::SpinLock pendingWaveformLock;
  std::atomic<bool> waveformSwapPending{false};

  // Where the pending buffer differs from the one playing: a crossfade at the
  // playhead is only clean where the two are the same audio. Inside the
  // re-rendered part they are two renders at unrelated phases and the
  // crossfade cancels (a click once, never there again on replay), so the
  // swap waits for the playhead to leave that part (or a loop to wrap).
  // Block hashes of each buffer find the part; the hashes of the playing
  // and pending buffers trade places with the buffers. All under
  // pendingWaveformLock.
  static constexpr int kMaxSwapDeferBlocks = 200; // audio blocks (~2 s): then crossfade anyway
  std::vector<uint64_t> playingHashes, pendingHashes;
  // The outgoing audio at the swap point, crossfaded from as it is output
  // (audio thread only; fixed size, nothing allocated there).
  std::array<std::array<float, kWaveformSwapFadeSamples>, 2> swapTail{};
  int swapTailChannels = 0, swapTailLength = 0, swapTailRemaining = 0;
  int64_t pendingDiffStart = -1, pendingDiffEnd = -1; // samples, [start, end)
  int pendingDeferredBlocks = 0;                       // audio thread
  static std::vector<uint64_t> blockHashes(const juce::AudioBuffer<float> &buffer);

public:
  // Swaps made while playing, for the debug recording (DebugJournal.h): how
  // many, and the last one's playhead, wait and whether it had to crossfade
  // inside the re-rendered part after all.
  struct SwapReport
  {
    int count = 0;
    double positionSeconds = 0.0, waitedSeconds = 0.0;
    bool forcedInside = false;
  };
  SwapReport getSwapReport() const
  {
    SwapReport r;
    r.count = swapCount.load();
    r.positionSeconds = lastSwapSeconds.load();
    r.waitedSeconds = lastSwapWaitedSeconds.load();
    r.forcedInside = lastSwapForced.load();
    return r;
  }

private:
  std::atomic<int> swapCount{0};
  std::atomic<double> lastSwapSeconds{0.0}, lastSwapWaitedSeconds{0.0};
  std::atomic<bool> lastSwapForced{false};

  // Volume control (linear gain, lock-free for audio thread)
  std::atomic<float> volumeGain{1.0f};

  // The layers. The list is replaced whole under waveformLock (the audio
  // thread holds it for a block) and the one replaced is let go on the
  // message thread; a layer's level and whether it is heard are read
  // lock-free. Only the message thread changes the list, so it reads it
  // without the lock.
  struct Layer
  {
    juce::String id;
    juce::AudioBuffer<float> audio;
    int rate = 0;
    std::atomic<float> gain{1.0f};
    std::atomic<bool> audible{false};
  };
  std::vector<std::shared_ptr<Layer>> layers;
  std::atomic<int> layerCount{0}; // for prepareToPlay, which may run on the device's thread
  Layer *findLayer(const juce::String &id) const;
  void installLayers(std::vector<std::shared_ptr<Layer>> next);
  std::atomic<float> voiceGain{1.0f};
  std::atomic<bool> voiceAudible{true};

  // The sound laid over the transport once (playOverlay).
  juce::AudioBuffer<float> overlayWaveform; // at the device rate
  int overlayRate = 0;
  int overlayPosition = 0;                  // audio thread, under waveformLock
  std::atomic<bool> overlayActive{false};
  std::atomic<float> overlayGain{1.0f};

  // The metronome. The track is replaced whole under waveformLock (the
  // audio thread holds it for a block); the one replaced is let go on the
  // message thread. clickFrom: the audio thread's - where the clicks heard
  // in this pass of the transport may begin (metronome::Track::valueAt).
  std::shared_ptr<const metronome::Track> metronomeTrack;
  std::atomic<bool> metronomeOn{false};
  std::atomic<float> metronomeGain{metronome::gainForDb(metronome::kDefaultDb)};
  std::atomic<float> metronomeDb{metronome::kDefaultDb};
  double metronomeBpm = 120.0, metronomeOriginSeconds = 0.0;
  int metronomeNumerator = 4, metronomeDenominator = 4;
  void buildMetronomeTrack();
  int64_t clickFrom = 0;
  int64_t loopFadeClickFrom = 0; // ... of the pass the loop's crossfade fades out
  std::vector<float> clickAhead;  // the click read ahead for the limiter (sized in prepareToPlay)

  // Loop range (in waveform samples)
  std::atomic<bool> loopEnabled{false};
  std::atomic<int64_t> loopStartSample{0};
  std::atomic<int64_t> loopEndSample{0};

  // playRangeOnce
  std::atomic<bool> rangeActive{false};
  std::atomic<int64_t> rangeStartSample{0}, rangeEndSample{0};

  // The loop's crossfade: the length asked for in tests, and (audio thread
  // only) one carried from a block into the next - how far it has got, how
  // long it is, and where what followed the loop's end was read from.
  std::atomic<int> loopCrossfadeOverride{-1};
  // The edges of the stream (AuditionShape.h: kStartFadeSeconds,
  // kStopFadeSeconds) - the audio thread's own. Each block that leaves a
  // stream going keeps what it would go on to, faded out (next); a block
  // that does not carry it on - paused, moved, a stretch or a held note in
  // its place - puts that out on top of whatever it holds (out).
  static constexpr int kEdgeCapacity = 4096;
  std::atomic<bool> edgeFades{true};
  struct StreamEdges {
    bool expected = false; // the last block left a stream that goes on
    bool ranged = false;   // ... a stretch played once
    int64_t position = 0;  // ... and reads here next
    bool visited = false;  // this block came by the transport
    int startLength = 0, startDone = 0; // the fade-in of one that began
    int nextLength = 0;
    int outLength = 0, outPosition = 0;
    std::array<std::array<float, kEdgeCapacity>, 2> next{}, out{};
  } edges;
  void streamInterrupted();
  void renderNextBlock(const juce::AudioSourceChannelInfo &bufferToFill);

  // The output limiter: one per channel, and what follows each block read
  // ahead for it (audio thread; sized in prepareToPlay). limiterChannels:
  // how many the last block limited, 0 if none - the stop fade then takes
  // their gains for what it fades out (OutputLimiter.h: futureGain).
  std::atomic<bool> limiterOn{true};
  std::array<outputlimiter::Stream, 2> limiters;
  std::array<std::vector<float>, 2> limiterAhead;
  int limiterChannels = 0;

  std::atomic<bool> loopFadeCancel{false};
  int loopFadeLength = 0, loopFadeDone = 0;
  int64_t loopFadeTailAt = 0;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AudioEngine)
};
