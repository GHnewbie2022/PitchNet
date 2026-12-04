// A session's tracks as the playback engine plays them (spec section 15, the
// track list; Main/SessionMixer.h): reference tracks read off the message
// thread and given to a real engine as layers, levels, mute and solo, files
// not found, files the user chooses, the device changing rate. With the
// calls the App's window makes.
#include "../Source/UI/Main/SessionMixer.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
using Kind = SessionTrack::Kind;
using Status = SessionMixer::Status;
constexpr double kPi = 3.14159265358979323846;
constexpr int kRate = 48000;
constexpr int kBlock = 512;

juce::File scratch()
{
    return juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("PitchNetSessionMixerTests");
}

juce::AudioBuffer<float> tone(int channels, int samples, double hz, double level, int rate = kRate)
{
    juce::AudioBuffer<float> b(channels, samples);
    for (int ch = 0; ch < channels; ++ch)
        for (int i = 0; i < samples; ++i)
            b.setSample(ch, i, static_cast<float>(level * std::sin(2 * kPi * hz * i / rate)));
    return b;
}

juce::File writeWav(const juce::String& name, const juce::AudioBuffer<float>& audio, int rate = kRate)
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

// Hands back what has been read until nothing is being read (no message loop here).
void wait(SessionMixer& mixer)
{
    for (int tries = 0; tries < 4000 && mixer.isReading(); ++tries)
    {
        juce::Thread::sleep(5);
        mixer.deliverFinished();
    }
    CHECK(!mixer.isReading());
}

juce::AudioBuffer<float> playBlocks(AudioEngine& engine, int blocks)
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

float gainOf(float dB) { return juce::Decibels::decibelsToGain(dB); }

// What every group starts from: an engine with a voice, a session with its one editable track.
struct Rig
{
    AudioEngine engine;
    Session session;
    SessionMixer mixer{session};
    juce::AudioBuffer<float> voice = tone(1, kRate * 2, 220.0, 0.3);
    int changes = 0;
    std::vector<juce::File> unreadable;
    std::vector<std::vector<juce::String>> missing;

    Rig()
    {
        engine.setEdgeFades(false); // compared sample for sample (the fades: AudioEngineLoopTests 9)
        engine.prepareToPlay(kBlock, kRate);
        engine.loadWaveform(voice, kRate, false);
        session.addTrack(Kind::editable);
        mixer.setEngine(&engine);
        mixer.onChanged = [this] { ++changes; };
        mixer.onUnreadable = [this](const juce::File& file) { unreadable.push_back(file); };
        mixer.onMissing = [this](const std::vector<juce::String>& ids) { missing.push_back(ids); };
        mixer.sessionReplaced();
    }
};

// 1. A reference track added: read, given to the engine, heard at its level beside the voice.
void aTrackAdded()
{
    const auto bandAudio = tone(2, kRate * 2, 330.0, 0.2);
    const auto band = writeWav(juce::String::fromUTF8("伴奏 檔.wav"), bandAudio);
    Rig rig;
    const int before = rig.changes;
    const auto id = rig.mixer.addReference(band);
    CHECK(rig.session.find(id) != nullptr && rig.session.find(id)->isReference());
    CHECK(rig.session.find(id)->name == juce::String::fromUTF8("伴奏 檔"));
    CHECK(rig.mixer.status(id) == Status::loading && rig.mixer.isReading());
    CHECK(!rig.engine.hasLayer(id));
    CHECK(rig.changes > before); // the row is shown at once, as being read
    wait(rig.mixer);
    CHECK(rig.mixer.status(id) == Status::ready && rig.engine.hasLayer(id));
    CHECK(rig.engine.getNumLayers() == 1 && rig.engine.getLayerRate(id) == kRate);
    // Its envelope for the accompaniment's lane: 2 s at kPeaksPerSecond, the tone's level.
    const auto& peaks = rig.mixer.peaksOf(id);
    CHECK(std::abs(static_cast<double>(peaks.size()) - 2.0 * referenceaudio::kPeaksPerSecond) <= 1.0);
    CHECK(std::all_of(peaks.begin(), peaks.end(), [](float p) { return p > 0.18f && p <= 0.2001f; }));
    CHECK(rig.mixer.peaksOf("nothing").empty());
    // What the session now says of the file, and that it is not known to be aligned.
    const auto* track = rig.session.find(id);
    CHECK(track->sampleRate == kRate && track->channels == 2 && track->samples == kRate * 2 && !track->aligned);
    // At a reference track's own level, and heard.
    CHECK(std::abs(rig.engine.getLayerGainDb(id) - Session::kReferenceDefaultDb) < 1.0e-4f);
    CHECK(rig.engine.isLayerAudible(id));
    CHECK(rig.unreadable.empty() && rig.missing.empty());

    rig.engine.seek(0.5);
    rig.engine.play();
    const auto out = playBlocks(rig.engine, 20);
    const int start = kRate / 2;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < out.getNumSamples(); ++i)
            CHECK(std::abs(out.getSample(ch, i) - (rig.voice.getSample(0, start + i) +
                                                   gainOf(-6.0f) * bandAudio.getSample(ch, start + i))) < 1.0e-6f);

    // The session as it is, again: nothing is read a second time.
    rig.mixer.sync();
    CHECK(!rig.mixer.isReading() && rig.mixer.status(id) == Status::ready);

    // Taken away: gone from the session and from the engine.
    rig.mixer.removeTrack(id);
    CHECK(rig.session.find(id) == nullptr && !rig.engine.hasLayer(id) && rig.mixer.status(id) == Status::none);
    rig.mixer.removeTrack("nobody"); // nothing happens
}

