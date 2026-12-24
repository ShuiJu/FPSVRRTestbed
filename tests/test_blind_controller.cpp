#include "TestHarness.hpp"
#include "vrr/core/BlindTestController.hpp"

#include <cmath>
#include <cstdio>
#include <set>
#include <vector>

using namespace vrr::core;

VRR_TEST(blind_controller, exact_binomial_reference_values) {
    const BinomialTestResult r18 = ComputeExactBinomialTest(18, 24);
    std::printf("  18/24: oneSided=%.9f twoSided=%.9f\n", r18.oneSidedP, r18.twoSidedP);
    VRR_CHECK_NEAR(r18.oneSidedP, 0.01132789, 1e-5);
    VRR_CHECK_NEAR(r18.twoSidedP, 0.02265578, 1e-5);
    VRR_CHECK(r18.significantTwoSided05);

    const BinomialTestResult r21 = ComputeExactBinomialTest(21, 30);
    std::printf("  21/30: oneSided=%.9f twoSided=%.9f\n", r21.oneSidedP, r21.twoSidedP);
    VRR_CHECK_NEAR(r21.oneSidedP, 0.02138697, 1e-5);
    VRR_CHECK_NEAR(r21.twoSidedP, 0.04277395, 1e-5);
    VRR_CHECK(r21.significantTwoSided05);

    const BinomialTestResult r17 = ComputeExactBinomialTest(17, 24);
    std::printf("  17/24: oneSided=%.9f twoSided=%.9f\n", r17.oneSidedP, r17.twoSidedP);
    VRR_CHECK_NEAR(r17.oneSidedP, 0.03195733, 1e-5);
    VRR_CHECK_NEAR(r17.twoSidedP, 0.06391466, 1e-5);
    VRR_CHECK(!r17.significantTwoSided05);

    // Edge cases.
    const BinomialTestResult r0 = ComputeExactBinomialTest(0, 10);
    VRR_CHECK_NEAR(r0.oneSidedP, 1.0, 1e-9);
    VRR_CHECK_NEAR(r0.twoSidedP, 2.0 / 1024.0, 1e-9);
    const BinomialTestResult rEmpty = ComputeExactBinomialTest(0, 0);
    VRR_CHECK_NEAR(rEmpty.twoSidedP, 1.0, 1e-12);
    VRR_CHECK_NEAR(rEmpty.accuracy, 0.0, 1e-12);
    const BinomialTestResult rAll = ComputeExactBinomialTest(12, 12);
    VRR_CHECK_NEAR(rAll.oneSidedP, 1.0 / 4096.0, 1e-9);
    VRR_CHECK_NEAR(rAll.twoSidedP, 2.0 / 4096.0, 1e-9);
}

VRR_TEST(blind_controller, dprime_monotone_and_finite) {
    double prev = -1e9;
    for (int k = 0; k <= 24; ++k) {
        const double d = ComputeDPrime2AFC(k, 24);
        VRR_CHECK(std::isfinite(d));
        VRR_CHECK(d > prev);
        prev = d;
    }
    const double d0 = ComputeDPrime2AFC(0, 24);
    const double d12 = ComputeDPrime2AFC(12, 24);
    const double d24 = ComputeDPrime2AFC(24, 24);
    std::printf("  d': 0/24=%.4f 12/24=%.4f 24/24=%.4f\n", d0, d12, d24);
    VRR_CHECK(std::isfinite(d0) && std::isfinite(d24));
    VRR_CHECK_NEAR(d12, 0.0, 0.08);
    VRR_CHECK(d0 < -1.5);
    VRR_CHECK(d24 > 1.5);
    VRR_CHECK(std::isfinite(ComputeDPrime2AFC(0, 0)));
}

