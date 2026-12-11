#include "../Utils/NoteAmplitude.h"
#include "ProjectSerializer.h"
#include "../Audio/BreathSibilanceAnalysis.h"
#include "../Audio/RecordingChange.h"
#include "../Audio/Synthesis/WarpedSource.h"
#include "../Utils/Constants.h"
#include "../Utils/FryNoteCuts.h"
#include "../Utils/MelSpectrogram.h"
#include "../Utils/PitchCurveProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <cstring>

namespace
{
// A float array written as its bits (floatArrayToString); text without it
// is the values written out, as projects were saved before 2026-12-08.
constexpr const char* kBinaryFloatsPrefix = "f32:";
constexpr std::uint32_t kProjectArchiveMagic = 0x504E4152u; // PNAR
// 11: the warp layer. Archives before it are refused (see FORMAT_VERSION).
constexpr int kProjectArchiveVersion = 11;
constexpr int kFirstWarpProjectArchiveVersion = 11;
thread_local bool lastLoadLegacy = false;
// Progress of the loadFromFile running on this thread: the callback and the
// share of the whole load the current step covers. Unset outside a load.
struct LoadProgress {
    const std::function<void(double)>* callback = nullptr;
    double from = 0.0, to = 0.0;
    void step(double newFrom, double newTo) { from = newFrom; to = newTo; report(0.0); }
    void report(double fraction) const {
        if (callback && *callback) (*callback)(from + (to - from) * fraction);
    }
};
thread_local LoadProgress loadProgress;
constexpr int kProjectArchiveHasOriginalWaveform = 1 << 0;
constexpr int kProjectArchiveHasMelSpectrogram = 1 << 1;
constexpr int kProjectArchiveHasRenderedWaveform = 1 << 2;

juce::var writeMidiReference(const MidiReference::State& state)
{
    auto* guide = new juce::DynamicObject();
    guide->setProperty("filename", state.guide->filename);
    guide->setProperty("visible", state.visible);
    guide->setProperty("selectedTrack", state.guide->tracks[state.selectedTrack].number);

    juce::Array<juce::var> tracks;
    for (const auto& track : state.guide->tracks)
    {
        auto* trackObject = new juce::DynamicObject();
        trackObject->setProperty("number", track.number);
        trackObject->setProperty("name", track.name);
        juce::Array<juce::var> notes;
        for (const auto& note : track.notes)
            notes.add(juce::Array<juce::var>{ note.startSeconds, note.endSeconds, note.midiPitch });
        trackObject->setProperty("notes", std::move(notes));
        tracks.add(trackObject);
    }
    guide->setProperty("tracks", std::move(tracks));
    return guide;
}

MidiReference::State readMidiReference(const juce::var& value)
{
    const auto tracks = value.getProperty("tracks", {});
    const auto* trackArray = tracks.getArray();
    if (!trackArray)
        return {};

    auto guide = std::make_shared<MidiReference::Guide>();
    guide->filename = value.getProperty("filename", {}).toString();
    const int selectedNumber = value.getProperty("selectedTrack", 0);
    size_t selectedTrack = 0;
    for (const auto& trackValue : *trackArray)
    {
        const int number = trackValue.getProperty("number", 0);
        const auto notes = trackValue.getProperty("notes", {});
        const auto* noteArray = notes.getArray();
        if (number <= 0 || !noteArray)
            continue;

        MidiReference::Track track{ number, trackValue.getProperty("name", {}).toString(), {} };
        track.notes.reserve(static_cast<size_t>(noteArray->size()));
        for (const auto& noteValue : *noteArray)
        {
            const auto* fields = noteValue.getArray();
            if (!fields || fields->size() != 3)
                continue;

            const auto isNumber = [](const juce::var& field)
            {
                return field.isInt() || field.isInt64() || field.isDouble();
            };
            const auto& startField = fields->getReference(0);
            const auto& endField = fields->getReference(1);
            const auto& pitchField = fields->getReference(2);
            if (!isNumber(startField) || !isNumber(endField) || !pitchField.isInt())
                continue;

            const double start = startField;
            const double end = endField;
            const int pitch = pitchField;
            if (std::isfinite(start) && std::isfinite(end) && start >= 0.0 && end > start
                && juce::isPositiveAndBelow(pitch, 128))
                track.notes.push_back({ start, end, pitch });
        }

        if (track.notes.empty())
            continue;
        if (number == selectedNumber)
            selectedTrack = guide->tracks.size();
        guide->tracks.push_back(std::move(track));
    }

    if (guide->tracks.empty())
        return {};

    return { std::move(guide), selectedTrack, static_cast<bool>(value.getProperty("visible", false)) };
}

bool writeString(juce::OutputStream& out, const juce::String& text)
{
    const auto bytes = text.getNumBytesAsUTF8();
    return out.writeInt64(static_cast<juce::int64>(bytes)) &&
           out.write(text.toRawUTF8(), bytes);
}

juce::String readString(juce::InputStream& in)
{
    const auto bytes = in.readInt64();
    if (bytes < 0 || bytes > std::numeric_limits<int>::max())
        return {};

    juce::MemoryBlock data(static_cast<size_t>(bytes));
    if (bytes > 0 && in.read(data.getData(), static_cast<int>(bytes)) != bytes)
        return {};

    return juce::String(
        juce::CharPointer_UTF8(static_cast<const char*>(data.getData())),
        static_cast<size_t>(bytes));
}

bool writeFloatVector(juce::OutputStream& out, const std::vector<float>& values)
{
    if (!out.writeInt64(static_cast<juce::int64>(values.size())))
        return false;
    if (values.empty())
        return true;
    return out.write(values.data(), values.size() * sizeof(float));
}

bool readFloatVector(juce::InputStream& in, std::vector<float>& values)
{
    const auto count = in.readInt64();
    if (count < 0 || count > std::numeric_limits<int>::max())
        return false;

    values.resize(static_cast<size_t>(count));
    if (values.empty())
        return true;

    const auto bytes = static_cast<int>(values.size() * sizeof(float));
    return in.read(values.data(), bytes) == bytes;
}

bool writeBoolVector(juce::OutputStream& out, const std::vector<bool>& values)
{
    if (!out.writeInt64(static_cast<juce::int64>(values.size())))
        return false;

    for (bool value : values)
        if (!out.writeByte(value ? 1 : 0))
            return false;
    return true;
}

bool readBoolVector(juce::InputStream& in, std::vector<bool>& values)
{
    const auto count = in.readInt64();
    if (count < 0 || count > std::numeric_limits<int>::max())
        return false;

    values.assign(static_cast<size_t>(count), false);
    for (size_t i = 0; i < values.size(); ++i)
        values[i] = in.readByte() != 0;
    return true;
}

bool writeAudioBuffer(juce::OutputStream& out,
                      const juce::AudioBuffer<float>& buffer)
{
    if (!out.writeInt(buffer.getNumChannels()) ||
        !out.writeInt(buffer.getNumSamples()))
        return false;

    const auto bytes = static_cast<size_t>(buffer.getNumSamples()) *
                       sizeof(float);
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        if (bytes > 0 && !out.write(buffer.getReadPointer(ch), bytes))
            return false;
    return true;
}

bool readAudioBuffer(juce::InputStream& in, juce::AudioBuffer<float>& buffer)
{
    const int channels = in.readInt();
    const int samples = in.readInt();
    if (channels < 0 || samples < 0)
        return false;

    buffer.setSize(channels, samples, false, false, true);
    buffer.clear();
    const auto bytes = static_cast<size_t>(samples) * sizeof(float);
    for (int ch = 0; ch < channels; ++ch)
        if (bytes > 0 &&
            in.read(buffer.getWritePointer(ch), static_cast<int>(bytes)) !=
                static_cast<int>(bytes))
            return false;
    return true;
}

bool readMel(juce::InputStream& in, std::vector<std::vector<float>>& mel)
{
    const auto frames = in.readInt64();
    if (frames < 0 || frames > std::numeric_limits<int>::max())
        return false;

    mel.resize(static_cast<size_t>(frames));
    for (auto& frame : mel)
        if (!readFloatVector(in, frame))
            return false;
    return true;
}
} // namespace

bool ProjectSerializer::lastLoadWasLegacy() { return lastLoadLegacy; }

bool ProjectSerializer::saveToFile(const Project& project, const juce::File& file) {
    // With its recording known (a fingerprint) the document links it and
    // keeps only the rendered edits (spec Q11); without, it embeds the audio
    // and the analysis caches so it reopens without the source.
    auto json = toSavedJson(project);
    auto jsonString = juce::JSON::toString(json, true); // Pretty print

    return file.replaceWithText(jsonString);
}

juce::var ProjectSerializer::toSavedJson(const Project& project) {
    return toJson(project, true, true);
}

bool ProjectSerializer::loadFromFile(Project& project, const juce::File& file) {
    return loadFromFile(project, file, {});
}

bool ProjectSerializer::loadFromFile(Project& project, const juce::File& file,
                                     const std::function<void(double)>& onProgress) {
    // Shares follow the measured time of each step on a 4-minute song
    // (2026-11-19, 238 MB): read 4%, JSON parse 21%, the rest in fromJson.
    struct Scope {
        Scope(const std::function<void(double)>& cb) { loadProgress = {}; loadProgress.callback = &cb; }
        ~Scope() { loadProgress = {}; }
    } scope(onProgress);
    auto report = [&](double p) { if (onProgress) onProgress(p); };
    report(0.0);
    auto jsonString = file.loadFileAsString();
    if (jsonString.isEmpty())
        return false;
    report(0.04);

    auto json = juce::JSON::parse(jsonString);
    jsonString = {};
    if (!json.isObject())
        return false;
    report(0.25);

    if (!fromJson(project, json))
        return false;
    report(0.99);
    // Untouched notes show the recorded pitch over the base as it is now.
    PitchCurveProcessor::refitUntouchedCurves(project, 0,
                                              project.getAudioData().getNumFrames());
    project.setModified(false);
    return true;
}

