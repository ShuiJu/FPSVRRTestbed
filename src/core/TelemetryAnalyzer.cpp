#include "vrr/core/TelemetryAnalyzer.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <nlohmann/json.hpp>
#include <sstream>

namespace vrr::core {

AnimationErrorResult ComputeAnimationError(const std::vector<double>& displayChangeMs,
                                           const std::vector<double>& animationStepMs) {
    AnimationErrorResult r;
    const size_t n = std::min(displayChangeMs.size(), animationStepMs.size());
    if (n == 0) return r;
    r.errorsMs.resize(n);
    double totalAbs = 0.0;
    double sumSq = 0.0;
    double maxAbs = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double e = displayChangeMs[i] - animationStepMs[i];
        const double ae = std::abs(e);
        r.errorsMs[i] = e;
        totalAbs += ae;
        sumSq += e * e;
        if (ae > maxAbs) maxAbs = ae;
    }
    r.totalAbsErrorMs = totalAbs;
    r.meanAbsErrorMs = totalAbs / static_cast<double>(n);
    r.maxAbsErrorMs = maxAbs;
    r.rmseMs = std::sqrt(sumSq / static_cast<double>(n));
    return r;
}

LatencyMetricsSummary BuildLatencySummary(const FrameCaptureData& capture,
                                          const std::vector<double>& animationStepMs,
                                          const std::vector<double>& oslttSamplesMs) {
    LatencyMetricsSummary s;
    s.presentStats = ComputeFrametimeStats(capture.msBetweenPresents);
    s.displayStats = ComputeFrametimeStats(capture.msBetweenDisplayChange);

    if (!oslttSamplesMs.empty()) {
        const FrametimeSummary os = ComputeFrametimeStats(oslttSamplesMs);
        s.oslttMeanMs = os.avgMs;
        s.oslttP99Ms = os.p99Ms;
        s.oslttStdDevMs = os.stdDevMs;
    }
    {
        std::vector<double> pcl;
        pcl.reserve(capture.pcLatency.size());
        for (double v : capture.pcLatency) {
            if (std::isfinite(v) && v > 0.0) pcl.push_back(v);
        }
        if (!pcl.empty()) {
            double sum = 0.0;
            for (double v : pcl) sum += v;
            s.pcLatencyMeanMs = sum / static_cast<double>(pcl.size());
        }
    }
    {
        std::vector<double> ud;
        ud.reserve(capture.msUntilDisplayed.size());
        for (double v : capture.msUntilDisplayed) {
            if (std::isfinite(v) && v >= 0.0) ud.push_back(v);
        }
        if (!ud.empty()) {
            double sum = 0.0;
            for (double v : ud) sum += v;
            s.msUntilDisplayedMeanMs = sum / static_cast<double>(ud.size());
        }
    }
    s.estimatedDisplayOverheadMs = s.oslttMeanMs - s.pcLatencyMeanMs;

    if (!animationStepMs.empty() && !capture.msBetweenDisplayChange.empty()) {
        s.animError = ComputeAnimationError(capture.msBetweenDisplayChange, animationStepMs);
    }

    if (!capture.presentMode.empty()) {
        size_t indep = 0;
        for (const auto& m : capture.presentMode) {
            if (m == "Hardware: Independent Flip" || m == "Hardware Composed: Independent Flip" ||
                m.find("Independent Flip") != std::string::npos) {
                ++indep;
            }
        }
        s.independentFlipRatio = static_cast<double>(indep) / static_cast<double>(capture.presentMode.size());
    }
    return s;
}

bool ExportSummaryCsv(const std::string& path, const LatencyMetricsSummary& summary) {
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << "metric,value\n";
    out << std::setprecision(10);
    out << "oslttMeanMs," << summary.oslttMeanMs << "\n";
    out << "oslttP99Ms," << summary.oslttP99Ms << "\n";
    out << "oslttStdDevMs," << summary.oslttStdDevMs << "\n";
    out << "pcLatencyMeanMs," << summary.pcLatencyMeanMs << "\n";
    out << "msUntilDisplayedMeanMs," << summary.msUntilDisplayedMeanMs << "\n";
    out << "estimatedDisplayOverheadMs," << summary.estimatedDisplayOverheadMs << "\n";
    out << "animTotalAbsErrorMs," << summary.animError.totalAbsErrorMs << "\n";
    out << "animMeanAbsErrorMs," << summary.animError.meanAbsErrorMs << "\n";
    out << "animMaxAbsErrorMs," << summary.animError.maxAbsErrorMs << "\n";
    out << "animRmseMs," << summary.animError.rmseMs << "\n";
    out << "presentAvgFps," << summary.presentStats.avgFps << "\n";
    out << "displayAvgFps," << summary.displayStats.avgFps << "\n";
    out << "independentFlipRatio," << summary.independentFlipRatio << "\n";
    return static_cast<bool>(out);
}

