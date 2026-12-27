#include "vrr/app/MotionExperiment.hpp"

#include "vrr/core/TargetTracking.hpp"
#include "vrr/app/ReportPaths.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <locale>
#include <numbers>
#include <random>
#include <sstream>
#include <string>
#include <utility>

namespace vrr::app {
namespace {

using core::BlindPhase;
using core::PlaybackState;

bool IsMask(BlindPhase phase) {
    return phase == BlindPhase::MaskA || phase == BlindPhase::MaskB || phase == BlindPhase::MaskX;
}

bool IsPlay(BlindPhase phase) {
    return phase == BlindPhase::PlayA || phase == BlindPhase::PlayB || phase == BlindPhase::PlayX;
}

const char* SyncConditionLabel(core::SyncMode mode) {
    switch (mode) {
    case core::SyncMode::VRR_VSyncOn: return "VRR + VSync";
    case core::SyncMode::Fixed_VSyncOff_Tearing: return "固定刷新 / 允许撕裂";
    case core::SyncMode::Fixed_VSyncOn: return "固定刷新 + VSync";
    case core::SyncMode::Fixed_FastSync_Sim: return "固定刷新 / Fast Sync（模拟）";
    }
    return "默认同步模式";
}

const char* SyncModeToken(core::SyncMode mode) {
    switch (mode) {
    case core::SyncMode::VRR_VSyncOn: return "VRR_VSyncOn";
    case core::SyncMode::Fixed_VSyncOff_Tearing: return "Fixed_VSyncOff_Tearing";
    case core::SyncMode::Fixed_VSyncOn: return "Fixed_VSyncOn";
    case core::SyncMode::Fixed_FastSync_Sim: return "Fixed_FastSync_Sim";
    }
    return "Unknown";
}

const char* FluctuationModeToken(core::FluctuationMode mode) {
    switch (mode) {
    case core::FluctuationMode::Perfect: return "Perfect";
    case core::FluctuationMode::Async: return "Async";
    case core::FluctuationMode::Reflex: return "Reflex";
    }
    return "Unknown";
}

std::string FpsConditionLabel(double fps) {
    std::ostringstream label;
    label.imbue(std::locale::classic());
    label << fps << " FPS";
    return label.str();
}

void ApplyLook(MotionCamera& camera, double yaw, double pitch) {
    camera.yawDeg = std::remainder(yaw, 360.0);
    camera.pitchDeg = std::clamp(pitch, -85.0, 85.0);
}

void MoveCamera(MotionCamera& camera, uint8_t wasd, double dtSec, double yawDeg) {
    const int right = ((wasd & core::WasdD) != 0) - ((wasd & core::WasdA) != 0);
    const int forward = ((wasd & core::WasdW) != 0) - ((wasd & core::WasdS) != 0);
    if (dtSec <= 0.0 || (right == 0 && forward == 0)) return;

    constexpr double speedMps = 2.0;
    constexpr double diagonalScale = std::numbers::sqrt2 / 2.0;
    const double distance = dtSec * speedMps * (right != 0 && forward != 0 ? diagonalScale : 1.0);
    const double heading = yawDeg * (std::numbers::pi / 180.0);
    const double c = std::cos(heading);
    const double s = std::sin(heading);
    camera.moveOffsetX = std::clamp(camera.moveOffsetX + distance * (right * c + forward * s), -2.0, 2.0);
    camera.moveOffsetZ = std::clamp(camera.moveOffsetZ + distance * (forward * c - right * s), -1.0, 3.0);
}

void ClearVote(BlindTabState& state) {
    state.choice = -1;
    state.ratingA = 0;
    state.ratingB = 0;
}

core::MovingTargetId ClampTargetId(core::MovingTargetId id) {
    const int index = std::clamp(static_cast<int>(id), 0, core::kVisibleMovingTargetCount - 1);
    return static_cast<core::MovingTargetId>(index);
}

double ClampTargetSpeed(double scale) {
    if (!std::isfinite(scale)) return 1.0;
    return core::Clamp(scale, 0.25, 4.0);
}

core::FlickDemoParams SanitizeFlickParams(const core::FlickDemoParams& raw) {
    core::FlickDemoParams p{};
    p.target = ClampTargetId(raw.target);
    p.durationSec = std::isfinite(raw.durationSec) ? core::Clamp(raw.durationSec, 0.10, 3.00) : 0.50;
    p.accelWeight = std::isfinite(raw.accelWeight) ? core::Clamp(raw.accelWeight, 0.25, 10.0) : 3.0;
    p.decelWeight = std::isfinite(raw.decelWeight) ? core::Clamp(raw.decelWeight, 0.25, 10.0) : 1.0;
    p.preHoldSec = std::isfinite(raw.preHoldSec) ? std::max(raw.preHoldSec, 0.0) : 0.50;
    p.postHoldSec = std::isfinite(raw.postHoldSec) ? std::max(raw.postHoldSec, 0.0) : 1.00;
    return p;
}

} // namespace

MotionExperiment::MotionExperiment(double refreshHz)
    : presets_(core::CreateExperimentPresetsForDisplay(refreshHz)), displayHz_(refreshHz) {
    SelectScore(core::GenerateBuiltinScore(core::BuiltinScoreId::Score01_SteadyTrack));
    auto stimulus = core::GenerateBuiltinScore(core::BuiltinScoreId::Score04_LoadSectorSweep);
    // Keep the corridor targets in view throughout the sweep. The blind player has its own
    // immutable score and always uses the un-downsampled smooth representation.
    stimulus.meta.mYaw *= 0.35;
    stimulusPlayer_.LoadScore(stimulus);
}

std::vector<ScoreComparisonPoint> CompareScoreTracks(const core::ScoreDocument& doc, size_t maxSamples) {
    using namespace core;
    if (doc.version != 2 || doc.scene.targetId >= 3 || doc.scene.track.kind != PathKind::LegacySine ||
        doc.plan.tracker != ScoreTracker::None || !CanReplay(doc) || maxSamples < 2) return {};
    const auto end = doc.cuts.back().sceneElapsedNs;
    if (end < 0 || end > ToTimeNs(600)) return {};
    HumanParams params;
    params.eyeX = doc.scene.eyeX;
    params.eyeY = doc.scene.eyeY;
    params.eyeZ = doc.scene.eyeZ;
    auto spec = doc.scene.track;
    spec.id = static_cast<MovingTargetId>(doc.scene.targetId);
    // Recordings can begin mid-sweep. Anchor the fitted passive track at the preceding
    // turn so that the initial lag does not straddle a non-zero velocity boundary.
    const double rate = spec.omega * spec.speed;
    if (!std::isfinite(rate) || std::abs(rate) < 1e-8) return {};
    const double angle = spec.omega * Seconds(spec.anim0) + spec.phase;
    if (!std::isfinite(angle)) return {};
    double turnPhase = std::fmod(std::copysign(1., rate) * (angle - kPi / 2), kPi);
    if (std::abs(turnPhase) < 1e-9) turnPhase = 0;
    else if (turnPhase < 0) turnPhase += kPi;
    const double leadSec = turnPhase / std::abs(rate);
    if (Seconds(end) + leadSec > 600) return {};
    const auto lead = ToTimeNs(leadSec);
    spec.anim0 -= ToTimeNs(spec.speed * leadSec);
    LockPlan human;
    try { human = MakeLockPlan(spec, LockStyle::HumanLockV1, doc.plan.motionSeed, std::max<TimeNs>(1, end + lead), params); }
    catch (const std::invalid_argument&) { return {}; }
    ScoreReplay replay;
    replay.Reset(doc);
    std::vector<ScoreComparisonPoint> points;
    const auto n = std::min(maxSamples, doc.cuts.size());
    points.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        const auto j = n == 1 ? 0 : static_cast<size_t>(static_cast<double>(i) *
            static_cast<double>(doc.cuts.size()-1) / static_cast<double>(n-1));
        const auto& cut = doc.cuts[j];
        if (cut.lastSeq != kEmptySequence && cut.lastSeq >= doc.packets.size()) return {};
        const auto sample = replay.AtCut(doc, j);
        if (!sample.evaluable) return {};
        const auto perfect = ComputeCameraLookAtPoint(sample.camera.x, sample.camera.z, sample.target.head, doc.scene.eyeY);
        const auto fitted = QueryLock(human, sample.elapsed + lead);
        const auto deg = [=](double yaw) { return yaw * kPi / 180.0; };
        const double a = deg(sample.camera.pitch), b = deg(perfect.pitchDeg);
        const double error = std::acos(Clamp(std::sin(a)*std::sin(b) + std::cos(a)*std::cos(b)*
            std::cos(deg(sample.camera.yaw-perfect.yawDeg)), -1.0, 1.0)) * 180.0 / kPi;
        const auto& p = sample.target.head;
        const auto dist = std::hypot(p.x-sample.camera.x, p.y-doc.scene.eyeY, p.z-sample.camera.z);
        const double headRadius = dist <= doc.scene.radius ? 90.0 : std::asin(doc.scene.radius / dist) * 180.0 / kPi;
        const double interval = j ? 1000 * Seconds(TickToNs(cut.cutTick-doc.cuts[j-1].cutTick, doc.qpcHz)) : -1;
        const double age = cut.lastSeq != kEmptySequence ? 1000 * Seconds(TickToNs(
            cut.cutTick-doc.packets[static_cast<size_t>(cut.lastSeq)].tick, doc.qpcHz)) : -1;
        points.push_back({sample.elapsed, perfect.yawDeg + std::remainder(sample.camera.yaw-perfect.yawDeg, 360.),
            perfect.yawDeg, fitted.yawDeg, error, interval, age, error <= headRadius,
            TickToNs(cut.cutTick, doc.qpcHz), cut.contentId});
    }
    return points;
}

