#include "vrr/app/InteractiveLab.hpp"
#include "vrr/core/BuiltinCaptureSamples.hpp"
#include "vrr/core/AtomicOutputFile.hpp"
#include "vrr/app/ReportPaths.hpp"
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <random>
#include <nlohmann/json.hpp>
#include <utility>

namespace vrr::app {
namespace {
using namespace core;
using namespace std::chrono_literals;
using latency::ShouldBypassExternalFramePacer;

constexpr size_t kSyntheticFrames = 4096;
constexpr double kPeekSimplePreAimX = 1.27;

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
    reportPath_ = ReportPathUtf8(reportRoot_);
    practiceSamples_.reserve(1200);
}

InteractiveLab::~InteractiveLab() {
    captureThread_.request_stop();
    if (captureThread_.joinable()) captureThread_.join();
    window_.SetDeferredNavigation(false);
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
    state_.latency.queue = {ctx_.GetQueuePolicy(), ctx_.GetMaximumLatencyReadback()};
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
    window_.SetDeferredNavigation(true);
    window_.ClearKeyEdges();
    raw_.emplace();
    if (!raw_->Start(window_.GetHwnd())) raw_.reset();
    state_.score.packetStatus = !raw_ ? "高精度鼠标输入待就绪，请保持窗口在前台。" : raw_->ElevatedPriority()
        ? "高精度鼠标输入已就绪（高优先级）" : "高精度鼠标输入已就绪（常规优先级）";
    state_.score.legacyPath = ReportPathUtf8(DiscoverLegacyScore());
    state_.score.scoreKind = "v1 旧版乐谱";
    visible_ = true;
    calibratedGpu_ = gpuCalibrationReady;
    motion_.SetDeterministicSceneTime(false);
    state_.wave.gpuBound = gpuCalibrationReady && initialGpuMs > 0.0;
    if (initialGpuMs > 0.0) state_.wave.gpuTargetMs = std::clamp(initialGpuMs, 0.5, 12.0);
    if (!gpuCalibrationReady) state_.wave.status = "显卡负载待校准，当前使用 CPU 步调。";
    pacer_.Calibrate();
    state_.latency.wakeMarginMs = pacer_.GetWakeMarginMs();
    if (std::exchange(initialFlick_, false)) Dispatch(StartSession{Activity::Playback, true}, 0.0);
}

void InteractiveLab::ConfigureInitialFluctuation(core::FluctuationMode mode, double targetAvgFps) {
    ApplyFluctuationMode(mode, std::clamp(targetAvgFps, 30.0, 1000.0));
}

void InteractiveLab::SetConsoleVisible(bool visible) { visible_ = session_.visible = visible; }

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

void InteractiveLab::ConfigureInitialCameraGuide(bool enabled) {
    state_.osltt.flash.drawCameraGuide = enabled;
    overlay_.Configure(state_.osltt.flash);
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
    initialFlick_ = true;
}

namespace {
constexpr std::array kGrayLuminance{.02, .05, .10};
}

void InteractiveLab::SelectScreenshot(const ScreenshotSetup& setup) {
    if (motion_.ActivePreset()) motion_.Apply(state_, {.abortBlind = true}, 0.0);
    state_.blind.result.reset();
    motion_.SetBlindFixtureSeed(setup.studyFixture ? std::optional<uint64_t>{6701} : std::nullopt);
    grayField_.reset();
    if (setup.grayStep >= 1 && setup.grayStep <= 3) grayField_ = kGrayLuminance[static_cast<std::size_t>(setup.grayStep - 1)];
    state_.latency.queue.fixture = setup.queueFixture;
    state_.latency.sync = setup.syncMode.value_or(core::SyncMode::VRR_VSyncOn);
    ctx_.SetSyncMode(state_.latency.sync);
    visible_ = setup.tab.has_value();
    session_ = {};
    constexpr Page legacyPages[] = {Page::Wave, Page::Latency, Page::Measurement, Page::Score, Page::Blind};
    session_.page = setup.workbenchPage.value_or(RouteScreenshotTab(setup.tab ?
        std::optional{legacyPages[static_cast<int>(*setup.tab)]} : std::nullopt));
    fixtureSample_.reset();
    if (setup.practiceFixture) {
        const bool adad = setup.practiceFixture >= 4;
        const auto plan = BuildPractice({adad ? PathKind::ReactiveADAD : PathKind::CoverPeek,5,1,false,false,8,scene_.GetAgentCoverClearances()},6601);
        const auto turn = std::find_if(plan.events.begin(),plan.events.end(),[](const auto& e) { return e.kind == PracticeEventKind::Turn; });
        const auto at = adad ? (turn == plan.events.end() ? ToTimeNs(.5) : turn->time) :
            setup.practiceFixture == 1 ? *plan.firstBodySilhouette-ToTimeNs(.020) :
            setup.practiceFixture == 2 ? *plan.firstCenter+ToTimeNs(.020) : *plan.stop;
        fixtureSample_ = SamplePractice(plan,at);
        practiceView_ = {};
        practiceView_.depth = 5;
        practiceView_.remaining = Seconds(plan.track.duration-at);
        practiceView_.sampled = setup.practiceFixture == 5;
        practiceView_.error = 1.7;
        practiceView_.signedYawError = -1.7;
        practiceView_.peakError = 3.2;
        practiceView_.onHeadPct = 72;
        practiceView_.hitFeedback = true;
    }
    screenshotPracticeHud_ = setup.practiceFixture == 5;
    screenshotShell_ = setup.workbenchPage.has_value();
    visible_ |= screenshotShell_;
    if (setup.tab) console_.SelectTab(*setup.tab);
    feedback_.clear();
    if (screenshotShell_) {
        practiceSamples_.clear();
        reviewingScore_ = false;
        if (setup.cancelPreview) {
            session_ = Reduce(session_, StartSession{Activity::Formal}).state;
            Dispatch(CancelSession{}, 0.0);
        } else if (session_.page == Page::Review) {
            BuildScoreReview(M62Fixture(3));
        }
    }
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
    state_.osltt.flash.drawCameraGuide = setup.cameraGuide;
    overlay_.Configure(state_.osltt.flash);
    overlay_.SetCameraGuideSuppressed(false);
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
    state_.targetSpeedDraft.reset();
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
        state_.score.packetStatus = "内置预览样本";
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
    if (setup.studyFixture) {
        state_.blind.protocol = BlindProtocol::TwoAFC;
        state_.blind.cameraMode = BlindCameraMode::HeadTrack;
        motion_.Apply(state_, {.startBlind = true}, 0.0);
        double now = 2.5;
        motion_.Advance(state_, now);
        // These headless screenshots exercise the real ballot and the locked result
        // path, with deterministic synthetic input, including a late trial.
        if (setup.studyFixture > 1) {
            int playFrame = 0;
            for (int i = 0; i < 20'000 && motion_.ActivePreset(); ++i) {
                if (motion_.AwaitsVote()) {
                    if (setup.studyFixture == 2) break;
                    state_.blind.choice = state_.blind.completedRounds % 2;
                    motion_.Apply(state_, {.voteBlind = true}, now);
                    continue;
                }
                const auto before = state_.blind.phase;
                now += before == BlindPhase::Rest ? 60.0 : .0625;
                if (before == BlindPhase::PlayA && state_.blind.completedRounds < 3 && playFrame == 0) now += .25;
                motion_.Advance(state_, now);
                if (before != state_.blind.phase) playFrame = 0;
                else if (motion_.PlaysBlind()) ++playFrame;
                const int cutoff = 8 + 4 * (state_.blind.completedRounds % 19);
                if (state_.blind.phase == BlindPhase::PlayA || (state_.blind.phase == BlindPhase::PlayB && playFrame < cutoff))
                    motion_.SnapBlindHeadTrackCameraToTarget();
            }
        }
        if (setup.studyFixture == 3) practiceSamples_.clear();
    }
    overlay_.SetCrosshairHighlight(false);
}

bool InteractiveLab::LoadBuiltinSample(size_t index) {
    if (index >= std::size(kBuiltinCaptureSamples)) {
        state_.wave.status = "内置样本编号超出范围。";
        return false;
    }
    const auto& sample = kBuiltinCaptureSamples[index];
    const auto path = ResolveSamplePath(sample.filename);
    if (path.empty()) {
        state_.wave.status = std::string("请检查内置样本文件：") + sample.label;
        return false;
    }
    const auto utf8 = PathUtf8(path);
    auto& field = state_.wave.importPath;
    if (utf8.size() >= field.size()) {
        state_.wave.status = "文件路径过长，请移至较短的目录。";
        return false;
    }
    *std::copy(utf8.begin(), utf8.end(), field.begin()) = '\0';
    return ImportWaveform(utf8, sample.label, true);
}

bool InteractiveLab::ImportWaveform(const std::string& path, std::string sourceLabel, bool rawReplay) {
    auto imported = ImportCaptureFile(path);
    if (!imported.ok) {
        state_.wave.status = "读取帧时间文件出错：" + imported.error;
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
            tab.status = "生成波形出错：请保证 1% Low <= 平均帧率 <= 1% High。";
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
    return UpdateProfile(false, std::vector<double>{}, std::string(env.templateLabel) + "（自动波动生成）");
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
    if (actions.exportCsv) ExportCapture(false);
    if (actions.exportJson) ExportCapture(true);
    if ((actions.exportBlindCsv || actions.exportBlindJson) && state_.blind.result)
        ExportBlindSession();
    if (actions.importLegacyScore && !state_.score.draftDirty) {
        if (!state_.score.legacyPath.empty() && state_.score.legacyPath.size() < state_.score.path.size()) {
            state_.score.path.fill(0);
            std::copy(state_.score.legacyPath.begin(), state_.score.legacyPath.end(), state_.score.path.begin());
            actions.loadScore = true;
        } else state_.score.status = "旧版乐谱路径过长，请重新选择文件。";
    }
    if (actions.browseScore) Dispatch(ChooseFile{FileMode::SelectSavePath}, timeSec);
    state_.lighting = state_.osltt.lighting == render::LightingPreset::DarkStress ?
        ScoreLighting::DarkStress : ScoreLighting::BrightNeutral;
    if (lastScorePath_ != state_.score.path.data()) {
        lastScorePath_ = state_.score.path.data();
        const auto path = ResolveReportPath(reportRoot_, DecodeReportUtf8(lastScorePath_));
        state_.score.resolvedPath = path ? ReportPathUtf8(*path) : "请填写有效路径";
    }
    const bool replacing = actions.selectScore || actions.loadScore || actions.bindLegacy || actions.importLegacyScore;
    if (replacing && state_.score.draftDirty) state_.score.status = "请先保存当前乐谱草稿。";
    motion_.Apply(state_, {.selectScore = actions.selectScore && !state_.score.draftDirty,
        .saveScore = actions.saveScore, .loadScore = actions.loadScore && !state_.score.draftDirty,
        .bindLegacy = actions.bindLegacy && !state_.score.draftDirty}, timeSec);
    session_.draftDirty = state_.score.draftDirty;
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

    std::vector<double> alpha;
    if (state_.blind.useImportedWaveform && !wave_.source.empty()) {
        const auto extendBounds = [&](const FrametimeSummary& stats) {
            config.minFrametimeMs = std::min(config.minFrametimeMs, stats.minMs);
            config.maxFrametimeMs = std::max(config.maxFrametimeMs,
                                             stats.maxMs + (preset.allowHitch ? 50.0 : 0.0));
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

int64_t InteractiveLab::SampleInput(uint64_t& lastSeq) {
    if (!raw_) return packets_.cut = render::Dx12Context::QpcNow();
    raw_->Sample(packets_);
    if (!packets_.active || packets_.generation != inputGeneration_) lastInputSeq_ = core::kEmptySequence;
    inputGeneration_ = packets_.generation;
    if (!packets_.packets.empty()) lastInputSeq_ = packets_.packets.back().seq;
    lastSeq = lastInputSeq_;
    return packets_.cut;
}

LabConfig InteractiveLab::ReadConfig() const {
    return {ctx_.GetAdapterInfo().refreshHz, state_.wave.options.targetAvgFps, state_.wave.gpuTargetMs,
        session_.config.controlFps, state_.wave.fluctuationMode == FluctuationMode::Perfect,
        state_.targetLock.human, state_.latency.sync == SyncMode::VRR_VSyncOn, session_.config.practiceMode};
}

void InteractiveLab::RestoreActivity(double timeSec) {
    if (activityBackup_) {
        state_.targetLock = activityBackup_->lock;
        state_.uiCameraMode = activityBackup_->camera;
        state_.score.freeAim = activityBackup_->freeAim;
        motion_.Apply(state_, {}, timeSec);
        activityBackup_.reset();
    }
    window_.SetClientCursorHidden(false);
}

void InteractiveLab::StopActivity(Activity activity, double timeSec, bool focusLost) {
    if (activity == Activity::Formal) motion_.Apply(state_, {.abortBlind = true,
        .blindStopReason = focusLost ? MissingReason::FocusLost : MissingReason::Cancelled}, timeSec);
    if (activity == Activity::GrayField) grayField_.reset();
    if (activity == Activity::Recording || activity == Activity::Playback) {
        if (activity == Activity::Recording && focusLost) motion_.StopRecordingOnFocusLoss(state_.score);
        else motion_.Apply(state_, {.stopScore = true, .stopFlick = true}, timeSec);
        session_.draftDirty = state_.score.draftDirty;
    }
    if (activity == Activity::Capture) {
        captureThread_.request_stop();
        state_.osltt.captureRunning = false;
        state_.osltt.status = "已停止采集。";
    }
    if (activity == Activity::Practice || activity == Activity::Benchmark) practice_.reset();
    RestoreActivity(timeSec);
    if (raw_) raw_->SetSession(false);
    packets_.packets.clear();
    packets_.active = false;
    if (GetCapture() == window_.GetHwnd()) ReleaseCapture();
    console_.ClearInput();
}

void InteractiveLab::Dispatch(const LabCommand& cmd, double timeSec) {
    const auto prior = session_.activity;
    const auto* preset = std::get_if<ApplyPreset>(&cmd);
    if (std::holds_alternative<StartSession>(cmd) || (preset && preset->preset != Preset::ScoreCompare))
        session_ = Reduce(session_, EditSetting{ReadConfig()}).state;
    if (const auto* start = std::get_if<StartSession>(&cmd); start &&
        (start->activity == Activity::Recording || start->activity == Activity::Practice ||
         (start->activity == Activity::Benchmark && start->practiceMode != PracticeMode::CausalDemo) || (start->activity == Activity::Formal &&
             state_.blind.cameraMode == BlindCameraMode::HeadTrack)) &&
         (!raw_ || GetForegroundWindow() != window_.GetHwnd())) {
        feedback_ = "当前模式需要前台高精度鼠标输入。";
        return;
    }
    if (const auto* start = std::get_if<StartSession>(&cmd); start && practiceJob_.valid() &&
        (start->activity == Activity::Practice || start->activity == Activity::Benchmark)) {
        feedback_ = "上一轮成绩计算中，请稍候。";
        return;
    }
    const auto change = Reduce(session_, cmd);
    if (!change.reason.empty()) feedback_ = change.reason;
    if (!change.accepted) return;
    session_ = change.state;
    if (std::holds_alternative<Navigate>(cmd) ||
        (std::holds_alternative<UndoPreset>(cmd) && !session_.pendingPreset)) feedback_.clear();
    switch (change.effect) {
    case Effect::Start: {
        feedback_.clear();
        if (session_.activity == Activity::GrayField) {
            grayField_ = kGrayLuminance[static_cast<std::size_t>(std::get<StartSession>(cmd).grayStep - 1)];
            break;
        }
        if (session_.activity == Activity::Capture) {
            if (captureThread_.joinable()) { captureThread_.request_stop(); captureThread_.join(); }
            CollectCapture();
            StartCapture();
            break;
        }
        activityBackup_ = ActivityBackup{state_.targetLock, state_.uiCameraMode, state_.score.freeAim};
        const auto activity = session_.activity;
        if (activity == Activity::Formal) {
            const auto presets = CreateExperimentPresetsForDisplay(session_.plan.config.outputHz);
            const auto idx = static_cast<size_t>(std::max(0, state_.blind.preset));
            const bool needsGpu = state_.blind.comparisonKind == BlindComparisonKind::SyncMode &&
                idx < presets.size() && presets[idx].gpuBound;
            const auto wantsTearing = [](SyncMode mode) { return mode == SyncMode::Fixed_VSyncOff_Tearing; };
            const bool needsTearing = state_.blind.comparisonKind == BlindComparisonKind::FrameRate ? wantsTearing(state_.blind.fpsSharedSync) :
                idx < presets.size() && (wantsTearing(presets[idx].modeA) || wantsTearing(presets[idx].modeB));
            const bool needsPackets = state_.blind.cameraMode == BlindCameraMode::HeadTrack ||
                state_.blind.cameraMode == BlindCameraMode::CoverPeek || state_.blind.cameraMode == BlindCameraMode::ReactiveADAD;
            if ((!needsGpu || calibratedGpu_) && (!needsTearing || ctx_.IsTearingSupported()) && (!needsPackets || raw_))
                motion_.Apply(state_, {.startBlind = true}, timeSec);
            if (!motion_.ActivePreset() || !ConfigureBlindWaveform(*motion_.ActivePreset())) {
                if (needsGpu && !calibratedGpu_) state_.blind.status = "当前预设需要先完成显卡负载校准。";
                else if (needsTearing && !ctx_.IsTearingSupported()) state_.blind.status = "当前环境需要显卡与显示器开启撕裂支持。";
                else if (needsPackets && !raw_) state_.blind.status = "当前模式需要前台高精度鼠标输入。";
                else if (motion_.ActivePreset()) state_.blind.status = "生成盲测波形出错，请调整帧率后重试。";
                const auto message = state_.blind.status;
                Dispatch(CancelSession{}, timeSec);
                session_.page = Page::Blind;
                state_.blind.status = feedback_ = message;
            } else scene_.SetLightingPreset(render::LightingPreset::BrightNeutral);
        } else if (activity == Activity::Recording) {
            state_.uiCameraMode = ui::UiCameraMode::FreeAim;
            state_.targetLock.enabled = false;
            motion_.Apply(state_, {.recordScore = true}, timeSec);
            if (const auto epoch = raw_->SetSession(true, true)) motion_.ArmRecording(epoch);
            else Dispatch(CancelSession{}, timeSec);
        } else if (activity == Activity::Playback) {
            const bool flick = std::get<StartSession>(cmd).flick;
            state_.uiCameraMode = flick ? ui::UiCameraMode::SingleFlick : ui::UiCameraMode::ScorePlayback;
            state_.targetLock.enabled = false;
            motion_.Apply(state_, {.playScore = !flick, .triggerFlick = flick}, timeSec);
            if (!motion_.IsScorePlaying() && !motion_.IsFlickActive()) Dispatch(CancelSession{}, timeSec);
        } else {
            state_.uiCameraMode = ui::UiCameraMode::FreeAim;
            state_.targetLock.enabled = false;
            state_.score.freeAim = true;
            motion_.Apply(state_, {}, timeSec);
            hitFeedback_ = std::get<StartSession>(cmd).hitFeedback;
            ArmPractice();
        }
        break;
    }
    case Effect::Stop:
        cancelMask_ = std::holds_alternative<CancelSession>(cmd) || std::holds_alternative<CloseRequested>(cmd) ||
            std::holds_alternative<FocusLost>(cmd);
        StopActivity(prior, timeSec, std::holds_alternative<FocusLost>(cmd));
        feedback_ = session_.subject.phase == PublicPhase::Invalid ? "窗口切出后台，本轮已自动中断并返回安全状态。" :
            (session_.draftDirty ? "已停止，当前乐谱草稿已保留。" : "已停止当前任务。");
        if (std::holds_alternative<CloseRequested>(cmd) && !session_.discardPrompt) {
            if (prior == Activity::Formal) ExportBlindSession();
            Dispatch(CloseRequested{}, timeSec);
        }
        break;
    case Effect::Pause: practice_.reset(); feedback_ = "窗口切出后台已暂停，点击继续将重新开始新一轮。"; break;
    case Effect::Resume:
        if (GetForegroundWindow() == window_.GetHwnd()) { ArmPractice(); feedback_.clear(); }
        else session_ = Reduce(session_, FocusLost{}).state;
        break;
    case Effect::Vote: {
        const auto& vote = std::get<CastVote>(cmd);
        state_.blind.choice = vote.choice; state_.blind.ratingA = vote.ratingA; state_.blind.ratingB = vote.ratingB;
        motion_.Apply(state_, {.voteBlind = true}, timeSec);
        break;
    }
    case Effect::File: // Do not open a modal window while a Present admission is held.
        pendingDialog_.emplace(std::get<ChooseFile>(cmd).mode, timeSec);
        break;
    case Effect::Save: {
        switch (std::get<SaveReport>(cmd).kind) {
        case ReportKind::Study: ExportBlindSession(); feedback_ = state_.blind.status; break;
        case ReportKind::Other: ExportReview(false); break;
        case ReportKind::All: ExportReview(); break;
        }
        break;
    }
    case Effect::Exit:
        if (raw_) raw_->SetSession(false);
        captureThread_.request_stop();
        window_.SetClientCursorHidden(false);
        window_.RequestQuit();
        break;
    case Effect::ToggleCameraGuide:
        state_.osltt.flash.drawCameraGuide = !state_.osltt.flash.drawCameraGuide;
        overlay_.Configure(state_.osltt.flash);
        break;
    case Effect::ReviewScore: {
        const auto* score = motion_.BoundScore();
        const bool ok = score && BuildScoreReview(*score);
        session_.page = ok ? Page::Review : Page::Score;
        session_.visible = true;
        feedback_ = ok ? "乐谱三轨对比：已按原始画面时刻对齐真实、完美与拟人轨迹。" :
            "请先选择可回放的新版跟枪乐谱（移动靶，时长 600 秒以内）。";
        break;
    }
    case Effect::ApplyConfig: {
        if (!preset && presetBackup_) {
            auto& backup = *presetBackup_;
            if (backup.cadence) {
                auto& saved = *backup.cadence;
                state_.wave.options = saved.options;
                state_.wave.fluctuationMode = saved.fluctuation;
                state_.wave.yawSector = saved.yawSector;
                wave_.hitchFrames = saved.hitchFrames;
                UpdateProfile(saved.rawReplay, std::move(saved.source), std::move(saved.sourceLabel));
                state_.blind.useImportedWaveform = saved.useImportedWaveform;
            }
            state_.targetLock = backup.lock;
            state_.uiCameraMode = backup.camera;
            state_.latency.sync = backup.sync;
            state_.osltt.lighting = backup.lighting;
            state_.wave.gpuBound = backup.gpu;
            state_.wave.gpuTargetMs = session_.config.gpuMs;
            presetBackup_.reset();
            presetDiff_ = "已撤销预设。";
        } else if (preset) {
            presetBackup_ = PresetBackup{state_.targetLock, state_.uiCameraMode,
                state_.latency.sync, state_.osltt.lighting, state_.wave.gpuBound, {}};
            feedback_.clear();
            switch (preset->preset) {
            case Preset::Cadence300:
                presetBackup_->cadence = CadenceBackup{state_.wave.options, state_.wave.fluctuationMode,
                    std::move(wave_.source), std::move(state_.wave.sourceLabel), state_.wave.rawReplay,
                    state_.wave.yawSector, state_.blind.useImportedWaveform, wave_.hitchFrames};
                state_.wave.yawSector = state_.wave.gpuBound = false;
                wave_.hitchFrames = 0;
                ApplyFluctuationMode(FluctuationMode::Perfect, session_.config.targetFps);
                state_.targetLock.enabled = state_.targetLock.human = true;
                state_.targetLock.target = MovingTargetId::Near5m;
                state_.targetLock.motionSeed = 6300;
                state_.targetLock.speedScale = 1;
                state_.uiCameraMode = ui::UiCameraMode::TargetLock;
                state_.latency.sync = SyncMode::VRR_VSyncOn;
                presetDiff_ = "已应用「300 FPS 流畅度对比」：300 FPS 恒定帧率 · VRR · 近靶拟人跟枪（对照 " +
                    std::to_string(static_cast<int>(std::lround(session_.config.controlFps))) + " FPS）。";
                break;
            case Preset::PeekRT: case Preset::Reactive:
                for (const auto& entry : kPracticePresets) if (preset->preset == entry.id)
                    presetDiff_ = std::string("已应用「") + entry.name + "」：" + entry.metric + "（确认后点击开始）。";
                break;
            case Preset::ScoreCompare: break; // Read-only projection handled by ReviewScore.
            case Preset::Queue35:
                state_.wave.gpuBound = calibratedGpu_;
                state_.wave.gpuTargetMs = 3.5;
                presetDiff_ = calibratedGpu_ ? "已应用「3.5 ms 显卡负载延迟」：GPU 负载目标 3.5 ms。" : "显卡负载待校准，当前保持 CPU 步调。";
                break;
            case Preset::DarkSweep:
                state_.osltt.lighting = render::LightingPreset::DarkStress;
                presetDiff_ = "已应用「暗场测试光照」：暗场压力光照已开启。";
                break;
            }
        }
        motion_.Apply(state_, {}, timeSec);
        break;
    }
    case Effect::None:
        if (std::holds_alternative<SessionFinished>(cmd)) {
            RestoreActivity(timeSec);
            session_.visible = true;
            if (prior == Activity::Benchmark || prior == Activity::Practice) {
                practice_.reset();
                session_.page = Page::Review;
            }
            if (prior == Activity::Formal) { session_.page = Page::Review; practiceSamples_.clear(); }
        }
        break;
    }
    visible_ = session_.visible;
}

void InteractiveLab::BrowseFile(FileMode mode, double timeSec) {
    const auto owner = window_.GetHwnd();
    if (!interactive_ || GetForegroundWindow() != owner || session_.activity != Activity::Idle) {
        Dispatch(FileClosed{}, timeSec);
        return;
    }
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(init)) {
        feedback_ = "初始化系统文件对话框出错。";
        Dispatch(FileClosed{}, timeSec);
        return;
    }
    std::optional<std::filesystem::path> selected;
    {
        using Microsoft::WRL::ComPtr;
        ComPtr<IFileDialog> dialog;
        const bool saving = mode == FileMode::SaveScore || mode == FileMode::SelectSavePath;
        if (SUCCEEDED(CoCreateInstance(saving ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr,
                                       CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog.GetAddressOf())))) {
            const COMDLG_FILTERSPEC score[] = {{L"VRR Score (*.vrrscore)", L"*.vrrscore"}};
            const COMDLG_FILTERSPEC wave[] = {{L"Capture (*.csv;*.json)", L"*.csv;*.json"}};
            dialog->SetFileTypes(1, mode == FileMode::OpenWave ? wave : score);
            if (mode != FileMode::OpenWave) dialog->SetDefaultExtension(L"vrrscore");
            DWORD opts = 0;
            if (SUCCEEDED(dialog->GetOptions(&opts))) dialog->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR |
                FOS_PATHMUSTEXIST | (saving ? FOS_OVERWRITEPROMPT : FOS_FILEMUSTEXIST));
            if (saving) {
                const auto file = DecodeReportUtf8(state_.score.path.data()).filename();
                if (!file.empty()) dialog->SetFileName(file.c_str());
            }
            ComPtr<IShellItem> dir;
            if (SUCCEEDED(SHCreateItemFromParsingName(reportRoot_.c_str(), nullptr, IID_PPV_ARGS(dir.GetAddressOf()))))
                dialog->SetDefaultFolder(dir.Get());
            if (SUCCEEDED(dialog->Show(owner))) {
                ComPtr<IShellItem> item;
                PWSTR path = nullptr;
                if (SUCCEEDED(dialog->GetResult(item.GetAddressOf())) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                    selected = path;
                    CoTaskMemFree(path);
                }
            }
        } else feedback_ = "打开系统文件对话框出错。";
    }
    CoUninitialize();
    Dispatch(FileClosed{}, timeSec);
    if (!selected) return;
    const auto path = ReportPathUtf8(*selected);
    if (mode == FileMode::OpenWave) {
        ImportWaveform(path, PathUtf8(selected->filename()), state_.wave.rawReplay);
    } else if (path.size() >= state_.score.path.size()) {
        feedback_ = "所选路径过长，已保留原路径。";
    } else if (mode == FileMode::OpenScore && state_.score.draftDirty) {
        feedback_ = "请先保存当前乐谱草稿。";
    } else {
        state_.score.path.fill(0);
        std::copy(path.begin(), path.end(), state_.score.path.begin());
        state_.score.overwrite = mode == FileMode::SaveScore; // native save dialog already confirms overwrite
        ApplyActions({.saveScore = mode == FileMode::SaveScore, .loadScore = mode == FileMode::OpenScore}, timeSec);
        if (mode != FileMode::SelectSavePath) feedback_ = state_.score.status;
    }
}

bool InteractiveLab::RouteInput(double timeSec) {
    struct Pending { RouteResult route; Win32Window::KeyMessage msg; };
    std::vector<Pending> pending;
    auto ctx = console_.InputStatus();
    ctx.activity = session_.activity;
    ctx.phase = session_.subject.phase;
    ctx.fileDialog = session_.fileOpen;
    ctx.discardPrompt = session_.discardPrompt;
    bool focusLost = false;
    bool close = false;
    for (const auto& msg : window_.KeyMessages()) {
        ctx.routing = routing_;
        auto route = RouteKey(msg.edge, ctx);
        routing_ = route.routing;
        focusLost |= msg.edge.kind == EdgeKind::FocusLost;
        close |= msg.edge.kind == EdgeKind::Close;
        if (route.action != KeyAction::None || route.command) pending.push_back({std::move(route), msg});
    }
    window_.ClearKeyEdges(); // a native dialog may pump more messages; never hold a span across Show()
    if (focusLost) {
        if (raw_) { raw_->NotifyFocusLost(); raw_->SetSession(false); }
        packets_.packets.clear();
        packets_.active = false;
        if (GetCapture() == window_.GetHwnd()) ReleaseCapture();
        console_.ClearInput();
    }
    if (close) { Dispatch(CloseRequested{}, timeSec); return true; }
    std::stable_sort(pending.begin(), pending.end(), [](const auto& a, const auto& b) { return a.route.priority < b.route.priority; });
    if (pending.empty()) return focusLost;
    const auto priority = pending.front().route.priority;
    bool dispatched = false;
    for (const auto& [route, msg] : pending) {
        if (dispatched || route.priority != priority) {
            // Releases still reach the backend if their corresponding press was accepted earlier.
            if (!focusLost && route.action == KeyAction::Pass && msg.edge.kind == EdgeKind::Up)
                console_.HandleMessage(window_.GetHwnd(), msg.message, msg.vk, msg.data);
            continue;
        }
        if (route.command) Dispatch(*route.command, timeSec);
        else switch (route.action) {
        case KeyAction::Pass:
            if (!focusLost) console_.HandleMessage(window_.GetHwnd(), msg.message, msg.vk, msg.data);
            break;
        case KeyAction::DismissPopup: console_.DismissInput(true); break;
        case KeyAction::DismissEditor: console_.DismissInput(false); break;
        case KeyAction::ToggleLock:
            state_.targetLock.enabled = !state_.targetLock.enabled;
            state_.uiCameraMode = state_.targetLock.enabled ? ui::UiCameraMode::TargetLock : ui::UiCameraMode::FreeAim;
            ApplyActions({}, timeSec);
            break;
        case KeyAction::Flick:
        case KeyAction::Play:
            Dispatch(StartSession{Activity::Playback, route.action == KeyAction::Flick}, timeSec);
            break;
        case KeyAction::Bright: state_.osltt.lighting = render::LightingPreset::BrightNeutral; break;
        case KeyAction::Dark: state_.osltt.lighting = render::LightingPreset::DarkStress; break;
        case KeyAction::Flash: requestFlash_ = true; break;
        case KeyAction::ToggleCameraGuide:
            state_.osltt.flash.drawCameraGuide = !state_.osltt.flash.drawCameraGuide;
            overlay_.Configure(state_.osltt.flash);
            break;
        default: break;
        }
        dispatched = route.action != KeyAction::Pass;
    }
    return priority <= Priority::Focus || priority == Priority::Start;
}

void InteractiveLab::ArmPractice() {
    finalPracticeSample_.reset();
    auto& run = practice_.emplace();
    const auto mode = session_.plan.config.practiceMode;
    const bool automatic = mode == PracticeMode::CausalDemo;
    const bool simple = mode == PracticeMode::PeekSimple;
    const bool cover = simple || mode == PracticeMode::PeekAcquisition;
    std::random_device entropy;
    const auto seed = (static_cast<uint64_t>(entropy()) << 32) | entropy();
    run.plan = BuildPractice({cover ? PathKind::CoverPeek : PathKind::ReactiveADAD,0,simple ? 1 : 0,simple,true,8,scene_.GetAgentCoverClearances()},seed);
    run.session = session_.sessionId;
    run.benchmark = session_.activity == Activity::Benchmark;
    run.showFeedback = !automatic && !run.benchmark && hitFeedback_;
    auto& d = run.score;
    d.qpcHz = automatic ? ctx_.GetQpcFrequency() : raw_->Frequency();
    d.meta.dpi = static_cast<uint32_t>(state_.score.dpi);
    d.meta.sensitivity = state_.score.sensitivity;
    d.meta.name = automatic ? "Reactive / passive" : simple ? "PeekRT / simple" : cover ? "PeekRT / acquisition" : "Reactive";
    d.scene.track = run.plan.track.spec;
    d.scene.targetId = run.plan.catchTrial ? UINT32_MAX : static_cast<uint32_t>(d.scene.track.id);
    d.scene.layout = static_cast<uint32_t>(d.scene.track.kind);
    d.scene.eyeX = run.plan.eye.x; d.scene.eyeY = run.plan.eye.y; d.scene.eyeZ = run.plan.eye.z;
    d.scene.faction = static_cast<uint32_t>(state_.projection.targetFaction);
    d.scene.width = ctx_.GetWidth(); d.scene.height = ctx_.GetHeight();
    d.scene.fov4x3 = state_.projection.cs2FovDeg; d.scene.aspect = static_cast<uint32_t>(state_.projection.aspect);
    d.plan.lighting = state_.osltt.lighting == render::LightingPreset::DarkStress ? ScoreLighting::DarkStress : ScoreLighting::BrightNeutral;
    d.plan.motionSeed = SplitMix64(SplitMix64(seed));
    if (run.plan.wall) d.plan.walls.push_back(*run.plan.wall);
    for (const auto& k : run.plan.track.keys) d.keys.push_back({k,k.a == 0 ? (k.v0 == 0 ? 0u : 2u) : k.a*k.v0 < 0 ? 3u : 1u});
    if (automatic) {
        d.meta.quality = 0;
        d.plan.tracker = ScoreTracker::CausalTrackerV1;
        d.plan.params.assign(kCausalTrackerV1.begin(),kCausalTrackerV1.end());
        run.automatic = BakeCausalTracker(run.plan.track,run.plan.eye,d.plan.motionSeed,run.plan.track.duration);
        const auto start = QueryCausalTracker(run.automatic,0);
        run.pose.yaw = start.yaw; run.pose.pitch = start.pitch;
    } else {
        run.generation = raw_->SetSession(true,true);
        if (simple) {
            // Fixed left/right choice is disclosed, never the start time or whether it is a catch.
            const auto view = ComputeCameraLookAtPoint(0,0,{kPeekSimplePreAimX,1.6,run.plan.task.depth},run.plan.eye.y);
            run.pose.yaw = view.yawDeg; run.pose.pitch = view.pitchDeg;
        }
    }
    practiceView_ = {};
    practiceView_.depth = run.plan.task.depth;
    practiceView_.mode = mode;
    practiceView_.warmup = true;
    practiceView_.remaining = 3;
    practiceView_.hitFeedback = run.showFeedback;
    if (!run.benchmark && !automatic) {
        for (auto it = practiceResults_.rbegin(); it != practiceResults_.rend(); ++it) {
            if (it->kind != run.plan.task.kind || it->depth != run.plan.task.depth || it->simpleRt != simple || !it->valid) continue;
            practiceView_.lastOnHeadPct = it->onHeadPct;
            if (it->rtFromSample) practiceView_.lastRtMs = Seconds(*it->rtFromSample)*1000;
            for (auto e = it->recovery.rbegin(); e != it->recovery.rend(); ++e) if (e->duration) {
                practiceView_.lastRecoveryMs = Seconds(*e->duration)*1000; break;
            }
            break;
        }
    }
}

std::optional<SceneSample> InteractiveLab::PracticeSample() const {
    if (fixtureSample_) return fixtureSample_;
    if (const auto sample = motion_.BlindSceneSample()) return sample;
    if (!practice_ || session_.paused) return motion_.BoundPracticeSample();
    if (practice_->finishing && finalPracticeSample_) return finalPracticeSample_;
    const auto& run = *practice_;
    auto sample = SamplePractice(run.plan,run.elapsed);
    if (practiceView_.warmup) sample.practiceTarget.enabled = false;
    if (run.showFeedback && run.flashAt)
        sample.practiceTarget.hitMix = std::clamp(1-Seconds(run.elapsed-*run.flashAt)/.08,0.,1.);
    return sample;
}

void InteractiveLab::UpdatePractice(double timeSec) {
    if (!practice_ || session_.paused) return;
    auto& run = *practice_;
    if (run.finishing) return;
    auto& d = run.score;
    const bool automatic = !run.automatic.nodes.empty();
    const auto cut = packets_.cut;
    if (!automatic && (!packets_.active || run.generation != packets_.generation || packets_.quality != PerPacket)) {
        // Ignore the receiver's asynchronous arming transition but never tolerate loss after the episode began.
        if (run.origin || (packets_.active && run.generation == packets_.generation) || !run.generation) {
            Dispatch(CancelSession{},timeSec);
            feedback_ = "鼠标输入中断，本轮练习已停止。";
        }
        return;
    }
    if (!run.origin) {
        run.origin = cut + static_cast<int64_t>(3*d.qpcHz);
        run.dropped = packets_.dropped;
        if (!automatic) { run.pose.wasd = packets_.initialWasd; run.pose.buttons = packets_.initialButtons; }
    }
    d.originQpc = *run.origin;
    const auto tick = cut-*run.origin;
    const auto elapsed = tick < 0 ? -TickToNs(-tick,d.qpcHz) : TickToNs(tick,d.qpcHz);
    const auto initial = [&] {
        run.initial = run.pose;
        d.scene.yaw0 = run.initial.yaw; d.scene.pitch0 = run.initial.pitch;
        d.scene.flags = run.initial.wasd | (static_cast<uint32_t>(run.initial.buttons) << 4);
        practiceView_.warmup = false;
    };
    for (auto p : packets_.packets) {
        if (automatic) break;
        if (run.lastSeq != kEmptySequence && p.seq <= run.lastSeq) continue;
        run.lastSeq = p.seq;
        if (p.tick < *run.origin) {
            if (p.flags & Applied) ApplyPacket(run.pose,p,d.meta.sensitivity,d.meta.mYaw,d.meta.mPitch);
            continue;
        }
        if (practiceView_.warmup) initial();
        p.tick -= *run.origin;
        const auto t = TickToNs(p.tick,d.qpcHz);
        if (t > run.plan.track.duration) break;
        if (d.packets.size() >= kMaxScoreRecords) { Dispatch(CancelSession{},timeSec); return; }
        p.seq = d.packets.size();
        d.packets.push_back(p);
        if (!(p.flags & Applied)) continue;
        ApplyPacket(run.pose,p,d.meta.sensitivity,d.meta.mYaw,d.meta.mPitch);
        if (run.showFeedback && !run.killed && p.kind == PacketKind::Mouse && (p.buttons & 1u) && !(p.flags & Ambiguous) &&
            (!run.lastFire || t-*run.lastFire >= ToTimeNs(.150))) {
            run.lastFire = t;
            if (EvaluateShot(SamplePractice(run.plan,t),AimFromAngles(run.plan.eye,run.pose.yaw,run.pose.pitch)) == ShotResult::Hit) {
                run.flashAt = t;
                run.killed = run.plan.task.kind == PathKind::CoverPeek;
            }
        }
    }
    if (elapsed < 0) {
        practiceView_.remaining = -Seconds(elapsed);
        return;
    }
    if (practiceView_.warmup) initial();
    run.elapsed = std::min(elapsed,run.plan.track.duration);
    run.finishing = elapsed >= run.plan.track.duration;
    d.cuts.push_back({tick,d.packets.empty() ? kEmptySequence : d.packets.back().seq,d.cuts.size(),run.elapsed});
    d.durationTicks = tick;
    if (automatic) {
        const auto camera = QueryCausalTracker(run.automatic,run.elapsed);
        run.pose.yaw = camera.yaw; run.pose.pitch = camera.pitch;
    }
    if (run.elapsed >= run.hudAt) {
        run.hudAt = run.elapsed+ToTimeNs(.1);
        practiceView_.remaining = Seconds(run.plan.track.duration-run.elapsed);
        if (run.showFeedback) {
            const auto measurement = MeasureTracking(SamplePractice(run.plan,run.elapsed),
                AimFromAngles(run.plan.eye,run.pose.yaw,run.pose.pitch),run.pose.yaw,run.pose.pitch);
            practiceView_.sampled = measurement.hittable;
            practiceView_.error = measurement.angular;
            practiceView_.signedYawError = -measurement.yawError;
            if (measurement.hittable) practiceView_.peakError = std::max(practiceView_.peakError,measurement.angular);
        }
    }
}

void InteractiveLab::ObservePracticeFrame(const FrameTrace& trace) {
    if (session_.activity == Activity::Formal && motion_.ActivePreset()) {
        const auto reason = BlindPresentMissingReason(trace.hr);
        if (reason != MissingReason::None) {
            motion_.NoteBlindMissing(reason);
            if (ctx_.HasFailed() || reason == MissingReason::FocusLost) {
                // Occlusion means the stimulus was not observable, not that DXGI failed.
                if (reason == MissingReason::FocusLost) Dispatch(FocusLost{}, lastFrameTimeSec_);
                else {
                    motion_.Apply(state_, {.abortBlind = true, .blindStopReason = reason}, lastFrameTimeSec_);
                    Dispatch(SessionFinished{session_.sessionId, false}, lastFrameTimeSec_);
                }
                ExportBlindSession();
            }
        }
    }
    if (!practice_ || practiceView_.warmup || !practice_->origin) return;
    auto& run = *practice_;
    if (trace.kind == FrameKind::Content && run.score.cuts.size() > run.lastObservedCut+1 &&
        trace.cut-*run.origin == run.score.cuts.back().cutTick) {
        const bool submitted = trace.hr == 0 && trace.presentIn >= trace.cut;
        run.frames.push_back({run.elapsed,submitted ? std::optional{TickToNs(trace.presentIn-*run.origin,run.score.qpcHz)} : std::nullopt,
            run.score.cuts.back().lastSeq,trace.contentId});
        run.lastObservedCut = run.score.cuts.size()-1;
    }
    FinishPracticeIfReady();
}

void InteractiveLab::FinishPracticeIfReady() {
    if (!practice_ || !practice_->origin || !practice_->finishing || practiceJob_.valid()) return;
    finalPracticeSample_ = PracticeSample();
    auto snapshot = std::move(*practice_);
    // Keep the final scene and pose, but disarm capture before dispatching the one scoring job.
    practice_.emplace();
    practice_->finishing = true;
    practice_->pose = snapshot.pose;
    practice_->plan.eye = snapshot.plan.eye;
    practice_->elapsed = snapshot.elapsed;
    if (raw_) raw_->SetSession(false);
    practiceJob_ = std::async(std::launch::async,[snapshot = std::move(snapshot),root = reportRoot_]() mutable {
        return ScorePractice(std::move(snapshot),root);
    });
}

InteractiveLab::PracticeResult InteractiveLab::ScorePractice(PracticeCapture run, const std::filesystem::path& root) {
    auto& d = run.score;
    auto metric = ScoreEpisode(run.plan,{d.qpcHz,run.elapsed,run.initial,d.packets,run.frames,
        d.meta.sensitivity,d.meta.mYaw,d.meta.mPitch,true,run.automatic.nodes.empty() ? nullptr : &run.automatic});
    for (const auto& e : run.plan.events) if (e.time <= run.elapsed)
        d.plan.events.push_back({e.time,e.id,static_cast<uint32_t>(e.kind)});
    for (const auto& click : metric.clicks) if (click.fired)
        d.hits.push_back({d.packets[static_cast<size_t>(click.seq)].tick,click.seq,d.scene.targetId,static_cast<uint32_t>(click.world)});
    const auto folder = ResolveReportPath(root,"practice-"+std::to_string(d.originQpc)+"-"+std::to_string(run.plan.track.spec.seed));
    PracticeResult result{run.session,run.benchmark,std::move(metric),std::move(d),folder.value_or(std::filesystem::path{}),{},
        std::move(run.frames),std::move(run.plan.events),run.plan.lowSpeed};
    WritePracticeResult(result);
    return result;
}

bool InteractiveLab::WritePracticeResult(PracticeResult& r) {
    if (r.folder.empty()) { r.error = "报告路径格式有误，请重新选择目录。"; return false; }
    if (!EnsureReportDirectory(r.folder,r.error)) return false;
    using nlohmann::json;
    const auto ns = [](const std::optional<TimeNs>& t) { return t ? json(*t) : json(nullptr); };
    const auto num = [](const std::optional<double>& v) { return v ? json(*v) : json(nullptr); };
    const auto& m = r.metric;
    const auto presetId = m.kind == PathKind::CoverPeek ? Preset::PeekRT : Preset::Reactive;
    const auto preset = std::find_if(std::begin(kPracticePresets),std::end(kPracticePresets),
        [=](const PracticePreset& entry) { return entry.id == presetId; });
    const json presetVersion = preset == std::end(kPracticePresets) ? json(nullptr) : json(preset->version);
    json meta = {{"schema",1},{"preset_version",presetVersion},{"task",r.score.meta.name},{"depth_m",m.depth},{"side",m.side},
        {"simple_rt",m.simpleRt},
        {"benchmark",r.benchmark},{"blinded",false},{"display_evidence","not_measured"},{"input_quality",r.score.meta.quality},
        {"model","parameterized CS2-style approximation"},{"valid",m.valid},{"complete",m.complete},{"catch",m.catchTrial},
        {"false_alarm",m.falseAlarm},{"t_body_silhouette_ns",ns(m.tBodySilhouette)},{"t_silhouette_analytic_ns",ns(m.tSilhouette)},{"t_geo_head10_ns",ns(m.tGeo)},
        {"t_center_ns",ns(m.tCenter)},{"t_low_speed_ns",ns(r.lowSpeed)},{"t_sample_ns",ns(m.tSample)},
        {"t_present_proxy_ns",ns(m.tPresent)},{"t_visible_ns",nullptr},{"t_down_ns",ns(m.tDown)},
        {"RT_from_sample_ns",ns(m.rtFromSample)},{"RT_from_present_ns",ns(m.rtFromPresent)},
        {"prepress_sample",m.prepressSample},{"prepress_present",m.prepressPresent},{"prepress_geometry",m.prepress},
        {"first_shot_hit",m.firstShotHit},{"right_censored",m.rightCensored},{"TTK_ns",ns(m.timeToKill)},
        {"lock_head_ns",ns(m.lockHead)},{"followup_ns",m.followup},{"on_head_pct",num(m.onHeadPct)},{"rms_deg",num(m.rms)},
        {"submitted_on_head_pct",num(m.submittedOnHeadPct)},{"submitted_rms_deg",num(m.submittedRms)},
        {"commands",m.commands},{"forced_commands",m.forcedCommands}};
    meta["recovery"] = json::array();
    for (const auto& e : m.recovery) meta["recovery"].push_back({{"anchor_ns",e.anchor},{"recovery_ns",ns(e.duration)},
        {"never_lost",e.neverLost},{"censored",e.censored},{"overshoot_deg",e.overshoot},{"endpoint_overshoot_deg",e.endpointOvershoot}});
    AtomicOutputFile sessionFile(r.folder/"session.json"), framesFile(r.folder/"frames.csv"),
        eventsFile(r.folder/"events.csv"), trialsFile(r.folder/"trials.csv"), trackingFile(r.folder/"tracking.csv");
    auto& session = sessionFile.Stream(); auto& frames = framesFile.Stream(); auto& events = eventsFile.Stream();
    auto& trials = trialsFile.Stream(); auto& tracking = trackingFile.Stream();
    for (auto* stream : {&session,&frames,&events,&trials,&tracking}) stream->imbue(std::locale::classic());
    session << meta.dump(2) << '\n';
    frames << "content_id,external_content_id,sample_ns,present_proxy_ns,last_seq\n";
    for (size_t i = 0; i < r.frames.size(); ++i) {
        const auto& f = r.frames[i];
        frames << i+1 << ',' << f.contentId << ',' << f.sample << ',';
        if (f.present) frames << *f.present;
        frames << ',';
        if (f.lastSeq != kEmptySequence) frames << f.lastSeq;
        frames << '\n';
    }
    events << "event,event_ns,id,command_ns,target_speed20_ns,forced,paused,world_result,submitted_proxy,cooldown,fired\n";
    for (const auto& e : r.events) {
        events << static_cast<uint32_t>(e.kind) << ',' << e.time << ',' << e.id << ',' << e.command << ',';
        if (e.twentyPct) events << *e.twentyPct;
        events << ',' << e.forced << ',' << e.paused << ",,,,\n";
    }
    for (const auto& c : m.clicks) {
        events << "click," << c.at << ',' << c.seq << ",,,,," << static_cast<uint32_t>(c.world) << ',';
        if (c.submittedFrame) events << static_cast<uint32_t>(*c.submittedFrame);
        events << ',' << c.cooldown << ',' << c.fired << '\n';
    }
    trials << "depth_m,side,simple_rt,valid,catch,prepress_sample,prepress_present,first_shot_hit,right_censored,RT_from_sample_ns,RT_from_present_ns,TTK_ns\n"
           << m.depth << ',' << m.side << ',' << (m.simpleRt ? "true" : "false") << ',' << m.valid << ','
           << m.catchTrial << ',' << m.prepressSample << ',' << m.prepressPresent
           << ',' << m.firstShotHit << ',' << m.rightCensored << ',';
    for (const auto t : {m.rtFromSample,m.rtFromPresent}) { if (t) trials << *t; trials << ','; }
    if (m.timeToKill) trials << *m.timeToKill;
    trials << '\n';
    tracking << "begin_ns,end_ns,hittable,on_head,error_deg,yaw_error_unwrapped_deg,pitch_error_deg,error_head_radii,target_yaw_deg,target_yaw_rate_deg_per_s\n";
    tracking << std::setprecision(12);
    double unwrapped = m.tracking.empty() ? 0. : m.tracking.front().point.yawError;
    for (const auto& interval : m.tracking) {
        const auto& p = interval.point;
        unwrapped += std::remainder(p.yawError-unwrapped,360.);
        tracking << interval.begin << ',' << interval.end << ',' << p.hittable << ',' << p.onHead << ',' << p.angular
                 << ',' << unwrapped << ',' << p.pitchError << ',' << p.normalized << ',' << p.targetYaw << ',' << p.targetYawRate << '\n';
    }
    const auto files = {&sessionFile,&framesFile,&eventsFile,&trialsFile,&trackingFile};
    for (auto* file : files) if (!file->Seal(r.error)) return false;
    if (!SaveScoreV2(r.folder/"episode.vrrscore",r.score,&r.error)) return false;
    for (auto* file : files) if (!file->Commit(r.error)) return false;
    return true;
}

void InteractiveLab::CollectPractice(double timeSec) {
    if (!practiceJob_.valid() || practiceJob_.wait_for(0s) != std::future_status::ready) return;
    const bool awaitingResult = practice_ && practice_->finishing && !practice_->origin && !session_.paused &&
        (session_.activity == Activity::Practice || session_.activity == Activity::Benchmark);
    try {
        auto result = practiceJob_.get();
        if (!awaitingResult || result.session != session_.sessionId) return;
        const bool automatic = result.score.plan.tracker == ScoreTracker::CausalTrackerV1;
        reviewPracticeMode_ = automatic ? 2 : result.benchmark ? 1 : 0;
        auto& history = automatic ? causalResults_ : result.benchmark ? benchmarkResults_ : practiceResults_;
        auto tracking = std::exchange(result.metric.tracking,{});
        auto clicks = std::exchange(result.metric.clicks,{});
        history.push_back(result.metric);
        result.metric.tracking = std::move(tracking);
        result.metric.clicks = std::move(clicks);
        latestPractice_ = std::move(result);
        practiceSamples_.clear(); reviewingScore_ = false; FreezeReview(0);
        feedback_ = latestPractice_->error.empty() ? "已保存：" + ReportPathUtf8(latestPractice_->folder) : latestPractice_->error;
        Dispatch(SessionFinished{session_.sessionId},timeSec);
    } catch (const std::exception& e) {
        if (!awaitingResult) return;
        feedback_ = e.what();
        Dispatch(SessionFinished{session_.sessionId,false},timeSec);
    }
}

ui::WorkbenchView InteractiveLab::MakeWorkbenchView() const {
    const auto subject = interactive_ ? MakeSubjectView(session_) : motion_.BlindSubject();
    const size_t count = wave_.liveCount;
    double sum = 0;
    for (size_t i = 0; i < count; ++i) sum += wave_.live[i];
    const bool reviewing = session_.page == Page::Review && session_.activity == Activity::Idle;
    auto practiceView = practiceView_;
    if (session_.activity == Activity::Idle && !screenshotPracticeHud_) practiceView.mode = session_.config.practiceMode;
    const auto latestMode = latestPractice_ && latestPractice_->metric.kind == PathKind::CoverPeek ?
        (latestPractice_->metric.simpleRt ? PracticeMode::PeekSimple : PracticeMode::PeekAcquisition) : PracticeMode::Reactive;
    return {{session_.activity, session_.page, session_.paused, session_.aborted, session_.discardPrompt,
        session_.previousPreset.has_value(), session_.draftDirty, session_.pendingPreset, feedback_},
        {ctx_.GetWidth(), ctx_.GetHeight(), ctx_.GetAdapterInfo().refreshHz, state_.wave.options.targetAvgFps,
            sum > 0 ? 1000. * static_cast<double>(count) / sum : 0., state_.osltt.captureAvailable},
        {raw_ ? "高精度鼠标输入已就绪" : "等待启用高精度鼠标输入", raw_.has_value()}, reportPath_, presetDiff_, subject,
        practiceView, reviewing ? std::span<const ui::PlotPoint>(practiceSamples_) :
            std::span<const ui::PlotPoint>{}, state_.blind.result.has_value(), state_.osltt.captureAvailable,
        !interactive_ && !screenshotShell_, reviewSummary_, reviewing ?
            (reviewPracticeMode_ == 1 ? std::span<const EpisodeMetrics>(benchmarkResults_) :
             reviewPracticeMode_ == 2 ? std::span<const EpisodeMetrics>(causalResults_) : std::span<const EpisodeMetrics>(practiceResults_)) :
            std::span<const EpisodeMetrics>{}, reviewPracticeMode_,session_.practicePresetRevision,
        latestPractice_ ? latestPractice_->session : 0,latestMode,
        session_.activity == Activity::Idle && state_.blind.result ? &*state_.blind.result : nullptr,
        calibratedGpu_, ctx_.IsTearingSupported(), state_.osltt.flash.drawCameraGuide};
}

bool InteractiveLab::BuildScoreReview(const core::ScoreDocument& score) {
    const auto points = CompareScoreTracks(score, 1200);
    if (points.empty()) return false;
    practiceSamples_.clear();
    practiceView_ = {};
    size_t hits = 0;
    for (const auto& p : points) {
        practiceSamples_.push_back({static_cast<float>(p.realYaw), static_cast<float>(p.perfectYaw),
            static_cast<float>(p.humanYaw), static_cast<float>(p.error), static_cast<float>(p.intervalMs),
            1000. * Seconds(p.elapsed), static_cast<float>(p.packetAgeMs), 1000. * Seconds(p.presentation), p.contentId, p.onHead});
        hits += p.onHead;
        practiceView_.peakError = std::max(practiceView_.peakError, p.error);
    }
    practiceView_.onHeadPct = 100. * static_cast<double>(hits) / static_cast<double>(points.size());
    reviewingScore_ = true;
    FreezeReview(score.cuts.size());
    return true;
}

void InteractiveLab::FreezeReview(size_t total) {
    reviewReportName_.clear();
    reviewSummary_ = {};
    reviewSummary_.total = total;
    reviewSummary_.originalCuts = reviewingScore_;
    std::vector<float> errors;
    errors.reserve(practiceSamples_.size());
    for (const auto& p : practiceSamples_) errors.push_back(p.error);
    if (errors.empty()) return;
    std::sort(errors.begin(), errors.end());
    reviewSummary_.maxError = errors.back();
    constexpr double levels[] = {.50, .90, .95};
    for (size_t i = 0; i < std::size(levels); ++i) {
        const auto rank = static_cast<size_t>(std::ceil(levels[i] * static_cast<double>(errors.size())));
        reviewSummary_.quantile[i] = errors[rank - 1];
    }
    auto& ecdf = reviewSummary_.ecdf;
    for (size_t i = 0; i < ecdf.size(); ++i) {
        const float x = errors.back() * static_cast<float>(i) / static_cast<float>(ecdf.size() - 1);
        ecdf[i] = static_cast<float>(std::upper_bound(errors.begin(), errors.end(), x) - errors.begin()) /
            static_cast<float>(errors.size());
    }
}

void InteractiveLab::ExportReview(bool includeStudy) {
    if (latestPractice_ && !latestPractice_->error.empty() && WritePracticeResult(*latestPractice_))
        feedback_ = "已保存：" + ReportPathUtf8(latestPractice_->folder);
    if (includeStudy && state_.blind.result) { ExportBlindSession(); feedback_ = state_.blind.status; }
    if (state_.osltt.captureAvailable) { ExportCapture(true); ExportCapture(false); feedback_ = state_.osltt.status; }
    if (practiceSamples_.empty()) return;
    if (reviewReportName_.empty()) {
        const auto tick = std::chrono::system_clock::now().time_since_epoch().count();
        reviewReportName_ = "review-" + std::to_string(tick);
    }
    const auto sessionPath = ResolveReportPath(reportRoot_, reviewReportName_ + "/session.json");
    if (!sessionPath || !EnsureReportDirectory(sessionPath->parent_path(), feedback_)) return;
    const auto framesPath = ResolveReportPath(reportRoot_, reviewReportName_ + "/frames.csv");
    const auto eventsPath = ResolveReportPath(reportRoot_, reviewReportName_ + "/events.csv");
    if (!framesPath || !eventsPath) { feedback_ = "报告路径格式有误，请重新选择目录。"; return; }
    std::ofstream frames(*framesPath, std::ios::binary), events(*eventsPath, std::ios::binary), meta(*sessionPath, std::ios::binary);
    frames.imbue(std::locale::classic());
    events.imbue(std::locale::classic());
    frames << "session_id,content_id,scene_time_ms,presentation_time_ms,real_yaw_deg,perfect_yaw_deg,human_yaw_deg,"
              "error_deg,frame_interval_ms,packet_age_ms,on_head\n";
    events << "session_id,content_id,scene_time_ms,presentation_time_ms,event\n";
    for (size_t i = 0; i < practiceSamples_.size(); ++i) {
        const auto& p = practiceSamples_[i];
        frames << reviewReportName_ << ',' << p.contentId << ',' << p.timeMs << ',' << p.presentationMs << ','
            << p.realYaw << ',' << p.perfectYaw << ',' << p.humanYaw << ',' << p.error << ',';
        if (p.intervalMs > 0) frames << p.intervalMs;
        frames << ',';
        if (p.packetAgeMs >= 0) frames << p.packetAgeMs;
        frames << ',' << (p.onHead ? 1 : 0) << '\n';
        if (i > 0 && i + 1 < practiceSamples_.size()) {
            const auto before = p.perfectYaw - practiceSamples_[i-1].perfectYaw;
            const auto after = practiceSamples_[i+1].perfectYaw - p.perfectYaw;
            if ((before < 0 && after > 0) || (before > 0 && after < 0))
                events << reviewReportName_ << ',' << p.contentId << ',' << p.timeMs << ',' << p.presentationMs << ",turn\n";
        }
    }
    const nlohmann::json record = {{"schema", "vrr.review"}, {"version", 1}, {"session_id", reviewReportName_},
        {"source", reviewingScore_ ? "v2_original_cuts" : "head_track"}, {"clock", reviewingScore_ ? "recorded_qpc" : "active_elapsed"},
        {"display_evidence", "not_measured_for_this_review"}, {"blinded", false}, {"valid_samples", practiceSamples_.size()},
        {"total_samples", reviewSummary_.total}, {"confidence_interval", nullptr}};
    meta << record.dump(2) << '\n';
    frames.close(); events.close(); meta.close();
    feedback_ = frames && events && meta ? "已保存：" + ReportPathUtf8(sessionPath->parent_path()) :
        "保存出错，样本仍在内存中，可点击重试。";
}

void InteractiveLab::PrepareFrame(double timeSec) {
    lastFrameTimeSec_ = timeSec;
    cancelMask_ = false;
    if (const auto* last = ctx_.GetPresentTrace().Latest()) state_.latency.queue.appInterval = last->interval;
    const auto& repeat = ctx_.GetPresentTally(core::FrameKind::Repeat);
    state_.latency.queue.keepAlive = {keepAlive_, repeat.attempts, repeat.successes, repeat.failures, ctx_.GetRepeatSkipped()};
    requestFlash_ = false;
    if (!motion_.ActivePreset()) RecordFrameInterval();
    else wave_.lastQpc = 0;
    if (!interactive_) {
        if (grayField_) { console_.SkipFrame(); return; }
        // Formal fixtures were positioned in SelectScreenshot and their clock is held here.
        if (!motion_.ActivePreset()) motion_.Advance(state_, timeSec);
        if (motion_.ActivePreset()) {
            scene_.SetTargetFaction(motion_.BlindTargetFaction());
            scene_.SetProjection(motion_.LastBlindMeta().cs2FovDeg, motion_.BlindAspectPreset());
        }
        UpdateBoundScene();
        if (screenshotPracticeHud_) console_.Build(state_, ui::ConsoleUiMode::PracticeHudOnly, MakeWorkbenchView());
        else if (motion_.ActivePreset()) {
            auto& blind = state_.blind;
            console_.BuildBlind(motion_.BlindSubject(), blind.protocol, blind.choice, blind.ratingA, blind.ratingB);
        }
        else if (visible_) {
            if (console_.ActiveTab() == ui::ConsoleTab::Latency) state_.latency.telemetry = backend_.PollTelemetry();
            console_.Build(state_, ui::ConsoleUiMode::Normal, MakeWorkbenchView());
        } else console_.SkipFrame();
        return;
    }
    bool blocked = RouteInput(timeSec);
    if (grayField_) {
        if (GetForegroundWindow() != window_.GetHwnd()) Dispatch(FocusLost{}, timeSec);
        console_.SkipFrame();
        return;
    }
    CollectCapture();
    CollectPractice(timeSec);
    if (window_.ShouldQuit()) { console_.SkipFrame(); return; }
    const bool foreground = GetForegroundWindow() == window_.GetHwnd();
    if (!foreground && (session_.activity == Activity::Formal || session_.activity == Activity::Benchmark ||
                        session_.activity == Activity::Recording || (session_.activity == Activity::Practice && !session_.paused))) {
        Dispatch(FocusLost{}, timeSec);
        blocked = true;
    }
    // If the previous frame never called ObservePracticeFrame, finish without inventing a submit.
    FinishPracticeIfReady();
    // Score CoverPeek packets while the previous play phase is still live. The batch
    // can contain a valid click just before the cut that ends the segment.
    const bool readCoverPeek = raw_ && !blocked && foreground && !session_.paused && !practice_ && motion_.PlaysBlindCoverPeek();
    if (readCoverPeek) motion_.ReadPackets(state_, packets_, raw_->Frequency(), true);
    if (!session_.paused) motion_.Advance(state_, timeSec, packets_.cut);
    bool controlled = foreground && !session_.paused &&
        ((!visible_ && session_.activity != Activity::Formal && session_.activity != Activity::Playback) ||
            motion_.AllowsBlindHeadTrackInput());
    if (raw_ && !blocked && controlled && !practice_ && !readCoverPeek) {
        motion_.ReadPackets(state_, packets_, raw_->Frequency(), controlled);
        if (packets_.active && session_.activity == Activity::Idle && session_.page == Page::Measurement)
            requestFlash_ |= SummarizePackets(packets_).leftButtonClicked;
    }
    switch (session_.activity) {
    case Activity::Formal:
        if (motion_.ActivePreset()) Dispatch(ObservePhase{session_.sessionId, motion_.BlindSubject()}, timeSec);
        else Dispatch(SessionFinished{session_.sessionId, state_.blind.result.has_value()}, timeSec);
        break;
    case Activity::Playback:
        if (!motion_.IsScorePlaying() && !motion_.IsFlickActive()) Dispatch(SessionFinished{session_.sessionId}, timeSec);
        break;
    case Activity::Recording:
        if (!state_.score.recording) {
            Dispatch(DraftChanged{state_.score.draftDirty}, timeSec);
            Dispatch(SessionFinished{session_.sessionId, state_.score.draftDirty}, timeSec);
            session_.page = Page::Score;
        }
        break;
    case Activity::Practice: case Activity::Benchmark: if (!blocked) UpdatePractice(timeSec); break;
    default: break;
    }
    if (timeSec >= nextTelemetrySec_ && session_.activity == Activity::Idle &&
        (session_.page == Page::Latency || session_.page == Page::Wave)) {
        state_.latency.telemetry = backend_.PollTelemetry();
        nextTelemetrySec_ = timeSec + .5;
    }
    ui::ConsoleActions actions;
    const bool formal = session_.activity == Activity::Formal;
    if (formal && motion_.ActivePreset()) {
        auto& blind = state_.blind;
        actions = console_.BuildBlind(MakeSubjectView(session_), blind.protocol, blind.choice, blind.ratingA, blind.ratingB);
    } else if (!session_.paused && (session_.activity == Activity::Practice || session_.activity == Activity::Benchmark)) {
        actions = console_.Build(state_, ui::ConsoleUiMode::PracticeHudOnly, MakeWorkbenchView());
    } else if (visible_ && !motion_.SuppressesConsole()) {
        actions = console_.Build(state_, ui::ConsoleUiMode::Normal, MakeWorkbenchView());
    } else console_.SkipFrame();
    auto commands = console_.TakeCommands();
    if (!blocked && foreground) {
        if (actions.abortBlind || actions.stopScore || actions.stopFlick || (actions.recordScore && state_.score.recording))
            commands.emplace_back(CancelSession{});
        if (actions.voteBlind) commands.emplace_back(CastVote{state_.blind.choice, state_.blind.ratingA, state_.blind.ratingB});
        if (actions.startBlind) commands.emplace_back(StartSession{Activity::Formal});
        if (actions.recordScore && !state_.score.recording) commands.emplace_back(StartSession{Activity::Recording});
        if (actions.triggerFlick || actions.playScore)
            commands.emplace_back(StartSession{Activity::Playback, actions.triggerFlick});
        if (actions.capture) commands.emplace_back(StartSession{Activity::Capture});
        std::stable_sort(commands.begin(), commands.end(), [](const auto& a, const auto& b) {
            return CommandPriority(a) < CommandPriority(b);
        });
        const auto frameSession = session_.sessionId;
        const bool editable = session_.activity == Activity::Idle && !session_.fileOpen && !session_.discardPrompt &&
            session_.subject.phase != PublicPhase::Invalid && !formal;
        bool safetyBoundary = false;
        for (const auto& command : commands) {
            if (window_.ShouldQuit() || GetForegroundWindow() != window_.GetHwnd()) break;
            const bool safety = CommandPriority(command) == Priority::Safety;
            if (safetyBoundary && !safety) continue;
            const auto priorActivity = session_.activity;
            const bool priorPrompt = session_.discardPrompt;
            Dispatch(command, timeSec);
            // Do not restart or apply stale widget edits in the frame that just stopped or closed a task.
            safetyBoundary |= safety && (session_.activity != priorActivity || session_.discardPrompt != priorPrompt);
        }
        if (editable && !safetyBoundary && !window_.ShouldQuit() && session_.sessionId == frameSession &&
            session_.activity == Activity::Idle && !session_.fileOpen && !session_.discardPrompt &&
            GetForegroundWindow() == window_.GetHwnd()) ApplyActions(actions, timeSec);
    }
    // A start/vote/stop may have changed phase after ImGui built its frame. Do not
    // render a stale setup panel or ballot over the first mask of a formal trial.
    if (formal != (session_.activity == Activity::Formal) || (formal && actions.voteBlind) || grayField_) console_.SkipFrame();
    const bool activeForeground = !window_.ShouldQuit() && GetForegroundWindow() == window_.GetHwnd();
    controlled = activeForeground && !session_.paused && !session_.fileOpen &&
        ((!visible_ && session_.activity != Activity::Formal && session_.activity != Activity::Playback) ||
            motion_.AllowsBlindHeadTrackInput());
    if (raw_) raw_->SetSession(controlled && (!practice_ || (!practice_->finishing && practice_->automatic.nodes.empty())));
    window_.SetClientCursorHidden(activeForeground && !session_.paused &&
        (motion_.SuppressesConsole() || (!visible_ && !motion_.AwaitsVote())));
    UpdateStimulus(timeSec);
}

void InteractiveLab::RenderConsole() { console_.Render(ctx_); }

bool InteractiveLab::IsBlack() const { return motion_.MasksScene() || (interactive_ && session_.subject.phase == PublicPhase::Invalid); }

bool InteractiveLab::AllowsOpticalOverlay() const {
    // Cover screenshot fixtures must expose an uncontaminated wall-center ROI.
    if (fixtureSample_ && fixtureSample_->wall) return false;
    if (session_.subject.phase == PublicPhase::Invalid) return false;
    return motion_.ShowsBlindCrosshair() || session_.activity == Activity::Practice || session_.activity == Activity::Benchmark ||
           (motion_.ActivePreset() == nullptr && (!motion_.SuppressesConsole() || motion_.IsFlickActive()));
}

bool InteractiveLab::AllowsFlashTrigger() const {
    return session_.activity == Activity::Idle && motion_.ActivePreset() == nullptr && AllowsOpticalOverlay() &&
           !motion_.IsFlickActive() && !motion_.IsHumanLockActive() && !screenshotCrosshairOnly_;
}

double InteractiveLab::SceneTime(double normalTimeSec) const {
    if (practice_) return Seconds(practice_->elapsed);
    return motion_.SceneTime(normalTimeSec);
}

render::SceneCameraInput InteractiveLab::Camera(double normalTimeSec, std::optional<core::LockedTarget>* locked,
                                                std::optional<DemoLockProbe>* probe) const {
    if (fixtureSample_) return {};
    if (practice_) return {practice_->pose.yaw,practice_->pose.pitch,0,0,practice_->plan.eye.y};
    const auto c = motion_.Camera(normalTimeSec, locked, probe);
    return {c.yawDeg, c.pitchDeg, c.moveOffsetX, c.moveOffsetZ, c.eyeY};
}

render::SceneCameraInput InteractiveLab::Camera() const {
    const auto c = motion_.Camera();
    return {c.yawDeg, c.pitchDeg, c.moveOffsetX, c.moveOffsetZ, c.eyeY};
}

void InteractiveLab::Pace() {
    if (pendingDialog_) {
        const auto [mode, timeSec] = *pendingDialog_;
        pendingDialog_.reset();
        BrowseFile(mode, timeSec);
        pacer_.Reset();
        return;
    }
    if (nextIntervalMs_ <= 0.0 || (interactive_ && !window_.KeyMessages().empty())) return;
    if (interactive_ && keepAlive_ != core::KeepAlive::Off && !load_.IsEnabled() &&
        backend_.GetMode() == latency::LowLatencyMode::Off &&
        session_.activity != Activity::Formal && GetForegroundWindow() == window_.GetHwnd() &&
        ctx_.GetSyncMode() == SyncMode::Fixed_VSyncOff_Tearing && !IsBlack() && !IsCancellationMask()) {
        ctx_.PaceRepeats(pacer_, nextIntervalMs_, keepAlive_);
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
    overlay_.SetCrosshairHighlight(false);
    const auto* preset = motion_.ActivePreset();
    overlay_.SetCameraGuideSuppressed(preset != nullptr);
    scene_.SetTargetFaction(preset ? motion_.BlindTargetFaction() : state_.projection.targetFaction);
    if (preset) {
        scene_.SetProjection(motion_.LastBlindMeta().cs2FovDeg, motion_.BlindAspectPreset());
    } else {
        scene_.SetProjection(state_.projection.cs2FovDeg, state_.projection.aspect);
    }
    const auto epoch = motion_.StimulusEpoch();
    const bool black = IsBlack();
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
                state_.latency.status = "切换低延迟模式出错：" + backend_.PollTelemetry().statusMessage;
            }
        }
        scene_.SetLightingPreset(state_.osltt.lighting);
        overlay_.Configure(state_.osltt.flash);
    }

