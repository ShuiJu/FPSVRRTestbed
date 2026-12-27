#pragma once
#include "vrr/core/FrameTrace.hpp"

#include "vrr/app/MotionExperiment.hpp"
#include "vrr/app/SessionController.hpp"
#include "vrr/ui/DebugConsoleUI.hpp"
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
    void ConfigureInitialCameraGuide(bool enabled);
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
        std::optional<Page> workbenchPage;
        bool cancelPreview = false;
        QueueEvidenceFixture queueFixture = QueueEvidenceFixture::None;
        int practiceFixture = 0;
        int studyFixture = 0; // 1 mask/countdown, 2 ballot, 3 locked review
        int grayStep = 0;
        bool cameraGuide = false;
    };
    void SelectScreenshot(const ScreenshotSetup& setup);
    bool LoadBuiltinSample(size_t index);
    void Pace();
    void SetKeepAlive(core::KeepAlive mode) { keepAlive_ = mode; }
    int64_t SampleInput(uint64_t& lastSeq);
    bool IsCancellationMask() const { return cancelMask_; }
    void PrepareFrame(double timeSec);
    std::optional<core::SceneSample> PracticeSample() const;
    void ObservePracticeFrame(const core::FrameTrace&);
    void RenderConsole();
    bool IsBlack() const;
    std::optional<double> GrayField() const { return grayField_; }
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
        uint64_t sessionId = 0;
        std::filesystem::path csv;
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
    void Dispatch(const LabCommand&, double timeSec);
    bool RouteInput(double timeSec);
    void StopActivity(Activity, double timeSec, bool focusLost);
    void RestoreActivity(double timeSec);
    void BrowseFile(FileMode, double timeSec);
    void ExportReview(bool includeStudy = true);
    bool BuildScoreReview(const core::ScoreDocument&);
    void FreezeReview(size_t total);
    void UpdatePractice(double timeSec);
    void ArmPractice();
    void CollectPractice(double timeSec);
    void FinishPracticeIfReady();
    struct PracticeCapture {
        core::PracticePlan plan;
        core::ScoreDocument score;
        core::CausalCurve automatic;
        core::InputPose initial, pose;
        std::vector<core::PracticeFrame> frames;
        std::optional<int64_t> origin;
        size_t lastObservedCut = 0;
        std::optional<core::TimeNs> flashAt, lastFire;
        core::TimeNs elapsed = 0, hudAt = 0;
        uint64_t generation = 0, session = 0, lastSeq = core::kEmptySequence, dropped = 0;
        bool showFeedback = false, finishing = false, benchmark = false, killed = false;
    };
    struct PracticeResult {
        uint64_t session;
        bool benchmark;
        core::EpisodeMetrics metric;
        core::ScoreDocument score;
        std::filesystem::path folder;
        std::string error;
        std::vector<core::PracticeFrame> frames;
        std::vector<core::PracticeEvent> events;
        std::optional<core::TimeNs> lowSpeed;
    };
    static PracticeResult ScorePractice(PracticeCapture, const std::filesystem::path&);
    static bool WritePracticeResult(PracticeResult&);
    ui::WorkbenchView MakeWorkbenchView() const;
    LabConfig ReadConfig() const;
    void UpdateStimulus(double timeSec);
    void RecordFrameInterval();
    void StartCapture();
    void CollectCapture();
    void ExportCapture(bool json);
    void ExportBlindSession();
    static CaptureResult Capture(std::stop_token stop, const std::filesystem::path& reportRoot, uint64_t sessionId);
    void UpdateBoundScene();

    render::Dx12Context& ctx_;
    Win32Window& window_;
    render::ShootingRangeScene& scene_;
    render::OslttFlashOverlay& overlay_;
    render::SyntheticGpuLoad& load_;
    latency::ILowLatencyBackend& backend_;
    ui::DebugConsoleUI console_;
    ui::ConsoleState state_;
    SessionState session_;
    RoutingState routing_;
    struct ActivityBackup {
        TargetLockState lock;
        ui::UiCameraMode camera;
        bool freeAim;
    };
    std::optional<ActivityBackup> activityBackup_;
    struct CadenceBackup {
        core::WarpOptions options;
        core::FluctuationMode fluctuation;
        std::vector<double> source;
        std::string sourceLabel;
        bool rawReplay, yawSector, useImportedWaveform;
        int hitchFrames;
    };
    struct PresetBackup {
        TargetLockState lock;
        ui::UiCameraMode camera;
        core::SyncMode sync;
        render::LightingPreset lighting;
        bool gpu;
        std::optional<CadenceBackup> cadence;
    };
    std::optional<PresetBackup> presetBackup_;
    std::string feedback_, presetDiff_, reportPath_;
    std::optional<PracticeCapture> practice_;
    std::future<PracticeResult> practiceJob_;
    std::optional<PracticeResult> latestPractice_;
    std::vector<core::EpisodeMetrics> practiceResults_, causalResults_, benchmarkResults_;
    std::optional<core::SceneSample> fixtureSample_, finalPracticeSample_;
    ui::PracticeView practiceView_;
    ui::ReviewSummary reviewSummary_;
    std::string reviewReportName_;
    std::vector<ui::PlotPoint> practiceSamples_;
    bool reviewingScore_ = false;
    bool hitFeedback_ = true, screenshotPracticeHud_ = false;
    int reviewPracticeMode_ = 0;
    double lastFrameTimeSec_ = 0;
    bool screenshotShell_ = false;
    std::optional<double> grayField_;
    MotionExperiment motion_;
    std::filesystem::path reportRoot_;
    std::optional<RawInputSource> raw_;
    core::PacketBatch packets_;
    uint64_t inputGeneration_ = 0, lastInputSeq_ = UINT64_MAX;
    std::optional<std::pair<FileMode, double>> pendingDialog_;
    bool cancelMask_ = false;
    std::string lastScorePath_;
    core::FramePacer pacer_;
    core::KeepAlive keepAlive_ = core::KeepAlive::Off;
    Waveform wave_;
    std::future<CaptureResult> captureResult_;
    std::jthread captureThread_;
    double nextIntervalMs_ = 0.0;
    double refreshRemainder_ = 0.0;
    double nextTelemetrySec_ = 0.0;
    uint64_t stimulusEpoch_ = 0, preparedStimulusSerial_ = 0;
    bool interactive_ = false;
    bool initialFlick_ = false;
    bool visible_ = true;
    bool calibratedGpu_ = false;
    bool requestFlash_ = false;
    bool screenshotCrosshairOnly_ = false;
};

} // namespace vrr::app
