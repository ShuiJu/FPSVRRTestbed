#include "vrr/core/RepeatSchedule.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace vrr::core {
const char* KeepAliveName(KeepAlive mode) {
    switch (mode) {
    case KeepAlive::Off: return "off";
    case KeepAlive::Legacy5x: return "legacy";
    case KeepAlive::Budgeted: return "budget";
    }
    return "unknown";
}

TimeNs TargetGapTicks(uint64_t hz, double refreshHz, TimeNs marginNs) {
    if (!hz || !std::isfinite(refreshHz) || refreshHz <= 1.0 || marginNs < 0) return 0;
    const double gap = static_cast<double>(hz) * (1.0 / refreshHz - Seconds(marginNs));
    return gap >= 1.0 && gap < static_cast<double>((std::numeric_limits<TimeNs>::max)())
        ? static_cast<TimeNs>(gap) : 0;
}

RepeatDecision PlanRepeat(const RepeatBudget& b, TimeNs now, TimeNs nextCut) {
    if (b.mode == KeepAlive::Off || b.lastContent <= 0) return {};
    const TimeNs progress = std::max(b.lastContent, b.lastProgress);
    if (b.longStall > 0 && now - progress >= b.longStall) return {{}, 0, true};
    if (nextCut <= b.lastContent) return {};
    if (b.mode == KeepAlive::Legacy5x) {
        const TimeNs anchor = std::max(progress, b.consumedThrough);
        if (b.legacyInterval <= 0 || anchor >= nextCut || b.legacyInterval >= nextCut - anchor) return {};
        if (now >= nextCut) return {{}, 1};
        return {anchor + b.legacyInterval};
    }
    if (b.targetGap <= 0 || b.submitOffset < 0 ||
        b.submitOffset > (std::numeric_limits<TimeNs>::max)() - nextCut) return {};
    // Divide the predicted Present-to-Present window, but never schedule into the real input cut.
    const TimeNs delta = nextCut + b.submitOffset - b.lastContent;
    const TimeNs parts = 1 + (delta - 1) / b.targetGap;
    // Defensive bound for malformed clocks, also bounds the remainder product below.
    if (parts > 1'000'000) return {{}, 0, true};
    const auto at = [&](TimeNs j) { return b.lastContent + j * (delta / parts) + j * (delta % parts) / parts; };
    const auto firstAfter = [&](TimeNs time) {
        TimeNs lo = 1, hi = parts;
        while (lo < hi) {
            const TimeNs mid = lo + (hi - lo) / 2;
            if (at(mid) <= time) lo = mid + 1;
            else hi = mid;
        }
        return lo;
    };
    const TimeNs first = firstAfter(b.consumedThrough);
    const TimeNs end = firstAfter(nextCut - 1);
    if (first >= end) return {};
    const TimeNs dueEnd = std::min(end, firstAfter(now));
    if (now >= nextCut) return {{}, static_cast<uint64_t>(dueEnd - first)};
    if (dueEnd <= first) return {at(first)};
    // Coalesce missed wakeups, never replay a backlog. A very late last candidate is no longer useful.
    const TimeNs latest = at(dueEnd - 1);
    if (now - latest >= b.targetGap) {
        return {dueEnd < end ? std::optional{at(dueEnd)} : std::nullopt, static_cast<uint64_t>(dueEnd - first)};
    }
    return {latest, static_cast<uint64_t>(dueEnd - first - 1)};
}

const char* RepeatResultName(RepeatResult result) {
    constexpr std::array names{"presented", "present_failed", "occluded", "off", "not_due", "guard",
        "unsupported", "mask", "no_cache", "busy_slot", "long_stall", "missed", "wait_timeout", "wait_failed"};
    static_assert(names.size() == static_cast<size_t>(RepeatResult::Count));
    return names[static_cast<size_t>(result)];
}

std::optional<RepeatResult> CheckRepeatWindow(const RepeatWindow& w, TimeNs now) {
    if (w.candidate <= 0 || now < w.candidate) return RepeatResult::NotDue;
    if (w.cut - now <= w.guard) return RepeatResult::Guard;
    if (w.longStall > 0 && now - w.lastProgress >= w.longStall) return RepeatResult::LongStall;
    return {};
}

std::optional<RepeatResult> CheckRepeatCache(bool enabled, bool tearing, bool masked, bool valid) {
    if (!enabled) return RepeatResult::Off;
    if (!tearing) return RepeatResult::Unsupported;
    if (masked) return RepeatResult::Mask;
    if (!valid) return RepeatResult::NoCache;
    return {};
}

std::optional<RepeatResult> CheckRepeatSlot(uint64_t completed, uint64_t required) {
    return completed < required ? std::optional{RepeatResult::Busy} : std::nullopt;
}

TimeNs RepeatGuard::Ticks(uint64_t hz) const {
    return static_cast<TimeNs>(std::ceil(written_ ? emaP99_ + static_cast<double>(hz) * .0001
                                                : static_cast<double>(hz) * .0003));
}
void RepeatGuard::Observe(TimeNs duration) {
    samples_[written_++ % samples_.size()] = duration;
    auto sorted = samples_;
    const auto count = std::min(written_, samples_.size());
    const auto rank = (99 * count + 99) / 100 - 1;
    std::nth_element(sorted.begin(), sorted.begin() + rank, sorted.begin() + count);
    const double p99 = static_cast<double>(sorted[rank]);
    emaP99_ = written_ == 1 ? p99 : .85 * emaP99_ + .15 * p99;
}
} // namespace vrr::core
