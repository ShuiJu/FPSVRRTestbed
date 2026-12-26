#pragma once
#include "vrr/app/MotionState.hpp"
#include "vrr/ui/ConsoleView.hpp"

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
enum class ConsoleUiMode { Normal, VoteOnly, BlindHudOnly, PracticeHudOnly };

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
    QueueEvidenceView queue;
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

using app::ScoreTabState;
using app::BlindTabState;
using app::DisplayProjectionState;
using app::FlickDemoState;
using app::TargetLockState;

struct ConsoleState : app::MotionState {
    UiCameraMode uiCameraMode = UiCameraMode::FreeAim;
    WaveformTabState wave;
    LatencyTabState latency;
    OsLttTabState osltt;
    std::optional<double> targetSpeedDraft;
    std::optional<DisplayProjectionState> boundProjection; // presentation override, not an editable setting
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
    ConsoleActions Build(ConsoleState& state, ConsoleUiMode mode, const WorkbenchView& view);
    ConsoleActions BuildBlind(const app::SubjectView&, core::BlindProtocol, int& choice, int& ratingA, int& ratingB);
    app::InputContext InputStatus() const;
    void DismissInput(bool popup);
    void ClearInput();
    std::vector<app::LabCommand> TakeCommands();
    bool WantsMouse() const;
    bool WantsKeyboard() const;
    ConsoleTab ActiveTab() const;
    void SelectTab(ConsoleTab tab);
    // Discard any previous draw data / capture when a frame is hidden.
    void SkipFrame();

private:
    struct BlindInput { core::BlindProtocol protocol; int& choice; int& ratingA; int& ratingB; };
    ConsoleActions BuildImpl(ConsoleState*, ConsoleUiMode, const WorkbenchView&, BlindInput*);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace vrr::ui
