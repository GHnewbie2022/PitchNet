#pragma once

#include "../Models/Note.h"

#include <algorithm>
#include <limits>
#include <vector>

// The sung note before a note and the one after it, as the pitch tools read
// a note's neighbours (PitchCurveProcessor: a tilt or a smoothed edge meets
// the neighbour's contour): before = the note, not a rest and not the note
// itself, that ends latest among those ending at or before the note's start;
// after = the one that starts earliest among those starting at or after its
// end. Of notes level on that, the first in the list.
namespace noteneighbours
{
// One note's neighbours, looking at every note of the list.
inline const Note* before(const std::vector<Note>& notes, const Note& target)
{
    const Note* found = nullptr;
    int foundEnd = -1;
    for (const auto& candidate : notes)
    {
        if (&candidate == &target || candidate.isRest())
            continue;
        const int end = candidate.getEndFrame();
        if (end <= target.getStartFrame() && end > foundEnd)
        {
            found = &candidate;
            foundEnd = end;
        }
    }
    return found;
}

inline const Note* after(const std::vector<Note>& notes, const Note& target)
{
    const Note* found = nullptr;
    int foundStart = std::numeric_limits<int>::max();
    for (const auto& candidate : notes)
    {
        if (&candidate == &target || candidate.isRest())
            continue;
        const int start = candidate.getStartFrame();
        if (start >= target.getEndFrame() && start < foundStart)
        {
            found = &candidate;
            foundStart = start;
        }
    }
    return found;
}

// The same two notes for every note of a list in turn (2026-12-03: the whole
// list looked through twice for each of its notes was a quarter of a step
// of a dragged edge - PitchCurveProcessor::rebuildBaseFromNotes asks for
// every note's neighbours, three times a step). The notes are put in order of
// their ends and of their starts once; the list must stay as it is while the
// index is in use.
class Index
{
public:
    explicit Index(const std::vector<Note>& list) : notes(list)
    {
        for (size_t i = 0; i < notes.size(); ++i)
            if (!notes[i].isRest())
                byEnd.push_back(static_cast<int>(i));
        byStart = byEnd;
        // Stable: notes level on an edge stay in the list's order, so the
        // first of them is the one the look through the list finds.
        std::stable_sort(byEnd.begin(), byEnd.end(), [this](int a, int b) {
            return at(a).getEndFrame() < at(b).getEndFrame();
        });
        std::stable_sort(byStart.begin(), byStart.end(), [this](int a, int b) {
            return at(a).getStartFrame() < at(b).getStartFrame();
        });
    }

    const Note* before(const Note& target) const
    {
        // Past the last note that ends at or before the target's start.
        auto past = std::upper_bound(byEnd.begin(), byEnd.end(), target.getStartFrame(),
                                     [this](int frame, int i) { return frame < at(i).getEndFrame(); });
        while (past != byEnd.begin())
        {
            const int end = at(*(past - 1)).getEndFrame();
            if (end <= -1)
                return nullptr;
            const auto first = std::lower_bound(byEnd.begin(), past, end,
                                                [this](int i, int frame) { return at(i).getEndFrame() < frame; });
            for (auto it = first; it != past; ++it)
                if (&at(*it) != &target)
                    return &at(*it);
            past = first; // the target alone ends there: the notes ending before it
        }
        return nullptr;
    }

    const Note* after(const Note& target) const
    {
        // The first note that starts at or after the target's end.
        auto first = std::lower_bound(byStart.begin(), byStart.end(), target.getEndFrame(),
                                      [this](int i, int frame) { return at(i).getStartFrame() < frame; });
        while (first != byStart.end())
        {
            const int start = at(*first).getStartFrame();
            if (start == std::numeric_limits<int>::max())
                return nullptr;
            const auto past = std::upper_bound(first, byStart.end(), start,
                                               [this](int frame, int i) { return frame < at(i).getStartFrame(); });
            for (auto it = first; it != past; ++it)
                if (&at(*it) != &target)
                    return &at(*it);
            first = past; // the target alone starts there: the notes starting after it
        }
        return nullptr;
    }

private:
    const Note& at(int i) const { return notes[static_cast<size_t>(i)]; }

    const std::vector<Note>& notes;
    std::vector<int> byEnd, byStart;
};
} // namespace noteneighbours
