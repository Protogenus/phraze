#pragma once

#include <JuceHeader.h>
#include "MelodyPattern.h"
#include "SoundbankManager.h"

// MelodyLibrary — the melody pattern library (message thread).
//
// Built-in patterns: the 260 .mid files in the project's
// Melodies/ folder, embedded in the plugin as binary data
// (CMakeLists.txt globs them into PhrazeBinaryData), plus the
// manifest.json that lists them. The manifest is the source of
// truth for the picker: category, name, key and BPM per pattern.
// A pattern's MIDI bytes are found by its file BASENAME, run
// through the same sanitising BinaryBuilder uses (space -> '_',
// '.' -> '_', keep only [A-Za-z_0-9]) — the basenames are unique
// across all 260 files (verified when they were added), so the
// resource name is unambiguous.
//
// User melodies: .mid files in <soundbank>/Melodies/User/,
// written by the piano roll's Save button. They are read from
// disk at runtime (not embedded) and appear under the "User"
// category in the picker.
//
// Loaded patterns are cached here (file -> shared_ptr) and the
// cache is never cleared except when a user pattern is
// overwritten, so the audio thread never frees a pattern: the
// library always holds a reference to every pattern the audio
// thread can be playing.
class MelodyLibrary
{
public:
    struct Entry
    {
        juce::String file;     // relative path, e.g. "Arpeggios/Arp_01_A.mid" or "User/My Melody.mid"
        juce::String category; // Melodies, Arpeggios, Chords, Bass, Riffs, Drums, User
        juce::String name;     // display name, e.g. "Arp_01_A"
        juce::String key;      // e.g. "A", "" when unknown
        double bpm = 0.0;      // 0 when unknown
    };

    explicit MelodyLibrary (SoundbankManager& soundbank);

    // All built-in entries from the embedded manifest, in
    // manifest order. Empty when the manifest resource is
    // missing (e.g. a build before Melodies/ was embedded).
    const std::vector<Entry>& getBuiltInEntries() const { return builtInEntries; }

    // The category names present in the built-in library, in a
    // fixed display order.
    static const std::vector<juce::String>& getCategoryOrder();

    // All entries for the picker: built-in entries, then the
    // User entries (scanned from disk each call, so a melody
    // saved from the piano roll shows up immediately).
    std::vector<Entry> getAllEntries() const;

    // User melodies on disk (<soundbank>/Melodies/User/*.mid).
    std::vector<Entry> listUserPatterns() const;

    // Load a pattern by its relative file path (built-in or
    // "User/..."). Returns nullptr when the file cannot be found
    // or parsed. The result is cached; the same shared_ptr is
    // returned for the same file until it is overwritten.
    std::shared_ptr<const Melody::Pattern> loadPattern (const juce::String& file);

    // The folder user melodies are saved to. Created on demand
    // by saveUserPattern (not by the constructor, so merely
    // opening the plugin does not create folders).
    juce::File getUserFolder() const;

    // Save a user melody as <name>.mid in the User folder.
    // The name is made file-legal and uniquified when a file
    // with that name already exists. Returns the relative file
    // path ("User/<name>.mid"), or "" on failure. The cache
    // entry for that file is dropped so the new file is loaded
    // fresh.
    juce::String saveUserPattern (const juce::String& name,
                                  const Melody::Pattern& pattern);

    // The BinaryData resource name for a file basename — the
    // same sanitising BinaryBuilder applies (see the header
    // comment). Exposed for the tests.
    static juce::String resourceNameForBasename (const juce::String& basename);

private:
    void loadManifest();

    SoundbankManager& soundbank;
    std::vector<Entry> builtInEntries;
    std::map<juce::String, std::shared_ptr<const Melody::Pattern>> cache;
};
