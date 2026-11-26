// What an export writes, by the track asked for (spec section 15, the track
// list): the voice as it always was, one reference track, or all of them as
// they are heard - with the call the App's export makes
// (ExportHelper::buildExportAudio), the dialog's own list and button, and
// the playback engine to say what "as they are heard" is.
#include "../Source/UI/Main/ExportHelper.h"
#include "../Source/UI/Main/SessionMixer.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
using ExportHelper::ExportReference;
using ExportHelper::ExportSettings;
using ExportHelper::ExportTrack;
constexpr double kPi = 3.14159265358979323846;

juce::File scratch()
{
    return juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("PitchNetExportTests");
}

juce::AudioBuffer<float> tone(int channels, int samples, double hz, double level, int rate)
{
    juce::AudioBuffer<float> b(channels, samples);
    for (int ch = 0; ch < channels; ++ch)
        for (int i = 0; i < samples; ++i)
            b.setSample(ch, i, static_cast<float>(level * (ch == 0 ? 1.0 : 0.5) * std::sin(2 * kPi * hz * i / rate)));
    return b;
}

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

float gainOf(float dB) { return juce::Decibels::decibelsToGain(dB); }

bool same(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, float within = 0.0f)
{
    if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples())
        return false;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            if (std::abs(a.getSample(ch, i) - b.getSample(ch, i)) > within)
                return false;
    return true;
}

// A voice at 44.1 kHz and two reference tracks: a stereo one at 48 kHz, a longer mono one at 44.1 kHz.
struct Song
{
    const int voiceRate = 44100;
    juce::AudioBuffer<float> voice = tone(1, 44100, 220.0, 0.5, 44100);
    juce::AudioBuffer<float> bandAudio = tone(2, 48000, 330.0, 0.4, 48000);
    juce::AudioBuffer<float> demoAudio = tone(1, 66150, 440.0, 0.3, 44100);
    std::vector<ExportReference> references;

    Song()
    {
        references.push_back({"band", "Band", writeWav("band.wav", bandAudio, 48000), -6.0f, true});
        references.push_back({"demo", juce::String::fromUTF8("原唱 demo"), writeWav("demo.wav", demoAudio, 44100),
                              -12.0f, true});
    }
};

ExportSettings asking(ExportTrack track, const juce::String& id = {}, int rate = 48000, int channels = 2)
{
    ExportSettings settings;
    settings.track = track;
    settings.trackId = id;
    settings.sampleRate = rate;
    settings.channels = channels;
    return settings;
}

// 1. The voice alone is the export it always was: the channels, then the
// rate - whatever the faders, mutes and reference tracks are.
void theVoiceAlone()
{
    Song song;
    for (const int channels : {1, 2})
        for (const int rate : {44100, 48000})
        {
            const auto wanted = ExportHelper::resampleAudio(ExportHelper::convertChannels(song.voice, channels),
                                                            song.voiceRate, rate);
            auto built = ExportHelper::buildExportAudio(asking(ExportTrack::voice, {}, rate, channels), song.voice,
                                                        song.voiceRate, -12.0f, false, song.references);
            CHECK(built.error.isEmpty() && built.mixPeak == 0.0f && same(built.audio, wanted));
            // With no reference tracks, and with one whose file is gone: the same.
            built = ExportHelper::buildExportAudio(asking(ExportTrack::voice, {}, rate, channels), song.voice,
                                                   song.voiceRate, 0.0f, true, {});
            CHECK(built.error.isEmpty() && same(built.audio, wanted));
            auto gone = song.references;
            gone[0].file = scratch().getChildFile("not there.wav");
            built = ExportHelper::buildExportAudio(asking(ExportTrack::voice, {}, rate, channels), song.voice,
                                                   song.voiceRate, 0.0f, true, gone);
            CHECK(built.error.isEmpty() && same(built.audio, wanted));
        }
}

