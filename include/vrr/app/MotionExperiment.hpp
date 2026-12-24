#pragma once

#include "vrr/app/Win32Window.hpp"
#include "vrr/ui/DebugConsoleUI.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace vrr::app {

class MotionExperiment {
public:
    explicit MotionExperiment(double refreshHz);

    void Apply(ui::ConsoleState& state, const ui::ConsoleActions& actions, double nowSec);
    void Advance(ui::ConsoleState& state, double nowSec);
    void ReadInput(ui::ScoreTabState& state, double nowSec, const RawInputSnapshot& input,
                   uint8_t wasd, bool allowMouse, bool triggerScore);

    bool SuppressesConsole() const;
    bool MasksScene() const;
    bool PlaysBlind() const;
    bool AwaitsVote() const;
    const core::ExperimentPreset* ActivePreset() const;
    std::optional<core::SyncMode> StimulusSync() const;
    render::SceneCameraInput Camera() const;
    double SceneTime(double normalTimeSec) const;
    uint64_t StimulusEpoch() const;

private:
    void ApplyScore(ui::ScoreTabState& state, const ui::ConsoleActions& actions, double nowSec);
    void SelectScore(core::InputScoreData score);
    void StartScore(ui::ScoreTabState& state, double nowSec);
    void ResetScorePlayback();
    void FinishRecording(ui::ScoreTabState& state, double nowSec);
    void AdvanceScore(ui::ScoreTabState& state, double nowSec);
    void AdvanceScoreMovement(double fromSec, double toSec);
    void AdvanceBlind(double nowSec);
    void SyncBlindState(ui::BlindTabState& state) const;

    core::InputScoreData selectedScore_;
    core::InputScoreData recording_;
    core::ScorePlayer scorePlayer_;
    core::ScorePlayer stimulusPlayer_;
    core::BlindTestController blind_;
    std::vector<core::ExperimentPreset> presets_;
    std::optional<std::size_t> activePreset_;
    render::SceneCameraInput freeCamera_;
    render::SceneCameraInput scoreCamera_;
    std::optional<double> lastLiveInputSec_;
    double scoreTickSec_ = 0.0;
    double recordStartSec_ = 0.0;
    double blindTickSec_ = 0.0;
    double stimulusTimeSec_ = 0.0;
    uint64_t stimulusEpoch_ = 0;
    std::size_t nextScoreSample_ = 0;
    uint8_t liveWasd_ = core::WasdNone;
    core::PlaybackMode playbackMode_ = core::PlaybackMode::SmoothSpline;
    int downsampleHz_ = 0;
    bool freeAim_ = false;
};

} // namespace vrr::app
