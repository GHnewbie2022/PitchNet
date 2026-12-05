// What an export writes, by the track asked for (spec section 15, the track
// list): the voice as it always was, one reference track, or all of them as
// they are heard - with the call the App's export makes
// (ExportHelper::buildExportAudio), the dialog's own list and button, and
// the playback engine to say what "as they are heard" is.
#include "../Source/UI/Main/ExportHelper.h"
#include "../Source/Audio/OutputLimiter.h"
#include "../Source/UI/Main/SessionMixer.h"
#include "../Source/Models/SessionSave.h"
#include "../Source/UI/Wizard/DropSort.h"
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
            CHECK(built.error.isEmpty() && same(built.audio, wanted));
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
    CHECK(built.audio.getMagnitude(0, 66150) > 0.2f); // under the ceiling: the limiter left it as it was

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

    // Over full scale: through the output limiter (OutputLimiter.h), as it plays.
    auto loud = song.references;
    loud[0].gainDb = loud[1].gainDb = 12.0f;
    built = ExportHelper::buildExportAudio(ask, song.voice, song.voiceRate, 12.0f, true, loud);
    const float g12 = gainOf(12.0f);
    juce::AudioBuffer<float> plain(1, 66150);
    plain.clear();
    plain.addFrom(0, 0, song.voice, 0, 0, 44100, g12);
    plain.addFrom(0, 0, band, 0, 0, band.getNumSamples(), g12);
    plain.addFrom(0, 0, song.demoAudio, 0, 0, 66150, g12);
    CHECK(plain.getMagnitude(0, 66150) > 1.0f);
    outputlimiter::limit(plain.getWritePointer(0), plain.getNumSamples(), 44100.0);
    CHECK(built.error.isEmpty() && same(built.audio, plain, 1.0e-6f));
    CHECK(built.audio.getMagnitude(0, 66150) <= outputlimiter::kCeiling);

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
    engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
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
// 5b. The whole before the project is saved (the user, 2026-12-01: it was
// "error - Lead vocal - Itsuki_合併"): under the name the Save panel would
// offer - the song's, from the files' names - beside the first lead's file.
// The App passes MainComponent::suggestedSaveFile(): these same calls.
void theUnsavedWholeNamedAsItWouldBeSaved()
{
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("PitchNetExportUnsaved");
    folder.createDirectory();
    Session session;
    std::vector<std::unique_ptr<Project>> projects;
    sessionsave::Tracks tracks;
    juce::StringArray names;
    for (const char* name : {"error - Lead vocal - Itsuki", "error - Lead vocal - rei"})
    {
        const auto file = folder.getChildFile(juce::String(name) + ".wav");
        file.replaceWithText("x");
        projects.push_back(std::make_unique<Project>());
        projects.back()->setFilePath(file);
        tracks.push_back({session.addTrack(SessionTrack::Kind::editable, {}, name), projects.back().get(), true,
                          tracks.empty()});
        names.add(name);
    }
    names.add("error - Inst");
    const auto suggested = sessionsave::suggestedName(session, tracks, wizard::songTitle(names, "error - Inst"));
    CHECK(suggested.getParentDirectory() == folder && suggested.getFileNameWithoutExtension() == "error");
    auto settings = asking(ExportTrack::mix);
    settings.format = ExportHelper::ExportFormat::wav;
    const juce::File voice = folder.getChildFile("error - Lead vocal - Itsuki.pitchnet");
    CHECK(ExportHelper::exportFileFor(voice, settings, {}, {}, suggested) ==
          folder.getChildFile("error_" + TR("export.mix_suffix") + ".wav"));
    // No song's name in the files: the first lead's, as the Save panel's.
    names = {"Alto", "Tenor"};
    const auto plain = sessionsave::suggestedName(session, tracks, wizard::songTitle(names, {}));
    CHECK(ExportHelper::exportFileFor(voice, settings, {}, {}, plain).getFileNameWithoutExtension() ==
          plain.getFileNameWithoutExtension() + "_" + TR("export.mix_suffix"));
    folder.deleteRecursively();
}

