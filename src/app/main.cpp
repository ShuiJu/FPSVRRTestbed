#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

#include "vrr/app/InteractiveLab.hpp"
#include "vrr/app/Win32Window.hpp"
#include "vrr/core/FramePacer.hpp"
#include "vrr/core/TelemetryAnalyzer.hpp"
#include "vrr/latency/ILowLatencyBackend.hpp"
#include "vrr/render/Dx12Context.hpp"
#include "vrr/render/FrameReadbackExporter.hpp"
#include "vrr/render/OslttFlashOverlay.hpp"
#include "vrr/render/ShootingRangeScene.hpp"
#include "vrr/render/SyntheticGpuLoad.hpp"

using namespace vrr::render;
using namespace vrr::app;
using namespace vrr::latency;
using vrr::core::SyncMode;

namespace {

using Clock = std::chrono::steady_clock;
using Json = nlohmann::json;

struct Options {
    bool selfTest = false;
    bool headless = false;
    std::filesystem::path screenshotDir;
    std::filesystem::path latencyReport;
    std::filesystem::path presentMonCsv;
    double runSeconds = 0.0;
    double gpuLoadMs = 0.0;
    double flashIntervalMs = 0.0;
    SyncMode syncMode = SyncMode::VRR_VSyncOn;
    LightingPreset lighting = LightingPreset::BrightNeutral;
    LowLatencyMode latencyMode = LowLatencyMode::Off;
    int width = 0;
    int height = 0;
};

SyncMode ParseSyncMode(std::wstring_view value) {
    if (value == L"vsync_off" || value == L"tearing") return SyncMode::Fixed_VSyncOff_Tearing;
    if (value == L"vsync_on") return SyncMode::Fixed_VSyncOn;
    if (value == L"fastsync") return SyncMode::Fixed_FastSync_Sim;
    return SyncMode::VRR_VSyncOn;
}

const char* SyncModeName(SyncMode mode) {
    switch (mode) {
    case SyncMode::Fixed_VSyncOff_Tearing: return "vsync_off";
    case SyncMode::Fixed_VSyncOn: return "vsync_on";
    case SyncMode::Fixed_FastSync_Sim: return "fastsync";
    case SyncMode::VRR_VSyncOn: return "vrr";
    }
    return "vrr";
}

Options ParseArgs(int argc, wchar_t** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view arg = argv[i];
        auto needValue = [&] {
            if (i + 1 >= argc || std::wstring_view(argv[i + 1]).empty() ||
                std::wstring_view(argv[i + 1]).starts_with(L"--")) {
                std::fwprintf(stderr, L"Missing value for %ls\n", arg.data());
                std::exit(2);
            }
            return argv[++i];
        };
        auto number = [&](bool allowZero) {
            const wchar_t* text = needValue();
            wchar_t* end = nullptr;
            const double n = std::wcstod(text, &end);
            if (end == text || *end != L'\0' || !std::isfinite(n) || n < 0.0 || (!allowZero && n == 0.0)) {
                std::fprintf(stderr, "Invalid %s number for %ls: %ls\n",
                             allowZero ? "non-negative" : "positive", arg.data(), text);
                std::exit(2);
            }
            return n;
        };
        if (arg == L"--self-test") o.selfTest = true;
        else if (arg == L"--headless") o.headless = true;
        else if (arg == L"--capture-screenshots") o.screenshotDir = needValue();
        else if (arg == L"--capture-latency-report") o.latencyReport = needValue();
        else if (arg == L"--presentmon-csv") o.presentMonCsv = needValue();
        else if (arg == L"--trigger-flash-interval-ms") o.flashIntervalMs = number(false);
        else if (arg == L"--run-seconds") o.runSeconds = number(false);
        else if (arg == L"--gpu-load-ms") o.gpuLoadMs = number(true);
        else if (arg == L"--sync-mode") o.syncMode = ParseSyncMode(needValue());
        else if (arg == L"--lighting") {
            o.lighting = std::wstring_view(needValue()) == L"dark" ? LightingPreset::DarkStress : LightingPreset::BrightNeutral;
        } else if (arg == L"--width") o.width = _wtoi(needValue());
        else if (arg == L"--height") o.height = _wtoi(needValue());
        else if (arg == L"--low-latency") {
            const std::wstring_view mode = needValue();
            if (mode == L"off") o.latencyMode = LowLatencyMode::Off;
            else if (mode == L"on") o.latencyMode = LowLatencyMode::On;
            else if (mode == L"boost") o.latencyMode = LowLatencyMode::OnBoost;
            else {
                std::fprintf(stderr, "--low-latency expects off, on, or boost (got %ls)\n", mode.data());
                std::exit(2);
            }
        } else {
            std::fprintf(stderr, "Unknown argument: %ls\n", arg.data());
            std::exit(2);
        }
    }
    return o;
}

