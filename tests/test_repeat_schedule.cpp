#include "TestHarness.hpp"
#include "vrr/core/RepeatSchedule.hpp"

using namespace vrr::core;

VRR_TEST(repeat_schedule, one_second_and_gap_bound) {
    constexpr TimeNs sec = 1'000'000'000;
    for (const int fps : {240, 300}) {
        uint64_t repeats = 0;
        for (int i = 0; i < fps; ++i) {
            const auto open = 1 + sec * i / fps, cut = 1 + sec * (i + 1) / fps;
            RepeatBudget budget{.mode = KeepAlive::Budgeted, .lastContent = open,
                                .targetGap = TargetGapTicks(sec, 540)};
            auto now = open;
            while (const auto next = PlanRepeat(budget, now, cut).candidate) {
                VRR_CHECK(*next - now <= budget.targetGap && *next > now);
                now = budget.consumedThrough = *next;
                ++repeats;
            }
            VRR_CHECK(cut - now <= budget.targetGap);
        }
        VRR_CHECK(repeats == static_cast<uint64_t>(fps == 240 ? 480 : 300));
    }
}

VRR_TEST(repeat_schedule, jitter_coalescing_stall_and_legacy) {
    RepeatBudget b{.mode = KeepAlive::Budgeted, .lastContent = 100, .targetGap = 1851,
                   .legacyInterval = 370, .longStall = 10000};
    VRR_CHECK(PlanRepeat(b, 100, 5100).candidate == 1766);
    const auto late = PlanRepeat(b, 3800, 5100);
    VRR_CHECK(late.candidate == 3433 && late.missed == 1);
    b.consumedThrough = *late.candidate;
    VRR_CHECK(!PlanRepeat(b, 3800, 5100).candidate);
    VRR_CHECK(PlanRepeat(b, 12000, 15100).stalled);
    b.mode = KeepAlive::Legacy5x;
    b.lastProgress = 3900;
    VRR_CHECK(PlanRepeat(b, 4000, 5100).candidate == 4270);
    b.mode = KeepAlive::Off;
    VRR_CHECK(!PlanRepeat(b, 4000, 5100).candidate);
}

VRR_TEST(repeat_schedule, rejection_precedes_single_nonblocking_wait) {
    int waits = 0, submits = 0;
    bool tear = true, mask = false, cache = true, ready = true, timeout = false;
    const RepeatWindow window{.candidate = 200, .cut = 1000, .guard = 300,
                              .lastProgress = 100, .longStall = 1500};
    const auto attempt = [&](TimeNs now) {
        if (const auto why = CheckRepeatWindow(window, now)) return *why;
        if (const auto why = CheckRepeatCache(true, tear, mask, cache)) return *why;
        if (const auto why = CheckRepeatSlot(ready ? 5 : 4, 5)) return *why;
        ++waits;
        if (timeout) return RepeatResult::WaitTimeout;
        ++submits;
        return RepeatResult::Presented;
    };
    VRR_CHECK(attempt(199) == RepeatResult::NotDue);
    VRR_CHECK(attempt(700) == RepeatResult::Guard);
    ready = false;
    VRR_CHECK(attempt(200) == RepeatResult::Busy);
    ready = true;
    cache = false;
    VRR_CHECK(attempt(200) == RepeatResult::NoCache);
    mask = true;
    VRR_CHECK(attempt(200) == RepeatResult::Mask);
    tear = false;
    VRR_CHECK(attempt(200) == RepeatResult::Unsupported);
    VRR_CHECK(waits == 0 && submits == 0);
    tear = cache = true;
    mask = false;
    timeout = true;
    VRR_CHECK(attempt(200) == RepeatResult::WaitTimeout && waits == 1 && submits == 0);
    timeout = false;
    VRR_CHECK(attempt(201) == RepeatResult::Presented && waits == 2 && submits == 1);
    VRR_CHECK(CheckRepeatWindow({200, 2000, 300, 100, 1500}, 1600) == RepeatResult::LongStall);
}

VRR_TEST(repeat_schedule, prediction_change_and_guard_ema) {
    RepeatBudget b{.mode = KeepAlive::Budgeted, .lastContent = 100, .targetGap = 1851};
    const auto first = PlanRepeat(b, 100, 4300);
    VRR_CHECK(first.candidate == 1500);
    b.consumedThrough = *first.candidate;
    VRR_CHECK(PlanRepeat(b, 1500, 3400).candidate == 1750); // repartition; never replay consumed candidates
    b.submitOffset = 500;
    VRR_CHECK(PlanRepeat(b, 1500, 3400).candidate == 2633);
    RepeatGuard guard;
    VRR_CHECK(guard.Ticks(10'000'000) == 3000);
    guard.Observe(2500);
    VRR_CHECK(guard.Ticks(10'000'000) == 3500);
    guard.Observe(4500);
    VRR_CHECK(guard.Ticks(10'000'000) == 3800);
    guard.Reset();
    VRR_CHECK(guard.Ticks(10'000'000) == 3000);
}

VRR_TEST(repeat_schedule, long_stall_wins_after_deadline_or_exhausted_candidates) {
    for (const auto mode : {KeepAlive::Budgeted, KeepAlive::Legacy5x}) {
        RepeatBudget b{.mode = mode, .lastContent = 100, .consumedThrough = 400,
                       .targetGap = 100, .legacyInterval = 100, .longStall = 300};
        for (const auto cut : {400, 450, 100}) {
            const auto result = PlanRepeat(b, 401, cut);
            VRR_CHECK(result.stalled && !result.candidate);
        }
        b.lastProgress = 390;
        VRR_CHECK(!PlanRepeat(b, 401, 450).stalled);
    }
}

VRR_TEST(repeat_schedule, target_gap_rejects_invalid_clock_refresh_and_margin) {
    constexpr uint64_t hz = 10'000'000;
    VRR_CHECK(TargetGapTicks(0, 540.0) == 0);
    VRR_CHECK(TargetGapTicks(hz, 1.0) == 0);
    VRR_CHECK(TargetGapTicks(hz, 0.0) == 0);
    VRR_CHECK(TargetGapTicks(hz, 500.0, 2'000'000) == 0);
    VRR_CHECK(TargetGapTicks(hz, 500.0, 2'000'001) == 0);
    VRR_CHECK(TargetGapTicks(hz, 540.0, 50'000) == 18'018);
}
