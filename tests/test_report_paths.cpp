#include "TestHarness.hpp"
#include "vrr/app/ReportPaths.hpp"
#include "vrr/core/ScoreV2.hpp"
#include "vrr/core/AtomicOutputFile.hpp"
#include "vrr/core/TelemetryAnalyzer.hpp"
#include <fstream>
#include <windows.h>

namespace fs = std::filesystem;
using namespace vrr::app;
using namespace vrr::core;

VRR_TEST(report_paths, contract_and_utf8_roundtrip) {
    for (auto good : {L"G:/",L"Z:\\reports 中文",L"\\\\server\\share",L"//server/share/目录"})
        VRR_CHECK(IsAbsoluteReportDir(good));
    for (auto bad : {L"",L"reports",L"C:foo",L"\\foo",L"\\\\.\\NUL",L"\\\\?\\C:\\foo",L"C:\\a\\..\\b",L"\\\\server",L"\\\\server\\",L"C:\\dir:stream"})
        VRR_CHECK(!IsAbsoluteReportDir(bad));
    VRR_CHECK(DecodeReportUtf8("\xc0\xaf").empty());
    const auto cwd = fs::current_path();
    const auto sandbox = fs::temp_directory_path() / (L"vrr-paths-" + std::to_wstring(GetCurrentProcessId()));
    const auto root = sandbox / L"报告 根";
    const auto part = fs::path(L"鼠标甲/回放.csv");
    std::string error;
    VRR_CHECK(EnsureReportDirectory(root / L"鼠标甲",error));
    auto path = ResolveReportPath(root,part);
    fs::current_path(sandbox);
    VRR_CHECK(path && ResolveReportPath(root,part) == path);
    fs::current_path(cwd);
    VRR_CHECK(!ResolveReportPath(root,L"../escape.csv"));
    VRR_CHECK(!ResolveReportPath(root,L"C:foo"));
    VRR_CHECK(ResolveReportPath(root,sandbox/L"other.csv") == sandbox/L"other.csv");
    if (path) {
        LatencyMetricsSummary metrics;
        VRR_CHECK(ExportSummaryCsv(*path,metrics));
        std::ifstream csv(*path); std::string line;
        VRR_CHECK(static_cast<bool>(std::getline(csv,line)) && line.find("metric") != line.npos);
        csv.close();
        auto json = *path; json.replace_extension(L".json");
        VRR_CHECK(ExportSummaryJson(ReportPathUtf8(json),metrics));
        std::ifstream payload(json);
        VRR_CHECK(static_cast<bool>(std::getline(payload,line)) && line == "{");
    }
    const auto score = root / L"鼠标甲" / L"证据.vrrscore";
    ScoreDocument d;
    d.scene.track = LegacySine(MovingTargetId::Near5m);
    d.meta.name = "original";
    VRR_CHECK(SaveReportScore(score,d,{},false,error));
    d.meta.name = "replacement";
    VRR_CHECK(!SaveReportScore(score,d,score,true,error));
    VRR_CHECK(!SaveReportScore(score,d,{},false,error));
    auto invalid = d; invalid.meta.mPitch = -1;
    VRR_CHECK(!SaveReportScore(score,invalid,{},true,error));
    ScoreDocument loaded;
    VRR_CHECK(LoadScoreDocument(score,loaded,error) && loaded.meta.name == "original");
    VRR_CHECK(SaveReportScore(score,d,{},true,error));
    VRR_CHECK(LoadScoreDocument(score,loaded,error) && loaded.meta.name == "replacement");
    std::error_code ec;
    fs::remove_all(sandbox,ec);
}

VRR_TEST(report_paths, reserved_device_names_are_not_report_paths) {
    const auto root = fs::temp_directory_path();
    for (const auto* name : {L"CON",L"pRn",L"aux",L"NUL.vrrscore",L"CON.csv",L"nul .json",L"COM1",L"com9.csv",L"LpT1",L"lpt9.score"}) {
        const auto relative = fs::path(L"nested") / name;
        VRR_CHECK(!IsAbsoluteReportDir((root / relative).native()));
        VRR_CHECK(!ResolveReportPath(root,relative));
        VRR_CHECK(!ResolveReportPath(root,root / relative));
    }
    for (const auto* name : {L"console.csv",L"COM0",L"COM10",L"LPT10",L"auxiliary"})
        VRR_CHECK(ResolveReportPath(root,root / name).has_value());
}

VRR_TEST(report_paths, staged_score_publish_beyond_max_path) {
    const auto sandbox = fs::temp_directory_path() / (L"vrr-long-path-" + std::to_wstring(GetCurrentProcessId()));
    const auto root = sandbox / std::wstring(120,L'a') / std::wstring(120,L'b') / L"报告";
    const auto dest = root / L"鼠标.vrrscore";
    VRR_CHECK(dest.native().size() > MAX_PATH);
    std::string error;
    ScoreDocument original, readback;
    original.meta.name = "long path";
    VRR_CHECK(SaveReportScore(dest,original,{},false,error));
    VRR_CHECK(LoadScoreDocument(NativeReportPath(dest),readback,error) && readback.meta.name == "long path");
    VRR_CHECK(!SaveReportScore(dest,original,dest,true,error));
    VRR_CHECK(ResolveReportPath(root,L"鼠标.vrrscore") == fs::path(dest).make_preferred());
    size_t entries = 0;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(NativeReportPath(root),ec)) {
        ++entries;
        VRR_CHECK(entry.path().filename() == dest.filename());
    }
    VRR_CHECK(!ec && entries == 1);
    if (fs::exists(NativeReportPath(root),ec)) fs::remove_all(NativeReportPath(root),ec);
    fs::remove_all(NativeReportPath(sandbox / std::wstring(120,L'a')),ec);
    fs::remove(sandbox,ec);
}

VRR_TEST(report_paths, atomic_report_publish_preserves_previous_file_on_failure) {
    const auto sandbox = fs::temp_directory_path() / (L"vrr-atomic-" + std::to_wstring(GetCurrentProcessId()));
    std::string error;
    VRR_CHECK(EnsureReportDirectory(sandbox,error));
    const auto dest = sandbox/L"结果.csv";
    const auto read = [&] { std::ifstream in(dest); std::string s; std::getline(in,s); return s; };
    { std::ofstream out(dest); out << "previous"; }
    {
        AtomicOutputFile staged(dest);
        staged.Stream() << "incomplete";
        VRR_CHECK(read() == "previous");
    }
    {
        AtomicOutputFile staged(dest);
        staged.Stream() << "complete";
        const auto lock = CreateFileW(dest.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        VRR_CHECK(lock != INVALID_HANDLE_VALUE);
        if (lock != INVALID_HANDLE_VALUE) {
            VRR_CHECK(!staged.Commit(error) && !error.empty());
            VRR_CHECK(read() == "previous");
            CloseHandle(lock);
        }
        VRR_CHECK(staged.Commit(error));
    }
    VRR_CHECK(read() == "complete");
    std::error_code ec;
    VRR_CHECK(std::distance(fs::directory_iterator(sandbox,ec),fs::directory_iterator{}) == 1 && !ec);
    fs::remove_all(sandbox,ec);
}
