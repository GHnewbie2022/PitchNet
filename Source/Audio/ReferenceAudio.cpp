#include "ReferenceAudio.h"

#include "../Utils/AudioResampler.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace referenceaudio
{
std::vector<float> peaksOf(const juce::AudioBuffer<float>& audio, int rate)
{
    std::vector<float> peaks;
    if (rate <= 0 || audio.getNumSamples() <= 0)
        return peaks;
    const double perPeak = rate / kPeaksPerSecond;
    const auto peakCount = static_cast<size_t>(std::ceil(audio.getNumSamples() / perPeak));
    peaks.assign(peakCount, 0.0f);
    for (int ch = 0; ch < audio.getNumChannels(); ++ch)
    {
        const float* data = audio.getReadPointer(ch);
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            auto& peak = peaks[std::min(peakCount - 1, static_cast<size_t>(i / perPeak))];
            peak = std::max(peak, std::abs(data[i]));
        }
    }
    return peaks;
}

std::vector<float> detailOf(const juce::AudioBuffer<float>& audio, int rate)
{
    std::vector<float> detail;
    if (rate <= 0 || audio.getNumSamples() <= 0 || audio.getNumChannels() <= 0)
        return detail;
    const double perPair = rate / kDetailPerSecond;
    const auto pairs = static_cast<size_t>(std::ceil(audio.getNumSamples() / perPair));
    detail.resize(2 * pairs);
    for (size_t p = 0; p < pairs; ++p)
    {
        detail[2 * p] = std::numeric_limits<float>::max();
        detail[2 * p + 1] = std::numeric_limits<float>::lowest();
    }
    for (int ch = 0; ch < audio.getNumChannels(); ++ch)
    {
        const float* data = audio.getReadPointer(ch);
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            const size_t p = std::min(pairs - 1, static_cast<size_t>(i / perPair));
            detail[2 * p] = std::min(detail[2 * p], data[i]);
            detail[2 * p + 1] = std::max(detail[2 * p + 1], data[i]);
        }
    }
    return detail;
}

juce::AudioBuffer<float> toRate(const juce::AudioBuffer<float>& audio, int fromRate, int toRate)
{
    if (fromRate <= 0 || toRate <= 0 || fromRate == toRate || audio.getNumSamples() <= 0)
        return audio;
    return AudioResampler::resample(audio, fromRate, toRate);
}

Loaded read(const juce::File& file, int targetRate)
{
    Loaded loaded;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    if (reader == nullptr || reader->lengthInSamples <= 0 || reader->sampleRate <= 0.0)
        return loaded;

    loaded.fileRate = static_cast<int>(std::lround(reader->sampleRate));
    loaded.fileChannels = static_cast<int>(reader->numChannels);
    loaded.fileSamples = reader->lengthInSamples;

    juce::AudioBuffer<float> audio(juce::jlimit(1, 2, loaded.fileChannels),
                                   static_cast<int>(loaded.fileSamples));
    if (!reader->read(&audio, 0, audio.getNumSamples(), 0, true, true))
        return loaded;
    reader.reset();

    loaded.rate = targetRate > 0 ? targetRate : loaded.fileRate;
    if (loaded.rate != loaded.fileRate)
        audio = toRate(audio, loaded.fileRate, loaded.rate);
    loaded.audio = std::move(audio);
    return loaded;
}
} // namespace referenceaudio

ReferenceAudioLoader::ReferenceAudioLoader() : juce::Thread("PitchNet reference audio") {}

ReferenceAudioLoader::~ReferenceAudioLoader()
{
    {
        const juce::ScopedLock sl(lock);
        waiting.clear();
        finished.clear();
        generations.clear();
    }
    signalThreadShouldExit();
    wake.signal();
    // A file being read is read to its end (a song: a second or two).
    stopThread(30000);
    cancelPendingUpdate(); // the thread asks for one as it finishes a file
}

bool ReferenceAudioLoader::isCurrent(const Job& job) const
{
    const auto found = generations.find(job.key);
    return found != generations.end() && found->second == job.generation;
}

void ReferenceAudioLoader::request(const juce::String& key, const juce::File& file, int targetRate, Done done)
{
    Job job;
    job.key = key;
    job.file = file;
    job.targetRate = targetRate;
    job.done = std::move(done);
    enqueue(std::move(job));
}

void ReferenceAudioLoader::request(const juce::String& key, juce::AudioBuffer<float> audio, int fromRate,
                                   int targetRate, Done done)
{
    Job job;
    job.key = key;
    job.audio = std::make_shared<juce::AudioBuffer<float>>(std::move(audio));
    job.fromRate = fromRate;
    job.targetRate = targetRate;
    job.done = std::move(done);
    enqueue(std::move(job));
}

