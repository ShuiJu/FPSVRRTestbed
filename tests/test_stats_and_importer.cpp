#include "TestHarness.hpp"
#include "vrr/core/CapFrameXImporter.hpp"
#include "vrr/core/FrametimeStats.hpp"
#include "vrr/core/Types.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <random>

using namespace vrr::core;

namespace {

bool FileExists(const std::string& p) {
    std::error_code ec;
    return std::filesystem::exists(p, ec);
}

} // namespace

VRR_TEST(stats_and_importer, stats_manual_sample) {
    // Hand-checkable sample: 100 frames: 99 values at 4.0 ms + 1 value at 8.0 ms.
    // total = 404 ms, avg = 4.04 ms, avgFps = 1000/4.04.
    std::vector<double> t(100, 4.0);
    t[57] = 8.0;
    const FrametimeSummary s = ComputeFrametimeStats(t);
    VRR_CHECK(s.count == 100);
    VRR_CHECK_NEAR(s.totalDurationMs, 404.0, 1e-9);
    VRR_CHECK_NEAR(s.avgMs, 4.04, 1e-12);
    VRR_CHECK_NEAR(s.avgFps, 1000.0 / 4.04, 1e-9);
    VRR_CHECK_NEAR(s.minMs, 4.0, 1e-12);
    VRR_CHECK_NEAR(s.maxMs, 8.0, 1e-12);
    VRR_CHECK_NEAR(s.medianMs, 4.0, 1e-12);
    VRR_CHECK_NEAR(s.p01Ms, 4.0, 1e-9);
    // p99 index = 0.99*99 = 98.01 -> between sorted[98]=4.0 and sorted[99]=8.0 -> 4.0 + 0.01*4 = 4.04
    VRR_CHECK_NEAR(s.p99Ms, 4.04, 1e-9);
    VRR_CHECK_NEAR(s.high1Fps, 250.0, 1e-6);
    VRR_CHECK_NEAR(s.low1P1Fps, 1000.0 / 4.04, 1e-9);
    // p99Ms=4.04 => only 8.0 frame >= 4.04 => low1Average = 125.0
    VRR_CHECK_NEAR(s.low1AverageFps, 125.0, 1e-9);
    // integral: budget = 4.04 ms, first desc item 8.0 >= 4.04 => 125.0
    VRR_CHECK_NEAR(s.low1IntegralFps, 125.0, 1e-9);
    // ACF1: single outlier at index 57. mean=4.04. deviations: -0.04 everywhere, +3.96 at 57.
    // den = 99*0.0016 + 15.6816 = 15.84; num = sum adjacent products.
    const double den = 99 * 0.04 * 0.04 + 3.96 * 3.96;
    double num = 0.0;
    for (size_t i = 0; i + 1 < t.size(); ++i) num += (t[i] - 4.04) * (t[i + 1] - 4.04);
    VRR_CHECK_NEAR(s.acf1, num / den, 1e-9);
}

VRR_TEST(stats_and_importer, harmonic_mean_trap) {
    // Symmetric Gaussian FPS around 300 with sigma 64.48 clipped at >= 10 FPS.
    std::mt19937_64 rng(20260720);
    std::normal_distribution<double> dist(300.0, 64.48);
    std::vector<double> frametimes;
    frametimes.reserve(100000);
    for (int i = 0; i < 100000; ++i) {
        double fps = dist(rng);
        if (fps < 10.0) fps = 10.0;
        frametimes.push_back(1000.0 / fps);
    }
    const FrametimeSummary s = ComputeFrametimeStats(frametimes);
    std::printf("  harmonic trap: avgMs=%.4f avgFps=%.3f (nominal 300, bias %.2f)\n", s.avgMs, s.avgFps,
                s.avgFps - 300.0);
    VRR_CHECK(s.avgFps < 290.0);
    VRR_CHECK(s.avgFps > 270.0);
}

VRR_TEST(stats_and_importer, stats_filters_invalid) {
    std::vector<double> t = {4.0, -1.0, 0.0, std::nan(""), INFINITY, 6.0, 5.0};
    const FrametimeSummary s = ComputeFrametimeStats(t);
    VRR_CHECK(s.count == 3);
    VRR_CHECK_NEAR(s.avgMs, 5.0, 1e-12);
    const FrametimeSummary empty = ComputeFrametimeStats({});
    VRR_CHECK(empty.count == 0);
    VRR_CHECK_NEAR(empty.avgFps, 0.0, 1e-12);
}

