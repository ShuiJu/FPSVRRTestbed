#include "TestHarness.hpp"
#include "vrr/core/BlindTestController.hpp"

#include <cmath>
#include <cstdio>
#include <limits>
#include <nlohmann/json.hpp>
#include <map>
#include <set>
#include <string>
#include <string_view>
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
    VRR_CHECK_NEAR(parsed["summary"]["accuracy"].get<double>(), summary.binomial.accuracy, 1e-12);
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
        if (trials[i].vrrIsA) {
            VRR_CHECK(jt["modeA"] == "VRR_VSyncOn");
        } else {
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
        VRR_CHECK(rows[0].back() == "target_faction");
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
