#include "TailPad.h"

#include "WarpLayer.h"
#include "../Utils/Constants.h"
#include "../Utils/MelSpectrogram.h"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace tailpad
{
namespace
{
std::atomic<bool> enabled{false};

template <typename T> void padTo(std::vector<T>& values, size_t size, const T& with)
{
    if (!values.empty() || size == 0)
        values.resize(size, with);
}

void padBuffer(juce::AudioBuffer<float>& buffer, int samples)
{
    if (buffer.getNumChannels() <= 0 || buffer.getNumSamples() == samples)
        return;
    buffer.setSize(buffer.getNumChannels(), std::max(0, samples), true, true, false);
}

// The recording's length at its own rate for `analysisSamples` at 44.1 kHz:
// the length whose conversion is exactly that many samples (the reference
// is rebuilt from the recording only when the two agree, WarpLayer.h).
juce::int64 sourceSamplesFor(juce::int64 recordedSource, int recordedAnalysis, int analysisSamples, int rate)
{
    const double ratio = static_cast<double>(rate) / SAMPLE_RATE;
    const auto estimate =
        recordedSource + static_cast<juce::int64>(std::llround((analysisSamples - recordedAnalysis) * ratio));
    const auto converts = [&](juce::int64 samples)
    { return std::llround(static_cast<double>(samples) * SAMPLE_RATE / rate) == analysisSamples; };
    for (int d = 0; d <= 4; ++d)
    {
        if (converts(estimate + d))
            return estimate + d;
        if (converts(estimate - d))
            return estimate - d;
    }
    return estimate;
}
} // namespace

void setEnabled(bool on) { enabled.store(on); }
bool isEnabled() { return enabled.load(); }

int recordedFrames(const AudioData& audioData)
{
    return audioData.recordedFrames > 0 ? audioData.recordedFrames : audioData.getNumFrames();
}

int minimumFrames(const Project& project)
{
    const auto& audioData = project.getAudioData();
    const int recorded = recordedFrames(audioData);
    const double endAt = audioData.warpMap.isIdentity()
                             ? static_cast<double>(recorded)
                             : audioData.warpMap.destinationAt(static_cast<double>(recorded));
    // Never shorter than the recording's own frames either: its data is kept whole.
    return std::max(recorded, static_cast<int>(std::ceil(endAt - 1.0e-9)));
}

const std::vector<float>& silentMelFrame()
{
    static const std::vector<float> frame = []
    {
        MelSpectrogram mel(SAMPLE_RATE, N_FFT, HOP_SIZE, NUM_MELS, FMIN, FMAX);
        const std::vector<float> silence(static_cast<size_t>(N_FFT * 4), 0.0f);
        const auto frames = mel.compute(silence.data(), static_cast<int>(silence.size()));
        return frames.empty() ? std::vector<float>(NUM_MELS, 0.0f) : frames[frames.size() / 2];
    }();
    return frame;
}

bool setTimelineFrames(Project& project, int frames)
{
    auto& audioData = project.getAudioData();
    const int current = audioData.getNumFrames();
    if (current <= 0 || audioData.originalWaveform.getNumSamples() <= 0)
        return false;
    frames = std::max(frames, minimumFrames(project));
    if (frames == current)
        return false;

    // What the recording itself is, kept from the first padding on.
    if (audioData.recordedFrames <= 0)
    {
        audioData.recordedFrames = current;
        audioData.recordedAnalysisSamples = audioData.originalWaveform.getNumSamples();
        audioData.recordedSourceSamples = audioData.sourceAudio.getNumSamples();
    }
    const int recorded = audioData.recordedFrames;
    const bool composedForMap = audioData.compositeMapKnown && !warp::compositeLagsMap(audioData);

    // Where the recording's end plays stays put: pinned before the length moves.
    auto& map = audioData.warpMap;
    const double end = static_cast<double>(recorded);
    const double endAt = map.destinationAt(end);
    auto anchors = map.anchors();
    const bool pinned = std::any_of(anchors.begin(), anchors.end(),
                                    [end](const warp::Anchor& a) { return std::abs(a.source - end) < 1.0e-6; });
    if (!pinned && frames > recorded)
    {
        const bool roomy = std::none_of(anchors.begin(), anchors.end(), [&](const warp::Anchor& a) {
            return std::abs(a.source - end) < warp::kMinSegmentFrames ||
                   std::abs(a.destination - endAt) < warp::kMinSegmentFrames;
        });
        if (roomy && endAt < frames - warp::kMinSegmentFrames)
            anchors.push_back({end, endAt});
    }
    map.setLength(static_cast<double>(frames));
    map.setAnchors(anchors);
    map.setLength(static_cast<double>(frames)); // anchors past the new end go

    // Each frame's data, to the new length.
    const auto size = static_cast<size_t>(frames);
    audioData.melSpectrogram.resize(size, silentMelFrame());
    padTo(audioData.rawF0, size, 0.0f);
    padTo(audioData.cleanedF0, size, 0.0f);
    padTo(audioData.denseF0, size, 0.0f);
    padTo(audioData.f0, size, 0.0f);
    padTo(audioData.baseF0, size, 0.0f);
    padTo(audioData.basePitch, size, 0.0f);
    padTo(audioData.deltaPitch, size, 0.0f);
    padTo(audioData.voicedMask, size, false);
    padTo(audioData.vadMask, size, false);
    padTo(audioData.breathSibilance, size, static_cast<std::uint8_t>(0));
    padTo(audioData.stretchKinds, size, static_cast<std::uint8_t>(0));

    // The audio: silence after the recording, at each copy's own rate.
    const int analysisSamples = audioData.recordedAnalysisSamples + (frames - recorded) * HOP_SIZE;
    padBuffer(audioData.originalWaveform, analysisSamples);
    padBuffer(audioData.waveform, analysisSamples);
    padBuffer(audioData.warpedOriginal, analysisSamples);
    audioData.warpedOriginalConverted = false;
    if (audioData.sourceSampleRate > 0 && audioData.recordedSourceSamples > 0)
    {
        const auto sourceSamples = sourceSamplesFor(audioData.recordedSourceSamples,
                                                    audioData.recordedAnalysisSamples, analysisSamples,
                                                    audioData.sourceSampleRate);
        padBuffer(audioData.sourceAudio, static_cast<int>(sourceSamples));
        padBuffer(audioData.warpedSourceAudio, static_cast<int>(sourceSamples));
    }

    warp::syncNotes(project);
    if (composedForMap)
        audioData.compositeMap = map;
    project.setModified(true);
    return true;
}

void padToSavedLength(Project& project)
{
    if (!isEnabled())
        return;
    auto& audioData = project.getAudioData();
    const int saved = static_cast<int>(std::lround(audioData.warpMap.length()));
    if (saved > audioData.getNumFrames())
        setTimelineFrames(project, saved);
}
} // namespace tailpad
