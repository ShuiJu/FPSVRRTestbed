#include "vrr/app/ReportPaths.hpp"
#include <algorithm>
#include <chrono>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <optional>
#include <map>
#include <tuple>
#include <string>
#include <string_view>
#include <thread>
#include <limits>
#include <set>
#include <stdexcept>
#include <utility>

#include <nlohmann/json.hpp>

#include "vrr/app/InteractiveLab.hpp"
#include "vrr/app/Win32Window.hpp"
#include "vrr/core/TargetTracking.hpp"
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
namespace core = vrr::core;

namespace {

using Clock = std::chrono::steady_clock;
using Json = nlohmann::json;

struct Options {
    bool selfTest = false;
    bool headless = false;
    bool hideConsole = false;
    bool captureM65Fixtures = false;
    bool cameraGuide = false;
    double interactiveSeconds = 0.0;
    std::optional<double> targetFps;
    std::optional<vrr::core::FluctuationMode> fluctuation;
    std::filesystem::path screenshotDir, reportDir;
    std::filesystem::path latencyReport;
    std::filesystem::path presentMonCsv;
    double runSeconds = 0.0;
    double gpuLoadMs = 0.0;
    std::optional<uint32_t> gpuIterations;
    core::QueuePolicy queuePolicy;
    core::KeepAlive keepAlive = core::KeepAlive::Off;
    uint32_t msaa = 0; // 0 selects the best common color/depth sample count.
    double flashIntervalMs = 0.0;
    double hitchMs = 0.0;
    double hitchIntervalSec = 0.0;
    std::optional<vrr::core::MovingTargetId> lockTarget;
    double targetSpeed = 1.0;
    bool humanLock = false;
    std::optional<uint64_t> motionSeed;
    double cs2FovDeg = vrr::core::kCs2DefaultFovDeg;
    vrr::core::AspectRatioPreset aspectPreset = vrr::core::AspectRatioPreset::Ratio16_9;
    std::optional<vrr::core::MovingTargetId> flickTarget;
    double flickDurationSec = 0.50;
    double flickAccelWeight = 3.0;
    double flickDecelWeight = 1.0;
    SyncMode syncMode = SyncMode::VRR_VSyncOn;
    LightingPreset lighting = LightingPreset::BrightNeutral;
    vrr::core::TargetFaction targetFaction = vrr::core::TargetFaction::CT;
    LowLatencyMode latencyMode = LowLatencyMode::Off;
    int width = 0;
    int height = 0;
};

// Keep argv diagnostics length-bounded, including when a parser gets a subview.
int PrintLength(std::wstring_view value) {
    return static_cast<int>(std::min<size_t>(value.size(), std::numeric_limits<int>::max()));
}

bool IsDecimal(std::wstring_view text) {
    size_t i = 0;
    const auto digits = [&] {
        const size_t start = i;
        while (i < text.size() && text[i] >= L'0' && text[i] <= L'9') ++i;
        return i != start;
    };
    bool hasDigits = digits();
    if (i < text.size() && text[i] == L'.') {
        ++i;
        hasDigits = digits() || hasDigits;
    }
    if (!hasDigits) return false;
    if (i < text.size() && (text[i] == L'e' || text[i] == L'E')) {
        ++i;
        if (i < text.size() && (text[i] == L'+' || text[i] == L'-')) ++i;
        if (!digits()) return false;
    }
    return i == text.size();
}

vrr::core::AspectRatioPreset ParseAspectRatio(std::wstring_view value) {
    for (const auto& desc : vrr::core::kAspectRatios) {
        const std::string_view name(desc.cliName);
        if (std::equal(value.begin(), value.end(), name.begin(), name.end())) return desc.id;
    }
    std::fprintf(stderr, "--aspect expects 16:9, 16:10, 3:2, 4:3, or 5:4 (got %.*ls)\n", PrintLength(value), value.data());
    std::exit(2);
}

vrr::core::TargetFaction ParseTargetFaction(std::wstring_view value) {
    for (const auto& desc : vrr::core::kTargetFactions) {
        const std::string_view name(desc.cliName);
        if (std::equal(value.begin(), value.end(), name.begin(), name.end())) return desc.id;
    }
    std::fprintf(stderr, "--target-faction expects ct or t (got %.*ls)\n", PrintLength(value), value.data());
    std::exit(2);
}

SyncMode ParseSyncMode(std::wstring_view value) {
    if (value == L"vsync_off" || value == L"tearing") return SyncMode::Fixed_VSyncOff_Tearing;
    if (value == L"vsync_on") return SyncMode::Fixed_VSyncOn;
    if (value == L"fastsync") return SyncMode::Fixed_FastSync_Sim;
    if (value == L"vrr") return SyncMode::VRR_VSyncOn;
    std::fprintf(stderr, "--sync-mode expects vrr, vsync_off, tearing, vsync_on, or fastsync (got %.*ls)\n", PrintLength(value), value.data());
    std::exit(2);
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

uint64_t ParseUnsigned(std::wstring_view arg, std::wstring_view text) {
    uint64_t value = 0;
    constexpr auto max = std::numeric_limits<uint64_t>::max();
    for (wchar_t c : text) {
        if (c < L'0' || c > L'9' || value > (max - static_cast<unsigned>(c - L'0')) / 10) {
            std::fprintf(stderr, "%.*ls expects an ASCII unsigned decimal integer in range (got %.*ls)\n",
                         PrintLength(arg), arg.data(), PrintLength(text), text.data());
            std::exit(2);
        }
        value = value * 10 + static_cast<unsigned>(c - L'0');
    }
    return value;
}

Options ParseArgs(int argc, wchar_t** argv) {
    Options o;
    std::set<std::wstring_view> seen;
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view arg = argv[i];
        if (!seen.insert(arg).second) {
            std::fprintf(stderr, "Duplicate argument: %.*ls\n", PrintLength(arg), arg.data());
            std::exit(2);
        }
        auto needValue = [&] {
            if (i + 1 >= argc || std::wstring_view(argv[i + 1]).empty() ||
                std::wstring_view(argv[i + 1]).starts_with(L"--")) {
                std::fprintf(stderr, "Missing value for %.*ls\n", PrintLength(arg), arg.data());
                std::exit(2);
            }
            return argv[++i];
        };
        auto number = [&](bool allowZero) {
            const std::wstring_view text = needValue();
            wchar_t* end = nullptr;
            errno = 0;
            const double n = IsDecimal(text) ? std::wcstod(text.data(), &end) : 0;
            if (!end || end != text.data() + text.size() || errno == ERANGE || !std::isfinite(n) ||
                (!allowZero && n == 0.0)) {
                std::fprintf(stderr, "Invalid %s number for %.*ls: %.*ls\n",
                             allowZero ? "non-negative" : "positive", PrintLength(arg), arg.data(),
                             PrintLength(text), text.data());
                std::exit(2);
            }
            return n;
        };
        const auto bounded = [&](double lo, double hi) {
            const double n = number(false);
            if (n < lo || n > hi) {
                std::fprintf(stderr, "%.*ls expects a value in [%g, %g]\n", PrintLength(arg), arg.data(), lo, hi);
                std::exit(2);
            }
            return n;
        };
        if (arg == L"--human-lock") o.humanLock = true;
        else if (arg == L"--motion-seed") o.motionSeed = ParseUnsigned(arg, needValue());
        else if (arg == L"--queue-policy") {
            const std::wstring_view value = needValue();
            const auto policy = core::ParseQueuePolicy(value);
            if (!policy) {
                std::fprintf(stderr, "--queue-policy expects legacy, early1, deep2 or deep3 (got %.*ls)\n",
                             PrintLength(value), value.data());
                std::exit(2);
            }
            o.queuePolicy = *policy;
        } else if (arg == L"--gpu-iterations") {
            const auto n = ParseUnsigned(arg, needValue());
            if (n == 0 || n > core::kMaxGpuIterations) {
                std::fprintf(stderr, "--gpu-iterations expects [1, %u]\n", core::kMaxGpuIterations);
                std::exit(2);
            }
            o.gpuIterations = static_cast<uint32_t>(n);
        } else if (arg == L"--keepalive") {
            const std::wstring_view value = needValue();
            if (value == L"off") o.keepAlive = core::KeepAlive::Off;
            else if (value == L"legacy") o.keepAlive = core::KeepAlive::Legacy5x;
            else if (value == L"budget") o.keepAlive = core::KeepAlive::Budgeted;
            else {
                std::fprintf(stderr, "--keepalive expects off, legacy or budget (got %.*ls)\n",
                             PrintLength(value), value.data());
                std::exit(2);
            }
        } else if (arg == L"--msaa") {
            const auto samples = ParseUnsigned(arg, needValue());
            if (samples != 1 && samples != 2 && samples != 4) {
                std::fprintf(stderr, "--msaa expects 1, 2 or 4\n");
                std::exit(2);
            }
            o.msaa = static_cast<uint32_t>(samples);
        }
        else if (arg == L"--self-test") o.selfTest = true;
        else if (arg == L"--headless") o.headless = true;
        else if (arg == L"--hide-console") o.hideConsole = true;
        else if (arg == L"--camera-guide") o.cameraGuide = true;
        else if (arg == L"--target-fps") o.targetFps = bounded(30.0, 1000.0);
        else if (arg == L"--interactive-seconds") o.interactiveSeconds = number(false);
        else if (arg == L"--fluctuation") {
            const std::wstring_view mode = needValue();
            if (mode == L"perfect") o.fluctuation = vrr::core::FluctuationMode::Perfect;
            else if (mode == L"async") o.fluctuation = vrr::core::FluctuationMode::Async;
            else if (mode == L"reflex") o.fluctuation = vrr::core::FluctuationMode::Reflex;
            else {
                std::fprintf(stderr, "--fluctuation expects perfect, async, or reflex (got %.*ls)\n", PrintLength(mode), mode.data());
                std::exit(2);
            }
        }
        else if (arg == L"--report-dir") {
            const std::wstring_view path = needValue();
            if (!IsAbsoluteReportDir(path)) {
                std::fprintf(stderr, "Invalid --report-dir: expected an absolute drive or UNC directory without traversal.\n");
                std::exit(2);
            }
            o.reportDir = path;
        }
        else if (arg == L"--capture-screenshots") o.screenshotDir = needValue();
        else if (arg == L"--capture-m65-fixtures") o.captureM65Fixtures = true;
        else if (arg == L"--capture-latency-report") o.latencyReport = needValue();
        else if (arg == L"--presentmon-csv") o.presentMonCsv = needValue();
        else if (arg == L"--trigger-flash-interval-ms") o.flashIntervalMs = number(false);
        else if (arg == L"--run-seconds") o.runSeconds = number(false);
        else if (arg == L"--hitch-ms") o.hitchMs = number(false);
        else if (arg == L"--hitch-interval") o.hitchIntervalSec = number(false);
        else if (arg == L"--lock-target") {
            const std::wstring_view mode = needValue();
            if (mode == L"near") o.lockTarget = vrr::core::MovingTargetId::Near5m;
            else if (mode == L"mid") o.lockTarget = vrr::core::MovingTargetId::Mid15m;
            else {
                std::fprintf(stderr, "--lock-target expects near or mid (got %.*ls)\n", PrintLength(mode), mode.data());
                std::exit(2);
            }
        } else if (arg == L"--target-speed") {
            o.targetSpeed = bounded(0.25, 4.0);
        } else if (arg == L"--target-faction") {
            o.targetFaction = ParseTargetFaction(needValue());
        } else if (arg == L"--fov") {
            o.cs2FovDeg = bounded(core::kCs2MinFovDeg, core::kCs2MaxFovDeg);
        } else if (arg == L"--aspect") {
            o.aspectPreset = ParseAspectRatio(needValue());
        } else if (arg == L"--flick-target") {
            const std::wstring_view mode = needValue();
            if (mode == L"near") o.flickTarget = vrr::core::MovingTargetId::Near5m;
            else if (mode == L"mid") o.flickTarget = vrr::core::MovingTargetId::Mid15m;
            else {
                std::fprintf(stderr, "--flick-target expects near or mid (got %.*ls)\n", PrintLength(mode), mode.data());
                std::exit(2);
            }
        } else if (arg == L"--flick-duration") {
            o.flickDurationSec = bounded(0.10, 3.00);
        } else if (arg == L"--flick-accel") {
            o.flickAccelWeight = bounded(0.25, 10.0);
        } else if (arg == L"--flick-decel") {
            o.flickDecelWeight = bounded(0.25, 10.0);
        } else if (arg == L"--gpu-load-ms") o.gpuLoadMs = number(true);
        else if (arg == L"--sync-mode") o.syncMode = ParseSyncMode(needValue());
        else if (arg == L"--lighting") {
            const std::wstring_view value = needValue();
            if (value == L"dark") o.lighting = LightingPreset::DarkStress;
            else if (value == L"bright") o.lighting = LightingPreset::BrightNeutral;
            else {
                std::fprintf(stderr, "--lighting expects bright or dark (got %.*ls)\n", PrintLength(value), value.data());
                std::exit(2);
            }
        } else if (arg == L"--width" || arg == L"--height") {
            const auto dimension = ParseUnsigned(arg, needValue());
            if (dimension == 0 || dimension > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION) {
                std::fprintf(stderr, "%.*ls expects a dimension in [1, %u]\n", PrintLength(arg), arg.data(),
                             static_cast<unsigned>(D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION));
                std::exit(2);
            }
            (arg == L"--width" ? o.width : o.height) = static_cast<int>(dimension);
        }
        else if (arg == L"--low-latency") {
            const std::wstring_view mode = needValue();
            if (mode == L"off") o.latencyMode = LowLatencyMode::Off;
            else if (mode == L"on") o.latencyMode = LowLatencyMode::On;
            else if (mode == L"boost") o.latencyMode = LowLatencyMode::OnBoost;
            else {
                std::fprintf(stderr, "--low-latency expects off, on, or boost (got %.*ls)\n", PrintLength(mode), mode.data());
                std::exit(2);
            }
        } else {
            std::fprintf(stderr, "Unknown argument: %.*ls\n", PrintLength(arg), arg.data());
            std::exit(2);
        }
    }
    if ((o.hitchMs > 0.0) != (o.hitchIntervalSec > 0.0)) {
        std::fprintf(stderr, "--hitch-ms and --hitch-interval must be used together\n");
        std::exit(2);
    }
    if (o.lockTarget.has_value() && o.flickTarget.has_value()) {
        std::fprintf(stderr, "--lock-target and --flick-target cannot be combined\n");
        std::exit(2);
    }
    if (o.captureM65Fixtures && o.screenshotDir.empty()) {
        std::fprintf(stderr, "--capture-m65-fixtures requires --capture-screenshots\n");
        std::exit(2);
    }
    const int tasks = static_cast<int>(o.selfTest) + static_cast<int>(!o.screenshotDir.empty()) +
                      static_cast<int>(o.runSeconds > 0);
    if (tasks > 1 || (o.interactiveSeconds > 0 && tasks != 0)) {
        std::fprintf(stderr, "--self-test, --capture-screenshots, --run-seconds and --interactive-seconds are mutually exclusive\n");
        std::exit(2);
    }
    if (o.motionSeed && !o.humanLock) {
        std::fprintf(stderr, "--motion-seed requires --human-lock\n");
        std::exit(2);
    }
    if (o.humanLock && (!o.lockTarget || o.flickTarget || o.selfTest || !o.screenshotDir.empty() ||
                        seen.contains(L"--flick-duration") || seen.contains(L"--flick-accel") ||
                        seen.contains(L"--flick-decel") || o.runSeconds > 600)) {
        std::fprintf(stderr, "--human-lock requires passive --lock-target near/mid (timed up to 600s); incompatible with flick, self-test and screenshots\n");
        std::exit(2);
    }
    if (o.headless && tasks == 0) {
        std::fprintf(stderr, "--headless requires --run-seconds, --self-test, or --capture-screenshots\n");
        std::exit(2);
    }
    if (!o.presentMonCsv.empty() && o.runSeconds <= 0.0) {
        std::fprintf(stderr, "--presentmon-csv requires --run-seconds\n");
        std::exit(2);
    }
    if (o.hitchMs > 0.0 && o.runSeconds <= 0.0) {
        std::fprintf(stderr, "--hitch-ms requires --run-seconds\n");
        std::exit(2);
    }

    const bool repeats = o.keepAlive != core::KeepAlive::Off;
    if (o.gpuIterations && (o.runSeconds <= 0.0 || seen.contains(L"--gpu-load-ms") ||
            seen.contains(L"--hitch-ms") || o.targetFps || o.fluctuation || repeats ||
            o.selfTest || !o.screenshotDir.empty())) {
        std::fprintf(stderr, "--gpu-iterations requires --run-seconds and excludes --gpu-load-ms, --hitch-ms, "
                             "--target-fps, --fluctuation, non-off --keepalive, --self-test and --capture-screenshots\n");
        std::exit(2);
    }
    if (o.queuePolicy.gate == core::Gate::NoExplicitWait && (o.runSeconds <= 0.0 ||
            (!o.gpuIterations && o.gpuLoadMs <= 0.0) || o.targetFps || seen.contains(L"--hitch-ms") ||
            repeats || o.selfTest || !o.screenshotDir.empty())) {
        std::fprintf(stderr, "--queue-policy deep2/deep3 require --run-seconds and positive --gpu-load-ms or "
                             "--gpu-iterations; no --target-fps, --hitch-ms, non-off --keepalive, self-test or screenshots\n");
        std::exit(2);
    }
    const bool interactive = tasks == 0;
    if (repeats && ((!interactive && !o.selfTest) ||
            o.queuePolicy.gate != core::Gate::EarlyWait || o.syncMode != SyncMode::Fixed_VSyncOff_Tearing ||
            o.latencyMode != LowLatencyMode::Off || o.gpuLoadMs > 0.0)) {
        std::fprintf(stderr, "Non-off --keepalive requires interactive or --self-test, early1, tearing, "
                             "--low-latency off and no --gpu-load-ms\n");
        std::exit(2);
    }
    o.queuePolicy.repeats = repeats;
    if (o.latencyMode != LowLatencyMode::Off) o.queuePolicy.owner = core::PacerOwner::Driver;
    else if (interactive || (o.runSeconds > 0.0 && !o.gpuIterations && o.gpuLoadMs <= 0.0 &&
             (o.syncMode == SyncMode::VRR_VSyncOn || o.syncMode == SyncMode::Fixed_VSyncOn)))
        o.queuePolicy.owner = core::PacerOwner::Cpu;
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
                  double flashIntervalMs, std::optional<core::LockPlan> lockPlan,
                  double targetSpeed, std::optional<vrr::core::FlickDemoParams> flickParams = std::nullopt)
        : ctx_(ctx), window_(window), scene_(scene), overlay_(overlay), load_(load), backend_(backend),
          flashIntervalMs_(flashIntervalMs), lockPlan_(std::move(lockPlan)), targetSpeed_(targetSpeed),
          flickParams_(flickParams) {}

