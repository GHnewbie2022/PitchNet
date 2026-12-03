#pragma once

#include <algorithm>
#include <cmath>
#include <initializer_list>

/**
 * What the ruler and the canvas grid share (the user, 2026-12-03: the
 * ruler's divisions did not follow the grid's when zoomed - "尺規跟著格線").
 * In beats the ruler's loop strip has a tick at every grid line (bars
 * longest, beats shorter, finer lines shortest), whatever the grid, adaptive
 * or fixed; bar numbers every 1, 2, 4... bars as they fit. In time the
 * ruler's labelled lines, its ticks and the canvas's lines are the same
 * lines (until then the canvas kept a line every 20 s below 10 points a
 * second, the ruler 30 s, 60 s...).
 */
namespace rulerMarks
{
/** Seconds between lines in time: 1 s from 200 points a second, 2, 4, 10,
 *  20 s from 10; further out the labels at least 60 points apart: 30 s,
 *  60 s, 2 min, 4 min, 10 min, else 20 min. */
inline double timeLineSeconds(double pointsPerSecond)
{
    if (pointsPerSecond >= 200.0)
        return 1.0;
    if (pointsPerSecond >= 100.0)
        return 2.0;
    if (pointsPerSecond >= 50.0)
        return 4.0;
    if (pointsPerSecond >= 25.0)
        return 10.0;
    if (pointsPerSecond >= 10.0)
        return 20.0;
    for (const double seconds : {30.0, 60.0, 120.0, 240.0, 600.0})
        if (seconds * pointsPerSecond >= 60.0)
            return seconds;
    return 1200.0;
}

/** Bars from one bar number to the next on the ruler: the fewest of 1, 2,
 *  4... that keeps `labelPoints` between numbers `pointsPerBar` apart; a
 *  multiple of `gridBars` (a grid of whole bars), so each number sits on a
 *  grid line. */
inline int barLabelStep(double pointsPerBar, double labelPoints, int gridBars = 1)
{
    int step = std::max(1, gridBars);
    while (step < (1 << 20) && static_cast<double>(step) * pointsPerBar < labelPoints)
        step *= 2;
    return step;
}

/** Calls `line(index, time)` for every multiple of `step` from just before
 *  `start` to just after `end` (seconds on the host timeline), from 0 when
 *  `fromZero`. The ruler and the grid each take theirs from here, so a line
 *  is in both or in neither. */
template <typename Line>
void forEachLine(double start, double end, double step, bool fromZero, Line &&line)
{
    if (!(step > 1.0e-9) || !(end >= start))
        return;
    long long index = static_cast<long long>(std::floor(start / step)) - 1;
    if (fromZero)
        index = std::max(0LL, index);
    for (;; ++index)
    {
        const double time = static_cast<double>(index) * step;
        if (time > end + step)
            break;
        line(index, time);
    }
}
} // namespace rulerMarks