VRR_TEST(stats_and_importer, psd_correlation_sanity) {
    const double pi = 3.14159265358979323846;
    std::vector<double> a(4096), b(4096), c(4096);
    for (size_t i = 0; i < a.size(); ++i) {
        const double x = static_cast<double>(i) / 1000.0;
        const double base = 4.0 + 0.3 * std::sin(2.0 * pi * 8.0 * x) + 0.2 * std::sin(2.0 * pi * 64.0 * x);
        a[i] = base;
        b[i] = base * 0.5 + 2.0; // scaled/shifted -> identical PSD shape
        c[i] = 4.0 + 0.3 * std::sin(2.0 * pi * 13.0 * x + 1.0) + 0.2 * std::sin(2.0 * pi * 37.0 * x);
    }
    VRR_CHECK(ComputePsdCorrelation(a, b) > 0.999);
    VRR_CHECK(ComputePsdCorrelation(a, c) < 0.5);
}

VRR_TEST(stats_and_importer, present_mode_mapping) {
    VRR_CHECK(PresentModeIntToString(0) == "Unknown");
    VRR_CHECK(PresentModeIntToString(3) == "Hardware: Independent Flip");
    VRR_CHECK(PresentModeIntToString(8) == "Hardware Composed: Independent Flip");
    VRR_CHECK(PresentModeIntToString(42) == "Mode(42)");
}

VRR_TEST(stats_and_importer, capframex_json_embedded) {
    const char* json = R"({
      "Info": {"GameName": "TestGame", "ProcessName": "test.exe"},
      "Runs": [
        {"CaptureData": {
          "MsBetweenPresents": [4.0, 4.1, null, 4.2, 0.0, 4.3],
          "MsBetweenDisplayChange": [4.1, 4.2, 4.3, 4.4, 4.5, 4.6],
          "MsUntilDisplayed": [0.2, 0.3, 0.4, 0.5, 0.6, 0.7],
          "AnimationError": [-0.1, 0.0, 0.1, 0.2, 0.3, 0.4],
          "PcLatency": [10.0, 10.1, 10.2, 10.3, 10.4, 10.5],
          "TimeInSeconds": [0.0, 0.004, 0.008, 0.012, 0.016, 0.020],
          "PresentMode": [3, 3, "Composed: Flip", 8, 4, 3],
          "Dropped": [false, 0, 1, true, false, false]
        }},
        {"CaptureData": {
          "MsBetweenPresents": [5.0, 5.0],
          "PresentMode": [1, 2]
        }}
      ]
    })";
    const ImportResult r = ImportCapFrameXJsonString(json, 0);
    VRR_CHECK(r.ok);
    VRR_CHECK(r.data.sourceFormat == "CapFrameX JSON");
    VRR_CHECK(r.data.processName == "test.exe");
    VRR_CHECK(r.data.gameName == "TestGame");
    VRR_CHECK(r.data.msBetweenPresents.size() == 4);
    VRR_CHECK_NEAR(r.data.msBetweenPresents[0], 4.0, 1e-12);
    VRR_CHECK_NEAR(r.data.msBetweenPresents[3], 4.3, 1e-12);
    VRR_CHECK(r.data.presentMode.size() == 6);
    VRR_CHECK(r.data.presentMode[0] == "Hardware: Independent Flip");
    VRR_CHECK(r.data.presentMode[2] == "Composed: Flip");
    VRR_CHECK(r.data.presentMode[3] == "Hardware Composed: Independent Flip");
    VRR_CHECK(r.data.dropped.size() == 6);
    VRR_CHECK(r.data.dropped[2] == true);
    VRR_CHECK(r.data.dropped[3] == true);
    VRR_CHECK(!r.data.dropped[0]);

    const ImportResult r1 = ImportCapFrameXJsonString(json, 1);
    VRR_CHECK(r1.ok);
    VRR_CHECK(r1.data.msBetweenPresents.size() == 2);
    VRR_CHECK(r1.data.presentMode[0] == "Hardware: Legacy Flip");

    const ImportResult bad = ImportCapFrameXJsonString("not json", 0);
    VRR_CHECK(!bad.ok);
    const ImportResult badRun = ImportCapFrameXJsonString(json, 9);
    VRR_CHECK(!badRun.ok);
}

