#include "TestHarness.hpp"
#include "vrr/core/TelemetryAnalyzer.hpp"
#include "vrr/core/NativeReportPath.hpp"

#include <chrono>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <string>

using namespace vrr::core;

VRR_TEST(telemetry, animation_error_exact) {
    const AnimationErrorResult zero = ComputeAnimationError({4.0, 4.5, 5.0}, {4.0, 4.5, 5.0});
    VRR_CHECK_NEAR(zero.totalAbsErrorMs, 0.0, 1e-12);
    VRR_CHECK_NEAR(zero.meanAbsErrorMs, 0.0, 1e-12);
    VRR_CHECK_NEAR(zero.maxAbsErrorMs, 0.0, 1e-12);
    VRR_CHECK_NEAR(zero.rmseMs, 0.0, 1e-12);

    // Errors: +1.0, -2.0, +3.0 -> totalAbs=6, meanAbs=2, maxAbs=3, rmse=sqrt(14/3)
    const AnimationErrorResult r = ComputeAnimationError({5.0, 4.0, 8.0}, {4.0, 6.0, 5.0});
    VRR_CHECK(r.errorsMs.size() == 3);
    VRR_CHECK_NEAR(r.errorsMs[0], 1.0, 1e-12);
    VRR_CHECK_NEAR(r.errorsMs[1], -2.0, 1e-12);
    VRR_CHECK_NEAR(r.errorsMs[2], 3.0, 1e-12);
    VRR_CHECK_NEAR(r.totalAbsErrorMs, 6.0, 1e-12);
    VRR_CHECK_NEAR(r.meanAbsErrorMs, 2.0, 1e-12);
    VRR_CHECK_NEAR(r.maxAbsErrorMs, 3.0, 1e-12);
    VRR_CHECK_NEAR(r.rmseMs, std::sqrt(14.0 / 3.0), 1e-12);

    // Different lengths -> min length.
    const AnimationErrorResult m = ComputeAnimationError({1.0, 2.0}, {1.5});
    VRR_CHECK(m.errorsMs.size() == 1);
    VRR_CHECK_NEAR(m.totalAbsErrorMs, 0.5, 1e-12);
}

