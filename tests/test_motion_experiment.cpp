#include "TestHarness.hpp"
#include "vrr/app/MotionExperiment.hpp"
#include "vrr/app/SessionController.hpp"
#include "vrr/core/PracticePlan.hpp"
#include "vrr/core/TargetTracking.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <string_view>
#include <system_error>

namespace {
using namespace vrr::app;
using namespace vrr::core;


void ExerciseSession(BlindProtocol protocol, int rounds, int catches) {
    MotionExperiment experiment(540.0);
    MotionState state;
    state.blind.protocol = protocol;
    state.blind.totalRounds = rounds;
    MotionActions actions;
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
        if (state.blind.phase == BlindPhase::Rest) phase(BlindPhase::MaskA, 60);
        phase(BlindPhase::MaskA, 2.49);
        VRR_CHECK(experiment.MasksScene() && experiment.SuppressesConsole() && !experiment.StimulusSync());
        const auto firstEpoch = experiment.StimulusEpoch();
        phase(BlindPhase::CountdownA, 0.02);
        VRR_CHECK(experiment.IsBlindCountdown() && experiment.ShowsBlindHud());
        VRR_CHECK(!experiment.MasksScene() && experiment.SuppressesConsole() && !experiment.StimulusSync());
        VRR_CHECK(!experiment.PlaysBlind() && experiment.StimulusEpoch() == firstEpoch);
        VRR_CHECK(state.blind.hud.segmentIndex == 0 && state.blind.hud.remainingSec == 3.0);
        const auto countdownCamera = experiment.Camera();
        phase(BlindPhase::CountdownA, 2.99);
        phase(BlindPhase::PlayA, 0.02);
        VRR_CHECK(!experiment.MasksScene() && experiment.SuppressesConsole() && experiment.StimulusSync());
        VRR_CHECK(!experiment.ShowsBlindHud() && experiment.StimulusEpoch() == firstEpoch + 1);
        VRR_CHECK_NEAR(experiment.SceneTime(now), 0.0, 1e-12);
        const auto cameraA = experiment.Camera();
        VRR_CHECK_NEAR(cameraA.yawDeg, countdownCamera.yawDeg, 1e-12);
        VRR_CHECK_NEAR(cameraA.pitchDeg, countdownCamera.pitchDeg, 1e-12);
        phase(BlindPhase::MaskB, 100.0); // a stalled frame must not skip the next mask
        phase(BlindPhase::MaskB, 2.49);
        phase(BlindPhase::CountdownB, 0.02);
        phase(BlindPhase::PlayB, 3.01);
        VRR_CHECK(experiment.StimulusEpoch() == firstEpoch + 2);
        VRR_CHECK_NEAR(experiment.Camera().yawDeg, cameraA.yawDeg, 1e-12);
        VRR_CHECK_NEAR(experiment.SceneTime(now), 0.0, 1e-12);
        if (protocol == BlindProtocol::ABX) {
            phase(BlindPhase::MaskX, 100.0);
            phase(BlindPhase::MaskX, 2.49);
            phase(BlindPhase::CountdownX, 0.02);
            phase(BlindPhase::PlayX, 3.01);
            VRR_CHECK(experiment.StimulusEpoch() == firstEpoch + 3);
            VRR_CHECK_NEAR(experiment.Camera().pitchDeg, cameraA.pitchDeg, 1e-12);
        }
        phase(BlindPhase::AwaitResponse, 100.0);
        VRR_CHECK(experiment.AwaitsVote() && experiment.MasksScene() && !experiment.SuppressesConsole());
        VRR_CHECK(!experiment.StimulusSync());
        VRR_CHECK(state.blind.completedRounds == round);
        state.blind.choice = 1;
        state.blind.ratingA = 4;
        MotionActions vote;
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
        VRR_CHECK(state.blind.result->missing == rounds && state.blind.result->binomial.trials == 0);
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
    const MovingTargetId targets[] = {MovingTargetId::Near5m, MovingTargetId::Mid15m, MovingTargetId::Far40m};
    const float expectedSpeeds[] = {2.20f, 2.70f, 3.20f};
    for (const auto id : targets) {
        const auto& desc = GetMovingTargetDesc(id);
        VRR_CHECK(desc.angularSpeed == expectedSpeeds[static_cast<int>(id)]);
        VRR_CHECK(desc.phase == -static_cast<float>(vrr::core::kPi * 0.5));
        VRR_CHECK(ComputeMovingTargetLeftmostTimeSec(id) == 0.0);
        VRR_CHECK(EvaluateMovingTargetCenter(id, 0.0).x == static_cast<double>(desc.baseX - desc.amplitudeX));
        VRR_CHECK_NEAR(EvaluateMovingTargetCenter(id, 0.0).x, 0.20, 1e-6);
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
        VRR_CHECK_NEAR(pos.x, 1.7 - 1.5 * std::cos(2.20 * 1.23), 1e-6);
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
    MotionState state;
    MotionActions actions;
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
        const auto cam = experiment.Camera(1.1);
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
        const auto cam = experiment.Camera(1.15);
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
    const auto lock2 = ComputeCameraLookAtTarget(experiment.Camera(1.22).moveOffsetX, experiment.Camera(1.22).moveOffsetZ,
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
    MotionState state;
    state.blind.protocol = BlindProtocol::ABX;
    state.blind.totalRounds = 24;
    state.blind.cameraMode = BlindCameraMode::TargetLock;
    state.targetLock.target = MovingTargetId::Mid15m;
    state.targetLock.speedScale = 1.5;
    MotionActions actions;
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
        if (state.blind.phase == BlindPhase::Rest) phase(BlindPhase::MaskA, 60);
        phase(BlindPhase::MaskA, 2.49);
        phase(BlindPhase::CountdownA, 0.02);
        VRR_CHECK_NEAR(experiment.SceneTime(now), ComputeMovingTargetLeftmostTimeSec(MovingTargetId::Mid15m), 1e-12);
        const auto prepCam = experiment.Camera();
        phase(BlindPhase::PlayA, 3.01);
        VRR_CHECK_NEAR(experiment.SceneTime(now), 0.0, 1e-12);
        const auto camA = experiment.Camera();
        VRR_CHECK_NEAR(camA.yawDeg, prepCam.yawDeg, 1e-9);
        VRR_CHECK_NEAR(camA.pitchDeg, prepCam.pitchDeg, 1e-9);
        VRR_CHECK_NEAR(camA.yawDeg,
                       ComputeCameraLookAtTarget(0.0, 0.0, MovingTargetId::Mid15m, 0.0).yawDeg, 1e-9);
        phase(BlindPhase::MaskB, 100.0);
        phase(BlindPhase::MaskB, 2.49);
        phase(BlindPhase::CountdownB, 0.02);
        phase(BlindPhase::PlayB, 3.01);
        VRR_CHECK_NEAR(experiment.SceneTime(now), 0.0, 1e-12);
        const auto camB = experiment.Camera();
        VRR_CHECK_NEAR(camB.yawDeg, camA.yawDeg, 1e-9);
        VRR_CHECK_NEAR(camB.pitchDeg, camA.pitchDeg, 1e-9);
        phase(BlindPhase::MaskX, 100.0);
        phase(BlindPhase::MaskX, 2.49);
        phase(BlindPhase::CountdownX, 0.02);
        phase(BlindPhase::PlayX, 3.01);
        VRR_CHECK_NEAR(experiment.SceneTime(now), 0.0, 1e-12);
        const auto camX = experiment.Camera();
        VRR_CHECK_NEAR(camX.yawDeg, camA.yawDeg, 1e-9);
        VRR_CHECK_NEAR(camX.pitchDeg, camA.pitchDeg, 1e-9);
        phase(BlindPhase::AwaitResponse, 100.0);
        phase(BlindPhase::AwaitResponse, 2.49);
        state.blind.choice = 1;
        state.blind.ratingA = 4;
        MotionActions vote;
        vote.voteBlind = true;
        experiment.Apply(state, vote, now);
    }
    VRR_CHECK(experiment.BlindTrials().empty());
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
    MotionState state;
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
    MotionState state;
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

    const BlindPhase countdown[] = {BlindPhase::CountdownA, BlindPhase::CountdownB, BlindPhase::CountdownX};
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
        advance(2.5, countdown[i]);
        VRR_CHECK(experiment.IsBlindCountdown() && !experiment.MasksScene());
        VRR_CHECK(experiment.Camera().yawDeg == 0.0 && experiment.Camera().pitchDeg == 0.0);
        advance(3.0, play[i]);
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

VRR_TEST(motion_experiment, head_tracking_sample_math_and_scoring) {
    constexpr auto target = MovingTargetId::Near5m;
    for (double t : {0.0, 0.7, 1.23}) {
        const auto look = ComputeCameraLookAtTarget(0.0, 0.0, target, t);
        const auto centered = EvaluateHeadTrackingSample(0.0, 0.0, look.yawDeg, look.pitchDeg, target, t);
        VRR_CHECK(centered.onHead);
        VRR_CHECK_NEAR(centered.angularErrorDeg, 0.0, 2e-6);
        VRR_CHECK_NEAR(centered.headCenter.x, look.targetPos.x, 1e-12);
        const auto off = EvaluateHeadTrackingSample(0.0, 0.0, look.yawDeg, look.pitchDeg + 5.0, target, t);
        VRR_CHECK(!off.onHead);
        VRR_CHECK_NEAR(off.angularErrorDeg, 5.0, 1e-9);
        const auto& head = off.headCenter;
        VRR_CHECK_NEAR(off.headAngularRadiusDeg,
                       std::asin(kAgentHeadRadiusM / std::hypot(head.x, head.y - kCameraEyeY, head.z)) * 180.0 / vrr::core::kPi,
                       1e-9);
    }

    constexpr double targetSpeed = 1.5;
    MotionExperiment experiment(540.0);
    MotionState state;
    state.blind.cameraMode = BlindCameraMode::HeadTrack;
    state.blind.protocol = BlindProtocol::ABX;
    state.targetLock.target = target;
    state.targetLock.speedScale = targetSpeed;
    state.score.sensitivity = 2.0;
    const double scale = state.score.sensitivity * kCs2DefaultMYaw;
    const RawInputSnapshot loseAim{.dx = 200, .dy = 75};
    const auto aimAt = [&](double playTime) {
        const auto look = ComputeCameraLookAtTarget(0.0, 0.0, target, playTime * targetSpeed);
        const auto cam = experiment.Camera();
        RawInputSnapshot input;
        input.dx = static_cast<decltype(input.dx)>(std::lround((look.yawDeg - cam.yawDeg) / scale));
        input.dy = static_cast<decltype(input.dy)>(std::lround((cam.pitchDeg - look.pitchDeg) / scale));
        experiment.ReadBlindInput(state.score, input);
    };
    double now = 0.0;
    const auto advance = [&](double dt, BlindPhase expected) {
        now += dt;
        experiment.Advance(state, now);
        VRR_CHECK(state.blind.phase == expected);
    };
    experiment.Apply(state, {.startBlind = true}, now);
    VRR_CHECK(experiment.LastBlindMeta().stimulusDurationSec == 8.0);
    VRR_CHECK(!experiment.AllowsBlindHeadTrackInput() && !experiment.IsBlindHeadTrackOnHead());
    experiment.ReadBlindInput(state.score, loseAim);
    advance(2.5, BlindPhase::CountdownA);
    const auto start = experiment.Camera();
    const auto leftmost = ComputeCameraLookAtTarget(0.0, 0.0, target, 0.0);
    VRR_CHECK_NEAR(start.yawDeg, leftmost.yawDeg, 1e-9);
    VRR_CHECK_NEAR(start.pitchDeg, leftmost.pitchDeg, 1e-9);
    VRR_CHECK(experiment.ShowsBlindCrosshair() && experiment.AllowsBlindHeadTrackInput());
    VRR_CHECK(experiment.IsBlindHeadTrackOnHead());
    experiment.ReadBlindInput(state.score, loseAim);
    const auto moved = experiment.Camera();
    VRR_CHECK_NEAR(moved.yawDeg, start.yawDeg + loseAim.dx * scale, 1e-9);
    VRR_CHECK_NEAR(moved.pitchDeg, start.pitchDeg - loseAim.dy * scale, 1e-9);
    VRR_CHECK(!experiment.IsBlindHeadTrackOnHead()); // Immediate, without Advance().
    advance(1.0, BlindPhase::CountdownA);
    VRR_CHECK(experiment.SceneTime(now) == 0.0);
    advance(2.0, BlindPhase::PlayA);
    VRR_CHECK_NEAR(experiment.Camera().yawDeg, moved.yawDeg, 1e-12); // No snap at play start.
    VRR_CHECK_NEAR(experiment.Camera().pitchDeg, moved.pitchDeg, 1e-12);
    experiment.SnapBlindHeadTrackCameraToTarget();
    VRR_CHECK(experiment.IsBlindHeadTrackOnHead());

    aimAt(0.25);
    advance(0.25, BlindPhase::PlayA);
    VRR_CHECK_NEAR(experiment.SceneTime(now), 0.25 * targetSpeed, 1e-12);
    aimAt(0.5);
    advance(0.25, BlindPhase::PlayA);
    experiment.ReadBlindInput(state.score, {.dy = 5000});
    VRR_CHECK(experiment.Camera().pitchDeg == -85.0 && !experiment.IsBlindHeadTrackOnHead());
    advance(0.25, BlindPhase::PlayA);
    aimAt(1.0);
    advance(0.25, BlindPhase::PlayA);
    for (double playTime : {1.5, 2.0, 2.5, 3.0}) {
        aimAt(playTime);
        advance(0.5, BlindPhase::PlayA);
    }
    VRR_CHECK(experiment.BlindTrials().empty());
    aimAt(8.0);
    advance(100.0, BlindPhase::MaskB); // Only the five seconds remaining in PlayA can be scored.
    VRR_CHECK(!experiment.IsBlindHeadTrackOnHead());

    advance(2.5, BlindPhase::CountdownB);
    VRR_CHECK_NEAR(experiment.Camera().yawDeg, leftmost.yawDeg, 1e-9);
    VRR_CHECK(experiment.IsBlindHeadTrackOnHead());
    advance(3.0, BlindPhase::PlayB);
    experiment.ReadBlindInput(state.score, {.dy = 5000});
    advance(8.0, BlindPhase::MaskX);

    advance(2.5, BlindPhase::CountdownX);
    VRR_CHECK(experiment.IsBlindHeadTrackOnHead());
    advance(3.0, BlindPhase::PlayX);
    aimAt(8.0);
    advance(8.0, BlindPhase::AwaitResponse);
    VRR_CHECK(!experiment.ShowsBlindHud() && !experiment.ShowsBlindCrosshair());
    VRR_CHECK(experiment.BlindTrials().empty());
    experiment.Apply(state, {.abortBlind = true}, now);
    const auto& trial = experiment.BlindTrials().front();
    VRR_CHECK(trial.hasTrackingA && trial.hasTrackingB && trial.hasTrackingX);
    VRR_CHECK_NEAR(trial.trackScoreA, 1103.125, 1e-9);
    VRR_CHECK_NEAR(trial.trackOnHeadPctA, 96.875, 1e-9);
    VRR_CHECK(trial.trackRmsErrDegA > 1.0);
    VRR_CHECK(trial.trackScoreB == 0.0 && trial.lateFrames > 0);

}

VRR_TEST(motion_experiment, blind_frame_rate_comparison_lifecycle) {
    MotionExperiment experiment(540.0);
    MotionState state;
    state.blind.comparisonKind = BlindComparisonKind::FrameRate;
    state.blind.protocol = BlindProtocol::ABX;
    state.blind.fpsTest = 360.0;
    state.blind.fpsRef = 360.0;
    const MotionActions start{.startBlind = true};
    experiment.Apply(state, start, 0.0);
    VRR_CHECK(!experiment.ActivePreset() && state.blind.phase == BlindPhase::Idle);
    VRR_CHECK(state.blind.status == "测试帧率与对照帧率需不同，请调整后再开始。");
    state.blind.fpsTest = 1100.0;
    state.blind.fpsRef = 1001.0;
    experiment.Apply(state, start, 0.0);
    VRR_CHECK(!experiment.ActivePreset()); // Both rates clamp to 1000 FPS before comparison.
    state.blind.fpsRef = std::numeric_limits<double>::quiet_NaN();
    experiment.Apply(state, start, 0.0);
    VRR_CHECK(!experiment.ActivePreset());
    state.blind.fpsRef = std::numeric_limits<double>::infinity();
    experiment.Apply(state, start, 0.0);
    VRR_CHECK(!experiment.ActivePreset());

    constexpr auto sync = SyncMode::Fixed_VSyncOff_Tearing;
    constexpr auto fluctuation = FluctuationMode::Reflex;
    state.blind.fpsTest = 1001.0;
    state.blind.fpsRef = 240.0;
    state.blind.fpsSharedSync = sync;
    state.blind.fpsFluctuationMode = fluctuation;
    double now = 0.0;
    experiment.Apply(state, start, now);
    VRR_CHECK(experiment.ActivePreset() != nullptr);
    VRR_CHECK(experiment.BlindComparisonKind() == BlindComparisonKind::FrameRate);
    VRR_CHECK(experiment.BlindFpsFluctuationMode() == fluctuation);
    const auto& meta = experiment.LastBlindMeta();
    VRR_CHECK(meta.comparisonKind == BlindComparisonKind::FrameRate);
    VRR_CHECK(meta.testFps == 1000.0 && meta.referenceFps == 240.0);
    VRR_CHECK(meta.sharedSyncMode == "Fixed_VSyncOff_Tearing" && meta.fluctuationMode == "Reflex");
    VRR_CHECK(state.blind.testConditionLabel.empty() && meta.testConditionLabel == "1000 FPS");
    VRR_CHECK(state.blind.referenceConditionLabel.empty() && meta.referenceConditionLabel == "240 FPS");
    state.blind.fpsTest = 360.0;
    state.blind.fpsRef = 480.0;
    state.blind.fpsSharedSync = SyncMode::VRR_VSyncOn;
    state.blind.fpsFluctuationMode = FluctuationMode::Perfect;
    const auto phase = [&](BlindPhase expected, double step) {
        now += step;
        experiment.Advance(state, now);
        VRR_CHECK(state.blind.phase == expected);
        VRR_CHECK(experiment.BlindFpsFluctuationMode() == fluctuation);
    };
    const auto checkNeutral = [&] {
        VRR_CHECK(!experiment.StimulusSync() && !experiment.StimulusUsesTestCondition().has_value() &&
                  !experiment.StimulusTargetFps());
    };
    VRR_CHECK(experiment.BlindTrials().empty());
    std::vector<std::array<double, 3>> observed;
    for (int trial = 0; trial < 24; ++trial) {
        if (state.blind.phase == BlindPhase::Rest) phase(BlindPhase::MaskA, 60);
        std::array<double, 3> values{};
        const auto segment = [&](BlindPhase countdown, BlindPhase play, std::size_t index) {
            checkNeutral();
            phase(countdown, 2.5);
            checkNeutral();
            VRR_CHECK(state.blind.hud.isCountdown && state.blind.hud.segmentIndex == static_cast<int>(index));
            phase(play, 3.0);
            VRR_CHECK(experiment.StimulusSync() == sync);
            values[index] = experiment.StimulusTargetFps().value_or(0);
            VRR_CHECK(experiment.StimulusUsesTestCondition() == (values[index] == 1000));
        };
        const auto finishPlay = [&](BlindPhase expected) {
            for (int i = 0; i < 127; ++i) {
                now += .0625;
                experiment.Advance(state, now);
            }
            phase(expected, .0625);
        };
        segment(BlindPhase::CountdownA, BlindPhase::PlayA, 0);
        finishPlay(BlindPhase::MaskB);
        segment(BlindPhase::CountdownB, BlindPhase::PlayB, 1);
        finishPlay(BlindPhase::MaskX);
        segment(BlindPhase::CountdownX, BlindPhase::PlayX, 2);
        finishPlay(BlindPhase::AwaitResponse);
        checkNeutral();
        state.blind.choice = values[2] == values[0] ? 0 : 1;
        experiment.Apply(state, {.voteBlind = true}, now);
        observed.push_back(values);
    }
    VRR_CHECK(state.blind.phase == BlindPhase::Complete);
    const auto& trials = experiment.BlindTrials();
    VRR_CHECK(trials.size() == observed.size());
    for (std::size_t i = 0; i < trials.size(); ++i) {
        VRR_CHECK(trials[i].fpsA == observed[i][0] && trials[i].fpsB == observed[i][1] && trials[i].fpsX == observed[i][2]);
    }
    VRR_CHECK(state.blind.result && state.blind.result->binomial.successes == state.blind.result->realTrials);
}

VRR_TEST(motion_experiment, mouse_look_blocked_when_allow_mouse_false) {
    MotionExperiment experiment(540.0);
    MotionState state;
    state.score.freeAim = true;
    experiment.Apply(state, {}, 0.0);
    const RawInputSnapshot raw{.dx = 100, .dy = -20};
    experiment.ReadInput(state.score, 0.125, raw, WasdNone, false, false);
    VRR_CHECK(experiment.Camera().yawDeg == 0.0 && experiment.Camera().pitchDeg == 0.0);
    experiment.ReadInput(state.score, 0.25, raw, WasdD, true, false);
    const auto aimed = experiment.Camera();
    VRR_CHECK_NEAR(aimed.yawDeg, raw.dx * kCs2DefaultMYaw, 1e-9);
    VRR_CHECK_NEAR(aimed.pitchDeg, -raw.dy * kCs2DefaultMYaw, 1e-9);
    experiment.ReadInput(state.score, 0.375, raw, WasdNone, false, false);
    const auto blocked = experiment.Camera();
    VRR_CHECK(blocked.yawDeg == aimed.yawDeg && blocked.pitchDeg == aimed.pitchDeg);
    VRR_CHECK(blocked.moveOffsetX > aimed.moveOffsetX); // Mouse gating does not disable WASD.
}

VRR_TEST(motion_experiment, raw_recording_playback_and_input_capture) {
    MotionExperiment experiment(540.0);
    MotionState state;
    const auto root = std::filesystem::current_path();
    experiment.SetReportRoot(root);
    state.score.sensitivity = .4;
    const std::string filename = "vrr_motion_experiment_动作.vrrscore";
    state.score.path.fill('\0');
    std::copy(filename.begin(), filename.end(), state.score.path.begin());
    const auto path = root / std::filesystem::path(std::u8string(filename.begin(),filename.end()));
    std::error_code ec;
    std::filesystem::remove(path,ec);
    experiment.Apply(state, {.recordScore = true}, 10.0);
    experiment.ArmRecording(3);
    experiment.ReadPackets(state, {.cut = 10000000,.generation = 2,.quality = PerPacket,.active = true}, 1000000, true);
    VRR_CHECK(state.score.recording);
    experiment.ReadPackets(state, {.cut = 10000000,.generation = 3,.quality = PerPacket,.active = true}, 1000000, true);
    experiment.ReadPackets(state, {.cut = 10010000,.generation = 3,.quality = PerPacket,.active = true}, 1000000, true);
    experiment.ReadPackets(state, {.cut = 10020000,.packets = {
            {10020000,88,0,0,2,0,WasdD,PacketKind::Keyboard}, {10020000,89,0,10,1,1,WasdD}},
            .generation = 3,.quality = PerPacket,.active = true}, 1000000, true);
    experiment.ReadPackets(state, {.cut = 10040000,.generation = 3,.quality = PerPacket,.active = true}, 1000000, true);
    const auto live = experiment.Camera();
    VRR_CHECK_NEAR(live.pitchDeg, -.088, 1e-14);
    VRR_CHECK_NEAR(live.moveOffsetX, .04, 1e-14);
    experiment.Apply(state, {.saveScore = true}, 10.04);
    VRR_CHECK(!state.score.recording);
    ScoreDocument saved; std::string error;
    if (!LoadScoreDocument(path,saved,error)) { VRR_CHECK(false); return; }
    VRR_CHECK(saved.packets.size() == 2 && saved.cuts.size() == 4 && saved.hits.size() == 1);
    VRR_CHECK(saved.cuts[1].lastSeq == kEmptySequence && saved.cuts.back().lastSeq == 1);
    experiment.Apply(state, {.loadScore = true}, 11.0);
    experiment.Apply(state, {.playScore = true}, 12.0);
    experiment.Advance(state,12.99);
    VRR_CHECK(experiment.Camera().pitchDeg == 0);
    experiment.Advance(state,13.025);
    VRR_CHECK(experiment.Camera().pitchDeg == 0); // First Play epoch is exactly zero.
    experiment.Advance(state,13.080);
    VRR_CHECK(experiment.IsScorePlaying());
    VRR_CHECK_NEAR(experiment.Camera().pitchDeg,live.pitchDeg,1e-14);
    VRR_CHECK_NEAR(experiment.Camera().moveOffsetX,live.moveOffsetX,1e-14);
    experiment.Apply(state,{.stopScore = true},13.1);
    VRR_CHECK(!experiment.IsScorePlaying() && state.score.freeAim);
    std::filesystem::remove(path,ec);
}

VRR_TEST(motion_experiment, human_timed_fixture_and_incompatible_switch) {
    constexpr TimeNs hold = 1'575'000'000, catchAt = 1'755'000'000;
    MotionExperiment experiment(540.0);
    experiment.SetDeterministicSceneTime(true);
    MotionState state;
    state.targetLock.enabled = state.targetLock.human = true;
    state.targetLock.motionSeed = 42;
    experiment.Apply(state, {}, 0);
    const auto timed = MakeLockPlan(LegacySine(MovingTargetId::Near5m), LockStyle::HumanLockV1,
                                    MotionPairSeed(42), DemoBakeDuration(2.0));
    const auto scene = MakeLegacyScene();
    for (auto t : {hold, catchAt}) {
        std::optional<LockedTarget> locked;
        const auto cam = experiment.Camera(Seconds(t), &locked);
        const auto expected = QueryLock(timed, t);
        VRR_CHECK(expected.phase == (t == hold ? LockPhase::Hold : LockPhase::CatchDecel));
        VRR_CHECK(cam.yawDeg == expected.yawDeg && cam.pitchDeg == expected.pitchDeg);
        VRR_CHECK(locked.has_value());
        if (locked) {
            const auto rendered = SampleScene(scene, t, {}, &*locked);
            VRR_CHECK(rendered.moving[0].head.x == expected.target.head.x);
        }
        VRR_CHECK(std::abs(expected.pitchError) > 1e-4);
        if (t == hold) VRR_CHECK(std::abs(expected.yawError) > 2);
        else VRR_CHECK(std::abs(expected.yawError) < std::abs(QueryLock(timed, hold).yawError) - 1);
    }
    experiment.Apply(state, {.triggerFlick = true}, 2);
    VRR_CHECK(!state.targetLock.human && !state.targetLock.enabled && !state.targetLock.status.empty());
    VRR_CHECK(experiment.IsFlickActive());
}

VRR_TEST(motion_experiment, human_abx_replays_one_plan) {
    MotionExperiment experiment(540.0);
    MotionState state;
    state.targetLock.human = true;
    state.targetLock.motionSeed = 42;
    state.blind.protocol = BlindProtocol::ABX;
    state.blind.cameraMode = BlindCameraMode::TargetLock;
    experiment.Apply(state, {.startBlind = true}, 0);
    VRR_CHECK(experiment.LastBlindMeta().lockStyle == LockStyle::HumanLockV1);
    VRR_CHECK(experiment.LastBlindMeta().motionSeed == 42);
    VRR_CHECK(state.targetLock.human);
    const auto expected = MakeLockPlan(LegacySine(MovingTargetId::Near5m), LockStyle::HumanLockV1,
        MotionPairSeed(42), ToTimeNs(experiment.LastBlindMeta().stimulusDurationSec));
    const auto ideal = QueryLock(expected, ToTimeNs(1.5));
    VRR_CHECK(std::abs(ideal.yawError) > .05);
    double now = 0;
    for (auto phase : {BlindPhase::PlayA, BlindPhase::PlayB, BlindPhase::PlayX}) {
        now += 2.5;
        experiment.Advance(state, now);
        VRR_CHECK(experiment.IsBlindCountdown());
        now += 3;
        experiment.Advance(state, now);
        VRR_CHECK(state.blind.phase == phase);
        now += 1.5;
        experiment.Advance(state, now);
        VRR_CHECK(!state.blind.hud.active);
        const auto cam = experiment.Camera();
        VRR_CHECK(cam.yawDeg == ideal.yawDeg && cam.pitchDeg == ideal.pitchDeg);
        now += 100;
        experiment.Advance(state, now);
    }
    experiment.Apply(state, {.abortBlind = true}, now);
    VRR_CHECK(state.targetLock.human && state.targetLock.motionSeed == 42);
    experiment.Apply(state, {.startBlind = true}, now);
    VRR_CHECK(experiment.LastBlindMeta().lockStyle == LockStyle::HumanLockV1);
}

VRR_TEST(motion_experiment, demo_horizon_and_unscaled_clock_match_timed) {
    constexpr TimeNs oldTail = 12'814'000'000;
    VRR_CHECK(DemoBakeDuration(2) == DemoBakeDuration(12.814));
    VRR_CHECK(DemoBakeDuration(60) == ToTimeNs(60));
    VRR_CHECK(DemoBakeDuration(61) == ToTimeNs(61));
    for (double speed : {.5, 1., 1.5, 2., 3.}) {
        const auto timed = MakeLockPlan(LegacySine(MovingTargetId::Near5m, speed), LockStyle::HumanLockV1,
                                        MotionPairSeed(42), DemoBakeDuration(12.814));
        MotionExperiment preview(540.0), live(540.0);
        preview.SetDeterministicSceneTime(true);
        MotionState state;
        state.targetLock.enabled = state.targetLock.human = true;
        state.targetLock.motionSeed = 42;
        state.targetLock.speedScale = speed;
        auto liveState = state;
        preview.Apply(state, {}, 0);
        live.Apply(liveState, {}, 0);
        live.Advance(liveState, 0);
        const auto compare = [&](const MotionExperiment& experiment, double sec) {
            std::optional<DemoLockProbe> probe;
            const auto cam = experiment.Camera(sec, nullptr, &probe);
            const auto ns = ToTimeNs(sec);
            const auto expected = QueryLock(timed, ns);
            VRR_CHECK(probe && probe->elapsed == ns && probe->sample.phase == expected.phase);
            VRR_CHECK(cam.yawDeg == expected.yawDeg && cam.pitchDeg == expected.pitchDeg);
            if (probe) VRR_CHECK(probe->sample.target.head.x == expected.target.head.x);
        };
        // Half-ns ties detect a multiply/divide round trip at non-binary speeds.
        for (int i = 0; i < 128; ++i) compare(preview, (13'814'071'300.5 + i) * 1e-9);
        TimeNs lastTurn = 0;
        for (const auto& event : timed.track.turns) if (event.time < oldTail) lastTurn = event.time;
        VRR_CHECK(lastTurn > 0);
        for (TimeNs dt : {-200'000'000, -1, 0, 1, 325'000'000, 610'000'000}) {
            compare(preview, Seconds(lastTurn + dt));
        }
        for (TimeNs t : {oldTail - 500'000'000, oldTail - 1, oldTail, oldTail + 1}) {
            compare(preview, Seconds(t));
            live.Advance(liveState, Seconds(t));
            compare(live, Seconds(t));
        }
        compare(preview, Seconds(DemoBakeDuration())); // exact endpoint (no preview wrap)
    }
    MotionExperiment live(540);
    MotionState state;
    state.targetLock.enabled = state.targetLock.human = true;
    live.Apply(state, {}, 0);
    live.Advance(state, 0);
    const auto first = live.Camera();
    VRR_CHECK(state.targetLock.status.find("60") != std::string::npos);
    live.Advance(state, kDefaultDemoBakeSec);
    VRR_CHECK(live.IsHumanLockActive() && live.Camera().yawDeg == first.yawDeg);
    VRR_CHECK(state.targetLock.status.find("已从头循环") != std::string::npos);
}

VRR_TEST(motion_experiment, legacy_binding_rejects_invalid_input_without_replacing_selection) {
    for (int fault = 0; fault < 6; ++fault) {
        MotionExperiment experiment(540.0);
        MotionState state;
        state.score.mode = PlaybackMode::RawDiscrete;
        experiment.Apply(state,{},0);
        ScoreDocument legacy;
        legacy.version = 1;
        legacy.legacy.samples = {{1000,1,0,0},{2000,1,0,0}};
        if (fault == 0) legacy.legacy.meta.name.assign(4096,'x');
        if (fault == 1) legacy.legacy.meta.sensitivity = 0;
        if (fault == 2) legacy.legacy.meta.mYaw = -1;
        if (fault == 3) legacy.legacy.meta.pollingHz = -1;
        if (fault == 4) legacy.legacy.samples.back().wasdMask = 16;
        if (fault == 5) legacy.legacy.samples.back().timestampUs = 999;
        experiment.PreviewScore(state.score,std::move(legacy),0);
        experiment.Apply(state,{.bindLegacy = true},0);
        VRR_CHECK(!state.score.bound && state.score.status.starts_with("配准失败"));
    }
}

VRR_TEST(motion_experiment, quality_loss_finishes_recording_without_manual_stop) {
    for (auto quality : {vrr::core::FocusLost,Overflow}) {
        MotionExperiment experiment(540.0);
        MotionState state;
        experiment.Apply(state,{.recordScore = true},0);
        experiment.ArmRecording(1);
        experiment.ReadPackets(state,{.cut = 100,.generation = 1,.quality = PerPacket,.active = true},1000,true);
        VRR_CHECK(state.score.recording);
        experiment.ReadPackets(state,{.cut = 200,.dropped = quality == Overflow ? 1u : 0u,
                                      .generation = 1,.quality = PerPacket | quality},1000,true);
        VRR_CHECK(!state.score.recording && state.score.bound);
        VRR_CHECK(state.score.rate.dropped == (quality == Overflow ? 1u : 0u));
    }
}

VRR_TEST(motion_experiment, compare_tracks_share_original_cut_and_preserve_score) {
    ScoreDocument score;
    score.scene.track = LegacySine(MovingTargetId::Near5m, 1, ToTimeNs(.1));
    score.scene.yaw0 = 12;
    score.cuts = {{0,kEmptySequence,0,0},{500'000'000,kEmptySequence,1,ToTimeNs(.5)},
                  {1'000'000'000,kEmptySequence,2,ToTimeNs(1)}};
    score.durationTicks = 1'000'000'000;
    const auto rows = CompareScoreTracks(score, 2);
    if (rows.size() != 2) { VRR_CHECK(false); return; }
    VRR_CHECK(rows.front().elapsed == 0 && rows.back().elapsed == ToTimeNs(1));
    VRR_CHECK(std::abs(rows.back().realYaw - 12) < 1e-8 && rows.back().packetAgeMs < 0);
    VRR_CHECK(rows.back().intervalMs == 500 && rows.front().intervalMs < 0);
    VRR_CHECK(std::abs(rows.front().perfectYaw - rows.back().perfectYaw) > .01);
    VRR_CHECK(std::isfinite(rows.back().humanYaw) && score.cuts.size() == 3 && score.scene.yaw0 == 12);
    score.version = 1;
    VRR_CHECK(CompareScoreTracks(score, 2).empty());
}

VRR_TEST(motion_experiment, compare_tracks_accept_mid_sweep_origins_and_refuse_invalid_fit) {
    ScoreDocument score;
    score.scene.track = LegacySine(MovingTargetId::Near5m, 2, ToTimeNs(.32));
    score.cuts = {{0,kEmptySequence,0,0},{500'000'000,kEmptySequence,7,ToTimeNs(.51)},
                  {2'500'000'000,kEmptySequence,9,ToTimeNs(2.5)}};
    score.durationTicks = 2'500'000'000;
    const auto tracks = CompareScoreTracks(score, 16);
    VRR_CHECK(tracks.size() == 3);
    if (tracks.size() == 3) {
        VRR_CHECK(tracks[1].elapsed == ToTimeNs(.51) && tracks[1].presentation == ToTimeNs(.50));
        VRR_CHECK(tracks[1].contentId == 7 && std::isfinite(tracks[1].humanYaw));
    }
    score.scene.eyeZ = score.scene.track.z;
    VRR_CHECK(CompareScoreTracks(score, 16).empty());
}

VRR_TEST(motion_experiment, legacy_fixture_never_starts_playback) {
    MotionExperiment experiment(540.0);
    MotionState state;
    state.score.fixture = 1;
    ScoreDocument legacy;
    legacy.version = 1;
    legacy.legacy = vrr::core::GenerateBuiltinScore(vrr::core::BuiltinScoreId::Score01_SteadyTrack);
    experiment.PreviewScore(state.score, std::move(legacy), 0);
    for (double now : {0., 1.1, 2.5}) {
        experiment.Advance(state, now);
        VRR_CHECK(!experiment.IsScorePlaying() && state.score.status == "静态预览，未启动回放。");
    }
}

VRR_TEST(motion_experiment, focus_stop_preserves_only_started_recordings) {
    for (const bool receivedBoundary : {false, true}) {
        MotionExperiment experiment(540.0);
        MotionState state;
        experiment.Apply(state, {.recordScore = true}, 0);
        experiment.ArmRecording(1);
        if (receivedBoundary)
            experiment.ReadPackets(state, {.cut = 100, .generation = 1, .quality = PerPacket, .active = true}, 1000, true);
        experiment.StopRecordingOnFocusLoss(state.score);
        VRR_CHECK(!state.score.recording && state.score.draftDirty == receivedBoundary);
        const auto* draft = experiment.BoundScore();
        VRR_CHECK((draft != nullptr) == receivedBoundary);
        if (draft) VRR_CHECK((draft->meta.quality & vrr::core::FocusLost) != 0);
    }
}

VRR_TEST(motion_experiment, aim_trainer_preset_is_undoable_and_never_starts_a_task) {
    SessionState idle;
    idle.draftDirty = true;
    const auto applied = Reduce(idle,ApplyPreset{Preset::PeekRT});
    VRR_CHECK(applied.accepted && applied.effect == Effect::ApplyConfig && applied.state.draftDirty);
    VRR_CHECK(applied.state.activity == Activity::Idle && applied.state.config.practiceMode == PracticeMode::PeekAcquisition);
    const auto begun = Reduce(applied.state,StartSession{Activity::Practice,false,PracticeMode::PeekSimple});
    VRR_CHECK(begun.accepted && begun.state.plan.config.practiceMode == PracticeMode::PeekSimple);
    VRR_CHECK(!Reduce(begun.state,StartSession{Activity::Formal}).accepted);
    VRR_CHECK(!Reduce(begun.state,ApplyPreset{Preset::Reactive}).accepted);
    const auto paused = Reduce(begun.state,vrr::app::FocusLost{});
    VRR_CHECK(paused.state.paused && paused.effect == Effect::Pause);
    const auto undone = Reduce(applied.state,UndoPreset{});
    VRR_CHECK(undone.state.page == idle.page && undone.state.config.practiceMode == idle.config.practiceMode && undone.state.draftDirty);
}

VRR_TEST(motion_experiment, score_v2_cover_uses_expanded_keys_and_no_playback_feedback) {
    MotionExperiment experiment(540.0);
    MotionState state;
    const auto plan = BuildPractice({PathKind::CoverPeek,10,1,false,false},27);
    const auto end = *plan.stop;
    ScoreDocument score;
    score.scene.track = plan.track.spec;
    score.scene.layout = 2;
    score.plan.walls = {*plan.wall};
    for (const auto& k : plan.track.keys) score.keys.push_back({k,1});
    score.durationTicks = end;
    score.packets = {{end,0,0,0,1,1}};
    score.hits = {{end,0,score.scene.targetId,1}};
    score.cuts.push_back({end,0,1,end});
    std::vector<uint8_t> bytes;
    std::string error;
    ScoreDocument loaded;
    VRR_CHECK(EncodeScoreV2(score,bytes,error) && DecodeScoreV2(bytes,loaded,error));
    VRR_CHECK(loaded.hits.size() == 1 && loaded.plan.walls.size() == 1 && loaded.keys.size() == plan.track.keys.size());
    experiment.PreviewScore(state.score,std::move(loaded),end);
    const auto sample = experiment.BoundPracticeSample();
    VRR_CHECK(sample && sample->wall && sample->wall->bounds == plan.wall->bounds);
    if (sample) {
        VRR_CHECK_NEAR(sample->practiceTarget.head.x,Evaluate(plan.track,end).head.x,1e-12);
        VRR_CHECK(sample->practiceTarget.hitMix == 0);
    }
}

VRR_TEST(motion_experiment, active_blind_segments_match_stratum_without_replaying_events) {
    for (const auto task : {BlindCameraMode::CoverPeek, BlindCameraMode::ReactiveADAD}) {
        MotionExperiment experiment(540.0);
        experiment.SetBlindFixtureSeed(6701);
        MotionState state;
        state.blind.cameraMode = task;
        state.blind.protocol = BlindProtocol::ABX;
        experiment.Apply(state, {.startBlind = true}, 0);
        VRR_CHECK(experiment.BlindIsActiveTask() && state.blind.protocol == BlindProtocol::TwoAFC);
        VRR_CHECK(!experiment.LockedBlindLog().locked && experiment.BlindTrials().empty());
        const auto duration = experiment.BlindStimulusDuration();
        VRR_CHECK(duration == (task == BlindCameraMode::CoverPeek ? 5 : 8));
        experiment.Advance(state, 2.5);
        const auto pre = experiment.BlindSceneSample();
        VRR_CHECK(pre && !pre->practiceTarget.enabled);
        experiment.Advance(state, 5.5);
        const auto first = experiment.BlindSceneSample();
        VRR_CHECK(first && first->practice);
        if (!first) return;
        const auto seedA = experiment.BlindHitchSeed();
        const auto arm = experiment.BlindHitchArmSeed();
        experiment.Advance(state, 7.5);
        const auto atA = experiment.BlindSceneSample();
        VRR_CHECK(atA.has_value());
        experiment.Advance(state, 7.5 + duration);
        experiment.Advance(state, 10.0 + duration);
        experiment.Advance(state, 13.0 + duration);
        const auto second = experiment.BlindSceneSample();
        VRR_CHECK(second && experiment.BlindHitchSeed() != seedA && experiment.BlindHitchArmSeed() == arm);
        if (!second || !atA) return;
        VRR_CHECK_NEAR(second->practiceTarget.head.z, first->practiceTarget.head.z, 1e-12);
        experiment.Advance(state, 15.0 + duration);
        const auto atB = experiment.BlindSceneSample();
        VRR_CHECK(atB && (atA->practiceTarget.head.x != atB->practiceTarget.head.x ||
            atA->practiceTarget.velocity.x != atB->practiceTarget.velocity.x));
        experiment.Apply(state, {.abortBlind = true, .blindStopReason = MissingReason::FocusLost}, 15.1 + duration);
        const auto log = experiment.LockedBlindLog();
        VRR_CHECK(log.locked && !log.trials.empty() && log.trials.front().missing == MissingReason::LateFrame);
        VRR_CHECK(std::count_if(log.trials.begin(), log.trials.end(), [](const auto& t) {
            return t.assignment.kind == TrialKind::NoTarget;
        }) == 2);
    }
}

VRR_TEST(motion_experiment, cover_peek_mid_frame_click_uses_play_start_qpc) {
    uint64_t fixture = 6701;
    TrialAssignment first;
    do {
        first = Counterbalance({19, 2}, static_cast<uint32_t>(SplitMix64(fixture))).assignments.front();
        if (first.kind == TrialKind::Comparison) break;
        ++fixture;
    } while (true);
    const auto family = MotionPairSeed(kDemoMotionSeed, 0) ^ SplitMix64(fixture + 1);
    const auto stratum = SplitMix64(family);
    const auto depth = kPracticeDepths[stratum % kPracticeDepths.size()];
    const auto plan = BuildPractice({PathKind::CoverPeek, depth, (stratum >> 63) ? 1 : -1, false, false, 8},
                                    ActiveSegmentSeed(family, first.testFirst ? 1u : 0u));
    VRR_CHECK(plan.firstSilhouette && plan.firstCenter);
    if (!plan.firstSilhouette || !plan.firstCenter) return;

    constexpr uint64_t hz = 1'000'000'000;
    constexpr TimeNs start = 5'500'000'000;
    constexpr TimeNs step = 50'000'000;
    const auto playAt = [&](TimeNs shotTime) {
        MotionExperiment experiment(540.0);
        experiment.SetBlindFixtureSeed(fixture);
        MotionState state;
        state.blind.cameraMode = BlindCameraMode::CoverPeek;
        experiment.Apply(state, {.startBlind = true}, 0);
        experiment.Advance(state, 2.5, 2'500'000'000);
        experiment.Advance(state, Seconds(start), start);
        VRR_CHECK(state.blind.phase == BlindPhase::PlayA);
        const auto prevCut = start + shotTime - step / 2;
        for (auto cut = start + step; cut < prevCut; cut += step) experiment.Advance(state, Seconds(cut), cut);
        experiment.Advance(state, Seconds(prevCut), prevCut);
        const auto shot = SamplePractice(plan, shotTime);
        const auto look = ComputeCameraLookAtPoint(plan.eye.x, plan.eye.z, shot.practiceTarget.head, plan.eye.y);
        const auto dx = static_cast<int32_t>(std::lround(look.yawDeg / (state.score.sensitivity * kCs2DefaultMYaw)));
        const auto dy = static_cast<int32_t>(std::lround(-look.pitchDeg / (state.score.sensitivity * kCs2DefaultMPitch)));
        const auto ray = AimFromAngles(plan.eye, dx * state.score.sensitivity * kCs2DefaultMYaw,
                                      -dy * state.score.sensitivity * kCs2DefaultMPitch);
        const auto expected = shotTime >= *plan.firstSilhouette && EvaluateShot(shot, ray) == ShotResult::Hit;
        if (expected) {
            // Subtracting the half-step from the previous stimulus time is a full frame early.
            const auto early = shotTime - step;
            VRR_CHECK(early < *plan.firstSilhouette || EvaluateShot(SamplePractice(plan, early), ray) != ShotResult::Hit);
        }
        PacketBatch batch;
        batch.cut = prevCut + step;
        batch.active = true;
        batch.generation = 1;
        batch.quality = PerPacket;
        batch.packets.push_back({.tick = prevCut + step / 2, .dx = dx, .dy = dy, .buttons = 1});
        experiment.ReadPackets(state, batch, hz, true); // same order as the live frame
        for (auto cut = batch.cut; state.blind.phase == BlindPhase::PlayA && cut <= start + 5'100'000'000; cut += step)
            experiment.Advance(state, Seconds(cut), cut);
        experiment.Apply(state, {.abortBlind = true}, 11.0);
        const auto& trial = experiment.BlindTrials().front();
        VRR_CHECK(trial.metricA && (*trial.metricA == 1) == expected && trial.lateFrames == 0);
        return expected;
    };
    VRR_CHECK(!playAt(*plan.firstSilhouette - 2'000'000));
    VRR_CHECK(playAt(*plan.firstCenter + 2'000'000));
}