// 2. Levels, mute and solo reach the engine: every track's, the editable one's too.
void levelsMuteAndSolo()
{
    const auto band = writeWav("band.wav", tone(2, kRate, 330.0, 0.2));
    const auto guide = writeWav("guide.wav", tone(1, kRate, 440.0, 0.2));
    Rig rig;
    const auto voice = rig.session.firstEditable()->id;
    const auto a = rig.mixer.addReference(band);
    const auto b = rig.mixer.addReference(guide);
    wait(rig.mixer);
    CHECK(rig.engine.getNumLayers() == 2);

    rig.mixer.setGainDb(a, -12.0f);
    rig.mixer.setGainDb(voice, -3.0f);
    CHECK(rig.session.find(a)->gainDb == -12.0f && rig.session.find(voice)->gainDb == -3.0f);
    CHECK(std::abs(rig.engine.getLayerGainDb(a) + 12.0f) < 1.0e-4f);
    CHECK(std::abs(rig.engine.getVoiceGainDb() + 3.0f) < 1.0e-4f);
    CHECK(std::abs(rig.engine.getLayerGainDb(b) + 6.0f) < 1.0e-4f); // the other is as it was
    rig.mixer.setGainDb(a, 40.0f); // kept within the fader
    CHECK(rig.session.find(a)->gainDb == 12.0f);

    rig.mixer.setMuted(a, true);
    CHECK(!rig.engine.isLayerAudible(a) && rig.engine.isLayerAudible(b) && rig.engine.isVoiceAudible());
    rig.mixer.setMuted(voice, true);
    CHECK(!rig.engine.isVoiceAudible());
    rig.mixer.setMuted(voice, false);
    rig.mixer.setMuted(a, false);

    // One soloed: it alone, the voice too goes.
    rig.mixer.setSolo(b, true);
    CHECK(!rig.engine.isLayerAudible(a) && rig.engine.isLayerAudible(b) && !rig.engine.isVoiceAudible());
    rig.mixer.setSolo(voice, true);
    CHECK(rig.engine.isVoiceAudible() && !rig.engine.isLayerAudible(a));
    // The soloed track taken away: the rest are heard by what is left.
    rig.mixer.setSolo(voice, false);
    rig.mixer.removeTrack(b);
    CHECK(rig.engine.isLayerAudible(a) && rig.engine.isVoiceAudible());

    // A track read later takes the level, mute and solo it has by then.
    const auto c = rig.mixer.addReference(guide);
    rig.mixer.setGainDb(c, -20.0f);
    rig.mixer.setMuted(c, true);
    wait(rig.mixer);
    CHECK(std::abs(rig.engine.getLayerGainDb(c) + 20.0f) < 1.0e-4f && !rig.engine.isLayerAudible(c));
}