std::string PathUtf8(const std::filesystem::path& path) {
    const auto utf8 = path.u8string();
    return {utf8.begin(), utf8.end()};
}

class FrameRenderer {
public:
    FrameRenderer(Dx12Context& ctx, Win32Window& window, ShootingRangeScene& scene,
                  OslttFlashOverlay& overlay, SyntheticGpuLoad& load, ILowLatencyBackend& backend,
                  double flashIntervalMs)
        : ctx_(ctx), window_(window), scene_(scene), overlay_(overlay), load_(load), backend_(backend),
          flashIntervalMs_(flashIntervalMs) {}

    uint32_t Render(double timeSec, InteractiveLab* lab = nullptr, bool forceFlash = false) {
        const uint32_t slot = RecordAndSubmit(timeSec, FrameOutput::Present, forceFlash, lab);
        Present();
        return slot;
    }

    double MeasureGpuLoad(double timeSec) {
        const uint32_t slot = RecordAndSubmit(timeSec, FrameOutput::Present, false, nullptr);
        ctx_.WaitForGpuIdle();
        const double ms = load_.GetLastMeasuredGpuMs(slot);
        Present();
        return ms;
    }

    bool Capture(double timeSec, bool forceFlash, const std::filesystem::path& path, std::string* outError,
                 InteractiveLab& lab) {
        RecordAndSubmit(timeSec, FrameOutput::Readback, forceFlash, &lab);
        ctx_.WaitForGpuIdle();
        const bool ok = FrameReadbackExporter::ExportBackBufferToPng(ctx_, PathUtf8(path), outError);
        ctx_.PrepareReadbackForPresent();
        Present();
        return ok;
    }

private:
    uint32_t RecordAndSubmit(double timeSec, FrameOutput output, bool forceFlash, InteractiveLab* lab) {
        ++frameId_;
        const auto started = lab ? Clock::now() : Clock::time_point{};
        backend_.BeginFrameSleep(frameId_);

        RawInputSnapshot input;
        window_.DrainRawInput(input);
        backend_.MarkInputSample(frameId_);

        const auto now = Clock::now();
        const double nowMs = std::chrono::duration<double, std::milli>(now - start_).count();
        if (lab) {
            timeSec += std::chrono::duration<double>(now - started).count();
            lab->PrepareFrame(timeSec, input);
        }
        const bool optical = !lab || lab->AllowsOpticalOverlay();
        overlay_.BeginFrame(nowMs);
        if (optical) {
            const bool periodicFlash = flashIntervalMs_ > 0.0 && nowMs >= nextFlashMs_;
            const bool click = input.leftButtonClicked && (!lab || !lab->IsMouseClaimed());
            const bool flashKey = window_.WasKeyPressed('F') && (!lab || !lab->IsKeyboardClaimed());
            if (forceFlash) overlay_.ForceFlashForCapture();
            else if (periodicFlash || click || flashKey || (lab && lab->WantsFlash())) {
                if (overlay_.Trigger(nowMs) && periodicFlash) nextFlashMs_ = nowMs + flashIntervalMs_;
            }
            if (overlay_.WasTriggeredThisFrame()) backend_.MarkTriggerFlash(frameId_);
        }

        backend_.MarkSimulationStart(frameId_);
        if (!lab) {
            constexpr double degreesPerCount = 0.05;
            camera_.yawDeg = std::remainder(camera_.yawDeg + input.dx * degreesPerCount, 360.0);
            camera_.pitchDeg = std::clamp(camera_.pitchDeg - input.dy * degreesPerCount, -85.0, 85.0);
            if (window_.WasKeyPressed('1')) scene_.SetLightingPreset(LightingPreset::BrightNeutral);
            if (window_.WasKeyPressed('2')) scene_.SetLightingPreset(LightingPreset::DarkStress);
        }
        backend_.MarkSimulationEnd(frameId_);

        backend_.MarkRenderSubmitStart(frameId_);
        ctx_.BeginFrame();
        const auto slot = static_cast<uint32_t>((frameId_ - 1) % ctx_.GetBufferCount());
        if (lab && lab->IsBlack()) {
            ctx_.ClearBackBufferBlack();
        } else {
            scene_.Render(ctx_, lab ? lab->Camera() : camera_, lab ? lab->SceneTime(timeSec) : timeSec);
            if (load_.IsEnabled()) load_.RecordLoadPass(ctx_, slot);
            if (optical) overlay_.Render(ctx_, !lab || lab->ShowsIdleFlashPatch());
        }
        if (lab) lab->RenderConsole();
        ctx_.SubmitFrame(output);
        backend_.MarkRenderSubmitEnd(frameId_);
        backend_.MarkEndOfFrameRendering(frameId_);
        return slot;
    }

