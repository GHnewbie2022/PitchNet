#include "AudioEngine.h"
#include "AuditionShape.h"
#include "../Utils/AppLogger.h"
#include "../Utils/EditClock.h"
#include "../Utils/AudioResampler.h"
#include "SourceAudio.h"
#include "MetronomeSound.h"
#include "Mixdown.h"
#include "BufferHashes.h"
#include "../Utils/Constants.h"
#include <array>
#include <cmath>
#include <tuple>
#include <algorithm>
#include <cstring>
#include <cstdlib>

AudioEngine::AudioEngine() {}

AudioEngine::~AudioEngine() { shutdownAudio(); }

namespace {
// Name of the current device type's default output, or empty if it has none.
juce::String defaultOutputDeviceName(juce::AudioDeviceManager &manager) {
  auto *type = manager.getCurrentDeviceTypeObject();
  if (type == nullptr)
    return {};

  auto devices = type->getDeviceNames(false);
  const int defaultIndex = type->getDefaultDeviceIndex(false);
  if (juce::isPositiveAndBelow(defaultIndex, devices.size()))
    return devices[defaultIndex];

  return devices.size() > 0 ? devices[0] : juce::String();
}
} // namespace

void AudioEngine::initializeAudio(const juce::String &savedStateXml,
                                  bool followSystemDefault) {
  // Initialize audio device, restoring the device type / device / sample rate
  // / buffer size the user last chose. Passing the state to initialise() (0 in,
  // stereo out) falls back to the default device if the saved one is gone.
  std::unique_ptr<juce::XmlElement> savedState;
  if (savedStateXml.isNotEmpty())
    savedState = juce::parseXML(savedStateXml);

  for (auto *type : deviceManager.getAvailableDeviceTypes())
    LOG("AudioEngine: driver '" + type->getTypeName() + "' outputs: " +
        type->getDeviceNames(false).joinIntoString(", "));

  if (savedState != nullptr)
    deviceManager.initialise(0, 2, savedState.get(), true);
  else
    deviceManager.initialiseWithDefaultDevices(0, 2);

  // "System Default" stores the driver but no device name, and JUCE opens
  // nothing for an empty name. Resolve it against the restored driver so the
  // output tracks that driver's current default device. This has to run before
  // the fallback below, or a perfectly usable driver looks dead.
  if (followSystemDefault && savedState != nullptr) {
    const auto targetName = defaultOutputDeviceName(deviceManager);
    auto *current = deviceManager.getCurrentAudioDevice();
    if (targetName.isNotEmpty() &&
        (current == nullptr || current->getName() != targetName)) {
      auto setup = deviceManager.getAudioDeviceSetup();
      setup.outputDeviceName = targetName;
      setup.sampleRate = 0.0;
      setup.bufferSize = 0;
      setup.useDefaultOutputChannels = true;
      setup.outputChannels.clear();
      deviceManager.setAudioDeviceSetup(setup, true);
    }
  }

  // Nothing opened, so the saved driver really is unusable (e.g. JACK with no
  // jackd running). JUCE's own fallback retries the default device of that
  // same dead driver, so drop to the first available one explicitly.
  if (deviceManager.getCurrentAudioDevice() == nullptr) {
    if (auto *firstType = deviceManager.getAvailableDeviceTypes().getFirst())
      deviceManager.setCurrentAudioDeviceType(firstType->getTypeName(), false);
    deviceManager.initialiseWithDefaultDevices(0, 2);
  }

  if (auto *device = deviceManager.getCurrentAudioDevice())
    LOG("AudioEngine: output device '" + device->getName() + "' (driver " +
        device->getTypeName() + ", " +
        juce::String(device->getCurrentSampleRate(), 0) + " Hz, " +
        juce::String(device->getCurrentBufferSizeSamples()) + " samples)");
  else
    LOG("AudioEngine: no output device could be opened");

  // UI tests only: with PITCHNET_SILENT_OUTPUT set, everything plays at no
  // level - the transport runs as it does, nothing is heard. For running a
  // flow that plays (the wizard's key check) with nobody listening.
  if (std::getenv("PITCHNET_SILENT_OUTPUT") != nullptr)
    audioSourcePlayer.setGain(0.0f);
  deviceManager.addAudioCallback(&audioSourcePlayer);
  audioSourcePlayer.setSource(this);
}

void AudioEngine::setOutputSilenced(bool silenced) {
  const bool silentByTest = std::getenv("PITCHNET_SILENT_OUTPUT") != nullptr;
  audioSourcePlayer.setGain(silenced || silentByTest ? 0.0f : 1.0f);
}

void AudioEngine::shutdownAudio() {
  audioSourcePlayer.setSource(nullptr);
  deviceManager.removeAudioCallback(&audioSourcePlayer);
  deviceManager.closeAudioDevice();
}

void AudioEngine::prepareToPlay(int samplesPerBlockExpected,
                                double sampleRate) {
  const bool rateChanged = std::abs(currentSampleRate - sampleRate) > 0.5;
  currentSampleRate = sampleRate;
  // The output limiter reads ahead the longest half-cycle and the stop fade
  // (which goes out limited) past each block.
  {
    const int maxBlock = std::max(8192, 2 * samplesPerBlockExpected);
    const int ahead = outputlimiter::maxHalfCycle(sampleRate) + kEdgeCapacity;
    for (size_t ch = 0; ch < limiters.size(); ++ch) {
      limiters[ch].prepare(maxBlock, ahead, sampleRate);
      limiterAhead[ch].assign(static_cast<size_t>(ahead), 0.0f);
    }
    clickAhead.assign(static_cast<size_t>(ahead), 0.0f);
    limiterChannels = 0;
  }
  // The project's audio is at another rate, or there are layers that were
  // given at the rate the device had: both are seen to on the message thread.
  if ((deviceSourceSampleRate > 0 &&
       std::abs(static_cast<double>(waveformSampleRate) - sampleRate) > 0.5) ||
      (rateChanged && layerCount.load() > 0))
    triggerAsyncUpdate();

}

void AudioEngine::releaseResources() {}

// The stream the last block left does not go on from where it was: what it
// would have gone on to, faded out, goes out from this block on - added to
// what is left of one that was going out already.
void AudioEngine::streamInterrupted() {
  for (auto channel = 0u; channel < edges.out.size(); ++channel) {
    auto &out = edges.out[channel];
    const auto &next = edges.next[channel];
    const int left = std::max(0, edges.outLength - edges.outPosition);
    for (int i = 0; i < kEdgeCapacity; ++i) {
      const float going = i < left ? out[static_cast<size_t>(edges.outPosition + i)] : 0.0f;
      out[static_cast<size_t>(i)] =
          going + (i < edges.nextLength ? next[static_cast<size_t>(i)] : 0.0f);
    }
  }
  edges.outLength =
      std::max(std::max(0, edges.outLength - edges.outPosition), edges.nextLength);
  edges.outPosition = 0;
  edges.nextLength = 0;
  edges.expected = false;
  edges.startLength = edges.startDone = 0;
}

void AudioEngine::getNextAudioBlock(
    const juce::AudioSourceChannelInfo &bufferToFill) {
  edges.visited = false;
  renderNextBlock(bufferToFill);

  // Paused or stopped, a held note in its place, the audio being replaced:
  // the transport's part was not reached, and the stream ends here.
  if (!edges.visited && edges.expected)
    streamInterrupted();
  if (edges.outPosition < edges.outLength && bufferToFill.buffer != nullptr) {
    const int count =
        std::min(bufferToFill.numSamples, edges.outLength - edges.outPosition);
    for (int ch = 0; ch < bufferToFill.buffer->getNumChannels(); ++ch)
      bufferToFill.buffer->addFrom(
          ch, bufferToFill.startSample,
          edges.out[static_cast<size_t>(std::min(ch, 1))].data() + edges.outPosition, count);
    edges.outPosition += count;
  }
}

