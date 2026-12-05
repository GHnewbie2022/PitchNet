// Reference tracks beside the project's audio - the engine's layers - and a
// sound laid over the transport once (spec section 15): what the playback
// engine puts out, block by block, as the App's device callback asks for it.
//
// The first six groups are the accompaniment's, from when the engine held one
// (AudioEngineBackingTests): one layer, played through the same stretches, so
// that what the engine puts out can be compared with what it put out then
// (PITCHNET_ENGINE_DUMP). The rest are for more layers than one.
#include "TestAssert.h"

#include "../Source/Audio/AudioEngine.h"
#include "../Source/Audio/KeyFinder/ScaleTone.h"
#include "../Source/Audio/ReferenceAudio.h"
#include "../Source/Utils/AudioResampler.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace
{
constexpr double kRate = 48000.0;
constexpr double kPi = 3.14159265358979323846;
constexpr int kBlock = 512;
const juce::String kBand = "band"; // the one layer of the first six groups

juce::AudioBuffer<float> tone(int channels, int samples, double hz, double level, double rate = kRate)
{
    juce::AudioBuffer<float> b(channels, samples);
    for (int ch = 0; ch < channels; ++ch)
        for (int i = 0; i < samples; ++i)
            b.setSample(ch, i, static_cast<float>(level * (ch == 0 ? 1.0 : 0.5) *
                                                  std::sin(2 * kPi * hz * i / rate)));
    return b;
}

// Plays `blocks` blocks of 512 and returns what came out, both channels.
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
    // PITCHNET_ENGINE_DUMP=<folder>: every stretch played is written there as
    // raw floats, numbered, so that two builds of the engine can be compared
    // sample for sample.
    if (const char *folder = std::getenv("PITCHNET_ENGINE_DUMP"))
    {
        static int played = 0;
        juce::File file = juce::File(juce::String::fromUTF8(folder))
                              .getChildFile(juce::String::formatted("%03d.f32", played++));
        file.getParentDirectory().createDirectory();
        file.deleteFile();
        juce::FileOutputStream stream(file);
        for (int ch = 0; ch < 2; ++ch)
            stream.write(out.getReadPointer(ch), static_cast<size_t>(out.getNumSamples()) * sizeof(float));
    }
    return out;
}

double largestDifference(const juce::AudioBuffer<float> &out, int channel, int from, int count,
                         const std::function<double(int)> &wanted)
{
    double worst = 0.0;
    for (int i = 0; i < count; ++i)
        worst = std::max(worst, std::abs(static_cast<double>(out.getSample(channel, from + i)) - wanted(i)));
    return worst;
}

float gainOf(float dB) { return juce::Decibels::decibelsToGain(dB); }

// 18. With the accompaniment off, the engine puts out the voice as it did.
void offItChangesNothing()
{
    const int length = static_cast<int>(kRate * 2);
    const auto voice = tone(1, length, 220.0, 0.5);
    const auto backing = tone(2, length, 330.0, 0.4);

    AudioEngine plain;
    plain.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
    plain.prepareToPlay(kBlock, kRate);
    plain.loadWaveform(voice, static_cast<int>(kRate), false);
    plain.seek(0.25);
    plain.play();
    const auto before = playBlocks(plain, 40);

    AudioEngine engine;
    engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
    engine.prepareToPlay(kBlock, kRate);
    engine.loadWaveform(voice, static_cast<int>(kRate), false);
    engine.setLayer(kBand, backing, static_cast<int>(kRate));
    CHECK(engine.hasLayer(kBand) && !engine.isLayerAudible(kBand)); // a new layer is not heard until said to be
    engine.setLayerGainDb(kBand, -3.0f);
    engine.seek(0.25);
    engine.play();
    const auto out = playBlocks(engine, 40);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < out.getNumSamples(); ++i)
            CHECK(out.getSample(ch, i) == before.getSample(ch, i));

    // Taken away again: still the voice alone.
    engine.setLayerAudible(kBand, true);
    engine.removeLayer(kBand);
    CHECK(!engine.hasLayer(kBand) && engine.getNumLayers() == 0);
    engine.seek(0.25);
    const auto cleared = playBlocks(engine, 40);
    for (int i = 0; i < cleared.getNumSamples(); ++i)
        CHECK(cleared.getSample(0, i) == before.getSample(0, i));
}

