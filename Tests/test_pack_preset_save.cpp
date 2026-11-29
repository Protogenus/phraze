// Tests for the pack-preset save link (2026-11-28): saving a
// pack preset must not break its sample link, and lazy slicing
// must not fill the library with copies.
//
// Bug: lazy slicing runs on a background thread; when it finished
// on a factory (pack) preset it called savePreset(toSave, true),
// and savePreset redirected pack presets to a NEW copy in the
// top-level presets/ folder (to avoid overwriting the pack). The
// copy kept sample="samples/X.wav", which resolves nowhere from
// its new location — the pack-folder lookup now points at the
// soundbank root — so the copy was broken ("Sample missing"),
// savePreset re-selected it, and every factory preset clicked
// spawned another broken copy under the "Soundbank" pack group.
// The idle delay was the background slicing finishing after the
// user walked away. The same redirect also broke trim-drag and
// Slices-toggle saves of pack presets.
//
// Fix: (1) lazy slicing never saves a pack preset (slices stay in
// memory); (2) a redirected save rewrites the sample path to be
// relative to the soundbank root, so a user-edited copy resolves;
// (3) the last-resort sample lookup searches pack samples too,
// which heals copies written before the fix.

#include <JuceHeader.h>
#include <cstdio>
#include "test_harness.h"
#include "../Source/PluginProcessor.h"
#include "../Source/Preset.h"

namespace
{
    // A mono sine as a stereo 24-bit WAV.
    void writeSineWav (const juce::File& file, double freq, double seconds = 1.5)
    {
        const double sampleRate = 44100.0;
        const int numSamples = (int) (sampleRate * seconds);
        juce::AudioBuffer<float> stereo (2, numSamples);
        for (int i = 0; i < numSamples; ++i)
        {
            const float s = 0.5f * std::sin (2.0 * juce::MathConstants<double>::pi * freq * i / sampleRate);
            stereo.setSample (0, i, s);
            stereo.setSample (1, i, s);
        }
        auto* stream = new juce::FileOutputStream (file);
        CHECK (! stream->failedToOpen());
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer (
            wav.createWriterFor (stream, sampleRate, 2, 24, {}, 0));
        CHECK (writer != nullptr);
        if (writer != nullptr)
            writer->writeFromAudioSampleBuffer (stereo, 0, numSamples);
    }

    // Find a preset entry by file, or -1.
    int findPresetIndexByFile (PhrazeAudioProcessor& proc, const juce::File& file)
    {
        const auto& entries = proc.getPresets().getEntries();
        for (size_t i = 0; i < entries.size(); ++i)
            if (entries[i].file == file)
                return (int) i;
        return -1;
    }

    // Pump the lazy-slice completion until the job finishes (or
    // the timeout hits). Same pattern as test_auto_slice.cpp: the
    // AsyncUpdater completion only runs when driven — there is no
    // running message loop in a test.
    bool waitForLazySlice (PhrazeAudioProcessor& proc, int timeoutMs = 5000)
    {
        const auto deadline = juce::Time::getCurrentTime() + juce::RelativeTime::milliseconds (timeoutMs);
        while (proc.isLazySlicing())
        {
            proc.processPendingLazySliceUpdate();
            juce::Thread::sleep (10);
            if (juce::Time::getCurrentTime() > deadline)
                return false;
        }
        proc.processPendingLazySliceUpdate();
        return true;
    }

    void restoreBank (PhrazeAudioProcessor& proc, const juce::String& previousPath)
    {
        if (auto* props = proc.getProperties())
        {
            if (previousPath.isEmpty())
                props->removeValue ("soundbankPath");
            else
                props->setValue ("soundbankPath", previousPath);
            props->saveIfNeeded();
        }
    }

    struct PackBank
    {
        juce::File bank;
        juce::File packSample;
        juce::File packPreset;
        juce::String previousPath;
    };

    // Throwaway soundbank with one pack preset:
    //   expansions/Test Pack/presets/Pack Tone.json
    //   expansions/Test Pack/samples/packtone-C3.wav
    // The preset carries the pack's short sample path
    // ("samples/packtone-C3.wav") and no slices.
    PackBank setupPackBank (PhrazeAudioProcessor& proc)
    {
        PackBank out;
        out.bank = juce::File::getSpecialLocation (juce::File::tempDirectory)
                       .getChildFile ("PhrazeTests-PackSave");
        out.bank.deleteRecursively();
        out.bank.createDirectory();

        auto* props = proc.getProperties();
        out.previousPath = props != nullptr ? props->getValue ("soundbankPath") : juce::String();
        proc.getSoundbank().setSoundbankPath (out.bank);
        proc.getSoundbank().ensureLayout();

        const auto packDir = out.bank.getChildFile ("expansions").getChildFile ("Test Pack");
        packDir.getChildFile ("presets").createDirectory();
        packDir.getChildFile ("samples").createDirectory();

        out.packSample = packDir.getChildFile ("samples").getChildFile ("packtone-C3.wav");
        writeSineWav (out.packSample, 220.0);

        Phraze::Preset preset;
        preset.name = "Pack Tone";
        preset.mode = Phraze::Mode::Chop;
        preset.sample = "samples/packtone-C3.wav";
        preset.rootNote = 60;
        preset.slicesEnabled = true;
        out.packPreset = packDir.getChildFile ("presets").getChildFile ("Pack Tone.json");
        CHECK (proc.getSoundbank().writePreset (out.packPreset, preset));
        proc.getPresets().rescan();

        proc.prepareToPlay (44100.0, 512);
        return out;
    }