VRR_TEST(telemetry, latency_summary_and_exports) {
    FrameCaptureData cap;
    cap.msBetweenPresents = {4.0, 4.2, 4.1, 4.3, 4.0, 4.4, 4.2, 4.1, 4.0, 4.3};
    cap.msBetweenDisplayChange = {4.1, 4.3, 4.2, 4.4, 4.1, 4.5, 4.3, 4.2, 4.1, 4.4};
    cap.msUntilDisplayed = {0.2, 0.2, 0.3, 0.3, 0.2};
    cap.pcLatency = {10.0, 11.0, 12.0, 10.0, 11.0};
    cap.presentMode.assign(10, "Hardware: Independent Flip");
    cap.presentMode[0] = "Composed: Flip";
    cap.presentMode[1] = "Composed: Flip";

    const std::vector<double> animStep = {4.0, 4.1, 4.1, 4.2, 4.0, 4.3, 4.2, 4.1, 4.0, 4.2};
    const std::vector<double> osltt = {15.0, 16.0, 14.0, 15.0, 16.0};

    const LatencyMetricsSummary s = BuildLatencySummary(cap, animStep, osltt);
    VRR_CHECK_NEAR(s.oslttMeanMs, 15.2, 1e-9);
    VRR_CHECK(s.oslttP99Ms > 15.0 && s.oslttP99Ms <= 16.0);
    VRR_CHECK(s.oslttStdDevMs > 0.0);
    VRR_CHECK_NEAR(s.pcLatencyMeanMs, 10.8, 1e-9);
    VRR_CHECK_NEAR(s.msUntilDisplayedMeanMs, 0.24, 1e-9);
    VRR_CHECK_NEAR(s.estimatedDisplayOverheadMs, 15.2 - 10.8, 1e-9);
    VRR_CHECK(s.presentStats.count == 10);
    VRR_CHECK(s.displayStats.count == 10);
    VRR_CHECK_NEAR(s.independentFlipRatio, 0.8, 1e-12);
    VRR_CHECK(s.animError.errorsMs.size() == 10);
    const AnimationErrorResult direct = ComputeAnimationError(cap.msBetweenDisplayChange, animStep);
    VRR_CHECK_NEAR(s.animError.totalAbsErrorMs, direct.totalAbsErrorMs, 1e-12);
    VRR_CHECK_NEAR(s.animError.rmseMs, direct.rmseMs, 1e-12);
    std::printf("  latency summary: oslttMean=%.3f pcMean=%.3f overhead=%.3f indepFlip=%.3f animRMSE=%.4f\n",
                s.oslttMeanMs, s.pcLatencyMeanMs, s.estimatedDisplayOverheadMs, s.independentFlipRatio,
                s.animError.rmseMs);

    const std::string csvPath = "vrr_test_tmp_summary.csv";
    const std::string jsonPath = "vrr_test_tmp_summary.json";
    VRR_CHECK(ExportSummaryCsv(csvPath, s));
    VRR_CHECK(ExportSummaryJson(jsonPath, s));

    // CSV round-trip check of a few values.
    {
        std::ifstream in(csvPath);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        VRR_CHECK(text.find("oslttMeanMs,") != std::string::npos);
        VRR_CHECK(text.find("independentFlipRatio,") != std::string::npos);
        VRR_CHECK(text.find("presentAvgFps,") != std::string::npos);
    }
    // JSON round-trip check.
    {
        std::ifstream in(jsonPath);
        const nlohmann::json j = nlohmann::json::parse(in);
        VRR_CHECK_NEAR(j.at("oslttMeanMs").get<double>(), s.oslttMeanMs, 1e-9);
        VRR_CHECK_NEAR(j.at("pcLatencyMeanMs").get<double>(), s.pcLatencyMeanMs, 1e-9);
        VRR_CHECK_NEAR(j.at("independentFlipRatio").get<double>(), s.independentFlipRatio, 1e-12);
        VRR_CHECK_NEAR(j.at("animError").at("rmseMs").get<double>(), s.animError.rmseMs, 1e-12);
        VRR_CHECK(j.at("presentStats").at("count").get<size_t>() == 10);
    }
    std::error_code ec;
    std::filesystem::remove(csvPath, ec);
    std::filesystem::remove(jsonPath, ec);
}

