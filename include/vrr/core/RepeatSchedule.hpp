#pragma once

#include "vrr/core/Trajectory.hpp" // TimeNs

#include <array>
#include <optional>

namespace vrr::core {

enum class KeepAlive : uint8_t { Off, Legacy5x, Budgeted };
const char* KeepAliveName(KeepAlive mode);

// The planner is clock-agnostic: use ns in simulation and native integer QPC ticks
// at runtime, with all fields expressed in the same units. Zero lastContent means no anchor.
struct RepeatBudget {
    KeepAlive mode = KeepAlive::Off;
    TimeNs lastContent = 0;
    TimeNs consumedThrough = 0;
    TimeNs lastProgress = 0;
    TimeNs targetGap = 0;
    TimeNs legacyInterval = 0;
    TimeNs submitOffset = 0; // predicted input cutoff -> Present entry
    TimeNs longStall = 0;
};
struct RepeatDecision {
    std::optional<TimeNs> candidate;
    uint64_t missed = 0;
    bool stalled = false;
};
RepeatDecision PlanRepeat(const RepeatBudget&, TimeNs now, TimeNs nextCut);

// Compare in the native clock. Floor ensures a requested maximum gap is not exceeded by rounding.
TimeNs TargetGapTicks(uint64_t hz, double refreshHz, TimeNs marginNs = 0);
inline constexpr std::array kRepeatRateMultipliers{1.15, 1.20, 1.25};

enum class RepeatResult : uint8_t {
    Presented, PresentFailed, Occluded, Off, NotDue, Guard, Unsupported, Mask,
    NoCache, Busy, LongStall, Missed, WaitTimeout, WaitFailed, Count
};
const char* RepeatResultName(RepeatResult result);
struct RepeatWindow {
    TimeNs candidate = 0, cut = 0, guard = 0, lastProgress = 0, longStall = 0;
};
// Empty means eligible to inspect the slot and then attempt Wait(0); it is not admission.
std::optional<RepeatResult> CheckRepeatWindow(const RepeatWindow&, TimeNs now);
std::optional<RepeatResult> CheckRepeatCache(bool enabled, bool tearing, bool masked, bool valid);
std::optional<RepeatResult> CheckRepeatSlot(uint64_t completed, uint64_t required);

// Aggregate in the caller's clock. Rejected candidates never feed the callback-cost estimator.
class RepeatGuard {
public:
    TimeNs Ticks(uint64_t hz) const;
    void Observe(TimeNs duration);
    void Reset() { *this = {}; }
private:
    std::array<TimeNs, 128> samples_{};
    size_t written_ = 0;
    double emaP99_ = 0;
};

} // namespace vrr::core
