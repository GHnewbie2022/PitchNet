#pragma once

#include "../JuceHeader.h"

#include <algorithm>
#include <vector>

/**
 * One track of a session (spec section 15, the track list).
 *
 *   editable   a voice that is tuned: its file is a track file (.pitchnet),
 *              the same file the plug-in opens. Empty until it is saved.
 *   reference  audio that is only heard beside it - an accompaniment, the
 *              original singer, a demo. Its file is the audio itself, linked.
 *
 * What a reference track's file read as when it was linked (rate, channels,
 * length) is kept so that a file changed since is noticed; `aligned` is the
 * user's word that it starts where the voice does, asked once a file.
 */
struct SessionTrack
{
    enum class Kind { editable, reference };

    juce::String id; // fixed for the track's life: what the export, the wizard and the engine name it by
    Kind kind = Kind::reference;
    juce::String name;
    juce::File file;

    int sampleRate = 0; // reference only: the file as it read when it was linked
    int channels = 0;
    juce::int64 samples = 0;
    bool aligned = false; // reference only

    float gainDb = 0.0f; // -60 (silent) to +12
    bool muted = false;
    bool solo = false;
    int colour = 0; // 1..Session::kColourCount, given as the track is made

    bool isEditable() const { return kind == Kind::editable; }
    bool isReference() const { return kind == Kind::reference; }
    bool hasFile() const { return file != juce::File{}; }

    bool operator==(const SessionTrack& other) const
    {
        return id == other.id && kind == other.kind && name == other.name && file == other.file &&
               sampleRate == other.sampleRate && channels == other.channels && samples == other.samples &&
               aligned == other.aligned && gainDb == other.gainDb && muted == other.muted &&
               solo == other.solo && colour == other.colour;
    }
    bool operator!=(const SessionTrack& other) const { return !(*this == other); }
};

/**
 * The tracks of what is open in the standalone, in the order the list shows
 * them, and which reference track the wizard finds the key from.
 *
 * The session holds links and levels, no audio and no notes: an editable
 * track's notes are its Project, in its own file. Which track is selected,
 * and whether a track's file is being read or was not found, are the
 * window's and are not kept here.
 *
 * Editable tracks come first. One at most is made for now (the canvas edits
 * one Project); the model and the file do not count on that.
 */
class Session
{
public:
    static constexpr float kEditableDefaultDb = 0.0f;
    static constexpr float kReferenceDefaultDb = -6.0f;
    static constexpr int kColourCount = 8;

    const std::vector<SessionTrack>& getTracks() const { return tracks; }
    bool isEmpty() const { return tracks.empty(); }

    int indexOf(const juce::String& id) const
    {
        for (size_t i = 0; i < tracks.size(); ++i)
            if (tracks[i].id == id)
                return static_cast<int>(i);
        return -1;
    }

    const SessionTrack* find(const juce::String& id) const
    {
        const int index = indexOf(id);
        return index >= 0 ? &tracks[static_cast<size_t>(index)] : nullptr;
    }

    SessionTrack* find(const juce::String& id)
    {
        const int index = indexOf(id);
        return index >= 0 ? &tracks[static_cast<size_t>(index)] : nullptr;
    }

    /** The first editable track, or none. */
    const SessionTrack* editable() const
    {
        for (const auto& track : tracks)
            if (track.isEditable())
                return &track;
        return nullptr;
    }

    SessionTrack* editable()
    {
        for (auto& track : tracks)
            if (track.isEditable())
                return &track;
        return nullptr;
    }

    int referenceCount() const
    {
        return static_cast<int>(std::count_if(tracks.begin(), tracks.end(),
                                              [](const SessionTrack& t) { return t.isReference(); }));
    }

    /**
     * A new track: an editable one after the editable tracks there are, a
     * reference one at the end. With no name given it takes its file's
     * (without the extension). Returns its id.
     */
    juce::String addTrack(SessionTrack::Kind kind, const juce::File& file = {}, juce::String name = {})
    {
        SessionTrack track;
        track.id = newId();
        track.kind = kind;
        track.file = file;
        track.name = name.isNotEmpty() ? name : file.getFileNameWithoutExtension();
        track.gainDb = kind == SessionTrack::Kind::editable ? kEditableDefaultDb : kReferenceDefaultDb;
        track.colour = nextColour();
        const auto id = track.id;
        if (kind == SessionTrack::Kind::editable)
        {
            auto firstReference = std::find_if(tracks.begin(), tracks.end(),
                                               [](const SessionTrack& t) { return t.isReference(); });
            tracks.insert(firstReference, std::move(track));
        }
        else
        {
            tracks.push_back(std::move(track));
        }
        return id;
    }

    /** The track goes; the wizard's accompaniment with it, if it was that. */
    bool removeTrack(const juce::String& id)
    {
        const int index = indexOf(id);
        if (index < 0)
            return false;
        tracks.erase(tracks.begin() + index);
        if (instrumentalId == id)
            instrumentalId.clear();
        return true;
    }

    /**
     * The reference track the wizard finds the key from. Only a reference
     * track of this session can be it; an empty id says there is none.
     */
    bool setInstrumental(const juce::String& id)
    {
        if (id.isEmpty())
        {
            instrumentalId.clear();
            return true;
        }
        const auto* track = find(id);
        if (track == nullptr || !track->isReference())
            return false;
        instrumentalId = id;
        return true;
    }

    const juce::String& getInstrumentalId() const { return instrumentalId; }
    const SessionTrack* instrumental() const { return instrumentalId.isEmpty() ? nullptr : find(instrumentalId); }

    /**
     * Whether a track is heard: not muted, and - once any track is soloed -
     * soloed itself. A track both soloed and muted is not heard.
     */
    bool isAudible(const SessionTrack& track) const
    {
        if (track.muted)
            return false;
        const bool anySolo = std::any_of(tracks.begin(), tracks.end(),
                                         [](const SessionTrack& t) { return t.solo; });
        return !anySolo || track.solo;
    }

    /** The session's own file; none until it is saved. */
    const juce::File& getFile() const { return file; }
    void setFile(const juce::File& newFile) { file = newFile; }

    /** The tracks, in order, and the accompaniment: not where the session is saved. */
    bool sameContentAs(const Session& other) const
    {
        return tracks == other.tracks && instrumentalId == other.instrumentalId;
    }

private:
    friend class SessionSerializer; // reads the tracks back as they were written

    juce::String newId() const
    {
        for (;;)
        {
            const auto candidate = juce::Uuid().toString().substring(0, 8);
            if (indexOf(candidate) < 0)
                return candidate;
        }
    }

    // The colour fewest tracks have, the lowest of those: a track removed
    // gives its colour back, and no counter needs keeping.
    int nextColour() const
    {
        int best = 1, bestCount = -1;
        for (int colour = 1; colour <= kColourCount; ++colour)
        {
            const int count = static_cast<int>(std::count_if(
                tracks.begin(), tracks.end(), [colour](const SessionTrack& t) { return t.colour == colour; }));
            if (bestCount < 0 || count < bestCount)
            {
                best = colour;
                bestCount = count;
            }
        }
        return best;
    }

    std::vector<SessionTrack> tracks;
    juce::String instrumentalId;
    juce::File file;
};
