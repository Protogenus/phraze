#include "SoundbankManager.h"

SoundbankManager::SoundbankManager (juce::PropertiesFile* props)
    : properties (props)
{
    if (properties != nullptr)
    {
        const juce::String stored = properties->getValue ("soundbankPath");
        if (stored.isNotEmpty())
            soundbankPath = juce::File (stored);
    }

    if (soundbankPath == juce::File())
        soundbankPath = defaultSoundbankPath();
}

juce::File SoundbankManager::defaultSoundbankPath() const
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("PHRAZE")
        .getChildFile ("Soundbank");
}

juce::File SoundbankManager::getSoundbankPath() const
{
    return soundbankPath;
}

void SoundbankManager::setSoundbankPath (const juce::File& path)
{
    soundbankPath = path;
    if (properties != nullptr)
    {
        properties->setValue ("soundbankPath", path.getFullPathName());
        properties->saveIfNeeded();
    }
    ensureLayout();
}

bool SoundbankManager::soundbankExists() const
{
    return soundbankPath.isDirectory();
}

void SoundbankManager::ensureLayout()
{
    getPresetsFolder().createDirectory();
    getSamplesFolder().createDirectory();
    getExpansionsFolder().createDirectory();
}

juce::File SoundbankManager::getPresetsFolder() const
{
    return soundbankPath.getChildFile ("presets");
}

juce::File SoundbankManager::getSamplesFolder() const
{
    return soundbankPath.getChildFile ("samples");
}

juce::File SoundbankManager::getExpansionsFolder() const
{
    return soundbankPath.getChildFile ("expansions");
}

std::vector<juce::File> SoundbankManager::listPresetFiles() const
{
    std::vector<juce::File> files;

    if (getPresetsFolder().isDirectory())
    {
        for (const auto& f : getPresetsFolder().findChildFiles (juce::File::findFiles, false, "*.json"))
            files.push_back (f);
    }

    if (getExpansionsFolder().isDirectory())
    {
        for (const auto& pack : getExpansionsFolder().findChildFiles (juce::File::findDirectories, false))
        {
            const auto presetsDir = pack.getChildFile ("presets");
            if (presetsDir.isDirectory())
            {
                for (const auto& f : presetsDir.findChildFiles (juce::File::findFiles, false, "*.json"))
                    files.push_back (f);
            }
        }
    }

    std::sort (files.begin(), files.end(),
               [] (const juce::File& a, const juce::File& b)
               { return a.getFileName() < b.getFileName(); });
    return files;
}

std::vector<juce::File> SoundbankManager::listSampleFiles() const
{
    std::vector<juce::File> files;
    if (! getSamplesFolder().isDirectory())
        return files;

    for (const auto& ext : { "*.wav", "*.aif", "*.aiff", "*.flac" })
        for (const auto& f : getSamplesFolder().findChildFiles (juce::File::findFiles, false, ext))
            files.push_back (f);

    std::sort (files.begin(), files.end(),
               [] (const juce::File& a, const juce::File& b)
               { return a.getFileName() < b.getFileName(); });
    return files;
}

juce::File SoundbankManager::resolveSample (const juce::String& relativePath,
                                            const juce::File& presetFile) const
{
    if (relativePath.isEmpty())
        return {};

    // Absolute path (portable installs may store one).
    const juce::File asGiven (relativePath);
    if (juce::File::isAbsolutePath (relativePath) && asGiven.existsAsFile())
        return asGiven;

    // Relative to the soundbank root.
    juce::File candidate = soundbankPath.getChildFile (relativePath);
    if (candidate.existsAsFile())
        return candidate;

    // Relative to the preset's own folder (expansion packs keep
    // their samples next to their presets).
    candidate = presetFile.getParentDirectory().getChildFile (relativePath);
    if (candidate.existsAsFile())
        return candidate;

    // Relative to the preset's pack folder (expansions/<pack>/samples/).
    const auto packDir = presetFile.getParentDirectory().getParentDirectory();
    candidate = packDir.getChildFile (relativePath);
    if (candidate.existsAsFile())
        return candidate;

    // Last resort: same filename anywhere in the soundbank.
    const juce::String name = juce::File (relativePath).getFileName();
    for (const auto& f : listSampleFiles())
        if (f.getFileName() == name)
            return f;

    return candidate; // does not exist; the caller reports it
}

juce::String SoundbankManager::getPackNameForPresetFile (const juce::File& presetFile) const
{
    // presets/ lives under the soundbank root (top-level pack) or
    // under expansions/<pack>/ (an expansion pack).
    const auto parent = presetFile.getParentDirectory(); // presets/
    const auto packDir = parent.getParentDirectory();    // soundbank root or <pack>
    if (packDir.getParentDirectory().getFileName() == "expansions")
        return packDir.getFileName();

    return "Soundbank";
}

juce::File SoundbankManager::writeSampleWav (const juce::String& fileName,
                                             const juce::AudioBuffer<float>& buffer,
                                             double sampleRate)
{
    ensureLayout();
    juce::File dest = getSamplesFolder().getChildFile (fileName);

    juce::WavAudioFormat wavFormat;
    std::unique_ptr<juce::FileOutputStream> stream (dest.createOutputStream());
    if (stream == nullptr)
        return {};

    std::unique_ptr<juce::AudioFormatWriter> writer (
        wavFormat.createWriterFor (stream.get(), sampleRate,
                                   (unsigned int) buffer.getNumChannels(),
                                   24, {}, 0));
    if (writer == nullptr)
        return {};

    stream.release(); // the writer owns the stream now
    writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples());
    return dest;
}

bool SoundbankManager::writePreset (const juce::File& file, const Phraze::Preset& preset)
{
    if (! file.getParentDirectory().createDirectory())
        return false;

    return file.replaceWithText (preset.toJson());
}

juce::String SoundbankManager::uniqueSampleFileName (const juce::String& wantedName) const
{
    juce::File candidate = getSamplesFolder().getChildFile (wantedName);
    if (! candidate.existsAsFile())
        return wantedName;

    const juce::String stem = candidate.getFileNameWithoutExtension();
    const juce::String ext = candidate.getFileExtension();
    int n = 2;
    while (getSamplesFolder().getChildFile (stem + " " + juce::String (n) + ext).existsAsFile())
        ++n;
    return stem + " " + juce::String (n) + ext;
}

juce::String SoundbankManager::uniquePresetFileName (const juce::String& wantedName) const
{
    juce::File candidate = getPresetsFolder().getChildFile (wantedName);
    if (! candidate.existsAsFile())
        return wantedName;

    const juce::String stem = candidate.getFileNameWithoutExtension();
    const juce::String ext = candidate.getFileExtension();
    int n = 2;
    while (getPresetsFolder().getChildFile (stem + " " + juce::String (n) + ext).existsAsFile())
        ++n;
    return stem + " " + juce::String (n) + ext;
}
