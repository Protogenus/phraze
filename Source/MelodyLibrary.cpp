#include "MelodyLibrary.h"
#include "PhrazeBinaryData.h"

MelodyLibrary::MelodyLibrary (SoundbankManager& sb)
    : soundbank (sb)
{
    loadManifest();
}

const std::vector<juce::String>& MelodyLibrary::getCategoryOrder()
{
    static const std::vector<juce::String> order
    {
        "Melodies", "Arpeggios", "Chords", "Bass", "Riffs", "Drums", "User"
    };
    return order;
}

juce::String MelodyLibrary::resourceNameForBasename (const juce::String& basename)
{
    // Mirror BinaryBuilder (JUCE extras/BinaryBuilder/Source/
    // Main.cpp): space -> '_', '.' -> '_', then keep only
    // [A-Za-z_0-9].
    juce::String name = basename.replaceCharacter (' ', '_').replaceCharacter ('.', '_');
    juce::String out;
    for (const auto ch : name)
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')
            || (ch >= '0' && ch <= '9') || ch == '_')
            out += ch;
    return out;
}

void MelodyLibrary::loadManifest()
{
    builtInEntries.clear();

    int size = 0;
    const char* data = PhrazeBinaryData::getNamedResource ("manifest_json", size);
    if (data == nullptr || size <= 0)
        return; // no embedded manifest (a build before Melodies/ was added)

    const juce::var parsed = juce::JSON::parse (juce::String::fromUTF8 (data, size));
    if (! parsed.isObject())
        return;

    const auto* patterns = parsed["patterns"].getArray();
    if (patterns == nullptr)
        return;

    for (const auto& p : *patterns)
    {
        if (! p.isObject())
            continue;
        Entry e;
        e.file = p["file"].toString();
        e.category = p["category"].toString();
        e.name = p["name"].toString();
        e.key = p["key"].isVoid() ? juce::String() : p["key"].toString();
        e.bpm = p["bpm"].isVoid() ? 0.0 : (double) p["bpm"];
        if (e.file.isNotEmpty() && e.name.isNotEmpty())
            builtInEntries.push_back (e);
    }
}

std::vector<MelodyLibrary::Entry> MelodyLibrary::getAllEntries() const
{
    std::vector<Entry> all = builtInEntries;
    const auto user = listUserPatterns();
    all.insert (all.end(), user.begin(), user.end());
    return all;
}

juce::File MelodyLibrary::getUserFolder() const
{
    return soundbank.getSoundbankPath().getChildFile ("Melodies").getChildFile ("User");
}

std::vector<MelodyLibrary::Entry> MelodyLibrary::listUserPatterns() const
{
    std::vector<Entry> out;
    const juce::File folder = getUserFolder();
    if (! folder.isDirectory())
        return out;

    juce::Array<juce::File> files;
    folder.findChildFiles (files, juce::File::findFiles, false, "*.mid");
    files.sort();
    for (const auto& f : files)
    {
        Entry e;
        e.file = "User/" + f.getFileName();
        e.category = "User";
        e.name = f.getFileNameWithoutExtension();
        e.key = {};
        e.bpm = 0.0;
        out.push_back (e);
    }
    return out;
}

std::shared_ptr<const Melody::Pattern> MelodyLibrary::loadPattern (const juce::String& file)
{
    if (file.isEmpty())
        return nullptr;

    auto cached = cache.find (file);
    if (cached != cache.end())
        return cached->second;

    std::shared_ptr<const Melody::Pattern> result;

    if (file.startsWith ("User/"))
    {
        // User melody: read from disk.
        const juce::File f = getUserFolder().getChildFile (file.fromFirstOccurrenceOf ("User/", false, false));
        if (f.existsAsFile())
        {
            juce::MemoryBlock data;
            if (f.loadFileAsData (data) && data.getSize() > 0)
            {
                auto pattern = std::make_shared<Melody::Pattern>();
                pattern->file = file;
                pattern->category = "User";
                pattern->name = f.getFileNameWithoutExtension();
                if (Melody::Pattern::loadFromMidi (data.getData(), data.getSize(), *pattern))
                    result = pattern;
            }
        }
    }
    else
    {
        // Built-in pattern: MIDI bytes from the embedded binary
        // data, looked up by the file's sanitised basename.
        const juce::String resource = resourceNameForBasename (
            juce::File (file).getFileName());
        int size = 0;
        if (const char* data = PhrazeBinaryData::getNamedResource (resource.toRawUTF8(), size))
        {
            if (size > 0)
            {
                auto pattern = std::make_shared<Melody::Pattern>();
                pattern->file = file;
                // Category/name and the BPM fallback come from the
                // manifest entry when there is one; the file's own
                // tempo event wins when it has one.
                double manifestBpm = 120.0;
                for (const auto& e : builtInEntries)
                {
                    if (e.file == file)
                    {
                        pattern->category = e.category;
                        pattern->name = e.name;
                        if (e.bpm > 0.0)
                            manifestBpm = e.bpm;
                        break;
                    }
                }
                if (Melody::Pattern::loadFromMidi (data, (size_t) size, *pattern, manifestBpm))
                    result = pattern;
            }
        }
    }

    if (result != nullptr)
        cache[file] = result;
    return result;
}

juce::String MelodyLibrary::saveUserPattern (const juce::String& name,
                                            const Melody::Pattern& pattern)
{
    const juce::File folder = getUserFolder();
    if (! folder.createDirectory())
        return {};

    juce::String base = juce::File::createLegalFileName (name.trim());
    if (base.isEmpty())
        base = "Untitled Melody";

    juce::String fileName = base + ".mid";
    int suffix = 2;
    while (folder.getChildFile (fileName).existsAsFile())
        fileName = base + " " + juce::String (suffix++) + ".mid";

    const juce::File file = folder.getChildFile (fileName);
    if (! pattern.writeToMidiFile (file))
        return {};

    const juce::String relative = "User/" + fileName;
    cache.erase (relative); // load it fresh next time
    return relative;
}
