// test_auto_slice.cpp
//
// Auto-slicing on import: detection, equal-division fallback,
// note -> slice mapping, preset JSON round-trip, and a render
// test proving a higher key plays its own slice's content,
// not slice 0's.
//
// Every test here is a real assertion on real code: the detector
// runs on synthetic audio with known onsets, the mapping is the
// voice's own `sliceIndexForNote`, and the render test records
// actual plugin output and measures its frequency.

#include "SliceDetector.h"
#include "Preset.h"
#include "PluginProcessor.h"
#include "test_harness.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_core/juce_core.h>

#include <cmath>
#include <cstdio>
#include <vector>

namespace
{

// A buffer of tone bursts separated by silence. Bursts at
// `bursts[i].first` seconds, `bursts[i].second` seconds long, at
// `bursts[i].third` Hz.
juce::AudioBuffer<float> makeBursts (double sampleRate,
                                     const std::vector<std::tuple<double, double, double>>& bursts,
                                     double lengthSec)
{
    juce::AudioBuffer<float> buffer (1, (int) (lengthSec * sampleRate));
    buffer.clear();
    for (const auto& b : bursts)
    {
        const double start = std::get<0> (b), len = std::get<1> (b), freq = std::get<2> (b);
        const int s0 = (int) (start * sampleRate);
        const int n = (int) (len * sampleRate);
        for (int i = 0; i < n && s0 + i < buffer.getNumSamples(); ++i)
        {
            const float v = 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi
                                                     * freq * (double) i / sampleRate);
            buffer.setSample (0, s0 + i, v);
        }
    }
    return buffer;
}

// Frequency of a mono buffer, by zero crossings. Copied from the
// pitch-shift tests: it only needs to distinguish slices that
// are an octave apart, so a rough estimator is fine.
double estimateFreq (const juce::AudioBuffer<float>& buffer, double sampleRate)
{
    const float* data = buffer.getReadPointer (0);
    const int n = buffer.getNumSamples();
    int crossings = 0;
    for (int i = 1; i < n; ++i)
        if ((data[i - 1] < 0.0f && data[i] >= 0.0f) || (data[i - 1] >= 0.0f && data[i] < 0.0f))
            ++crossings;
    if (crossings < 4)
        return 0.0;
    return (double) crossings * sampleRate / (2.0 * (double) n);
}

void testDetection ()
{
    // Four bursts at 440 Hz, starting at 0.10 / 0.60 / 1.10 /
    // 1.60 s, each 0.40 s long, in a 2.00 s file.
    auto buffer = makeBursts (44100.0,
                              { { 0.10, 0.40, 440.0 }, { 0.60, 0.40, 440.0 },
                                { 1.10, 0.40, 440.0 }, { 1.60, 0.40, 440.0 } },
                              2.00);
    const auto slices = SliceDetector::detectSlices (buffer, 44100.0, 0.0, 2.0);
    CHECK (slices.size() == 4);
    if (slices.size() == 4)
    {
        // Slice 0 starts at the region start (the leading
        // silence before the first burst belongs to it); the
        // other slices start at their bursts.
        CHECK_NEAR (slices[0].first, 0.00, 0.001);
        CHECK_NEAR (slices[1].first, 0.60, 0.030);
        CHECK_NEAR (slices[2].first, 1.10, 0.030);
        CHECK_NEAR (slices[3].first, 1.60, 0.030);
        CHECK_NEAR (slices[0].second, 0.60, 0.030);
        CHECK_NEAR (slices[3].second, 2.00, 0.001);
    }

    // Bursts of different lengths: the second burst is short,
    // the third starts after a long silence.
    auto uneven = makeBursts (44100.0,
                              { { 0.00, 0.20, 440.0 }, { 0.30, 0.15, 440.0 },
                                { 1.00, 0.30, 440.0 } },
                              1.50);
    const auto slices2 = SliceDetector::detectSlices (uneven, 44100.0, 0.0, 1.5);
    CHECK (slices2.size() == 3);
    if (slices2.size() == 3)
    {
        CHECK_NEAR (slices2[0].first, 0.00, 0.030);
        CHECK_NEAR (slices2[1].first, 0.30, 0.030);
        CHECK_NEAR (slices2[2].first, 1.00, 0.030);
    }

    // Detection on a sub-region: the region starts mid-file, so
    // slice boundaries are relative to the region, not the file.
    const auto slices3 = SliceDetector::detectSlices (buffer, 44100.0, 0.50, 1.50);
    CHECK (slices3.size() == 2);
    if (slices3.size() == 2)
    {
        CHECK_NEAR (slices3[0].first, 0.50, 0.030);
        CHECK_NEAR (slices3[1].first, 1.10, 0.030);
    }
}

