cmake_minimum_required(VERSION 3.24)
project(hoi4mt VERSION 0.4.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    # Use static runtime (/MT) so version.dll has zero external VC++ redistributable
    # dependency and does not share CRT heap state with hoi4.exe.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/W4 /MP /Zi /EHsc /permissive- /utf-8)
    add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()

include(FetchContent)

# 1. mimalloc (static library, MI_OVERRIDE=OFF so ONLY explicit hoi4.exe hooks route to mimalloc)
set(MI_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(MI_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(MI_BUILD_OBJECT OFF CACHE BOOL "" FORCE)
set(MI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MI_OVERRIDE OFF CACHE BOOL "" FORCE)
set(MI_WIN_REDIRECT OFF CACHE BOOL "" FORCE)
set(MI_SKIP_COLLECT_ON_EXIT ON CACHE BOOL "" FORCE)

FetchContent_Declare(
    mimalloc
    GIT_REPOSITORY https://github.com/microsoft/mimalloc.git
    GIT_TAG v2.1.9
    GIT_SHALLOW TRUE
)

# 2. SafetyHook + Zydis (x64 inline hooking with instruction relocation)
set(SAFETYHOOK_FETCH_ZYDIS ON CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_DOXYGEN OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    safetyhook
    GIT_REPOSITORY https://github.com/cursey/safetyhook.git
    GIT_TAG v0.6.4
    GIT_SHALLOW TRUE
)

# 3. toml++ (header-only TOML v1.0 parser)
FetchContent_Declare(
    tomlplusplus
    GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git
    GIT_TAG v3.4.0
    GIT_SHALLOW TRUE
)

# 4. zlib-ng v2.2.4 (static library with runtime CPUID dispatch: SSE2 baseline + AVX2/PCLMULQDQ auto)
set(ZLIB_COMPAT OFF CACHE BOOL "" FORCE)
set(ZLIB_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(ZLIBNG_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(WITH_GTEST OFF CACHE BOOL "" FORCE)
set(WITH_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(WITH_OPTIM ON CACHE BOOL "" FORCE)
set(WITH_NEW_STRATEGIES ON CACHE BOOL "" FORCE)

FetchContent_Declare(
    zlibng
    GIT_REPOSITORY https://github.com/zlib-ng/zlib-ng.git
    GIT_TAG 2.2.4
    GIT_SHALLOW TRUE
)

FetchContent_MakeAvailable(mimalloc safetyhook tomlplusplus zlibng)

# Core reusable static library (shared between version.dll and unit tests)
add_library(hoi4mt_core STATIC
    src/core/logger.cpp
    src/core/config.cpp
    src/core/aob_scanner.cpp
    src/core/conflict_guard.cpp
    src/core/crash_guard.cpp
    src/core/offset_resolver.cpp
    src/core/power_guard.cpp
    src/threading/topology.cpp
    src/threading/work_stealing_pool.cpp
    src/profiling/trace_profiler.cpp
)
target_include_directories(hoi4mt_core PUBLIC src)
target_link_libraries(hoi4mt_core PUBLIC tomlplusplus::tomlplusplus mimalloc-static Zydis zlibstatic)
if(WIN32)
    target_link_libraries(hoi4mt_core PUBLIC Synchronization.lib)
endif()

# Proxy DLL target: version.dll
add_library(version SHARED
    src/dllmain.cpp
    src/proxy/version_proxy.cpp
    src/proxy/version.def
    src/hooks/allocator_hooks.cpp
    src/hooks/startup_vfs_hooks.cpp
    src/hooks/compression_hooks.cpp
    src/hooks/scheduler_hooks.cpp
    src/hooks/phase2_hooks.cpp
    src/hooks/phase3_hooks.cpp
    src/hooks/phase4_leaf_hooks.cpp
    src/hooks/profiler_hooks.cpp
    src/hooks/hook_manager.cpp
)
target_include_directories(version PRIVATE src)
target_link_libraries(version PRIVATE
    hoi4mt_core
    safetyhook::safetyhook
    mimalloc-static
)
set_target_properties(version PROPERTIES
    OUTPUT_NAME "version"
    PREFIX ""
    SUFFIX ".dll"
)
if(MSVC)
    target_link_options(version PRIVATE /DEBUG:FULL /PDBALTPATH:version.pdb /OPT:REF /OPT:ICF)
endif()

# Unit & stress tests
enable_testing()
add_executable(hoi4mt_tests
    tests/test_main.cpp
)
target_link_libraries(hoi4mt_tests PRIVATE hoi4mt_core)
add_test(NAME hoi4mt_unit_tests COMMAND hoi4mt_tests)

add_executable(lab4_tests tests/lab4_tests.cpp)
target_link_libraries(lab4_tests PRIVATE hoi4mt_core)
add_test(NAME lab4_tests COMMAND lab4_tests "${CMAKE_CURRENT_SOURCE_DIR}/profiles/lab4.toml")

add_executable(memory_trial tests/memory_trial.cpp)
target_link_libraries(memory_trial PRIVATE hoi4mt_core psapi)
add_test(NAME lazy_commit COMMAND memory_trial 0)
add_test(NAME eager_commit COMMAND memory_trial 1)