juce::var ProjectSerializer::toJson(const Project& project,
                                    bool includeAnalysisCache,
                                    bool includePitchData) {
    auto* obj = new juce::DynamicObject();

    // Metadata
    obj->setProperty("formatVersion", FORMAT_VERSION);
    obj->setProperty("name", project.getName());
    obj->setProperty("audioPath", project.getFilePath().getFullPathName());
    obj->setProperty("audioSha256", project.getAudioSha256());

    obj->setProperty("uiWidth", project.uiWidth);
    obj->setProperty("uiHeight", project.uiHeight);
    obj->setProperty("thumbnailVisible", project.thumbnailVisible);
    if (project.viewSaved) {
        auto* view = new juce::DynamicObject();
        view->setProperty("scrollX", project.viewScrollX);
        view->setProperty("scrollY", project.viewScrollY);
        view->setProperty("pixelsPerSecond", project.viewPixelsPerSecond);
        view->setProperty("pixelsPerSemitone", project.viewPixelsPerSemitone);
        view->setProperty("playhead", project.playheadSeconds);
        obj->setProperty("view", juce::var(view));
    }

    // Audio settings
    obj->setProperty("sampleRate", project.getAudioData().sampleRate);
    obj->setProperty("timelineOffsetSeconds",
                     project.getAudioData().timelineOffsetSeconds);
    juce::Array<juce::var> regionRanges;
    for (const auto &[start, end] :
         project.getAudioData().playbackRegionRanges) {
        juce::Array<juce::var> range;
        range.add(start);
        range.add(end);
        regionRanges.add(range);
    }
    obj->setProperty("playbackRegionRanges", regionRanges);

    // The warp layer (a user edit): its length and anchors, in frames.
    {
        const auto &map = project.getAudioData().warpMap;
        auto *warpObject = new juce::DynamicObject();
        warpObject->setProperty("length", map.length());
        juce::Array<juce::var> anchors;
        for (const auto &anchor : map.anchors())
            anchors.add(juce::Array<juce::var>{anchor.source, anchor.destination});
        warpObject->setProperty("anchors", anchors);
        warpObject->setProperty("referenceFromRecording",
                                project.getAudioData().warpReferenceFromRecording);
        warpObject->setProperty("stretch", STRETCH_RULES);
        obj->setProperty("warp", juce::var(warpObject));
    }

    obj->setProperty("synth", SYNTH_RULES);

    // Tilts no longer move a note's centre (Note::getTiltMean).
    obj->setProperty("tiltKeepsCentre", true);

    // Curves drawn with the Pitch Shaper tool: anchor frames and the pitch each
    // replaced, as its difference from the drawn pitch.
    {
        juce::Array<juce::var> curves;
        for (const auto &curve : project.getDrawnCurves()) {
            auto *curveObject = new juce::DynamicObject();
            curveObject->setProperty("id", curve.id);
            juce::Array<juce::var> anchors;
            for (const int frame : curve.anchorFrames)
                anchors.add(frame);
            curveObject->setProperty("anchors", anchors);
            curveObject->setProperty("underStart", curve.underStart);
            curveObject->setProperty("underDiff", floatArrayToString(curve.underDiff));
            curves.add(juce::var(curveObject));
        }
        obj->setProperty("drawnCurves", curves);
    }

    // Breath note gains (a user edit), as [start, end, dB] runs of source
    // frames; the breath labels themselves are rebuilt on load.
    {
        juce::Array<juce::var> runs;
        const auto &gains = project.getAudioData().breathGainDb;
        for (size_t i = 0; i < gains.size();) {
            if (gains[i] == 0.0f) {
                ++i;
                continue;
            }
            size_t j = i + 1;
            while (j < gains.size() && gains[j] == gains[i])
                ++j;
            juce::Array<juce::var> run;
            run.add(static_cast<int>(i));
            run.add(static_cast<int>(j));
            run.add(static_cast<double>(gains[i]));
            runs.add(run);
            i = j;
        }
        if (!runs.isEmpty())
            obj->setProperty("breathGains", runs);
    }

    // Global parameters
    obj->setProperty("globalPitchOffset", project.getGlobalPitchOffset());
    obj->setProperty("formantShift", project.getFormantShift());
    obj->setProperty("highsCrossover", project.getHighsCrossoverChoice());
    obj->setProperty("highsCrossoverFound", project.getHighsCrossoverFound());
    obj->setProperty("volume", project.getVolume());
    obj->setProperty("pitchCenter", project.getPitchCenter());
    obj->setProperty("scaleMode", static_cast<int>(project.getScaleMode()));
    obj->setProperty("preferredScaleMode",
                     static_cast<int>(project.getRegionKeyMode()));
    obj->setProperty("scaleRootNote", project.getRegionKeyRoot());
    obj->setProperty("detectedKeyRoot", project.getDetectedScaleRootNote());
    obj->setProperty("detectedKeyMode", static_cast<int>(project.getDetectedScaleMode()));
    obj->setProperty("useProjectKey", project.getUseProjectKey());
    obj->setProperty("projectKeyRoot", project.getProjectKeyRoot());
    obj->setProperty("projectKeyMode", static_cast<int>(project.getProjectKeyMode()));
    obj->setProperty("projectKeyInitialized", project.getMacroParameters()->projectKeyInitialized);
    // The wizard's data (spec section 15), each written only when there is
    // some: changes of key, the accompaniment, the voice's level beside it.
    if (!project.getKeyChanges().empty()) {
        juce::Array<juce::var> changes;
        for (const auto& change : project.getKeyChanges()) {
            auto* changeObject = new juce::DynamicObject();
            changeObject->setProperty("frame", change.sourceFrame);
            changeObject->setProperty("root", change.root);
            changeObject->setProperty("mode", static_cast<int>(change.mode));
            changes.add(juce::var(changeObject));
        }
        obj->setProperty("keyChanges", changes);
    }
    // "backing" and "vocalGainDb" are not written: the accompaniment and the
    // levels are the session's (SessionSerializer). They are still read.
    if (project.isKeyConfirmed())
        obj->setProperty("keyConfirmed", true);
    obj->setProperty("pitchReferenceHz", project.getPitchReferenceHz());
    if (const auto& reference = project.getMidiReference(); reference.guide)
        obj->setProperty("midiReference", writeMidiReference(reference));
    obj->setProperty("timelineBeatNumerator", project.getTimelineBeatNumerator());
    obj->setProperty("timelineBeatDenominator", project.getTimelineBeatDenominator());
    obj->setProperty("timelineTempoBpm", project.getTimelineTempoBpm());
    obj->setProperty("timelineBarOneSeconds", project.getTimelineBarOneSeconds());
    // The grid, the ruler's mode, the snapping and Snap (J) are the user's
    // for every project (EditPreferences, config.json): not written, and a
    // file that has them (before 2026-12-03) does not change them.

    // Loop range
    const auto& loopRange = project.getLoopRange();
    auto* loopObj = new juce::DynamicObject();
    loopObj->setProperty("enabled", loopRange.enabled);
    loopObj->setProperty("start", loopRange.startSeconds);
    loopObj->setProperty("end", loopRange.endSeconds);
    obj->setProperty("loop", juce::var(loopObj));
    // Debug recording (DebugJournal.h), only when there is one.
    if (project.getDebugJournal().isEnabled() || !project.getDebugJournal().isEmpty())
        obj->setProperty("debugJournal", project.getDebugJournal().toJson());

    // Notes array
    juce::Array<juce::var> notesArray;
    for (const auto& note : project.getNotes()) {
        notesArray.add(noteToJson(note, includeAnalysisCache,
                                  includePitchData));
    }
    obj->setProperty("notes", notesArray);

    if (includePitchData)
        obj->setProperty("pitchData", pitchDataToJson(project.getAudioData()));
    // The recording the analysis and the edits belong to (spec Q11).
    const auto& fingerprint = project.getRecordingFingerprint();
    if (fingerprint.isValid())
        obj->setProperty("recording", recording::toJson(fingerprint));
    if (includeAnalysisCache) {
        const auto& audio = project.getAudioData();
        if (fingerprint.isValid() && audio.originalWaveform.getNumSamples() > 0 &&
            audio.waveform.getNumSamples() > 0) {
            // Linked: the recording is read again on open; only the rendered
            // edits are kept, as the runs where they differ from it.
            obj->setProperty("editPieces",
                             recording::toJson(recordingchange::editPieces(audio)));
        } else {
            obj->setProperty("waveform", audioBufferToJson(audio.waveform));
            obj->setProperty("originalWaveform",
                             audioBufferToJson(audio.originalWaveform));
            obj->setProperty("melSpectrogram",
                             melSpectrogramToJson(audio.melSpectrogram));
        }
    }

    juce::Array<juce::var> segmentRanges;
    for (const auto& range : project.getAudioData().segmentChunkRanges) {
        juce::Array<juce::var> rangeArray;
        rangeArray.add(range.first);
        rangeArray.add(range.second);
        segmentRanges.add(rangeArray);
    }
    obj->setProperty("segmentChunkRanges", segmentRanges);

    if (includeAnalysisCache) {
        juce::Array<juce::var> debugChunks;
        for (const auto& chunk : project.getAudioData().segmentDebugChunks) {
            auto* chunkObj = new juce::DynamicObject();
            chunkObj->setProperty("chunkIndex", chunk.chunkIndex);
            chunkObj->setProperty("startFrame", chunk.startFrame);
            chunkObj->setProperty("endFrame", chunk.endFrame);
            chunkObj->setProperty("shortRestThreshold", chunk.shortRestThreshold);
            juce::Array<juce::var> events;
            for (const auto& event : chunk.events) {
                auto* eventObj = new juce::DynamicObject();
                eventObj->setProperty("startFrame", event.startFrame);
                eventObj->setProperty("endFrame", event.endFrame);
                eventObj->setProperty("attachedStartFrame", event.attachedStartFrame);
                eventObj->setProperty("midiNote", event.midiNote);
                eventObj->setProperty("isRest", event.isRest);
                eventObj->setProperty("durationSeconds", event.durationSeconds);
                eventObj->setProperty("durationFrames", event.durationFrames);
                events.add(juce::var(eventObj));
            }
            chunkObj->setProperty("events", events);
            debugChunks.add(juce::var(chunkObj));
        }
        obj->setProperty("segmentDebugChunks", debugChunks);
    }

    return juce::var(obj);
}

