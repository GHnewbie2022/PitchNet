#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

/**
 * The output limiter of the standalone App (spec: tracks-and-session.md,
 * "輸出限制器"): the whole as it plays and as it is exported is kept at
 * -0.1 dBFS, sample peak. The user chose it (2026-12-05) over x42-dpl and
 * the LSP limiter, which "wobble" when they take a lot off: each peak there
 * pulls the whole mix down for a while.
 *
 * The waveform is cut at its zero crossings into half-cycles, each channel
 * on its own. A half-cycle that never goes over the ceiling passes with a
 * gain of exactly 1, so audio under the ceiling comes out sample for sample
 * as it went in. Inside one that goes over, the gain is set at its local
 * maxima of |x|: the record highs seen from its start up to its peak, and
 * those seen from its end back to the peak. Each of these nodes takes the
 * gain that puts it on the ceiling (1 if it is under); the gain goes in a
 * straight line from node to node, and holds the first and the last node's
 * value out to the crossings. This is how A.O.M. Invisible Limiter G3 was
 * measured to work (oversampling #1, channel link 0%; residual against it
 * -35.7 dBFS on the test song, the user: "很大聲的情況聽不出差異").
 *
 * A half-cycle longer than maxHalfCycle (very low frequencies, DC) is cut at
 * its quietest sample in its later half instead, so every gain is known at
 * most maxHalfCycle samples after the sample it is for.
 */
namespace outputlimiter
{
constexpr float kCeiling = 0.98855309f;        // -0.1 dBFS
constexpr double kMaxHalfCycleSeconds = 0.050; // 2400 samples at 48 kHz

inline int maxHalfCycle(double sampleRate)
{
    return std::max(2, static_cast<int>(std::lround(kMaxHalfCycleSeconds * sampleRate)));
}

/** A sample times its gain, never past the ceiling. */
inline float apply(float x, double gain)
{
    const float y = static_cast<float>(static_cast<double>(x) * gain);
    return y > kCeiling ? kCeiling : (y < -kCeiling ? -kCeiling : y);
}

/** The gains of one channel. Nothing is allocated in compute() for up to
 *  the samples reserve() was given. */
class Gains
{
public:
    void reserve(int samples, int maxLen)
    {
        cuts.reserve(static_cast<size_t>(samples) + 2);
        nodes.reserve(static_cast<size_t>(maxLen) + 2);
        right.reserve(static_cast<size_t>(maxLen) + 2);
    }

    /** x[0, n), where x[0] begins a half-cycle: the gain of every sample into
     *  g[0, n). The half-cycle that runs into n is taken as ending there. */
    void compute(const float* x, int n, int maxLen, double* g)
    {
        cuts.clear();
        cuts.push_back(0);
        int start = 0;
        for (int i = 1; i < n; ++i)
        {
            if ((x[i] >= 0.0f) != (x[i - 1] >= 0.0f))
            {
                cuts.push_back(i);
                start = i;
            }
            else if (i - start >= maxLen)
            {
                // no crossing in time: the quietest sample of the later half
                int best = start + maxLen / 2;
                for (int j = best; j <= i; ++j)
                    if (std::fabs(x[j]) < std::fabs(x[best]))
                        best = j;
                if (best <= start)
                    best = i;
                cuts.push_back(best);
                start = best;
            }
        }
        cuts.push_back(n);

        for (size_t k = 0; k + 1 < cuts.size(); ++k)
            halfCycle(x, cuts[k], cuts[k + 1], g);
    }

    /** After compute(): where the half-cycle holding sample `index` begins
     *  (`index` past the last sample: the end). */
    int halfCycleStart(int index) const
    {
        const auto it = std::upper_bound(cuts.begin(), cuts.end(), index);
        return it == cuts.begin() ? 0 : *(it - 1);
    }

private:
    std::vector<int> cuts, nodes, right;

