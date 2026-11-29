// Factory preset pack tests (tools/build_presets_pack.py).
//
// Two parts:
//  1. Inline JSON in the exact schema the builder emits — always runs.
//     Proves a generated preset parses, carries its mode/root/key/scale,
//     and applies to a processor without error.
//  2. Pack validation — runs only when the generated pack is present
//     (Presets/manifest.json found by searching up from the working
//     directory). For every entry it parses the preset JSON with the
//     real Preset::fromJson, checks the fields match the manifest, and
//     confirms the sample file exists. When the pack is absent (e.g.
//     CI, where the ~200 MB of audio is not checked in) it prints a
//     skip note and passes — the pack is validated locally, not faked.
#include <JuceHeader.h>
#include <cstdio>
#include "test_harness.h"
#include "../Source/Preset.h"
#include "../Source/PluginProcessor.h"

static void checkFactoryPresetJson()
{
    // A Note preset with a key/scale, as the builder emits it.
    const char* noteJson = R"JSON({
      "version": 1,
      "name": "Melodic D Minor Choir",
      "mode": "Note",
      "sample": "samples/Melodic D Minor Choir.wav",
      "rootNote": 60,
      "tune": 0.0,
      "attackMs": 80.0,
      "releaseMs": 500.0,
      "gainDb": 0.0,
      "pan": 0.0,
      "glideMs": 0.0,
      "key": "D",
      "scale": "Minor",
      "pitchSt": 0.0,
      "transposeSt": 0.0,
      "formant": 0.0,
      "mix": {"dryDb": 0.0, "voiceDb": 0.0, "reverbDb": -12.0},
      "reverb": {"type": "Hall", "mix": 0.5, "size": 0.6, "damping": 0.5, "width": 1.0},
      "delay": {"time": "1/4 Dotted", "mix": 0.25, "feedback": 0.35},
      "effectsOn": true, "reverbOn": true, "delayOn": true,
      "trimStartSec": 0.0, "trimEndSec": 0.0
    })JSON";

    Phraze::Preset p;
    CHECK (Phraze::Preset::fromJson (noteJson, p));
    CHECK (p.name == "Melodic D Minor Choir");
    CHECK (p.mode == Phraze::Mode::Note);
    CHECK (p.sample == "samples/Melodic D Minor Choir.wav");
    CHECK (p.rootNote == 60);
    CHECK (p.key == 2); // D
    CHECK (p.scale == ScaleLock::Scale::Minor);
    CHECK_NEAR (p.reverbDb, -12.0, 1e-6); // builder default: reverb behind the vocal
    CHECK_NEAR (p.attackMs, 80.0, 1e-6);
    CHECK_NEAR (p.releaseMs, 500.0, 1e-6);
    CHECK_NEAR (p.trimStartSec, 0.0, 1e-9);
    CHECK_NEAR (p.trimEndSec, 0.0, 1e-9);

    // A Chop preset: short file, no key token, default C / Chromatic.
    const char* chopJson = R"JSON({
      "version": 1,
      "name": "Female Punchy Ahh",
      "mode": "Chop",
      "sample": "samples/Female Punchy Ahh.wav",
      "rootNote": 60,
      "tune": 0.0,
      "attackMs": 2.0,
      "releaseMs": 120.0,
      "gainDb": 0.0,
      "pan": 0.0,
      "glideMs": 0.0,
      "key": "C",
      "scale": "Chromatic",
      "pitchSt": 0.0,
      "transposeSt": 0.0,
      "formant": 0.0,
      "mix": {"dryDb": 0.0, "voiceDb": 0.0, "reverbDb": -12.0},
      "reverb": {"type": "Hall", "mix": 0.5, "size": 0.6, "damping": 0.5, "width": 1.0},
      "delay": {"time": "1/4 Dotted", "mix": 0.25, "feedback": 0.35},
      "effectsOn": true, "reverbOn": true, "delayOn": true,
      "trimStartSec": 0.0, "trimEndSec": 0.0
    })JSON";

    Phraze::Preset c;
    CHECK (Phraze::Preset::fromJson (chopJson, c));
    CHECK (c.mode == Phraze::Mode::Chop);
    CHECK (c.key == 0);
    CHECK (c.scale == ScaleLock::Scale::Chromatic);
    CHECK_NEAR (c.reverbDb, -12.0, 1e-6);
    CHECK_NEAR (c.attackMs, 2.0, 1e-6);
    CHECK_NEAR (c.releaseMs, 120.0, 1e-6);

    // Round-trip: the struct writes the same schema back.
    Phraze::Preset back;
    CHECK (Phraze::Preset::fromJson (p.toJson(), back));
    CHECK (back.name == p.name);
    CHECK (back.mode == p.mode);
    CHECK (back.key == p.key);
    CHECK (back.scale == p.scale);
    CHECK (back.sample == p.sample);
}