void MotionExperiment::SetDeterministicSceneTime(bool enabled) {
    if (deterministicSceneTime_ == enabled) return;
    deterministicSceneTime_ = enabled;
    lastTargetTickSec_.reset();
}

void MotionExperiment::UpdateLockPlan(TargetLockState& state, bool entering) {
    const auto style = state.human ? core::LockStyle::HumanLockV1 : core::LockStyle::Perfect;
    const uint64_t pair = core::MotionPairSeed(state.motionSeed.value_or(core::kDemoMotionSeed));
    const auto& spec = lockPlan_.track.spec;
    const bool samePlan = spec.kind == core::PathKind::LegacySine && spec.id == lockTarget_ &&
        spec.speed == targetSpeedScale_ && lockPlan_.style == style && lockPlan_.pairSeed == pair &&
        lockPlan_.params.eyeX == lockEyeX_ && lockPlan_.params.eyeZ == lockEyeZ_;
    if (samePlan && !entering) return;
    core::HumanParams params;
    params.eyeX = lockEyeX_;
    params.eyeZ = lockEyeZ_;
    try {
        if (state.human) {
            if (!samePlan) {
                lockPlan_ = core::MakeLockPlan(core::LegacySine(lockTarget_, targetSpeedScale_), style, pair,
                                               core::DemoBakeDuration(), params);
            }
            targetAnimTimeSec_ = 0;
            state.status = "拟人跟枪演示：固定眼位，每 60 秒自动循环。";
        } else {
            if (!entering && lockPlan_.curve) state.status = "已切换为完美锁定。";
            // Preserve the visible phase when switching speed or entering perfect lock.
            const auto epoch = deterministicSceneTime_ ? 0 : core::ToTimeNs(targetAnimTimeSec_);
            lockPlan_ = core::MakeLockPlan(core::LegacySine(lockTarget_, targetSpeedScale_, epoch), style, pair, 0, params);
        }
        demoElapsedSec_ = 0;
    } catch (const std::invalid_argument& ex) {
        state.human = false;
        state.enabled = false;
        targetLockEnabled_ = false;
        state.status = std::string("拟人跟枪计划初始化出错，已切回常规模式：") + ex.what();
    }
}

core::TimeNs MotionExperiment::DemoElapsed(double normalTimeSec) const {
    return core::ToTimeNs(deterministicSceneTime_ ? normalTimeSec : demoElapsedSec_);
}

core::LockSample MotionExperiment::QueryDemoLock(core::TimeNs elapsed) const {
    return core::QueryLock(lockPlan_, elapsed);
}

void MotionExperiment::BakeBlindLock() {
    blindLockPlan_.reset();
    if (blindCameraMode_ != core::BlindCameraMode::TargetLock) return;
    const auto style = blindHuman_ ? core::LockStyle::HumanLockV1 : core::LockStyle::Perfect;
    blindLockPlan_ = core::MakeLockPlan(core::LegacySine(blindTarget_, blindTargetSpeedScale_), style,
        blind_.GetCurrentTrial()->pairSeed, core::ToTimeNs(BlindSegmentDuration()));
}

void MotionExperiment::DisableTargetLockInternal(double normalTimeSec) {
    if (!targetLockEnabled_) return;
    const auto lock = QueryDemoLock(DemoElapsed(normalTimeSec));
    lastLockedYawDeg_ = lock.yawDeg;
    lastLockedPitchDeg_ = lock.pitchDeg;
    auto& cam = freeAim_ ? freeCamera_ : scoreCamera_;
    cam.yawDeg = lastLockedYawDeg_;
    cam.pitchDeg = lastLockedPitchDeg_;
    cam.moveOffsetX = lockEyeX_;
    cam.moveOffsetZ = lockEyeZ_;
    lastLiveInputSec_.reset();
    lastTargetTickSec_.reset();
    targetLockEnabled_ = false;
}

void MotionExperiment::SetTargetLockEnabled(MotionState& state, bool enabled, double nowSec) {
    if (enabled && !targetLockEnabled_) {
        if (state.score.recording) FinishRecording(state.score);
        const auto& currentCam = freeAim_ ? freeCamera_ : scoreCamera_;
        lockEyeX_ = currentCam.moveOffsetX;
        lockEyeZ_ = currentCam.moveOffsetZ;
        ResetScorePlayback();
        lastLiveInputSec_.reset();
        lastTargetTickSec_.reset();
        targetLockEnabled_ = true;
        state.targetLock.enabled = true;
        UpdateLockPlan(state.targetLock, true);
        if (!targetLockEnabled_) return;
        const double sceneTime = SceneTime(nowSec);
        const auto lock = QueryDemoLock(DemoElapsed(nowSec));
        lastLockedYawDeg_ = lock.yawDeg;
        lastLockedPitchDeg_ = lock.pitchDeg;
        lastSceneTimeSec_ = sceneTime;
        state.targetLock.liveTargetX = lock.target.head.x;
        state.targetLock.liveYawDeg = lock.yawDeg;
        state.targetLock.livePitchDeg = lock.pitchDeg;
    } else if (!enabled && targetLockEnabled_) {
        DisableTargetLockInternal(lastNormalTimeSec_);
        state.targetLock.enabled = false;
    } else {
        state.targetLock.enabled = targetLockEnabled_;
    }
}

void MotionExperiment::StartFlick(MotionState& state, double nowSec) {
    if (state.score.recording) FinishRecording(state.score);
    if (targetLockEnabled_) {
        DisableTargetLockInternal(nowSec);
    }
    targetLockEnabled_ = false;
    state.targetLock.enabled = false;
    ResetScorePlayback();
    freeAim_ = state.score.freeAim = false;
    lastLiveInputSec_.reset();
    lastTargetTickSec_.reset();
    flickParams_ = SanitizeFlickParams({state.flick.target, state.flick.durationSec, state.flick.accelWeight,
                                        state.flick.decelWeight, 0.50, 1.00});
    flickLoop_ = state.flick.loop;
    flickPhase_ = FlickPhase::PreHold;
    flickStartSec_ = nowSec;
    flickCamera_ = {};
    state.flick.running = true;
    state.flick.status = "准备从初始视角执行一次定位…";
}

void MotionExperiment::StopFlick(MotionState& state) {
    const bool hadFlick = flickPhase_ != FlickPhase::Idle;
    CancelFlick(state);
    flickCamera_ = {};
    if (!targetLockEnabled_) {
        freeCamera_ = {};
        scoreCamera_ = {};
        state.flick.status = hadFlick ? "已停止并复位初始视角。" : "已复位至初始视角。";
    } else {
        state.flick.status = hadFlick ? "已停止一次定位。" : "当前处于移动靶锁定状态，保持当前视角。";
    }
}

void MotionExperiment::CancelFlick(MotionState& state) {
    if (flickPhase_ == FlickPhase::Idle) return;
    if (flickPhase_ == FlickPhase::Finished) freeCamera_ = scoreCamera_ = flickCamera_;
    flickPhase_ = FlickPhase::Idle;
    state.flick.running = false;
    state.flick.status.clear();
}

void MotionExperiment::AdvanceFlick(MotionState& state, double nowSec) {
    if (!IsFlickActive()) return;
    double elapsedSec = nowSec - flickStartSec_;
    const double moveEndSec = flickParams_.preHoldSec + flickParams_.durationSec;
    const double cycleSec = moveEndSec + flickParams_.postHoldSec;
    if (flickLoop_) elapsedSec = std::fmod(elapsedSec, cycleSec);
    if (elapsedSec < flickParams_.preHoldSec) {
        flickPhase_ = FlickPhase::PreHold;
        flickCamera_ = {};
    } else {
        if (flickPhase_ != FlickPhase::PostHold || elapsedSec < moveEndSec) {
            const auto pose = core::EvaluateFlickAtMoveTime(flickParams_, elapsedSec - flickParams_.preHoldSec);
            flickCamera_ = {pose.yawDeg, pose.pitchDeg, 0.0, 0.0};
        }
        if (elapsedSec < moveEndSec) {
            flickPhase_ = FlickPhase::Moving;
        } else if (elapsedSec < cycleSec) {
            flickPhase_ = FlickPhase::PostHold;
        } else {
            flickPhase_ = FlickPhase::Finished;
            state.flick.running = false;
            state.flick.status = "一次定位完成，已停留在目标靶心。";
        }
    }
}

