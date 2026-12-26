#include "vrr/app/ReportPaths.hpp"
#include "vrr/core/ScoreV2.hpp"
#include <windows.h>
#include <objbase.h>
#include <algorithm>
#include <climits>

namespace vrr::app {
namespace fs = std::filesystem;
namespace {
bool Sep(wchar_t c) { return c == L'\\' || c == L'/'; }
bool ReservedDevice(std::wstring_view part) {
    auto base = part.substr(0,part.find(L'.'));
    while (!base.empty() && (base.back() == L' ' || base.back() == L'.')) base.remove_suffix(1);
    if (base.size() != 3 && base.size() != 4) return false;
    const auto matches = [&](const wchar_t* name) {
        return CompareStringOrdinal(base.data(),3,name,3,TRUE) == CSTR_EQUAL;
    };
    if (base.size() == 3) return matches(L"CON") || matches(L"PRN") || matches(L"AUX") || matches(L"NUL");
    return base[3] >= L'1' && base[3] <= L'9' && (matches(L"COM") || matches(L"LPT"));
}
bool SafeParts(std::wstring_view s) {
    while (!s.empty()) {
        const auto n = s.find_first_of(L"/\\");
        const auto part = s.substr(0,n);
        if (part == L".." || ReservedDevice(part) || (!part.empty() && part != L"." && (part.back() == L'.' || part.back() == L' '))) return false;
        for (auto c : part) if (c < 32 || std::wstring_view(L":<>\"|?*").find(c) != std::wstring_view::npos) return false;
        if (n == s.npos) break;
        s.remove_prefix(n+1);
    }
    return true;
}
fs::path ExecutableDirectory() {
    std::wstring buf(32768,L'\0');
    const DWORD n = GetModuleFileNameW(nullptr,buf.data(),static_cast<DWORD>(buf.size()));
    if (!n || n >= buf.size()) return {};
    buf.resize(n);
    return fs::path(buf).parent_path();
}
fs::path Canonical(const fs::path& p, std::error_code& ec) {
    const auto out = fs::weakly_canonical(NativeReportPath(p),ec).lexically_normal();
    if (ec) return {};
    const auto& text = out.native();
    if (text.starts_with(LR"(\\?\UNC\)")) return fs::path(LR"(\\)" + text.substr(8));
    if (text.starts_with(LR"(\\?\)")) return fs::path(text.substr(4));
    return out;
}
bool SameComponent(const fs::path& a, const fs::path& b) {
    return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE) == CSTR_EQUAL;
}
bool Within(const fs::path& root, const fs::path& child) {
    auto i = child.begin();
    for (const auto& part : root) {
        if (part.empty()) continue;
        if (i == child.end() || *i != part) return false; // also safe in case-sensitive Windows directories
        ++i;
    }
    return i != child.end();
}
}
fs::path DecodeReportUtf8(std::string_view text) {
    if (text.empty() || text.size() > INT_MAX || text.find('\0') != text.npos ||
        MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),static_cast<int>(text.size()),nullptr,0) == 0) return {};
    return fs::path(std::u8string(text.begin(),text.end()));
}
std::string ReportPathUtf8(const fs::path& p) {
    const auto u = p.u8string(); return {u.begin(),u.end()};
}
bool IsAbsoluteReportDir(std::wstring_view text) {
    if (text.size() >= 3 && text[1] == L':' && Sep(text[2]) &&
        ((text[0] >= L'A' && text[0] <= L'Z') || (text[0] >= L'a' && text[0] <= L'z')))
        return SafeParts(text.substr(3));
    if (text.size() < 5 || !Sep(text[0]) || !Sep(text[1])) return false;
    const auto rest = text.substr(2);
    const auto slash = rest.find_first_of(L"/\\");
    if (!slash || slash == rest.npos || rest.substr(0,slash) == L"." || rest.substr(0,slash) == L"?") return false;
    const auto share = rest.substr(slash+1);
    return !share.empty() && !Sep(share[0]) && share.substr(0,share.find_first_of(L"/\\")) != L"." && SafeParts(rest);
}
fs::path NativeReportPath(const fs::path& path) {
    if (path.native().size() < MAX_PATH - 12 || !IsAbsoluteReportDir(path.native())) return path;
    const auto normalized = path.lexically_normal().make_preferred();
    const auto& text = normalized.native();
    if (text.starts_with(LR"(\\)")) return fs::path(LR"(\\?\UNC\)" + text.substr(2));
    return fs::path(LR"(\\?\)" + text);
}
fs::path DefaultReportRoot(std::string_view developmentRootUtf8) {
    const auto exe = ExecutableDirectory();
    const auto dev = DecodeReportUtf8(developmentRootUtf8);
    std::error_code ec;
    if (!exe.empty() && IsAbsoluteReportDir(dev.native()) &&
        (SameComponent(exe,dev.parent_path()) || SameComponent(exe.parent_path(),dev.parent_path())) &&
        fs::is_regular_file(dev.parent_path()/L"CMakeCache.txt",ec)) return dev.lexically_normal();
    return exe.empty() ? fs::path{} : exe / L"reports";
}
std::optional<fs::path> ResolveReportPath(const fs::path& root, const fs::path& userPath, std::error_code* ioError) {
    if (ioError) ioError->clear();
    if (userPath.empty() || userPath.filename().empty() || userPath.filename() == L".") return {};
    if (IsAbsoluteReportDir(userPath.native())) return userPath.lexically_normal().make_preferred();
    if (userPath.has_root_path() || !SafeParts(userPath.native()) || !IsAbsoluteReportDir(root.native())) return {};
    std::error_code ec;
    const auto base = Canonical(root,ec);
    const auto candidate = ec ? fs::path{} : Canonical(root / userPath,ec);
    if (ioError) *ioError = ec;
    if (base.empty() || candidate.empty() || !Within(base,candidate)) return {};
    return candidate;
}
bool EnsureReportDirectory(const fs::path& dir, std::string& error) {
    std::error_code ec;
    const auto native = NativeReportPath(dir);
    if (!native.empty()) fs::create_directories(native,ec);
    if (!native.empty() && !ec && fs::is_directory(native,ec)) return true;
    error = "Report directory unavailable: " + ReportPathUtf8(dir); return false;
}
fs::path DiscoverLegacyScore() {
    const auto exe = ExecutableDirectory();
    if (exe.empty()) return {};
    const auto p = exe / L"build/reports/aim.vrrscore";
    std::error_code ec;
    return fs::is_regular_file(p,ec) ? p.lexically_normal() : fs::path{};
}
bool SaveReportScore(const fs::path& path, const core::ScoreDocument& doc, const fs::path& source,
                     bool overwrite, std::string& error) {
    std::error_code ec;
    if (!IsAbsoluteReportDir(path.native()) || path.filename().empty() || path.filename() == L".") {
        error = "Invalid score destination."; return false;
    }
    const auto destination = NativeReportPath(path);
    const auto occupied = fs::exists(destination,ec);
    const auto old = DiscoverLegacyScore();
    for (const auto* protectedPath : {&source,&old}) {
        if (protectedPath->empty()) continue;
        const auto p = Canonical(path,ec), q = Canonical(*protectedPath,ec);
        if ((!p.empty() && !q.empty() && SameComponent(p,q)) || fs::equivalent(destination,NativeReportPath(*protectedPath),ec)) {
            error = "Imported score is read-only; save a different copy."; return false;
        }
        ec.clear();
    }
    if (occupied && !overwrite) { error = "Destination exists; confirm overwrite."; return false; }
    if (!EnsureReportDirectory(path.parent_path(),error)) return false;
    fs::path tmp;
    for (int attempt = 0; attempt < 8; ++attempt) {
        GUID id{};
        wchar_t name[39]{};
        if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id,name,static_cast<int>(std::size(name)))) break;
        const auto candidate = NativeReportPath(path.parent_path() / (std::wstring(name) + L".tmp"));
        const auto file = CreateFileW(candidate.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (file != INVALID_HANDLE_VALUE) { CloseHandle(file); tmp = candidate; break; }
        if (GetLastError() != ERROR_FILE_EXISTS) break;
    }
    if (tmp.empty()) { error = "Cannot stage score in output directory."; return false; }
    core::ScoreDocument verified;
    const bool saved = core::SaveScoreV2(tmp,doc,&error) && core::LoadScoreDocument(tmp,verified,error);
    if (saved && MoveFileExW(tmp.c_str(),destination.c_str(),MOVEFILE_WRITE_THROUGH | (overwrite ? MOVEFILE_REPLACE_EXISTING : 0))) return true;
    fs::remove(tmp,ec);
    if (saved) error = "Cannot atomically publish score; previous file kept.";
    return false;
}
} // namespace vrr::app