// 3. A session opened: its reference tracks are read; a file not found leaves
// its track in place, told of once; one reading as it was linked keeps what
// was said of it.
void aSessionOpened()
{
    const auto band = writeWav("opened band.wav", tone(2, kRate, 330.0, 0.2));
    const auto guide = writeWav("opened guide.wav", tone(1, kRate / 2, 440.0, 0.2));
    Rig rig;
    Session opened;
    opened.addTrack(Kind::editable);
    const auto asLinked = opened.addTrack(Kind::reference, band);
    {
        auto* track = opened.find(asLinked);
        track->sampleRate = kRate;
        track->channels = 2;
        track->samples = kRate;
        track->aligned = true;
        track->gainDb = -9.5f;
        track->muted = true;
    }
    const auto changedSince = opened.addTrack(Kind::reference, guide);
    {
        auto* track = opened.find(changedSince);
        track->sampleRate = kRate;
        track->channels = 1;
        track->samples = kRate * 3; // it was longer when it was linked
        track->aligned = true;
    }
    const auto gone = opened.addTrack(Kind::reference, scratch().getChildFile("not there.wav"));
    opened.find(gone)->aligned = true;
    const auto alsoGone = opened.addTrack(Kind::reference, scratch().getChildFile("nor this.wav"));
    const auto empty = opened.addTrack(Kind::reference, {}, "Track 6");
    opened.setInstrumental(asLinked);

    rig.session = opened;
    rig.mixer.sessionReplaced();
    CHECK(rig.mixer.status(asLinked) == Status::loading && rig.mixer.status(gone) == Status::loading);
    CHECK(rig.mixer.status(empty) == Status::none); // no file: nothing to read
    wait(rig.mixer);

    CHECK(rig.mixer.status(asLinked) == Status::ready && rig.mixer.status(changedSince) == Status::ready);
    CHECK(rig.mixer.status(gone) == Status::missing && rig.mixer.status(alsoGone) == Status::missing);
    CHECK(rig.engine.getNumLayers() == 2 && !rig.engine.hasLayer(gone));
    // As linked: still aligned, at its level, muted as the session says.
    CHECK(rig.session.find(asLinked)->aligned);
    CHECK(std::abs(rig.engine.getLayerGainDb(asLinked) + 9.5f) < 1.0e-4f && !rig.engine.isLayerAudible(asLinked));
    // Not as it was linked: the session takes what it is now, and it is no longer known to be aligned.
    CHECK(!rig.session.find(changedSince)->aligned && rig.session.find(changedSince)->samples == kRate / 2);
    // Not found: the track stays as the session had it.
    CHECK(rig.session.find(gone) != nullptr && rig.session.find(gone)->aligned);
    CHECK(rig.session.find(gone)->file == scratch().getChildFile("not there.wav"));
    // Told once, of both, when the reading was over.
    CHECK(rig.missing.size() == 1 && rig.missing[0].size() == 2);
    CHECK(rig.missing[0][0] == gone && rig.missing[0][1] == alsoGone);
    CHECK(rig.unreadable.empty());

    // The session as it is, again: what was not found is not asked for again.
    rig.mixer.sync();
    CHECK(!rig.mixer.isReading() && rig.missing.size() == 1);

    // Found elsewhere, reading as it did when it was linked: the same audio - still aligned.
    rig.session.find(gone)->sampleRate = kRate;
    rig.session.find(gone)->channels = 2;
    rig.session.find(gone)->samples = kRate;
    bool told = false, relocated = false;
    rig.mixer.relocateReference(gone, band, [&](bool ok)
                                {
                                    told = true;
                                    relocated = ok;
                                });
    wait(rig.mixer);
    CHECK(told && relocated && rig.mixer.status(gone) == Status::ready && rig.engine.hasLayer(gone));
    CHECK(rig.session.find(gone)->file == band && rig.session.find(gone)->aligned);
    // Found elsewhere, but another length: not known to be aligned.
    rig.session.find(alsoGone)->sampleRate = kRate;
    rig.session.find(alsoGone)->channels = 2;
    rig.session.find(alsoGone)->samples = kRate;
    rig.session.find(alsoGone)->aligned = true;
    rig.mixer.relocateReference(alsoGone, guide);
    wait(rig.mixer);
    CHECK(rig.mixer.status(alsoGone) == Status::ready && !rig.session.find(alsoGone)->aligned);
    CHECK(rig.missing.size() == 1);

    // Another session opened: what the engine held of this one is let go.
    rig.session = Session();
    rig.session.addTrack(Kind::editable);
    rig.mixer.sessionReplaced();
    CHECK(rig.engine.getNumLayers() == 0 && rig.mixer.status(asLinked) == Status::none);
}