void AudioEngine::renderNextBlock(
    const juce::AudioSourceChannelInfo &bufferToFill) {
  // Install any waveform published since the last block. This runs before the
  // !playing early-out so a swap published while paused still lands promptly.
  if (waveformSwapPending.load(std::memory_order_acquire))
    applyPendingWaveformSwap();

  const bool auditioning = auditionActive.load();
  // An audition let go fades out though the transport is paused.
  const bool releasing = auditioning && auditionReleaseRemaining.load() > 0;
  if ((!playing && !releasing) ||
      (auditioning ? auditionWaveform.getNumSamples()
                   : currentWaveform.getNumSamples()) == 0) {
    bufferToFill.clearActiveBufferRegion();
    return;
  }

  const juce::SpinLock::ScopedTryLockType lock(waveformLock);
  if (!lock.isLocked()) {
    // Waveform is being updated, output silence to avoid glitches
    bufferToFill.clearActiveBufferRegion();
    return;
  }

  // Audition is a self-contained loop: crossfade its tail into its head and
  // then continue after the already-crossfaded head section. This eliminates
  // the click/gap of a hard wrap without affecting the project transport.
  if (auditioning) {
    auto *outputBuffer = bufferToFill.buffer;
    const int numOutputSamples = bufferToFill.numSamples;
    const int startSample = bufferToFill.startSample;
    // Sample for sample: the take is at the device's rate (converted with
    // r8brain in beginAuditionLoop, again in convertForDeviceRate). One at
    // another rate - the moment between a device rate change and that - is
    // not heard and does not move.
    const int deviceRate = static_cast<int>(std::lround(currentSampleRate));
    auto renderLoopSample = [](const juce::AudioBuffer<float> &waveform,
                               int loopOverlap, double &position) {
      const int sampleCount = waveform.getNumSamples();
      const int overlap =
          std::min(std::max(1, loopOverlap), std::max(1, sampleCount / 2));
      const int overlapStart = sampleCount - overlap;
      const auto *data = waveform.getReadPointer(0);
      const int at = juce::jlimit(0, sampleCount - 1, static_cast<int>(position));
      float value = data[at];
      if (at >= overlapStart) {
        // (AuditionShape.h: gains that add up to 1, so a steady tone made to
        // loop stays steady. At equal power a held piano key swelled and
        // sank at every join.)
        const float t = static_cast<float>(at - overlapStart) / static_cast<float>(overlap);
        value = value * auditionshape::joinTail(t) +
                data[at - overlapStart] * auditionshape::joinHead(t);
      }
      position = static_cast<double>(at + 1);
      while (position >= sampleCount)
        position -= static_cast<double>(sampleCount - overlap);
      return value;
    };
    const bool heard = auditionSampleRate == deviceRate;
    const bool previousHeard = previousAuditionSampleRate == deviceRate;

    outputBuffer->clear(startSample, numOutputSamples);
    auto *output = outputBuffer->getWritePointer(0, startSample);
    double position = auditionReadPosition.load();
    double previousPosition = previousAuditionReadPosition.load();
    int transitionRemaining = auditionTransitionSamplesRemaining.load();
    const int transitionTotal = auditionTransitionSamplesTotal.load();
    for (int i = 0; heard && i < numOutputSamples; ++i) {
      float value = renderLoopSample(auditionWaveform, auditionLoopOverlap, position);
      if (transitionRemaining > 0 && transitionTotal > 0 &&
          previousAuditionWaveform.getNumSamples() > 0) {
        const float t = 1.0f - static_cast<float>(transitionRemaining) /
                                    static_cast<float>(transitionTotal);
        // (The one before a device rate change is not heard: from silence.)
        const float oldValue =
            previousHeard ? renderLoopSample(previousAuditionWaveform,
                                             previousAuditionLoopOverlap,
                                             previousPosition)
                          : 0.0f;
        value = oldValue * std::cos(t * juce::MathConstants<float>::halfPi) +
                value * std::sin(t * juce::MathConstants<float>::halfPi);
        --transitionRemaining;
      }
      output[i] = value;
    }

    // Let go: down to silence over what is left of the fade, and over.
    int releaseRemaining = auditionReleaseRemaining.load();
    const bool letGo = releaseRemaining > 0;
    if (letGo) {
      const float total = static_cast<float>(std::max(1, auditionReleaseTotal.load()));
      for (int i = 0; i < numOutputSamples; ++i) {
        output[i] *= static_cast<float>(releaseRemaining) / total;
        releaseRemaining = std::max(0, releaseRemaining - 1);
      }
    }

    const float gain = volumeGain.load();
    if (std::abs(gain - 1.0f) > 0.0001f)
      juce::FloatVectorOperations::multiply(output, gain, numOutputSamples);
    for (int ch = 1; ch < outputBuffer->getNumChannels(); ++ch)
      outputBuffer->copyFrom(ch, startSample, output, numOutputSamples);
    auditionReadPosition.store(position);
    previousAuditionReadPosition.store(previousPosition);
    auditionTransitionSamplesRemaining.store(transitionRemaining);
    // (Not taken up again by beginAuditionLoop meanwhile: it holds the lock
    // this block was rendered under.)
    if (letGo) {
      auditionReleaseRemaining.store(releaseRemaining);
      if (releaseRemaining == 0) {
        auditionActive.store(false);
        auditionPosition.store(0);
        auditionReadPosition.store(0.0);
        previousAuditionReadPosition.store(0.0);
        auditionTransitionSamplesTotal.store(0);
        auditionTransitionSamplesRemaining.store(0);
      }
    }
    return;
  }

  auto *outputBuffer = bufferToFill.buffer;
  auto numOutputSamples = bufferToFill.numSamples;
  auto startSample = bufferToFill.startSample;

  int64_t pos = auditioning ? auditionPosition.load() : currentPosition.load();
  const auto &activeWaveform = auditioning ? auditionWaveform : currentWaveform;
  const int activeSampleRate = auditioning ? auditionSampleRate : waveformSampleRate;
  const double activePlaybackRatio =
      currentSampleRate > 0.0 ? static_cast<double>(activeSampleRate) / currentSampleRate
                              : 1.0;
  int64_t waveformLength = activeWaveform.getNumSamples();

  // Audio is converted to the device rate with r8brain when it is loaded
  // (toDeviceRate) and played sample for sample. Between a device rate
  // change and that conversion it is not heard - the layers are not either
  // - and the transport waits where it is. (The user, 2026-12-05: no
  // Lagrange stand-in for that moment; nobody listens then.)
  if (std::abs(activePlaybackRatio - 1.0) >= 1.0e-9) {
    bufferToFill.clearActiveBufferRegion();
    return;
  }

  // The position, to the message thread (at most one call waiting).
  const auto postPosition = [this]() {
    if (auto cb = std::atomic_load(&positionCallback)) {
      auto state = positionUpdateState;
      state->latestSeconds.store(static_cast<double>(currentPosition.load()) /
                                 waveformSampleRate);
      if (!state->callbackPending.exchange(true)) {
        juce::MessageManager::callAsync([cb, state]() {
          state->callbackPending.store(false);
          (*cb)(state->latestSeconds.load());
        });
      }
    }
  };

  // A stretch played once (playRangeOnce): the voice alone, to its end.
  const bool ranged = !auditioning && rangeActive.load();
  const int64_t playEnd =
      ranged ? juce::jlimit<int64_t>(0, waveformLength, rangeEndSample.load())
             : waveformLength;

  // Whether this block carries on the stream the last one left: the same
  // kind, from where that one stopped reading. If not, that one ends (faded
  // out, streamInterrupted) and this is one that begins (faded in below; a
  // stretch played once has its own fade, onceWeight).
  const bool carriesOn =
      edges.expected && edges.ranged == ranged && edges.position == pos;
  if (edges.expected && !carriesOn)
    streamInterrupted();
  edges.expected = false;
  edges.visited = true;
  if (!carriesOn) {
    // Clicks are heard from here on, not from half way (Metronome.h).
    clickFrom = pos - metronome::kStartTolerance;
    edges.startDone = 0;
    edges.startLength =
        ranged || !edgeFades.load() ? 0
               : juce::jlimit(0, kEdgeCapacity,
                              juce::roundToInt(auditionshape::kStartFadeSeconds *
                                               currentSampleRate));
  }

  bool loopActive = !ranged && (auditioning || loopEnabled.load());
  int64_t loopStart = auditioning ? 0 : loopStartSample.load();
  int64_t loopEnd = auditioning ? waveformLength : loopEndSample.load();

  if (loopActive) {
    loopStart = juce::jlimit<int64_t>(0, waveformLength, loopStart);
    loopEnd = juce::jlimit<int64_t>(0, waveformLength, loopEnd);
    if (loopEnd <= loopStart)
      loopActive = false;
  }

  if (!loopActive && pos >= playEnd) {
    bufferToFill.clearActiveBufferRegion();
    playing = false;
    overlayActive.store(false);
    if (ranged) {
      // Stopped on its end; the window sees the end and finishes there.
      rangeActive.store(false);
      currentPosition.store(playEnd);
      postPosition();
      return;
    }
    currentPosition.store(0);

    // Schedule callback on message thread
    if (auto cb = std::atomic_load(&finishCallback))
      juce::MessageManager::callAsync([cb]() { (*cb)(); });
    return;
  }

  // Where the loop wrapped in this block: the output sample that is the
  // loop's start again, and where the transport would have read next.
  struct Wrap {
    int offset;
    int64_t tailAt;
  };
  std::array<Wrap, 8> wraps{};
  int wrapCount = 0;
  const auto wrapped = [&wraps, &wrapCount](int offset, int64_t tailAt) {
    if (wrapCount < static_cast<int>(wraps.size()))
      wraps[static_cast<size_t>(wrapCount++)] = {offset, tailAt};
  };

  if (loopActive && pos >= loopEnd) {
    wrapped(0, pos);
    pos = loopStart;
  }

  const int64_t blockStart = pos; // where this block starts reading

  // The click (Metronome.h): the transport's alone, at the rate it plays at.
  const metronome::Track *click =
      !ranged && metronomeOn.load() && metronomeTrack != nullptr &&
              metronomeTrack->rate == activeSampleRate && metronomeTrack->valid()
          ? metronomeTrack.get()
          : nullptr;
  const float clickGain = metronomeGain.load();
  const int64_t clickUntil = loopActive ? loopEnd : waveformLength;
  const int64_t clickLoopFrom = loopStart - metronome::kStartTolerance;
  const int64_t blockClickFrom = clickFrom; // before any wrap in this block
  const int sourceChannels = activeWaveform.getNumChannels();

  outputBuffer->clear(startSample, numOutputSamples);

  int samplesRemaining = numOutputSamples;
  int writeOffset = 0;

  while (samplesRemaining > 0) {
    int64_t segmentEnd = loopActive ? loopEnd : playEnd;
    int64_t inputAvailable = segmentEnd - pos;

    if (inputAvailable <= 0) {
      if (loopActive) {
        wrapped(writeOffset, pos);
        pos = loopStart;
        continue;
      }
      break;
    }

    const int outCount =
        static_cast<int>(std::min<int64_t>(samplesRemaining, inputAvailable));
    for (int ch = 0; ch < outputBuffer->getNumChannels(); ++ch)
      outputBuffer->copyFrom(ch, startSample + writeOffset, activeWaveform,
                             std::min(ch, sourceChannels - 1),
                             static_cast<int>(pos), outCount);

    pos += outCount;
    samplesRemaining -= outCount;
    writeOffset += outCount;

    if (loopActive && pos >= loopEnd) {
      wrapped(writeOffset, pos);
      pos = loopStart;
    }
  }

  // Just after a swap: crossfade from the outgoing audio kept at the swap
  // into what was output, sample for sample.
  if (swapTailRemaining > 0 && swapTailChannels > 0) {
    {
      const int count = std::min(numOutputSamples, swapTailRemaining);
      const int first = swapTailLength - swapTailRemaining;
      for (int ch = 0; ch < outputBuffer->getNumChannels(); ++ch) {
        const auto &tail = swapTail[static_cast<size_t>(std::min(ch, swapTailChannels - 1))];
        float *out = outputBuffer->getWritePointer(ch, startSample);
        for (int i = 0; i < count; ++i) {
          const float t = static_cast<float>(first + i) / static_cast<float>(swapTailLength);
          const float weight = t * t * (3.0f - 2.0f * t);
          const float old = tail[static_cast<size_t>(first + i)];
          out[i] = old + weight * (out[i] - old);
        }
      }
      swapTailRemaining -= count;
    }
  }

  // Apply volume gain (lock-free read): the project's volume, and the
  // voice's own level beside the accompaniment (silent when not heard).
  // A stretch played once is the voice alone, heard even when muted.
  float gain = volumeGain.load() *
               (ranged || voiceAudible.load() ? voiceGain.load() : 0.0f);
  if (std::abs(gain - 1.0f) > 0.0001f) // Only apply if not unity gain
    outputBuffer->applyGain(startSample, numOutputSamples, gain);

  // A stretch played once: faded in from its start and out to its end.
  if (ranged) {
    // (AuditionShape.h: the plug-in fades its own the same way.)
    const double rangeStart = static_cast<double>(rangeStartSample.load());
    const double rangeLength = static_cast<double>(playEnd) - rangeStart;
    const int written = numOutputSamples - samplesRemaining;
    for (int i = 0; i < written; ++i) {
      const double at = static_cast<double>(blockStart) + i + 0.5;
      const float weight =
          auditionshape::onceWeight(at - rangeStart, rangeLength, waveformSampleRate);
      if (weight >= 1.0f)
        continue;
      for (int ch = 0; ch < outputBuffer->getNumChannels(); ++ch)
        outputBuffer->getWritePointer(ch, startSample)[i] *= weight;
    }
  }

  // The layers, each read at the places the block just read the project's
  // audio at (the same walk through a loop).
  if (!ranged)
    for (const auto &layer : layers) {
      const auto &audio = layer->audio;
      const float level = layer->gain.load();
      if (!layer->audible.load() || audio.getNumSamples() <= 0 ||
          layer->rate != activeSampleRate || !(level > 0.0f))
        continue;
      const int64_t layerLength = audio.getNumSamples();
      const int layerChannels = audio.getNumChannels();
      int64_t at = blockStart;
      int remaining = numOutputSamples;
      int offset = 0;
      while (remaining > 0) {
        const int64_t segmentEnd = loopActive ? loopEnd : waveformLength;
        const int64_t available = segmentEnd - at;
        if (available <= 0) {
          if (!loopActive)
            break;
          at = loopStart;
          continue;
        }
        const int count = static_cast<int>(std::min<int64_t>(remaining, available));
        const int readable = static_cast<int>(
            std::max<int64_t>(0, std::min<int64_t>(count, layerLength - at)));
        if (readable > 0)
          for (int ch = 0; ch < outputBuffer->getNumChannels(); ++ch)
            outputBuffer->addFrom(ch, startSample + offset, audio,
                                  std::min(ch, layerChannels - 1),
                                  static_cast<int>(at), readable, level);
        at += count;
        remaining -= count;
        offset += count;
      }
    }

  // The loop's wrap, crossfaded (equal power): from each wrap on, what the
  // transport would have put out after the loop's end - the voice and the
  // layers as heard - fades out while the loop's start fades in. A crossfade
  // that runs past the block is carried into the next one.
  if (loopFadeCancel.exchange(false))
    loopFadeLength = loopFadeDone = 0;
  if (!auditioning && loopActive) {
    const int asked = loopCrossfadeOverride.load();
    const int64_t wanted =
        asked >= 0 ? asked
                   : static_cast<int64_t>(std::lround(kLoopCrossfadeSeconds * waveformSampleRate));
    const int length = static_cast<int>(std::min<int64_t>(wanted, (loopEnd - loopStart) / 2));
    const auto heardAt = [&](int64_t at, int ch) {
      float value = 0.0f;
      if (at >= 0 && at < waveformLength)
        value = activeWaveform.getSample(std::min(ch, sourceChannels - 1),
                                         static_cast<int>(at)) * gain;
      for (const auto &layer : layers) {
        const auto &audio = layer->audio;
        const float level = layer->gain.load();
        if (!layer->audible.load() || layer->rate != activeSampleRate || !(level > 0.0f) ||
            at < 0 || at >= audio.getNumSamples())
          continue;
        value += audio.getSample(std::min(ch, audio.getNumChannels() - 1),
                                 static_cast<int>(at)) * level;
      }
      // What is left of a click begun before the loop's end.
      if (click != nullptr && at >= 0 && at < waveformLength)
        value += click->valueAt(at, loopFadeClickFrom, loopEnd) * clickGain;
      return value;
    };
    const auto fadeOver = [&](int from, int to) {
      for (int i = from; i < to && loopFadeDone < loopFadeLength; ++i, ++loopFadeDone) {
        const float t = (static_cast<float>(loopFadeDone) + 0.5f) / static_cast<float>(loopFadeLength);
        const float in = std::sin(t * juce::MathConstants<float>::halfPi);
        const float out = std::cos(t * juce::MathConstants<float>::halfPi);
        for (int ch = 0; ch < outputBuffer->getNumChannels(); ++ch) {
          float *o = outputBuffer->getWritePointer(ch, startSample);
          o[i] = o[i] * in + heardAt(loopFadeTailAt + loopFadeDone, ch) * out;
        }
      }
    };
    const int written = numOutputSamples - samplesRemaining;
    int from = 0;
    for (int w = 0; w < wrapCount; ++w) {
      fadeOver(from, wraps[static_cast<size_t>(w)].offset);
      from = wraps[static_cast<size_t>(w)].offset;
      loopFadeLength = std::max(0, length);
      loopFadeDone = 0;
      loopFadeTailAt = wraps[static_cast<size_t>(w)].tailAt;
      loopFadeClickFrom = w == 0 ? blockClickFrom : clickLoopFrom;
    }
    fadeOver(from, written);
  } else {
    loopFadeLength = loopFadeDone = 0;
  }

  // The sound laid over once (the scale a key is confirmed with): from where
  // it had got to, whatever the transport did.
  if (overlayActive.load()) {
    const int overlayLength = overlayWaveform.getNumSamples();
    const int count = std::min(numOutputSamples, overlayLength - overlayPosition);
    if (count > 0 && overlayRate == static_cast<int>(std::lround(currentSampleRate))) {
      const float overlayLevel = overlayGain.load();
      const int overlayChannels = overlayWaveform.getNumChannels();
      for (int ch = 0; ch < outputBuffer->getNumChannels(); ++ch)
        outputBuffer->addFrom(ch, startSample, overlayWaveform,
                              std::min(ch, overlayChannels - 1), overlayPosition,
                              count, overlayLevel);
    }
    overlayPosition += std::max(0, count);
    if (count <= 0 || overlayPosition >= overlayLength)
      overlayActive.store(false);
  }

  // One that began is faded in (AuditionShape.h) - before the click goes
  // on, so a click on the first beat keeps its attack, and before the
  // limiter, which then holds the ceiling on what is put out.
  {
    const int written = numOutputSamples - samplesRemaining;
    for (int i = 0; i < written && edges.startDone < edges.startLength;
         ++i, ++edges.startDone) {
      const float weight =
          auditionshape::startWeight(edges.startDone, edges.startLength);
      for (int ch = 0; ch < outputBuffer->getNumChannels(); ++ch)
        outputBuffer->getWritePointer(ch, startSample)[i] *= weight;
    }
  }

  // The click, on the samples the block read (the same walk through the
  // loop): a pass after a wrap hears the clicks from the loop's start.
  if (click != nullptr && clickGain > 0.0f) {
    const int written = numOutputSamples - samplesRemaining;
    int64_t at = blockStart;
    int64_t from = blockClickFrom;
    int w = 0;
    for (int i = 0; i < written; ++i, ++at) {
      while (w < wrapCount && wraps[static_cast<size_t>(w)].offset <= i) {
        at = loopStart;
        from = clickLoopFrom;
        ++w;
      }
      const float value = click->valueAt(at, from, clickUntil) * clickGain;
      if (value != 0.0f)
        for (int ch = 0; ch < outputBuffer->getNumChannels(); ++ch)
          outputBuffer->getWritePointer(ch, startSample)[i] += value;
    }
  }
  if (wrapCount > 0)
    clickFrom = clickLoopFrom;

  // The output limiter (OutputLimiter.h) on all of it. What follows the
  // block is read ahead from the audio in memory as the transport would go
  // on to it - the voice and the layers through the loop, the sound laid
  // over - so nothing is delayed. (Where it then plays otherwise - a loop's
  // crossfade, a swap - the limiter still holds the ceiling.)
  limiterChannels = 0;
  {
    const bool limiting = !auditioning && !ranged && limiterOn.load();
    if (!carriesOn || !limiting)
      for (auto &limiter : limiters)
        limiter.reset();
    const int channels = std::min(outputBuffer->getNumChannels(), static_cast<int>(limiters.size()));
    if (limiting && channels > 0 && !limiterAhead[0].empty()) {
      const int written = numOutputSamples - samplesRemaining;
      const int ahead = static_cast<int>(limiterAhead[0].size());
      const int overlayLength = overlayWaveform.getNumSamples();
      const bool overlayOn = overlayActive.load() &&
                             overlayRate == static_cast<int>(std::lround(currentSampleRate));
      const float overlayLevel = overlayGain.load();
      const bool clickAheadOn = click != nullptr && clickGain > 0.0f &&
                                static_cast<int>(clickAhead.size()) >= ahead;
      if (clickAheadOn) {
        int64_t at = pos;
        int64_t from = clickFrom;
        for (int k = 0; k < ahead; ++k, ++at) {
          if (loopActive && at >= loopEnd) {
            at = loopStart;
            from = clickLoopFrom;
          }
          clickAhead[static_cast<size_t>(k)] =
              at >= 0 && at < waveformLength ? click->valueAt(at, from, clickUntil) * clickGain
                                             : 0.0f;
        }
      }
      for (int ch = 0; ch < channels; ++ch) {
        float *next = limiterAhead[static_cast<size_t>(ch)].data();
        int64_t at = pos;
        for (int k = 0; k < ahead; ++k, ++at) {
          if (loopActive && at >= loopEnd)
            at = loopStart;
          float value = 0.0f;
          if (at >= 0 && at < waveformLength) {
            value = activeWaveform.getSample(std::min(ch, sourceChannels - 1),
                                             static_cast<int>(at)) * gain;
            for (const auto &layer : layers) {
              const auto &audio = layer->audio;
              const float level = layer->gain.load();
              if (!layer->audible.load() || layer->rate != activeSampleRate ||
                  !(level > 0.0f) || at >= audio.getNumSamples())
                continue;
              value += audio.getSample(std::min(ch, audio.getNumChannels() - 1),
                                       static_cast<int>(at)) * level;
            }
          }
          if (overlayOn && overlayPosition + k < overlayLength)
            value += overlayWaveform.getSample(std::min(ch, overlayWaveform.getNumChannels() - 1),
                                               overlayPosition + k) * overlayLevel;
          if (clickAheadOn)
            value += clickAhead[static_cast<size_t>(k)];
          next[k] = value;
        }
        limiters[static_cast<size_t>(ch)].process(outputBuffer->getWritePointer(ch, startSample),
                                                  written, next, ahead);
      }
      limiterChannels = channels;
    }
  }

  // The stream's edges (AuditionShape.h). One that began is faded in; and
  // what this one would go on to after this block is kept, faded out, for
  // the block that does not carry it on (getNextAudioBlock).
  {
    const bool goesOn = samplesRemaining == 0;
    edges.nextLength = 0;
    if (goesOn && edgeFades.load()) {
      const int length = juce::jlimit(
          1, kEdgeCapacity,
          juce::roundToInt(auditionshape::kStopFadeSeconds * currentSampleRate));
      // Still fading in: it goes out from the level it had got to.
      const float begun =
          auditionshape::startWeight(edges.startDone, edges.startLength);
      const double rangeStart = static_cast<double>(rangeStartSample.load());
      const double rangeLength = static_cast<double>(playEnd) - rangeStart;
      const int64_t voiceEnd = ranged ? playEnd : waveformLength;
      for (int i = 0; i < length; ++i) {
        const int64_t at = pos + i;
        float weight = auditionshape::stopWeight(i, length);
        // (The click is not faded in, so it goes out at its own level.)
        const float clickValue =
            click != nullptr && at >= 0 && at < waveformLength
                ? click->valueAt(at, clickFrom, clickUntil) * clickGain
                : 0.0f;
        if (ranged)
          weight *= auditionshape::onceWeight(static_cast<double>(at) + 0.5 - rangeStart,
                                              rangeLength, waveformSampleRate);
        for (auto channel = 0u; channel < edges.next.size(); ++channel) {
          const int ch = static_cast<int>(channel);
          float value = 0.0f;
          if (at >= 0 && at < voiceEnd)
            value = activeWaveform.getSample(std::min(ch, sourceChannels - 1),
                                             static_cast<int>(at)) * gain;
          if (!ranged)
            for (const auto &layer : layers) {
              const auto &audio = layer->audio;
              const float level = layer->gain.load();
              if (!layer->audible.load() || layer->rate != activeSampleRate ||
                  !(level > 0.0f) || at < 0 || at >= audio.getNumSamples())
                continue;
              value += audio.getSample(std::min(ch, audio.getNumChannels() - 1),
                                       static_cast<int>(at)) * level;
            }
          value = value * begun + clickValue;
          // Faded out after the limiter, with the gains it set for this.
          if (limiterChannels > 0)
            value = outputlimiter::apply(
                value, limiters[static_cast<size_t>(std::min(ch, limiterChannels - 1))].futureGain(i));
          edges.next[channel][static_cast<size_t>(i)] = value * weight;
        }
      }
      edges.nextLength = length;
    }
    edges.expected = goesOn;
    edges.ranged = ranged;
    edges.position = pos;
  }

  if (auditioning)
    auditionPosition.store(pos);
  else
    currentPosition.store(pos);


  if (!loopActive && samplesRemaining > 0) {
    playing = false;
    overlayActive.store(false);
    if (ranged) {
      // Stopped on its end; the window sees the end and finishes there.
      rangeActive.store(false);
      currentPosition.store(playEnd);
    } else {
      currentPosition.store(0);
      if (auto cb = std::atomic_load(&finishCallback))
        juce::MessageManager::callAsync([cb]() { (*cb)(); });
    }
  }

  // Update position callback (at most one waiting on the message thread)
  if (!auditioning)
    postPosition();
}