// 19, 22. On: the voice and the accompaniment, each at its own level, added;
// the voice not heard: the accompaniment alone.
void theTwoAreAdded()
{
    const int length = static_cast<int>(kRate * 2);
    const auto voice = tone(1, length, 220.0, 0.5);
    const auto backing = tone(2, length, 330.0, 0.4);
    AudioEngine engine;
    engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
    engine.prepareToPlay(kBlock, kRate);
    engine.loadWaveform(voice, static_cast<int>(kRate), false);
    engine.setLayer(kBand, backing, static_cast<int>(kRate));
    engine.setLayerAudible(kBand, true);
    engine.setLayerGainDb(kBand, -6.0f);
    engine.setVoiceGainDb(-3.0f);
    CHECK(std::abs(engine.getLayerGainDb(kBand) + 6.0f) < 1.0e-4f);
    CHECK(std::abs(engine.getVoiceGainDb() + 3.0f) < 1.0e-4f);
    const int start = static_cast<int>(0.5 * kRate);
    engine.seek(0.5);
    engine.play();
    auto out = playBlocks(engine, 20);
    for (int ch = 0; ch < 2; ++ch)
    {
        const double worst = largestDifference(out, ch, 0, out.getNumSamples(), [&](int i) {
            return static_cast<double>(gainOf(-3.0f)) * voice.getSample(0, start + i) +
                   static_cast<double>(gainOf(-6.0f)) * backing.getSample(ch, start + i);
        });
        CHECK(worst < 1.0e-6);
    }
    CHECK(std::abs(engine.getPosition() - (0.5 + 20 * kBlock / kRate)) < 1.0e-9);

    // The voice not heard (a key is checked against the accompaniment alone).
    engine.setVoiceAudible(false);
    engine.seek(0.5);
    out = playBlocks(engine, 20);
    for (int ch = 0; ch < 2; ++ch)
        CHECK(largestDifference(out, ch, 0, out.getNumSamples(), [&](int i) {
                  return static_cast<double>(gainOf(-6.0f)) * backing.getSample(ch, start + i);
              }) < 1.0e-6);
    engine.setVoiceAudible(true);

    // The fader at its bottom is silence; a mono accompaniment goes to both sides.
    engine.setLayerGainDb(kBand, -60.0f);
    engine.seek(0.5);
    out = playBlocks(engine, 4);
    CHECK(largestDifference(out, 1, 0, out.getNumSamples(), [&](int i) {
              return static_cast<double>(gainOf(-3.0f)) * voice.getSample(0, start + i);
          }) < 1.0e-6);
    engine.setLayerGainDb(kBand, 0.0f);
    engine.setVoiceGainDb(0.0f);
    const auto mono = tone(1, length, 330.0, 0.4);
    engine.setLayer(kBand, mono, static_cast<int>(kRate)); // given again: its level and being heard stay
    engine.seek(0.5);
    out = playBlocks(engine, 4);
    for (int ch = 0; ch < 2; ++ch)
        CHECK(largestDifference(out, ch, 0, out.getNumSamples(), [&](int i) {
                  return static_cast<double>(voice.getSample(0, start + i)) + mono.getSample(0, start + i);
              }) < 1.0e-6);
}

