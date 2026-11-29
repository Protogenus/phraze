// test_pitch_detector.cpp
//
// HPS pitch detection: synthetic signals at known pitches,
// unpitched material, and the import precedence (filename
// token > detected pitch > C3 fallback).
//
// Every test here is a real assertion on real code: the
// detector runs on synthetic audio with known fundamentals,
// and the import tests load real WAV files through
// SampleImporter::loadFile.

#include "PhrazeKeyboard.h"
#include "PitchDetector.h"
#include "PluginProcessor.h"
#include "Preset.h"
#include "SampleImporter.h"
#include "test_harness.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

namespace
{
    constexpr double kSampleRate = 44100.0;

    // Pure sine at f0, 2 s.
    juce::AudioBuffer<float> makeSine (double freq, double lengthSec = 2.0,
                                       double amplitude = 0.5)
    {
        const int n = (int) (lengthSec * kSampleRate);
        juce::AudioBuffer<float> buffer (2, n);
        for (int i = 0; i < n; ++i)
        {
            const float v = (float) (amplitude * std::sin (2.0 * juce::MathConstants<double>::pi
                                                           * freq * (double) i / kSampleRate));
            buffer.setSample (0, i, v);
            buffer.setSample (1, i, v);
        }
        return buffer;
    }

    // Synthetic "ah" vowel: f0 with 12 harmonics, 1/h rolloff,
    // amplitudes shaped by formants near 730 / 1090 / 2440 Hz.
    // Same recipe as the detune diagnostic (test_detune_diag.cpp).
    juce::AudioBuffer<float> makeVowel (double f0, double lengthSec = 2.0)
    {
        const int n = (int) (lengthSec * kSampleRate);
        juce::AudioBuffer<float> buffer (2, n);
        const double formants[3] = { 730.0, 1090.0, 2440.0 };
        for (int i = 0; i < n; ++i)
        {
            const double t = (double) i / kSampleRate;
            const double env = juce::jmin (1.0, (double) i / (0.08 * kSampleRate));
            double s = 0.0;
            for (int h = 1; h <= 12; ++h)
            {
                const double f = f0 * h;
                double a = 1.0 / (double) h;
                for (double ff : formants)
                    a *= 1.0 + 2.0 * std::exp (-std::pow ((f - ff) / 220.0, 2.0));
                s += a * std::sin (2.0 * juce::MathConstants<double>::pi * f * t);
            }
            const float v = (float) (0.25 * env * s);
            buffer.setSample (0, i, v);
            buffer.setSample (1, i, v);
        }
        return buffer;
    }

    // Two tones: the louder one at f0, the quieter a fifth above.
    juce::AudioBuffer<float> makeChord (double f0, double lengthSec = 2.0)
    {
        const int n = (int) (lengthSec * kSampleRate);
        juce::AudioBuffer<float> buffer (2, n);
        for (int i = 0; i < n; ++i)
        {
            const double t = (double) i / kSampleRate;
            const float v = (float) (0.4 * std::sin (2.0 * juce::MathConstants<double>::pi * f0 * t)
                                   + 0.25 * std::sin (2.0 * juce::MathConstants<double>::pi
                                                      * f0 * 1.5 * t));
            buffer.setSample (0, i, v);
            buffer.setSample (1, i, v);
        }
        return buffer;
    }

    int midiForFreq (double freq)
    {
        return (int) std::lround (69.0 + 12.0 * std::log2 (freq / 440.0));
    }

    void testSines()
    {
        // MIDI 36..83 (65.4 Hz..987.8 Hz): the detector's range.
        static const int notes[] = { 36, 41, 48, 53, 57, 60, 65, 69, 72, 77, 83 };
        for (int midi : notes)
        {
            const double freq = 440.0 * std::pow (2.0, (midi - 69) / 12.0);
            const auto buffer = makeSine (freq);
            const auto result = Phraze::PitchDetector::detectRootNote (buffer, kSampleRate);
            CHECK (result.found);
            if (result.found)
            {
                CHECK (result.midiNote == midi);
                CHECK_NEAR (result.frequencyHz, freq, freq * 0.01);
            }
            std::printf ("pitch detector: sine MIDI %d (%.1f Hz) -> %s%d (%.1f Hz)\n",
                         midi, freq, result.found ? "" : "no detection, ",
                         result.midiNote, result.frequencyHz);
        }
    }

    void testVowels()
    {
        static const int notes[] = { 36, 41, 48, 53, 57, 60, 65, 69, 72, 77, 83 };
        for (int midi : notes)
        {
            const double freq = 440.0 * std::pow (2.0, (midi - 69) / 12.0);
            const auto buffer = makeVowel (freq);
            const auto result = Phraze::PitchDetector::detectRootNote (buffer, kSampleRate);
            CHECK (result.found);
            if (result.found)
                CHECK (result.midiNote == midi);
            std::printf ("pitch detector: vowel MIDI %d (%.1f Hz) -> %s%d (%.1f Hz)\n",
                         midi, freq, result.found ? "" : "no detection, ",
                         result.midiNote, result.frequencyHz);
        }
    }