// 2. One reference track: its file as it is, the same way - no fader on it, muted or not.
void oneReferenceTrack()
{
    Song song;
    song.references[0].heard = false;
    song.references[0].gainDb = -30.0f;
    // At its own rate and channels: what the file holds.
    auto built = ExportHelper::buildExportAudio(asking(ExportTrack::reference, "band"), {}, 0, 0.0f, true,
                                                song.references);
    CHECK(built.error.isEmpty() && same(built.audio, song.bandAudio, 1.0e-6f));
    // To one channel: the two averaged. The other track, by its id, at another rate.
    built = ExportHelper::buildExportAudio(asking(ExportTrack::reference, "band", 48000, 1), {}, 0, 0.0f, true,
                                           song.references);
    CHECK(built.error.isEmpty() && same(built.audio, ExportHelper::convertChannels(song.bandAudio, 1), 1.0e-6f));
    built = ExportHelper::buildExportAudio(asking(ExportTrack::reference, "demo"), song.voice, song.voiceRate, 0.0f,
                                           true, song.references);
    const auto wanted = ExportHelper::resampleAudio(ExportHelper::convertChannels(song.demoAudio, 2), 44100, 48000);
    CHECK(built.error.isEmpty() && same(built.audio, wanted, 1.0e-6f));

    // A track that is not there, or whose file is not: said, nothing written.
    built = ExportHelper::buildExportAudio(asking(ExportTrack::reference, "nobody"), {}, 0, 0.0f, true,
                                           song.references);
    CHECK(built.error.isNotEmpty() && built.audio.getNumSamples() == 0);
    song.references[1].file = scratch().getChildFile("not there.wav");
    built = ExportHelper::buildExportAudio(asking(ExportTrack::reference, "demo"), {}, 0, 0.0f, true, song.references);
    CHECK(built.error.isNotEmpty() && built.error.contains("not there.wav") && built.audio.getNumSamples() == 0);
}

// 3. The whole: every track that is heard, each at its fader; as long as the longest.
void theWhole()
{
    Song song;
    const auto ask = asking(ExportTrack::mix, {}, 44100, 1);
    const auto band = ExportHelper::resampleAudio(ExportHelper::convertChannels(song.bandAudio, 1), 48000, 44100);
    const float gv = gainOf(-3.0f), gb = gainOf(-6.0f), gd = gainOf(-12.0f);
    const auto sum = [&](bool voice, bool withBand, bool demo)
    {
        juce::AudioBuffer<float> wanted(1, 0);
        const int length = std::max({voice ? 44100 : 0, withBand ? band.getNumSamples() : 0, demo ? 66150 : 0});
        wanted.setSize(1, length);
        wanted.clear();
        if (voice)
            wanted.addFrom(0, 0, song.voice, 0, 0, 44100, gv);
        if (withBand)
            wanted.addFrom(0, 0, band, 0, 0, band.getNumSamples(), gb);
        if (demo)
            wanted.addFrom(0, 0, song.demoAudio, 0, 0, 66150, gd);
        return wanted;
    };

    // All three.
    auto built = ExportHelper::buildExportAudio(ask, song.voice, song.voiceRate, -3.0f, true, song.references);
    CHECK(built.error.isEmpty() && built.audio.getNumSamples() == 66150);
    CHECK(same(built.audio, sum(true, true, true), 1.0e-6f));
    CHECK(std::abs(built.mixPeak - built.audio.getMagnitude(0, 66150)) < 1.0e-6f && built.mixPeak > 0.2f);

    // A muted track is not in it - and its file is not even read.
    auto muted = song.references;
    muted[1].heard = false;
    muted[1].file = scratch().getChildFile("not there.wav");
    built = ExportHelper::buildExportAudio(ask, song.voice, song.voiceRate, -3.0f, true, muted);
    CHECK(built.error.isEmpty() && same(built.audio, sum(true, true, false), 1.0e-6f));
    // One soloed: that one alone (the window says which are heard, by the session's own rule).
    auto solo = song.references;
    solo[0].heard = false;
    built = ExportHelper::buildExportAudio(ask, song.voice, song.voiceRate, -3.0f, false, solo);
    CHECK(built.error.isEmpty() && same(built.audio, sum(false, false, true), 1.0e-6f));
    // The voice muted, the others not.
    built = ExportHelper::buildExportAudio(ask, song.voice, song.voiceRate, -3.0f, false, song.references);
    CHECK(built.error.isEmpty() && same(built.audio, sum(false, true, true), 1.0e-6f));
    // No reference tracks: the voice at its fader.
    built = ExportHelper::buildExportAudio(ask, song.voice, song.voiceRate, -3.0f, true, {});
    CHECK(built.error.isEmpty() && same(built.audio, sum(true, false, false), 1.0e-6f));

    // Over full scale is told, not turned down.
    auto loud = song.references;
    loud[0].gainDb = loud[1].gainDb = 12.0f;
    built = ExportHelper::buildExportAudio(ask, song.voice, song.voiceRate, 12.0f, true, loud);
    CHECK(built.error.isEmpty() && built.mixPeak > 1.0f);

    // A track that is heard and cannot be read: said, nothing written. Nothing heard at all: said too.
    auto gone = song.references;
    gone[0].file = scratch().getChildFile("not there.wav");
    built = ExportHelper::buildExportAudio(ask, song.voice, song.voiceRate, 0.0f, true, gone);
    CHECK(built.error.isNotEmpty() && built.error.contains("not there.wav") && built.audio.getNumSamples() == 0);
    auto silent = song.references;
    silent[0].heard = silent[1].heard = false;
    built = ExportHelper::buildExportAudio(ask, song.voice, song.voiceRate, 0.0f, false, silent);
    CHECK(built.error.isNotEmpty() && built.audio.getNumSamples() == 0);
}

