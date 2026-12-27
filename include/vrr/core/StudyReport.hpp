#pragma once

#include "vrr/core/BlindTestController.hpp"

#include <filesystem>

namespace vrr::core {

struct SessionLog {
    bool locked = false;
    bool practice = true;
    std::string session;
    BlindSessionExportMeta protocol;
    std::vector<TrialSpec> trials;
    std::string primaryEndpoint;
};
struct ControlSummary {
    unsigned scheduled = 0, answered = 0, choseB = 0;
    std::optional<double> meanRatingBDiff, meanResponseSeconds;
};
struct AnalysisInput {
    SessionLog log;
    unsigned comparisonAnswered = 0, testOrCorrect = 0, missing = 0;
    ControlSummary sameTest, sameReference, noTarget;
    unsigned terminalBlockAnswered = 0, terminalBlockSuccesses = 0;
    unsigned otherBlockAnswered = 0, otherBlockSuccesses = 0;
};
struct ReportRoot { std::filesystem::path csv, json; }; // resolved through app ReportPaths
struct ExportResult { bool ok = false; std::size_t trials = 0; std::string error; };
AnalysisInput Finalize(const SessionLog&);
ExportResult ExportStudy(const AnalysisInput&, const ReportRoot&);

// Only the isolated SDR field uses this transfer function, not the normal scene.
double EncodeSrgb(double L);
uint8_t QuantizeSrgb(double L);
inline constexpr char kGrayCodeEvidence[] = "纯色暗灰画面（RGB 39 / 63 / 89），用于观察暗场表现。";

} // namespace vrr::core