// 4. A file the user chooses is the track's once it has been read; one that
// cannot be read changes nothing.
void aFileChosen()
{
    const auto band = writeWav("first.wav", tone(2, kRate, 330.0, 0.2));
    const auto other = writeWav("second.wav", tone(1, kRate / 2, 550.0, 0.2));
    const auto notAudio = scratch().getChildFile("notes.wav");
    notAudio.replaceWithText("this is no audio");
    Rig rig;
    const auto id = rig.mixer.addReference(band);
    wait(rig.mixer);
    rig.session.find(id)->aligned = true;
    rig.mixer.setGainDb(id, -9.0f);

    // Another file: while it is read the track is what it was.
    rig.mixer.replaceReference(id, other);
    CHECK(rig.mixer.status(id) == Status::loading && rig.session.find(id)->file == band);
    CHECK(rig.engine.hasLayer(id)); // the one it had goes on playing
    wait(rig.mixer);
    const auto* track = rig.session.find(id);
    CHECK(rig.mixer.status(id) == Status::ready && track->file == other);
    CHECK(track->channels == 1 && track->samples == kRate / 2 && !track->aligned);
    CHECK(track->name == "second");                                       // it was named after its file
    CHECK(std::abs(rig.engine.getLayerGainDb(id) + 9.0f) < 1.0e-4f);      // its level stays
    CHECK(rig.engine.getNumLayers() == 1);

    // A name the user gave stays when the file changes.
    rig.session.find(id)->name = "Band";
    rig.mixer.replaceReference(id, band);
    wait(rig.mixer);
    CHECK(rig.session.find(id)->file == band && rig.session.find(id)->name == "Band");

    // One that cannot be read: the track keeps what it had; said through
    // the callback given, else through onUnreadable.
    bool told = false, read = true;
    rig.mixer.replaceReference(id, notAudio, [&](bool ok)
                               {
                                   told = true;
                                   read = ok;
                               });
    wait(rig.mixer);
    CHECK(told && !read && rig.unreadable.empty());
    CHECK(rig.session.find(id)->file == band && rig.mixer.status(id) == Status::ready && rig.engine.hasLayer(id));
    rig.mixer.replaceReference(id, notAudio);
    wait(rig.mixer);
    CHECK(rig.unreadable.size() == 1 && rig.unreadable[0] == notAudio);
    CHECK(rig.session.find(id)->file == band);
    CHECK(rig.missing.empty()); // a choice that failed is not a linked file gone

    // A track added for a file that cannot be read is taken away again -
    // and with it the wizard's accompaniment, if it was to be that.
    const auto failed = rig.mixer.addReference(notAudio);
    rig.session.setInstrumental(failed);
    CHECK(rig.session.find(failed) != nullptr);
    wait(rig.mixer);
    CHECK(rig.session.find(failed) == nullptr && rig.session.instrumental() == nullptr);
    CHECK(rig.unreadable.size() == 2 && rig.session.referenceCount() == 1);

    // Asked for twice before the first is answered: the last is the one taken.
    rig.mixer.replaceReference(id, other);
    rig.mixer.replaceReference(id, band);
    wait(rig.mixer);
    CHECK(rig.session.find(id)->file == band && rig.engine.getNumLayers() == 1);

    // Not a reference track, or no track: refused.
    told = false;
    rig.mixer.replaceReference(rig.session.firstEditable()->id, band, [&](bool ok) { told = !ok; });
    CHECK(told);
    told = false;
    rig.mixer.replaceReference("nobody", band, [&](bool ok) { told = !ok; });
    CHECK(told && !rig.mixer.isReading());
}

// 5. A track taken away, or the session replaced, while its file is being
// read: what was read is for nothing, and is not given to the engine.
void goneWhileItWasRead()
{
    const auto band = writeWav("long.wav", tone(2, kRate * 20, 330.0, 0.2));
    Rig rig;
    const auto id = rig.mixer.addReference(band);
    rig.mixer.removeTrack(id);
    juce::Thread::sleep(400);
    rig.mixer.deliverFinished();
    CHECK(!rig.mixer.isReading() && rig.engine.getNumLayers() == 0 && rig.session.referenceCount() == 0);

    const auto again = rig.mixer.addReference(band);
    rig.session = Session();
    rig.session.addTrack(Kind::editable);
    rig.mixer.sessionReplaced();
    juce::Thread::sleep(400);
    rig.mixer.deliverFinished();
    CHECK(!rig.mixer.isReading() && rig.engine.getNumLayers() == 0 && rig.mixer.status(again) == Status::none);
    CHECK(rig.unreadable.empty() && rig.missing.empty());
}