// 4. The whole is what the App plays: a real engine, the session's tracks
// given to it as the window gives them (SessionMixer), against the export
// of the same session.
void theWholeIsWhatIsPlayed()
{
    const int rate = 48000, block = 512, blocks = 60;
    const auto voice = tone(1, rate, 220.0, 0.3, rate);
    const auto bandFile = writeWav("played band.wav", tone(2, rate, 330.0, 0.4, rate), rate);
    const auto demoFile = writeWav("played demo.wav", tone(1, rate, 440.0, 0.2, rate), rate);
    const auto mutedFile = writeWav("played muted.wav", tone(2, rate, 550.0, 0.5, rate), rate);

    AudioEngine engine;
    engine.prepareToPlay(block, rate);
    engine.loadWaveform(voice, rate, false);
    Session session;
    const auto voiceId = session.addTrack(SessionTrack::Kind::editable);
    SessionMixer mixer(session);
    mixer.setEngine(&engine);
    mixer.sessionReplaced();
    const auto band = mixer.addReference(bandFile);
    const auto demo = mixer.addReference(demoFile);
    const auto muted = mixer.addReference(mutedFile);
    for (int tries = 0; tries < 4000 && mixer.isReading(); ++tries)
    {
        juce::Thread::sleep(5);
        mixer.deliverFinished();
    }
    CHECK(!mixer.isReading());

    const auto compare = [&]
    {
        // What the window hands the export: every reference track with a file, as the session says it is heard.
        std::vector<ExportReference> references;
        for (const auto& track : session.getTracks())
            if (track.isReference() && track.hasFile())
                references.push_back({track.id, track.name, track.file, track.gainDb, session.isAudible(track)});
        const auto* voiceTrack = session.firstEditable();
        const auto built = ExportHelper::buildExportAudio(asking(ExportTrack::mix, {}, rate, 2), voice, rate,
                                                          voiceTrack->gainDb, session.isAudible(*voiceTrack),
                                                          references);
        CHECK(built.error.isEmpty());

        engine.seek(0.0);
        engine.play();
        juce::AudioBuffer<float> out(2, block);
        float largest = 0.0f, heard = 0.0f;
        for (int k = 0; k < blocks; ++k)
        {
            juce::AudioSourceChannelInfo info(&out, 0, block);
            engine.getNextAudioBlock(info);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < block; ++i)
                {
                    largest = std::max(largest, std::abs(out.getSample(ch, i) - built.audio.getSample(ch, k * block + i)));
                    heard = std::max(heard, std::abs(out.getSample(ch, i)));
                }
        }
        engine.stop();
        CHECK(largest < 1.0e-5f);
        return heard;
    };

    mixer.setGainDb(voiceId, -2.0f);
    mixer.setGainDb(band, -8.5f);
    mixer.setMuted(muted, true);
    const float all = compare();
    CHECK(all > 0.2f);
    // One soloed: both play it alone.
    mixer.setSolo(demo, true);
    const float one = compare();
    CHECK(one > 0.05f && one < 0.11f); // the demo's 0.2 at -6 dB
    // Soloed and the voice with it.
    mixer.setSolo(voiceId, true);
    CHECK(compare() > one);
}

