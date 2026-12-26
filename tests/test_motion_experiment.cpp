#include "TestHarness.hpp"
#include "vrr/app/MotionExperiment.hpp"
#include "vrr/core/TargetTracking.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string_view>
#include <system_error>

namespace {
using namespace vrr::app;
using namespace vrr::core;
using namespace vrr::ui;

void ExerciseSession(BlindProtocol protocol, int rounds, int catches) {
    MotionExperiment experiment(540.0);
    ConsoleState state;
    state.blind.protocol = protocol;
    state.blind.totalRounds = rounds;
    ConsoleActions actions;
    actions.startBlind = true;
    double now = 0.0;
    experiment.Apply(state, actions, now);
    const auto phase = [&](BlindPhase expected, double step) {
        now += step;
        experiment.Advance(state, now);
        VRR_CHECK(state.blind.phase == expected);
        VRR_CHECK(!state.blind.result.has_value());
    };
    for (int round = 0; round < rounds; ++round) {
        phase(BlindPhase::MaskA, 2.49);
        VRR_CHECK(experiment.MasksScene() && experiment.SuppressesConsole() && !experiment.StimulusSync());
        phase(BlindPhase::PlayA, 0.02);
        const auto firstEpoch = experiment.StimulusEpoch();
        VRR_CHECK(!experiment.MasksScene() && experiment.SuppressesConsole() && experiment.StimulusSync());
        VRR_CHECK_NEAR(experiment.SceneTime(now), 0.0, 1e-12);
        const auto cameraA = experiment.Camera();
        phase(BlindPhase::MaskB, 100.0); // a stalled frame must not skip the next mask
        phase(BlindPhase::MaskB, 2.49);
        phase(BlindPhase::PlayB, 0.02);
        VRR_CHECK(experiment.StimulusEpoch() == firstEpoch + 1);
        VRR_CHECK_NEAR(experiment.Camera().yawDeg, cameraA.yawDeg, 1e-12);
        VRR_CHECK_NEAR(experiment.SceneTime(now), 0.0, 1e-12);
        if (protocol == BlindProtocol::ABX) {
            phase(BlindPhase::MaskX, 100.0);
            phase(BlindPhase::MaskX, 2.49);
            phase(BlindPhase::PlayX, 0.02);
            VRR_CHECK(experiment.StimulusEpoch() == firstEpoch + 2);
            VRR_CHECK_NEAR(experiment.Camera().pitchDeg, cameraA.pitchDeg, 1e-12);
        }
        phase(BlindPhase::AwaitResponse, 100.0);
        VRR_CHECK(experiment.AwaitsVote() && experiment.MasksScene() && !experiment.SuppressesConsole());
        VRR_CHECK(!experiment.StimulusSync());
        VRR_CHECK(state.blind.completedRounds == round);
        state.blind.choice = 1;
        state.blind.ratingA = 4;
        ConsoleActions vote;
        vote.voteBlind = true;
        experiment.Apply(state, vote, now);
    }
    VRR_CHECK(state.blind.phase == BlindPhase::Complete);
    VRR_CHECK(state.blind.completedRounds == rounds);
    VRR_CHECK(!experiment.ActivePreset() && !experiment.MasksScene());
    VRR_CHECK(state.blind.result.has_value());
    if (state.blind.result) {
        VRR_CHECK(state.blind.result->catchTrials == catches);
        VRR_CHECK(state.blind.result->realTrials == rounds - catches);
        VRR_CHECK_NEAR(state.blind.result->orderBiasBRatio, 1.0, 1e-12);
    }
    VRR_CHECK(!state.blind.regression);
}
} // namespace

VRR_TEST(motion_experiment, two_afc_24_rounds_mask_play_vote) { ExerciseSession(BlindProtocol::TwoAFC, 24, 5); }
VRR_TEST(motion_experiment, abx_30_rounds_masks_and_shared_orbit) { ExerciseSession(BlindProtocol::ABX, 30, 6); }

