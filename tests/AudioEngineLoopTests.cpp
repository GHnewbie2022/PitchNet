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
    std::printf("AudioEngineLoopTests: all passed\n");
    return 0;
}