// 20. A seek and a loop: the accompaniment is where the voice is.
void itFollowsTheTransport()
{
    const int length = static_cast<int>(kRate * 3);
    // Each is its own position: the sample at i is i / length.
    juce::AudioBuffer<float> voice(1, length), backing(1, length);
    for (int i = 0; i < length; ++i)
    {
        voice.setSample(0, i, static_cast<float>(i) / length);
        backing.setSample(0, i, -static_cast<float>(i) / length);
    }
    AudioEngine engine;
    engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
    engine.prepareToPlay(kBlock, kRate);
    engine.loadWaveform(voice, static_cast<int>(kRate), false);
    engine.setLayer(kBand, backing, static_cast<int>(kRate));
    engine.setLayerAudible(kBand, true);
    engine.setLayerGainDb(kBand, 0.0f);

    engine.seek(1.75);
    engine.play();
    auto out = playBlocks(engine, 8);
    for (int i = 0; i < out.getNumSamples(); ++i)
        CHECK(std::abs(out.getSample(0, i)) < 1.0e-6f); // they cancel wherever they are together

    // A loop of 0.3 s, shorter than what is played: through several wraps,
    // and in the middle of a block.
    engine.setLoopRange(1.0, 1.3);
    engine.setLoopEnabled(true);
    engine.seek(1.0);
    out = playBlocks(engine, 80); // 0.85 s
    for (int i = 0; i < out.getNumSamples(); ++i)
        CHECK(std::abs(out.getSample(0, i)) < 1.0e-6f);
    // ...and with the voice not heard, the accompaniment alone walks the loop
    // (the walk itself, so with the hard wrap; the crossfade at the wrap is
    // AudioEngineLoopTests').
    engine.setLoopCrossfadeSamplesForTests(0);
    engine.setVoiceAudible(false);
    engine.seek(1.0);
    out = playBlocks(engine, 80);
    const int loopStart = static_cast<int>(1.0 * kRate), loopLength = static_cast<int>(0.3 * kRate);
    for (int i = 0; i < out.getNumSamples(); ++i)
        CHECK(std::abs(out.getSample(0, i) - backing.getSample(0, loopStart + i % loopLength)) < 1.0e-6f);
}

// 21. Shorter than the voice: the voice alone from where it ends, and the
// transport goes on to the voice's end.
void shorterThanTheVoice()
{
    const int length = static_cast<int>(kRate * 2);
    const int shorter = static_cast<int>(kRate * 1.2) + 137;
    const auto voice = tone(1, length, 220.0, 0.5);
    const auto backing = tone(2, shorter, 330.0, 0.4);
    AudioEngine engine;
    engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
    engine.prepareToPlay(kBlock, kRate);
    engine.loadWaveform(voice, static_cast<int>(kRate), false);
    engine.setLayer(kBand, backing, static_cast<int>(kRate));
    engine.setLayerAudible(kBand, true);
    engine.setLayerGainDb(kBand, 0.0f);
    engine.seek(1.0);
    engine.play();
    const int start = static_cast<int>(kRate);
    const auto out = playBlocks(engine, 60); // to 1.64 s
    CHECK(largestDifference(out, 0, 0, out.getNumSamples(), [&](int i) {
              const int at = start + i;
              return static_cast<double>(voice.getSample(0, at)) +
                     (at < shorter ? backing.getSample(0, at) : 0.0f);
          }) < 1.0e-6);
    CHECK(std::abs(engine.getDuration() - 2.0) < 1.0e-9);
    // Longer than the voice: the transport still ends with the voice.
    engine.setLayer(kBand, tone(2, length * 2, 330.0, 0.4), static_cast<int>(kRate));
    engine.seek(1.9);
    playBlocks(engine, 20);
    CHECK(!engine.isPlaying());
}