VRR_TEST(motion_experiment, target_lock_math_and_projection) {
    const double aspect = 16.0 / 9.0;
    const double times[] = {0.0, 0.7, 1.23, 2.5, 4.1};
    const double speeds[] = {0.25, 1.0, 3.0};
    const double eyes[][2] = {{0.0, 0.0}, {-1.5, 2.0}, {1.8, -0.8}};
    const MovingTargetId targets[] = {MovingTargetId::Near5m, MovingTargetId::Mid15m};
    for (const auto id : targets) {
        for (const double baseT : times) {
            for (const double speed : speeds) {
                for (const auto& eye : eyes) {
                    const double t = baseT * speed;
                    const auto lock = ComputeCameraLookAtTarget(eye[0], eye[1], id, t);
                    const Mat4 vp = BuildViewProj(lock.yawDeg, lock.pitchDeg, eye[0], eye[1], aspect);
                    const auto ndc = ProjectWorldToNdc(vp, lock.targetPos);
                    VRR_CHECK(std::abs(ndc.ndcX) < 1e-5);
                    VRR_CHECK(std::abs(ndc.ndcY) < 1e-5);
                    VRR_CHECK(ndc.clipW > 0.0);
                }
            }
        }
    }

    // Regression guard for the transposed view basis: the eye must map to the view-space origin.
    {
        const double yawDeg = 32.88;
        const double pitchDeg = 10.0;
        const Mat4 v = BuildViewMatrix(yawDeg, pitchDeg, 0.0, 0.0);
        const TargetPoint3D eye{0.0, kCameraEyeY, 0.0};
        const double vx = eye.x * v.m[0] + eye.y * v.m[4] + eye.z * v.m[8] + v.m[12];
        const double vy = eye.x * v.m[1] + eye.y * v.m[5] + eye.z * v.m[9] + v.m[13];
        const double vz = eye.x * v.m[2] + eye.y * v.m[6] + eye.z * v.m[10] + v.m[14];
        VRR_CHECK(std::abs(vx) < 1e-5);
        VRR_CHECK(std::abs(vy) < 1e-5);
        VRR_CHECK(std::abs(vz) < 1e-5);
    }

    // Near5m at t=1.23 s is far to the right of the corridor; look-at still centers it.
    {
        const auto pos = EvaluateMovingTargetCenter(MovingTargetId::Near5m, 1.23);
        VRR_CHECK_NEAR(pos.x, 3.164, 0.01);
        const auto lock = ComputeCameraLookAtTarget(0.0, 0.0, MovingTargetId::Near5m, 1.23);
        const Mat4 vp = BuildViewProj(lock.yawDeg, lock.pitchDeg, 0.0, 0.0, aspect);
        const auto ndc = ProjectWorldToNdc(vp, lock.targetPos);
        VRR_CHECK(std::abs(ndc.ndcX) < 1e-5);
        VRR_CHECK(std::abs(ndc.ndcY) < 1e-5);
        VRR_CHECK(ndc.clipW > 0.0);
        const double expectedYaw = std::atan2(pos.x, pos.z) * (180.0 / vrr::core::kPi);
        VRR_CHECK_NEAR(lock.yawDeg, expectedYaw, 1e-9);
    }
}