void testFallback ()
{
    // A continuous 440 Hz tone: no onsets at all.
    juce::AudioBuffer<float> tone (1, 44100);
    for (int i = 0; i < tone.getNumSamples(); ++i)
        tone.setSample (0, i, 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi
                                                       * 440.0 * (double) i / 44100.0));
    const auto slices = SliceDetector::detectSlices (tone, 44100.0, 0.0, 1.0);
    CHECK (slices.size() == 2); // 1 s / 0.5 s
    if (slices.size() == 2)
    {
        CHECK_NEAR (slices[0].first, 0.0, 0.001);
        CHECK_NEAR (slices[0].second, 0.5, 0.001);
        CHECK_NEAR (slices[1].first, 0.5, 0.001);
        CHECK_NEAR (slices[1].second, 1.0, 0.001);
    }

    // A 3 s continuous tone: 6 equal 0.5 s slices.
    const auto slices3 = SliceDetector::detectSlices (tone, 44100.0, 0.0, 3.0);
    CHECK (slices3.size() == 6);

    // One burst only: fewer than 2 onsets, so equal division.
    auto one = makeBursts (44100.0, { { 0.20, 0.30, 440.0 } }, 1.0);
    const auto slicesOne = SliceDetector::detectSlices (one, 44100.0, 0.0, 1.0);
    CHECK (slicesOne.size() == 2);

    // A very short region is one slice, not a sliver.
    const auto tiny = SliceDetector::detectSlices (tone, 44100.0, 0.0, 0.15);
    CHECK (tiny.size() == 1);

    // The cap: a 20 s tone at the 0.5 s fallback would want 40
    // slices, capped at 32.
    juce::AudioBuffer<float> longTone (1, (int) (20.0 * 44100.0));
    longTone.clear();
    const auto capped = SliceDetector::detectSlices (longTone, 44100.0, 0.0, 20.0);
    CHECK (capped.size() == 32);

    // equalSlices directly: a 2 s region gives 4 x 0.5 s slices.
    const auto eq = SliceDetector::equalSlices (0.0, 2.0);
    CHECK (eq.size() == 4);
    if (eq.size() == 4)
    {
        CHECK_NEAR (eq[1].first, 0.5, 0.001);
        CHECK_NEAR (eq[3].second, 2.0, 0.001);
    }
    CHECK (SliceDetector::equalSlices (0.0, 0.05).size() == 1);
}

void testMapping ()
{
    // Root C3 (60), 4 slices.
    CHECK (PhrazeSound::sliceIndexForNote (60, 60, 4) == 0);
    CHECK (PhrazeSound::sliceIndexForNote (61, 60, 4) == 1);
    CHECK (PhrazeSound::sliceIndexForNote (62, 60, 4) == 2);
    CHECK (PhrazeSound::sliceIndexForNote (63, 60, 4) == 3);
    CHECK (PhrazeSound::sliceIndexForNote (64, 60, 4) == 3);
    CHECK (PhrazeSound::sliceIndexForNote (79, 60, 4) == 3);
    CHECK (PhrazeSound::sliceIndexForNote (59, 60, 4) == 0);
    CHECK (PhrazeSound::sliceIndexForNote (12, 60, 4) == 0);
    CHECK (PhrazeSound::sliceIndexForNote (60, 60, 0) == -1);
    CHECK (PhrazeSound::sliceIndexForNote (61, 60, 0) == -1);

    // A black-key root: F#3 (66).
    CHECK (PhrazeSound::sliceIndexForNote (66, 66, 3) == 0);
    CHECK (PhrazeSound::sliceIndexForNote (67, 66, 3) == 1);
    CHECK (PhrazeSound::sliceIndexForNote (65, 66, 3) == 0);
    CHECK (PhrazeSound::sliceIndexForNote (70, 66, 3) == 2);
}