    UpdateBoundScene();
    const double refreshMs = FpsToMs(ctx_.GetAdapterInfo().refreshHz);
    const bool rawReplay = !preset && state_.wave.rawReplay;
    const bool compareFps = preset && motion_.BlindComparisonKind() == BlindComparisonKind::FrameRate;
    if (preset) {
        if (const auto staged = motion_.MaskedStimulus(); staged && staged->serial != preparedStimulusSerial_) {
            auto& mod = compareFps && !staged->test ? wave_.blindRefModulator : wave_.blindModulator;
            if (preset->allowHitch && !compareFps)
                mod.SetHitches(StudyHitchEvents(motion_.BlindHitchArmSeed(), motion_.BlindStimulusDuration(), motion_.BlindHitchSeed()));
            else mod.Reset();
            preparedStimulusSerial_ = staged->serial;
        }
    }
    // Neutral timing and no GPU workload during the equal mask/countdown. No
    // swap-chain/SDK setting is changed when choosing the staged Present flags.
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
        stimulusEpoch_ = epoch;
        interval = mod.NextTargetFrametimeMs(pose.yawDeg, pose.pitchDeg, motion_.BlindStimulusTime());
        motion_.NoteBlindInjection(mod.GetLastHitchMs());
        if (mod.GetLastHitchMs() > 0) pacer_.Reset(); // rebase instead of shortening the next interval to catch up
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
    captureThread_ = std::jthread([done = std::move(done), root = reportRoot_, id = session_.sessionId](std::stop_token stop) mutable {
        done.set_value(Capture(stop, root, id));
    });
}