VRR_TEST(motion_experiment, target_lock_lifecycle) {
    MotionExperiment experiment(540.0);
    ConsoleState state;
    ConsoleActions actions;
    const double aspect = 16.0 / 9.0;

    // Enter free-aim, offset the eye, and start a recording.
    state.score.freeAim = true;
    experiment.Apply(state, actions, 0.0);
    VRR_CHECK(state.score.freeAim);
    state.score.mode = PlaybackMode::RawDiscrete;
    state.score.sensitivity = 1.0;
    const std::string path = "vrr_motion_experiment_lock.vrrscore";
    state.score.path.fill('\0');
    std::copy(path.begin(), path.end(), state.score.path.begin());
    actions = {};
    actions.recordScore = true;
    experiment.Apply(state, actions, 1.0);
    VRR_CHECK(state.score.recording);

    RawInputSnapshot raw;
    raw.dx = 50;
    raw.dy = 10;
    experiment.ReadInput(state.score, 1.02, raw, WasdD, true, false);
    experiment.ReadInput(state.score, 1.04, raw, WasdNone, true, false);
    const double eyeXBefore = experiment.Camera().moveOffsetX;
    const double eyeZBefore = experiment.Camera().moveOffsetZ;
    VRR_CHECK(eyeXBefore > 0.0);

    // Turning lock ON ends the recording and preserves the eye offset.
    actions = {};
    state.targetLock.enabled = true;
    state.targetLock.target = MovingTargetId::Near5m;
    state.targetLock.speedScale = 1.0;
    experiment.Apply(state, actions, 1.1);
    VRR_CHECK(!state.score.recording);
    VRR_CHECK(state.targetLock.enabled);
    VRR_CHECK(experiment.IsTargetLockActive());
    {
        const auto cam = experiment.Camera(experiment.SceneTime(1.1));
        VRR_CHECK_NEAR(cam.moveOffsetX, eyeXBefore, 1e-12);
        VRR_CHECK_NEAR(cam.moveOffsetZ, eyeZBefore, 1e-12);
        const auto lock = ComputeCameraLookAtTarget(cam.moveOffsetX, cam.moveOffsetZ, MovingTargetId::Near5m,
                                                    experiment.SceneTime(1.1));
        VRR_CHECK_NEAR(cam.yawDeg, lock.yawDeg, 1e-9);
        VRR_CHECK_NEAR(cam.pitchDeg, lock.pitchDeg, 1e-9);
    }

    // Mouse motion is ignored while locked; WASD still moves the eye while staying centered.
    actions = {};
    experiment.Advance(state, 1.12);
    raw.dx = 400;
    raw.dy = -250;
    experiment.ReadInput(state.score, 1.13, raw, WasdD, true, false);
    experiment.ReadInput(state.score, 1.15, raw, WasdD, true, false);
    experiment.Advance(state, 1.15);
    {
        const double t = experiment.SceneTime(1.15);
        const auto cam = experiment.Camera(t);
        VRR_CHECK(cam.moveOffsetX > eyeXBefore);
        const Mat4 vp = BuildViewProj(cam.yawDeg, cam.pitchDeg, cam.moveOffsetX, cam.moveOffsetZ, aspect);
        const auto ndc = ProjectWorldToNdc(vp, EvaluateMovingTargetCenter(MovingTargetId::Near5m, t));
        VRR_CHECK(std::abs(ndc.ndcX) < 1e-5);
        VRR_CHECK(std::abs(ndc.ndcY) < 1e-5);
        VRR_CHECK(ndc.clipW > 0.0);
    }
    raw.dx = 0;
    raw.dy = 0;
    experiment.ReadInput(state.score, 1.16, raw, WasdNone, true, false);
    experiment.Advance(state, 1.16);

    const auto lockedCam = experiment.Camera();
    VRR_CHECK(!experiment.IsFlickActive());
    experiment.Apply(state, {.stopFlick = true}, 1.16);
    VRR_CHECK(experiment.IsTargetLockActive() && state.targetLock.enabled);
    VRR_CHECK(state.flick.status == "当前处于移动靶视角锁定，未重置视角。");
    const auto afterStop = experiment.Camera();
    VRR_CHECK_NEAR(afterStop.moveOffsetX, lockedCam.moveOffsetX, 1e-12);
    VRR_CHECK_NEAR(afterStop.moveOffsetZ, lockedCam.moveOffsetZ, 1e-12);
    VRR_CHECK_NEAR(afterStop.yawDeg, lockedCam.yawDeg, 1e-9);
    VRR_CHECK_NEAR(afterStop.pitchDeg, lockedCam.pitchDeg, 1e-9);

    // Turning lock OFF hands off exactly (freeAim = true).
    const double tOff = experiment.SceneTime(1.16);
    const auto lockedBefore = ComputeCameraLookAtTarget(lockedCam.moveOffsetX, lockedCam.moveOffsetZ,
                                                        MovingTargetId::Near5m, tOff);
    const double eyeXLocked = lockedCam.moveOffsetX;
    const double eyeZLocked = lockedCam.moveOffsetZ;
    VRR_CHECK_NEAR(lockedCam.yawDeg, lockedBefore.yawDeg, 1e-9);
    state.targetLock.enabled = false;
    experiment.Apply(state, actions, 1.17);
    VRR_CHECK(!experiment.IsTargetLockActive());
    {
        const auto cam = experiment.Camera();
        VRR_CHECK_NEAR(cam.yawDeg, lockedBefore.yawDeg, 1e-9);
        VRR_CHECK_NEAR(cam.pitchDeg, lockedBefore.pitchDeg, 1e-9);
        VRR_CHECK_NEAR(cam.moveOffsetX, eyeXLocked, 1e-12);
        VRR_CHECK_NEAR(cam.moveOffsetZ, eyeZLocked, 1e-12);
    }

    // Toggle OFF with freeAim = false hands off into the scored camera too.
    state.score.freeAim = false;
    experiment.Apply(state, actions, 1.18);
    state.targetLock.enabled = true;
    experiment.Apply(state, actions, 1.2);
    experiment.Advance(state, 1.22);
    const double tOff2 = experiment.SceneTime(1.22);
    const auto lock2 = ComputeCameraLookAtTarget(experiment.Camera(tOff2).moveOffsetX, experiment.Camera(tOff2).moveOffsetZ,
                                                 MovingTargetId::Near5m, tOff2);
    state.targetLock.enabled = false;
    experiment.Apply(state, actions, 1.23);
    {
        const auto cam = experiment.Camera();
        VRR_CHECK_NEAR(cam.yawDeg, lock2.yawDeg, 1e-9);
        VRR_CHECK_NEAR(cam.pitchDeg, lock2.pitchDeg, 1e-9);
    }

    // playScore auto-disables the lock.
    state.targetLock.enabled = true;
    experiment.Apply(state, actions, 2.0);
    VRR_CHECK(experiment.IsTargetLockActive());
    actions = {};
    actions.playScore = true;
    experiment.Apply(state, actions, 2.1);
    VRR_CHECK(!experiment.IsTargetLockActive());
    VRR_CHECK(!state.targetLock.enabled);
    actions = {};
    actions.stopScore = true;
    experiment.Apply(state, actions, 2.2);

    // recordScore auto-disables the lock.
    state.targetLock.enabled = true;
    experiment.Apply(state, actions, 2.3);
    VRR_CHECK(experiment.IsTargetLockActive());
    actions = {};
    actions.recordScore = true;
    experiment.Apply(state, actions, 2.4);
    VRR_CHECK(!experiment.IsTargetLockActive());
    VRR_CHECK(state.score.recording);
    actions = {};
    actions.stopScore = true;
    experiment.Apply(state, actions, 2.5);

    std::error_code ec;
    std::filesystem::remove(std::filesystem::path(std::u8string(path.begin(), path.end())), ec);
}

