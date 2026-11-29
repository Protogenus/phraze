#include "PresetManager.h"

PresetManager::PresetManager (SoundbankManager& bank)
    : soundbank (bank)
{
}

void PresetManager::rescan()
{
    ++version;

    juce::File previousFile;
    if (currentIndex >= 0 && currentIndex < (int) entries.size())
        previousFile = entries[(size_t) currentIndex].file;

    entries.clear();

    for (const auto& file : soundbank.listPresetFiles())
    {
        Phraze::Preset preset;
        if (Phraze::Preset::fromJson (file.loadFileAsString(), preset))
        {
            Entry entry;
            entry.name = preset.name;
            entry.pack = soundbank.getPackNameForPresetFile (file);
            entry.file = file;
            entries.push_back (entry);
        }
    }

    // Keep the previous selection when it still exists.
    currentIndex = -1;
    if (previousFile != juce::File())
    {
        for (int i = 0; i < (int) entries.size(); ++i)
        {
            if (entries[(size_t) i].file == previousFile)
            {
                currentIndex = i;
                break;
            }
        }
    }
}

const PresetManager::Entry* PresetManager::getCurrentEntry() const
{
    if (currentIndex >= 0 && currentIndex < (int) entries.size())
        return &entries[(size_t) currentIndex];
    return nullptr;
}

juce::String PresetManager::getCurrentName() const
{
    if (const auto* e = getCurrentEntry())
        return e->name;
    return "Default Preset";
}

bool PresetManager::loadPreset (int index, Phraze::Preset& out) const
{
    if (index < 0 || index >= (int) entries.size())
        return false;

    return Phraze::Preset::fromJson (entries[(size_t) index].file.loadFileAsString(), out);
}

bool PresetManager::loadCurrentPreset (Phraze::Preset& out) const
{
    return loadPreset (currentIndex, out);
}

int PresetManager::selectPresetByFile (const juce::File& file)
{
    for (int i = 0; i < (int) entries.size(); ++i)
    {
        if (entries[(size_t) i].file == file)
        {
            currentIndex = i;
            return i;
        }
    }
    return -1;
}

juce::File PresetManager::savePreset (const Phraze::Preset& presetIn, bool overwriteCurrent)
{
    // The preset is copied: a pack redirect rewrites its sample
    // path below, and the caller's preset must never be mutated.
    Phraze::Preset preset = presetIn;
    juce::File file;
    if (overwriteCurrent)
    {
        if (const auto* e = getCurrentEntry())
            file = e->file;
    }

    // Never overwrite a pack preset in place: a factory or
    // expansion preset lives in expansions/<pack>/, and saving
    // over it (a trim drag, a lazy-slice save, a knob tweak)
    // would rewrite the pack itself. Redirect the save to the
    // user's own presets/ folder as a new file instead, leaving
    // the pack intact. The caller re-selects the returned file,
    // so the edited preset is the one that stays current.
    if (file != juce::File() && file.isAChildOf (soundbank.getExpansionsFolder()))
    {
        // The copy lives in the user's presets/ folder, where
        // the pack's short sample path ("samples/X.wav") no
        // longer resolves — the pack-folder lookup would point
        // at the soundbank root. Rewrite it to a path relative
        // to the soundbank root ("expansions/<pack>/samples/
        // X.wav"), which resolves from anywhere in the bank. A
        // sample that cannot be resolved is left as-is.
        const juce::File resolved = soundbank.resolveSample (preset.sample, file);
        if (resolved.existsAsFile())
            preset.sample = resolved.getRelativePathFrom (soundbank.getSoundbankPath());
        file = juce::File();
    }

    if (file == juce::File())
    {
        // createLegalFileName can return empty when the name is
        // all characters it strips (e.g. "!!!") — fall back to
        // "Preset" instead of writing a file called ".json".
        juce::String legalName = juce::File::createLegalFileName (preset.name);
        if (legalName.isEmpty())
            legalName = "Preset";
        const juce::String fileName = soundbank.uniquePresetFileName (legalName + ".json");
        file = soundbank.getPresetsFolder().getChildFile (fileName);
    }

    if (! soundbank.writePreset (file, preset))
        return {};

    rescan();
    selectPresetByFile (file);
    return file;
}

bool PresetManager::deleteCurrentPreset()
{
    return deletePresetAtIndex (currentIndex);
}

bool PresetManager::deletePresetAtIndex (int index)
{
    if (index < 0 || index >= (int) entries.size())
        return false;

    // Move to the Trash, not a permanent delete: a preset file
    // can be shared by a pack or restored by the user, and
    // deleteFile() gave no way back.
    if (! entries[(size_t) index].file.moveToTrash())
        return false;

    rescan();
    return true;
}

std::vector<std::pair<juce::String, std::vector<juce::String>>> PresetManager::getMenuGroups() const
{
    std::vector<std::pair<juce::String, std::vector<juce::String>>> groups;

    for (const auto& entry : entries)
    {
        auto it = std::find_if (groups.begin(), groups.end(),
                                [&] (const auto& g) { return g.first == entry.pack; });
        if (it == groups.end())
        {
            groups.push_back ({ entry.pack, { entry.name } });
        }
        else
        {
            it->second.push_back (entry.name);
        }
    }

    return groups;
}
