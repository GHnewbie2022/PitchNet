// A reference track's audio read for playback (spec section 15, the track
// list): the file whole, at the rate asked for, and the loader that reads
// files one after another off the message thread. With the calls the App
// makes.
#include "../Source/Audio/ReferenceAudio.h"
#include "../Source/Utils/AudioResampler.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;

juce::File scratch()
{
    return juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("PitchNetReferenceAudioTests");
}

juce::AudioBuffer<float> tone(int channels, int samples, double hz, int rate)
{
    juce::AudioBuffer<float> b(channels, samples);
    for (int ch = 0; ch < channels; ++ch)
        for (int i = 0; i < samples; ++i)
            b.setSample(ch, i, static_cast<float>(0.4 / (ch + 1) * std::sin(2 * kPi * hz * i / rate)));
    return b;
}

// 32-bit float, so that what is read is what was written, sample for sample.
juce::File writeWav(const juce::String& name, const juce::AudioBuffer<float>& audio, int rate)
{
    const auto file = scratch().getChildFile(name);
    file.getParentDirectory().createDirectory();
    file.deleteFile();
    juce::WavAudioFormat format;
    std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(
        new juce::FileOutputStream(file), rate, static_cast<unsigned int>(audio.getNumChannels()), 32, {}, 0));
    CHECK(writer != nullptr);
    CHECK(writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()));
    return file;
}

