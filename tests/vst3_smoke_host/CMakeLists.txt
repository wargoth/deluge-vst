add_executable(deluge_vst3_smoke_host
    main.cpp
    ../../engine/host_shim/vst_state_envelope.cpp
)

target_include_directories(deluge_vst3_smoke_host
    PRIVATE
        ${CMAKE_SOURCE_DIR}/engine
)

target_compile_definitions(deluge_vst3_smoke_host
    PRIVATE
        JUCE_PLUGINHOST_VST3=1
        JUCE_MODAL_LOOPS_PERMITTED=1
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_STANDALONE_APPLICATION=1
)

target_link_libraries(deluge_vst3_smoke_host
    PRIVATE
        juce::juce_audio_utils
        juce::juce_recommended_config_flags
        deluge_build_options
)

target_compile_features(deluge_vst3_smoke_host PRIVATE cxx_std_23)