    void Present() {
        backend_.MarkPresentStart(frameId_);
        ctx_.PresentSubmittedFrame();
        backend_.MarkPresentEnd(frameId_);
    }

    Dx12Context& ctx_;
    Win32Window& window_;
    ShootingRangeScene& scene_;
    OslttFlashOverlay& overlay_;
    SyntheticGpuLoad& load_;
    ILowLatencyBackend& backend_;
    const double flashIntervalMs_;
    const Clock::time_point start_ = Clock::now();
    SceneCameraInput camera_;
    double nextFlashMs_ = 0.0;
    uint64_t frameId_ = 0;
};

Json AdapterJson(const AdapterInfo& adapter) {
    return {{"description", adapter.description}, {"vendorId", adapter.vendorId}, {"deviceId", adapter.deviceId},
            {"dedicatedVideoMemoryMb", adapter.dedicatedVideoMemoryMb}, {"outputName", adapter.outputName},
            {"refreshHz", adapter.refreshHz}, {"width", adapter.desktopWidth}, {"height", adapter.desktopHeight},
            {"desktopLeft", adapter.desktopLeft}, {"desktopTop", adapter.desktopTop}};
}

Json LatencyJson(const LatencyTelemetrySnapshot& snapshot, const ReflexAutoCapEstimate& cap,
                 LowLatencyMode requestedMode) {
    return {{"low_latency_vendor", LowLatencyVendorToString(snapshot.vendor)},
            {"low_latency_supported", snapshot.supported},
            {"low_latency_mode", LowLatencyModeToString(snapshot.mode)},
            {"low_latency_requested_mode", LowLatencyModeToString(requestedMode)},
            {"called_sleep_count", snapshot.calledSleepCount},
            {"flash_marker_count", snapshot.flashMarkerCount},
            {"completed_marker_frames", snapshot.completedMarkerFrames},
            {"pairing_violations", snapshot.pairingViolationCount},
            {"pcl_samples_available", snapshot.pclSamplesAvailable},
            {"pcl_last_ms", snapshot.lastPcLatencyMs}, {"pcl_mean_ms", snapshot.meanPcLatencyMs},
            {"pcl_p99_ms", snapshot.p99PcLatencyMs}, {"pcl_recent_ms", snapshot.recentPcLatencyMs},
            {"pcl_definition", "reflex_simulation_start_to_gpu_render_end"},
            {"low_latency_status", snapshot.statusMessage},
            {"reflex_auto_cap_3600_fps", cap.formula3600Fps}, {"reflex_auto_cap_4096_fps", cap.formula4096Fps}};
}

bool CalibrateGpuLoad(Dx12Context& ctx, Win32Window& window, FrameRenderer& frames,
                      SyntheticGpuLoad& load, double targetMs) {
    std::string error;
    const bool ready = load.Calibrate(ctx, targetMs, [&] {
        return window.ProcessMessages() ? frames.MeasureGpuLoad(0.0) : 0.0;
    }, &error);
    if (!ready) std::fprintf(stderr, "GPU calibration failed: %s\n", error.c_str());
    return ready;
}

