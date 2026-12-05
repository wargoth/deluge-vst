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

# Interface target for sanitizer flags (shared with third-party static targets like r8brain)
add_library(deluge_sanitizer_options INTERFACE)

if(DELUGE_VST_ENABLE_ASAN)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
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
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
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

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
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

# Enable DELUGE_DSP_BOUNDS_CHECK=1 automatically in Debug or when ASan/explicit option is on
if(DELUGE_VST_ENABLE_DSP_BOUNDS_CHECK OR DELUGE_VST_ENABLE_ASAN OR CMAKE_BUILD_TYPE STREQUAL "Debug")
    target_compile_definitions(deluge_build_options INTERFACE DELUGE_DSP_BOUNDS_CHECK=1)
endif()

# Wrap r8brain-free-src header/source library (C++ source file r8bbase.cpp)
find_package(Threads REQUIRED)
add_library(r8brain STATIC
    ${r8brain-free-src_SOURCE_DIR}/r8bbase.cpp
)
target_include_directories(r8brain PUBLIC
    ${r8brain-free-src_SOURCE_DIR}
)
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
