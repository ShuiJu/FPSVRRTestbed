cmake_minimum_required(VERSION 3.24)
project(FPSVrrLab VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(VRR_BUILD_TESTS "Build vrr_tests unit test suite" ON)
option(VRR_BUILD_APP "Build DX12 FPSVRRTestbed executable" ON)
option(VRR_ENABLE_REFLEX "Enable NVIDIA Reflex via official NVAPI" ON)
option(VRR_ENABLE_ANTILAG2 "Enable AMD Anti-Lag 2 header-only DX12 SDK" ON)

include(cmake/Dependencies.cmake)

add_library(vrr_core STATIC
    src/core/QueuePolicy.cpp
    src/core/FrameTrace.cpp
    src/core/FrametimeStats.cpp
    src/core/CapFrameXImporter.cpp
    src/core/QuantileWarper.cpp
    src/core/LoadModulator.cpp
    src/core/FramePacer.cpp
    src/core/RepeatSchedule.cpp
    src/core/InputScore.cpp
    src/core/InputTimeline.cpp
    src/core/ScoreV2.cpp
    src/core/AtomicOutputFile.cpp
    src/core/TelemetryAnalyzer.cpp
    src/core/BlindTestController.cpp
    src/core/TrialSchedule.cpp
    src/core/StudyReport.cpp
    src/core/Trajectory.cpp
    src/core/PracticePlan.cpp
    src/core/PracticeMetrics.cpp
    src/core/CausalTracker.cpp
    src/core/HumanLock.cpp
)

target_include_directories(vrr_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(vrr_core PUBLIC nlohmann_json::nlohmann_json)

if(WIN32)
    target_link_libraries(vrr_core PUBLIC winmm PRIVATE advapi32)
endif()

target_compile_options(vrr_core PUBLIC
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /fp:precise /utf-8 /permissive- /EHsc>
)
target_compile_definitions(vrr_core PUBLIC
    $<$<PLATFORM_ID:Windows>:WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE>
)

add_library(vrr_latency STATIC
    src/latency/ILowLatencyBackend.cpp
    src/latency/NvidiaReflexBackend.cpp
    src/latency/AmdAntiLag2Backend.cpp
)
target_link_libraries(vrr_latency PUBLIC vrr_core)
if(WIN32)
    target_link_libraries(vrr_latency PRIVATE d3d12 dxgi)
endif()
if(TARGET vrr_nvapi)
    target_compile_definitions(vrr_latency PUBLIC VRR_HAS_NVAPI=1)
    target_link_libraries(vrr_latency PRIVATE vrr_nvapi)
endif()
if(TARGET vrr_antilag2)
    target_compile_definitions(vrr_latency PUBLIC VRR_HAS_ANTILAG2=1)
    target_link_libraries(vrr_latency PRIVATE vrr_antilag2)
endif()

if(VRR_BUILD_TESTS)
    enable_testing()
    add_executable(vrr_tests
        tests/test_main.cpp
        tests/test_stats_and_importer.cpp
        tests/test_quantile_warper.cpp
        tests/test_load_modulator.cpp
        tests/test_frame_pacer.cpp
        tests/test_repeat_schedule.cpp
        tests/test_scene_policy.cpp
        tests/test_input_score.cpp
        tests/test_input_timeline.cpp
        tests/test_score_v2.cpp
        tests/test_telemetry.cpp
        tests/test_queue_policy.cpp
        tests/test_frame_trace.cpp
        tests/test_blind_controller.cpp
        tests/test_trial_schedule.cpp
        tests/test_study_report.cpp
        tests/test_low_latency.cpp
        tests/test_human_lock.cpp
        tests/test_trajectory.cpp
        tests/test_practice_plan.cpp
        tests/test_practice_metrics.cpp
        tests/test_causal_tracker.cpp
        tests/test_camera_guide.cpp
    )
    target_link_libraries(vrr_tests PRIVATE vrr_latency)
    target_compile_options(vrr_tests PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4 /fp:precise /utf-8 /permissive- /EHsc>
    )
    target_compile_definitions(vrr_tests PRIVATE
        VRR_CS2_SAMPLE_JSON="C:/Users/Admin/Documents/CapFrameX/Captures/CapFrameX-cs2.exe-2026-07-20T155531.json"
        VRR_SAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/samples"
    )

    set(VRR_TEST_SUITES
        stats_and_importer
        quantile_warper
        load_modulator
        frame_pacer
        repeat_schedule
        scene_policy
        input_score
        input_timeline
        score_v2
        telemetry
        blind_controller
        trial_schedule
        study_report
        low_latency
        human_lock
        trajectory
        practice_plan
        practice_metrics
        causal_tracker
        camera_guide
    )
    if(VRR_BUILD_APP AND WIN32)
        add_executable(vrr_console_contract tests/test_console_contract.cpp)
        target_include_directories(vrr_console_contract PRIVATE include)
        target_compile_definitions(vrr_console_contract PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
        target_compile_options(vrr_console_contract PRIVATE
            $<$<CXX_COMPILER_ID:MSVC>:/W4 /fp:precise /utf-8 /permissive- /EHsc>
        )
        add_test(NAME console_contract COMMAND vrr_console_contract)

        target_sources(vrr_tests PRIVATE src/app/SessionController.cpp src/app/InputRouter.cpp
            tests/test_session_controller.cpp tests/test_input_router.cpp)
        target_sources(vrr_tests PRIVATE src/app/MotionExperiment.cpp tests/test_motion_experiment.cpp)
        target_sources(vrr_tests PRIVATE src/app/RawInputSource.cpp src/app/ReportPaths.cpp
            tests/test_raw_input.cpp tests/test_report_paths.cpp)
        target_link_libraries(vrr_tests PRIVATE user32 ole32)
        list(APPEND VRR_TEST_SUITES motion_experiment raw_input report_paths session_controller input_router)
    endif()
    list(APPEND VRR_TEST_SUITES queue_policy frame_trace)
    foreach(suite IN LISTS VRR_TEST_SUITES)
        add_test(NAME ${suite} COMMAND vrr_tests --suite ${suite})
    endforeach()
endif()

if(VRR_BUILD_APP AND WIN32)
    find_program(VRR_FXC_EXE
        NAMES fxc.exe
        HINTS
            "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64"
        REQUIRED
    )

    set(VRR_GENERATED_SHADER_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated_shaders)
    file(MAKE_DIRECTORY ${VRR_GENERATED_SHADER_DIR})

    function(vrr_compile_shader HLSL_FILE ENTRY PROFILE OUT_HEADER OUT_SYMBOL)
        add_custom_command(
            OUTPUT ${VRR_GENERATED_SHADER_DIR}/${OUT_HEADER}
            COMMAND ${VRR_FXC_EXE} /nologo /T ${PROFILE} /E ${ENTRY}
                    /Fh ${VRR_GENERATED_SHADER_DIR}/${OUT_HEADER}
                    /Vn ${OUT_SYMBOL}
                    ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${HLSL_FILE}
            DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${HLSL_FILE}
            COMMENT "Compiling HLSL ${HLSL_FILE} ${ENTRY} (${PROFILE}) -> ${OUT_HEADER}"
            VERBATIM
        )
    endfunction()

    vrr_compile_shader(RangeScene.hlsl VSMain vs_5_0 RangeSceneVS.h g_RangeSceneVS)
    vrr_compile_shader(RangeScene.hlsl PSMain ps_5_0 RangeScenePS.h g_RangeScenePS)
    vrr_compile_shader(RangeScene.hlsl PSFixtureId ps_5_0 RangeSceneIdPS.h g_RangeSceneIdPS)
    vrr_compile_shader(SyntheticLoadCS.hlsl CSMain cs_5_0 SyntheticLoadCS.h g_SyntheticLoadCS)
    vrr_compile_shader(OverlayQuad.hlsl VSMain vs_5_0 OverlayQuadVS.h g_OverlayQuadVS)
    vrr_compile_shader(OverlayQuad.hlsl PSMain ps_5_0 OverlayQuadPS.h g_OverlayQuadPS)

    vrr_compile_shader(RangeScene.hlsl ReflectSceneLayout vs_5_0 RangeSceneLayout.h g_RangeSceneLayout)

    add_custom_target(vrr_shaders DEPENDS
        ${VRR_GENERATED_SHADER_DIR}/RangeSceneLayout.h
        ${VRR_GENERATED_SHADER_DIR}/RangeSceneVS.h
        ${VRR_GENERATED_SHADER_DIR}/RangeScenePS.h
        ${VRR_GENERATED_SHADER_DIR}/RangeSceneIdPS.h
        ${VRR_GENERATED_SHADER_DIR}/SyntheticLoadCS.h
        ${VRR_GENERATED_SHADER_DIR}/OverlayQuadVS.h
        ${VRR_GENERATED_SHADER_DIR}/OverlayQuadPS.h
    )

    add_library(vrr_render STATIC
        src/render/Dx12Context.cpp
        src/render/ShootingRangeScene.cpp
        src/render/SyntheticGpuLoad.cpp
        src/render/OslttFlashOverlay.cpp
        src/render/FrameReadbackExporter.cpp
    )
    target_include_directories(vrr_render PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${VRR_GENERATED_SHADER_DIR}
    )
    target_link_libraries(vrr_render PUBLIC
        vrr_core
        d3d12 dxgi d3dcompiler dxguid user32 gdi32 winmm windowscodecs ole32
    )
    target_compile_options(vrr_render PUBLIC
        $<$<CXX_COMPILER_ID:MSVC>:/W4 /fp:precise /utf-8 /permissive- /EHsc>
    )
    target_compile_definitions(vrr_render PUBLIC
        $<$<PLATFORM_ID:Windows>:WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE>
    )
    target_compile_definitions(vrr_render PRIVATE VRR_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
    add_dependencies(vrr_render
        vrr_shaders
    )
    add_executable(FPSVRRTestbed
        src/app/Win32Window.cpp
        src/app/RawInputSource.cpp
        src/app/ReportPaths.cpp
        src/app/InteractiveLab.cpp
        src/app/SessionController.cpp
        src/app/InputRouter.cpp
        src/app/MotionExperiment.cpp
        src/app/main.cpp
        src/ui/DebugConsoleUI.cpp
        src/ui/ConsoleTheme.cpp
        src/ui/ConsoleWidgets.cpp
        src/ui/WavePanel.cpp
        src/ui/MotionPanel.cpp
        src/ui/ScorePanel.cpp
        src/ui/LatencyPanel.cpp
        src/ui/MeasurementPanel.cpp
        src/ui/BlindWizard.cpp
        src/ui/VotePanel.cpp
        src/ui/HudOverlay.cpp
        src/ui/WorkbenchPanel.cpp
        src/ui/PracticePanel.cpp
        src/ui/ReviewPanel.cpp
    )
    target_link_libraries(FPSVRRTestbed PRIVATE vrr_render vrr_latency vrr_imgui ole32 shell32 uuid)
    target_compile_definitions(FPSVRRTestbed PRIVATE
        VRR_REPORT_DIR="${CMAKE_CURRENT_BINARY_DIR}/reports"
        VRR_SAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/samples"
    )
    set(VRR_SAMPLE_FILES
        cs2_rtss_reflex_100_clean_004128.json
        cs2_rtss_async_100_clean_004145.json
        cs2_rtss_reflex_100_235536.json
        cs2_rtss_async_100_235556.json
        cs2_rtss_async_100_235621.json
        cs2_fpsmax_240_043529.json
        cs2_rtss_async_240_043655.json
        cs2_rtss_backedge_240_043620.json
        cs2_rtss_frontedge_240_043635.json
        cs2_casual_bottleneck_045030.json
        cs2_gsync_vsync_reflex_auto457_044004.json
        cs2_rtss_async_457_run1_044218.json
        cs2_rtss_async_457_run2_044312.json
        cs2_rtss_async_470_044117.json
        cs2_rtss_async_490_044200.json
        cs2_uncapped_740_043722.json
        cs2_20261225_async_240.csv
        cs2_20261225_async_457.csv
        cs2_20261225_reflex_457.csv
        cs2_20261225_vsauto_459.csv
        cs2_20261225_nv_240.csv
    )
    list(TRANSFORM VRR_SAMPLE_FILES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/samples/")
    set(VRR_AGENT_FILES ct_sas.vrrmesh ct_sas.png t_phoenix.vrrmesh t_phoenix.png)
    list(TRANSFORM VRR_AGENT_FILES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/assets/agents/")
    add_custom_command(TARGET FPSVRRTestbed POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:FPSVRRTestbed>/samples"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${VRR_SAMPLE_FILES} "$<TARGET_FILE_DIR:FPSVRRTestbed>/samples"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:FPSVRRTestbed>/assets/agents"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${VRR_AGENT_FILES} "$<TARGET_FILE_DIR:FPSVRRTestbed>/assets/agents"
        VERBATIM
    )
    target_compile_options(FPSVRRTestbed PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4 /fp:precise /utf-8 /permissive- /EHsc>
    )
    target_compile_definitions(FPSVRRTestbed PRIVATE
        $<$<PLATFORM_ID:Windows>:WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE>
    )
endif()