VRR_TEST(motion_experiment, blind_target_lock_meta_and_synchronized_starts) {
    MotionExperiment experiment(540.0);
    ConsoleState state;
    state.blind.protocol = BlindProtocol::ABX;
    state.blind.totalRounds = 24;
    state.blind.cameraMode = BlindCameraMode::TargetLock;
    state.targetLock.target = MovingTargetId::Mid15m;
    state.targetLock.speedScale = 1.5;
    ConsoleActions actions;
    actions.startBlind = true;
    double now = 0.0;
    experiment.Apply(state, actions, now);
    VRR_CHECK(experiment.ActivePreset() != nullptr);
    const auto& meta = experiment.LastBlindMeta();
    VRR_CHECK(meta.useTargetLock);
    VRR_CHECK(meta.targetLabel == GetMovingTargetDesc(MovingTargetId::Mid15m).label);
    VRR_CHECK_NEAR(meta.targetSpeedScale, 1.5, 1e-12);
    VRR_CHECK(meta.seed != 0);
    VRR_CHECK_NEAR(meta.displayHz, 540.0, 1e-12);
    VRR_CHECK_NEAR(meta.stimulusDurationSec, 8.0, 1e-12);
    VRR_CHECK(meta.protocol == BlindProtocol::ABX);

    const auto phase = [&](BlindPhase expected, double step) {
        now += step;
        experiment.Advance(state, now);
        VRR_CHECK(state.blind.phase == expected);
    };
    for (int round = 0; round < 2; ++round) {
        phase(BlindPhase::MaskA, 2.49);
        phase(BlindPhase::PlayA, 0.02);
        VRR_CHECK_NEAR(experiment.SceneTime(now), 0.0, 1e-12);
        const auto camA = experiment.Camera();
        VRR_CHECK_NEAR(camA.yawDeg,
                       ComputeCameraLookAtTarget(0.0, 0.0, MovingTargetId::Mid15m, 0.0).yawDeg, 1e-9);
        phase(BlindPhase::MaskB, 100.0);
        phase(BlindPhase::MaskB, 2.49);
        phase(BlindPhase::PlayB, 0.02);
        VRR_CHECK_NEAR(experiment.SceneTime(now), 0.0, 1e-12);
        const auto camB = experiment.Camera();
        VRR_CHECK_NEAR(camB.yawDeg, camA.yawDeg, 1e-9);
        VRR_CHECK_NEAR(camB.pitchDeg, camA.pitchDeg, 1e-9);
        phase(BlindPhase::MaskX, 100.0);
        phase(BlindPhase::MaskX, 2.49);
        phase(BlindPhase::PlayX, 0.02);
        VRR_CHECK_NEAR(experiment.SceneTime(now), 0.0, 1e-12);
        const auto camX = experiment.Camera();
        VRR_CHECK_NEAR(camX.yawDeg, camA.yawDeg, 1e-9);
        VRR_CHECK_NEAR(camX.pitchDeg, camA.pitchDeg, 1e-9);
        phase(BlindPhase::AwaitResponse, 100.0);
        phase(BlindPhase::AwaitResponse, 2.49);
        state.blind.choice = 1;
        state.blind.ratingA = 4;
        ConsoleActions vote;
        vote.voteBlind = true;
        experiment.Apply(state, vote, now);
    }
    VRR_CHECK(!experiment.BlindTrials().empty());
    VRR_CHECK(experiment.LastBlindMeta().targetLabel == GetMovingTargetDesc(MovingTargetId::Mid15m).label);
}

