#include "TestHarness.hpp"
#include "vrr/core/StudyReport.hpp"
#include "vrr/core/AtomicOutputFile.hpp"
#include "../src/core/StudyReportDetail.hpp"
#include <chrono>
#include <fstream>
#include <limits>
#include <iterator>
#include <nlohmann/json.hpp>

using namespace vrr::core;

VRR_TEST(study_report, srgb_exact_codes_and_breakpoint) {
    VRR_CHECK_NEAR(EncodeSrgb(.0031308), 12.92*.0031308, 1e-14);
    VRR_CHECK_NEAR(EncodeSrgb(.02), .151703719316242, 1e-12);
    VRR_CHECK_NEAR(EncodeSrgb(.05), .247800527992631, 1e-12);
    VRR_CHECK_NEAR(EncodeSrgb(.10), .349190212628294, 1e-12);
    VRR_CHECK(QuantizeSrgb(0) == 0 && QuantizeSrgb(1) == 255);
    VRR_CHECK(QuantizeSrgb(.02) == 39 && QuantizeSrgb(.05) == 63 && QuantizeSrgb(.10) == 89);
}

VRR_TEST(study_report, lock_and_read_back_report_with_missing_and_controls) {
    SessionLog log;
    bool sealed = false;
    try { (void)Finalize(log); } catch (const std::invalid_argument&) { sealed = true; }
    VRR_CHECK(sealed);
    log.locked = true;
    log.practice = false;
    log.session = "S,\"example\n2";
    log.trials.resize(3);
    log.trials[0].assignment.block = 0;
    log.trials[0].answered = true;
    log.trials[0].chosenIndex = 0;
    log.trials[0].choseVrrOrCorrect = true;
    log.trials[0].metricA = 0.0; // measured zero is not missing
    log.trials[0].metricB = std::numeric_limits<double>::quiet_NaN();
    log.trials[1].trialIndex = 1;
    log.trials[1].missing = MissingReason::FocusLost;
    log.trials[2].trialIndex = 2;
    log.trials[2].assignment.kind = TrialKind::SameTest;
    log.trials[2].isCatchTrial = true;
    log.trials[2].answered = true;
    log.trials[2].chosenIndex = 1;
    log.trials[2].responseSeconds = 1.5;
    const auto input = Finalize(log);
    VRR_CHECK(input.missing == 1 && input.comparisonAnswered == 1 && input.testOrCorrect == 1);
    VRR_CHECK(input.sameTest.choseB == 1 && input.sameTest.meanResponseSeconds == 1.5);
    const auto dir = std::filesystem::temp_directory_path() / ("vrr-study-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(dir);
    const ReportRoot root{dir / "study.csv", dir / "study.json"};
    const auto exported = ExportStudy(input, root);
    VRR_CHECK(exported.ok && exported.trials == 3);
    std::ifstream file(root.json, std::ios::binary);
    const auto doc = nlohmann::json::parse(file);
    file.close();
    VRR_CHECK(doc.at("session") == log.session && doc.at("trials").size() == 3);
    VRR_CHECK(doc.at("physical_flicker_inference") == false);
    const auto& trials = doc.at("trials");
    VRR_CHECK(trials[0].at("test") == 0.0 && trials[0].at("reference").is_null());
    VRR_CHECK(trials[1].at("missing_reason") == "focus_lost" && trials[1].at("choice").is_null());
    VRR_CHECK(trials[2].at("test_selected_or_correct").is_null());
    VRR_CHECK(!ExportStudy(input, {root.csv, dir / "missing" / "file.json"}).ok);
    VRR_CHECK(ExportStudy(input, root).ok);
    // These are spelled differently but designate the same destination.
    VRR_CHECK(!ExportStudy(input, {root.csv, dir / "." / "study.csv"}).ok);
#ifdef _WIN32
    VRR_CHECK(!ExportStudy(input, {root.csv, dir / "missing" / ".." / "STUDY.CSV"}).ok);
#endif
    VRR_CHECK(nlohmann::json::parse(std::ifstream(root.json)) == doc);
    std::filesystem::remove_all(dir);
}

VRR_TEST(study_report, failed_staged_validation_keeps_both_destinations) {
    const auto dir = std::filesystem::temp_directory_path() / ("vrr-study-stage-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(dir);
    const ReportRoot root{dir / "study.csv", dir / "study.json"};
    std::ofstream(root.csv) << "old csv";
    std::ofstream(root.json) << "old json";
    const auto read = [](const auto& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    for (const bool invalidJson : {false, true}) {
        AtomicOutputFile csv(root.csv), json(root.json);
        VRR_CHECK(csv.PendingPath().empty() && json.PendingPath().empty());
        csv.Stream() << (invalidJson ? "correct\n" : "wrong\n");
        json.Stream() << (invalidJson ? "{broken" : "{}\n");
        std::string error;
        VRR_CHECK(!detail::VerifyAndPublishStudyPair(csv, json, {{"correct"}}, nlohmann::json::object(), error));
        VRR_CHECK(error.find("read-back") != std::string::npos);
        VRR_CHECK(!csv.PendingPath().empty() && !json.PendingPath().empty());
        VRR_CHECK(read(root.csv) == "old csv" && read(root.json) == "old json");
    }
    VRR_CHECK(std::distance(std::filesystem::directory_iterator(dir), std::filesystem::directory_iterator{}) == 2);
    std::filesystem::remove_all(dir);
}

VRR_TEST(study_report, quick_4_trial_practice_exports_real_scores) {
    SessionLog log;
    log.locked = true;
    log.practice = true;
    log.session = "quick4";
    log.trials.resize(4);
    for (int i = 0; i < 4; ++i) {
        log.trials[i].trialIndex = i;
        log.trials[i].answered = true;
        log.trials[i].chosenIndex = 0;
        log.trials[i].choseVrrOrCorrect = (i < 3);
    }
    const auto input = Finalize(log);
    VRR_CHECK(input.comparisonAnswered == 4 && input.testOrCorrect == 3);
    const auto dir = std::filesystem::temp_directory_path() / ("vrr-study-q4-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(dir);
    const ReportRoot root{dir / "study.csv", dir / "study.json"};
    VRR_CHECK(ExportStudy(input, root).ok);
    const auto doc = nlohmann::json::parse(std::ifstream(root.json));
    VRR_CHECK(doc.at("practice") == true);
    VRR_CHECK(doc.at("comparison_answered") == 4);
    VRR_CHECK_NEAR(doc.at("comparison_proportion").get<double>(), 0.75, 1e-12);
    std::filesystem::remove_all(dir);
}
