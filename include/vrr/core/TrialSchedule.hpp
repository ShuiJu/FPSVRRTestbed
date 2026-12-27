#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace vrr::core {

inline constexpr int kStudyProtocolVersion = 1;
enum class TrialKind { Comparison, SameTest, SameReference, NoTarget };
struct StudyPlan {
    std::size_t comparisons = 0;
    std::size_t noTargetControls = 0;
    bool includeSameControls = true;
};
struct TrialAssignment {
    TrialKind kind = TrialKind::Comparison;
    bool testFirst = false;
    bool xMatchesA = false;
    std::optional<std::size_t> block;
    bool operator==(const TrialAssignment&) const = default;
};
struct TrialSchedule {
    bool practice = true;
    std::vector<std::size_t> blockSizes;
    std::vector<TrialAssignment> assignments;
};
TrialSchedule Counterbalance(const StudyPlan&, uint64_t seed);

// Only the execution side owns TrialState. No schedule/condition/measurement in SubjectView.
enum class PublicPhase { Idle, Mask, Countdown, Play, AwaitResponse, Invalid, Rest };
struct SubjectView {
    PublicPhase phase = PublicPhase::Idle;
    int ordinal = 0;
    double remaining = 0;
    bool crosshair = false;
    int segment = -1;
    uint64_t session = 0;
};
struct TrialState {
    TrialAssignment sealed;
    PublicPhase phase = PublicPhase::Idle;
    int ordinal = 0;
    double seconds = 0;
    bool crosshair = false;
    int segment = -1;
    uint64_t session = 0;
};
SubjectView Redact(const TrialState&);

// A and X share content only in passive stimuli. Active A/B use distinct
// family members with the same stratum; assignment across participants is external.
uint64_t ActiveSegmentSeed(uint64_t familySeed, unsigned segment);

} // namespace vrr::core