bool ProjectSerializer::fromJson(Project& project, const juce::var& json) {
    if (!json.isObject())
        return false;

    const int formatVersion =
        static_cast<int>(json.getProperty("formatVersion", 1));
    lastLoadLegacy = formatVersion >= 1 && formatVersion < FIRST_WARP_FORMAT_VERSION;
    if (formatVersion < FIRST_WARP_FORMAT_VERSION || formatVersion > FORMAT_VERSION)
        return false;

    // Metadata
    project.setName(json.getProperty("name", "Untitled").toString());
    project.setFilePath(juce::File(json.getProperty("audioPath", "").toString()));
    project.setAudioSha256(json.getProperty("audioSha256", "").toString());
    project.setRecordingFingerprint(
        recording::fingerprintFromJson(json.getProperty("recording", juce::var())));
    // A file that links its recording carries the rendered edits as pieces;
    // the audio is rebuilt from the recording (recordingchange::hydrate).
    project.getLinkedEditPieces().clear();
    project.setLinksRecording(json.hasProperty("editPieces"));
    if (project.linksRecording())
        project.getLinkedEditPieces() =
            recording::piecesFromJson(json.getProperty("editPieces", juce::var()));

    project.uiWidth = juce::jlimit(0, 16384, static_cast<int>(json.getProperty("uiWidth", 0)));
    project.uiHeight = juce::jlimit(0, 16384, static_cast<int>(json.getProperty("uiHeight", 0)));
    project.thumbnailVisible = static_cast<bool>(json.getProperty("thumbnailVisible", false));
    project.viewSaved = false;
    if (const auto view = json.getProperty("view", juce::var()); view.isObject()) {
        auto number = [&view](const char* key, double fallback) {
            const auto value = view.getProperty(key, juce::var());
            const double d = value.isVoid() ? fallback : static_cast<double>(value);
            return std::isfinite(d) ? d : fallback;
        };
        project.viewScrollX = std::max(0.0, number("scrollX", 0.0));
        project.viewScrollY = std::max(0.0, number("scrollY", 0.0));
        project.viewPixelsPerSecond = static_cast<float>(number("pixelsPerSecond", 0.0));
        project.viewPixelsPerSemitone = static_cast<float>(number("pixelsPerSemitone", 0.0));
        project.playheadSeconds = std::max(0.0, number("playhead", 0.0));
        project.viewSaved = project.viewPixelsPerSecond > 0.0f &&
                            project.viewPixelsPerSemitone > 0.0f;
    }

    // Audio settings
    auto& audioData = project.getAudioData();
    audioData.sampleRate = json.getProperty("sampleRate", 44100);
    audioData.timelineOffsetSeconds =
        static_cast<double>(json.getProperty("timelineOffsetSeconds", 0.0));
    audioData.playbackRegionRanges.clear();
    if (auto *ranges = json.getProperty("playbackRegionRanges", juce::var())
                           .getArray()) {
        for (const auto &rangeVar : *ranges) {
            if (auto *range = rangeVar.getArray(); range && range->size() >= 2)
                audioData.playbackRegionRanges.emplace_back(
                    static_cast<double>((*range)[0]),
                    static_cast<double>((*range)[1]));
        }
    }
    // The warp layer. Its length is stored so it does not depend on the mel,
    // which host-backed ARA state rebuilds later; the notes were saved at
    // the frames this map gives them. warpedOriginal is rebuilt when needed.
    {
        const auto warpVar = json.getProperty("warp", juce::var());
        warp::WarpMap map(static_cast<double>(warpVar.getProperty("length", 0.0)));
        std::vector<warp::Anchor> anchors;
        if (auto *list = warpVar.getProperty("anchors", juce::var()).getArray())
            for (const auto &anchorVar : *list)
                if (auto *pair = anchorVar.getArray(); pair && pair->size() >= 2)
                    anchors.push_back({static_cast<double>((*pair)[0]),
                                       static_cast<double>((*pair)[1])});
        map.setAnchors(std::move(anchors));
        if (!map.isValid())
            map.clear();
        // A stretched file from before format 8 was rendered onto the
        // analysis copy stretched on its own; unstretched, the first layout
        // is the one stretch.
        audioData.warpReferenceFromRecording =
            formatVersion >= 8
                ? static_cast<bool>(warpVar.getProperty("referenceFromRecording", true))
                : map.isIdentity();
        // Stretched by older rules (STRETCH_RULES): the saved composite holds
        // the old stretch and every edit is blended onto it; or its edits
        // rendered by older rules (SYNTH_RULES). Either way the project is
        // laid out again as it is opened, every edit rendered anew.
        const bool stretchedTheOldWay =
            !map.isIdentity() &&
            static_cast<int>(warpVar.getProperty("stretch", 1)) < STRETCH_RULES;
        const bool renderedTheOldWay =
            static_cast<int>(json.getProperty("synth", 1)) < SYNTH_RULES;
        audioData.warpMap = std::move(map);
        audioData.warpedOriginal.setSize(0, 0);
        audioData.warpedOriginalConverted = false;
        audioData.warpLayoutPending = stretchedTheOldWay || renderedTheOldWay;
    }

    project.getDrawnCurves().clear();
    if (auto *curves = json.getProperty("drawnCurves", juce::var()).getArray()) {
        for (const auto &curveVar : *curves) {
            DrawnCurve curve;
            curve.id = static_cast<int>(curveVar.getProperty("id", 0));
            if (auto *anchors = curveVar.getProperty("anchors", juce::var()).getArray())
                for (const auto &frame : *anchors)
                    curve.anchorFrames.push_back(static_cast<int>(frame));
            std::sort(curve.anchorFrames.begin(), curve.anchorFrames.end());
            curve.underStart = static_cast<int>(curveVar.getProperty("underStart", 0));
            curve.underDiff = stringToFloatArray(
                curveVar.getProperty("underDiff", juce::var()).toString());
            if (curve.id > 0 && !curve.anchorFrames.empty())
                project.getDrawnCurves().push_back(std::move(curve));
        }
    }

    audioData.breathGainDb.clear();
    if (auto *runs = json.getProperty("breathGains", juce::var()).getArray()) {
        constexpr int kMaxFrames = 1 << 26;
        for (const auto &runVar : *runs) {
            auto *run = runVar.getArray();
            if (run == nullptr || run->size() < 3)
                continue;
            const int start = static_cast<int>((*run)[0]);
            const int end = static_cast<int>((*run)[1]);
            // The range a breath note's level can be dragged to.
            const auto db = juce::jlimit(
                -60.0f, 24.0f,
                static_cast<float>(static_cast<double>((*run)[2])));
            if (start < 0 || end <= start || end > kMaxFrames)
                continue;
            if (static_cast<int>(audioData.breathGainDb.size()) < end)
                audioData.breathGainDb.resize(static_cast<size_t>(end), 0.0f);
            std::fill(audioData.breathGainDb.begin() + start,
                      audioData.breathGainDb.begin() + end, db);
        }
    }

    // Load the stored region key before resolving inheritance.
    project.setUseProjectKey(false);
    // Global parameters
    project.setGlobalPitchOffset(static_cast<float>(json.getProperty("globalPitchOffset", 0.0)));
    project.setFormantShift(static_cast<float>(json.getProperty("formantShift", 0.0)));
    project.setHighsCrossoverChoice(static_cast<double>(json.getProperty("highsCrossover", 0.0)));
    project.setHighsCrossoverFound(static_cast<double>(json.getProperty("highsCrossoverFound", 0.0)));
    project.setVolume(static_cast<float>(json.getProperty("volume", 0.0)));
    project.setPitchCenter(static_cast<float>(json.getProperty("pitchCenter", 0.0)));
    {
        const int scaleModeValue = static_cast<int>(json.getProperty(
            "scaleMode", static_cast<int>(ScaleMode::Chromatic)));
        if (scaleModeValue >= static_cast<int>(ScaleMode::Chromatic) &&
            scaleModeValue <= static_cast<int>(ScaleMode::WholeTone))
            project.setScaleMode(static_cast<ScaleMode>(scaleModeValue));
        else
            project.setScaleMode(ScaleMode::Chromatic);
    }
    {
        const ScaleMode activeMode = project.getScaleMode();
        const ScaleMode preferredDefault =
            activeMode != ScaleMode::Chromatic ? activeMode : ScaleMode::Major;
        const int preferredModeValue = static_cast<int>(json.getProperty(
            "preferredScaleMode", static_cast<int>(preferredDefault)));
        if (preferredModeValue >= static_cast<int>(ScaleMode::Major) &&
            preferredModeValue <= static_cast<int>(ScaleMode::WholeTone))
            project.setPreferredScaleMode(
                static_cast<ScaleMode>(preferredModeValue));
    }
    project.setScaleRootNote(static_cast<int>(json.getProperty("scaleRootNote", 0)));
    project.setProjectKey(static_cast<int>(json.getProperty("projectKeyRoot", project.getRegionKeyRoot())),
        static_cast<ScaleMode>(static_cast<int>(json.getProperty("projectKeyMode", static_cast<int>(project.getRegionKeyMode())))));
    project.getMacroParameters()->projectKeyInitialized = static_cast<bool>(json.getProperty("projectKeyInitialized", true));
    const int detectedMode = static_cast<int>(json.getProperty("detectedKeyMode", static_cast<int>(project.getRegionKeyMode())));
    project.setDetectedKey(static_cast<int>(json.getProperty("detectedKeyRoot", project.getRegionKeyRoot())),
        detectedMode >= static_cast<int>(ScaleMode::Major) && detectedMode <= static_cast<int>(ScaleMode::WholeTone)
            ? static_cast<ScaleMode>(detectedMode) : ScaleMode::Major);
    project.setUseProjectKey(static_cast<bool>(json.getProperty("useProjectKey", true)));
    {
        std::vector<KeyChange> changes;
        if (const auto* list = json.getProperty("keyChanges", juce::var()).getArray())
            for (const auto& item : *list) {
                // A file from before each stretch had a mode of its own: the
                // project's, as it was read then.
                const int modeValue = static_cast<int>(item.getProperty(
                    "mode", static_cast<int>(project.getPreferredScaleMode())));
                const ScaleMode mode = modeValue >= static_cast<int>(ScaleMode::Major) &&
                                               modeValue <= static_cast<int>(ScaleMode::WholeTone)
                                           ? static_cast<ScaleMode>(modeValue)
                                           : ScaleMode::Major;
                changes.push_back({static_cast<int>(item.getProperty("frame", 0)),
                                   static_cast<int>(item.getProperty("root", 0)), mode});
            }
        project.setKeyChanges(std::move(changes));
        // A track file from before the track list: its accompaniment and
        // the voice's level, kept as read for the session to take over.
        LegacyMix mix;
        const auto saved = json.getProperty("backing", juce::var());
        if (saved.isObject() && saved.getProperty("path", "").toString().isNotEmpty()) {
            mix.backingFile = juce::File(saved.getProperty("path", "").toString());
            mix.backingSampleRate = static_cast<int>(saved.getProperty("sampleRate", 0));
            mix.backingChannels = static_cast<int>(saved.getProperty("channels", 0));
            mix.backingSamples = static_cast<juce::int64>(saved.getProperty("samples", 0));
            mix.backingAligned = static_cast<bool>(saved.getProperty("aligned", false));
            mix.backingAudible = static_cast<bool>(saved.getProperty("audible", false));
            mix.backingGainDb = static_cast<float>(saved.getProperty("gainDb", -6.0));
        }
        mix.vocalGainDb = static_cast<float>(json.getProperty("vocalGainDb", 0.0));
        project.setLegacyMix(std::move(mix));
        project.setKeyConfirmed(static_cast<bool>(json.getProperty("keyConfirmed", false)));
    }
    project.setPitchReferenceHz(static_cast<int>(json.getProperty("pitchReferenceHz", 440)));
    project.setMidiReference(readMidiReference(json.getProperty("midiReference", {})));
    project.setTimelineBeatSignature(
        static_cast<int>(json.getProperty("timelineBeatNumerator", 4)),
        static_cast<int>(json.getProperty("timelineBeatDenominator", 4)));
    project.setTimelineTempoBpm(
        static_cast<double>(json.getProperty("timelineTempoBpm", 120.0)));
    project.setTimelineBarOneSeconds(
        static_cast<double>(json.getProperty("timelineBarOneSeconds", 0.0)));

    // Loop range
    project.getDebugJournal().fromJson(json.getProperty("debugJournal", juce::var()));
    auto loopVar = json.getProperty("loop", juce::var());
    if (loopVar.isObject()) {
        const double loopStart = loopVar.getProperty("start", 0.0);
        const double loopEnd = loopVar.getProperty("end", 0.0);
        project.setLoopRange(loopStart, loopEnd);
        project.setLoopEnabled(loopVar.getProperty("enabled", false));
    }

    // Notes
    project.clearNotes();
    auto notesVar = json.getProperty("notes", juce::var());
    if (notesVar.isArray()) {
        for (int i = 0; i < notesVar.size(); ++i) {
            Note note;
            if (noteFromJson(note, notesVar[i], project.getPitchCenter())) {
                project.addNote(std::move(note));
            }
        }
    }

    // Saved when a tilt still lifted the centre by its mean offset: take it
    // off, so the note sings the same and its blob sits at its pivot.
    if (!static_cast<bool>(json.getProperty("tiltKeepsCentre", false)))
        for (auto &note : project.getNotes())
            note.setMidiNote(note.getMidiNote() -
                             Note::tiltMeanFor(note.getTiltLeft(), note.getTiltRight(),
                                               note.getTiltPivot()) -
                             Note::meanOf(note.getFrozenTilt()));


    // Pitch data
    auto pitchDataVar = json.getProperty("pitchData", juce::var());
    loadProgress.step(0.25, 0.46);
    if (pitchDataVar.isObject()) {
        pitchDataFromJson(audioData, pitchDataVar);
        // Breath/sibilance labels follow the voicing just replaced.
        audioData.breathSibilance.clear();
    }
    loadProgress.step(0.46, 0.69);
    audioBufferFromJson(audioData.waveform,
                        json.getProperty("waveform", juce::var()));
    loadProgress.step(0.69, 0.90);
    audioBufferFromJson(audioData.originalWaveform,
                        json.getProperty("originalWaveform", juce::var()));
    loadProgress.step(0.90, 0.95);
    melSpectrogramFromJson(audioData.melSpectrogram,
                           json.getProperty("melSpectrogram", juce::var()));
    loadProgress.step(0.95, 0.99);
    audioData.segmentChunkRanges.clear();
    if (auto *ranges = json.getProperty("segmentChunkRanges", juce::var())
                           .getArray()) {
        for (const auto& rangeVar : *ranges) {
            if (auto *range = rangeVar.getArray(); range && range->size() >= 2)
                audioData.segmentChunkRanges.emplace_back(
                    static_cast<int>((*range)[0]),
                    static_cast<int>((*range)[1]));
        }
    }
    audioData.segmentDebugChunks.clear();
    if (auto *chunks = json.getProperty("segmentDebugChunks", juce::var())
                           .getArray()) {
        for (const auto& chunkVar : *chunks) {
            if (!chunkVar.isObject())
                continue;
            AudioData::SegmentDebugChunk chunk;
            chunk.chunkIndex = static_cast<int>(chunkVar.getProperty("chunkIndex", 0));
            chunk.startFrame = static_cast<int>(chunkVar.getProperty("startFrame", 0));
            chunk.endFrame = static_cast<int>(chunkVar.getProperty("endFrame", 0));
            chunk.shortRestThreshold =
                static_cast<int>(chunkVar.getProperty("shortRestThreshold", 0));
            if (auto *events = chunkVar.getProperty("events", juce::var())
                                   .getArray()) {
                for (const auto& eventVar : *events) {
                    if (!eventVar.isObject())
                        continue;
                    AudioData::SegmentDebugEvent event;
                    event.startFrame = static_cast<int>(eventVar.getProperty("startFrame", 0));
                    event.endFrame = static_cast<int>(eventVar.getProperty("endFrame", 0));
                    event.attachedStartFrame =
                        static_cast<int>(eventVar.getProperty("attachedStartFrame", 0));
                    event.midiNote =
                        static_cast<float>(eventVar.getProperty("midiNote", 0.0));
                    event.isRest =
                        static_cast<bool>(eventVar.getProperty("isRest", false));
                    event.durationSeconds =
                        static_cast<float>(eventVar.getProperty("durationSeconds", 0.0));
                    event.durationFrames =
                        static_cast<int>(eventVar.getProperty("durationFrames", 0));
                    chunk.events.push_back(event);
                }
            }
            audioData.segmentDebugChunks.push_back(std::move(chunk));
        }
    }

    if (audioData.originalWaveform.getNumSamples() > 0)
        for (auto& note : project.getNotes())
            NoteAmplitude::update(note, audioData);

    // Rebuild curves if needed
    if (!audioData.f0.empty() && (audioData.basePitch.empty() || audioData.deltaPitch.empty())) {
        PitchCurveProcessor::rebuildCurvesFromSource(project, audioData.f0);
    }

    // Ensure every note has originalDeltaPitch populated.
    // The serializer may not have persisted it (older format), or
    // rebuildCurvesFromSource was skipped because basePitch/deltaPitch
    // were already loaded from the file.  Extract from global deltaPitch
    // so that rebuildBaseFromNotes() can resample correctly instead of
    // producing zero delta.
    {
        const int totalFrames = static_cast<int>(audioData.deltaPitch.size());
        for (auto& note : project.getNotes())
        {
            if (note.isRest() || note.hasOriginalDeltaPitch())
                continue;

            const int startFrame = note.getStartFrame();
            const int endFrame = note.getEndFrame();
            const int numFrames = endFrame - startFrame;
            if (numFrames <= 0)
                continue;

            std::vector<float> origDelta(static_cast<size_t>(numFrames));
            for (int i = 0; i < numFrames; ++i)
            {
                const int globalIdx = startFrame + i;
                if (globalIdx >= 0 && globalIdx < totalFrames)
                    origDelta[static_cast<size_t>(i)] = audioData.deltaPitch[static_cast<size_t>(globalIdx)];
            }
            note.setOriginalDeltaPitch(std::move(origDelta));
        }
    }

    // Not stored: rebuilt from the pristine audio when the JSON carried it.
    // A binary archive reads its buffers after this and relabels then.
    breathsibilance::ensure(audioData);

    // A note is cut where the fry a word starts with begins (FryNoteCuts.h):
    // here when the JSON carried the project's frames, else once they are
    // known (fromBinaryArchive below, recordingchange::hydrate).
    frycut::apply(project);

    // A recording goes on from the notes as loaded.
    project.getDebugJournal().resync(project.getNotes());

    project.setModified(false);
    return true;
}