VRR_TEST(telemetry, presentmon_command_line) {
    PresentMonLaunchConfig cfg;
    cfg.processName = "cs2.exe";
    cfg.outputCsvPath = R"(C:\Users\Admin\captures\my capture.csv)";
    cfg.stopAfterSec = 30.25;
    const std::string cmd = PresentMonSession::BuildCommandLine(cfg);
    std::printf("  PresentMon cmd: %s\n", cmd.c_str());
    VRR_CHECK(cmd.find("\"C:\\Program Files\\Intel\\PresentMon\\PresentMonConsoleApplication\\PresentMon-2.4.1-x64.exe\"") !=
              std::string::npos);
    VRR_CHECK(cmd.find("--output_file \"C:\\Users\\Admin\\captures\\my capture.csv\"") != std::string::npos);
    VRR_CHECK(cmd.find("--process_name cs2.exe") != std::string::npos);
    VRR_CHECK(cmd.find("--v2_metrics") != std::string::npos);
    VRR_CHECK(cmd.find("--no_console_stats") != std::string::npos);
    VRR_CHECK(cmd.find("--session_name VRR-") != std::string::npos);
    VRR_CHECK(cmd.find("--stop_existing_session") == std::string::npos);
    VRR_CHECK(cmd.find("--restart_as_admin") == std::string::npos);
    VRR_CHECK(cmd.find("--timed 31 --terminate_after_timed") != std::string::npos);
    VRR_CHECK(cmd != PresentMonSession::BuildCommandLine(cfg));

    PresentMonLaunchConfig cfgPid;
    cfgPid.exePath = "C:/PresentMon/PresentMon.exe";
    cfgPid.processId = 4242;
    cfgPid.processName = "ignored.exe";
    cfgPid.outputCsvPath = "out.csv";
    cfgPid.v2Metrics = false;
    cfgPid.noConsoleStats = false;
    const std::string cmd2 = PresentMonSession::BuildCommandLine(cfgPid);
    VRR_CHECK(cmd2.find("C:/PresentMon/PresentMon.exe") != std::string::npos);
    VRR_CHECK(cmd2.find("--process_id 4242") != std::string::npos);
    VRR_CHECK(cmd2.find("--process_name") == std::string::npos);
    VRR_CHECK(cmd2.find("--v2_metrics") == std::string::npos);
    VRR_CHECK(cmd2.find("--no_console_stats") == std::string::npos);
    VRR_CHECK(cmd2.find("--timed") == std::string::npos);
    cfg.presentQpc = true;
    const auto v1 = PresentMonSession::BuildCommandLine(cfg);
    VRR_CHECK(v1.find("--v1_metrics --qpc_time") != std::string::npos);
    VRR_CHECK(v1.find("--v2_metrics") == std::string::npos);

    // A failed launch must neither destroy nor import the prior capture at the same path.
    PresentMonSession sess;
    PresentMonLaunchConfig badCfg;
    badCfg.exePath = R"(C:\DoesNotExist\NoPresentMon.exe)";
    badCfg.outputCsvPath = "vrr_test_tmp_missing_presentmon.csv";
    std::ofstream(badCfg.outputCsvPath) << "Application,MsBetweenPresents\nprior.exe,4\n";
    std::string err;
    const bool started = sess.Start(badCfg, &err);
    const bool running = sess.IsRunning();
    const ImportResult failed = sess.ReadCapturedCsv();
    const ImportResult prior = ImportPresentMonCsv(badCfg.outputCsvPath);
    std::error_code ec;
    std::filesystem::remove(badCfg.outputCsvPath, ec);
    VRR_CHECK(!started);
    VRR_CHECK(!err.empty());
    VRR_CHECK(!running);
    VRR_CHECK(!failed.ok);
    VRR_CHECK(prior.ok && prior.data.processName == "prior.exe");
    VRR_CHECK(sess.Stop());
}

VRR_TEST(telemetry, rejects_invalid_utf8_paths) {
    const vrr::core::LatencyMetricsSummary summary;
    VRR_CHECK(!vrr::core::ExportSummaryCsv(std::string("bad-\xc0\xaf.csv"),summary));
    VRR_CHECK(!vrr::core::ExportSummaryJson(std::string("bad\0path",8),summary));
}

VRR_TEST(telemetry, present_pm_identity_order_and_nullable_sync) {
    const std::vector<FrameTrace> frames{
        {.presentId = 1, .presentIn = 100, .chainEpoch = 1, .swapChainAddress = 0x123, .interval = 1, .pid = 8},
        {.presentId = 2, .presentIn = 200, .chainEpoch = 1, .swapChainAddress = 0x123, .interval = 1, .pid = 8},
        {.presentId = 3, .presentIn = 300, .chainEpoch = 1, .swapChainAddress = 0x123, .interval = 1, .pid = 8,
         .hr = static_cast<int32_t>(0x887A0005u)},
        {.presentId = 4, .presentIn = 400, .chainEpoch = 1, .swapChainAddress = 0x123, .interval = 1, .pid = 8},
        {.presentId = 5, .presentIn = 401, .chainEpoch = 2, .swapChainAddress = 0x123, .interval = 0, .pid = 8}
    };
    const std::vector<PresentMonRow> pm{
        {8, 0x123, 102, 0, false}, {9, 0x123, 100, 1, false}, {8, 0x124, 101, 2, false},
        {8, 0x123, 299, std::nullopt, true}, {8, 0x123, 400, 0, false}
    };
    const auto matches = MatchPresentRows(frames, pm, 2);
    VRR_CHECK(matches.size() == frames.size());
    VRR_CHECK(matches[0].status == PresentMatchStatus::Matched && matches[0].pmSyncInterval == 0u);
    VRR_CHECK(matches[0].pmSyncInterval != frames[0].interval);
    VRR_CHECK(matches[1].status == PresentMatchStatus::Missing && !matches[1].pmSyncInterval);
    VRR_CHECK(frames[2].hr < 0 && matches[2].status == PresentMatchStatus::Matched);
    VRR_CHECK(!matches[2].pmSyncInterval && matches[2].dropped == true);
    VRR_CHECK(matches[3].status == PresentMatchStatus::Ambiguous && !matches[3].pmSyncInterval);
    VRR_CHECK(matches[4].status == PresentMatchStatus::Ambiguous && !matches[4].pmSyncInterval);
    const auto reversed = MatchPresentRows(frames, {pm[3], pm[0]}, 2);
    VRR_CHECK(reversed[0].status == PresentMatchStatus::Ambiguous);
    VRR_CHECK(reversed[2].status == PresentMatchStatus::Ambiguous);
    const auto duplicate = MatchPresentRows(frames, {pm[0], pm[0]}, 2);
    VRR_CHECK(duplicate[0].status == PresentMatchStatus::Ambiguous);
    for (const auto& m : MatchPresentRows(frames, {}, 2)) {
        VRR_CHECK(m.status == PresentMatchStatus::Missing && !m.pmSyncInterval);
    }
}

