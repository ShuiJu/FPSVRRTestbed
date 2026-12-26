#include "vrr/core/CapFrameXImporter.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <sstream>

namespace vrr::core {

std::string PresentModeIntToString(int mode) {
    switch (mode) {
    case 0: return "Unknown";
    case 1: return "Hardware: Legacy Flip";
    case 2: return "Hardware: Legacy Copy to front buffer";
    case 3: return "Hardware: Independent Flip";
    case 4: return "Composed: Flip";
    case 5: return "Composed: Copy with GPU GDI";
    case 6: return "Composed: Copy with CPU GDI";
    case 7: return "Composed: Composition Atlas";
    case 8: return "Hardware Composed: Independent Flip";
    default: return "Mode(" + std::to_string(mode) + ")";
    }
}

namespace {

std::string ReadWholeFile(const std::string& path, std::string* err) {
    std::ifstream in(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
    if (!in) {
        if (err) *err = "cannot open file: " + path;
        return {};
    }
    std::ostringstream oss;
    oss << in.rdbuf();
    return oss.str();
}

void StripBom(std::string& s) {
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF &&
        static_cast<unsigned char>(s[1]) == 0xBB && static_cast<unsigned char>(s[2]) == 0xBF) {
        s.erase(0, 3);
    }
}

void ExtractNumericArray(const nlohmann::json& arr, std::vector<double>& out) {
    if (!arr.is_array()) return;
    out.reserve(arr.size());
    for (const auto& e : arr) {
        if (e.is_number()) {
            out.push_back(e.get<double>());
        } else if (e.is_null()) {
            out.push_back(std::nan(""));
        } else {
            out.push_back(std::nan(""));
        }
    }
}

template<class T>
std::optional<T> JsonNonnegativeInteger(const nlohmann::json& j) {
    if (!j.is_number_unsigned() && (!j.is_number_integer() || j.get<int64_t>() < 0)) return {};
    const auto value = j.get<uint64_t>();
    if (value > static_cast<uint64_t>((std::numeric_limits<T>::max)())) return {};
    return static_cast<T>(value);
}

} // namespace

ImportResult ImportCapFrameXJsonString(const std::string& jsonText, int runIndex) {
    ImportResult res;
    std::string text = jsonText;
    StripBom(text);
    nlohmann::json root;
    try {
        root = nlohmann::json::parse(text);
    } catch (const std::exception& e) {
        res.error = std::string("JSON parse error: ") + e.what();
        return res;
    }
    if (!root.is_object() || !root.contains("Runs") || !root["Runs"].is_array() || root["Runs"].empty()) {
        res.error = "missing Runs array";
        return res;
    }
    const auto& runs = root["Runs"];
    if (runIndex < 0 || static_cast<size_t>(runIndex) >= runs.size()) {
        res.error = "runIndex out of range";
        return res;
    }
    if (root.contains("Info") && root["Info"].is_object()) {
        const auto& info = root["Info"];
        if (info.contains("ProcessName") && info["ProcessName"].is_string())
            res.data.processName = info["ProcessName"].get<std::string>();
        if (info.contains("GameName") && info["GameName"].is_string())
            res.data.gameName = info["GameName"].get<std::string>();
    }
    const auto& run = runs[static_cast<size_t>(runIndex)];
    if (!run.is_object() || !run.contains("CaptureData") || !run["CaptureData"].is_object()) {
        res.error = "missing CaptureData";
        return res;
    }
    const auto& cd = run["CaptureData"];
    if (!cd.contains("MsBetweenPresents") || !cd["MsBetweenPresents"].is_array()) {
        res.error = "missing MsBetweenPresents";
        return res;
    }

    auto& d = res.data;
    d.selectedRunIndex = runIndex;
    d.sourceFormat = "CapFrameX JSON";

    std::vector<double> raw;
    ExtractNumericArray(cd["MsBetweenPresents"], raw);
    d.msBetweenPresents.reserve(raw.size());
    for (double v : raw) {
        if (std::isfinite(v) && v > 0.0) d.msBetweenPresents.push_back(v);
    }
    if (d.msBetweenPresents.empty()) {
        res.error = "no valid MsBetweenPresents samples";
        return res;
    }

    if (cd.contains("MsBetweenDisplayChange")) ExtractNumericArray(cd["MsBetweenDisplayChange"], d.msBetweenDisplayChange);
    if (cd.contains("MsUntilDisplayed")) ExtractNumericArray(cd["MsUntilDisplayed"], d.msUntilDisplayed);
    if (cd.contains("AnimationError")) ExtractNumericArray(cd["AnimationError"], d.animationError);
    if (cd.contains("PcLatency")) ExtractNumericArray(cd["PcLatency"], d.pcLatency);
    if (cd.contains("TimeInSeconds")) ExtractNumericArray(cd["TimeInSeconds"], d.timeInSeconds);

    if (cd.contains("PresentMode") && cd["PresentMode"].is_array()) {
        for (const auto& e : cd["PresentMode"]) {
            if (e.is_string()) {
                d.presentMode.push_back(e.get<std::string>());
            } else if (e.is_number_integer()) {
                d.presentMode.push_back(PresentModeIntToString(e.get<int>()));
            } else if (e.is_number_float()) {
                d.presentMode.push_back(PresentModeIntToString(static_cast<int>(std::llround(e.get<double>()))));
            } else {
                d.presentMode.push_back("Unknown");
            }
        }
    }
    if (cd.contains("Dropped") && cd["Dropped"].is_array()) {
        for (const auto& e : cd["Dropped"]) {
            if (e.is_boolean()) {
                d.dropped.push_back(e.get<bool>());
            } else if (e.is_number()) {
                d.dropped.push_back(e.get<double>() != 0.0);
            } else {
                d.dropped.push_back(false);
            }
        }
    }
    if (const auto sync = cd.find("SyncInterval"); sync != cd.end() && sync->is_array()) {
        const auto arrayValue = [&](const char* key, size_t i) -> nlohmann::json {
            const auto field = cd.find(key);
            return field != cd.end() && field->is_array() && i < field->size() ? (*field)[i] : nlohmann::json();
        };
        for (size_t i = 0; i < sync->size(); ++i) {
            PresentMonRow row;
            row.pid = JsonNonnegativeInteger<uint32_t>(arrayValue("ProcessID", i));
            row.swapChainAddress = JsonNonnegativeInteger<uint64_t>(arrayValue("SwapChainAddress", i));
            row.presentStartQpc = JsonNonnegativeInteger<int64_t>(arrayValue("PresentStartQPC", i));
            row.pmSyncInterval = JsonNonnegativeInteger<uint32_t>((*sync)[i]);
            const auto dropped = arrayValue("Dropped", i);
            if (dropped.is_boolean()) row.dropped = dropped.get<bool>();
            else if (const auto b = JsonNonnegativeInteger<unsigned>(dropped); b && *b <= 1) row.dropped = *b != 0;
            d.presentRows.push_back(row);
        }
    }
    res.ok = true;
    return res;
}

ImportResult ImportCapFrameXJson(const std::string& filePath, int runIndex) {
    ImportResult res;
    std::string err;
    const std::string text = ReadWholeFile(filePath, &err);
    if (!err.empty()) {
        res.error = err;
        return res;
    }
    res = ImportCapFrameXJsonString(text, runIndex);
    if (res.ok) res.data.sourcePath = filePath;
    return res;
}

namespace {

std::string ToLowerTrim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    std::string out;
    out.reserve(e - b);
    for (size_t i = b; i < e; ++i) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(s[i]))));
    return out;
}