    void halfCycle(const float* x, int a, int e, double* g)
    {
        const auto ax = [x](int i) { return static_cast<double>(std::fabs(x[i])); };
        int m = a;
        for (int i = a; i < e; ++i)
            if (ax(i) > ax(m))
                m = i;
        if (e <= a || ax(m) <= static_cast<double>(kCeiling))
        {
            std::fill(g + a, g + e, 1.0);
            return;
        }
        const auto isMax = [&](int i) {
            return (i == a || ax(i) >= ax(i - 1)) && (i + 1 >= e || ax(i) >= ax(i + 1));
        };
        nodes.clear();
        double record = 0.0;
        for (int i = a; i <= m; ++i)
            if (isMax(i) && ax(i) > record)
            {
                record = ax(i);
                nodes.push_back(i);
            }
        if (nodes.empty() || nodes.back() != m)
            nodes.push_back(m);
        right.clear();
        record = 0.0;
        for (int i = e - 1; i > m; --i)
            if (isMax(i) && ax(i) > record)
            {
                record = ax(i);
                right.push_back(i);
            }
        nodes.insert(nodes.end(), right.rbegin(), right.rend());

        const double ceiling = static_cast<double>(kCeiling);
        const auto nodeGain = [&](int i) { return std::min(1.0, ceiling / ax(i)); };
        const auto put = [&](int i, double gain) {
            if (ax(i) * gain > ceiling)
                gain = ceiling / ax(i);
            g[i] = gain;
        };
        for (int i = a; i < nodes.front(); ++i)
            put(i, nodeGain(nodes.front()));
        for (size_t j = 0; j + 1 < nodes.size(); ++j)
        {
            const int p = nodes[j], q = nodes[j + 1];
            const double gp = nodeGain(p), gq = nodeGain(q);
            for (int i = p; i < q; ++i)
                put(i, gp + (gq - gp) * static_cast<double>(i - p) / static_cast<double>(q - p));
        }
        for (int i = nodes.back(); i < e; ++i)
            put(i, nodeGain(nodes.back()));
    }
};

/** One channel of a whole file, limited in place (the export). */
inline void limit(float* x, int n, double sampleRate)
{
    if (n <= 0)
        return;
    const int maxLen = maxHalfCycle(sampleRate);
    Gains gains;
    gains.reserve(n, maxLen);
    std::vector<double> g(static_cast<size_t>(n));
    gains.compute(x, n, maxLen, g.data());
    for (int i = 0; i < n; ++i)
        x[i] = apply(x[i], g[static_cast<size_t>(i)]);
}

/**
 * One channel as it plays, block by block, with no delay: each block is
 * given with what is to follow it (read ahead from the audio in memory), at
 * least maxHalfCycle samples of it. Given exactly what then follows, the
 * blocks come out the same as limit() makes the whole.
 */
class Stream
{
public:
    /** maxBlock: the longest block; maxFuture: the most read ahead. Not for
     *  the audio thread. */
    void prepare(int maxBlock, int maxFutureSamples, double sampleRate)
    {
        maxLen = maxHalfCycle(sampleRate);
        capacity = maxLen + maxBlock + maxFutureSamples;
        window.assign(static_cast<size_t>(capacity), 0.0f);
        gains.assign(static_cast<size_t>(capacity), 1.0);
        computer.reserve(capacity, maxLen);
        reset();
    }

    /** What plays next does not follow what played last. */
    void reset()
    {
        historyLength = 0;
        futureBase = 0;
        futureLength = 0;
    }

    int maxHalfCycleSamples() const { return maxLen; }

    /** block[0, n) limited in place; future[0, f): what is expected to follow
     *  it. False (and the block only held at the ceiling) when it does not
     *  fit what prepare() was given. */
    bool process(float* block, int n, const float* future, int f)
    {
        if (capacity == 0 || historyLength + n + f > capacity)
        {
            for (int i = 0; i < n; ++i)
                block[i] = apply(block[i], 1.0);
            reset();
            return false;
        }
        float* w = window.data();
        std::copy(block, block + n, w + historyLength);
        std::copy(future, future + f, w + historyLength + n);
        const int total = historyLength + n + f;
        computer.compute(w, total, maxLen, gains.data());
        for (int i = 0; i < n; ++i)
            block[i] = apply(block[i], gains[static_cast<size_t>(historyLength + i)]);

        futureBase = historyLength + n;
        futureLength = f;
        // Kept for the next block: the half-cycle this one ends in, as it came.
        const int keepFrom = computer.halfCycleStart(futureBase);
        const int kept = futureBase - keepFrom;
        std::copy(w + keepFrom, w + futureBase, w);
        historyLength = kept;
        return true;
    }

    /** After process(): the gain for what follows the block, sample i of the
     *  future given (good for i < f - maxHalfCycle). */
    double futureGain(int i) const
    {
        if (i < 0 || i >= futureLength)
            return 1.0;
        return gains[static_cast<size_t>(futureBase + i)];
    }

private:
    int maxLen = 2400, capacity = 0;
    std::vector<float> window;
    std::vector<double> gains;
    Gains computer;
    int historyLength = 0, futureBase = 0, futureLength = 0;
};
} // namespace outputlimiter