void testPresetJson ()
{
    // Round-trip with slices.
    Phraze::Preset preset;
    preset.name = "Sliced";
    preset.rootNote = 60;
    preset.slices = { { 0.0, 0.5 }, { 0.5, 1.0 }, { 1.0, 1.5 } };
    preset.slicesEnabled = true;
    Phraze::Preset back;
    CHECK (Phraze::Preset::fromJson (preset.toJson(), back));
    CHECK (back.slices.size() == 3);
    if (back.slices.size() == 3)
    {
        CHECK_NEAR (back.slices[0].startSec, 0.0, 1e-9);
        CHECK_NEAR (back.slices[1].startSec, 0.5, 1e-9);
        CHECK_NEAR (back.slices[2].endSec, 1.5, 1e-9);
    }
    CHECK (back.slicesEnabled);

    // Disabled slicing round-trips, keeping the slices.
    preset.slicesEnabled = false;
    Phraze::Preset back2;
    CHECK (Phraze::Preset::fromJson (preset.toJson(), back2));
    CHECK (! back2.slicesEnabled);
    CHECK (back2.slices.size() == 3);

    // Old presets: no "slices" field at all.
    Phraze::Preset old;
    CHECK (Phraze::Preset::fromJson ("{ \"name\": \"Old\", \"sampleFile\": \"ahh.wav\","
                                     " \"rootNote\": 60, \"trimStartSec\": 0, \"trimEndSec\": 0 }", old));
    CHECK (old.slices.empty());
    CHECK (old.slicesEnabled);
    CHECK (old.name == "Old");

    // Malformed slices are skipped, not trusted.
    Phraze::Preset badPreset;
    CHECK (Phraze::Preset::fromJson ("{ \"name\": \"Bad\", \"slices\": [[0.5, 0.2], [1.0], \"x\", [0.0, 0.5]] }",
                                     badPreset));
    CHECK (badPreset.slices.size() == 1);
    if (badPreset.slices.size() == 1)
        CHECK_NEAR (badPreset.slices[0].endSec, 0.5, 1e-9);
}

// Write a mono buffer as a stereo WAV (same content both
// channels), for loading through a temp soundbank.
void writeBufferWav (const juce::File& file, const juce::AudioBuffer<float>& mono,
                     double sampleRate = 44100.0)
{
    juce::AudioBuffer<float> stereo (2, mono.getNumSamples());
    for (int i = 0; i < mono.getNumSamples(); ++i)
    {
        const float s = mono.getSample (0, i);
        stereo.setSample (0, i, s);
        stereo.setSample (1, i, s);
    }
    juce::WavAudioFormat wav;
    auto* stream = new juce::FileOutputStream (file);
    std::unique_ptr<juce::AudioFormatWriter> writer (
        wav.createWriterFor (stream, sampleRate, 2, 24, {}, 0));
    CHECK (writer != nullptr);
    if (writer != nullptr)
        writer->writeFromAudioSampleBuffer (stereo, 0, mono.getNumSamples());
}

// Load the 3-slice burst sample into a processor through a
// throwaway soundbank, the way the plugin itself loads it:
// applyPreset with slices in the preset. Returns the previous
// soundbank path, for the caller to restore.
juce::String setupSlicedBank (PhrazeAudioProcessor& proc,
                              const juce::AudioBuffer<float>& sample)
{
    const juce::File tempBank = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                    .getChildFile ("PhrazeTests-AutoSlice");
    tempBank.deleteRecursively();
    tempBank.createDirectory();

    auto* props = proc.getProperties();
    const juce::String previousPath = props != nullptr ? props->getValue ("soundbankPath") : juce::String();
    proc.getSoundbank().setSoundbankPath (tempBank);
    proc.getSoundbank().ensureLayout();
    writeBufferWav (tempBank.getChildFile ("samples").getChildFile ("bursts-C3.wav"), sample);

    proc.prepareToPlay (44100.0, 512);

    Phraze::Preset preset;
    preset.name = "Sliced";
    preset.mode = Phraze::Mode::Chop;
    preset.sample = "samples/bursts-C3.wav";
    preset.rootNote = 60;
    preset.trimStartSec = 0.0;
    preset.trimEndSec = 1.5;
    preset.slices = { { 0.0, 0.5 }, { 0.5, 1.0 }, { 1.0, 1.5 } };
    preset.slicesEnabled = true;
    // Voice path only (dry/reverb/delay off), like the
    // pitch-shift tests, so the measured frequency is the voice.
    preset.voiceDb = 0.0f;
    preset.dryDb = -60.0f;
    preset.reverbDb = -60.0f;
    preset.delayMix = 0.0f;
    preset.formant = 0.0f;
    proc.applyPreset (preset);
    CHECK (proc.waitForSampleLoad());
    CHECK (proc.hasSample());
    return previousPath;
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
    juce::File::getSpecialLocation (juce::File::tempDirectory)
        .getChildFile ("PhrazeTests-AutoSlice").deleteRecursively();
}

