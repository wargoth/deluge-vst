juce_add_plugin(DelugeSynth
    VERSION 0.1.0
    COMPANY_NAME "DelugeVST"
    COMPANY_WEBSITE "https://github.com/SynthstromAudible/DelugeFirmware"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE Dlug
    PLUGIN_CODE Dlsy
    FORMATS VST3 Standalone
    VST3_CATEGORIES "Instrument|Synth"
    PRODUCT_NAME "DelugeSynth"
)

target_sources(DelugeSynth PRIVATE
    SynthProcessor.cpp
    ModMatrixPanel.cpp
    SynthMainView.cpp
    SynthEditor.cpp
)

target_include_directories(DelugeSynth PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_compile_definitions(DelugeSynth PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
)

target_link_libraries(DelugeSynth
    PRIVATE
        deluge_vst_common
        juce::juce_recommended_config_flags
        deluge_build_options
    PUBLIC
        juce::juce_audio_utils
)
