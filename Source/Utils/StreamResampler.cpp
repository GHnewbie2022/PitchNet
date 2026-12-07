#include "StreamResampler.h"

#include <CDSPResampler.h>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

namespace
{
constexpr double kTransitionBandPercent = 2.5; // as AudioResampler
}

struct StreamResampler::State
{
    juce::AudioSource* source = nullptr;
    bool bypass = false; // equal rates: the source as it is
    int channels = 0;
    int inputBlock = 0;
    int maxOutput = 0;
    juce::AudioBuffer<float> input;
    std::vector<double> inputDouble;
    std::vector<std::unique_ptr<r8b::CDSPResampler24>> converters;
    // Converted samples not handed out yet, per channel; [0, held).
    juce::AudioBuffer<float> fifo;
    int held = 0;
    // history(): source samples before the place, and the output samples
    // they make (whole: the history is a whole number of the rates' common
    // period), to drop after reset().
    int historyInput = 0;
    int historyOutput = 0;
    int toDrop = 0;
};

StreamResampler::StreamResampler() = default;
StreamResampler::~StreamResampler() = default;

bool StreamResampler::isPrepared() const { return state != nullptr; }

int StreamResampler::history() const { return state != nullptr ? state->historyInput : 0; }

void StreamResampler::prepare(juce::AudioSource* source, double sourceRate, double outputRate,
                              int channels, int maxOutput, int inputBlock)
{
    auto next = std::make_unique<State>();
    next->source = source;
    next->channels = std::max(1, channels);
    next->inputBlock = std::max(1, inputBlock);
    next->maxOutput = std::max(1, maxOutput);
    next->bypass = !(sourceRate > 0.0 && outputRate > 0.0) ||
                   juce::approximatelyEqual(sourceRate, outputRate);
    next->input.setSize(next->channels, next->bypass ? next->maxOutput : next->inputBlock);
    if (!next->bypass)
    {
        next->inputDouble.assign(static_cast<size_t>(next->inputBlock), 0.0);
        int mostOut = 0;
        for (int c = 0; c < next->channels; ++c)
        {
            next->converters.push_back(std::make_unique<r8b::CDSPResampler24>(
                sourceRate, outputRate, next->inputBlock, kTransitionBandPercent));
            mostOut = std::max(mostOut, next->converters.back()->getMaxOutLen(next->inputBlock));
        }
        // Short of `maxOutput` by less than one block's worth, plus one block.
        next->fifo.setSize(next->channels, next->maxOutput + mostOut + 1);
        // The filter's reach before an output sample, rounded up to whole
        // periods of the two rates (44.1 -> 48 kHz: 147 in, 160 out) so the
        // output dropped is a whole number of samples and the place lands on
        // a sample. Rates that are not whole numbers, or whose period is
        // longer than a second: no history (the start fades in from silence
        // through the filter, as before).
        const auto in = static_cast<long long>(std::llround(sourceRate));
        const auto out = static_cast<long long>(std::llround(outputRate));
        if (std::abs(sourceRate - static_cast<double>(in)) < 1e-9 &&
            std::abs(outputRate - static_cast<double>(out)) < 1e-9)
        {
            const long long common = std::gcd(in, out);
            const long long periodIn = in / common, periodOut = out / common;
            if (periodIn <= in)
            {
                const long long reach = next->converters.front()->getInLenBeforeOutPos(0);
                const long long periods = (reach + periodIn - 1) / periodIn;
                next->historyInput = static_cast<int>(periods * periodIn);
                next->historyOutput = static_cast<int>(periods * periodOut);
            }
        }
    }
    state = std::move(next);
}

void StreamResampler::reset()
{
    if (state == nullptr)
        return;
    for (auto& converter : state->converters)
        converter->clear();
    state->held = 0;
    state->toDrop = state->historyOutput;
}

void StreamResampler::pull(juce::AudioBuffer<float>& out, int start, int count)
{
    if (state == nullptr || count <= 0)
        return;
    auto& s = *state;
    count = std::min(count, s.maxOutput);
    const int outChannels = std::min(out.getNumChannels(), s.channels);
    if (s.bypass)
    {
        juce::AudioSourceChannelInfo info(&s.input, 0, count);
        s.input.clear(0, count);
        s.source->getNextAudioBlock(info);
        for (int c = 0; c < outChannels; ++c)
            out.copyFrom(c, start, s.input, c, 0, count);
        return;
    }
    while (s.held < count)
    {
        juce::AudioSourceChannelInfo info(&s.input, 0, s.inputBlock);
        s.input.clear();
        s.source->getNextAudioBlock(info);
        int produced = 0;
        for (int c = 0; c < s.channels; ++c)
        {
            const float* in = s.input.getReadPointer(c);
            for (int i = 0; i < s.inputBlock; ++i)
                s.inputDouble[static_cast<size_t>(i)] = in[i];
            double* converted = nullptr;
            const int n = s.converters[static_cast<size_t>(c)]->process(s.inputDouble.data(),
                                                                       s.inputBlock, converted);
            float* to = s.fifo.getWritePointer(c, s.held);
            for (int i = 0; i < n; ++i)
                to[i] = static_cast<float>(converted[i]);
            produced = n; // every channel's converter is the same, so the same count
        }
        s.held += produced;
        // What the history made, before the place: dropped.
        const int drop = std::min(s.toDrop, s.held);
        if (drop > 0)
        {
            for (int c = 0; c < s.channels; ++c)
            {
                float* data = s.fifo.getWritePointer(c);
                std::copy(data + drop, data + s.held, data);
            }
            s.held -= drop;
            s.toDrop -= drop;
        }
    }
    for (int c = 0; c < outChannels; ++c)
        out.copyFrom(c, start, s.fifo, c, 0, count);
    const int left = s.held - count;
    for (int c = 0; c < s.channels; ++c)
    {
        float* data = s.fifo.getWritePointer(c);
        std::copy(data + count, data + count + left, data);
    }
    s.held = left;
}
