#include "vrr/app/InteractiveLab.hpp"
#include "vrr/core/BuiltinCaptureSamples.hpp"
#include "vrr/app/ReportPaths.hpp"
#include <commdlg.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <nlohmann/json.hpp>
#include <utility>

namespace vrr::app {
namespace {
using namespace core;
using namespace std::chrono_literals;
using latency::ShouldBypassExternalFramePacer;

constexpr size_t kSyntheticFrames = 4096;

std::string PathUtf8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

std::filesystem::path ResolveSamplePath(const char* filename) {
    const auto probe = [filename](const std::filesystem::path& dir) -> std::filesystem::path {
        auto candidate = dir / "samples" / filename;
        std::error_code ec;
        return std::filesystem::is_regular_file(candidate, ec) ? candidate : std::filesystem::path{};
    };
    std::wstring module(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
        if (length == 0) break;
        if (length == module.size()) {
            module.resize(module.size() * 2);
            continue;
        }
        module.resize(length);
        auto dir = std::filesystem::path(module).parent_path();
        for (int level = 0; level < 3; ++level) {
            if (auto result = probe(dir); !result.empty()) return result;
            if (dir == dir.root_path()) break;
            dir = dir.parent_path();
        }
        break;
    }
    std::error_code ec;
    const auto cwd = std::filesystem::current_path(ec);
    if (!ec) {
        if (auto result = probe(cwd); !result.empty()) return result;
    }
    auto bundled = std::filesystem::path(u8"" VRR_SAMPLES_DIR) / filename;
    return std::filesystem::is_regular_file(bundled, ec) ? bundled : std::filesystem::path{};
}

void ScaleWarpOptions(WarpOptions& options, double fpsScale) {
    options.targetLow1Fps *= fpsScale;
    options.targetAvgFps *= fpsScale;
    options.targetHigh1Fps *= fpsScale;
    options.minFrametimeMs /= fpsScale;
    options.maxFrametimeMs /= fpsScale;
}

WarpOptions PresetOptions(StabilityPreset preset, double avgFps) {
    const auto profile = StabilityProfile::FromPreset(preset, avgFps / 300.0);
    WarpOptions options;
    options.targetAvgFps = profile.targetAvgFps;
    options.targetLow1Fps = profile.low1Fps;
    options.targetHigh1Fps = profile.high1Fps;
    return options;
}

ScoreDocument M62Fixture(int kind) {
    ScoreDocument d;
    if (kind == 1) {
        d.version = 1;
        d.legacy = GenerateBuiltinScore(BuiltinScoreId::Score01_SteadyTrack);
        return d;
    }
    d.meta.name = "M6.2 · deterministic 1000 Hz fixture";
    d.meta.configuredHz = 1000;
    d.scene.track = LegacySine(MovingTargetId::Near5m, 2, ToTimeNs(.32));
    d.scene.faction = static_cast<uint32_t>(TargetFaction::T);
    d.scene.pitch0 = 1; d.scene.yaw0 = 10;
    d.plan.lighting = kind == 2 ? ScoreLighting::DarkStress : ScoreLighting::BrightNeutral;
    for (uint64_t i = 0; i != 2501; ++i) {
        // Preserve the cut clock while exercising several real interval bins in the overlay.
        const int64_t jitter = kind == 3 && i % 2 ? static_cast<int64_t>(i % 5) * 50000 : 0;
        const auto tick = static_cast<int64_t>(i) * 1000000 + jitter;
        d.packets.push_back({tick, i, i % 200 < 100 ? 1 : -1, 0, 1, 0, 0, PacketKind::Mouse, Applied});
        if (i % 10 == 0) d.cuts.push_back({tick, i, d.cuts.size(), tick});
    }
    d.durationTicks = d.cuts.back().cutTick;
    return d;
}
} // namespace

InteractiveLab::InteractiveLab(render::Dx12Context& ctx, Win32Window& window, render::ShootingRangeScene& scene,
                               render::OslttFlashOverlay& overlay, render::SyntheticGpuLoad& load,
                               latency::ILowLatencyBackend& backend, std::filesystem::path reportRoot)
    : ctx_(ctx), window_(window), scene_(scene), overlay_(overlay), load_(load), backend_(backend),
      motion_(ctx.GetAdapterInfo().refreshHz), reportRoot_(std::move(reportRoot)) {
    motion_.SetReportRoot(reportRoot_);
}

InteractiveLab::~InteractiveLab() {
    window_.SetExternalWndProcHook({});
    window_.SetClientCursorHidden(false);
}

bool InteractiveLab::Initialize(std::string* outError) {
    if (!console_.Initialize(ctx_, window_.GetHwnd(), outError)) return false;
    window_.SetExternalWndProcHook([this](HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (raw_ && ((msg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE) || msg == WM_KILLFOCUS))
            raw_->NotifyFocusLost();
        return console_.HandleMessage(hwnd, msg, wParam, lParam);
    });
    state_.score.freeAim = true;
    state_.osltt.lighting = scene_.GetLightingPreset();
    state_.osltt.flash = overlay_.GetConfig();
    state_.osltt.viewportHeight = static_cast<int>(ctx_.GetHeight());
    state_.projection.cs2FovDeg = scene_.GetCs2FovDeg();
    state_.projection.aspect = scene_.GetAspectRatioPreset();
    state_.projection.targetFaction = scene_.GetTargetFaction();
    state_.projection.viewportWidth = static_cast<int>(ctx_.GetWidth());
    state_.projection.viewportHeight = static_cast<int>(ctx_.GetHeight());
    state_.latency.sync = ctx_.GetSyncMode();
    state_.latency.mode = backend_.GetMode();
    state_.latency.wakeMarginMs = pacer_.GetWakeMarginMs();
    state_.latency.cap = latency::ComputeReflexAutoCap(ctx_.GetAdapterInfo().refreshHz);
    state_.latency.telemetry = backend_.PollTelemetry();
    if (ApplyFluctuationMode(FluctuationMode::Async, 300.0) || UpdateProfile(false)) return true;
    if (outError) *outError = state_.wave.status;
    return false;
}

void InteractiveLab::StartInteraction(bool gpuCalibrationReady, double initialGpuMs) {
    interactive_ = true;
    raw_.emplace();
    if (!raw_->Start(window_.GetHwnd())) raw_.reset();
    state_.score.packetStatus = !raw_ ? "PacketQpc 不可用；正式录制禁用。" : raw_->ElevatedPriority()
        ? "PacketQpc · ABOVE_NORMAL · 仅前台" : "PacketQpc · NORMAL（提权失败）· 仅前台";
    state_.score.legacyPath = ReportPathUtf8(DiscoverLegacyScore());
    state_.score.scoreKind = "v1 · 帧聚合 / 未绑定 / 初姿未知";
    visible_ = true;
    calibratedGpu_ = gpuCalibrationReady;
    motion_.SetDeterministicSceneTime(false);
    state_.wave.gpuBound = gpuCalibrationReady && initialGpuMs > 0.0;
    if (initialGpuMs > 0.0) state_.wave.gpuTargetMs = std::clamp(initialGpuMs, 0.5, 12.0);
    if (!gpuCalibrationReady) state_.wave.status = "GPU 负载校准失败，当前仅使用 CPU 步调。";
    pacer_.Calibrate();
    state_.latency.wakeMarginMs = pacer_.GetWakeMarginMs();
}

void InteractiveLab::ConfigureInitialFluctuation(core::FluctuationMode mode, double targetAvgFps) {
    ApplyFluctuationMode(mode, std::clamp(targetAvgFps, 30.0, 1000.0));
}

void InteractiveLab::SetConsoleVisible(bool visible) { visible_ = visible; }

void InteractiveLab::ConfigureInitialProjection(double cs2FovDeg, core::AspectRatioPreset aspect) {
    const double fov = std::isfinite(cs2FovDeg) ? core::Clamp(cs2FovDeg, core::kCs2MinFovDeg, core::kCs2MaxFovDeg)
                                                : core::kCs2DefaultFovDeg;
    state_.projection.cs2FovDeg = fov;
    state_.projection.aspect = aspect;
    scene_.SetProjection(fov, aspect);
}

void InteractiveLab::ConfigureInitialTargetFaction(core::TargetFaction faction) {
    state_.projection.targetFaction = faction;
    scene_.SetTargetFaction(faction);
}

void InteractiveLab::ConfigureInitialTargetLock(std::optional<core::MovingTargetId> target, double speedScale,
                                                bool human, std::optional<uint64_t> seed) {
    state_.targetLock.speedScale = std::clamp(speedScale, 0.25, 4.0);
    if (!target) return;
    state_.targetLock.target = *target;
    state_.targetLock.human = human;
    state_.targetLock.motionSeed = seed;
    state_.targetLock.enabled = true;
    state_.uiCameraMode = ui::UiCameraMode::TargetLock;
    motion_.Apply(state_, {}, 0.0);
}

void InteractiveLab::ConfigureInitialFlick(std::optional<core::MovingTargetId> target, double durationSec,
                                           double accelWeight, double decelWeight) {
    if (!target) return;
    state_.flick.target = *target;
    state_.flick.durationSec = std::isfinite(durationSec) ? core::Clamp(durationSec, 0.10, 3.00) : 0.50;
    state_.flick.accelWeight = std::isfinite(accelWeight) ? core::Clamp(accelWeight, 0.25, 10.0) : 3.0;
    state_.flick.decelWeight = std::isfinite(decelWeight) ? core::Clamp(decelWeight, 0.25, 10.0) : 1.0;
    state_.uiCameraMode = ui::UiCameraMode::SingleFlick;
    ui::ConsoleActions actions;
    actions.triggerFlick = true;
    motion_.Apply(state_, actions, 0.0);
}

void InteractiveLab::SelectScreenshot(const ScreenshotSetup& setup) {
    if (motion_.ActivePreset()) motion_.Apply(state_, {.abortBlind = true}, 0.0);
    state_.latency.sync = setup.syncMode.value_or(core::SyncMode::VRR_VSyncOn);
    ctx_.SetSyncMode(state_.latency.sync);
    visible_ = setup.tab.has_value();
    if (setup.tab) console_.SelectTab(*setup.tab);
    if (setup.fluctuationMode || setup.targetAvgFps) {
        ApplyFluctuationMode(setup.fluctuationMode.value_or(state_.wave.fluctuationMode),
                             setup.targetAvgFps.value_or(state_.wave.options.targetAvgFps));
    }
    if (setup.tab == ui::ConsoleTab::Blind) state_.blind.useImportedWaveform = !wave_.source.empty();
    if (setup.blindComparisonKind) state_.blind.comparisonKind = *setup.blindComparisonKind;
    if (setup.blindCameraMode) state_.blind.cameraMode = *setup.blindCameraMode;
    console_.SkipFrame();
    motion_.SetDeterministicSceneTime(true);

    ConfigureInitialProjection(setup.cs2FovDeg, setup.aspect);
    ConfigureInitialTargetFaction(setup.targetFaction);
    screenshotCrosshairOnly_ = setup.crosshairOnly;
    state_.score.fixture = setup.scoreFixture;
    if (setup.tab == ui::ConsoleTab::Score && !setup.scoreFixture) {
        // Preserve the original screenshot text; screenshots never open this path.
        constexpr char legacyPath[] = "build/reports/aim.vrrscore";
        state_.score.path.fill(0);
        std::copy(std::begin(legacyPath), std::end(legacyPath), state_.score.path.begin());
    } else if (setup.scoreFixture) {
        constexpr char fixturePath[] = "aim.vrrscore";
        state_.score.path.fill(0);
        std::copy(std::begin(fixturePath), std::end(fixturePath), state_.score.path.begin());
    }
    state_.uiCameraMode = setup.uiCameraMode.value_or(ui::UiCameraMode::FreeAim);
    state_.score.freeAim = state_.uiCameraMode == ui::UiCameraMode::FreeAim;
    state_.targetLock.enabled = false;
    if (motion_.IsTargetLockActive()) motion_.Apply(state_, {}, 0.0);
    motion_.Apply(state_, {.stopScore = true, .stopFlick = true}, 0.0);
    state_.flick = {};
    state_.targetLock.human = false;
    state_.targetLock.motionSeed.reset();
    state_.targetLock.speedDraft.reset();
    state_.targetLock.status.clear();
    state_.targetLock.target = setup.lockTarget.value_or(core::MovingTargetId::Near5m);
    auto lockTarget = setup.lockTarget;
    if (!lockTarget && state_.uiCameraMode == ui::UiCameraMode::TargetLock) lockTarget = state_.targetLock.target;
    ConfigureInitialTargetLock(lockTarget, setup.targetSpeedScale, setup.humanLock,
                               setup.humanLock ? std::optional<uint64_t>(42) : std::nullopt);
    if (setup.landedFlickTarget) {
        state_.uiCameraMode = ui::UiCameraMode::SingleFlick;
        state_.flick.target = *setup.landedFlickTarget;
        const core::FlickDemoParams params;
        motion_.Apply(state_, {.triggerFlick = true}, -(params.preHoldSec + params.durationSec + params.postHoldSec));
        motion_.Advance(state_, 0.0);
    } else if (setup.playback) {
        state_.uiCameraMode = ui::UiCameraMode::ScorePlayback;
        motion_.Apply(state_, {.playScore = true}, 0.0);
    }

    if (setup.scoreFixture) {
        motion_.PreviewScore(state_.score, M62Fixture(setup.scoreFixture), ToTimeNs(.81));
        state_.score.packetStatus = "内存 fixture · 未注册物理设备";
    }
    if (setup.blindCountdownPreview || setup.blindHeadTrackPreview) {
        state_.blind.comparisonKind = BlindComparisonKind::FrameRate;
        state_.blind.cameraMode = BlindCameraMode::HeadTrack;
        state_.blind.fpsTest = 360.0;
        state_.blind.fpsRef = 240.0;
        motion_.Apply(state_, {.startBlind = true}, 0.0);
        constexpr double countdownStart = BlindTestController::kMaskDurationSec;
        motion_.Advance(state_, countdownStart);
        if (setup.blindHeadTrackPreview) {
            constexpr double playStart = countdownStart + BlindTestController::kCountdownDurationSec;
            motion_.Advance(state_, playStart);
            motion_.SnapBlindHeadTrackCameraToTarget();
            // Follow through 0.75 s and another 0.25 s in small steps so scoring stays on-head.
            constexpr int stepsPerSecond = 240;
            for (int step = 1; step <= stepsPerSecond; ++step) {
                motion_.Advance(state_, playStart + static_cast<double>(step) / stepsPerSecond);
                motion_.SnapBlindHeadTrackCameraToTarget();
            }
            // Sync the HUD after the final snap without adding any more scoring time.
            motion_.Advance(state_, playStart + 1.0);
        }
    }
    overlay_.SetCrosshairHighlight(motion_.IsBlindHeadTrackOnHead());
}

bool InteractiveLab::LoadBuiltinSample(size_t index) {
    if (index >= std::size(kBuiltinCaptureSamples)) {
        state_.wave.status = "内置样本索引无效。";
        return false;
    }
    const auto& sample = kBuiltinCaptureSamples[index];
    const auto path = ResolveSamplePath(sample.filename);
    if (path.empty()) {
        state_.wave.status = std::string("找不到内置采集：") + sample.label;
        return false;
    }
    const auto utf8 = PathUtf8(path);
    auto& field = state_.wave.importPath;
    if (utf8.size() >= field.size()) {
        state_.wave.status = "采集路径过长，请移至较短的路径。";
        return false;
    }
    *std::copy(utf8.begin(), utf8.end(), field.begin()) = '\0';
    return ImportWaveform(utf8, sample.label, true);
}

bool InteractiveLab::ImportWaveform(const std::string& path, std::string sourceLabel, bool rawReplay) {
    auto imported = ImportCaptureFile(path);
    if (!imported.ok) {
        state_.wave.status = "未能导入帧时间：" + imported.error;
        return false;
    }
    return UpdateProfile(rawReplay, std::move(imported.data.msBetweenPresents), std::move(sourceLabel));
}

bool InteractiveLab::UpdateProfile(bool rawReplay, std::optional<std::vector<double>> replacement,
                                   std::string sourceLabel) {
    auto& tab = state_.wave;
    const auto& source = replacement ? *replacement : wave_.source;
    const bool imported = !source.empty();
    rawReplay = rawReplay && imported;
    if (rawReplay) {
        tab.psdR = 1.0;
        wave_.profile.clear();
    } else {
        auto result = imported ? WarpFrametimeSequence(source, tab.options)
                               : GenerateWarpedProfile(kSyntheticFrames, tab.options);
        if (!result.ok) {
            tab.status = "无法生成波形：请检查目标帧率是否满足 P1 ≤ 平均值 ≤ 1% High。";
            return false;
        }
        tab.psdR = imported && result.warpedMs.size() > 2
            ? std::optional(ComputePsdCorrelation(result.detrendedSourceMs, result.warpedMs)) : std::nullopt;
        wave_.profile = std::move(result.warpedMs);
    }
    if (replacement) {
        wave_.source = std::move(*replacement);
        tab.sourceLabel = std::move(sourceLabel);
    }
    tab.rawReplay = rawReplay;
    tab.previewOffset = 0;
    RefreshProfile();
    return true;
}

void InteractiveLab::RefreshProfile() {
    auto& tab = state_.wave;
    const auto& profile = tab.rawReplay ? wave_.source : wave_.profile;
    tab.profile = profile;
    tab.stats = ComputeFrametimeStats(profile);
    tab.envelope = CheckRefreshEnvelope(tab.stats.avgFps, tab.stats.high1Fps, ctx_.GetAdapterInfo().refreshHz);
    tab.envelope.estimatedCapHitRatio = EstimateCapHitRatio(profile, tab.envelope.displayHz);
    tab.envelope.willCapHit |= tab.envelope.estimatedCapHitRatio > 0.0;
    tab.sourceFrames = wave_.source.size();
    tab.status.clear();
    wave_.profileIndex = 0;
    refreshRemainder_ = 0.0;
    pacer_.Reset();

    auto& blind = state_.blind;
    if (wave_.source.empty()) blind.useImportedWaveform = false;
    blind.importedSourceName = wave_.source.empty() ? std::string{} : tab.sourceLabel;
    blind.importedAvgFps = wave_.source.empty() ? 0.0 : tab.stats.avgFps;
    blind.importedRawReplay = tab.rawReplay;
}

bool InteractiveLab::ApplyFluctuationMode(FluctuationMode mode, double targetAvgFps) {
    const auto env = EvaluateFluctuationEnvelope(mode, targetAvgFps);
    auto& tab = state_.wave;
    tab.fluctuationMode = mode;
    auto& options = tab.options;
    options.targetAvgFps = env.targetAvgFps;
    options.targetLow1Fps = env.targetLow1Fps;
    options.targetHigh1Fps = env.targetHigh1Fps;
    options.minFrametimeMs = std::min(0.25, FpsToMs(env.targetHigh1Fps) * 0.7);
    options.maxFrametimeMs = std::max(250.0, FpsToMs(env.targetLow1Fps) * 1.5);
    if (!env.templateFilename) return UpdateProfile(false, std::vector<double>{}, env.templateLabel);

    const auto path = ResolveSamplePath(env.templateFilename);
    if (!path.empty()) {
        auto imported = ImportCaptureFile(PathUtf8(path));
        if (imported.ok) return UpdateProfile(false, std::move(imported.data.msBetweenPresents), env.templateLabel);
    }
    return UpdateProfile(false, std::vector<double>{}, std::string(env.templateLabel) + " (AR1 回退)");
}

void InteractiveLab::ClampToDisplayCeiling() {
    const auto& tab = state_.wave;
    const double refreshHz = ctx_.GetAdapterInfo().refreshHz;
    double safeFps = ComputeNonCappingFps(tab.fluctuationMode, refreshHz);
    if (!ApplyFluctuationMode(tab.fluctuationMode, safeFps)) return;
    if (tab.stats.count > 0 && tab.stats.minMs > 0.0 && tab.envelope.estimatedCapHitRatio > 0.0) {
        safeFps = std::clamp(std::floor(safeFps * (0.98 * refreshHz / MsToFps(tab.stats.minMs)) * 10.0) / 10.0,
                             30.0, 1000.0);
        ApplyFluctuationMode(tab.fluctuationMode, safeFps);
    }
}

void InteractiveLab::RecordFrameInterval() {
    const int64_t now = FramePacer::QueryCounter();
    if (wave_.lastQpc != 0) {
        const double interval = 1000.0 * static_cast<double>(now - wave_.lastQpc) /
                                static_cast<double>(FramePacer::QueryFrequency());
        wave_.live[wave_.liveOffset] = static_cast<float>(interval);
        wave_.liveOffset = (wave_.liveOffset + 1) % wave_.live.size();
        wave_.liveCount = std::min(wave_.liveCount + 1, wave_.live.size());
        state_.wave.liveMs = {wave_.live.data(), wave_.liveCount};
        state_.wave.liveOffset = wave_.liveCount == wave_.live.size() ? static_cast<int>(wave_.liveOffset) : 0;
    }
    wave_.lastQpc = now;
}

void InteractiveLab::ApplyActions(ui::ConsoleActions actions, double timeSec) {
    auto& tab = state_.wave;
    if (actions.loadBuiltinSample >= 0) {
        LoadBuiltinSample(static_cast<size_t>(actions.loadBuiltinSample));
    } else if (actions.importCapture) {
        const std::string path = tab.importPath.data();
        const std::filesystem::path file(std::u8string(path.begin(), path.end()));
        ImportWaveform(path, PathUtf8(file.filename()), tab.rawReplay);
    } else if (actions.generateAr) {
        ++tab.options.syntheticSeed;
        if (UpdateProfile(false, std::vector<double>{})) wave_.hitchFrames = 0;
    } else if (actions.replayModeChanged) {
        if (tab.rawReplay) ApplyFluctuationMode(tab.fluctuationMode, tab.options.targetAvgFps);
        else if (wave_.source.empty()) LoadBuiltinSample(kLatestQuickSampleIndices[0]);
        else UpdateProfile(true);
    } else if (actions.applyFluctuationMode) {
        ApplyFluctuationMode(*actions.applyFluctuationMode, tab.options.targetAvgFps);
    } else if (actions.clampToCeiling) {
        ClampToDisplayCeiling();
    } else if (actions.profileChanged) {
        UpdateProfile(false);
    }
    if (tab.rawReplay) wave_.hitchFrames = 0;
    else if (actions.hitchFrames > 0 && actions.hitchMs > 0.0) {
        wave_.hitchMs = actions.hitchMs;
        wave_.hitchFrames = actions.hitchFrames;
    }
    if (actions.capture) StartCapture();
    if (actions.exportCsv) ExportCapture(false);
    if (actions.exportJson) ExportCapture(true);
    if ((actions.exportBlindCsv || actions.exportBlindJson) && !motion_.ActivePreset() &&
        state_.blind.result.has_value()) {
        ExportBlindSession(actions.exportBlindJson);
    }
    if (actions.startBlind && state_.blind.comparisonKind == BlindComparisonKind::SyncMode &&
        state_.blind.preset == 4 && !calibratedGpu_) {
        state_.blind.status = "此预设需要已校准的 GPU 负载，无法开始实验。";
        actions.startBlind = false;
    }
    if (actions.importLegacyScore) {
        if (!state_.score.legacyPath.empty() && state_.score.legacyPath.size() < state_.score.path.size()) {
            state_.score.path.fill(0);
            std::copy(state_.score.legacyPath.begin(), state_.score.legacyPath.end(), state_.score.path.begin());
            actions.loadScore = true;
        } else state_.score.status = "旧谱路径过长或不可用。";
    }
    if (actions.browseScore) {
        std::array<wchar_t, 32768> selected{};
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = window_.GetHwnd();
        dialog.lpstrFilter = L"VRR Score (*.vrrscore)\0*.vrrscore\0All files\0*.*\0";
        dialog.lpstrFile = selected.data();
        dialog.nMaxFile = static_cast<DWORD>(selected.size());
        dialog.lpstrInitialDir = reportRoot_.c_str();
        dialog.lpstrDefExt = L"vrrscore";
        dialog.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_EXPLORER;
        if (interactive_ && GetForegroundWindow() == window_.GetHwnd() && GetSaveFileNameW(&dialog)) {
            const auto utf8 = ReportPathUtf8(std::filesystem::path(selected.data()));
            if (utf8.size() < state_.score.path.size()) {
                state_.score.path.fill(0);
                std::copy(utf8.begin(), utf8.end(), state_.score.path.begin());
            } else state_.score.status = "选择路径过长；未修改当前路径。";
        }
    }
    if (lastScorePath_ != state_.score.path.data()) {
        lastScorePath_ = state_.score.path.data();
        const auto path = ResolveReportPath(reportRoot_, DecodeReportUtf8(lastScorePath_));
        state_.score.resolvedPath = path ? ReportPathUtf8(*path) : "无效路径";
    }
    if (actions.recordScore && !state_.score.recording && !raw_) {
        actions.recordScore = false;
        state_.score.status = "PacketQpc 不可用。";
    }
    motion_.Apply(state_, actions, timeSec);
    if (actions.recordScore && state_.score.recording) {
        state_.uiCameraMode = ui::UiCameraMode::FreeAim;
        if (const auto epoch = raw_->SetSession(true, true)) {
            visible_ = false;
            motion_.ArmRecording(epoch);
        } else {
            state_.score.recording = false;
            state_.score.status = "无法启动 PacketQpc 会话；未修改当前乐谱。";
        }
    }
    if (actions.startBlind && motion_.ActivePreset()) {
        if (ConfigureBlindWaveform(*motion_.ActivePreset())) {
            scene_.SetLightingPreset(render::LightingPreset::BrightNeutral);
        } else {
            ui::ConsoleActions cancel;
            cancel.abortBlind = true;
            motion_.Apply(state_, cancel, timeSec);
            state_.blind.status = "无法生成盲测波形，请检查当前映射目标。";
        }
    }
    requestFlash_ |= actions.flash;
}

bool InteractiveLab::BuildModulatorForFluctuation(double targetFps, FluctuationMode mode, LoadModulator& outModulator) {
    const auto env = EvaluateFluctuationEnvelope(mode, targetFps);
    LoadModulatorConfig config;
    config.baseFps = env.targetAvgFps;
    std::vector<double> alpha;
    if (env.templateFilename) {
        WarpOptions options;
        options.targetAvgFps = env.targetAvgFps;
        options.targetLow1Fps = env.targetLow1Fps;
        options.targetHigh1Fps = env.targetHigh1Fps;
        options.minFrametimeMs = std::min(0.25, FpsToMs(env.targetHigh1Fps) * 0.7);
        options.maxFrametimeMs = std::max(250.0, FpsToMs(env.targetLow1Fps) * 1.5);
        config.minFrametimeMs = options.minFrametimeMs;
        config.maxFrametimeMs = options.maxFrametimeMs;

        WarpResult profile;
        const auto path = ResolveSamplePath(env.templateFilename);
        if (!path.empty()) {
            const auto imported = ImportCaptureFile(PathUtf8(path));
            if (imported.ok) profile = WarpFrametimeSequence(imported.data.msBetweenPresents, options);
        }
        if (!profile.ok) profile = GenerateWarpedProfile(kSyntheticFrames, options);
        if (!profile.ok) return false;
        alpha = std::move(profile.alphaPattern);
    }
    outModulator.Configure(config);
    outModulator.SetAlphaPattern(std::move(alpha));
    return true;
}

bool InteractiveLab::ConfigureBlindWaveform(const ExperimentPreset& preset) {
    if (motion_.BlindComparisonKind() == BlindComparisonKind::FrameRate) {
        const auto& meta = motion_.LastBlindMeta();
        const auto mode = motion_.BlindFpsFluctuationMode();
        return BuildModulatorForFluctuation(meta.testFps, mode, wave_.blindModulator) &&
               BuildModulatorForFluctuation(meta.referenceFps, mode, wave_.blindRefModulator);
    }

    LoadModulatorConfig config;
    config.bottleneck = preset.gpuBound ? BottleneckMode::GpuBound : BottleneckMode::CpuPaced;
    if (preset.allowHitch) config.hitches.push_back({HitchTriggerType::Timestamp, 0.8, 0.0, preset.hitchMs});
    std::vector<double> alpha;
    if (state_.blind.useImportedWaveform && !wave_.source.empty()) {
        const auto extendBounds = [&](const FrametimeSummary& stats) {
            config.minFrametimeMs = std::min(config.minFrametimeMs, stats.minMs);
            config.maxFrametimeMs = std::max(config.maxFrametimeMs,
                                             stats.maxMs + (preset.allowHitch ? preset.hitchMs : 0.0));
        };
        if (state_.wave.rawReplay) {
            const auto& stats = state_.wave.stats;
            config.baseFps = stats.avgFps;
            alpha = NormalizeFrametimePattern(wave_.source, stats.avgMs);
            extendBounds(stats);
        } else {
            auto options = state_.wave.options;
            auto profile = WarpFrametimeSequence(wave_.source, options);
            if (!profile.ok) return false;
            auto stats = ComputeFrametimeStats(profile.warpedMs);
            if (!preset.intentionalCapHit) {
                const auto envelope = CheckRefreshEnvelope(stats.avgFps, MsToFps(stats.minMs), preset.displayHz);
                if (envelope.willCapHit) {
                    ScaleWarpOptions(options, envelope.recommendedScale);
                    profile = WarpFrametimeSequence(wave_.source, options);
                    if (!profile.ok) return false;
                    stats = ComputeFrametimeStats(profile.warpedMs);
                }
            }
            config.baseFps = stats.avgFps;
            alpha = std::move(profile.alphaPattern);
            extendBounds(stats);
        }
    } else {
        auto options = PresetOptions(preset.stability, preset.targetAvgFps);
        if (!preset.intentionalCapHit) {
            const auto envelope = CheckRefreshEnvelope(options.targetAvgFps, options.targetHigh1Fps, preset.displayHz);
            options.targetAvgFps *= envelope.recommendedScale;
            options.targetHigh1Fps *= envelope.recommendedScale;
            options.targetLow1Fps *= envelope.recommendedScale;
        }
        config.baseFps = options.targetAvgFps;
        auto profile = GenerateWarpedProfile(kSyntheticFrames, options);
        if (!profile.ok) return false;
        alpha = std::move(profile.alphaPattern);
    }
    wave_.blindModulator.Configure(config);
    wave_.blindModulator.SetAlphaPattern(std::move(alpha));
    return true;
}

void InteractiveLab::SampleInput() {
    if (raw_) raw_->Sample(packets_);
}

void InteractiveLab::PrepareFrame(double timeSec) {
    requestFlash_ = false;
    RecordFrameInterval();
    // Blind screenshot previews are positioned in SelectScreenshot and held across capture frames.
    if (interactive_ || !motion_.ActivePreset()) motion_.Advance(state_, timeSec);
    if (!interactive_) {
        overlay_.SetCrosshairHighlight(motion_.IsBlindHeadTrackOnHead());
        if (motion_.ActivePreset()) {
            scene_.SetTargetFaction(motion_.BlindTargetFaction());
            scene_.SetProjection(motion_.LastBlindMeta().cs2FovDeg, motion_.BlindAspectPreset());
        }
        UpdateBoundScene();
        if (motion_.ShowsBlindHud()) {
            console_.Build(state_, ui::ConsoleUiMode::BlindHudOnly);
        } else if (visible_) {
            if (console_.ActiveTab() == ui::ConsoleTab::Latency) state_.latency.telemetry = backend_.PollTelemetry();
            console_.Build(state_, ui::ConsoleUiMode::Normal);
        } else {
            console_.SkipFrame();
        }
        return;
    }

    CollectCapture();
    const bool activeBlind = motion_.ActivePreset() != nullptr;
    bool endedRecording = false;
    if (raw_) {
        const bool wasRecording = state_.score.recording;
        auto input = SummarizePackets(packets_);
        const bool controlled = (!visible_ && !motion_.IsScorePlaying() && !motion_.IsFlickActive()) ||
                                motion_.AllowsBlindHeadTrackInput();
        motion_.ReadPackets(state_, packets_, raw_->Frequency(), controlled);
        endedRecording = wasRecording && !state_.score.recording;
        if (endedRecording) visible_ = true;
        requestFlash_ = controlled && !endedRecording && packets_.active && input.leftButtonClicked;
    }
    if (!endedRecording && !activeBlind && (window_.WasKeyPressed(VK_F1) ||
                         (window_.WasKeyPressed(VK_TAB) && !console_.WantsKeyboard()))) {
        if (state_.score.recording) {
            ApplyActions({.recordScore = true}, timeSec);
            visible_ = true;
        } else if (motion_.BoundScene()) {
            ApplyActions({.stopScore = true}, timeSec);
            visible_ = true;
        } else visible_ = !visible_;
    }
    if (motion_.AllowsBlindHeadTrackInput()) state_.blind.hud.onHead = motion_.IsBlindHeadTrackOnHead();
    if (motion_.AwaitsVote()) {
        ApplyActions(console_.Build(state_, ui::ConsoleUiMode::VoteOnly), timeSec);
    } else if (motion_.ShowsBlindHud()) {
        console_.Build(state_, ui::ConsoleUiMode::BlindHudOnly);
    } else if (visible_ && !motion_.SuppressesConsole()) {
        if (!activeBlind && timeSec >= nextTelemetrySec_ && (console_.ActiveTab() == ui::ConsoleTab::Latency ||
                                                           console_.ActiveTab() == ui::ConsoleTab::Waveform)) {
            state_.latency.telemetry = backend_.PollTelemetry();
            nextTelemetrySec_ = timeSec + 0.15;
        }
        ApplyActions(console_.Build(state_, ui::ConsoleUiMode::Normal), timeSec);
    } else {
        console_.SkipFrame();
    }

    if (!activeBlind && !motion_.ActivePreset()) {
        if (!state_.score.recording && !console_.WantsKeyboard() && !motion_.IsScorePlaying()) {
            if (window_.WasKeyPressed('K')) {
                state_.uiCameraMode = ui::UiCameraMode::SingleFlick;
                const bool stop = motion_.IsFlickActive();
                ApplyActions({.triggerFlick = !stop, .stopFlick = stop}, timeSec);
            } else if (window_.WasKeyPressed('L')) {
                state_.targetLock.enabled = !state_.targetLock.enabled;
                state_.uiCameraMode = state_.targetLock.enabled ? ui::UiCameraMode::TargetLock :
                    state_.score.freeAim ? ui::UiCameraMode::FreeAim : ui::UiCameraMode::ScorePlayback;
                ApplyActions({}, timeSec);
            } else if (motion_.IsFlickActive() && window_.WasKeyPressed(VK_SPACE)) {
                ApplyActions({.playScore = true}, timeSec);
            }
        }
        if (!state_.score.recording && !console_.WantsKeyboard()) {
            if (window_.WasKeyPressed('1')) state_.osltt.lighting = render::LightingPreset::BrightNeutral;
            if (window_.WasKeyPressed('2')) state_.osltt.lighting = render::LightingPreset::DarkStress;
        }
        const bool playClick = visible_ && !state_.score.freeAim && !console_.WantsMouse() &&
                               console_.ActiveTab() == ui::ConsoleTab::Score && window_.WasLeftClickedForUi();
        if (((!console_.WantsKeyboard() && window_.WasKeyPressed(VK_SPACE)) || playClick) &&
            !state_.score.recording && !motion_.IsScorePlaying()) ApplyActions({.playScore = true}, timeSec);
        state_.targetLock.enabled = motion_.IsTargetLockActive();
        if (motion_.IsScorePlaying()) state_.uiCameraMode = ui::UiCameraMode::ScorePlayback;
        else if (motion_.IsTargetLockActive()) state_.uiCameraMode = ui::UiCameraMode::TargetLock;
    }
    if (motion_.SuppressesConsole() && !motion_.ShowsBlindHud()) console_.SkipFrame();
    window_.SetClientCursorHidden(motion_.SuppressesConsole() || (!visible_ && !motion_.AwaitsVote()));
    if (raw_) raw_->SetSession(GetForegroundWindow() == window_.GetHwnd() &&
        ((!visible_ && !motion_.IsScorePlaying() && !motion_.IsFlickActive() && !motion_.ActivePreset()) ||
        motion_.AllowsBlindHeadTrackInput()));
    UpdateStimulus(timeSec);
}

void InteractiveLab::RenderConsole() { console_.Render(ctx_); }

bool InteractiveLab::IsBlack() const { return interactive_ && motion_.MasksScene(); }

bool InteractiveLab::AllowsOpticalOverlay() const {
    return motion_.ShowsBlindCrosshair() ||
           (motion_.ActivePreset() == nullptr && (!motion_.SuppressesConsole() || motion_.IsFlickActive()));
}

bool InteractiveLab::AllowsFlashTrigger() const {
    return motion_.ActivePreset() == nullptr && AllowsOpticalOverlay() &&
           !motion_.IsFlickActive() && !motion_.IsHumanLockActive() && !screenshotCrosshairOnly_;
}

double InteractiveLab::SceneTime(double normalTimeSec) const {
    return motion_.SceneTime(normalTimeSec);
}

render::SceneCameraInput InteractiveLab::Camera(double normalTimeSec, std::optional<core::LockedTarget>* locked,
                                                std::optional<DemoLockProbe>* probe) const {
    return motion_.Camera(normalTimeSec, locked, probe);
}

render::SceneCameraInput InteractiveLab::Camera() const { return motion_.Camera(); }

void InteractiveLab::Pace() {
    if (nextIntervalMs_ <= 0.0) return;
    if (interactive_ && ctx_.GetSyncMode() == SyncMode::Fixed_VSyncOff_Tearing &&
        !motion_.MasksScene() && ctx_.HasCachedBackBuffer()) {
        const double reportedHz = ctx_.GetAdapterInfo().refreshHz;
        const double refreshHz = std::isfinite(reportedHz) && reportedHz > 1.0 ? reportedHz : 60.0;
        const double keepAliveMs = core::ComputeTearingKeepAliveIntervalMs(refreshHz);
        const double maxGuardMs = std::max(0.5, (1000.0 / refreshHz) * 1.15);
        pacer_.WaitFrameWithKeepAlive(nextIntervalMs_, keepAliveMs, maxGuardMs,
                                     [this] { return ctx_.PresentCachedFrame(); });
    } else {
        pacer_.WaitFrame(nextIntervalMs_);
    }
}

void InteractiveLab::UpdateBoundScene() {
    if (const auto* bound = motion_.BoundScene()) {
        auto& projection = state_.boundProjection.emplace(state_.projection);
        projection.targetFaction = static_cast<TargetFaction>(bound->faction);
        projection.aspect = static_cast<AspectRatioPreset>(bound->aspect);
        projection.cs2FovDeg = bound->fov4x3;
        scene_.SetTargetFaction(projection.targetFaction);
        scene_.SetProjection(projection.cs2FovDeg,projection.aspect);
        scene_.SetLightingPreset(motion_.BoundLighting() == ScoreLighting::DarkStress ?
            render::LightingPreset::DarkStress : render::LightingPreset::BrightNeutral);
    } else state_.boundProjection.reset();
}

void InteractiveLab::UpdateStimulus(double timeSec) {
    overlay_.SetCrosshairHighlight(motion_.IsBlindHeadTrackOnHead());
    const auto* preset = motion_.ActivePreset();
    scene_.SetTargetFaction(preset ? motion_.BlindTargetFaction() : state_.projection.targetFaction);
    if (preset) {
        scene_.SetProjection(motion_.LastBlindMeta().cs2FovDeg, motion_.BlindAspectPreset());
    } else {
        scene_.SetProjection(state_.projection.cs2FovDeg, state_.projection.aspect);
    }
    const auto epoch = motion_.StimulusEpoch();
    const bool black = motion_.MasksScene();
    const bool playBlind = motion_.PlaysBlind();
    auto sync = motion_.StimulusSync().value_or(preset ? SyncMode::VRR_VSyncOn : state_.latency.sync);
    const bool resetPacing = ctx_.GetSyncMode() != sync || epoch != stimulusEpoch_ || pacer_.GetMode() != state_.latency.pacing;
    ctx_.SetSyncMode(sync);
    if (pacer_.GetMode() != state_.latency.pacing) pacer_.SetMode(state_.latency.pacing);
    if (resetPacing) {
        pacer_.Reset();
        refreshRemainder_ = 0.0;
    }
    if (!preset) {
        const auto mode = state_.latency.mode;
        if (backend_.IsSupported() && backend_.GetMode() != mode) {
            if (backend_.SetMode(mode)) {
                state_.latency.status.clear();
                state_.latency.telemetry = backend_.PollTelemetry();
            } else {
                state_.latency.mode = backend_.GetMode();
                state_.latency.status = "低延迟模式切换失败：" + backend_.PollTelemetry().statusMessage;
            }
        }
        scene_.SetLightingPreset(state_.osltt.lighting);
        overlay_.Configure(state_.osltt.flash);
    }

    UpdateBoundScene();
    const double refreshMs = FpsToMs(ctx_.GetAdapterInfo().refreshHz);
    const bool rawReplay = !preset && state_.wave.rawReplay;
    const bool compareFps = preset && motion_.BlindComparisonKind() == BlindComparisonKind::FrameRate;
    if (black || (preset && !playBlind)) {
        load_.SetEnabled(false);
        nextIntervalMs_ = refreshMs;
        return;
    }
    const bool gpu = calibratedGpu_ && (preset ? !compareFps && preset->gpuBound : (!rawReplay && state_.wave.gpuBound));

    const auto pose = motion_.Camera(timeSec);
    auto& tab = state_.wave;
    double interval = 0.0;
    if (playBlind) {
        auto& mod = (compareFps && !motion_.StimulusUsesTestCondition().value_or(true))
            ? wave_.blindRefModulator : wave_.blindModulator;
        if (epoch != stimulusEpoch_) {
            mod.Reset();
            stimulusEpoch_ = epoch;
        }
        interval = mod.NextTargetFrametimeMs(pose.yawDeg, pose.pitchDeg, SceneTime(timeSec));
    } else {
        interval = tab.profile[wave_.profileIndex];
        if (++wave_.profileIndex == tab.profile.size()) wave_.profileIndex = 0;
        if (!rawReplay && tab.yawSector) {
            const double yaw = std::remainder(pose.yawDeg - 42.5, 360.0);
            const double weight = std::exp(-(yaw * yaw) / (2.0 * 15.0 * 15.0));
            interval /= 1.0 - tab.fpsDropRatio * weight;
        }
        if (!rawReplay && wave_.hitchFrames > 0) {
            interval += wave_.hitchMs;
            --wave_.hitchFrames;
        }
    }
    if (gpu) {
        const double base = preset ? 4.0 : tab.gpuTargetMs;
        const double nominalMs = FpsToMs(preset ? wave_.blindModulator.GetLastBaseFps() : tab.stats.avgFps);
        const double target = std::max(0.5, base + interval - nominalMs);
        if (!load_.IsEnabled() || load_.GetTargetGpuMs() != target) load_.SetTargetGpuMs(target);
    } else {
        load_.SetEnabled(false);
    }
    if (ShouldBypassExternalFramePacer(backend_.GetMode(), gpu ? load_.GetTargetGpuMs() : 0.0)) {
        if (nextIntervalMs_ > 0.0) pacer_.Reset();
        nextIntervalMs_ = 0.0;
        return;
    }
    if (!rawReplay && sync == SyncMode::Fixed_VSyncOn && refreshMs > 0.0) {
        // Model a fixed refresh lattice while preserving the long-term average within one refresh.
        const double ticks = std::max(1.0, interval / refreshMs) + refreshRemainder_;
        const double steps = std::round(ticks);
        refreshRemainder_ = ticks - steps;
        interval = steps * refreshMs;
    }
    nextIntervalMs_ = interval;
}

void InteractiveLab::StartCapture() {
    if (state_.osltt.captureRunning) return;
    auto& tab = state_.osltt;
    tab.captureRunning = true;
    tab.status = "正在采集 5 秒显示数据…";
    std::promise<CaptureResult> done;
    captureResult_ = done.get_future();
    captureThread_ = std::jthread([done = std::move(done), root = reportRoot_](std::stop_token stop) mutable {
        done.set_value(Capture(stop, root));
    });
}

InteractiveLab::CaptureResult InteractiveLab::Capture(std::stop_token stop, const std::filesystem::path& dir) {
    CaptureResult report;
    if (!EnsureReportDirectory(dir, report.error)) return report;
    const auto path = ResolveReportPath(dir, L"presentmon-5s.csv");
    if (!path) { report.error = "Invalid PresentMon report path."; return report; }
    PresentMonLaunchConfig cfg;
    cfg.processId = GetCurrentProcessId();
    cfg.outputCsvPath = PathUtf8(*path);
    cfg.stopAfterSec = 5.0;
    PresentMonSession session;
    if (!session.Start(cfg, &report.error)) return report;
    const auto deadline = std::chrono::steady_clock::now() + 15s;
    while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline && session.IsRunning()) {
        std::this_thread::sleep_for(20ms);
    }
    const bool timedOut = !stop.stop_requested() && session.IsRunning();
    if (!session.Stop(5000, &report.error)) return report;
    if (stop.stop_requested()) return report;
    if (timedOut) {
        report.error = "5 秒采集未能在截止时间前完成。";
        return report;
    }
    const auto recorded = session.ReadCapturedCsv();
    if (!recorded.ok) {
        report.error = recorded.error;
        return report;
    }
    const auto& data = recorded.data;
    const auto summary = BuildLatencySummary(data);
    if (!data.presentMode.empty()) report.flip = summary.independentFlipRatio;
    if (summary.displayStats.count > 1) report.displayStdDev = summary.displayStats.stdDevMs;
    if (!data.msUntilDisplayed.empty()) report.displayLatency = summary.msUntilDisplayedMeanMs;
    if (!data.animationError.empty()) {
        double sum = 0.0;
        for (const double error : data.animationError) sum += std::abs(error);
        report.animationError = sum;
    }
    return report;
}