VRR_TEST(telemetry, present_pm_matching_saturates_qpc_bounds) {
    constexpr auto maxTick = (std::numeric_limits<int64_t>::max)();
    constexpr auto minTick = (std::numeric_limits<int64_t>::min)();
    const FrameTrace atMax{.presentIn = maxTick, .swapChainAddress = 1, .pid = 8};
    const PresentMonRow nearMax{8, 1, maxTick - 1, 0, false};
    const PresentMonRow atOne{8, 1, 1, 1, false};
    VRR_CHECK(MatchPresentRows({atMax}, {atOne, nearMax}, 1)[0].pmSyncInterval == 0u);
    VRR_CHECK(MatchPresentRows({atMax}, {nearMax}, minTick)[0].status == PresentMatchStatus::Missing);
    FrameTrace low = atMax;
    low.presentIn = 1;
    VRR_CHECK(MatchPresentRows({low}, {atOne, nearMax}, maxTick)[0].status == PresentMatchStatus::Ambiguous);
    low.presentIn = minTick;
    const PresentMonRow invalid{8, 1, minTick, 1, false};
    VRR_CHECK(MatchPresentRows({low}, {invalid, atOne}, maxTick)[0].status == PresentMatchStatus::Missing);
}

VRR_TEST(telemetry, writes_summary_to_long_native_path) {
    namespace fs = std::filesystem;
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = fs::current_path() / ("vrr_long_export_" + std::to_string(nonce));
    const auto parent = root / std::string(120, 'a');
    const auto dir = parent / std::string(120, 'b');
    const auto csv = dir / "metrics.csv";
    const auto json = dir / "metrics.json";
    std::error_code ec;
    fs::create_directories(NativeReportPath(dir), ec);
    VRR_CHECK(!ec && dir.native().size() > 260);
    VRR_CHECK(ExportSummaryCsv(csv, LatencyMetricsSummary{}));
    VRR_CHECK(ExportSummaryJson(json, LatencyMetricsSummary{}));
    VRR_CHECK(fs::exists(NativeReportPath(csv)) && fs::exists(NativeReportPath(json)));
    fs::remove_all(NativeReportPath(dir), ec);
    fs::remove(NativeReportPath(parent), ec);
    fs::remove(NativeReportPath(root), ec);
}

VRR_TEST(telemetry, distinguishes_app_cut_gap_from_requested_hitch) {
    SegmentTiming timing;
    timing.ObserveGap(-1);
    timing.ObserveGap(10);
    timing.ObserveGap(27);
    timing.ObserveGap(std::numeric_limits<double>::infinity());
    timing.ObserveInjection(24);
    timing.ObserveInjection(0);
    VRR_CHECK(timing.intervals == 2 && timing.maxGapMs == 27);
    VRR_CHECK(timing.injectedFrames == 1 && timing.injectedMs == 24);
}