VRR_TEST(blind_controller, linear_regression_exact) {
    std::vector<double> x = {0.0, 1.0, 2.0, 3.0, 4.0};
    std::vector<double> y = {1.0, 3.0, 5.0, 7.0, 9.0};
    const LinearRegressionResult r = ComputeLinearRegression(x, y);
    VRR_CHECK_NEAR(r.slope, 2.0, 1e-12);
    VRR_CHECK_NEAR(r.intercept, 1.0, 1e-12);
    VRR_CHECK_NEAR(r.r, 1.0, 1e-12);
    VRR_CHECK_NEAR(r.rSquared, 1.0, 1e-12);

    // Negative linear relation.
    std::vector<double> yn = {9.0, 7.0, 5.0, 3.0, 1.0};
    const LinearRegressionResult rn = ComputeLinearRegression(x, yn);
    VRR_CHECK_NEAR(rn.slope, -2.0, 1e-12);
    VRR_CHECK_NEAR(rn.intercept, 9.0, 1e-12);
    VRR_CHECK_NEAR(rn.r, -1.0, 1e-12);
    VRR_CHECK_NEAR(rn.rSquared, 1.0, 1e-12);

    // Degenerate: constant y.
    std::vector<double> yc = {5.0, 5.0, 5.0, 5.0, 5.0};
    const LinearRegressionResult rc = ComputeLinearRegression(x, yc);
    VRR_CHECK_NEAR(rc.slope, 0.0, 1e-12);
    VRR_CHECK_NEAR(rc.intercept, 5.0, 1e-12);
    VRR_CHECK(ComputeLinearRegression({1.0}, {1.0}).slope == 0.0);
}

VRR_TEST(blind_controller, catch_trial_ratio_and_shuffle) {
    BlindTestController ctrl;
    ctrl.ConfigureSession(BlindProtocol::TwoAFC, 24, SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOff_Tearing,
                          StabilityPreset::TightJitter, 42u);
    const auto& trials = ctrl.GetTrials();
    int catchCount = 0, vrrA = 0;
    for (const auto& t : trials) {
        if (t.isCatchTrial) {
            ++catchCount;
            VRR_CHECK(t.modeA == t.modeB);
            VRR_CHECK(t.modeA == SyncMode::VRR_VSyncOn);
        } else {
            if (t.vrrIsA) ++vrrA;
            VRR_CHECK(t.modeA != t.modeB);
            // Exactly one side is VRR.
            VRR_CHECK((t.modeA == SyncMode::VRR_VSyncOn) != (t.modeB == SyncMode::VRR_VSyncOn));
        }
    }
    std::printf("  real=24: total=%zu catch=%d ratio=%.3f vrrIsA=%d\n", trials.size(), catchCount,
                static_cast<double>(catchCount) / static_cast<double>(trials.size()), vrrA);
    VRR_CHECK(trials.size() == 30);
    VRR_CHECK(catchCount == 6);
    VRR_CHECK_NEAR(static_cast<double>(catchCount) / trials.size(), 0.20, 1e-9);
    VRR_CHECK(vrrA > 4 && vrrA < 20); // randomized order, not all same

    // 20 real -> 5 catch, 25 total.
    ctrl.ConfigureSession(BlindProtocol::ABX, 20, SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOn,
                          StabilityPreset::WideTail, 7u);
    int c2 = 0;
    for (const auto& t : ctrl.GetTrials()) {
        if (t.isCatchTrial) ++c2;
    }
    VRR_CHECK(ctrl.GetTrials().size() == 25);
    VRR_CHECK(c2 == 5);
}