VRR_TEST(stats_and_importer, capframex_real_file) {
    const std::string path = VRR_CS2_SAMPLE_JSON;
    if (!FileExists(path)) {
        VRR_SKIP("real CS2 CapFrameX sample not found: " + path);
    }
    const ImportResult r = ImportCapFrameXJson(path);
    VRR_CHECK(r.ok);
    if (!r.ok) return;
    std::printf("  real CS2 sample: count=%zu game='%s' process='%s' firstPresentMode='%s'\n",
                r.data.msBetweenPresents.size(), r.data.gameName.c_str(), r.data.processName.c_str(),
                r.data.presentMode.empty() ? "" : r.data.presentMode[0].c_str());
    VRR_CHECK(r.data.msBetweenPresents.size() == 2346);
    const FrametimeSummary s = ComputeFrametimeStats(r.data.msBetweenPresents);
    std::printf("  real CS2 stats: avgMs=%.4f avgFps=%.3f p99Fps=%.3f high1Fps=%.3f acf1=%.4f\n", s.avgMs, s.avgFps,
                s.low1P1Fps, s.high1Fps, s.acf1);
    VRR_CHECK(std::abs(s.avgFps - 234.50) < 0.05);
    VRR_CHECK(r.data.presentMode.size() == 2346);
    VRR_CHECK(r.data.presentMode[0] == "Hardware: Independent Flip");
    VRR_CHECK(r.data.dropped.size() == 2346);
}

VRR_TEST(stats_and_importer, presentmon_csv_v1_v2) {
    const std::string csv =
        "\xEF\xBB\xBF"
        "Application,ProcessID,MsBetweenPresents,MsBetweenDisplayChange,MsUntilDisplayed,PresentMode,"
        "Dropped,AnimationError,MsPCLatency,TimeInSeconds\n"
        "\"cs2.exe\",1234,4.0,4.1,0.2,3,0,-0.1,10.5,0.000\n"
        "cs2.exe,1234,4.2,4.3,0.3,\"3\",true,0.2,10.6,0.004\n"
        "cs2.exe,1234,4.4,4.5,0.4,8,False,0.0,10.7,0.008\n";
    const ImportResult r = ImportPresentMonCsvString(csv);
    VRR_CHECK(r.ok);
    VRR_CHECK(r.data.sourceFormat == "PresentMon CSV");
    VRR_CHECK(r.data.processName == "cs2.exe");
    VRR_CHECK(r.data.msBetweenPresents.size() == 3);
    VRR_CHECK_NEAR(r.data.msBetweenPresents[1], 4.2, 1e-12);
    VRR_CHECK(r.data.msBetweenDisplayChange.size() == 3);
    VRR_CHECK(r.data.msUntilDisplayed.size() == 3);
    VRR_CHECK(r.data.presentMode.size() == 3);
    VRR_CHECK(r.data.presentMode[0] == "Hardware: Independent Flip");
    VRR_CHECK(r.data.presentMode[2] == "Hardware Composed: Independent Flip");
    VRR_CHECK(r.data.dropped.size() == 3);
    VRR_CHECK(!r.data.dropped[0]);
    VRR_CHECK(r.data.dropped[1]);
    VRR_CHECK(r.data.animationError.size() == 3);
    VRR_CHECK(r.data.pcLatency.size() == 3);
    VRR_CHECK(r.data.timeInSeconds.size() == 3);

    // PresentMon v1 column set (no v2 metrics columns).
    const std::string csvV1 =
        "Application,ProcessID,SwapChainAddress,Runtime,SyncInterval,PresentFlags,AllowsTearing,PresentMode,"
        "MsBetweenPresents,MsBetweenDisplayChange,MsUntilDisplayed,Dropped,TimeInSeconds\n"
        "game.exe,55,0x1,DXGI,0,0,1,3,3.5,3.6,0.1,0,0.0\n";
    const ImportResult r1 = ImportPresentMonCsvString(csvV1);
    VRR_CHECK(r1.ok);
    VRR_CHECK(r1.data.msBetweenPresents.size() == 1);
    VRR_CHECK_NEAR(r1.data.msBetweenPresents[0], 3.5, 1e-12);
    VRR_CHECK(r1.data.processName == "game.exe");

    // PresentMon 2.4.1's explicit --v2_metrics output, including an undisplayed frame.
    const std::string csvV2 =
        "Application,ProcessID,SwapChainAddress,PresentRuntime,SyncInterval,PresentFlags,AllowsTearing,PresentMode,"
        "CPUStartTime,FrameTime,CPUBusy,CPUWait,GPULatency,GPUTime,GPUBusy,GPUWait,DisplayLatency,DisplayedTime,"
        "AnimationError,AnimationTime,MsFlipDelay,AllInputToPhotonLatency,ClickToPhotonLatency\r\n"
        "game.exe,55,0x1,DXGI,0,0,1,Hardware: Independent Flip,1000,4.0,3.8,0.2,0.1,1.0,1.0,0,4.4,8.0,-0.1,0,NA,NA,15\r\n"
        "game.exe,55,0x1,DXGI,0,0,1,Composed: Flip,1004,4.2,4.0,0.2,0.1,1.0,1.0,0,NA,NA,NA,NA,NA,NA,NA\r\n";
    const ImportResult r2 = ImportPresentMonCsvString(csvV2);
    VRR_CHECK(r2.ok);
    VRR_CHECK(r2.data.msBetweenPresents == std::vector<double>({4.0, 4.2}));
    VRR_CHECK(r2.data.msBetweenDisplayChange == std::vector<double>({8.0}));
    VRR_CHECK(r2.data.msUntilDisplayed.size() == 1);
    if (!r2.data.msUntilDisplayed.empty()) VRR_CHECK_NEAR(r2.data.msUntilDisplayed[0], 0.6, 1e-12);
    VRR_CHECK(r2.data.animationError == std::vector<double>({-0.1}));
    VRR_CHECK(r2.data.pcLatency.empty());
    VRR_CHECK(r2.data.dropped == std::vector<bool>({false, true}));
    VRR_CHECK(r2.data.timeInSeconds.size() == 2);
    if (r2.data.timeInSeconds.size() == 2) VRR_CHECK_NEAR(r2.data.timeInSeconds[1], 1.004, 1e-12);
}

