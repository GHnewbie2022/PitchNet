#pragma once

#include "../JuceHeader.h"

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <vector>

/**
 * A reference track's audio, read for playback (spec section 15, the track
 * list): the whole file, brought to the rate the device runs at, so the
 * playback engine plays it sample for sample (AudioEngine::setLayer).
 *
 * A song is some 100 MB to read and a second or two to convert: neither is
 * for the message thread. read() is what a thread calls;
 * ReferenceAudioLoader is the thread - one, taking one file at a time.
 */
namespace referenceaudio
{
constexpr double kPeaksPerSecond = 200.0;
// The lowest and highest sample, for the lane zoomed in (lanewave::columns).
constexpr double kDetailPerSecond = 2000.0;

struct Loaded
{
    juce::AudioBuffer<float> audio; // one or two channels, at `rate`
    int rate = 0;                   // the rate asked for (the file's own when none was)
    // The file as it reads, whatever it was brought to.
    int fileRate = 0;
    int fileChannels = 0;
    juce::int64 fileSamples = 0;
    double rms = 0.0; // of the whole read, every channel (how full it is)
    // The loudest |sample| of each 1/kPeaksPerSecond s, every channel: what
    // the accompaniment's lane draws.
    std::vector<float> peaks;
    // The lowest and highest sample of each 1/kDetailPerSecond s, every
    // channel, one after the other (detailOf).
    std::vector<float> detail;

    bool ok() const { return audio.getNumSamples() > 0 && rate > 0; }
};

/** The loudest |sample| of each 1/kPeaksPerSecond s of `audio`, every
 *  channel (Loaded::peaks). */
std::vector<float> peaksOf(const juce::AudioBuffer<float>& audio, int rate);

/** The lowest and the highest sample of each 1/kDetailPerSecond s of
 *  `audio`, every channel: lowest, highest, lowest, highest ... (Loaded::detail). */
std::vector<float> detailOf(const juce::AudioBuffer<float>& audio, int rate);

/** `audio` at `toRate` (r8brain); as it is when the rates agree. */
juce::AudioBuffer<float> toRate(const juce::AudioBuffer<float>& audio, int fromRate, int toRate);

/**
 * The file's first two channels, whole, at `targetRate` (0 or under: at the
 * file's own). Not ok() for a file that is not there or is no audio. Not for
 * the message thread on a long file.
 */
Loaded read(const juce::File& file, int targetRate);
} // namespace referenceaudio

/**
 * Reads files one after another on a thread of its own and hands each back
 * on the message thread.
 *
 * A request is made under a key (a track's id). Another under the same key
 * takes the first one's place - what the first read, if it was already
 * reading, is dropped - and cancel() drops a key's request altogether. So
 * whoever asks hears only of the last thing asked for under each key.
 *
 * All of it is for the message thread except the reading itself.
 */
class ReferenceAudioLoader : private juce::Thread, private juce::AsyncUpdater
{
public:
    using Done = std::function<void(std::shared_ptr<referenceaudio::Loaded>)>;

    ReferenceAudioLoader();
    ~ReferenceAudioLoader() override;

    void request(const juce::String& key, const juce::File& file, int targetRate, Done done);
    /** Audio already in memory (a lead put aside: its playback at the
     *  recording's rate), brought to `targetRate` on the thread. Answered
     *  as a file is; `fileRate`, `fileChannels` and `fileSamples` are the
     *  buffer's own. */
    void request(const juce::String& key, juce::AudioBuffer<float> audio, int fromRate, int targetRate,
                 Done done);
    void cancel(const juce::String& key);
    void cancelAll();

    /** Requests not answered yet: waiting, being read, or read and not handed back. */
    int pending() const;
    bool isPending(const juce::String& key) const;

    /**
     * Hands back what has been read (the loader calls this itself on the
     * message thread; public for tests, which have no message loop).
     */
    void deliverFinished();

private:
    struct Job
    {
        juce::String key;
        juce::File file;
        std::shared_ptr<juce::AudioBuffer<float>> audio; // given in memory instead of a file
        int fromRate = 0;
        int targetRate = 0;
        int generation = 0;
        Done done;
        std::shared_ptr<referenceaudio::Loaded> result;
    };

    void run() override;
    void handleAsyncUpdate() override { deliverFinished(); }
    bool isCurrent(const Job& job) const; // under `lock`
    void enqueue(Job job);

    mutable juce::CriticalSection lock;
    std::deque<Job> waiting;
    std::vector<Job> finished;
    std::map<juce::String, int> generations; // the last request made under each key
    juce::String reading;                    // the key being read, if any
    int readingGeneration = 0;
    juce::WaitableEvent wake;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ReferenceAudioLoader)
};
