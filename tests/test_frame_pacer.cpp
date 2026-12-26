#include "TestHarness.hpp"
#include "vrr/core/FramePacer.hpp"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <thread>
#include <cstdio>
#include <vector>

using namespace vrr::core;

VRR_TEST(frame_pacer, phase_locked_300fps_100frames) {
    FramePacer pacer;
    std::printf("  high-res timer available=%d\n", pacer.IsHighResTimerAvailable() ? 1 : 0);
    pacer.Calibrate(8);
    std::printf("  calibrated wakeMarginMs=%.3f\n", pacer.GetWakeMarginMs());
    VRR_CHECK(pacer.GetWakeMarginMs() >= 0.25);
    VRR_CHECK(pacer.GetWakeMarginMs() <= 1.5);
    pacer.SetMode(PacingMode::PhaseLocked);
    pacer.Reset();

    const double target = 1000.0 / 300.0;
    std::vector<double> intervals;
    intervals.reserve(100);
    for (int i = 0; i < 100; ++i) {
        intervals.push_back(pacer.WaitFrame(target));
    }
    double sum = 0.0, maxDev = 0.0;
    for (double v : intervals) {
        sum += v;
        maxDev = std::max(maxDev, std::abs(v - target));
    }
    const double mean = sum / static_cast<double>(intervals.size());
    double ss = 0.0;
    for (double v : intervals) ss += (v - mean) * (v - mean);
    const double sd = std::sqrt(ss / static_cast<double>(intervals.size() - 1));
    std::printf("  FramePacer 100 frames @3.3333ms: mean=%.4f ms, stddev=%.4f ms, maxDev=%.4f ms\n", mean, sd,
                maxDev);
    // Exclude the very first interval from mean check (starts from idle).
    double sumRest = 0.0;
    for (size_t i = 1; i < intervals.size(); ++i) sumRest += intervals[i];
    const double meanRest = sumRest / static_cast<double>(intervals.size() - 1);
    std::printf("  (excluding first interval: mean=%.4f ms, first=%.4f ms)\n", meanRest, intervals[0]);
    VRR_CHECK(meanRest >= 2.8 && meanRest <= 3.9);
    VRR_CHECK(sd < 0.5);
}

VRR_TEST(frame_pacer, relative_interval_no_deadlock) {
    FramePacer pacer;
    pacer.SetMode(PacingMode::RelativeInterval);
    pacer.SetWakeMarginMs(0.5);
    pacer.Reset();
    VRR_CHECK(pacer.GetMode() == PacingMode::RelativeInterval);
    const double target = 2.0;
    double sum = 0.0;
    for (int i = 0; i < 20; ++i) {
        const double dt = pacer.WaitFrame(target);
        VRR_CHECK(dt > 0.0);
        VRR_CHECK(dt < 100.0);
        sum += dt;
    }
    std::printf("  RelativeInterval 20 frames @2ms: mean=%.4f ms\n", sum / 20.0);
    VRR_CHECK(sum / 20.0 > 1.0);
    VRR_CHECK(pacer.GetWakeMarginMs() > 0.0);
}

VRR_TEST(frame_pacer, invalid_interval_is_safe) {
    FramePacer pacer;
    pacer.SetWakeMarginMs(0.3);
    pacer.Reset();
    for (int i = 0; i < 3; ++i) {
        const double dt = pacer.WaitFrame(0.0);
        VRR_CHECK(std::isfinite(dt));
        VRR_CHECK(dt >= 0.0);
    }
}

VRR_TEST(frame_pacer, tearing_keep_alive_interval_math) {
    VRR_CHECK(std::abs(ComputeTearingKeepAliveIntervalMs(144.0) - 1000.0 / 144.0 / 5.0) < 0.0001);
    VRR_CHECK(std::abs(ComputeTearingKeepAliveIntervalMs(540.0) - 1000.0 / 540.0 / 5.0) < 0.0001);
    VRR_CHECK(ComputeTearingKeepAliveIntervalMs(50.0) == 2.0);
    VRR_CHECK(ComputeTearingKeepAliveIntervalMs(2000.0) == 0.20);
    for (double hz : {0.0, 1.0, -1.0, static_cast<double>(NAN), static_cast<double>(INFINITY), -static_cast<double>(INFINITY)}) {
        VRR_CHECK(ComputeTearingKeepAliveIntervalMs(hz) == 2.0);
    }
}

VRR_TEST(frame_pacer, wait_frame_with_keep_alive_pumps_and_preserves_cadence) {
    FramePacer pacer;
    pacer.SetMode(PacingMode::RelativeInterval);
    int calls = 0;
    const double elapsed = pacer.WaitFrameWithKeepAlive(40.0, 3.0, 2.0, [&] {
        ++calls;
        return false;
    });
    VRR_CHECK(calls == 1);
    VRR_CHECK(elapsed >= 35.0 && elapsed < 300.0);
    calls = 0;
    std::vector<double> callbackTimes;
    pacer.WaitFrameWithKeepAlive(40.0, 3.0, 2.0, [&] {
        ++calls;
        callbackTimes.push_back(FramePacer::QueryTimeMs());
        return true;
    });
    VRR_CHECK(calls >= 2);
    for (size_t i = 1; i < callbackTimes.size(); ++i) {
        VRR_CHECK(callbackTimes[i] - callbackTimes[i - 1] >= 2.9);
    }
    pacer.Reset();
    pacer.SetMode(PacingMode::PhaseLocked);
    const double start = FramePacer::QueryTimeMs();
    for (int frame = 0; frame < 4; ++frame) {
        int frameCalls = 0;
        pacer.WaitFrameWithKeepAlive(20.0, 2.0, 2.0, [&] { ++frameCalls; return true; });
        VRR_CHECK(frameCalls >= 2);
    }
    const double total = FramePacer::QueryTimeMs() - start;
    VRR_CHECK(total >= 72.0 && total < 200.0);
}

