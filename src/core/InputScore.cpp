#include "vrr/core/InputScore.hpp"
#include "vrr/core/Types.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <vector>

namespace vrr::core {

namespace {

constexpr char kMagic[8] = {'V', 'R', 'R', 'S', 'C', 'O', 'R', 'E'};
constexpr uint32_t kVersion = 1;

uint32_t Crc32(const uint8_t* data, size_t len) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        init = true;
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

template <typename T>
void AppendPod(std::vector<uint8_t>& buf, const T& v) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(&v);
    buf.insert(buf.end(), p, p + sizeof(T));
}

template <typename T>
bool ReadPod(const std::vector<uint8_t>& buf, size_t& off, T& out) {
    if (off + sizeof(T) > buf.size()) return false;
    std::memcpy(&out, buf.data() + off, sizeof(T));
    off += sizeof(T);
    return true;
}

// Merge adjacent samples whose dt <= 1e-9 s into strictly increasing x nodes.
void BuildCumulativeNodes(const InputScoreData& score,
                          const std::vector<double>& yawIncPerSample,
                          const std::vector<double>& pitchIncPerSample,
                          std::vector<double>& xOut,
                          std::vector<double>& yawOut,
                          std::vector<double>& pitchOut,
                          std::vector<uint8_t>& maskOut,
                          const std::vector<double>* sampleTimesOverride = nullptr) {
    xOut.clear();
    yawOut.clear();
    pitchOut.clear();
    maskOut.clear();
    const size_t n = score.samples.size();
    double yaw = 0.0;
    double pitch = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double t = sampleTimesOverride ? (*sampleTimesOverride)[i]
                                             : static_cast<double>(score.samples[i].timestampUs) / 1e6;
        yaw += yawIncPerSample[i];
        pitch += pitchIncPerSample[i];
        if (!xOut.empty() && t - xOut.back() <= 1e-9) {
            yawOut.back() = yaw;
            pitchOut.back() = pitch;
            maskOut.back() = score.samples[i].wasdMask;
        } else {
            xOut.push_back(t);
            yawOut.push_back(yaw);
            pitchOut.push_back(pitch);
            maskOut.push_back(score.samples[i].wasdMask);
        }
    }
}

} // namespace

bool SaveVrrScore(const std::string& path, const InputScoreData& score) {
    std::vector<uint8_t> buf;
    buf.insert(buf.end(), kMagic, kMagic + 8);
    AppendPod(buf, kVersion);
    AppendPod(buf, score.meta.dpi);
    AppendPod(buf, score.meta.sensitivity);
    AppendPod(buf, score.meta.mYaw);
    AppendPod(buf, score.meta.pollingHz);
    const uint32_t nameLen = static_cast<uint32_t>(score.meta.name.size());
    AppendPod(buf, nameLen);
    buf.insert(buf.end(), score.meta.name.begin(), score.meta.name.end());
    const uint64_t count = static_cast<uint64_t>(score.samples.size());
    AppendPod(buf, count);
    for (const auto& s : score.samples) {
        AppendPod(buf, s.timestampUs);
        AppendPod(buf, s.dx);
        AppendPod(buf, s.dy);
        AppendPod(buf, s.wasdMask);
        uint8_t pad[3] = {0, 0, 0};
        buf.insert(buf.end(), pad, pad + 3);
    }
    const uint32_t crc = Crc32(buf.data(), buf.size());
    AppendPod(buf, crc);

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    return static_cast<bool>(out);
}

