#pragma once
#include "vrr/core/StudyReport.hpp"
#include "vrr/core/PracticePlan.hpp"

#include "vrr/app/RawInputSource.hpp"
#include "vrr/core/ScoreV2.hpp"
#include "vrr/app/MotionState.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace vrr::app {

struct ScoreComparisonPoint {
    core::TimeNs elapsed;
    double realYaw, perfectYaw, humanYaw, error;
    double intervalMs, packetAgeMs;
    bool onHead;
    core::TimeNs presentation;
    uint64_t contentId;
};
// Bounded, read-only review sampling. All three tracks share the same source cut.
std::vector<ScoreComparisonPoint> CompareScoreTracks(const core::ScoreDocument&, size_t maxSamples);

struct DemoLockProbe {
    core::TimeNs elapsed;
    core::LockSample sample;
};

enum class FlickPhase { Idle, PreHold, Moving, PostHold, Finished };

class MotionExperiment {
public:
    explicit MotionExperiment(double refreshHz);

    void Apply(MotionState& state, const MotionActions& actions, double nowSec);
    void Advance(MotionState& state, double nowSec, std::optional<int64_t> cut = std::nullopt);
    void ReadInput(ScoreTabState& state, double nowSec, const RawInputSnapshot& input,
                   uint8_t wasd, bool allowMouse, bool triggerScore);
    void ReadPackets(MotionState&, const core::PacketBatch&, uint64_t hz, bool controlled);
    void StopRecordingOnFocusLoss(ScoreTabState&);
    void ArmRecording(uint64_t generation) { recordGeneration_ = generation; }
    void SetReportRoot(std::filesystem::path root) { reportRoot_ = std::move(root); }
    void PreviewScore(ScoreTabState&, core::ScoreDocument, core::TimeNs);
    const core::ScoreDocument* BoundScore() const { return bound_ ? &*bound_ : nullptr; }
    std::optional<core::SceneSample> BoundPracticeSample() const { return boundPlaying_ ? boundSample_.practice : std::nullopt; }
    const core::ScoreScene* BoundScene() const { return boundPlaying_ ? &bound_->scene : nullptr; }
    std::optional<core::ScoreLighting> BoundLighting() const {
        return boundPlaying_ ? std::optional(bound_->plan.lighting) : std::nullopt;
    }
    void ReadBlindInput(const ScoreTabState& score, const RawInputSnapshot& input);
    void SnapBlindHeadTrackCameraToTarget();
    void SetDeterministicSceneTime(bool enabled);

