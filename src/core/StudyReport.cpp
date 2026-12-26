#include "vrr/core/StudyReport.hpp"
#include "vrr/core/AtomicOutputFile.hpp"
#include "vrr/core/NativeReportPath.hpp"
#include "StudyReportDetail.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

#include <nlohmann/json.hpp>
#include <array>
#include <algorithm>
#include <cmath>
#include <iterator>
#include <set>
#include <stdexcept>

namespace vrr::core {
namespace {
using Json = nlohmann::json;
constexpr const char* kinds[] = {"comparison", "same_test", "same_reference", "no_target"};
constexpr const char* reasons[] = {"", "late_frame", "focus_lost", "cancelled", "not_reached", "device_error"};
Json Optional(std::optional<double> x) { return x && std::isfinite(*x) ? Json(*x) : Json(nullptr); }
Json TrialRow(const TrialSpec& t, const SessionLog& log) {
    const bool comparable = t.assignment.kind == TrialKind::Comparison && t.answered && t.missing == MissingReason::None && !log.practice;
    const auto metric = [](auto x, bool hasTracking, double onHead) { return x ? x : hasTracking ? std::optional{onHead} : std::nullopt; };
    auto a = metric(t.metricA, t.hasTrackingA, t.trackOnHeadPctA);
    auto b = metric(t.metricB, t.hasTrackingB, t.trackOnHeadPctB);
    if (log.primaryEndpoint == "test_preference" && t.answered) {
        a = t.chosenIndex == 0 ? 1.0 : 0.0;
        b = t.chosenIndex == 1 ? 1.0 : 0.0;
    }
    const auto x = metric(t.metricX, t.hasTrackingX, t.trackOnHeadPctX);
    const bool abx = log.protocol.protocol == BlindProtocol::ABX;
    const auto gap = [&](std::size_t i) { return t.timing[i].intervals ? Json(t.timing[i].maxGapMs) : Json(nullptr); };
    const auto injected = [&](std::size_t i) { return t.timing[i].intervals ? Json(t.timing[i].injectedMs) : Json(nullptr); };
    return {{"max_app_gap_ms_a", gap(0)}, {"max_app_gap_ms_b", gap(1)}, {"max_app_gap_ms_x", gap(2)},
        {"requested_hitch_ms_a", injected(0)}, {"requested_hitch_ms_b", injected(1)}, {"requested_hitch_ms_x", injected(2)},
        {"trial", t.trialIndex + 1}, {"kind", kinds[static_cast<std::size_t>(t.assignment.kind)]},
        {"block", t.assignment.block ? Json(*t.assignment.block + 1) : Json(nullptr)},
        {"a", t.vrrIsA ? "test" : "reference"}, {"b", (t.isCatchTrial ? t.vrrIsA : !t.vrrIsA) ? "test" : "reference"},
        {"x_matches", abx && !t.isCatchTrial ? Json(t.xMatchesA ? "A" : "B") : Json(nullptr)},
        {"mode_a", static_cast<int>(t.modeA)}, {"mode_b", static_cast<int>(t.modeB)},
        {"mode_x", abx ? Json(static_cast<int>(t.modeX)) : Json(nullptr)},
        {"fps_a", t.fpsA > 0 ? Optional(t.fpsA) : Json(nullptr)}, {"fps_b", t.fpsB > 0 ? Optional(t.fpsB) : Json(nullptr)},
        {"fps_x", abx && t.fpsX > 0 ? Optional(t.fpsX) : Json(nullptr)}, {"family_seed", std::to_string(t.pairSeed)},
        {"choice", t.answered ? Json(t.chosenIndex ? "B" : "A") : Json(nullptr)},
        {"rest_before", t.precededByRest},
        {"rating_a", t.answered && t.ratingA > 0 ? Json(t.ratingA) : Json(nullptr)},
        {"rating_b", t.answered && t.ratingB > 0 ? Json(t.ratingB) : Json(nullptr)},
        {"response_s", Optional(t.responseSeconds)}, {"late_frames", t.lateFrames},
        {"missing_reason", t.missing != MissingReason::None ? Json(reasons[static_cast<std::size_t>(t.missing)]) :
            !t.answered ? Json("unanswered") : Json(nullptr)},
        {"test_selected_or_correct", comparable ? Json(t.choseVrrOrCorrect) : Json(nullptr)},
        {"a_metric", Optional(a)}, {"b_metric", Optional(b)}, {"x_metric", Optional(x)},
        {"test", comparable ? Optional(t.vrrIsA ? a : b) : Json(nullptr)},
        {"reference", comparable ? Optional(t.vrrIsA ? b : a) : Json(nullptr)}};
}
Json Control(const ControlSummary& c) {
    return {{"scheduled", c.scheduled}, {"answered", c.answered}, {"chose_b", c.choseB},
        {"b_choice_ratio", c.answered ? Json(static_cast<double>(c.choseB) / c.answered) : Json(nullptr)},
        {"mean_rating_b_minus_a", Optional(c.meanRatingBDiff)}, {"mean_response_s", Optional(c.meanResponseSeconds)}};
}
std::string CsvField(const Json& value) {
    if (value.is_null()) return {};
    if (!value.is_string()) return value.dump();
    std::string out = "\"";
    for (const char c : value.get_ref<const std::string&>()) { if (c == '"') out += '"'; out += c; }
    return out + '"';
}
std::vector<std::vector<std::string>> ReadCsv(const std::string& text) {
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> row;
    std::string field;
    bool quoted = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (c == '"') {
            if (quoted && i + 1 < text.size() && text[i + 1] == '"') { field += c; ++i; }
            else quoted = !quoted;
        } else if (!quoted && (c == ',' || c == '\n')) {
            row.push_back(std::move(field)); field.clear();
            if (c == '\n') { rows.push_back(std::move(row)); row.clear(); }
        } else field += c;
    }
    if (quoted || !row.empty() || !field.empty()) throw std::runtime_error("incomplete CSV");
    return rows;
}
bool SameDestination(const std::filesystem::path& csv, const std::filesystem::path& json) {
    namespace fs = std::filesystem;
    const auto a = fs::absolute(csv).lexically_normal();
    const auto b = fs::absolute(json).lexically_normal();
#ifdef _WIN32
    if (CompareStringOrdinal(NativeReportPath(a).c_str(), -1, NativeReportPath(b).c_str(), -1, TRUE) == CSTR_EQUAL) return true;
#else
    if (a == b) return true;
#endif
    std::error_code ec;
    return fs::equivalent(a, b, ec); // also catch existing filesystem aliases
}

std::string ReadFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot reopen study export");
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
}

