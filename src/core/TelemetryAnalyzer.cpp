#include "vrr/core/TelemetryAnalyzer.hpp"
#include "vrr/core/NativeReportPath.hpp"

#include <windows.h>
#include <evntrace.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string_view>

namespace vrr::core {

void SegmentTiming::ObserveGap(double ms) {
    if (!(ms > 0) || !std::isfinite(ms)) return;
    ++intervals;
    maxGapMs = std::max(maxGapMs, ms);
}
void SegmentTiming::ObserveInjection(double ms) {
    if (!(ms > 0) || !std::isfinite(ms)) return;
    ++injectedFrames;
    injectedMs += ms;
}


std::vector<PresentMatch> MatchPresentRows(const std::vector<FrameTrace>& frames,
                                          const std::vector<PresentMonRow>& rows, int64_t toleranceTicks) {
    using Key = std::pair<uint32_t, uint64_t>;
    using Times = std::vector<std::pair<int64_t, size_t>>;
    std::map<Key, Times> byChain;
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        if (row.pid && *row.pid && row.swapChainAddress && *row.swapChainAddress &&
            row.presentStartQpc && *row.presentStartQpc > 0) {
            byChain[{*row.pid, *row.swapChainAddress}].emplace_back(*row.presentStartQpc, i);
        }
    }
    for (auto& entry : byChain) std::sort(entry.second.begin(), entry.second.end());
    std::vector<PresentMatch> matches(frames.size());
    std::vector<size_t> candidate(frames.size(), rows.size());
    std::vector<size_t> used(rows.size());
    const auto tolerance = std::max<int64_t>(0, toleranceTicks);
    for (size_t i = 0; i < frames.size(); ++i) {
        const auto& f = frames[i];
        const auto chain = byChain.find({f.pid, f.swapChainAddress});
        if (chain == byChain.end() || f.presentIn <= 0) continue;
        const auto& times = chain->second;
        constexpr auto maxTick = (std::numeric_limits<int64_t>::max)();
        const auto low = f.presentIn > tolerance ? f.presentIn - tolerance : int64_t{1};
        const auto high = tolerance <= maxTick - f.presentIn ? f.presentIn + tolerance : maxTick;
        const auto first = std::lower_bound(times.begin(), times.end(), std::pair{low, size_t{0}});
        if (first == times.end() || first->first > high) continue;
        const auto next = std::next(first);
        if (next == times.end() || next->first > high) candidate[i] = first->second;
        else matches[i].status = PresentMatchStatus::Ambiguous;
        for (auto it = first; it != times.end() && it->first <= high; ++it) ++used[it->second];
    }
    std::map<Key, size_t> last;
    for (size_t i = 0; i < frames.size(); ++i) {
        const auto c = candidate[i];
        if (c == rows.size()) continue;
        if (used[c] != 1) {
            matches[i].status = PresentMatchStatus::Ambiguous;
            continue;
        }
        const auto& f = frames[i];
        const auto [it, inserted] = last.try_emplace({f.pid, f.swapChainAddress}, i);
        if (!inserted && c <= candidate[it->second]) {
            matches[i].status = PresentMatchStatus::Ambiguous;
            matches[it->second] = {PresentMatchStatus::Ambiguous, {}, {}};
        } else {
            it->second = i;
            matches[i] = {PresentMatchStatus::Matched, rows[c].pmSyncInterval, rows[c].dropped};
        }
    }
    return matches;
}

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

bool ExportSummaryCsv(const std::filesystem::path& path, const LatencyMetricsSummary& summary) {
    std::ofstream out(NativeReportPath(path), std::ios::trunc);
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
    out.close();
    return static_cast<bool>(out);
}

bool ExportSummaryJson(const std::filesystem::path& path, const LatencyMetricsSummary& summary) {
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
    std::ofstream out(NativeReportPath(path), std::ios::trunc);
    if (!out) return false;
    out << j.dump(2);
    out.close();
    return static_cast<bool>(out);
}

namespace {
std::filesystem::path ExportUtf8Path(const std::string& text) {
    if (text.empty() || text.size() > INT_MAX || text.find('\0') != text.npos ||
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0)) return {};
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}
}
bool ExportSummaryCsv(const std::string& path, const LatencyMetricsSummary& summary) {
    const auto native = ExportUtf8Path(path);
    return !native.empty() && ExportSummaryCsv(native,summary);
}
bool ExportSummaryJson(const std::string& path, const LatencyMetricsSummary& summary) {
    const auto native = ExportUtf8Path(path);
    return !native.empty() && ExportSummaryJson(native,summary);
}

