cmake_minimum_required(VERSION 3.22)
project(ToneMapper VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# Static MSVC CRT (/MT) so the VST3, Standalone & vst3_helper have zero external DLL dependencies!
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

# Point to local JUCE checkout (override with -DJUCE_DIR=... if desired)
set(JUCE_DIR "C:/Users/gubernetic/dev/JUCE" CACHE PATH "Path to JUCE framework")
add_subdirectory("${JUCE_DIR}" "${CMAKE_BINARY_DIR}/JUCE" EXCLUDE_FROM_ALL)

juce_add_plugin(ToneMapper
    COMPANY_NAME "DeepInTheWoods"
    PLUGIN_MANUFACTURER_CODE Ditw
    PLUGIN_CODE Tmap
    FORMATS VST3 Standalone
    PRODUCT_NAME "Tone Mapper"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT TRUE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_AUTO_MANIFEST FALSE
    VST3_CATEGORIES "Instrument" "Synth"
)

target_sources(ToneMapper PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
)

target_include_directories(ToneMapper PRIVATE Source)

target_compile_definitions(ToneMapper PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_LADSPA=0
    JUCE_PLUGINHOST_AU=0
    JUCE_MODAL_LOOPS_PERMITTED=0
)

target_link_libraries(ToneMapper
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_dsp
        juce::juce_osc
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
)
