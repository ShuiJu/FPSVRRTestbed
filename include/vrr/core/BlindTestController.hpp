#pragma once

#include "vrr/core/HumanLock.hpp"

#include "vrr/core/Types.hpp"
#include "vrr/core/TrialSchedule.hpp"
#include "vrr/core/TelemetryAnalyzer.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace vrr::core {

enum class BlindProtocol { TwoAFC, ABX };
enum class BlindPhase {
    Idle, MaskA, CountdownA, PlayA, MaskB, CountdownB, PlayB, MaskX, CountdownX, PlayX, AwaitResponse, Complete, Rest
};
enum class BlindCameraMode : int { ScoreSweep = 0, TargetLock = 1, SingleFlick = 2, HeadTrack = 3, CoverPeek = 4, ReactiveADAD = 5 };
enum class BlindComparisonKind : int { SyncMode = 0, FrameRate = 1 };
constexpr double DefaultStudyMinimum(BlindCameraMode mode) {
    if (mode == BlindCameraMode::HeadTrack || mode == BlindCameraMode::ReactiveADAD) return 3.0;
    return mode == BlindCameraMode::CoverPeek ? 0.03 : 0.10;
}

enum class MissingReason { None, LateFrame, FocusLost, Cancelled, NotReached, DeviceError };

struct TrialSpec {
    TrialAssignment assignment;
    MissingReason missing = MissingReason::None;
    unsigned lateFrames = 0;
    bool precededByRest = false;
    std::optional<double> responseSeconds;
    std::optional<double> metricA, metricB, metricX;
    std::array<SegmentTiming, 3> timing;
    int trialIndex = 0;
    bool isCatchTrial = false;
    bool vrrIsA = true;
    SyncMode modeA = SyncMode::VRR_VSyncOn;
    SyncMode modeB = SyncMode::Fixed_VSyncOff_Tearing;
    SyncMode modeX = SyncMode::VRR_VSyncOn;
    StabilityPreset preset = StabilityPreset::TightJitter;
    bool answered = false;
    int chosenIndex = -1; // 2AFC: 0=A,1=B; ABX: 0=A,1=B
    bool choseVrrOrCorrect = false;
    int ratingA = 0;
    int ratingB = 0;
    bool xMatchesA = true;
    double fpsA = 0.0;
    double fpsB = 0.0;
    double fpsX = 0.0;
    bool hasTrackingA = false;
    bool hasTrackingB = false;
    bool hasTrackingX = false;
    double trackScoreA = 0.0;
    double trackScoreB = 0.0;
    double trackScoreX = 0.0;
    double trackOnHeadPctA = 0.0;
    double trackOnHeadPctB = 0.0;
    double trackOnHeadPctX = 0.0;
    double trackRmsErrDegA = 0.0;
    double trackRmsErrDegB = 0.0;
    double trackRmsErrDegX = 0.0;
    uint64_t pairSeed = 0;
};

struct BinomialTestResult {
    int successes = 0;
    int trials = 0;
    double accuracy = 0.0;
    double oneSidedP = 1.0;
    double twoSidedP = 1.0;
    bool significantTwoSided05 = false;
};

struct LinearRegressionResult {
    double slope = 0.0;
    double intercept = 0.0;
    double r = 0.0;
    double rSquared = 0.0;
};

struct BlindAnalysisSummary {
    bool practice = true;
    int missing = 0, sameTest = 0, sameReference = 0, noTarget = 0;
    std::vector<double> pairedDifferences;
    int totalTrials = 0;
    int realTrials = 0;
    int catchTrials = 0;
    double catchRatio = 0.0;
    BinomialTestResult binomial;
    double dPrime = 0.0;
    double orderBiasBRatio = 0.5;
    bool orderBiasWarning = false;
    bool hasTrackingSummary = false;
    int trackingRealTrials = 0;
    double meanScoreTest = 0.0;
    double meanScoreRef = 0.0;
    double meanOnHeadPctTest = 0.0;
    double meanOnHeadPctRef = 0.0;
    double meanRmsErrDegTest = 0.0;
    double meanRmsErrDegRef = 0.0;
};

struct BlindSessionExportMeta {
    BlindProtocol protocol = BlindProtocol::TwoAFC;
    uint32_t seed = 0;
    double displayHz = 0.0;
    double stimulusDurationSec = 0.0;
    std::string presetName;
    bool useImportedWaveform = false;
    std::string waveformSource;
    bool importedRawReplay = false;
    double importedAvgFps = 0.0;
    bool useTargetLock = false;
    std::string targetLabel;
    double targetSpeedScale = 1.0;
    BlindCameraMode cameraMode = BlindCameraMode::ScoreSweep;
    std::string flickTargetLabel;
    double flickDurationSec = 0.5;
    double flickAccelWeight = 3.0;
    double flickDecelWeight = 1.0;
    double cs2FovDeg = 90.0;
    std::string aspectRatio = "16:9";
    std::string targetFaction = "ct";
    BlindComparisonKind comparisonKind = BlindComparisonKind::SyncMode;
    double testFps = 0.0;
    double referenceFps = 0.0;
    std::string testConditionLabel;
    std::string referenceConditionLabel;
    std::string sharedSyncMode;
    std::string fluctuationMode;
    LockStyle lockStyle = LockStyle::Perfect;
    uint64_t motionSeed = kDemoMotionSeed;
    uint32_t lockVersion = 0;
    uint64_t activeContentSeed = 0, hitchSeed = 0;
    unsigned activeCohort = 0;
    std::optional<double> minimumEffect;
};