VRR_TEST(blind_controller, twoafc_state_machine_mask_enforced) {
    BlindTestController ctrl;
    ctrl.ConfigureSession(BlindProtocol::TwoAFC, 3, SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOff_Tearing,
                          StabilityPreset::TightJitter, 42u);
    VRR_CHECK(ctrl.GetPhase() == BlindPhase::Idle);
    VRR_CHECK(ctrl.GetTrials().size() == 4); // 3 real + 1 catch

    const double stimulusSec = 0.5;
    int trialCount = 0;
    while (ctrl.StartNextTrial()) {
        ++trialCount;
        // Must start in MaskA with full 2.5 s remaining.
        VRR_CHECK(ctrl.GetPhase() == BlindPhase::MaskA);
        VRR_CHECK_NEAR(ctrl.GetPhaseRemainingSec(), 2.5, 1e-12);

        // Track every phase transition; verify every Play phase is immediately preceded by a full 2.5 s mask.
        struct Step {
            BlindPhase phase;
            double duration;
        };
        std::vector<Step> seq;
        bool inResponse = false;
        for (int guard = 0; guard < 1000 && !inResponse; ++guard) {
            const BlindPhase ph = ctrl.GetPhase();
            const double rem = ctrl.GetPhaseRemainingSec();
            seq.push_back({ph, rem});
            if (ph == BlindPhase::AwaitResponse) {
                inResponse = true;
                break;
            }
            // Advance exactly to the end of the current phase.
            ctrl.AdvancePhase(rem, stimulusSec);
        }
        VRR_CHECK(inResponse);
        // Verify sequence structure: MaskA, PlayA, MaskB, PlayB, AwaitResponse.
        VRR_CHECK(seq.size() == 5);
        VRR_CHECK(seq[0].phase == BlindPhase::MaskA && std::abs(seq[0].duration - 2.5) < 1e-12);
        VRR_CHECK(seq[1].phase == BlindPhase::PlayA && std::abs(seq[1].duration - stimulusSec) < 1e-12);
        VRR_CHECK(seq[2].phase == BlindPhase::MaskB && std::abs(seq[2].duration - 2.5) < 1e-12);
        VRR_CHECK(seq[3].phase == BlindPhase::PlayB && std::abs(seq[3].duration - stimulusSec) < 1e-12);
        VRR_CHECK(seq[4].phase == BlindPhase::AwaitResponse);

        VRR_CHECK(ctrl.SubmitResponse(1, 5, 4));
        // Response only accepted in AwaitResponse.
        VRR_CHECK(!ctrl.SubmitResponse(0));
        VRR_CHECK(ctrl.GetCurrentTrial() != nullptr);
        VRR_CHECK(ctrl.GetCurrentTrial()->answered);
    }
    VRR_CHECK(trialCount == 4);
    VRR_CHECK(ctrl.GetPhase() == BlindPhase::Complete);
    VRR_CHECK(!ctrl.StartNextTrial());

    const BlindAnalysisSummary s = ctrl.Analyze();
    std::printf("  2AFC analysis: total=%d real=%d catch=%d ratio=%.3f acc=%.3f p2=%.4f d'=%.3f biasB=%.3f warn=%d\n",
                s.totalTrials, s.realTrials, s.catchTrials, s.catchRatio, s.binomial.accuracy, s.binomial.twoSidedP,
                s.dPrime, s.orderBiasBRatio, s.orderBiasWarning ? 1 : 0);
    VRR_CHECK(s.totalTrials == 4);
    VRR_CHECK(s.realTrials == 3);
    VRR_CHECK(s.catchTrials == 1);
    VRR_CHECK_NEAR(s.catchRatio, 0.25, 1e-9);
}

VRR_TEST(blind_controller, abx_state_machine_with_maskx) {
    BlindTestController ctrl;
    ctrl.ConfigureSession(BlindProtocol::ABX, 4, SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOn,
                          StabilityPreset::TightJitter, 99u);
    VRR_CHECK(ctrl.GetTrials().size() == 5); // 4 real + 1 catch
    const double stimulusSec = 0.25;
    int trialCount = 0;
    while (ctrl.StartNextTrial()) {
        ++trialCount;
        VRR_CHECK(ctrl.GetPhase() == BlindPhase::MaskA);
        struct Step {
            BlindPhase phase;
            double duration;
            bool fullMask;
        };
        std::vector<Step> seq;
        bool inResponse = false;
        for (int guard = 0; guard < 1000 && !inResponse; ++guard) {
            const BlindPhase ph = ctrl.GetPhase();
            const double rem = ctrl.GetPhaseRemainingSec();
            seq.push_back({ph, rem, ph == BlindPhase::MaskA || ph == BlindPhase::MaskB || ph == BlindPhase::MaskX
                                            ? std::abs(rem - 2.5) < 1e-12
                                            : false});
            if (ph == BlindPhase::AwaitResponse) {
                inResponse = true;
                break;
            }
            ctrl.AdvancePhase(rem, stimulusSec);
        }
        VRR_CHECK(inResponse);
        VRR_CHECK(seq.size() == 7);
        VRR_CHECK(seq[0].phase == BlindPhase::MaskA && seq[0].fullMask);
        VRR_CHECK(seq[1].phase == BlindPhase::PlayA);
        VRR_CHECK(seq[2].phase == BlindPhase::MaskB && seq[2].fullMask);
        VRR_CHECK(seq[3].phase == BlindPhase::PlayB);
        VRR_CHECK(seq[4].phase == BlindPhase::MaskX && seq[4].fullMask);
        VRR_CHECK(seq[5].phase == BlindPhase::PlayX);
        VRR_CHECK(seq[6].phase == BlindPhase::AwaitResponse);
        // Every Play phase immediately preceded by a full 2.5 s mask.
        for (size_t i = 1; i < seq.size(); ++i) {
            if (seq[i].phase == BlindPhase::PlayA || seq[i].phase == BlindPhase::PlayB ||
                seq[i].phase == BlindPhase::PlayX) {
                const auto prev = seq[i - 1];
                const bool isMask = prev.phase == BlindPhase::MaskA || prev.phase == BlindPhase::MaskB ||
                                    prev.phase == BlindPhase::MaskX;
                VRR_CHECK(isMask && prev.fullMask);
            }
        }
        VRR_CHECK(ctrl.SubmitResponse(0, 3, 3));
    }
    VRR_CHECK(trialCount == 5);
    VRR_CHECK(ctrl.GetPhase() == BlindPhase::Complete);
    const BlindAnalysisSummary s = ctrl.Analyze();
    VRR_CHECK(s.totalTrials == 5);
    VRR_CHECK(s.realTrials == 4);
    VRR_CHECK(s.catchTrials == 1);
}

