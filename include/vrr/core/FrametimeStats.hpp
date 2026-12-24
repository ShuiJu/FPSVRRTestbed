#pragma once

#include <cstddef>
#include <vector>

namespace vrr::core {

struct FrametimeSummary {
    size_t count = 0;
    double totalDurationMs = 0.0;
    double avgMs = 0.0;
    double avgFps = 0.0;           // strict harmonic mean: 1000 / avgMs
    double stdDevMs = 0.0;         // sample standard deviation (N-1); 0 when N <= 1
    double minMs = 0.0;
    double maxMs = 0.0;
    double p01Ms = 0.0;            // 1st percentile of frametime (fast frames)
    double medianMs = 0.0;         // 50th percentile
    double p99Ms = 0.0;            // 99th percentile of frametime (slow frames)
    double high1Fps = 0.0;         // 1000 / p01Ms (1% High / P99 FPS)
    double low1P1Fps = 0.0;        // 1000 / p99Ms (CapFrameX P1)
    double low1AverageFps = 0.0;   // 1000 / mean(t_i >= p99Ms) (FrameView)
    double low1IntegralFps = 0.0;  // 1000 / boundary frame after descending 1% duration budget (Afterburner)
    double acf1 = 0.0;             // lag-1 Pearson autocorrelation
};

// Linear-interpolated quantile (q in [0,1]) on an ascending-sorted array.
double PercentileSorted(const std::vector<double>& sortedAsc, double q);

// Filters non-positive / NaN / Inf inputs. Returns all-zero summary if nothing valid.
FrametimeSummary ComputeFrametimeStats(const std::vector<double>& frametimesMs);

// Pearson correlation of the PSDs (radix-2 iterative Cooley-Tukey FFT, Hann window,
// zero padded to next power of two, bins 1 .. M/2-1).
double ComputePsdCorrelation(const std::vector<double>& a, const std::vector<double>& b);

} // namespace vrr::core