VRR_TEST(motion_experiment, asymmetric_flick_kinematics_and_landing) {
    struct TargetCase {
        MovingTargetId id;
        TargetPoint3D center;
    };
    const TargetCase targets[] = {
        {MovingTargetId::Near5m, {-1.7, 1.55, 5.0}},
        {MovingTargetId::Mid15m, {-1.7, 1.60, 14.60}},
    };
    const auto nearK = ComputeFlickKinematics({});
    VRR_CHECK_NEAR(nearK.targetYawDeg, -18.7780, 0.0001);
    VRR_CHECK_NEAR(nearK.targetPitchDeg, -1.0847, 0.0005);
    VRR_CHECK_NEAR(nearK.totalAngleDeg, 18.8093, 0.0001);
    VRR_CHECK(nearK.accelTimeSec == 0.125 && nearK.decelTimeSec == 0.375);

    struct RampCase { double duration; double accel; double decel; };
    const RampCase ramps[] = {{0.5, 3.0, 1.0}, {0.25, 1.0, 1.0}, {1.2, 4.0, 2.0}};
    for (const auto& target : targets) {
        for (const auto& ramp : ramps) {
            const FlickDemoParams params{target.id, ramp.duration, ramp.accel, ramp.decel};
            const auto k = ComputeFlickKinematics(params);
            const double switchFraction = ramp.decel / (ramp.accel + ramp.decel);
            const double t1 = ramp.duration * switchFraction;
            const double t2 = ramp.duration - t1;
            const double peak = 2.0 * k.totalAngleDeg / ramp.duration;
            VRR_CHECK_NEAR(k.accelTimeSec, t1, 1e-12);
            VRR_CHECK_NEAR(k.decelTimeSec, t2, 1e-12);
            VRR_CHECK_NEAR(k.peakSpeedDegPerSec, peak, 1e-12);
            VRR_CHECK_NEAR(k.accelDegPerSec2 / k.decelDegPerSec2, ramp.accel / ramp.decel, 1e-12);
            VRR_CHECK_NEAR(k.accelDegPerSec2, peak / t1, 1e-12);
            VRR_CHECK_NEAR(k.decelDegPerSec2, peak / t2, 1e-12);

            const auto progress = [&](double t) { return EvaluateFlickAtMoveTime(params, t).progress; };
            VRR_CHECK(progress(0.0) == 0.0);
            VRR_CHECK_NEAR(progress(t1), switchFraction, 1e-12);
            VRR_CHECK(progress(ramp.duration) == 1.0);
            const auto displacement = [&](double t) {
                const auto p = EvaluateFlickAtMoveTime(params, t);
                return std::hypot(p.yawDeg, p.pitchDeg);
            };
            // Three-point one-sided derivatives are exact for each quadratic segment.
            constexpr double h = 0.001;
            const double center = displacement(t1);
            const double left = (3.0 * center - 4.0 * displacement(t1 - h) + displacement(t1 - 2.0 * h)) / (2.0 * h);
            const double right = (-3.0 * center + 4.0 * displacement(t1 + h) - displacement(t1 + 2.0 * h)) / (2.0 * h);
            VRR_CHECK_NEAR(left, peak, 1e-8);
            VRR_CHECK_NEAR(right, peak, 1e-8);
            const auto acceleration = [&](double t) {
                return (displacement(t + h) - 2.0 * displacement(t) + displacement(t - h)) / (h * h);
            };
            for (double fraction : {0.25, 0.50, 0.75}) {
                VRR_CHECK_NEAR(acceleration(t1 * fraction), k.accelDegPerSec2, 1e-6);
                VRR_CHECK_NEAR(acceleration(t1 + t2 * fraction), -k.decelDegPerSec2, 1e-6);
            }
            for (double t : {ramp.duration, ramp.duration + 1.0}) {
                const auto landed = EvaluateFlickAtMoveTime(params, t);
                VRR_CHECK(landed.finished && !landed.moving && landed.angularSpeedDegPerSec == 0.0);
                for (const auto& aspect : kAspectRatios) {
                    for (double fov : {60.0, 90.0, 120.0}) {
                        const auto vp = BuildViewProj(landed.yawDeg, landed.pitchDeg, 0.0, 0.0, fov, aspect.id);
                        const auto ndc = ProjectWorldToNdc(vp, target.center);
                        VRR_CHECK(ndc.clipW > 0.0);
                        VRR_CHECK_NEAR(ndc.ndcX, 0.0, 1e-5);
                        VRR_CHECK_NEAR(ndc.ndcY, 0.0, 1e-5);
                    }
                }
            }
        }
    }
}

