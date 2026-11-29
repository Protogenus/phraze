#pragma once

#include <JuceHeader.h>
#include "Preset.h"
#include "SoundbankManager.h"

// PresetManager — the preset list, navigation, load/save.
// SPEC.md §9.
//
// Navigation: < > arrows move to the previous/next preset in the
// current pack and wrap around at the ends. The preset menu lists
// all presets grouped by pack.
class PresetManager
{
public:
    struct Entry
    {
        juce::String name;
        juce::String pack; // "Soundbank" or an expansion pack name
        juce::File file;
    };

    explicit PresetManager (SoundbankManager& bank);

    // Re-scan the soundbank (presets/ + expansions/*/presets/).
    // Keeps the current preset selected when it still exists.
    void rescan();

    const std::vector<Entry>& getEntries() const { return entries; }
    int getNumPresets() const { return (int) entries.size(); }

    // List version (audit B11): bumped on every rescan, so the
    // editor can tell the preset list changed without rebuilding
    // a signature from the entries on every timer tick.
    int getVersion() const { return version; }

    int getCurrentIndex() const { return currentIndex; }
    const Entry* getCurrentEntry() const;
    juce::String getCurrentName() const;

    // Load the preset at `index` from disk. Returns false when the
    // file cannot be read or parsed.
    bool loadPreset (int index, Phraze::Preset& out) const;
    bool loadCurrentPreset (Phraze::Preset& out) const;

    // Select a preset by file (after an import, for example).
    // Returns its index, or -1 when it is not in the list.
    int selectPresetByFile (const juce::File& file);

    // Save a preset to the top-level presets/ folder. When
    // `overwriteCurrent` is true and a preset is selected, its file
    // is replaced instead — except a pack preset, which is never
    // overwritten in place: the copy goes to presets/ with its
    // sample path rewritten to be relative to the soundbank root,
    // so the copy still finds its sample. Returns the file
    // written, or an empty File on failure.
    juce::File savePreset (const Phraze::Preset& preset, bool overwriteCurrent);

    // Delete the current preset file. Returns false when there is
    // no current preset or the delete fails.
    bool deleteCurrentPreset();

    // Delete the preset file at `index`. Returns false when the
    // index is out of range or the delete fails.
    bool deletePresetAtIndex (int index);

    // Preset names for the menu, grouped by pack: each group is
    // { pack name, { preset names } }.
    std::vector<std::pair<juce::String, std::vector<juce::String>>> getMenuGroups() const;

private:
    SoundbankManager& soundbank;
    std::vector<Entry> entries;
    int currentIndex = -1;
    int version = 0; // bumped on every rescan (see getVersion)
};