void AudioEngine::changeListenerCallback(juce::ChangeBroadcaster *source) {}

std::vector<uint64_t> AudioEngine::blockHashes(const juce::AudioBuffer<float> &buffer) {
  return bufferhashes::of(buffer);
}

void AudioEngine::publishWaveform(const juce::AudioBuffer<float> &buffer,
                                  int sampleRate) {
  auto hashes = blockHashes(buffer);
  {
    const juce::SpinLock::ScopedLockType lock(pendingWaveformLock);
    // The part that differs from what is playing (a different length: all).
    std::tie(pendingDiffStart, pendingDiffEnd) =
        bufferhashes::differing(hashes, playingHashes, buffer.getNumSamples());
    pendingHashes = std::move(hashes);
    pendingDeferredBlocks = 0;
    // Release the previously retired buffer here, on the message thread, so
    // the audio thread's move-assignment in applyPendingWaveformSwap() never
    // has to free anything.
    retiredWaveform.setSize(0, 0);
    pendingWaveform = buffer;
    pendingWaveformSampleRate = sampleRate;
  }
  waveformSwapPending.store(true, std::memory_order_release);
}

void AudioEngine::applyPendingWaveformSwap() {
  const juce::SpinLock::ScopedTryLockType pendingLock(pendingWaveformLock);
  if (!pendingLock.isLocked())
    return; // A publish is in flight; pick it up on the next block.

  const juce::SpinLock::ScopedTryLockType lock(waveformLock);
  if (!lock.isLocked())
    return;

  if (!waveformSwapPending.load(std::memory_order_acquire))
    return;

  const int newLength = pendingWaveform.getNumSamples();

  // Playing inside the part the two buffers differ in: keep the outgoing
  // audio until the playhead is out of it (crossfading two renders there
  // cancels), unless that takes too long (a loop inside the part).
  const int64_t playhead = currentPosition.load();
  const bool inside = pendingDiffStart >= 0 &&
                      playhead + kWaveformSwapFadeSamples > pendingDiffStart &&
                      playhead < pendingDiffEnd;
  if (playing.load() && inside && pendingDeferredBlocks < kMaxSwapDeferBlocks) {
    ++pendingDeferredBlocks;
    return;
  }
  if (playing.load()) {
    const double rate = std::max(1, pendingWaveformSampleRate);
    lastSwapSeconds.store(static_cast<double>(playhead) / rate);
    lastSwapWaitedSeconds.store(currentSampleRate > 0.0
                                    ? pendingDeferredBlocks * 512.0 / currentSampleRate
                                    : 0.0);
    lastSwapForced.store(inside);
    swapCount.fetch_add(1);
  }

  // Keep the outgoing audio's next samples at the playhead; the block
  // that plays them crossfades from them into the incoming audio as it is
  // output (getNextAudioBlock). The crossfade used to be written into the
  // incoming buffer itself, so a swap made inside the re-rendered part (two
  // renders at unrelated phases, cancelling) stayed in the playing buffer as
  // a click heard on every pass until the buffer was rebuilt - never in the
  // saved or exported audio. The ramp is linear (smoothstep-weighted) rather
  // than equal-power: cos/sin sums to sqrt(2) on correlated content and would
  // trade the click for a level bump.
  swapTailRemaining = 0;
  const int64_t position = currentPosition.load();
  if (playing.load() && newLength > 0 && position >= 0 &&
      position < static_cast<int64_t>(newLength) &&
      currentWaveform.getNumSamples() > position) {
    const int available = static_cast<int>(
        std::min<int64_t>(newLength - position,
                          currentWaveform.getNumSamples() - position));
    const int fadeSamples = std::min(kWaveformSwapFadeSamples, available);
    swapTailChannels = std::min(static_cast<int>(swapTail.size()),
                                currentWaveform.getNumChannels());
    for (int channel = 0; channel < swapTailChannels; ++channel) {
      const float *outgoing =
          currentWaveform.getReadPointer(channel, static_cast<int>(position));
      std::copy(outgoing, outgoing + fadeSamples,
                swapTail[static_cast<size_t>(channel)].begin());
    }
    swapTailLength = swapTailRemaining = fadeSamples;
  }

  retiredWaveform = std::move(currentWaveform);
  currentWaveform = std::move(pendingWaveform);
  waveformSampleRate = pendingWaveformSampleRate;
  std::swap(playingHashes, pendingHashes); // no allocation on the audio thread
  pendingDiffStart = pendingDiffEnd = -1;

  waveformSwapPending.store(false, std::memory_order_release);
}

