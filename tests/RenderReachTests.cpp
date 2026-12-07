// How far a render reaches past what it writes (RenderReach.h).
#include "TestAssert.h"

#include "../Source/Audio/Synthesis/RenderReach.h"

#include <cstdio>

namespace
{
// Never further than the voiced segment it used to run to.
void renderEndNeverGrows()
{
  CHECK(renderreach::renderEnd(100, 90, 512, 44100) == 100);
  CHECK(renderreach::renderEnd(100, 100, 512, 44100) == 100);
}

// Past the last written frame, only as far as is read.
void renderEndStopsAfterTheCommit()
{
  const int past = renderreach::framesPastCommit(512, 44100);
  std::printf("  frames past the commit at 44.1 kHz: %d, at 96 kHz (hop 512): %d\n", past,
              renderreach::framesPastCommit(512, 96000));
  CHECK(renderreach::renderEnd(1234, 300, 512, 44100) == 300 + past);
}

// Every reach is counted: the vocoder's frames, then the samples the
// write-back reads past the commit, the Hilbert's among them.
void everyReachIsCounted()
{
  const int hop = 512;
  const int past = renderreach::framesPastCommit(hop, 44100);
  const int written = (past - renderreach::kVocoderContextFrames) * hop;
  CHECK(written >= renderreach::kR3HandoverSamples + renderreach::kCommitSpliceSamples +
                       splicealign::kHilbertReach + tonematch::kFftSize + highband::kFftSize);
  // Tone matching smooths over 30 ms whatever the rate: more frames of a
  // 512 hop at 96 kHz.
  CHECK(renderreach::framesPastCommit(hop, 96000) > past);
}
} // namespace

int main()
{
  renderEndNeverGrows();
  renderEndStopsAfterTheCommit();
  everyReachIsCounted();
  std::printf("RenderReachTests passed\n");
  return 0;
}