bool ProjectSerializer::toBinaryArchive(const Project& project,
                                        juce::MemoryBlock& destData,
                                        BinaryArchiveMode mode)
{
    destData.setSize(0);
    juce::MemoryOutputStream out(destData, false);
    return toBinaryArchive(project, out, mode);
}

bool ProjectSerializer::toBinaryArchive(const Project& project,
                                        juce::OutputStream& out,
                                        BinaryArchiveMode mode)
{
    const auto metadataJson =
        juce::JSON::toString(toJson(project, false, false), false);
    const auto& audioData = project.getAudioData();
    const bool includeSourceDerivedData =
        mode == BinaryArchiveMode::selfContained;
    // The mel spectrogram is a pure function of originalWaveform, so v10+
    // archives omit it (~8MB for a 3 minute take) and rebuild it on load.
    const int archiveFlags =
        includeSourceDerivedData
            ? kProjectArchiveHasOriginalWaveform |
                  kProjectArchiveHasRenderedWaveform
            : 0;

    if (!out.writeInt(static_cast<int>(kProjectArchiveMagic)) ||
        !out.writeInt(kProjectArchiveVersion) ||
        !out.writeInt(archiveFlags) ||
        !writeString(out, metadataJson) ||
        (includeSourceDerivedData &&
         !writeAudioBuffer(out, audioData.waveform)) ||
        (includeSourceDerivedData &&
         !writeAudioBuffer(out, audioData.originalWaveform)) ||
        !writeFloatVector(out, audioData.f0) ||
        !writeFloatVector(out, audioData.rawF0) ||
        !writeFloatVector(out, audioData.cleanedF0) ||
        !writeFloatVector(out, audioData.denseF0) ||
        !writeFloatVector(out, audioData.baseF0) ||
        !writeFloatVector(out, audioData.basePitch) ||
        !writeFloatVector(out, audioData.deltaPitch) ||
        !writeBoolVector(out, audioData.voicedMask) ||
        !writeBoolVector(out, audioData.vadMask))
        return false;

    if (!out.writeInt64(
            static_cast<juce::int64>(audioData.segmentDebugChunks.size())))
        return false;
    for (const auto& chunk : audioData.segmentDebugChunks) {
        if (!out.writeInt(chunk.chunkIndex) ||
            !out.writeInt(chunk.startFrame) ||
            !out.writeInt(chunk.endFrame) ||
            !out.writeInt(chunk.shortRestThreshold) ||
            !out.writeInt64(static_cast<juce::int64>(chunk.events.size())))
            return false;

        for (const auto& event : chunk.events) {
            if (!out.writeInt(event.startFrame) ||
                !out.writeInt(event.endFrame) ||
                !out.writeInt(event.attachedStartFrame) ||
                !out.writeFloat(event.midiNote) ||
                !out.writeBool(event.isRest) ||
                !out.writeFloat(event.durationSeconds) ||
                !out.writeInt(event.durationFrames))
                return false;
        }
    }

    const auto& notes = project.getNotes();
    if (!out.writeInt64(static_cast<juce::int64>(notes.size())))
        return false;
    for (const auto& note : notes) {
        if (!writeFloatVector(out, note.getOriginalDeltaPitch()) ||
            !writeFloatVector(out, note.getDeltaPitch()) ||
            !writeFloatVector(out, note.getBakedDeltaPitch()) ||
            !writeFloatVector(out, note.getF0Values()))
            return false;
    }

    return true;
}

