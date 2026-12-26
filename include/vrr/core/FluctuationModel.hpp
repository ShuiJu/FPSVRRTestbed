#pragma once

#include "vrr/core/Types.hpp"

#include <algorithm>
#include <cmath>
#include <span>

namespace vrr::core {

enum class FluctuationMode { Perfect = 0, Async = 1, Reflex = 2 };

struct FluctuationEnvelope {
    FluctuationMode mode = FluctuationMode::Async;
    double targetAvgFps = 300.0;
    double targetLow1Fps = 300.0;
    double targetHigh1Fps = 300.0;
    const char* templateFilename = nullptr;
    const char* templateLabel = "";
};

inline FluctuationEnvelope EvaluateFluctuationEnvelope(FluctuationMode mode, double targetAvgFps) {
    const double fps = std::isfinite(targetAvgFps) ? Clamp(targetAvgFps, 30.0, 1000.0) : 300.0;
    if (mode == FluctuationMode::Perfect) return {mode, fps, fps, fps, nullptr, "完美恒定"};

    struct Anchor { double fps, lowRatio, highRatio; };
    // CS2 PresentMon fast/slow percentiles relative to the measured average, 2026-12-25.
    constexpr Anchor async[] = {
        {100.0, 0.9752, 1.0203}, {240.0, 0.9497, 1.0530}, {300.0, 0.9270, 1.0715},
        {360.0, 0.8771, 1.1622}, {400.0, 0.8597, 1.1933}, {430.0, 0.8048, 1.2894},
        {457.0, 0.7571, 1.4279}, {470.0, 0.7410, 1.4932}, {490.0, 0.7248, 1.5783},
        {520.0, 0.7090, 1.6087},
    };
    constexpr Anchor reflex[] = {
        {100.0, 0.8616, 1.1889}, {240.0, 0.7040, 1.7694}, {450.0, 0.5771, 2.5262},
        {459.0, 0.5740, 2.3921}, {498.0, 0.5537, 2.1146},
    };
    const bool isAsync = mode == FluctuationMode::Async;
    const std::span<const Anchor> anchors = isAsync ? std::span<const Anchor>{async} : std::span<const Anchor>{reflex};
    double lo, hi;
    if (fps < anchors.front().fps) {
        const double avgMs = 1000.0 / fps;
        lo = 1000.0 / (avgMs + (isAsync ? 0.255 : 1.605));
        hi = 1000.0 / std::max(0.4, avgMs - (isAsync ? 0.199 : 1.588));
    } else {
        const auto upper = std::upper_bound(anchors.begin(), anchors.end(), fps,
                                            [](double value, const Anchor& a) { return value < a.fps; });
        const auto& lower = *(upper - 1);
        if (upper == anchors.end()) {
            lo = fps * lower.lowRatio;
            hi = fps * lower.highRatio;
        } else {
            const double t = (fps - lower.fps) / (upper->fps - lower.fps);
            lo = fps * std::lerp(lower.lowRatio, upper->lowRatio, t);
            hi = fps * std::lerp(lower.highRatio, upper->highRatio, t);
        }
    }
    return {mode, fps, std::clamp(lo, 10.0, fps), std::clamp(hi, fps, 2000.0),
            isAsync ? (fps <= 360.0 ? "cs2_20261225_async_240.csv" : "cs2_20261225_async_457.csv")
                    : (fps <= 320.0 ? "cs2_20261225_nv_240.csv" : "cs2_20261225_reflex_457.csv"),
            isAsync ? "Async 实测（2026-12-25 CS2）" : "Reflex 实测（2026-12-25 CS2）"};
}

inline double ComputeNonCappingFps(FluctuationMode mode, double displayHz, double safetyMargin = 0.98) {
    if (!std::isfinite(displayHz) || displayHz <= 0.0) return 240.0;
    const double ceilingHz = displayHz * safetyMargin;
    if (mode == FluctuationMode::Perfect) {
        return std::clamp(std::floor(ceilingHz * 10.0) / 10.0, 30.0, 1000.0);
    }
    double lo = 30.0;
    double hi = std::clamp(ceilingHz, 30.0, 1000.0);
    for (int i = 0; i < 24; ++i) {
        const double mid = (lo + hi) * 0.5;
        if (EvaluateFluctuationEnvelope(mode, mid).targetHigh1Fps <= ceilingHz) lo = mid;
        else hi = mid;
    }
    return std::floor(lo * 10.0) / 10.0;
}

} // namespace vrr::core
