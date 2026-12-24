cmake_minimum_required(VERSION 3.22)
project(TNVocalSampler VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# Static MSVC CRT (/MT) so VST3 & Standalone have zero external VC++ DLL dependencies
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

set(JUCE_DIR "C:/Users/gubernetic/dev/JUCE" CACHE PATH "Path to JUCE framework")
add_subdirectory("${JUCE_DIR}" "${CMAKE_BINARY_DIR}/JUCE" EXCLUDE_FROM_ALL)

juce_add_plugin(TNVocalSampler
    COMPANY_NAME "DeepInTheWoods"
    PLUGIN_MANUFACTURER_CODE Ditw
    PLUGIN_CODE Tnvs
    FORMATS VST3 Standalone
    PRODUCT_NAME "TN Vocal Sampler"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_AUTO_MANIFEST FALSE
    VST3_CATEGORIES "Instrument" "Sampler"
)

target_sources(TNVocalSampler PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
)

target_include_directories(TNVocalSampler PRIVATE
    Source
    Source/third_party/signalsmith-stretch
    Source/third_party/signalsmith-stretch/signalsmith-linear/include
)

target_compile_definitions(TNVocalSampler PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_MODAL_LOOPS_PERMITTED=0
)

target_link_libraries(TNVocalSampler
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_dsp
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
)

# Headless C++ unit test executable (verifies all 5 pitch algorithms, silence-skip, freeze slots & polyphonic playback)
juce_add_console_app(VocalSamplerTests PRODUCT_NAME "VocalSamplerTests")
target_sources(VocalSamplerTests PRIVATE
    tests/VocalSamplerTests.cpp
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
)
target_include_directories(VocalSamplerTests PRIVATE
    Source
    Source/third_party/signalsmith-stretch
    Source/third_party/signalsmith-stretch/signalsmith-linear/include
)
target_compile_definitions(VocalSamplerTests PRIVATE
    TN_BUILDING_UNIT_TESTS=1
    JucePlugin_Name="TN Vocal Sampler"
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_MODAL_LOOPS_PERMITTED=0
)
target_link_libraries(VocalSamplerTests
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_dsp
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
)
