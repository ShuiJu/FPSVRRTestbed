#pragma once

#include <filesystem>
#include <optional>
#include <string_view>

namespace vrr::core { struct ScoreDocument; }
namespace vrr::app {

std::filesystem::path DecodeReportUtf8(std::string_view text);
std::string ReportPathUtf8(const std::filesystem::path& path);
// For filesystem calls only; the user-facing path remains prefix-free.
std::filesystem::path NativeReportPath(const std::filesystem::path& path);
bool IsAbsoluteReportDir(std::wstring_view text);
std::filesystem::path DefaultReportRoot(std::string_view developmentRootUtf8);
std::optional<std::filesystem::path> ResolveReportPath(const std::filesystem::path& root,
                                                      const std::filesystem::path& userPath,
                                                      std::error_code* ioError = nullptr);
bool EnsureReportDirectory(const std::filesystem::path& dir, std::string& error);
std::filesystem::path DiscoverLegacyScore();
bool SaveReportScore(const std::filesystem::path& path, const core::ScoreDocument& document,
                     const std::filesystem::path& source, bool overwrite, std::string& error);

} // namespace vrr::app