bool RunSelfTest(Dx12Context& ctx, Win32Window& window, FrameRenderer& frames, ShootingRangeScene& scene,
                 SyntheticGpuLoad& load, ILowLatencyBackend& backend, const Options& opt,
                 const ReflexAutoCapEstimate& cap) {
    const auto& adapter = ctx.GetAdapterInfo();
    const bool adapterOk = adapter.description.find("GameViewer") == std::string::npos &&
                           adapter.description.find("SudoMaker") == std::string::npos;
    const bool calibOk = CalibrateGpuLoad(ctx, window, frames, load, 4.0);
    const auto& rep = load.GetCalibrationReport();

    double sumMeasured = 0.0;
    double minMeasured = 0.0;
    double maxMeasured = 0.0;
    int countMeasured = 0;
    for (int f = 0; calibOk && f < 30 && window.ProcessMessages(); ++f) {
        const double ms = frames.MeasureGpuLoad(f * 0.001);
        if (ms > 0.0) {
            sumMeasured += ms;
            minMeasured = countMeasured == 0 ? ms : std::min(minMeasured, ms);
            maxMeasured = std::max(maxMeasured, ms);
            ++countMeasured;
        }
    }
    load.SetEnabled(false);
    const double meanMeasured = countMeasured > 0 ? sumMeasured / countMeasured : 0.0;
    const double absError = std::abs(meanMeasured - 4.0);
    const bool loadPassed = countMeasured == 30 && absError < 0.10;

    double sumCpu = 0.0;
    int smokeFrames = 0;
    for (; smokeFrames < 120 && window.ProcessMessages(); ++smokeFrames) {
        const auto started = Clock::now();
        frames.Render(smokeFrames * 0.001);
        sumCpu += std::chrono::duration<double, std::milli>(Clock::now() - started).count();
    }
    ctx.WaitForGpuIdle();
    const auto snapshot = backend.PollTelemetry();
    const uint64_t presents = ctx.GetPresentCallCount();
    const bool markersPassed = !snapshot.supported ||
        (snapshot.calledSleepCount == presents && snapshot.completedMarkerFrames == presents &&
         snapshot.pairingViolationCount == 0 && (opt.flashIntervalMs <= 0.0 || snapshot.flashMarkerCount > 0));
    const bool passed = adapterOk && calibOk && loadPassed && smokeFrames == 120 && markersPassed;
    auto json = LatencyJson(snapshot, cap, opt.latencyMode);
    json["adapter"] = AdapterJson(adapter);
    json["adapter"]["physical"] = adapterOk;
    json["tearingSupported"] = ctx.IsTearingSupported();
    json["msaaSampleCount"] = scene.GetMsaaSampleCount();
    json["gpuCalibration"] = {{"calibrated", calibOk}, {"converged", rep.converged}, {"interceptMs", rep.interceptMs},
                              {"slopeMsPerIter", rep.slopeMsPerIter}, {"trimScale", rep.trimScale},
                              {"iterationsAt4Ms", rep.iterationsAt4Ms}, {"measuredAt4Ms", rep.measuredAt4Ms},
                              {"slopeRSquared", rep.slopeRSquared}};
    json["gpuLoad30Frames"] = {{"measuredMeanMs", meanMeasured}, {"absErrorMs", absError},
                               {"minMs", minMeasured}, {"maxMs", maxMeasured},
                               {"samples", countMeasured}, {"passed", loadPassed}};
    json["smoke120Frames"] = {{"meanCpuSubmitMs", smokeFrames > 0 ? sumCpu / smokeFrames : 0.0},
                              {"frames", smokeFrames}, {"presentCalls", presents}};
    json["passed"] = passed;
    std::puts(json.dump(2).c_str());
    return passed;
}