// 23. A sound laid over once: from its start to its end whatever the
// transport does, no playhead moved, gone when it has played.
void aSoundLaidOverOnce()
{
    const int length = static_cast<int>(kRate * 6);
    const auto voice = tone(1, length, 220.0, 0.25);
    const auto scale = keyfinder::scaleTone(60, 0.0, kRate);
    AudioEngine engine;
    engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
    engine.prepareToPlay(kBlock, kRate);
    engine.loadWaveform(voice, static_cast<int>(kRate), false);
    engine.setVoiceAudible(false);
    engine.seek(2.0);
    engine.play();
    playBlocks(engine, 3);
    const double before = engine.getPosition();
    engine.playOverlay(scale, static_cast<int>(kRate));
    engine.setOverlayGainDb(0.0f);
    CHECK(engine.isOverlayPlaying());
    CHECK(engine.getPosition() == before); // no playhead moved
    const int blocks = scale.getNumSamples() / kBlock + 2;
    const auto out = playBlocks(engine, blocks);
    CHECK(!engine.isOverlayPlaying());
    // The scale itself, then nothing; the transport went on at its own pace.
    CHECK(largestDifference(out, 0, 0, out.getNumSamples(), [&](int i) {
              return i < scale.getNumSamples() ? static_cast<double>(scale.getSample(0, i)) : 0.0;
          }) < 1.0e-6);
    CHECK(largestDifference(out, 1, 0, out.getNumSamples(), [&](int i) {
              return i < scale.getNumSamples() ? static_cast<double>(scale.getSample(0, i)) : 0.0;
          }) < 1.0e-6);
    CHECK(std::abs(engine.getPosition() - (before + blocks * kBlock / kRate)) < 1.0e-9);
    // No step where it starts or ends, nor between its notes: from one
    // sample to the next never more than a sine at its top frequency moves.
    const double largestStep = keyfinder::kScalePeak * 2.0 * kPi * 523.3 / kRate * 1.05;
    for (int i = 1; i < out.getNumSamples(); ++i)
        CHECK(std::abs(out.getSample(0, i) - out.getSample(0, i - 1)) <= largestStep);

    // Its own level; over a loop it is not started again; a seek leaves it be.
    engine.setOverlayGainDb(-6.0f);
    engine.setLoopRange(2.0, 2.2);
    engine.setLoopEnabled(true);
    engine.seek(2.0);
    engine.playOverlay(scale, static_cast<int>(kRate));
    auto looped = playBlocks(engine, 30); // 0.32 s: one wrap of the loop
    engine.seek(2.05);
    const auto more = playBlocks(engine, 10);
    CHECK(largestDifference(looped, 0, 0, looped.getNumSamples(), [&](int i) {
              return static_cast<double>(gainOf(-6.0f)) * scale.getSample(0, i);
          }) < 1.0e-6);
    CHECK(largestDifference(more, 0, 0, more.getNumSamples(), [&](int i) {
              return static_cast<double>(gainOf(-6.0f)) * scale.getSample(0, looped.getNumSamples() + i);
          }) < 1.0e-6);

    // Stopped with the transport, and not carried over a pause.
    CHECK(engine.isOverlayPlaying());
    engine.pause();
    CHECK(!engine.isOverlayPlaying());
    engine.play();
    const auto after = playBlocks(engine, 4);
    for (int i = 0; i < after.getNumSamples(); ++i)
        CHECK(after.getSample(0, i) == 0.0f);
    engine.playOverlay(scale, static_cast<int>(kRate));
    engine.stop();
    CHECK(!engine.isOverlayPlaying());
    engine.playOverlay(scale, static_cast<int>(kRate));
    engine.stopOverlay();
    CHECK(!engine.isOverlayPlaying());
}

