#pragma once

#include <filesystem>
#include <fstream>
#include <string>

namespace vrr::core {

// Stage on the destination volume. An abandoned or failed write never replaces
// the existing file; each successful Commit publishes a complete file.
class AtomicOutputFile {
public:
    explicit AtomicOutputFile(const std::filesystem::path& destination);
    ~AtomicOutputFile();
    AtomicOutputFile(const AtomicOutputFile&) = delete;
    AtomicOutputFile& operator=(const AtomicOutputFile&) = delete;

    std::ostream& Stream() { return out_; }
    bool Seal(std::string& error);
    bool Commit(std::string& error);

private:
    std::filesystem::path destination_, staging_, pending_;
    std::ofstream out_;
    bool sealed_ = false, committed_ = false;
};

} // namespace vrr::core
