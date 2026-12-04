#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <functional>
#include <thread>
#include <vector>

/**
 * What the ARA renderers were asked for and put out, block by block, kept for
 * the last few seconds and written to a file when the host began to play
 * under a preview (PitchNetDocumentController::stopPreview).
 *
 * 2026-12-04, the user in Cubase: with the cursor at the project's start, the
 * space bar during the headphone audition cut it off with a click; from the
 * middle of the song it ended cleanly. The log's counts were the same for
 * both (2 blocks while the host played, then the fade): what tells the two
 * apart is not in what the renderer counted, so here is what it was given -
 * when each block came, on which thread, for which place on the timeline -
 * and what it put into it.
 */
namespace rendertrace
{
/** Off unless PITCHNET_RENDER_TRACE is set when the plugin loads (the user,
 *  2026-12-04: off by default, the clicks it was written for are fixed):
 *  nothing is kept and no file is written. */
inline bool enabled()
{
  static const bool on =
      juce::SystemStats::getEnvironmentVariable("PITCHNET_RENDER_TRACE", {}).isNotEmpty();
  return on;
}

struct Row
{
  double ms = 0.0;         // juce::Time::getMillisecondCounterHiRes
  juce::int64 time = 0;    // the block's place on the host's timeline, samples
  juce::int64 at = 0;      // editor: where its preview reads next
  int samples = 0;
  float in = 0.0f;         // the block as it came: its peak
  float out = 0.0f;        // ... and as it left
  float first = 0.0f;      // its first and last sample as it left (channel 0)
  float last = 0.0f;
  juce::uint16 thread = 0;
  juce::uint16 renderer = 0;
  char role = '?';         // E editor renderer, P playback renderer, W the window's request
  char path = '?';         // which way through the renderer (see the file's own legend)
  bool playing = false;
  bool realtime = false;
};

inline juce::uint16 threadTag()
{
  return static_cast<juce::uint16>(
      std::hash<std::thread::id>{}(std::this_thread::get_id()) & 0xffff);
}

inline juce::uint16 rendererTag(const void *renderer)
{
  return static_cast<juce::uint16>((reinterpret_cast<std::uintptr_t>(renderer) >> 4) & 0xffff);
}

class Trace
{
public:
  static constexpr int kRows = 8192;

  /** Any thread, never waits. Not kept while a file is being written. */
  void add(const Row &row) noexcept
  {
    if (!enabled() || frozen.load(std::memory_order_relaxed))
      return;
    rows[next.fetch_add(1, std::memory_order_relaxed) % kRows] = row;
  }

  /** The rows of the last `seconds`, oldest first. Message thread; call
   *  freeze() a moment before and thaw() after. */
  std::vector<Row> recent(double seconds) const
  {
    std::vector<Row> kept;
    const juce::uint32 written = next.load();
    const int count = static_cast<int>(std::min<juce::uint32>(written, kRows));
    double newest = 0.0;
    for (int i = 0; i < count; ++i)
      newest = std::max(newest, rows[static_cast<size_t>(i)].ms);
    for (int i = 0; i < count; ++i)
      if (rows[static_cast<size_t>(i)].ms >= newest - seconds * 1000.0)
        kept.push_back(rows[static_cast<size_t>(i)]);
    std::sort(kept.begin(), kept.end(),
              [](const Row &a, const Row &b) { return a.ms < b.ms; });
    return kept;
  }

  void freeze() { frozen.store(true); }
  void thaw() { frozen.store(false); }

  /** The rows as text, times from the first row. */
  static juce::String text(const std::vector<Row> &rows)
  {
    juce::String out;
    out << "role: E editor renderer, P playback renderer, W the window\n"
        << "path (E): H held note going on, L/C a lock was busy (block left as it came), "
           "a/c another renderer has the preview, A held note, N no preview (cleared), "
           "P preview written, E preview written to its end, T the host's playback took it over "
           "(block left as it came), B the host plays and no preview (block left as it came)\n"
        << "path (P): l a lock was busy, s stopped, f stopped: what would have come, faded out, n no regions, R the playback rendered\n"
        << "path (W): S a preview asked for, A a held note's audio given, X stopped\n"
        << "path p/r (E or P): the renderer was prepared / released\n"
        << "timeline -1: the host gave no position; previewAt for W/S: the request's number\n"
        << "ms\trole\trenderer\tthread\trealtime\tplaying\ttimeline\tsamples\tpath\tin\tout\tfirst\tlast\tpreviewAt\n";
    const double start = rows.empty() ? 0.0 : rows.front().ms;
    for (const auto &row : rows)
      out << juce::String(row.ms - start, 2) << "\t" << juce::String::charToString(row.role)
          << "\t" << juce::String(row.renderer) << "\t" << juce::String(row.thread) << "\t"
          << (row.realtime ? "rt" : "-") << "\t" << (row.playing ? "play" : "stop") << "\t"
          << juce::String(row.time) << "\t" << juce::String(row.samples) << "\t"
          << juce::String::charToString(row.path) << "\t" << juce::String(row.in, 4) << "\t"
          << juce::String(row.out, 4) << "\t" << juce::String(row.first, 4) << "\t"
          << juce::String(row.last, 4) << "\t" << juce::String(row.at) << "\n";
    return out;
  }

private:
  std::array<Row, kRows> rows{};
  std::atomic<juce::uint32> next{0};
  std::atomic<bool> frozen{false};
};

//==============================================================================
// One block of a renderer: begin() before it renders, end() after.

inline float peak(const juce::AudioBuffer<float> &buffer)
{
  return buffer.getNumChannels() > 0 && buffer.getNumSamples() > 0
             ? buffer.getMagnitude(0, buffer.getNumSamples())
             : 0.0f;
}

inline Row begin(char role, const void *renderer, const juce::AudioBuffer<float> &buffer,
                 bool realtime, const juce::AudioPlayHead::PositionInfo &position)
{
  Row row;
  row.ms = juce::Time::getMillisecondCounterHiRes();
  row.role = role;
  row.renderer = rendererTag(renderer);
  row.thread = threadTag();
  row.realtime = realtime;
  row.playing = position.getIsPlaying();
  row.time = position.getTimeInSamples().orFallback(-1);
  row.samples = buffer.getNumSamples();
  row.in = peak(buffer);
  return row;
}

inline void end(Trace &trace, Row row, const juce::AudioBuffer<float> &buffer, char path,
                juce::int64 at = 0)
{
  row.path = path;
  row.at = at;
  row.out = peak(buffer);
  if (buffer.getNumChannels() > 0 && buffer.getNumSamples() > 0)
  {
    row.first = buffer.getSample(0, 0);
    row.last = buffer.getSample(0, buffer.getNumSamples() - 1);
  }
  trace.add(row);
}

/** Something that is not a block: a renderer prepared or released, the
 *  window's request. */
inline void mark(Trace &trace, char role, char path, const void *renderer = nullptr,
                 juce::int64 at = 0)
{
  Row row;
  row.ms = juce::Time::getMillisecondCounterHiRes();
  row.role = role;
  row.path = path;
  row.renderer = rendererTag(renderer);
  row.thread = threadTag();
  row.at = at;
  trace.add(row);
}

/** The last `seconds` to `file`; the number of rows written. Message thread. */
inline int write(Trace &trace, double seconds, const juce::File &file)
{
  trace.freeze();
  const auto rows = trace.recent(seconds);
  trace.thaw();
  if (rows.empty())
    return 0;
  file.getParentDirectory().createDirectory();
  return file.replaceWithText(Trace::text(rows)) ? static_cast<int>(rows.size()) : 0;
}
} // namespace rendertrace
