#include "TestHarness.hpp"
#include "vrr/core/BuiltinCaptureSamples.hpp"
#include "vrr/core/CapFrameXImporter.hpp"
#include "vrr/core/FrametimeStats.hpp"
#include "vrr/core/LoadModulator.hpp"
#include "vrr/core/QuantileWarper.hpp"
#include "vrr/core/Types.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numeric>
#include <random>
#include <string_view>
#include <utility>

using namespace vrr::core;

namespace {

bool FileExists(const std::string& p) {
    std::error_code ec;
    return std::filesystem::exists(p, ec);
}

ImportResult ReadBomCapture(const std::filesystem::path& path) {
    {
        std::ifstream input(path, std::ios::binary);
        char bom[3]{};
        VRR_CHECK(static_cast<bool>(input.read(bom, sizeof(bom))));
        VRR_CHECK(std::string_view(bom, sizeof(bom)) == "\xEF\xBB\xBF");
    }
    const auto utf8 = path.u8string();
    return ImportCaptureFile(std::string(utf8.begin(), utf8.end()));
}

void CheckIndependentFlip(const FrameCaptureData& data) {
    VRR_CHECK(data.presentMode.size() == data.msBetweenPresents.size());
    VRR_CHECK(std::all_of(data.presentMode.begin(), data.presentMode.end(), [](const auto& mode) {
        return mode == "Hardware Composed: Independent Flip";
    }));
}

bool IsExtremeFrame(double ms) {
    return ms < 7.9 || ms > 12.0;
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

VRR_TEST(stats_and_importer, builtin_cs2_100fps_samples) {
    // Keep the original M4.1 fixtures even after the shortcut selection changes.
    constexpr BuiltinCaptureSample archived[] = {
        {"RTSS Reflex 100", "cs2_rtss_reflex_100_235536.json"},
        {"Async 100 #1", "cs2_rtss_async_100_235556.json"},
        {"Async 100 #2", "cs2_rtss_async_100_235621.json"},
    };
    const std::filesystem::path samples(u8"" VRR_SAMPLES_DIR);
    for (const auto& sample : archived) {
        if (!std::filesystem::exists(samples / sample.filename)) {
            VRR_SKIP(std::string("built-in sample not found: ") + sample.filename);
        }
    }

    double reflexStdDevMs = 0.0;
    for (const auto& sample : archived) {
        const auto imported = ReadBomCapture(samples / sample.filename);
        VRR_CHECK(imported.ok);
        if (!imported.ok) return;

        const auto& data = imported.data;
        const auto& frames = data.msBetweenPresents;
        const auto s = ComputeFrametimeStats(frames);
        VRR_CHECK(frames.size() == 301);
        if (frames.size() != 301) return;
        VRR_CHECK(s.avgFps >= 99.0 && s.avgFps <= 101.0);
        VRR_CHECK(s.low1P1Fps > 0.0 && s.low1AverageFps > 0.0 && s.low1IntegralFps > 0.0);
        CheckIndependentFlip(data);
        const auto finite = [](double value) { return std::isfinite(value); };
        VRR_CHECK(data.animationError.size() == frames.size());
        VRR_CHECK(data.pcLatency.size() == frames.size());
        VRR_CHECK(std::all_of(data.animationError.begin(), data.animationError.end(), finite));
        VRR_CHECK(std::all_of(data.pcLatency.begin(), data.pcLatency.end(), finite));
        if (&sample == archived) {
            reflexStdDevMs = s.stdDevMs;
            VRR_CHECK(std::count_if(frames.begin(), frames.end(), IsExtremeFrame) == 8);
        } else {
            VRR_CHECK(reflexStdDevMs > s.stdDevMs);
        }

        auto alpha = NormalizeFrametimePattern(frames, s.avgMs);
        VRR_CHECK(alpha.size() == frames.size());
        const double alphaError = std::abs(std::accumulate(alpha.begin(), alpha.end(), 0.0) / alpha.size() - 1.0);
        VRR_CHECK(alphaError < 1e-12);
        LoadModulator playback;
        LoadModulatorConfig config;
        config.baseFps = s.avgFps;
        playback.Configure(config);
        playback.SetAlphaPattern(std::move(alpha));
        for (int pass = 0; pass < 2; ++pass) {
            playback.Reset(); // A / B / X starts from the same first frame, regardless of preceding playback.
            for (double interval : frames) VRR_CHECK_NEAR(playback.NextTargetFrametimeMs(0, 0, 0), interval, 1e-12);
            VRR_CHECK_NEAR(playback.NextTargetFrametimeMs(0, 0, 0), frames.front(), 1e-12);
        }

        const double totalAbsAe = std::accumulate(data.animationError.begin(), data.animationError.end(), 0.0,
            [](double sum, double value) { return sum + std::abs(value); });
        if (data.pcLatency.empty()) return; // the size assertion above already failed
        const double pcLatency = std::accumulate(data.pcLatency.begin(), data.pcLatency.end(), 0.0) / data.pcLatency.size();
        std::printf("  %s: %zu frames; mean=%.4f ms / %.3f FPS, P1=%.2f, low1-avg=%.2f, low1-integral=%.2f, "
                    "High=%.2f, sd=%.4f ms, Total|AE|=%.2f ms, PcLatency=%.2f ms, alpha mean error=%.3g\n",
                    sample.label, s.count, s.avgMs, s.avgFps, s.low1P1Fps, s.low1AverageFps, s.low1IntegralFps,
                    s.high1Fps, s.stdDevMs, totalAbsAe, pcLatency, alphaError);

        if (&sample != &archived[1]) continue;
        std::vector<size_t> bySourceRank(frames.size());
        std::iota(bySourceRank.begin(), bySourceRank.end(), size_t{0});
        std::sort(bySourceRank.begin(), bySourceRank.end(), [&](size_t a, size_t b) { return frames[a] < frames[b]; });
        for (const auto preset : {StabilityPreset::TightJitter, StabilityPreset::WideTail}) {
            const auto target = StabilityProfile::FromPreset(preset);
            WarpOptions opts;
            opts.targetLow1Fps = target.low1Fps;
            opts.targetAvgFps = target.targetAvgFps;
            opts.targetHigh1Fps = target.high1Fps;
            const auto mapped = WarpFrametimeSequence(frames, opts);
            VRR_CHECK(mapped.ok && mapped.warpedMs.size() == frames.size());
            if (!mapped.ok || mapped.warpedMs.size() != frames.size()) return;
            VRR_CHECK(std::all_of(mapped.warpedMs.begin(), mapped.warpedMs.end(), finite));
            VRR_CHECK(std::all_of(mapped.alphaPattern.begin(), mapped.alphaPattern.end(), finite));
            VRR_CHECK(std::is_sorted(bySourceRank.begin(), bySourceRank.end(),
                [&](size_t a, size_t b) { return mapped.warpedMs[a] < mapped.warpedMs[b]; }));
            const auto m = ComputeFrametimeStats(mapped.warpedMs);
            const double errorRatio = std::abs(m.avgFps / opts.targetAvgFps - 1.0);
            VRR_CHECK(errorRatio < 0.01);
            std::printf("  %s -> %.0f/%.0f/%.0f: mean=%.3f FPS, P1=%.2f, High=%.2f, mean error=%.4f%%\n",
                        sample.label, opts.targetLow1Fps, opts.targetAvgFps, opts.targetHigh1Fps,
                        m.avgFps, m.low1P1Fps, m.high1Fps, errorRatio * 100.0);
        }
    }
}

VRR_TEST(stats_and_importer, clean_cs2_100fps_samples) {
    constexpr std::string_view expectedFiles[] = {
        "cs2_rtss_reflex_100_clean_004128.json",
        "cs2_rtss_async_100_clean_004145.json",
        "cs2_rtss_reflex_100_235536.json",
    };
    const std::filesystem::path samples(u8"" VRR_SAMPLES_DIR);
    VRR_CHECK(std::size(kBuiltinCaptureSamples) == 21);
    VRR_CHECK(kQuickBuiltinSampleCount == 3);
    VRR_CHECK(kQuickBuiltinSampleCount == std::size(expectedFiles));
    for (size_t i = 0; i < std::size(expectedFiles); ++i) {
        VRR_CHECK(kBuiltinCaptureSamples[i].filename == expectedFiles[i]);
        VRR_CHECK(std::filesystem::is_regular_file(samples / kBuiltinCaptureSamples[i].filename));
    }

    for (size_t i = 0; i < 2; ++i) {
        const auto imported = ReadBomCapture(samples / expectedFiles[i]);
        VRR_CHECK(imported.ok);
        if (!imported.ok) continue;
        const auto& frames = imported.data.msBetweenPresents;
        const auto stats = ComputeFrametimeStats(frames);
        VRR_CHECK(frames.size() == 301 && stats.count == 301);
        CheckIndependentFlip(imported.data);
        const auto extremes = std::count_if(frames.begin(), frames.end(), IsExtremeFrame);
        VRR_CHECK(extremes == 0);
        if (i == 0) {
            VRR_CHECK_NEAR(stats.low1P1Fps, 86.18, 0.01);
            VRR_CHECK_NEAR(stats.low1AverageFps, 86.07, 0.01);
        } else {
            VRR_CHECK(stats.stdDevMs < 0.10);
            VRR_CHECK_NEAR(stats.low1P1Fps, 97.51, 0.01);
            VRR_CHECK(std::count_if(frames.begin(), frames.end(), [](double ms) {
                return std::abs(ms - 10.0) <= 0.2;
            }) == 291);
        }
        std::printf("  %s: %zu frames; P1=%.2f, low1-avg=%.2f, sd=%.4f ms, range=[%.4f, %.4f] ms, extreme=%zu\n",
                    expectedFiles[i].data(), stats.count, stats.low1P1Fps, stats.low1AverageFps, stats.stdDevMs,
                    stats.minMs, stats.maxMs, static_cast<size_t>(extremes));
    }
}

VRR_TEST(stats_and_importer, all_21_builtin_samples_load) {
    constexpr double expectedAvgFps[] = {
        100.0, 100.0, 100.0, 100.0, 100.0, 240.0, 240.0, 240.0,
        240.0, 392.0, 457.0, 457.0, 457.0, 470.0, 490.0, 740.0,
        240.0, 457.0, 450.6, 458.6, 240.0,
    };
    const std::filesystem::path samples(u8"" VRR_SAMPLES_DIR);
    static_assert(std::size(kBuiltinCaptureSamples) == std::size(expectedAvgFps));
    for (size_t i = 0; i < std::size(kBuiltinCaptureSamples); ++i) {
        const auto& sample = kBuiltinCaptureSamples[i];
        const auto path = samples / sample.filename;
        VRR_CHECK(std::filesystem::is_regular_file(path));
        if (!std::filesystem::is_regular_file(path)) continue;
        const auto utf8 = path.u8string();
        const ImportResult imported = i < 16 ? ReadBomCapture(path) : ImportCaptureFile(std::string(utf8.begin(), utf8.end()));
        VRR_CHECK(imported.ok);
        if (!imported.ok) continue;
        const auto& frames = imported.data.msBetweenPresents;
        VRR_CHECK(!frames.empty());
        if (frames.empty()) continue;
        const bool allValid = std::all_of(frames.begin(), frames.end(), [](double ms) {
            return std::isfinite(ms) && ms > 0.0;
        });
        VRR_CHECK(allValid);
        const auto stats = ComputeFrametimeStats(frames);
        VRR_CHECK(std::isfinite(stats.avgFps) && stats.avgFps > 0.0);
        VRR_CHECK(std::abs(stats.avgFps / expectedAvgFps[i] - 1.0) < (i < 16 ? 0.05 : 0.02));
        if (i >= 16) {
            VRR_CHECK(frames.size() >= 2000);
            CheckIndependentFlip(imported.data);
        }
        std::printf("  [%02zu] %s -> %zu frames, avg=%.2f FPS\n", i, sample.filename, frames.size(), stats.avgFps);
    }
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

VRR_TEST(stats_and_importer, present_sync_is_independent_of_cadence) {
    const auto csv = ImportPresentMonCsvString(
        "Application,ProcessID,SwapChainAddress,QPCTime,MsBetweenPresents,SyncInterval,Dropped\n"
        "app.exe,42,0xF123456789ABCDEF,9007199254740993,NA,0,1\n"
        "app.exe,42,0xF123456789ABCDEF,9007199254740996,4.0,NA,0\n");
    VRR_CHECK(csv.ok && csv.data.msBetweenPresents.size() == 1 && csv.data.presentRows.size() == 2);
    if (!csv.ok || csv.data.presentRows.size() != 2) return;
    const auto& a = csv.data.presentRows[0];
    VRR_CHECK(a.pid == 42u && a.presentStartQpc == 9007199254740993LL);
    VRR_CHECK(a.swapChainAddress == 0xF123456789ABCDEFULL && a.pmSyncInterval == 0u && a.dropped == true);
    VRR_CHECK(!csv.data.presentRows[1].pmSyncInterval);
    const auto v2 = ImportPresentMonCsvString("ProcessID,CPUStartQPC,FrameTime,SyncInterval\n42,12345,1.0,2\n");
    VRR_CHECK(v2.ok && !v2.data.presentRows[0].presentStartQpc && v2.data.presentRows[0].pmSyncInterval == 2u);
    const auto bareAddress = ImportPresentMonCsvString(
        "ProcessID,SwapChainAddress,FrameTime,SyncInterval,Dropped,DisplayedTime\n"
        "42,F123456789ABCDEF,4.0,1,,NA\n"
        "42,1234,4.0,0,,3.5\n"
        "42,0x1234,4.0,0,0,NA\n"
        "42,not_hex,4.0,0,,\n");
    VRR_CHECK(bareAddress.ok && bareAddress.data.presentRows.size() == 4);
    if (!bareAddress.ok || bareAddress.data.presentRows.size() != 4) return;
    const auto& rows = bareAddress.data.presentRows;
    VRR_CHECK(rows[0].swapChainAddress == 0xF123456789ABCDEFULL && rows[0].dropped == true);
    VRR_CHECK(rows[1].swapChainAddress == 0x1234ULL && rows[1].dropped == false);
    VRR_CHECK(rows[2].swapChainAddress == rows[1].swapChainAddress && rows[2].dropped == false);
    VRR_CHECK(!rows[3].swapChainAddress && !rows[3].dropped);
    const auto json = ImportCapFrameXJsonString(R"({"Runs":[{"CaptureData":{
        "MsBetweenPresents":[2,1],"SyncInterval":[0,null],"PresentStartQPC":[12345,12346],
        "ProcessID":[42,42],"SwapChainAddress":[300,300]}}]})");
    VRR_CHECK(json.ok && json.data.presentRows.size() == 2);
    if (json.data.presentRows.size() != 2) return;
    VRR_CHECK(json.data.presentRows[0].pmSyncInterval == 0u && json.data.presentRows[0].presentStartQpc == 12345);
    VRR_CHECK(!json.data.presentRows[1].pmSyncInterval);
}
