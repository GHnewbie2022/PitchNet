#pragma once

#include "../JuceHeader.h"
#include "SongKey.h"
#include "SongLocators.h"
#include "SongSettings.h"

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
    bool showNotes = true; // a lead: its notes drawn faintly while another is edited

    bool isEditable() const { return kind == Kind::editable; }
    bool isReference() const { return kind == Kind::reference; }
    bool hasFile() const { return file != juce::File{}; }

    bool operator==(const SessionTrack& other) const
    {
        return id == other.id && kind == other.kind && name == other.name && file == other.file &&
               sampleRate == other.sampleRate && channels == other.channels && samples == other.samples &&
               aligned == other.aligned && gainDb == other.gainDb && muted == other.muted &&
               solo == other.solo && colour == other.colour && showNotes == other.showNotes;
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
 * Editable tracks (the leads) come first; there may be any number of them,
 * the canvas editing one at a time. The song's key (SongKey) is the
 * session's, one for every lead: each lead's Project keeps a copy in frames
 * of its own recording (songkey, SongKeyEdits.h). Which lead was edited
 * last is kept too, for the file to open on it again - not as content: a
 * switch is no change to save.
 */
class Session
{
public:
    static constexpr float kEditableDefaultDb = 0.0f;
    static constexpr float kReferenceDefaultDb = -6.0f;
    // 16 colours, of low saturation (the user, 2026-11-28); the first, white,
    // is the accompaniment's (setAccompaniment), the others the tracks'.
    static constexpr int kColourCount = 16;
    static constexpr int kAccompanimentColour = 1;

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
    const SessionTrack* firstEditable() const
    {
        for (const auto& track : tracks)
            if (track.isEditable())
                return &track;
        return nullptr;
    }

    SessionTrack* firstEditable()
    {
        for (auto& track : tracks)
            if (track.isEditable())
                return &track;
        return nullptr;
    }

    int editableCount() const
    {
        return static_cast<int>(std::count_if(tracks.begin(), tracks.end(),
                                              [](const SessionTrack& t) { return t.isEditable(); }));
    }

    /** The editable tracks' ids, in the list's order. */
    std::vector<juce::String> editableIds() const
    {
        std::vector<juce::String> ids;
        for (const auto& track : tracks)
            if (track.isEditable())
                ids.push_back(track.id);
        return ids;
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

    /** A track put back where it was (a removal undone): at `index` in the
     *  list, the leads still first. Nothing if its id is taken. */
    bool insertTrack(SessionTrack track, int index)
    {
        if (track.id.isEmpty() || indexOf(track.id) >= 0)
            return false;
        const int leads = editableCount();
        int at = juce::jlimit(0, static_cast<int>(tracks.size()), index);
        at = track.isEditable() ? std::min(at, leads) : std::max(at, leads);
        tracks.insert(tracks.begin() + at, std::move(track));
        return true;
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
        if (activeTrackId == id)
            activeTrackId.clear();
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

    /** The accompaniment chosen (the list's menu, a file picked as one, the
     *  wizard's): as setInstrumental, and white - the colour the
     *  accompaniment always starts in (the user, 2026-11-28); the user can
     *  give it another after. A project opened keeps the colour it saved. */
    bool setAccompaniment(const juce::String& id)
    {
        if (!setInstrumental(id))
            return false;
        if (auto* track = find(id))
            track->colour = kAccompanimentColour;
        return true;
    }

    /** A track's colour (1..kColourCount), chosen by the user. */
    bool setColour(const juce::String& id, int colour)
    {
        auto* track = find(id);
        if (track == nullptr || colour < 1 || colour > kColourCount)
            return false;
        track->colour = colour;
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

    /** The song's key: one for every lead (SongKey.h). */
    const SongKey& getKey() const { return key; }
    void setKey(SongKey newKey) { key = std::move(newKey); }

    /** The A4 reference, tempo, time signature and grid: one for every lead. */
    const SongSettings& getSettings() const { return settings; }
    void setSettings(SongSettings newSettings) { settings = newSettings; }

    /** The project's length in seconds on the timeline, as the user set it;
     *  0: as long as what is in it (the accompaniment, the leads). */
    double getLengthSeconds() const { return lengthSeconds; }

    /** The left and right locators and the cycle: one pair for every lead. */
    const SongLocators& getLocators() const { return locators; }
    void setLocators(SongLocators newLocators) { locators = newLocators; }
    void setLengthSeconds(double seconds) { lengthSeconds = std::max(0.0, seconds); }

    /** The lead edited last: what the file opens on. Only an editable track
     *  of this session can be it; an empty id says none. */
    bool setActiveTrack(const juce::String& id)
    {
        if (id.isEmpty())
        {
            activeTrackId.clear();
            return true;
        }
        const auto* track = find(id);
        if (track == nullptr || !track->isEditable())
            return false;
        activeTrackId = id;
        return true;
    }
    const juce::String& getActiveTrackId() const { return activeTrackId; }

    /** The session's own file; none until it is saved. */
    const juce::File& getFile() const { return file; }
    void setFile(const juce::File& newFile) { file = newFile; }

    /** The tracks, in order, the accompaniment and the key: not where the
     *  session is saved, nor which lead was edited last. */
    bool sameContentAs(const Session& other) const
    {
        return tracks == other.tracks && instrumentalId == other.instrumentalId && key == other.key &&
               settings == other.settings && lengthSeconds == other.lengthSeconds && locators == other.locators;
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
    // gives its colour back, and no counter needs keeping. White is left to
    // the accompaniment.
    int nextColour() const
    {
        int best = kAccompanimentColour + 1, bestCount = -1;
        for (int colour = kAccompanimentColour + 1; colour <= kColourCount; ++colour)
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
    juce::String activeTrackId;
    SongKey key;
    SongSettings settings;
    double lengthSeconds = 0.0;
    SongLocators locators;
    juce::File file;
};