// Render the plugin with a sliced sample and check the audio
// that comes out is the slice the note maps to, not slice 0.
// Slices: 0 = 220 Hz, 1 = 330 Hz, 2 = 440 Hz, each 0.5 s, in a
// 1.5 s sample rooted at C3. The pitch shifter shifts by the
// note offset, so root+2 plays slice 2 (440 Hz) shifted +2
// semitones: ~494 Hz. Root plays slice 0 (220 Hz) unshifted.
void testRender ()
{
    auto sample = makeBursts (44100.0,
                              { { 0.00, 0.50, 220.0 }, { 0.50, 0.50, 330.0 },
                                { 1.00, 0.50, 440.0 } },
                              1.50);

    PhrazeAudioProcessor processor;
    // No note has been played: the active-note snapshot must be
    // empty. (The counts were once uninitialized memory, and a
    // fresh processor could report a phantom active note — a key
    // rendered as triggered with nothing played.)
    CHECK (processor.getActiveNotesSnapshot().empty());
    const juce::String previousPath = setupSlicedBank (processor, sample);

    auto renderNote = [&processor] (int midiNote)
    {
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, midiNote, (juce::uint8) 100), 0);
        // Render 0.4 s and measure the frequency over blocks
        // 10..25 (about 0.19 s) — a single 512-sample block is
        // too short to estimate 220 Hz reliably.
        juce::AudioBuffer<float> window (1, 16 * 512);
        window.clear();
        int windowPos = 0;
        for (int block = 0; block < 35; ++block)
        {
            juce::MidiBuffer blockMidi;
            if (block == 0)
                blockMidi = midi;
            juce::AudioBuffer<float> out (2, 512);
            out.clear();
            processor.processBlock (out, blockMidi);
            if (block >= 10 && block < 26)
            {
                for (int i = 0; i < 512; ++i)
                    window.setSample (0, windowPos + i,
                                      0.5f * (out.getSample (0, i) + out.getSample (1, i)));
                windowPos += 512;
            }
        }
        return estimateFreq (window, 44100.0);
    };

    const double rootFreq = renderNote (60);
    CHECK_NEAR (rootFreq, 220.0, 25.0);
    const double plusTwo = renderNote (62);
    // 440 Hz shifted +2 semitones = 440 * 2^(2/12) = 493.9 Hz.
    CHECK_NEAR (plusTwo, 493.9, 30.0);
    CHECK (std::abs (plusTwo - rootFreq) > 100.0);

    // Slicing off: root+2 plays the whole trim from its start,
    // i.e. slice 0's content shifted +2 semitones:
    // 220 * 2^(2/12) = 246.9 Hz.
    processor.setSlicesEnabled (false);
    const double offFreq = renderNote (62);
    CHECK_NEAR (offFreq, 246.9, 30.0);

    restoreBank (processor, previousPath);
}

