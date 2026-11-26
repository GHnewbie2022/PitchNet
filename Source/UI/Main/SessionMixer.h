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
        none,    // no file (or an editable track: its audio is the project's)
        loading, // being read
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

    void setGainDb(const juce::String& id, float dB);
    void setMuted(const juce::String& id, bool muted);
    void setSolo(const juce::String& id, bool solo);

    /**
     * Heard for the moment as the wizard's key check asks, whatever the
     * tracks' mute and solo say: of the reference tracks the one named alone
     * (none, with an empty id), each at its own level; the voice or not.
     * The session is not touched. endAudition() puts back what it says.
     */
    void audition(const juce::String& onlyReferenceId, bool voiceToo);
    void endAudition();
    bool isAuditioning() const { return auditioning; }

    /** The device runs at another rate: what the engine holds is read again for it. */
    void deviceRateChanged();

    Status status(const juce::String& id) const;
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
    };

    void read(const juce::String& id, const juce::File& file, Reading how, Done done);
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
    ReferenceAudioLoader loader; // last: its thread ends before the rest goes

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SessionMixer)
};