bool LoadVrrScore(const std::string& path, InputScoreData& outScore, std::string* outError) {
    auto fail = [&](const std::string& msg) {
        if (outError) *outError = msg;
        return false;
    };
    std::ifstream in(path, std::ios::binary);
    if (!in) return fail("cannot open file");
    std::vector<uint8_t> buf((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (buf.size() < 8 + 4) return fail("file too small");
    if (std::memcmp(buf.data(), kMagic, 8) != 0) return fail("bad magic");

    size_t off = 8;
    uint32_t version = 0;
    if (!ReadPod(buf, off, version)) return fail("truncated version");
    if (version != kVersion) return fail("unsupported version");

    InputScoreData sc;
    uint32_t nameLen = 0;
    uint64_t count = 0;
    if (!ReadPod(buf, off, sc.meta.dpi)) return fail("truncated dpi");
    if (!ReadPod(buf, off, sc.meta.sensitivity)) return fail("truncated sensitivity");
    if (!ReadPod(buf, off, sc.meta.mYaw)) return fail("truncated mYaw");
    if (!ReadPod(buf, off, sc.meta.pollingHz)) return fail("truncated pollingHz");
    if (!ReadPod(buf, off, nameLen)) return fail("truncated nameLen");
    if (nameLen > buf.size() - off) return fail("name length out of range");
    sc.meta.name.assign(reinterpret_cast<const char*>(buf.data() + off), nameLen);
    off += nameLen;
    if (!ReadPod(buf, off, count)) return fail("truncated sampleCount");

    const uint64_t remaining = buf.size() - off;
    if (remaining < 4) return fail("truncated crc");
    const size_t payloadEnd = buf.size() - 4;
    if (count > (payloadEnd - off) / 20) return fail("sample count exceeds file size");
    if (off + count * 20 != payloadEnd) return fail("size mismatch");

    uint32_t expectedCrc = 0;
    std::memcpy(&expectedCrc, buf.data() + payloadEnd, 4);
    const uint32_t actualCrc = Crc32(buf.data(), payloadEnd);
    if (expectedCrc != actualCrc) return fail("crc mismatch");

    sc.samples.resize(static_cast<size_t>(count));
    for (uint64_t i = 0; i < count; ++i) {
        auto& s = sc.samples[static_cast<size_t>(i)];
        uint8_t pad[3];
        if (!ReadPod(buf, off, s.timestampUs) || !ReadPod(buf, off, s.dx) || !ReadPod(buf, off, s.dy) ||
            !ReadPod(buf, off, s.wasdMask) || !ReadPod(buf, off, pad))
            return fail("truncated sample");
    }
    outScore = std::move(sc);
    if (outError) outError->clear();
    return true;
}

bool SmoothCubicSpline1D::FitReinsch(const std::vector<double>& x,
                                     const std::vector<double>& y,
                                     double sigma,
                                     double smoothingScale) {
    segments_.clear();
    const size_t n = std::min(x.size(), y.size());
    if (n < 4 || sigma <= 0.0 || !std::isfinite(sigma)) {
        // Fallback: piecewise linear (or nothing if < 2 points).
        if (n < 2) return false;
        for (size_t i = 0; i + 1 < n; ++i) {
            const double h = x[i + 1] - x[i];
            if (!(h > 0.0)) continue;
            CubicSplineSegment seg;
            seg.x0 = x[i];
            seg.x1 = x[i + 1];
            seg.a = y[i];
            seg.b = (y[i + 1] - y[i]) / h;
            seg.c = 0.0;
            seg.d = 0.0;
            segments_.push_back(seg);
        }
        if (segments_.empty()) return false;
        xMin_ = segments_.front().x0;
        xMax_ = segments_.back().x1;
        return true;
    }

    // Ensure strictly increasing x by dropping duplicate/non-increasing points.
    std::vector<double> px;
    std::vector<double> py;
    px.reserve(n);
    py.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        if (!px.empty() && x[i] - px.back() <= 1e-12) continue;
        px.push_back(x[i]);
        py.push_back(y[i]);
    }
    if (px.size() < 4) {
        segments_.clear();
        for (size_t i = 0; i + 1 < px.size(); ++i) {
            const double h = px[i + 1] - px[i];
            CubicSplineSegment seg;
            seg.x0 = px[i];
            seg.x1 = px[i + 1];
            seg.a = py[i];
            seg.b = (py[i + 1] - py[i]) / h;
            segments_.push_back(seg);
        }
        if (segments_.empty()) return false;
        xMin_ = segments_.front().x0;
        xMax_ = segments_.back().x1;
        return true;
    }

    const size_t nn = px.size();
    const size_t M = nn - 2;
    std::vector<double> h(nn - 1), r(nn - 1);
    for (size_t i = 0; i < nn - 1; ++i) {
        h[i] = px[i + 1] - px[i];
        r[i] = 1.0 / h[i];
    }
    const double sigma2 = sigma * sigma;

    // RHS Q^T y.
    std::vector<double> rhs(M);
    for (size_t k = 0; k < M; ++k) {
        rhs[k] = r[k] * py[k] - (r[k] + r[k + 1]) * py[k + 1] + r[k + 1] * py[k + 2];
    }

    // Precompute p-independent parts of A(p) = A0 + p * A1.
    std::vector<double> a0Diag(M), a0S1(M, 0.0), a0S2(M, 0.0);
    std::vector<double> a1Diag(M), a1S1(M, 0.0);
    for (size_t k = 0; k < M; ++k) {
        a0Diag[k] = (r[k] * r[k] + (r[k] + r[k + 1]) * (r[k] + r[k + 1]) + r[k + 1] * r[k + 1]) * sigma2;
        a1Diag[k] = (h[k] + h[k + 1]) / 3.0;
    }
    for (size_t k = 0; k + 1 < M; ++k) {
        // s1[i] = A[i][i-1], here k = row-1
        a0S1[k + 1] = -(r[k] + r[k + 1]) * r[k + 1] * sigma2 -
                      r[k + 1] * (r[k + 1] + r[k + 2]) * sigma2;
        a1S1[k + 1] = h[k + 1] / 6.0;
    }
    for (size_t k = 0; k + 2 < M; ++k) {
        a0S2[k + 2] = r[k + 1] * r[k + 2] * sigma2;
    }

    std::vector<double> u(M), q(nn), a(nn);
    std::vector<double> d(M), s1(M), s2(M), l1(M), l2(M), yw(M), zw(M);

    auto solveForP = [&](double p, double& residualOut) -> bool {
        for (size_t i = 0; i < M; ++i) {
            d[i] = a0Diag[i] + p * a1Diag[i];
            s1[i] = a0S1[i] + p * a1S1[i];
            s2[i] = a0S2[i];
            l1[i] = 0.0;
            l2[i] = 0.0;
        }
        // Banded LDL^T.
        for (size_t j = 0; j < M; ++j) {
            const double dj = d[j];
            if (!(dj > 0.0) || !std::isfinite(dj)) return false;
            if (j + 1 < M) {
                const double f1 = s1[j + 1] / dj;
                l1[j + 1] = f1;
                d[j + 1] -= f1 * f1 * dj;
                if (j + 2 < M) {
                    const double f2 = s2[j + 2] / dj;
                    l2[j + 2] = f2;
                    s1[j + 2] -= f1 * f2 * dj;
                    d[j + 2] -= f2 * f2 * dj;
                }
            }
        }
        // Forward solve L y = rhs.
        for (size_t i = 0; i < M; ++i) {
            double v = rhs[i];
            if (i >= 1) v -= l1[i] * yw[i - 1];
            if (i >= 2) v -= l2[i] * yw[i - 2];
            yw[i] = v;
        }
        // Diagonal solve.
        for (size_t i = 0; i < M; ++i) {
            if (!(d[i] > 0.0) || !std::isfinite(d[i])) return false;
            zw[i] = yw[i] / d[i];
        }
        // Back solve L^T u = z.
        for (size_t i = M; i-- > 0;) {
            double v = zw[i];
            if (i + 1 < M) v -= l1[i + 1] * u[i + 1];
            if (i + 2 < M) v -= l2[i + 2] * u[i + 2];
            u[i] = v;
        }

        // q = Q u, a = y - sigma^2 q, F = sum sigma^2 q^2.
        double F = 0.0;
        for (size_t i = 0; i < nn; ++i) {
            double qi = 0.0;
            if (i >= 2) qi += r[i - 1] * u[i - 2];
            if (i >= 1 && i <= nn - 2) qi -= (r[i - 1] + r[i]) * u[i - 1];
            if (i <= nn - 3) qi += r[i] * u[i];
            q[i] = qi;
            a[i] = py[i] - sigma2 * qi;
            F += sigma2 * qi * qi;
        }
        residualOut = F;
        return std::isfinite(F);
    };

    const double S = smoothingScale * static_cast<double>(nn);
    const double pMin = 1e-12;
    const double pMax = 1e18;
    double F = 0.0;
    double pChosen = pMin;
    bool solved = solveForP(pMin, F);
    if (!solved) return false;
    if (F > S) {
        double logLo = -12.0;
        double logHi = 18.0;
        double fLo = F;
        double fHi = 0.0;
        if (!solveForP(pMax, fHi)) return false;
        if (fHi > S) {
            pChosen = pMax;
            solveForP(pChosen, F);
        } else {
            for (int iter = 0; iter < 60; ++iter) {
                const double mid = 0.5 * (logLo + logHi);
                const double pMid = std::pow(10.0, mid);
                double fMid = 0.0;
                if (!solveForP(pMid, fMid)) return false;
                if (std::abs(fMid - S) <= 1e-4 * S || (logHi - logLo) < 1e-4) {
                    logLo = logHi = mid;
                    fLo = fHi = fMid;
                    break;
                }
                if (fMid > S) {
                    logLo = mid;
                    fLo = fMid;
                } else {
                    logHi = mid;
                    fHi = fMid;
                }
            }
            pChosen = std::pow(10.0, 0.5 * (logLo + logHi));
            if (!solveForP(pChosen, F)) return false;
        }
    }

    // Reconstruct spline coefficients.
    std::vector<double> m(nn, 0.0);
    for (size_t k = 0; k < M; ++k) m[k + 1] = pChosen * u[k];

    segments_.reserve(nn - 1);
    for (size_t i = 0; i + 1 < nn; ++i) {
        CubicSplineSegment seg;
        seg.x0 = px[i];
        seg.x1 = px[i + 1];
        const double hi = h[i];
        seg.a = a[i];
        seg.c = m[i] / 2.0;
        seg.d = (m[i + 1] - m[i]) / (6.0 * hi);
        seg.b = (a[i + 1] - a[i]) / hi - hi * (2.0 * m[i] + m[i + 1]) / 6.0;
        segments_.push_back(seg);
    }
    xMin_ = px.front();
    xMax_ = px.back();
    return true;
}

double SmoothCubicSpline1D::Evaluate(double t) const {
    if (segments_.empty()) return 0.0;
    if (t <= xMin_) {
        const auto& s = segments_.front();
        return s.a;
    }
    if (t >= xMax_) {
        const auto& s = segments_.back();
        const double u = s.x1 - s.x0;
        return s.a + s.b * u + s.c * u * u + s.d * u * u * u;
    }
    const auto it = std::upper_bound(segments_.begin(), segments_.end(), t,
                                     [](double val, const CubicSplineSegment& seg) { return val < seg.x0; });
    size_t idx = 0;
    if (it == segments_.begin()) {
        idx = 0;
    } else {
        idx = static_cast<size_t>(it - segments_.begin() - 1);
    }
    const auto& s = segments_[idx];
    const double u = t - s.x0;
    return s.a + u * (s.b + u * (s.c + u * s.d));
}

double SmoothCubicSpline1D::EvaluateDerivative(double t) const {
    if (segments_.empty()) return 0.0;
    if (t <= xMin_ || t >= xMax_) return 0.0;
    const auto it = std::upper_bound(segments_.begin(), segments_.end(), t,
                                     [](double val, const CubicSplineSegment& seg) { return val < seg.x0; });
    size_t idx = 0;
    if (it != segments_.begin()) idx = static_cast<size_t>(it - segments_.begin() - 1);
    const auto& s = segments_[idx];
    const double u = t - s.x0;
    return s.b + u * (2.0 * s.c + u * 3.0 * s.d);
}

bool ScorePlayer::LoadScore(const InputScoreData& score, double smoothingScale) {
    score_ = score;
    smoothingScale_ = smoothingScale;
    rawNodes_.clear();
    yawSpline_ = SmoothCubicSpline1D();
    pitchSpline_ = SmoothCubicSpline1D();
    state_ = PlaybackState::Idle;
    countdownRemaining_ = 0.0;
    playTimeSec_ = 0.0;

    durationSec_ = score.DurationSec();
    if (score.samples.empty()) return false;

    RebuildNodes();

    if (mode_ == PlaybackMode::SmoothSpline) {
        std::vector<double> x, yaw, pitch;
        std::vector<uint8_t> masks;
        std::vector<double> yawInc(score.samples.size(), 0.0);
        std::vector<double> pitchInc(score.samples.size(), 0.0);
        const double scale = score.meta.sensitivity * score.meta.mYaw;
        for (size_t i = 0; i < score.samples.size(); ++i) {
            yawInc[i] = static_cast<double>(score.samples[i].dx) * scale;
            pitchInc[i] = static_cast<double>(score.samples[i].dy) * scale;
        }
        BuildCumulativeNodes(score, yawInc, pitchInc, x, yaw, pitch, masks);
        const double sigma = QuantizationSigmaDeg(score.meta.sensitivity, score.meta.mYaw);
        yawSpline_.FitReinsch(x, yaw, sigma, smoothingScale_);
        pitchSpline_.FitReinsch(x, pitch, sigma, smoothingScale_);
    }
    return true;
}

void ScorePlayer::SetPlaybackMode(PlaybackMode mode) {
    if (mode_ == mode) return;
    mode_ = mode;
    if (!score_.samples.empty()) {
        // Rebuild representation for the new mode, preserving state.
        const auto savedState = state_;
        const double savedPlay = playTimeSec_;
        const double savedRem = countdownRemaining_;
        LoadScore(score_, smoothingScale_);
        state_ = savedState;
        playTimeSec_ = savedPlay;
        countdownRemaining_ = savedRem;
    }
}

void ScorePlayer::SetVirtualDownsampleHz(double hz) {
    virtualDownsampleHz_ = hz > 0.0 ? hz : 0.0;
    if (!score_.samples.empty()) {
        RebuildNodes();
        if (mode_ == PlaybackMode::SmoothSpline) {
            std::vector<double> x, yaw, pitch, times;
            std::vector<uint8_t> masks;
            std::vector<double> yawInc(score_.samples.size(), 0.0);
            std::vector<double> pitchInc(score_.samples.size(), 0.0);
            const double scale = score_.meta.sensitivity * score_.meta.mYaw;
            for (size_t i = 0; i < score_.samples.size(); ++i) {
                yawInc[i] = static_cast<double>(score_.samples[i].dx) * scale;
                pitchInc[i] = static_cast<double>(score_.samples[i].dy) * scale;
            }
            BuildCumulativeNodes(score_, yawInc, pitchInc, x, yaw, pitch, masks);
            const double sigma = QuantizationSigmaDeg(score_.meta.sensitivity, score_.meta.mYaw);
            yawSpline_.FitReinsch(x, yaw, sigma, smoothingScale_);
            pitchSpline_.FitReinsch(x, pitch, sigma, smoothingScale_);
        }
    }
}

void ScorePlayer::RebuildNodes() {
    rawNodes_.clear();
    if (score_.samples.empty()) return;
    const double scale = score_.meta.sensitivity * score_.meta.mYaw;
    double yaw = 0.0, pitch = 0.0;

    if (virtualDownsampleHz_ > 0.0) {
        const double bucket = 1.0 / virtualDownsampleHz_;
        // Accumulate events into buckets keyed by floor(t / bucket); emit at bucket boundary time.
        struct Bucket {
            double tBoundary = 0.0;
            double yaw = 0.0;
            double pitch = 0.0;
            uint8_t mask = WasdNone;
        };
        std::vector<Bucket> buckets;
        long long lastBucketId = -1;
        for (const auto& s : score_.samples) {
            const double t = static_cast<double>(s.timestampUs) / 1e6;
            const double yawInc = static_cast<double>(s.dx) * scale;
            const double pitchInc = static_cast<double>(s.dy) * scale;
            const long long b = static_cast<long long>(std::floor(t / bucket + 1e-12));
            if (buckets.empty() || b != lastBucketId) {
                Bucket bk;
                bk.tBoundary = static_cast<double>(b + 1) * bucket;
                bk.mask = s.wasdMask;
                buckets.push_back(bk);
                lastBucketId = b;
            }
            buckets.back().yaw += yawInc;
            buckets.back().pitch += pitchInc;
            buckets.back().mask = s.wasdMask;
        }
        yaw = 0.0;
        pitch = 0.0;
        for (const auto& bk : buckets) {
            yaw += bk.yaw;
            pitch += bk.pitch;
            RawNode node;
            node.t = bk.tBoundary;
            node.yawDeg = yaw;
            node.pitchDeg = pitch;
            node.wasdMask = bk.mask;
            rawNodes_.push_back(node);
        }
        return;
    }

    for (const auto& s : score_.samples) {
        yaw += static_cast<double>(s.dx) * scale;
        pitch += static_cast<double>(s.dy) * scale;
        const double t = static_cast<double>(s.timestampUs) / 1e6;
        if (!rawNodes_.empty() && t - rawNodes_.back().t <= 1e-9) {
            rawNodes_.back().yawDeg = yaw;
            rawNodes_.back().pitchDeg = pitch;
            rawNodes_.back().wasdMask = s.wasdMask;
        } else {
            RawNode node;
            node.t = t;
            node.yawDeg = yaw;
            node.pitchDeg = pitch;
            node.wasdMask = s.wasdMask;
            rawNodes_.push_back(node);
        }
    }
}

void ScorePlayer::Trigger() {
    if (score_.samples.empty()) return;
    state_ = PlaybackState::Countdown;
    countdownRemaining_ = kCountdownSec;
    playTimeSec_ = 0.0;
}

void ScorePlayer::StopAndReset() {
    state_ = PlaybackState::Idle;
    countdownRemaining_ = 0.0;
    playTimeSec_ = 0.0;
}

void ScorePlayer::Advance(double dtSec) {
    if (!(dtSec > 0.0) || !std::isfinite(dtSec)) return;
    if (state_ == PlaybackState::Countdown) {
        if (dtSec < countdownRemaining_) {
            countdownRemaining_ -= dtSec;
            return;
        }
        const double extra = dtSec - countdownRemaining_;
        countdownRemaining_ = 0.0;
        state_ = PlaybackState::Playing;
        playTimeSec_ = extra;
    } else if (state_ == PlaybackState::Playing) {
        playTimeSec_ += dtSec;
    } else {
        return;
    }
    if (state_ == PlaybackState::Playing && playTimeSec_ >= durationSec_) {
        playTimeSec_ = durationSec_;
        state_ = PlaybackState::Finished;
    }
}

CameraPose ScorePlayer::SampleAtTime(double playTimeSec) const {
    CameraPose pose;
    if (score_.samples.empty()) return pose;
    const double t = Clamp(playTimeSec, 0.0, durationSec_);

    if (mode_ == PlaybackMode::SmoothSpline) {
        if (yawSpline_.IsValid()) {
            pose.yawDeg = yawSpline_.Evaluate(t);
            pose.pitchDeg = pitchSpline_.Evaluate(t);
        }
    } else if (!rawNodes_.empty()) {
        // Step-hold last node with time <= t.
        auto it = std::upper_bound(rawNodes_.begin(), rawNodes_.end(), t,
                                   [](double val, const RawNode& n) { return val < n.t; });
        if (it == rawNodes_.begin()) {
            pose.yawDeg = rawNodes_.front().yawDeg;
            pose.pitchDeg = rawNodes_.front().pitchDeg;
            pose.wasdMask = rawNodes_.front().wasdMask;
        } else {
            const auto& n = *(it - 1);
            pose.yawDeg = n.yawDeg;
            pose.pitchDeg = n.pitchDeg;
            pose.wasdMask = n.wasdMask;
        }
    }

    if (!rawNodes_.empty()) {
        auto it = std::upper_bound(rawNodes_.begin(), rawNodes_.end(), t,
                                   [](double val, const RawNode& n) { return val < n.t; });
        if (it == rawNodes_.begin()) pose.wasdMask = rawNodes_.front().wasdMask;
        else pose.wasdMask = (it - 1)->wasdMask;
    }
    return pose;
}

CameraPose ScorePlayer::GetCurrentPose() const {
    return SampleAtTime(playTimeSec_);
}

namespace {

// Generate samples at 1 kHz for durationSec from a yaw/pitch rate function,
// quantizing cumulative angles to integer mouse counts with remainder preservation.
template <typename RateFn>
InputScoreData GenerateFromRates(const ScoreMetadata& meta,
                                 double durationSec,
                                 RateFn&& rateFn,
                                 double pitchAmpDeg) {
    InputScoreData sc;
    sc.meta = meta;
    const double dt = 1e-3;
    const size_t count = static_cast<size_t>(std::llround(durationSec * 1000.0)) + 1;
    sc.samples.resize(count);
    const double degPerCount = meta.sensitivity * meta.mYaw;
    double cumYaw = 0.0;
    double cumPitch = 0.0;
    long long prevYawCounts = 0;
    long long prevPitchCounts = 0;
    for (size_t i = 0; i < count; ++i) {
        const double t = static_cast<double>(i) * dt;
        double yawRate = 0.0;
        uint8_t mask = WasdNone;
        rateFn(t, yawRate, mask);
        cumYaw += yawRate * dt;
        cumPitch = pitchAmpDeg * std::sin(2.0 * 3.14159265358979323846 * 0.35 * t);
        const long long yc = std::llround(cumYaw / degPerCount);
        const long long pc = std::llround(cumPitch / degPerCount);
        InputSample s;
        s.timestampUs = static_cast<uint64_t>(std::llround(t * 1e6));
        s.dx = static_cast<int32_t>(yc - prevYawCounts);
        s.dy = static_cast<int32_t>(pc - prevPitchCounts);
        s.wasdMask = mask;
        prevYawCounts = yc;
        prevPitchCounts = pc;
        sc.samples[i] = s;
    }
    return sc;
}

} // namespace

InputScoreData GenerateBuiltinScore(BuiltinScoreId id, const ScoreMetadata& metaIn) {
    ScoreMetadata meta = metaIn;
    constexpr double kPi = 3.14159265358979323846;
    switch (id) {
    case BuiltinScoreId::Score01_SteadyTrack: {
        meta.name = "Score01_SteadyTrack";
        return GenerateFromRates(meta, 6.0,
                                 [](double t, double& yawRate, uint8_t& mask) {
                                     yawRate = 85.0 + 25.0 * std::sin(2.0 * kPi * 0.5 * t);
                                     mask = WasdNone;
                                 },
                                 1.5);
    }
    case BuiltinScoreId::Score02_EntryClear: {
        meta.name = "Score02_EntryClear";
        return GenerateFromRates(meta, 7.0,
                                 [](double t, double& yawRate, uint8_t& mask) {
                                     // Sequence of flicks (200-350 deg/s) with pauses.
                                     const double phase = std::fmod(t, 1.0);
                                     if (phase < 0.22) {
                                         yawRate = 280.0;
                                     } else if (phase < 0.35) {
                                         yawRate = 320.0 * ((t > 3.5) ? 1.0 : -1.0);
                                     } else {
                                         yawRate = 0.0;
                                     }
                                     mask = WasdW;
                                 },
                                 0.8);
    }
    case BuiltinScoreId::Score03_StrafeMirror: {
        meta.name = "Score03_StrafeMirror";
        return GenerateFromRates(meta, 6.5,
                                 [](double t, double& yawRate, uint8_t& mask) {
                                     const double cycle = std::fmod(t, 1.3);
                                     const bool strafeRight = cycle < 0.65;
                                     if (strafeRight) {
                                         mask = WasdD;
                                         yawRate = -75.0;
                                     } else {
                                         mask = WasdA;
                                         yawRate = 75.0;
                                     }
                                     yawRate += 15.0 * std::sin(2.0 * kPi * 1.2 * t);
                                 },
                                 1.2);
    }
    case BuiltinScoreId::Score04_LoadSectorSweep:
    default: {
        meta.name = "Score04_LoadSectorSweep";
        // Triangular sweep of yaw between 0 and 75 degrees (covers 0..65 sector).
        return GenerateFromRates(meta, 8.0,
                                 [](double t, double& yawRate, uint8_t& mask) {
                                     // 2 s out, 2 s back, repeated -> +-37.5 deg/s -> total excursion 75 deg.
                                     const double cycle = std::fmod(t, 4.0);
                                     yawRate = (cycle < 2.0) ? 37.5 : -37.5;
                                     mask = WasdNone;
                                 },
                                 0.0);
    }
    }
}

} // namespace vrr::core