void MotionExperiment::Apply(MotionState& state, const MotionActions& actions, double nowSec) {
    lastNormalTimeSec_ = nowSec;
    auto& blind = state.blind;
    if (activePreset_) {
        if (actions.abortBlind) {
            blind_.Abort(actions.blindStopReason);
            blind.result = blind_.Analyze();
            blind.testConditionLabel = lastBlindMeta_.testConditionLabel;
            blind.referenceConditionLabel = lastBlindMeta_.referenceConditionLabel;
            activePreset_.reset();
            blind.status = "盲测已停止并封存记录。";
            ClearVote(blind);
        } else if (AwaitsVote() && actions.voteBlind &&
                   blind_.SubmitResponse(blind.choice, blind.ratingA, blind.ratingB)) {
            ClearVote(blind);
            if (blind_.StartNextTrial(nowSec - blindRestEpoch_ >= 300.0)) {
                if (blind_.GetPhase() == BlindPhase::MaskA) StageBlindSegment(0);
                try { BakeBlindLock(); }
                catch (const std::invalid_argument& ex) {
                    blind_.Abort(core::MissingReason::DeviceError);
                    blind.result = blind_.Analyze();
                    activePreset_.reset();
                    blind.status = std::string("拟人跟枪计划初始化出错，盲测已停止：") + ex.what();
                }
                blindTickSec_ = nowSec;
            } else {
                blind.result = blind_.Analyze();
                blind.testConditionLabel = lastBlindMeta_.testConditionLabel;
                blind.referenceConditionLabel = lastBlindMeta_.referenceConditionLabel;
                activePreset_.reset();
                blind.status = "盲测已完成。";
            }
        }
        SyncBlindState(blind);
        return;
    }

    lockTarget_ = ClampTargetId(state.targetLock.target);
    targetSpeedScale_ = ClampTargetSpeed(state.targetLock.speedScale);
    state.targetLock.target = lockTarget_;
    state.targetLock.speedScale = targetSpeedScale_;

    const bool incompatible = actions.triggerFlick || actions.playScore || actions.recordScore ||
        (targetLockEnabled_ && !state.targetLock.enabled && !actions.startBlind) ||
        (actions.startBlind && blind.cameraMode != core::BlindCameraMode::TargetLock);
    const bool releasedHuman = state.targetLock.human && incompatible;
    if (releasedHuman) {
        state.targetLock.human = false;
        state.targetLock.status = "已切出拟人跟枪演示，进入当前任务模式。";
        if (actions.triggerFlick || actions.playScore || actions.recordScore) state.targetLock.enabled = false;
    }
    if (actions.startBlind) {
        const bool compareFps = blind.comparisonKind == core::BlindComparisonKind::FrameRate;
        if (compareFps) {
            if (!std::isfinite(blind.fpsTest) || !std::isfinite(blind.fpsRef)) {
                blind.status = "请输入有效的测试帧率和对照帧率。";
                return;
            }
            blind.fpsTest = std::clamp(blind.fpsTest, 30.0, 1000.0);
            blind.fpsRef = std::clamp(blind.fpsRef, 30.0, 1000.0);
            if (std::abs(blind.fpsTest - blind.fpsRef) < 1.0) {
                blind.status = "请为测试组与对照组设置两个有差异的帧率。";
                return;
            }
        }
        CancelFlick(state);
        if (targetLockEnabled_) SetTargetLockEnabled(state, false, nowSec);
        if (state.score.recording) FinishRecording(state.score);
        ResetScorePlayback();
        lastLiveInputSec_.reset();
        lastTargetTickSec_.reset();
        blind.preset = std::clamp(blind.preset, 0, static_cast<int>(presets_.size()) - 1);
        blind.totalRounds = blind.totalRounds < 8 ? 4 : blind.totalRounds == 30 ? 30 : 24;
        const bool quickMode = blind.totalRounds < 8;
        blindCameraMode_ = blind.cameraMode;
        if (BlindIsActiveTask()) blind.protocol = core::BlindProtocol::TwoAFC;
        const std::size_t noTarget = (!quickMode && BlindIsActiveTask()) ? 2 : 0;
        activePreset_ = static_cast<std::size_t>(blind.preset);
        const auto& preset = *ActivePreset();
        const int catchRounds = quickMode ? 0 : static_cast<int>(std::lround(blind.totalRounds * core::BlindTestController::kCatchTrialRatio));
        std::random_device random;
        uint64_t fixtureIndex = 0;
        const auto nextSeed = [&] {
            if (blindFixtureSeed_) return core::SplitMix64(*blindFixtureSeed_ + fixtureIndex++);
            const auto high = static_cast<uint64_t>(random()) << 32;
            return high | random();
        };
        const uint32_t seed = static_cast<uint32_t>(nextSeed());
        lastBlindContentKey_ = nextSeed();
        blindHitchKey_ = nextSeed();
        blindAnonymousId_ = nextSeed();
        blindCohort_ = static_cast<unsigned>(std::clamp(blind.activeCohort, 0, 1));
        blindRestEpoch_ = nowSec;
        blindHuman_ = state.targetLock.human && blind.cameraMode == core::BlindCameraMode::TargetLock;
        if (blindHuman_) {
            if (state.targetLock.motionSeed) blindMotionSeed_ = *state.targetLock.motionSeed;
            else {
                blindMotionSeed_ = nextSeed();
            }
        } else blindMotionSeed_ = core::kDemoMotionSeed;
        blindComparisonKind_ = blind.comparisonKind;
        blindFpsSharedSync_ = blind.fpsSharedSync;
        blindFpsFluctuation_ = blind.fpsFluctuationMode;
        if (compareFps) {
            blind_.ConfigureFrameRateSession(blind.protocol, blind.totalRounds - catchRounds,
                                             blindFpsSharedSync_, blind.fpsTest, blind.fpsRef,
                                             core::StabilityPreset::TightJitter, seed, blindMotionSeed_, noTarget, !quickMode);
        } else {
            blind_.ConfigureSession(blind.protocol, blind.totalRounds - catchRounds,
                                    preset.modeA, preset.modeB, preset.stability, seed, blindMotionSeed_, noTarget, !quickMode);
        }
        blindTestFps_ = blind_.GetTestFps();
        blindRefFps_ = blind_.GetReferenceFps();
        blind_.SetAnonymousSession(blindAnonymousId_);
        blind_.ExpectObjectiveMetric(BlindIsActiveTask() || blindCameraMode_ == core::BlindCameraMode::HeadTrack);
        blind_.StartNextTrial();
        blindTickSec_ = nowSec;
        stimulusTimeSec_ = 0.0;
        StageBlindSegment(0);
        blindTarget_ = lockTarget_;
        blindTargetSpeedScale_ = targetSpeedScale_;
        blindFlickParams_ = SanitizeFlickParams(
            {state.flick.target, state.flick.durationSec, state.flick.accelWeight, state.flick.decelWeight});
        blindAspectPreset_ = core::GetAspectRatioDesc(state.projection.aspect).id;
        blindTargetFaction_ = state.projection.targetFaction;
        blind.result.reset();
        blind.regression.reset();
        try { BakeBlindLock(); }
        catch (const std::invalid_argument& ex) {
            blind_ = {};
            activePreset_.reset();
            blind.status = std::string("拟人跟枪计划初始化出错，请调整设置：") + ex.what();
            return;
        }
        blind.status = releasedHuman ? "已切出拟人跟枪演示，盲测进行中。" : "盲测进行中。";
        ClearVote(blind);
        lastBlindMeta_ = {};
        lastBlindMeta_.protocol = blind.protocol;
        lastBlindMeta_.seed = seed;
        lastBlindMeta_.activeContentSeed = lastBlindContentKey_;
        lastBlindMeta_.hitchSeed = blindHitchKey_;
        lastBlindMeta_.activeCohort = blindCohort_;
        const bool validMinimum = std::isfinite(blind.minimumEffect) && blind.minimumEffect > 0;
        lastBlindMeta_.minimumEffect = validMinimum ? blind.minimumEffect : core::DefaultStudyMinimum(blindCameraMode_);
        lastBlindMeta_.lockStyle = blindHuman_ ? core::LockStyle::HumanLockV1 : core::LockStyle::Perfect;
        lastBlindMeta_.lockVersion = blindHuman_ ? core::kHumanLockVersion : 0;
        lastBlindMeta_.motionSeed = blindMotionSeed_;
        lastBlindMeta_.displayHz = displayHz_;
        lastBlindMeta_.stimulusDurationSec = BlindSegmentDuration();
        lastBlindMeta_.presetName = compareFps ? "帧率对比" : preset.name;
        lastBlindMeta_.comparisonKind = blindComparisonKind_;
        lastBlindMeta_.testFps = blindTestFps_;
        lastBlindMeta_.referenceFps = blindRefFps_;
        if (compareFps) {
            lastBlindMeta_.testConditionLabel = FpsConditionLabel(blindTestFps_);
            lastBlindMeta_.referenceConditionLabel = FpsConditionLabel(blindRefFps_);
            lastBlindMeta_.sharedSyncMode = SyncModeToken(blindFpsSharedSync_);
            lastBlindMeta_.fluctuationMode = FluctuationModeToken(blindFpsFluctuation_);
        } else {
            lastBlindMeta_.testConditionLabel = SyncConditionLabel(preset.modeA);
            lastBlindMeta_.referenceConditionLabel = SyncConditionLabel(preset.modeB);
            lastBlindMeta_.useImportedWaveform = blind.useImportedWaveform && !blind.importedSourceName.empty();
            lastBlindMeta_.waveformSource = blind.importedSourceName;
            lastBlindMeta_.importedRawReplay = blind.importedRawReplay;
            lastBlindMeta_.importedAvgFps = blind.importedAvgFps;
        }
        blind.testConditionLabel.clear();
        blind.referenceConditionLabel.clear();
        lastBlindMeta_.useTargetLock = blindCameraMode_ == core::BlindCameraMode::TargetLock;
        lastBlindMeta_.targetLabel = core::GetMovingTargetDesc(blindTarget_).label;
        lastBlindMeta_.targetSpeedScale = blindTargetSpeedScale_;
        lastBlindMeta_.cameraMode = blindCameraMode_;
        lastBlindMeta_.flickTargetLabel = core::GetStaticTargetDesc(blindFlickParams_.target).label;
        lastBlindMeta_.flickDurationSec = blindFlickParams_.durationSec;
        lastBlindMeta_.flickAccelWeight = blindFlickParams_.accelWeight;
        lastBlindMeta_.flickDecelWeight = blindFlickParams_.decelWeight;
        lastBlindMeta_.cs2FovDeg = std::isfinite(state.projection.cs2FovDeg)
            ? core::Clamp(state.projection.cs2FovDeg, core::kCs2MinFovDeg, core::kCs2MaxFovDeg)
            : core::kCs2DefaultFovDeg;
        lastBlindMeta_.aspectRatio = core::GetAspectRatioDesc(blindAspectPreset_).cliName;
        lastBlindMeta_.targetFaction = core::GetTargetFactionDesc(blindTargetFaction_).cliName;
        lastSceneTimeSec_ = SceneTime(nowSec);
        SyncBlindState(blind);
        return;
    }

    if (actions.triggerFlick) {
        StartFlick(state, nowSec);
        return;
    }
    if (actions.stopFlick) {
        StopFlick(state);
    } else if (state.targetLock.enabled || state.score.freeAim || actions.playScore || actions.recordScore ||
               actions.stopScore || actions.selectScore || actions.loadScore) {
        CancelFlick(state);
    }

    if (state.targetLock.enabled != targetLockEnabled_) {
        SetTargetLockEnabled(state, state.targetLock.enabled, nowSec);
    } else if (targetLockEnabled_) {
        UpdateLockPlan(state.targetLock);
        if (!targetLockEnabled_) return;
        const auto lock = QueryDemoLock(DemoElapsed(nowSec));
        lastLockedYawDeg_ = lock.yawDeg;
        lastLockedPitchDeg_ = lock.pitchDeg;
        state.targetLock.liveTargetX = lock.target.head.x;
        state.targetLock.liveYawDeg = lock.yawDeg;
        state.targetLock.livePitchDeg = lock.pitchDeg;
    }

    if (targetLockEnabled_ && (actions.playScore || actions.recordScore)) {
        DisableTargetLockInternal(nowSec);
        state.targetLock.enabled = false;
    }
    ApplyScore(state, actions, nowSec);
    state.targetLock.enabled = targetLockEnabled_;
}

