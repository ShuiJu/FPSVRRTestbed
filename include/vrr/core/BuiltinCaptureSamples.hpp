#pragma once

#include <cstddef>

namespace vrr::core {

struct BuiltinCaptureSample {
    const char* label;
    const char* filename;
};

inline constexpr size_t kQuickBuiltinSampleCount = 3;

inline constexpr BuiltinCaptureSample kBuiltinCaptureSamples[] = {
    {"Reflex 100 (纯净)", "cs2_rtss_reflex_100_clean_004128.json"},
    {"Async 100 (纯净)", "cs2_rtss_async_100_clean_004145.json"},
    {"Reflex 100 (含传感器)", "cs2_rtss_reflex_100_235536.json"},
    {"Async 100 #1 (含传感器)", "cs2_rtss_async_100_235556.json"},
    {"Async 100 #2 (含传感器)", "cs2_rtss_async_100_235621.json"},
    {"fps_max 240", "cs2_fpsmax_240_043529.json"},
    {"RTSS Async 240", "cs2_rtss_async_240_043655.json"},
    {"RTSS Back Edge 240", "cs2_rtss_backedge_240_043620.json"},
    {"RTSS Front Edge 240", "cs2_rtss_frontedge_240_043635.json"},
    {"休闲瓶颈 392 FPS", "cs2_casual_bottleneck_045030.json"},
    {"Reflex 自动 457", "cs2_gsync_vsync_reflex_auto457_044004.json"},
    {"RTSS Async 457 #1", "cs2_rtss_async_457_run1_044218.json"},
    {"RTSS Async 457 #2", "cs2_rtss_async_457_run2_044312.json"},
    {"RTSS Async 470", "cs2_rtss_async_470_044117.json"},
    {"RTSS Async 490", "cs2_rtss_async_490_044200.json"},
    {"不锁帧 740 FPS", "cs2_uncapped_740_043722.json"},
    {"2026-12-25 Async 240", "cs2_20261225_async_240.csv"},
    {"2026-12-25 Async 457", "cs2_20261225_async_457.csv"},
    {"2026-12-25 Reflex 457", "cs2_20261225_reflex_457.csv"},
    {"2026-12-25 Reflex 自动 459 (VSync)", "cs2_20261225_vsauto_459.csv"},
    {"2026-12-25 NV 限帧 240", "cs2_20261225_nv_240.csv"},
};

inline constexpr size_t kLatestQuickSampleIndices[] = {16, 17, 18, 20};

} // namespace vrr::core