    void LogLockProbe(FILE* log, uint64_t seed) const {
        if (!lockPlan_) return;
        constexpr core::TimeNs probe = 1'575'000'000;
        const auto& plan = *lockPlan_;
        const auto s = core::QueryLock(plan, probe);
        const size_t count = plan.curve ? plan.curve->grid.size() : 0;
        std::fprintf(log, "lockStyle=%s seed=%llu pairSeed=%llu sampleCount=%zu T_ns=%lld phase=%s yaw=%.9f pitch=%.9f yawError=%.9f pitchError=%.9f\n",
            core::LockStyleName(plan.style).data(), static_cast<unsigned long long>(seed),
            static_cast<unsigned long long>(plan.pairSeed), count, static_cast<long long>(probe),
            core::LockPhaseName(s.phase).data(), s.yawDeg, s.pitchDeg, s.yawError, s.pitchError);
    }

    void BeginLiveEpoch() {
        liveEpoch_ = Dx12Context::QpcNow();
        ctx_.SetTraceEpoch(liveEpoch_);
    }

    void Render(double timeSec, InteractiveLab* lab = nullptr, bool forceFlash = false,
                bool deterministicPreview = false) {
        RunFrame(timeSec, core::FrameKind::Content, forceFlash, lab, deterministicPreview);
    }

    double MeasureGpuLoad(double timeSec) {
        const auto result = RunFrame(timeSec, core::FrameKind::Calibration, false, nullptr, true);
        ctx_.WaitForGpuIdle();
        return load_.CollectCompleted(ctx_, result.trace.presentId);
    }