VRR_TEST(motion_experiment, cs2_projection_locks_vertical_fov_and_scales_horizontal) {
    const auto native = ComputeCs2ProjectionInfo(90.0, AspectRatioPreset::Ratio16_9);
    const auto standard = ComputeCs2ProjectionInfo(90.0, AspectRatioPreset::Ratio4_3, 640.0 / 480.0);
    VRR_CHECK_NEAR(native.horizontalFovDeg, 106.260205, 1e-6);
    VRR_CHECK_NEAR(standard.horizontalFovDeg, 90.0, 1e-12);
    VRR_CHECK(standard.horizontalStretch == 1.0);
    VRR_CHECK_NEAR(ComputeCs2ProjectionInfo(90.0, AspectRatioPreset::Ratio4_3).horizontalStretch, 4.0 / 3.0, 1e-12);
    VRR_CHECK_NEAR(ComputeCs2ProjectionInfo(90.0, AspectRatioPreset::Ratio5_4).horizontalStretch, 64.0 / 45.0, 1e-12);

    const double expectedAspects[] = {16.0 / 9.0, 16.0 / 10.0, 3.0 / 2.0, 4.0 / 3.0, 5.0 / 4.0};
    for (double fov : {90.0, 110.0}) {
        const auto vpNative = BuildViewProj(0.0, 0.0, 0.0, 0.0, fov, AspectRatioPreset::Ratio16_9);
        const auto nativeInfo = ComputeCs2ProjectionInfo(fov, AspectRatioPreset::Ratio16_9);
        const TargetPoint3D vertical{0.0, 3.0, 10.0};
        const TargetPoint3D horizontal{1.0, 1.65, 10.0};
        const auto nativeX = ProjectWorldToNdc(vpNative, horizontal).ndcX;
        const auto nativeY = ProjectWorldToNdc(vpNative, vertical).ndcY;
        for (int i = 0; i < kAspectRatioPresetCount; ++i) {
            const auto aspect = kAspectRatios[i].id;
            const auto info = ComputeCs2ProjectionInfo(fov, aspect);
            if (fov == 90.0) VRR_CHECK_NEAR(info.verticalFovDeg, 73.739795, 1e-6);
            VRR_CHECK(info.verticalFovDeg == nativeInfo.verticalFovDeg);
            const auto vp = BuildViewProj(0.0, 0.0, 0.0, 0.0, fov, aspect);
            VRR_CHECK(vp.m[5] == vpNative.m[5]);
            VRR_CHECK_NEAR(ProjectWorldToNdc(vp, vertical).ndcY, nativeY, 1e-6);
            const double stretch = (16.0 / 9.0) / expectedAspects[i];
            VRR_CHECK_NEAR(info.horizontalStretch, stretch, 1e-12);
            VRR_CHECK_NEAR(ProjectWorldToNdc(vp, horizontal).ndcX / nativeX, stretch, 1e-6);
        }
    }
}

VRR_TEST(motion_experiment, flick_lifecycle_input_exclusion_and_loop) {
    MotionExperiment experiment(540.0);
    ConsoleState state;
    const auto pose = [&](double yaw, double pitch) {
        const auto cam = experiment.Camera();
        VRR_CHECK_NEAR(cam.yawDeg, yaw, 1e-12);
        VRR_CHECK_NEAR(cam.pitchDeg, pitch, 1e-12);
        VRR_CHECK(cam.moveOffsetX == 0.0 && cam.moveOffsetZ == 0.0);
    };
    const auto phase = [&](double now, FlickPhase expected, bool suppressed) {
        experiment.Advance(state, now);
        VRR_CHECK(experiment.GetFlickPhase() == expected);
        VRR_CHECK(experiment.SuppressesConsole() == suppressed);
        VRR_CHECK(state.flick.running == suppressed);
    };
    const RawInputSnapshot raw{.dx = 1500, .dy = -300};
    experiment.Apply(state, {.recordScore = true}, 0.0);
    VRR_CHECK(state.score.recording && state.score.freeAim);
    experiment.ReadInput(state.score, 0.125, raw, WasdD, true, false);
    experiment.Apply(state, {.triggerFlick = true}, 1.0);
    VRR_CHECK(!state.score.recording && !state.score.freeAim);
    phase(1.0, FlickPhase::PreHold, true);
    experiment.ReadInput(state.score, 1.25, raw, WasdW, true, false);
    phase(1.375, FlickPhase::PreHold, true);
    pose(0.0, 0.0);
    phase(1.5, FlickPhase::Moving, true);
    phase(1.625, FlickPhase::Moving, true);
    const auto target = ComputeCameraLookAtStaticTarget(0.0, 0.0, MovingTargetId::Near5m);
    experiment.ReadInput(state.score, 1.75, raw, WasdD, true, false);
    pose(target.yawDeg * 0.25, target.pitchDeg * 0.25);
    phase(2.0, FlickPhase::PostHold, true);
    pose(target.yawDeg, target.pitchDeg);
    phase(2.875, FlickPhase::PostHold, true);
    phase(3.0, FlickPhase::Finished, false);
    phase(4.0, FlickPhase::Finished, false);
    pose(target.yawDeg, target.pitchDeg);

    state.targetLock.enabled = true;
    experiment.Apply(state, {}, 4.0);
    VRR_CHECK(experiment.IsTargetLockActive());
    state.flick.loop = true;
    experiment.Apply(state, {.triggerFlick = true}, 5.0);
    VRR_CHECK(!experiment.IsTargetLockActive() && !state.targetLock.enabled);
    phase(6.0, FlickPhase::PostHold, true);
    phase(7.0, FlickPhase::PreHold, true);
    pose(0.0, 0.0);
    phase(15.625, FlickPhase::Moving, true); // Skip several complete cycles in one frame.
    pose(target.yawDeg * 0.25, target.pitchDeg * 0.25);
    state.targetLock.enabled = true;
    experiment.Apply(state, {}, 16.0);
    VRR_CHECK(experiment.IsTargetLockActive() && experiment.GetFlickPhase() == FlickPhase::Idle);
    experiment.Apply(state, {.triggerFlick = true}, 17.0);
    experiment.Apply(state, {.playScore = true}, 17.25);
    VRR_CHECK(experiment.GetFlickPhase() == FlickPhase::Idle && experiment.IsScorePlaying());
    experiment.Apply(state, {.triggerFlick = true}, 17.5);
    VRR_CHECK(!experiment.IsScorePlaying() && experiment.IsFlickActive());
    experiment.Apply(state, {.stopFlick = true}, 17.75);
    phase(17.75, FlickPhase::Idle, false);
    pose(0.0, 0.0);
}

