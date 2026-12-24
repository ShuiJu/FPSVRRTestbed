#include "vrr/app/MotionExperiment.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <random>
#include <string>
#include <utility>

namespace vrr::app {
namespace {

using core::BlindPhase;
using core::PlaybackState;

bool IsMask(BlindPhase phase) {
    return phase == BlindPhase::MaskA || phase == BlindPhase::MaskB || phase == BlindPhase::MaskX;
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

} // namespace

MotionExperiment::MotionExperiment(double refreshHz)
    : presets_(core::CreateExperimentPresetsForDisplay(refreshHz)) {
    SelectScore(core::GenerateBuiltinScore(core::BuiltinScoreId::Score01_SteadyTrack));
    auto stimulus = core::GenerateBuiltinScore(core::BuiltinScoreId::Score04_LoadSectorSweep);
    // Keep the corridor targets in view throughout the sweep. The blind player has its own
    // immutable score and always uses the un-downsampled smooth representation.
    stimulus.meta.mYaw *= 0.35;
    stimulusPlayer_.LoadScore(stimulus);
}

void MotionExperiment::Apply(ui::ConsoleState& state, const ui::ConsoleActions& actions, double nowSec) {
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

    if (actions.startBlind) {
        if (state.score.recording) FinishRecording(state.score, nowSec);
        ResetScorePlayback();
        lastLiveInputSec_.reset();
        blind.preset = std::clamp(blind.preset, 0, static_cast<int>(presets_.size()) - 1);
        blind.totalRounds = blind.totalRounds == 30 ? 30 : 24;
        activePreset_ = static_cast<std::size_t>(blind.preset);
        const auto& preset = *ActivePreset();
        const int catchRounds = static_cast<int>(std::lround(blind.totalRounds * core::BlindTestController::kCatchTrialRatio));
        blind_.ConfigureSession(blind.protocol, blind.totalRounds - catchRounds,
                                preset.modeA, preset.modeB, preset.stability,
                                static_cast<uint32_t>(std::random_device{}()));
        blind_.StartNextTrial();
        blindTickSec_ = nowSec;
        stimulusTimeSec_ = 0.0;
        blind.result.reset();
        blind.regression.reset();
        blind.status = "盲测进行中。";
        ClearVote(blind);
        SyncBlindState(blind);
        return;
    }

    ApplyScore(state.score, actions, nowSec);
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
    if (activePreset_) return;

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
        StartScore(state, nowSec);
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

void MotionExperiment::Advance(ui::ConsoleState& state, double nowSec) {
    if (activePreset_) AdvanceBlind(nowSec);
    else AdvanceScore(state.score, nowSec);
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

void MotionExperiment::AdvanceBlind(double nowSec) {
    const BlindPhase before = blind_.GetPhase();
    if (before == BlindPhase::AwaitResponse) return;
    const double dt = nowSec - blindTickSec_;
    if (dt <= 0.0) return;
    blindTickSec_ = nowSec;
    // The controller can consume multiple phases in one call. Cap this update at the
    // boundary and start the next phase on the current frame, so no mask can be skipped.
    blind_.AdvancePhase(std::min(dt, blind_.GetPhaseRemainingSec()), stimulusPlayer_.GetDurationSec());
    if (blind_.GetPhase() != before) {
        stimulusTimeSec_ = 0.0;
        if (PlaysBlind()) ++stimulusEpoch_;
    } else if (PlaysBlind()) {
        stimulusTimeSec_ += dt;
    }
}

void MotionExperiment::SyncBlindState(ui::BlindTabState& state) const {
    state.phase = blind_.GetPhase();
    state.completedRounds = state.phase == BlindPhase::Complete ? static_cast<int>(blind_.GetTrials().size())
                                                                 : std::max(0, blind_.GetCurrentTrialIndex());
    if (!AwaitsVote()) ClearVote(state);
}

bool MotionExperiment::SuppressesConsole() const {
    if (activePreset_) return !AwaitsVote();
    const auto state = scorePlayer_.GetState();
    return state == PlaybackState::Countdown || state == PlaybackState::Playing;
}

bool MotionExperiment::MasksScene() const {
    return IsMask(blind_.GetPhase()) || AwaitsVote();
}

bool MotionExperiment::PlaysBlind() const {
    const BlindPhase phase = blind_.GetPhase();
    return phase == BlindPhase::PlayA || phase == BlindPhase::PlayB || phase == BlindPhase::PlayX;
}

bool MotionExperiment::AwaitsVote() const {
    return blind_.GetPhase() == BlindPhase::AwaitResponse;
}

const core::ExperimentPreset* MotionExperiment::ActivePreset() const {
    return activePreset_ ? &presets_[*activePreset_] : nullptr;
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

render::SceneCameraInput MotionExperiment::Camera() const {
    if (activePreset_) {
        render::SceneCameraInput camera;
        if (PlaysBlind()) {
            const auto pose = stimulusPlayer_.SampleAtTime(stimulusTimeSec_);
            ApplyLook(camera, pose.yawDeg, -pose.pitchDeg);
        }
        return camera;
    }
    return freeAim_ ? freeCamera_ : scoreCamera_;
}

double MotionExperiment::SceneTime(double normalTimeSec) const {
    if (activePreset_) return stimulusTimeSec_;
    const auto state = scorePlayer_.GetState();
    if (state == PlaybackState::Countdown || state == PlaybackState::Playing) {
        return scorePlayer_.GetPlayTimeSec();
    }
    return normalTimeSec;
}

uint64_t MotionExperiment::StimulusEpoch() const {
    return stimulusEpoch_;
}

} // namespace vrr::app
