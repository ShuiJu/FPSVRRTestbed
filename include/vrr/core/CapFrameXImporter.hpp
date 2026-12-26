#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace vrr::core {

struct PresentMonRow {
    std::optional<uint32_t> pid;
    std::optional<uint64_t> swapChainAddress;
    std::optional<int64_t> presentStartQpc;
    std::optional<uint32_t> pmSyncInterval;
    std::optional<bool> dropped;
};

struct FrameCaptureData {
    std::string sourcePath;
    std::string sourceFormat; // "CapFrameX JSON" / "PresentMon CSV"
    std::string processName;
    std::string gameName;
    std::vector<double> msBetweenPresents;
    std::vector<double> msBetweenDisplayChange;
    std::vector<double> msUntilDisplayed;
    std::vector<double> animationError;
    std::vector<double> pcLatency;
    std::vector<double> timeInSeconds;
    std::vector<std::string> presentMode;
    std::vector<bool> dropped;
    std::vector<PresentMonRow> presentRows; // original row order, independent of cadence samples
    int selectedRunIndex = 0;
};

struct ImportResult {
    bool ok = false;
    std::string error;
    FrameCaptureData data;
};

// Integer PresentMon present-mode enum -> readable string.
std::string PresentModeIntToString(int mode);

ImportResult ImportCapFrameXJson(const std::string& filePath, int runIndex = 0);
ImportResult ImportCapFrameXJsonString(const std::string& jsonText, int runIndex = 0);

ImportResult ImportPresentMonCsv(const std::string& filePath);
ImportResult ImportPresentMonCsvString(const std::string& csvText);

// Auto-dispatch by extension: .json -> CapFrameX JSON, .csv -> PresentMon CSV.
ImportResult ImportCaptureFile(const std::string& filePath, int runIndex = 0);

} // namespace vrr::core