bool ProjectSerializer::fromBinaryArchive(Project& project, const void* data,
                                          size_t sizeInBytes)
{
    if (!data || sizeInBytes < 8)
        return false;

    juce::MemoryInputStream in(data, sizeInBytes, false);
    if (static_cast<std::uint32_t>(in.readInt()) != kProjectArchiveMagic)
        return false;
    const int archiveVersion = in.readInt();
    lastLoadLegacy = archiveVersion >= 1 && archiveVersion < kFirstWarpProjectArchiveVersion;
    if (archiveVersion < kFirstWarpProjectArchiveVersion ||
        archiveVersion > kProjectArchiveVersion)
        return false;

    const int archiveFlags =
        archiveVersion >= 4 ? in.readInt() : kProjectArchiveHasOriginalWaveform;
    const bool hasOriginalWaveform =
        (archiveFlags & kProjectArchiveHasOriginalWaveform) != 0;
    // Versions before 7 always stored the rendered project waveform.
    const bool hasRenderedWaveform =
        archiveVersion < 7 ||
        (archiveFlags & kProjectArchiveHasRenderedWaveform) != 0;
    // Versions before 6 always stored the global mel spectrogram, including
    // host-backed archives that omitted only originalWaveform.
    const bool hasMelSpectrogram =
        archiveVersion < 6 ||
        (archiveFlags & kProjectArchiveHasMelSpectrogram) != 0;

    const auto metadataJson = readString(in);
    auto metadata = juce::JSON::parse(metadataJson);
    if (!metadata.isObject() || !fromJson(project, metadata))
        return false;

    auto& audioData = project.getAudioData();
    if (hasRenderedWaveform) {
        if (!readAudioBuffer(in, audioData.waveform))
            return false;
    } else {
        audioData.waveform.setSize(0, 0);
    }
    if (hasOriginalWaveform) {
        if (!readAudioBuffer(in, audioData.originalWaveform))
            return false;
    } else {
        audioData.originalWaveform.setSize(0, 0);
    }
    if (!readFloatVector(in, audioData.f0))
        return false;

    if (archiveVersion >= 3) {
        if (!readFloatVector(in, audioData.rawF0) ||
            !readFloatVector(in, audioData.cleanedF0) ||
            !readFloatVector(in, audioData.denseF0))
            return false;
    }

    if (!readFloatVector(in, audioData.baseF0) ||
        !readFloatVector(in, audioData.basePitch) ||
        !readFloatVector(in, audioData.deltaPitch) ||
        !readBoolVector(in, audioData.voicedMask) ||
        !readBoolVector(in, audioData.vadMask))
        return false;
    audioData.breathSibilance.clear(); // relabelled from this voicing below
    if (hasMelSpectrogram) {
        if (!readMel(in, audioData.melSpectrogram))
            return false;
    } else {
        audioData.melSpectrogram.clear();
    }

    const auto debugChunkCount = in.readInt64();
    if (debugChunkCount < 0 ||
        debugChunkCount > std::numeric_limits<int>::max())
        return false;
    audioData.segmentDebugChunks.clear();
    audioData.segmentDebugChunks.reserve(static_cast<size_t>(debugChunkCount));
    for (juce::int64 i = 0; i < debugChunkCount; ++i) {
        AudioData::SegmentDebugChunk chunk;
        chunk.chunkIndex = in.readInt();
        chunk.startFrame = in.readInt();
        chunk.endFrame = in.readInt();
        chunk.shortRestThreshold = in.readInt();

        const auto eventCount = in.readInt64();
        if (eventCount < 0 || eventCount > std::numeric_limits<int>::max())
            return false;
        chunk.events.reserve(static_cast<size_t>(eventCount));
        for (juce::int64 eventIndex = 0; eventIndex < eventCount;
             ++eventIndex) {
            AudioData::SegmentDebugEvent event;
            event.startFrame = in.readInt();
            event.endFrame = in.readInt();
            event.attachedStartFrame = in.readInt();
            event.midiNote = in.readFloat();
            event.isRest = in.readBool();
            event.durationSeconds = in.readFloat();
            event.durationFrames = in.readInt();
            chunk.events.push_back(event);
        }
        audioData.segmentDebugChunks.push_back(std::move(chunk));
    }

    const auto noteCount = in.readInt64();
    if (noteCount < 0 || noteCount > std::numeric_limits<int>::max() ||
        static_cast<size_t>(noteCount) != project.getNotes().size())
        return false;

    for (auto& note : project.getNotes()) {
        std::vector<float> originalDelta;
        std::vector<float> delta;
        std::vector<float> bakedDelta;
        std::vector<float> f0Values;

        if (!readFloatVector(in, originalDelta) ||
            !readFloatVector(in, delta))
            return false;
        if (archiveVersion >= 9 && !readFloatVector(in, bakedDelta))
            return false;
        if (!readFloatVector(in, f0Values))
            return false;

        // Version 1 stored two redundant per-note waveform caches. Consume
        // them for backward compatibility; version 2 derives both views from
        // the project-level waveform buffers.
        if (archiveVersion == 1) {
            std::vector<float> obsoleteClipWaveform;
            std::vector<float> obsoleteSrcClipWaveform;
            if (!readFloatVector(in, obsoleteClipWaveform) ||
                !readFloatVector(in, obsoleteSrcClipWaveform))
                return false;
        }

        // Versions through 7 stored a full per-note synthesized waveform.
        // Consume it for compatibility, retain only the semantic fact that
        // the note contributed rendered audio, and let the project-level or
        // processed-region composite remain authoritative.
        bool hadLegacySynthWaveform = false;
        if (archiveVersion <= 7) {
            in.readInt(); // obsolete synth preroll
            std::vector<float> obsoleteSynthWaveform;
            if (!readFloatVector(in, obsoleteSynthWaveform))
                return false;
            hadLegacySynthWaveform = !obsoleteSynthWaveform.empty();
        }

        // Versions 1-4 stored a redundant per-note copy of mel frames.
        // Source frame ranges identify the same data in the project-level mel
        // spectrogram, so consume the legacy field without retaining it.
        if (archiveVersion <= 4) {
            std::vector<std::vector<float>> obsoleteClipMel;
            if (!readMel(in, obsoleteClipMel))
                return false;
        }

        if (!originalDelta.empty())
            note.setOriginalDeltaPitch(std::move(originalDelta));
        if (!delta.empty())
            note.setDeltaPitch(std::move(delta));
        if (!bakedDelta.empty())
            note.setBakedDeltaPitch(std::move(bakedDelta));
        if (!f0Values.empty())
            note.setF0Values(std::move(f0Values));
        if (hadLegacySynthWaveform) {
            note.setRenderedEdit(true);
            note.setSynthDirty(false);
        }
    }

    if (audioData.baseF0.empty())
        audioData.baseF0 = audioData.f0;
    if (audioData.rawF0.empty()) {
        audioData.rawF0 = audioData.f0;
        if (audioData.voicedMask.size() == audioData.rawF0.size()) {
            for (size_t i = 0; i < audioData.rawF0.size(); ++i)
                if (!audioData.voicedMask[i])
                    audioData.rawF0[i] = 0.0f;
        }
    }
    if (audioData.cleanedF0.empty())
        audioData.cleanedF0 = audioData.rawF0;
    if (audioData.denseF0.empty())
        audioData.denseF0 = audioData.f0;

    // v10+ archives omit the mel spectrogram, which is a deterministic
    // function of the pristine source waveform. Rebuild it with exactly the
    // parameters EditorController analysed with. Host-backed ARA archives
    // carry no originalWaveform and are hydrated from the host instead.
    if (audioData.melSpectrogram.empty() &&
        audioData.originalWaveform.getNumChannels() > 0 &&
        audioData.originalWaveform.getNumSamples() > 0) {
        const int melSampleRate =
            audioData.sampleRate > 0 ? audioData.sampleRate : 44100;
        MelSpectrogram melComputer(melSampleRate, N_FFT, HOP_SIZE, NUM_MELS,
                                   FMIN, FMAX);
        audioData.melSpectrogram = melComputer.compute(
            audioData.originalWaveform.getReadPointer(0),
            audioData.originalWaveform.getNumSamples());

        // MainComponent's repadMel() zero-fills the frames ahead of the
        // timeline offset rather than computing them over the silent padding.
        // Match that, or the synthesizer sees different leading frames after a
        // save than it did before one.
        const int offsetFrames = juce::jlimit(
            0, static_cast<int>(audioData.melSpectrogram.size()),
            static_cast<int>(std::llround(audioData.timelineOffsetSeconds *
                                          melSampleRate /
                                          static_cast<double>(HOP_SIZE))));
        for (int i = 0; i < offsetFrames; ++i)
            std::fill(audioData.melSpectrogram[static_cast<size_t>(i)].begin(),
                      audioData.melSpectrogram[static_cast<size_t>(i)].end(),
                      0.0f);
    }

    // Breath/sibilance labels are derived from the same pristine source and
    // are not stored in the archive either. Host-backed archives get them
    // when ARA hydrates the source.
    breathsibilance::ensure(audioData);

    // Untouched notes show the recorded pitch over the base as it is now
    // (curves saved before the refit could carry a spike at an edge).
    PitchCurveProcessor::refitUntouchedCurves(project, 0, audioData.getNumFrames());

    // The mel gives the project its frames: a state saved before notes were
    // cut where their fry starts is cut now (FryNoteCuts.h).
    frycut::apply(project);

    project.setModified(false);
    return true;
}

