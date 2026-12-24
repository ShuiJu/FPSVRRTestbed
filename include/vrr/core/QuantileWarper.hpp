#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace vrr::core {

struct WarpOptions {
    double targetAvgFps = 300.0;
    double targetLow1Fps = 240.0;  // P1 slow frame
    double targetHigh1Fps = 360.0; // P99 fast frame
    double minFrametimeMs = 0.5;   // T_min safety floor (2000 FPS)
    double maxFrametimeMs = 250.0; // T_max safety ceiling
    int detrendWindow = 0;         // 0 = no detrend; even values auto-incremented
    bool winsorizeUpper = false;
    bool winsorizeLower = false;
    uint32_t syntheticSeed = 1337u;
    double ar1Rho = 0.35;
};

struct WarpResult {
    bool ok = false;
    bool isConstantFallback = false;
    bool usedGammaFallback = false;
    double solvedMedianMs = 0.0;
    double solvedGamma = 1.0;
    double targetAvgMs = 0.0;
    double targetP1Ms = 0.0;
    double targetP99Ms = 0.0;
    std::vector<double> detrendedSourceMs;
    std::vector<double> warpedMs;
    std::vector<double> alphaPattern;
    std::string error;
};

// AR(1) noise source: x_t = mean + rho * (x_{t-1} - mean) + eps_t.
std::vector<double> GenerateAr1Source(size_t count, double meanMs, double stdMs, double rho, uint32_t seed);

// Normalize positive frame intervals by their mean for use with LoadModulator.
std::vector<double> NormalizeFrametimePattern(std::span<const double> frametimesMs, double meanMs);

// Order-preserving asymmetric piecewise power quantile mapping.
WarpResult WarpFrametimeSequence(const std::vector<double>& sourceMs, const WarpOptions& options);

// Convenience: synthesizes AR(1) source when no external capture is available.
WarpResult GenerateWarpedProfile(size_t count, const WarpOptions& options);

} // namespace vrr::core
