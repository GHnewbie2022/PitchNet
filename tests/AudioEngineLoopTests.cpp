// The transport's loop wrap and a note's audition, as the playback engine
// puts them out block by block (AudioEngine):
//  - at the loop's end the transport goes back to its start through an
//    equal-power crossfade (kLoopCrossfadeSeconds), reading on past the end,
//    so the wrap has no hard cut (2026-12-02: "loop 結尾跳回開頭的時候會有個硬切感");
//  - playRangeOnce plays one stretch of the voice alone, faded in and out,
//    and stops on its end (2026-12-02: the headphones on a note played the
//    accompaniment too and clicked when they stopped).
#include "TestAssert.h"

#include "../Source/Audio/AudioEngine.h"
#include "../Source/Audio/AuditionShape.h"

#include <cmath>
#include <cstdio>
#include <functional>

namespace
{
constexpr double kRate = 48000.0;
constexpr double kPi = 3.14159265358979323846;
constexpr int kBlock = 512;
const juce::String kBand = "band";

juce::AudioBuffer<float> playBlocks(AudioEngine &engine, int blocks)
{
    juce::AudioBuffer<float> out(2, blocks * kBlock);
    juce::AudioBuffer<float> block(2, kBlock);
    for (int k = 0; k < blocks; ++k)
    {
        juce::AudioSourceChannelInfo info(&block, 0, kBlock);
        engine.getNextAudioBlock(info);
        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom(ch, k * kBlock, block, ch, 0, kBlock);
    }
    return out;
}

// Each sample says where it is: the sample at i is i / length (times sign).
juce::AudioBuffer<float> ramp(int length, float sign = 1.0f)
{
    juce::AudioBuffer<float> b(1, length);
    for (int i = 0; i < length; ++i)
        b.setSample(0, i, sign * static_cast<float>(i) / static_cast<float>(length));
    return b;
}

// What the loop [start, end) should sound like from its start, `count`
// samples, with a crossfade `fade` long; `heard` is the transport's output
// at a position.
double worstAgainstLoop(const juce::AudioBuffer<float> &out, int count, int start, int end, int fade,
                        const std::function<double(int)> &heard)
{
    const int loop = end - start;
    double worst = 0.0;
    for (int i = 0; i < count; ++i)
    {
        const int lap = i / loop, into = i % loop;
        double wanted = heard(start + into);
        if (lap > 0 && into < fade)
        {
            const double t = (into + 0.5) / fade;
            wanted = wanted * std::sin(t * kPi / 2) + heard(end + into) * std::cos(t * kPi / 2);
        }
        worst = std::max(worst, std::abs(out.getSample(0, i) - wanted));
    }
    return worst;
}

// 1. The wrap is an equal-power crossfade from what follows the end into the
// start, 10 ms long, through several wraps, wraps in the middle of a block and
// crossfades that run on into the next block.
void theWrapIsCrossfaded()
{
    const int length = static_cast<int>(kRate * 3);
    const auto voice = ramp(length);
    AudioEngine engine;
    engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
    engine.prepareToPlay(kBlock, kRate);
    engine.loadWaveform(voice, static_cast<int>(kRate), false);
    engine.setLoopRange(1.0, 1.3);
    engine.setLoopEnabled(true);
    engine.seek(1.0);
    engine.play();
    const auto out = playBlocks(engine, 100); // 1.07 s: three wraps
    const int start = static_cast<int>(1.0 * kRate), end = static_cast<int>(1.3 * kRate);
    const int fade = static_cast<int>(std::lround(AudioEngine::kLoopCrossfadeSeconds * kRate));
    CHECK(fade == 480);
    CHECK((end - start) % kBlock != 0 && (end - start) % kBlock + fade > kBlock); // runs on into the next block
    const double worst = worstAgainstLoop(out, out.getNumSamples(), start, end, fade,
                                          [&](int at) { return voice.getSample(0, at); });
    std::printf("  crossfaded wrap: largest difference %.2e\n", worst);
    CHECK(worst < 1.0e-5);
    // Right after the wrap it is still mostly what followed the end.
    const int wrap = end - start;
    CHECK(std::abs(out.getSample(0, wrap) - voice.getSample(0, end)) < 0.01f);
}

// 2. With the voice and an accompaniment: the crossfade is of what is heard,
// both of them (they cancel everywhere, crossfade or not), and the
// accompaniment alone when the voice is not heard.
void theLayersAreCrossfadedToo()
{
    const int length = static_cast<int>(kRate * 3);
    const auto voice = ramp(length), backing = ramp(length, -1.0f);
    AudioEngine engine;
    engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
    engine.prepareToPlay(kBlock, kRate);
    engine.loadWaveform(voice, static_cast<int>(kRate), false);
    engine.setLayer(kBand, backing, static_cast<int>(kRate));
    engine.setLayerAudible(kBand, true);
    engine.setLayerGainDb(kBand, 0.0f);
    engine.setLoopRange(1.0, 1.3);
    engine.setLoopEnabled(true);
    engine.seek(1.0);
    engine.play();
    auto out = playBlocks(engine, 80);
    for (int i = 0; i < out.getNumSamples(); ++i)
        CHECK(std::abs(out.getSample(0, i)) < 1.0e-6f);

    engine.setVoiceAudible(false);
    engine.seek(1.0);
    out = playBlocks(engine, 80);
    const int start = static_cast<int>(1.0 * kRate), end = static_cast<int>(1.3 * kRate);
    CHECK(worstAgainstLoop(out, out.getNumSamples(), start, end, 480,
                           [&](int at) { return backing.getSample(0, at); }) < 1.0e-5);
}

// 3. Asked for none, the wrap is the hard one there was before; a loop
// shorter than two crossfades gets one half its length.
void noneAndAShortLoop()
{
    const int length = static_cast<int>(kRate * 3);
    const auto voice = ramp(length);
    AudioEngine engine;
    engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
    engine.prepareToPlay(kBlock, kRate);
    engine.loadWaveform(voice, static_cast<int>(kRate), false);
    engine.setLoopRange(1.0, 1.3);
    engine.setLoopEnabled(true);
    engine.setLoopCrossfadeSamplesForTests(0);
    engine.seek(1.0);
    engine.play();
    auto out = playBlocks(engine, 80);
    const int start = static_cast<int>(1.0 * kRate), end = static_cast<int>(1.3 * kRate);
    CHECK(worstAgainstLoop(out, out.getNumSamples(), start, end, 0,
                           [&](int at) { return voice.getSample(0, at); }) < 1.0e-6);

    engine.setLoopCrossfadeSamplesForTests(-1);
    const int shortEnd = start + 600; // 12.5 ms: a crossfade of 300
    engine.setLoopRange(1.0, shortEnd / kRate);
    engine.setLoopEnabled(true);
    engine.seek(1.0);
    out = playBlocks(engine, 8);
    CHECK(worstAgainstLoop(out, out.getNumSamples(), start, shortEnd, 300,
                           [&](int at) { return voice.getSample(0, at); }) < 1.0e-5);
}

// 4. A tone looped where its waves do not meet: the hard wrap jumps, the
// crossfade does not.
void noClickAtTheWrap()
{
    const int length = static_cast<int>(kRate * 3);
    juce::AudioBuffer<float> voice(1, length);
    for (int i = 0; i < length; ++i)
        voice.setSample(0, i, static_cast<float>(0.5 * std::sin(2 * kPi * 220.0 * i / kRate)));
    const auto largestStep = [&](int fadeSamples)
    {
        AudioEngine engine;
        engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
        engine.prepareToPlay(kBlock, kRate);
        engine.loadWaveform(voice, static_cast<int>(kRate), false);
        engine.setLoopRange(1.0, 1.0 + 0.3011); // ends a third of a wave off
        engine.setLoopEnabled(true);
        engine.setLoopCrossfadeSamplesForTests(fadeSamples);
        engine.seek(1.0);
        engine.play();
        const auto out = playBlocks(engine, 80);
        double step = 0.0;
        for (int i = 1; i < out.getNumSamples(); ++i)
            step = std::max(step, static_cast<double>(std::abs(out.getSample(0, i) - out.getSample(0, i - 1))));
        return step;
    };
    const double hard = largestStep(0), crossfaded = largestStep(-1);
    const double tone = 0.5 * 2 * kPi * 220.0 / kRate; // the tone's own largest step
    std::printf("  largest step: hard wrap %.4f, crossfaded %.4f, the tone itself %.4f\n", hard, crossfaded, tone);
    CHECK(hard > 10 * tone);
    CHECK(crossfaded < 1.5 * tone);
}

// 5. A stretch played once: the voice alone (not the accompaniment, even
// with the voice's track muted), faded in and out over 8 ms, stopped on its
// end, not looped.
void aStretchPlayedOnce()
{
    const int length = static_cast<int>(kRate * 3);
    juce::AudioBuffer<float> voice(1, length), backing(1, length);
    for (int i = 0; i < length; ++i)
    {
        voice.setSample(0, i, 0.5f);
        backing.setSample(0, i, -0.25f);
    }
    AudioEngine engine;
    engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
    engine.prepareToPlay(kBlock, kRate);
    engine.loadWaveform(voice, static_cast<int>(kRate), false);
    engine.setLayer(kBand, backing, static_cast<int>(kRate));
    engine.setLayerAudible(kBand, true);
    engine.setLayerGainDb(kBand, 0.0f);
    engine.setVoiceAudible(false);
    engine.setLoopRange(1.0, 1.2);
    engine.setLoopEnabled(true);

    engine.playRangeOnce(1.0, 1.25); // 12000 samples, past the loop's end
    CHECK(engine.isPlayingRange() && engine.isPlaying());
    const auto out = playBlocks(engine, 30); // 15360: past the end
    const int stretch = 12000, fade = static_cast<int>(AudioEngine::kRangeFadeSeconds * kRate);
    CHECK(fade == 384);
    CHECK(std::abs(out.getSample(0, 0)) < 0.01f);                    // starts from silence
    CHECK(out.getSample(0, fade / 2) > 0.1f && out.getSample(0, fade / 2) < 0.4f);
    for (int i = fade; i < stretch - fade; ++i)
        CHECK(std::abs(out.getSample(0, i) - 0.5f) < 1.0e-6f);       // the voice alone, at its level
    CHECK(std::abs(out.getSample(0, stretch - 1)) < 0.01f);          // ends in silence
    for (int i = 1; i < stretch; ++i)
        CHECK(out.getSample(0, i) >= out.getSample(0, i - 1) - 1.0e-6f || i > stretch / 2);
    for (int i = stretch; i < out.getNumSamples(); ++i)
        CHECK(out.getSample(0, i) == 0.0f);                          // stopped on its end
    CHECK(!engine.isPlaying() && !engine.isPlayingRange());
    CHECK(std::abs(engine.getPosition() - 1.25) < 1.0e-9);

    // Playing again is the transport again: the loop and the accompaniment.
    engine.setVoiceAudible(true);
    engine.seek(1.0);
    engine.play();
    const auto after = playBlocks(engine, 4);
    CHECK(std::abs(after.getSample(0, 1000) - 0.25f) < 1.0e-6f);
}

// 6. Seeking or pausing ends it: what plays next is the transport.
void seekingEndsIt()
{
    const int length = static_cast<int>(kRate * 3);
    juce::AudioBuffer<float> voice(1, length), backing(1, length);
    for (int i = 0; i < length; ++i)
    {
        voice.setSample(0, i, 0.5f);
        backing.setSample(0, i, -0.25f);
    }
    AudioEngine engine;
    engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
    engine.prepareToPlay(kBlock, kRate);
    engine.loadWaveform(voice, static_cast<int>(kRate), false);
    engine.setLayer(kBand, backing, static_cast<int>(kRate));
    engine.setLayerAudible(kBand, true);
    engine.setLayerGainDb(kBand, 0.0f);
    engine.playRangeOnce(1.0, 1.1);
    playBlocks(engine, 2);
    engine.seek(2.0);
    CHECK(!engine.isPlayingRange());
    const auto out = playBlocks(engine, 20); // past where the stretch ended
    CHECK(std::abs(out.getSample(0, 6000) - 0.25f) < 1.0e-6f);
    engine.playRangeOnce(1.0, 1.1);
    engine.pause();
    CHECK(!engine.isPlayingRange() && !engine.isPlaying());
}

// 7. A held note let go (2026-12-03: "按住音符的 loop 試聽，聲音如果在中途放開會有
// clicking 斷點的感覺" - the loop was cut where it stood): what the loop goes
// on to fades out over kAuditionReleaseSeconds, with the transport paused or
// playing after it; the audition is over for the window at once; one taken
// up again while that fades is heard in full.
void aHeldNoteLetGoFadesOut()
{
    const int length = static_cast<int>(kRate * 3);
    juce::AudioBuffer<float> voice(1, length), held(1, static_cast<int>(kRate));
    for (int i = 0; i < length; ++i)
        voice.setSample(0, i, 0.25f);
    for (int i = 0; i < held.getNumSamples(); ++i)
        held.setSample(0, i, 0.8f);
    const int fade = juce::roundToInt(AudioEngine::kAuditionReleaseSeconds * kRate);
    CHECK(fade == 576);
    // No step from a sample to the next larger than the fade's own.
    const auto largestStep = [](const juce::AudioBuffer<float> &out, float from)
    {
        float worst = 0.0f, last = from;
        for (int i = 0; i < out.getNumSamples(); ++i)
        {
            worst = std::max(worst, std::abs(out.getSample(0, i) - last));
            last = out.getSample(0, i);
        }
        return worst;
    };

    for (const bool wasPlaying : {false, true})
    {
        AudioEngine engine;
        engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
        engine.prepareToPlay(kBlock, kRate);
        engine.loadWaveform(voice, static_cast<int>(kRate), false);
        engine.beginAuditionLoop(held, static_cast<int>(kRate), false, 1);
        const auto during = playBlocks(engine, 4);
        CHECK(std::abs(during.getSample(0, 2000) - 0.8f) < 1.0e-6f && engine.isAuditioning());

        // Let go, as MainComponent::finishDraggedNoteAudition does.
        engine.endAuditionLoop();
        if (wasPlaying)
            engine.play();
        else
            engine.pause();
        CHECK(!engine.isAuditioning()); // over, for the window
        const auto after = playBlocks(engine, 4);
        // Down from the note's level to silence, evenly, in the fade's time.
        CHECK(std::abs(after.getSample(0, 0) - 0.8f) < 0.01f);
        CHECK(std::abs(after.getSample(0, fade / 2) - 0.4f) < 0.01f);
        CHECK(std::abs(after.getSample(0, fade - 1)) < 0.01f);
        juce::AudioBuffer<float> faded(1, fade);
        faded.copyFrom(0, 0, after, 0, 0, fade);
        CHECK(largestStep(faded, 0.8f) <= 0.8f / static_cast<float>(fade) + 1.0e-5f);
        // The rest of that block is silent; then the transport, if it plays.
        for (int i = fade; i < 2 * kBlock; ++i)
            CHECK(after.getSample(0, i) == 0.0f);
        const float then = after.getSample(0, 3 * kBlock + 100);
        CHECK(wasPlaying ? std::abs(then - 0.25f) < 1.0e-6f : then == 0.0f);
        CHECK(engine.isPlaying() == wasPlaying);
    }

    // Taken up again while the last one fades: heard in full from its start.
    {
        AudioEngine engine;
        engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
        engine.prepareToPlay(kBlock, kRate);
        engine.loadWaveform(voice, static_cast<int>(kRate), false);
        engine.beginAuditionLoop(held, static_cast<int>(kRate), false, 1);
        playBlocks(engine, 2);
        engine.endAuditionLoop();
        engine.pause();
        playBlocks(engine, 1); // 512 of the fade's 576
        engine.beginAuditionLoop(held, static_cast<int>(kRate), false, 1);
        CHECK(engine.isAuditioning());
        const auto again = playBlocks(engine, 4);
        CHECK(std::abs(again.getSample(0, 0) - 0.8f) < 1.0e-6f);
        CHECK(std::abs(again.getSample(0, 2000) - 0.8f) < 1.0e-6f);
    }
    // Let go with nothing playing (the device stopped it): over at once.
    {
        AudioEngine engine;
        engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
        engine.prepareToPlay(kBlock, kRate);
        engine.loadWaveform(voice, static_cast<int>(kRate), false);
        engine.beginAuditionLoop(held, static_cast<int>(kRate), false, 1);
        engine.pause();
        engine.endAuditionLoop();
        CHECK(!engine.isAuditioning());
        const auto out = playBlocks(engine, 2);
        for (int i = 0; i < out.getNumSamples(); ++i)
            CHECK(out.getSample(0, i) == 0.0f);
    }
}

// 8. A held piano key (AuditionShape.h, makeLoopTone) through the engine:
// one steady sine through every join of its loop - at the device's rate
// sample for sample, converted from another rate steady all the same
// (2026-12-04, the user: held, it was louder and quieter in turns).
void aHeldToneStaysSteady()
{
    const int length = static_cast<int>(kRate * 3);
    juce::AudioBuffer<float> voice(1, length);
    voice.clear();
    const int overlap = 8192;
    for (const double frequency : {440.0, 277.1826, 1760.0})
    {
        const auto tone = auditionshape::makeLoopTone(frequency, kRate, 1.0, overlap, 0.18f, 256);
        const int repeat = tone.getNumSamples() - overlap;
        const double periods = std::round(frequency * repeat / kRate);
        AudioEngine engine;
        engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
        engine.prepareToPlay(kBlock, kRate);
        engine.loadWaveform(voice, static_cast<int>(kRate), false);
        engine.beginAuditionLoop(tone, static_cast<int>(kRate), false, overlap);
        const auto out = playBlocks(engine, 400); // 4.27 s: 4 joins
        float worst = 0.0f;
        for (int i = 256; i < out.getNumSamples(); ++i)
        {
            const double wanted = 0.18 * std::sin(2.0 * kPi * periods * (i % repeat) / repeat);
            worst = std::max(worst, std::abs(out.getSample(0, i) - static_cast<float>(wanted)));
        }
        // (The fade-in's trace in the head: 0.8 % at most, AuditionShapeTests.)
        CHECK(worst <= 0.18f * 256.0f / (4.0f * 8192.0f) + 1.0e-4f);
    }

    // Made at 44.1 kHz for a device at 48 kHz: the engine converts the tone
    // and its overlap. Its loudness, 5 ms at a time, stays within 2 %.
    {
        const auto tone = auditionshape::makeLoopTone(440.0, 44100.0, 1.0, overlap, 0.18f, 256);
        AudioEngine engine;
        engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
        engine.prepareToPlay(kBlock, kRate);
        engine.loadWaveform(voice, static_cast<int>(kRate), false);
        engine.beginAuditionLoop(tone, 44100, false, overlap);
        const auto out = playBlocks(engine, 400);
        float lowest = 1.0f, highest = 0.0f;
        const int window = 240;
        for (int start = 4800; start + window <= out.getNumSamples(); start += window)
        {
            float peak = 0.0f;
            for (int i = start; i < start + window; ++i)
                peak = std::max(peak, std::abs(out.getSample(0, i)));
            lowest = std::min(lowest, peak);
            highest = std::max(highest, peak);
        }
        CHECK(lowest > 0.18f * 0.98f && highest < 0.18f * 1.02f);
    }
}

// 8b. A held tone while the device changes rate: not heard until
// convertForDeviceRate gives it again converted with r8brain (no
// interpolation; the user, 2026-12-05: "全部都走 r8brain"), then steady at
// its own pitch.
int crossingsPerSecond(const juce::AudioBuffer<float> &out, int from, int count, double rate)
{
    int crossings = 0;
    for (int i = from + 1; i < from + count; ++i)
        if ((out.getSample(0, i) >= 0.0f) != (out.getSample(0, i - 1) >= 0.0f))
            ++crossings;
    return static_cast<int>(std::lround(crossings * rate / count));
}

void aHeldToneThroughARateChange()
{
    const int overlap = 8192;
    juce::AudioBuffer<float> voice(1, static_cast<int>(kRate * 3));
    voice.clear();
    const auto tone = auditionshape::makeLoopTone(440.0, kRate, 1.0, overlap, 0.18f, 256);
    AudioEngine engine;
    engine.setEdgeFades(false);
    engine.prepareToPlay(kBlock, kRate);
    engine.loadWaveform(voice, static_cast<int>(kRate), false);
    engine.beginAuditionLoop(tone, static_cast<int>(kRate), false, overlap);
    auto out = playBlocks(engine, 100);
    CHECK(std::abs(crossingsPerSecond(out, 4800, 48000, kRate) - 880) <= 4); // (whole periods in its loop: about 440 Hz)

    engine.prepareToPlay(kBlock, 44100.0); // the device now runs at 44.1 kHz
    out = playBlocks(engine, 20);
    CHECK(out.getMagnitude(0, 0, out.getNumSamples()) == 0.0f); // not converted yet: silent

    engine.convertForDeviceRate();
    CHECK(engine.isAuditioning());
    out = playBlocks(engine, 200); // 2.3 s at 44.1 kHz, through a join
    // 440 Hz still (read as if at 44.1 kHz, it would be 479 Hz), steady.
    const int crossings = crossingsPerSecond(out, 8192, 44100, 44100.0);
    float lowest = 1.0f, highest = 0.0f;
    for (int start = 8192; start + 220 <= out.getNumSamples(); start += 220)
    {
        float peak = 0.0f;
        for (int i = start; i < start + 220; ++i)
            peak = std::max(peak, std::abs(out.getSample(0, i)));
        lowest = std::min(lowest, peak);
        highest = std::max(highest, peak);
    }
    std::printf("  8b. through a rate change: %d crossings a second, loudness %.4f to %.4f\n",
                crossings, lowest, highest);
    CHECK(std::abs(crossings - 880) <= 4);
    CHECK(lowest > 0.18f * 0.98f && highest < 0.18f * 1.02f);
}

// 9. The stream's edges (2026-12-04, the user: "被空白鍵打斷開始播放時都有
// clicking 硬切，連單純空白鍵自己開始結束也會有硬切 … 希望要有 fade 處理"): what
// plays is faded in where it begins (8 ms) and, where it stops, jumps or gives
// way to something else, what it would have gone on to is faded out (12 ms).
juce::AudioBuffer<float> playSized(AudioEngine &engine, int blocks, int size)
{
    juce::AudioBuffer<float> out(2, blocks * size);
    juce::AudioBuffer<float> block(2, size);
    for (int k = 0; k < blocks; ++k)
    {
        juce::AudioSourceChannelInfo info(&block, 0, size);
        engine.getNextAudioBlock(info);
        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom(ch, k * size, block, ch, 0, size);
    }
    return out;
}

juce::AudioBuffer<float> joined(const juce::AudioBuffer<float> &a, const juce::AudioBuffer<float> &b)
{
    juce::AudioBuffer<float> out(1, a.getNumSamples() + b.getNumSamples());
    out.copyFrom(0, 0, a, 0, 0, a.getNumSamples());
    out.copyFrom(0, a.getNumSamples(), b, 0, 0, b.getNumSamples());
    return out;
}

float largestJump(const juce::AudioBuffer<float> &out)
{
    float worst = 0.0f;
    for (int i = 1; i < out.getNumSamples(); ++i)
        worst = std::max(worst, std::abs(out.getSample(0, i) - out.getSample(0, i - 1)));
    return worst;
}

void theStreamsEdges()
{
    using auditionshape::startWeight;
    using auditionshape::stopWeight;
    const int length = static_cast<int>(kRate * 3);
    const int in = juce::roundToInt(auditionshape::kStartFadeSeconds * kRate);
    const int outLen = juce::roundToInt(auditionshape::kStopFadeSeconds * kRate);
    CHECK(in == 384 && outLen == 576);
    // A steady tone, loud where the tests cut it: cut off, it is a step.
    juce::AudioBuffer<float> voice(1, length);
    for (int i = 0; i < length; ++i)
        voice.setSample(0, i, 0.5f * static_cast<float>(std::sin(2.0 * kPi * 220.0 * i / kRate)));
    const auto v = [&](int at) { return at >= 0 && at < length ? voice.getSample(0, at) : 0.0f; };
    // The most the tone moves from one sample to the next: nothing the engine
    // puts out may move more than a little over that.
    const float slope = 0.5f * static_cast<float>(2.0 * kPi * 220.0 / kRate);
    const float smooth = slope * 1.6f;
    const int from = static_cast<int>(0.5 * kRate) + 55; // the tone is at 0.5 there: not a crossing
    CHECK(std::abs(v(from)) > 0.4f);

    for (const int size : {512, 64, 1024})
    {
        // Begun: faded in. Paused: what it would go on to, faded out.
        AudioEngine engine;
        engine.prepareToPlay(size, kRate);
        engine.loadWaveform(voice, static_cast<int>(kRate), false);
        engine.seek((from + 0.5) / kRate); // (the half: the engine rounds down)
        engine.play();
        const int blocks = 5120 / size;
        const auto played = playSized(engine, blocks, size);
        for (int i = 0; i < played.getNumSamples(); ++i)
            CHECK(std::abs(played.getSample(0, i) - v(from + i) * startWeight(i, in)) < 1.0e-6f);
        CHECK(std::abs(played.getSample(0, 0)) < 0.001f);
        CHECK(played.getSample(1, 777) == played.getSample(0, 777));
        const int at = from + played.getNumSamples();
        CHECK(std::abs(v(at)) > 0.2f); // paused where the tone is loud
        engine.pause();
        const auto after = playSized(engine, 2048 / size, size);
        for (int i = 0; i < after.getNumSamples(); ++i)
            CHECK(std::abs(after.getSample(0, i) - v(at + i) * stopWeight(i, outLen)) < 1.0e-6f);
        CHECK(after.getSample(0, outLen) == 0.0f && after.getSample(1, 100) == after.getSample(0, 100));
        const float jump = largestJump(joined(played, after));
        CHECK(jump < smooth);
        if (size == 512)
            std::printf("  play, pause: largest step %.4f (the tone's own %.4f)\n", jump, slope);

        // Played again from where it was: a stream that begins.
        engine.play();
        const auto again = playSized(engine, 1024 / size, size);
        for (int i = 0; i < again.getNumSamples(); ++i)
            CHECK(std::abs(again.getSample(0, i) - v(at + i) * startWeight(i, in)) < 1.0e-6f);
    }

    // Without the fades (as it was): the pause is a step as large as the tone.
    {
        AudioEngine engine;
        engine.setEdgeFades(false);
        engine.prepareToPlay(kBlock, kRate);
        engine.loadWaveform(voice, static_cast<int>(kRate), false);
        engine.seek((from + 0.5) / kRate); // (the half: the engine rounds down)
        engine.play();
        const auto played = playBlocks(engine, 10);
        engine.pause();
        const auto after = playBlocks(engine, 2);
        CHECK(std::abs(played.getSample(0, 0)) > 0.4f);
        CHECK(largestJump(joined(played, after)) > 0.2f);
        for (int i = 0; i < after.getNumSamples(); ++i)
            CHECK(after.getSample(0, i) == 0.0f);
    }

    // Moved while it plays (a click on the ruler): the old place fades out
    // while the new one fades in.
    {
        AudioEngine engine;
        engine.prepareToPlay(kBlock, kRate);
        engine.loadWaveform(voice, static_cast<int>(kRate), false);
        engine.seek((from + 0.5) / kRate); // (the half: the engine rounds down)
        engine.play();
        const auto played = playBlocks(engine, 10);
        const int at = from + played.getNumSamples();
        const int to = static_cast<int>(2.0 * kRate) + 27;
        engine.seek((to + 0.5) / kRate);
        const auto after = playBlocks(engine, 4);
        for (int i = 0; i < after.getNumSamples(); ++i)
            CHECK(std::abs(after.getSample(0, i) -
                           (v(at + i) * stopWeight(i, outLen) + v(to + i) * startWeight(i, in))) < 1.0e-6f);
        CHECK(largestJump(joined(played, after)) < 2.0f * smooth);
    }

    // The accompaniment is in what fades out, as it is in what is heard.
    {
        juce::AudioBuffer<float> backing(2, length);
        for (int i = 0; i < length; ++i)
        {
            backing.setSample(0, i, 0.2f * static_cast<float>(std::sin(2.0 * kPi * 330.0 * i / kRate)));
            backing.setSample(1, i, -backing.getSample(0, i));
        }
        AudioEngine engine;
        engine.prepareToPlay(kBlock, kRate);
        engine.loadWaveform(voice, static_cast<int>(kRate), false);
        engine.setLayer(kBand, backing, static_cast<int>(kRate));
        engine.setLayerAudible(kBand, true);
        engine.setLayerGainDb(kBand, 0.0f);
        engine.seek((from + 0.5) / kRate); // (the half: the engine rounds down)
        engine.play();
        const auto played = playBlocks(engine, 10);
        const int at = from + played.getNumSamples();
        engine.stop();
        const auto after = playBlocks(engine, 3);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < after.getNumSamples(); ++i)
                CHECK(std::abs(after.getSample(ch, i) -
                               (v(at + i) + backing.getSample(ch, at + i)) * stopWeight(i, outLen)) < 1.0e-6f);
    }

