#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "vrr/app/Win32Window.hpp"
#include "vrr/render/Dx12Context.hpp"
#include "vrr/render/FrameReadbackExporter.hpp"
#include "vrr/render/OslttFlashOverlay.hpp"
#include "vrr/render/ShootingRangeScene.hpp"
#include "vrr/render/SyntheticGpuLoad.hpp"

using namespace vrr::render;
using namespace vrr::app;

namespace {

struct Options {
    bool selfTest = false;
    bool captureScreenshots = false;
    std::string screenshotDir;
    double runSeconds = 0.0;
    std::string syncMode = "vrr";
    std::string lighting = "bright";
    double gpuLoadMs = 0.0;
    int width = 0;
    int height = 0;
};

Options ParseArgs(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto needVal = [&](const char* name) -> std::string {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "missing value for %s\n", name);
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--self-test") o.selfTest = true;
        else if (a == "--capture-screenshots") { o.captureScreenshots = true; o.screenshotDir = needVal("--capture-screenshots"); }
        else if (a == "--run-seconds") o.runSeconds = std::atof(needVal("--run-seconds").c_str());
        else if (a == "--sync-mode") o.syncMode = needVal("--sync-mode");
        else if (a == "--lighting") o.lighting = needVal("--lighting");
        else if (a == "--gpu-load-ms") o.gpuLoadMs = std::atof(needVal("--gpu-load-ms").c_str());
        else if (a == "--width") o.width = std::atoi(needVal("--width").c_str());
        else if (a == "--height") o.height = std::atoi(needVal("--height").c_str());
    }
    return o;
}

vrr::core::SyncMode ParseSyncMode(const std::string& s) {
    if (s == "vsync_off" || s == "tearing") return vrr::core::SyncMode::Fixed_VSyncOff_Tearing;
    if (s == "vsync_on") return vrr::core::SyncMode::Fixed_VSyncOn;
    if (s == "fastsync") return vrr::core::SyncMode::Fixed_FastSync_Sim;
    return vrr::core::SyncMode::VRR_VSyncOn;
}

struct FrameStats {
    int frames = 0;
    double meanSubmitMs = 0.0;
    double maxAbsDeviationMs = 0.0;
};

FrameStats RunFrames(Dx12Context& ctx, ShootingRangeScene& scene, OslttFlashOverlay& overlay,
                     SyntheticGpuLoad* load, int frames, double targetIntervalMs, bool measureInterval) {
    FrameStats fs;
    std::vector<double> intervals;
    intervals.reserve(static_cast<size_t>(frames));
    double lastTimeSec = 0.0;
    for (int f = 0; f < frames; ++f) {
        const auto t0 = std::chrono::steady_clock::now();
        ctx.BeginFrame();
        const double nowMs = std::chrono::duration<double, std::milli>(t0.time_since_epoch()).count();
        const double timeSec = nowMs * 0.001;
        overlay.BeginFrame(nowMs);
        SceneCameraInput cam{};
        scene.Render(ctx, cam, timeSec);
        if (load && load->IsEnabled()) {
            // Record query into the current frame slot (swapchain index tracked internally).
            load->RecordLoadPass(ctx, static_cast<uint32_t>(f % 3));
        }
        overlay.Render(ctx);
        ctx.EndFrameAndPresent();
        const auto t1 = std::chrono::steady_clock::now();
        const double submitMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        if (measureInterval) {
            intervals.push_back(submitMs);
        }
        if (f > 0) {
            const double d = std::abs(submitMs - targetIntervalMs);
            if (d > fs.maxAbsDeviationMs) fs.maxAbsDeviationMs = d;
        }
        (void)lastTimeSec;
    }
    fs.frames = frames;
    if (!intervals.empty()) {
        double sum = 0;
        for (double v : intervals) sum += v;
        fs.meanSubmitMs = sum / static_cast<double>(intervals.size());
    }
    return fs;
}