// 24. The device changes rate: the voice is converted to it, the engine says
// so, and the layer given again at the new rate is at the same place in
// seconds. Until it is given again it is held and not heard.
void theDeviceChangesRate()
{
    // Two clicks a second apart in each, at the same times.
    const int rate = 48000;
    const int length = rate * 3;
    juce::AudioBuffer<float> voice(1, length), backing(1, length);
    voice.clear();
    backing.clear();
    for (const double at : {1.0, 2.0})
        for (int i = 0; i < 480; ++i)
        {
            const float pulse = static_cast<float>(std::sin(kPi * i / 480.0));
            voice.setSample(0, static_cast<int>(at * rate) + i, pulse * 0.5f);
            backing.setSample(0, static_cast<int>(at * rate) + i, pulse * -0.5f);
        }
    AudioEngine engine;
    engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
    engine.prepareToPlay(kBlock, rate);
    engine.loadWaveform(voice, rate, false);
    engine.setLayer(kBand, backing, rate);
    engine.setLayerAudible(kBand, true);
    engine.setLayerGainDb(kBand, 0.0f);
    engine.seek(0.9);
    int told = 0, toldTimes = 0;
    engine.onDeviceRateChanged = [&](int newRate)
    {
        told = newRate;
        ++toldTimes;
    };

    engine.prepareToPlay(kBlock, 44100.0); // the device now runs at 44.1 kHz
    engine.convertForDeviceRate();
    CHECK(told == 44100 && toldTimes == 1 && engine.getDeviceRate() == 44100);
    CHECK(engine.hasLayer(kBand) && engine.getLayerRate(kBand) == rate); // held as it was given
    // Its owner gives it again, converted as the App converts it (ReferenceAudio.h).
    engine.setLayer(kBand, referenceaudio::toRate(backing, rate, 44100), 44100);
    CHECK(engine.isLayerAudible(kBand) && engine.getLayerRate(kBand) == 44100);
    CHECK(std::abs(engine.getDuration() - 3.0) < 1.0e-3);
    CHECK(std::abs(engine.getPosition() - 0.9) < 1.0e-3);
    engine.play();
    auto out = playBlocks(engine, 120); // 0.9 s to 2.29 s at 44.1 kHz
    // Converted alike, they still cancel: neither click is left.
    CHECK(out.getMagnitude(0, 0, out.getNumSamples()) < 1.0e-4f);
    // The accompaniment alone has its clicks at 1 s and 2 s.
    engine.setVoiceAudible(false);
    engine.seek(0.9);
    out = playBlocks(engine, 120);
    int peakAt = 0;
    for (int i = 0; i < out.getNumSamples(); ++i)
        if (std::abs(out.getSample(0, i)) > std::abs(out.getSample(0, peakAt)))
            peakAt = i;
    const double peakSeconds = 0.9 + peakAt / 44100.0;
    const double nearest = std::abs(peakSeconds - 1.005) < std::abs(peakSeconds - 2.005) ? 1.005 : 2.005;
    CHECK(std::abs(peakSeconds - nearest) < 0.002);
    CHECK(out.getMagnitude(0, 0, out.getNumSamples()) > 0.45f);
    std::printf("  at 44.1 kHz: a click of the accompaniment at %.4f s\n", peakSeconds);

    // Back to 48 kHz, and the layer not given again: held at 44.1 kHz, not heard.
    engine.prepareToPlay(kBlock, 48000.0);
    engine.convertForDeviceRate();
    CHECK(told == 48000 && toldTimes == 2);
    engine.seek(0.9);
    out = playBlocks(engine, 120);
    CHECK(out.getMagnitude(0, 0, out.getNumSamples()) == 0.0f);
    engine.setVoiceAudible(true);
    engine.seek(0.9);
    out = playBlocks(engine, 120); // the voice has its clicks: it was converted
    CHECK(out.getMagnitude(0, 0, out.getNumSamples()) > 0.45f);
}

// 30. Several layers: each at its own level, added; one not heard; a mono one
// on both sides; an id's own level and being heard, whatever the others are.
// 6b. Between a device rate change and the conversion (convertForDeviceRate,
// on the message thread) nothing is heard and the transport waits where it
// is - no stand-in conversion (the user, 2026-12-05: no Lagrange). Then the
// voice plays converted with r8brain from where it was.
void beforeTheConversionNothingIsHeard()
{
    const int length = 48000 * 3;
    juce::AudioBuffer<float> voice(1, length);
    for (int i = 0; i < length; ++i)
        voice.setSample(0, i, static_cast<float>(0.5 * std::sin(2 * kPi * 330.0 * i / 48000.0)));
    AudioEngine engine;
    engine.setEdgeFades(false); // compared sample for sample
    engine.prepareToPlay(kBlock, 48000.0);
    engine.loadWaveform(voice, 48000, false);
    engine.play();
    auto out = playBlocks(engine, 20);
    CHECK(out.getMagnitude(0, 0, out.getNumSamples()) > 0.45f);
    const double before = engine.getPosition();

    engine.prepareToPlay(kBlock, 44100.0); // not converted yet
    out = playBlocks(engine, 10);
    CHECK(out.getMagnitude(0, 0, out.getNumSamples()) == 0.0f);
    CHECK(std::abs(engine.getPosition() - before) < 1.0e-9);

    engine.convertForDeviceRate();
    const auto converted = AudioResampler::resample(voice, 48000, 44100);
    const int from = static_cast<int>(std::llround(engine.getPosition() * 44100.0));
    CHECK(std::abs(engine.getPosition() - before) < 1.0e-4);
    out = playBlocks(engine, 20);
    const double worst = largestDifference(out, 0, 0, out.getNumSamples(),
                                           [&](int i) { return converted.getSample(0, from + i); });
    std::printf("  6b. before the conversion: silent, waiting; then r8brain's, largest difference %.2e\n", worst);
    CHECK(worst < 1.0e-6);
}