std::vector<std::string> SplitCsvLine(const std::string& line) {
    std::vector<std::string> fields;
    std::string cur;
    bool inQuotes = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (inQuotes) {
            if (c == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') {
                    cur.push_back('"');
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                cur.push_back(c);
            }
        } else if (c == '"') {
            inQuotes = true;
        } else if (c == ',') {
            fields.push_back(cur);
            cur.clear();
        } else if (c != '\r') {
            cur.push_back(c);
        }
    }
    fields.push_back(cur);
    return fields;
}

template<class T>
std::optional<T> ParseInteger(const std::string& field, int base = 10) {
    auto s = ToLowerTrim(field);
    const bool prefixedHex = base == 16 && s.starts_with("0x");
    T value{};
    const auto end = s.data() + s.size();
    const auto parsed = std::from_chars(s.data() + (prefixedHex ? 2 : 0), end, value, base);
    if (parsed.ec != std::errc{} || parsed.ptr != end || value < T{}) return {};
    return value;
}

bool ParseDouble(const std::string& s, double& out) {
    const std::string t = ToLowerTrim(s);
    if (t.empty() || t == "na" || t == "nan" || t == "null") return false;
    try {
        size_t idx = 0;
        const double v = std::stod(t, &idx);
        if (!std::isfinite(v)) return false;
        out = v;
        return true;
    } catch (...) {
        return false;
    }
}