void MotionExperiment::ApplyScore(MotionState& console, const MotionActions& actions, double nowSec) {
    auto& state = console.score;
    if (state.mode != playbackMode_) {
        playbackMode_ = state.mode;
        scorePlayer_.SetPlaybackMode(playbackMode_);
    }
    if (state.downsampleHz != downsampleHz_) {
        downsampleHz_ = state.downsampleHz;
        scorePlayer_.SetVirtualDownsampleHz(static_cast<double>(downsampleHz_));
    }

    if (state.recording && (actions.stopScore || actions.selectScore || actions.loadScore || actions.saveScore ||
                            actions.recordScore)) {
        FinishRecording(state);
    } else if (actions.recordScore) {
        ResetScorePlayback();
        recording_.reset(); recordGeneration_ = 0;
        recordConfigHz_ = state.configuredHz;
        state.recording = true;
        state.freeAim = true;
        state.status = "高精度鼠标输入准备就绪，按 Esc 结束录制并保留草稿。";
    } else if (actions.stopScore) {
        if (boundPlaying_) state.freeAim = resumeFreeAim_;
        else freeCamera_ = {};
        ResetScorePlayback();
        state.status = "已停止回放。";
    }

    if (actions.selectScore) {
        state.builtin = std::clamp(state.builtin, 0, static_cast<int>(core::BuiltinScoreId::Score04_LoadSectorSweep));
        core::ScoreMetadata meta;
        meta.dpi = static_cast<uint32_t>(state.dpi);
        meta.sensitivity = state.sensitivity;
        SelectScore(core::GenerateBuiltinScore(static_cast<core::BuiltinScoreId>(state.builtin), meta));
        scoreSource_.clear(); DescribeScore(state);
        state.status = "已选择内置轨迹：" + selectedScore_.meta.name;
    }
    const auto path = (actions.loadScore || actions.saveScore) ?
        ResolveReportPath(reportRoot_,DecodeReportUtf8(state.path.data())) : std::nullopt;
    if (actions.loadScore) {
        core::ScoreDocument loaded;
        std::string error = "请填写有效路径。";
        if (!path || !core::LoadScoreDocument(NativeReportPath(*path),loaded,error)) {
            state.status = "轨迹载入出错：" + error;
        } else {
            ResetScorePlayback();
            if (loaded.version == 1) SelectScore(std::move(loaded.legacy));
            else bound_ = std::move(loaded);
            scoreSource_ = *path; DescribeScore(state);
            state.status = "已载入轨迹：" + (bound_ ? bound_->meta.name : selectedScore_.meta.name);
        }
    }
    if (actions.bindLegacy && !bound_ && !state.recording) {
        const auto& meta = selectedScore_.meta;
        constexpr std::string_view suffix = " · 视角已绑定";
        if (meta.name.size() > 4096 - suffix.size() || !std::isfinite(meta.sensitivity) || meta.sensitivity <= 0 ||
            !std::isfinite(meta.mYaw) || meta.mYaw <= 0 || !std::isfinite(meta.pollingHz) || meta.pollingHz < 0 ||
            !std::isfinite(meta.sensitivity * meta.mYaw * INT32_MAX * static_cast<double>(core::kMaxScoreRecords))) {
            state.status = "绑定失败：旧谱名称或鼠标参数有误。";
            return;
        }
        uint64_t prevTick = 0;
        uint8_t prevWasd = 0;
        size_t packetCount = 0;
        for (const auto& sample : selectedScore_.samples) {
            packetCount += sample.wasdMask == prevWasd ? 1u : 2u;
            if (sample.wasdMask > 15 || sample.timestampUs < prevTick || sample.timestampUs > INT64_MAX ||
                packetCount > core::kMaxScoreRecords) {
                state.status = "绑定失败：旧谱按键、时间或包数有误。";
                return;
            }
            prevTick = sample.timestampUs;
            prevWasd = sample.wasdMask;
        }
        if (selectedScore_.samples.size() >= core::kMaxScoreRecords) {
            state.status = "绑定失败：旧版轨迹帧数超过上限。";
            return;
        }
        core::ScoreDocument d;
        d.qpcHz = 1000000;
        d.meta.quality = core::Aggregated;
        d.meta.dpi = meta.dpi; d.meta.sensitivity = meta.sensitivity; d.meta.mYaw = d.meta.mPitch = meta.mYaw;
        d.meta.configuredHz = meta.pollingHz;
        d.meta.name = meta.name;
        d.meta.name += suffix;
        d.scene.track = core::LegacySine(lockTarget_, targetSpeedScale_, core::ToTimeNs(lastSceneTimeSec_));
        d.scene.targetId = static_cast<uint32_t>(lockTarget_);
        const auto initial = Camera(nowSec);
        d.scene.eyeX = initial.moveOffsetX; d.scene.eyeY = initial.eyeY; d.scene.eyeZ = initial.moveOffsetZ;
        d.scene.yaw0 = initial.yawDeg; d.scene.pitch0 = initial.pitchDeg;
        d.scene.faction = static_cast<uint32_t>(console.projection.targetFaction);
        d.scene.aspect = static_cast<uint32_t>(console.projection.aspect);
        d.scene.width = static_cast<uint32_t>(console.projection.viewportWidth);
        d.scene.height = static_cast<uint32_t>(console.projection.viewportHeight);
        d.scene.fov4x3 = console.projection.cs2FovDeg;
        d.plan.lighting = console.lighting;
        uint8_t held = 0;
        for (const auto& s : selectedScore_.samples) {
            const auto tick = static_cast<int64_t>(s.timestampUs);
            if (held != s.wasdMask) {
                held = s.wasdMask;
                d.packets.push_back({tick, d.packets.size(), 0, 0, 2, 0, held, core::PacketKind::Keyboard, core::Applied});
            }
            d.packets.push_back({tick, d.packets.size(), s.dx, s.dy, 1, 0, held, core::PacketKind::Mouse, core::Applied});
            d.cuts.push_back({tick, d.packets.size()-1, d.cuts.size(), core::TickToNs(tick,d.qpcHz)});
        }
        d.durationTicks = d.cuts.back().cutTick;
        ResetScorePlayback(); bound_ = std::move(d); DescribeScore(state);
        state.status = "已绑定到当前视角与移动靶，请另存为新版轨迹。";
    }
    if (actions.saveScore) {
        std::string error = "请填写有效路径。";
        if (!bound_) state.status = "请先绑定为新版轨迹，或开始高精度录制。";
        else if (path && SaveReportScore(*path,*bound_,scoreSource_,state.overwrite,error)) {
            state.status = "轨迹已保存。";
            state.draftDirty = false;
        }
        else state.status = "轨迹保存出错：" + error;
        state.overwrite = false;
    }
    if (actions.playScore && !state.recording) StartScore(state, nowSec);

    if (state.freeAim != freeAim_) {
        if (state.freeAim) ResetScorePlayback();
        lastLiveInputSec_.reset();
        freeAim_ = state.freeAim;
    }
}

void MotionExperiment::SelectScore(core::InputScoreData score) {
    bound_.reset();
    selectedScore_ = std::move(score);
    scorePlayer_.LoadScore(selectedScore_);
    ResetScorePlayback();
}

