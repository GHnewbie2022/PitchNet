#pragma once

#include "../Components/Motion.h"

#include <algorithm>
#include <cmath>

/**
 * The piano roll's view going from one place and zoom to another (motion.md
 * section 3: Shift+S, Shift+F): what is in view, as a span of time and a
 * span of rows, eased on the shared curve.
 *
 * The span's size goes in even steps of scale (its logarithm on the curve),
 * so a zoom from the whole song to two seconds looks as quick at the start
 * as at the end; where it is goes with the size, so the point that stays
 * put on screen stays put the whole way (a zoom with a pan in it moves
 * about the one point the two views share). Same size at both ends: a plain
 * slide.
 */
struct ViewGlide
{
    static constexpr float kMs = 250.0f; // a key (motion.md section 2 item 5: keys shorter)

    /** One axis of what is in view: where it starts and how much of it. */
    struct Span
    {
        double start = 0.0, size = 1.0;
        bool operator==(const Span& other) const { return start == other.start && size == other.size; }
    };
    struct View
    {
        Span time, rows; // seconds; semitones from the top row
    };

    /** One axis, `e` (0..1, already eased) of the way from `a` to `b`. */
    static Span between(Span a, Span b, double e)
    {
        if (e <= 0.0)
            return a;
        if (e >= 1.0)
            return b;
        if (!(a.size > 0.0) || !(b.size > 0.0) || std::abs(std::log(b.size / a.size)) < 1.0e-4)
            return {a.start + (b.start - a.start) * e, a.size + (b.size - a.size) * e};
        const double size = a.size * std::pow(b.size / a.size, e);
        // The start goes as far of its way as the size has gone of its own.
        const double along = (size - a.size) / (b.size - a.size);
        return {a.start + (b.start - a.start) * along, size};
    }

    static View between(const View& a, const View& b, double e)
    {
        return {between(a.time, b.time, e), between(a.rows, b.rows, e)};
    }

    View from, to;
    float elapsed = 0.0f, total = 1.0f;
    bool active = false;

    void start(const View& now, const View& target)
    {
        from = now;
        to = target;
        elapsed = 0.0f;
        total = kMs * motion::slowedBy();
        active = true;
    }

    /** One step of `ms`: the view now. Ends exactly at `to` (and stops). */
    View advance(float ms)
    {
        elapsed += ms;
        const float f = std::clamp(elapsed / total, 0.0f, 1.0f);
        if (f >= 1.0f)
        {
            active = false;
            return to;
        }
        return between(from, to, motion::ease(f));
    }
};
