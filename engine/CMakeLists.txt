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
    host_shim/engine_context.cpp
    host_shim/memory_allocator_shim.cpp
    host_shim/memory_shim.cpp
    host_shim/serializer_base.cpp
    host_shim/vst_sound.cpp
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

set_target_properties(deluge_core PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)
