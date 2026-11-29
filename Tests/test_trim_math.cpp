// Trim math tests (SampleImporter): root-note parsing, trim
// clamping, the first-above-threshold scan, and region extraction
// with fades.
#include "test_harness.h"
#include "SampleImporter.h"

void runTrimMathTests()
{
    // Root note from filename: last note token wins.
    // Octave numbers follow the spec: C3 = MIDI 60.
    CHECK (SampleImporter::parseRootNoteFromFilename ("Ah-C3.wav") == 60);
    // The parsed root names back as C3 through the same naming
    // path the keyboard and piano roll use, so a file's root and
    // the key that plays it at root pitch agree.
    CHECK (ScaleLock::noteName (SampleImporter::parseRootNoteFromFilename ("Ah-C3.wav")) == "C3");
    CHECK (SampleImporter::parseRootNoteFromFilename ("Vocal_Fs2.wav") == 54);
    CHECK (SampleImporter::parseRootNoteFromFilename ("Chop_A#4.wav") == 82);
    CHECK (SampleImporter::parseRootNoteFromFilename ("Bb2.wav") == 58);
    CHECK (SampleImporter::parseRootNoteFromFilename ("no-note.wav") == -1);
    CHECK (SampleImporter::parseRootNoteFromFilename ("C-1.wav") == 12);
    // The note letter must follow a delimiter: a letter+digit
    // buried inside a word is not a token, or detection would
    // never run for files like these.
    CHECK (SampleImporter::parseRootNoteFromFilename ("Tone220.wav") == -1);
    CHECK (SampleImporter::parseRootNoteFromFilename ("Take1.wav") == -1);
    CHECK (SampleImporter::parseRootNoteFromFilename ("VocalC3.wav") == -1);
    CHECK (SampleImporter::parseRootNoteFromFilename ("Ah-C3x.wav") == -1);

    // Clamp: over-wide selections shrink from the end.
    {
        double s = 0.0, e = 5.0;
        SampleImporter::clampSelection (10.0, Phraze::Mode::Chop, s, e);
        CHECK_NEAR (s, 0.0, 1e-9); CHECK_NEAR (e, 2.0, 1e-9);
    }
    {
        double s = 0.0, e = 6.0;
        SampleImporter::clampSelection (10.0, Phraze::Mode::Chord, s, e);
        CHECK_NEAR (s, 0.0, 1e-9); CHECK_NEAR (e, 4.0, 1e-9);
    }
    {
        double s = 0.0, e = 12.0;
        SampleImporter::clampSelection (10.0, Phraze::Mode::Note, s, e);
        CHECK_NEAR (s, 0.0, 1e-9); CHECK_NEAR (e, 10.0, 1e-9);
    }
    // Already inside the limits: unchanged.
    {
        double s = 8.0, e = 10.0;
        SampleImporter::clampSelection (10.0, Phraze::Mode::Chop, s, e);
        CHECK_NEAR (s, 8.0, 1e-9); CHECK_NEAR (e, 10.0, 1e-9);
    }
    // Below the 0.1 s minimum: stretched, and pulled back from the
    // end of the file when there is no room.
    {
        double s = 0.0, e = 0.05;
        SampleImporter::clampSelection (10.0, Phraze::Mode::Chop, s, e);
        CHECK_NEAR (s, 0.0, 1e-9); CHECK_NEAR (e, 0.1, 1e-9);
    }
    {
        double s = 9.95, e = 10.0;
        SampleImporter::clampSelection (10.0, Phraze::Mode::Chop, s, e);
        CHECK_NEAR (s, 9.9, 1e-9); CHECK_NEAR (e, 10.0, 1e-9);
    }

    // Default selection: the first 2 s, clamped to the mode.
    {
        double s = -1.0, e = -1.0;
        SampleImporter::defaultSelection (10.0, Phraze::Mode::Chop, s, e);
        CHECK_NEAR (s, 0.0, 1e-9); CHECK_NEAR (e, 2.0, 1e-9);
    }

    // First sample above -40 dBFS.
    {
        juce::AudioBuffer<float> buf (1, 44100);
        buf.clear();
        buf.setSample (0, 22050, 0.5f); // 0.5 s in
        CHECK_NEAR (SampleImporter::findFirstAboveThreshold (buf, 44100.0), 0.5, 1e-6);
        juce::AudioBuffer<float> silent (1, 44100);
        silent.clear();
        CHECK_NEAR (SampleImporter::findFirstAboveThreshold (silent, 44100.0), 0.0, 1e-9);
    }

    // Region extraction: length, content, and 5 ms fades.
    {
        const double rate = 44100.0;
        juce::AudioBuffer<float> buf (2, (int) rate);
        for (int i = 0; i < buf.getNumSamples(); ++i)
        {
            buf.setSample (0, i, 0.5f);
            buf.setSample (1, i, 0.25f);
        }
        auto region = SampleImporter::extractRegion (buf, rate, 0.25, 0.75);
        CHECK (region.getNumSamples() == 22050);
        CHECK (region.getNumChannels() == 2);
        // First sample is faded to (near) zero; the middle is full.
        CHECK_NEAR (region.getSample (0, 0), 0.0, 1e-6);
        CHECK_NEAR (region.getSample (0, 11025), 0.5, 1e-6);
        CHECK_NEAR (region.getSample (1, 11025), 0.25, 1e-6);
        CHECK_NEAR (region.getSample (0, region.getNumSamples() - 1), 0.0, 1e-3);
    }

    // Supported extensions.
    CHECK (SampleImporter::isSupportedAudioFile (juce::File ("/tmp/x.wav")));
    CHECK (SampleImporter::isSupportedAudioFile (juce::File ("/tmp/x.WAV")));
    CHECK (SampleImporter::isSupportedAudioFile (juce::File ("/tmp/x.aif")));
    CHECK (SampleImporter::isSupportedAudioFile (juce::File ("/tmp/x.flac")));
    CHECK (SampleImporter::isSupportedAudioFile (juce::File ("/tmp/x.mp3")));
    CHECK (SampleImporter::isSupportedAudioFile (juce::File ("/tmp/x.MP3")));
    CHECK (! SampleImporter::isSupportedAudioFile (juce::File ("/tmp/x.txt")));

    // The MP3 decoder must actually be registered by
    // registerBasicFormats (JUCE_USE_MP3AUDIOFORMAT defaults to 1),
    // otherwise the extension gate above would accept files nothing
    // can decode.
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        CHECK (formats.findFormatForFileExtension ("mp3") != nullptr);
        CHECK (formats.findFormatForFileExtension ("wav") != nullptr);
    }
}