InteractiveLab::CaptureResult InteractiveLab::Capture(std::stop_token stop, const std::filesystem::path& dir, uint64_t sessionId) {
    CaptureResult report;
    report.sessionId = sessionId;
    if (!EnsureReportDirectory(dir, report.error)) return report;
    const auto path = ResolveReportPath(dir, "presentmon-" + std::to_string(GetCurrentProcessId()) +
        "-" + std::to_string(sessionId) + ".csv");
    if (!path) { report.error = "采集报告路径格式有误，请重新选择目录。"; return report; }
    report.csv = *path;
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
        report.error = "5 秒采集超时，请重试。";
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
    if (captureThread_.joinable()) captureThread_.join();
    if (session_.activity != Activity::Capture || session_.sessionId != result.sessionId) {
        std::error_code ec;
        if (!result.csv.empty()) std::filesystem::remove(result.csv, ec);
        return;
    }
    Dispatch(SessionFinished{result.sessionId, result.error.empty()}, 0.0);
    auto& tab = state_.osltt;
    tab.captureRunning = false;
    if (!result.error.empty()) {
        tab.status = "采集出错，请检查 PresentMon 2.4.1 与管理员权限。\n" + result.error;
        return;
    }
    tab.independentFlipRatio = result.flip;
    tab.displayStdDevMs = result.displayStdDev;
    tab.animationErrorMs = result.animationError;
    tab.untilDisplayedMs = result.displayLatency;
    tab.captureAvailable = true;
    tab.status = "采集完成，原始数据：" + ReportPathUtf8(result.csv) + "。";
}

void InteractiveLab::ExportBlindSession() {
    auto& tab = state_.blind;
    if (session_.activity != Activity::Idle || !tab.result) return;
    const auto log = motion_.LockedBlindLog();
    if (!log.locked) return;
    const auto csv = ResolveReportPath(reportRoot_, "study-" + log.session + ".csv");
    const auto json = ResolveReportPath(reportRoot_, "study-" + log.session + ".json");
    if (!csv || !json || !EnsureReportDirectory(csv->parent_path(), tab.status)) return;
    const auto result = ExportStudy(Finalize(log), {NativeReportPath(*csv), NativeReportPath(*json)});
    tab.status = result.ok ? "CSV / JSON 已导出并校验：" + ReportPathUtf8(*json) : "导出盲测报告出错：" + result.error;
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
    tab.status = out ? std::string("汇总已导出至 ") + PathUtf8(*path) : "写出汇总文件出错，请检查目录权限。";
}

} // namespace vrr::app