// Search upward from the working directory for Presets/manifest.json.
static juce::File findPackManifest()
{
    juce::File dir = juce::File::getCurrentWorkingDirectory();
    for (int i = 0; i < 6 && dir != juce::File(); ++i)
    {
        const juce::File candidate = dir.getChildFile ("Presets")
                                        .getChildFile ("manifest.json");
        if (candidate.existsAsFile())
            return candidate;
        dir = dir.getParentDirectory();
    }
    return {};
}

static void checkFactoryPackOnDisk()
{
    const juce::File manifestFile = findPackManifest();
    if (! manifestFile.existsAsFile())
    {
        std::printf ("factory presets: pack not present (Presets/manifest.json not found) — skipped\n");
        return;
    }

    const juce::var manifest = juce::JSON::parse (manifestFile);
    CHECK (manifest.isObject());
    auto* obj = manifest.getDynamicObject();
    CHECK (obj != nullptr);
    const juce::var presets = obj->getProperty ("presets");
    CHECK (presets.isArray());
    const auto* arr = presets.getArray();
    CHECK (arr != nullptr);
    CHECK (! arr->isEmpty());

    const juce::File packRoot = manifestFile.getParentDirectory();

    // The manifest itself is committed to the repo, but the ~200 MB
    // of preset JSON + audio is NOT (it is gitignored). On CI the
    // manifest is found yet the actual preset files are absent, so
    // checking the manifest alone is not enough — the pack must be
    // declared present only when the real preset files exist. Check
    // the first entry's JSON file; if it is missing, the pack is
    // absent and the whole on-disk validation is skipped.
    const auto* firstArr = presets.getArray();
    if (firstArr == nullptr || firstArr->isEmpty())
    {
        std::printf ("factory presets: pack manifest has no presets — skipped\n");
        return;
    }
    {
        auto* firstEntry = (*firstArr)[0].getDynamicObject();
        if (firstEntry == nullptr)
        {
            std::printf ("factory presets: pack manifest entry unreadable — skipped\n");
            return;
        }
        const juce::File firstJson = packRoot.getChildFile ("expansions")
                                             .getChildFile (firstEntry->getProperty ("category").toString())
                                             .getChildFile ("presets")
                                             .getChildFile (firstEntry->getProperty ("presetFile").toString());
        if (! firstJson.existsAsFile())
        {
            std::printf ("factory presets: pack files not checked in (manifest present, presets absent) — skipped\n");
            return;
        }
    }

    int checked = 0;
    for (const auto& entry : *arr)
    {
        CHECK (entry.isObject());
        auto* e = entry.getDynamicObject();
        CHECK (e != nullptr);
        const juce::String title = e->getProperty ("title").toString();
        const juce::String category = e->getProperty ("category").toString();
        const juce::String presetFile = e->getProperty ("presetFile").toString();
        const juce::String sampleFile = e->getProperty ("sampleFile").toString();
        const juce::String mode = e->getProperty ("mode").toString();
        const int rootNote = (int) e->getProperty ("rootNote");
        const juce::String key = e->getProperty ("key").toString();
        const juce::String scale = e->getProperty ("scale").toString();

        const juce::File jsonFile = packRoot.getChildFile ("expansions")
                                            .getChildFile (category)
                                            .getChildFile ("presets")
                                            .getChildFile (presetFile);
        CHECK (jsonFile.existsAsFile());

        Phraze::Preset p;
        CHECK (Phraze::Preset::fromJson (jsonFile.loadFileAsString(), p));
        CHECK (p.name == title);
        CHECK (p.mode == Phraze::modeFromString (mode));
        CHECK (p.rootNote == rootNote);
        CHECK (p.sample == "samples/" + sampleFile);
        CHECK (p.key >= 0 && p.key < 12);
        CHECK (p.scale == ScaleLock::scaleFromString (scale));
        CHECK_NEAR (p.reverbDb, -12.0, 1e-6); // every pack preset: reverb behind the vocal
        CHECK (p.trimStartSec == 0.0);
        CHECK (p.trimEndSec == 0.0);

        const juce::File sample = packRoot.getChildFile ("expansions")
                                          .getChildFile (category)
                                          .getChildFile ("samples")
                                          .getChildFile (sampleFile);
        CHECK (sample.existsAsFile());
        CHECK (sample.getSize() > 0);
        ++checked;
    }

    std::printf ("factory presets: validated %d presets from the pack\n", checked);
    CHECK (checked == (int) arr->size());

    // The user renamed every preset and removed the ones not on
    // their list (2026-11-28): the pack is 53 presets, the
    // "Drill Choir" category is now "Sus Choir", and none of the
    // 15 removed titles may appear.
    CHECK (checked == 53);
    {
        std::set<juce::String> categories, titles;
        for (const auto& entry : *arr)
        {
            auto* e = entry.getDynamicObject();
            CHECK (e != nullptr);
            categories.insert (e->getProperty ("category").toString());
            titles.insert (e->getProperty ("title").toString());
        }
        CHECK (categories.count ("Sus Choir") == 1);
        CHECK (categories.count ("Drill Choir") == 0);
        CHECK (categories.size() == 6);
        static const char* removed[] = {
            "Ahh Female Elegant Vocal B Major",
            "Amazing Choir Hook", "Cavernous Male Choir",
            "Hbsamples Hbs Inferno Choir D3-A5 104 BPM",
            "Metro Boomin x Gunna Type Loop Choir", "Modal Choral Oohs",
            "Old School Ooh Choir", "Ys Production Choir Simple Melody",
            "Ambient Pad Choir", "Angel Choir Pad Part 4",
            "Dreamy Ethereal Choir 1",
            "Choirs And Angels 2", "Heaven x Church Choir",
            "Rock The Party", "Ying Yang Choir Drill",
        };
        for (const auto* name : removed)
            CHECK (titles.count (juce::String (name)) == 0);
        // Spot-check a few of the user's new names are present.
        CHECK (titles.count ("Female Ether Ahh") == 1);
        CHECK (titles.count ("Choir of Angels III") == 1);
        CHECK (titles.count ("Gargoyle Choir") == 1);
        CHECK (titles.count ("Nordic Siren Choir") == 1);
    }

    // Roots: every preset's rootNote must match the HPS
    // detection mapping in tools/roots.json (built by
    // tools/detect_roots.py, the Python twin of
    // Source/PitchDetector.cpp). A source file with no entry
    // (unpitched material, e.g. Stock Rap) falls back to C3.
    // This is what fixes the detune: the old pack defaulted
    // every root to C3.
    {
        juce::File rootsFile;
        {
            juce::File dir = juce::File::getCurrentWorkingDirectory();
            for (int i = 0; i < 6 && dir != juce::File(); ++i)
            {
                const juce::File candidate = dir.getChildFile ("tools")
                                                .getChildFile ("roots.json");
                if (candidate.existsAsFile()) { rootsFile = candidate; break; }
                dir = dir.getParentDirectory();
            }
        }
        if (! rootsFile.existsAsFile())
        {
            std::printf ("factory presets: tools/roots.json not found — root check skipped\n");
        }
        else
        {
            const juce::var roots = juce::JSON::parse (rootsFile);
            CHECK (roots.isObject());
            auto* rootsObj = roots.getDynamicObject();
            CHECK (rootsObj != nullptr);
            int changed = 0, mapped = 0, fallback = 0;
            juce::String fallbackTitle;
            for (const auto& entry : *arr)
            {
                auto* e = entry.getDynamicObject();
                CHECK (e != nullptr);
                const juce::String source = e->getProperty ("sourceFile").toString();
                const int rootNote = (int) e->getProperty ("rootNote");
                const juce::var mappedVar = rootsObj->getProperty (juce::Identifier (source));
                if (mappedVar.isObject())
                {
                    ++mapped;
                    const int expected = (int) mappedVar.getDynamicObject()->getProperty ("midi");
                    CHECK (rootNote == expected);
                }
                else
                {
                    // No detection (unpitched material) -> C3 fallback.
                    ++fallback;
                    fallbackTitle = e->getProperty ("title").toString();
                    CHECK (rootNote == 60);
                }
                if (rootNote != 60)
                    ++changed;
            }
            // 52 of 53 have a detected root; the one without is
            // Stock Rap (unpitched speech) on the C3 fallback.
            // 47 roots differ from C3 in value (five presets
            // genuinely detect as C3).
            std::printf ("factory presets: %d of %d roots differ from C3, "
                         "%d detected, %d fallback (%s)\n",
                         changed, (int) arr->size(), mapped, fallback,
                         fallbackTitle.toRawUTF8());
            CHECK (mapped == 52);
            CHECK (fallback == 1);
            CHECK (fallbackTitle == "Stock Rap");
            CHECK (changed == 47);
        }
    }

    // End-to-end: load two real pack presets (one Note, one Chop)
    // through the manager (so the current entry is set and the
    // sample resolves relative to the preset file), apply them, and
    // confirm they render audio. The pack root acts as the soundbank
    // root (it holds expansions/).
    const juce::File packRootDir = packRoot;
    juce::String notePresetFile, chopPresetFile;
    for (const auto& entry : *arr)
    {
        auto* e = entry.getDynamicObject();
        if (e == nullptr)
            continue;
        if (e->getProperty ("mode").toString() == "Note" && notePresetFile.isEmpty())
            notePresetFile = e->getProperty ("category").toString() + "/presets/"
                           + e->getProperty ("presetFile").toString();
        if (e->getProperty ("mode").toString() == "Chop" && chopPresetFile.isEmpty())
            chopPresetFile = e->getProperty ("category").toString() + "/presets/"
                           + e->getProperty ("presetFile").toString();
    }
    CHECK (notePresetFile.isNotEmpty());
    CHECK (chopPresetFile.isNotEmpty());

    for (const auto& rel : { notePresetFile, chopPresetFile })
    {
        const juce::File jsonFile = packRootDir.getChildFile ("expansions")
                                               .getChildFile (rel);
        CHECK (jsonFile.existsAsFile());
        PhrazeAudioProcessor proc;
        proc.getSoundbank().setSoundbankPath (packRootDir);
        proc.getPresets().rescan();
        const int index = proc.getPresets().selectPresetByFile (jsonFile);
        CHECK (index >= 0);
        proc.prepareToPlay (44100.0, 512);
        proc.loadPresetAtIndex (index);
        CHECK (proc.waitForSampleLoad());
        CHECK (proc.getActiveSample() != nullptr);
        // Hold the note and render ~0.7 s, tracking the loudest block.
        // Some shipped samples start with leading silence (the first
        // Note preset is silent for ~0.5 s), and short Chop samples
        // end before 0.7 s, so a single window can miss the audio
        // entirely. The max over all blocks is robust to both.
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.9f), 0);
        juce::MidiBuffer empty;
        juce::AudioBuffer<float> buffer (2, 512);
        double maxRms = 0.0;
        for (int block = 0; block < 60; ++block)
        {
            buffer.clear();
            proc.processBlock (buffer, block == 0 ? midi : empty);
            double sum = 0.0;
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                for (int i = 0; i < buffer.getNumSamples(); ++i)
                    sum += (double) buffer.getSample (ch, i) * buffer.getSample (ch, i);
            maxRms = std::max (maxRms, std::sqrt (sum / (buffer.getNumChannels() * buffer.getNumSamples())));
        }
        CHECK (maxRms > 0.001);
        proc.releaseResources();
    }
    std::printf ("factory presets: 2 pack presets loaded and rendered audio\n");

    // The preset menu (opened from the header's Default Presets
    // icon) groups by pack: it must show the renamed "Sus Choir"
    // category and no "Drill Choir".
    {
        PhrazeAudioProcessor proc;
        proc.getSoundbank().setSoundbankPath (packRootDir);
        proc.getPresets().rescan();
        const auto groups = proc.getPresets().getMenuGroups();
        bool hasSus = false, hasDrill = false;
        for (const auto& g : groups)
        {
            if (g.first == "Sus Choir") hasSus = true;
            if (g.first == "Drill Choir") hasDrill = true;
        }
        CHECK (hasSus);
        CHECK (! hasDrill);
        CHECK (groups.size() == 6);
    }
}

void runFactoryPresetTests()
{
    checkFactoryPresetJson();
    checkFactoryPackOnDisk();
}