void severalLayers()
{
    const int length = static_cast<int>(kRate * 2);
    const auto voice = tone(1, length, 220.0, 0.3);
    const auto band = tone(2, length, 330.0, 0.2);
    const auto guide = tone(1, length, 440.0, 0.2);
    const auto demo = tone(2, length, 550.0, 0.2);
    AudioEngine engine;
    engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
    engine.prepareToPlay(kBlock, kRate);
    engine.loadWaveform(voice, static_cast<int>(kRate), false);
    engine.setLayer("band", band, static_cast<int>(kRate));
    engine.setLayer("guide", guide, static_cast<int>(kRate));
    engine.setLayer("demo", demo, static_cast<int>(kRate));
    CHECK(engine.getNumLayers() == 3);
    // New: at 0 dB, and not heard.
    CHECK(engine.getLayerGainDb("guide") == 0.0f && !engine.isLayerAudible("guide"));
    engine.setLayerAudible("band", true);
    engine.setLayerGainDb("band", -6.0f);
    engine.setLayerAudible("guide", true);
    engine.setLayerGainDb("guide", -12.0f);
    engine.setLayerGainDb("demo", 3.0f); // not heard: its level waits
    CHECK(std::abs(engine.getLayerGainDb("demo") - 3.0f) < 1.0e-4f && !engine.isLayerAudible("demo"));
    // An id there is not: nothing happens, and it reads as silent.
    engine.setLayerGainDb("nobody", 6.0f);
    engine.setLayerAudible("nobody", true);
    engine.removeLayer("nobody");
    CHECK(!engine.hasLayer("nobody") && !engine.isLayerAudible("nobody") &&
          engine.getLayerGainDb("nobody") == -60.0f && engine.getLayerRate("nobody") == 0);
    CHECK(engine.getNumLayers() == 3);

    const int start = static_cast<int>(0.5 * kRate);
    const auto wanted = [&](int ch, int at, bool withDemo)
    {
        double sum = voice.getSample(0, at);
        sum += static_cast<double>(gainOf(-6.0f)) * band.getSample(ch, at);
        sum += static_cast<double>(gainOf(-12.0f)) * guide.getSample(0, at);
        if (withDemo)
            sum += static_cast<double>(gainOf(3.0f)) * demo.getSample(ch, at);
        return sum;
    };
    engine.seek(0.5);
    engine.play();
    auto out = playBlocks(engine, 20);
    for (int ch = 0; ch < 2; ++ch)
        CHECK(largestDifference(out, ch, 0, out.getNumSamples(),
                                [&](int i) { return wanted(ch, start + i, false); }) < 1.0e-6);

    // The third heard too, from the block it is said in: the others go on.
    engine.setLayerAudible("demo", true);
    const int second = start + out.getNumSamples();
    out = playBlocks(engine, 20);
    for (int ch = 0; ch < 2; ++ch)
        CHECK(largestDifference(out, ch, 0, out.getNumSamples(),
                                [&](int i) { return wanted(ch, second + i, true); }) < 1.0e-6);

    // One taken away while playing: the rest as they were, at the places they had got to.
    engine.removeLayer("guide");
    CHECK(engine.getNumLayers() == 2 && !engine.hasLayer("guide"));
    const int third = second + out.getNumSamples();
    out = playBlocks(engine, 20);
    for (int ch = 0; ch < 2; ++ch)
        CHECK(largestDifference(out, ch, 0, out.getNumSamples(), [&](int i) {
                  const int at = third + i;
                  return static_cast<double>(voice.getSample(0, at)) +
                         static_cast<double>(gainOf(-6.0f)) * band.getSample(ch, at) +
                         static_cast<double>(gainOf(3.0f)) * demo.getSample(ch, at);
              }) < 1.0e-6);

    // One given again under its id while playing: the new audio at its old
    // level, heard as it was; the other layer untouched.
    const auto band2 = tone(1, length, 660.0, 0.2);
    engine.setLayer("band", band2, static_cast<int>(kRate));
    CHECK(engine.getNumLayers() == 2 && engine.isLayerAudible("band"));
    CHECK(std::abs(engine.getLayerGainDb("band") + 6.0f) < 1.0e-4f);
    const int fourth = third + out.getNumSamples();
    out = playBlocks(engine, 20);
    for (int ch = 0; ch < 2; ++ch)
        CHECK(largestDifference(out, ch, 0, out.getNumSamples(), [&](int i) {
                  const int at = fourth + i;
                  return static_cast<double>(voice.getSample(0, at)) +
                         static_cast<double>(gainOf(-6.0f)) * band2.getSample(0, at) +
                         static_cast<double>(gainOf(3.0f)) * demo.getSample(ch, at);
              }) < 1.0e-6);

    // Nothing left: the voice alone, as an engine that never had a layer.
    engine.clearLayers();
    CHECK(engine.getNumLayers() == 0);
    AudioEngine plain;
    plain.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
    plain.prepareToPlay(kBlock, kRate);
    plain.loadWaveform(voice, static_cast<int>(kRate), false);
    plain.seek(0.5);
    plain.play();
    engine.seek(0.5);
    const auto alone = playBlocks(plain, 20);
    out = playBlocks(engine, 20);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < out.getNumSamples(); ++i)
            CHECK(out.getSample(ch, i) == alone.getSample(ch, i));

    // An empty buffer under an id takes the layer away.
    engine.setLayer("band", band, static_cast<int>(kRate));
    engine.setLayer("band", juce::AudioBuffer<float>(), static_cast<int>(kRate));
    CHECK(!engine.hasLayer("band"));
}

