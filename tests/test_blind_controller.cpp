#include "TestHarness.hpp"
#include "vrr/core/BlindTestController.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <nlohmann/json.hpp>
#include <map>
#include <string>
#include <string_view>
#include <utility>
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
    VRR_CHECK(ctrl.GetTrials().empty());
    ctrl.Abort(MissingReason::Cancelled);
    const auto& trials = ctrl.GetTrials();
    int catchCount = 0, vrrA = 0;
    for (const auto& t : trials) {
        if (t.isCatchTrial) {
            ++catchCount;
            VRR_CHECK(t.modeA == t.modeB);
            VRR_CHECK(t.modeA == (t.vrrIsA ? SyncMode::VRR_VSyncOn : SyncMode::Fixed_VSyncOff_Tearing));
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
    VRR_CHECK_NEAR(static_cast<double>(catchCount) / static_cast<double>(trials.size()), 0.20, 1e-9);
    VRR_CHECK(vrrA > 4 && vrrA < 20); // randomized order, not all same

    // 20 real -> 5 catch, 25 total.
    ctrl.ConfigureSession(BlindProtocol::ABX, 20, SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOn,
                          StabilityPreset::WideTail, 7u);
    ctrl.Abort(MissingReason::Cancelled);
    int c2 = 0;
    for (const auto& t : ctrl.GetTrials()) {
        if (t.isCatchTrial) ++c2;
    }
    VRR_CHECK(ctrl.GetTrials().size() == 25);
    VRR_CHECK(c2 == 5);
}

namespace {

void CheckSegmentPhases(BlindTestController& ctrl, BlindPhase mask, BlindPhase countdown, BlindPhase play,
                        double stimulusSec) {
    VRR_CHECK(ctrl.GetPhase() == mask);
    VRR_CHECK(!BlindTestController::IsCountdownPhase(ctrl.GetPhase()));
    VRR_CHECK_NEAR(ctrl.GetPhaseRemainingSec(), 2.5, 1e-12);
    ctrl.AdvancePhase(2.5, stimulusSec);
    VRR_CHECK(ctrl.GetPhase() == countdown);
    VRR_CHECK(BlindTestController::IsCountdownPhase(ctrl.GetPhase()));
    VRR_CHECK_NEAR(ctrl.GetPhaseRemainingSec(), 3.0, 1e-12);
    VRR_CHECK(!ctrl.SubmitResponse(0));
    ctrl.AdvancePhase(3.0, stimulusSec);
    VRR_CHECK(ctrl.GetPhase() == play);
    VRR_CHECK(!BlindTestController::IsCountdownPhase(ctrl.GetPhase()));
    VRR_CHECK_NEAR(ctrl.GetPhaseRemainingSec(), stimulusSec, 1e-12);
    ctrl.AdvancePhase(stimulusSec, stimulusSec);
}

} // namespace

VRR_TEST(blind_controller, twoafc_state_machine_mask_enforced) {
    BlindTestController ctrl;
    ctrl.ConfigureSession(BlindProtocol::TwoAFC, 3, SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOff_Tearing,
                          StabilityPreset::TightJitter, 42u);
    VRR_CHECK(ctrl.GetPhase() == BlindPhase::Idle);
    VRR_CHECK(ctrl.GetTrials().empty() && ctrl.IsPractice());

    const double stimulusSec = 0.5;
    int trialCount = 0;
    while (ctrl.StartNextTrial()) {
        ++trialCount;
        CheckSegmentPhases(ctrl, BlindPhase::MaskA, BlindPhase::CountdownA, BlindPhase::PlayA, stimulusSec);
        CheckSegmentPhases(ctrl, BlindPhase::MaskB, BlindPhase::CountdownB, BlindPhase::PlayB, stimulusSec);
        VRR_CHECK(ctrl.GetPhase() == BlindPhase::AwaitResponse);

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
    VRR_CHECK(ctrl.GetTrials().empty() && ctrl.IsPractice());
    const double stimulusSec = 0.25;
    int trialCount = 0;
    while (ctrl.StartNextTrial()) {
        ++trialCount;
        CheckSegmentPhases(ctrl, BlindPhase::MaskA, BlindPhase::CountdownA, BlindPhase::PlayA, stimulusSec);
        CheckSegmentPhases(ctrl, BlindPhase::MaskB, BlindPhase::CountdownB, BlindPhase::PlayB, stimulusSec);
        CheckSegmentPhases(ctrl, BlindPhase::MaskX, BlindPhase::CountdownX, BlindPhase::PlayX, stimulusSec);
        VRR_CHECK(ctrl.GetPhase() == BlindPhase::AwaitResponse);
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
    // A long hitch consumes only the current phase.
    ctrl.AdvancePhase(6.5, 1.0);
    VRR_CHECK(ctrl.GetPhase() == BlindPhase::CountdownA);
    // Invalid response indices rejected.
    VRR_CHECK(!ctrl.SubmitResponse(0));
    VRR_CHECK(!ctrl.SubmitResponse(2));
    VRR_CHECK(!ctrl.SubmitResponse(-1));
    // Finish trial.
    for (int i = 0; i < 4; ++i) ctrl.AdvancePhase(100.0, 1.0);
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

VRR_TEST(blind_controller, export_csv_and_json_with_special_strings_and_non_finite) {
    BlindTestController ctrl;
    const uint32_t seed = 0x12345678u;
    ctrl.ConfigureSession(BlindProtocol::ABX, 2, SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOn,
                          StabilityPreset::TightJitter, seed);
    int completedTrials = 0;
    while (ctrl.StartNextTrial()) {
        ++completedTrials;
        for (int guard = 0; guard < 100 && ctrl.GetPhase() != BlindPhase::AwaitResponse; ++guard) {
            ctrl.AdvancePhase(ctrl.GetPhaseRemainingSec(), 1.0);
        }
        VRR_CHECK(ctrl.GetPhase() == BlindPhase::AwaitResponse);
        VRR_CHECK(ctrl.SubmitResponse(0, 5, 2));
    }
    VRR_CHECK(completedTrials == 3); // 2 real (25% catches -> 1 catch)
    VRR_CHECK(ctrl.GetPhase() == BlindPhase::Complete);
    const auto trials = ctrl.GetTrials();
    const auto summary = ctrl.Analyze();

    BlindSessionExportMeta meta;
    meta.protocol = BlindProtocol::ABX;
    meta.seed = seed;
    meta.displayHz = std::numeric_limits<double>::quiet_NaN();
    meta.stimulusDurationSec = 8.0;
    meta.presetName = "预设,含\"引号\"与中文";
    meta.useImportedWaveform = true;
    meta.waveformSource = "样本, \"A\"\n第二行";
    meta.importedRawReplay = true;
    meta.importedAvgFps = std::numeric_limits<double>::infinity();
    meta.useTargetLock = true;
    meta.targetLabel = "近距移动靶（5 m）";
    meta.targetSpeedScale = 1.25;

    const std::string csv = FormatBlindSessionCsv(trials, summary, meta);
    const std::string header = csv.substr(0, csv.find('\n'));
    VRR_CHECK(header.rfind("trial_index,is_catch_trial,vrr_is_a,", 0) == 0);
    VRR_CHECK(header.find("order_bias_warning") != std::string::npos);
    // Two trial rows with one embedded newline in waveformSource (plus header).
    size_t newlineCount = 0;
    for (char c : csv) {
        if (c == '\n') ++newlineCount;
    }
    // Header + 3 rows, each row repeats the escaped waveformSource with its embedded newline.
    VRR_CHECK(trials.size() == 3);
    VRR_CHECK(newlineCount == 7);
    VRR_CHECK(csv.find("\"预设,含\"\"引号\"\"与中文\"") != std::string::npos);
    VRR_CHECK(csv.find("\"样本, \"\"A\"\"\n第二行\"") != std::string::npos);
    VRR_CHECK(csv.find("近距移动靶（5 m）") != std::string::npos);
    const std::string lowerCsv = [&] {
        std::string s = csv;
        for (char& c : s) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        return s;
    }();
    VRR_CHECK(lowerCsv.find("nan") == std::string::npos);
    VRR_CHECK(lowerCsv.find("inf") == std::string::npos);

    const std::string jsonText = FormatBlindSessionJson(trials, summary, meta);
    nlohmann::json parsed;
    try {
        parsed = nlohmann::json::parse(jsonText);
    } catch (const std::exception& e) {
        std::printf("  JSON parse failed: %s\n", e.what());
        VRR_CHECK(false);
        return;
    }
    VRR_CHECK(parsed["meta"]["protocol"] == "ABX");
    VRR_CHECK(parsed["meta"]["seed"] == seed);
    VRR_CHECK(parsed["meta"]["displayHz"].is_null());
    VRR_CHECK(parsed["meta"]["importedAvgFps"].is_null());
    VRR_CHECK(parsed["meta"]["presetName"] == meta.presetName);
    VRR_CHECK(parsed["meta"]["waveformSource"] == meta.waveformSource);
    VRR_CHECK(parsed["meta"]["useTargetLock"] == true);
    VRR_CHECK(parsed["meta"]["targetLabel"] == "近距移动靶（5 m）");
    VRR_CHECK_NEAR(parsed["meta"]["targetSpeedScale"].get<double>(), 1.25, 1e-12);
    VRR_CHECK(parsed["summary"]["totalTrials"] == summary.totalTrials);
    VRR_CHECK(parsed["summary"]["realTrials"] == summary.realTrials);
    VRR_CHECK(parsed["summary"]["catchTrials"] == summary.catchTrials);
    VRR_CHECK(parsed["summary"]["binomialTrials"] == 2 && parsed["summary"]["accuracy"].is_number() && summary.practice);
    VRR_CHECK(parsed["trials"].is_array() && parsed["trials"].size() == trials.size());
    for (size_t i = 0; i < trials.size(); ++i) {
        const auto& jt = parsed["trials"][i];
        VRR_CHECK(jt["trialIndex"] == trials[i].trialIndex);
        VRR_CHECK(jt["isCatchTrial"] == trials[i].isCatchTrial);
        VRR_CHECK(jt["vrrIsA"] == trials[i].vrrIsA);
        VRR_CHECK(jt["answered"] == trials[i].answered);
        VRR_CHECK(jt["chosenIndex"] == trials[i].chosenIndex);
        VRR_CHECK(jt["choseVrrOrCorrect"] == trials[i].choseVrrOrCorrect);
        VRR_CHECK(jt["ratingA"] == trials[i].ratingA);
        VRR_CHECK(jt["ratingB"] == trials[i].ratingB);
        if (!trials[i].isCatchTrial && trials[i].vrrIsA) {
            VRR_CHECK(jt["modeA"] == "VRR_VSyncOn");
        } else if (!trials[i].isCatchTrial) {
            VRR_CHECK(jt["modeB"] == "VRR_VSyncOn");
        }
        if (trials[i].isCatchTrial) {
            VRR_CHECK(jt["modeA"] == jt["modeB"] && jt["modeB"] == jt["modeX"]);
        } else {
            VRR_CHECK(jt["modeX"] == jt["modeA"] || jt["modeX"] == jt["modeB"]);
        }
    }
}

namespace {

std::vector<std::vector<std::string>> ReadCsv(std::string_view csv) {
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> row;
    std::string field;
    bool quoted = false;
    for (size_t i = 0; i < csv.size(); ++i) {
        const char c = csv[i];
        if (c == '"') {
            if (quoted && i + 1 < csv.size() && csv[i + 1] == '"') {
                field += c;
                ++i;
            } else {
                quoted = !quoted;
            }
        } else if (!quoted && (c == ',' || c == '\n')) {
            row.push_back(std::move(field));
            field.clear();
            if (c == '\n') {
                rows.push_back(std::move(row));
                row.clear();
            }
        } else {
            field += c;
        }
    }
    VRR_CHECK(!quoted && row.empty() && field.empty());
    return rows;
}

} // namespace

VRR_TEST(blind_controller, single_flick_export_round_trips_metadata) {
    const std::vector<TrialSpec> trials(1);
    const BlindAnalysisSummary summary;
    BlindSessionExportMeta meta;
    meta.cameraMode = BlindCameraMode::SingleFlick;
    meta.flickTargetLabel = "中距,\"固定靶\"\r\n第二行";
    meta.flickDurationSec = 1.25;
    meta.flickAccelWeight = 4.5;
    meta.flickDecelWeight = 2.25;
    meta.cs2FovDeg = 110.5;
    meta.aspectRatio = "4:3,\"拉伸\"\n备注";

    const auto checkExport = [&](bool finite, const std::vector<TrialSpec>& exportTrials) {
        const auto rows = ReadCsv(FormatBlindSessionCsv(exportTrials, summary, meta));
        VRR_CHECK(rows.size() == 2);
        if (rows.size() != 2) return;
        VRR_CHECK(rows[0].size() == rows[1].size());
        if (rows[0].size() != rows[1].size()) return;
        std::map<std::string, std::string> columns;
        for (size_t i = 0; i < rows[0].size(); ++i) columns.emplace(rows[0][i], rows[1][i]);
        const auto parsed = nlohmann::json::parse(FormatBlindSessionJson(exportTrials, summary, meta));
        const auto& json = parsed.at("meta");
        const std::vector<std::string> expectedTail = {
            "target_faction", "comparison_kind", "test_fps", "ref_fps", "fps_a", "fps_b", "fps_x",
            "shared_sync_mode", "fluctuation_mode", "track_score_a", "track_score_b", "track_score_x",
            "track_on_head_pct_a", "track_on_head_pct_b", "track_on_head_pct_x", "track_rms_err_deg_a",
            "track_rms_err_deg_b", "track_rms_err_deg_x", "mean_score_test", "mean_score_ref", "mean_on_head_pct_test",
            "mean_on_head_pct_ref", "mean_rms_err_deg_test", "mean_rms_err_deg_ref",
            "lock_style", "motion_seed", "lock_version", "pair_seed"
        };
        VRR_CHECK(rows[0].size() == 39 + expectedTail.size());
        VRR_CHECK(rows[0].size() >= expectedTail.size() &&
                  std::equal(expectedTail.rbegin(), expectedTail.rend(), rows[0].rbegin()));
        VRR_CHECK(columns["comparison_kind"] == "sync_mode" && json.at("comparison_kind") == "sync_mode");
        if (exportTrials.empty()) {
            VRR_CHECK(columns.at("fps_a").empty());
            VRR_CHECK(columns.at("track_rms_err_deg_x").empty());
        }
        VRR_CHECK(columns["target_faction"] == meta.targetFaction && json.at("target_faction") == meta.targetFaction);
        VRR_CHECK(columns["camera_mode"] == "single_flick" && json.at("camera_mode") == "single_flick");
        VRR_CHECK(columns["flick_target"] == meta.flickTargetLabel && json.at("flick_target") == meta.flickTargetLabel);
        VRR_CHECK(columns["aspect_ratio"] == meta.aspectRatio && json.at("aspect_ratio") == meta.aspectRatio);
        const auto checkNumber = [&](const char* key, double value) {
            const auto it = columns.find(key);
            VRR_CHECK(it != columns.end() && json.contains(key));
            if (it == columns.end() || !json.contains(key)) return;
            if (finite) {
                const auto& cell = it->second;
                size_t used = 0;
                VRR_CHECK(!cell.empty());
                if (!cell.empty()) VRR_CHECK_NEAR(std::stod(cell, &used), value, 1e-12);
                VRR_CHECK(used == cell.size());
                VRR_CHECK_NEAR(json.at(key).get<double>(), value, 1e-12);
            } else {
                VRR_CHECK(it->second.empty() && json.at(key).is_null());
            }
        };
        checkNumber("flick_duration_sec", meta.flickDurationSec);
        checkNumber("flick_accel_weight", meta.flickAccelWeight);
        checkNumber("flick_decel_weight", meta.flickDecelWeight);
        checkNumber("cs2_fov_deg", meta.cs2FovDeg);
    };
    VRR_CHECK(meta.targetFaction == "ct");
    checkExport(true, {}); // Default faction in the metadata-only CSV row.
    meta.targetFaction = "t";
    checkExport(true, trials);
    meta.targetFaction = "t,\"quoted\"\r\nvalue";
    meta.flickDurationSec = std::numeric_limits<double>::quiet_NaN();
    meta.flickAccelWeight = std::numeric_limits<double>::infinity();
    meta.flickDecelWeight = -std::numeric_limits<double>::infinity();
    meta.cs2FovDeg = std::numeric_limits<double>::quiet_NaN();
    checkExport(false, trials);
}

namespace {

std::map<std::string, std::string> CsvColumns(const std::vector<std::vector<std::string>>& rows, size_t row) {
    VRR_CHECK(row < rows.size() && rows[0].size() == rows[row].size());
    std::map<std::string, std::string> columns;
    if (row < rows.size() && rows[0].size() == rows[row].size()) {
        for (size_t i = 0; i < rows[0].size(); ++i) columns.emplace(rows[0][i], rows[row][i]);
    }
    return columns;
}

void CheckExportNumber(const std::map<std::string, std::string>& columns, const nlohmann::json& object,
                       const char* key, double value) {
    const auto& cell = columns.at(key);
    const auto& jsonVal = object.at(key);
    if (std::isfinite(value)) {
        size_t used = 0;
        VRR_CHECK_NEAR(std::stod(cell, &used), value, 1e-12);
        VRR_CHECK(used == cell.size());
        VRR_CHECK_NEAR(jsonVal.get<double>(), value, 1e-12);
    } else {
        VRR_CHECK(cell.empty() && jsonVal.is_null());
    }
}

} // namespace

VRR_TEST(blind_controller, frame_rate_comparison_2afc_and_abx) {
    for (const BlindProtocol protocol : {BlindProtocol::TwoAFC, BlindProtocol::ABX}) {
        BlindTestController ctrl;
        constexpr auto sharedSync = SyncMode::Fixed_VSyncOff_Tearing;
        ctrl.ConfigureFrameRateSession(protocol, 24, sharedSync, 1500.0, 20.0, StabilityPreset::TightJitter, 42u);
        VRR_CHECK(ctrl.GetComparisonKind() == BlindComparisonKind::FrameRate);
        VRR_CHECK(ctrl.GetTestFps() == 1000.0 && ctrl.GetReferenceFps() == 30.0);
        int catchCount = 0;
        int xMatchesBCount = 0;
        while (ctrl.StartNextTrial()) {
            const TrialSpec& t = *ctrl.GetCurrentTrial();
            VRR_CHECK(t.modeA == sharedSync && t.modeB == sharedSync && t.modeX == sharedSync);
            if (t.isCatchTrial) {
                ++catchCount;
                VRR_CHECK(t.fpsA == (t.vrrIsA ? 1000.0 : 30.0) && t.fpsA == t.fpsB && t.fpsA == t.fpsX);
            } else {
                VRR_CHECK(t.fpsA == (t.vrrIsA ? 1000.0 : 30.0));
                VRR_CHECK(t.fpsB == (t.vrrIsA ? 30.0 : 1000.0));
                VRR_CHECK(t.fpsX == (t.xMatchesA ? t.fpsA : t.fpsB));
                if (!t.xMatchesA) ++xMatchesBCount;
            }
            while (ctrl.GetPhase() != BlindPhase::AwaitResponse) ctrl.AdvancePhase(30.0, 0.5);
            const bool correctSideIsA = protocol == BlindProtocol::ABX ? t.xMatchesA : t.vrrIsA;
            VRR_CHECK(ctrl.SubmitResponse(!t.isCatchTrial && correctSideIsA ? 0 : 1));
            VRR_CHECK(t.choseVrrOrCorrect);
        }
        VRR_CHECK(catchCount == 6);
        VRR_CHECK(xMatchesBCount > 0);
        const auto summary = ctrl.Analyze();
        VRR_CHECK(summary.binomial.successes == 24 && summary.binomial.trials == 24);

        BlindSessionExportMeta meta;
        meta.protocol = protocol;
        meta.comparisonKind = ctrl.GetComparisonKind();
        meta.testFps = ctrl.GetTestFps();
        meta.referenceFps = ctrl.GetReferenceFps();
        meta.testConditionLabel = "1000 FPS";
        meta.referenceConditionLabel = "30 FPS";
        meta.sharedSyncMode = "tearing";
        meta.fluctuationMode = "tight_jitter";
        const auto& trials = ctrl.GetTrials();
        const auto rows = ReadCsv(FormatBlindSessionCsv(trials, summary, meta));
        const auto json = nlohmann::json::parse(FormatBlindSessionJson(trials, summary, meta));
        VRR_CHECK(rows.size() == trials.size() + 1);
        VRR_CHECK(json.at("trials").size() == trials.size());
        for (size_t i = 0; i < trials.size(); ++i) {
            const auto columns = CsvColumns(rows, i + 1);
            const auto& jm = json.at("meta");
            const auto& jt = json.at("trials").at(i);
            VRR_CHECK(columns.at("comparison_kind") == "frame_rate" && jm.at("comparison_kind") == "frame_rate");
            VRR_CHECK(columns.at("shared_sync_mode") == meta.sharedSyncMode && jm.at("shared_sync_mode") == meta.sharedSyncMode);
            VRR_CHECK(columns.at("fluctuation_mode") == meta.fluctuationMode && jm.at("fluctuation_mode") == meta.fluctuationMode);
            VRR_CHECK(jm.at("test_condition_label") == meta.testConditionLabel);
            VRR_CHECK(jm.at("reference_condition_label") == meta.referenceConditionLabel);
            VRR_CHECK(jt.at("x_matches_a") == trials[i].xMatchesA);
            CheckExportNumber(columns, jm, "test_fps", meta.testFps);
            CheckExportNumber(columns, jm, "ref_fps", meta.referenceFps);
            CheckExportNumber(columns, jt, "fps_a", trials[i].fpsA);
            CheckExportNumber(columns, jt, "fps_b", trials[i].fpsB);
            CheckExportNumber(columns, jt, "fps_x", trials[i].fpsX);
        }
        ctrl.ConfigureSession(protocol, 1, SyncMode::VRR_VSyncOn, sharedSync, StabilityPreset::TightJitter);
        VRR_CHECK(ctrl.GetComparisonKind() == BlindComparisonKind::SyncMode);
        VRR_CHECK(ctrl.GetTestFps() == 0.0 && ctrl.GetReferenceFps() == 0.0);
    }
}

VRR_TEST(blind_controller, head_tracking_metrics_analysis_and_export) {
    const double notANumber = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();
    BlindTestController ctrl;
    ctrl.ConfigureSession(BlindProtocol::ABX, 24, SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOn,
                          StabilityPreset::TightJitter, 99u);
    VRR_CHECK(!ctrl.RecordSegmentTracking(BlindPhase::PlayA, 100.0, 80.0, 1.0));
    VRR_CHECK(!ctrl.Analyze().hasTrackingSummary);
    int tracked = 0;
    bool omittedB = false;
    bool trackedTestAsA = false;
    bool trackedTestAsB = false;
    const auto record = [&](BlindPhase phase, bool isTest) {
        return ctrl.RecordSegmentTracking(phase, isTest ? 100.0 : 50.0, isTest ? 80.0 : 40.0, isTest ? 1.0 : 3.0);
    };
    while (ctrl.StartNextTrial()) {
        const auto& t = *ctrl.GetCurrentTrial();
        // Segment results are submitted after leaving the play phase.
        for (int phase = 0; phase < 3; ++phase) ctrl.AdvancePhase(6.5, 1.0);
        VRR_CHECK(ctrl.GetPhase() == BlindPhase::MaskB);
        VRR_CHECK(!ctrl.RecordSegmentTracking(BlindPhase::CountdownA, 100.0, 80.0, 1.0));
        VRR_CHECK(!ctrl.RecordSegmentTracking(BlindPhase::PlayA, notANumber, 80.0, 1.0));
        VRR_CHECK(!ctrl.RecordSegmentTracking(BlindPhase::PlayA, 100.0, infinity, 1.0));
        VRR_CHECK(!ctrl.RecordSegmentTracking(BlindPhase::PlayA, 100.0, 80.0, -infinity));
        VRR_CHECK(!t.hasTrackingA);
        VRR_CHECK(record(BlindPhase::PlayA, t.vrrIsA));
        for (int phase = 0; phase < 3; ++phase) ctrl.AdvancePhase(6.5, 1.0);
        const bool skipB = !t.isCatchTrial && !omittedB;
        if (skipB) {
            omittedB = true;
        } else if (t.isCatchTrial) {
            VRR_CHECK(ctrl.RecordSegmentTracking(BlindPhase::PlayB, 1000.0, 0.0, 10.0));
        } else {
            VRR_CHECK(record(BlindPhase::PlayB, !t.vrrIsA));
        }
        for (int phase = 0; phase < 3; ++phase) ctrl.AdvancePhase(6.5, 1.0);
        VRR_CHECK(ctrl.RecordSegmentTracking(BlindPhase::PlayX, 500.0, 90.0, 2.0));
        VRR_CHECK(t.hasTrackingA && t.hasTrackingB == !skipB && t.hasTrackingX);
        VRR_CHECK(ctrl.Analyze().trackingRealTrials == 0); // Not yet answered.
        VRR_CHECK(ctrl.SubmitResponse(t.xMatchesA ? 0 : 1));
        if (!skipB && !t.isCatchTrial) {
            ++tracked;
            trackedTestAsA |= t.vrrIsA;
            trackedTestAsB |= !t.vrrIsA;
        }
    }
    VRR_CHECK(omittedB && tracked == 23 && trackedTestAsA && trackedTestAsB);
    auto summary = ctrl.Analyze();
    VRR_CHECK(summary.hasTrackingSummary && summary.trackingRealTrials == 23);
    VRR_CHECK_NEAR(summary.meanScoreTest, 100.0, 1e-12);
    VRR_CHECK_NEAR(summary.meanScoreRef, 50.0, 1e-12);
    VRR_CHECK_NEAR(summary.meanOnHeadPctTest, 80.0, 1e-12);
    VRR_CHECK_NEAR(summary.meanOnHeadPctRef, 40.0, 1e-12);
    VRR_CHECK_NEAR(summary.meanRmsErrDegTest, 1.0, 1e-12);
    VRR_CHECK_NEAR(summary.meanRmsErrDegRef, 3.0, 1e-12);

    auto trials = ctrl.GetTrials();
    BlindSessionExportMeta meta;
    meta.protocol = BlindProtocol::ABX;
    meta.cameraMode = BlindCameraMode::HeadTrack;
    const auto checkExport = [&] {
        const auto rows = ReadCsv(FormatBlindSessionCsv(trials, summary, meta));
        const auto json = nlohmann::json::parse(FormatBlindSessionJson(trials, summary, meta));
        const auto& js = json.at("summary");
        const auto& jt = json.at("trials").at(0);
        const auto columns = CsvColumns(rows, 1);
        const auto& t = trials.front();
        VRR_CHECK(columns.at("camera_mode") == "head_track" && json.at("meta").at("camera_mode") == "head_track");
        VRR_CHECK(js.at("has_tracking_summary") == true && js.at("tracking_real_trials") == 23);
        VRR_CHECK(jt.at("has_tracking_a") == t.hasTrackingA);
        VRR_CHECK(jt.at("has_tracking_b") == t.hasTrackingB);
        VRR_CHECK(jt.at("has_tracking_x") == t.hasTrackingX);
        CheckExportNumber(columns, js, "mean_score_test", summary.meanScoreTest);
        CheckExportNumber(columns, js, "mean_score_ref", summary.meanScoreRef);
        CheckExportNumber(columns, js, "mean_on_head_pct_test", summary.meanOnHeadPctTest);
        CheckExportNumber(columns, js, "mean_on_head_pct_ref", summary.meanOnHeadPctRef);
        CheckExportNumber(columns, js, "mean_rms_err_deg_test", summary.meanRmsErrDegTest);
        CheckExportNumber(columns, js, "mean_rms_err_deg_ref", summary.meanRmsErrDegRef);
        CheckExportNumber(columns, jt, "track_score_a", t.trackScoreA);
        CheckExportNumber(columns, jt, "track_score_b", t.trackScoreB);
        CheckExportNumber(columns, jt, "track_score_x", t.trackScoreX);
        CheckExportNumber(columns, jt, "track_on_head_pct_a", t.trackOnHeadPctA);
        CheckExportNumber(columns, jt, "track_on_head_pct_b", t.trackOnHeadPctB);
        CheckExportNumber(columns, jt, "track_on_head_pct_x", t.trackOnHeadPctX);
        CheckExportNumber(columns, jt, "track_rms_err_deg_a", t.trackRmsErrDegA);
        CheckExportNumber(columns, jt, "track_rms_err_deg_b", t.trackRmsErrDegB);
        CheckExportNumber(columns, jt, "track_rms_err_deg_x", t.trackRmsErrDegX);
        CheckExportNumber(columns, jt, "fps_x", t.fpsX);
        CheckExportNumber(columns, json.at("meta"), "test_fps", meta.testFps);
    };
    checkExport();
    trials.front().trackScoreA = notANumber;
    trials.front().trackOnHeadPctB = infinity;
    trials.front().trackRmsErrDegX = -infinity;
    trials.front().fpsX = notANumber;
    meta.testFps = infinity;
    summary.meanScoreTest = infinity;
    summary.meanRmsErrDegRef = notANumber;
    checkExport();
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

VRR_TEST(blind_controller, motion_seed_is_shared_and_separate_from_order) {
    constexpr uint64_t root = 18446744073709551615ULL;
    BlindTestController first, reordered, changed;
    const auto configure = [](BlindTestController& ctrl, uint32_t order, uint64_t seed) {
        ctrl.ConfigureSession(BlindProtocol::ABX, 24, SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOn,
                              StabilityPreset::TightJitter, order, seed);
    };
    configure(first, 9, root);
    configure(reordered, 43, root);
    configure(changed, 9, root - 1);
    for (auto* ctrl : {&first, &reordered, &changed}) ctrl->Abort(MissingReason::Cancelled);
    VRR_CHECK(first.GetTrials().size() == 30);
    for (size_t i = 0; i < first.GetTrials().size(); ++i) {
        const auto& t = first.GetTrials()[i];
        const auto& differentContent = changed.GetTrials()[i];
        VRR_CHECK(t.pairSeed == MotionPairSeed(root, i) && reordered.GetTrials()[i].pairSeed == t.pairSeed);
        VRR_CHECK(t.pairSeed != differentContent.pairSeed);
        VRR_CHECK(t.modeA == differentContent.modeA && t.modeB == differentContent.modeB &&
                  t.modeX == differentContent.modeX && t.isCatchTrial == differentContent.isCatchTrial);
    }
    BlindSessionExportMeta meta;
    meta.lockStyle = LockStyle::HumanLockV1;
    meta.motionSeed = root;
    meta.lockVersion = kHumanLockVersion;
    const auto json = nlohmann::json::parse(FormatBlindSessionJson(first.GetTrials(), first.Analyze(), meta));
    VRR_CHECK(json.at("meta").at("lock_style") == "HumanLockV1");
    VRR_CHECK(json.at("meta").at("motion_seed").get<uint64_t>() == root);
    VRR_CHECK(json.at("meta").at("lock_version") == kHumanLockVersion);
    VRR_CHECK(json.at("trials").at(0).at("pair_seed").get<uint64_t>() == MotionPairSeed(root));
    const auto rows = ReadCsv(FormatBlindSessionCsv(first.GetTrials(), first.Analyze(), meta));
    VRR_CHECK(rows[1].back() == std::to_string(MotionPairSeed(root)));
}

VRR_TEST(blind_controller, sealed_until_lock_and_preserves_late_abort) {
    BlindTestController ctrl;
    ctrl.ConfigureSession(BlindProtocol::TwoAFC, 8, SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOn,
                          StabilityPreset::TightJitter, 22u, kDemoMotionSeed, 1);
    VRR_CHECK(ctrl.StartNextTrial());
    VRR_CHECK(!ctrl.StartNextTrial() && ctrl.GetTrials().empty() && ctrl.Analyze().totalTrials == 0);
    ctrl.AdvancePhase(100, 1);
    VRR_CHECK(ctrl.PublicView(true).phase == PublicPhase::Countdown);
    ctrl.AdvancePhase(100, 1);
    ctrl.NoteLateFrame();
    ctrl.Abort(MissingReason::FocusLost);
    VRR_CHECK(ctrl.IsLocked() && ctrl.GetTrials().size() == 11);
    VRR_CHECK(ctrl.GetTrials().front().missing == MissingReason::LateFrame && ctrl.GetTrials().front().lateFrames == 1);
    VRR_CHECK(ctrl.GetTrials().back().missing == MissingReason::NotReached);
    VRR_CHECK(!ctrl.SubmitResponse(0) && ctrl.Analyze().missing == 11);
    VRR_CHECK(std::isnan(ctrl.Analyze().dPrime) && std::isnan(ctrl.Analyze().binomial.twoSidedP));
}

VRR_TEST(blind_controller, fixed_rest_does_not_follow_hidden_blocks) {
    BlindTestController ctrl;
    ctrl.ConfigureSession(BlindProtocol::TwoAFC, 25, SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOn,
                          StabilityPreset::TightJitter, 9u);
    ctrl.SetAnonymousSession(1234);
    VRR_CHECK(ctrl.StartNextTrial());
    for (int i = 0; i < 6; ++i) ctrl.AdvancePhase(100, 1);
    VRR_CHECK(ctrl.SubmitResponse(0));
    VRR_CHECK(ctrl.StartNextTrial(true)); // external wall-clock timer, not a block boundary
    const auto view = ctrl.PublicView(false);
    VRR_CHECK(view.phase == PublicPhase::Rest && view.ordinal == 2 && view.remaining == 0 && view.session == 1234);
    ctrl.AdvancePhase(100, 1);
    VRR_CHECK(ctrl.GetPhase() == BlindPhase::MaskA && ctrl.GetPhaseRemainingSec() == 2.5);
    ctrl.AdvancePhase(100, 1);
    VRR_CHECK(ctrl.GetPhase() == BlindPhase::CountdownA && ctrl.GetPhaseRemainingSec() == 3);
}

VRR_TEST(blind_controller, abort_keeps_first_missing_reason_and_marks_future_trials) {
    for (const auto first : {MissingReason::None, MissingReason::LateFrame, MissingReason::DeviceError, MissingReason::FocusLost}) {
        BlindTestController ctrl;
        ctrl.ConfigureSession(BlindProtocol::TwoAFC, 8, SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOn,
                              StabilityPreset::TightJitter, 22u);
        VRR_CHECK(ctrl.StartNextTrial());
        ctrl.AdvancePhase(2.5, 1);
        ctrl.AdvancePhase(3, 1);
        if (first != MissingReason::None) {
            if (first == MissingReason::LateFrame) ctrl.NoteLateFrame();
            else ctrl.NoteMissing(first);
            ctrl.NoteDeviceError();
            ctrl.NoteLateFrame();
        }
        ctrl.Abort(MissingReason::Cancelled);
        const auto& trials = ctrl.GetTrials();
        VRR_CHECK(trials.front().missing == (first == MissingReason::None ? MissingReason::Cancelled : first));
        for (std::size_t i = 1; i < trials.size(); ++i) VRR_CHECK(trials[i].missing == MissingReason::NotReached);
    }
}

VRR_TEST(blind_controller, quick_4_trial_direct_results) {
    for (const BlindProtocol protocol : {BlindProtocol::TwoAFC, BlindProtocol::ABX}) {
        BlindTestController ctrl;
        ctrl.ConfigureSession(protocol, 4, SyncMode::VRR_VSyncOn, SyncMode::Fixed_VSyncOn,
                              StabilityPreset::TightJitter, 17u, kDemoMotionSeed, 0, false);
        VRR_CHECK(ctrl.IsPractice());
        int count = 0;
        while (ctrl.StartNextTrial()) {
            ++count;
            while (ctrl.GetPhase() != BlindPhase::AwaitResponse) ctrl.AdvancePhase(30.0, 0.5);
            const auto& t = *ctrl.GetCurrentTrial();
            VRR_CHECK(!t.isCatchTrial);
            const bool pickA = protocol == BlindProtocol::ABX ? t.xMatchesA : t.vrrIsA;
            VRR_CHECK(ctrl.SubmitResponse(pickA ? 0 : 1));
        }
        VRR_CHECK(count == 4 && ctrl.IsLocked());
        const auto s = ctrl.Analyze();
        VRR_CHECK(s.practice && s.totalTrials == 4 && s.realTrials == 4 && s.catchTrials == 0);
        VRR_CHECK(s.binomial.trials == 4 && s.binomial.successes == 4);
        VRR_CHECK_NEAR(s.binomial.accuracy, 1.0, 1e-12);
        VRR_CHECK(s.pairedDifferences.size() == (protocol == BlindProtocol::TwoAFC ? 4u : 0u));
    }
}