juce::AudioBuffer<float>
AudioEngine::toDeviceRate(const juce::AudioBuffer<float> &buffer,
                          int &sampleRate) const {
  const int deviceRate = static_cast<int>(std::lround(currentSampleRate));
  if (deviceRate <= 0 || sampleRate <= 0 || deviceRate == sampleRate ||
      buffer.getNumSamples() <= 0)
    return buffer;
  auto converted = AudioResampler::resample(buffer, sampleRate, deviceRate);
  sampleRate = deviceRate;
  return converted;
}

void AudioEngine::loadProjectAudio(const AudioData &audioData,
                                   bool preservePosition) {
  // No recording, but a length (AudioData::emptyTimelineSeconds): silence as
  // long, so the layers - the accompaniment, the other leads - have a
  // timeline to play on.
  if (audioData.waveform.getNumSamples() == 0 && audioData.getDuration() > 0.0f) {
    juce::AudioBuffer<float> silence(
        1, static_cast<int>(std::ceil(static_cast<double>(audioData.getDuration()) * SAMPLE_RATE)));
    silence.clear();
    loadWaveform(silence, SAMPLE_RATE, preservePosition);
    return;
  }
  editclock::mark("playback build start");
  const auto playback = sourceaudio::build(audioData);
  editclock::mark("playback built");
  loadWaveform(playback.audio, playback.sampleRate, preservePosition);
}