// Screenshot verification: build the real editor with a sliced
// sample loaded, paint it headlessly to a PNG, and check the
// slice dividers are actually drawn on the waveform. The
// waveform sits at design (534, 184, 630, 264) at 1536x1024;
// with a 1.5 s sample the dividers at 0.5 s and 1.0 s land at
// x = 534 + 210 and 534 + 420. Near the top of the display the
// waveform itself never reaches, so a divider pixel must be
// clearly brighter (more violet) than a control column.
void testScreenshot ()
{
    auto sample = makeBursts (44100.0,
                              { { 0.00, 0.50, 220.0 }, { 0.50, 0.50, 330.0 },
                                { 1.00, 0.50, 440.0 } },
                              1.50);

    PhrazeAudioProcessor processor;
    const juce::String previousPath = setupSlicedBank (processor, sample);

    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    CHECK (editor != nullptr);
    if (editor == nullptr)
    {
        restoreBank (processor, previousPath);
        return;
    }
    editor->setSize (1536, 1024);
    // Sync the editor the way its 30 Hz timer does (no message
    // loop runs in the test, so call it directly).
    if (auto* timer = dynamic_cast<juce::Timer*> (editor.get()))
        timer->timerCallback();

    juce::Image image (juce::Image::RGB, 1536, 1024, true);
    {
        juce::Graphics g (image);
        editor->paintEntireComponent (g, true);
    }

    const auto outFile = juce::File::getSpecialLocation (juce::File::userHomeDirectory)
        .getChildFile ("workspace/phraze-slicing/ui-screenshot-slices.png");
    // FileOutputStream appends to an existing file (it seeks to
    // the end), so delete first — otherwise the file would hold
    // every run's PNG and a viewer would show the stale first one.
    outFile.deleteFile();
    juce::FileOutputStream out (outFile);
    juce::PNGImageFormat png;
    CHECK (png.writeImageToStream (image, out));

    const auto divider1 = image.getPixelAt (744, 189);
    const auto control1 = image.getPixelAt (634, 189);
    const auto divider2 = image.getPixelAt (954, 189);
    const auto control2 = image.getPixelAt (849, 189);
    CHECK (divider1.getRed() > control1.getRed() + 30);
    CHECK (divider2.getRed() > control2.getRed() + 30);
    std::printf ("slice dividers: red %d vs %d, %d vs %d\n",
                 (int) divider1.getRed(), (int) control1.getRed(),
                 (int) divider2.getRed(), (int) control2.getRed());

    // No note has been played, so no keyboard key may render in
    // the triggered colour (0xffa855f7) anywhere in the keyboard.
    // Only the upper band is scanned: the root-note marker's
    // violet edge sits near the bottom of its key and must not
    // trip this check.
    int triggeredPixels = 0;
    for (int y = 780; y < 880; y += 4)
        for (int x = 16; x < 1520; x += 2)
            if (image.getPixelAt (x, y) == juce::Colour (0xffa855f7))
                ++triggeredPixels;
    CHECK (triggeredPixels == 0);

    restoreBank (processor, previousPath);
}

//======================================================================
// Lazy auto-slicing on preset select (SPEC.md §5.1.1).
//
// Selecting a preset with no slices detects its slices on a
// background thread instead of all at once. These tests drive
// the real path: preset files in a throwaway soundbank, loaded
// through loadPresetAtIndex, with the message loop pumped so
// the AsyncUpdater completion runs.

// Find a preset entry by name, or -1.
int findPresetIndex (PhrazeAudioProcessor& proc, const juce::String& name)
{
    const auto& entries = proc.getPresets().getEntries();
    for (size_t i = 0; i < entries.size(); ++i)
        if (entries[i].name == name)
            return (int) i;
    return -1;
}

// Save a preset file into the soundbank's presets/ folder and
// return its entry index.
int savePresetFile (PhrazeAudioProcessor& proc, const juce::String& name,
                    const juce::String& sample, bool slicesEnabled,
                    const std::vector<std::pair<double, double>>& slices = {})
{
    Phraze::Preset preset;
    preset.name = name;
    preset.mode = Phraze::Mode::Chop;
    preset.sample = sample;
    preset.rootNote = 60;
    preset.trimStartSec = 0.0;
    preset.trimEndSec = 0.0; // to end of file
    preset.slicesEnabled = slicesEnabled;
    for (const auto& s : slices)
        preset.slices.push_back ({ s.first, s.second });
    preset.voiceDb = 0.0f;
    preset.dryDb = -60.0f;
    preset.reverbDb = -60.0f;
    preset.delayMix = 0.0f;
    preset.formant = 0.0f;
    const auto file = proc.getPresets().savePreset (preset, false);
    CHECK (file.existsAsFile());
    const int index = findPresetIndex (proc, name);
    CHECK (index >= 0);
    return index;
}

