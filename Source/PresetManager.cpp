#include "PresetManager.h"

PresetManager::PresetManager (SoundbankManager& bank)
    : soundbank (bank)
{
}

void PresetManager::rescan()
{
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

int PresetManager::navigate (int delta)
{
    if (entries.empty())
        return -1;

    if (currentIndex < 0)
    {
        currentIndex = 0;
        return currentIndex;
    }

    const juce::String pack = entries[(size_t) currentIndex].pack;

    // Indices of presets in the same pack.
    std::vector<int> inPack;
    for (int i = 0; i < (int) entries.size(); ++i)
        if (entries[(size_t) i].pack == pack)
            inPack.push_back (i);

    if (inPack.empty())
        return currentIndex;

    int pos = 0;
    for (int i = 0; i < (int) inPack.size(); ++i)
        if (inPack[(size_t) i] == currentIndex)
            pos = i;

    const int next = (pos + delta + (int) inPack.size()) % (int) inPack.size();
    currentIndex = inPack[(size_t) next];
    return currentIndex;
}

juce::File PresetManager::savePreset (const Phraze::Preset& preset, bool overwriteCurrent)
{
    juce::File file;
    if (overwriteCurrent)
    {
        if (const auto* e = getCurrentEntry())
            file = e->file;
    }

    if (file == juce::File())
    {
        const juce::String fileName = soundbank.uniquePresetFileName (
            juce::File::createLegalFileName (preset.name) + ".json");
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

    if (! entries[(size_t) index].file.deleteFile())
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