VRR_TEST(motion_experiment, target_faction_descriptions_and_invalid_ids) {
    const auto& ct = GetTargetFactionDesc(TargetFaction::CT);
    const auto& t = GetTargetFactionDesc(TargetFaction::T);
    VRR_CHECK(ct.id == TargetFaction::CT && std::string_view(ct.cliName) == "ct");
    VRR_CHECK(t.id == TargetFaction::T && std::string_view(t.cliName) == "t");
    VRR_CHECK(std::string_view(ct.shortLabel) == "CT (SAS)");
    VRR_CHECK(std::string_view(t.shortLabel) == "T (Phoenix)");
    VRR_CHECK(GetTargetFactionDesc(static_cast<TargetFaction>(-1)).id == TargetFaction::CT);
    VRR_CHECK(GetTargetFactionDesc(static_cast<TargetFaction>(kTargetFactionCount)).id == TargetFaction::CT);
}

VRR_TEST(motion_experiment, blind_single_flick_replays_same_timeline_and_snapshots_settings) {
    MotionExperiment experiment(540.0);
    ConsoleState state;
    state.blind.protocol = BlindProtocol::ABX;
    state.blind.cameraMode = BlindCameraMode::SingleFlick;
    state.flick.target = MovingTargetId::Mid15m;
    state.flick.durationSec = 0.75;
    state.flick.accelWeight = 4.0;
    state.flick.decelWeight = 2.0;
    state.flick.loop = true;
    state.projection.cs2FovDeg = 110.0;
    state.projection.aspect = AspectRatioPreset::Ratio5_4;
    state.projection.targetFaction = TargetFaction::T;
    experiment.Apply(state, {.triggerFlick = true}, 0.0);
    experiment.Apply(state, {.startBlind = true}, 0.25);
    VRR_CHECK(experiment.GetFlickPhase() == FlickPhase::Idle);
    VRR_CHECK(state.blind.phase == BlindPhase::MaskA);

    // Live options are not the settings used for any of the three segments or the export.
    state.flick = {};
    state.projection = {.targetFaction = TargetFaction::CT};
    state.blind.cameraMode = BlindCameraMode::TargetLock;
    const auto& meta = experiment.LastBlindMeta();
    VRR_CHECK(meta.cameraMode == BlindCameraMode::SingleFlick && !meta.useTargetLock);
    VRR_CHECK(meta.flickTargetLabel == GetStaticTargetDesc(MovingTargetId::Mid15m).label);
    VRR_CHECK(meta.flickDurationSec == 0.75 && meta.flickAccelWeight == 4.0 && meta.flickDecelWeight == 2.0);
    VRR_CHECK(meta.cs2FovDeg == 110.0 && meta.aspectRatio == "5:4");
    VRR_CHECK(meta.targetFaction == "t" && experiment.BlindTargetFaction() == TargetFaction::T);
    VRR_CHECK(meta.stimulusDurationSec == 2.25);

    const BlindPhase play[] = {BlindPhase::PlayA, BlindPhase::PlayB, BlindPhase::PlayX};
    const BlindPhase after[] = {BlindPhase::MaskB, BlindPhase::MaskX, BlindPhase::AwaitResponse};
    const auto target = ComputeCameraLookAtStaticTarget(0.0, 0.0, MovingTargetId::Mid15m);
    double now = 0.25;
    const auto advance = [&](double dt, BlindPhase expected) {
        now += dt;
        experiment.Advance(state, now);
        VRR_CHECK(state.blind.phase == expected);
    };
    for (int i = 0; i < 3; ++i) {
        advance(2.5, play[i]);
        VRR_CHECK(experiment.SceneTime(now) == 0.0 && experiment.SuppressesConsole());
        VRR_CHECK(meta.targetFaction == "t" && experiment.BlindTargetFaction() == TargetFaction::T);
        VRR_CHECK(experiment.Camera().yawDeg == 0.0 && experiment.Camera().pitchDeg == 0.0);
        advance(0.375, play[i]);
        VRR_CHECK(experiment.Camera().yawDeg == 0.0 && experiment.Camera().pitchDeg == 0.0);
        advance(0.375, play[i]); // t = 0.75: 0.25 s into the move and exactly at peak velocity.
        VRR_CHECK_NEAR(experiment.Camera().yawDeg, target.yawDeg / 3.0, 1e-12);
        VRR_CHECK_NEAR(experiment.Camera().pitchDeg, target.pitchDeg / 3.0, 1e-12);
        advance(0.50, play[i]);
        VRR_CHECK_NEAR(experiment.Camera().yawDeg, target.yawDeg, 1e-12);
        advance(0.875, play[i]);
        VRR_CHECK_NEAR(experiment.Camera().pitchDeg, target.pitchDeg, 1e-12);
        advance(0.125, after[i]);
    }
    VRR_CHECK(experiment.AwaitsVote() && experiment.MasksScene());
}