void AudioEngine::handleAsyncUpdate() { convertForDeviceRate(); }

void AudioEngine::convertForDeviceRate() {
  if (deviceSourceWaveform.getNumSamples() > 0) {
    const auto source = deviceSourceWaveform; // loadWaveform replaces it
    loadWaveform(source, deviceSourceSampleRate, true);
  }
  // A note held: its take again, converted from what it was made at, from
  // where it had got to.
  if (auditionSource.getNumSamples() > 0 && auditionActive.load() &&
      auditionReleaseRemaining.load() == 0) {
    const auto source = auditionSource; // beginAuditionLoop replaces it
    beginAuditionLoop(source, auditionSourceRate, true, auditionSourceOverlap);
  }
  buildMetronomeTrack();
  // A scale half played is not worth converting: it is played again.
  stopOverlay();
  // The layers are their owner's to give again, at the rate there is now.
  if (onDeviceRateChanged)
    onDeviceRateChanged(getDeviceRate());
}

AudioEngine::Layer *AudioEngine::findLayer(const juce::String &id) const {
  for (const auto &layer : layers)
    if (layer->id == id)
      return layer.get();
  return nullptr;
}

void AudioEngine::installLayers(std::vector<std::shared_ptr<Layer>> next) {
  layerCount.store(static_cast<int>(next.size()));
  {
    const juce::SpinLock::ScopedLockType lock(waveformLock);
    std::swap(layers, next);
  }
  // `next` now holds the list there was: what is no longer in the new one
  // is freed here, not on the audio thread.
}

