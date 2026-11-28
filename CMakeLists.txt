# PHRAZE — Vocal Instrument
# Build file. See ~/workspace/voxana-re/SPEC.md (the build spec)
# and UI-SPEC.md in this folder (the UI spec).
#
# Formats: VST3 + AU + Standalone, no VST2 (SPEC.md, confirmed
# 2026-11-28). AU is added only on Apple platforms — it cannot be
# built on Linux or Windows. On Linux this builds VST3 + Standalone.
#
# NOTE (to the developer): COMPANY_NAME, PLUGIN_MANUFACTURER_CODE,
# PLUGIN_CODE and BUNDLE_ID below are defaults using "PHRAZE".
# Replace them with your real company name and registered codes
# before a public release. They are build settings, not product
# facts, and no other value was specified.

cmake_minimum_required (VERSION 3.22)

project (PHRAZE VERSION 1.0.0 LANGUAGES C CXX)

set (CMAKE_CXX_STANDARD 17)
set (CMAKE_CXX_STANDARD_REQUIRED ON)

# JUCE 9.0.5, expected at third_party/JUCE. CI fetches it from the
# 9.0.5 tag; for local builds, clone it there yourself.
add_subdirectory (third_party/JUCE)

# Keep compiler memory low on small machines: no debug symbols in
# the default build, and the CI/dev build should use -j1/-j2.
if (NOT CMAKE_BUILD_TYPE)
    set (CMAKE_BUILD_TYPE Release)
endif ()

set (PHRAZE_FORMATS VST3 Standalone)
if (APPLE)
    list (APPEND PHRAZE_FORMATS AU)
endif ()

juce_add_plugin (PHRAZE
    COMPANY_NAME "PHRAZE"
    BUNDLE_ID "com.phraze.phraze"
    PLUGIN_MANUFACTURER_CODE Phrz
    PLUGIN_CODE Phrz
    FORMATS ${PHRAZE_FORMATS}
    PRODUCT_NAME "PHRAZE"
    DESCRIPTION "PHRAZE Vocal Instrument — a vocal chop sampler. Users supply their own vocals/audio."
    VERSION "1.0.0"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES "Instrument" "Sampler"
    AU_MAIN_TYPE "kAudioUnitType_MusicDevice"
)

juce_generate_juce_header (PHRAZE)

target_sources (PHRAZE PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/PhrazeLookAndFeel.cpp
    Source/PhrazeKeyboard.cpp
    Source/ZoneMap.cpp
    Source/ScaleLock.cpp
    Source/PresetManager.cpp
    Source/SoundbankManager.cpp
    Source/SampleImporter.cpp
    Source/TrimView.cpp
    Source/FormantFilter.cpp
    Source/PhrazeVoice.cpp
)

target_compile_definitions (PHRAZE PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
)

target_link_libraries (PHRAZE PRIVATE
    juce::juce_audio_utils
    juce::juce_audio_processors
    juce::juce_audio_formats
    juce::juce_audio_devices
    juce::juce_audio_basics
    juce::juce_dsp
    juce::juce_gui_extra
    juce::juce_gui_basics
    juce::juce_graphics
    juce::juce_data_structures
    juce::juce_events
    juce::juce_core
)

# ------------------------------------------------------------------
# Tests — real tests, not fake passing tests. See Tests/README.md.
# The test binary links the engine sources (not the plugin target)
# so the DSP and logic can be tested without a host.
# ------------------------------------------------------------------
enable_testing ()

add_executable (PhrazeTests
    Tests/test_main.cpp
    Tests/test_utf8_strings.cpp
    Tests/test_scale_lock.cpp
    Tests/test_trim_math.cpp
    Tests/test_preset_json.cpp
    Tests/test_plugin_render.cpp
    Tests/test_harness.h
    Source/ScaleLock.cpp
    Source/PresetManager.cpp
    Source/SoundbankManager.cpp
    Source/SampleImporter.cpp
    Source/FormantFilter.cpp
    Source/PhrazeVoice.cpp
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/PhrazeLookAndFeel.cpp
    Source/PhrazeKeyboard.cpp
    Source/ZoneMap.cpp
    Source/TrimView.cpp
)

# The test sources include <JuceHeader.h>, which JUCE generates
# for the plugin target. Reuse that header (same module set) and
# build the plugin first so it exists when the tests compile.
get_target_property (PHRAZE_JUCE_GEN_DIR PHRAZE JUCE_GENERATED_SOURCES_DIRECTORY)
target_include_directories (PhrazeTests PRIVATE Source ${PHRAZE_JUCE_GEN_DIR})
add_dependencies (PhrazeTests PHRAZE)

target_compile_definitions (PhrazeTests PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
)

target_link_libraries (PhrazeTests PRIVATE
    juce::juce_audio_utils
    juce::juce_audio_processors
    juce::juce_audio_formats
    juce::juce_audio_devices
    juce::juce_audio_basics
    juce::juce_dsp
    juce::juce_gui_extra
    juce::juce_gui_basics
    juce::juce_graphics
    juce::juce_data_structures
    juce::juce_events
    juce::juce_core
)

add_test (NAME PhrazeTests COMMAND PhrazeTests)
