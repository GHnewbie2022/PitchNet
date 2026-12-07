// The wizard's files played together (UI/Wizard/StemPreview.h; the user,
// 2026-11-28: heard on the files page, to be sure they start together):
// files of other rates and channel counts added at their own level, from
// where it is put, to the longest one's end.
#include "../Source/UI/Wizard/StemPreview.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>

namespace
{
juce::File tempFile(const char* name)
{
    return juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("StemPreviewTests").getChildFile(name);
}

/** A file of one level throughout (and another from `from` seconds on):
 *  easy to find again in the sum. */
juce::File writeLevel(const char* name, double rate, int channels, double seconds, float level, double from = -1.0,
                      float then = 0.0f)
{
    auto file = tempFile(name);
    file.getParentDirectory().createDirectory();
    file.deleteFile();
    juce::AudioBuffer<float> audio(channels, static_cast<int>(rate * seconds));
    for (int c = 0; c < channels; ++c)
    {
        juce::FloatVectorOperations::fill(audio.getWritePointer(c), level, audio.getNumSamples());
        if (from >= 0.0)
        {
            const int change = static_cast<int>(rate * from);
            juce::FloatVectorOperations::fill(audio.getWritePointer(c) + change, then, audio.getNumSamples() - change);
        }
    }
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer(
        wav.createWriterFor(new juce::FileOutputStream(file), rate, static_cast<unsigned int>(channels), 24, {}, 0));
    writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples());
    return file;
}

/** The next block's level, both channels: its middle sample (the
 *  resampling's edges aside). */