bool detail::VerifyAndPublishStudyPair(AtomicOutputFile& csv, AtomicOutputFile& json,
                                       const std::vector<std::vector<std::string>>& expectedRows,
                                       const Json& expectedDoc, std::string& error) {
    if (!csv.Seal(error) || !json.Seal(error)) return false;
    try {
        if (Json::parse(ReadFile(json.PendingPath())) != expectedDoc || ReadCsv(ReadFile(csv.PendingPath())) != expectedRows) {
            error = "study export read-back mismatch";
            return false;
        }
    } catch (const std::exception& e) {
        error = std::string("study export read-back failed: ") + e.what();
        return false;
    }
    // Replacements are atomic per file, not a two-file transaction. On a second
    // rename failure, advise the caller to retry rather than silently accepting a mixed pair.
    if (!csv.Commit(error)) return false;
    if (!json.Commit(error)) {
        error = "CSV published; JSON not replaced. Retry export: " + error;
        return false;
    }
    return true;
}

AnalysisInput Finalize(const SessionLog& log) {
    if (!log.locked) throw std::invalid_argument("study session is sealed until locked");
    AnalysisInput out;
    out.log = log;
    std::array<unsigned, 3> timingCount{}, ratingCount{};
    std::set<std::size_t> seenBlocks;
    std::set<int> lastTrials;
    for (auto it = log.trials.rbegin(); it != log.trials.rend(); ++it) {
        if (it->assignment.block && seenBlocks.insert(*it->assignment.block).second) lastTrials.insert(it->trialIndex);
    }
    for (const auto& t : log.trials) {
        const bool valid = t.answered && t.missing == MissingReason::None;
        if (!valid) ++out.missing;
        switch (t.assignment.kind) {
        case TrialKind::Comparison:
            if (valid && !log.practice) {
                ++out.comparisonAnswered;
                if (t.choseVrrOrCorrect) ++out.testOrCorrect;
                auto& answered = lastTrials.contains(t.trialIndex) ? out.terminalBlockAnswered : out.otherBlockAnswered;
                auto& successes = lastTrials.contains(t.trialIndex) ? out.terminalBlockSuccesses : out.otherBlockSuccesses;
                ++answered;
                if (t.choseVrrOrCorrect) ++successes;
            }
            break;
        default: {
            const auto idx = static_cast<std::size_t>(t.assignment.kind) - 1;
            auto& c = t.assignment.kind == TrialKind::SameTest ? out.sameTest :
                t.assignment.kind == TrialKind::SameReference ? out.sameReference : out.noTarget;
            ++c.scheduled;
            if (!valid) break;
            ++c.answered;
            if (t.chosenIndex == 1) ++c.choseB;
            if (t.ratingA > 0 && t.ratingB > 0) {
                c.meanRatingBDiff = c.meanRatingBDiff.value_or(0) + static_cast<double>(t.ratingB) - t.ratingA;
                ++ratingCount.at(idx);
            }
            if (t.responseSeconds && std::isfinite(*t.responseSeconds)) {
                c.meanResponseSeconds = c.meanResponseSeconds.value_or(0) + *t.responseSeconds;
                ++timingCount.at(idx);
            }
            break;
        }
        }
    }
    std::size_t i = 0;
    for (auto* c : {&out.sameTest, &out.sameReference, &out.noTarget}) {
        if (c->meanRatingBDiff) *c->meanRatingBDiff /= ratingCount[i];
        if (c->meanResponseSeconds) *c->meanResponseSeconds /= timingCount[i];
        ++i;
    }
    return out;
}