bool ParseBoolField(const std::string& s, bool& out) {
    const std::string t = ToLowerTrim(s);
    if (t == "true" || t == "1") {
        out = true;
        return true;
    }
    if (t == "false" || t == "0") {
        out = false;
        return true;
    }
    double v = 0.0;
    if (ParseDouble(t, v)) {
        out = (v != 0.0);
        return true;
    }
    return false;
}

} // namespace

ImportResult ImportPresentMonCsvString(const std::string& csvText) {
    ImportResult res;
    std::string text = csvText;
    StripBom(text);

    std::istringstream iss(text);
    std::string line;
    if (!std::getline(iss, line)) {
        res.error = "empty CSV";
        return res;
    }
    std::vector<std::string> header = SplitCsvLine(line);
    for (auto& h : header) h = ToLowerTrim(h);
    if (!header.empty()) header[0] = ToLowerTrim(header[0]);

    auto findCol = [&](std::initializer_list<const char*> names) -> int {
        for (const char* name : names) {
            for (size_t i = 0; i < header.size(); ++i) {
                if (header[i] == name) return static_cast<int>(i);
            }
        }
        return -1;
    };

    // Explicit v2 output reports CPU frame cadence and display durations, not legacy present deltas.
    const int colPresents = findCol({"msbetweenpresents", "frametime", "msbetweenappstart"});
    const int colDisplay = findCol({"msbetweendisplaychange", "displayedtime"});
    const int colDisplayedTime = findCol({"displayedtime"});
    const int colUntilDisp = findCol({"msuntildisplayed"});
    const int colDispLatency = findCol({"displaylatency"});
    const int colCpuBusy = findCol({"cpubusy", "mscpubusy"});
    const int colPresentMode = findCol({"presentmode"});
    const int colDropped = findCol({"dropped"});
    const int colAnimErr = findCol({"animationerror", "msanimationerror"});
    const int colPcLat = findCol({"mspclatency", "pclatency"});
    const int colTimeSec = findCol({"timeinseconds", "cpustarttimeinseconds"});
    const int colTimeMs = findCol({"timeinms", "cpustarttime", "cpustarttimeinms"});
    const int colApp = findCol({"application"});

    const int colPid = findCol({"processid"});
    const int colChain = findCol({"swapchainaddress"});
    const int colSync = findCol({"syncinterval"});
    // PresentMon v1 QPCTime is the Present runtime event; v2 CPUStartQPC is not.
    const int colPresentQpc = findCol({"presentstartqpc", "qpc_in"});
    const int colLegacyQpc = findCol({"msbetweenpresents"}) >= 0 ? findCol({"qpctime"}) : -1;

    if (colPresents < 0 && colSync < 0 && colPresentQpc < 0) {
        res.error = "missing MsBetweenPresents or FrameTime column";
        return res;
    }

    auto& d = res.data;
    d.sourceFormat = "PresentMon CSV";
    bool firstRow = true;

    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (ToLowerTrim(line).empty()) continue;
        const std::vector<std::string> f = SplitCsvLine(line);
        auto field = [&](int col) -> std::string {
            if (col < 0 || static_cast<size_t>(col) >= f.size()) return {};
            return f[static_cast<size_t>(col)];
        };
        if (firstRow && colApp >= 0) {
            std::string orig = field(colApp);
            size_t b = orig.find_first_not_of(" \t");
            size_t e = orig.find_last_not_of(" \t");
            d.processName = (b == std::string::npos) ? std::string() : orig.substr(b, e - b + 1);
        }
        firstRow = false;

        std::optional<bool> dropped;
        bool explicitDropped = false;
        if (ParseBoolField(field(colDropped), explicitDropped)) dropped = explicitDropped;
        else if (colDisplayedTime >= 0) {
            const auto time = field(colDisplayedTime);
            double displayMs = 0.0;
            if (ParseDouble(time, displayMs)) dropped = false;
            else if (ToLowerTrim(time) == "na") dropped = true;
        }
        if (colPid >= 0 || colChain >= 0 || colSync >= 0 || colPresentQpc >= 0 || colLegacyQpc >= 0) {
            PresentMonRow row;
            row.pid = ParseInteger<uint32_t>(field(colPid));
            row.swapChainAddress = ParseInteger<uint64_t>(field(colChain), 16);
            row.presentStartQpc = ParseInteger<int64_t>(field(colPresentQpc >= 0 ? colPresentQpc : colLegacyQpc));
            row.pmSyncInterval = ParseInteger<uint32_t>(field(colSync));
            row.dropped = dropped;
            d.presentRows.push_back(row);
        }

        double v = 0.0;
        if (!(ParseDouble(field(colPresents), v) && v > 0.0)) continue;
        d.msBetweenPresents.push_back(v);
        if (colDisplay >= 0 && ParseDouble(field(colDisplay), v)) d.msBetweenDisplayChange.push_back(v);
        if (colUntilDisp >= 0) {
            if (ParseDouble(field(colUntilDisp), v)) d.msUntilDisplayed.push_back(v);
        } else if (colDispLatency >= 0 && colCpuBusy >= 0) {
            // DisplayLatency starts at CPU start; CPUBusy ends at the present call.
            double busy = 0.0;
            if (ParseDouble(field(colDispLatency), v) && ParseDouble(field(colCpuBusy), busy) && v >= busy) {
                d.msUntilDisplayed.push_back(v - busy);
            }
        }
        if (colAnimErr >= 0 && ParseDouble(field(colAnimErr), v)) d.animationError.push_back(v);
        if (colPcLat >= 0 && ParseDouble(field(colPcLat), v)) d.pcLatency.push_back(v);
        if (colTimeSec >= 0) {
            if (ParseDouble(field(colTimeSec), v)) d.timeInSeconds.push_back(v);
        } else if (colTimeMs >= 0 && ParseDouble(field(colTimeMs), v)) {
            d.timeInSeconds.push_back(v * 0.001);
        }
        if (colPresentMode >= 0) {
            const std::string pm = field(colPresentMode);
            double pv = 0.0;
            if (ParseDouble(pm, pv)) {
                d.presentMode.push_back(PresentModeIntToString(static_cast<int>(std::llround(pv))));
            } else {
                d.presentMode.push_back(pm);
            }
        }
        if (dropped) d.dropped.push_back(*dropped);
    }
    if (d.msBetweenPresents.empty() && std::none_of(d.presentRows.begin(), d.presentRows.end(),
            [](const PresentMonRow& row) { return row.pmSyncInterval || row.presentStartQpc; })) {
        res.error = "no valid rows in CSV";
        return res;
    }
    res.ok = true;
    return res;
}

ImportResult ImportPresentMonCsv(const std::string& filePath) {
    ImportResult res;
    std::string err;
    const std::string text = ReadWholeFile(filePath, &err);
    if (!err.empty()) {
        res.error = err;
        return res;
    }
    res = ImportPresentMonCsvString(text);
    if (res.ok) res.data.sourcePath = filePath;
    return res;
}

ImportResult ImportCaptureFile(const std::string& filePath, int runIndex) {
    const size_t dot = filePath.find_last_of('.');
    std::string ext = dot == std::string::npos ? "" : ToLowerTrim(filePath.substr(dot));
    if (ext == ".json") return ImportCapFrameXJson(filePath, runIndex);
    if (ext == ".csv") return ImportPresentMonCsv(filePath);
    ImportResult res;
    res.error = "unsupported extension: " + ext;
    return res;
}

} // namespace vrr::core