    // Paused while it still fades in: it goes out from the level it had got to.
    {
        AudioEngine engine;
        engine.prepareToPlay(64, kRate);
        engine.loadWaveform(voice, static_cast<int>(kRate), false);
        engine.seek((from + 0.5) / kRate); // (the half: the engine rounds down)
        engine.play();
        const auto played = playSized(engine, 2, 64); // 128 of the 384
        engine.pause();
        const auto after = playSized(engine, 12, 64);
        const float level = startWeight(128, in);
        CHECK(level > 0.2f && level < 0.4f);
        for (int i = 0; i < after.getNumSamples(); ++i)
            CHECK(std::abs(after.getSample(0, i) - v(from + 128 + i) * level * stopWeight(i, outLen)) < 1.0e-6f);
        CHECK(largestJump(joined(played, after)) < smooth);
        // Played and paused again while that still goes out: both go out.
        engine.play();
        const auto second = playSized(engine, 1, 64);
        engine.pause();
        const auto rest = playSized(engine, 12, 64);
        CHECK(largestJump(joined(joined(joined(played, after), second), rest)) < smooth);
        CHECK(rest.getSample(0, rest.getNumSamples() - 1) == 0.0f);
    }

    // Paused, played and paused again within the first fade-out: what was
    // still going out of the first goes on under the second.
    {
        AudioEngine engine;
        engine.prepareToPlay(64, kRate);
        engine.loadWaveform(voice, static_cast<int>(kRate), false);
        engine.seek((from + 0.5) / kRate); // (the half: the engine rounds down)
        engine.play();
        const auto played = playSized(engine, 10, 64); // past the fade-in
        const int at = from + played.getNumSamples();
        engine.pause();
        const auto first = playSized(engine, 2, 64); // 128 of its 576
        engine.play();
        const auto second = playSized(engine, 1, 64);
        engine.pause();
        const auto rest = playSized(engine, 12, 64);
        for (int i = 0; i < second.getNumSamples(); ++i)
            CHECK(std::abs(second.getSample(0, i) -
                           (v(at + i) * startWeight(i, in) +
                            v(at + 128 + i) * stopWeight(128 + i, outLen))) < 1.0e-6f);
        const float level = startWeight(64, in);
        for (int i = 0; i < rest.getNumSamples(); ++i)
            CHECK(std::abs(rest.getSample(0, i) -
                           (v(at + 192 + i) * stopWeight(192 + i, outLen) +
                            v(at + 64 + i) * level * stopWeight(i, outLen))) < 1.0e-6f);
        CHECK(std::abs(rest.getSample(0, 0)) > 0.05f); // the first one's tail is in it
        CHECK(largestJump(joined(joined(joined(played, first), second), rest)) < smooth);
    }