bool CaptureScreenshots(Dx12Context& ctx, Win32Window& window, FrameRenderer& frames, ShootingRangeScene& scene,
                        InteractiveLab& lab, const Options& opt, FILE* log) {
    std::error_code ec;
    std::filesystem::create_directories(opt.screenshotDir, ec);
    if (ec) {
        std::fprintf(stderr, "Cannot create screenshot directory: %s\n", ec.message().c_str());
        return false;
    }
    using vrr::ui::ConsoleTab;
    struct Shot {
        const char* name;
        LightingPreset preset;
        std::optional<ConsoleTab> tab;
        double timeSec;
        bool flash = false;
        bool playback = false;
    };
    const Shot shots[] = {
        {"m4_console_overview.png", LightingPreset::BrightNeutral, ConsoleTab::Waveform, 0.35},
        {"m4_playback_clean.png", LightingPreset::BrightNeutral, std::nullopt, 1.23, false, true},
        {"m4_dark_stress.png", LightingPreset::DarkStress, std::nullopt, 1.65},
        {"m4_osltt_flash.png", LightingPreset::BrightNeutral, std::nullopt, 1.65, true},
        {"m4_console_latency_tab.png", LightingPreset::BrightNeutral, ConsoleTab::Latency, 0.35},
        {"m4_blind_test_ui.png", LightingPreset::BrightNeutral, ConsoleTab::Blind, 0.35},
    };
    lab.SelectScreenshot(std::nullopt);
    for (int i = 0; i < 128; ++i) {
        if (!window.ProcessMessages()) return false;
        frames.Render(i * 0.003, &lab);
    }
    if (!lab.LoadBuiltinSample(0)) std::fprintf(stderr, "Built-in sample unavailable; capturing the default waveform.\n");
    bool allOk = true;
    for (const auto& shot : shots) {
        scene.SetLightingPreset(shot.preset);
        lab.SelectScreenshot(shot.tab, shot.playback);
        for (int i = 0; i < 3; ++i) {
            if (!window.ProcessMessages()) return false;
            frames.Render(shot.timeSec + i * 0.001, &lab, shot.flash);
        }
        const auto path = opt.screenshotDir / shot.name;
        std::string error;
        if (!frames.Capture(shot.timeSec + 0.003, shot.flash, path, &error, lab)) {
            std::fprintf(stderr, "Capture %s failed: %s\n", shot.name, error.c_str());
            allOk = false;
            continue;
        }
        const auto bytes = std::filesystem::file_size(path, ec);
        if (ec || bytes == 0) {
            std::fprintf(stderr, "Could not verify screenshot %s\n", shot.name);
            allOk = false;
        } else {
            std::fprintf(log, "Captured %s (%llu bytes)\n", shot.name, static_cast<unsigned long long>(bytes));
        }
    }
    ctx.WaitForGpuIdle();
    return allOk;
}

Json FinishPresentMon(vrr::core::PresentMonSession& session, const std::filesystem::path& path, std::string error) {
    auto warn = [&](const std::string& reason) -> Json {
        std::fprintf(stderr, "PresentMon warning: %s (check installation and ETW permissions).\n", reason.c_str());
        return {{"captured", false}, {"csv_path", PathUtf8(path)}, {"error", reason}};
    };
    if (!error.empty() || !session.Stop(5000, &error)) return warn(error);
    const auto capture = session.ReadCapturedCsv();
    if (!capture.ok) return warn(capture.error);

    const auto summary = vrr::core::BuildLatencySummary(capture.data);
    std::fprintf(stderr, "PresentMon: %zu frame intervals, %.3f ms mean / %.3f ms p99, %.1f%% independent flip\n",
                 summary.presentStats.count, summary.presentStats.avgMs, summary.presentStats.p99Ms,
                 100.0 * summary.independentFlipRatio);
    return {{"captured", true}, {"csv_path", PathUtf8(path)}, {"frame_interval_samples", summary.presentStats.count},
            {"frame_interval_definition", "presentmon_v2_cpu_frame_time"},
            {"frame_interval_mean_ms", summary.presentStats.avgMs}, {"frame_interval_p99_ms", summary.presentStats.p99Ms},
            {"display_interval_samples", summary.displayStats.count}, {"display_mean_ms", summary.displayStats.avgMs},
            {"display_p99_ms", summary.displayStats.p99Ms}, {"ms_until_displayed_mean", summary.msUntilDisplayedMeanMs},
            {"pc_latency_mean_ms", capture.data.pcLatency.empty() ? Json(nullptr) : Json(summary.pcLatencyMeanMs)},
            {"independent_flip_ratio", summary.independentFlipRatio}};
}

