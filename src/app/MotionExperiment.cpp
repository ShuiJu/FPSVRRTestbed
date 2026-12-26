#include "vrr/app/MotionExperiment.hpp"

#include "vrr/core/TargetTracking.hpp"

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

int VisibleSegmentIndex(BlindPhase phase) {
    switch (phase) {
    case BlindPhase::CountdownA:
    case BlindPhase::PlayA: return 0;
    case BlindPhase::CountdownB:
    case BlindPhase::PlayB: return 1;
    case BlindPhase::CountdownX:
    case BlindPhase::PlayX: return 2;
    default: return -1;
    }
}

const char* SyncConditionLabel(core::SyncMode mode) {
    switch (mode) {
    case core::SyncMode::VRR_VSyncOn: return "VRR + VSync";
    case core::SyncMode::Fixed_VSyncOff_Tearing: return "固定刷新 / 允许撕裂";
    case core::SyncMode::Fixed_VSyncOn: return "固定刷新 + VSync";
    case core::SyncMode::Fixed_FastSync_Sim: return "固定刷新 / Fast Sync（模拟）";
    }
    return "未知同步模式";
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

uint64_t TimestampUs(double elapsedSec) {
    return static_cast<uint64_t>(std::llround(std::max(0.0, elapsedSec) * 1e6));
}

void ApplyLook(render::SceneCameraInput& camera, double yaw, double pitch) {
    camera.yawDeg = std::remainder(yaw, 360.0);
    camera.pitchDeg = std::clamp(pitch, -85.0, 85.0);
}

void MoveCamera(render::SceneCameraInput& camera, uint8_t wasd, double dtSec, double yawDeg) {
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

void ClearVote(ui::BlindTabState& state) {
    state.choice = -1;
    state.ratingA = 0;
    state.ratingB = 0;
}

bool SaveSelectedScore(const std::string& path, const core::InputScoreData& score) {
    try {
        std::error_code error;
        const auto parent = std::filesystem::path(std::u8string(path.begin(), path.end())).parent_path();
        if (!parent.empty()) std::filesystem::create_directories(parent, error);
        return !error && core::SaveVrrScore(path, score);
    } catch (const std::filesystem::filesystem_error&) {
        return false;
    }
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

void MotionExperiment::SetDeterministicSceneTime(bool enabled) {
    if (deterministicSceneTime_ == enabled) return;
    deterministicSceneTime_ = enabled;
    lastTargetTickSec_.reset();
}

void MotionExperiment::UpdateLockPlan(ui::TargetLockState& state, bool entering) {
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
            state.status = "HumanLockV1：固定眼位。60 秒结束时将从头循环。";
        } else {
            if (!entering && lockPlan_.curve) state.status = "已解除拟人锁，当前为完美锁定。";
            // Preserve the visible phase when switching speed or entering perfect lock.
            const auto epoch = deterministicSceneTime_ ? 0 : core::ToTimeNs(targetAnimTimeSec_);
            lockPlan_ = core::MakeLockPlan(core::LegacySine(lockTarget_, targetSpeedScale_, epoch), style, pair, 0, params);
        }
        demoElapsedSec_ = 0;
    } catch (const std::invalid_argument& ex) {
        state.human = false;
        state.enabled = false;
        targetLockEnabled_ = false;
        state.status = std::string("拟人锁计划不可用，已解除：") + ex.what();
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

void MotionExperiment::SetTargetLockEnabled(ui::ConsoleState& state, bool enabled, double nowSec) {
    if (enabled && !targetLockEnabled_) {
        if (state.score.recording) FinishRecording(state.score, nowSec);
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

void MotionExperiment::StartFlick(ui::ConsoleState& state, double nowSec) {
    if (state.score.recording) FinishRecording(state.score, nowSec);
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

void MotionExperiment::StopFlick(ui::ConsoleState& state) {
    const bool hadFlick = flickPhase_ != FlickPhase::Idle;
    CancelFlick(state);
    flickCamera_ = {};
    if (!targetLockEnabled_) {
        freeCamera_ = {};
        scoreCamera_ = {};
        state.flick.status = hadFlick ? "已停止并复位初始视角。" : "已复位至初始视角。";
    } else {
        state.flick.status = hadFlick ? "已停止一次定位。" : "当前处于移动靶视角锁定，未重置视角。";
    }
}

void MotionExperiment::CancelFlick(ui::ConsoleState& state) {
    if (flickPhase_ == FlickPhase::Idle) return;
    if (flickPhase_ == FlickPhase::Finished) freeCamera_ = scoreCamera_ = flickCamera_;
    flickPhase_ = FlickPhase::Idle;
    state.flick.running = false;
    state.flick.status.clear();
}

void MotionExperiment::AdvanceFlick(ui::ConsoleState& state, double nowSec) {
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

void MotionExperiment::Apply(ui::ConsoleState& state, const ui::ConsoleActions& actions, double nowSec) {
    lastNormalTimeSec_ = nowSec;
    auto& blind = state.blind;
    if (activePreset_) {
        if (actions.abortBlind) {
            blind_ = {};
            activePreset_.reset();
            blind.status = "盲测已中止，未生成结果。";
            ClearVote(blind);
        } else if (AwaitsVote() && actions.voteBlind &&
                   blind_.SubmitResponse(blind.choice, blind.ratingA, blind.ratingB)) {
            ClearVote(blind);
            if (blind_.StartNextTrial()) {
                try { BakeBlindLock(); }
                catch (const std::invalid_argument& ex) {
                    blind_ = {};
                    activePreset_.reset();
                    blind.status = std::string("拟人锁计划不可用，已中止盲测：") + ex.what();
                }
                blindTickSec_ = nowSec;
            } else {
                blind.result = blind_.Analyze();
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
        state.targetLock.status = "已解除拟人锁：当前任务不支持被动拟人刺激。";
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
                blind.status = "测试帧率与对照帧率需不同，请调整后再开始。";
                return;
            }
        }
        CancelFlick(state);
        if (targetLockEnabled_) SetTargetLockEnabled(state, false, nowSec);
        if (state.score.recording) FinishRecording(state.score, nowSec);
        ResetScorePlayback();
        lastLiveInputSec_.reset();
        lastTargetTickSec_.reset();
        blind.preset = std::clamp(blind.preset, 0, static_cast<int>(presets_.size()) - 1);
        blind.totalRounds = blind.totalRounds == 30 ? 30 : 24;
        activePreset_ = static_cast<std::size_t>(blind.preset);
        const auto& preset = *ActivePreset();
        const int catchRounds = static_cast<int>(std::lround(blind.totalRounds * core::BlindTestController::kCatchTrialRatio));
        const uint32_t seed = static_cast<uint32_t>(std::random_device{}());
        blindHuman_ = state.targetLock.human && blind.cameraMode == core::BlindCameraMode::TargetLock;
        if (blindHuman_) {
            if (state.targetLock.motionSeed) blindMotionSeed_ = *state.targetLock.motionSeed;
            else {
                std::random_device random;
                blindMotionSeed_ = (static_cast<uint64_t>(random()) << 32) | random();
            }
        } else blindMotionSeed_ = core::kDemoMotionSeed;
        blindComparisonKind_ = blind.comparisonKind;
        blindFpsSharedSync_ = blind.fpsSharedSync;
        blindFpsFluctuation_ = blind.fpsFluctuationMode;
        if (compareFps) {
            blind_.ConfigureFrameRateSession(blind.protocol, blind.totalRounds - catchRounds,
                                             blindFpsSharedSync_, blind.fpsTest, blind.fpsRef,
                                             core::StabilityPreset::TightJitter, seed, blindMotionSeed_);
        } else {
            blind_.ConfigureSession(blind.protocol, blind.totalRounds - catchRounds,
                                    preset.modeA, preset.modeB, preset.stability, seed, blindMotionSeed_);
        }
        blindTestFps_ = blind_.GetTestFps();
        blindRefFps_ = blind_.GetReferenceFps();
        blind_.StartNextTrial();
        blindTickSec_ = nowSec;
        stimulusTimeSec_ = 0.0;
        blindCameraMode_ = blind.cameraMode;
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
            blind.status = std::string("拟人锁计划不可用，无法开始：") + ex.what();
            return;
        }
        blind.status = releasedHuman ? "已解除拟人锁：此任务不兼容。盲测进行中。" : "盲测进行中。";
        ClearVote(blind);
        lastBlindMeta_ = {};
        lastBlindMeta_.protocol = blind.protocol;
        lastBlindMeta_.seed = seed;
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
        blind.testConditionLabel = lastBlindMeta_.testConditionLabel;
        blind.referenceConditionLabel = lastBlindMeta_.referenceConditionLabel;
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
    ApplyScore(state.score, actions, nowSec);
    state.targetLock.enabled = targetLockEnabled_;
}

void MotionExperiment::ApplyScore(ui::ScoreTabState& state, const ui::ConsoleActions& actions, double nowSec) {
    if (state.mode != playbackMode_) {
        playbackMode_ = state.mode;
        scorePlayer_.SetPlaybackMode(playbackMode_);
    }
    if (state.downsampleHz != downsampleHz_) {
        downsampleHz_ = state.downsampleHz;
        scorePlayer_.SetVirtualDownsampleHz(static_cast<double>(downsampleHz_));
    }

    if (actions.stopScore || actions.selectScore || actions.loadScore || actions.saveScore || actions.recordScore) {
        if (state.recording) {
            FinishRecording(state, nowSec);
        } else if (actions.recordScore) {
            ResetScorePlayback();
            recording_.meta = {static_cast<uint32_t>(state.dpi), state.sensitivity,
                               core::kCs2DefaultMYaw, 0.0, "录制动作"};
            // Buffered aggregates have a QPC sample time, not individual device poll times.
            recording_.samples = {core::InputSample{}};
            recordStartSec_ = nowSec;
            state.recording = true;
            state.freeAim = true;
            state.status = "正在录制汇总后的相对鼠标计数和 WASD。";
        } else if (actions.stopScore) {
            ResetScorePlayback();
            freeCamera_ = {};
            state.status = "已停止并重置回放。";
        }
    }

    if (actions.selectScore) {
        state.builtin = std::clamp(state.builtin, 0, static_cast<int>(core::BuiltinScoreId::Score04_LoadSectorSweep));
        core::ScoreMetadata meta;
        meta.dpi = static_cast<uint32_t>(state.dpi);
        meta.sensitivity = state.sensitivity;
        SelectScore(core::GenerateBuiltinScore(static_cast<core::BuiltinScoreId>(state.builtin), meta));
        state.status = "已选择内置乐谱：" + selectedScore_.meta.name;
    }
    if (actions.loadScore) {
        core::InputScoreData loaded;
        std::string error;
        if (!core::LoadVrrScore(state.path.data(), loaded, &error)) {
            state.status = "乐谱载入失败：" + error;
        } else if (loaded.samples.empty() || !std::isfinite(loaded.meta.sensitivity * loaded.meta.mYaw) ||
                   loaded.meta.sensitivity <= 0.0 || loaded.meta.mYaw <= 0.0) {
            state.status = "乐谱缺少有效的输入样本或鼠标设置。";
        } else {
            SelectScore(std::move(loaded));
            state.status = "已载入乐谱：" + selectedScore_.meta.name;
        }
    }
    if (actions.saveScore) {
        state.status = SaveSelectedScore(state.path.data(), selectedScore_)
            ? "乐谱已保存。" : "乐谱保存失败，请检查路径与写入权限。";
    }
    if (actions.playScore && !state.recording) StartScore(state, nowSec);

    if (state.freeAim != freeAim_) {
        if (state.freeAim) ResetScorePlayback();
        lastLiveInputSec_.reset();
        freeAim_ = state.freeAim;
    }
}

void MotionExperiment::SelectScore(core::InputScoreData score) {
    selectedScore_ = std::move(score);
    scorePlayer_.LoadScore(selectedScore_);
    ResetScorePlayback();
}

void MotionExperiment::StartScore(ui::ScoreTabState& state, double nowSec) {
    ResetScorePlayback();
    scorePlayer_.Trigger();
    scoreTickSec_ = nowSec;
    freeAim_ = state.freeAim = false;
    lastLiveInputSec_.reset();
    state.status = "1 秒后开始回放。";
}

void MotionExperiment::ResetScorePlayback() {
    scorePlayer_.StopAndReset();
    scoreCamera_ = {};
    nextScoreSample_ = 0;
}

void MotionExperiment::FinishRecording(ui::ScoreTabState& state, double nowSec) {
    state.recording = false;
    const uint64_t endUs = TimestampUs(nowSec - recordStartSec_);
    if (endUs > recording_.samples.back().timestampUs) {
        recording_.samples.push_back({endUs, 0, 0, core::WasdNone});
    }
    if (recording_.samples.size() < 2) {
        state.status = "未录到新的输入采样。";
        return;
    }
    const auto sampleCount = recording_.samples.size();
    SelectScore(std::move(recording_));
    state.status = "录制结束：" + std::to_string(sampleCount) + " 个时间点，已选为回放乐谱。";
}

void MotionExperiment::ReadInput(ui::ScoreTabState& state, double nowSec, const RawInputSnapshot& input,
                                 uint8_t wasd, bool allowMouse, bool triggerScore) {
    if (activePreset_ || IsFlickActive()) return;

    if (state.recording) {
        auto& last = recording_.samples.back();
        if (nowSec == recordStartSec_) {
            last.wasdMask = wasd;
        } else {
            const uint64_t time = std::max(last.timestampUs + 1, TimestampUs(nowSec - recordStartSec_));
            recording_.samples.push_back({time, allowMouse ? input.dx : 0, allowMouse ? input.dy : 0, wasd});
        }
    } else if (triggerScore && scorePlayer_.GetState() != PlaybackState::Countdown &&
               scorePlayer_.GetState() != PlaybackState::Playing) {
        if (targetLockEnabled_) DisableTargetLockInternal(nowSec);
        flickPhase_ = FlickPhase::Idle;
        StartScore(state, nowSec);
    }

    if (targetLockEnabled_) {
        if (lastLiveInputSec_ && lockPlan_.style == core::LockStyle::Perfect) {
            render::SceneCameraInput cam{lastLockedYawDeg_, lastLockedPitchDeg_, lockEyeX_, lockEyeZ_};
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
        const double sensitivity = state.recording ? recording_.meta.sensitivity : state.sensitivity;
        const double scale = sensitivity * core::kCs2DefaultMYaw;
        ApplyLook(freeCamera_, freeCamera_.yawDeg + input.dx * scale, freeCamera_.pitchDeg - input.dy * scale);
    }
    lastLiveInputSec_ = nowSec;
    liveWasd_ = wasd;
}

void MotionExperiment::ReadBlindInput(const ui::ScoreTabState& score, const RawInputSnapshot& input) {
    if (!AllowsBlindHeadTrackInput()) return;
    const double scale = score.sensitivity * core::kCs2DefaultMYaw;
    ApplyLook(headTrackCamera_, headTrackCamera_.yawDeg + input.dx * scale,
              headTrackCamera_.pitchDeg - input.dy * scale);
    headTrackOnHead_ = SampleBlindHeadTrack(lastSceneTimeSec_).onHead;
}

void MotionExperiment::SnapBlindHeadTrackCameraToTarget() {
    if (AllowsBlindHeadTrackInput()) AimBlindHeadTrackAtTarget(lastSceneTimeSec_);
}

void MotionExperiment::Advance(ui::ConsoleState& state, double nowSec) {
    lastNormalTimeSec_ = nowSec;
    lockTarget_ = ClampTargetId(state.targetLock.target);
    targetSpeedScale_ = ClampTargetSpeed(state.targetLock.speedScale);
    state.targetLock.target = lockTarget_;
    state.targetLock.speedScale = targetSpeedScale_;

    if (targetLockEnabled_ && !activePreset_ && state.targetLock.enabled) UpdateLockPlan(state.targetLock);
    if (!targetLockEnabled_ && state.targetLock.human && IsScorePlaying()) {
        state.targetLock.human = false;
        state.targetLock.status = "已解除拟人锁：乐谱回放不支持被动拟人刺激。";
    }

    const auto playback = scorePlayer_.GetState();
    const bool playingScore = playback == PlaybackState::Countdown || playback == PlaybackState::Playing;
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
                state.targetLock.status = "拟人锁已从头循环；每轮 60 秒（固定眼位）。";
            }
            targetAnimTimeSec_ = SceneTime(nowSec);
        }
        lastTargetTickSec_ = nowSec;
    } else {
        lastTargetTickSec_.reset();
    }

    lastSceneTimeSec_ = SceneTime(nowSec);
    if (activePreset_) {
        AdvanceBlind(nowSec);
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

void MotionExperiment::AdvanceScore(ui::ScoreTabState& state, double nowSec) {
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

double MotionExperiment::BlindSegmentDuration() const {
    if (blindCameraMode_ == core::BlindCameraMode::SingleFlick) {
        return blindFlickParams_.preHoldSec + blindFlickParams_.durationSec + blindFlickParams_.postHoldSec;
    }
    return stimulusPlayer_.GetDurationSec();
}

void MotionExperiment::AimBlindHeadTrackAtTarget(double sceneTimeSec) {
    const auto look = core::ComputeCameraLookAtTarget(0.0, 0.0, blindTarget_, sceneTimeSec);
    headTrackCamera_ = {look.yawDeg, look.pitchDeg, 0.0, 0.0};
    headTrackOnHead_ = SampleBlindHeadTrack(sceneTimeSec).onHead;
}

core::HeadTrackingSample MotionExperiment::SampleBlindHeadTrack(double sceneTimeSec) const {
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

void MotionExperiment::AdvanceBlind(double nowSec) {
    const BlindPhase before = blind_.GetPhase();
    if (before == BlindPhase::AwaitResponse) return;
    const double dt = nowSec - blindTickSec_;
    if (!std::isfinite(dt) || dt <= 0.0) return;
    blindTickSec_ = nowSec;
    // Start the next phase on the current frame; discarded overrun cannot skip a mask/countdown.
    const double stepDt = std::min(dt, blind_.GetPhaseRemainingSec());
    const bool headTrack = blindCameraMode_ == core::BlindCameraMode::HeadTrack;
    if (IsPlay(before)) {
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
        if (headTrack && IsPlay(before)) {
            blind_.RecordSegmentTracking(before, headTrackScore_, BlindHeadTrackOnHeadPct(),
                                         BlindHeadTrackRmsErrDeg());
        }
        stimulusTimeSec_ = 0.0;
        if (IsPlay(after)) {
            ++stimulusEpoch_;
            ResetBlindHeadTrackSegment();
            if (headTrack) headTrackOnHead_ = SampleBlindHeadTrack(SceneTime(nowSec)).onHead;
        }
    }
    if (headTrack && IsBlindCountdown()) {
        const double sceneTimeSec = SceneTime(nowSec);
        if (after != before) AimBlindHeadTrackAtTarget(sceneTimeSec);
        else headTrackOnHead_ = SampleBlindHeadTrack(sceneTimeSec).onHead;
    }
}

void MotionExperiment::SyncBlindState(ui::BlindTabState& state) const {
    state.phase = blind_.GetPhase();
    state.completedRounds = state.phase == BlindPhase::Complete ? static_cast<int>(blind_.GetTrials().size())
                                                                 : std::max(0, blind_.GetCurrentTrialIndex());
    if (!AwaitsVote()) ClearVote(state);

    auto& hud = state.hud;
    hud = {};
    hud.active = ShowsBlindHud();
    hud.isCountdown = IsBlindCountdown();
    hud.isHeadTrack = ShowsBlindCrosshair();
    if (hud.active) {
        hud.segmentIndex = VisibleSegmentIndex(state.phase);
        hud.remainingSec = blind_.GetPhaseRemainingSec();
        hud.onHead = IsBlindHeadTrackOnHead();
        if (hud.isHeadTrack && PlaysBlind()) {
            hud.trackScore = headTrackScore_;
            hud.trackOnHeadPct = BlindHeadTrackOnHeadPct();
            hud.trackRmsErrDeg = BlindHeadTrackRmsErrDeg();
        }
    }
    if (AwaitsVote()) {
        const auto* trial = blind_.GetCurrentTrial();
        if (trial && trial->hasTrackingA && trial->hasTrackingB) {
            hud.lastTrialHasTracking = true;
            hud.lastScoreA = trial->trackScoreA;
            hud.lastScoreB = trial->trackScoreB;
            hud.lastScoreX = trial->trackScoreX;
            hud.lastOnHeadPctA = trial->trackOnHeadPctA;
            hud.lastOnHeadPctB = trial->trackOnHeadPctB;
            hud.lastOnHeadPctX = trial->trackOnHeadPctX;
            hud.lastHasX = trial->hasTrackingX;
        }
    }
}

bool MotionExperiment::SuppressesConsole() const {
    if (activePreset_) return !AwaitsVote();
    if (IsFlickActive()) return true;
    const auto state = scorePlayer_.GetState();
    return state == PlaybackState::Countdown || state == PlaybackState::Playing;
}

bool MotionExperiment::IsScorePlaying() const {
    const auto state = scorePlayer_.GetState();
    return state == PlaybackState::Countdown || state == PlaybackState::Playing;
}

bool MotionExperiment::MasksScene() const {
    return IsMask(blind_.GetPhase()) || AwaitsVote();
}

bool MotionExperiment::PlaysBlind() const {
    return IsPlay(blind_.GetPhase());
}

bool MotionExperiment::IsBlindCountdown() const {
    return core::BlindTestController::IsCountdownPhase(blind_.GetPhase());
}

bool MotionExperiment::ShowsBlindHud() const {
    return activePreset_ && (IsBlindCountdown() || (PlaysBlind() && blindCameraMode_ == core::BlindCameraMode::HeadTrack));
}

bool MotionExperiment::ShowsBlindCrosshair() const {
    return activePreset_ && blindCameraMode_ == core::BlindCameraMode::HeadTrack && (IsBlindCountdown() || PlaysBlind());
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
    if (!PlaysBlind()) return std::nullopt;
    const auto& trial = *blind_.GetCurrentTrial();
    switch (blind_.GetPhase()) {
    case BlindPhase::PlayA: return trial.modeA;
    case BlindPhase::PlayB: return trial.modeB;
    default: return trial.modeX;
    }
}

std::optional<bool> MotionExperiment::StimulusUsesTestCondition() const {
    if (!PlaysBlind()) return std::nullopt;
    const auto& trial = *blind_.GetCurrentTrial();
    if (trial.isCatchTrial) return true;
    switch (blind_.GetPhase()) {
    case BlindPhase::PlayA: return trial.vrrIsA;
    case BlindPhase::PlayB: return !trial.vrrIsA;
    default: return trial.xMatchesA == trial.vrrIsA;
    }
}

std::optional<double> MotionExperiment::StimulusTargetFps() const {
    if (blindComparisonKind_ != core::BlindComparisonKind::FrameRate) return std::nullopt;
    const auto usesTest = StimulusUsesTestCondition();
    if (!usesTest.has_value()) return std::nullopt;
    return *usesTest ? blindTestFps_ : blindRefFps_;
}

render::SceneCameraInput MotionExperiment::Camera(double normalTimeSec, std::optional<core::LockedTarget>* locked,
                                                  std::optional<DemoLockProbe>* probe) const {
    if (activePreset_) {
        render::SceneCameraInput camera;
        if (PlaysBlind() || IsBlindCountdown()) {
            if (blindCameraMode_ == core::BlindCameraMode::HeadTrack) return headTrackCamera_;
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
        render::SceneCameraInput camera;
        camera.yawDeg = lock.yawDeg;
        camera.pitchDeg = lock.pitchDeg;
        camera.moveOffsetX = lockEyeX_;
        camera.moveOffsetZ = lockEyeZ_;
        return camera;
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
