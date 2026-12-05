#pragma once

#include "../../Audio/AudioEngine.h"
#include "../../Audio/ReferenceAudio.h"
#include "../../JuceHeader.h"
#include "../../Models/Session.h"

#include <functional>
#include <map>
#include <vector>

/**
 * A session's tracks as the playback engine plays them (spec section 15, the
 * track list; standalone only): each reference track read off the message
 * thread (ReferenceAudio.h) and given to the engine as a layer under the
 * track's id; every track's level, mute and solo; and whether each track's
 * file is being read, is ready, or was not found.
 *
 * It holds no window and shows nothing: the window gives it what the user
 * did and is told when there is something to show, so that all of this is
 * tested with the calls the App makes.
 *
 * The leads (editable tracks): the one on the canvas is the engine's own
 * voice (its project's audio, the window's to give); every other lead the
 * window has put aside is given here as audio and played as a layer under
 * its track's id, at its track's level plus its project's own volume - so a
 * lead sounds the same edited or not (multi-lead plan, section 2.4).
 *
 * A file the session links is read as it is opened; one not found leaves
 * its track in place, marked missing. A file the user chooses is the
 * track's only once it has been read: one that cannot be read changes
 * nothing (a track added for it is taken away again).
 *
 * For the message thread.
 */
class SessionMixer
{
public:
    enum class Status
    {
        none,    // no file; a lead with no layer (the one on the canvas, or one not given)
        loading, // being read (a lead: brought to the device's rate)
        ready,   // the engine has it
        missing  // linked, and could not be read
    };

    using Done = std::function<void(bool)>;

    explicit SessionMixer(Session& sessionToPlay);

    /** The engine the tracks are played by. None: nothing is read or played. */
    void setEngine(AudioEngine* engineToUse);

    /** The session was replaced whole (another opened, a new one): what the
     *  engine held is let go, and the new session's tracks are read. */
    void sessionReplaced();

    /** The session as it is, to the engine: levels, mute and solo; reference
     *  tracks not read yet are read; layers whose track is gone are let go. */
    void sync();

    /** A new reference track for a file the user chose; returns its id at
     *  once. It is read; if it cannot be, the track is taken away again. */
    juce::String addReference(const juce::File& file, Done done = {});

    /** Another file for a reference track, the user's choice. The track
     *  takes it once it has been read, and is then not known to be aligned;
     *  if it cannot be read the track keeps what it had. */
    void replaceReference(const juce::String& id, const juce::File& file, Done done = {});

    /** Where a reference track's file is now, when it was not found where
     *  the session said. As replaceReference, but a file that reads as the
     *  one linked did (rate, channels, length) is taken for the same audio:
     *  what was said of its alignment stays. */
    void relocateReference(const juce::String& id, const juce::File& file, Done done = {});

    /** A new reference track with no file yet - a place for one. Returns its id. */
    juce::String addEmptyReference();

    void removeTrack(const juce::String& id);

    /** Which lead is the engine's voice (the one on the canvas): its level,
     *  mute and solo are the voice's. None given: the first lead. */
    void setVoiceTrack(const juce::String& id);
    const juce::String& getVoiceTrack() const { return voiceTrackId; }

    /** A lead put aside: its audio (the recording with its edits, at the
     *  recording's rate), played as a layer. `projectVolumeDb` is its
     *  project's own volume, added to the track's level. At another rate
     *  than the device's it is brought to it on the loader's thread first,
     *  and not heard until then. */
    void setLeadAudio(const juce::String& id, juce::AudioBuffer<float> audio, int rate, float projectVolumeDb);
    /** The lead's layer goes (it is on the canvas now, or gone). */
    void clearLeadAudio(const juce::String& id);

    /** The leads put aside have to be given again (the device changed rate):
     *  the window gives each its audio (setLeadAudio). */
    std::function<void()> onLeadAudioNeeded;

    /** What is heard of the leads, for the log: which is the voice and, for
     *  each lead put aside, its layer - there or not, heard, level, rate
     *  against the device's - and the status here. */
    juce::String describeLeads() const;

    void setGainDb(const juce::String& id, float dB);
    void setMuted(const juce::String& id, bool muted);
    void setSolo(const juce::String& id, bool solo);

    /**
     * Heard for the moment as the wizard's key check asks, whatever the
     * tracks' mute and solo say: of the reference tracks the one named alone
     * (none, with an empty id), each at its own level; the voice and every
     * lead put aside, or none of them.
     * The session is not touched. endAudition() puts back what it says.
     */
    void audition(const juce::String& onlyReferenceId, bool voiceToo);
    void endAudition();
    bool isAuditioning() const { return auditioning; }

    /** The device runs at another rate: what the engine holds is read again for it. */
    void deviceRateChanged();

    Status status(const juce::String& id) const;
    /** How full a reference track's audio read (RMS of the whole file); 0
     *  until it is read. */
    double rmsOf(const juce::String& id) const;
    /** A reference track's envelope as read (referenceaudio::kPeaksPerSecond
     *  a second); empty until it is. */
    const std::vector<float>& peaksOf(const juce::String& id) const;
    /** Its lowest and highest samples (referenceaudio::detailOf); empty until read. */
    const std::vector<float>& detailOf(const juce::String& id) const;
    bool isReading() const;

    /** A track's status changed, or a track came or went: show it. Not told
     *  of what the caller did itself (a level, mute, solo). */
    std::function<void()> onChanged;
    /** A file the user chose could not be read (told when no `done` was given). */
    std::function<void(const juce::File&)> onUnreadable;
    /** Linked files that were not found, told once when the reading is over. */
    std::function<void(const std::vector<juce::String>&)> onMissing;

    /** Hands back what has been read (tests have no message loop). */
    void deliverFinished() { loader.deliverFinished(); }

private:
    enum class Reading { linked, added, replacing, relocating };
    struct Entry
    {
        Status status = Status::none;
        juce::File file;       // what the engine holds, or what could not be read
        bool missingTold = false;
        double rms = 0.0;
        std::vector<float> peaks; // referenceaudio::Loaded::peaks
        std::vector<float> detail; // referenceaudio::Loaded::detail
    };

    struct Lead
    {
        Status status = Status::none;
        float projectVolumeDb = 0.0f;
    };

    void read(const juce::String& id, const juce::File& file, Reading how, Done done);
    void leadConverted(const juce::String& id, std::shared_ptr<referenceaudio::Loaded> loaded);
    const SessionTrack* voiceTrack() const;
    void answered(const juce::String& id, const juce::File& file, Reading how, const Done& done,
                  std::shared_ptr<referenceaudio::Loaded> loaded);
    void applyLevels();
    bool heard(const SessionTrack& track) const;
    void tellOfMissing();
    void changed();

    Session& session;
    AudioEngine* engine = nullptr;
    bool auditioning = false;
    juce::String auditionId;
    bool auditionVoice = true;
    std::map<juce::String, Entry> entries;
    std::map<juce::String, Lead> leads; // the leads put aside
    juce::String voiceTrackId;
    ReferenceAudioLoader loader; // last: its thread ends before the rest goes

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SessionMixer)
};