bool RunTimed(Dx12Context& ctx, Win32Window& window, FrameRenderer& frames, SyntheticGpuLoad& load,
              ILowLatencyBackend& backend, const Options& opt, FILE* log, Json& captureSummary) {
    const bool loadReady = opt.gpuLoadMs <= 0.0 || CalibrateGpuLoad(ctx, window, frames, load, opt.gpuLoadMs);
    load.SetEnabled(opt.gpuLoadMs > 0.0 && loadReady);
    if (window.ShouldQuit()) return loadReady;

    // CPU-paced vsync baseline only. Don't layer a sleep over active driver pacing,
    // uncapped tearing modes, or a run intentionally saturating the GPU.
    std::optional<vrr::core::FramePacer> pacer;
    const double refreshHz = ctx.GetAdapterInfo().refreshHz;
    if (!ShouldBypassExternalFramePacer(backend.GetMode(), opt.gpuLoadMs) &&
        backend.GetMode() == LowLatencyMode::Off && refreshHz > 0.0 &&
        (opt.syncMode == SyncMode::VRR_VSyncOn || opt.syncMode == SyncMode::Fixed_VSyncOn)) {
        pacer.emplace();
    }
    vrr::core::PresentMonSession presentMon;
    std::string error;
    if (!opt.presentMonCsv.empty()) {
        vrr::core::PresentMonLaunchConfig cfg;
        cfg.processId = GetCurrentProcessId();
        cfg.outputCsvPath = PathUtf8(opt.presentMonCsv);
        cfg.stopAfterSec = opt.runSeconds;
        presentMon.Start(cfg, &error);
    }

    const auto start = Clock::now();
    const auto elapsed = [&] { return std::chrono::duration<double>(Clock::now() - start).count(); };
    uint64_t count = 0;
    while (elapsed() < opt.runSeconds && window.ProcessMessages()) {
        if (pacer) pacer->WaitFrame(1000.0 / refreshHz);
        const double timeSec = elapsed();
        if (timeSec >= opt.runSeconds) break;
        frames.Render(timeSec);
        ++count;
    }
    const double duration = elapsed();
    ctx.WaitForGpuIdle();
    if (!opt.presentMonCsv.empty()) captureSummary = FinishPresentMon(presentMon, opt.presentMonCsv, std::move(error));
    std::fprintf(log, "Ran %llu frames in %.3f s\n", static_cast<unsigned long long>(count), duration);
    return loadReady;
}

void RunInteractive(Win32Window& window, FrameRenderer& frames, InteractiveLab& lab) {
    const auto started = Clock::now();
    while (window.ProcessMessages()) {
        lab.Pace();
        const double elapsed = std::chrono::duration<double>(Clock::now() - started).count();
        frames.Render(elapsed, &lab);
    }
}

