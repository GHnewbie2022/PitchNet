// Which reference track added together is the accompaniment when there is
// none yet (multi-lead plan, section 2.6; Audio/AccompanimentPick.h).
#include "../Source/Audio/AccompanimentPick.h"
#include "TestAssert.h"

#include <cstdio>

int main()
{
    using accompaniment::Candidate;
    // 1. One: it. None: none.
    CHECK(accompaniment::pick({{180.0, 0.1}}) == 0);
    CHECK(accompaniment::pick({}) == -1);
    // 2. Lengths far apart: the longest, however quiet.
    CHECK(accompaniment::pick({{30.0, 0.5}, {224.0, 0.05}, {120.0, 0.3}}) == 1);
    // 3. Within 2% of the longest: the fullest of those.
    CHECK(accompaniment::pick({{224.0, 0.08}, {222.0, 0.21}, {100.0, 0.9}}) == 1);
    CHECK(accompaniment::pick({{224.0, 0.21}, {218.0, 0.5}}) == 0); // 218 is more than 2% short
    std::printf("AccompanimentPickTests: all passed\n");
    return 0;
}
