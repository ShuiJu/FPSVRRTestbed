#include "vrr/core/BlindTestController.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>

namespace vrr::core {

namespace {

constexpr double kPi = 3.14159265358979323846;

double LogGamma(double x) { return std::lgamma(x); }

double LogBinom(int n, int k) {
    if (k < 0 || k > n) return -1e300;
    return LogGamma(static_cast<double>(n) + 1.0) - LogGamma(static_cast<double>(k) + 1.0) -
           LogGamma(static_cast<double>(n - k) + 1.0);
}

double BinomPmfLog(int n, int k) {
    return LogBinom(n, k) - static_cast<double>(n) * std::log(2.0);
}

// Acklam normal quantile approximation (relative error < 1.15e-9) with one Halley refinement.
double NormInv(double p) {
    if (p <= 0.0) return -1e300;
    if (p >= 1.0) return 1e300;
    static const double a[] = {-3.969683028665376e+01, 2.209460984245205e+02, -2.759285104469687e+02,
                               1.383577518672690e+02, -3.066479806614716e+01, 2.506628277459239e+00};
    static const double b[] = {-5.447609879822406e+01, 1.615858368580409e+02, -1.556989798598866e+02,
                               6.680131188771972e+01, -1.328068155288572e+01};
    static const double c[] = {-7.784894002430293e-03, -3.223964580411365e-01, -2.400758277161838e+00,
                               -2.549732539343734e+00, 4.374664141464968e+00,  2.938163982698783e+00};
    static const double d[] = {7.784695709041462e-03, 3.224671290700398e-01, 2.445134137142996e+00,
                               3.754408661907416e+00};
    const double pLow = 0.02425, pHigh = 1.0 - pLow;
    double x = 0.0;
    if (p < pLow) {
        const double q = std::sqrt(-2.0 * std::log(p));
        x = (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
            ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0);
    } else if (p <= pHigh) {
        const double q = p - 0.5;
        const double r = q * q;
        x = (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) * r + a[5]) * q /
            (((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r + b[4]) * r + 1.0);
    } else {
        const double q = std::sqrt(-2.0 * std::log(1.0 - p));
        x = -(((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
            ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0);
    }
    // One Halley refinement step.
    const double e = 0.5 * std::erfc(-x / std::sqrt(2.0)) - p;
    const double pdf = std::exp(-0.5 * x * x) / std::sqrt(2.0 * kPi);
    if (pdf > 1e-300) {
        const double u = e / pdf;
        x = x - u / (1.0 + 0.5 * x * u);
    }
    return x;
}

} // namespace

BinomialTestResult ComputeExactBinomialTest(int successes, int trials) {
    BinomialTestResult r;
    if (trials < 0) trials = 0;
    successes = std::max(0, std::min(successes, trials));
    r.successes = successes;
    r.trials = trials;
    if (trials == 0) {
        r.accuracy = 0.0;
        r.oneSidedP = 1.0;
        r.twoSidedP = 1.0;
        r.significantTwoSided05 = false;
        return r;
    }
    r.accuracy = static_cast<double>(successes) / static_cast<double>(trials);

    // One-sided P(X >= k).
    double pGe = 0.0;
    for (int k = successes; k <= trials; ++k) pGe += std::exp(BinomPmfLog(trials, k));
    pGe = std::min(1.0, pGe);

    // One-sided P(X <= k).
    double pLe = 0.0;
    for (int k = 0; k <= successes; ++k) pLe += std::exp(BinomPmfLog(trials, k));
    pLe = std::min(1.0, pLe);

    r.oneSidedP = pGe;
    r.twoSidedP = std::min(1.0, 2.0 * std::min(pGe, pLe));
    r.significantTwoSided05 = (r.twoSidedP < 0.05);
    return r;
}

double ComputeDPrime2AFC(int hits, int totalRealTrials) {
    if (totalRealTrials <= 0) return 0.0;
    hits = std::max(0, std::min(hits, totalRealTrials));
    // Hautus log-linear correction avoids +/- infinity at boundaries.
    const double pHit = (static_cast<double>(hits) + 0.5) / (static_cast<double>(totalRealTrials) + 1.0);
    const double pCorrectAdjusted = std::min(0.9999, std::max(0.0001, pHit));
    return std::sqrt(2.0) * NormInv(pCorrectAdjusted);
}

LinearRegressionResult ComputeLinearRegression(const std::vector<double>& x, const std::vector<double>& y) {
    LinearRegressionResult r;
    const size_t n = std::min(x.size(), y.size());
    if (n < 2) return r;
    double sx = 0.0, sy = 0.0;
    for (size_t i = 0; i < n; ++i) {
        sx += x[i];
        sy += y[i];
    }
    const double mx = sx / static_cast<double>(n);
    const double my = sy / static_cast<double>(n);
    double sxx = 0.0, sxy = 0.0, syy = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double dx = x[i] - mx;
        const double dy = y[i] - my;
        sxx += dx * dx;
        sxy += dx * dy;
        syy += dy * dy;
    }
    if (sxx <= 0.0) return r;
    r.slope = sxy / sxx;
    r.intercept = my - r.slope * mx;
    if (syy > 0.0) {
        r.r = sxy / std::sqrt(sxx * syy);
        r.r = std::max(-1.0, std::min(1.0, r.r));
        r.rSquared = r.r * r.r;
    } else {
        r.r = 0.0;
        r.rSquared = 0.0;
    }
    return r;
}

std::vector<ExperimentPreset> CreateExperimentPresetsForDisplay(double displayHz) {
    std::vector<ExperimentPreset> out;
    const double scale = displayHz > 0.0 ? displayHz / 540.0 : 1.0;

    auto make = [&](ExperimentId id, const std::string& name, double avgFps, StabilityPreset stab,
                    SyncMode mA, SyncMode mB, bool hitch, double hitchMs, bool gpuBound, bool intentionalCap) {
        ExperimentPreset p;
        p.id = id;
        p.name = name;
        p.targetAvgFps = avgFps;
        p.stability = stab;
        p.modeA = mA;
        p.modeB = mB;
        p.allowHitch = hitch;
        p.hitchMs = hitchMs;
        p.gpuBound = gpuBound;
        p.intentionalCapHit = intentionalCap;
        p.displayHz = displayHz;
        const StabilityProfile prof = StabilityProfile::FromPreset(stab, 1.0);
        // p99 fast = high1Fps of preset (scaled to target avg).
        const double p99FastFps = stab == StabilityPreset::Perfect ? avgFps : prof.high1Fps * (avgFps / prof.targetAvgFps);
        p.envelope = CheckRefreshEnvelope(avgFps, p99FastFps, displayHz, intentionalCap);
        out.push_back(p);
    };

    // Exp1: pure VRR-like baseline vs Fixed VSyncOn at max stable avg within envelope.
    const RefreshEnvelopeResult baseEnvelope = CheckRefreshEnvelope(300.0, 450.0, displayHz, false);
    const double standardAvg = baseEnvelope.standardAvgFpsForHz;

    make(ExperimentId::Exp1, "Exp1_VRR_Baseline_Perfect", standardAvg, StabilityPreset::Perfect,
         SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOn, false, 0.0, false, false);
    make(ExperimentId::Exp2, "Exp2_VRR_TightJitter", standardAvg, StabilityPreset::TightJitter,
         SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOff_Tearing, false, 0.0, false, false);
    make(ExperimentId::Exp3, "Exp3_VRR_WideTail", standardAvg, StabilityPreset::WideTail,
         SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOff_Tearing, false, 0.0, false, false);
    make(ExperimentId::Exp4, "Exp4_VRR_HitchInjection", standardAvg, StabilityPreset::TightJitter,
         SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOn, true, 20.0, false, false);
    make(ExperimentId::Exp5, "Exp5_GPUBound_FastSync", standardAvg, StabilityPreset::WideTail,
         SyncMode::VRR_VSyncOn, SyncMode::Fixed_FastSync_Sim, true, 33.0, true, false);

    (void)scale;
    return out;
}

void BlindTestController::ConfigureSession(BlindProtocol protocol,
                                           int realTrialCount,
                                           SyncMode testMode,
                                           SyncMode referenceMode,
                                           StabilityPreset preset,
                                           uint32_t seed, uint64_t motionSeed) {
    protocol_ = protocol;
    comparisonKind_ = BlindComparisonKind::SyncMode;
    testFps_ = 0.0;
    referenceFps_ = 0.0;
    testMode_ = testMode;
    referenceMode_ = referenceMode;
    preset_ = preset;
    trials_.clear();
    currentTrialIdx_ = -1;
    phase_ = BlindPhase::Idle;
    phaseRemainingSec_ = 0.0;
    currentPlayDurationSec_ = 0.0;

    if (realTrialCount < 0) realTrialCount = 0;
    const int catchCount = static_cast<int>(
        std::llround(static_cast<double>(realTrialCount) * kCatchTrialRatio / (1.0 - kCatchTrialRatio)));
    const int total = realTrialCount + catchCount;

    std::vector<TrialSpec> realTrials;
    realTrials.reserve(static_cast<size_t>(realTrialCount));
    for (int i = 0; i < realTrialCount; ++i) {
        TrialSpec t;
        t.isCatchTrial = false;
        realTrials.push_back(t);
    }
    for (int i = 0; i < catchCount; ++i) {
        TrialSpec t;
        t.isCatchTrial = true;
        realTrials.push_back(t);
    }

    const uint64_t orderKey = SplitMix64(SplitMix64(seed) ^ 6);
    uint64_t orderIndex = 0;
    const auto draw = [&] { return SplitMix64(orderKey + orderIndex++); };
    for (auto& t : realTrials) t.vrrIsA = (draw() >> 63) != 0;
    for (size_t n = realTrials.size(); n > 1; --n) {
        // Rejection removes modulo bias; ordering never consumes a content stream.
        const uint64_t span = n;
        const uint64_t threshold = (uint64_t{0} - span) % span;
        uint64_t bits;
        do { bits = draw(); } while (bits < threshold);
        std::swap(realTrials[n - 1], realTrials[static_cast<size_t>(bits % span)]);
    }

    trials_.reserve(static_cast<size_t>(total));
    for (int i = 0; i < total; ++i) {
        TrialSpec t = realTrials[static_cast<size_t>(i)];
        t.trialIndex = i;
        t.pairSeed = MotionPairSeed(motionSeed, static_cast<uint64_t>(i));
        // Map test/reference modes depending on A/B assignment; catches always use test.
        if (t.isCatchTrial) t.vrrIsA = true;
        t.modeA = t.vrrIsA ? testMode_ : referenceMode_;
        t.modeB = (t.isCatchTrial || !t.vrrIsA) ? testMode_ : referenceMode_;
        t.xMatchesA = t.isCatchTrial || (draw() >> 63) != 0;
        t.modeX = t.xMatchesA ? t.modeA : t.modeB;
        t.preset = preset_;
        t.answered = false;
        t.chosenIndex = -1;
        t.choseVrrOrCorrect = false;
        t.ratingA = 0;
        t.ratingB = 0;
        trials_.push_back(t);
    }
}

void BlindTestController::ConfigureFrameRateSession(BlindProtocol protocol,
                                                    int realTrialCount,
                                                    SyncMode sharedSyncMode,
                                                    double testFps,
                                                    double referenceFps,
                                                    StabilityPreset preset,
                                                    uint32_t seed, uint64_t motionSeed) {
    ConfigureSession(protocol, realTrialCount, sharedSyncMode, sharedSyncMode, preset, seed, motionSeed);
    comparisonKind_ = BlindComparisonKind::FrameRate;
    const auto clampFps = [](double fps) { return std::isnan(fps) ? 30.0 : std::clamp(fps, 30.0, 1000.0); };
    testFps_ = clampFps(testFps);
    referenceFps_ = clampFps(referenceFps);
    for (auto& t : trials_) {
        t.fpsA = t.vrrIsA ? testFps_ : referenceFps_;
        t.fpsB = (t.isCatchTrial || !t.vrrIsA) ? testFps_ : referenceFps_;
        t.fpsX = t.xMatchesA ? t.fpsA : t.fpsB;
    }
}

void BlindTestController::EnterPhase(BlindPhase phase) {
    phase_ = phase;
    switch (phase) {
    case BlindPhase::MaskA:
    case BlindPhase::MaskB:
    case BlindPhase::MaskX:
        phaseRemainingSec_ = kMaskDurationSec;
        break;
    case BlindPhase::CountdownA:
    case BlindPhase::CountdownB:
    case BlindPhase::CountdownX:
        phaseRemainingSec_ = kCountdownDurationSec;
        break;
    case BlindPhase::PlayA:
    case BlindPhase::PlayB:
    case BlindPhase::PlayX:
        phaseRemainingSec_ = currentPlayDurationSec_;
        break;
    case BlindPhase::AwaitResponse:
        phaseRemainingSec_ = 0.0;
        break;
    default:
        phaseRemainingSec_ = 0.0;
        break;
    }
}

bool BlindTestController::IsPlayPhase(BlindPhase p) const {
    return p == BlindPhase::PlayA || p == BlindPhase::PlayB || p == BlindPhase::PlayX;
}

bool BlindTestController::IsCountdownPhase(BlindPhase p) {
    return p == BlindPhase::CountdownA || p == BlindPhase::CountdownB || p == BlindPhase::CountdownX;
}

bool BlindTestController::StartNextTrial() {
    if (trials_.empty()) {
        phase_ = BlindPhase::Complete;
        return false;
    }
    const int next = currentTrialIdx_ + 1;
    if (next >= static_cast<int>(trials_.size())) {
        phase_ = BlindPhase::Complete;
        return false;
    }
    currentTrialIdx_ = next;
    // Nominal stimulus duration per play segment (overridable via AdvancePhase).
    EnterPhase(BlindPhase::MaskA);
    return true;
}

void BlindTestController::AdvancePhase(double dtSec, double stimulusDurationSec) {
    if (!(dtSec > 0.0) || !std::isfinite(dtSec)) return;
    if (phase_ == BlindPhase::Idle || phase_ == BlindPhase::Complete || phase_ == BlindPhase::AwaitResponse) {
        return;
    }
    if (std::isfinite(stimulusDurationSec) && stimulusDurationSec > 0.0) {
        currentPlayDurationSec_ = stimulusDurationSec;
    }
    if (currentPlayDurationSec_ <= 0.0) currentPlayDurationSec_ = 2.0;
    if (IsPlayPhase(phase_) && phaseRemainingSec_ <= 0.0) {
        phaseRemainingSec_ = currentPlayDurationSec_;
    }
    // Process remaining time iteratively so a large dt advances multiple phases.
    double remaining = dtSec;
    while (true) {
        if (phase_ == BlindPhase::Idle || phase_ == BlindPhase::Complete || phase_ == BlindPhase::AwaitResponse) {
            break;
        }
        if (phaseRemainingSec_ < 0.0) phaseRemainingSec_ = 0.0;
        if (phaseRemainingSec_ > remaining) {
            phaseRemainingSec_ -= remaining;
            break;
        }
        remaining -= phaseRemainingSec_;
        phaseRemainingSec_ = 0.0;
        // Transition to next phase.
        const BlindProtocol proto = protocol_;
        switch (phase_) {
        case BlindPhase::MaskA:
            EnterPhase(BlindPhase::CountdownA);
            break;
        case BlindPhase::CountdownA:
            EnterPhase(BlindPhase::PlayA);
            break;
        case BlindPhase::PlayA:
            EnterPhase(BlindPhase::MaskB);
            break;
        case BlindPhase::MaskB:
            EnterPhase(BlindPhase::CountdownB);
            break;
        case BlindPhase::CountdownB:
            EnterPhase(BlindPhase::PlayB);
            break;
        case BlindPhase::PlayB:
            if (proto == BlindProtocol::ABX)
                EnterPhase(BlindPhase::MaskX);
            else
                EnterPhase(BlindPhase::AwaitResponse);
            break;
        case BlindPhase::MaskX:
            EnterPhase(BlindPhase::CountdownX);
            break;
        case BlindPhase::CountdownX:
            EnterPhase(BlindPhase::PlayX);
            break;
        case BlindPhase::PlayX:
            EnterPhase(BlindPhase::AwaitResponse);
            break;
        default:
            break;
        }
        if (phase_ == BlindPhase::Idle || phase_ == BlindPhase::Complete ||
            phase_ == BlindPhase::AwaitResponse) {
            break;
        }
        if (remaining <= 0.0) break;
    }
}

bool BlindTestController::SubmitResponse(int chosenIndex, int ratingA, int ratingB) {
    if (phase_ != BlindPhase::AwaitResponse) return false;
    if (currentTrialIdx_ < 0 || currentTrialIdx_ >= static_cast<int>(trials_.size())) return false;
    if (chosenIndex != 0 && chosenIndex != 1) return false;
    TrialSpec& t = trials_[static_cast<size_t>(currentTrialIdx_)];
    if (t.answered) return false;
    t.answered = true;
    t.chosenIndex = chosenIndex;
    t.ratingA = ratingA;
    t.ratingB = ratingB;
    if (t.isCatchTrial) {
        t.choseVrrOrCorrect = (chosenIndex == 1); // B choice tracks order bias
    } else if (protocol_ == BlindProtocol::TwoAFC) {
        // Correct = chose the test condition (VRR or the test FPS).
        t.choseVrrOrCorrect = (chosenIndex == 0) == t.vrrIsA;
    } else {
        // ABX: A and B may have the same sync mode, so use the sampled X assignment.
        t.choseVrrOrCorrect = (chosenIndex == 0) == t.xMatchesA;
    }
    return true;
}

bool BlindTestController::RecordSegmentTracking(BlindPhase segmentPhase, double score, double onHeadPct,
                                                double rmsErrDeg) {
    if (!IsPlayPhase(segmentPhase) || currentTrialIdx_ < 0 || currentTrialIdx_ >= static_cast<int>(trials_.size()) ||
        !std::isfinite(score) || !std::isfinite(onHeadPct) || !std::isfinite(rmsErrDeg)) {
        return false;
    }
    auto& t = trials_[static_cast<size_t>(currentTrialIdx_)];
    const auto record = [&](bool& hasTracking, double& segmentScore, double& segmentOnHead, double& segmentRms) {
        hasTracking = true;
        segmentScore = score;
        segmentOnHead = onHeadPct;
        segmentRms = rmsErrDeg;
    };
    switch (segmentPhase) {
    case BlindPhase::PlayA: record(t.hasTrackingA, t.trackScoreA, t.trackOnHeadPctA, t.trackRmsErrDegA); break;
    case BlindPhase::PlayB: record(t.hasTrackingB, t.trackScoreB, t.trackOnHeadPctB, t.trackRmsErrDegB); break;
    case BlindPhase::PlayX: record(t.hasTrackingX, t.trackScoreX, t.trackOnHeadPctX, t.trackRmsErrDegX); break;
    default: return false;
    }
    return true;
}

const TrialSpec* BlindTestController::GetCurrentTrial() const {
    if (currentTrialIdx_ < 0 || currentTrialIdx_ >= static_cast<int>(trials_.size())) return nullptr;
    return &trials_[static_cast<size_t>(currentTrialIdx_)];
}

BlindAnalysisSummary BlindTestController::Analyze() const {
    BlindAnalysisSummary s;
    s.totalTrials = static_cast<int>(trials_.size());
    int successes = 0;
    int realAnswered = 0;
    int catchB = 0;
    int catchAnswered = 0;
    for (const auto& t : trials_) {
        if (t.isCatchTrial) {
            ++s.catchTrials;
            if (t.answered) {
                ++catchAnswered;
                if (t.chosenIndex == 1) ++catchB;
            }
        } else {
            ++s.realTrials;
            if (t.answered) {
                ++realAnswered;
                if (t.choseVrrOrCorrect) ++successes;
                if (t.hasTrackingA && t.hasTrackingB) {
                    ++s.trackingRealTrials;
                    s.meanScoreTest += t.vrrIsA ? t.trackScoreA : t.trackScoreB;
                    s.meanScoreRef += t.vrrIsA ? t.trackScoreB : t.trackScoreA;
                    s.meanOnHeadPctTest += t.vrrIsA ? t.trackOnHeadPctA : t.trackOnHeadPctB;
                    s.meanOnHeadPctRef += t.vrrIsA ? t.trackOnHeadPctB : t.trackOnHeadPctA;
                    s.meanRmsErrDegTest += t.vrrIsA ? t.trackRmsErrDegA : t.trackRmsErrDegB;
                    s.meanRmsErrDegRef += t.vrrIsA ? t.trackRmsErrDegB : t.trackRmsErrDegA;
                }
            }
        }
    }
    s.hasTrackingSummary = s.trackingRealTrials > 0;
    if (s.hasTrackingSummary) {
        const double count = static_cast<double>(s.trackingRealTrials);
        s.meanScoreTest /= count;
        s.meanScoreRef /= count;
        s.meanOnHeadPctTest /= count;
        s.meanOnHeadPctRef /= count;
        s.meanRmsErrDegTest /= count;
        s.meanRmsErrDegRef /= count;
    }
    s.catchRatio = s.totalTrials > 0 ? static_cast<double>(s.catchTrials) / static_cast<double>(s.totalTrials) : 0.0;
    s.binomial = ComputeExactBinomialTest(successes, realAnswered);
    s.dPrime = ComputeDPrime2AFC(successes, realAnswered);
    if (catchAnswered > 0) {
        s.orderBiasBRatio = static_cast<double>(catchB) / static_cast<double>(catchAnswered);
    } else {
        s.orderBiasBRatio = 0.5;
    }
    s.orderBiasWarning = (std::abs(s.orderBiasBRatio - 0.5) > 0.25) && (s.catchTrials >= 4);
    return s;
}

namespace {

std::string CsvEscape(const std::string& value) {
    bool needsQuote = false;
    for (char c : value) {
        if (c == ',' || c == '"' || c == '\r' || c == '\n') {
            needsQuote = true;
            break;
        }
    }
    if (!needsQuote) return value;
    std::string out;
    out.reserve(value.size() + 2);
    out.push_back('"');
    for (char c : value) {
        if (c == '"') out.push_back('"');
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

std::string CsvDouble(double v) {
    if (!std::isfinite(v)) return std::string();
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::setprecision(15) << v;
    return oss.str();
}

std::string CsvBool(bool b) { return b ? "1" : "0"; }

std::string CsvSyncMode(SyncMode m) { return std::to_string(static_cast<int>(m)); }

std::string CsvProtocol(BlindProtocol p) { return p == BlindProtocol::TwoAFC ? "TwoAFC" : "ABX"; }

nlohmann::json JsonFiniteDouble(double v) {
    if (!std::isfinite(v)) return nullptr;
    return v;
}

std::string JsonSyncMode(SyncMode m) {
    switch (m) {
    case SyncMode::VRR_VSyncOn:
        return "VRR_VSyncOn";
    case SyncMode::Fixed_VSyncOff_Tearing:
        return "Fixed_VSyncOff_Tearing";
    case SyncMode::Fixed_VSyncOn:
        return "Fixed_VSyncOn";
    case SyncMode::Fixed_FastSync_Sim:
        return "Fixed_FastSync_Sim";
    }
    return "Unknown";
}

std::string JsonProtocol(BlindProtocol p) { return p == BlindProtocol::TwoAFC ? "TwoAFC" : "ABX"; }

BlindCameraMode EffectiveCameraMode(const BlindSessionExportMeta& meta) {
    if (meta.cameraMode == BlindCameraMode::ScoreSweep && meta.useTargetLock) {
        return BlindCameraMode::TargetLock;
    }
    return meta.cameraMode;
}

std::string CameraModeToken(BlindCameraMode mode) {
    switch (mode) {
    case BlindCameraMode::ScoreSweep: return "score_sweep";
    case BlindCameraMode::TargetLock: return "target_lock";
    case BlindCameraMode::SingleFlick: return "single_flick";
    case BlindCameraMode::HeadTrack: return "head_track";
    }
    return "score_sweep";
}

const char* ComparisonKindToken(BlindComparisonKind kind) {
    return kind == BlindComparisonKind::FrameRate ? "frame_rate" : "sync_mode";
}

} // namespace

std::string FormatBlindSessionCsv(const std::vector<TrialSpec>& trials,
                                  const BlindAnalysisSummary& summary,
                                  const BlindSessionExportMeta& meta) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "trial_index,is_catch_trial,vrr_is_a,mode_a,mode_b,mode_x,answered,chosen_index,chose_vrr_or_correct,"
           "rating_a,rating_b,protocol,seed,display_hz,preset_name,waveform_source,raw_replay,camera_mode,target_label,"
           "target_speed_scale,flick_target,flick_duration_sec,flick_accel_weight,flick_decel_weight,cs2_fov_deg,"
           "aspect_ratio,stimulus_duration_sec,total_trials,real_trials,catch_trials,catch_ratio,successes,"
           "accuracy,one_sided_p,two_sided_p,significant_two_sided_05,d_prime,order_bias_b_ratio,order_bias_warning,"
           "target_faction,comparison_kind,test_fps,ref_fps,fps_a,fps_b,fps_x,shared_sync_mode,fluctuation_mode,"
           "track_score_a,track_score_b,track_score_x,track_on_head_pct_a,track_on_head_pct_b,track_on_head_pct_x,"
           "track_rms_err_deg_a,track_rms_err_deg_b,track_rms_err_deg_x,mean_score_test,mean_score_ref,"
           "mean_on_head_pct_test,mean_on_head_pct_ref,mean_rms_err_deg_test,mean_rms_err_deg_ref,lock_style,motion_seed,lock_version,pair_seed\n";

    const std::string protocolCol = CsvEscape(CsvProtocol(meta.protocol));
    const std::string seedCol = std::to_string(meta.seed);
    const std::string displayCol = CsvDouble(meta.displayHz);
    const std::string presetCol = CsvEscape(meta.presetName);
    const std::string waveformCol = CsvEscape(meta.waveformSource);
    const std::string rawReplayCol = CsvBool(meta.importedRawReplay);
    const std::string cameraCol = CsvEscape(CameraModeToken(EffectiveCameraMode(meta)));
    const std::string targetLabelCol = CsvEscape(meta.targetLabel);
    const std::string targetSpeedCol = CsvDouble(meta.targetSpeedScale);
    const std::string flickTargetCol = CsvEscape(meta.flickTargetLabel);
    const std::string flickDurationCol = CsvDouble(meta.flickDurationSec);
    const std::string flickAccelCol = CsvDouble(meta.flickAccelWeight);
    const std::string flickDecelCol = CsvDouble(meta.flickDecelWeight);
    const std::string cs2FovCol = CsvDouble(meta.cs2FovDeg);
    const std::string aspectCol = CsvEscape(meta.aspectRatio);
    const std::string stimulusDurationCol = CsvDouble(meta.stimulusDurationSec);
    const std::string summaryTail = std::to_string(summary.totalTrials) + "," + std::to_string(summary.realTrials) +
                                    "," + std::to_string(summary.catchTrials) + "," + CsvDouble(summary.catchRatio) + "," +
                                    std::to_string(summary.binomial.successes) + "," +
                                    CsvDouble(summary.binomial.accuracy) + "," + CsvDouble(summary.binomial.oneSidedP) +
                                    "," + CsvDouble(summary.binomial.twoSidedP) + "," +
                                    CsvBool(summary.binomial.significantTwoSided05) + "," + CsvDouble(summary.dPrime) +
                                    "," + CsvDouble(summary.orderBiasBRatio) + "," + CsvBool(summary.orderBiasWarning) +
                                    "," + CsvEscape(meta.targetFaction);
    const std::string comparisonCols = std::string(ComparisonKindToken(meta.comparisonKind)) + "," +
                                       CsvDouble(meta.testFps) + "," + CsvDouble(meta.referenceFps);
    const std::string sharedCols = CsvEscape(meta.sharedSyncMode) + "," + CsvEscape(meta.fluctuationMode);
    const std::string trackingMeans = CsvDouble(summary.meanScoreTest) + "," + CsvDouble(summary.meanScoreRef) + "," +
                                      CsvDouble(summary.meanOnHeadPctTest) + "," + CsvDouble(summary.meanOnHeadPctRef) +
                                      "," + CsvDouble(summary.meanRmsErrDegTest) + "," + CsvDouble(summary.meanRmsErrDegRef);

    const std::string lockCols = std::string(LockStyleName(meta.lockStyle)) + "," +
        std::to_string(meta.motionSeed) + "," + std::to_string(meta.lockVersion);
    for (const auto& t : trials) {
        out << t.trialIndex << "," << CsvBool(t.isCatchTrial) << "," << CsvBool(t.vrrIsA) << ","
            << CsvSyncMode(t.modeA) << "," << CsvSyncMode(t.modeB) << "," << CsvSyncMode(t.modeX) << ","
            << CsvBool(t.answered) << "," << t.chosenIndex << "," << CsvBool(t.choseVrrOrCorrect) << "," << t.ratingA
            << "," << t.ratingB << "," << protocolCol << "," << seedCol << "," << displayCol << "," << presetCol << ","
            << waveformCol << "," << rawReplayCol << "," << cameraCol << "," << targetLabelCol << "," << targetSpeedCol
            << "," << flickTargetCol << "," << flickDurationCol << "," << flickAccelCol << "," << flickDecelCol << ","
            << cs2FovCol << "," << aspectCol << "," << stimulusDurationCol << "," << summaryTail << ","
            << comparisonCols << "," << CsvDouble(t.fpsA) << "," << CsvDouble(t.fpsB) << "," << CsvDouble(t.fpsX)
            << "," << sharedCols << "," << CsvDouble(t.trackScoreA) << "," << CsvDouble(t.trackScoreB) << ","
            << CsvDouble(t.trackScoreX) << "," << CsvDouble(t.trackOnHeadPctA) << "," << CsvDouble(t.trackOnHeadPctB)
            << "," << CsvDouble(t.trackOnHeadPctX) << "," << CsvDouble(t.trackRmsErrDegA) << ","
            << CsvDouble(t.trackRmsErrDegB) << "," << CsvDouble(t.trackRmsErrDegX) << "," << trackingMeans << "," << lockCols << "," << t.pairSeed << "\n";
    }
    if (trials.empty()) {
        // Leave the eleven trial fields empty before the session metadata.
        out << std::string(11, ',') << protocolCol << "," << seedCol << "," << displayCol << "," << presetCol << ","
            << waveformCol << "," << rawReplayCol << "," << cameraCol << "," << targetLabelCol << "," << targetSpeedCol
            << "," << flickTargetCol << "," << flickDurationCol << "," << flickAccelCol << "," << flickDecelCol << ","
            << cs2FovCol << "," << aspectCol << "," << stimulusDurationCol << "," << summaryTail << ","
            << comparisonCols << ",,,," << sharedCols << std::string(10, ',') << trackingMeans << "," << lockCols << ",\n";
    }
    return out.str();
}

std::string FormatBlindSessionJson(const std::vector<TrialSpec>& trials,
                                   const BlindAnalysisSummary& summary,
                                   const BlindSessionExportMeta& meta) {
    nlohmann::json root;
    root["meta"] = {
        {"protocol", JsonProtocol(meta.protocol)},
        {"seed", meta.seed},
        {"lock_style", LockStyleName(meta.lockStyle)},
        {"motion_seed", meta.motionSeed},
        {"lock_version", meta.lockVersion},
        {"displayHz", JsonFiniteDouble(meta.displayHz)},
        {"stimulusDurationSec", JsonFiniteDouble(meta.stimulusDurationSec)},
        {"presetName", meta.presetName},
        {"useImportedWaveform", meta.useImportedWaveform},
        {"waveformSource", meta.waveformSource},
        {"importedRawReplay", meta.importedRawReplay},
        {"importedAvgFps", JsonFiniteDouble(meta.importedAvgFps)},
        {"useTargetLock", meta.useTargetLock},
        {"targetLabel", meta.targetLabel},
        {"targetSpeedScale", JsonFiniteDouble(meta.targetSpeedScale)},
        {"camera_mode", CameraModeToken(EffectiveCameraMode(meta))},
        {"flick_target", meta.flickTargetLabel},
        {"flick_duration_sec", JsonFiniteDouble(meta.flickDurationSec)},
        {"flick_accel_weight", JsonFiniteDouble(meta.flickAccelWeight)},
        {"flick_decel_weight", JsonFiniteDouble(meta.flickDecelWeight)},
        {"cs2_fov_deg", JsonFiniteDouble(meta.cs2FovDeg)},
        {"aspect_ratio", meta.aspectRatio},
        {"target_faction", meta.targetFaction},
        {"comparison_kind", ComparisonKindToken(meta.comparisonKind)},
        {"test_fps", JsonFiniteDouble(meta.testFps)},
        {"ref_fps", JsonFiniteDouble(meta.referenceFps)},
        {"test_condition_label", meta.testConditionLabel},
        {"reference_condition_label", meta.referenceConditionLabel},
        {"shared_sync_mode", meta.sharedSyncMode},
        {"fluctuation_mode", meta.fluctuationMode},
    };
    root["summary"] = {
        {"totalTrials", summary.totalTrials},
        {"realTrials", summary.realTrials},
        {"catchTrials", summary.catchTrials},
        {"catchRatio", JsonFiniteDouble(summary.catchRatio)},
        {"successes", summary.binomial.successes},
        {"binomialTrials", summary.binomial.trials},
        {"accuracy", JsonFiniteDouble(summary.binomial.accuracy)},
        {"oneSidedP", JsonFiniteDouble(summary.binomial.oneSidedP)},
        {"twoSidedP", JsonFiniteDouble(summary.binomial.twoSidedP)},
        {"significantTwoSided05", summary.binomial.significantTwoSided05},
        {"dPrime", JsonFiniteDouble(summary.dPrime)},
        {"orderBiasBRatio", JsonFiniteDouble(summary.orderBiasBRatio)},
        {"orderBiasWarning", summary.orderBiasWarning},
        {"has_tracking_summary", summary.hasTrackingSummary},
        {"tracking_real_trials", summary.trackingRealTrials},
        {"mean_score_test", JsonFiniteDouble(summary.meanScoreTest)},
        {"mean_score_ref", JsonFiniteDouble(summary.meanScoreRef)},
        {"mean_on_head_pct_test", JsonFiniteDouble(summary.meanOnHeadPctTest)},
        {"mean_on_head_pct_ref", JsonFiniteDouble(summary.meanOnHeadPctRef)},
        {"mean_rms_err_deg_test", JsonFiniteDouble(summary.meanRmsErrDegTest)},
        {"mean_rms_err_deg_ref", JsonFiniteDouble(summary.meanRmsErrDegRef)},
    };
    nlohmann::json trialArray = nlohmann::json::array();
    for (const auto& t : trials) {
        trialArray.push_back({
            {"trialIndex", t.trialIndex},
            {"isCatchTrial", t.isCatchTrial},
            {"pair_seed", t.pairSeed},
            {"vrrIsA", t.vrrIsA},
            {"modeA", JsonSyncMode(t.modeA)},
            {"modeB", JsonSyncMode(t.modeB)},
            {"modeX", JsonSyncMode(t.modeX)},
            {"answered", t.answered},
            {"chosenIndex", t.chosenIndex},
            {"choseVrrOrCorrect", t.choseVrrOrCorrect},
            {"ratingA", t.ratingA},
            {"ratingB", t.ratingB},
            {"x_matches_a", t.xMatchesA},
            {"fps_a", JsonFiniteDouble(t.fpsA)},
            {"fps_b", JsonFiniteDouble(t.fpsB)},
            {"fps_x", JsonFiniteDouble(t.fpsX)},
            {"has_tracking_a", t.hasTrackingA},
            {"has_tracking_b", t.hasTrackingB},
            {"has_tracking_x", t.hasTrackingX},
            {"track_score_a", JsonFiniteDouble(t.trackScoreA)},
            {"track_score_b", JsonFiniteDouble(t.trackScoreB)},
            {"track_score_x", JsonFiniteDouble(t.trackScoreX)},
            {"track_on_head_pct_a", JsonFiniteDouble(t.trackOnHeadPctA)},
            {"track_on_head_pct_b", JsonFiniteDouble(t.trackOnHeadPctB)},
            {"track_on_head_pct_x", JsonFiniteDouble(t.trackOnHeadPctX)},
            {"track_rms_err_deg_a", JsonFiniteDouble(t.trackRmsErrDegA)},
            {"track_rms_err_deg_b", JsonFiniteDouble(t.trackRmsErrDegB)},
            {"track_rms_err_deg_x", JsonFiniteDouble(t.trackRmsErrDegX)},
        });
    }
    root["trials"] = trialArray;
    return root.dump(2) + "\n";
}

} // namespace vrr::core
