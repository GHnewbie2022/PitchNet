// The spans of a pass that go back to the recording (ResetSpans.h).
#include "TestAssert.h"

#include "../Source/Audio/Synthesis/ResetSpans.h"

#include <cstdio>

namespace
{
using Spans = std::vector<std::pair<int, int>>;

// Fry kept from before a restored note into its start (六等星 1.40x at
// 78.47 s: fry over frames 6755-6765, the restored note 6759-6780) keeps
// only what is before the note, and ends where the restore begins.
void fryThatRunsIntoARestoreStopsAtIt()
{
  CHECK(resetspans::outside(77312, 82432, {{79360, 90112}}) == Spans({{77312, 79360}}));
}

// Fry the restore does not touch is left whole, whatever the order.
void fryClearOfEveryRestoreIsWhole()
{
  CHECK(resetspans::outside(100, 200, {}) == Spans({{100, 200}}));
  CHECK(resetspans::outside(100, 200, {{200, 300}, {0, 100}}) == Spans({{100, 200}}));
}

// Fry wholly inside a restore leaves nothing; a restore inside the fry
// leaves a piece either side of it.
void aRestoreInsideOrAroundTheFry()
{
  CHECK(resetspans::outside(100, 200, {{50, 250}}).empty());
  CHECK(resetspans::outside(100, 200, {{100, 200}}).empty());
  CHECK(resetspans::outside(100, 200, {{120, 150}}) == Spans({{100, 120}, {150, 200}}));
  CHECK(resetspans::outside(100, 200, {{160, 300}, {90, 110}, {120, 130}}) ==
        Spans({{110, 120}, {130, 160}}));
}
} // namespace

int main()
{
  fryThatRunsIntoARestoreStopsAtIt();
  fryClearOfEveryRestoreIsWhole();
  aRestoreInsideOrAroundTheFry();
  std::printf("ResetSpansTests passed\n");
  return 0;
}
