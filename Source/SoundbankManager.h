#pragma once

#include <JuceHeader.h>
#include "Preset.h"

// SoundbankManager — the external soundbank folder. SPEC.md §10.
//
// Layout:
//   <Soundbank>/
//     soundbank.json
//     presets/            — one .json per preset (§9)
//     samples/            — WAVs referenced by presets
//     expansions/<pack>/  — pack.json + presets/ + samples/
//
// The soundbank lives on the user's disk (an external drive if
// they want). Its path is stored per-machine in the plugin
// settings file, NOT in the DAW project. When the folder is
// missing (drive unplugged), the plugin opens empty with an
// Import prompt — it never crashes and never silently loads
// nothing without saying so.
class SoundbankManager
{
public:
    explicit SoundbankManager (juce::PropertiesFile* properties);

    // The current soundbank path (default: app data / PHRAZE /
    // Soundbank when nothing is stored yet).
    juce::File getSoundbankPath() const;
    void setSoundbankPath (const juce::File& path);

    bool soundbankExists() const;

    // Create presets/, samples/, expansions/ if missing.
    void ensureLayout();

    juce::File getPresetsFolder() const;
    juce::File getSamplesFolder() const;
    juce::File getExpansionsFolder() const;

    // All preset files: presets/*.json + expansions/*/presets/*.json.
    std::vector<juce::File> listPresetFiles() const;

    // All sample files in samples/.
    std::vector<juce::File> listSampleFiles() const;

    // All sample files in expansions/*/samples/ — the pack
    // samples, for the last-resort filename lookup in
    // resolveSample.
    std::vector<juce::File> listExpansionSampleFiles() const;

    // Resolve a preset's relative sample path ("samples/Ah-C3.wav")
    // to an absolute file. Handles paths that already live under
    // an expansion pack's samples/ folder.
    juce::File resolveSample (const juce::String& relativePath,
                              const juce::File& presetFile) const;

    // Pack name for a preset file: the expansion pack's folder
    // name, or "Soundbank" for the top-level presets/ folder.
    juce::String getPackNameForPresetFile (const juce::File& presetFile) const;

    // Write a trimmed sample buffer as a 24-bit WAV into samples/.
    // Returns the file, or an empty File on failure.
    juce::File writeSampleWav (const juce::String& fileName,
                               const std::shared_ptr<const juce::AudioBuffer<float>>& buffer,
                               double sampleRate);

    // Write a preset JSON file. `file` must be inside the soundbank.
    bool writePreset (const juce::File& file, const Phraze::Preset& preset);

    // Unique sample filename in samples/ (appends a number when
    // a file with that name already exists).
    juce::String uniqueSampleFileName (const juce::String& wantedName) const;

    // Unique preset filename in presets/.
    juce::String uniquePresetFileName (const juce::String& wantedName) const;

private:
    juce::PropertiesFile* properties = nullptr;
    juce::File soundbankPath;

    juce::File defaultSoundbankPath() const;
};
