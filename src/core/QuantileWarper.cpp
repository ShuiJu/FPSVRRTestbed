#include "vrr/core/QuantileWarper.hpp"
#include "vrr/core/FrametimeStats.hpp"
#include "vrr/core/Types.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <random>
#include <set>

namespace vrr::core {

namespace {

// Small deterministic splitmix64 RNG for reproducible synthetic profiles.
struct SplitMix64 {
    uint64_t state;
    explicit SplitMix64(uint64_t seed) : state(seed + 0x9E3779B97F4A7C15ull) {}
    uint64_t Next() {
        uint64_t z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    double Uniform01() { return static_cast<double>(Next() >> 11) * (1.0 / 9007199254740992.0); }
    double Normal() {
        double u1 = Uniform01();
        double u2 = Uniform01();
        if (u1 < 1e-15) u1 = 1e-15;
        return std::sqrt(-2.0 * std::log(u1)) * std::cos(6.283185307179586476925286766559 * u2);
    }
};

// Sliding median using two multisets (O(N log W)).
std::vector<double> SlidingMedian(const std::vector<double>& x, int win) {
    const size_t n = x.size();
    std::vector<double> out(n, 0.0);
    if (n == 0) return out;
    if (win <= 1) return x;

    int oddWin = win;
    if ((oddWin % 2) == 0) ++oddWin;
    if (static_cast<size_t>(oddWin) > n) oddWin = static_cast<int>(n);
    if ((oddWin % 2) == 0) ++oddWin;
    if (static_cast<size_t>(oddWin) > n) oddWin = static_cast<int>(n);
    if (oddWin <= 1) return x;
    // ensure odd for unique median
    const int half = oddWin / 2;

    std::multiset<double> lo, hi;
    auto rebalance = [&]() {
        while (lo.size() > hi.size() + 1) {
            auto it = std::prev(lo.end());
            hi.insert(*it);
            lo.erase(it);
        }
        while (hi.size() > lo.size()) {
            auto it = hi.begin();
            lo.insert(*it);
            hi.erase(it);
        }
    };
    auto add = [&](double v) {
        if (lo.empty() || v <= *std::prev(lo.end())) lo.insert(v);
        else hi.insert(v);
        rebalance();
    };
    auto remove = [&](double v) {
        auto it = lo.find(v);
        if (it != lo.end()) {
            lo.erase(it);
        } else {
            auto it2 = hi.find(v);
            if (it2 != hi.end()) hi.erase(it2);
        }
        rebalance();
    };

    // Initialize window for i=0: [0, min(n-1, half)] expanded symmetric-ish.
    // Use clamped window bounds: [max(0, i-half), min(n-1, i+half)].
    auto loIdx = [&](size_t i) -> size_t { return i > static_cast<size_t>(half) ? i - half : 0; };
    auto hiIdx = [&](size_t i) -> size_t {
        const size_t r = i + static_cast<size_t>(half);
        return r < n ? r : n - 1;
    };

    size_t curL = loIdx(0), curR = hiIdx(0);
    for (size_t j = curL; j <= curR; ++j) add(x[j]);
    out[0] = *std::prev(lo.end());

    for (size_t i = 1; i < n; ++i) {
        const size_t newL = loIdx(i);
        const size_t newR = hiIdx(i);
        while (curL < newL) {
            remove(x[curL]);
            ++curL;
        }
        while (curR < newR) {
            ++curR;
            add(x[curR]);
        }
        out[i] = *std::prev(lo.end());
    }
    return out;
}

// Standard Brent's method for root finding on [ax, bx].
template <typename F>
double BrentRoot(F&& f, double ax, double bx, double tol = 1e-10, int maxIter = 100) {
    double a = ax, b = bx;
    double fa = f(a), fb = f(b);
    if (std::abs(fa) < 1e-15) return a;
    if (std::abs(fb) < 1e-15) return b;
    if (fa * fb > 0.0) {
        return std::abs(fa) < std::abs(fb) ? a : b;
    }
    double c = a, fc = fa;
    double d = b - a, e = d;
    for (int iter = 0; iter < maxIter; ++iter) {
        if (fb * fc > 0.0) {
            c = a;
            fc = fa;
            d = e = b - a;
        }
        if (std::abs(fc) < std::abs(fb)) {
            a = b; b = c; c = a;
            fa = fb; fb = fc; fc = fa;
        }
        const double tol1 = 2.0 * 2.220446049250313e-16 * std::abs(b) + 0.5 * tol;
        const double xm = 0.5 * (c - b);
        if (std::abs(xm) <= tol1 || fb == 0.0) return b;

        if (std::abs(e) >= tol1 && std::abs(fa) > std::abs(fb)) {
            double s = fb / fa;
            double p, q;
            if (a == c) {
                p = 2.0 * xm * s;
                q = 1.0 - s;
            } else {
                q = fa / fc;
                const double r = fb / fc;
                p = s * (2.0 * xm * q * (q - r) - (b - a) * (r - 1.0));
                q = (q - 1.0) * (r - 1.0) * (s - 1.0);
            }
            if (p > 0.0) q = -q;
            p = std::abs(p);
            const double min1 = 3.0 * xm * q - std::abs(tol1 * q);
            const double min2 = std::abs(e * q);
            if (2.0 * p < std::min(min1, min2)) {
                e = d;
                d = p / q;
            } else {
                d = xm;
                e = d;
            }
        } else {
            d = xm;
            e = d;
        }
        a = b;
        fa = fb;
        if (std::abs(d) > tol1) b += d;
        else b += (xm >= 0.0 ? tol1 : -tol1);
        fb = f(b);
    }
    return b;
}

} // namespace

std::vector<double> GenerateAr1Source(size_t count, double meanMs, double stdMs, double rho, uint32_t seed) {
    std::vector<double> out;
    out.reserve(count);
    if (count == 0) return out;
    rho = Clamp(rho, -0.999, 0.999);
    const double innovScale = stdMs * std::sqrt(std::max(1e-12, 1.0 - rho * rho));
    SplitMix64 rng(seed);
    double x = meanMs; // stationary-ish start
    for (size_t i = 0; i < count; ++i) {
        x = meanMs + rho * (x - meanMs) + innovScale * rng.Normal();
        out.push_back(x);
    }
    return out;
}

std::vector<double> NormalizeFrametimePattern(std::span<const double> frametimesMs, double meanMs) {
    std::vector<double> pattern;
    pattern.reserve(frametimesMs.size());
    for (double ms : frametimesMs) pattern.push_back(ms / meanMs);
    return pattern;
}

WarpResult WarpFrametimeSequence(const std::vector<double>& sourceMs, const WarpOptions& options) {
    WarpResult res;
    res.targetAvgMs = FpsToMs(options.targetAvgFps);
    res.targetP1Ms = FpsToMs(options.targetLow1Fps);  // T_hi slow
    res.targetP99Ms = FpsToMs(options.targetHigh1Fps); // T_lo fast
    const double Tavg = res.targetAvgMs;
    const double Thigh = res.targetP1Ms; // slow ceiling
    const double Tlow = res.targetP99Ms; // fast floor

    if (!(options.targetAvgFps > 0.0) || !(options.targetLow1Fps > 0.0) || !(options.targetHigh1Fps > 0.0)) {
        res.error = "invalid target FPS options";
        return res;
    }
    const double tol = 1e-9;
    if (Tlow > Tavg + tol || Tavg > Thigh + tol || Thigh < Tlow - tol) {
        res.error = "target frametimes violate T_lo <= T_avg <= T_hi";
        return res;
    }

    // Filter valid source values.
    std::vector<double> src;
    src.reserve(sourceMs.size());
    for (double v : sourceMs) {
        if (std::isfinite(v) && v > 0.0) src.push_back(v);
    }
    if (src.empty()) {
        res.error = "empty or invalid source sequence";
        return res;
    }

    const double Tmin = options.minFrametimeMs;
    const double Tmax = options.maxFrametimeMs;

    // Constant / Perfect fallback.
    if (std::abs(Thigh - Tlow) < 1e-9) {
        res.ok = true;
        res.isConstantFallback = true;
        res.solvedMedianMs = Tavg;
        res.solvedGamma = 1.0;
        res.detrendedSourceMs = src;
        res.warpedMs.assign(src.size(), Tavg);
        res.alphaPattern.assign(src.size(), 1.0);
        return res;
    }

    // Optional sliding median detrend.
    std::vector<double> det = src;
    if (options.detrendWindow > 1) {
        const std::vector<double> med = SlidingMedian(src, options.detrendWindow);
        std::vector<double> sortedSrc = src;
        std::sort(sortedSrc.begin(), sortedSrc.end());
        const double globalMed = PercentileSorted(sortedSrc, 0.50);
        for (size_t i = 0; i < det.size(); ++i) det[i] = src[i] - med[i] + globalMed;
    }
    res.detrendedSourceMs = det;

    std::vector<double> sorted = det;
    std::sort(sorted.begin(), sorted.end());
    double m0 = PercentileSorted(sorted, 0.50);
    double q01 = PercentileSorted(sorted, 0.01);
    double q99 = PercentileSorted(sorted, 0.99);

    if (options.winsorizeUpper) {
        for (double& v : det) {
            if (v > q99) v = q99;
        }
    }
    if (options.winsorizeLower) {
        for (double& v : det) {
            if (v < q01) v = q01;
        }
    }

    // Degenerate source fallback.
    if (q99 - m0 < 1e-12 || m0 - q01 < 1e-12) {
        res.ok = true;
        res.isConstantFallback = true;
        res.solvedMedianMs = Tavg;
        res.solvedGamma = 1.0;
        res.warpedMs.assign(src.size(), Tavg);
        res.alphaPattern.assign(src.size(), 1.0);
        return res;
    }

    const size_t N = det.size();
    std::vector<double> uPos(N, 0.0), uNeg(N, 0.0);
    const double spanPos = q99 - m0;
    const double spanNeg = m0 - q01;
    for (size_t i = 0; i < N; ++i) {
        const double v = det[i];
        if (v > m0) uPos[i] = (v - m0) / spanPos;
        else if (v < m0) uNeg[i] = (m0 - v) / spanNeg;
    }

    auto evalMean = [&](double m, double gamma) -> double {
        double sum = 0.0;
        for (size_t i = 0; i < N; ++i) {
            double t = m;
            if (uPos[i] > 0.0) t += (Thigh - m) * std::pow(uPos[i], gamma);
            if (uNeg[i] > 0.0) t -= (m - Tlow) * uNeg[i];
            t = Clamp(t, Tmin, Tmax);
            sum += t;
        }
        return sum / static_cast<double>(N);
    };

    auto evalWarpedAt = [&](double m, double gamma, std::vector<double>& out) {
        out.resize(N);
        for (size_t i = 0; i < N; ++i) {
            double t = m;
            if (uPos[i] > 0.0) t += (Thigh - m) * std::pow(uPos[i], gamma);
            if (uNeg[i] > 0.0) t -= (m - Tlow) * uNeg[i];
            out[i] = Clamp(t, Tmin, Tmax);
        }
    };

    const double eps = 1e-7 * (Thigh - Tlow);
    const double mLo = Tlow + eps;
    const double mHi = Thigh - eps;

    double solvedM = Tavg;
    double solvedGamma = 1.0;
    bool usedGamma = false;

    // Primary: gamma = 1.0, solve g(m) = mean - Tavg = 0.
    // g is monotone increasing in m (since Tnew is linear in m with slope 1 - uPos - uNeg... evaluate endpoints).
    auto g = [&](double m) { return evalMean(m, 1.0) - Tavg; };
    const double gLo = g(mLo);
    const double gHi = g(mHi);
    if (gLo <= 0.0 && gHi >= 0.0) {
        solvedM = BrentRoot(g, mLo, mHi, 1e-10, 100);
        solvedGamma = 1.0;
    } else {
        // Fallback: fix m via normalized median and solve gamma in [0.05, 20] then expanded.
        usedGamma = true;
        const double mFixed = Clamp(Tlow + (Thigh - Tlow) * (m0 - q01) / (q99 - q01), mLo, mHi);
        solvedM = mFixed;
        auto h = [&](double gamma) { return evalMean(mFixed, gamma) - Tavg; };

        double gammaLo = 0.05, gammaHi = 20.0;
        double hLo = h(gammaLo), hHi = h(gammaHi);
        if (hLo * hHi > 0.0) {
            gammaLo = 1e-3;
            gammaHi = 100.0;
            hLo = h(gammaLo);
            hHi = h(gammaHi);
        }
        if (hLo * hHi <= 0.0) {
            solvedGamma = BrentRoot(h, gammaLo, gammaHi, 1e-10, 100);
        } else {
            // Still no sign change; pick endpoint with smallest residual (safest clamp).
            solvedGamma = std::abs(hLo) < std::abs(hHi) ? gammaLo : gammaHi;
        }
    }

    res.solvedMedianMs = solvedM;
    res.solvedGamma = solvedGamma;
    res.usedGammaFallback = usedGamma;
    evalWarpedAt(solvedM, solvedGamma, res.warpedMs);

    double actualMean = 0.0;
    for (double v : res.warpedMs) actualMean += v;
    actualMean /= static_cast<double>(N);
    if (actualMean > 0.0) res.alphaPattern = NormalizeFrametimePattern(res.warpedMs, actualMean);
    else res.alphaPattern.assign(N, 1.0);
    res.ok = true;
    return res;
}

WarpResult GenerateWarpedProfile(size_t count, const WarpOptions& options) {
    // Synthesize an AR(1) source around a nominal base frametime then warp.
    const double meanMs = 1000.0 / std::max(1.0, options.targetAvgFps) * 1.08;
    const double stdMs = meanMs * 0.12;
    std::vector<double> src = GenerateAr1Source(count, meanMs, stdMs, options.ar1Rho, options.syntheticSeed);
    return WarpFrametimeSequence(src, options);
}

} // namespace vrr::core