// Throwaway soundbank with two burst samples and four preset
// files: A and B sliceless, Off disabled, Pre already sliced.
// Returns the previous soundbank path, for restoreBank.
juce::String setupLazyBank (PhrazeAudioProcessor& proc, int& indexA, int& indexB,
                            int& indexOff, int& indexPre)
{
    const juce::File tempBank = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                    .getChildFile ("PhrazeTests-AutoSlice");
    tempBank.deleteRecursively();
    tempBank.createDirectory();

    auto* props = proc.getProperties();
    const juce::String previousPath = props != nullptr ? props->getValue ("soundbankPath") : juce::String();
    proc.getSoundbank().setSoundbankPath (tempBank);
    proc.getSoundbank().ensureLayout();

    // A: 1.5 s, bursts 220/330/440 Hz at 0.00/0.50/1.00 s.
    // B: 2.0 s, bursts 440/550/660 Hz at 0.00/0.75/1.50 s, with
    // 0.15 s silence gaps so the onsets are real — a contiguous
    // constant-amplitude tone has no energy dip for the detector
    // to find, and falls back to equal 0.5 s divisions. Different
    // boundaries from A, so a stale result is detectable.
    writeBufferWav (tempBank.getChildFile ("samples").getChildFile ("lazyA-C3.wav"),
                    makeBursts (44100.0, { { 0.00, 0.50, 220.0 }, { 0.50, 0.50, 330.0 },
                                           { 1.00, 0.50, 440.0 } }, 1.50));
    writeBufferWav (tempBank.getChildFile ("samples").getChildFile ("lazyB-C3.wav"),
                    makeBursts (44100.0, { { 0.00, 0.60, 440.0 }, { 0.75, 0.60, 550.0 },
                                           { 1.50, 0.50, 660.0 } }, 2.00));

    proc.prepareToPlay (44100.0, 512);

    savePresetFile (proc, "Lazy A", "samples/lazyA-C3.wav", true);
    savePresetFile (proc, "Lazy B", "samples/lazyB-C3.wav", true);
    savePresetFile (proc, "Lazy Off", "samples/lazyA-C3.wav", false);
    savePresetFile (proc, "Lazy Pre", "samples/lazyA-C3.wav", true,
                    { { 0.0, 0.5 }, { 0.5, 1.0 }, { 1.0, 1.5 } });
    // Re-resolve after all saves: each save rescans, which can
    // reorder the entries.
    indexA = findPresetIndex (proc, "Lazy A");
    indexB = findPresetIndex (proc, "Lazy B");
    indexOff = findPresetIndex (proc, "Lazy Off");
    indexPre = findPresetIndex (proc, "Lazy Pre");
    CHECK (indexA >= 0 && indexB >= 0 && indexOff >= 0 && indexPre >= 0);
    return previousPath;
}

// Pump the lazy-slice completion until the job finishes (or the
// timeout hits). The AsyncUpdater completion only runs when
// driven — there is no running message loop in a test — so the
// wait loop delivers it through processPendingLazySliceUpdate.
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
    // One more drain: a coalesced trigger can still be pending
    // after the flag cleared.
    proc.processPendingLazySliceUpdate();
    return true;
}

void testLazySliceOnSelect ()
{
    PhrazeAudioProcessor proc;
    int indexA = -1, indexB = -1, indexOff = -1, indexPre = -1;
    const juce::String previousPath = setupLazyBank (proc, indexA, indexB, indexOff, indexPre);
    (void) indexB; (void) indexOff; (void) indexPre;

    // Slow the worker down so the job is provably still running
    // right after selection.
    proc.setLazySliceTestDelayMs (200);
    proc.loadPresetAtIndex (indexA);
    CHECK (proc.waitForSampleLoad());
    CHECK (proc.isLazySlicing());
    CHECK (proc.getStatusMessage() == "Slicing...");
    proc.setLazySliceTestDelayMs (0);

    CHECK (waitForLazySlice (proc));
    CHECK (! proc.isLazySlicing());
    CHECK (proc.getStatusMessage() == "Ready");

    // Slices were detected on the trim and are live.
    const auto slices = proc.getActiveSlices();
    CHECK (slices.size() == 3);
    if (slices.size() == 3)
    {
        CHECK_NEAR (slices[0].first, 0.0, 0.030);
        CHECK_NEAR (slices[1].first, 0.5, 0.030);
        CHECK_NEAR (slices[2].first, 1.0, 0.030);
        CHECK_NEAR (slices[2].second, 1.5, 0.030);
    }

    // ...and saved with the preset file, so the next load has
    // them without detecting again.
    Phraze::Preset back;
    CHECK (proc.getPresets().loadPreset (indexA, back));
    CHECK (back.slices.size() == 3);
    CHECK (back.slicesEnabled);

    // The lazily detected slices actually play: root+2 is slice
    // 2 (440 Hz) shifted +2 semitones = ~494 Hz, not slice 0.
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn (1, 62, (juce::uint8) 100), 0);
    juce::AudioBuffer<float> window (1, 16 * 512);
    window.clear();
    int windowPos = 0;
    for (int block = 0; block < 35; ++block)
    {
        juce::MidiBuffer blockMidi;
        if (block == 0)
            blockMidi = midi;
        juce::AudioBuffer<float> out (2, 512);
        out.clear();
        proc.processBlock (out, blockMidi);
        if (block >= 10 && block < 26)
        {
            for (int i = 0; i < 512; ++i)
                window.setSample (0, windowPos + i,
                                  0.5f * (out.getSample (0, i) + out.getSample (1, i)));
            windowPos += 512;
        }
    }
    CHECK_NEAR (estimateFreq (window, 44100.0), 493.9, 30.0);

    restoreBank (proc, previousPath);
}

