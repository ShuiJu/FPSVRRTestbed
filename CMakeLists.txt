cmake_minimum_required(VERSION 3.24)
project(FPSVrrLab VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(VRR_BUILD_TESTS "Build vrr_tests unit test suite" ON)
# Reserved for later milestones (intentionally OFF / not wired to missing sources yet):
# option(VRR_BUILD_APP       "M2 DX12 experiment bench application" OFF)
# option(VRR_ENABLE_REFLEX   "M3 NVIDIA Reflex via Streamline / NVAPI" OFF)
# option(VRR_ENABLE_ANTILAG2 "M3 AMD Anti-Lag 2 via ffx_antilag2_dx12.h" OFF)

include(cmake/Dependencies.cmake)

add_library(vrr_core STATIC
    src/core/FrametimeStats.cpp
    src/core/CapFrameXImporter.cpp
    src/core/QuantileWarper.cpp
    src/core/LoadModulator.cpp
    src/core/FramePacer.cpp
    src/core/InputScore.cpp
    src/core/TelemetryAnalyzer.cpp
    src/core/BlindTestController.cpp
)

target_include_directories(vrr_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(vrr_core PUBLIC nlohmann_json::nlohmann_json)

if(WIN32)
    target_link_libraries(vrr_core PUBLIC winmm)
endif()

target_compile_options(vrr_core PUBLIC
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /utf-8 /permissive- /EHsc>
)
target_compile_definitions(vrr_core PUBLIC
    $<$<PLATFORM_ID:Windows>:WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE>
)

if(VRR_BUILD_TESTS)
    enable_testing()
    add_executable(vrr_tests
        tests/test_main.cpp
        tests/test_stats_and_importer.cpp
        tests/test_quantile_warper.cpp
        tests/test_load_modulator.cpp
        tests/test_frame_pacer.cpp
        tests/test_input_score.cpp
        tests/test_telemetry.cpp
        tests/test_blind_controller.cpp
    )
    target_link_libraries(vrr_tests PRIVATE vrr_core)
    target_compile_options(vrr_tests PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4 /utf-8 /permissive- /EHsc>
    )
    target_compile_definitions(vrr_tests PRIVATE
        VRR_CS2_SAMPLE_JSON="C:/Users/Admin/Documents/CapFrameX/Captures/CapFrameX-cs2.exe-2026-07-20T155531.json"
    )

    set(VRR_TEST_SUITES
        stats_and_importer
        quantile_warper
        load_modulator
        frame_pacer
        input_score
        telemetry
        blind_controller
    )
    foreach(suite IN LISTS VRR_TEST_SUITES)
        add_test(NAME ${suite} COMMAND vrr_tests --suite ${suite})
    endforeach()
endif()
