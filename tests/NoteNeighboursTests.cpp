// 2026-12-03 (a step of a dragged edge: PitchCurveProcessor::rebuildBaseFromNotes
// looked through the whole list of notes twice for each note's neighbours,
// three times a step - a quarter of the step): the neighbours are found from
// the notes put in order once (noteneighbours::Index). They are the same two
// notes the look through the list finds, for every note of a list: a song's
// notes, and lists with rests, notes level on an edge, notes of no length,
// notes over one another, notes before the start, the list out of order.
// And for a song's worth of notes the index is the cheaper.
#include "../Source/Utils/NoteNeighbours.h"
#include "TestAssert.h"

#include <chrono>
#include <cstdio>
#include <limits>
#include <random>
#include <vector>

namespace
{
int differing(const std::vector<Note> &notes)
{
  const noteneighbours::Index index(notes);
  int wrong = 0;
  for (const auto &note : notes)
  {
    if (index.before(note) != noteneighbours::before(notes, note))
      ++wrong;
    if (index.after(note) != noteneighbours::after(notes, note))
      ++wrong;
  }
  return wrong;
}

std::vector<Note> song(int count, unsigned seed)
{
  std::mt19937 random(seed);
  std::uniform_int_distribution<int> length(9, 70), rest(0, 30), touching(0, 2), isRest(0, 9);
  std::vector<Note> notes;
  int frame = 20;
  for (int i = 0; i < count; ++i)
  {
    const int frames = length(random);
    notes.emplace_back(frame, frame + frames, 60.0f);
    notes.back().setRest(isRest(random) == 0);
    frame += frames + (touching(random) == 0 ? 0 : rest(random));
  }
  return notes;
}

void theSameNeighbours()
{
  for (unsigned seed = 1; seed <= 5; ++seed)
    CHECK(differing(song(50 * static_cast<int>(seed), seed)) == 0);

  // Lists no song has: few frames for many notes, so edges are level and
  // notes lie over one another; some of no length or ending before they
  // start; some before the start of the song; in any order.
  std::mt19937 random(9);
  int wrong = 0, found = 0;
  for (int round = 0; round < 400; ++round)
  {
    std::uniform_int_distribution<int> count(1, 40), start(-6, 30), length(-2, 8), isRest(0, 4);
    std::vector<Note> notes;
    const int n = count(random);
    for (int i = 0; i < n; ++i)
    {
      const int from = start(random);
      notes.emplace_back(from, from + length(random), 60.0f);
      notes.back().setRest(isRest(random) == 0);
    }
    wrong += differing(notes);
    const noteneighbours::Index index(notes);
    for (const auto &note : notes)
      found += (index.before(note) != nullptr) + (index.after(note) != nullptr);
  }
  CHECK(wrong == 0);
  CHECK(found > 4000); // (the lists do have neighbours to find)

  // Edges at the ends of what a frame can be.
  {
    const int most = std::numeric_limits<int>::max();
    std::vector<Note> notes;
    notes.emplace_back(-10, -1, 60.0f);
    notes.emplace_back(-1, -1, 60.0f);
    notes.emplace_back(0, 0, 60.0f);
    notes.emplace_back(0, 5, 60.0f);
    notes.emplace_back(5, most, 60.0f);
    notes.emplace_back(most, most, 60.0f);
    notes.emplace_back(most, most, 60.0f);
    CHECK(differing(notes) == 0);
  }
  // Nothing but rests, one note, no notes.
  {
    std::vector<Note> notes;
    CHECK(differing(notes) == 0);
    notes.emplace_back(0, 10, 60.0f);
    CHECK(differing(notes) == 0);
    notes.emplace_back(10, 20, 60.0f);
    notes[0].setRest(true);
    notes[1].setRest(true);
    CHECK(differing(notes) == 0);
  }
}

void theIndexIsCheaper()
{
  const auto notes = song(900, 3);
  const auto time = [&](bool indexed)
  {
    const auto start = std::chrono::steady_clock::now();
    long found = 0;
    for (int round = 0; round < 20; ++round)
    {
      if (indexed)
      {
        const noteneighbours::Index index(notes);
        for (const auto &note : notes)
          found += (index.before(note) != nullptr) + (index.after(note) != nullptr);
      }
      else
      {
        for (const auto &note : notes)
          found += (noteneighbours::before(notes, note) != nullptr) + (noteneighbours::after(notes, note) != nullptr);
      }
    }
    CHECK(found > 0);
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 20.0;
  };
  const double listMs = time(false), indexMs = time(true);
  std::printf("every neighbour of 900 notes: through the list %.3f ms, from the index %.3f ms\n", listMs, indexMs);
  CHECK(indexMs * 3.0 < listMs);
}
} // namespace

int main()
{
  theSameNeighbours();
  theIndexIsCheaper();
  std::printf("NoteNeighboursTests: all passed\n");
  return 0;
}