// 6. The device changes rate: every track the engine held is read again for
// it, and is where it was in seconds.
void theDeviceChangesRate()
{
    juce::AudioBuffer<float> click(1, kRate * 2);
    click.clear();
    for (int i = 0; i < 480; ++i)
        click.setSample(0, kRate + i, static_cast<float>(0.5 * std::sin(kPi * i / 480.0))); // at 1.0 s
    const auto file = writeWav("click.wav", click);
    Rig rig;
    rig.engine.onDeviceRateChanged = [&](int) { rig.mixer.deviceRateChanged(); };
    const auto id = rig.mixer.addReference(file);
    wait(rig.mixer);
    CHECK(rig.engine.getLayerRate(id) == kRate);
    rig.mixer.setGainDb(id, 0.0f);

    rig.engine.prepareToPlay(kBlock, 44100.0);
    rig.engine.convertForDeviceRate(); // as the engine does on the message thread
    CHECK(rig.mixer.status(id) == Status::loading);
    wait(rig.mixer);
    CHECK(rig.mixer.status(id) == Status::ready && rig.engine.getLayerRate(id) == 44100);
    // The file is what it was: the session's numbers are the file's, not the device's.
    CHECK(rig.session.find(id)->sampleRate == kRate && rig.session.find(id)->samples == kRate * 2);

    rig.engine.setVoiceAudible(false);
    rig.engine.seek(0.9);
    rig.engine.play();
    const auto out = playBlocks(rig.engine, 40);
    int peakAt = 0;
    for (int i = 0; i < out.getNumSamples(); ++i)
        if (std::abs(out.getSample(0, i)) > std::abs(out.getSample(0, peakAt)))
            peakAt = i;
    CHECK(std::abs(0.9 + peakAt / 44100.0 - 1.005) < 0.002);
    CHECK(out.getMagnitude(0, 0, out.getNumSamples()) > 0.45f);
}

// 8. A track with no file yet is a place for one: nothing is read for it, it
// is in the session and not in the engine; a file put on it is its own once
// read, and it is named after the file.
void aPlaceForAFile()
{
    const auto band = writeWav("place band.wav", tone(2, kRate, 330.0, 0.2));
    Rig rig;
    const int before = rig.changes;
    const auto id = rig.mixer.addEmptyReference();
    CHECK(rig.changes == before + 1 && !rig.mixer.isReading());
    const auto* track = rig.session.find(id);
    CHECK(track != nullptr && track->isReference() && !track->hasFile() && track->name.isEmpty());
    CHECK(track->gainDb == Session::kReferenceDefaultDb && !track->muted); // heard, at -6 dB, once it has a file
    CHECK(rig.mixer.status(id) == Status::none && !rig.engine.hasLayer(id) && rig.engine.getNumLayers() == 0);
    rig.mixer.sync();
    CHECK(!rig.mixer.isReading() && rig.missing.empty());
    // Its level and mute can be set before it has a file.
    rig.mixer.setGainDb(id, -9.0f);

    // A file that cannot be read leaves it the empty place it was.
    bool told = false;
    rig.mixer.replaceReference(id, scratch().getChildFile("not there.wav"), [&](bool ok) { told = !ok; });
    wait(rig.mixer);
    CHECK(told && !rig.session.find(id)->hasFile() && rig.mixer.status(id) == Status::none);
    CHECK(rig.missing.empty()); // nothing it linked is missing

    // One that reads is its file; the track takes the file's name.
    rig.mixer.replaceReference(id, band);
    wait(rig.mixer);
    track = rig.session.find(id);
    CHECK(track->file == band && track->name == "place band" && track->samples == kRate && !track->aligned);
    CHECK(rig.mixer.status(id) == Status::ready && rig.engine.hasLayer(id) && rig.engine.isLayerAudible(id));
    CHECK(std::abs(rig.engine.getLayerGainDb(id) + 9.0f) < 1.0e-4f);

    // Taken away again.
    rig.mixer.removeTrack(id);
    CHECK(rig.session.find(id) == nullptr && rig.engine.getNumLayers() == 0);
}