// Renders exactly one frame (scene + overlay + optional load), closes/submits the frame command
// list, exports the back buffer to PNG, then presents via a separate present-only path.
// To keep the frame pipeline simple we render the frame, export (which reads the RENDER_TARGET
// back buffer), then transition the back buffer to PRESENT in a tiny command list and present.
bool CaptureFrameToPng(Dx12Context& ctx, ShootingRangeScene& scene, OslttFlashOverlay& overlay, bool forceFlash,
                       double timeSec, const std::string& path, std::string* outError) {
    const double nowMs = timeSec * 1000.0;
    // BeginFrame first (clears the previous frame's trigger flag and ages any prior flash),
    // then arm the flash so this frame is white AND WasTriggeredThisFrame() is true.
    overlay.BeginFrame(nowMs);
    if (forceFlash) overlay.ForceFlashForCapture();

    ctx.BeginFrame();
    SceneCameraInput cam{};
    scene.Render(ctx, cam, timeSec);
    overlay.Render(ctx);
    ctx.SubmitFrameForCapture();
    ctx.WaitForGpuIdle();
    // Back buffer is still in RENDER_TARGET state after the submitted frame command list.
    // FrameReadbackExporter transitions RENDER_TARGET -> COPY_SOURCE -> RENDER_TARGET, but
    // since the command list that left it in RENDER_TARGET has already been submitted, the
    // exporter's own command list performs the transitions and copy safely.
    if (!FrameReadbackExporter::ExportBackBufferToPng(ctx, path, outError)) {
        return false;
    }
    // Present the submitted frame (back buffer is now in RENDER_TARGET; transition to PRESENT
    // using a small helper command list then present).
    ctx.PresentAfterCapture();
    return true;
}

} // namespace

// The capture helper above cannot present after a manual submit without exposing extra context
// methods; instead, implement capture via a dedicated function that uses Dx12Context's normal
// BeginFrame/EndFrameAndPresent but exports before Present by closing the list and then calling
// a small helper. We add a present-only method to Dx12Context in a follow-up edit.