// 31. A seek and a loop with more layers than one: each is where the voice
// is; one shorter than the loop's end is silent from where it ends.
void everyLayerFollowsTheTransport()
{
    const int length = static_cast<int>(kRate * 3);
    const int shorter = static_cast<int>(kRate * 1.2) + 211; // ends inside the loop below
    juce::AudioBuffer<float> voice(1, length), half(1, length), otherHalf(2, length), shortOne(1, shorter);
    for (int i = 0; i < length; ++i)
    {
        const float place = static_cast<float>(i) / length;
        voice.setSample(0, i, place);
        half.setSample(0, i, -0.5f * place);
        otherHalf.setSample(0, i, -0.5f * place);
        otherHalf.setSample(1, i, -0.5f * place);
    }
    for (int i = 0; i < shorter; ++i)
        shortOne.setSample(0, i, 0.25f);
    AudioEngine engine;
    engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
    engine.prepareToPlay(kBlock, kRate);
    engine.loadWaveform(voice, static_cast<int>(kRate), false);
    for (const auto *id : {"half", "otherHalf"})
    {
        engine.setLayer(id, juce::String(id) == "half" ? half : otherHalf, static_cast<int>(kRate));
        engine.setLayerAudible(id, true);
    }
    engine.seek(1.75);
    engine.play();
    auto out = playBlocks(engine, 8);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < out.getNumSamples(); ++i)
            CHECK(std::abs(out.getSample(ch, i)) < 1.0e-6f); // the three cancel wherever they are together

    // A loop of 0.3 s, through several wraps and in the middle of a block.
    engine.setLoopRange(1.0, 1.3);
    engine.setLoopEnabled(true);
    engine.seek(1.0);
    out = playBlocks(engine, 80);
    for (int i = 0; i < out.getNumSamples(); ++i)
        CHECK(std::abs(out.getSample(0, i)) < 1.0e-6f);

    // The short one beside them: there to its end, then not, each time round
    // (the walk itself, so with the hard wrap; the crossfade at the wrap is
    // AudioEngineLoopTests').
    engine.setLoopCrossfadeSamplesForTests(0);
    engine.setLayer("short", shortOne, static_cast<int>(kRate));
    engine.setLayerAudible("short", true);
    engine.seek(1.0);
    out = playBlocks(engine, 80);
    const int loopStart = static_cast<int>(1.0 * kRate), loopLength = static_cast<int>(0.3 * kRate);
    for (int i = 0; i < out.getNumSamples(); ++i)
    {
        const int at = loopStart + i % loopLength;
        CHECK(std::abs(out.getSample(0, i) - (at < shorter ? 0.25f : 0.0f)) < 1.0e-6f);
    }
}

