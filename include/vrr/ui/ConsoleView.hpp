#pragma once
#include "vrr/core/PracticeMetrics.hpp"
#include "vrr/core/BlindTestController.hpp"

#include "vrr/app/InputRouter.hpp"
#include "vrr/core/QueuePolicy.hpp"

#include <array>
#include <span>
#include <string_view>
#include <vector>

namespace vrr::ui {

struct QueueEvidenceView {
    core::QueuePolicy policy;
    uint32_t maxLatencyReadback = 0;
    std::optional<uint32_t> appInterval;
    app::QueueEvidenceFixture fixture = app::QueueEvidenceFixture::None;
    app::KeepAliveEvidence keepAlive;
};
struct DisplayEvidence {
    unsigned width = 0, height = 0;
    double outputHz = 0, targetFps = 0, actualFps = 0;
    bool measured = false;
};
struct InputHealth { std::string_view status; bool packetQpc = false; };
struct SessionSummary {
    app::Activity activity = app::Activity::Idle;
    app::Page page = app::Page::Home;
    bool paused = false, aborted = false, discard = false, canUndo = false;
    bool draftDirty = false;
    std::optional<app::Preset> pendingPreset;
    std::string_view status;
};
struct PlotPoint {
    float realYaw, perfectYaw, humanYaw, error, intervalMs;
    double timeMs = 0;
    float packetAgeMs = -1;
    double presentationMs = 0;
    uint64_t contentId = 0;
    bool onHead = false;
};
struct PracticeView {
    double remaining = 0, onHeadPct = 0, peakError = 0, error = 0, signedYawError = 0;
    bool warmup = false, sampled = false;
    app::PracticeMode mode = app::PracticeMode::Reactive;
    double depth = 0;
    bool hitFeedback = false;
    std::optional<double> lastRtMs, lastRecoveryMs, lastOnHeadPct;
};
struct ReviewSummary {
    size_t total = 0;
    std::array<float, 3> quantile{};
    std::array<float, 32> ecdf{};
    float maxError = 0;
    bool originalCuts = false;
};
struct WorkbenchView {
    SessionSummary session;
    DisplayEvidence display;
    InputHealth input;
    std::string_view reportPath;
    std::string_view presetDiff;
    app::SubjectView subject;
    PracticeView practice;
    // These samples belong to the application; the span is valid only for this Build call.
    std::span<const PlotPoint> decimated;
    bool hasBlindResult = false, hasDisplayResult = false;
    bool legacyLayout = false;
    ReviewSummary review;
    std::span<const core::EpisodeMetrics> practiceResults{};
    int practiceReportMode = 0;
    uint64_t practicePresetRevision = 0, latestPracticeSession = 0;
    app::PracticeMode latestPracticeMode = app::PracticeMode::Reactive;
    const core::BlindAnalysisSummary* study = nullptr; // locked review only
    bool gpuCalibrated = false, tearingAvailable = false;
    bool cameraGuide = false;
};
using CommandSink = std::vector<app::LabCommand>;

} // namespace vrr::ui