VRR_TEST(frame_pacer, keep_alive_fallback_and_phase_schedule) {
    FramePacer pacer;
    pacer.SetMode(PacingMode::PhaseLocked);
    int calls = 0;
    auto callback = [&] { ++calls; return true; };
    const double start = FramePacer::QueryTimeMs();
    pacer.WaitFrameWithKeepAlive(10.0, 0.0, 2.0, callback);
    pacer.WaitFrameWithKeepAlive(10.0, NAN, 2.0, callback);
    pacer.WaitFrameWithKeepAlive(10.0, -1.0, 2.0, callback);
    pacer.WaitFrameWithKeepAlive(10.0, INFINITY, 2.0, callback);
    pacer.WaitFrameWithKeepAlive(10.0, 2.0, 2.0, {});
    pacer.WaitFrameWithKeepAlive(10.0, 100.0, 2.0, callback);
    const double elapsed = FramePacer::QueryTimeMs() - start;
    VRR_CHECK(calls == 0);
    VRR_CHECK(elapsed >= 50.0 && elapsed < 300.0);
}

VRR_TEST(frame_pacer, keep_alive_adapts_to_callback_cost) {
    FramePacer pacer;
    pacer.SetMode(PacingMode::RelativeInterval);
    int calls = 0;
    double lastStart = 0.0;
    const double start = FramePacer::QueryTimeMs();
    const double elapsed = pacer.WaitFrameWithKeepAlive(45.0, 3.0, 2.0, [&] {
        ++calls;
        lastStart = FramePacer::QueryTimeMs();
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
        return true;
    });
    VRR_CHECK(calls >= 1);
    VRR_CHECK(lastStart - start < 39.0);
    VRR_CHECK(elapsed >= 40.0 && elapsed < 300.0);
}

VRR_TEST(frame_pacer, keep_alive_shares_phase_with_wait_frame) {
    FramePacer pacer;
    pacer.SetMode(PacingMode::PhaseLocked);
    const double start = FramePacer::QueryTimeMs();
    pacer.WaitFrame(15.0);
    const double elapsed = pacer.WaitFrameWithKeepAlive(15.0, 2.0, 2.0, [] { return true; });
    const double total = FramePacer::QueryTimeMs() - start;
    VRR_CHECK(elapsed > 0.0 && elapsed < 200.0);
    VRR_CHECK(total >= 25.0 && total < 300.0);
}

VRR_TEST(frame_pacer, off_bypasses_repeat_callback_and_skip_observer) {
    FramePacer pacer;
    int calls = 0;
    pacer.WaitFrameWithRepeats(1.0, 0, {.mode = KeepAlive::Off},
        [&](const RepeatWindow&) { ++calls; return RepeatResult::Presented; },
        [&](RepeatResult, uint64_t) { ++calls; });
    VRR_CHECK(calls == 0);
}

VRR_TEST(frame_pacer, busy_and_timeout_do_not_refresh_stall_anchor) {
    FramePacer pacer;
    pacer.SetMode(PacingMode::RelativeInterval);
    const auto hz = FramePacer::QueryFrequency();
    const auto origin = FramePacer::QueryCounter();
    int calls = 0;
    uint64_t stalls = 0;
    bool progressUnchanged = true;
    pacer.WaitFrameWithRepeats(100.0, origin,
        {.mode = KeepAlive::Budgeted, .lastContent = origin, .targetGap = hz / 400, .longStall = hz / 25},
        [&](const RepeatWindow& window) {
            progressUnchanged &= window.lastProgress == origin;
            return ++calls % 2 ? RepeatResult::Busy : RepeatResult::WaitTimeout;
        },
        [&](RepeatResult reason, uint64_t n) {
            if (reason == RepeatResult::LongStall) stalls += n;
        });
    VRR_CHECK(calls >= 2 && progressUnchanged);
    VRR_CHECK(stalls == 1);
}

VRR_TEST(frame_pacer, no_cache_stops_further_repeat_callbacks) {
    FramePacer pacer;
    pacer.SetMode(PacingMode::RelativeInterval);
    const auto origin = FramePacer::QueryCounter();
    int calls = 0;
    pacer.WaitFrameWithRepeats(35.0, origin,
        {.mode = KeepAlive::Budgeted, .lastContent = origin, .targetGap = FramePacer::QueryFrequency() / 400},
        [&](const RepeatWindow&) { ++calls; return RepeatResult::NoCache; }, {});
    VRR_CHECK(calls == 1);
}