void ReferenceAudioLoader::enqueue(Job job)
{
    {
        const juce::ScopedLock sl(lock);
        const auto key = job.key;
        job.generation = ++generations[key];
        // In the place of the one waiting under this key, if there is one.
        auto same = std::find_if(waiting.begin(), waiting.end(),
                                 [&key](const Job& other) { return other.key == key; });
        if (same != waiting.end())
            *same = std::move(job);
        else
            waiting.push_back(std::move(job));
    }
    if (!isThreadRunning())
        startThread();
    wake.signal();
}

void ReferenceAudioLoader::cancel(const juce::String& key)
{
    const juce::ScopedLock sl(lock);
    generations.erase(key);
    waiting.erase(std::remove_if(waiting.begin(), waiting.end(),
                                 [&key](const Job& job) { return job.key == key; }),
                  waiting.end());
    finished.erase(std::remove_if(finished.begin(), finished.end(),
                                  [&key](const Job& job) { return job.key == key; }),
                   finished.end());
}

void ReferenceAudioLoader::cancelAll()
{
    const juce::ScopedLock sl(lock);
    generations.clear();
    waiting.clear();
    finished.clear();
}

int ReferenceAudioLoader::pending() const
{
    const juce::ScopedLock sl(lock);
    // What is being read counts while its request stands.
    int count = 0;
    for (const auto& entry : generations)
    {
        const auto& key = entry.first;
        const bool isWaiting = std::any_of(waiting.begin(), waiting.end(),
                                           [&key](const Job& job) { return job.key == key; });
        const bool isFinished = std::any_of(finished.begin(), finished.end(), [&](const Job& job)
                                            { return job.key == key && job.generation == entry.second; });
        const bool isReading = reading == key && readingGeneration == entry.second;
        if (isWaiting || isFinished || isReading)
            ++count;
    }
    return count;
}

bool ReferenceAudioLoader::isPending(const juce::String& key) const
{
    const juce::ScopedLock sl(lock);
    const auto found = generations.find(key);
    if (found == generations.end())
        return false;
    return std::any_of(waiting.begin(), waiting.end(), [&key](const Job& job) { return job.key == key; }) ||
           std::any_of(finished.begin(), finished.end(), [&](const Job& job)
                       { return job.key == key && job.generation == found->second; }) ||
           (reading == key && readingGeneration == found->second);
}

void ReferenceAudioLoader::run()
{
    while (!threadShouldExit())
    {
        Job job;
        bool have = false;
        {
            const juce::ScopedLock sl(lock);
            if (!waiting.empty())
            {
                job = std::move(waiting.front());
                waiting.pop_front();
                reading = job.key;
                readingGeneration = job.generation;
                have = true;
            }
        }
        if (!have)
        {
            wake.wait(-1);
            continue;
        }

        if (job.audio != nullptr)
        {
            referenceaudio::Loaded converted;
            const int rate = job.targetRate > 0 ? job.targetRate : job.fromRate;
            converted.fileRate = job.fromRate;
            converted.fileChannels = job.audio->getNumChannels();
            converted.fileSamples = job.audio->getNumSamples();
            if (job.fromRate > 0 && job.audio->getNumSamples() > 0)
            {
                converted.audio = referenceaudio::toRate(*job.audio, job.fromRate, rate);
                converted.rate = rate;
            }
            job.audio.reset(); // the original is not kept
            job.result = std::make_shared<referenceaudio::Loaded>(std::move(converted));
        }
        else
            job.result = std::make_shared<referenceaudio::Loaded>(referenceaudio::read(job.file, job.targetRate));
        // How full it is, for picking the accompaniment (AccompanimentPick.h).
        if (job.result->ok())
        {
            const auto& audio = job.result->audio;
            double sum = 0.0;
            for (int ch = 0; ch < audio.getNumChannels(); ++ch)
            {
                const float* data = audio.getReadPointer(ch);
                for (int i = 0; i < audio.getNumSamples(); ++i)
                    sum += static_cast<double>(data[i]) * data[i];
            }
            const double count = static_cast<double>(audio.getNumChannels()) * audio.getNumSamples();
            job.result->rms = count > 0.0 ? std::sqrt(sum / count) : 0.0;
            // Its envelope, for the lane.
            job.result->peaks = referenceaudio::peaksOf(audio, job.result->rate);
            job.result->detail = referenceaudio::detailOf(audio, job.result->rate);
        }

        {
            const juce::ScopedLock sl(lock);
            reading.clear();
            // Asked for again under this key, or cancelled, while it was read: dropped.
            if (isCurrent(job))
                finished.push_back(std::move(job));
        }
        triggerAsyncUpdate();
    }
}

void ReferenceAudioLoader::deliverFinished()
{
    std::vector<Job> ready;
    {
        const juce::ScopedLock sl(lock);
        for (auto& job : finished)
            if (isCurrent(job))
            {
                generations.erase(job.key); // answered
                ready.push_back(std::move(job));
            }
        finished.clear();
    }
    for (auto& job : ready)
        if (job.done)
            job.done(job.result);
}