void testLazySliceStaleness ()
{
    PhrazeAudioProcessor proc;
    int indexA = -1, indexB = -1, indexOff = -1, indexPre = -1;
    const juce::String previousPath = setupLazyBank (proc, indexA, indexB, indexOff, indexPre);
    (void) indexOff; (void) indexPre;

    // Hold the worker in the first detection while a second
    // preset is selected: the first result must be discarded.
    proc.setLazySliceTestDelayMs (400);
    proc.loadPresetAtIndex (indexA);
    CHECK (proc.waitForSampleLoad());
    CHECK (proc.isLazySlicing());
    proc.loadPresetAtIndex (indexB);
    CHECK (proc.waitForSampleLoad());
    CHECK (proc.isLazySlicing());
    proc.setLazySliceTestDelayMs (0);

    CHECK (waitForLazySlice (proc));
    CHECK (! proc.isLazySlicing());

    // The live slices are B's, not A's.
    const auto slices = proc.getActiveSlices();
    CHECK (slices.size() == 3);
    if (slices.size() == 3)
    {
        CHECK_NEAR (slices[1].first, 0.75, 0.030);
        CHECK_NEAR (slices[2].first, 1.50, 0.030);
        CHECK_NEAR (slices[2].second, 2.0, 0.030);
    }

    // A's file was never written with slices; B's was.
    Phraze::Preset backA, backB;
    CHECK (proc.getPresets().loadPreset (indexA, backA));
    CHECK (backA.slices.empty());
    CHECK (proc.getPresets().loadPreset (indexB, backB));
    CHECK (backB.slices.size() == 3);

    restoreBank (proc, previousPath);
}

void testLazySliceDisabled ()
{
    PhrazeAudioProcessor proc;
    int indexA = -1, indexB = -1, indexOff = -1, indexPre = -1;
    const juce::String previousPath = setupLazyBank (proc, indexA, indexB, indexOff, indexPre);
    (void) indexA; (void) indexB; (void) indexPre;

    proc.loadPresetAtIndex (indexOff);
    CHECK (proc.waitForSampleLoad());
    CHECK (! proc.isLazySlicing());
    CHECK (proc.getStatusMessage() == "Ready");
    juce::Thread::sleep (100);
    proc.processPendingLazySliceUpdate();
    CHECK (proc.getActiveSlices().empty());

    Phraze::Preset back;
    CHECK (proc.getPresets().loadPreset (indexOff, back));
    CHECK (back.slices.empty());
    CHECK (! back.slicesEnabled);

    restoreBank (proc, previousPath);
}

void testLazySliceAlreadySliced ()
{
    PhrazeAudioProcessor proc;
    int indexA = -1, indexB = -1, indexOff = -1, indexPre = -1;
    const juce::String previousPath = setupLazyBank (proc, indexA, indexB, indexOff, indexPre);
    (void) indexA; (void) indexB; (void) indexOff;

    proc.loadPresetAtIndex (indexPre);
    CHECK (proc.waitForSampleLoad());
    CHECK (! proc.isLazySlicing());
    const auto slices = proc.getActiveSlices();
    CHECK (slices.size() == 3);
    if (slices.size() == 3)
    {
        CHECK_NEAR (slices[1].first, 0.5, 0.001);
        CHECK_NEAR (slices[2].first, 1.0, 0.001);
    }

    restoreBank (proc, previousPath);
}