ExportResult ExportStudy(const AnalysisInput& in, const ReportRoot& paths) {
    ExportResult result;
    if (!in.log.locked || paths.csv.empty() || paths.json.empty()) {
        result.error = "locked study and distinct report paths required";
        return result;
    }
    try {
        if (SameDestination(paths.csv, paths.json)) {
            result.error = "locked study and distinct report paths required";
            return result;
        }
        if (std::filesystem::is_directory(paths.csv) || std::filesystem::is_directory(paths.json)) {
            result.error = "report destination is a directory";
            return result;
        }
        const auto& log = in.log;
        Json meta = Json::parse(FormatBlindSessionJson({}, {}, log.protocol)).at("meta");
        meta["active_content_seed"] = std::to_string(log.protocol.activeContentSeed);
        meta["hitch_seed"] = std::to_string(log.protocol.hitchSeed);
        meta["active_cohort"] = log.protocol.activeCohort;
        Json doc{{"schema", "vrr.study.v1"}, {"schedule_version", kStudyProtocolVersion},
            {"session", log.session}, {"practice", log.practice}, {"meta", std::move(meta)},
            {"primary_endpoint", log.primaryEndpoint}, {"statistical_unit", "participant"},
            {"criteria", {{"alternative", "two_sided"}, {"late_frame_threshold_ms", 100},
                {"planned_comparisons", std::count_if(log.trials.begin(), log.trials.end(), [](const auto& t) { return !t.isCatchTrial; })},
                {"stopping_rule", "prescheduled count or safety abort; no live outcome"}, {"minimum_effect", Optional(log.protocol.minimumEffect)}}},
            {"evidence", "software_only"}, {"physical_flicker_inference", false},
            {"binomial_inference", nullptr}, {"binomial_na_reason", "independent Bernoulli responses not established"},
            {"comparison_answered", in.comparisonAnswered}, {"test_selected_or_correct", in.testOrCorrect},
            {"comparison_proportion", in.comparisonAnswered ? Json(static_cast<double>(in.testOrCorrect) / in.comparisonAnswered) : Json(nullptr)},
            {"missing", in.missing}, {"missing_rate", log.trials.empty() ? Json(nullptr) : Json(static_cast<double>(in.missing) / static_cast<double>(log.trials.size()))},
            {"scheduled", log.trials.size()},
            {"order_diagnostics", {{"block_last_n", in.terminalBlockAnswered}, {"block_last_successes", in.terminalBlockSuccesses},
                {"other_n", in.otherBlockAnswered}, {"other_successes", in.otherBlockSuccesses}}},
            {"controls", {{"same_test", Control(in.sameTest)}, {"same_reference", Control(in.sameReference)}, {"no_target", Control(in.noTarget)}}},
            {"trials", Json::array()}};
        // Header comes from the same serializer even if the session has no trials.
        const auto shape = TrialRow({}, log);
        std::vector<std::vector<std::string>> expected{{"session", "practice"}};
        AtomicOutputFile csv(paths.csv), json(paths.json);
        csv.Stream() << "session,practice";
        for (auto it = shape.begin(); it != shape.end(); ++it) {
            csv.Stream() << ',' << it.key(); expected.front().push_back(it.key());
        }
        csv.Stream() << '\n';
        for (const auto& trial : log.trials) {
            auto row = TrialRow(trial, log);
            csv.Stream() << CsvField(log.session) << ',' << CsvField(log.practice);
            expected.push_back({log.session, Json(log.practice).dump()});
            for (const auto& value : row) {
                csv.Stream() << ',' << CsvField(value);
                expected.back().push_back(value.is_null() ? "" : value.is_string() ? value.get<std::string>() : value.dump());
            }
            csv.Stream() << '\n';
            doc["trials"].push_back(std::move(row));
        }
        json.Stream() << doc.dump(2) << '\n';
        if (!detail::VerifyAndPublishStudyPair(csv, json, expected, doc, result.error)) return result;
        result.ok = true;
        result.trials = log.trials.size();
    } catch (const std::exception& e) { result.error = e.what(); }
    return result;
}

double EncodeSrgb(double L) {
    if (!std::isfinite(L) || L < 0 || L > 1) throw std::domain_error("sRGB luminance must be in [0,1]");
    return L <= 0.0031308 ? 12.92 * L : 1.055 * std::pow(L, 1.0 / 2.4) - 0.055;
}
uint8_t QuantizeSrgb(double L) { return static_cast<uint8_t>(std::floor(255 * EncodeSrgb(L) + 0.5)); }

} // namespace vrr::core