bool WriteLatencyReport(const Options& opt, const Dx12Context& ctx, ILowLatencyBackend& backend,
                        const ReflexAutoCapEstimate& cap, Json captureSummary) {
    auto report = LatencyJson(backend.PollTelemetry(), cap, opt.latencyMode);
    report["adapter"] = AdapterJson(ctx.GetAdapterInfo());
    report["sync_mode"] = SyncModeName(ctx.GetSyncMode());
    report["gpu_load_ms"] = opt.gpuLoadMs;
    report["reflex_auto_cap"] = {{"refresh_hz", cap.refreshHz}, {"formula_3600_fps", cap.formula3600Fps},
                                 {"formula_4096_fps", cap.formula4096Fps}, {"margin_3600_ms", cap.margin3600Ms},
                                 {"margin_4096_ms", cap.margin4096Ms}};
    if (!captureSummary.is_null()) report["presentmon"] = std::move(captureSummary);
    std::ofstream out(opt.latencyReport);
    out << report.dump(2) << '\n';
    out.close();
    if (out) return true;
    std::fprintf(stderr, "Could not write latency report: %s\n", PathUtf8(opt.latencyReport).c_str());
    return false;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    const auto opt = ParseArgs(argc, argv);
    const bool showWindow = !opt.selfTest && opt.screenshotDir.empty() && !opt.headless;
    const bool interactive = showWindow && opt.runSeconds <= 0.0;
    if (opt.headless && !opt.selfTest && opt.screenshotDir.empty() && opt.runSeconds <= 0.0) {
        std::fprintf(stderr, "--headless requires --run-seconds, --self-test, or --capture-screenshots\n");
        return 2;
    }
    if (!opt.presentMonCsv.empty() && opt.runSeconds <= 0.0) {
        std::fprintf(stderr, "--presentmon-csv requires --run-seconds\n");
        return 2;
    }

    AdapterInfo desktop;
    std::string error;
    if (!Dx12Context::QueryBestPhysicalAdapter(desktop, error)) {
        std::fprintf(stderr, "Adapter query failed: %s\n", error.c_str());
        return 1;
    }
    const int winW = opt.width > 0 ? opt.width : desktop.desktopWidth;
    const int winH = opt.height > 0 ? opt.height : desktop.desktopHeight;
    Win32Window window;
    if (!window.Create(L"FPS / VRR 实验台", desktop.desktopLeft, desktop.desktopTop, winW, winH, &error, showWindow)) {
        std::fprintf(stderr, "Window create failed: %s\n", error.c_str());
        return 1;
    }

    Dx12Context ctx;
    const Dx12InitOptions io{window.GetHwnd(), static_cast<uint32_t>(winW), static_cast<uint32_t>(winH)};
    if (!ctx.Initialize(io, &error)) {
        std::fprintf(stderr, "DX12 init failed: %s\n", error.c_str());
        return 1;
    }
    ctx.SetSyncMode(opt.syncMode);
    const auto& adapter = ctx.GetAdapterInfo();
    const auto cap = ComputeReflexAutoCap(adapter.refreshHz);
    auto backend = CreateLowLatencyBackendForVendor(adapter.vendorId);
    if (!backend->Initialize(ctx.GetDevice(), &error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
    } else if (!backend->SetMode(opt.latencyMode)) {
        std::fprintf(stderr, "%s mode switch failed: %s\n", backend->GetName(),
                     backend->PollTelemetry().statusMessage.c_str());
    }

    ShootingRangeScene scene;
    if (!scene.Initialize(ctx, &error)) {
        std::fprintf(stderr, "Scene init failed: %s\n", error.c_str());
        return 1;
    }
    scene.SetLightingPreset(opt.lighting);

    OslttFlashOverlay overlay;
    if (!overlay.Initialize(ctx, &error)) {
        std::fprintf(stderr, "Overlay init failed: %s\n", error.c_str());
        return 1;
    }
    SyntheticGpuLoad load;
    if (!load.Initialize(ctx, &error)) {
        std::fprintf(stderr, "GPU load init failed: %s\n", error.c_str());
        return 1;
    }

    FrameRenderer frames(ctx, window, scene, overlay, load, *backend, opt.flashIntervalMs);
    FILE* log = opt.selfTest ? stderr : stdout;
    bool passed = true;
    Json captureSummary;
    if (opt.selfTest && !RunSelfTest(ctx, window, frames, scene, load, *backend, opt, cap)) passed = false;
    if (interactive || !opt.screenshotDir.empty()) {
        InteractiveLab lab(ctx, window, scene, overlay, load, *backend);
        if (!lab.Initialize(&error)) {
            std::fprintf(stderr, "Console initialization failed: %s\n", error.c_str());
            return 1;
        }
        if (interactive) {
            const bool calibrated = CalibrateGpuLoad(ctx, window, frames, load, opt.gpuLoadMs > 0.0 ? opt.gpuLoadMs : 4.0);
            load.SetEnabled(false);
            if (!window.ShouldQuit()) {
                lab.StartInteraction(calibrated, opt.gpuLoadMs);
                RunInteractive(window, frames, lab);
            }
        } else if (!CaptureScreenshots(ctx, window, frames, scene, lab, opt, log)) {
            passed = false;
        }
    }
    if (opt.runSeconds > 0.0 && !window.ShouldQuit() && !RunTimed(ctx, window, frames, load, *backend, opt, log, captureSummary)) {
        passed = false;
    }

    ctx.WaitForGpuIdle();
    if (!opt.latencyReport.empty() && !WriteLatencyReport(opt, ctx, *backend, cap, std::move(captureSummary))) passed = false;
    return passed ? 0 : 1;
}
