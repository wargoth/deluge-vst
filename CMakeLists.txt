cmake_minimum_required(VERSION 3.25)
cmake_policy(SET CMP0135 NEW)

project(deluge-vst
    VERSION 0.1.0
    DESCRIPTION "Deluge 1.3 Synth and FX VST3 Plugins"
    LANGUAGES C CXX
)

# Enforce native 64-bit C++23 without compiler extensions
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(CMAKE_SIZEOF_VOID_P LESS 8)
    message(FATAL_ERROR "deluge-vst requires a native 64-bit target (CMAKE_SIZEOF_VOID_P=${CMAKE_SIZEOF_VOID_P})")
endif()

include(CTest)
include(FetchContent)

option(DELUGE_VST_BUILD_HOST "Build JUCE AudioPluginHost extras for interactive Tier 3 testing" OFF)
option(DELUGE_VST_ENABLE_ASAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(DELUGE_VST_ENABLE_TSAN "Enable ThreadSanitizer" OFF)
option(DELUGE_VST_ENABLE_DSP_BOUNDS_CHECK "Enable DELUGE_DSP_BOUNDS_CHECK=1 in dsp/reverb/fx_engine.hpp" OFF)

if(DELUGE_VST_ENABLE_ASAN AND DELUGE_VST_ENABLE_TSAN)
    message(FATAL_ERROR "DELUGE_VST_ENABLE_ASAN and DELUGE_VST_ENABLE_TSAN are mutually exclusive")
endif()

# JUCE compile-time configuration (module flags are preprocessor definitions, not CMake cache vars)
if(DELUGE_VST_BUILD_HOST)
    set(JUCE_BUILD_EXTRAS ON CACHE BOOL "Build JUCE extras including AudioPluginHost" FORCE)
else()
    set(JUCE_BUILD_EXTRAS OFF CACHE BOOL "Skip JUCE extras" FORCE)
endif()

# Pinned third-party dependencies (all GPL-3.0-compatible; see UPSTREAM_SYNC.md)
FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        f72bad64d29715216226685810c5196bd0d79d77 # 8.0.9
    GIT_SHALLOW    TRUE
)

FetchContent_Declare(
    argon
    GIT_REPOSITORY https://github.com/stellar-aria/argon
    GIT_TAG        4b8efc4f4f21595d454e415fb619dd91223c0400
)

FetchContent_Declare(
    simde
    GIT_REPOSITORY https://github.com/simd-everywhere/simde
    GIT_TAG        71fd833d9666141edcd1d3c109a80e228303d8d7 # v0.8.2
    GIT_SHALLOW    TRUE
)

FetchContent_Declare(
    etl
    GIT_REPOSITORY https://github.com/ETLCPP/etl
    GIT_TAG        c882a9c5004d546bb23bd0f758ae40cd57d1b063 # 20.40.0
    GIT_SHALLOW    TRUE
)

FetchContent_Declare(
    Microsoft.GSL
    GIT_REPOSITORY https://github.com/microsoft/GSL.git
    GIT_TAG        152d6eb989a1ecd23fe9c9cfb2fb8cfc7c0cd0c1 # v4.2.2
    GIT_SHALLOW    TRUE
)

FetchContent_Declare(
    r8brain-free-src
    GIT_REPOSITORY https://github.com/avaneev/r8brain-free-src.git
    GIT_TAG        3c930bf6825c0cfea4a813210c83b1a650c820b5 # version-6.5
    GIT_SHALLOW    TRUE
)

set(GSL_TEST OFF CACHE BOOL "Disable Microsoft.GSL tests" FORCE)
set(GSL_INSTALL OFF CACHE BOOL "Disable Microsoft.GSL install" FORCE)

FetchContent_MakeAvailable(
    JUCE
    argon
    simde
    etl
    Microsoft.GSL
    r8brain-free-src
)

