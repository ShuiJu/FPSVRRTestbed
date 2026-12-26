#pragma once

#include "vrr/core/CapFrameXImporter.hpp"
#include "vrr/core/FrameTrace.hpp"
#include "vrr/core/FrametimeStats.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace vrr::core {

// Consecutive application cuts within one segment, not physical scanout.
struct SegmentTiming {
    uint32_t intervals = 0, injectedFrames = 0;
    double maxGapMs = 0, injectedMs = 0;
    void ObserveGap(double ms);
    void ObserveInjection(double ms);
};

struct AnimationErrorResult {
    std::vector<double> errorsMs;
    double totalAbsErrorMs = 0.0;
    double meanAbsErrorMs = 0.0;
    double maxAbsErrorMs = 0.0;
    double rmseMs = 0.0;
};

struct LatencyMetricsSummary {
    double oslttMeanMs = 0.0;
    double oslttP99Ms = 0.0;
    double oslttStdDevMs = 0.0;
    double pcLatencyMeanMs = 0.0;
    double msUntilDisplayedMeanMs = 0.0;
    double estimatedDisplayOverheadMs = 0.0;
    AnimationErrorResult animError;
    FrametimeSummary presentStats;
    FrametimeSummary displayStats;
    double independentFlipRatio = 0.0;
};

AnimationErrorResult ComputeAnimationError(const std::vector<double>& displayChangeMs,
                                           const std::vector<double>& animationStepMs);

LatencyMetricsSummary BuildLatencySummary(const FrameCaptureData& capture,
                                          const std::vector<double>& animationStepMs = {},
                                          const std::vector<double>& oslttSamplesMs = {});

bool ExportSummaryCsv(const std::filesystem::path& path, const LatencyMetricsSummary& summary);
bool ExportSummaryCsv(const std::string& path, const LatencyMetricsSummary& summary);
inline bool ExportSummaryCsv(const char* path, const LatencyMetricsSummary& summary) {
    return path && ExportSummaryCsv(std::string(path), summary);
}
bool ExportSummaryJson(const std::filesystem::path& path, const LatencyMetricsSummary& summary);
bool ExportSummaryJson(const std::string& path, const LatencyMetricsSummary& summary);
inline bool ExportSummaryJson(const char* path, const LatencyMetricsSummary& summary) {
    return path && ExportSummaryJson(std::string(path), summary);
}

enum class PresentMatchStatus { Missing, Ambiguous, Matched };
struct PresentMatch {
    PresentMatchStatus status = PresentMatchStatus::Missing;
    std::optional<uint32_t> pmSyncInterval;
    std::optional<bool> dropped;
};
// Unique both ways in a QPC window for the same PID and chain address;
// reject nonmonotone associations instead of taking the nearest row.
std::vector<PresentMatch> MatchPresentRows(const std::vector<FrameTrace>& frames,
                                          const std::vector<PresentMonRow>& rows, int64_t toleranceTicks);

struct PresentMonLaunchConfig {
    std::string exePath =
        R"(C:\Program Files\Intel\PresentMon\PresentMonConsoleApplication\PresentMon-2.4.1-x64.exe)";
    std::string processName;
    uint32_t processId = 0;
    std::string outputCsvPath;
    bool v2Metrics = true;
    bool presentQpc = false; // request raw v1 Present timestamp, not v2 CPU start
    bool noConsoleStats = true;
    double stopAfterSec = 0.0;
};

class PresentMonSession {
public:
    ~PresentMonSession();
    PresentMonSession() = default;
    PresentMonSession(const PresentMonSession&) = delete;
    PresentMonSession& operator=(const PresentMonSession&) = delete;

    static std::string BuildCommandLine(const PresentMonLaunchConfig& cfg);
    bool Start(const PresentMonLaunchConfig& cfg, std::string* outError = nullptr);
    bool Stop(uint32_t timeoutMs = 5000, std::string* outError = nullptr);
    bool IsRunning() const;
    ImportResult ReadCapturedCsv() const;

private:
    void* processHandle_ = nullptr; // HANDLE
    void* diagnosticHandle_ = nullptr; // HANDLE
    std::string outputCsvPath_;
    std::wstring stagedCsvPath_;
    std::wstring sessionName_;
    bool captureComplete_ = false;
};

} // namespace vrr::core