bool ProjectSerializer::writtenAlike(const Note& a, const Note& b) {
    return juce::JSON::toString(noteToJson(a, true, true), true) ==
           juce::JSON::toString(noteToJson(b, true, true), true);
}

juce::var ProjectSerializer::noteToJson(const Note& note,
                                        bool includeAnalysisCache,
                                        bool includePitchData) {
    auto* obj = new juce::DynamicObject();

    obj->setProperty("startFrame", note.getStartFrame());
    obj->setProperty("endFrame", note.getEndFrame());
    obj->setProperty("srcStartFrame", note.getSrcStartFrame());
    obj->setProperty("srcEndFrame", note.getSrcEndFrame());
    // Where between two frames an edge was put (Note::getStartOffset); not
    // written for an edge on its frame, as every edge was before.
    if (note.getSrcStartOffset() != 0.0f)
    {
        obj->setProperty("srcStartOffset", note.getSrcStartOffset());
        obj->setProperty("startOffset", note.getStartOffset());
    }
    if (note.getSrcEndOffset() != 0.0f)
    {
        obj->setProperty("srcEndOffset", note.getSrcEndOffset());
        obj->setProperty("endOffset", note.getEndOffset());
    }
    if (!note.getAnalysisSpans().empty()) {
        juce::Array<juce::var> spans;
        for (const auto& span : note.getAnalysisSpans())
        {
            juce::Array<juce::var> entry{span.first, span.second, span.midi};
            if (!span.originalDelta.empty())
            {
                juce::Array<juce::var> curve;
                for (const float v : span.originalDelta)
                    curve.add(v);
                entry.add(curve);
            }
            spans.add(entry);
        }
        obj->setProperty("analysisSpans", spans);
    }
    // What the note was centred on when it was cut in two (Note::SplitMark).
    if (!note.getSplitMarks().empty()) {
        juce::Array<juce::var> marks;
        for (const auto& mark : note.getSplitMarks())
            marks.add(juce::Array<juce::var>{static_cast<juce::int64>(mark.token), mark.centre});
        obj->setProperty("splitMarks", marks);
    }
    obj->setProperty("midiNote", note.getMidiNote());
    obj->setProperty("lastNonMacroMidiNote", note.getLastNonMacroMidiNote());
    obj->setProperty("macroPitchCenter", note.getMacroPitchCenter());
    obj->setProperty("originalMidiNote", note.getOriginalMidiNote());
    obj->setProperty("pitchOffset", note.getPitchOffset());
    obj->setProperty("volumeDb", note.getVolumeDb());
    if (note.getSibilantBalance() != 0.0f)
        obj->setProperty("sibilantBalance", note.getSibilantBalance());
    obj->setProperty("sourceAmplitude", note.getSourceAmplitude());
    obj->setProperty("formantShift", note.getFormantShift());
    obj->setProperty("rest", note.isRest());

    // Lyric/Phoneme
    if (note.hasLyric())
        obj->setProperty("lyric", note.getLyric());
    if (note.hasPhoneme())
        obj->setProperty("phoneme", note.getPhoneme());
    if (note.hasRenderedEdit())
        obj->setProperty("renderedEdit", true);

    // Pitch tool transformation parameters (non-destructive)
    obj->setProperty("tiltLeft", note.getTiltLeft());
    obj->setProperty("tiltRight", note.getTiltRight());
    obj->setProperty("tiltPivot", note.getTiltPivot());
    if (!note.getFrozenTilt().empty())
        obj->setProperty("frozenTilt", floatArrayToString(note.getFrozenTilt()));
    // The default (Auto) is not written.
    if (note.getSynthEngine() == Note::SynthEngine::RubberBand)
        obj->setProperty("synthEngine", "rubberband");
    else if (note.getSynthEngine() == Note::SynthEngine::VocoderRecordedHighs)
        obj->setProperty("synthEngine", "vocoderRecordedHighs");
    else if (note.getSynthEngine() == Note::SynthEngine::VocoderRecordedHighsFry)
        obj->setProperty("synthEngine", "vocoderRecordedHighsFry");
    else if (note.getSynthEngine() == Note::SynthEngine::Vocoder)
        obj->setProperty("synthEngine", "vocoder");
    if (note.isLocked())
        obj->setProperty("locked", true);
    // The stretches kept by hand, written only for the notes that have them.
    if (note.hasKeptRange())
    {
        obj->setProperty("keptHeadUntil", note.getKeptHeadUntil());
        obj->setProperty("keptTailFrom", note.getKeptTailFrom());
    }
    obj->setProperty("vibrato", note.getVibrato());
    obj->setProperty("pitchDrift", note.getPitchDrift());
    obj->setProperty("smoothLeftFrames", note.getSmoothLeftFrames());
    obj->setProperty("smoothRightFrames", note.getSmoothRightFrames());

    // Per-note original delta pitch (pristine curve from analysis). The
    // contours are saved as they are (as every float array is,
    // floatArrayToString): a note is refitted where its contour
    // is more than 0.0001 semitone off the recording (refitUntouchedCurves),
    // and kept to 4 places a value within that could reopen past it - 10
    // notes of a project worked through and saved came back off their fit,
    // and a drag anywhere refitted them (the user chose this, 2026-12-08,
    // "存檔改完整精度"; docs/spec/warp-layer.md section 7 item 10.11.9).
    // deltaPitch is compared with originalDeltaPitch for equality, so the
    // two are saved alike.
    if (includePitchData && note.hasOriginalDeltaPitch())
        obj->setProperty("originalDeltaPitch", floatArrayToString(note.getOriginalDeltaPitch()));
    if (includePitchData && note.hasBakedDeltaPitch())
        obj->setProperty("bakedDeltaPitch", floatArrayToString(note.getBakedDeltaPitch()));

    if (includeAnalysisCache) {
        if (note.hasDeltaPitch())
            obj->setProperty("deltaPitch", floatArrayToString(note.getDeltaPitch()));
        if (!note.getF0Values().empty())
            obj->setProperty("f0Values", floatArrayToString(note.getF0Values()));
    }

    // Per-note delta scale/offset
    if (std::abs(note.getDeltaScale() - 1.0f) > 0.0001f)
        obj->setProperty("deltaScale", note.getDeltaScale());
    if (std::abs(note.getDeltaOffset()) > 0.0001f)
        obj->setProperty("deltaOffset", note.getDeltaOffset());

    return juce::var(obj);
}

