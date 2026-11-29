#pragma once

#ifdef HAVE_ONNXRUNTIME
#include <onnxruntime_cxx_api.h>
#endif

/**
 * The analysis models' sessions (RMVPE, FCPE, GAME; SwiftF0 had it
 * already): their threads wait without spinning. Several models and chunks run at once in an
 * analysis (AnalysisParallel.h), more threads than cores; a thread spinning
 * while it waits takes a core another needs. Measured 2026-11-29 on a
 * 4-minute lead: 6.6-6.8 s with spinning, 5.5-5.7 s without; the results
 * the same, byte for byte (the user: faster, nothing lost).
 */
#ifdef HAVE_ONNXRUNTIME
namespace ortthreads
{
inline void noSpinning(Ort::SessionOptions &options)
{
  // Once (options given twice would be said again, with a warning).
  for (const char *key : {"session.intra_op.allow_spinning", "session.inter_op.allow_spinning"})
    if (!options.HasConfigEntry(key))
      options.AddConfigEntry(key, "0");
}
} // namespace ortthreads
#endif