void InteractiveLab::CollectCapture() {
    if (!captureResult_.valid() || captureResult_.wait_for(0s) != std::future_status::ready) return;
    auto result = captureResult_.get();
    auto& tab = state_.osltt;
    tab.captureRunning = false;
    if (!result.error.empty()) {
        tab.status = "采集失败，请检查 PresentMon 2.4.1 和 ETW 权限。\n" + result.error;
        return;
    }
    tab.independentFlipRatio = result.flip;
    tab.displayStdDevMs = result.displayStdDev;
    tab.animationErrorMs = result.animationError;
    tab.untilDisplayedMs = result.displayLatency;
    tab.captureAvailable = true;
    tab.status = "采集完成，原始数据已写入 reports/presentmon-5s.csv。";
}

void InteractiveLab::ExportBlindSession(bool json) {
    auto& tab = state_.blind;
    if (!tab.result) return;
    const char* file = json ? "blind-session.json" : "blind-session.csv";
    const auto path = ResolveReportPath(reportRoot_, file);
    if (!path || !EnsureReportDirectory(path->parent_path(), tab.status)) return;
    const auto& trials = motion_.BlindTrials();
    const std::string payload = json ? core::FormatBlindSessionJson(trials, *tab.result, motion_.LastBlindMeta())
                                     : core::FormatBlindSessionCsv(trials, *tab.result, motion_.LastBlindMeta());
    std::ofstream out(*path, std::ios::binary);
    out << payload;
    out.close();
    tab.status = out ? std::string("盲测结果已导出至 ") + PathUtf8(*path) : "无法写出盲测结果文件。";
}