bool same(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, int channels = -1)
{
    if (channels < 0)
        channels = a.getNumChannels();
    if (a.getNumSamples() != b.getNumSamples() || a.getNumChannels() < channels || b.getNumChannels() < channels)
        return false;
    for (int ch = 0; ch < channels; ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            if (a.getSample(ch, i) != b.getSample(ch, i))
                return false;
    return true;
}

// Hands back what has been read until nothing is pending (no message loop here).
void wait(ReferenceAudioLoader& loader)
{
    for (int tries = 0; tries < 4000 && loader.pending() > 0; ++tries)
    {
        juce::Thread::sleep(5);
        loader.deliverFinished();
    }
    CHECK(loader.pending() == 0);
}

// 1. The file as it is, and at another rate.
void theFileWholeAtTheRateAskedFor()
{
    const int rate = 48000;
    const auto stereo = tone(2, rate * 2 + 137, 330.0, rate);
    const auto file = writeWav(juce::String::fromUTF8("伴奏 檔.wav"), stereo, rate);

    // At its own rate: what was written.
    for (const int asked : {0, rate})
    {
        const auto loaded = referenceaudio::read(file, asked);
        CHECK(loaded.ok() && loaded.rate == rate);
        CHECK(loaded.fileRate == rate && loaded.fileChannels == 2 && loaded.fileSamples == stereo.getNumSamples());
        CHECK(same(loaded.audio, stereo));
    }

    // At the device's: as r8brain converts it, and the file's own numbers stay the file's.
    const auto converted = referenceaudio::read(file, 44100);
    const auto wanted = AudioResampler::resample(stereo, rate, 44100);
    CHECK(converted.ok() && converted.rate == 44100);
    CHECK(converted.fileRate == rate && converted.fileSamples == stereo.getNumSamples());
    CHECK(same(converted.audio, wanted));
    CHECK(std::abs(converted.audio.getNumSamples() - static_cast<int>(stereo.getNumSamples() * 44100.0 / rate)) <= 2);

    // toRate by itself: the same conversion; nothing done when the rates agree.
    CHECK(same(referenceaudio::toRate(stereo, rate, 44100), wanted));
    CHECK(same(referenceaudio::toRate(stereo, rate, rate), stereo));
    CHECK(same(referenceaudio::toRate(stereo, 0, 44100), stereo));

    // One channel stays one; of more than two, the first two - and the file is said to have what it has.
    const auto mono = tone(1, rate, 220.0, rate);
    const auto monoLoaded = referenceaudio::read(writeWav("mono.wav", mono, rate), rate);
    CHECK(monoLoaded.ok() && monoLoaded.audio.getNumChannels() == 1 && monoLoaded.fileChannels == 1);
    CHECK(same(monoLoaded.audio, mono));
    const auto three = tone(3, rate, 220.0, rate);
    const auto threeLoaded = referenceaudio::read(writeWav("three.wav", three, rate), rate);
    CHECK(threeLoaded.ok() && threeLoaded.audio.getNumChannels() == 2 && threeLoaded.fileChannels == 3);
    CHECK(same(threeLoaded.audio, three, 2));
}

// 2. What cannot be read.
void whatCannotBeRead()
{
    const auto missing = referenceaudio::read(scratch().getChildFile("not there.wav"), 48000);
    CHECK(!missing.ok() && missing.audio.getNumSamples() == 0 && missing.fileRate == 0);

    const auto text = scratch().getChildFile("notes.wav");
    text.getParentDirectory().createDirectory();
    text.replaceWithText("this is no audio");
    CHECK(!referenceaudio::read(text, 48000).ok());

    CHECK(!referenceaudio::read(scratch(), 48000).ok()); // a folder
    CHECK(!referenceaudio::read(juce::File{}, 48000).ok());
}

// 3. The loader: one after another, in the order asked; the last asked under a key is the one answered.
void oneAfterAnother()
{
    const int rate = 48000;
    const auto a = writeWav("a.wav", tone(2, rate * 1, 300.0, rate), rate);
    const auto b = writeWav("b.wav", tone(1, rate * 2, 400.0, rate), rate);
    const auto c = writeWav("c.wav", tone(2, rate * 3, 500.0, rate), rate);

    std::vector<juce::String> order;
    std::vector<std::shared_ptr<referenceaudio::Loaded>> got;
    const auto note = [&](const juce::String& key)
    {
        return [&order, &got, key](std::shared_ptr<referenceaudio::Loaded> loaded)
        {
            order.push_back(key);
            got.push_back(std::move(loaded));
        };
    };

    {
        ReferenceAudioLoader loader;
        CHECK(loader.pending() == 0);
        loader.request("a", a, 44100, note("a"));
        loader.request("b", b, 44100, note("b"));
        loader.request("c", c, 0, note("c"));
        CHECK(loader.pending() == 3 && loader.isPending("b") && !loader.isPending("z"));
        CHECK(order.empty()); // nothing is handed back from inside request()
        wait(loader);
        CHECK(order.size() == 3 && order[0] == "a" && order[1] == "b" && order[2] == "c");
        CHECK(got[0]->ok() && got[0]->rate == 44100 && got[0]->fileRate == rate && got[0]->fileSamples == rate);
        CHECK(same(got[0]->audio, AudioResampler::resample(tone(2, rate, 300.0, rate), rate, 44100)));
        CHECK(got[1]->ok() && got[1]->audio.getNumChannels() == 1 && got[1]->fileSamples == rate * 2);
        CHECK(got[2]->ok() && got[2]->rate == rate && got[2]->audio.getNumSamples() == rate * 3);
        CHECK(!loader.isPending("a"));

        // Asked again under a key before it is answered: the last alone is answered.
        order.clear();
        got.clear();
        loader.request("x", a, rate, note("x first"));
        loader.request("x", c, rate, note("x second"));
        loader.request("x", b, rate, note("x third"));
        CHECK(loader.pending() == 1);
        wait(loader);
        CHECK(order.size() == 1 && order[0] == "x third");
        CHECK(got[0]->fileSamples == rate * 2);

        // ...and when the first had been read and not yet handed back.
        order.clear();
        got.clear();
        loader.request("y", a, rate, note("y first"));
        for (int tries = 0; tries < 2000 && loader.isPending("y") && order.empty(); ++tries)
            juce::Thread::sleep(5); // read by now, waiting to be handed back
        juce::Thread::sleep(100);
        loader.request("y", c, rate, note("y second"));
        wait(loader);
        CHECK(order.size() == 1 && order[0] == "y second");

        // Cancelled: never answered; the others are.
        order.clear();
        got.clear();
        loader.request("k", a, rate, note("k"));
        loader.request("l", b, rate, note("l"));
        loader.request("m", c, rate, note("m"));
        loader.cancel("l");
        CHECK(!loader.isPending("l") && loader.pending() == 2);
        wait(loader);
        CHECK(order.size() == 2 && order[0] == "k" && order[1] == "m");
        loader.request("n", a, rate, note("n"));
        loader.request("o", b, rate, note("o"));
        loader.cancelAll();
        CHECK(loader.pending() == 0);
        juce::Thread::sleep(300);
        loader.deliverFinished();
        CHECK(order.size() == 2);

        // A file that cannot be read is answered too, as not ok.
        order.clear();
        got.clear();
        loader.request("gone", scratch().getChildFile("not there.wav"), rate, note("gone"));
        wait(loader);
        CHECK(order.size() == 1 && !got[0]->ok());

        // One answered may ask for another.
        order.clear();
        got.clear();
        loader.request("first", a, rate, [&](std::shared_ptr<referenceaudio::Loaded>)
                       {
                           order.push_back("first");
                           loader.request("then", b, rate, note("then"));
                       });
        wait(loader);
        CHECK(order.size() == 2 && order[0] == "first" && order[1] == "then");

        // Gone with requests still waiting: none is answered, and it does not hang.
        order.clear();
        loader.request("p", c, 44100, note("p"));
        loader.request("q", c, 44100, note("q"));
    }
    CHECK(order.empty());
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    scratch().deleteRecursively();
    theFileWholeAtTheRateAskedFor();
    whatCannotBeRead();
    oneAfterAnother();
    scratch().deleteRecursively();
    std::printf("ReferenceAudioTests: all passed\n");
    return 0;
}