void MotionExperiment::StartScore(ScoreTabState& state, double nowSec) {
    ResetScorePlayback();
    if (bound_) {
        if (!core::CanReplay(*bound_)) { state.status = "当前文件仅含参数记录，请载入含完整轨迹的文件。"; return; }
        resumeFreeAim_ = freeAim_;
        boundReplay_.Reset(*bound_);
        boundSample_ = boundReplay_.AtCut(*bound_,0);
        if (!boundSample_.evaluable) { state.status = "请载入包含完整轨迹的文件再回放。"; return; }
        boundPlaying_ = true;
    } else {
        scorePlayer_.Trigger();
    }
    scoreTickSec_ = nowSec;
    freeAim_ = state.freeAim = false;
    lastLiveInputSec_.reset();
    state.status = "1 秒后开始回放。";
}

void MotionExperiment::ResetScorePlayback() {
    boundPlaying_ = boundPreview_ = false; boundEpoch_.reset();
    packetTick_.reset();
    scorePlayer_.StopAndReset();
    scoreCamera_ = {};
    nextScoreSample_ = 0;
}

void MotionExperiment::DescribeScore(ScoreTabState& state) {
    state.bound = bound_.has_value();
    state.canPlay = !bound_ || core::CanReplay(*bound_);
    if (!bound_) {
        state.scoreKind = "v1 旧版轨迹";
        state.rate = {};
        return;
    }
    state.scoreKind = state.canPlay ? "场景绑定轨迹" : "仅参数记录";
    if (bound_->meta.quality != core::PerPacket || bound_->meta.dropped) state.scoreKind += " · 常规精度";
    state.rate = core::EstimateRate(bound_->packets,bound_->qpcHz);
    state.rate.configuredHz = bound_->meta.configuredHz;
    state.rate.dropped = bound_->meta.dropped;
    if (bound_->meta.quality != core::PerPacket || bound_->meta.dropped) {
        state.rate.observedPacketHz = state.rate.activeReportHz = 0;
    }
}

void MotionExperiment::StopRecordingOnFocusLoss(ScoreTabState& state) {
    if (!state.recording) return;
    if (recording_) recording_->meta.quality |= core::FocusLost;
    FinishRecording(state);
}

void MotionExperiment::FinishRecording(ScoreTabState& state) {
    state.recording = false;
    if (!recording_) { state.status = "录制已取消，保留原轨迹。"; return; }
    ResetScorePlayback();
    auto& d = *recording_;
    d.durationTicks = d.cuts.back().cutTick;
    const auto count = d.packets.size();
    bound_ = std::move(d); recording_.reset();
    state.draftDirty = true;
    DescribeScore(state);
    bound_->meta.observedHz = state.rate.observedPacketHz;
    bound_->meta.activeHz = state.rate.activeReportHz;
    state.status = "录制完成，共记录 " + std::to_string(count) + " 条鼠标事件。";
}

void MotionExperiment::ReadPackets(MotionState& state, const core::PacketBatch& b, uint64_t hz, bool controlled) {
    auto& score = state.score;
    if (!hz) return;
    if (activePreset_ && PlaysBlind() && ShowsBlindCrosshair() && (!b.active || b.quality != core::PerPacket))
        blind_.NoteDeviceError();
    if (recording_ && (!controlled || !b.active || b.generation != recordGeneration_ || b.quality != core::PerPacket)) {
        recording_->meta.quality |= b.quality & ~core::PerPacket;
        if (b.generation != recordGeneration_) recording_->meta.quality |= core::FocusLost;
        recording_->meta.dropped = b.dropped - recordDropped_;
        // Retain already published packets (including a loss marker) up to this cut.
        if (!controlled || b.generation != recordGeneration_) FinishRecording(score);
    }
    if (score.recording && !recording_ && !controlled) {
        FinishRecording(score); return;
    }
    const bool recordCut = score.recording && recordGeneration_ && b.generation == recordGeneration_;
    if (recordCut && !recording_ && (!b.active || b.quality != core::PerPacket)) {
        FinishRecording(score); return;
    }
    if (!controlled || (!b.active && !recording_) || IsScorePlaying() || IsFlickActive()) {
        packetTick_.reset(); return;
    }
    if (activePreset_ && !AllowsBlindHeadTrackInput()) { packetTick_.reset(); return; }
    const bool blind = AllowsBlindHeadTrackInput();
    if (!blind && !freeAim_ && !targetLockEnabled_) { packetTick_.reset(); return; }
    auto& camera = blind ? headTrackCamera_ : freeCamera_;
    if (!packetTick_ || liveGeneration_ != b.generation) {
        liveGeneration_ = b.generation;
        packetPose_ = {camera.yawDeg,camera.pitchDeg,camera.moveOffsetX,camera.moveOffsetZ,b.initialWasd,b.initialButtons};
        if (targetLockEnabled_) packetPose_ = {lastLockedYawDeg_,lastLockedPitchDeg_,lockEyeX_,lockEyeZ_,b.initialWasd,b.initialButtons};
        packetTick_ = b.packets.empty() ? b.cut : b.packets.front().tick;
    }
    const auto toNs = [&](int64_t tick) { return core::TickToNs(tick,hz); };
    const int64_t origin = recording_ ? recording_->originQpc : 0;
    const auto interval = [&](int64_t from, int64_t to) {
        return core::Seconds(toNs(to-from));
    };
    for (auto p : b.packets) {
        if (p.tick < origin && recording_) { recording_->meta.quality |= core::ClockError; continue; }
        const bool applied = (p.flags & core::Applied) != 0;
        if (applied) {
            if (!blind && (!targetLockEnabled_ || lockPlan_.style == core::LockStyle::Perfect))
                core::IntegrateMovement(packetPose_,interval(*packetTick_,p.tick));
            if (targetLockEnabled_) packetPose_.yaw = lastLockedYawDeg_;
            const double sens = recording_ ? recording_->meta.sensitivity : score.sensitivity;
            core::ApplyPacket(packetPose_,p,sens,core::kCs2DefaultMYaw,core::kCs2DefaultMPitch);
            if (targetLockEnabled_) packetPose_.yaw = lastLockedYawDeg_;
            packetTick_ = p.tick;
            if (blind && blindPractice_ && PlaysBlindCoverPeek() && !blindFirstShot_ && (p.buttons & 1u) &&
                blindPlayStartCut_ && p.tick >= *blindPlayStartCut_ && p.tick <= b.cut) {
                // The batch belongs to the interval from the preceding cut to this one.
                // Score on the play segment's QPC timeline, independent of when Advance runs.
                const auto elapsed = toNs(p.tick - *blindPlayStartCut_);
                const auto duration = core::ToTimeNs(BlindSegmentDuration());
                if (elapsed <= duration) {
                    const auto t = std::clamp(elapsed, core::TimeNs{0}, duration);
                    const auto& plan = *blindPractice_;
                    const auto scene = core::SamplePractice(plan, t);
                    blindFirstShot_ = true;
                    const auto onset = plan.firstSilhouette.value_or(plan.track.duration);
                    blindFirstHit_ = t >= onset && t <= onset + core::kPeekFollowup &&
                        core::EvaluateShot(scene, core::AimFromAngles(plan.eye, packetPose_.yaw, packetPose_.pitch)) == core::ShotResult::Hit;
                }
            }
        }
        if (recording_ && recording_->packets.size() < core::kMaxScoreRecords) {
            p.tick -= origin; p.seq = recording_->packets.size();
            recording_->packets.push_back(p);
            if (applied && (p.buttons & 1u)) {
                const auto t = core::Evaluate(recordingTrack_,toNs(p.tick));
                const auto aim = core::EvaluateHeadTrackingSample(packetPose_.x,packetPose_.z,packetPose_.yaw,
                                                                  packetPose_.pitch,t.head,t.radius);
                recording_->hits.push_back({p.tick,p.seq,recording_->scene.targetId,aim.onHead ? 1u : 0u});
            }
        } else if (recording_) recording_->meta.quality |= core::Overflow;
    }
    auto atCut = packetPose_;
    if (!blind && (!targetLockEnabled_ || lockPlan_.style == core::LockStyle::Perfect))
        core::IntegrateMovement(atCut,interval(*packetTick_,b.cut));
    if (targetLockEnabled_) {
        if (lockPlan_.style == core::LockStyle::Perfect) {
            lockPlan_.params.eyeX = lockEyeX_ = atCut.x;
            lockPlan_.params.eyeZ = lockEyeZ_ = atCut.z;
        }
    } else {
        camera = {atCut.yaw,atCut.pitch,atCut.x,atCut.z};
    }
    if (blind) {
        headTrackOnHead_ = SampleBlindHeadTrack(lastSceneTimeSec_).onHead;
    } else if (recordCut && !recording_) {
        // Acknowledge the producer epoch at the first controlled cut. Initial state is
        // the state at this cut, not the state at the earlier UI button press.
        recording_.emplace(); auto& d = *recording_;
        d.originQpc = b.cut; d.qpcHz = hz; recordDropped_ = b.dropped;
        d.meta.dpi = static_cast<uint32_t>(score.dpi); d.meta.sensitivity = score.sensitivity;
        d.meta.configuredHz = recordConfigHz_; d.meta.name = "高精度鼠标录制";
        d.scene.track = core::LegacySine(lockTarget_,targetSpeedScale_,core::ToTimeNs(lastSceneTimeSec_));
        d.scene.targetId = static_cast<uint32_t>(lockTarget_);
        d.scene.faction = static_cast<uint32_t>(state.projection.targetFaction);
        d.scene.aspect = static_cast<uint32_t>(state.projection.aspect);
        d.scene.width = static_cast<uint32_t>(state.projection.viewportWidth);
        d.scene.height = static_cast<uint32_t>(state.projection.viewportHeight);
        d.scene.fov4x3 = state.projection.cs2FovDeg;
        d.scene.eyeX = atCut.x; d.scene.eyeZ = atCut.z; d.scene.yaw0 = atCut.yaw; d.scene.pitch0 = atCut.pitch;
        d.scene.flags = atCut.wasd | (static_cast<uint32_t>(atCut.buttons) << 4);
        d.plan.lighting = state.lighting;
        recordingTrack_ = core::Compile(d.scene.track,{},0);
        packetPose_ = atCut; packetTick_ = b.cut;
        score.status = "高精度鼠标录制中，按 Esc 停止。";
    } else if (recording_) {
        auto& d = *recording_;
        const int64_t tick = b.cut - d.originQpc;
        const auto elapsed = toNs(tick);
        if (d.cuts.size() < core::kMaxScoreRecords) {
            d.cuts.push_back({tick,d.packets.empty() ? core::kEmptySequence : d.packets.size()-1,d.cuts.size(),elapsed});
        } else d.meta.quality |= core::Overflow;
        targetAnimTimeSec_ = core::Seconds(d.scene.track.anim0) + d.scene.track.speed * core::Seconds(elapsed);
        if (!b.active || d.meta.quality != core::PerPacket) FinishRecording(score);
    }
}