std::pair<float, float> block(StemPreview& preview, int samples = 512)
{
    juce::AudioBuffer<float> out(2, samples);
    juce::AudioSourceChannelInfo info(&out, 0, samples);
    preview.getNextAudioBlock(info);
    return {out.getSample(0, samples / 2), out.getSample(1, samples / 2)};
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    const auto a = writeLevel("a.wav", 48000.0, 1, 2.0, 0.2f);  // mono, 2 s
    const auto b = writeLevel("b.wav", 44100.0, 2, 3.0, 0.1f, 1.0, 0.05f); // stereo, another rate, 3 s; quieter after 1 s

    StemPreview preview(nullptr); // no device: blocks only when asked
    CHECK(preview.setFiles({a, b}) && preview.fileCount() == 2);
    CHECK(std::abs(preview.length() - 3.0) < 1e-6);
    preview.prepareToPlay(512, 48000.0);

    // Not playing: silence, and it stays where it is.
    auto [left, right] = block(preview);
    CHECK(left == 0.0f && right == 0.0f && preview.position() == 0.0);

    // Playing: both, at their own level, in both channels.
    preview.play();
    for (int i = 0; i < 10; ++i)
        block(preview);
    std::tie(left, right) = block(preview);
    CHECK(std::abs(left - 0.3f) < 0.005f && std::abs(right - 0.3f) < 0.005f);
    CHECK(std::abs(preview.position() - 11 * 512 / 48000.0) < 1e-9);

    // Played on: the other rate's file keeps time - still before its change
    // at 0.95 s, after it by 1.05 s (read at the device's rate, it would have
    // changed at 0.92 s).
    while (preview.position() < 0.94)
        block(preview);
    std::tie(left, right) = block(preview, 256);
    CHECK(std::abs(left - 0.3f) < 0.005f);
    while (preview.position() < 1.05)
        block(preview);
    std::tie(left, right) = block(preview, 256);
    CHECK(std::abs(left - 0.25f) < 0.005f);
    // Put after the shorter one's end: the longer alone.
    preview.seek(2.5);
    block(preview);
    std::tie(left, right) = block(preview);
    CHECK(std::abs(left - 0.05f) < 0.005f && std::abs(right - 0.05f) < 0.005f);
    // To its end: it stops there.
    for (int i = 0; i < 100 && preview.isPlaying(); ++i)
        block(preview);
    CHECK(!preview.isPlaying() && std::abs(preview.position() - 3.0) < 1e-9);
    // ▶ again at the end: from the start.
    preview.play();
    CHECK(preview.isPlaying() && preview.position() == 0.0);

    // The same files again: nothing changes; others: stopped, kept where it
    // was (held to the shorter song).
    preview.seek(1.5);
    CHECK(preview.setFiles({a, b}) && preview.isPlaying());
    CHECK(preview.setFiles({a}) && !preview.isPlaying() && preview.fileCount() == 1);
    CHECK(std::abs(preview.length() - 2.0) < 1e-6 && std::abs(preview.position() - 1.5) < 1e-9);
    preview.play();
    block(preview);
    std::tie(left, right) = block(preview);
    CHECK(std::abs(left - 0.2f) < 0.005f && std::abs(right - 0.2f) < 0.005f); // mono in both channels
    // Held to the song.
    preview.seek(10.0);
    CHECK(std::abs(preview.position() - 2.0) < 1e-9);

    // Moved while it plays (the user, 2026-12-07: a hard cut otherwise): the
    // old place fades out as the new one fades in over 10 ms, equal power;
    // after it, the new place's level exactly (the filter started on the
    // file around it). b is 0.1 to 1 s and 0.05 after, at 44.1 kHz.
    {
        StemPreview moving(nullptr);
        CHECK(moving.setFiles({b}));
        moving.prepareToPlay(512, 48000.0);
        moving.play();
        for (int i = 0; i < 20; ++i)
            block(moving);
        const auto steps = [&](int samples, float& last, float& first, float& end, float& at240) {
            juce::AudioBuffer<float> out(2, samples);
            juce::AudioSourceChannelInfo info(&out, 0, samples);
            moving.getNextAudioBlock(info);
            float worst = std::abs(out.getSample(0, 0) - last);
            for (int i = 1; i < samples; ++i)
                worst = std::max(worst, std::abs(out.getSample(0, i) - out.getSample(0, i - 1)));
            first = out.getSample(0, 0);
            at240 = out.getSample(0, std::min(240, samples - 1));
            end = out.getSample(0, samples - 1);
            last = end;
            return worst;
        };
        float last = 0.1f, first = 0, end = 0, mid = 0;
        moving.seek(2.0);
        float worst = steps(1024, last, first, end, mid);
        std::printf("  moved 0.2 -> 2 s: first %.4f, 5 ms in %.4f, after %.5f, largest step %.5f\n", first, mid,
                    end, worst);
        CHECK(std::abs(first - 0.1f) < 0.001f);
        CHECK(std::abs(mid - 0.106f) < 0.003f); // 0.1 cos + 0.05 sin, halfway
        CHECK(std::abs(end - 0.05f) < 1e-4f);
        CHECK(worst < 0.001f); // a cut would step 0.05
        CHECK(std::abs(moving.position() - (2.0 + 1024 / 48000.0)) < 1e-9);
        // Moved again during a fade: it waits for that one, then fades again.
        moving.seek(0.5);
        worst = steps(100, last, first, end, mid);
        moving.seek(2.5);
        CHECK(std::abs(moving.position() - 2.5) < 1e-9);
        worst = std::max(worst, steps(2000, last, first, end, mid));
        std::printf("  moved twice in one fade: after %.5f, largest step %.5f\n", end, worst);
        CHECK(std::abs(end - 0.05f) < 1e-4f && worst < 0.001f);
        // Not playing: put there at once, no fade.
        moving.stop();
        moving.seek(0.3);
        moving.play();
        juce::AudioBuffer<float> out(2, 64);
        juce::AudioSourceChannelInfo info(&out, 0, 64);
        moving.getNextAudioBlock(info);
        CHECK(std::abs(out.getSample(0, 0) - 0.1f) < 1e-4f);
    }

    // A file that cannot be opened is left out, and said.
    CHECK(!preview.setFiles({a, tempFile("missing.wav")}) && preview.fileCount() == 1);

    std::printf("StemPreviewTests: all passed\n");
    return 0;
}
