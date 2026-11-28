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

# Embedded fonts (UI-SPEC.md §1): Audiowide (display), Orbitron
# (headers/titles), Inter (body). They are compiled into the
# plugin as binary data so it does not depend on the fonts being
# installed on the user's machine. Loaded at runtime via
# juce::Typeface::createSystemTypefaceFor (PhrazeLookAndFeel).
juce_add_binary_data (PhrazeBinaryData
    HEADER_NAME "PhrazeBinaryData.h"
    NAMESPACE PhrazeBinaryData
    SOURCES
        Assets/Fonts/Audiowide-Regular.ttf
        Assets/Fonts/Orbitron-Regular.ttf
        Assets/Fonts/Orbitron-Bold.ttf
        Assets/Fonts/Inter-Regular.ttf
        Assets/Fonts/Inter-Medium.ttf
        Assets/Fonts/Inter-Bold.ttf
)

target_sources (PHRAZE PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/PhrazeLookAndFeel.cpp
    Source/PhrazeKeyboard.cpp
    Source/WaveformDisplay.cpp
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

# Diagnostic only (lfo-investigation): build with
# -DPHRAZE_SHIFTER_PRESET_DEFAULT=ON to measure the Signalsmith
# default (larger-FFT) preset instead of presetCheaper. The
# product default is presetCheaper; this switch exists only to
# A/B the LFO/phaser modulation in Tests/test_modulation_diag.cpp.
# Do not ship it enabled.
option (PHRAZE_SHIFTER_PRESET_DEFAULT
        "Diagnostic: use Signalsmith presetDefault instead of presetCheaper" OFF)
if (PHRAZE_SHIFTER_PRESET_DEFAULT)
    target_compile_definitions (PHRAZE PUBLIC PHRAZE_SHIFTER_PRESET_DEFAULT)
endif()

# Signalsmith Stretch (vendored in third_party/signalsmith):
# duration-preserving pitch shifting for the voices. PUBLIC so
# the test binary (which links PHRAZE and includes the voice
# header) gets the same include path.
target_include_directories (PHRAZE PUBLIC third_party/signalsmith)

target_link_libraries (PHRAZE PRIVATE
    PhrazeBinaryData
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
# The test binary links the plugin's shared-code static library
# (the PHRAZE target from juce_add_plugin) instead of recompiling
# the engine sources. That halves the CI build: the plugin sources
# used to be compiled once for PHRAZE_All and again for PhrazeTests
# (~330 s each on the Windows runner). Now they are compiled once
# into PHRAZE and linked by both.
enable_testing ()

add_executable (PhrazeTests
    Tests/test_main.cpp
    Tests/test_utf8_strings.cpp
    Tests/test_scale_lock.cpp
    Tests/test_trim_math.cpp
    Tests/test_waveform_trim.cpp
    Tests/test_preset_json.cpp
    Tests/test_plugin_render.cpp
    Tests/test_pitch_shift.cpp
    Tests/test_factory_presets.cpp
    Tests/test_keyboard_root_marker.cpp
    Tests/test_detune_diag.cpp
    Tests/test_font_diag.cpp
    Tests/test_modulation_diag.cpp
    Tests/test_harness.h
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
if (PHRAZE_SHIFTER_PRESET_DEFAULT)
    target_compile_definitions (PhrazeTests PRIVATE PHRAZE_SHIFTER_PRESET_DEFAULT)
endif()

target_link_libraries (PhrazeTests PRIVATE
    PHRAZE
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