void MotionExperiment::PreviewScore(ScoreTabState& state, core::ScoreDocument doc, core::TimeNs t) {
    if (doc.version == 1) SelectScore(std::move(doc.legacy));
    else bound_ = std::move(doc);
    DescribeScore(state);
    if (!bound_ && state.fixture) {
        state.status = "静态预览已就绪。";
        return;
    }
    StartScore(state,0.0);
    if (boundPlaying_) {
        boundPreview_ = true;
        boundSample_ = boundReplay_.At(*bound_,t,core::ReplayClock::OriginalCuts);
    }
    if (state.fixture) state.status = "静态预览已就绪。";
}

void MotionExperiment::ReadInput(ScoreTabState& state, double nowSec, const RawInputSnapshot& input,
                                 uint8_t wasd, bool allowMouse, bool triggerScore) {
    if (activePreset_ || IsFlickActive()) return;

    if (!state.recording && triggerScore && !IsScorePlaying()) {
        if (targetLockEnabled_) DisableTargetLockInternal(nowSec);
        flickPhase_ = FlickPhase::Idle;
        StartScore(state, nowSec);
    }

    if (targetLockEnabled_) {
        if (lastLiveInputSec_ && lockPlan_.style == core::LockStyle::Perfect) {
            MotionCamera cam{lastLockedYawDeg_, lastLockedPitchDeg_, lockEyeX_, lockEyeZ_};
            MoveCamera(cam, liveWasd_, nowSec - *lastLiveInputSec_, lastLockedYawDeg_);
            lockEyeX_ = cam.moveOffsetX;
            lockEyeZ_ = cam.moveOffsetZ;
            lockPlan_.params.eyeX = lockEyeX_;
            lockPlan_.params.eyeZ = lockEyeZ_;
        }
        lastLiveInputSec_ = nowSec;
        liveWasd_ = wasd;
        return;
    }

    if (!freeAim_) return;
    if (lastLiveInputSec_) MoveCamera(freeCamera_, liveWasd_, nowSec - *lastLiveInputSec_, freeCamera_.yawDeg);
    if (allowMouse) {
        const double sensitivity = state.sensitivity;
        const double scale = sensitivity * core::kCs2DefaultMYaw;
        ApplyLook(freeCamera_, freeCamera_.yawDeg + input.dx * scale, freeCamera_.pitchDeg - input.dy * scale);
    }
    lastLiveInputSec_ = nowSec;
    liveWasd_ = wasd;
}

void MotionExperiment::ReadBlindInput(const ScoreTabState& score, const RawInputSnapshot& input) {
    if (!AllowsBlindHeadTrackInput()) return;
    const double scale = score.sensitivity * core::kCs2DefaultMYaw;
    ApplyLook(headTrackCamera_, headTrackCamera_.yawDeg + input.dx * scale,
              headTrackCamera_.pitchDeg - input.dy * scale);
    headTrackOnHead_ = SampleBlindHeadTrack(lastSceneTimeSec_).onHead;
}

void MotionExperiment::SnapBlindHeadTrackCameraToTarget() {
    if (AllowsBlindHeadTrackInput()) AimBlindHeadTrackAtTarget(lastSceneTimeSec_);
}

void MotionExperiment::Advance(MotionState& state, double nowSec, std::optional<int64_t> cut) {
    lastNormalTimeSec_ = nowSec;
    lockTarget_ = ClampTargetId(state.targetLock.target);
    targetSpeedScale_ = ClampTargetSpeed(state.targetLock.speedScale);
    state.targetLock.target = lockTarget_;
    state.targetLock.speedScale = targetSpeedScale_;

    if (targetLockEnabled_ && !activePreset_ && state.targetLock.enabled) UpdateLockPlan(state.targetLock);
    if (!targetLockEnabled_ && state.targetLock.human && IsScorePlaying()) {
        state.targetLock.human = false;
        state.targetLock.status = "已切出拟人跟枪演示，进入轨迹回放。";
    }

    const auto playback = scorePlayer_.GetState();
    const bool playingScore = boundPlaying_ || playback == PlaybackState::Countdown || playback == PlaybackState::Playing;
    if (!activePreset_ && !playingScore && !deterministicSceneTime_) {
        if (lastTargetTickSec_) {
            const double dt = nowSec - *lastTargetTickSec_;
            if (std::isfinite(dt) && dt > 0.0) {
                if (targetLockEnabled_) demoElapsedSec_ += dt;
                else targetAnimTimeSec_ += dt * targetSpeedScale_;
            }
        }
        if (targetLockEnabled_) {
            if (lockPlan_.curve && DemoElapsed(nowSec) >= lockPlan_.curve->duration) {
                const double period = core::Seconds(lockPlan_.curve->duration);
                demoElapsedSec_ = std::fmod(demoElapsedSec_, period);
                // Rounding may reach duration half a nanosecond before the double clock does.
                if (DemoElapsed(nowSec) >= lockPlan_.curve->duration) demoElapsedSec_ = 0;
                state.targetLock.status = "拟人跟枪已从头循环，每轮 60 秒（固定眼位）。";
            }
            targetAnimTimeSec_ = SceneTime(nowSec);
        }
        lastTargetTickSec_ = nowSec;
    } else {
        lastTargetTickSec_.reset();
    }

    lastSceneTimeSec_ = SceneTime(nowSec);
    if (activePreset_) {
        AdvanceBlind(nowSec, cut);
    } else {
        AdvanceScore(state.score, nowSec);
        AdvanceFlick(state, nowSec);
    }
    lastSceneTimeSec_ = SceneTime(nowSec);

    if (targetLockEnabled_ && !activePreset_) {
        const auto lock = QueryDemoLock(DemoElapsed(nowSec));
        lastLockedYawDeg_ = lock.yawDeg;
        lastLockedPitchDeg_ = lock.pitchDeg;
        state.targetLock.liveTargetX = lock.target.head.x;
        state.targetLock.liveYawDeg = lock.yawDeg;
        state.targetLock.livePitchDeg = lock.pitchDeg;
    }
    state.targetLock.enabled = targetLockEnabled_;
    SyncBlindState(state.blind);
}

void MotionExperiment::AdvanceScore(ScoreTabState& state, double nowSec) {
    if (boundPlaying_) {
        if (boundPreview_ || nowSec - scoreTickSec_ < 1.) return;
        if (!boundEpoch_) {
            boundEpoch_ = nowSec;
            boundSample_ = boundReplay_.AtCut(*bound_,0);
            state.status = "正在同步回放，按 Esc 退出。";
            return;
        }
        const auto elapsed = core::ToTimeNs(nowSec - *boundEpoch_);
        boundSample_ = boundReplay_.At(*bound_,elapsed,state.originalCuts ? core::ReplayClock::OriginalCuts : core::ReplayClock::EventTime);
        const auto end = state.originalCuts ? bound_->cuts.back().sceneElapsedNs : core::TickToNs(bound_->durationTicks,bound_->qpcHz);
        state.status = elapsed >= end ? "回放完成，按 Esc 返回。" : "正在同步回放，按 Esc 退出。";
        return;
    }
    const PlaybackState before = scorePlayer_.GetState();
    if (before == PlaybackState::Idle || before == PlaybackState::Finished) return;
    const double fromSec = scorePlayer_.GetPlayTimeSec();
    scorePlayer_.Advance(nowSec - scoreTickSec_);
    scoreTickSec_ = nowSec;
    const PlaybackState after = scorePlayer_.GetState();
    if (after != PlaybackState::Countdown) {
        AdvanceScoreMovement(fromSec, scorePlayer_.GetPlayTimeSec());
        const auto pose = scorePlayer_.GetCurrentPose();
        ApplyLook(scoreCamera_, pose.yawDeg, -pose.pitchDeg);
    }
    if (after != before) {
        state.status = after == PlaybackState::Finished ? "回放完成。" : "正在回放。";
    }
}

