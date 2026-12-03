#pragma once

#include <array>
#include <cmath>

/**
 * The adaptive beat grid (the user, 2026-12-03: finer the more the view is
 * zoomed in, as Cubase's Adapt to Zoom; the default grid). At each zoom the
 * grid is the finest step whose lines stay kMinSpacing points apart: a note
 * value from 1/64 to 1/2 that divides the bar, else 1, 2 or 4 bars (4 also
 * when even that is closer). Snap (J) follows the lines shown.
 * (1/64 since 2026-12-04, the user: "格線最小可能要做到 1/64，現在是 1/32
 * 有點不太夠" - a note's edge snaps to these lines.)
 */
namespace adaptiveGrid
{
/** Points between two neighbouring lines, at the least. */
constexpr double kMinSpacing = 16.0;

struct Step
{
    int bars = 0;              // whole bars, or 0 for a note value
    double quarterNotes = 1.0; // its length in quarter notes

    bool operator==(const Step& other) const
    {
        return bars == other.bars && std::abs(quarterNotes - other.quarterNotes) < 1.0e-9;
    }
    bool operator!=(const Step& other) const { return !(*this == other); }
};

/** Whether `barQuarterNotes` holds a whole number of `value`. */
inline bool fitsTheBar(double value, double barQuarterNotes)
{
    const double count = barQuarterNotes / value;
    return std::abs(count - std::round(count)) < 1.0e-6;
}

/** The step at `pointsPerQuarterNote` of zoom, for a bar of
 *  `barQuarterNotes` (4 in 4/4, 3 in 3/4 and 6/8). */
inline Step choose(double pointsPerQuarterNote, double barQuarterNotes)
{
    if (pointsPerQuarterNote > 0.0 && barQuarterNotes > 0.0)
    {
        constexpr std::array<double, 6> notes{0.0625, 0.125, 0.25, 0.5, 1.0, 2.0}; // 1/64 .. 1/2
        for (const double value : notes)
            if (value < barQuarterNotes - 1.0e-9 && fitsTheBar(value, barQuarterNotes)
                && value * pointsPerQuarterNote >= kMinSpacing)
                return {0, value};
        for (const int bars : {1, 2})
            if (bars * barQuarterNotes * pointsPerQuarterNote >= kMinSpacing)
                return {bars, bars * barQuarterNotes};
    }
    return {4, 4.0 * barQuarterNotes};
}
} // namespace adaptiveGrid