bool ExportSummaryJson(const std::string& path, const LatencyMetricsSummary& summary) {
    nlohmann::json j;
    j["oslttMeanMs"] = summary.oslttMeanMs;
    j["oslttP99Ms"] = summary.oslttP99Ms;
    j["oslttStdDevMs"] = summary.oslttStdDevMs;
    j["pcLatencyMeanMs"] = summary.pcLatencyMeanMs;
    j["msUntilDisplayedMeanMs"] = summary.msUntilDisplayedMeanMs;
    j["estimatedDisplayOverheadMs"] = summary.estimatedDisplayOverheadMs;
    j["animError"] = {
        {"totalAbsErrorMs", summary.animError.totalAbsErrorMs},
        {"meanAbsErrorMs", summary.animError.meanAbsErrorMs},
        {"maxAbsErrorMs", summary.animError.maxAbsErrorMs},
        {"rmseMs", summary.animError.rmseMs},
        {"count", summary.animError.errorsMs.size()},
    };
    j["presentStats"] = {
        {"count", summary.presentStats.count},
        {"avgMs", summary.presentStats.avgMs},
        {"avgFps", summary.presentStats.avgFps},
        {"p99Ms", summary.presentStats.p99Ms},
        {"low1P1Fps", summary.presentStats.low1P1Fps},
    };
    j["displayStats"] = {
        {"count", summary.displayStats.count},
        {"avgMs", summary.displayStats.avgMs},
        {"avgFps", summary.displayStats.avgFps},
    };
    j["independentFlipRatio"] = summary.independentFlipRatio;
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << j.dump(2);
    return static_cast<bool>(out);
}

namespace {

std::string QuoteIfNeeded(const std::string& s) {
    if (s.empty()) return "\"\"";
    if (s.find(' ') != std::string::npos || s.find('\t') != std::string::npos) {
        return "\"" + s + "\"";
    }
    return s;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring out(static_cast<size_t>(len > 0 ? len - 1 : 0), L'\0');
    if (len > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), len);
    return out;
}

} // namespace

std::string PresentMonSession::BuildCommandLine(const PresentMonLaunchConfig& cfg) {
    std::ostringstream oss;
    oss << QuoteIfNeeded(cfg.exePath);
    oss << " --output_file " << QuoteIfNeeded(cfg.outputCsvPath);
    if (cfg.processId > 0) {
        oss << " --process_id " << cfg.processId;
    } else if (!cfg.processName.empty()) {
        oss << " --process_name " << QuoteIfNeeded(cfg.processName);
    }
    if (cfg.v2Metrics) oss << " --v2_metrics";
    if (cfg.noConsoleStats) oss << " --no_console_stats";
    oss << " --stop_existing_session";
    if (cfg.stopAfterSec > 0.0) {
        oss << " --timed " << std::fixed << std::setprecision(2) << cfg.stopAfterSec;
        oss << " --terminate_after_timed";
    }
    return oss.str();
}

PresentMonSession::~PresentMonSession() {
    if (processHandle_) {
        Stop(2000);
    }
}

bool PresentMonSession::Start(const PresentMonLaunchConfig& cfg, std::string* outError) {
    if (processHandle_) {
        if (outError) *outError = "session already running";
        return false;
    }
    if (cfg.exePath.empty()) {
        if (outError) *outError = "empty exe path";
        return false;
    }
    const std::string cmd = BuildCommandLine(cfg);
    std::wstring cmdW = Utf8ToWide(cmd);
    std::wstring exeW = Utf8ToWide(cfg.exePath);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmdBuf(cmdW.begin(), cmdW.end());
    cmdBuf.push_back(L'\0');

    const BOOL ok = CreateProcessW(exeW.empty() ? nullptr : exeW.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE,
                                   CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    if (!ok) {
        if (outError) {
            std::ostringstream oss;
            oss << "CreateProcessW failed, error=" << static_cast<unsigned long>(GetLastError());
            *outError = oss.str();
        }
        return false;
    }
    CloseHandle(pi.hThread);
    processHandle_ = pi.hProcess;
    outputCsvPath_ = cfg.outputCsvPath;
    return true;
}

bool PresentMonSession::Stop(uint32_t timeoutMs) {
    if (!processHandle_) return true;
    HANDLE h = static_cast<HANDLE>(processHandle_);
    DWORD wait = WaitForSingleObject(h, static_cast<DWORD>(timeoutMs));
    if (wait == WAIT_TIMEOUT) {
        TerminateProcess(h, 0);
        WaitForSingleObject(h, 1000);
    }
    CloseHandle(h);
    processHandle_ = nullptr;
    return true;
}

bool PresentMonSession::IsRunning() const {
    if (!processHandle_) return false;
    DWORD code = 0;
    if (!GetExitCodeProcess(static_cast<HANDLE>(processHandle_), &code)) return false;
    return code == STILL_ACTIVE;
}

ImportResult PresentMonSession::ReadCapturedCsv() const {
    if (outputCsvPath_.empty()) {
        ImportResult r;
        r.error = "no output CSV configured";
        return r;
    }
    return ImportPresentMonCsv(outputCsvPath_);
}

} // namespace vrr::core