void theNameOffered()
{
    Song song;
    const juce::File voice("/tmp/pitchnet export/Song v3.pitchnet");
    auto settings = asking(ExportTrack::voice);
    settings.format = ExportHelper::ExportFormat::flac;
    CHECK(ExportHelper::exportFileFor(voice, settings, song.references) == voice.getSiblingFile("Song v3.flac"));
    settings.track = ExportTrack::mix;
    CHECK(ExportHelper::exportFileFor(voice, settings, song.references) == voice.getSiblingFile("Song v3_mix.flac"));
    // A saved project's whole: beside it, under its name (the user,
    // 2026-11-30: not the lead's); a track's own export is not.
    {
        const juce::File project(juce::String::fromUTF8("/tmp/pitchnet export/專案/error二重唱.pitchnetproj"));
        CHECK(ExportHelper::exportFileFor(voice, settings, song.references, {}, project) ==
              project.getSiblingFile(juce::String::fromUTF8("error二重唱_") + TR("export.mix_suffix") + ".flac"));
        CHECK(ExportHelper::exportFileFor({}, settings, song.references, {}, project) ==
              project.getSiblingFile(juce::String::fromUTF8("error二重唱_") + TR("export.mix_suffix") + ".flac"));
        auto voiceOnly = settings;
        voiceOnly.track = ExportTrack::voice;
        CHECK(ExportHelper::exportFileFor(voice, voiceOnly, song.references, {}, project) ==
              voice.getSiblingFile("Song v3.flac"));
    }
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
        48000, std::vector<ExportReference>{}, [&](std::optional<ExportSettings> settings) { answered = settings; });
    CHECK(ExportHelper::exportTrackBox(*content) == nullptr);
    answered.reset();
    ExportHelper::exportConfirmButton(*content)->triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
    CHECK(answered.has_value() && answered->track == ExportTrack::voice);
}