void AudioEngine::setLayer(const juce::String &id, juce::AudioBuffer<float> audio, int sampleRate) {
  if (audio.getNumSamples() <= 0 || sampleRate <= 0) {
    removeLayer(id);
    return;
  }
  auto layer = std::make_shared<Layer>();
  layer->id = id;
  layer->audio = std::move(audio);
  layer->rate = sampleRate;
  auto next = layers;
  bool replaced = false;
  for (auto &existing : next)
    if (existing->id == id) {
      layer->gain.store(existing->gain.load());
      layer->audible.store(existing->audible.load());
      existing = layer;
      replaced = true;
    }
  if (!replaced)
    next.push_back(std::move(layer));
  installLayers(std::move(next));
}

void AudioEngine::removeLayer(const juce::String &id) {
  if (findLayer(id) == nullptr)
    return;
  auto next = layers;
  next.erase(std::remove_if(next.begin(), next.end(),
                            [&id](const std::shared_ptr<Layer> &layer) { return layer->id == id; }),
             next.end());
  installLayers(std::move(next));
}

void AudioEngine::clearLayers() {
  if (!layers.empty())
    installLayers({});
}

int AudioEngine::getLayerRate(const juce::String &id) const {
  const auto *layer = findLayer(id);
  return layer != nullptr ? layer->rate : 0;
}

void AudioEngine::setLayerAudible(const juce::String &id, bool audible) {
  if (auto *layer = findLayer(id))
    layer->audible.store(audible);
}

bool AudioEngine::isLayerAudible(const juce::String &id) const {
  const auto *layer = findLayer(id);
  return layer != nullptr && layer->audible.load();
}

namespace {
// The faders: -60 dB and under is silence, +12 at most (mixdown::faderGain,
// shared with the export of the whole).
float faderGain(float dB) { return mixdown::faderGain(dB); }
float faderDb(float gain) { return juce::Decibels::gainToDecibels(gain, -60.0f); }
} // namespace

void AudioEngine::setLayerGainDb(const juce::String &id, float dB) {
  if (auto *layer = findLayer(id))
    layer->gain.store(faderGain(dB));
}
float AudioEngine::getLayerGainDb(const juce::String &id) const {
  const auto *layer = findLayer(id);
  return layer != nullptr ? faderDb(layer->gain.load()) : -60.0f;
}
void AudioEngine::setMetronomeTiming(double bpm, int numerator, int denominator,
                                     double originSeconds) {
  numerator = std::max(1, numerator);
  denominator = std::max(1, denominator);
  if (metronomeTrack != nullptr && metronomeBpm == bpm && metronomeNumerator == numerator &&
      metronomeDenominator == denominator && metronomeOriginSeconds == originSeconds &&
      metronomeTrack->rate == getDeviceRate())
    return;
  metronomeBpm = bpm;
  metronomeNumerator = numerator;
  metronomeDenominator = denominator;
  metronomeOriginSeconds = originSeconds;
  buildMetronomeTrack();
}