    bool Capture(double timeSec, bool forceFlash, const std::filesystem::path& path, std::string* outError,
                 InteractiveLab& lab, std::optional<DemoLockProbe>* probe = nullptr) {
        bool ok = false;
        RunFrame(timeSec, core::FrameKind::Readback, forceFlash, &lab, true, probe, [&] {
            ok = FrameReadbackExporter::ExportBackBufferToPng(ctx_, PathUtf8(path), outError);
        });
        return ok;
    }

private:
    FrameResult RunFrame(double timeSec, core::FrameKind kind, bool forceFlash, InteractiveLab* lab,
                         bool preview, std::optional<DemoLockProbe>* probe = nullptr,
                         std::function<void()> readback = {}) {
        ++frameId_;
        load_.CollectCompleted(ctx_);
        double sceneTime = 0.0;
        bool optical = false, flashAllowed = false, black = false;
        std::optional<double> grayField;
        SceneCameraInput cam = camera_;
        core::SceneSample sample;
        core::LoadTicket loadTicket;
        // Calibration presents for GPU timing only; keep it out of the SDK frame stream.
        const bool markFrame = kind != core::FrameKind::Calibration;
        FrameWork work;
        if (markFrame) work.markerId = frameId_;
        work.simulate = [&](core::FrameTrace& trace) {
            if (markFrame) {
                trace.sleepStart = Dx12Context::QpcNow();
                backend_.BeginFrameSleep(frameId_);
                trace.sleepEnd = Dx12Context::QpcNow();
            }
            trace.cut = lab ? lab->SampleInput(trace.lastInputSeq) : Dx12Context::QpcNow();
            if (markFrame) backend_.MarkInputSample(frameId_);
            trace.simulationStart = Dx12Context::QpcNow();
            if (markFrame) backend_.MarkSimulationStart(frameId_);
            if (!preview && liveEpoch_)
                timeSec = core::Seconds(core::TickToNs(trace.cut - liveEpoch_, ctx_.GetQpcFrequency()));
            if (lab) lab->PrepareFrame(timeSec);
            if (lab) grayField = lab->GrayField();
            black = window_.ShouldQuit() || (lab && (lab->IsBlack() || lab->IsCancellationMask()));
            if (black && kind == core::FrameKind::Content) trace.kind = core::FrameKind::Mask;
            const double nowMs = std::chrono::duration<double, std::milli>(Clock::now() - start_).count();
            if (markFrame) overlay_.BeginFrame(nowMs);
            if (!black && !grayField) {
                sceneTime = lab ? lab->SceneTime(timeSec) : timeSec * targetSpeed_;
                optical = !lab || lab->AllowsOpticalOverlay();
                flashAllowed = markFrame && optical && (lab ? lab->AllowsFlashTrigger() :
                    !flickParams_ && (!lockPlan_ || lockPlan_->style == core::LockStyle::Perfect));
                if (flashAllowed) {
                    const bool periodic = flashIntervalMs_ > 0.0 && nowMs >= nextFlashMs_;
                    if (forceFlash) overlay_.ForceFlashForCapture();
                    else if (periodic || (!lab && window_.WasKeyPressed('F')) || (lab && lab->WantsFlash())) {
                        if (overlay_.Trigger(nowMs) && periodic) nextFlashMs_ = nowMs + flashIntervalMs_;
                    }
                    if (overlay_.WasTriggeredThisFrame()) backend_.MarkTriggerFlash(frameId_);
                }
                std::optional<core::LockedTarget> locked;
                if (lab) cam = lab->Camera(timeSec, &locked, probe);
                else {
                    if (window_.WasKeyPressed('1')) scene_.SetLightingPreset(LightingPreset::BrightNeutral);
                    if (window_.WasKeyPressed('2')) scene_.SetLightingPreset(LightingPreset::DarkStress);
                    if (window_.WasKeyPressed('G')) {
                        auto cfg = overlay_.GetConfig();
                        cfg.drawCameraGuide = !cfg.drawCameraGuide;
                        overlay_.Configure(cfg);
                    }
                    if (flickParams_) {
                        cam = {};
                        if (timeSec > flickParams_->preHoldSec) {
                            const auto f = core::EvaluateFlickAtMoveTime(*flickParams_, timeSec - flickParams_->preHoldSec);
                            cam = {f.yawDeg, f.pitchDeg, 0.0, 0.0};
                        }
                    } else if (lockPlan_) {
                        const auto lock = core::QueryLock(*lockPlan_, core::ToTimeNs(timeSec));
                        cam = {lock.yawDeg, lock.pitchDeg, 0.0, 0.0};
                        locked = core::LockedTarget{lockPlan_->track.spec.id, lock.target};
                    }
                }
                scenePlan_.eyeY = cam.eyeY;
                scenePlan_.eyeX = cam.moveOffsetX;
                scenePlan_.eyeZ = cam.moveOffsetZ;
                scenePlan_.meshHeadCenterY = scene_.GetMeshHeadCenterY();
                const auto practice = lab ? lab->PracticeSample() : std::nullopt;
                sample = practice ? *practice : core::SampleScene(scenePlan_, core::ToTimeNs(sceneTime), {}, locked ? &*locked : nullptr);
            }
            trace.simulationEnd = Dx12Context::QpcNow();
            if (markFrame) backend_.MarkSimulationEnd(frameId_);
        };
        if (markFrame) work.submitStart = [&] { backend_.MarkRenderSubmitStart(frameId_); };
        work.record = [&](core::FrameTrace& trace) {
            if (black) ctx_.ClearBackBufferBlack();
            else if (grayField) ShootingRangeScene::RenderSdrGrayField(ctx_, *grayField);
            else {
                const bool dispatchLoad = load_.IsEnabled() && load_.GetCurrentIterations() != 0;
                if (dispatchLoad) {
                    load_.CollectCompleted(ctx_);
                    loadTicket = load_.ReserveLoadSlot(loadSerial_++);
                    if (loadTicket) {
                        trace.loadSerial = loadTicket.loadSerial;
                        trace.loadRingSlot = loadTicket.slot;
                        trace.loadGeneration = loadTicket.generation;
                    }
                }
                const bool measureStages = loadTicket && kind != core::FrameKind::Calibration;
                if (measureStages) {
                    load_.StampStage(ctx_, trace, loadTicket, core::GpuStage::Scene, true);
                    scene_.Render(ctx_, cam, sceneTime, sample, [&] {
                        load_.StampStage(ctx_, trace, loadTicket, core::GpuStage::Scene, false);
                        if (scene_.GetMsaaSampleCount() > 1)
                            load_.StampStage(ctx_, trace, loadTicket, core::GpuStage::Resolve, true);
                    });
                    if (scene_.GetMsaaSampleCount() > 1)
                        load_.StampStage(ctx_, trace, loadTicket, core::GpuStage::Resolve, false);
                } else scene_.Render(ctx_, cam, sceneTime, sample);
                if (dispatchLoad) load_.RecordLoadPass(ctx_, trace, loadTicket);
                if (measureStages) load_.StampStage(ctx_, trace, loadTicket, core::GpuStage::OverlayUi, true);
                if (optical) {
                    using DrawMode = OslttFlashOverlay::DrawMode;
                    overlay_.Render(ctx_, !flashAllowed ? DrawMode::CrosshairOnly :
                        (!lab || lab->ShowsIdleFlashPatch()) ? DrawMode::IdlePatch : DrawMode::FlashOnTrigger);
                }
            }
            if (!grayField && lab && !lab->IsCancellationMask() && !window_.ShouldQuit()) lab->RenderConsole();
            if (loadTicket && kind != core::FrameKind::Calibration)
                load_.StampStage(ctx_, trace, loadTicket, core::GpuStage::OverlayUi, false);
        };
        work.cacheTimestamp = [&](core::FrameTrace& trace, bool begin) {
            if (kind != core::FrameKind::Calibration)
                load_.StampStage(ctx_, trace, loadTicket, core::GpuStage::Cache, begin);
        };
        work.finishRecording = [&](core::FrameTrace& trace) { load_.ResolveStages(ctx_, trace, loadTicket); };
        if (markFrame) {
            work.submitted = [&] {
                backend_.MarkRenderSubmitEnd(frameId_);
                backend_.MarkEndOfFrameRendering(frameId_);
            };
            work.presentStart = [&] { backend_.MarkPresentStart(frameId_); };
            work.presentEnd = [&] { backend_.MarkPresentEnd(frameId_); };
        }
        work.readback = std::move(readback);
        const auto result = ctx_.ExecutePresentTransaction(kind, work);
        load_.CommitLoad(loadTicket, result.trace);
        if (lab && !preview) lab->ObservePracticeFrame(result.trace);
        if (ctx_.HasFailed()) throw std::runtime_error("Present failed or occluded; see dxgiHr in the trace");
        return result;
    }

    Dx12Context& ctx_;
    Win32Window& window_;
    ShootingRangeScene& scene_;
    OslttFlashOverlay& overlay_;
    SyntheticGpuLoad& load_;
    ILowLatencyBackend& backend_;
    const double flashIntervalMs_;
    const std::optional<core::LockPlan> lockPlan_;
    core::ScenePlan scenePlan_ = core::MakeRangeScene();
    const double targetSpeed_;
    const std::optional<vrr::core::FlickDemoParams> flickParams_;
    const Clock::time_point start_ = Clock::now();
    SceneCameraInput camera_;
    double nextFlashMs_ = 0.0;
    uint64_t frameId_ = 0, loadSerial_ = 0;
    int64_t liveEpoch_ = 0;
};