void MotionExperiment::AdvanceScoreMovement(double fromSec, double toSec) {
    const auto& samples = selectedScore_.samples;
    uint8_t held = nextScoreSample_ == 0 ? static_cast<uint8_t>(core::WasdNone)
                                         : samples[nextScoreSample_ - 1].wasdMask;
    while (nextScoreSample_ < samples.size()) {
        const auto& sample = samples[nextScoreSample_];
        const double t = static_cast<double>(sample.timestampUs) / 1e6;
        if (t > toSec) break;
        ++nextScoreSample_;
        if (sample.wasdMask == held) continue;
        // Scores steer along corridor axes. Integrate exact held intervals even if a frame skips an edge.
        MoveCamera(scoreCamera_, held, t - fromSec, 0.0);
        fromSec = t;
        held = sample.wasdMask;
    }
    MoveCamera(scoreCamera_, held, toSec - fromSec, 0.0);
}

bool MotionExperiment::BlindIsActiveTask() const {
    return blindCameraMode_ == core::BlindCameraMode::CoverPeek || blindCameraMode_ == core::BlindCameraMode::ReactiveADAD;
}

void MotionExperiment::PrepareActiveSegment(unsigned segment) {
    blindPractice_.reset();
    const auto* t = blind_.GetCurrentTrial();
    if (!BlindIsActiveTask() || !t) return;
    // Two-sequence Latin assignment of family member to condition. Identical-condition controls
    // still use different members. The cohort is assigned by the study enrollment list.
    const auto member = t->assignment.kind == core::TrialKind::Comparison && segment < 2 ?
        static_cast<unsigned>(segment == 0 ? t->vrrIsA : !t->vrrIsA) ^ blindCohort_ : segment;
    const auto seed = core::ActiveSegmentSeed(t->pairSeed ^ lastBlindContentKey_, member);
    const auto stratum = core::SplitMix64(t->pairSeed ^ lastBlindContentKey_);
    const auto kind = blindCameraMode_ == core::BlindCameraMode::CoverPeek ? core::PathKind::CoverPeek : core::PathKind::ReactiveADAD;
    const auto depth = core::kPracticeDepths[stratum % core::kPracticeDepths.size()];
    const auto side = (stratum >> 63) ? 1 : -1;
    // Distinct deterministic family members, matched by depth and side; no exact-event replay.
    blindPractice_ = core::BuildPractice({kind, depth, side, false, false, 8}, seed);
    blindPractice_->catchTrial = t->assignment.kind == core::TrialKind::NoTarget;
}

void MotionExperiment::StageBlindSegment(unsigned segment) {
    const auto& t = *blind_.GetCurrentTrial();
    const auto sync = segment == 0 ? t.modeA : segment == 1 ? t.modeB : t.modeX;
    const bool test = t.isCatchTrial || segment == 0 ? t.vrrIsA : segment == 1 ? !t.vrrIsA : t.xMatchesA == t.vrrIsA;
    stagedStimulus_ = StagedStimulus{sync, test, ++stagedSerial_, segment};
    PrepareActiveSegment(segment);
}

std::optional<MotionExperiment::StagedStimulus> MotionExperiment::MaskedStimulus() const {
    return activePreset_ && IsMask(blind_.GetPhase()) ? stagedStimulus_ : std::nullopt;
}

std::optional<core::SceneSample> MotionExperiment::BlindSceneSample() const {
    if (!activePreset_ || !(PlaysBlind() || IsBlindCountdown())) return std::nullopt;
    if (blindPractice_) {
        auto sample = core::SamplePractice(*blindPractice_, core::ToTimeNs(stimulusTimeSec_));
        if (IsBlindCountdown()) sample.practiceTarget.enabled = false;
        return sample;
    }
    return std::nullopt;
}

uint64_t MotionExperiment::BlindHitchArmSeed() const {
    const auto* t = blind_.GetCurrentTrial();
    return t ? core::SplitMix64(blindHitchKey_ + static_cast<uint64_t>(t->trialIndex)) : 0;
}

uint64_t MotionExperiment::BlindHitchSeed() const {
    auto seed = BlindHitchArmSeed();
    if (BlindIsActiveTask() && stagedStimulus_) seed = core::ActiveSegmentSeed(seed, stagedStimulus_->segment);
    return seed;
}

core::SessionLog MotionExperiment::LockedBlindLog() const {
    if (!blind_.IsLocked()) return {};
    const char* endpoint = blindCameraMode_ == core::BlindCameraMode::CoverPeek ? "first_shot_hit_within_1500ms" :
        blindCameraMode_ == core::BlindCameraMode::HeadTrack || blindCameraMode_ == core::BlindCameraMode::ReactiveADAD ?
        "on_head_pct" : lastBlindMeta_.protocol == core::BlindProtocol::ABX ? "x_match_accuracy" : "test_preference";
    return {true, blind_.IsPractice(), "S-" + std::to_string(blindAnonymousId_), lastBlindMeta_, blind_.GetTrials(), endpoint};
}

double MotionExperiment::BlindSegmentDuration() const {
    // Constant within task across family members and catch; no timing side channel.
    if (BlindIsActiveTask()) return blindCameraMode_ == core::BlindCameraMode::CoverPeek ? 5.0 : 8.0;
    if (blindCameraMode_ == core::BlindCameraMode::SingleFlick) {
        return blindFlickParams_.preHoldSec + blindFlickParams_.durationSec + blindFlickParams_.postHoldSec;
    }
    return stimulusPlayer_.GetDurationSec();
}

void MotionExperiment::AimBlindHeadTrackAtTarget(double sceneTimeSec) {
    if (blindPractice_) {
        // Neutral pose in countdown, including no-target controls.
        headTrackCamera_ = {};
        headTrackOnHead_ = false;
        return;
    }
    const auto look = core::ComputeCameraLookAtTarget(0.0, 0.0, blindTarget_, sceneTimeSec);
    headTrackCamera_ = {look.yawDeg, look.pitchDeg, 0.0, 0.0};
    headTrackOnHead_ = SampleBlindHeadTrack(sceneTimeSec).onHead;
}

core::HeadTrackingSample MotionExperiment::SampleBlindHeadTrack(double sceneTimeSec) const {
    if (blindPractice_) {
        const auto scene = core::SamplePractice(*blindPractice_, core::ToTimeNs(stimulusTimeSec_));
        const auto& target = scene.practiceTarget;
        auto sample = core::EvaluateHeadTrackingSample(0, 0, headTrackCamera_.yawDeg, headTrackCamera_.pitchDeg, target.head, target.radius);
        sample.onHead = sample.onHead && target.enabled && (!scene.wall || core::SampleExposure(*scene.wall, target, blindPractice_->eye).center);
        return sample;
    }
    static const auto plan = core::MakeLegacyScene();
    const auto scene = core::SampleScene(plan, core::ToTimeNs(sceneTimeSec));
    const auto& target = scene.moving[static_cast<size_t>(blindTarget_)];
    auto sample = core::EvaluateHeadTrackingSample(0, 0, headTrackCamera_.yawDeg, headTrackCamera_.pitchDeg,
                                                   target.head, target.radius);
    sample.onHead = sample.onHead && target.exposed;
    return sample;
}

void MotionExperiment::ResetBlindHeadTrackSegment() {
    headTrackScore_ = 0.0;
    headTrackOnHeadSec_ = 0.0;
    headTrackTotalSec_ = 0.0;
    headTrackSumSqErr_ = 0.0;
    headTrackStreakSec_ = 0.0;
}

double MotionExperiment::BlindHeadTrackOnHeadPct() const {
    return headTrackTotalSec_ > 0.0 ? 100.0 * (headTrackOnHeadSec_ / headTrackTotalSec_) : 0.0;
}

double MotionExperiment::BlindHeadTrackRmsErrDeg() const {
    return headTrackTotalSec_ > 0.0 ? std::sqrt(headTrackSumSqErr_ / headTrackTotalSec_) : 0.0;
}

void MotionExperiment::AdvanceBlind(double nowSec, std::optional<int64_t> cut) {
    const BlindPhase before = blind_.GetPhase();

    const double dt = nowSec - blindTickSec_;
    if (!std::isfinite(dt) || dt <= 0.0) return;
    blindTickSec_ = nowSec;
    // Start the next phase on the current frame; discarded overrun cannot skip a mask/countdown.
    if (before == BlindPhase::AwaitResponse) { blind_.AdvancePhase(dt, BlindSegmentDuration()); return; }
    const double stepDt = std::min(dt, blind_.GetPhaseRemainingSec());
    const bool headTrack = blindCameraMode_ == core::BlindCameraMode::HeadTrack || blindCameraMode_ == core::BlindCameraMode::ReactiveADAD;
    if (IsPlay(before)) {
        // Conservative unexplained wall-clock gap, separate from intentional 50 ms injection.
        blind_.ObserveSegmentTiming(1000 * dt, 0);
        if (dt > 0.100) blind_.NoteLateFrame();
        stimulusTimeSec_ += stepDt;
        if (headTrack) {
            const auto sample = SampleBlindHeadTrack(stimulusTimeSec_ * blindTargetSpeedScale_);
            headTrackTotalSec_ += stepDt;
            headTrackSumSqErr_ += sample.angularErrorDeg * sample.angularErrorDeg * stepDt;
            headTrackOnHead_ = sample.onHead;
            if (sample.onHead) {
                headTrackOnHeadSec_ += stepDt;
                headTrackStreakSec_ += stepDt;
                const double mult = 1.0 + 0.5 * std::min(headTrackStreakSec_, 2.0) / 2.0;
                headTrackScore_ += 100.0 * mult * stepDt;
            } else {
                headTrackStreakSec_ = 0.0;
            }
        }
    }

    blind_.AdvancePhase(stepDt, BlindSegmentDuration());
    const BlindPhase after = blind_.GetPhase();
    if (after != before) {
        if (before == BlindPhase::Rest) blindRestEpoch_ = nowSec;
        if (headTrack && IsPlay(before)) {
            blind_.RecordSegmentTracking(before, headTrackScore_, BlindHeadTrackOnHeadPct(),
                                         BlindHeadTrackRmsErrDeg());
        }
        if (before == BlindPhase::PlayA || before == BlindPhase::PlayB || before == BlindPhase::PlayX) {
            if (blindCameraMode_ == core::BlindCameraMode::CoverPeek && blindPractice_) {
                const bool caught = blindPractice_->catchTrial;
                blind_.RecordSegmentMetric(before, (caught ? blindFirstShot_ : blindFirstHit_) ? 1.0 : 0.0);
            }
        }
        stimulusTimeSec_ = 0.0;
        blindPlayStartCut_ = IsPlay(after) ? cut : std::nullopt;
        if (after == BlindPhase::MaskA) StageBlindSegment(0);
        if (after == BlindPhase::MaskB) StageBlindSegment(1);
        if (after == BlindPhase::MaskX) StageBlindSegment(2);
        if (IsPlay(after)) {
            blindFirstShot_ = blindFirstHit_ = false;
            ++stimulusEpoch_;
            ResetBlindHeadTrackSegment();
            if (headTrack) headTrackOnHead_ = SampleBlindHeadTrack(SceneTime(nowSec)).onHead;
        }
    }
    if ((headTrack || BlindIsActiveTask()) && IsBlindCountdown()) {
        const double sceneTimeSec = SceneTime(nowSec);
        if (after != before) AimBlindHeadTrackAtTarget(sceneTimeSec);
        else headTrackOnHead_ = SampleBlindHeadTrack(sceneTimeSec).onHead;
    }
}