    // A stretch played once (the headphones on a note), and the space bar
    // over it, as MainComponent::play does: the stretch fades out, the
    // playback fades in.
    {
        AudioEngine engine;
        engine.prepareToPlay(kBlock, kRate);
        engine.loadWaveform(voice, static_cast<int>(kRate), false);
        const int stretch = static_cast<int>(1.0 * kRate);
        engine.playRangeOnce(1.0, 2.0);
        const auto played = playBlocks(engine, 10); // past its own fade-in
        CHECK(std::abs(played.getSample(0, 3000) - v(stretch + 3000)) < 1.0e-6f);
        const int at = stretch + played.getNumSamples();
        engine.pause();
        engine.seek((from + 0.5) / kRate); // (the half: the engine rounds down)
        engine.play();
        const auto after = playBlocks(engine, 4);
        for (int i = 0; i < after.getNumSamples(); ++i)
            CHECK(std::abs(after.getSample(0, i) -
                           (v(at + i) * stopWeight(i, outLen) + v(from + i) * startWeight(i, in))) < 1.0e-6f);
        CHECK(largestJump(joined(played, after)) < 2.0f * smooth);
        CHECK(engine.isPlaying() && !engine.isPlayingRange());
    }

    // The same stretch, and a note held over it (MainComponent ends the
    // audition, then begins the loop): the stretch fades out under the note.
    {
        const int noteLength = 4800;
        juce::AudioBuffer<float> held(1, noteLength);
        for (int i = 0; i < noteLength; ++i)
            held.setSample(0, i, 0.3f);
        juce::AudioBuffer<float> alone;
        for (const bool overAStretch : {false, true})
        {
            AudioEngine engine;
            engine.prepareToPlay(kBlock, kRate);
            engine.loadWaveform(voice, static_cast<int>(kRate), false);
            int at = 0;
            if (overAStretch)
            {
                const int stretch = static_cast<int>(1.0 * kRate);
                engine.playRangeOnce(1.0, 2.0);
                const auto played = playBlocks(engine, 10);
                at = stretch + played.getNumSamples();
                engine.pause();
            }
            engine.beginAuditionLoop(held, static_cast<int>(kRate), false, 1);
            const auto out = playBlocks(engine, 4);
            if (!overAStretch)
            {
                alone = out;
                continue;
            }
            for (int i = 0; i < out.getNumSamples(); ++i)
                CHECK(std::abs(out.getSample(0, i) -
                               (alone.getSample(0, i) + v(at + i) * stopWeight(i, outLen))) < 1.0e-6f);
        }
    }

