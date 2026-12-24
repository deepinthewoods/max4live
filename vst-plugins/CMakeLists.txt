cmake_minimum_required(VERSION 3.22)
project(TnVstPlugins VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# Static MSVC CRT (/MT) so every VST3 & Standalone has zero external VC++ DLL dependencies
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

# Local JUCE 9 checkout (override with -DJUCE_DIR=... if desired)
set(JUCE_DIR "C:/Users/gubernetic/dev/JUCE" CACHE PATH "Path to JUCE framework")
add_subdirectory("${JUCE_DIR}" "${CMAKE_BINARY_DIR}/JUCE" EXCLUDE_FROM_ALL)

# ==============================================================================
# 1. TN Note Dropper — Seeded deterministic MIDI probability gate
# ==============================================================================
juce_add_plugin(TNNoteDropper
    COMPANY_NAME "DeepInTheWoods"
    PLUGIN_MANUFACTURER_CODE Ditw
    PLUGIN_CODE Tnnd
    FORMATS VST3 Standalone
    PRODUCT_NAME "TN Note Dropper"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT TRUE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_AUTO_MANIFEST FALSE
    VST3_CATEGORIES "Instrument" "Tools"
)

target_sources(TNNoteDropper PRIVATE
    note-dropper/NoteDropperProcessor.cpp
    note-dropper/NoteDropperEditor.cpp
)
target_include_directories(TNNoteDropper PRIVATE common note-dropper)
target_compile_definitions(TNNoteDropper PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_MODAL_LOOPS_PERMITTED=0
)
target_link_libraries(TNNoteDropper
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
)

# ==============================================================================
# 2. TN Mite — Tempo-synced polyphonic MIDI rhythm repeater with seeded drop
# ==============================================================================
juce_add_plugin(TNMite
    COMPANY_NAME "DeepInTheWoods"
    PLUGIN_MANUFACTURER_CODE Ditw
    PLUGIN_CODE Tnmt
    FORMATS VST3 Standalone
    PRODUCT_NAME "TN Mite"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT TRUE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_AUTO_MANIFEST FALSE
    VST3_CATEGORIES "Instrument" "Tools"
)

target_sources(TNMite PRIVATE
    mite/MiteProcessor.cpp
    mite/MiteEditor.cpp
)
target_include_directories(TNMite PRIVATE common mite)
target_compile_definitions(TNMite PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_MODAL_LOOPS_PERMITTED=0
)
target_link_libraries(TNMite
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
)

# ==============================================================================
# 3. TN Morphling (Audio FX Wrapper) — 128-slot VST3 parameter morpher
# ==============================================================================
juce_add_plugin(TNMorphling
    COMPANY_NAME "DeepInTheWoods"
    PLUGIN_MANUFACTURER_CODE Ditw
    PLUGIN_CODE Tnmp
    FORMATS VST3 Standalone
    PRODUCT_NAME "TN Morphling"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT TRUE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_AUTO_MANIFEST FALSE
    VST3_CATEGORIES "Fx" "Tools"
)

target_sources(TNMorphling PRIVATE
    morphling/MorphlingProcessor.cpp
    morphling/MorphlingEditor.cpp
)
target_include_directories(TNMorphling PRIVATE common morphling)
target_compile_definitions(TNMorphling PUBLIC
    MORPHLING_IS_SYNTH=0
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_LADSPA=0
    JUCE_PLUGINHOST_AU=0
    JUCE_MODAL_LOOPS_PERMITTED=0
)
target_link_libraries(TNMorphling
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
)

# ==============================================================================
# 4. TN Morphling Synth (Instrument Wrapper) — 128-slot VST3 synth morpher
# ==============================================================================
juce_add_plugin(TNMorphlingSynth
    COMPANY_NAME "DeepInTheWoods"
    PLUGIN_MANUFACTURER_CODE Ditw
    PLUGIN_CODE Tnms
    FORMATS VST3
    PRODUCT_NAME "TN Morphling Synth"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT TRUE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_AUTO_MANIFEST FALSE
    VST3_CATEGORIES "Instrument" "Synth"
)

target_sources(TNMorphlingSynth PRIVATE
    morphling/MorphlingProcessor.cpp
    morphling/MorphlingEditor.cpp
)
target_include_directories(TNMorphlingSynth PRIVATE common morphling)
target_compile_definitions(TNMorphlingSynth PUBLIC
    MORPHLING_IS_SYNTH=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_LADSPA=0
    JUCE_PLUGINHOST_AU=0
    JUCE_MODAL_LOOPS_PERMITTED=0
)
target_link_libraries(TNMorphlingSynth
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
)

# ==============================================================================
# 5. TN Auto Strum — Chord strummer with tension, crescendo & looseness
# ==============================================================================
juce_add_plugin(TNAutoStrum
    COMPANY_NAME "DeepInTheWoods"
    PLUGIN_MANUFACTURER_CODE Ditw
    PLUGIN_CODE Tnas
    FORMATS VST3 Standalone
    PRODUCT_NAME "TN Auto Strum"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT TRUE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_AUTO_MANIFEST FALSE
    VST3_CATEGORIES "Instrument" "Tools"
)

target_sources(TNAutoStrum PRIVATE
    auto-strum/AutoStrumProcessor.cpp
    auto-strum/AutoStrumEditor.cpp
)
target_include_directories(TNAutoStrum PRIVATE common auto-strum)
target_compile_definitions(TNAutoStrum PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_MODAL_LOOPS_PERMITTED=0
)
target_link_libraries(TNAutoStrum
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
)

# ==============================================================================
# 6. TN Attack Override — Universal synth-aware attack & onset-swell VST3 host
# ==============================================================================
juce_add_plugin(TNAttackOverride
    COMPANY_NAME "DeepInTheWoods"
    PLUGIN_MANUFACTURER_CODE Ditw
    PLUGIN_CODE Tnao
    FORMATS VST3 Standalone
    PRODUCT_NAME "TN Attack Override"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT TRUE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_AUTO_MANIFEST FALSE
    VST3_CATEGORIES "Instrument" "Synth"
)

target_sources(TNAttackOverride PRIVATE
    attack-override/AttackOverrideProcessor.cpp
    attack-override/AttackOverrideEditor.cpp
)
target_include_directories(TNAttackOverride PRIVATE common attack-override)
target_compile_definitions(TNAttackOverride PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_LADSPA=0
    JUCE_PLUGINHOST_AU=0
    JUCE_MODAL_LOOPS_PERMITTED=0
)
target_link_libraries(TNAttackOverride
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
)

# ==============================================================================
# 7. Headless C++ Functional Unit Tests (All 5 Engines)
# ==============================================================================
juce_add_console_app(TnUnitTests PRODUCT_NAME "TnUnitTests")
target_sources(TnUnitTests PRIVATE
    tests/TnUnitTests.cpp
    note-dropper/NoteDropperProcessor.cpp
    note-dropper/NoteDropperEditor.cpp
    mite/MiteProcessor.cpp
    mite/MiteEditor.cpp
    morphling/MorphlingProcessor.cpp
    morphling/MorphlingEditor.cpp
    auto-strum/AutoStrumProcessor.cpp
    auto-strum/AutoStrumEditor.cpp
    attack-override/AttackOverrideProcessor.cpp
    attack-override/AttackOverrideEditor.cpp
)
target_include_directories(TnUnitTests PRIVATE common note-dropper mite morphling auto-strum attack-override)
target_compile_definitions(TnUnitTests PRIVATE
    TN_BUILDING_UNIT_TESTS=1
    MORPHLING_IS_SYNTH=0
    JucePlugin_Name="TnUnitTest"
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_LADSPA=0
    JUCE_PLUGINHOST_AU=0
    JUCE_MODAL_LOOPS_PERMITTED=0
)
target_link_libraries(TnUnitTests
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
)