Json AdapterJson(const AdapterInfo& adapter) {
    return {{"description", adapter.description}, {"vendorId", adapter.vendorId}, {"deviceId", adapter.deviceId},
            {"adapterLuid", {{"high", adapter.adapterLuid.HighPart}, {"low", adapter.adapterLuid.LowPart}}},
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

Json TallyJson(const core::PresentTally& tally) {
    return {{"attempts", tally.attempts}, {"successes", tally.successes}, {"failures", tally.failures},
            {"occluded", tally.occluded}};
}

Json RepeatEvidence(const Dx12Context& ctx, core::KeepAlive mode, std::span<const core::FrameTrace> trace,
                    const core::PresentTally& content, const core::PresentTally& repeat,
                    const std::array<uint64_t, static_cast<size_t>(core::RepeatResult::Count)>& baseline,
                    uint64_t waitAttempts) {
    Json outcomes = Json::object();
    for (size_t i = 0; i < baseline.size(); ++i)
        outcomes[core::RepeatResultName(static_cast<core::RepeatResult>(i))] = ctx.GetRepeatOutcomes()[i] - baseline[i];
    const auto refresh = ctx.GetAdapterInfo().refreshHz;
    const auto hz = ctx.GetQpcFrequency();
    const auto gaps = core::SummarizePresentGaps(trace, hz, refresh);
    const auto targetGap = ctx.GetRepeatTargetGapTicks(mode);
    Json result{{"mode", core::KeepAliveName(mode)}, {"content", TallyJson(content)}, {"repeat", TallyJson(repeat)},
                {"target_gap_margin_ns", Dx12Context::kRepeatTargetGapMarginNs},
                {"target_gap_ticks", targetGap > 0 ? Json(targetGap) : Json(nullptr)},
                {"target_gap_ms", targetGap > 0 && hz ?
                    Json(1000.0 * static_cast<double>(targetGap) / static_cast<double>(hz)) : Json(nullptr)},
                {"contentPresents", content.successes}, {"repeatPresents", repeat.successes},
                {"presentCalls", content.successes + repeat.successes}, {"wait0_attempts", waitAttempts},
                {"outcomes", std::move(outcomes)}, {"gap_samples", gaps.samples},
                {"gap_over_refresh_ratio", gaps.samples ? Json(static_cast<double>(gaps.overRefresh) / static_cast<double>(gaps.samples)) : Json(nullptr)},
                {"gap_p99_ms", gaps.samples ? Json(gaps.p99Ms) : Json(nullptr)},
                {"gap_max_ms", gaps.samples ? Json(gaps.maxMs) : Json(nullptr)}};
    result["rate_references"] = Json::array();
    if (hz && refresh > 1.0) {
        core::TimeNs first = 0, last = 0;
        uint64_t retainedSuccesses = 0;
        for (const auto& f : trace) {
            if ((f.kind != core::FrameKind::Content && f.kind != core::FrameKind::Repeat) || f.hr != S_OK) continue;
            if (!first) first = f.presentIn;
            last = f.presentIn;
            ++retainedSuccesses;
        }
        if (last > first) {
            // Use one evidence window even if the bounded ring has overwritten older frames.
            const double rate = static_cast<double>(retainedSuccesses - 1) * static_cast<double>(hz) / static_cast<double>(last - first);
            result["rate_samples"] = retainedSuccesses;
            result["application_present_hz"] = rate;
            for (const auto multiplier : core::kRepeatRateMultipliers) {
                const double reference = refresh * multiplier;
                result["rate_references"].push_back({{"hz", reference}, {"over_budget", rate > reference}});
            }
        }
    }
    return result;
}

bool CheckFakeRepeats(core::KeepAlive mode, Json& evidence) {
    using core::KeepAlive;
    using core::RepeatResult;
    if (mode == KeepAlive::Off) return true;
    if (mode == KeepAlive::Legacy5x) {
        const core::RepeatBudget legacy{.mode = mode, .lastContent = 100, .lastProgress = 500, .legacyInterval = 370};
        const bool passed = core::PlanRepeat(legacy, 600, 2000).candidate == 870;
        evidence = {{"legacy_from_callback_end", passed}};
        return passed;
    }
    constexpr core::TimeNs second = 1'000'000'000;
    bool passed = true;
    for (const int fps : {240, 300}) {
        int inserted = 0, waits = 0;
        for (int i = 0; i < fps; ++i) {
            const auto open = 1 + second * i / fps, cut = 1 + second * (i + 1) / fps;
            core::RepeatBudget budget{.mode = mode, .lastContent = open, .targetGap = core::TargetGapTicks(second, 540)};
            auto now = open;
            while (const auto d = core::PlanRepeat(budget, now, cut).candidate) {
                if (*d <= now || *d >= cut) return false;
                passed &= *d - now <= budget.targetGap;
                now = budget.consumedThrough = *d;
                if (core::CheckRepeatWindow({now, cut}, now) || core::CheckRepeatSlot(1, 1)) return false;
                ++waits; // fake Wait(0) succeeded; one attempt per accepted candidate
                ++inserted;
            }
            passed &= cut - now <= budget.targetGap;
        }
        evidence[std::to_string(fps)] = inserted;
        passed &= inserted == (fps == 240 ? 480 : 300) && waits == inserted;
    }
    unsigned waits = 0;
    const auto inject = [&](core::TimeNs now, uint64_t fence) {
        if (const auto skip = core::CheckRepeatWindow({200, 1000, 300}, now)) return *skip;
        if (const auto skip = core::CheckRepeatSlot(fence, 2)) return *skip;
        ++waits;
        return RepeatResult::Presented;
    };
    passed &= inject(700, 2) == RepeatResult::Guard && inject(200, 1) == RepeatResult::Busy && waits == 0;
    passed &= inject(200, 2) == RepeatResult::Presented && waits == 1;
    evidence["guard_busy_single_wait"] = passed;
    return passed;
}

bool VerifyRepeatBackend(Dx12Context& ctx, Win32Window& window, FrameRenderer& frames,
                         ILowLatencyBackend& backend, core::KeepAlive mode, Json& evidence) {
    using core::FrameKind;
    using core::KeepAlive;
    using core::RepeatResult;
    Json fake;
    const bool fakePassed = CheckFakeRepeats(mode, fake);
    const auto content0 = ctx.GetPresentTally(FrameKind::Content);
    const auto repeat0 = ctx.GetPresentTally(FrameKind::Repeat);
    const auto outcomes0 = ctx.GetRepeatOutcomes();
    const auto waits0 = ctx.GetRepeatWaitAttempts();
    const auto admissions0 = ctx.GetWaitableAdmissions();
    const auto attempts0 = ctx.GetPresentCallCount();
    const auto marker0 = backend.PollTelemetry();
    const auto dropped0 = ctx.GetPresentTrace().Dropped();
    const auto trace0 = ctx.GetPresentTrace().Snapshot().size();
    const bool available = ctx.IsTearingSupported() && ctx.HasCachedBackBuffer(); // last smoke frame seeded the cache
    const bool smokeOccluded = content0.occluded != 0;
    int realFrames = 0;
    core::FramePacer pacer;
    pacer.SetMode(core::PacingMode::PhaseLocked);
    if (mode != KeepAlive::Off && available && fakePassed) {
        for (; realFrames < 120 && !ctx.HasFailed() && window.ProcessMessages(); ++realFrames) {
            ctx.PaceRepeats(pacer, 1000.0 / 240.0, mode);
            if (ctx.HasFailed()) break;
            frames.Render(realFrames / 240.0); // no lab, hence no input/experiment update
        }
        ctx.WaitForGpuIdle();
    }
    const auto content = ctx.GetPresentTally(FrameKind::Content).Since(content0);
    const auto repeat = ctx.GetPresentTally(FrameKind::Repeat).Since(repeat0);
    const auto waits = ctx.GetRepeatWaitAttempts() - waits0;
    const auto markers = backend.PollTelemetry();
    const auto trace = ctx.GetPresentTrace().Snapshot();
    const auto dropped = ctx.GetPresentTrace().Dropped();
    const bool traceComplete = dropped == dropped0 && trace.size() >= trace0;
    if (!traceComplete) {
        std::fprintf(stderr, "Repeat self-test lost its Present trace baseline (ring drops %llu -> %llu); "
                             "paced interval evidence unavailable.\n",
                     static_cast<unsigned long long>(dropped0), static_cast<unsigned long long>(dropped));
    }
    const auto interval = traceComplete ? std::span(trace).subspan(trace0) : std::span<const core::FrameTrace>{};
    uint64_t traceMarkers = 0, traceViolations = 0;
    for (const auto& f : interval) {
        if (f.kind == FrameKind::Content && f.markerId) ++traceMarkers;
        if (f.kind == FrameKind::Repeat && (f.markerId || f.lastInputSeq != UINT64_MAX || f.cut ||
            f.loadTimestampReserved || !f.waitedOnWaitable || !f.fence || f.interval != 0 ||
            f.flags != DXGI_PRESENT_ALLOW_TEARING)) ++traceViolations;
    }
    const auto count = static_cast<uint64_t>(realFrames);
    const auto outcomes = [&](RepeatResult r) {
        const auto i = static_cast<size_t>(r);
        return ctx.GetRepeatOutcomes()[i] - outcomes0[i];
    };
    const bool conserved = content.attempts == count && content.attempts == content.successes + content.failures &&
        repeat.attempts == repeat.successes + repeat.failures &&
        ctx.GetPresentCallCount() - attempts0 == content.attempts + repeat.attempts &&
        ctx.GetWaitableAdmissions() - admissions0 == content.attempts + repeat.attempts &&
        repeat.successes == outcomes(RepeatResult::Presented) &&
        repeat.failures == outcomes(RepeatResult::PresentFailed) + outcomes(RepeatResult::Occluded) &&
        waits == repeat.attempts + outcomes(RepeatResult::WaitTimeout) + outcomes(RepeatResult::WaitFailed);
    const bool markerPass = traceComplete && traceMarkers == count && traceViolations == 0 &&
        (!marker0.supported || (markers.calledSleepCount - marker0.calledSleepCount == count &&
          markers.completedMarkerFrames - marker0.completedMarkerFrames == count && markers.pairingViolationCount == 0));
    const bool occluded = smokeOccluded || content.occluded || repeat.occluded;
    const bool unsupported = !ctx.IsTearingSupported();
    const bool verified = available && realFrames == 120 && repeat.successes > 0 && !occluded;
    const bool passed = fakePassed && conserved && markerPass && (mode == KeepAlive::Off ?
        repeat0.attempts == 0 && repeat.attempts == 0 && waits0 == 0 && waits == 0 :
        ((verified && !ctx.HasFailed()) || occluded || unsupported));
    evidence = RepeatEvidence(ctx, mode, trace, ctx.GetPresentTally(FrameKind::Content),
                              ctx.GetPresentTally(FrameKind::Repeat), {}, ctx.GetRepeatWaitAttempts());
    evidence["paced_interval"] = traceComplete ? RepeatEvidence(ctx, mode, interval, content, repeat, outcomes0, waits) :
                                                 Json(nullptr);
    evidence["trace_complete"] = traceComplete;
    evidence["trace_dropped_before"] = dropped0;
    evidence["trace_dropped_after"] = dropped;
    evidence["fake_clock"] = fake;
    evidence["status"] = !traceComplete ? "failed_trace_incomplete" :
        mode == KeepAlive::Off ? "off" : occluded ? "unverified_occluded" :
        unsupported ? "unverified_tearing_unsupported" : verified ? "verified" : "failed";
    evidence["real_frames"] = realFrames;
    evidence["marker_frames"] = traceComplete ? Json(traceMarkers) : Json(nullptr);
    evidence["violations"] = traceComplete ? Json(traceViolations) : Json(nullptr);
    evidence["conserved"] = conserved;
    evidence["passed"] = passed;
    return passed;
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
    for (; smokeFrames < 120 && !ctx.HasFailed() && window.ProcessMessages(); ++smokeFrames) {
        const auto started = Clock::now();
        frames.Render(smokeFrames * 0.001);
        sumCpu += std::chrono::duration<double, std::milli>(Clock::now() - started).count();
    }
    ctx.WaitForGpuIdle();
    const auto snapshot = backend.PollTelemetry();
    const uint64_t presents = ctx.GetPresentCallCount();
    const auto markedFrames = static_cast<uint64_t>(smokeFrames);
    const bool markersPassed = !snapshot.supported ||
        (snapshot.calledSleepCount == markedFrames && snapshot.completedMarkerFrames == markedFrames &&
         snapshot.pairingViolationCount == 0 && (opt.flashIntervalMs <= 0.0 || snapshot.flashMarkerCount > 0));
    Json keepAliveEvidence;
    const bool keepAlivePassed = VerifyRepeatBackend(ctx, window, frames, backend, opt.keepAlive, keepAliveEvidence);
    // Every presenting transaction including calibration and repeat admitted exactly once.
    // The pure-compute calibration submitted work without admitting a Present.
    const bool admissionPassed = ctx.GetWaitableAdmissions() == ctx.GetPresentCallCount() &&
                                 ctx.GetComputeSubmissions() > 0;
    const bool smokePassed = smokeFrames == 120 || (opt.keepAlive != core::KeepAlive::Off &&
        ctx.GetPresentTally(core::FrameKind::Content).occluded > 0);
    const bool passed = adapterOk && calibOk && loadPassed && smokePassed && markersPassed &&
                        keepAlivePassed && admissionPassed;
    auto json = LatencyJson(snapshot, cap, opt.latencyMode);
    json["keepAlivePresents"] = ctx.GetKeepAlivePresentCount();
    json["keepAlive"] = std::move(keepAliveEvidence);
    json["admission"] = {{"waitable_admissions", ctx.GetWaitableAdmissions()},
                         {"present_count", ctx.GetPresentCallCount()},
                         {"compute_submissions", ctx.GetComputeSubmissions()}, {"passed", admissionPassed}};
    json["adapter"] = AdapterJson(adapter);
    json["adapter"]["physical"] = adapterOk;
    json["tearingSupported"] = ctx.IsTearingSupported();
    json["msaaSampleCount"] = scene.GetMsaaSampleCount();
    json["agentAssetsLoaded"] = scene.HasLoadedAgentAssets();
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

std::string HexHr(int32_t hr) {
    char text[11]{};
    std::snprintf(text, sizeof(text), "0x%08X", static_cast<unsigned>(hr));
    return text;
}

// Opt-in via VRR_M65_PROFILE=1 on the hidden screenshot task. No profiling queries on normal frames.
bool ProfileM65Agents(Dx12Context& ctx, Win32Window& window, ShootingRangeScene& scene,
                      const std::filesystem::path& dir, FILE* log) {
    using Microsoft::WRL::ComPtr;
    using Fixture = ShootingRangeScene::Fixture;
    constexpr UINT n = 10'000, warmup = 500, ticksPerFrame = 4;
    constexpr UINT64 statsOffset = n * ticksPerFrame * sizeof(uint64_t);
    constexpr SIZE_T byteCount = statsOffset + n * sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS);
    auto* device = ctx.GetDevice();
    const auto check = [](HRESULT hr, const char* message) {
        if (FAILED(hr)) throw std::runtime_error(std::string(message) + ": " + HexHr(hr));
    };
    UINT64 gpuHz = 0;
    check(ctx.GetCommandQueue()->GetTimestampFrequency(&gpuHz), "Agent fixture timestamp frequency");
    const auto makeQueries = [&](D3D12_QUERY_HEAP_TYPE type, UINT count) {
        ComPtr<ID3D12QueryHeap> heap;
        const D3D12_QUERY_HEAP_DESC desc{type, count, 0};
        check(device->CreateQueryHeap(&desc, IID_PPV_ARGS(&heap)), "Agent fixture query heap");
        return heap;
    };
    auto ticks = makeQueries(D3D12_QUERY_HEAP_TYPE_TIMESTAMP, n * ticksPerFrame);
    auto stats = makeQueries(D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS, n);
    ComPtr<ID3D12Resource> readback;
    const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK, D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                    D3D12_MEMORY_POOL_UNKNOWN, 1, 1};
    const D3D12_RESOURCE_DESC buffer{D3D12_RESOURCE_DIMENSION_BUFFER, 0, byteCount, 1, 1, 1,
                                    DXGI_FORMAT_UNKNOWN, {1, 0}, D3D12_TEXTURE_LAYOUT_ROW_MAJOR,
                                    D3D12_RESOURCE_FLAG_NONE};
    check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
                                          nullptr, IID_PPV_ARGS(&readback)), "Agent fixture readback");
    const auto percentile = [](auto& v, size_t pct) {
        const auto rank = v.begin() + (pct * v.size() + 99) / 100 - 1;
        std::nth_element(v.begin(), rank, v.end());
        return *rank;
    };
    const auto gpuMs = [=](uint64_t t) { return 1000.0 * static_cast<double>(t) / static_cast<double>(gpuHz); };
    const auto cpuMs = [&](int64_t t) { return core::TickToNs(t, ctx.GetQpcFrequency()) / 1e6; };
    Json groups = Json::array();
    ctx.SetSyncMode(ctx.IsTearingSupported() ? SyncMode::Fixed_VSyncOff_Tearing : SyncMode::Fixed_FastSync_Sim);
    const auto plan = core::MakeRangeScene();
    const SceneCameraInput camera{};
    try {
        for (const auto& faction : core::kTargetFactions) {
            scene.SetTargetFaction(faction.id);
            auto scaledPlan = plan;
            scaledPlan.meshHeadCenterY = scene.GetMeshHeadCenterY();
            const auto sample = core::SampleScene(scaledPlan, core::ToTimeNs(1.233));
            for (unsigned block = 0; block < 3; ++block) {
                for (unsigned arm = 0; arm < 2; ++arm) {
                    const bool back = (block + arm) % 2 != 0;
                    const auto fixture = back ? Fixture::ColorBack : Fixture::ColorNone;
                    std::vector<double> cpu(n), cpuTotal(n), agent(n), gpu(n);
                    std::vector<uint64_t> ps(n);
                    FrameWork work;
                    work.record = [&](core::FrameTrace&) { scene.Render(ctx, camera, 1.233, sample, {}, fixture); };
                    for (UINT i = 0; i < warmup; ++i) {
                        if (!window.ProcessMessages() || ctx.ExecutePresentTransaction(core::FrameKind::Calibration, work).hr != S_OK)
                            throw std::runtime_error("Agent fixture warmup not presentable");
                    }
                    UINT i = 0;
                    const auto stamp = [&](UINT slot) {
                        ctx.GetCommandList()->EndQuery(ticks.Get(), D3D12_QUERY_TYPE_TIMESTAMP, i * ticksPerFrame + slot);
                    };
                    const ShootingRangeScene::AgentPassHooks hooks{
                        [&] { stamp(1); ctx.GetCommandList()->BeginQuery(stats.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, i); },
                        [&] { ctx.GetCommandList()->EndQuery(stats.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, i); stamp(2); }};
                    work.record = [&](core::FrameTrace&) {
                        stamp(0);
                        scene.Render(ctx, camera, 1.233, sample, {}, fixture, &hooks);
                        stamp(3);
                        if (i + 1 == n) {
                            auto* cmd = ctx.GetCommandList();
                            cmd->ResolveQueryData(ticks.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, n * ticksPerFrame, readback.Get(), 0);
                            cmd->ResolveQueryData(stats.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0, n, readback.Get(), statsOffset);
                        }
                    };
                    for (; i < n; ++i) {
                        if (!window.ProcessMessages()) throw std::runtime_error("Agent fixture interrupted");
                        const auto f = ctx.ExecutePresentTransaction(core::FrameKind::Calibration, work);
                        if (f.hr != S_OK) throw std::runtime_error("Agent fixture not presentable");
                        cpu[i] = cpuMs(f.trace.submitEnd - f.trace.submitStart);
                        cpuTotal[i] = cpuMs(f.trace.presentOut - f.trace.wake);
                    }
                    ctx.WaitForGpuIdle();
                    void* mapped = nullptr;
                    const D3D12_RANGE readRange{0, byteCount};
                    check(readback->Map(0, &readRange, &mapped), "Agent fixture readback map");
                    const auto* t = static_cast<const uint64_t*>(mapped);
                    const auto* p = reinterpret_cast<const D3D12_QUERY_DATA_PIPELINE_STATISTICS*>(
                        static_cast<const uint8_t*>(mapped) + statsOffset);
                    for (i = 0; i < n; ++i, t += ticksPerFrame) {
                        agent[i] = gpuMs(t[2] - t[1]);
                        gpu[i] = gpuMs(t[3] - t[0]);
                        ps[i] = p[i].PSInvocations;
                    }
                    const D3D12_RANGE noWrites{0, 0};
                    readback->Unmap(0, &noWrites);
                    groups.push_back({{"faction", faction.cliName}, {"cull", back ? "back" : "none"},
                        {"block", block + 1}, {"samples", n}, {"agent_p50_ms", percentile(agent, 50)},
                        {"agent_p95_ms", percentile(agent, 95)}, {"agent_ps_invocations_p50", percentile(ps, 50)},
                        {"agent_ps_invocations_p95", percentile(ps, 95)}, {"scene_resolve_gpu_p95_ms", percentile(gpu, 95)},
                        {"cpu_record_submit_p95_ms", percentile(cpu, 95)}, {"cpu_transaction_p95_ms", percentile(cpuTotal, 95)}});
                    std::fprintf(log, "Profiled %s %s block %u (%u frames)\n", faction.cliName, back ? "BACK" : "NONE", block + 1, n);
                }
            }
        }
    } catch (...) {
        ctx.WaitForGpuIdle(); // the query heaps and destination must outlive submitted work
        throw;
    }
    std::ofstream out(dir / "m65_agent_profile.json");
    out << Json{{"width", ctx.GetWidth()}, {"height", ctx.GetHeight()}, {"msaa", scene.GetMsaaSampleCount()},
                {"gpu_timestamp_hz", gpuHz}, {"groups", std::move(groups)}}.dump(2) << '\n';
    return static_cast<bool>(out);
}