// 7. Several leads (multi-lead plan, section 2.8): one lead given the new
// way is the export it was; a lead asked for is that lead, no fader; the
// whole is every lead heard at its fader with the reference tracks; between
// the locators each track is cut there, silence where it has none. The
// name offered and the dialog's list.
void severalLeads()
{
    Song song;
    using ExportHelper::ExportVoice;
    const auto leadB = tone(2, 52800, 330.0, 0.4, 48000); // 1.1 s at 48 kHz
    const auto voicesOf = [&](float gainA, bool heardA, float gainB, bool heardB, bool activeB)
    {
        std::vector<ExportVoice> voices(2);
        voices[0] = {"a", "Lead A", &song.voice, song.voiceRate, gainA, heardA, !activeB};
        voices[1] = {"b", "Lead B", &leadB, 48000, gainB, heardB, activeB};
        return voices;
    };

    // One lead: as the old call, sample for sample.
    for (const auto track : {ExportTrack::voice, ExportTrack::mix})
    {
        const auto settings = asking(track, {}, 48000, 2);
        const auto before = ExportHelper::buildExportAudio(settings, song.voice, song.voiceRate, -3.0f, true,
                                                           song.references);
        const auto after = ExportHelper::buildExportAudio(
            settings, std::vector<ExportVoice>{{"a", "A", &song.voice, song.voiceRate, -3.0f, true, true}},
            song.references);
        CHECK(before.error.isEmpty() && after.error.isEmpty() && same(before.audio, after.audio));
    }

    // Lead B asked for: B, at the rate and channels asked, no fader.
    auto settings = asking(ExportTrack::voice, "b", 44100, 1);
    auto built = ExportHelper::buildExportAudio(settings, voicesOf(0.0f, true, -9.0f, true, false), {});
    const auto wantedB =
        ExportHelper::resampleAudio(ExportHelper::convertChannels(leadB, 1), 48000, 44100);
    CHECK(built.error.isEmpty() && same(built.audio, wantedB));
    // None named: the one being edited.
    settings.trackId.clear();
    built = ExportHelper::buildExportAudio(settings, voicesOf(0.0f, true, -9.0f, true, true), {});
    CHECK(same(built.audio, wantedB));
    settings.trackId = "gone";
    CHECK(ExportHelper::buildExportAudio(settings, voicesOf(0.0f, true, 0.0f, true, false), {}).error.isNotEmpty());

    // The whole: both leads and the reference tracks, each at its fader -
    // as the mix of those tracks; a lead muted is not in it.
    {
        // A reference track alone needs no lead.
        const auto none = std::vector<ExportVoice>{};
        auto alone = asking(ExportTrack::reference, "band", 48000, 2);
        CHECK(ExportHelper::buildExportAudio(alone, none, song.references).error.isEmpty());
    }
    const auto mixOf = [&](std::vector<const juce::AudioBuffer<float>*> leads, std::vector<int> rates,
                           std::vector<float> gains)
    {
        auto withLeads = asking(ExportTrack::mix, {}, 48000, 2);
        std::vector<ExportVoice> voices;
        for (size_t i = 0; i < leads.size(); ++i)
            voices.push_back({"v" + juce::String(static_cast<int>(i)), {}, leads[i], rates[i], gains[i], true, i == 0});
        return ExportHelper::buildExportAudio(withLeads, voices, {}).audio;
    };
    auto whole = asking(ExportTrack::mix, {}, 48000, 2);
    built = ExportHelper::buildExportAudio(whole, voicesOf(-3.0f, true, -6.0f, true, false), {});
    CHECK(built.error.isEmpty() && same(built.audio, mixOf({&song.voice, &leadB}, {44100, 48000}, {-3.0f, -6.0f})));
    CHECK(!same(built.audio, mixOf({&song.voice}, {44100}, {-3.0f}), 1.0e-3f)); // B is in it
    built = ExportHelper::buildExportAudio(whole, voicesOf(-3.0f, true, -6.0f, false, false), {});
    CHECK(same(built.audio, mixOf({&song.voice}, {44100}, {-3.0f})));
    built = ExportHelper::buildExportAudio(whole, voicesOf(-3.0f, false, -6.0f, true, false), {});
    CHECK(same(built.audio, mixOf({&leadB}, {48000}, {-6.0f})));
    // With the reference tracks: louder than the leads alone, and the same as
    // the leads and tracks added by the old call's rule for one voice.
    built = ExportHelper::buildExportAudio(whole, voicesOf(-3.0f, true, -6.0f, false, false), song.references);
    const auto oldWay = ExportHelper::buildExportAudio(whole, song.voice, song.voiceRate, -3.0f, true, song.references);
    CHECK(same(built.audio, oldWay.audio));

    // Between the locators: 0.25 s to 1.25 s.
    auto ranged = asking(ExportTrack::voice, "a", 44100, 1);
    ranged.range = ExportHelper::ExportRange::locators;
    built = ExportHelper::buildExportAudio(ranged, voicesOf(0.0f, true, 0.0f, true, false), {}, 0.25, 1.25);
    CHECK(built.audio.getNumSamples() == 44100);
    bool matches = true, silentAfter = true;
    for (int i = 0; i < 44100; ++i)
    {
        const int at = i + 11025;
        if (at < song.voice.getNumSamples())
            matches = matches && built.audio.getSample(0, i) == song.voice.getSample(0, at);
        else
            silentAfter = silentAfter && built.audio.getSample(0, i) == 0.0f;
    }
    CHECK(matches && silentAfter);
    // Before the start of a track: silence there too.
    const auto early = ExportHelper::cutRange(song.voice, 44100, -0.5, 0.5);
    CHECK(early.getNumSamples() == 44100 && early.getSample(0, 1000) == 0.0f &&
          early.getSample(0, 22050 + 100) == song.voice.getSample(0, 100));
    // The whole between the locators: as long as the range at the rate asked.
    auto wholeRanged = whole;
    wholeRanged.range = ExportHelper::ExportRange::locators;
    built = ExportHelper::buildExportAudio(wholeRanged, voicesOf(0.0f, true, 0.0f, true, false), song.references,
                                           0.25, 1.25);
    CHECK(built.error.isEmpty() && built.audio.getNumSamples() == 48000);
    // The whole project: as with no range at all.
    auto wholeAgain = asking(ExportTrack::voice, "a", 44100, 1);
    CHECK(same(ExportHelper::buildExportAudio(wholeAgain, voicesOf(0.0f, true, 0.0f, true, false), {}, 0.25, 1.25).audio,
               ExportHelper::buildExportAudio(wholeAgain, song.voice, song.voiceRate, 0.0f, true, {}).audio));
    // Locators not set (right not after left): the whole.
    built = ExportHelper::buildExportAudio(ranged, voicesOf(0.0f, true, 0.0f, true, false), {}, 1.0, 1.0);
    CHECK(built.audio.getNumSamples() == song.voice.getNumSamples());

    // The name offered: another lead's beside the project's, by its name.
    const auto file = scratch().getChildFile("Song v3.pitchnet");
    const std::vector<ExportHelper::ExportLead> leads{{"a", "Lead A", true}, {"b", "Lead B/2", false}};
    auto named = asking(ExportTrack::voice, "b");
    const auto offered = ExportHelper::exportFileFor(file, named, {}, leads);
    CHECK(offered.getFileName().startsWith("Song v3_Lead B") && offered.hasFileExtension("wav") &&
          !offered.getFileNameWithoutExtension().containsAnyOf("/:"));
    named.trackId = "a";
    CHECK(ExportHelper::exportFileFor(file, named, {}, leads) == file.withFileExtension("wav"));
    named.trackId.clear();
    CHECK(ExportHelper::exportFileFor(file, named, {}, leads) == file.withFileExtension("wav"));

    // The dialog: each lead by its name (the one being edited chosen), the
    // reference tracks, the whole; the range, its second item off until the
    // locators are set.
    ExportHelper::ExportChoices choices;
    choices.leads = {{"a", "Lead A", false}, {"b", "Lead B", true}};
    choices.references = song.references;
    choices.offerRange = true;
    std::optional<ExportSettings> answered;
    auto content = ExportHelper::makeExportSettingsContent(
        48000, choices, [&](std::optional<ExportSettings> s) { answered = s; });
    auto* box = ExportHelper::exportTrackBox(*content);
    auto* range = ExportHelper::exportRangeBox(*content);
    CHECK(box != nullptr && range != nullptr);
    CHECK(box->getNumItems() == 5 && box->getSelectedId() == 2);
    CHECK(box->getItemText(0) == "Lead A" && box->getItemText(1) == "Lead B" && box->getItemText(2) == "Band" &&
          box->getItemText(4) == TR("export.track_mix"));
    CHECK(range->getNumItems() == 2 && range->getSelectedId() == 1 && !range->isItemEnabled(2));
    const auto press = [&](juce::Component& dialog, int item)
    {
        answered.reset();
        ExportHelper::exportTrackBox(dialog)->setSelectedId(item, juce::sendNotificationSync);
        ExportHelper::exportConfirmButton(dialog)->triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        return answered.value_or(ExportSettings{});
    };
    auto chosen = press(*content, 1);
    CHECK(chosen.track == ExportTrack::voice && chosen.trackId == "a" &&
          chosen.range == ExportHelper::ExportRange::whole);
    chosen = press(*content, 3);
    CHECK(chosen.track == ExportTrack::reference && chosen.trackId == "band");
    chosen = press(*content, 5);
    CHECK(chosen.track == ExportTrack::mix);
    choices.locatorsUsable = true;
    content = ExportHelper::makeExportSettingsContent(48000, choices,
                                                      [&](std::optional<ExportSettings> s) { answered = s; });
    range = ExportHelper::exportRangeBox(*content);
    CHECK(range->isItemEnabled(2));
    range->setSelectedId(2, juce::sendNotificationSync);
    chosen = press(*content, 2);
    CHECK(chosen.track == ExportTrack::voice && chosen.trackId == "b" &&
          chosen.range == ExportHelper::ExportRange::locators);
    // One lead and no reference tracks: no list, the range still asked.
    ExportHelper::ExportChoices one;
    one.leads = {{"a", "Lead A", true}};
    one.offerRange = true;
    content = ExportHelper::makeExportSettingsContent(48000, one);
    CHECK(ExportHelper::exportTrackBox(*content) == nullptr && ExportHelper::exportRangeBox(*content) != nullptr);
    // The plug-in's (no choices): as it was, no range.
    content = ExportHelper::makeExportSettingsContent(48000, std::vector<ExportReference>{});
    CHECK(ExportHelper::exportRangeBox(*content) == nullptr && ExportHelper::exportTrackBox(*content) == nullptr);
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
    theUnsavedWholeNamedAsItWouldBeSaved();
    theDialogsList();
    severalLeads();
    scratch().deleteRecursively();
    std::printf("ExportTests: all passed\n");
    return 0;
}
