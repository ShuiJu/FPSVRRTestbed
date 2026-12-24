#include "TestHarness.hpp"
#include "vrr/app/MotionExperiment.hpp"

#include <algorithm>
#include <filesystem>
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