struct ExperimentPreset {
    ExperimentId id = ExperimentId::Exp1;
    std::string name;
    double targetAvgFps = 300.0;
    StabilityPreset stability = StabilityPreset::Perfect;
    SyncMode modeA = SyncMode::VRR_VSyncOn;
    SyncMode modeB = SyncMode::Fixed_VSyncOn;
    bool allowHitch = false;
    double hitchMs = 0.0;
    bool gpuBound = false;
    bool intentionalCapHit = false;
    double displayHz = 360.0;
    RefreshEnvelopeResult envelope;
};

BinomialTestResult ComputeExactBinomialTest(int successes, int trials);
double ComputeDPrime2AFC(int hits, int totalRealTrials);
LinearRegressionResult ComputeLinearRegression(const std::vector<double>& x, const std::vector<double>& y);
std::vector<ExperimentPreset> CreateExperimentPresetsForDisplay(double displayHz);
std::string FormatBlindSessionCsv(const std::vector<TrialSpec>& trials,
                                  const BlindAnalysisSummary& summary,
                                  const BlindSessionExportMeta& meta);
std::string FormatBlindSessionJson(const std::vector<TrialSpec>& trials,
                                   const BlindAnalysisSummary& summary,
                                   const BlindSessionExportMeta& meta);

class BlindTestController {
public:
    static constexpr double kMaskDurationSec = 2.5;
    static constexpr double kCountdownDurationSec = 3.0;
    static constexpr double kCatchTrialRatio = 0.20;

    void ConfigureSession(BlindProtocol protocol,
                          int realTrialCount,
                          SyncMode testMode,
                          SyncMode referenceMode,
                          StabilityPreset preset,
                          uint32_t seed = 42u, uint64_t motionSeed = kDemoMotionSeed,
                          std::size_t noTargetControls = 0, bool includeSameControls = true);

    void ConfigureFrameRateSession(BlindProtocol protocol,
                                   int realTrialCount,
                                   SyncMode sharedSyncMode,
                                   double testFps,
                                   double referenceFps,
                                   StabilityPreset preset,
                                   uint32_t seed = 42u, uint64_t motionSeed = kDemoMotionSeed,
                                   std::size_t noTargetControls = 0, bool includeSameControls = true);

    bool StartNextTrial(bool restDue = false);
    void ExpectObjectiveMetric(bool expected) { if (phase_ == BlindPhase::Idle) trackingExpected_ = expected; }
    void SetAnonymousSession(uint64_t id) { if (phase_ == BlindPhase::Idle) anonymousId_ = id; }
    void Abort(MissingReason);
    void NoteLateFrame();
    void ObserveSegmentTiming(double gapMs, double injectionMs);
    void NoteMissing(MissingReason);
    void NoteDeviceError() { NoteMissing(MissingReason::DeviceError); }
    bool RecordSegmentMetric(BlindPhase, double);
    bool IsPractice() const { return practice_; }
    bool IsLocked() const { return phase_ == BlindPhase::Complete; }
    SubjectView PublicView(bool crosshair) const;
    void AdvancePhase(double dtSec, double stimulusDurationSec);
    bool SubmitResponse(int chosenIndex, int ratingA = 0, int ratingB = 0);
    bool RecordSegmentTracking(BlindPhase segmentPhase, double score, double onHeadPct, double rmsErrDeg);

    BlindComparisonKind GetComparisonKind() const { return comparisonKind_; }
    double GetTestFps() const { return testFps_; }
    double GetReferenceFps() const { return referenceFps_; }
    static bool IsCountdownPhase(BlindPhase p);
    BlindPhase GetPhase() const { return phase_; }
    double GetPhaseRemainingSec() const { return phaseRemainingSec_; }
    int GetCurrentTrialIndex() const { return currentTrialIdx_; }
    const std::vector<TrialSpec>& GetTrials() const;
    const TrialSpec* GetCurrentTrial() const;
    BlindAnalysisSummary Analyze() const;

private:
    void EnterPhase(BlindPhase phase);
    bool IsPlayPhase(BlindPhase p) const;

    BlindProtocol protocol_ = BlindProtocol::TwoAFC;
    BlindComparisonKind comparisonKind_ = BlindComparisonKind::SyncMode;
    double testFps_ = 0.0;
    double referenceFps_ = 0.0;
    SyncMode testMode_ = SyncMode::VRR_VSyncOn;
    SyncMode referenceMode_ = SyncMode::Fixed_VSyncOff_Tearing;
    StabilityPreset preset_ = StabilityPreset::TightJitter;
    std::vector<TrialSpec> trials_;
    int currentTrialIdx_ = -1;
    BlindPhase phase_ = BlindPhase::Idle;
    double phaseRemainingSec_ = 0.0;
    double currentPlayDurationSec_ = 0.0, responseSeconds_ = 0.0;
    bool practice_ = true, trackingExpected_ = false;
    uint64_t anonymousId_ = 0;
};

} // namespace vrr::core