void InteractiveLab::ExportCapture(bool json) {
    auto& tab = state_.osltt;
    if (!tab.captureAvailable) return;
    const char* file = json ? "presentmon-summary.json" : "presentmon-summary.csv";
    const auto path = ResolveReportPath(reportRoot_, file);
    if (!path || !EnsureReportDirectory(path->parent_path(), tab.status)) return;
    std::ofstream out(*path);
    out.imbue(std::locale::classic());
    const std::pair<const char*, std::optional<double>> metrics[] = {
        {"independent_flip_ratio", tab.independentFlipRatio}, {"display_change_stddev_ms", tab.displayStdDevMs},
        {"total_abs_animation_error_ms", tab.animationErrorMs}, {"until_displayed_mean_ms", tab.untilDisplayedMs},
    };
    if (json) {
        nlohmann::json payload;
        for (const auto& [label, value] : metrics) payload[label] = value ? nlohmann::json(*value) : nullptr;
        out << payload.dump(2) << '\n';
    } else {
        out << "metric,value\n" << std::setprecision(10);
        for (const auto& [label, value] : metrics) {
            out << label << ',';
            if (value) out << *value;
            out << '\n';
        }
    }
    out.close();
    tab.status = out ? std::string("汇总已导出至 ") + PathUtf8(*path) : "无法写出汇总文件。";
}

} // namespace vrr::app