void AudioEngine::setMetronomeGainDb(float dB) {
  dB = juce::jlimit(metronome::kMinDb, metronome::kMaxDb, dB);
  metronomeDb.store(dB);
  metronomeGain.store(metronome::gainForDb(dB));
}

void AudioEngine::buildMetronomeTrack() {
  const int rate = getDeviceRate();
  if (rate <= 0)
    return;
  auto track = std::make_shared<metronome::Track>();
  // The two sounds (MetronomeSound.h, 48 kHz), at the device's rate.
  const auto sound = [rate](const auto &samples) {
    juce::AudioBuffer<float> buffer(1, static_cast<int>(samples.size()));
    for (size_t i = 0; i < samples.size(); ++i)
      buffer.setSample(0, static_cast<int>(i), static_cast<float>(samples[i]) / 32768.0f);
    if (rate != metronomesound::kRate)
      buffer = AudioResampler::resample(buffer, metronomesound::kRate, rate);
    const auto *data = buffer.getReadPointer(0);
    return std::vector<float>(data, data + buffer.getNumSamples());
  };
  track->accent = sound(metronomesound::kAccent);
  track->beat = sound(metronomesound::kBeat);
  track->rate = rate;
  track->beatSamples = metronome::beatSeconds(metronomeBpm, metronomeDenominator) * rate;
  track->originSamples = metronomeOriginSeconds * rate;
  track->beatsPerBar = metronomeNumerator;
  std::shared_ptr<const metronome::Track> next = std::move(track);
  {
    const juce::SpinLock::ScopedLockType lock(waveformLock);
    std::swap(metronomeTrack, next);
  }
  // (The one replaced goes here, off the audio thread.)
}

void AudioEngine::setVoiceGainDb(float dB) { voiceGain.store(faderGain(dB)); }
float AudioEngine::getVoiceGainDb() const { return faderDb(voiceGain.load()); }
void AudioEngine::setOverlayGainDb(float dB) { overlayGain.store(faderGain(dB)); }
float AudioEngine::getOverlayGainDb() const { return faderDb(overlayGain.load()); }

void AudioEngine::playOverlay(const juce::AudioBuffer<float> &buffer, int sampleRate) {
  if (buffer.getNumSamples() <= 0 || sampleRate <= 0) {
    stopOverlay();
    return;
  }
  int rate = sampleRate;
  auto converted = toDeviceRate(buffer, rate);
  const juce::SpinLock::ScopedLockType lock(waveformLock);
  std::swap(overlayWaveform, converted);
  overlayRate = rate;
  overlayPosition = 0;
  overlayActive.store(true);
}

void AudioEngine::stopOverlay() {
  const juce::SpinLock::ScopedLockType lock(waveformLock);
  overlayActive.store(false);
  overlayPosition = 0;
}

void AudioEngine::loadWaveform(const juce::AudioBuffer<float> &sourceBuffer,
                               int sourceSampleRate, bool preservePosition) {
  // Positions are kept in seconds across a rate change.
  const double positionSeconds = getPosition();
  const int previousRate = waveformSampleRate;
  deviceSourceWaveform.makeCopyOf(sourceBuffer);
  deviceSourceSampleRate = sourceSampleRate;
  int sampleRate = sourceSampleRate;
  const int deviceRate = static_cast<int>(std::lround(currentSampleRate));
  juce::AudioBuffer<float> buffer;
  if (deviceRate > 0 && sampleRate > 0 && deviceRate != sampleRate &&
      sourceBuffer.getNumSamples() > 0) {
    const auto started = juce::Time::getMillisecondCounterHiRes();
    buffer = waveformToDevice.convert(sourceBuffer, sampleRate, deviceRate);
    LOG("AudioEngine: playback " + juce::String(sampleRate) + " -> " + juce::String(deviceRate) +
        " Hz, " + juce::String(waveformToDevice.lastConverted()) + " blocks converted, " +
        juce::String(waveformToDevice.lastReused()) + " taken, " +
        juce::String(juce::Time::getMillisecondCounterHiRes() - started, 1) + " ms");
    sampleRate = deviceRate;
  } else {
    buffer = sourceBuffer;
  }
  editclock::mark("new sound in playback");
  const int64_t newLength = buffer.getNumSamples();
  // A handoff crossfades sample for sample, so it needs both buffers at the
  // same rate; a rate change swaps under the lock and keeps the time instead.
  const bool rateChanged = previousRate != sampleRate;
  if (rateChanged && previousRate > 0) {
    const double scale = static_cast<double>(sampleRate) / previousRate;
    loopStartSample.store(
        static_cast<int64_t>(std::llround(loopStartSample.load() * scale)));
    loopEndSample.store(
        static_cast<int64_t>(std::llround(loopEndSample.load() * scale)));
  }

  // An incremental resynthesis commit that lands during playback goes through
  // the deferred handoff: stopping the transport and deep-copying under
  // waveformLock would emit hard silence on both edges of the swap, which is
  // audible as a click for every render the user triggers while playing.
  if (preservePosition && playing.load() && !rateChanged) {
    publishWaveform(buffer, sampleRate);
  } else {
    auto hashes = blockHashes(buffer); // before the locks: the audio thread waits on them
    const juce::SpinLock::ScopedLockType lock(waveformLock);

    // Drop any handoff that has not been picked up yet; this buffer supersedes
    // it, and leaving the flag set would overwrite us on the next block.
    waveformSwapPending.store(false, std::memory_order_release);
    {
      const juce::SpinLock::ScopedLockType pending(pendingWaveformLock);
      pendingWaveform.setSize(0, 0);
      retiredWaveform.setSize(0, 0);
      playingHashes = std::move(hashes);
      pendingDiffStart = pendingDiffEnd = -1;
    }

    currentWaveform = buffer;
    waveformSampleRate = sampleRate;

    if (!preservePosition) {
      currentPosition.store(0);
    } else if (rateChanged) {
      currentPosition.store(juce::jlimit<int64_t>(
          0, newLength,
          static_cast<int64_t>(positionSeconds * waveformSampleRate)));
    }
  }

  if (loopEnabled.load()) {
    auto loopStart = loopStartSample.load();
    auto loopEnd = loopEndSample.load();
    loopStart = juce::jlimit<int64_t>(0, newLength, loopStart);
    loopEnd = juce::jlimit<int64_t>(0, newLength, loopEnd);
    loopStartSample.store(loopStart);
    loopEndSample.store(loopEnd);
    if (loopEnd <= loopStart)
      loopEnabled.store(false);
  }
}

void AudioEngine::play() {
  if (currentWaveform.getNumSamples() == 0) {
    return;
  }

  rangeActive.store(false);
  playing = true;
}

void AudioEngine::playRangeOnce(double startSeconds, double endSeconds) {
  if (currentWaveform.getNumSamples() == 0 || !(endSeconds > startSeconds))
    return;
  {
    const juce::SpinLock::ScopedLockType lock(waveformLock);
    const int64_t length = currentWaveform.getNumSamples();
    const int64_t start = juce::jlimit<int64_t>(
        0, length, static_cast<int64_t>(startSeconds * waveformSampleRate));
    const int64_t end = juce::jlimit<int64_t>(
        start, length, static_cast<int64_t>(std::ceil(endSeconds * waveformSampleRate)));
    if (end <= start)
      return;
    rangeStartSample.store(start);
    rangeEndSample.store(end);
    currentPosition.store(start);
    overlayActive.store(false);
    rangeActive.store(true);
  }
  loopFadeCancel.store(true);
  playing = true;
}