bool CaptureM65Fixtures(Dx12Context& ctx, Win32Window& window, ShootingRangeScene& scene,
                        const std::filesystem::path& dir, FILE* log) {
    using Fixture = ShootingRangeScene::Fixture;
    using core::MovingTargetId;
    using core::TargetFaction;
    ShootingRangeScene fixed4x;
    std::string error;
    if (scene.GetMsaaSampleCount() != 4 && !fixed4x.Initialize(ctx, &error, 4)) {
        std::fprintf(stderr, "M6.5 4x comparison unavailable: %s\n", error.c_str());
        return false;
    }
    auto& compare = scene.GetMsaaSampleCount() == 4 ? scene : fixed4x;
    for (auto* s : {&scene, &compare}) {
        s->SetLightingPreset(LightingPreset::BrightNeutral);
        s->SetProjection(core::kCs2DefaultFovDeg, core::AspectRatioPreset::Ratio16_9);
        s->SetTargetFaction(TargetFaction::CT);
    }
    const auto capture = [&](ShootingRangeScene& s, const std::string& name, const SceneCameraInput& camera,
                             double seconds, core::SceneLayout layout, Fixture fixture) {
        if (!window.ProcessMessages() || ctx.HasFailed()) return false;
        auto plan = core::MakeRangeScene(layout);
        plan.meshHeadCenterY = s.GetMeshHeadCenterY();
        plan.eyeX = camera.moveOffsetX;
        plan.eyeY = camera.eyeY;
        plan.eyeZ = camera.moveOffsetZ;
        const auto sample = core::SampleScene(plan, core::ToTimeNs(seconds));
        bool ok = false;
        FrameWork work;
        work.record = [&](core::FrameTrace&) { s.Render(ctx, camera, seconds, sample, {}, fixture); };
        work.readback = [&] { ok = FrameReadbackExporter::ExportBackBufferToPng(ctx, PathUtf8(dir / name), &error); };
        const auto result = ctx.ExecutePresentTransaction(core::FrameKind::Readback, work);
        if (!ok || FAILED(result.hr)) {
            std::fprintf(stderr, "Capture %s failed: %s\n", name.c_str(), error.c_str());
            return false;
        }
        std::fprintf(log, "Captured %s (%ux)\n", name.c_str(), s.GetMsaaSampleCount());
        return true;
    };
    using enum core::SceneLayout;
    // At its natural leftmost x=0.2 m, align Far40m with the 0.10 m door gap by moving the eye,
    // not by changing the trajectory (the unshifted trajectory never crosses x=0).
    const double doorTime = core::ComputeMovingTargetLeftmostTimeSec(MovingTargetId::Far40m);
    const auto farCenter = core::EvaluateMovingTargetCenter(MovingTargetId::Far40m, doorTime);
    const double doorZ = core::kCorridorOccluders[3].z;
    const double nearRight = core::kPi / core::LegacySine(MovingTargetId::Near5m).omega;
    const SceneCameraInput door{.moveOffsetX = -farCenter.x * doorZ / (farCenter.z - doorZ)};
    const SceneCameraInput side{.yawDeg = -7.0, .moveOffsetX = 2.0};
    struct Pose { const char* suffix; SceneCameraInput cam; double sec; };
    const Pose poses[] = {{"", {}, 1.233}, {"_door", door, doorTime}, {"_side", side, 1.233},
                          {"_left", {}, 0.0}, {"_right", {}, nearRight}};
    bool ok = true;
    for (const auto& test : poses) {
        if (!*test.suffix) continue;
        const std::string stem = "m65" + std::string(test.suffix);
        const std::string mask = test.suffix == std::string_view("_door") ? "m65_mask" : stem + "_id";
        ok &= capture(compare, stem + ".png", test.cam, test.sec, Experiment, Fixture::ColorNone);
        ok &= capture(compare, stem + "_legacy.png", test.cam, test.sec, LegacyLayout, Fixture::ColorNone);
        ok &= capture(compare, mask + ".png", test.cam, test.sec, Experiment, Fixture::IdNone);
        ok &= capture(compare, mask + "_legacy.png", test.cam, test.sec, LegacyLayout, Fixture::IdNone);
    }
    for (const auto& faction : core::kTargetFactions) {
        compare.SetTargetFaction(faction.id);
        for (const auto& test : poses) {
            const std::string stem = "m65_" + std::string(faction.cliName) + test.suffix;
            ok &= capture(compare, stem + "_none.png", test.cam, test.sec, Experiment, Fixture::ColorNone);
            ok &= capture(compare, stem + "_back.png", test.cam, test.sec, Experiment, Fixture::ColorBack);
            ok &= capture(compare, stem + "_none_id.png", test.cam, test.sec, Experiment, Fixture::IdNone);
            ok &= capture(compare, stem + "_back_id.png", test.cam, test.sec, Experiment, Fixture::IdBack);
        }
        // Separately pair the legacy layout at the door so Far40m is also tested where visible.
        const std::string stem = "m65_" + std::string(faction.cliName) + "_door_legacy";
        ok &= capture(compare, stem + "_none.png", door, doorTime, LegacyLayout, Fixture::ColorNone);
        ok &= capture(compare, stem + "_back.png", door, doorTime, LegacyLayout, Fixture::ColorBack);
        ok &= capture(compare, stem + "_none_id.png", door, doorTime, LegacyLayout, Fixture::IdNone);
        ok &= capture(compare, stem + "_back_id.png", door, doorTime, LegacyLayout, Fixture::IdBack);
    }
    ShootingRangeScene direct;
    if (scene.GetMsaaSampleCount() != 1 && !direct.Initialize(ctx, &error, 1)) {
        std::fprintf(stderr, "M6.5 direct-draw readback unavailable: %s\n", error.c_str());
        return false;
    }
    scene.SetTargetFaction(TargetFaction::CT);
    auto& single = scene.GetMsaaSampleCount() == 1 ? scene : direct;
    ok &= capture(single, "m65_1x_readback.png", door, doorTime, Experiment, Fixture::ColorNone);
    ctx.WaitForGpuIdle();
    wchar_t profile[2]{};
    if (ok && GetEnvironmentVariableW(L"VRR_M65_PROFILE", profile, _countof(profile)) == 1 && profile[0] == L'1')
        ok = ProfileM65Agents(ctx, window, compare, dir, log);
    return ok;
}

