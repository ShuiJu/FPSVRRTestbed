#pragma once

#include <nlohmann/json_fwd.hpp>
#include <string>
#include <vector>

namespace vrr::core {
class AtomicOutputFile;
namespace detail {
// Both staged formats must validate before either destination can be replaced.
bool VerifyAndPublishStudyPair(AtomicOutputFile& csv, AtomicOutputFile& json,
                              const std::vector<std::vector<std::string>>& expectedRows,
                              const nlohmann::json& expectedDoc, std::string& error);
}
}