namespace {

constexpr unsigned kMaxTimedSeconds = USER_TIMER_MAXIMUM / 1000;

struct CloseWinHandle {
    void operator()(HANDLE handle) const {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    }
};
using WinHandle = std::unique_ptr<void, CloseWinHandle>;

bool Fail(std::string* outError, const std::string& message) {
    if (outError) *outError = message;
    return false;
}

std::string WinError(const char* operation, DWORD code) {
    return std::string(operation) + " failed (Windows error " + std::to_string(code) + ")";
}

std::string QuoteIfNeeded(std::string_view s) {
    if (!s.empty() && s.find_first_of(" \t\"") == std::string_view::npos) return std::string(s);
    std::string quoted = "\"";
    size_t backslashes = 0;
    for (char c : s) {
        if (c == '\\') {
            ++backslashes;
            continue;
        }
        quoted.append(c == '"' ? 2 * backslashes + 1 : backslashes, '\\');
        quoted += c;
        backslashes = 0;
    }
    quoted.append(2 * backslashes, '\\');
    quoted += '"';
    return quoted;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty() || s.find('\0') != std::string::npos) return {};
    const int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), -1, nullptr, 0);
    if (len == 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), -1, out.data(), len)) return {};
    out.pop_back();
    return out;
}

ULONG StopNamedTrace(const std::wstring& name) {
    struct {
        EVENT_TRACE_PROPERTIES properties{};
        wchar_t loggerName[MAX_PATH];
    } buffer{};
    buffer.properties.Wnode.BufferSize = sizeof(buffer);
    buffer.properties.LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    // In v2.4.1, stopping the trace makes ProcessTrace return; PresentMon then drains its CSV output.
    return ControlTraceW(0, name.c_str(), &buffer.properties, EVENT_TRACE_CONTROL_STOP);
}

struct TraceStopRequest {
    WinHandle child;
    std::wstring name;
    ULONGLONG deadline;
};

DWORD WINAPI StopTraceWorker(void* context) {
    const std::unique_ptr<TraceStopRequest> request(static_cast<TraceStopRequest*>(context));
    while (StopNamedTrace(request->name) == ERROR_WMI_INSTANCE_NOT_FOUND) {
        // If stopped immediately after launch, the child may still be starting its trace.
        const ULONGLONG now = GetTickCount64();
        if (now >= request->deadline) break;
        const DWORD wait = WaitForSingleObject(request->child.get(),
                                              static_cast<DWORD>(std::min<ULONGLONG>(request->deadline - now, 25)));
        if (wait != WAIT_TIMEOUT) {
            // The trace could have started and been orphaned between the last check and a forced exit.
            if (wait == WAIT_OBJECT_0) StopNamedTrace(request->name);
            break;
        }
    }
    return 0;
}

void RequestCaptureExit(HANDLE child, std::wstring name, ULONGLONG deadline) {
    HANDLE duplicate = nullptr;
    const HANDLE current = GetCurrentProcess();
    if (!DuplicateHandle(current, child, current, &duplicate, SYNCHRONIZE, FALSE, 0)) return;
    auto request = std::make_unique<TraceStopRequest>(TraceStopRequest{WinHandle(duplicate), std::move(name), deadline});
    auto* context = request.release();
    // The Windows trace controller flushes synchronously; do not let it block the caller's deadline.
    if (!QueueUserWorkItem(StopTraceWorker, context, WT_EXECUTELONGFUNCTION)) delete context;
}

void AppendDiagnostic(std::string& error, HANDLE pipe) {
    char text[4096];
    DWORD available = 0;
    DWORD read = 0;
    if (PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) && available > 0 &&
        ReadFile(pipe, text, std::min<DWORD>(available, sizeof(text)), &read, nullptr)) {
        while (read > 0 && (text[read - 1] == '\r' || text[read - 1] == '\n')) --read;
        if (read > 0) error.append(": ").append(text, read);
    }
}

struct StagedCsv {
    std::wstring path;
    ~StagedCsv() {
        if (!path.empty()) DeleteFileW(path.c_str());
    }
};

