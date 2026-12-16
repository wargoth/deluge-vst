add_library(deluge_vst_common STATIC
    block_resampler.cpp
    common_placeholder.cpp
    param_bridge.cpp
    param_group_panel.cpp
    patch_cable_bridge.cpp
    transport_sync.cpp
    ui/arp_pattern_display.cpp
    ui/deluge_knob.cpp
    ui/deluge_look_and_feel.cpp
    ui/dx7_algo_scope.cpp
    ui/envelope_graph.cpp
    ui/filter_curve_display.cpp
    ui/fx_visualizers.cpp
    ui/gold_encoder.cpp
    ui/lfo_graph.cpp
    ui/mod_source_pill.cpp
    ui/osc_wave_display.cpp
    ui/rgb_pad_button.cpp
    ui/seven_seg_display.cpp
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
