cmake_minimum_required(VERSION 3.22)
project(TNDrumCell VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# Static MSVC CRT (/MT) so VST3 & Standalone have zero external VC++ DLL dependencies
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

set(JUCE_DIR "C:/Users/gubernetic/dev/JUCE" CACHE PATH "Path to JUCE framework")
add_subdirectory("${JUCE_DIR}" "${CMAKE_BINARY_DIR}/JUCE" EXCLUDE_FROM_ALL)

juce_add_plugin(TNDrumCell
    COMPANY_NAME "DeepInTheWoods"
    PLUGIN_MANUFACTURER_CODE Ditw
    PLUGIN_CODE Tndc
    FORMATS VST3 Standalone
    PRODUCT_NAME "TN Drum Cell"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_AUTO_MANIFEST FALSE
    VST3_CATEGORIES "Instrument" "Drum" "Sampler"
)

target_sources(TNDrumCell PRIVATE
    Source/DrumCatalog.cpp
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
)

target_include_directories(TNDrumCell PRIVATE Source)

target_compile_definitions(TNDrumCell PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_MODAL_LOOPS_PERMITTED=0
    JUCE_USE_MP3AUDIOFORMAT=1
    JUCE_USE_FLAC=1
    JUCE_USE_OGGVORBIS=1
)

target_link_libraries(TNDrumCell
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_dsp
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
)

# Headless C++ unit tests
juce_add_console_app(DrumCellTests PRODUCT_NAME "DrumCellTests")
target_sources(DrumCellTests PRIVATE
    tests/DrumCellTests.cpp
    Source/DrumCatalog.cpp
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
)
target_include_directories(DrumCellTests PRIVATE Source)
target_compile_definitions(DrumCellTests PRIVATE
    TN_BUILDING_UNIT_TESTS=1
    JucePlugin_Name="TN Drum Cell"
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_MODAL_LOOPS_PERMITTED=0
    JUCE_USE_MP3AUDIOFORMAT=1
    JUCE_USE_FLAC=1
    JUCE_USE_OGGVORBIS=1
)
target_link_libraries(DrumCellTests
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_dsp
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
)