    bool SuppressesConsole() const;
    bool MasksScene() const;
    bool PlaysBlind() const;
    bool IsBlindCountdown() const;
    bool ShowsBlindHud() const;
    bool ShowsBlindCrosshair() const;
    bool AllowsBlindHeadTrackInput() const;
    bool PlaysBlindCoverPeek() const;
    bool IsBlindHeadTrackOnHead() const;
    bool AwaitsVote() const;
    bool IsScorePlaying() const;
    const core::ExperimentPreset* ActivePreset() const;
    core::BlindComparisonKind BlindComparisonKind() const;
    core::FluctuationMode BlindFpsFluctuationMode() const;
    std::optional<core::SyncMode> StimulusSync() const;
    std::optional<double> StimulusTargetFps() const;
    std::optional<bool> StimulusUsesTestCondition() const;
    MotionCamera Camera(double normalTimeSec, std::optional<core::LockedTarget>* locked = nullptr,
                                    std::optional<DemoLockProbe>* probe = nullptr) const;
    MotionCamera Camera() const { return Camera(lastNormalTimeSec_); }
    double SceneTime(double normalTimeSec) const;
    uint64_t StimulusEpoch() const;
    void SetBlindFixtureSeed(std::optional<uint64_t> seed) { blindFixtureSeed_ = seed; }
    struct StagedStimulus { core::SyncMode sync; bool test; uint64_t serial; unsigned segment; };
    std::optional<StagedStimulus> MaskedStimulus() const; // execution-side; never sent to the UI
    core::SubjectView BlindSubject() const { return blind_.PublicView(ShowsBlindCrosshair()); }
    core::SessionLog LockedBlindLog() const;
    std::optional<core::SceneSample> BlindSceneSample() const;
    bool BlindIsActiveTask() const;
    uint64_t BlindHitchArmSeed() const;
    uint64_t BlindHitchSeed() const; // onset stream
    double BlindStimulusDuration() const { return BlindSegmentDuration(); }
    void NoteBlindMissing(core::MissingReason reason) { blind_.NoteMissing(reason); }
    void NoteBlindInjection(double ms) { blind_.ObserveSegmentTiming(0, ms); }
    double BlindStimulusTime() const { return stimulusTimeSec_; }
    const std::vector<core::TrialSpec>& BlindTrials() const { return blind_.GetTrials(); }
    const core::BlindSessionExportMeta& LastBlindMeta() const { return lastBlindMeta_; }
    bool IsTargetLockActive() const { return targetLockEnabled_; }
    bool IsHumanLockActive() const { return targetLockEnabled_ && lockPlan_.style == core::LockStyle::HumanLockV1; }
    bool IsFlickActive() const {
        return flickPhase_ == FlickPhase::PreHold || flickPhase_ == FlickPhase::Moving ||
               flickPhase_ == FlickPhase::PostHold;
    }
    FlickPhase GetFlickPhase() const { return flickPhase_; }
    core::AspectRatioPreset BlindAspectPreset() const { return blindAspectPreset_; }
    core::TargetFaction BlindTargetFaction() const { return blindTargetFaction_; }

private:
    void ApplyScore(MotionState& state, const MotionActions& actions, double nowSec);
    void SelectScore(core::InputScoreData score);
    void StartScore(ScoreTabState& state, double nowSec);
    void ResetScorePlayback();
    void FinishRecording(ScoreTabState& state);
    void DescribeScore(ScoreTabState&);
    void AdvanceScore(ScoreTabState& state, double nowSec);
    void AdvanceScoreMovement(double fromSec, double toSec);
    void AdvanceBlind(double nowSec, std::optional<int64_t> cut);
    std::optional<int64_t> blindPlayStartCut_;
    void AimBlindHeadTrackAtTarget(double sceneTimeSec);
    core::HeadTrackingSample SampleBlindHeadTrack(double sceneTimeSec) const;
    void ResetBlindHeadTrackSegment();
    double BlindHeadTrackOnHeadPct() const;
    double BlindHeadTrackRmsErrDeg() const;
    void SyncBlindState(BlindTabState& state) const;
    void SetTargetLockEnabled(MotionState& state, bool enabled, double nowSec);
    void DisableTargetLockInternal(double normalTimeSec);
    void StartFlick(MotionState& state, double nowSec);
    void StopFlick(MotionState& state);
    void CancelFlick(MotionState& state);
    void AdvanceFlick(MotionState& state, double nowSec);
    double BlindSegmentDuration() const;
    void PrepareActiveSegment(unsigned);
    void StageBlindSegment(unsigned);

