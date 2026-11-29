#pragma once

#include <JuceHeader.h>
#include <functional>
#include <memory>
#include <mutex>

// PhrazeSettings — the process-wide settings file (audit D21).
//
// Every processor instance in this process shares ONE
// PropertiesFile, and every write goes through write(), which
// serialises on a process lock, reloads from disk first (so a
// write by another PHRAZE instance or another DAW is picked
// up), applies the change, and saves. Before this, each
// instance owned its own PropertiesFile and saved over the
// others' changes with no lock at all.
//
// The settings file itself stays under AppData (it is small
// app state, not the user's sample library — the soundbank
// move to Documents is D22, a separate change).
class PhrazeSettings
{
public:
    // The shared instance (created once per process).
    static juce::PropertiesFile* get();

    // Apply a settings change under the process lock and save.
    // `fn` runs with the lock held; it must be quick (setValue /
    // removeValue only) and must not call back into write().
    static void write (const std::function<void (juce::PropertiesFile*)>& fn);

private:
    static std::recursive_mutex mutex;
    static std::shared_ptr<juce::PropertiesFile> shared;
};