    void testChord()
    {
        // The louder component wins: a fifth above is quieter.
        for (double f0 : { 110.0, 220.0, 330.0 })
        {
            const auto buffer = makeChord (f0);
            const auto result = Phraze::PitchDetector::detectRootNote (buffer, kSampleRate);
            CHECK (result.found);
            if (result.found)
                CHECK (result.midiNote == midiForFreq (f0));
        }
    }

    void testUnpitched()
    {
        // Silence: no detection.
        {
            juce::AudioBuffer<float> silence (2, (int) (2.0 * kSampleRate));
            silence.clear();
            const auto result = Phraze::PitchDetector::detectRootNote (silence, kSampleRate);
            CHECK (! result.found);
        }
        // White noise: no detection (level gate).
        {
            std::mt19937 rng (12345);
            std::normal_distribution<float> dist (0.0f, 0.3f);
            juce::AudioBuffer<float> noise (2, (int) (2.0 * kSampleRate));
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < noise.getNumSamples(); ++i)
                    noise.setSample (ch, i, dist (rng));
            const auto result = Phraze::PitchDetector::detectRootNote (noise, kSampleRate);
            CHECK (! result.found);
        }
        // Pink-ish noise (1/f spectrum): no detection (prominence gate).
        {
            std::mt19937 rng (7);
            std::normal_distribution<float> dist (0.0f, 1.0f);
            const int n = (int) (2.0 * kSampleRate);
            std::vector<float> white ((size_t) n);
            for (auto& v : white) v = dist (rng);
            // Crude 1/f shaping: cumulative sum then detrend by
            // differencing is not pink; instead low-pass the white
            // noise hard, which concentrates energy at low
            // frequencies the same way room tone does.
            std::vector<float> pink ((size_t) n, 0.0f);
            float y = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                y = 0.98f * y + 0.02f * white[(size_t) i];
                pink[(size_t) i] = y;
            }
            float peak = 0.0f;
            for (float v : pink) peak = juce::jmax (peak, std::abs (v));
            juce::AudioBuffer<float> buffer (2, n);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < n; ++i)
                    buffer.setSample (ch, i, 0.3f * pink[(size_t) i] / peak);
            const auto result = Phraze::PitchDetector::detectRootNote (buffer, kSampleRate);
            CHECK (! result.found);
        }
        // A buffer shorter than the FFT: no detection.
        {
            const auto buffer = makeSine (220.0, 0.1);
            const auto result = Phraze::PitchDetector::detectRootNote (buffer, kSampleRate);
            CHECK (! result.found);
        }
    }

    void testSpeed()
    {
        // A 60 s file (the import cap) must detect well under a
        // second: import is a user action, but it must not hang.
        const auto buffer = makeVowel (220.0, 60.0);
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        const auto result = Phraze::PitchDetector::detectRootNote (buffer, kSampleRate);
        const double elapsed = juce::Time::getMillisecondCounterHiRes() - t0;
        CHECK (result.found);
        if (result.found)
            CHECK (result.midiNote == 57);
        CHECK (elapsed < 1000.0);
        std::printf ("pitch detector: 60 s file detected in %.0f ms\n", elapsed);
    }

    void writeWav (const juce::File& file, const juce::AudioBuffer<float>& buffer)
    {
        if (file.existsAsFile())
            file.deleteFile();
        juce::WavAudioFormat wav;
        auto* stream = new juce::FileOutputStream (file);
        std::unique_ptr<juce::AudioFormatWriter> writer (
            wav.createWriterFor (stream, kSampleRate, 2, 16, {}, 0));
        CHECK (writer != nullptr);
        if (writer != nullptr)
            writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples());
    }

    void testImportPrecedence()
    {
        const juce::File dir = juce::File::getSpecialLocation (
            juce::File::SpecialLocationType::tempDirectory)
            .getChildFile ("PhrazePitchDetectorTests");
        dir.createDirectory();

        // (b) No note token: a 220 Hz sine is detected as A2 (57).
        {
            const juce::File file = dir.getChildFile ("Ah-vocal.wav");
            writeWav (file, makeSine (220.0));
            const auto loaded = SampleImporter::loadFile (file);
            CHECK (loaded.ok);
            CHECK (loaded.rootNote == 57);
            CHECK (! loaded.rootNoteFromFilename);
            CHECK (loaded.rootNoteFromDetection);
        }
        // (a) A note token wins over the audio: 220 Hz audio in a
        // file named C4 still roots at C4 (72).
        {
            const juce::File file = dir.getChildFile ("Ah-C4.wav");
            writeWav (file, makeSine (220.0));
            const auto loaded = SampleImporter::loadFile (file);
            CHECK (loaded.ok);
            CHECK (loaded.rootNote == 72);
            CHECK (loaded.rootNoteFromFilename);
            CHECK (! loaded.rootNoteFromDetection);
        }
        // (c) Silence: no detection, falls back to C3 (60).
        {
            juce::AudioBuffer<float> silence (2, (int) (2.0 * kSampleRate));
            silence.clear();
            const juce::File file = dir.getChildFile ("Silence.wav");
            writeWav (file, silence);
            const auto loaded = SampleImporter::loadFile (file);
            CHECK (loaded.ok);
            CHECK (loaded.rootNote == 60);
            CHECK (! loaded.rootNoteFromFilename);
            CHECK (! loaded.rootNoteFromDetection);
        }
    }

    // Screenshot: import a 220 Hz tone with no note token, load
    // it as a preset, render the real editor headlessly, and
    // prove the root-note diamond sits on the A key (MIDI 57) —
    // not on C3 (60), where the old default would have put it.
    // The diamond is pure white (0xffffffff); white keys are
    // pale lavender, so a brightness > 0.95 isolates it.
    void testDetectedRootMarkerScreenshot()
    {
        const juce::File bank = juce::File::getSpecialLocation (
            juce::File::SpecialLocationType::tempDirectory)
            .getChildFile ("PhrazeTests-RootMarker");
        bank.deleteRecursively();
        bank.createDirectory();

        PhrazeAudioProcessor proc;
        auto* props = proc.getProperties();
        const juce::String previousPath = props != nullptr
            ? props->getValue ("soundbankPath") : juce::String();
        proc.getSoundbank().setSoundbankPath (bank);
        proc.getSoundbank().ensureLayout();

        // Import path: no note token in the name, so the root
        // comes from detection.
        const juce::File sampleFile = bank.getChildFile ("samples")
                                           .getChildFile ("Tone220.wav");
        writeWav (sampleFile, makeSine (220.0));
        const auto loaded = SampleImporter::loadFile (sampleFile);
        CHECK (loaded.ok);
        CHECK (loaded.rootNote == 57);
        CHECK (loaded.rootNoteFromDetection);

        Phraze::Preset preset = Phraze::Preset::forNewSample (
            "Tone 220", "samples/Tone220.wav", loaded.rootNote,
            Phraze::Mode::Note, 0.0, 0.0);
        preset.slicesEnabled = false; // keep lazy slicing out of this test
        const auto saved = proc.getPresets().savePreset (preset, false);
        CHECK (saved.existsAsFile());
        proc.getPresets().rescan();
        int index = -1;
        const auto& entries = proc.getPresets().getEntries();
        for (size_t i = 0; i < entries.size(); ++i)
            if (entries[i].name == "Tone 220")
                index = (int) i;
        CHECK (index >= 0);

        proc.prepareToPlay (44100.0, 512);
        proc.loadPresetAtIndex (index);
        CHECK (proc.getRootNote() == 57);

        std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditor());
        CHECK (editor != nullptr);
        if (editor == nullptr)
        {
            if (props != nullptr) props->setValue ("soundbankPath", previousPath);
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
            .getChildFile ("workspace/phraze-rootnote/ui-screenshot-root-detected.png");
        outFile.deleteFile();
        juce::FileOutputStream out (outFile);
        juce::PNGImageFormat png;
        CHECK (png.writeImageToStream (image, out));

        // Keyboard bounds in the editor (PluginEditor.cpp):
        // design (16, 776, 1504, 184). The diamond centre is at
        // the key's centre-x and keyBottom - min(h*0.18, 22).
        PhrazeKeyboard keyboard;
        keyboard.setSize (1504, 184);
        keyboard.setRootNote (57);
        const int centreX = 16 + (int) std::lround (keyboard.keyBoundsForNote (57).getCentreX());
        const int centreY = 776 + 184 - 22;

        auto hasWhitePixel = [&] (int cx, int cy)
        {
            for (int y = cy - 2; y <= cy + 2; ++y)
                for (int x = cx - 2; x <= cx + 2; ++x)
                    if (image.getPixelAt (x, y).getBrightness() > 0.95f)
                        return true;
            return false;
        };
        CHECK (hasWhitePixel (centreX, centreY));
        // Neighbouring white keys (G, MIDI 55, and B, MIDI 59)
        // must NOT carry the marker.
        const int leftX = 16 + (int) std::lround (keyboard.keyBoundsForNote (55).getCentreX());
        const int rightX = 16 + (int) std::lround (keyboard.keyBoundsForNote (59).getCentreX());
        CHECK (! hasWhitePixel (leftX, centreY));
        CHECK (! hasWhitePixel (rightX, centreY));
        std::printf ("root marker: diamond at x=%d y=%d (MIDI 57), neighbours clear\n",
                     centreX, centreY);

        if (props != nullptr)
            props->setValue ("soundbankPath", previousPath);
    }
}

void runPitchDetectorTests()
{
    testSines();
    testVowels();
    testChord();
    testUnpitched();
    testSpeed();
    testImportPrecedence();
    testDetectedRootMarkerScreenshot();
}
