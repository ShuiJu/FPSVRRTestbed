#pragma once

namespace vrr::core {

struct BuiltinCaptureSample {
    const char* label;
    const char* filename;
};

inline constexpr BuiltinCaptureSample kBuiltinCaptureSamples[] = {
    {"Reflex 100 (纯净)", "cs2_rtss_reflex_100_clean_004128.json"},
    {"Async 100 (纯净)", "cs2_rtss_async_100_clean_004145.json"},
    {"Reflex 100 (含传感器)", "cs2_rtss_reflex_100_235536.json"},
};

} // namespace vrr::core