// 32. A layer at another rate than the device's is held and not heard.
void aLayerAtAnotherRate()
{
    const int length = static_cast<int>(kRate * 1);
    const auto voice = tone(1, length, 220.0, 0.3);
    AudioEngine engine;
    engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
    engine.prepareToPlay(kBlock, kRate);
    CHECK(engine.getDeviceRate() == static_cast<int>(kRate));
    engine.loadWaveform(voice, static_cast<int>(kRate), false);
    engine.setLayer("old", tone(2, 44100, 330.0, 0.4, 44100.0), 44100);
    engine.setLayerAudible("old", true);
    CHECK(engine.hasLayer("old") && engine.getLayerRate("old") == 44100);
    engine.setVoiceAudible(false);
    engine.play();
    const auto out = playBlocks(engine, 20);
    CHECK(out.getMagnitude(0, 0, out.getNumSamples()) == 0.0f);
    CHECK(out.getMagnitude(1, 0, out.getNumSamples()) == 0.0f);
}

// How long a block takes with eight layers beside the voice (printed, not
// checked: the number is the machine's).
void theCostOfEightLayers()
{
    const int length = static_cast<int>(kRate * 60);
    const auto voice = tone(1, length, 220.0, 0.1);
    const auto measure = [&](int layerCount)
    {
        AudioEngine engine;
        engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
        engine.prepareToPlay(kBlock, kRate);
        engine.loadWaveform(voice, static_cast<int>(kRate), false);
        for (int k = 0; k < layerCount; ++k)
        {
            const auto id = "layer" + juce::String(k);
            engine.setLayer(id, tone(2, length, 300.0 + 20.0 * k, 0.05), static_cast<int>(kRate));
            engine.setLayerAudible(id, true);
            engine.setLayerGainDb(id, -6.0f);
        }
        engine.play();
        juce::AudioBuffer<float> block(2, kBlock);
        const int blocks = 4000; // 42.7 s of audio
        const auto began = juce::Time::getHighResolutionTicks();
        for (int k = 0; k < blocks; ++k)
        {
            juce::AudioSourceChannelInfo info(&block, 0, kBlock);
            engine.getNextAudioBlock(info);
        }
        const double seconds = juce::Time::highResolutionTicksToSeconds(juce::Time::getHighResolutionTicks() - began);
        return seconds / blocks * 1.0e6; // microseconds a block
    };
    const double none = measure(0), eight = measure(8);
    std::printf("  a block of %d at %.0f Hz lasts %.0f us; it takes %.2f us with no layer, %.2f us with 8 stereo layers\n",
                kBlock, kRate, kBlock / kRate * 1.0e6, none, eight);
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    offItChangesNothing();
    theTwoAreAdded();
    itFollowsTheTransport();
    shorterThanTheVoice();
    aSoundLaidOverOnce();
    theDeviceChangesRate();
    beforeTheConversionNothingIsHeard();
    severalLayers();
    everyLayerFollowsTheTransport();
    aLayerAtAnotherRate();
    theCostOfEightLayers();
    std::printf("AudioEngineLayerTests: all passed\n");
    return 0;
}
