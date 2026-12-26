#pragma once

#include "vrr/core/BlindTestController.hpp"
#include "vrr/core/InputScore.hpp"
#include "vrr/core/FluctuationModel.hpp"
#include "vrr/core/ScoreV2.hpp"
#include "vrr/core/TargetTracking.hpp"

#include <array>
#include <optional>
#include <string>

namespace vrr::app {

struct ScoreTabState {
    int builtin = 0;
    core::PlaybackMode mode = core::PlaybackMode::SmoothSpline;
    int downsampleHz = 0;
    bool freeAim = false;
    bool recording = false;
    int dpi = 1600;
    double sensitivity = 1.0;
    std::array<char, 1024> path = {"aim.vrrscore"};
    std::string resolvedPath, legacyPath, packetStatus, scoreKind;
    bool overwrite = false, bound = false, originalCuts = false, canPlay = true;
    int fixture = 0;
    bool draftDirty = false;
    double configuredHz = 0;
    core::RateEstimate rate;
    std::string status;
};

struct BlindHudState {
    bool active = false;
    bool isCountdown = false;
    bool isHeadTrack = false;
    int segmentIndex = -1;
    double remainingSec = 0.0;
    double trackScore = 0.0;
    double trackOnHeadPct = 0.0;
    double trackRmsErrDeg = 0.0;
    bool onHead = false;
    bool lastTrialHasTracking = false;
    double lastScoreA = 0.0;
    double lastScoreB = 0.0;
    double lastScoreX = 0.0;
    double lastOnHeadPctA = 0.0;
    double lastOnHeadPctB = 0.0;
    double lastOnHeadPctX = 0.0;
    bool lastHasX = false;
};

struct BlindTabState {
    core::BlindProtocol protocol = core::BlindProtocol::TwoAFC;
    int totalRounds = 24;
    int preset = 0;
    core::BlindPhase phase = core::BlindPhase::Idle;
    int completedRounds = 0;
    int choice = -1;
    int ratingA = 0;
    int ratingB = 0;
    std::optional<core::BlindAnalysisSummary> result;
    std::optional<core::LinearRegressionResult> regression;
    std::string status;
    bool useImportedWaveform = false;
    std::string importedSourceName;
    double importedAvgFps = 0.0;
    bool importedRawReplay = false;
    core::BlindCameraMode cameraMode = core::BlindCameraMode::ScoreSweep;
    core::BlindComparisonKind comparisonKind = core::BlindComparisonKind::SyncMode;
    double fpsTest = 360.0;
    double fpsRef = 240.0;
    core::SyncMode fpsSharedSync = core::SyncMode::VRR_VSyncOn;
    core::FluctuationMode fpsFluctuationMode = core::FluctuationMode::Async;
    std::string testConditionLabel;
    std::string referenceConditionLabel;
    BlindHudState hud;
};

struct DisplayProjectionState {
    double cs2FovDeg = core::kCs2DefaultFovDeg;
    core::AspectRatioPreset aspect = core::AspectRatioPreset::Ratio16_9;
    core::TargetFaction targetFaction = core::TargetFaction::CT;
    int viewportWidth = 1920;
    int viewportHeight = 1080;
};

struct FlickDemoState {
    core::MovingTargetId target = core::MovingTargetId::Near5m;
    double durationSec = 0.50;
    double accelWeight = 3.0;
    double decelWeight = 1.0;
    bool loop = false;
    bool running = false;
    std::string status;
};

struct TargetLockState {
    bool enabled = false;
    core::MovingTargetId target = core::MovingTargetId::Near5m;
    double speedScale = 1.0;
    double liveTargetX = 0.0;
    double liveYawDeg = 0.0;
    double livePitchDeg = 0.0;
    bool human = false;
    std::optional<uint64_t> motionSeed;
    std::string status;
};

struct MotionState {
    ScoreTabState score;
    BlindTabState blind;
    TargetLockState targetLock;
    DisplayProjectionState projection;
    FlickDemoState flick;
    core::ScoreLighting lighting = core::ScoreLighting::BrightNeutral;
};

struct MotionActions {
    bool selectScore = false, playScore = false, stopScore = false, recordScore = false;
    bool saveScore = false, loadScore = false, bindLegacy = false;
    bool startBlind = false, voteBlind = false, abortBlind = false;
    bool triggerFlick = false, stopFlick = false;
};

struct MotionCamera {
    double yawDeg = 0.0, pitchDeg = 0.0, moveOffsetX = 0.0, moveOffsetZ = 0.0;
    double eyeY = core::kCameraEyeY;
};

} // namespace vrr::app
