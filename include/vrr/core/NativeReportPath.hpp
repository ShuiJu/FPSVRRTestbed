#pragma once

#include <filesystem>

namespace vrr::core {

// Filesystem form only. The caller retains the original path for display and validation.
inline std::filesystem::path NativeReportPath(const std::filesystem::path& path) {
#ifdef _WIN32
    constexpr size_t longPathThreshold = 260 - 12; // MAX_PATH minus Win32 directory headroom
    if (path.native().size() >= longPathThreshold && path.is_absolute()) {
        const auto preferred = std::filesystem::path(path).make_preferred();
        if (preferred.native().starts_with(LR"(\\?\)") || preferred.native().starts_with(LR"(\\.\)"))
            return path;
        const auto normalized = preferred.lexically_normal();
        const auto& text = normalized.native();
        if (text.starts_with(LR"(\\)")) return std::filesystem::path(LR"(\\?\UNC\)" + text.substr(2));
        return std::filesystem::path(LR"(\\?\)" + text);
    }
#endif
    return path;
}

} // namespace vrr::core
