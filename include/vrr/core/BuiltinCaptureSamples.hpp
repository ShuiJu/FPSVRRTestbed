#pragma once

namespace vrr::core {

struct BuiltinCaptureSample {
    const char* label;
    const char* filename;
};

inline constexpr BuiltinCaptureSample kBuiltinCaptureSamples[] = {
    {"RTSS Reflex 100", "cs2_rtss_reflex_100_235536.json"},
    {"Async 100 #1", "cs2_rtss_async_100_235556.json"},
    {"Async 100 #2", "cs2_rtss_async_100_235621.json"},
};

} // namespace vrr::core