    // A stretch that plays to its end is as it was: its own fades, no more.
    {
        juce::AudioBuffer<float> with, without;
        for (const bool fades : {true, false})
        {
            AudioEngine engine;
            engine.setEdgeFades(fades);
            engine.prepareToPlay(kBlock, kRate);
            engine.loadWaveform(voice, static_cast<int>(kRate), false);
            engine.playRangeOnce(1.0, 1.1);
            (fades ? with : without) = playBlocks(engine, 14);
        }
        for (int i = 0; i < with.getNumSamples(); ++i)
            CHECK(with.getSample(0, i) == without.getSample(0, i));
    }

    // A loop that goes round is as it was, after the fade-in at its start.
    {
        juce::AudioBuffer<float> with, without;
        for (const bool fades : {true, false})
        {
            AudioEngine engine;
            engine.setEdgeFades(fades);
            engine.prepareToPlay(kBlock, kRate);
            engine.loadWaveform(voice, static_cast<int>(kRate), false);
            engine.setLoopRange(1.0, 1.1);
            engine.setLoopEnabled(true);
            engine.seek(1.0);
            engine.play();
            (fades ? with : without) = playBlocks(engine, 40); // 4 wraps
        }
        for (int i = 0; i < with.getNumSamples(); ++i)
            CHECK(std::abs(with.getSample(0, i) - without.getSample(0, i) * startWeight(i, in)) < 1.0e-6f);
    }
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    theWrapIsCrossfaded();
    theLayersAreCrossfadedToo();
    noneAndAShortLoop();
    noClickAtTheWrap();
    aStretchPlayedOnce();
    seekingEndsIt();
    aHeldNoteLetGoFadesOut();
    aHeldToneStaysSteady();
    aHeldToneThroughARateChange();
    theStreamsEdges();
    std::printf("AudioEngineLoopTests: all passed\n");
    return 0;
}