// 9. The wizard's key check hears the one reference track it found the key
// from, whatever is muted or soloed, and the voice or not; the session is
// not touched, and what it says is back when the check is over.
void whatTheKeyCheckHears()
{
    const auto band = writeWav("heard band.wav", tone(2, kRate, 330.0, 0.2));
    const auto guide = writeWav("heard guide.wav", tone(1, kRate, 440.0, 0.2));
    Rig rig;
    const auto voice = rig.session.firstEditable()->id;
    const auto a = rig.mixer.addReference(band);
    const auto b = rig.mixer.addReference(guide);
    wait(rig.mixer);
    rig.mixer.setMuted(a, true); // the accompaniment itself is muted in the list
    rig.mixer.setSolo(b, true);  // and another track soloed
    rig.mixer.setGainDb(a, -9.0f);
    const auto asItWas = rig.session;
    CHECK(!rig.engine.isLayerAudible(a) && rig.engine.isLayerAudible(b) && !rig.engine.isVoiceAudible());

    rig.mixer.audition(a, false);
    CHECK(rig.mixer.isAuditioning());
    CHECK(rig.engine.isLayerAudible(a) && !rig.engine.isLayerAudible(b) && !rig.engine.isVoiceAudible());
    CHECK(std::abs(rig.engine.getLayerGainDb(a) + 9.0f) < 1.0e-4f); // at its own level
    rig.mixer.audition(a, true); // "play the voice too"
    CHECK(rig.engine.isLayerAudible(a) && !rig.engine.isLayerAudible(b) && rig.engine.isVoiceAudible());
    // What is played is those two alone.
    rig.engine.seek(0.0);
    rig.engine.play();
    const auto out = playBlocks(rig.engine, 20);
    rig.engine.stop();
    const float gv = gainOf(0.0f), ga = gainOf(-9.0f);
    const auto bandAudio = tone(2, kRate, 330.0, 0.2);
    for (int i = 0; i < out.getNumSamples(); ++i)
        CHECK(std::abs(out.getSample(0, i) - (gv * rig.voice.getSample(0, i) + ga * bandAudio.getSample(0, i))) <
              1.0e-5f);

    // A sync while it lasts (a file read, a level set) keeps it; a track read meanwhile is not heard.
    rig.mixer.sync();
    rig.mixer.setGainDb(b, -3.0f);
    const auto c = rig.mixer.addReference(guide);
    wait(rig.mixer);
    CHECK(rig.engine.isLayerAudible(a) && !rig.engine.isLayerAudible(b) && !rig.engine.isLayerAudible(c));
    rig.mixer.removeTrack(c);
    rig.session.find(b)->gainDb = asItWas.find(b)->gainDb;
    // No accompaniment (the key was found from the voice alone): no reference track is heard.
    rig.mixer.audition({}, true);
    CHECK(!rig.engine.isLayerAudible(a) && !rig.engine.isLayerAudible(b) && rig.engine.isVoiceAudible());
    CHECK(rig.session.sameContentAs(asItWas)); // none of it reached the session

    // Over: as the list says again.
    rig.mixer.endAudition();
    CHECK(!rig.mixer.isAuditioning());
    CHECK(!rig.engine.isLayerAudible(a) && rig.engine.isLayerAudible(b) && !rig.engine.isVoiceAudible());
    rig.mixer.endAudition(); // twice does nothing
    // Another session opened in the middle of a check ends it too.
    rig.mixer.audition(a, true);
    rig.mixer.sessionReplaced();
    wait(rig.mixer);
    CHECK(!rig.mixer.isAuditioning() && !rig.engine.isLayerAudible(a) && rig.engine.isLayerAudible(b));
}

// 7. With no engine: nothing is read, and whoever waits is told so.
void withNoEngine()
{
    Session session;
    session.addTrack(Kind::editable);
    SessionMixer mixer(session);
    bool told = false;
    const auto id = mixer.addReference(scratch().getChildFile("first.wav"), [&](bool ok) { told = !ok; });
    CHECK(told && !mixer.isReading() && mixer.status(id) == Status::none);
    mixer.sync();
    mixer.sessionReplaced();
    mixer.setGainDb(id, -3.0f);
    CHECK(session.find(id)->gainDb == -3.0f); // the session still takes what is set
}

// --- Leads put aside (multi-lead plan, stage 3) ----------------------------

// A second lead beside the rig's voice.
juce::String secondLead(Rig& rig)
{
    const auto id = rig.session.addTrack(Kind::editable, {}, "B");
    rig.mixer.sync();
    return id;
}

bool sameAudio(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples())
        return false;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            if (a.getSample(ch, i) != b.getSample(ch, i))
                return false;
    return true;
}

