#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace vrr::core {

enum class StabilityPreset { Perfect, TightJitter, WideTail, Custom };

enum class Low1Metric { P1, Average, Integral };

enum class SyncMode { VRR_VSyncOn, Fixed_VSyncOff_Tearing, Fixed_VSyncOn, Fixed_FastSync_Sim };

enum class ExperimentId { Exp1, Exp2, Exp3, Exp4, Exp5 };

enum class BottleneckMode { CpuPaced, GpuBound };

enum class PacingMode { PhaseLocked, RelativeInterval };

inline double FpsToMs(double fps) { return fps > 0.0 ? 1000.0 / fps : 0.0; }
inline double MsToFps(double ms) { return ms > 0.0 ? 1000.0 / ms : 0.0; }

inline double Clamp(double v, double lo, double hi) {
    return std::max(lo, std::min(hi, v));
}

struct StabilityProfile {
    StabilityPreset preset = StabilityPreset::Perfect;
    double low1Fps = 300.0;
    double targetAvgFps = 300.0;
    double high1Fps = 300.0;
    Low1Metric low1Metric = Low1Metric::P1;

    static StabilityProfile FromPreset(StabilityPreset p, double scale = 1.0) {
        StabilityProfile prof;
        prof.preset = p;
        double low1 = 300.0, avg = 300.0, high1 = 300.0;
        switch (p) {
        case StabilityPreset::Perfect:
            low1 = 300.0; avg = 300.0; high1 = 300.0;
            break;
        case StabilityPreset::TightJitter:
            low1 = 240.0; avg = 300.0; high1 = 360.0;
            break;
        case StabilityPreset::WideTail:
            low1 = 150.0; avg = 300.0; high1 = 450.0;
            break;
        case StabilityPreset::Custom:
        default:
            low1 = 300.0; avg = 300.0; high1 = 300.0;
            break;
        }
        prof.low1Fps = low1 * scale;
        prof.targetAvgFps = avg * scale;
        prof.high1Fps = high1 * scale;
        return prof;
    }
};

struct RefreshEnvelopeResult {
    double displayHz = 360.0;
    double targetAvgFps = 300.0;
    double p99FastFps = 450.0;
    bool willCapHit = false;
    bool intentionalCapHit = false;
    double estimatedCapHitRatio = 0.0;
    double recommendedScale = 1.0;
    double recommendedAvgFps = 300.0;
    double standardAvgFpsForHz = 300.0;
};

// Exact empirical cap-hit ratio from raw frametime samples.
inline double EstimateCapHitRatio(const std::vector<double>& frametimesMs, double displayHz) {
    if (displayHz <= 0.0 || frametimesMs.empty()) return 0.0;
    const double framePeriodMs = 1000.0 / displayHz;
    size_t fast = 0;
    size_t valid = 0;
    for (double t : frametimesMs) {
        if (!std::isfinite(t) || t <= 0.0) continue;
        ++valid;
        if (t < framePeriodMs) ++fast;
    }
    if (valid == 0) return 0.0;
    return static_cast<double>(fast) / static_cast<double>(valid);
}

inline RefreshEnvelopeResult CheckRefreshEnvelope(double targetAvgFps,
                                                  double p99FastFps,
                                                  double displayHz,
                                                  bool intentionalCapHit = false,
                                                  double safetyMargin = 0.98) {
    RefreshEnvelopeResult r;
    if (!(displayHz > 0.0) || !(targetAvgFps > 0.0) || !(p99FastFps > 0.0) ||
        !std::isfinite(targetAvgFps) || !std::isfinite(p99FastFps) || !std::isfinite(displayHz)) {
        return RefreshEnvelopeResult{displayHz, targetAvgFps, p99FastFps, false, intentionalCapHit,
                                     0.0, 1.0, targetAvgFps, 300.0};
    }
    r.displayHz = displayHz;
    r.targetAvgFps = targetAvgFps;
    r.p99FastFps = p99FastFps;
    r.intentionalCapHit = intentionalCapHit;

    const double safeCeilingHz = displayHz * safetyMargin;
    if (p99FastFps <= safeCeilingHz) {
        r.willCapHit = false;
        r.estimatedCapHitRatio = 0.0;
        r.recommendedScale = 1.0;
        r.recommendedAvgFps = targetAvgFps;
    } else {
        r.willCapHit = true;
        r.recommendedScale = std::min(1.0, safeCeilingHz / p99FastFps);
        r.recommendedAvgFps = targetAvgFps * r.recommendedScale;

        if (std::abs(p99FastFps - targetAvgFps) < 1e-12) {
            r.estimatedCapHitRatio = targetAvgFps > displayHz ? 1.0 : 0.0;
        } else {
            const double sigma = (p99FastFps - targetAvgFps) / 2.3263478740408408;
            if (sigma > 0.0) {
                const double z = (displayHz - targetAvgFps) / (sigma * std::sqrt(2.0));
                const double ratio = 0.5 * std::erfc(z);
                r.estimatedCapHitRatio = Clamp(ratio, 0.0, 1.0);
            } else {
                r.estimatedCapHitRatio = targetAvgFps > displayHz ? 1.0 : 0.0;
            }
        }
    }

    // WideTail (1.5x upper tail) recommendation with safetyMargin against common panels.
    if (displayHz <= 250.0) {
        r.standardAvgFpsForHz = 150.0;
    } else if (displayHz <= 370.0) {
        r.standardAvgFpsForHz = 220.0;
    } else if (displayHz <= 500.0) {
        r.standardAvgFpsForHz = 300.0;
    } else {
        r.standardAvgFpsForHz = 340.0;
    }
    return r;
}

} // namespace vrr::core