VRR_TEST(motion_experiment, raw_recording_playback_and_input_capture) {
    MotionExperiment experiment(540.0);
    ConsoleState state;
    ConsoleActions actions;
    state.score.mode = PlaybackMode::RawDiscrete;
    state.score.sensitivity = 2.0;
    const std::string path = "vrr_motion_experiment_动作.vrrscore";
    state.score.path.fill('\0');
    std::copy(path.begin(), path.end(), state.score.path.begin());
    actions.recordScore = true;
    experiment.Apply(state, actions, 10.0);
    VRR_CHECK(state.score.recording);
    RawInputSnapshot raw;
    raw.dx = 100;
    raw.dy = -20;
    experiment.ReadInput(state.score, 10.02, raw, WasdD, true, false);
    const auto live = experiment.Camera();
    VRR_CHECK_NEAR(live.yawDeg, 4.4, 1e-9);
    experiment.ReadInput(state.score, 10.03, raw, WasdNone, false, false);
    VRR_CHECK_NEAR(experiment.Camera().yawDeg, live.yawDeg, 1e-9);
    actions = {};
    actions.saveScore = true;
    experiment.Apply(state, actions, 10.04);
    VRR_CHECK(!state.score.recording);
    InputScoreData saved;
    VRR_CHECK(LoadVrrScore(path, saved));
    if (saved.samples.size() >= 3) {
        VRR_CHECK(saved.samples[1].timestampUs == 20000);
        VRR_CHECK(saved.samples[1].dx == 100 && saved.samples[1].dy == -20);
        VRR_CHECK(saved.samples[1].wasdMask == WasdD && saved.samples[2].dx == 0);
    } else {
        VRR_CHECK(saved.samples.size() >= 3);
    }
    actions = {};
    actions.loadScore = true;
    experiment.Apply(state, actions, 11.0);
    actions = {};
    actions.playScore = true;
    experiment.Apply(state, actions, 12.0);
    experiment.Advance(state, 12.99);
    VRR_CHECK(experiment.SuppressesConsole());
    VRR_CHECK_NEAR(experiment.SceneTime(12.99), 0.0, 1e-12);
    experiment.Advance(state, 13.025);
    VRR_CHECK(experiment.SuppressesConsole());
    VRR_CHECK_NEAR(experiment.SceneTime(13.025), 0.025, 1e-9);
    VRR_CHECK_NEAR(experiment.Camera().yawDeg, live.yawDeg, 1e-9);
    experiment.Advance(state, 13.05);
    VRR_CHECK(!experiment.SuppressesConsole());
    std::error_code ec;
    std::filesystem::remove(std::filesystem::path(std::u8string(path.begin(), path.end())), ec);
}