// Screenshot verification of the "Slicing..." indicator: select
// a sliceless preset with the worker held, paint the real editor
// headlessly, and check the status bar shows the indicator.
// After the job finishes, the divider lines appear on the
// waveform, as in the import screenshot test.
void testLazySliceIndicator ()
{
    PhrazeAudioProcessor proc;
    int indexA = -1, indexB = -1, indexOff = -1, indexPre = -1;
    const juce::String previousPath = setupLazyBank (proc, indexA, indexB, indexOff, indexPre);
    (void) indexB; (void) indexOff; (void) indexPre;

    proc.setLazySliceTestDelayMs (2000);
    proc.loadPresetAtIndex (indexA);
    CHECK (proc.waitForSampleLoad());
    CHECK (proc.isLazySlicing());
    CHECK (proc.getStatusMessage() == "Slicing...");

    std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditor());
    CHECK (editor != nullptr);
    if (editor == nullptr)
    {
        proc.setLazySliceTestDelayMs (0);
        restoreBank (proc, previousPath);
        return;
    }
    editor->setSize (1536, 1024);
    if (auto* timer = dynamic_cast<juce::Timer*> (editor.get()))
        timer->timerCallback();

    juce::Image image (juce::Image::RGB, 1536, 1024, true);
    {
        juce::Graphics g (image);
        editor->paintEntireComponent (g, true);
    }

    const auto outFile = juce::File::getSpecialLocation (juce::File::userHomeDirectory)
        .getChildFile ("workspace/phraze-slicing/ui-screenshot-slicing-progress.png");
    outFile.deleteFile();
    juce::FileOutputStream out (outFile);
    juce::PNGImageFormat png;
    CHECK (png.writeImageToStream (image, out));

    // The status label sits at design (44, 972, 600, 44). Its
    // text ("Slicing...") starts at x ~44 and spans to ~115, so
    // scan that strip for bright label pixels. The "Ready" dot
    // alone is a few pixels at the left.
    int brightPixels = 0;
    for (int y = 982; y < 1006; ++y)
        for (int x = 50; x < 170; ++x)
            if (image.getPixelAt (x, y).getBrightness() > 0.6f)
                ++brightPixels;
    CHECK (brightPixels > 20);
    std::printf ("slicing indicator: %d bright pixels in status strip\n", brightPixels);

    // Let the job finish: status back to Ready, dividers on the
    // waveform at 0.5 s and 1.0 s (x = 744 and 954, as in the
    // import screenshot test).
    proc.setLazySliceTestDelayMs (0);
    CHECK (waitForLazySlice (proc));
    CHECK (proc.getStatusMessage() == "Ready");
    CHECK (proc.getActiveSlices().size() == 3);
    if (auto* timer = dynamic_cast<juce::Timer*> (editor.get()))
        timer->timerCallback();
    {
        juce::Graphics g (image);
        editor->paintEntireComponent (g, true);
    }
    CHECK (image.getPixelAt (744, 189).getRed() > image.getPixelAt (634, 189).getRed() + 30);
    CHECK (image.getPixelAt (954, 189).getRed() > image.getPixelAt (849, 189).getRed() + 30);

    restoreBank (proc, previousPath);
}

// Flipping slicing off mid-detection discards the result
// (the toggle path, not the lazy one, owns the slices) and the
// "Slicing..." indicator must still clear back to Ready —
// without this, the status bar would be stuck on "Slicing..."
// after a discarded current-generation result.
void testLazySliceToggleOffMidDetection ()
{
    PhrazeAudioProcessor proc;
    int indexA = -1, indexB = -1, indexOff = -1, indexPre = -1;
    const juce::String previousPath = setupLazyBank (proc, indexA, indexB, indexOff, indexPre);
    (void) indexB; (void) indexOff; (void) indexPre;

    proc.setLazySliceTestDelayMs (200);
    proc.loadPresetAtIndex (indexA);
    CHECK (proc.waitForSampleLoad());
    CHECK (proc.isLazySlicing());
    CHECK (proc.getStatusMessage() == "Slicing...");

    // Slicing off while the detection is still running.
    proc.setSlicesEnabled (false);
    proc.setLazySliceTestDelayMs (0);

    CHECK (waitForLazySlice (proc));
    CHECK (! proc.isLazySlicing());
    CHECK (proc.getStatusMessage() == "Ready");
    CHECK (proc.getActiveSlices().empty());
    CHECK (! proc.getSlicesEnabled());

    // Nothing was saved with slices: the file still has none
    // (the toggle-off itself is only persisted when the editor
    // saves the preset, as its toggle handler does).
    Phraze::Preset back;
    CHECK (proc.getPresets().loadPreset (indexA, back));
    CHECK (back.slices.empty());

    restoreBank (proc, previousPath);
}

} // namespace

void runAutoSliceTests()
{
    std::printf ("--- auto-slice tests ---\n");
    testDetection();
    testFallback();
    testMapping();
    testPresetJson();
    testRender();
    testScreenshot();
    testLazySliceOnSelect();
    testLazySliceStaleness();
    testLazySliceDisabled();
    testLazySliceAlreadySliced();
    testLazySliceIndicator();
    testLazySliceToggleOffMidDetection();
    std::printf ("--- auto-slice tests done ---\n");
}