void MotionExperiment::SyncBlindState(BlindTabState& state) const {
    state.phase = blind_.GetPhase();
    state.completedRounds = state.phase == BlindPhase::Complete ? static_cast<int>(blind_.GetTrials().size())
                                                                 : std::max(0, blind_.GetCurrentTrialIndex());
    if (!AwaitsVote()) ClearVote(state);

    const auto publicView = BlindSubject();
    state.hud = {ShowsBlindHud(), IsBlindCountdown(), publicView.crosshair, publicView.segment, publicView.remaining};
}

bool MotionExperiment::SuppressesConsole() const {
    if (activePreset_) return !AwaitsVote();
    if (IsFlickActive() || (boundPlaying_ && !boundPreview_)) return true;
    const auto state = scorePlayer_.GetState();
    return state == PlaybackState::Countdown || state == PlaybackState::Playing;
}

bool MotionExperiment::IsScorePlaying() const {
    if (boundPlaying_) return true;
    const auto state = scorePlayer_.GetState();
    return state == PlaybackState::Countdown || state == PlaybackState::Playing;
}

bool MotionExperiment::MasksScene() const {
    return IsMask(blind_.GetPhase()) || blind_.GetPhase() == BlindPhase::Rest || AwaitsVote();
}

bool MotionExperiment::PlaysBlind() const {
    return IsPlay(blind_.GetPhase());
}

bool MotionExperiment::IsBlindCountdown() const {
    return core::BlindTestController::IsCountdownPhase(blind_.GetPhase());
}

bool MotionExperiment::ShowsBlindHud() const {
    return activePreset_ && (IsBlindCountdown() || blind_.GetPhase() == BlindPhase::Rest || (PlaysBlind() && ShowsBlindCrosshair()));
}

bool MotionExperiment::ShowsBlindCrosshair() const {
    return activePreset_ && (BlindIsActiveTask() || blindCameraMode_ == core::BlindCameraMode::HeadTrack) && (IsBlindCountdown() || PlaysBlind());
}

bool MotionExperiment::PlaysBlindCoverPeek() const {
    return activePreset_ && blindCameraMode_ == core::BlindCameraMode::CoverPeek && PlaysBlind();
}

bool MotionExperiment::AllowsBlindHeadTrackInput() const {
    return ShowsBlindCrosshair();
}

bool MotionExperiment::IsBlindHeadTrackOnHead() const {
    return ShowsBlindCrosshair() && headTrackOnHead_;
}

bool MotionExperiment::AwaitsVote() const {
    return blind_.GetPhase() == BlindPhase::AwaitResponse;
}

const core::ExperimentPreset* MotionExperiment::ActivePreset() const {
    return activePreset_ ? &presets_[*activePreset_] : nullptr;
}

core::BlindComparisonKind MotionExperiment::BlindComparisonKind() const {
    return blindComparisonKind_;
}

core::FluctuationMode MotionExperiment::BlindFpsFluctuationMode() const {
    return blindFpsFluctuation_;
}

std::optional<core::SyncMode> MotionExperiment::StimulusSync() const {
    if (!PlaysBlind() || !stagedStimulus_) return std::nullopt;
    return stagedStimulus_->sync;
}

std::optional<bool> MotionExperiment::StimulusUsesTestCondition() const {
    if (!PlaysBlind() || !stagedStimulus_) return std::nullopt;
    return stagedStimulus_->test;
}

std::optional<double> MotionExperiment::StimulusTargetFps() const {
    if (blindComparisonKind_ != core::BlindComparisonKind::FrameRate) return std::nullopt;
    const auto usesTest = StimulusUsesTestCondition();
    if (!usesTest.has_value()) return std::nullopt;
    return *usesTest ? blindTestFps_ : blindRefFps_;
}

MotionCamera MotionExperiment::Camera(double normalTimeSec, std::optional<core::LockedTarget>* locked,
                                                  std::optional<DemoLockProbe>* probe) const {
    if (activePreset_) {
        MotionCamera camera;
        if (PlaysBlind() || IsBlindCountdown()) {
            if (BlindIsActiveTask() || blindCameraMode_ == core::BlindCameraMode::HeadTrack) return headTrackCamera_;
            if (blindCameraMode_ == core::BlindCameraMode::TargetLock) {
                const auto lock = core::QueryLock(*blindLockPlan_, IsBlindCountdown() ? 0 : core::ToTimeNs(stimulusTimeSec_));
                if (locked) *locked = core::LockedTarget{blindTarget_, lock.target};
                camera.yawDeg = lock.yawDeg;
                camera.pitchDeg = lock.pitchDeg;
                return camera;
            }
            if (blindCameraMode_ == core::BlindCameraMode::SingleFlick) {
                if (IsBlindCountdown()) return camera;
                const double moveSec = stimulusTimeSec_ - blindFlickParams_.preHoldSec;
                if (moveSec <= 0.0) return camera;
                const auto sample = core::EvaluateFlickAtMoveTime(blindFlickParams_, moveSec);
                return {sample.yawDeg, sample.pitchDeg, 0.0, 0.0};
            }
            const auto pose = stimulusPlayer_.SampleAtTime(IsBlindCountdown() ? 0.0 : stimulusTimeSec_);
            ApplyLook(camera, pose.yawDeg, -pose.pitchDeg);
        }
        return camera;
    }
    if (flickPhase_ != FlickPhase::Idle) {
        return flickCamera_;
    }
    if (targetLockEnabled_) {
        const auto elapsed = DemoElapsed(normalTimeSec);
        const auto lock = QueryDemoLock(elapsed);
        if (probe && lockPlan_.curve) *probe = DemoLockProbe{elapsed, lock};
        if (locked) *locked = core::LockedTarget{lockTarget_, lock.target};
        MotionCamera camera;
        camera.yawDeg = lock.yawDeg;
        camera.pitchDeg = lock.pitchDeg;
        camera.moveOffsetX = lockEyeX_;
        camera.moveOffsetZ = lockEyeZ_;
        return camera;
    }
    if (boundPlaying_) {
        if (locked && !boundSample_.practice && bound_->scene.targetId < 3) *locked = core::LockedTarget{
            static_cast<core::MovingTargetId>(bound_->scene.targetId),boundSample_.target};
        const auto& c = boundSample_.camera;
        return {c.yaw,c.pitch,c.x,c.z,bound_->scene.eyeY};
    }
    return freeAim_ ? freeCamera_ : scoreCamera_;
}

double MotionExperiment::SceneTime(double normalTimeSec) const {
    if (activePreset_) {
        if (IsBlindCountdown()) return core::ComputeMovingTargetLeftmostTimeSec(blindTarget_);
        const bool scaled = blindCameraMode_ == core::BlindCameraMode::TargetLock ||
                            blindCameraMode_ == core::BlindCameraMode::HeadTrack;
        return stimulusTimeSec_ * (scaled ? blindTargetSpeedScale_ : 1.0);
    }
    if (boundPlaying_) return core::Seconds(bound_->scene.track.anim0) + bound_->scene.track.speed * core::Seconds(boundSample_.elapsed);
    const auto state = scorePlayer_.GetState();
    if (state == PlaybackState::Countdown || state == PlaybackState::Playing) {
        return scorePlayer_.GetPlayTimeSec();
    }
    if (targetLockEnabled_) {
        const auto& spec = lockPlan_.track.spec;
        return core::Seconds(spec.anim0) + spec.speed * core::Seconds(DemoElapsed(normalTimeSec));
    }
    if (deterministicSceneTime_) return normalTimeSec * targetSpeedScale_;
    return targetAnimTimeSec_;
}

uint64_t MotionExperiment::StimulusEpoch() const {
    return stimulusEpoch_;
}

} // namespace vrr::app
