juce_add_plugin(DelugeFX
    VERSION 0.1.0
    COMPANY_NAME "DelugeVST"
    COMPANY_WEBSITE "https://github.com/SynthstromAudible/DelugeFirmware"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE Dlug
    PLUGIN_CODE Dlfx
    FORMATS VST3 Standalone
    VST3_CATEGORIES "Fx|Multi-Effects"
    PRODUCT_NAME "DelugeFX"
)

target_sources(DelugeFX PRIVATE
    FxProcessor.cpp
    FxRackView.cpp
    FxEditor.cpp
)

target_include_directories(DelugeFX PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_compile_definitions(DelugeFX PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
)

target_link_libraries(DelugeFX
    PRIVATE
        deluge_vst_common
        juce::juce_recommended_config_flags
        deluge_build_options
    PUBLIC
        juce::juce_audio_utils
)
