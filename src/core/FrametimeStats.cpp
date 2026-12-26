#include "vrr/core/FrametimeStats.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

namespace vrr::core {

double PercentileSorted(const std::vector<double>& sortedAsc, double q) {
    if (sortedAsc.empty()) return 0.0;
    q = std::max(0.0, std::min(1.0, q));
    const double pos = q * static_cast<double>(sortedAsc.size() - 1);
    const size_t lo = static_cast<size_t>(std::floor(pos));
    const size_t hi = std::min(sortedAsc.size() - 1, lo + 1);
    const double frac = pos - static_cast<double>(lo);
    return sortedAsc[lo] * (1.0 - frac) + sortedAsc[hi] * frac;
}

FrametimeSummary ComputeFrametimeStats(const std::vector<double>& frametimesMs) {
    FrametimeSummary s;
    if (frametimesMs.empty()) return s;
    const double first = frametimesMs.front();
    if (std::isfinite(first) && first > 0.0 &&
        std::all_of(frametimesMs.begin() + 1, frametimesMs.end(), [first](double ms) { return ms == first; })) {
        s.count = frametimesMs.size();
        s.totalDurationMs = first * static_cast<double>(s.count);
        s.avgMs = s.minMs = s.maxMs = s.p01Ms = s.medianMs = s.p99Ms = first;
        s.avgFps = s.high1Fps = s.low1P1Fps = s.low1AverageFps = s.low1IntegralFps = 1000.0 / first;
        return s;
    }
    std::vector<double> t;
    t.reserve(frametimesMs.size());
    for (double v : frametimesMs) {
        if (std::isfinite(v) && v > 0.0) t.push_back(v);
    }
    if (t.empty()) return s;

    s.count = t.size();
    double sum = 0.0;
    for (double v : t) sum += v;
    s.totalDurationMs = sum;
    s.avgMs = sum / static_cast<double>(s.count);
    s.avgFps = 1000.0 / s.avgMs;

    if (s.count > 1) {
        double ss = 0.0;
        for (double v : t) {
            const double d = v - s.avgMs;
            ss += d * d;
        }
        s.stdDevMs = std::sqrt(ss / static_cast<double>(s.count - 1));
    }

    std::vector<double> sorted = t;
    std::sort(sorted.begin(), sorted.end());
    s.minMs = sorted.front();
    s.maxMs = sorted.back();
    s.p01Ms = PercentileSorted(sorted, 0.01);
    s.medianMs = PercentileSorted(sorted, 0.50);
    s.p99Ms = PercentileSorted(sorted, 0.99);
    s.high1Fps = s.p01Ms > 0.0 ? 1000.0 / s.p01Ms : 0.0;
    s.low1P1Fps = s.p99Ms > 0.0 ? 1000.0 / s.p99Ms : 0.0;

    // FrameView style: arithmetic mean of all frames >= p99Ms.
    double slowSum = 0.0;
    size_t slowCount = 0;
    for (double v : t) {
        if (v >= s.p99Ms) {
            slowSum += v;
            ++slowCount;
        }
    }
    if (slowCount > 0 && slowSum > 0.0) {
        s.low1AverageFps = 1000.0 / (slowSum / static_cast<double>(slowCount));
    }

    // Afterburner style: descending accumulation to 1% total duration boundary.
    const double budget = 0.01 * s.totalDurationMs;
    double acc = 0.0;
    for (size_t i = sorted.size(); i-- > 0;) {
        acc += sorted[i];
        if (acc >= budget) {
            s.low1IntegralFps = sorted[i] > 0.0 ? 1000.0 / sorted[i] : 0.0;
            break;
        }
    }

    // Lag-1 Pearson autocorrelation.
    if (s.count >= 2) {
        double num = 0.0;
        double den = 0.0;
        for (size_t i = 0; i < s.count; ++i) {
            const double d = t[i] - s.avgMs;
            den += d * d;
            if (i + 1 < s.count) num += d * (t[i + 1] - s.avgMs);
        }
        s.acf1 = den > 0.0 ? num / den : 0.0;
    }
    return s;
}

namespace {

void FftRadix2(std::vector<std::complex<double>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    const double twoPi = 6.283185307179586476925286766559;
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = -twoPi / static_cast<double>(len);
        const std::complex<double> wlen(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (size_t j = 0; j < len / 2; ++j) {
                const std::complex<double> u = a[i + j];
                const std::complex<double> v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
}

std::vector<double> ComputePowerSpectrumBins(const std::vector<double>& x) {
    const size_t n = x.size();
    double mean = 0.0;
    for (double v : x) mean += v;
    mean /= static_cast<double>(n);

    size_t m = 1;
    while (m < n) m <<= 1;

    std::vector<std::complex<double>> buf(m, std::complex<double>(0.0, 0.0));
    const double twoPi = 6.283185307179586476925286766559;
    const double denom = static_cast<double>(n - 1);
    for (size_t i = 0; i < n; ++i) {
        const double w = 0.5 * (1.0 - std::cos(twoPi * static_cast<double>(i) / denom));
        buf[i] = std::complex<double>((x[i] - mean) * w, 0.0);
    }
    FftRadix2(buf);

    const size_t half = m / 2;
    std::vector<double> power;
    power.reserve(half > 0 ? half - 1 : 0);
    for (size_t k = 1; k < half; ++k) {
        power.push_back(buf[k].real() * buf[k].real() + buf[k].imag() * buf[k].imag());
    }
    return power;
}

} // namespace

double ComputePsdCorrelation(const std::vector<double>& a, const std::vector<double>& b) {
    const size_t n = std::min(a.size(), b.size());
    if (n < 4) return 0.0;

    std::vector<double> va(a.begin(), a.begin() + static_cast<std::ptrdiff_t>(n));
    std::vector<double> vb(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(n));

    // Constant-identical shortcut: both sequences constant and equal -> 1.0.
    bool constA = true;
    bool constB = true;
    for (size_t i = 1; i < n; ++i) {
        if (va[i] != va[0]) constA = false;
        if (vb[i] != vb[0]) constB = false;
    }
    if (constA && constB && va[0] == vb[0]) return 1.0;

    const std::vector<double> pa = ComputePowerSpectrumBins(va);
    const std::vector<double> pb = ComputePowerSpectrumBins(vb);
    const size_t kCount = pa.size();
    if (kCount < 2) return 0.0;

    double ma = 0.0, mb = 0.0;
    for (size_t i = 0; i < kCount; ++i) {
        ma += pa[i];
        mb += pb[i];
    }
    ma /= static_cast<double>(kCount);
    mb /= static_cast<double>(kCount);

    double cov = 0.0, vara = 0.0, varb = 0.0;
    for (size_t i = 0; i < kCount; ++i) {
        const double da = pa[i] - ma;
        const double db = pb[i] - mb;
        cov += da * db;
        vara += da * da;
        varb += db * db;
    }
    if (vara <= 0.0 || varb <= 0.0) return 0.0;
    return cov / std::sqrt(vara * varb);
}

} // namespace vrr::core