int main(int argc, char** argv) {
    Options opt = ParseArgs(argc, argv);
    if (!opt.selfTest && !opt.captureScreenshots && opt.runSeconds <= 0.0) {
        std::fprintf(stderr, "Usage: FPSVRRTestbed [--self-test] [--capture-screenshots <dir>] [--run-seconds <N>]\n");
        return 2;
    }

    AdapterInfo adapter;
    std::string err;
    if (!Dx12Context::QueryBestPhysicalAdapter(adapter, err)) {
        std::fprintf(stderr, "Adapter query failed: %s\n", err.c_str());
        return 1;
    }

    const int winW = opt.width > 0 ? opt.width : adapter.desktopWidth;
    const int winH = opt.height > 0 ? opt.height : adapter.desktopHeight;
    const int winX = adapter.desktopLeft;
    const int winY = adapter.desktopTop;

    Win32Window window;
    if (!window.Create(L"FPS VRR Testbed - M2", winX, winY, winW, winH, &err)) {
        std::fprintf(stderr, "Window create failed: %s\n", err.c_str());
        return 1;
    }

    Dx12Context ctx;
    Dx12InitOptions io{};
    io.hwnd = window.GetHwnd();
    io.width = static_cast<uint32_t>(winW);
    io.height = static_cast<uint32_t>(winH);
    io.bufferCount = 3;
    io.maxFrameLatency = 1;
    io.enableDebugLayer = false;
    if (!ctx.Initialize(io, &err)) {
        std::fprintf(stderr, "DX12 init failed: %s\n", err.c_str());
        return 1;
    }
    ctx.SetSyncMode(ParseSyncMode(opt.syncMode));

    ShootingRangeScene scene;
    if (!scene.Initialize(ctx, &err)) {
        std::fprintf(stderr, "Scene init failed: %s\n", err.c_str());
        return 1;
    }
    scene.SetLightingPreset(opt.lighting == "dark" ? LightingPreset::DarkStress : LightingPreset::BrightNeutral);

    OslttFlashOverlay overlay;
    if (!overlay.Initialize(ctx, &err)) {
        std::fprintf(stderr, "Overlay init failed: %s\n", err.c_str());
        return 1;
    }
    overlay.Configure(FlashOverlayConfig{});

    SyntheticGpuLoad load;
    if (!load.Initialize(ctx, &err)) {
        std::fprintf(stderr, "GPU load init failed: %s\n", err.c_str());
        return 1;
    }

    int exitCode = 0;

    if (opt.selfTest) {
        const bool adapterOk = !(adapter.description.find("GameViewer") != std::string::npos ||
                                 adapter.description.find("SudoMaker") != std::string::npos);
        std::printf("{\n");
        std::printf("  \"adapter\": {\"description\": \"%s\", \"vendorId\": %u, \"deviceId\": %u, \"refreshHz\": %.2f, \"width\": %d, \"height\": %d, \"physical\": %s},\n",
                    adapter.description.c_str(), adapter.vendorId, adapter.deviceId, adapter.refreshHz,
                    adapter.desktopWidth, adapter.desktopHeight, adapterOk ? "true" : "false");
        std::printf("  \"tearingSupported\": %s,\n", ctx.IsTearingSupported() ? "true" : "false");
        std::printf("  \"msaaSampleCount\": %u,\n", scene.GetMsaaSampleCount());

        load.SetEnabled(true);
        const bool calibOk = load.Calibrate(ctx, 4.0, &err);
        const auto& rep = load.GetCalibrationReport();
        // Measure 30 frames at 4.00 ms with timestamps per frame: one frame at a time, wait,
        // then read the slot that was just used.
        load.SetTargetGpuMs(4.0);
        load.SetEnabled(true);
        std::vector<double> measured;
        double sumMeasured = 0.0;
        int countMeasured = 0;
        for (int f = 0; f < 30; ++f) {
            ctx.BeginFrame();
            const double tSec = f * 0.001;
            SceneCameraInput cam{};
            scene.Render(ctx, cam, tSec);
            overlay.BeginFrame(tSec * 1000.0);
            const uint32_t slot = static_cast<uint32_t>(f % 3);
            load.RecordLoadPass(ctx, slot);
            overlay.Render(ctx);
            ctx.EndFrameAndPresent();
            ctx.WaitForGpuIdle();
            const double m = load.GetLastMeasuredGpuMs(slot);
            if (m > 0.0) {
                measured.push_back(m);
                sumMeasured += m;
                ++countMeasured;
            }
        }
        const double meanMeasured = countMeasured > 0 ? sumMeasured / static_cast<double>(countMeasured) : 0.0;
        const double maxErr = std::abs(meanMeasured - 4.0);
        std::printf("  \"gpuCalibration\": {\"calibrated\": %s, \"converged\": %s, \"interceptMs\": %.4f, \"slopeMsPerIter\": %.6f, \"trimScale\": %.4f, \"iterationsAt4Ms\": %u, \"measuredAt4Ms\": %.4f, \"slopeRSquared\": %.6f},\n",
                    calibOk ? "true" : "false", rep.converged ? "true" : "false", rep.interceptMs, rep.slopeMsPerIter,
                    rep.trimScale, rep.iterationsAt4Ms, rep.measuredAt4Ms, rep.slopeRSquared);
        std::printf("  \"gpuLoad30Frames\": {\"measuredMeanMs\": %.4f, \"absErrorMs\": %.4f, \"samples\": %d, \"passed\": %s},\n",
                    meanMeasured, maxErr, countMeasured, (maxErr < 0.10) ? "true" : "false");

        // 120-frame smoke without synthetic load.
        load.SetEnabled(false);
        std::vector<double> cpuTimes;
        cpuTimes.reserve(120);
        for (int f = 0; f < 120; ++f) {
            const auto t0 = std::chrono::steady_clock::now();
            ctx.BeginFrame();
            const double tSec = f * 0.001;
            SceneCameraInput cam{};
            scene.Render(ctx, cam, tSec);
            overlay.BeginFrame(tSec * 1000.0);
            overlay.Render(ctx);
            ctx.EndFrameAndPresent();
            const auto t1 = std::chrono::steady_clock::now();
            cpuTimes.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }
        ctx.WaitForGpuIdle();
        double meanCpu = 0.0;
        for (double v : cpuTimes) meanCpu += v;
        meanCpu /= static_cast<double>(cpuTimes.size());
        std::printf("  \"smoke120Frames\": {\"meanCpuSubmitMs\": %.4f, \"frames\": 120, \"presentCalls\": %llu},\n",
                    meanCpu, static_cast<unsigned long long>(ctx.GetPresentCallCount()));
        std::printf("  \"passed\": %s\n", (adapterOk && calibOk && maxErr < 0.10) ? "true" : "false");
        std::printf("}\n");
        if (!(adapterOk && calibOk && maxErr < 0.10)) exitCode = 1;
    }

    if (opt.captureScreenshots) {
        const std::string dir = opt.screenshotDir;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        struct Shot {
            std::string name;
            LightingPreset preset;
            bool flash;
        };
        Shot shots[3] = {
            {"m2_bright_neutral.png", LightingPreset::BrightNeutral, false},
            {"m2_dark_stress.png", LightingPreset::DarkStress, false},
            {"m2_osltt_flash_active.png", LightingPreset::BrightNeutral, true},
        };
        bool allOk = true;
        for (const auto& s : shots) {
            scene.SetLightingPreset(s.preset);
            // Warm-up 3 frames.
            for (int i = 0; i < 3; ++i) {
                ctx.BeginFrame();
                SceneCameraInput cam{};
                scene.Render(ctx, cam, 0.5);
                overlay.BeginFrame(500.0);
                overlay.Render(ctx);
                ctx.EndFrameAndPresent();
            }
            // Capture frame: render, submit with export, then present.
            if (!CaptureFrameToPng(ctx, scene, overlay, s.flash, 1.0, (std::filesystem::path(dir) / s.name).string(), &err)) {
                std::fprintf(stderr, "Capture %s failed: %s\n", s.name.c_str(), err.c_str());
                allOk = false;
                exitCode = 1;
            } else {
                const auto sz = std::filesystem::file_size((std::filesystem::path(dir) / s.name), ec);
                std::printf("Captured %s (%llu bytes)\n", s.name.c_str(), static_cast<unsigned long long>(sz));
                if (ec || sz == 0) { allOk = false; exitCode = 1; }
            }
        }
        if (!allOk) exitCode = 1;
    }

    if (opt.runSeconds > 0.0) {
        if (opt.gpuLoadMs > 0.0) {
            if (load.Calibrate(ctx, 4.0, &err)) {
                load.SetTargetGpuMs(opt.gpuLoadMs);
                load.SetEnabled(true);
            }
        } else {
            load.SetEnabled(false);
        }
        const auto start = std::chrono::steady_clock::now();
        int frame = 0;
        while (true) {
            const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (elapsed >= opt.runSeconds) break;
            if (!window.ProcessMessages()) break;
            RawInputSnapshot ris;
            window.DrainRawInput(ris);
            if (window.WasKeyPressed('1')) scene.SetLightingPreset(LightingPreset::BrightNeutral);
            if (window.WasKeyPressed('2')) scene.SetLightingPreset(LightingPreset::DarkStress);

            ctx.BeginFrame();
            SceneCameraInput cam{};
            scene.Render(ctx, cam, elapsed);
            // BeginFrame must run BEFORE Trigger so the trigger flags for this frame survive
            // until Render() and the flash stays white for exactly two frames.
            overlay.BeginFrame(elapsed * 1000.0);
            if (ris.leftButtonClicked || window.WasKeyPressed('F')) {
                overlay.Trigger(elapsed * 1000.0);
            }
            if (load.IsEnabled()) load.RecordLoadPass(ctx, static_cast<uint32_t>(frame % 3));
            overlay.Render(ctx);
            ctx.EndFrameAndPresent();
            ++frame;
        }
        ctx.WaitForGpuIdle();
        std::printf("Ran %d frames in %.3f s\n", frame, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    }

    ctx.WaitForGpuIdle();
    load.Shutdown();
    overlay.Shutdown();
    scene.Shutdown();
    ctx.Shutdown();
    window.Destroy();
    return exitCode;
}
