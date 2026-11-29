#include "PhrazeSettings.h"

std::recursive_mutex PhrazeSettings::mutex;
std::shared_ptr<juce::PropertiesFile> PhrazeSettings::shared;

juce::PropertiesFile* PhrazeSettings::get()
{
    std::lock_guard<std::recursive_mutex> lock (mutex);
    if (shared == nullptr)
    {
        const auto dir = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                             .getChildFile ("PHRAZE");
        dir.createDirectory();
        shared = std::make_unique<juce::PropertiesFile> (
            dir.getChildFile ("PHRAZE.settings"),
            juce::PropertiesFile::Options()); // default storage format is storeAsXML
    }
    return shared.get();
}

void PhrazeSettings::write (const std::function<void (juce::PropertiesFile*)>& fn)
{
    std::lock_guard<std::recursive_mutex> lock (mutex);
    auto* props = get();
    if (props == nullptr || fn == nullptr)
        return;

    // Serialise against other processes. A lock that cannot be
    // taken within a second must never block the UI — the write
    // still goes ahead (best effort), it just may race another
    // process's write.
    const auto lockFile = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                              .getChildFile ("PHRAZE")
                              .getChildFile ("PHRAZE.settings.lock");
    juce::InterProcessLock fileLock (lockFile.getFullPathName());
    const bool locked = fileLock.enter (1000);
    props->reload(); // pick up another process's writes first
    fn (props);
    props->saveIfNeeded();
    if (locked)
        fileLock.exit();
}