bool ProjectSerializer::noteFromJson(Note& note, const juce::var& json,
                                     float legacyPitchCenter) {
    if (!json.isObject())
        return false;
    const bool hadPitchCorrection = legacyPitchCenter > 0.0001f;

    const int startFrame = json.getProperty("startFrame", 0);
    const int endFrame = json.getProperty("endFrame", 0);
    note.setStartFrame(startFrame);
    note.setEndFrame(endFrame);
    // Backward compat: if srcStartFrame/srcEndFrame not in file, default to startFrame/endFrame
    note.setSrcStartFrame(static_cast<int>(json.getProperty("srcStartFrame", startFrame)));
    note.setSrcEndFrame(static_cast<int>(json.getProperty("srcEndFrame", endFrame)));
    note.setSrcStartOffset(static_cast<float>(static_cast<double>(json.getProperty("srcStartOffset", 0.0))));
    note.setSrcEndOffset(static_cast<float>(static_cast<double>(json.getProperty("srcEndOffset", 0.0))));
    note.setStartOffset(static_cast<float>(static_cast<double>(json.getProperty("startOffset", 0.0))));
    note.setEndOffset(static_cast<float>(static_cast<double>(json.getProperty("endOffset", 0.0))));
    // The analysed notes this one covers ("Restore note separation"). Absent
    // in projects saved before it was kept.
    if (const auto* spans = json.getProperty("analysisSpans", juce::var()).getArray()) {
        std::vector<Note::SourceSpan> loaded;
        for (const auto& span : *spans)
            if (span.isArray() && span.size() >= 3)
            {
                Note::SourceSpan entry{static_cast<int>(span[0]), static_cast<int>(span[1]),
                                       static_cast<float>(static_cast<double>(span[2])), {}};
                if (span.size() >= 4)
                    if (const auto* curve = span[3].getArray())
                        for (const auto& v : *curve)
                            entry.originalDelta.push_back(static_cast<float>(static_cast<double>(v)));
                loaded.push_back(std::move(entry));
            }
        note.setAnalysisSpans(std::move(loaded));
    }
    if (const auto* marks = json.getProperty("splitMarks", juce::var()).getArray()) {
        std::vector<Note::SplitMark> loaded;
        for (const auto& mark : *marks)
            if (mark.isArray() && mark.size() >= 2)
                loaded.push_back({static_cast<std::int64_t>(static_cast<juce::int64>(mark[0])),
                                  static_cast<float>(static_cast<double>(mark[1]))});
        note.setSplitMarks(std::move(loaded));
    }
    const float midiNote =
        static_cast<float>(json.getProperty("midiNote", 60.0));
    note.setMidiNote(midiNote);
    const float originalMidiNote = static_cast<float>(
        json.getProperty("originalMidiNote", midiNote));
    note.setOriginalMidiNote(originalMidiNote);
    // Projects written before lastNonMacroMidiNote existed used the analyzed
    // pitch as the macro source after any correction had been applied.
    const float legacySourceMidi = hadPitchCorrection ? originalMidiNote : midiNote;
    note.setLastNonMacroMidiNote(static_cast<float>(
        json.getProperty("lastNonMacroMidiNote", legacySourceMidi)));
    // Older projects kept only the project-wide strength, which the popup
    // used to show for every note; keep presenting that value.
    note.setMacroPitchCenter(static_cast<float>(
        json.getProperty("macroPitchCenter", legacyPitchCenter)));
    note.setPitchOffset(static_cast<float>(json.getProperty("pitchOffset", 0.0)));
    note.setVolumeDb(static_cast<float>(json.getProperty("volumeDb", 0.0)));
    note.setSibilantBalance(
        static_cast<float>(json.getProperty("sibilantBalance", 0.0)));
    note.setSourceAmplitude(static_cast<float>(json.getProperty("sourceAmplitude", 0.0)));
    note.setFormantShift(static_cast<float>(json.getProperty("formantShift", 0.0)));
    note.setRest(json.getProperty("rest", false));

    // Lyric/Phoneme
    auto lyric = json.getProperty("lyric", juce::var());
    if (!lyric.isVoid())
        note.setLyric(lyric.toString());

    auto phoneme = json.getProperty("phoneme", juce::var());
    if (!phoneme.isVoid())
        note.setPhoneme(phoneme.toString());

    // Pitch tool transformation parameters (with defaults for backwards compatibility)
    note.setFrozenTilt(stringToFloatArray(json.getProperty("frozenTilt", juce::var()).toString()));
    note.setTiltPivot(static_cast<float>(json.getProperty("tiltPivot", 0.5)));
    note.setTiltLeft(static_cast<float>(json.getProperty("tiltLeft", 0.0)));
    note.setTiltRight(static_cast<float>(json.getProperty("tiltRight", 0.0)));
    {
        const auto engineName = json.getProperty("synthEngine", "").toString();
        // A note with nothing stored is on Auto. Projects saved while the
        // vocoder on its own was the default stored nothing for it either,
        // so their notes move to Auto with everyone else's.
        note.setSynthEngine(engineName == "rubberband" ? Note::SynthEngine::RubberBand
                            : engineName == "vocoderRecordedHighs"
                                ? Note::SynthEngine::VocoderRecordedHighs
                            : engineName == "vocoderRecordedHighsFry"
                                ? Note::SynthEngine::VocoderRecordedHighsFry
                                : engineName == "vocoder" ? Note::SynthEngine::Vocoder
                                                          : Note::SynthEngine::Auto);
        // After the engine: a range kept by hand puts the note on
        // VocoderRecordedHighsFry whatever the file says beside it.
        if (json.hasProperty("keptHeadUntil") || json.hasProperty("keptTailFrom"))
            note.setKeptRange(
                static_cast<int>(json.getProperty("keptHeadUntil", Note::kKeepsNone)),
                static_cast<int>(json.getProperty("keptTailFrom", Note::kKeepsNone)));
    }
    note.setLocked(static_cast<bool>(json.getProperty("locked", false)));
    note.setVibrato(static_cast<float>(json.getProperty("vibrato", 1.0)));
    note.setPitchDrift(static_cast<float>(json.getProperty("pitchDrift", 1.0)));
    note.setSmoothLeftFrames(json.getProperty("smoothLeftFrames", 0));
    note.setSmoothRightFrames(json.getProperty("smoothRightFrames", 0));

    // Per-note original delta pitch (pristine curve from analysis)
    auto origDeltaStr = json.getProperty("originalDeltaPitch", juce::var());
    if (!origDeltaStr.isVoid() && origDeltaStr.toString().isNotEmpty())
        note.setOriginalDeltaPitch(stringToFloatArray(origDeltaStr.toString()));

    auto bakedDeltaStr = json.getProperty("bakedDeltaPitch", juce::var());
    if (!bakedDeltaStr.isVoid() && bakedDeltaStr.toString().isNotEmpty())
        note.setBakedDeltaPitch(stringToFloatArray(bakedDeltaStr.toString()));

    auto deltaStr = json.getProperty("deltaPitch", juce::var());
    if (!deltaStr.isVoid() && deltaStr.toString().isNotEmpty())
        note.setDeltaPitch(stringToFloatArray(deltaStr.toString()));
    auto f0ValuesStr = json.getProperty("f0Values", juce::var());
    if (!f0ValuesStr.isVoid() && f0ValuesStr.toString().isNotEmpty())
        note.setF0Values(stringToFloatArray(f0ValuesStr.toString()));
    const auto legacySynthWaveform =
        json.getProperty("synthWaveform", juce::var());
    const bool hasRenderedEdit =
        static_cast<bool>(json.getProperty("renderedEdit", false)) ||
        (!legacySynthWaveform.isVoid() &&
         legacySynthWaveform.toString().isNotEmpty());
    note.setRenderedEdit(hasRenderedEdit);
    if (hasRenderedEdit)
        note.setSynthDirty(false);
    // Per-note delta scale/offset
    note.setDeltaScale(static_cast<float>(json.getProperty("deltaScale", 1.0)));
    note.setDeltaOffset(static_cast<float>(json.getProperty("deltaOffset", 0.0)));

    return true;
}

