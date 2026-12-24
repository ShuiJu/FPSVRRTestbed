include(FetchContent)

FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
    GIT_SHALLOW    TRUE
)

set(JSON_BuildTests OFF CACHE INTERNAL "")
set(JSON_Install OFF CACHE INTERNAL "")
FetchContent_MakeAvailable(nlohmann_json)

if(WIN32 AND (VRR_ENABLE_REFLEX OR VRR_ENABLE_ANTILAG2))
    if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR MSVC_CXX_ARCHITECTURE_ID MATCHES "^ARM")
        message(FATAL_ERROR "The official Reflex and Anti-Lag 2 integrations require an x64 build (-A x64).")
    endif()
endif()

if(WIN32 AND VRR_ENABLE_REFLEX)
    FetchContent_Declare(nvapi
        GIT_REPOSITORY https://github.com/NVIDIA/nvapi.git
        GIT_TAG main
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR _none
    )
    message(STATUS "Using official NVIDIA NVAPI; offline builds can set FETCHCONTENT_SOURCE_DIR_NVAPI to a local NVIDIA/nvapi checkout.")
    FetchContent_MakeAvailable(nvapi)
    if(NOT EXISTS "${nvapi_SOURCE_DIR}/nvapi.h" OR NOT EXISTS "${nvapi_SOURCE_DIR}/amd64/nvapi64.lib")
        message(FATAL_ERROR "NVIDIA/nvapi checkout at '${nvapi_SOURCE_DIR}' must contain nvapi.h and amd64/nvapi64.lib.")
    endif()
    add_library(vrr_nvapi INTERFACE)
    target_include_directories(vrr_nvapi SYSTEM INTERFACE "${nvapi_SOURCE_DIR}")
    target_link_libraries(vrr_nvapi INTERFACE "${nvapi_SOURCE_DIR}/amd64/nvapi64.lib")
endif()

if(WIN32 AND VRR_ENABLE_ANTILAG2)
    FetchContent_Declare(antilag2_sdk
        GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/AntiLag2-SDK.git
        GIT_TAG main
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR _none
    )
    message(STATUS "Using official AMD Anti-Lag 2 SDK; offline builds can set FETCHCONTENT_SOURCE_DIR_ANTILAG2_SDK to a local AntiLag2-SDK checkout.")
    FetchContent_MakeAvailable(antilag2_sdk)
    file(GLOB_RECURSE ANTILAG2_HEADERS "${antilag2_sdk_SOURCE_DIR}/ffx_antilag2_dx12.h")
    list(LENGTH ANTILAG2_HEADERS ANTILAG2_HEADER_COUNT)
    if(NOT ANTILAG2_HEADER_COUNT EQUAL 1)
        message(FATAL_ERROR "Expected one ffx_antilag2_dx12.h under '${antilag2_sdk_SOURCE_DIR}', found ${ANTILAG2_HEADER_COUNT}: ${ANTILAG2_HEADERS}")
    endif()
    get_filename_component(ANTILAG2_INCLUDE_DIR "${ANTILAG2_HEADERS}" DIRECTORY)
    add_library(vrr_antilag2 INTERFACE)
    target_include_directories(vrr_antilag2 SYSTEM INTERFACE "${ANTILAG2_INCLUDE_DIR}")
endif()