// Offline fixture: the ID shader preserves the color path's geometry and depth,
// but uses 1x rasterization so every red pixel is a full coverage sample.
bool CapturePracticeMasks(Dx12Context& ctx, Win32Window& window, const std::filesystem::path& output) {
    const auto dir = output/"m66_masks";
    std::error_code ec;
    std::filesystem::create_directories(dir,ec);
    if (ec) return false;
    ShootingRangeScene scene;
    std::string error;
    if (!scene.Initialize(ctx,&error,1)) { std::fprintf(stderr,"Practice ID scene: %s\n",error.c_str()); return false; }
    std::ofstream manifest(dir/"manifest.csv");
    manifest << "depth_m,side,frame,content_ns,body_silhouette_ns,silhouette_ns,head10_ns,center_ns,png\n";
    constexpr core::TimeNs dt = 4'166'667; // 240 content frames/s, not a display measurement
    for (const auto depth : core::kPracticeDepths) for (const int side : {-1,1}) {
        const auto plan = core::BuildPractice({core::PathKind::CoverPeek,depth,side,false,false,8,scene.GetAgentCoverClearances()},6601);
        const auto expected = (*plan.firstBodySilhouette+dt-1)/dt;
        for (auto index = expected-2; index <= expected+3; ++index) {
            if (!window.ProcessMessages() || ctx.HasFailed()) return false;
            const auto time = index*dt;
            const auto sample = core::SamplePractice(plan,time);
            const auto name = std::to_string(static_cast<int>(depth))+"m_"+(side < 0 ? "L_" : "R_")+std::to_string(index)+".png";
            bool saved = false;
            FrameWork work;
            work.record = [&](core::FrameTrace&) { scene.Render(ctx,{},core::Seconds(time),sample,{},ShootingRangeScene::Fixture::IdNone); };
            work.readback = [&] { saved = FrameReadbackExporter::ExportBackBufferToPng(ctx,PathUtf8(dir/name),&error); };
            if (FAILED(ctx.ExecutePresentTransaction(core::FrameKind::Readback,work).hr) || !saved) {
                std::fprintf(stderr,"Practice ID readback: %s\n",error.c_str()); return false;
            }
            manifest << depth << ',' << side << ',' << index << ',' << time << ',' << *plan.firstBodySilhouette << ','
                << *plan.firstSilhouette << ',' << *plan.firstHead10 << ',' << *plan.firstCenter << ',' << name << '\n';
        }
    }
    ctx.WaitForGpuIdle();
    return static_cast<bool>(manifest);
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
    using vrr::ui::UiCameraMode;
    using vrr::core::BlindCameraMode;
    using vrr::core::BlindComparisonKind;
    using vrr::core::FluctuationMode;
    struct Shot {
        const char* name;
        LightingPreset preset;
        InteractiveLab::ScreenshotSetup setup;
        bool flash = false;
        double timeSec = 1.233;
        std::optional<core::LockPhase> phase;
    };
    constexpr auto nearTarget = vrr::core::MovingTargetId::Near5m;
    const Shot shots[] = {
        {"m4_console_overview.png", LightingPreset::BrightNeutral,
         {.tab = ConsoleTab::Waveform, .uiCameraMode = UiCameraMode::SingleFlick,
          .fluctuationMode = FluctuationMode::Async, .targetAvgFps = 300.0}},
        {"m5_console_tearing.png", LightingPreset::BrightNeutral,
         {.tab = ConsoleTab::Waveform, .syncMode = SyncMode::Fixed_VSyncOff_Tearing}},
        {"m4_playback_clean.png", LightingPreset::BrightNeutral, {.playback = true}},
        {"m4_dark_stress.png", LightingPreset::DarkStress, {}},
        {"m4_osltt_flash.png", LightingPreset::BrightNeutral, {}, true},
        {"m4_console_latency_tab.png", LightingPreset::BrightNeutral, {.tab = ConsoleTab::Latency}},
        {"m64_early.png", LightingPreset::BrightNeutral, {.tab = ConsoleTab::Latency}},
        {"m64_deep.png", LightingPreset::BrightNeutral, {.tab = ConsoleTab::Latency,
          .queueFixture = QueueEvidenceFixture::SimulatedDeep}},
        {"m4_blind_test_ui.png", LightingPreset::BrightNeutral,
         {.tab = ConsoleTab::Blind, .fluctuationMode = FluctuationMode::Async, .targetAvgFps = 300.0}},
        {"m5_console_scene_tab.png", LightingPreset::BrightNeutral, {.tab = ConsoleTab::Scene}},
        {"m5_console_score_tab.png", LightingPreset::BrightNeutral, {.tab = ConsoleTab::Score}},
        {"m5_target_lock.png", LightingPreset::BrightNeutral, {.lockTarget = nearTarget}},
        {"m5_flick_landed.png", LightingPreset::BrightNeutral, {.landedFlickTarget = nearTarget, .crosshairOnly = true}},
        {"m5_aspect_4_3.png", LightingPreset::BrightNeutral,
         {.aspect = vrr::core::AspectRatioPreset::Ratio4_3, .crosshairOnly = true}},
        {"m5_target_t_phoenix.png", LightingPreset::BrightNeutral,
         {.targetFaction = vrr::core::TargetFaction::T, .crosshairOnly = true}},
        {"m57_blind_fps_headtrack_ui.png", LightingPreset::BrightNeutral,
         {.tab = ConsoleTab::Blind, .blindComparisonKind = BlindComparisonKind::FrameRate,
          .blindCameraMode = BlindCameraMode::HeadTrack}},
        {"m57_blind_countdown_leftmost.png", LightingPreset::BrightNeutral, {.blindCountdownPreview = true}},
        {"m57_blind_headtrack_hud.png", LightingPreset::BrightNeutral, {.blindHeadTrackPreview = true}},
        {"m61_hold.png", LightingPreset::BrightNeutral,
         {.lockTarget = nearTarget, .crosshairOnly = true, .humanLock = true}, false, 1.575, core::LockPhase::Hold},
        {"m61_catch.png", LightingPreset::BrightNeutral,
         {.lockTarget = nearTarget, .crosshairOnly = true, .humanLock = true}, false, 1.755, core::LockPhase::CatchDecel},
        {"m62_legacy.png", LightingPreset::BrightNeutral, {.tab = ConsoleTab::Score, .scoreFixture = 1}},
        {"m62_bound.png", LightingPreset::DarkStress, {.crosshairOnly = true, .scoreFixture = 2}},
        {"m62_overlay.png", LightingPreset::BrightNeutral, {.tab = ConsoleTab::Score, .scoreFixture = 3}},
        {"m63_home.png", LightingPreset::BrightNeutral, {.workbenchPage = vrr::app::Page::Home}},
        {"m63_review.png", LightingPreset::BrightNeutral, {.workbenchPage = vrr::app::Page::Review}},
        {"m63_cancel.png", LightingPreset::BrightNeutral, {.workbenchPage = vrr::app::Page::Home, .cancelPreview = true}},
        {"m66_hidden.png", LightingPreset::DarkStress, {.practiceFixture = 1}},
        {"m66_exposed.png", LightingPreset::BrightNeutral, {.practiceFixture = 2}},
        {"m66_stop.png", LightingPreset::BrightNeutral, {.practiceFixture = 3}},
        {"m66_adad.png", LightingPreset::BrightNeutral, {.crosshairOnly = true, .practiceFixture = 4}},
        {"m66_practice.png", LightingPreset::BrightNeutral, {.crosshairOnly = true, .practiceFixture = 5}},
        {"m67_blind.png", LightingPreset::BrightNeutral, {.studyFixture = 1}},
        {"m67_vote.png", LightingPreset::BrightNeutral, {.studyFixture = 2}},
        {"m67_review.png", LightingPreset::BrightNeutral, {.workbenchPage = vrr::app::Page::Review, .studyFixture = 3}},
        {"m67_gray02.png", LightingPreset::BrightNeutral, {.grayStep = 1}},
        {"m67_gray05.png", LightingPreset::BrightNeutral, {.grayStep = 2}},
        {"m67_gray10.png", LightingPreset::BrightNeutral, {.grayStep = 3}},
        {"camera_guide_16_9.png", LightingPreset::BrightNeutral,
         {.aspect = vrr::core::AspectRatioPreset::Ratio16_9, .crosshairOnly = true, .cameraGuide = true}},
        {"camera_guide_4_3_stretched.png", LightingPreset::BrightNeutral,
         {.aspect = vrr::core::AspectRatioPreset::Ratio4_3, .crosshairOnly = true, .cameraGuide = true}},
    };
    lab.SelectScreenshot({});
    for (int i = 0; i < 128; ++i) {
        if (!window.ProcessMessages()) return false;
        frames.Render(i * 0.003, &lab, false, true);
    }
    bool allOk = true;
    for (const auto& shot : shots) {
        scene.SetLightingPreset(shot.preset);
        lab.SelectScreenshot(shot.setup);
        for (int i = 0; i < 3; ++i) {
            if (!window.ProcessMessages()) return false;
            frames.Render(1.23 + i * 0.001, &lab, shot.flash, true);
        }
        const auto path = opt.screenshotDir / shot.name;
        std::string error;
        std::optional<DemoLockProbe> probe;
        if (!frames.Capture(shot.timeSec, shot.flash, path, &error, lab, shot.phase ? &probe : nullptr)) {
            std::fprintf(stderr, "Capture %s failed: %s\n", shot.name, error.c_str());
            allOk = false;
            continue;
        }
        if (shot.phase) {
            if (!probe || probe->sample.phase != *shot.phase || probe->elapsed != core::ToTimeNs(shot.timeSec)) {
                std::fprintf(stderr, "Unexpected HumanLock phase or time in %s\n", shot.name);
                allOk = false;
            }
            if (probe) {
                const auto& sample = probe->sample;
                std::fprintf(log, "%s T_ns=%lld phase=%s yaw=%.9f yawError=%.9f pitchError=%.9f\n", shot.name,
                    static_cast<long long>(probe->elapsed), core::LockPhaseName(sample.phase).data(),
                    sample.yawDeg, sample.yawError, sample.pitchError);
            }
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
    return allOk && CapturePracticeMasks(ctx,window,opt.screenshotDir) && (!opt.captureM65Fixtures || CaptureM65Fixtures(ctx, window, scene, opt.screenshotDir, log));
}

struct CaptureEvidence {
    Json summary;
    std::vector<core::PresentMonRow> pmRows;
    core::GpuClockSample gpuBefore, gpuAfter;
    std::string runError;
};

Json FinishPresentMon(core::PresentMonSession& session, const std::filesystem::path& path, std::string error,
                      std::vector<core::PresentMonRow>& pmRows) {
    auto warn = [&](const std::string& reason) -> Json {
        std::fprintf(stderr, "PresentMon warning: %s (check installation and ETW permissions).\n", reason.c_str());
        return {{"captured", false}, {"csv_path", PathUtf8(path)}, {"error", reason}};
    };
    if (!error.empty() || !session.Stop(5000, &error)) return warn(error);
    auto capture = session.ReadCapturedCsv();
    if (!capture.ok) return warn(capture.error);

    const auto summary = core::BuildLatencySummary(capture.data);
    pmRows = std::move(capture.data.presentRows);
    std::fprintf(stderr, "PresentMon: %zu frame intervals, %.3f ms mean / %.3f ms p99, %.1f%% independent flip\n",
                 summary.presentStats.count, summary.presentStats.avgMs, summary.presentStats.p99Ms,
                 100.0 * summary.independentFlipRatio);
    return {{"captured", true}, {"csv_path", PathUtf8(path)}, {"frame_interval_samples", summary.presentStats.count},
            {"frame_interval_definition", "presentmon_v1_ms_between_presents"},
            {"frame_interval_mean_ms", summary.presentStats.avgMs}, {"frame_interval_p99_ms", summary.presentStats.p99Ms},
            {"display_interval_samples", summary.displayStats.count}, {"display_mean_ms", summary.displayStats.avgMs},
            {"display_p99_ms", summary.displayStats.p99Ms}, {"ms_until_displayed_mean", summary.msUntilDisplayedMeanMs},
            {"pc_latency_mean_ms", capture.data.pcLatency.empty() ? Json(nullptr) : Json(summary.pcLatencyMeanMs)},
            {"independent_flip_ratio", summary.independentFlipRatio}};
}

bool RunTimed(Dx12Context& ctx, Win32Window& window, FrameRenderer& frames, SyntheticGpuLoad& load,
              ILowLatencyBackend& backend, const Options& opt, FILE* log, CaptureEvidence& evidence) {
    frames.LogLockProbe(log, opt.motionSeed.value_or(core::kDemoMotionSeed));
    if (opt.gpuIterations) load.SetFixedIterations(*opt.gpuIterations);
    else if (opt.gpuLoadMs > 0.0) {
        if (!CalibrateGpuLoad(ctx, window, frames, load, opt.gpuLoadMs) || !load.GetCurrentIterations()) return false;
        load.SetEnabled(true);
    }
    if (window.ShouldQuit()) return false;

    // CPU-paced vsync baseline only. Don't layer a sleep over active driver pacing,
    // uncapped tearing modes, or a run intentionally saturating the GPU.
    std::optional<vrr::core::FramePacer> pacer;
    const double refreshHz = ctx.GetAdapterInfo().refreshHz;
    if (!load.IsEnabled() &&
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
        cfg.presentQpc = true;
        presentMon.Start(cfg, &error);
    }

    evidence.gpuBefore = load.SampleClock(ctx);
    frames.BeginLiveEpoch();
    const auto start = Clock::now();
    const auto elapsed = [&] { return std::chrono::duration<double>(Clock::now() - start).count(); };
    double nextHitchSec = opt.hitchMs > 0.0 ? opt.hitchIntervalSec : 0.0;
    uint64_t hitchCount = 0;
    uint64_t count = 0;
    while (elapsed() < opt.runSeconds && window.ProcessMessages()) {
        if (pacer) pacer->WaitFrame(1000.0 / refreshHz);
        const double timeSec = elapsed();
        if (timeSec >= opt.runSeconds) break;
        if (opt.hitchMs > 0.0 && timeSec >= nextHitchSec) {
            const auto hitch = std::chrono::duration_cast<Clock::duration>(
                std::chrono::duration<double, std::milli>(opt.hitchMs));
            std::this_thread::sleep_for(hitch);
            while (nextHitchSec <= elapsed()) nextHitchSec += opt.hitchIntervalSec;
            ++hitchCount;
        }
        frames.Render(0.0);
        ++count;
    }
    const double duration = elapsed();
    if (hitchCount > 0) {
        std::fprintf(log, "Injected %llu hitches of %.3f ms every %.3f s\n",
                     static_cast<unsigned long long>(hitchCount), opt.hitchMs, opt.hitchIntervalSec);
    }
    ctx.WaitForGpuIdle();
    evidence.gpuAfter = load.SampleClock(ctx);
    load.CollectCompleted(ctx);
    if (!opt.presentMonCsv.empty())
        evidence.summary = FinishPresentMon(presentMon, opt.presentMonCsv, std::move(error), evidence.pmRows);
    std::fprintf(log, "Ran %llu frames in %.3f s\n", static_cast<unsigned long long>(count), duration);
    return count > 0;
}

void RunInteractive(Win32Window& window, FrameRenderer& frames, InteractiveLab& lab, double maxSeconds) {
    frames.BeginLiveEpoch();
    const auto started = Clock::now();
    while (window.ProcessMessages()) {
        lab.Pace();
        const double elapsed = std::chrono::duration<double>(Clock::now() - started).count();
        if (maxSeconds > 0.0 && elapsed >= maxSeconds) break;
        frames.Render(0.0, &lab);
    }
}

Json Quantiles(std::vector<double>& values) {
    if (values.empty()) return {{"samples", 0}, {"p50", nullptr}, {"p95", nullptr}, {"p99", nullptr}};
    std::sort(values.begin(), values.end());
    const auto at = [&](size_t pct) { return values[(values.size() * pct + 99) / 100 - 1]; };
    return {{"samples", values.size()}, {"p50", at(50)}, {"p95", at(95)}, {"p99", at(99)}};
}

template<class T>
Json Nullable(const std::optional<T>& value) {
    return value ? Json(*value) : Json(nullptr);
}

void AppendQueueEvidence(Json& report, const Options& opt, const Dx12Context& ctx,
                         const SyntheticGpuLoad& load, LowLatencyMode actualMode, const CaptureEvidence& evidence) {
    const auto& policy = ctx.GetQueuePolicy();
    auto readbackPolicy = policy;
    readbackPolicy.maxLatency = ctx.GetMaximumLatencyReadback();
    report["queue_policy"] = core::QueuePolicyName(readbackPolicy);
    report["queue_policy_requested"] = core::QueuePolicyName(opt.queuePolicy);
    report["queue_gate"] = core::GateName(policy.gate);
    report["max_latency_requested"] = policy.maxLatency;
    report["max_latency_readback"] = readbackPolicy.maxLatency;
    report["queue_pacer_owner"] = policy.owner == core::PacerOwner::Driver ? "driver_requested" :
                                  policy.owner == core::PacerOwner::Cpu ? "cpu" : "none";
    report["queue_repeats_enabled"] = policy.repeats && ctx.IsTearingSupported() &&
        ctx.GetSyncMode() == SyncMode::Fixed_VSyncOff_Tearing && !load.IsEnabled() && actualMode == LowLatencyMode::Off;
    report["chain_epoch"] = ctx.GetChainEpoch();
    report["last_present_hr"] = HexHr(ctx.GetLastPresentHr());
    report["admission_failure"] = ctx.GetAdmissionFailure() ? Json(ctx.GetAdmissionFailure()) : Json(nullptr);
    report["run_error"] = evidence.runError.empty() ? Json(nullptr) : Json(evidence.runError);
    report["trace_definition"] = "m64.transaction.v1";
    report["present_count"] = ctx.GetPresentCallCount();
    report["waitable_admissions"] = ctx.GetWaitableAdmissions();
    report["compute_submissions"] = ctx.GetComputeSubmissions();
    report["repeat_count"] = ctx.GetKeepAlivePresentCount();
    report["repeat_skipped"] = ctx.GetRepeatSkipped();
    report["keepalive"] = RepeatEvidence(ctx, opt.keepAlive, ctx.GetPresentTrace().Snapshot(),
        ctx.GetPresentTally(core::FrameKind::Content), ctx.GetPresentTally(core::FrameKind::Repeat),
        {}, ctx.GetRepeatWaitAttempts());
    report["trace_overwritten"] = ctx.GetPresentTrace().Dropped();
    const auto hz = ctx.GetQpcFrequency(), gpuHz = load.GetTimestampFrequency();
    const auto ticksMs = [=](int64_t ticks) { return core::TickToNs(ticks, hz) / 1e6; };
    report["qpc_freq"] = hz;
    report["gpu_timestamp_freq"] = gpuHz;
    const auto clockSample = [](core::GpuClockSample sample) -> Json {
        return sample.valid ? Json{{"gpu", sample.gpu}, {"qpc", sample.qpc}} : Json(nullptr);
    };
    report["gpu_clock_calibration"] = {{"before", clockSample(evidence.gpuBefore)},
                                      {"after", clockSample(evidence.gpuAfter)}};
    report["gpu_workload"] = {{"fixed", opt.gpuIterations.has_value()}, {"shader", SyntheticGpuLoad::ShaderId},
                              {"dispatch_groups", SyntheticGpuLoad::DispatchGroups},
                              {"threads_per_group", SyntheticGpuLoad::ThreadsPerGroup},
                              {"load_query_slots", core::kQuerySlots}, {"backbuffer_count", ctx.GetBufferCount()}};

    const auto frames = ctx.GetPresentTrace().Snapshot();
    const auto tolerance = static_cast<int64_t>(hz / 10000); // ±0.1 ms, no unbounded nearest-neighbor match
    const auto matches = core::MatchPresentRows(frames, evidence.pmRows, tolerance);
    report["pm_match_tolerance_qpc_ticks"] = tolerance;
    report["pm_rows"] = evidence.pmRows.size();
    Json records = Json::array();
    const auto phase = [](int64_t tick) { return tick ? Json(tick) : Json(nullptr); };
    struct Group {
        Json histogram = {{"app_intervals", Json::object()}, {"sync_intervals", Json::object()}};
        uint64_t count = 0, missing = 0, ambiguous = 0, mismatch = 0, dropped = 0, failed = 0, occluded = 0;
        std::vector<double> fence, waitable, sleep, present, cutSubmit, gpuQueue, drift, inflight;
        std::array<std::vector<double>, core::kGpuStageCount> stageMs;
    };
    const auto add = [](Json& object, uint32_t interval) {
        auto& value = object[std::to_string(interval)];
        value = value.is_null() ? 1u : value.get<uint64_t>() + 1;
    };
    using GroupKey = std::tuple<uint64_t, uint64_t, core::FrameKind>;
    std::map<GroupKey, Group> groups;
    uint32_t iterations = 0;
    uint64_t timestampMissing = 0, dispatchCount = 0;
    double measuredSum = 0.0;
    std::vector<double> gpuTimes;
    for (size_t i = 0; i < frames.size(); ++i) {
        const auto& f = frames[i];
        const auto& pm = matches[i];
        auto& group = groups[{f.chainEpoch, f.epoch, f.kind}];
        ++group.count;
        add(group.histogram["app_intervals"], f.interval);
        if (pm.status == core::PresentMatchStatus::Ambiguous) ++group.ambiguous;
        else if (!pm.pmSyncInterval) ++group.missing;
        else {
            add(group.histogram["sync_intervals"], *pm.pmSyncInterval);
            if (*pm.pmSyncInterval != f.interval) ++group.mismatch;
        }
        if (pm.dropped.value_or(false)) ++group.dropped;
        if (FAILED(f.hr)) ++group.failed;
        if (f.hr == DXGI_STATUS_OCCLUDED) ++group.occluded;
        const bool dispatchLoad = f.gpuIterations != 0;
        const bool hasLoadSlot = f.loadRingSlot != core::kNoLoadSlot;
        const bool timedContent = f.epoch > 0 && f.kind == core::FrameKind::Content;
        const bool haveGpu = hasLoadSlot && f.gpuEnd > f.gpuBegin && gpuHz > 0;
        const auto gpuMs = haveGpu ? std::optional((f.gpuEnd - f.gpuBegin) * 1000.0 / gpuHz) : std::nullopt;
        if (timedContent && dispatchLoad) {
            ++dispatchCount;
            iterations = f.gpuIterations;
            if (gpuMs) { gpuTimes.push_back(*gpuMs); measuredSum += *gpuMs; }
            else ++timestampMissing;
        }
        const auto alignment = haveGpu ? core::AlignGpuTick(f.gpuBegin, gpuHz, hz, evidence.gpuBefore,
                                                          evidence.gpuAfter) : core::GpuClockAlignment{};
        Json stagesMs = Json::object();
        for (uint32_t j = 0; j < core::kGpuStageCount; ++j) {
            const auto [begin, end] = f.gpuStages[j];
            const std::optional<double> ms = begin && end >= begin && gpuHz ?
                std::optional(static_cast<double>(end - begin) * 1000.0 / static_cast<double>(gpuHz)) : std::nullopt;
            stagesMs[core::GpuStageName(static_cast<core::GpuStage>(j))] = Nullable(ms);
            if (ms) group.stageMs[j].push_back(*ms);
        }
        if (alignment.calibrationDriftMs) group.drift.push_back(*alignment.calibrationDriftMs);
        const auto sceneGpu = f.gpuStages[static_cast<uint32_t>(core::GpuStage::Scene)].begin;
        const auto sceneAlignment = core::AlignGpuTick(sceneGpu, gpuHz, hz, evidence.gpuBefore, evidence.gpuAfter);
        if (sceneAlignment.qpc && f.submit > 0) group.gpuQueue.push_back(ticksMs(*sceneAlignment.qpc - f.submit));
        if (f.kind != core::FrameKind::Repeat) group.fence.push_back(ticksMs(f.fenceWaitTicks));
        if (f.waitedOnWaitable) group.waitable.push_back(ticksMs(f.waitableTicks));
        if (f.sleepStart) group.sleep.push_back(ticksMs(f.sleepEnd - f.sleepStart));
        if (f.cut && f.submit) group.cutSubmit.push_back(ticksMs(f.submit - f.cut));
        group.present.push_back(ticksMs(f.presentOut - f.presentIn));
        group.inflight.push_back(f.inflightContent);
        records.push_back({{"presentId", f.presentId}, {"chainEpoch", f.chainEpoch}, {"epoch", f.epoch},
            {"contentId", f.contentId}, {"markerId", f.markerId ? Json(f.markerId) : Json(nullptr)},
            {"kind", core::FrameKindName(f.kind)}, {"swapChainAddress", f.swapChainAddress}, {"pid", f.pid}, {"tid", f.tid},
            {"QPC_in", f.presentIn}, {"QPC_out", f.presentOut}, {"dxgiHr", HexHr(f.hr)},
            {"appInterval", f.interval}, {"appFlags", f.flags}, {"pmSyncInterval", Nullable(pm.pmSyncInterval)},
            {"pm_match", pm.status == core::PresentMatchStatus::Ambiguous ? "ambiguous" :
                         pm.status == core::PresentMatchStatus::Matched ? "matched" : "missing"},
            {"pm_dropped", Nullable(pm.dropped)}, {"backbufferIndex", f.backbufferIndex}, {"fence", f.fence},
            {"loadRingSlot", hasLoadSlot ? Json(f.loadRingSlot) : Json(nullptr)},
            {"loadSerial", hasLoadSlot ? Json(f.loadSerial) : Json(nullptr)},
            {"loadGeneration", hasLoadSlot ? Json(f.loadGeneration) : Json(nullptr)},
            {"load_timestamp_reserved", f.loadTimestampReserved}, {"gpu_iterations", f.gpuIterations},
            {"gpuBegin", haveGpu ? Json(f.gpuBegin) : Json(nullptr)}, {"gpuEnd", haveGpu ? Json(f.gpuEnd) : Json(nullptr)},
            {"gpuBegin_qpc", Nullable(alignment.qpc)}, {"gpuSceneStart_qpc", Nullable(sceneAlignment.qpc)}, {"gpu_clock_drift_ms", Nullable(alignment.calibrationDriftMs)},
            {"gpu_ms", Nullable(gpuMs)}, {"gpu_stage_ms", std::move(stagesMs)}, {"epochQpc", f.epochQpc}, {"wake", f.wake}, {"fenceReady", f.fenceReady},
            {"slotReady", f.slotReady}, {"waitable_ticks", f.waitedOnWaitable ? Json(f.waitableTicks) : Json(nullptr)},
            {"slot_fence_ticks", f.kind == core::FrameKind::Repeat ? Json(nullptr) : Json(f.fenceWaitTicks)},
            {"sleepStart", phase(f.sleepStart)}, {"sleepEnd", phase(f.sleepEnd)}, {"cut", phase(f.cut)},
            {"lastInputSeq", f.lastInputSeq != UINT64_MAX ? Json(f.lastInputSeq) : Json(nullptr)},
            {"simulationStart", phase(f.simulationStart)}, {"simulationEnd", phase(f.simulationEnd)},
            {"submitStart", phase(f.submitStart)}, {"submit", phase(f.submit)}, {"submitEnd", phase(f.submitEnd)},
            {"inflight_content_fence_proxy", f.inflightContent}});
    }
    report["gpu_iterations"] = iterations;
    report["gpu_dispatch_count"] = dispatchCount;
    report["load_timestamp_missing"] = timestampMissing;
    report["load_missing_slots"] = load.GetMissingLoadSlots();
    report["gpu_measured_ms"] = gpuTimes.empty() ? Json(nullptr) : Json(measuredSum / gpuTimes.size());
    report["gpu_dispatch_ms"] = Quantiles(gpuTimes);
    report["present_trace"] = std::move(records);
    Json grouped = Json::array();
    for (auto& [key, g] : groups) {
        auto& [chain, epoch, kind] = key;
        Json stages = Json::object();
        for (uint32_t j = 0; j < core::kGpuStageCount; ++j)
            stages[core::GpuStageName(static_cast<core::GpuStage>(j))] = Quantiles(g.stageMs[j]);
        g.histogram.update({{"chainEpoch", chain}, {"epoch", epoch}, {"kind", core::FrameKindName(kind)},
            {"count", g.count}, {"missing", g.missing}, {"ambiguous", g.ambiguous}, {"mismatch", g.mismatch},
            {"pm_dropped", g.dropped}, {"failed", g.failed}, {"occluded", g.occluded},
            {"slot_fence_ms", Quantiles(g.fence)}, {"waitable_ms", Quantiles(g.waitable)},
            {"sdk_sleep_ms", Quantiles(g.sleep)}, {"present_ms", Quantiles(g.present)},
            {"cut_to_submit_ms", Quantiles(g.cutSubmit)}, {"gpu_stage_ms", std::move(stages)},
            {"gpu_start_from_submit_ms", Quantiles(g.gpuQueue)}, {"gpu_clock_drift_ms", Quantiles(g.drift)},
            {"inflight_content_fence_proxy", Quantiles(g.inflight)}});
        grouped.push_back(std::move(g.histogram));
    }
    report["present_by_chain_epoch_kind"] = std::move(grouped);
}

bool WriteLatencyReport(const Options& opt, const Dx12Context& ctx, ILowLatencyBackend& backend,
                        const ReflexAutoCapEstimate& cap, const SyntheticGpuLoad& load, const CaptureEvidence& evidence) {
    const auto snapshot = backend.PollTelemetry();
    auto report = LatencyJson(snapshot, cap, opt.latencyMode);
    report["adapter"] = AdapterJson(ctx.GetAdapterInfo());
    report["sync_mode"] = SyncModeName(ctx.GetSyncMode());
    report["gpu_load_ms"] = opt.gpuIterations ? Json(nullptr) : Json(opt.gpuLoadMs);
    report["reflex_auto_cap"] = {{"refresh_hz", cap.refreshHz}, {"formula_3600_fps", cap.formula3600Fps},
                                 {"formula_4096_fps", cap.formula4096Fps}, {"margin_3600_ms", cap.margin3600Ms},
                                 {"margin_4096_ms", cap.margin4096Ms}};
    if (!evidence.summary.is_null()) report["presentmon"] = evidence.summary;
    AppendQueueEvidence(report, opt, ctx, load, snapshot.mode, evidence);
    std::ofstream out(NativeReportPath(opt.latencyReport));
    out << report.dump(2) << '\n';
    out.close();
    if (out) return true;
    std::fprintf(stderr, "Could not write latency report: %s\n", PathUtf8(opt.latencyReport).c_str());
    return false;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    auto opt = ParseArgs(argc, argv);
    const bool explicitReportDir = !opt.reportDir.empty();
    if (!explicitReportDir) opt.reportDir = DefaultReportRoot(VRR_REPORT_DIR);
    const auto resolveOutput = [&](std::filesystem::path& output, const char* option) {
        if (output.empty()) return 0;
        std::error_code ioError;
        auto resolved = ResolveReportPath(opt.reportDir, output, &ioError);
        if (!resolved) {
            std::fprintf(stderr, "%s: %s report output: %s\n", option,
                         ioError ? "Unavailable" : "Invalid", PathUtf8(output).c_str());
            return ioError ? 1 : 2;
        }
        output = std::move(*resolved);
        return 0;
    };
    if (int rc = resolveOutput(opt.latencyReport, "--capture-latency-report")) return rc;
    if (int rc = resolveOutput(opt.presentMonCsv, "--presentmon-csv")) return rc;
    std::string reportError;
    if (explicitReportDir && !EnsureReportDirectory(opt.reportDir, reportError)) {
        std::fprintf(stderr, "%s\n", reportError.c_str());
        return 1;
    }
    for (auto* output : {&opt.latencyReport, &opt.presentMonCsv}) {
        if (output->empty()) continue;
        if (!EnsureReportDirectory(output->parent_path(), reportError)) {
            std::fprintf(stderr, "%s\n", reportError.c_str());
            return 1;
        }
    }
    const bool showWindow = !opt.selfTest && opt.screenshotDir.empty() && !opt.headless;
    const bool interactive = showWindow && opt.runSeconds <= 0.0;
    std::optional<core::LockPlan> timedLock;
    if (!interactive && opt.lockTarget && opt.runSeconds > 0) {
        try {
            timedLock = core::MakeLockPlan(core::LegacySine(*opt.lockTarget, opt.targetSpeed),
                opt.humanLock ? core::LockStyle::HumanLockV1 : core::LockStyle::Perfect,
                core::MotionPairSeed(opt.motionSeed.value_or(core::kDemoMotionSeed)),
                opt.humanLock ? core::DemoBakeDuration(opt.runSeconds) : 0);
        } catch (const std::invalid_argument& ex) {
            std::fprintf(stderr, "Cannot compile --lock-target plan: %s\n", ex.what());
            return 1;
        }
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
    if (!ctx.Initialize(io, desktop, opt.queuePolicy, &error)) {
        std::fprintf(stderr, "DX12 init failed: %s\n", error.c_str());
        return 1;
    }
    ctx.SetSyncMode(opt.syncMode);
    const auto& adapter = ctx.GetAdapterInfo();
    const auto cap = ComputeReflexAutoCap(adapter.refreshHz);
    auto backend = CreateLowLatencyBackendForVendor(adapter.vendorId);
    if (!backend->Initialize(ctx.GetDevice(), &error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        if (opt.latencyMode != LowLatencyMode::Off) return 1;
    } else if (!backend->SetMode(opt.latencyMode)) {
        std::fprintf(stderr, "%s mode switch failed: %s\n", backend->GetName(),
                     backend->PollTelemetry().statusMessage.c_str());
        return 1;
    }

    ShootingRangeScene scene;
    if (!scene.Initialize(ctx, &error, opt.msaa)) {
        std::fprintf(stderr, "Scene init failed: %s\n", error.c_str());
        return 1;
    }
    scene.SetLightingPreset(opt.lighting);
    scene.SetProjection(opt.cs2FovDeg, opt.aspectPreset);
    scene.SetTargetFaction(opt.targetFaction);

    OslttFlashOverlay overlay;
    if (!overlay.Initialize(ctx, &error)) {
        std::fprintf(stderr, "Overlay init failed: %s\n", error.c_str());
        return 1;
    }
    if (opt.cameraGuide) {
        auto cfg = overlay.GetConfig();
        cfg.drawCameraGuide = true;
        overlay.Configure(cfg);
    }
    SyntheticGpuLoad load;
    if (!load.Initialize(ctx, &error)) {
        std::fprintf(stderr, "GPU load init failed: %s\n", error.c_str());
        return 1;
    }

    FrameRenderer frames(ctx, window, scene, overlay, load, *backend, opt.flashIntervalMs, std::move(timedLock),
                         opt.targetSpeed, opt.flickTarget ? std::optional<vrr::core::FlickDemoParams>(
                                                               vrr::core::FlickDemoParams{
                                                                   *opt.flickTarget, opt.flickDurationSec,
                                                                   opt.flickAccelWeight, opt.flickDecelWeight})
                                                         : std::nullopt);
    FILE* log = opt.selfTest ? stderr : stdout;
    bool passed = true;
    CaptureEvidence evidence;
    try {
        if (opt.selfTest && !RunSelfTest(ctx, window, frames, scene, load, *backend, opt, cap)) passed = false;
        if (interactive || !opt.screenshotDir.empty()) {
            InteractiveLab lab(ctx, window, scene, overlay, load, *backend, opt.reportDir);
            lab.SetKeepAlive(opt.keepAlive);
            if (!lab.Initialize(&error)) {
                std::fprintf(stderr, "Console initialization failed: %s\n", error.c_str());
                return 1;
            }
            if (interactive) {
                const bool calibrated = CalibrateGpuLoad(ctx, window, frames, load, opt.gpuLoadMs > 0.0 ? opt.gpuLoadMs : 4.0);
                load.SetEnabled(false);
                if (!window.ShouldQuit()) {
                    lab.ConfigureInitialProjection(opt.cs2FovDeg, opt.aspectPreset);
                    lab.ConfigureInitialTargetFaction(opt.targetFaction);
                    lab.ConfigureInitialCameraGuide(opt.cameraGuide);
                    lab.ConfigureInitialTargetLock(opt.lockTarget, opt.targetSpeed, opt.humanLock, opt.motionSeed);
                    if (opt.flickTarget) {
                        lab.ConfigureInitialFlick(opt.flickTarget, opt.flickDurationSec, opt.flickAccelWeight,
                                                  opt.flickDecelWeight);
                    }
                    if (opt.fluctuation || opt.targetFps) {
                        lab.ConfigureInitialFluctuation(opt.fluctuation.value_or(vrr::core::FluctuationMode::Async),
                                                        opt.targetFps.value_or(300.0));
                    }
                    lab.StartInteraction(calibrated, opt.gpuLoadMs);
                    if (opt.hideConsole) lab.SetConsoleVisible(false);
                    RunInteractive(window, frames, lab, opt.interactiveSeconds);
                }
            } else if (!CaptureScreenshots(ctx, window, frames, scene, lab, opt, log)) {
                passed = false;
            }
        }
        if (opt.runSeconds > 0.0 && !window.ShouldQuit()) {
            scene.SetLightingPreset(opt.lighting);
            scene.SetProjection(opt.cs2FovDeg, opt.aspectPreset);
            scene.SetTargetFaction(opt.targetFaction);
            if (!RunTimed(ctx, window, frames, load, *backend, opt, log, evidence)) passed = false;
        }

        ctx.WaitForGpuIdle();
        load.CollectCompleted(ctx);
    } catch (const std::exception& ex) {
        evidence.runError = ex.what();
        std::fprintf(stderr, "Frame execution failed: %s\n", ex.what());
        passed = false;
        // Drain already-submitted work before resources are destroyed, even on a poisoned chain.
        try { ctx.WaitForGpuIdle(); load.CollectCompleted(ctx); } catch (const std::exception&) {}
    }
    if (!opt.latencyReport.empty() && !WriteLatencyReport(opt, ctx, *backend, cap, load, evidence)) passed = false;
    return passed ? 0 : 1;
}
