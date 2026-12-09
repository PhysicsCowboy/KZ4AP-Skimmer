#pragma once

#include <complex>
#include <cstddef>

namespace kz4ap {

// One complex baseband sample: the real part is I, the imaginary part is Q.
using Sample = std::complex<float>;

// Filler, not signal: from the kFillRunSamples-th sample of a run of consecutive samples that are exactly 0 (0 + 0j for the input,
// e = 0 FS for a channel's envelope), the samples are missing data, such as a live radio's filler for samples its API skipped
// (SdrplaySource; docs/signal-processing.md, A.9b, "Gaps in the radio's stream"). The run's first kFillRunSamples - 1 samples, and
// every shorter run, are signal: a 16-bit recording holds isolated exact zeros in quantity (2.7% of one real recording's samples).
// 64: heuristic; at a chance of 0.027 per sample, independent, a chance run that long has probability 0.027^64, about 1e-100.
inline constexpr std::size_t kFillRunSamples = 64;

}  // namespace kz4ap