juce::var ProjectSerializer::pitchDataToJson(const AudioData& audioData) {
    auto* obj = new juce::DynamicObject();

    // Store as compact strings for efficiency
    obj->setProperty("f0", floatArrayToString(audioData.f0));
    obj->setProperty("rawF0", floatArrayToString(audioData.rawF0));
    obj->setProperty("cleanedF0", floatArrayToString(audioData.cleanedF0));
    obj->setProperty("denseF0", floatArrayToString(audioData.denseF0));
    obj->setProperty("baseF0", floatArrayToString(audioData.baseF0));
    obj->setProperty("basePitch", floatArrayToString(audioData.basePitch));
    obj->setProperty("deltaPitch", floatArrayToString(audioData.deltaPitch));
    obj->setProperty("voicedMask", boolArrayToString(audioData.voicedMask));
    obj->setProperty("vadMask", boolArrayToString(audioData.vadMask));

    return juce::var(obj);
}

bool ProjectSerializer::pitchDataFromJson(AudioData& audioData, const juce::var& json) {
    if (!json.isObject())
        return false;

    audioData.f0 = stringToFloatArray(json.getProperty("f0", "").toString());
    loadProgress.report(1 / 9.0);
    audioData.rawF0 =
        stringToFloatArray(json.getProperty("rawF0", "").toString());
    loadProgress.report(2 / 9.0);
    audioData.cleanedF0 =
        stringToFloatArray(json.getProperty("cleanedF0", "").toString());
    loadProgress.report(3 / 9.0);
    audioData.denseF0 =
        stringToFloatArray(json.getProperty("denseF0", "").toString());
    loadProgress.report(4 / 9.0);
    audioData.baseF0 = stringToFloatArray(json.getProperty("baseF0", "").toString());
    loadProgress.report(5 / 9.0);
    if (audioData.baseF0.empty())
        audioData.baseF0 = audioData.f0; // Backward compatibility
    audioData.basePitch = stringToFloatArray(json.getProperty("basePitch", "").toString());
    loadProgress.report(6 / 9.0);
    audioData.deltaPitch = stringToFloatArray(json.getProperty("deltaPitch", "").toString());
    loadProgress.report(7 / 9.0);
    audioData.voicedMask = stringToBoolArray(json.getProperty("voicedMask", "").toString());
    loadProgress.report(8 / 9.0);
    audioData.vadMask = stringToBoolArray(json.getProperty("vadMask", "").toString());
    loadProgress.report(9 / 9.0);

    if (audioData.rawF0.empty()) {
        audioData.rawF0 = audioData.f0;
        if (audioData.voicedMask.size() == audioData.rawF0.size()) {
            for (size_t i = 0; i < audioData.rawF0.size(); ++i)
                if (!audioData.voicedMask[i])
                    audioData.rawF0[i] = 0.0f;
        }
    }
    if (audioData.cleanedF0.empty())
        audioData.cleanedF0 = audioData.rawF0;
    if (audioData.denseF0.empty())
        audioData.denseF0 = audioData.f0;

    return true;
}

juce::var ProjectSerializer::audioBufferToJson(const juce::AudioBuffer<float>& buffer) {
    auto* obj = new juce::DynamicObject();
    obj->setProperty("channels", buffer.getNumChannels());
    obj->setProperty("samples", buffer.getNumSamples());

    juce::Array<juce::var> channelData;
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch) {
        std::vector<float> samples(static_cast<size_t>(buffer.getNumSamples()));
        if (!samples.empty())
            std::copy(buffer.getReadPointer(ch),
                      buffer.getReadPointer(ch) + buffer.getNumSamples(),
                      samples.begin());
        channelData.add(floatArrayToString(samples));
    }
    obj->setProperty("data", channelData);
    return juce::var(obj);
}

bool ProjectSerializer::audioBufferFromJson(juce::AudioBuffer<float>& buffer, const juce::var& json) {
    if (!json.isObject())
        return false;

    auto* data = json.getProperty("data", juce::var()).getArray();
    if (!data)
        return false;

    const int channels = std::max(0, static_cast<int>(
        json.getProperty("channels", data->size())));
    const int samples = std::max(0, static_cast<int>(
        json.getProperty("samples", 0)));
    if (channels <= 0 || samples <= 0) {
        buffer.setSize(0, 0);
        return true;
    }

    buffer.setSize(channels, samples, false, false, true);
    buffer.clear();
    for (int ch = 0; ch < std::min(channels, data->size()); ++ch) {
        auto values = stringToFloatArray((*data)[ch].toString());
        const int count = std::min(samples, static_cast<int>(values.size()));
        if (count > 0)
            std::copy(values.begin(), values.begin() + count,
                      buffer.getWritePointer(ch));
    }
    return true;
}

juce::var ProjectSerializer::melSpectrogramToJson(const std::vector<std::vector<float>>& mel) {
    auto* obj = new juce::DynamicObject();
    obj->setProperty("frames", static_cast<int>(mel.size()));
    obj->setProperty("bins", mel.empty() ? 0 : static_cast<int>(mel.front().size()));

    std::vector<float> flat;
    size_t total = 0;
    for (const auto& frame : mel)
        total += frame.size();
    flat.reserve(total);
    for (const auto& frame : mel)
        flat.insert(flat.end(), frame.begin(), frame.end());
    obj->setProperty("data", floatArrayToString(flat));
    return juce::var(obj);
}

bool ProjectSerializer::melSpectrogramFromJson(std::vector<std::vector<float>>& mel, const juce::var& json) {
    if (!json.isObject())
        return false;

    const int frames = std::max(0, static_cast<int>(json.getProperty("frames", 0)));
    const int bins = std::max(0, static_cast<int>(json.getProperty("bins", 0)));
    if (frames <= 0 || bins <= 0) {
        mel.clear();
        return true;
    }

    auto flat = stringToFloatArray(json.getProperty("data", "").toString());
    mel.assign(static_cast<size_t>(frames), std::vector<float>(static_cast<size_t>(bins), 0.0f));
    const size_t count = std::min(flat.size(), static_cast<size_t>(frames) * static_cast<size_t>(bins));
    for (size_t i = 0; i < count; ++i)
        mel[i / static_cast<size_t>(bins)][i % static_cast<size_t>(bins)] = flat[i];
    return true;
}

juce::String ProjectSerializer::floatArrayToString(const std::vector<float>& arr) {
    if (arr.empty())
        return {};
    // The floats themselves, little-endian, in base 64: read back bit for bit
    // (the user chose this, 2026-12-08, "乙：二進位編碼"). Written as text to a
    // few places, a value the App counted as fitted could come back past
    // 0.0001 semitone and the note off its fit; the recorded pitch kept to
    // 0.01 Hz changed on the first save after an analysis
    // (docs/spec/warp-layer.md section 7 item 10.11.9).
    juce::MemoryBlock block(arr.size() * sizeof(float));
    auto* bytes = static_cast<char*>(block.getData());
    for (size_t i = 0; i < arr.size(); ++i) {
        std::uint32_t bits;
        std::memcpy(&bits, &arr[i], sizeof bits);
        bits = juce::ByteOrder::swapIfBigEndian(bits);
        std::memcpy(bytes + i * sizeof bits, &bits, sizeof bits);
    }
    return juce::String(kBinaryFloatsPrefix) + block.toBase64Encoding();
}

std::vector<float> ProjectSerializer::stringToFloatArray(const juce::String& str) {
    if (str.isEmpty())
        return {};

    if (str.startsWith(kBinaryFloatsPrefix)) {
        juce::MemoryBlock block;
        if (!block.fromBase64Encoding(str.substring(juce::String(kBinaryFloatsPrefix).length())))
            return {};
        const size_t count = block.getSize() / sizeof(float);
        std::vector<float> result(count);
        const auto* bytes = static_cast<const char*>(block.getData());
        for (size_t i = 0; i < count; ++i) {
            std::uint32_t bits;
            std::memcpy(&bits, bytes + i * sizeof bits, sizeof bits);
            bits = juce::ByteOrder::swapIfBigEndian(bits);
            std::memcpy(&result[i], &bits, sizeof bits);
        }
        return result;
    }
    // Projects saved before: the values as text.

    juce::StringArray parts;
    parts.addTokens(str, " ", "");

    std::vector<float> result;
    result.reserve(static_cast<size_t>(parts.size()));

    // Long arrays (the audio) report progress while a project file loads.
    const int n = parts.size();
    const int every = n > 100000 ? n / 50 : 0;
    for (int i = 0; i < n; ++i) {
        if (parts[i].isNotEmpty())
            result.push_back(parts[i].getFloatValue());
        if (every > 0 && i % every == 0)
            loadProgress.report(static_cast<double>(i) / n);
    }

    return result;
}

juce::String ProjectSerializer::boolArrayToString(const std::vector<bool>& arr) {
    if (arr.empty())
        return {};

    juce::String result;
    result.preallocateBytes(arr.size());

    for (bool b : arr) {
        result << (b ? '1' : '0');
    }

    return result;
}

std::vector<bool> ProjectSerializer::stringToBoolArray(const juce::String& str) {
    if (str.isEmpty())
        return {};

    // Read once from start to end: str[i] and str.length() each count the
    // UTF-8 text from its start, which made this quadratic (about 0.5 s a
    // lead track for a 4-minute song, 2026-11-29).
    std::vector<bool> result;
    for (auto p = str.getCharPointer(); !p.isEmpty(); ++p)
        result.push_back(*p == '1');

    return result;
}