// 9. A lead put aside at the device's rate: a layer at once, at its level
// plus its project's own volume; as heard as its track says.
void aLeadAtTheDeviceRate()
{
    Rig rig;
    const auto b = secondLead(rig);
    rig.mixer.setGainDb(b, -4.0f);
    const auto audio = tone(1, kRate, 440.0, 0.2);
    rig.mixer.setLeadAudio(b, audio, kRate, -2.5f);
    CHECK(rig.engine.hasLayer(b) && rig.engine.getLayerRate(b) == kRate);
    CHECK(rig.mixer.status(b) == Status::ready);
    CHECK(std::abs(rig.engine.getLayerGainDb(b) - (-4.0f - 2.5f)) < 1.0e-4f);
    CHECK(rig.engine.isLayerAudible(b));
    rig.mixer.setMuted(b, true);
    CHECK(!rig.engine.isLayerAudible(b) && rig.engine.isVoiceAudible());

    // The lead on the canvas is never a layer.
    const auto voice = rig.session.firstEditable()->id;
    rig.mixer.setLeadAudio(voice, audio, kRate, 0.0f);
    CHECK(!rig.engine.hasLayer(voice) && rig.mixer.status(voice) == Status::none);

    // A sync keeps the lead's layer; the track taken away takes it.
    rig.mixer.sync();
    CHECK(rig.engine.hasLayer(b));
    rig.mixer.removeTrack(b);
    CHECK(!rig.engine.hasLayer(b) && rig.mixer.status(b) == Status::none);
}

// 10. At another rate: brought to the device's on the loader's thread, not
// heard until then, the same as converting it directly.
void aLeadAtAnotherRate()
{
    Rig rig;
    const auto b = secondLead(rig);
    const auto audio = tone(1, 44100, 440.0, 0.2, 44100);
    rig.mixer.setLeadAudio(b, audio, 44100, 0.0f);
    CHECK(rig.mixer.status(b) == Status::loading && !rig.engine.hasLayer(b) && rig.mixer.isReading());
    wait(rig.mixer);
    CHECK(rig.mixer.status(b) == Status::ready && rig.engine.getLayerRate(b) == kRate);
    rig.mixer.setGainDb(b, 0.0f);
    rig.engine.setVoiceAudible(false); // after: a level set applies the voice's too
    rig.engine.seek(0.0);
    rig.engine.play();
    const auto out = playBlocks(rig.engine, 10);
    rig.engine.stop();
    const auto expected = referenceaudio::toRate(audio, 44100, kRate);
    for (int i = 0; i < out.getNumSamples(); ++i)
        CHECK(std::abs(out.getSample(0, i) - expected.getSample(0, i)) < 1.0e-6f);
}

// 11. The other lead becomes the voice: the engine's voice takes its level,
// mute and solo; the lead put aside its own.
void theVoiceChanges()
{
    Rig rig;
    const auto a = rig.session.firstEditable()->id;
    const auto b = secondLead(rig);
    rig.mixer.setGainDb(a, -1.0f);
    rig.mixer.setGainDb(b, -7.0f);
    CHECK(std::abs(rig.engine.getVoiceGainDb() + 1.0f) < 1.0e-4f);
    // As the window switches: B on the canvas, A put aside.
    rig.mixer.setVoiceTrack(b);
    rig.mixer.clearLeadAudio(b);
    rig.mixer.setLeadAudio(a, tone(1, kRate, 220.0, 0.3), kRate, 1.5f);
    CHECK(rig.mixer.getVoiceTrack() == b);
    CHECK(std::abs(rig.engine.getVoiceGainDb() + 7.0f) < 1.0e-4f);
    CHECK(std::abs(rig.engine.getLayerGainDb(a) - (-1.0f + 1.5f)) < 1.0e-4f);
    rig.mixer.setMuted(b, true);
    CHECK(!rig.engine.isVoiceAudible() && rig.engine.isLayerAudible(a));
    rig.mixer.setMuted(b, false);
    // Solo one lead: the other (voice or layer) and the references are not heard.
    const auto band = rig.mixer.addReference(writeWav("lead band.wav", tone(2, kRate, 330.0, 0.2)));
    wait(rig.mixer);
    rig.mixer.setSolo(a, true);
    CHECK(rig.engine.isLayerAudible(a) && !rig.engine.isVoiceAudible() && !rig.engine.isLayerAudible(band));
    rig.mixer.setSolo(a, false);
    rig.mixer.setSolo(b, true);
    CHECK(!rig.engine.isLayerAudible(a) && rig.engine.isVoiceAudible() && !rig.engine.isLayerAudible(band));
    rig.mixer.setSolo(b, false);
    // A sync with B as the voice: A's layer stays, B has none.
    rig.mixer.sync();
    CHECK(rig.engine.hasLayer(a) && !rig.engine.hasLayer(b));
}