    void testPackPresetRedirectKeepsSample()
    {
        PhrazeAudioProcessor proc;
        const auto bank = setupPackBank (proc);

        const int index = findPresetIndexByFile (proc, bank.packPreset);
        CHECK (index >= 0);
        if (index < 0)
        {
            restoreBank (proc, bank.previousPath);
            return;
        }

        // Slow the worker down so the lazy-slice job is provably
        // still running right after selection.
        proc.setLazySliceTestDelayMs (200);
        proc.loadPresetAtIndex (index);
        CHECK (proc.waitForSampleLoad());
        CHECK (proc.hasSample());

        // Let the lazy-slice job finish first, so the save below
        // is the only thing that can create a copy.
        CHECK (proc.isLazySlicing());
        proc.setLazySliceTestDelayMs (0);
        CHECK (waitForLazySlice (proc));
        CHECK (proc.getSoundbank().getPresetsFolder()
                   .findChildFiles (juce::File::findFiles, false, "*.json").isEmpty());

        // Simulate a user edit save (trim drag / Slices toggle):
        // savePreset with overwriteCurrent on the pack preset.
        const Phraze::Preset current = proc.getCurrentPreset();
        const juce::File copy = proc.getPresets().savePreset (current, true);
        CHECK (copy != juce::File());
        CHECK (copy.getParentDirectory() == proc.getSoundbank().getPresetsFolder());
        CHECK (copy != bank.packPreset);
        // The pack file itself is untouched.
        CHECK (bank.packPreset.existsAsFile());

        // The copy's sample path resolves to the pack sample.
        Phraze::Preset copyPreset;
        CHECK (Phraze::Preset::fromJson (copy.loadFileAsString(), copyPreset));
        CHECK (copyPreset.sample.contains ("packtone-C3.wav"));
        CHECK (copyPreset.sample.contains ("expansions"));
        const auto resolved = proc.getSoundbank().resolveSample (copyPreset.sample, copy);
        CHECK (resolved.existsAsFile());
        CHECK (resolved == bank.packSample);

        // The copy is the current preset now, and it loads and
        // plays end to end.
        CHECK (proc.getPresets().getCurrentEntry() != nullptr);
        CHECK (proc.getPresets().getCurrentEntry()->file == copy);
        proc.loadPresetAtIndex (proc.getPresets().getCurrentIndex());
        CHECK (proc.waitForSampleLoad());
        CHECK (proc.hasSample());

        restoreBank (proc, bank.previousPath);
    }

    void testOldPackCopyResolvesByFilename()
    {
        PhrazeAudioProcessor proc;
        const auto bank = setupPackBank (proc);

        // A top-level copy written the old way: the pack's short
        // sample path, as the pre-fix redirect produced it.
        Phraze::Preset copyPreset;
        copyPreset.name = "Pack Tone";
        copyPreset.mode = Phraze::Mode::Chop;
        copyPreset.sample = "samples/packtone-C3.wav";
        copyPreset.rootNote = 60;
        copyPreset.slicesEnabled = true;
        const auto copyFile = proc.getSoundbank().getPresetsFolder()
                                  .getChildFile ("Pack Tone.json");
        CHECK (proc.getSoundbank().writePreset (copyFile, copyPreset));
        proc.getPresets().rescan();

        // The last-resort lookup finds the pack sample by
        // filename, so the old copy heals without being rewritten.
        const auto resolved = proc.getSoundbank().resolveSample ("samples/packtone-C3.wav", copyFile);
        CHECK (resolved.existsAsFile());
        CHECK (resolved == bank.packSample);

        // And the healed copy loads and plays end to end.
        const int index = findPresetIndexByFile (proc, copyFile);
        CHECK (index >= 0);
        if (index >= 0)
        {
            proc.loadPresetAtIndex (index);
            CHECK (proc.waitForSampleLoad());
            CHECK (proc.hasSample());
        }

        restoreBank (proc, bank.previousPath);
    }

    void testLazySliceDoesNotSavePackPreset()
    {
        PhrazeAudioProcessor proc;
        const auto bank = setupPackBank (proc);

        const int index = findPresetIndexByFile (proc, bank.packPreset);
        CHECK (index >= 0);
        if (index < 0)
        {
            restoreBank (proc, bank.previousPath);
            return;
        }

        // Slow the worker down so the job is provably still
        // running right after selection.
        proc.setLazySliceTestDelayMs (200);
        proc.loadPresetAtIndex (index);
        CHECK (proc.waitForSampleLoad());
        CHECK (proc.isLazySlicing());
        CHECK (proc.getStatusMessage() == "Slicing...");
        proc.setLazySliceTestDelayMs (0);
        CHECK (waitForLazySlice (proc));
        CHECK (! proc.isLazySlicing());

        // Slices are live in memory (the 1.5 s sine falls back
        // to equal 0.5 s divisions: 3 slices).
        const auto slices = proc.getActiveSlices();
        CHECK (slices.size() == 3);

        // But no copy appeared in the top-level presets folder.
        CHECK (proc.getSoundbank().getPresetsFolder()
                   .findChildFiles (juce::File::findFiles, false, "*.json").isEmpty());

        // And the current entry is still the pack preset itself.
        CHECK (proc.getPresets().getCurrentEntry() != nullptr);
        CHECK (proc.getPresets().getCurrentEntry()->file == bank.packPreset);

        restoreBank (proc, bank.previousPath);
    }
}

void runPackPresetSaveTests()
{
    testPackPresetRedirectKeepsSample();
    testOldPackCopyResolvesByFilename();
    testLazySliceDoesNotSavePackPreset();
}