std::string NewCaptureName() {
    static std::atomic_uint64_t captureSequence{0};
    LARGE_INTEGER timestamp{};
    QueryPerformanceCounter(&timestamp);
    return "VRR-" + std::to_string(GetCurrentProcessId()) + '-' + std::to_string(timestamp.QuadPart)
           + '-' + std::to_string(captureSequence.fetch_add(1, std::memory_order_relaxed));
}

std::string BuildCaptureCommandLine(const PresentMonLaunchConfig& cfg, std::string_view csvPath,
                                    std::string_view sessionName) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << QuoteIfNeeded(cfg.exePath);
    oss << " --output_file " << QuoteIfNeeded(csvPath);
    if (cfg.processId > 0) {
        oss << " --process_id " << cfg.processId;
    } else if (!cfg.processName.empty()) {
        oss << " --process_name " << QuoteIfNeeded(cfg.processName);
    }
    if (cfg.presentQpc) oss << " --v1_metrics --qpc_time";
    else if (cfg.v2Metrics) oss << " --v2_metrics";
    if (cfg.noConsoleStats) oss << " --no_console_stats";
    oss << " --session_name " << sessionName;
    if (cfg.stopAfterSec > 0.0 && cfg.stopAfterSec <= kMaxTimedSeconds) {
        // PresentMon parses whole seconds; don't stop before a fractional run ends.
        oss << " --timed " << static_cast<unsigned>(std::ceil(cfg.stopAfterSec)) << " --terminate_after_timed";
    }
    return oss.str();
}

} // namespace

std::string PresentMonSession::BuildCommandLine(const PresentMonLaunchConfig& cfg) {
    return BuildCaptureCommandLine(cfg, cfg.outputCsvPath, NewCaptureName());
}

PresentMonSession::~PresentMonSession() {
    if (processHandle_) Stop(2000);
}

bool PresentMonSession::Start(const PresentMonLaunchConfig& cfg, std::string* outError) {
    if (outError) outError->clear();
    if (processHandle_) return Fail(outError, "PresentMon capture already started");
    captureComplete_ = false;
    if (!(cfg.stopAfterSec >= 0.0 && cfg.stopAfterSec <= kMaxTimedSeconds)) {
        return Fail(outError, "PresentMon capture duration is out of range");
    }
    const std::wstring exe = Utf8ToWide(cfg.exePath);
    const std::filesystem::path csv(Utf8ToWide(cfg.outputCsvPath));
    if (exe.empty() || csv.filename().empty()) return Fail(outError, "invalid PresentMon launch arguments");

    // Keep an older capture intact on failure. PresentMon opens this file only when it has rows.
    const auto directory = csv.parent_path();
    wchar_t temporary[MAX_PATH];
    if (!GetTempFileNameW(directory.empty() ? L"." : directory.c_str(), L"VRR", 0, temporary)) {
        return Fail(outError, WinError("Staging PresentMon output CSV", GetLastError()));
    }
    StagedCsv staged{temporary};
    const auto utf8 = std::filesystem::path(staged.path).u8string();
    const std::string_view csvArg(reinterpret_cast<const char*>(utf8.data()), utf8.size());
    const std::string sessionName = NewCaptureName();
    std::wstring cmd = Utf8ToWide(BuildCaptureCommandLine(cfg, csvArg, sessionName));
    if (cmd.empty()) return Fail(outError, "invalid PresentMon launch arguments");
    outputCsvPath_ = cfg.outputCsvPath;
    sessionName_.assign(sessionName.begin(), sessionName.end());

    HANDLE readPipe = nullptr;
    HANDLE writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, nullptr, 64 * 1024)) {
        return Fail(outError, WinError("Opening PresentMon diagnostic pipe", GetLastError()));
    }
    WinHandle diagnosticRead(readPipe);
    WinHandle diagnosticWrite(writePipe);
    if (!SetHandleInformation(writePipe, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)) {
        return Fail(outError, WinError("Preparing PresentMon diagnostic pipe", GetLastError()));
    }
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    WinHandle consoleSink(CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      &inherit, OPEN_EXISTING, 0, nullptr));
    if (consoleSink.get() == INVALID_HANDLE_VALUE) {
        return Fail(outError, WinError("Opening PresentMon console sink", GetLastError()));
    }
    HANDLE childHandles[] = {consoleSink.get(), writePipe};
    SIZE_T attributesSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attributesSize);
    std::vector<unsigned char> attributeStorage(attributesSize);
    auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeStorage.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &attributesSize)) {
        return Fail(outError, WinError("Preparing PresentMon startup attributes", GetLastError()));
    }
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   childHandles, sizeof(childHandles), nullptr, nullptr)) {
        const DWORD code = GetLastError();
        DeleteProcThreadAttributeList(attributes);
        return Fail(outError, WinError("Preparing PresentMon child handles", code));
    }

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = consoleSink.get();
    si.StartupInfo.hStdOutput = consoleSink.get();
    si.StartupInfo.hStdError = writePipe;
    si.lpAttributeList = attributes;
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                                   &si.StartupInfo, &pi);
    const DWORD code = ok ? ERROR_SUCCESS : GetLastError();
    DeleteProcThreadAttributeList(attributes);
    if (!ok) return Fail(outError, WinError("Starting PresentMon", code));

    CloseHandle(pi.hThread);
    processHandle_ = pi.hProcess;
    diagnosticHandle_ = diagnosticRead.release();
    stagedCsvPath_.swap(staged.path);
    return true;
}

