#pragma once
#include "vrr/core/InputTimeline.hpp"

#include "vrr/core/BlindTestController.hpp"
#include "vrr/core/FluctuationModel.hpp"
#include "vrr/core/FramePacer.hpp"
#include "vrr/core/FrametimeStats.hpp"
#include "vrr/core/InputScore.hpp"
#include "vrr/core/QuantileWarper.hpp"
#include "vrr/core/TelemetryAnalyzer.hpp"
#include "vrr/core/TargetTracking.hpp"
#include "vrr/latency/ILowLatencyBackend.hpp"
#include "vrr/render/OslttFlashOverlay.hpp"
#include "vrr/render/ShootingRangeScene.hpp"

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>

namespace vrr::ui {

enum class ConsoleTab { Waveform, Latency, Scene, Score, Blind };
enum class ConsoleUiMode { Normal, VoteOnly, BlindHudOnly };

enum class UiCameraMode { FreeAim, TargetLock, SingleFlick, ScorePlayback };

struct WaveformTabState {
    core::FluctuationMode fluctuationMode = core::FluctuationMode::Async;
    bool showPreviewPlot = false;
    core::WarpOptions options;
    core::FrametimeSummary stats;
    core::RefreshEnvelopeResult envelope;
    std::span<const double> profile;
    std::span<const float> liveMs;
    int liveOffset = 0;
    int previewOffset = 0;
    std::array<char, 1024> importPath{};
    bool rawReplay = false;
    std::string sourceLabel;
    size_t sourceFrames = 0;
    std::optional<double> psdR;
    std::string status;
    bool gpuBound = false;
    double gpuTargetMs = 4.0;
    bool yawSector = false;
    double fpsDropRatio = 0.45;
};

struct LatencyTabState {
    core::SyncMode sync = core::SyncMode::VRR_VSyncOn;
    latency::LowLatencyMode mode = latency::LowLatencyMode::Off;
    latency::LatencyTelemetrySnapshot telemetry;
    latency::ReflexAutoCapEstimate cap;
    core::PacingMode pacing = core::PacingMode::PhaseLocked;
    double wakeMarginMs = 0.0;
    std::string status;
};

struct OsLttTabState {
    render::LightingPreset lighting = render::LightingPreset::BrightNeutral;
    render::FlashOverlayConfig flash;
    int viewportHeight = 1080;
    bool captureRunning = false;
    std::optional<double> independentFlipRatio;
    std::optional<double> displayStdDevMs;
    std::optional<double> animationErrorMs;
    std::optional<double> untilDisplayedMs;
    std::string status;
    bool captureAvailable = false;
};

struct ScoreTabState {
    int builtin = 0;
    core::PlaybackMode mode = core::PlaybackMode::SmoothSpline;
    int downsampleHz = 0;
    bool freeAim = false;
    bool recording = false;
    int dpi = 1600;
    double sensitivity = 1.0;
    std::array<char, 1024> path = {"aim.vrrscore"};
    std::string resolvedPath, legacyPath, packetStatus, scoreKind;
    bool overwrite = false, bound = false, originalCuts = false, canPlay = true;
    int fixture = 0;
    double configuredHz = 0;
    core::RateEstimate rate;
    std::string status;
};

struct BlindHudState {
    bool active = false;
    bool isCountdown = false;
    bool isHeadTrack = false;
    int segmentIndex = -1;
    double remainingSec = 0.0;
    double trackScore = 0.0;
    double trackOnHeadPct = 0.0;
    double trackRmsErrDeg = 0.0;
    bool onHead = false;
    bool lastTrialHasTracking = false;
    double lastScoreA = 0.0;
    double lastScoreB = 0.0;
    double lastScoreX = 0.0;
    double lastOnHeadPctA = 0.0;
    double lastOnHeadPctB = 0.0;
    double lastOnHeadPctX = 0.0;
    bool lastHasX = false;
};

struct BlindTabState {
    core::BlindProtocol protocol = core::BlindProtocol::TwoAFC;
    int totalRounds = 24;
    int preset = 0;
    core::BlindPhase phase = core::BlindPhase::Idle;
    int completedRounds = 0;
    int choice = -1;
    int ratingA = 0;
    int ratingB = 0;
    std::optional<core::BlindAnalysisSummary> result;
    std::optional<core::LinearRegressionResult> regression;
    std::string status;
    bool useImportedWaveform = false;
    std::string importedSourceName;
    double importedAvgFps = 0.0;
    bool importedRawReplay = false;
    core::BlindCameraMode cameraMode = core::BlindCameraMode::ScoreSweep;
    core::BlindComparisonKind comparisonKind = core::BlindComparisonKind::SyncMode;
    double fpsTest = 360.0;
    double fpsRef = 240.0;
    core::SyncMode fpsSharedSync = core::SyncMode::VRR_VSyncOn;
    core::FluctuationMode fpsFluctuationMode = core::FluctuationMode::Async;
    std::string testConditionLabel;
    std::string referenceConditionLabel;
    BlindHudState hud;
};

struct DisplayProjectionState {
    double cs2FovDeg = core::kCs2DefaultFovDeg;
    core::AspectRatioPreset aspect = core::AspectRatioPreset::Ratio16_9;
    core::TargetFaction targetFaction = core::TargetFaction::CT;
    int viewportWidth = 1920;
    int viewportHeight = 1080;
};

struct FlickDemoState {
    core::MovingTargetId target = core::MovingTargetId::Near5m;
    double durationSec = 0.50;
    double accelWeight = 3.0;
    double decelWeight = 1.0;
    bool loop = false;
    bool running = false;
    std::string status;
};

struct TargetLockState {
    bool enabled = false;
    core::MovingTargetId target = core::MovingTargetId::Near5m;
    double speedScale = 1.0;
    std::optional<double> speedDraft; // UI-only; playback consumes the committed speedScale.
    double liveTargetX = 0.0;
    double liveYawDeg = 0.0;
    double livePitchDeg = 0.0;
    bool human = false;
    std::optional<uint64_t> motionSeed;
    std::string status;
};

struct ConsoleState {
    UiCameraMode uiCameraMode = UiCameraMode::FreeAim;
    WaveformTabState wave;
    LatencyTabState latency;
    OsLttTabState osltt;
    ScoreTabState score;
    BlindTabState blind;
    TargetLockState targetLock;
    DisplayProjectionState projection;
    std::optional<DisplayProjectionState> boundProjection; // presentation override, not an editable setting
    FlickDemoState flick;
};

struct ConsoleActions {
    bool profileChanged = false;
    bool importCapture = false;
    int loadBuiltinSample = -1;
    bool replayModeChanged = false;
    std::optional<core::FluctuationMode> applyFluctuationMode;
    bool clampToCeiling = false;
    bool generateAr = false;
    double hitchMs = 0.0;
    int hitchFrames = 1;
    bool flash = false;
    bool capture = false;
    bool exportCsv = false;
    bool exportJson = false;
    bool exportBlindCsv = false;
    bool exportBlindJson = false;
    bool selectScore = false;
    bool playScore = false;
    bool stopScore = false;
    bool recordScore = false;
    bool saveScore = false;
    bool loadScore = false;
    bool browseScore = false;
    bool importLegacyScore = false;
    bool bindLegacy = false;
    bool startBlind = false;
    bool voteBlind = false;
    bool abortBlind = false;
    bool triggerFlick = false;
    bool stopFlick = false;
};

class DebugConsoleUI {
public:
    DebugConsoleUI();
    ~DebugConsoleUI();
    DebugConsoleUI(const DebugConsoleUI&) = delete;
    DebugConsoleUI& operator=(const DebugConsoleUI&) = delete;

    bool Initialize(render::Dx12Context& ctx, HWND hwnd, std::string* outError);
    LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    // Build before simulation to apply actions; submit the draw data after the scene resolve.
    ConsoleActions Build(ConsoleState& state, ConsoleUiMode mode);
    ConsoleActions Build(ConsoleState& state, bool voteOnly);
    void Render(render::Dx12Context& ctx);
    bool WantsMouse() const;
    bool WantsKeyboard() const;
    ConsoleTab ActiveTab() const;
    void SelectTab(ConsoleTab tab);
    // Discard any previous draw data / capture when a frame is hidden.
    void SkipFrame();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace vrr::ui
