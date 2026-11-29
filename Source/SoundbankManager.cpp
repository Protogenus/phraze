#include "SoundbankManager.h"
#include "PhrazeSettings.h"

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
    // v1 default: Documents/PHRAZE/Soundbank. A roaming-profile
    // folder (userApplicationDataDirectory) is a bad home for a
    // user's sample library — it roams with the profile, is
    // hidden from the user, and is wiped by profile resets.
    // Migration: a soundbank already living under the old AppData
    // location keeps working. The old location wins only when it
    // actually has content (presets, samples or packs) — an empty
    // directory left behind by an earlier run must not win over
    // the new default, or the first run after this change would
    // orphan the old library by creating an empty Documents
    // folder and then preferring it. The stored soundbankPath
    // setting (when present) wins over both.
    const auto documents = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
        .getChildFile ("PHRAZE")
        .getChildFile ("Soundbank");
    const auto legacy = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("PHRAZE")
        .getChildFile ("Soundbank");

    auto hasContent = [] (const juce::File& dir)
    {
        if (! dir.isDirectory())
            return false;
        if (! dir.getChildFile ("presets").findChildFiles (juce::File::findFiles, false, "*.json").isEmpty())
            return true;
        if (! dir.getChildFile ("samples").findChildFiles (juce::File::findFiles, false).isEmpty())
            return true;
        if (! dir.getChildFile ("expansions").findChildFiles (juce::File::findDirectories, false).isEmpty())
            return true;
        return false;
    };

    if (hasContent (legacy))
        return legacy;
    return documents;
}

juce::File SoundbankManager::getSoundbankPath() const
{
    return soundbankPath;
}

void SoundbankManager::setSoundbankPath (const juce::File& path)
{
    soundbankPath = path;
    PhrazeSettings::write ([path] (juce::PropertiesFile* props)
    {
        props->setValue ("soundbankPath", path.getFullPathName());
    });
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

    // Preset names sort case-insensitively: a case-sensitive
    // sort puts "Zebra" before "apple", which reads as broken in
    // the library list.
    std::sort (files.begin(), files.end(),
               [] (const juce::File& a, const juce::File& b)
               { return a.getFileName().compareIgnoreCase (b.getFileName()) < 0; });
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
               { return a.getFileName().compareIgnoreCase (b.getFileName()) < 0; });
    return files;
}

std::vector<juce::File> SoundbankManager::listExpansionSampleFiles() const
{
    std::vector<juce::File> files;
    const auto expansions = getExpansionsFolder();
    if (! expansions.isDirectory())
        return files;

    for (const auto& pack : expansions.findChildFiles (juce::File::findDirectories, false))
    {
        const auto samples = pack.getChildFile ("samples");
        if (! samples.isDirectory())
            continue;

        for (const auto& ext : { "*.wav", "*.aif", "*.aiff", "*.flac" })
            for (const auto& f : samples.findChildFiles (juce::File::findFiles, false, ext))
                files.push_back (f);
    }

    std::sort (files.begin(), files.end(),
               [] (const juce::File& a, const juce::File& b)
               { return a.getFileName().compareIgnoreCase (b.getFileName()) < 0; });
    return files;
}

juce::File SoundbankManager::resolveSample (const juce::String& relativePath,
                                            const juce::File& presetFile) const
{
    if (relativePath.isEmpty())
        return {};

    // Preset JSON is data — including pack files the user imports
    // — so a crafted "sample" path must not escape the soundbank.
    // Reject any ".." segment (a path that climbs out of its
    // folder) and any absolute path that is not inside the
    // soundbank. A ".." inside a plain filename (e.g. "a..b.wav")
    // is fine — only a whole ".." segment is rejected.
    auto hasDotDotSegment = [] (const juce::String& path)
    {
        for (const auto& part : juce::StringArray::fromTokens (path, "/\\", ""))
            if (part == "..")
                return true;
        return false;
    };
    if (hasDotDotSegment (relativePath))
        return {};

    // Absolute path: honoured only when it is inside the
    // soundbank (portable installs may store one). Anything else
    // is refused, not resolved.
    const juce::File asGiven (relativePath);
    if (juce::File::isAbsolutePath (relativePath))
    {
        if (asGiven.isAChildOf (soundbankPath) && asGiven.existsAsFile())
            return asGiven;
        return {};
    }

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

    // Last resort: same filename anywhere in the soundbank —
    // the top-level samples/ folder first, then every pack's
    // samples/ folder. A top-level copy of a pack preset, made
    // before the redirect rewrite in PresetManager::savePreset,
    // still carries the pack's short sample path, and this is
    // what finds its sample again.
    const juce::String name = juce::File (relativePath).getFileName();
    for (const auto& f : listSampleFiles())
        if (f.getFileName() == name)
            return f;
    for (const auto& f : listExpansionSampleFiles())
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
                                             const std::shared_ptr<const juce::AudioBuffer<float>>& buffer,
                                             double sampleRate)
{
    ensureLayout();
    if (buffer == nullptr)
        return {};
    const juce::File dest = getSamplesFolder().getChildFile (fileName);

    // Write to a temp file first, then rename: a failed or
    // interrupted write never leaves a truncated WAV at the
    // destination, and FileOutputStream on POSIX opens an
    // existing file for append instead of truncating it, so
    // writing in place could corrupt a file that already exists.
    // The write result is checked — a full disk or a failed
    // flush used to be silently reported as success.
    const juce::File temp = dest.getSiblingFile (fileName + ".tmp");
    temp.deleteFile();

    juce::WavAudioFormat wavFormat;
    std::unique_ptr<juce::OutputStream> stream (temp.createOutputStream());
    if (stream == nullptr)
        return {};

    // The new overload takes the stream by unique_ptr reference
    // and takes ownership of it (the writer deletes it); if it
    // returns nullptr the stream stays owned here.
    std::unique_ptr<juce::AudioFormatWriter> writer (
        wavFormat.createWriterFor (stream, juce::AudioFormatWriterOptions()
            .withSampleRate (sampleRate)
            .withNumChannels ((unsigned int) buffer->getNumChannels())
            .withBitsPerSample (24)));
    if (writer == nullptr)
    {
        temp.deleteFile();
        return {};
    }

    if (! writer->writeFromAudioSampleBuffer (*buffer, 0, buffer->getNumSamples()))
    {
        temp.deleteFile();
        return {};
    }
    writer.reset(); // flush + close before the rename
    if (! temp.moveFileTo (dest))
    {
        temp.deleteFile();
        return {};
    }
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