// 12. The key check: "the voice too" plays the voice and every lead put
// aside; off, none of them. Over, each as its track says.
void theKeyCheckHearsTheLeads()
{
    Rig rig;
    const auto b = secondLead(rig);
    rig.mixer.setLeadAudio(b, tone(1, kRate, 440.0, 0.2), kRate, 0.0f);
    const auto band = rig.mixer.addReference(writeWav("check band.wav", tone(2, kRate, 330.0, 0.2)));
    const auto guide = rig.mixer.addReference(writeWav("check guide.wav", tone(1, kRate, 550.0, 0.2)));
    wait(rig.mixer);
    rig.mixer.setMuted(b, true);
    rig.mixer.audition(band, false);
    CHECK(!rig.engine.isVoiceAudible() && !rig.engine.isLayerAudible(b));
    CHECK(rig.engine.isLayerAudible(band) && !rig.engine.isLayerAudible(guide));
    rig.mixer.audition(band, true);
    CHECK(rig.engine.isVoiceAudible() && rig.engine.isLayerAudible(b)); // muted or not
    CHECK(rig.engine.isLayerAudible(band) && !rig.engine.isLayerAudible(guide));
    rig.mixer.endAudition();
    CHECK(rig.engine.isVoiceAudible() && !rig.engine.isLayerAudible(b) && rig.engine.isLayerAudible(guide));
}

// 13. The device changes rate: the window is asked once for the leads'
// audio; what the engine holds at the old rate is not played until then.
void theLeadsAtANewRate()
{
    Rig rig;
    rig.engine.onDeviceRateChanged = [&](int) { rig.mixer.deviceRateChanged(); };
    const auto b = secondLead(rig);
    int asked = 0;
    rig.mixer.onLeadAudioNeeded = [&] { ++asked; };
    rig.mixer.setLeadAudio(b, tone(1, kRate, 440.0, 0.2), kRate, 0.0f);
    rig.engine.prepareToPlay(kBlock, 44100.0);
    rig.engine.convertForDeviceRate();
    CHECK(asked == 1);
    CHECK(rig.engine.getLayerRate(b) != rig.engine.getDeviceRate());
    // Given again, at the new rate.
    rig.mixer.setLeadAudio(b, tone(1, 44100, 440.0, 0.2, 44100), 44100, 0.0f);
    CHECK(rig.engine.getLayerRate(b) == 44100 && rig.mixer.status(b) == Status::ready);
}

// 14. The loader brings audio in memory to a rate, as a file's.
void theLoaderConvertsAudio()
{
    ReferenceAudioLoader loader;
    const auto audio = tone(2, 44100, 440.0, 0.2, 44100);
    std::shared_ptr<referenceaudio::Loaded> got;
    loader.request("x", audio, 44100, kRate, [&](std::shared_ptr<referenceaudio::Loaded> loaded) { got = loaded; });
    for (int tries = 0; tries < 2000 && got == nullptr; ++tries)
    {
        juce::Thread::sleep(5);
        loader.deliverFinished();
    }
    CHECK(got != nullptr && got->ok() && got->rate == kRate);
    CHECK(got->fileRate == 44100 && got->fileChannels == 2 && got->fileSamples == 44100);
    CHECK(sameAudio(got->audio, referenceaudio::toRate(audio, 44100, kRate)));
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    scratch().deleteRecursively();
    aTrackAdded();
    levelsMuteAndSolo();
    aSessionOpened();
    aFileChosen();
    goneWhileItWasRead();
    theDeviceChangesRate();
    withNoEngine();
    aPlaceForAFile();
    whatTheKeyCheckHears();
    aLeadAtTheDeviceRate();
    aLeadAtAnotherRate();
    theVoiceChanges();
    theKeyCheckHearsTheLeads();
    theLeadsAtANewRate();
    theLoaderConvertsAudio();
    scratch().deleteRecursively();
    std::printf("SessionMixerTests: all passed\n");
    return 0;
}
