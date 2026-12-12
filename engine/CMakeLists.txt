file(GLOB_RECURSE DELUGE_ENGINE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/deluge/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/deluge/*.c"
)
list(REMOVE_ITEM DELUGE_ENGINE_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/deluge/util/d_string.cpp"
)

add_library(deluge_core STATIC
    ${DELUGE_ENGINE_SOURCES}
    host_shim/audio_engine_shim.cpp
    host_shim/bootstrap_placeholder.cpp
    host_shim/clip_timeline_shim.cpp
    host_shim/d_string.cpp
    host_shim/embedded_audio_bank.cpp
    host_shim/engine_context.cpp
    host_shim/memory_allocator_shim.cpp
    host_shim/memory_shim.cpp
    host_shim/model/voice/voice_sample.cpp
    host_shim/model/voice/voice_sample_playback_guide.cpp
    host_shim/sample_metadata_shim.cpp
    host_shim/serializer_base.cpp
    host_shim/storage/audio/audio_memory_decoder.cpp
    host_shim/storage/wave_table/wave_table.cpp
    host_shim/vst_sound.cpp
    host_shim/vst_state_envelope.cpp
    host_shim/xml_memory_io.cpp
)

target_include_directories(deluge_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/host_shim
    ${CMAKE_CURRENT_SOURCE_DIR}/deluge
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${simde_SOURCE_DIR}/simde
    ${simde_SOURCE_DIR}
)

target_link_libraries(deluge_core
    PUBLIC
        argon
        etl::etl
        Microsoft.GSL::GSL
        deluge_build_options
)

if((CMAKE_CXX_COMPILER_ID STREQUAL "MSVC") OR (CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC"))
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        target_compile_options(deluge_core PRIVATE
            -Wno-unknown-attributes
            -Wno-deprecated-declarations
            -Wno-unused-parameter
            $<$<COMPILE_LANGUAGE:CXX>:-Wno-c99-designator>
            $<$<COMPILE_LANGUAGE:CXX>:-Wno-gnu-statement-expression>
            -Wno-missing-field-initializers
            -Wno-sign-compare
        )
    else()
        target_compile_options(deluge_core PRIVATE /wd4100)
    endif()
endif()

set_target_properties(deluge_core PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)
