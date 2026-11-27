#include "StemPreview.h"

#include <cstdlib>

StemPreview::StemPreview(juce::AudioDeviceManager* deviceManager) : devices(deviceManager)
{
    formats.registerBasicFormats();
    if (devices != nullptr)
    {
        // UI tests only: heard by nobody, as the engine (AudioEngine.cpp).
        if (std::getenv("PITCHNET_SILENT_OUTPUT") != nullptr)
            player.setGain(0.0f);
        player.setSource(this);
        devices->addAudioCallback(&player);
    }
}

StemPreview::~StemPreview()
{
    if (devices != nullptr)
    {
        devices->removeAudioCallback(&player);
        player.setSource(nullptr);
    }
}

int StemPreview::fileCount() const
{
    const juce::ScopedLock held(lock);
    return static_cast<int>(stems.size());
}

bool StemPreview::setFiles(const juce::Array<juce::File>& files)
{
    {
        const juce::ScopedLock held(lock);
        bool same = static_cast<int>(stems.size()) == files.size();
        for (int i = 0; same && i < files.size(); ++i)
            same = stems[static_cast<size_t>(i)]->file == files[i];
        if (same)
            return true;
    }
    stop();
    bool allOpened = true;
    std::vector<std::unique_ptr<Stem>> opened;
    double longest = 0.0;
    for (const auto& file : files)
    {
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        if (reader == nullptr || reader->sampleRate <= 0.0)
        {
            allOpened = false;
            continue;
        }
        auto stem = std::make_unique<Stem>();
        stem->file = file;
        stem->rate = reader->sampleRate;
        longest = std::max(longest, static_cast<double>(reader->lengthInSamples) / reader->sampleRate);
        stem->source = std::make_unique<juce::AudioFormatReaderSource>(reader.release(), true);
        stem->resampler = std::make_unique<juce::ResamplingAudioSource>(stem->source.get(), false, 2);
        opened.push_back(std::move(stem));
    }
    const juce::ScopedLock held(lock);
    stems = std::move(opened);
    lengthSeconds = longest;
    if (deviceRate > 0.0)
        for (auto& stem : stems)
        {
            stem->resampler->setResamplingRatio(stem->rate / deviceRate);
            stem->resampler->prepareToPlay(blockSize, deviceRate);
        }
    placeLocked(std::min(seconds.load(), longest));
    return allOpened;
}

void StemPreview::play()
{
    if (seconds.load() >= lengthSeconds.load())
        seek(0.0); // from the start again, once it has played to the end
    playing = lengthSeconds.load() > 0.0;
}

void StemPreview::stop() { playing = false; }

void StemPreview::seek(double at)
{
    const juce::ScopedLock held(lock);
    placeLocked(juce::jlimit(0.0, lengthSeconds.load(), at));
}

void StemPreview::placeLocked(double at)
{
    seconds = at;
    for (auto& stem : stems)
    {
        stem->source->setNextReadPosition(static_cast<juce::int64>(std::llround(at * stem->rate)));
        stem->resampler->flushBuffers();
    }
}

void StemPreview::prepareToPlay(int samplesPerBlockExpected, double sampleRate)
{
    const juce::ScopedLock held(lock);
    deviceRate = sampleRate;
    blockSize = samplesPerBlockExpected;
    scratch.setSize(2, std::max(1, samplesPerBlockExpected));
    for (auto& stem : stems)
    {
        stem->resampler->setResamplingRatio(stem->rate / deviceRate);
        stem->resampler->prepareToPlay(samplesPerBlockExpected, sampleRate);
    }
}

void StemPreview::releaseResources()
{
    const juce::ScopedLock held(lock);
    for (auto& stem : stems)
        stem->resampler->releaseResources();
}

void StemPreview::getNextAudioBlock(const juce::AudioSourceChannelInfo& bufferToFill)
{
    bufferToFill.clearActiveBufferRegion();
    if (!playing.load())
        return;
    // The message thread is changing what plays: a block of silence.
    const juce::ScopedTryLock held(lock);
    if (!held.isLocked() || deviceRate <= 0.0)
        return;
    const int count = bufferToFill.numSamples;
    if (scratch.getNumSamples() < count)
        scratch.setSize(2, count, false, false, true); // a block larger than said (seldom)
    const int channels = bufferToFill.buffer->getNumChannels();
    for (auto& stem : stems)
    {
        juce::AudioSourceChannelInfo into(&scratch, 0, count);
        scratch.clear(0, count);
        stem->resampler->getNextAudioBlock(into);
        for (int c = 0; c < channels; ++c)
            bufferToFill.buffer->addFrom(c, bufferToFill.startSample, scratch, std::min(c, 1), 0, count);
    }
    const double now = seconds.load() + static_cast<double>(count) / deviceRate;
    seconds = std::min(now, lengthSeconds.load());
    if (now >= lengthSeconds.load())
        playing = false; // played to the end
}
