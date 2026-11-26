#pragma once

#include "../../JuceHeader.h"
#include "../../Utils/Constants.h"
#include "../../Utils/UI/Theme.h"
#include "../../Utils/Localization.h"
#include "../../Models/Project.h"
#include <functional>
#include <optional>
#include <vector>

// =============================================================================
// Audio export utilities — extracted from the anonymous namespace in
// MainComponent.cpp to reduce file size and improve discoverability.
// =============================================================================

namespace ExportHelper {

enum class ExportFormat { wav, flac, aiff, ogg };

// What is exported (spec section 15, the track list): the voice as ever,
// one of the session's reference tracks, or all of them as they play
// together (Mixdown.h). Chosen each time - it is not kept with the other
// settings, so an export is the voice unless the user says otherwise.
enum class ExportTrack { voice, reference, mix };

struct ExportSettings {
  ExportTrack track = ExportTrack::voice;
  juce::String trackId; // ExportTrack::reference: which
  ExportFormat format = ExportFormat::wav;
  int sampleRate = SAMPLE_RATE;
  int channels = 1;
  int bitsPerSample = 16;
};

juce::String getFormatDisplayName(ExportFormat format);
juce::String getFormatExtension(ExportFormat format);
juce::String getFormatWildcard(ExportFormat format);

juce::AudioBuffer<float> convertChannels(const juce::AudioBuffer<float> &input,
                                          int outChannels);
juce::AudioBuffer<float> resampleAudio(const juce::AudioBuffer<float> &input,
                                        int sourceRate, int targetRate);

juce::AudioFormat *findFormatForExtension(juce::AudioFormatManager &manager,
                                           const juce::String &extension);

/** What an export writes, or why it cannot. */
struct ExportAudio {
  juce::AudioBuffer<float> audio; // at settings.sampleRate, settings.channels
  float mixPeak = 0.0f;           // of the whole: over 1 clips in a fixed-point file
  juce::String error;             // empty when the audio is there
};

/** A reference track of the session, as an export needs it. */
struct ExportReference {
  juce::String id;
  juce::String name;    // as the dialog lists it
  juce::File file;
  float gainDb = -6.0f; // its fader: for the whole only
  bool heard = true;    // as every track's mute and solo leave it: for the whole only
};

/**
 * The audio of the track `settings` asks for, at its channels and rate.
 *   voice      `voice` as it was always exported: the channels, then the
 *              rate, no fader.
 *   reference  that track's file, the same way (no fader either).
 *   mix        the tracks as they play together (Mixdown.h): each that is
 *              heard - not muted, and soloed if any track is - at its fader.
 * `voice` is the project's audio as playback builds it (sourceaudio::build);
 * it is not read for a reference track alone. Reads the reference tracks'
 * files: not for the message thread on a long song.
 */
ExportAudio buildExportAudio(const ExportSettings &settings,
                             const juce::AudioBuffer<float> &voice, int voiceRate,
                             float voiceDb, bool voiceHeard,
                             const std::vector<ExportReference> &references);

/** The name an export of `settings.track` is offered under, beside the
 *  voice's own (`voiceExport`, with or without an extension): "_mix" for
 *  the whole, "_<track name>" for a reference track. */
juce::File exportFileFor(const juce::File &voiceExport, const ExportSettings &settings,
                         const std::vector<ExportReference> &references);

/** `references`: the session's reference tracks that have a file. With any,
 *  the dialog asks which track. The recording's own rate is named under the
 *  rate chosen. */
void showExportSettingsDialogAsync(
    juce::Component *parent, int inputSampleRate,
    const std::optional<ExportSettings> &savedSettings,
    std::function<void(std::optional<ExportSettings>)> onDone,
    const std::vector<ExportReference> &references = {});

/** The dialog's content alone, for a screenshot and for tests. */
std::unique_ptr<juce::Component> makeExportSettingsContent(
    int inputSampleRate, const std::vector<ExportReference> &references,
    std::function<void(std::optional<ExportSettings>)> onDone = {});
/** Its parts, by name (null when the content has none). */
juce::ComboBox *exportTrackBox(juce::Component &content);
juce::Button *exportConfirmButton(juce::Component &content);

} // namespace ExportHelper
