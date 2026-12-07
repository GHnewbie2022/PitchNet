// The standalone's click while the transport plays (Metronome.h,
// AudioEngine::setMetronomeTiming): on the sample of each beat, the bar's
// first beat with the higher sound, through a start in the middle, a loop,
// the start fade and the output limiter (spec audition-and-playback.md 5c).
#include "TestAssert.h"

#include "../Source/Audio/AudioEngine.h"
#include "../Source/Audio/Metronome.h"
#include "../Source/Audio/MetronomeSound.h"

#include <cmath>
#include <cstdio>

namespace
{
constexpr int kBlock = 512;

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

float accent(int i) { return i >= 0 && i < static_cast<int>(metronomesound::kAccent.size()) ? metronomesound::kAccent[static_cast<size_t>(i)] / 32768.0f : 0.0f; }
float beat(int i) { return i >= 0 && i < static_cast<int>(metronomesound::kBeat.size()) ? metronomesound::kBeat[static_cast<size_t>(i)] / 32768.0f : 0.0f; }

// A silent voice of `seconds`, the click on at 0 dB, 120 BPM 4/4 (a beat is
// 24000 samples at 48 kHz). Edge fades on, as in the app.
void setUp(AudioEngine &engine, double rate, double seconds, double bpm = 120.0, int numerator = 4)
{
    engine.prepareToPlay(kBlock, rate);
    juce::AudioBuffer<float> voice(1, static_cast<int>(rate * seconds));
    voice.clear();
    engine.loadWaveform(voice, static_cast<int>(rate), false);
    engine.setMetronomeTiming(bpm, numerator, 4);
    engine.setMetronomeGainDb(0.0f);
    engine.setMetronomeEnabled(true);
}

// What the click should be at `at`, from 0 with no loop (48 kHz, 120 BPM, 4/4).
float expected(int at)
{
    const int k = at / 24000;
    const int into = at - k * 24000;
    // (A click is shorter than a beat.)
    return k % 4 == 0 ? accent(into) : beat(into);
}

// 1. The track alone: beats on their samples, the first of each bar the
// accent, nothing begun before `from` or on or after `until`.
void theTrackCountsBeats()
{
    metronome::Track t;
    t.accent = {1.0f, 0.5f};
    t.beat = {0.25f, 0.125f};
    t.rate = 48000;
    t.beatSamples = 100.0;
    t.beatsPerBar = 3;
    CHECK(t.valueAt(0, 0, 1000) == 1.0f);
    CHECK(t.valueAt(1, 0, 1000) == 0.5f);
    CHECK(t.valueAt(2, 0, 1000) == 0.0f);
    CHECK(t.valueAt(100, 0, 1000) == 0.25f);
    CHECK(t.valueAt(200, 0, 1000) == 0.25f);
    CHECK(t.valueAt(300, 0, 1000) == 1.0f); // the next bar
    CHECK(t.valueAt(301, 301, 1000) == 0.0f); // begun before `from`
    CHECK(t.valueAt(300, 298, 1000) == 1.0f);
    CHECK(t.valueAt(300, 0, 300) == 0.0f);    // on `until`: the next pass's
    CHECK(t.valueAt(-5, -1000, 1000) == 0.0f);
    // The first bar later than the start: nothing before it.
    t.originSamples = 150.0;
    CHECK(t.valueAt(50, -1000, 1000) == 0.0f);
    CHECK(t.valueAt(150, -1000, 1000) == 1.0f);
    CHECK(t.valueAt(250, -1000, 1000) == 0.25f);
    t.originSamples = 0.0;
    // Beats closer than a click is long: the clicks add up.
    t.beatSamples = 1.0;
    t.beatsPerBar = 4;
    CHECK(std::abs(t.valueAt(1, 0, 1000) - (0.25f + 0.5f)) < 1e-7f);
    std::printf("  track: ok\n");
}

// 2. From the start: every click on its sample, the first one with its
// attack (the start fade-in does not touch it).
void fromTheStartOnTheSample()
{
    AudioEngine engine;
    setUp(engine, 48000.0, 3.0);
    engine.seek(0.0);
    engine.play();
    const auto out = playBlocks(engine, 200); // past bar 2 (96000)
    double worst = 0.0;
    for (int i = 0; i < out.getNumSamples(); ++i)
        for (int ch = 0; ch < 2; ++ch)
            worst = std::max(worst, static_cast<double>(std::abs(out.getSample(ch, i) - expected(i))));
    std::printf("  from the start: largest difference %.2e\n", worst);
    CHECK(worst < 1.0e-6);
    CHECK(out.getSample(0, 0) == accent(0));
    CHECK(out.getSample(0, 24000) == beat(0));
    CHECK(out.getSample(0, 96000) == accent(0)); // bar 2
}

// 3. Started in the middle of a click: that one is not heard from half
// way; the next beat's is, whole.
void fromTheMiddle()
{
    AudioEngine engine;
    setUp(engine, 48000.0, 3.0);
    engine.seek(0.03); // 1440 samples into the first click
    engine.play();
    const auto out = playBlocks(engine, 60);
    for (int i = 0; i < 24000 - 1440; ++i)
        CHECK(out.getSample(0, i) == 0.0f);
    double worst = 0.0;
    for (int i = 24000 - 1440; i < out.getNumSamples(); ++i)
        worst = std::max(worst, static_cast<double>(std::abs(out.getSample(0, i) - expected(i + 1440))));
    CHECK(worst < 1.0e-6);
    std::printf("  from the middle: ok\n");
}

// 4. A loop from beat 1 to beat 3: each pass begins with beat 1's click
// whole (not faded in by the wrap's crossfade), beat 3 (on the loop's end)
// is never heard.
void throughALoop()
{
    AudioEngine engine;
    setUp(engine, 48000.0, 3.0);
    engine.setLoopRange(0.5, 1.5);
    engine.setLoopEnabled(true);
    engine.seek(0.5);
    engine.play();
    const auto out = playBlocks(engine, 3 * 48000 / kBlock); // three passes
    double worst = 0.0;
    for (int i = 0; i < out.getNumSamples(); ++i)
    {
        const int into = i % 48000;
        const float wanted = into < 24000 ? beat(into) : beat(into - 24000);
        worst = std::max(worst, static_cast<double>(std::abs(out.getSample(0, i) - wanted)));
    }
    std::printf("  through a loop: largest difference %.2e\n", worst);
    CHECK(worst < 1.0e-6);
    // Begun in the middle of the loop (0.75 s): the first pass from there,
    // every pass after it from the loop's start with beat 1 again.
    AudioEngine late;
    setUp(late, 48000.0, 3.0);
    late.setLoopRange(0.5, 1.5);
    late.setLoopEnabled(true);
    late.seek(0.75);
    late.play();
    const auto lateOut = playBlocks(late, 3 * 48000 / kBlock);
    worst = 0.0;
    for (int i = 0; i < lateOut.getNumSamples(); ++i)
    {
        const int at = i < 36000 ? 36000 + i : 24000 + (i - 36000) % 48000;
        const float wanted = at >= 48000 ? beat(at - 48000) : (i < 36000 ? 0.0f : beat(at - 24000));
        worst = std::max(worst, static_cast<double>(std::abs(lateOut.getSample(0, i) - wanted)));
    }
    std::printf("  begun in the middle of a loop: largest difference %.2e\n", worst);
    CHECK(worst < 1.0e-6);
}

// 5. Off, on a stretch played once: nothing.
void offAndOnceAreSilent()
{
    {
        AudioEngine engine;
        setUp(engine, 48000.0, 2.0);
        engine.setMetronomeEnabled(false);
        engine.seek(0.0);
        engine.play();
        const auto out = playBlocks(engine, 100);
        CHECK(out.getMagnitude(0, out.getNumSamples()) == 0.0f);
    }
    {
        AudioEngine engine;
        setUp(engine, 48000.0, 2.0);
        engine.playRangeOnce(0.0, 1.0);
        const auto out = playBlocks(engine, 100);
        CHECK(out.getMagnitude(0, out.getNumSamples()) == 0.0f);
    }
    std::printf("  off, once: silent\n");
}

// 6. At 44.1 kHz the sounds are converted and the beats fall on that rate's
// samples: beat 1 at 0.5 s = sample 22050.
void atAnotherRate()
{
    AudioEngine engine;
    setUp(engine, 44100.0, 2.0);
    engine.seek(0.4);
    engine.play();
    const auto out = playBlocks(engine, 40);
    const int beatAt = 22050 - 17640;
    float before = 0.0f, after = 0.0f;
    for (int i = 0; i < beatAt - 8; ++i)
        before = std::max(before, std::abs(out.getSample(0, i)));
    for (int i = beatAt; i < beatAt + 400; ++i)
        after = std::max(after, std::abs(out.getSample(0, i)));
    std::printf("  44.1 kHz: before the beat %.2e, after %.3f\n", before, after);
    CHECK(before < 1.0e-3f);
    CHECK(after > 0.1f);
}

// 7. Over a loud voice the click goes through the output limiter: nothing
// over -0.1 dBFS.
void underTheCeiling()
{
    AudioEngine engine;
    engine.prepareToPlay(kBlock, 48000.0);
    juce::AudioBuffer<float> voice(1, 48000 * 2);
    for (int i = 0; i < voice.getNumSamples(); ++i)
        voice.setSample(0, i, 0.98f * static_cast<float>(std::sin(2.0 * 3.14159265358979 * 110.0 * i / 48000.0)));
    engine.loadWaveform(voice, 48000, false);
    engine.setMetronomeTiming(120.0, 4, 4);
    engine.setMetronomeGainDb(0.0f);
    engine.setMetronomeEnabled(true);
    engine.seek(0.0);
    engine.play();
    const auto out = playBlocks(engine, 150);
    const float ceiling = std::pow(10.0f, -0.1f / 20.0f);
    const float peak = out.getMagnitude(0, out.getNumSamples());
    std::printf("  over a loud voice: peak %.4f (ceiling %.4f)\n", peak, ceiling);
    CHECK(peak <= ceiling + 1.0e-6f);
}

// 8. The level: -6 dB is half.
void theLevel()
{
    AudioEngine engine;
    setUp(engine, 48000.0, 2.0);
    engine.setMetronomeGainDb(-6.0f);
    CHECK(std::abs(engine.getMetronomeGainDb() + 6.0f) < 1e-6f);
    engine.seek(0.0);
    engine.play();
    const auto out = playBlocks(engine, 4);
    CHECK(std::abs(out.getSample(0, 0) - accent(0) * std::pow(10.0f, -6.0f / 20.0f)) < 1e-7f);
    engine.setMetronomeGainDb(-100.0f);
    CHECK(engine.getMetronomeGainDb() == metronome::kMinDb);
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    std::printf("MetronomeTests\n");
    theTrackCountsBeats();
    fromTheStartOnTheSample();
    fromTheMiddle();
    throughALoop();
    offAndOnceAreSilent();
    atAnotherRate();
    underTheCeiling();
    theLevel();
    std::printf("MetronomeTests: all passed\n");
    return 0;
}