VRR_TEST(stats_and_importer, refresh_envelope) {
    // 300/450 at 360 Hz: cap hit, recommended avg in [220, 294], standard=220.
    const RefreshEnvelopeResult e360 = CheckRefreshEnvelope(300.0, 450.0, 360.0);
    VRR_CHECK(e360.willCapHit);
    VRR_CHECK(e360.recommendedAvgFps >= 220.0 && e360.recommendedAvgFps <= 294.0);
    VRR_CHECK_NEAR(e360.standardAvgFpsForHz, 220.0, 1e-12);
    VRR_CHECK(e360.estimatedCapHitRatio > 0.0 && e360.estimatedCapHitRatio <= 1.0);

    const RefreshEnvelopeResult e480 = CheckRefreshEnvelope(300.0, 450.0, 480.0);
    VRR_CHECK(!e480.willCapHit);
    VRR_CHECK_NEAR(e480.recommendedScale, 1.0, 1e-12);
    VRR_CHECK_NEAR(e480.estimatedCapHitRatio, 0.0, 1e-12);
    VRR_CHECK_NEAR(e480.standardAvgFpsForHz, 300.0, 1e-12);

    const RefreshEnvelopeResult e540 = CheckRefreshEnvelope(300.0, 450.0, 540.0);
    VRR_CHECK(!e540.willCapHit);
    VRR_CHECK_NEAR(e540.standardAvgFpsForHz, 340.0, 1e-12);

    // Invalid inputs -> safe zeros.
    const RefreshEnvelopeResult eBad = CheckRefreshEnvelope(0.0, 450.0, 360.0);
    VRR_CHECK(!eBad.willCapHit);
    const RefreshEnvelopeResult eBad2 = CheckRefreshEnvelope(300.0, 450.0, 0.0);
    VRR_CHECK(!eBad2.willCapHit);

    // Intentional cap hit flag passes through.
    const RefreshEnvelopeResult eIntent = CheckRefreshEnvelope(300.0, 450.0, 360.0, true);
    VRR_CHECK(eIntent.willCapHit);
    VRR_CHECK(eIntent.intentionalCapHit);

    // Exact empirical cap-hit ratio helper.
    const double ratio = EstimateCapHitRatio({2.0, 3.0, 4.0, 5.0}, 360.0); // 360Hz -> 2.778ms; 2.0 only
    VRR_CHECK_NEAR(ratio, 0.25, 1e-12);

    // Stability presets.
    const StabilityProfile tight = StabilityProfile::FromPreset(StabilityPreset::TightJitter, 0.5);
    VRR_CHECK_NEAR(tight.low1Fps, 120.0, 1e-12);
    VRR_CHECK_NEAR(tight.targetAvgFps, 150.0, 1e-12);
    VRR_CHECK_NEAR(tight.high1Fps, 180.0, 1e-12);
}
