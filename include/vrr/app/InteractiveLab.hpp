#pragma once

#include "vrr/app/MotionExperiment.hpp"
#include "vrr/app/Win32Window.hpp"
#include "vrr/core/LoadModulator.hpp"
#include "vrr/render/SyntheticGpuLoad.hpp"

#include <future>
#include <thread>
#include <vector>

namespace vrr::app {

class InteractiveLab {
public:
    InteractiveLab(render::Dx12Context& ctx, Win32Window& window, render::ShootingRangeScene& scene,
                   render::OslttFlashOverlay& overlay, render::SyntheticGpuLoad& load,
                   latency::ILowLatencyBackend& backend, std::filesystem::path reportRoot);
    ~InteractiveLab();

    bool Initialize(std::string* outError);
    void StartInteraction(bool gpuCalibrationReady, double initialGpuMs);
    void ConfigureInitialFluctuation(core::FluctuationMode mode, double targetAvgFps);
    void SetConsoleVisible(bool visible);
    void ConfigureInitialProjection(double cs2FovDeg, core::AspectRatioPreset aspect);
    void ConfigureInitialTargetFaction(core::TargetFaction faction);
    void ConfigureInitialTargetLock(std::optional<core::MovingTargetId> target, double speedScale,
                                    bool human = false, std::optional<uint64_t> seed = std::nullopt);
    void ConfigureInitialFlick(std::optional<core::MovingTargetId> target, double durationSec, double accelWeight,
                               double decelWeight);
    struct ScreenshotSetup {
        std::optional<ui::ConsoleTab> tab;
        std::optional<core::SyncMode> syncMode;
        std::optional<ui::UiCameraMode> uiCameraMode;
        std::optional<core::FluctuationMode> fluctuationMode;
        std::optional<double> targetAvgFps;
        bool playback = false;
        std::optional<core::MovingTargetId> lockTarget;
        double targetSpeedScale = 1.0;
        double cs2FovDeg = core::kCs2DefaultFovDeg;
        core::AspectRatioPreset aspect = core::AspectRatioPreset::Ratio16_9;
        std::optional<core::MovingTargetId> landedFlickTarget;
        core::TargetFaction targetFaction = core::TargetFaction::CT;
        bool crosshairOnly = false;
        std::optional<core::BlindComparisonKind> blindComparisonKind;
        std::optional<core::BlindCameraMode> blindCameraMode;
        bool blindCountdownPreview = false;
        bool blindHeadTrackPreview = false;
        bool humanLock = false;
        int scoreFixture = 0;
    };
    void SelectScreenshot(const ScreenshotSetup& setup);
    bool LoadBuiltinSample(size_t index);
    void Pace();
    void SampleInput();
    void PrepareFrame(double timeSec);
    void RenderConsole();
    bool IsBlack() const;
    bool AllowsOpticalOverlay() const;
    bool AllowsFlashTrigger() const;
    bool ShowsIdleFlashPatch() const {
        return AllowsFlashTrigger() && !motion_.IsTargetLockActive() &&
               (!visible_ || console_.ActiveTab() == ui::ConsoleTab::Scene);
    }
    bool WantsFlash() const { return requestFlash_; }
    bool IsMouseClaimed() const { return console_.WantsMouse(); }
    bool IsKeyboardClaimed() const { return console_.WantsKeyboard(); }
    double SceneTime(double normalTimeSec) const;
    render::SceneCameraInput Camera(double normalTimeSec, std::optional<core::LockedTarget>* locked = nullptr,
                                    std::optional<DemoLockProbe>* probe = nullptr) const;
    render::SceneCameraInput Camera() const;

private:
    struct CaptureResult {
        std::optional<double> flip;
        std::optional<double> displayStdDev;
        std::optional<double> animationError;
        std::optional<double> displayLatency;
        std::string error;
    };
    struct Waveform {
        std::vector<double> source;
        std::vector<double> profile;
        std::array<float, 240> live{};
        size_t liveCount = 0;
        size_t liveOffset = 0;
        int64_t lastQpc = 0;
        size_t profileIndex = 0;
        core::LoadModulator blindModulator;
        core::LoadModulator blindRefModulator;
        double hitchMs = 0.0;
        int hitchFrames = 0;
    };

    bool UpdateProfile(bool rawReplay, std::optional<std::vector<double>> replacement = std::nullopt,
                       std::string sourceLabel = {});
    void RefreshProfile();
    bool ImportWaveform(const std::string& path, std::string sourceLabel, bool rawReplay);
    bool ConfigureBlindWaveform(const core::ExperimentPreset& preset);
    static bool BuildModulatorForFluctuation(double targetFps, core::FluctuationMode mode,
                                             core::LoadModulator& outModulator);
    bool ApplyFluctuationMode(core::FluctuationMode mode, double targetAvgFps);
    void ClampToDisplayCeiling();
    void ApplyActions(ui::ConsoleActions actions, double timeSec);
    void UpdateStimulus(double timeSec);
    void RecordFrameInterval();
    void StartCapture();
    void CollectCapture();
    void ExportCapture(bool json);
    void ExportBlindSession(bool json);
    static CaptureResult Capture(std::stop_token stop, const std::filesystem::path& reportRoot);
    void UpdateBoundScene();

    render::Dx12Context& ctx_;
    Win32Window& window_;
    render::ShootingRangeScene& scene_;
    render::OslttFlashOverlay& overlay_;
    render::SyntheticGpuLoad& load_;
    latency::ILowLatencyBackend& backend_;
    ui::DebugConsoleUI console_;
    ui::ConsoleState state_;
    MotionExperiment motion_;
    std::filesystem::path reportRoot_;
    std::optional<RawInputSource> raw_;
    core::PacketBatch packets_;
    std::string lastScorePath_;
    core::FramePacer pacer_;
    Waveform wave_;
    std::future<CaptureResult> captureResult_;
    std::jthread captureThread_;
    double nextIntervalMs_ = 0.0;
    double refreshRemainder_ = 0.0;
    double nextTelemetrySec_ = 0.0;
    uint64_t stimulusEpoch_ = 0;
    bool interactive_ = false;
    bool visible_ = true;
    bool calibratedGpu_ = false;
    bool requestFlash_ = false;
    bool screenshotCrosshairOnly_ = false;
};

} // namespace vrr::app
