add_library(deluge_vst_common STATIC
    block_resampler.cpp
    common_placeholder.cpp
    param_bridge.cpp
    param_group_panel.cpp
    transport_sync.cpp
)

target_include_directories(deluge_vst_common PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_compile_definitions(deluge_vst_common
    PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
)

target_link_libraries(deluge_vst_common
    PUBLIC
        deluge_core
        r8brain
        juce::juce_audio_utils
        juce::juce_dsp
    PRIVATE
        juce::juce_recommended_config_flags
        deluge_build_options
)

set_target_properties(deluge_vst_common PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)