# Detect MSVC ABI frontend (both cl.exe and clang-cl)
set(_deluge_msvc_frontend OFF)
if((CMAKE_CXX_COMPILER_ID STREQUAL "MSVC") OR (CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC"))
    set(_deluge_msvc_frontend ON)
endif()

# Interface target for sanitizer flags (shared with third-party static targets like r8brain)
add_library(deluge_sanitizer_options INTERFACE)

if(DELUGE_VST_ENABLE_ASAN)
    if(_deluge_msvc_frontend)
        if(CMAKE_BUILD_TYPE STREQUAL "Debug")
            message(FATAL_ERROR "Windows ASan requires Release CRT (/MD); use RelWithDebInfo (e.g. windows-clangcl-asan)")
        endif()
        if(CMAKE_CONFIGURATION_TYPES)
            # Multi-config generators (Visual Studio / Ninja Multi-Config) do not know CMAKE_BUILD_TYPE at configure time.
            # Guard Debug config explicitly because Windows ASan requires Release CRT (/MD), not /MDd.
            target_compile_definitions(deluge_sanitizer_options INTERFACE
                $<$<CONFIG:Debug>:DELUGE_VST_UNSUPPORTED_WIN_DEBUG_ASAN=1>
            )
            set(_deluge_is_linkable_target_cfg
                "$<OR:$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>,$<STREQUAL:$<TARGET_PROPERTY:TYPE>,SHARED_LIBRARY>,$<STREQUAL:$<TARGET_PROPERTY:TYPE>,MODULE_LIBRARY>>"
            )
            target_link_options(deluge_sanitizer_options INTERFACE
                $<$<AND:$<CONFIG:Debug>,${_deluge_is_linkable_target_cfg}>:/DELUGE_VST_UNSUPPORTED_WIN_DEBUG_ASAN_REQUIRES_RELEASE_CRT>
            )
        endif()
        if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            # Prefer MSVC's ASan runtime libraries (vcasan.lib + clang_rt.asan_dynamic*.lib) when
            # available because VS 2022 17.14's MSVC ASan runtime supports Windows 11 24H2+,
            # whereas LLVM 19's bundled clang_rt.asan_dynamic-x86_64.dll aborts during
            # interception_win init on Windows 11 24H2+. Fall back to Clang's resource dir if
            # MSVC's ASan libs are not present.
            set(_deluge_asan_lib_dir "")
            set(_deluge_asan_use_msvc_vcasan OFF)
            # In VS DevShell, $ENV{VCToolsInstallDir} points to VC\Tools\MSVC\<ver>\.
            if(DEFINED ENV{VCToolsInstallDir} AND EXISTS "$ENV{VCToolsInstallDir}/lib/x64/clang_rt.asan_dynamic-x86_64.lib" AND EXISTS "$ENV{VCToolsInstallDir}/lib/x64/vcasan.lib")
                file(TO_CMAKE_PATH "$ENV{VCToolsInstallDir}/lib/x64" _deluge_asan_lib_dir)
                set(_deluge_asan_use_msvc_vcasan ON)
            else()
                execute_process(
                    COMMAND "${CMAKE_CXX_COMPILER}" -print-resource-dir
                    OUTPUT_VARIABLE _deluge_clang_resource_dir
                    OUTPUT_STRIP_TRAILING_WHITESPACE
                    RESULT_VARIABLE _deluge_clang_res_rc
                )
                if(NOT _deluge_clang_res_rc EQUAL 0 OR NOT EXISTS "${_deluge_clang_resource_dir}/lib/windows")
                    message(FATAL_ERROR "clang-cl ASan runtime directory not found (rc=${_deluge_clang_res_rc}, dir='${_deluge_clang_resource_dir}/lib/windows')")
                endif()
                set(_deluge_asan_lib_dir "${_deluge_clang_resource_dir}/lib/windows")
            endif()
            # When ASan is enabled under MSVC STL, all TUs in the same binary (including Catch2,
            # JUCE plugin-client wrapper sources, and juce_vst3_helper EXEs) must agree on
            # _DISABLE_STRING_ANNOTATION / ASan instrumentation AND link the ASan runtime thunks.
            add_compile_options(-fsanitize=address)
            link_directories("${_deluge_asan_lib_dir}")
            set(_deluge_is_linkable_target
                "$<OR:$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>,$<STREQUAL:$<TARGET_PROPERTY:TYPE>,SHARED_LIBRARY>,$<STREQUAL:$<TARGET_PROPERTY:TYPE>,MODULE_LIBRARY>>"
            )
            link_libraries(
                $<${_deluge_is_linkable_target}:clang_rt.asan_dynamic-x86_64>
                $<${_deluge_is_linkable_target}:clang_rt.asan_dynamic_runtime_thunk-x86_64>
            )
            add_link_options(
                $<${_deluge_is_linkable_target}:/wholearchive:clang_rt.asan_dynamic_runtime_thunk-x86_64.lib>
            )
            if(_deluge_asan_use_msvc_vcasan)
                add_link_options(
                    $<${_deluge_is_linkable_target}:/wholearchive:vcasan.lib>
                )
            endif()
        else()
            add_compile_options(/fsanitize=address /Oy-)
            target_compile_options(deluge_sanitizer_options INTERFACE /fsanitize=address /Oy-)
        endif()
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(deluge_sanitizer_options INTERFACE
            -fsanitize=address,undefined
            -fno-omit-frame-pointer
            -fno-sanitize-recover=all
        )
        target_link_options(deluge_sanitizer_options INTERFACE
            -fsanitize=address,undefined
        )
    endif()
elseif(DELUGE_VST_ENABLE_TSAN)
    if(WIN32)
        message(FATAL_ERROR "DELUGE_VST_ENABLE_TSAN is not supported on Windows/MSVC ABI")
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(deluge_sanitizer_options INTERFACE
            -fsanitize=thread
            -fno-omit-frame-pointer
        )
        target_link_options(deluge_sanitizer_options INTERFACE
            -fsanitize=thread
        )
    endif()
endif()

# Interface target for shared compiler warnings, sanitizers, and DSP bounds checks
add_library(deluge_build_options INTERFACE)
target_link_libraries(deluge_build_options INTERFACE deluge_sanitizer_options)

if(_deluge_msvc_frontend)
    target_compile_options(deluge_build_options INTERFACE
        /W3
        /utf-8
        /bigobj
        $<$<COMPILE_LANGUAGE:CXX>:/EHsc>
        $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>
    )
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        target_compile_options(deluge_build_options INTERFACE
            -Werror=return-type
            -Werror=pointer-to-int-cast
            -Werror=int-to-pointer-cast
            $<$<COMPILE_LANGUAGE:CXX>:-Werror=switch>
            $<$<COMPILE_LANGUAGE:CXX>:/clang:-fno-math-errno>
        )
    else()
        target_compile_options(deluge_build_options INTERFACE
            /we4715
            /we4311
            /we4312
        )
    endif()
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    target_compile_options(deluge_build_options INTERFACE
        -Wall
        -Wextra
        $<$<COMPILE_LANGUAGE:C>:-Werror=pointer-to-int-cast>
        $<$<COMPILE_LANGUAGE:C>:-Werror=int-to-pointer-cast>
        $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:Clang,AppleClang>>:-Werror=pointer-to-int-cast>
        $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:Clang,AppleClang>>:-Werror=int-to-pointer-cast>
        $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:GNU>>:-Werror=cast-function-type>
        -Werror=return-type
        $<$<COMPILE_LANGUAGE:CXX>:-Werror=switch>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-math-errno>
    )
endif()

if(WIN32)
    # Keep NOMINMAX/WIN32_LEAN_AND_MEAN off deluge_build_options: JUCE defines them unguarded in juce_BasicNativeHeaders.h
    target_compile_definitions(deluge_build_options INTERFACE
        _USE_MATH_DEFINES
        _CRT_SECURE_NO_WARNINGS
    )
endif()

# Enable DELUGE_DSP_BOUNDS_CHECK=1 automatically in Debug or when ASan/explicit option is on
if(DELUGE_VST_ENABLE_DSP_BOUNDS_CHECK OR DELUGE_VST_ENABLE_ASAN)
    target_compile_definitions(deluge_build_options INTERFACE DELUGE_DSP_BOUNDS_CHECK=1)
else()
    target_compile_definitions(deluge_build_options INTERFACE $<$<CONFIG:Debug>:DELUGE_DSP_BOUNDS_CHECK=1>)
endif()

# Wrap r8brain-free-src header/source library (C++ source file r8bbase.cpp)
find_package(Threads REQUIRED)
add_library(r8brain STATIC
    ${r8brain-free-src_SOURCE_DIR}/r8bbase.cpp
)
target_include_directories(r8brain PUBLIC
    ${r8brain-free-src_SOURCE_DIR}
)
if(WIN32)
    target_compile_definitions(r8brain PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
    )
    target_link_libraries(r8brain PUBLIC kernel32)
endif()
target_link_libraries(r8brain
    PUBLIC
        Threads::Threads
    PRIVATE
        deluge_sanitizer_options
)
target_compile_features(r8brain PUBLIC cxx_std_23)
set_target_properties(r8brain PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

add_subdirectory(engine)
add_subdirectory(common)
add_subdirectory(plugins/deluge_synth)
add_subdirectory(plugins/deluge_fx)

if(BUILD_TESTING)
    FetchContent_Declare(
        Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG        dfc2dff8d70d083c60c1c6986030e5389a867a93 # v3.9.1
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(Catch2)
    list(APPEND CMAKE_MODULE_PATH ${Catch2_SOURCE_DIR}/extras)
    include(Catch)

    add_subdirectory(tests)
endif()