void AudioEngine::pause() {
  playing = false;
  rangeActive.store(false);
  loopFadeCancel.store(true);
  overlayActive.store(false); // not carried on when the transport plays again
}

void AudioEngine::stop() {
  playing = false;
  rangeActive.store(false);
  loopFadeCancel.store(true);

  const juce::SpinLock::ScopedLockType lock(waveformLock);
  overlayActive.store(false); // what was laid over the transport goes with it
  overlayPosition = 0;
  currentPosition.store(0);
}

void AudioEngine::seek(double timeSeconds) {
  const juce::SpinLock::ScopedLockType lock(waveformLock);
  int64_t newPos = static_cast<int64_t>(timeSeconds * waveformSampleRate);
  newPos = juce::jlimit<int64_t>(0, currentWaveform.getNumSamples(), newPos);
  currentPosition.store(newPos);
  rangeActive.store(false);
  loopFadeCancel.store(true);
}

void AudioEngine::setLoopRange(double startSeconds, double endSeconds) {
  if (startSeconds > endSeconds)
    std::swap(startSeconds, endSeconds);

  const juce::SpinLock::ScopedLockType lock(waveformLock);
  const int64_t waveformLength = currentWaveform.getNumSamples();
  int64_t startSample =
      static_cast<int64_t>(startSeconds * waveformSampleRate);
  int64_t endSample = static_cast<int64_t>(endSeconds * waveformSampleRate);

  startSample = juce::jlimit<int64_t>(0, waveformLength, startSample);
  endSample = juce::jlimit<int64_t>(0, waveformLength, endSample);

  loopStartSample.store(startSample);
  loopEndSample.store(endSample);
  loopEnabled.store(endSample > startSample);
}

void AudioEngine::setLoopEnabled(bool enabled) {
  if (enabled && loopEndSample.load() <= loopStartSample.load())
    loopEnabled.store(false);
  else
    loopEnabled.store(enabled);
}

void AudioEngine::clearLoopRange() {
  loopEnabled.store(false);
  loopStartSample.store(0);
  loopEndSample.store(0);
}

void AudioEngine::beginAuditionLoop(const juce::AudioBuffer<float> &sourceBuffer,
                                    int sourceSampleRate, bool keepPosition,
                                    int loopOverlapSamples) {
  if (sourceBuffer.getNumSamples() <= 0)
    return;
  // Kept as given, for a device rate change (convertForDeviceRate).
  if (&sourceBuffer != &auditionSource)
    auditionSource.makeCopyOf(sourceBuffer);
  auditionSourceRate = sourceSampleRate;
  auditionSourceOverlap = loopOverlapSamples;
  int sampleRate = sourceSampleRate;
  const auto buffer = toDeviceRate(sourceBuffer, sampleRate);
  // The overlap is in the source's samples: converted along with the audio,
  // or the tail and the head no longer meet where they were made to
  // (AuditionShape.h, makeLoopTone).
  if (sourceSampleRate > 0 && sampleRate != sourceSampleRate)
    loopOverlapSamples = std::max(
        1, juce::roundToInt(static_cast<double>(loopOverlapSamples) * sampleRate /
                            sourceSampleRate));

  const juce::SpinLock::ScopedLockType lock(waveformLock);
  constexpr int kTransitionSamples = 4096;
  // Taken up again while one let go was fading out: that one is over.
  if (auditionReleaseRemaining.exchange(0) > 0)
    auditionActive.store(false);
  if (auditionActive.load() && auditionWaveform.getNumSamples() > 0) {
    previousAuditionWaveform.makeCopyOf(auditionWaveform);
    previousAuditionSampleRate = auditionSampleRate;
    previousAuditionLoopOverlap = auditionLoopOverlap;
    previousAuditionReadPosition.store(auditionReadPosition.load());
    auditionTransitionSamplesTotal.store(kTransitionSamples);
    auditionTransitionSamplesRemaining.store(kTransitionSamples);
  } else {
    previousAuditionWaveform.setSize(0, 0);
    auditionTransitionSamplesTotal.store(0);
    auditionTransitionSamplesRemaining.store(0);
  }
  const bool continuing = keepPosition && auditionActive.load() &&
                          auditionWaveform.getNumSamples() > 0;
  // (At another rate than the take it follows - a device rate change - the
  // place is taken over in time.)
  const double carriedPosition =
      continuing ? juce::jlimit(0.0,
                                static_cast<double>(buffer.getNumSamples() - 1),
                                std::floor(auditionReadPosition.load() *
                                           static_cast<double>(sampleRate > 0 ? sampleRate : auditionSampleRate) /
                                           static_cast<double>(auditionSampleRate)))
                 : 0.0;
  auditionWaveform.makeCopyOf(buffer);
  auditionSampleRate = sampleRate > 0 ? sampleRate : waveformSampleRate;
  auditionLoopOverlap = std::max(1, loopOverlapSamples);
  auditionPosition.store(0);
  auditionReadPosition.store(carriedPosition);
  auditionActive.store(true);
  playing.store(true);
}

void AudioEngine::endAuditionLoop() {
  const juce::SpinLock::ScopedLockType lock(waveformLock);
  // Heard now: the audio thread fades it out and ends it (getNextAudioBlock).
  if (auditionActive.load() && playing.load() && auditionWaveform.getNumSamples() > 0 &&
      currentSampleRate > 0.0) {
    if (auditionReleaseRemaining.load() == 0) {
      const int samples = std::max(1, juce::roundToInt(kAuditionReleaseSeconds * currentSampleRate));
      auditionReleaseTotal.store(samples);
      auditionReleaseRemaining.store(samples);
    }
    return;
  }
  auditionReleaseRemaining.store(0);
  auditionActive.store(false);
  auditionPosition.store(0);
  auditionReadPosition.store(0.0);
  previousAuditionWaveform.setSize(0, 0);
  previousAuditionReadPosition.store(0.0);
  auditionTransitionSamplesTotal.store(0);
  auditionTransitionSamplesRemaining.store(0);
}

double AudioEngine::getPosition() const {
  return static_cast<double>(currentPosition.load()) / waveformSampleRate;
}

double AudioEngine::getDuration() const {
  if (currentWaveform.getNumSamples() == 0)
    return 0.0;
  return static_cast<double>(currentWaveform.getNumSamples()) /
         waveformSampleRate;
}

double AudioEngine::getPlaybackEnd() const {
  if (waveformSampleRate <= 0)
    return 0.0;
  const double rate = static_cast<double>(waveformSampleRate);
  if (rangeActive.load())
    return static_cast<double>(rangeEndSample.load()) / rate;
  if (loopEnabled.load() && loopEndSample.load() > loopStartSample.load())
    return static_cast<double>(loopEndSample.load()) / rate;
  return getDuration();
}

void AudioEngine::setVolumeDb(float dB) {
  // Clamp dB to range: -12 dB to +12 dB (symmetric around 0)
  dB = juce::jlimit(-12.0f, 12.0f, dB);
  // Convert dB to linear gain: gain = 10^(dB/20)
  float gain = juce::Decibels::decibelsToGain(dB, -60.0f);
  volumeGain.store(gain);
}

float AudioEngine::getVolumeDb() const {
  float gain = volumeGain.load();
  return juce::Decibels::gainToDecibels(gain, -60.0f);
}
