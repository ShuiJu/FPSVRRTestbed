#include "vrr/core/AtomicOutputFile.hpp"
#include "vrr/core/NativeReportPath.hpp"

#include <atomic>
#include <chrono>
#ifdef _WIN32
#include <windows.h>
#endif

namespace vrr::core {
namespace fs = std::filesystem;

AtomicOutputFile::AtomicOutputFile(const fs::path& destination) {
    if (destination.empty()) return;
    std::error_code ec;
    const auto full = destination.is_absolute() ? destination : fs::absolute(destination,ec);
    if (ec) return;
    destination_ = NativeReportPath(full);
    static std::atomic_uint64_t ticket{0};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    for (int attempt = 0; attempt < 8; ++attempt) {
        const auto candidate = NativeReportPath(full.parent_path() /
            (".vrr-write-"+std::to_string(stamp)+"-"+std::to_string(ticket.fetch_add(1,std::memory_order_relaxed))));
        if (fs::create_directory(candidate,ec)) {
            staging_ = candidate;
            pending_ = staging_/"data.tmp";
            out_.open(pending_,std::ios::binary | std::ios::trunc);
            break;
        }
        if (ec && ec != std::errc::file_exists) break;
    }
}

AtomicOutputFile::~AtomicOutputFile() {
    if (out_.is_open()) out_.close();
    if (!staging_.empty()) {
        std::error_code ignored;
        if (!committed_) fs::remove(pending_,ignored);
        fs::remove(staging_,ignored);
    }
}

bool AtomicOutputFile::Seal(std::string& error) {
    if (sealed_) return true;
    if (out_.is_open()) {
        out_.close();
        if (out_) { sealed_ = true; return true; }
    }
    error = "Cannot write staged output; previous file kept.";
    return false;
}

bool AtomicOutputFile::Commit(std::string& error) {
    if (committed_) return true;
    if (!Seal(error)) return false;
#ifdef _WIN32
    committed_ = MoveFileExW(pending_.c_str(),destination_.c_str(),MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
#else
    std::error_code ec;
    fs::rename(pending_,destination_,ec);
    committed_ = !ec;
#endif
    if (!committed_) error = "Cannot atomically publish output; previous file kept.";
    return committed_;
}

} // namespace vrr::core
