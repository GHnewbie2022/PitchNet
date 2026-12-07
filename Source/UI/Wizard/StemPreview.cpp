#include "StemPreview.h"

#include <cmath>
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
        std::unique_ptr<juce::AudioFormatReader> second(formats.createReaderFor(file));
        if (reader == nullptr || second == nullptr || reader->sampleRate <= 0.0)
        {
            allOpened = false;
            continue;
        }
        auto stem = std::make_unique<Stem>();
        stem->file = file;
        stem->rate = reader->sampleRate;
        longest = std::max(longest, static_cast<double>(reader->lengthInSamples) / reader->sampleRate);
        stem->voices[0].source = std::make_unique<juce::AudioFormatReaderSource>(reader.release(), true);
        stem->voices[1].source = std::make_unique<juce::AudioFormatReaderSource>(second.release(), true);
        opened.push_back(std::move(stem));
    }
    const juce::ScopedLock held(lock);
    stems = std::move(opened);
    lengthSeconds = longest;
    if (deviceRate > 0.0)
        for (auto& stem : stems)
            prepareStemLocked(*stem);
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
    at = juce::jlimit(0.0, lengthSeconds.load(), at);
    if (!playing.load() || deviceRate <= 0.0)
    {
        placeLocked(at);
        return;
    }
    seconds = at;
    if (fadeAt >= 0)
    {
        seekPending = true; // after the fade under way
        return;
    }
    placeVoiceLocked(1 - active, at);
    fadeAt = 0;
}

void StemPreview::placeLocked(double at)
{
    seconds = at;
    fadeAt = -1;
    seekPending = false;
    placeVoiceLocked(active, at);
}

void StemPreview::placeVoiceLocked(int voice, double at)
{
    for (auto& stem : stems)
    {
        auto& v = stem->voices[voice];
        // From history() before the place: the filter starts on the file
        // around it, not on silence (before the file's start the reader
        // gives silence, as the file is).
        v.source->setNextReadPosition(static_cast<juce::int64>(std::llround(at * stem->rate)) -
                                      v.resampler.history());
        v.resampler.reset();
    }
}

void StemPreview::prepareStemLocked(Stem& stem)
{
    for (auto& v : stem.voices)
    {
        v.source->prepareToPlay(blockSize, stem.rate);
        v.resampler.prepare(v.source.get(), stem.rate, deviceRate, 2, std::max(1, blockSize));
    }
}

void StemPreview::prepareToPlay(int samplesPerBlockExpected, double sampleRate)
{
    const juce::ScopedLock held(lock);
    deviceRate = sampleRate;
    blockSize = samplesPerBlockExpected;
    scratch.setSize(2, std::max(1, samplesPerBlockExpected));
    incoming.setSize(2, std::max(1, samplesPerBlockExpected));
    fadeLength = std::max(1, static_cast<int>(std::lround(kSeekFadeSeconds * sampleRate)));
    for (auto& stem : stems)
        prepareStemLocked(*stem);
    placeLocked(seconds.load());
}

void StemPreview::releaseResources()
{
    const juce::ScopedLock held(lock);
    for (auto& stem : stems)
        for (auto& v : stem->voices)
            v.source->releaseResources();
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
    const int channels = bufferToFill.buffer->getNumChannels();
    const int most = scratch.getNumSamples();
    const double from = seconds.load();
    // In pieces - a block larger than said (seldom), and a fade's end - so
    // nothing is allocated here.
    for (int done = 0; done < count;)
    {
        int part = std::min(most, count - done);
        if (fadeAt >= 0)
            part = std::min(part, fadeLength - fadeAt);
        for (auto& stem : stems)
        {
            stem->voices[active].resampler.pull(scratch, 0, part);
            if (fadeAt >= 0)
            {
                stem->voices[1 - active].resampler.pull(incoming, 0, part);
                // Equal power: the two places have nothing in common.
                for (int i = 0; i < part; ++i)
                {
                    const double t = juce::MathConstants<double>::halfPi * (fadeAt + i + 0.5) / fadeLength;
                    const auto out = static_cast<float>(std::cos(t));
                    const auto in = static_cast<float>(std::sin(t));
                    for (int c = 0; c < 2; ++c)
                        scratch.setSample(c, i, scratch.getSample(c, i) * out + incoming.getSample(c, i) * in);
                }
            }
            for (int c = 0; c < channels; ++c)
                bufferToFill.buffer->addFrom(c, bufferToFill.startSample + done, scratch, std::min(c, 1), 0, part);
        }
        done += part;
        if (fadeAt >= 0 && (fadeAt += part) >= fadeLength)
        {
            active = 1 - active;
            fadeAt = -1;
            if (seekPending)
            {
                // Where the move asked for during the fade has got to by now
                // (`seconds` went there when it was asked for, and has
                // counted on since).
                placeVoiceLocked(1 - active, from + static_cast<double>(done) / deviceRate);
                seekPending = false;
                fadeAt = 0;
            }
        }
    }
    const double now = from + static_cast<double>(count) / deviceRate;
    seconds = std::min(now, lengthSeconds.load());
    if (now >= lengthSeconds.load())
        playing = false; // played to the end
}
