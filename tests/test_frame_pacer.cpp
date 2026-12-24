#include "TestHarness.hpp"
#include "vrr/core/FramePacer.hpp"

#include <algorithm>
#include <cmath>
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