// 5. The name an export is offered under.
void theNameOffered()
{
    Song song;
    const juce::File voice("/tmp/pitchnet export/Song v3.pitchnet");
    auto settings = asking(ExportTrack::voice);
    settings.format = ExportHelper::ExportFormat::flac;
    CHECK(ExportHelper::exportFileFor(voice, settings, song.references) == voice.getSiblingFile("Song v3.flac"));
    settings.track = ExportTrack::mix;
    CHECK(ExportHelper::exportFileFor(voice, settings, song.references) == voice.getSiblingFile("Song v3_mix.flac"));
    settings.track = ExportTrack::reference;
    settings.trackId = "band";
    CHECK(ExportHelper::exportFileFor(voice, settings, song.references) == voice.getSiblingFile("Song v3_Band.flac"));
    settings.trackId = "demo";
    CHECK(ExportHelper::exportFileFor(voice, settings, song.references) ==
          voice.getSiblingFile(juce::String::fromUTF8("Song v3_原唱 demo.flac")));
    // A name that is no file name is made one; a track that is gone still has a name to go under.
    auto odd = song.references;
    odd[0].name = "a/b:c";
    settings.trackId = "band";
    const auto offered = ExportHelper::exportFileFor(voice, settings, odd);
    CHECK(offered.getParentDirectory() == voice.getParentDirectory() && offered.getFileName().startsWith("Song v3_") &&
          !offered.getFileNameWithoutExtension().containsAnyOf("/:"));
    settings.trackId = "nobody";
    CHECK(ExportHelper::exportFileFor(voice, settings, song.references) == voice.getSiblingFile("Song v3_track.flac"));
    CHECK(ExportHelper::exportFileFor({}, settings, song.references) == juce::File{});
}

// 6. The dialog's list: the voice, each reference track by its name, the
// whole - and what its own button answers for each.
void theDialogsList()
{
    Song song;
    std::optional<ExportSettings> answered;
    auto content = ExportHelper::makeExportSettingsContent(
        48000, song.references, [&](std::optional<ExportSettings> settings) { answered = settings; });
    auto* box = ExportHelper::exportTrackBox(*content);
    auto* button = ExportHelper::exportConfirmButton(*content);
    CHECK(box != nullptr && button != nullptr);
    CHECK(box->getNumItems() == 4 && box->getSelectedId() == 1);
    CHECK(box->getItemText(1) == "Band" && box->getItemText(2) == juce::String::fromUTF8("原唱 demo"));
    CHECK(box->getItemText(0) == TR("export.track_voice") && box->getItemText(3) == TR("export.track_mix"));

    const auto press = [&](int item)
    {
        answered.reset();
        box->setSelectedId(item, juce::sendNotificationSync);
        button->triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        CHECK(answered.has_value());
        return answered.value_or(ExportSettings{});
    };
    CHECK(press(1).track == ExportTrack::voice);
    auto chosen = press(2);
    CHECK(chosen.track == ExportTrack::reference && chosen.trackId == "band");
    chosen = press(3);
    CHECK(chosen.track == ExportTrack::reference && chosen.trackId == "demo");
    chosen = press(4);
    CHECK(chosen.track == ExportTrack::mix && chosen.trackId.isEmpty());

    // With no reference tracks the dialog does not ask: an export is the voice.
    content = ExportHelper::makeExportSettingsContent(
        48000, {}, [&](std::optional<ExportSettings> settings) { answered = settings; });
    CHECK(ExportHelper::exportTrackBox(*content) == nullptr);
    answered.reset();
    ExportHelper::exportConfirmButton(*content)->triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
    CHECK(answered.has_value() && answered->track == ExportTrack::voice);
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    scratch().deleteRecursively();
    theVoiceAlone();
    oneReferenceTrack();
    theWhole();
    theWholeIsWhatIsPlayed();
    theNameOffered();
    theDialogsList();
    scratch().deleteRecursively();
    std::printf("ExportTests: all passed\n");
    return 0;
}