bool PresentMonSession::Stop(uint32_t timeoutMs, std::string* outError) {
    if (outError) outError->clear();
    if (!processHandle_) return true;
    const WinHandle child(processHandle_);
    const WinHandle diagnostics(diagnosticHandle_);
    StagedCsv staged;
    staged.path.swap(stagedCsvPath_);
    processHandle_ = nullptr;
    diagnosticHandle_ = nullptr;

    const ULONGLONG deadline = GetTickCount64() + std::min<DWORD>(timeoutMs, INFINITE - 1);
    DWORD wait = WaitForSingleObject(child.get(), 0);
    if (wait == WAIT_TIMEOUT) {
        RequestCaptureExit(child.get(), std::move(sessionName_), deadline);
        const ULONGLONG now = GetTickCount64();
        wait = WaitForSingleObject(child.get(), now < deadline ? static_cast<DWORD>(deadline - now) : 0);
    }

    std::string error;
    if (wait == WAIT_TIMEOUT) {
        if (TerminateProcess(child.get(), ERROR_TIMEOUT)) {
            WaitForSingleObject(child.get(), 1000);
            error = "PresentMon timed out while flushing the capture";
        } else {
            const DWORD code = GetLastError();
            // A timed capture can exit between the wait and forced termination.
            if (WaitForSingleObject(child.get(), 0) != WAIT_OBJECT_0) {
                error = WinError("Terminating unresponsive PresentMon", code);
            }
        }
    } else if (wait == WAIT_FAILED) {
        error = WinError("Waiting for PresentMon", GetLastError());
        TerminateProcess(child.get(), ERROR_TIMEOUT);
    }
    if (error.empty()) {
        DWORD exitCode = 0;
        if (!GetExitCodeProcess(child.get(), &exitCode)) {
            error = WinError("Reading PresentMon exit code", GetLastError());
        } else if (exitCode != 0) {
            error = "PresentMon exited with code " + std::to_string(exitCode);
        } else {
            WIN32_FILE_ATTRIBUTE_DATA file{};
            if (!GetFileAttributesExW(staged.path.c_str(), GetFileExInfoStandard, &file) ||
                (file.nFileSizeHigh == 0 && file.nFileSizeLow == 0)) {
                error = "PresentMon did not produce a capture CSV";
            } else if (!MoveFileExW(staged.path.c_str(), Utf8ToWide(outputCsvPath_).c_str(), MOVEFILE_REPLACE_EXISTING)) {
                error = WinError("Publishing PresentMon CSV", GetLastError()) + ": " + outputCsvPath_;
            } else {
                staged.path.clear();
            }
        }
    }
    if (!error.empty()) {
        if (outError) AppendDiagnostic(error, diagnostics.get());
        return Fail(outError, error);
    }
    captureComplete_ = true;
    return true;
}

bool PresentMonSession::IsRunning() const {
    return processHandle_ && WaitForSingleObject(processHandle_, 0) == WAIT_TIMEOUT;
}

ImportResult PresentMonSession::ReadCapturedCsv() const {
    if (!captureComplete_) {
        ImportResult r;
        r.error = "no completed PresentMon capture";
        return r;
    }
    return ImportPresentMonCsv(outputCsvPath_);
}

} // namespace vrr::core