VRR_TEST(blind_controller, large_dt_advance_and_response_validation) {
    BlindTestController ctrl;
    ctrl.ConfigureSession(BlindProtocol::TwoAFC, 2, SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOn,
                          StabilityPreset::TightJitter, 5u);
    VRR_CHECK(ctrl.StartNextTrial());
    // Jump across MaskA(2.5) + PlayA(1.0) in one call -> should land in MaskB.
    ctrl.AdvancePhase(3.5, 1.0);
    VRR_CHECK(ctrl.GetPhase() == BlindPhase::MaskB);
    // Invalid response indices rejected.
    VRR_CHECK(!ctrl.SubmitResponse(0));
    VRR_CHECK(!ctrl.SubmitResponse(2));
    VRR_CHECK(!ctrl.SubmitResponse(-1));
    // Finish trial.
    ctrl.AdvancePhase(2.5, 1.0);
    VRR_CHECK(ctrl.GetPhase() == BlindPhase::PlayB);
    ctrl.AdvancePhase(1.0, 1.0);
    VRR_CHECK(ctrl.GetPhase() == BlindPhase::AwaitResponse);
    VRR_CHECK(ctrl.SubmitResponse(0, 7, 1));
    // Extra advance in AwaitResponse does nothing.
    ctrl.AdvancePhase(5.0, 1.0);
    VRR_CHECK(ctrl.GetPhase() == BlindPhase::AwaitResponse);
    const TrialSpec* t = ctrl.GetCurrentTrial();
    VRR_CHECK(t != nullptr && t->answered && t->ratingA == 7 && t->ratingB == 1);
}

VRR_TEST(blind_controller, experiment_presets_for_displays) {
    const double hzs[4] = {240.0, 360.0, 480.0, 540.0};
    const double expectedStd[4] = {150.0, 220.0, 300.0, 340.0};
    for (int i = 0; i < 4; ++i) {
        const auto presets = CreateExperimentPresetsForDisplay(hzs[i]);
        std::printf("  display %.0f Hz: presets=%zu standardAvg=%.1f\n", hzs[i], presets.size(),
                    presets.empty() ? 0.0 : presets[0].envelope.standardAvgFpsForHz);
        VRR_CHECK(presets.size() == 5);
        if (presets.size() != 5) continue;
        // All five ExperimentIds present in order.
        for (int e = 0; e < 5; ++e) {
            VRR_CHECK(static_cast<int>(presets[static_cast<size_t>(e)].id) == e);
            VRR_CHECK_NEAR(presets[static_cast<size_t>(e)].displayHz, hzs[i], 1e-12);
            VRR_CHECK(!presets[static_cast<size_t>(e)].name.empty());
            VRR_CHECK(presets[static_cast<size_t>(e)].targetAvgFps > 0.0);
            VRR_CHECK_NEAR(presets[static_cast<size_t>(e)].envelope.standardAvgFpsForHz, expectedStd[i], 1e-12);
        }
        VRR_CHECK(presets[0].stability == StabilityPreset::Perfect);
        VRR_CHECK(presets[4].gpuBound);
        VRR_CHECK(presets[3].allowHitch);
    }
}
