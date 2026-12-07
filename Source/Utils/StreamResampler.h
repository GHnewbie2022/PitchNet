#pragma once

#include "../JuceHeader.h"

#include <memory>

/**
 * r8brain sample-rate conversion of a source read as it plays (the wizard's
 * preview, StemPreview): the same converter and settings as AudioResampler,
 * which takes whole buffers, here fed a block at a time. JUCE's
 * ResamplingAudioSource it replaces is a short interpolator with no
 * anti-aliasing filter (the user, 2026-12-07: "預聽不要用便宜做法").
 *
 * Everything is allocated in prepare(); pull() and reset() allocate nothing
 * and may run on the audio thread. The output is aligned with the source:
 * output sample n is source time n / outputRate (r8brain compensates its
 * own latency).
 */
class StreamResampler final
{
public:
    StreamResampler();
    ~StreamResampler();

    /** `source` is read `inputBlock` samples at a time, `channels` of it.
     *  maxOutput: the most pull() asks for at once. */
    void prepare(juce::AudioSource* source, double sourceRate, double outputRate, int channels,
                 int maxOutput, int inputBlock = 1024);
    /** Source samples to read before a place, so the filter starts with
     *  the recording around it instead of silence: put the source
     *  history() before where it should play from, then reset(). 0 at equal
     *  rates. */
    int history() const;
    /** After the source was moved (history() before the place): drop what
     *  was converted; the next pull() starts exactly at the place, as if it
     *  had played on from the start. */
    void reset();
    /** `count` samples into `out` (channels 0..channels-1, from `start`); at
     *  most maxOutput. */
    void pull(juce::AudioBuffer<float>& out, int start, int count);

    bool isPrepared() const;

private:
    struct State;
    std::unique_ptr<State> state;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(StreamResampler)
};
