#pragma once

#include "../../JuceHeader.h"

#include <atomic>
#include <memory>
#include <vector>

/**
 * The wizard's files played together before anything is made of them (the
 * user, 2026-11-28: heard on the files page, to be sure they start
 * together). Each file is read from disk as it plays, brought to the
 * device's rate, and added in at its own level; seconds count from the
 * files' common start. Standalone only (the wizard is).
 *
 * It plays through a device of its own choosing - the App's, beside the
 * engine (paused while the wizard shows) - or, with none, only when asked
 * for blocks (tests). PITCHNET_SILENT_OUTPUT plays it at no level, as the
 * engine does.
 */
class StemPreview final : public juce::AudioSource
{
public:
    explicit StemPreview(juce::AudioDeviceManager* devices);
    ~StemPreview() override;

    /** The files to play (message thread). The same ones again: nothing
     *  changes. Others: stopped, and kept where it was. False with a file
     *  that could not be opened (it is left out). */
    bool setFiles(const juce::Array<juce::File>& files);
    int fileCount() const;

    void play();
    void stop();
    bool isPlaying() const { return playing.load(); }
    /** Where it plays from (seconds; held to the longest file). */
    void seek(double seconds);
    double position() const { return seconds.load(); }
    double length() const { return lengthSeconds.load(); }

    // juce::AudioSource
    void prepareToPlay(int samplesPerBlockExpected, double sampleRate) override;
    void releaseResources() override;
    void getNextAudioBlock(const juce::AudioSourceChannelInfo& bufferToFill) override;

private:
    struct Stem
    {
        juce::File file;
        double rate = 0.0;
        std::unique_ptr<juce::AudioFormatReaderSource> source;
        std::unique_ptr<juce::ResamplingAudioSource> resampler;
    };
    void placeLocked(double at); // under `lock`

    juce::AudioDeviceManager* devices = nullptr;
    juce::AudioSourcePlayer player;
    juce::AudioFormatManager formats;
    juce::CriticalSection lock;
    std::vector<std::unique_ptr<Stem>> stems;
    juce::AudioBuffer<float> scratch;
    double deviceRate = 0.0;
    int blockSize = 0;
    std::atomic<bool> playing{false};
    std::atomic<double> seconds{0.0};
    std::atomic<double> lengthSeconds{0.0};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(StemPreview)
};