    core::InputScoreData selectedScore_;
    std::optional<core::ScoreDocument> bound_, recording_;
    core::ScoreReplay boundReplay_;
    core::ReplaySample boundSample_;
    core::CompiledTrack recordingTrack_;
    core::InputPose packetPose_;
    std::optional<int64_t> packetTick_;
    uint64_t liveGeneration_ = 0, recordGeneration_ = 0, recordDropped_ = 0;
    double recordConfigHz_ = 0;
    bool boundPlaying_ = false, boundPreview_ = false;
    std::optional<double> boundEpoch_;
    bool resumeFreeAim_ = false;
    std::filesystem::path reportRoot_, scoreSource_;
    core::ScorePlayer scorePlayer_;
    core::ScorePlayer stimulusPlayer_;
    core::BlindTestController blind_;
    std::vector<core::ExperimentPreset> presets_;
    std::optional<std::size_t> activePreset_;
    MotionCamera freeCamera_;
    MotionCamera scoreCamera_;
    std::optional<double> lastLiveInputSec_;
    double displayHz_ = 0.0;
    double scoreTickSec_ = 0.0;
    double blindTickSec_ = 0.0;
    double stimulusTimeSec_ = 0.0;
    uint64_t stimulusEpoch_ = 0, stagedSerial_ = 0;
    std::optional<StagedStimulus> stagedStimulus_;
    std::size_t nextScoreSample_ = 0;
    uint8_t liveWasd_ = core::WasdNone;
    core::PlaybackMode playbackMode_ = core::PlaybackMode::SmoothSpline;
    int downsampleHz_ = 0;
    bool freeAim_ = false;
    bool targetLockEnabled_ = false;
    core::MovingTargetId lockTarget_ = core::MovingTargetId::Near5m;
    double targetSpeedScale_ = 1.0;
    core::LockPlan lockPlan_;
    std::optional<core::LockPlan> blindLockPlan_;
    bool blindHuman_ = false;
    uint64_t blindMotionSeed_ = core::kDemoMotionSeed;
    void UpdateLockPlan(TargetLockState& state, bool entering = false);
    void BakeBlindLock();
    core::TimeNs DemoElapsed(double normalTimeSec) const;
    core::LockSample QueryDemoLock(core::TimeNs elapsed) const;
    double lockEyeX_ = 0.0;
    double lockEyeZ_ = 0.0;
    double lastLockedYawDeg_ = 0.0;
    double lastLockedPitchDeg_ = 0.0;
    double targetAnimTimeSec_ = 0.0;
    double demoElapsedSec_ = 0.0;
    double lastNormalTimeSec_ = 0.0;
    std::optional<double> lastTargetTickSec_;
    double lastSceneTimeSec_ = 0.0;
    bool deterministicSceneTime_ = false;
    core::MovingTargetId blindTarget_ = core::MovingTargetId::Near5m;
    double blindTargetSpeedScale_ = 1.0;
    core::BlindCameraMode blindCameraMode_ = core::BlindCameraMode::ScoreSweep;
    core::BlindComparisonKind blindComparisonKind_ = core::BlindComparisonKind::SyncMode;
    core::SyncMode blindFpsSharedSync_ = core::SyncMode::VRR_VSyncOn;
    core::FluctuationMode blindFpsFluctuation_ = core::FluctuationMode::Async;
    double blindTestFps_ = 0.0;
    double blindRefFps_ = 0.0;
    uint64_t lastBlindContentKey_ = 0, blindHitchKey_ = 0, blindAnonymousId_ = 0;
    unsigned blindCohort_ = 0;
    std::optional<uint64_t> blindFixtureSeed_;
    double blindRestEpoch_ = 0;
    std::optional<core::PracticePlan> blindPractice_;
    bool blindFirstShot_ = false, blindFirstHit_ = false;
    MotionCamera headTrackCamera_;
    double headTrackScore_ = 0.0;
    double headTrackOnHeadSec_ = 0.0;
    double headTrackTotalSec_ = 0.0;
    double headTrackSumSqErr_ = 0.0;
    double headTrackStreakSec_ = 0.0;
    bool headTrackOnHead_ = false;
    core::FlickDemoParams blindFlickParams_;
    core::AspectRatioPreset blindAspectPreset_ = core::AspectRatioPreset::Ratio16_9;
    core::TargetFaction blindTargetFaction_ = core::TargetFaction::CT;
    core::BlindSessionExportMeta lastBlindMeta_;
    FlickPhase flickPhase_ = FlickPhase::Idle;
    double flickStartSec_ = 0.0;
    core::FlickDemoParams flickParams_;
    MotionCamera flickCamera_;
    bool flickLoop_ = false;
};

} // namespace vrr::app
