// Melody mode tests: pattern loading from a .mid file,
// transposition (the pattern root maps to the pressed key),
// the sequencer firing notes at the right times, the .mid
// round-trip used by the piano roll's Save, and a processor
// level render (Melody on plays the pattern through the vocal
// engine; the pattern ends and the output goes silent; and
// releasing the trigger key stops the melody early —
// hold-to-play).
#include "test_harness.h"
#include "MelodyPattern.h"
#include "MelodyLibrary.h"
#include "PluginProcessor.h"

namespace
{
    // Build a small .mid file: C4 (60) at beat 0 for 0.5 beats,
    // E4 (64) at beat 0.5 for 0.5 beats, G4 (67) at beat 1 for
    // 1 beat. Tempo 120 BPM, 480 ticks per quarter note.
    juce::File writeTestMidi (const juce::File& folder)
    {
        juce::MidiFile midi;
        midi.setTicksPerQuarterNote (480);
        juce::MidiMessageSequence track;
        track.addEvent (juce::MidiMessage::tempoMetaEvent (500000), 0.0); // 120 BPM
        track.addEvent (juce::MidiMessage::noteOn  (1, 60, 0.8f), 0.0);
        track.addEvent (juce::MidiMessage::noteOff (1, 60), 240.0);
        track.addEvent (juce::MidiMessage::noteOn  (1, 64, 0.8f), 240.0);
        track.addEvent (juce::MidiMessage::noteOff (1, 64), 480.0);
        track.addEvent (juce::MidiMessage::noteOn  (1, 67, 0.8f), 480.0);
        track.addEvent (juce::MidiMessage::noteOff (1, 67), 960.0);
        track.updateMatchedPairs();
        midi.addTrack (track);

        const juce::File file = folder.getChildFile ("test-pattern.mid");
        auto* stream = new juce::FileOutputStream (file);
        CHECK (stream->openedOk());
        midi.writeTo (*stream);
        delete stream;
        return file;
    }

    double rmsOf (const juce::AudioBuffer<float>& buffer)
    {
        double sum = 0.0;
        int count = 0;
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            for (int i = 0; i < buffer.getNumSamples(); ++i)
            {
                const double s = buffer.getSample (ch, i);
                sum += s * s;
                ++count;
            }
        return std::sqrt (sum / juce::jmax (1, count));
    }

    double processOneBlock (PhrazeAudioProcessor& proc, const juce::MidiBuffer& midi)
    {
        juce::AudioBuffer<float> buffer (2, 512);
        buffer.clear();
        juce::MidiBuffer messages = midi;
        proc.processBlock (buffer, messages);
        return rmsOf (buffer);
    }

    juce::MidiBuffer noteOn (int note, int sampleOffset = 0)
    {
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, note, 0.9f), sampleOffset);
        return midi;
    }

    // The processor's setParameterValue is private; set the
    // "melodyOn" bool parameter through the public APVTS, the
    // way the render tests set the scale/mode parameters.
    void setMelodyOn (PhrazeAudioProcessor& proc, bool on)
    {
        if (auto* param = proc.apvts.getParameter ("melodyOn"))
            param->setValueNotifyingHost (on ? 1.0f : 0.0f);
    }

    void writeSineWav (const juce::File& file, double sampleRate = 44100.0)
    {
        const int numSamples = (int) sampleRate;
        juce::AudioBuffer<float> sine (2, numSamples);
        for (int i = 0; i < numSamples; ++i)
        {
            const float s = 0.5f * std::sin (2.0f * juce::MathConstants<float>::pi
                                             * 440.0f * (float) i / (float) sampleRate);
            sine.setSample (0, i, s);
            sine.setSample (1, i, s);
        }
        juce::WavAudioFormat wav;
        auto* stream = new juce::FileOutputStream (file);
        std::unique_ptr<juce::AudioFormatWriter> writer (
            wav.createWriterFor (stream, sampleRate, 2, 24, {}, 0));
        CHECK (writer != nullptr);
        if (writer != nullptr)
            writer->writeFromAudioSampleBuffer (sine, 0, numSamples);
    }
}

void runMelodyTests()
{
    const juce::File tempDir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                   .getChildFile ("PhrazeTests-Melody");
    tempDir.deleteRecursively();
    tempDir.createDirectory();

    //---- 1. Pattern loading: a .mid file loads to the expected
    //     note sequence.
    const juce::File midiFile = writeTestMidi (tempDir);
    juce::MemoryBlock midiData;
    CHECK (midiFile.loadFileAsData (midiData));
    Melody::Pattern pattern;
    CHECK (Melody::Pattern::loadFromMidi (midiData.getData(), midiData.getSize(), pattern, 120.0));
    CHECK (pattern.isValid());
    CHECK (pattern.notes.size() == 3);
    CHECK_NEAR (pattern.bpm, 120.0, 0.01);
    CHECK_NEAR (pattern.lengthBeats(), 2.0, 0.001);
    CHECK (pattern.rootNote == 60); // first note chronologically
    if (pattern.notes.size() == 3)
    {
        CHECK (pattern.notes[0].note == 60);
        CHECK_NEAR (pattern.notes[0].startBeats, 0.0, 0.001);
        CHECK_NEAR (pattern.notes[0].durationBeats, 0.5, 0.001);
        CHECK (pattern.notes[1].note == 64);
        CHECK_NEAR (pattern.notes[1].startBeats, 0.5, 0.001);
        CHECK_NEAR (pattern.notes[1].durationBeats, 0.5, 0.001);
        CHECK (pattern.notes[2].note == 67);
        CHECK_NEAR (pattern.notes[2].startBeats, 1.0, 0.001);
        CHECK_NEAR (pattern.notes[2].durationBeats, 1.0, 0.001);
    }
    CHECK (! Melody::Pattern::loadFromMidi (nullptr, 0, pattern, 120.0));

    //---- 2. Transposition + sequencer timing: starting the
    //     pattern at key 72 (C5) plays the root at 72, and every
    //     note fires at its time. 120 BPM, 44100 Hz: 1 beat =
    //     22050 samples.
    auto sharedPattern = std::make_shared<const Melody::Pattern> (pattern);
    Melody::Sequencer seq;
    seq.start (sharedPattern, 72); // root 60 -> +12 semitones
    CHECK (seq.isActive());

    struct Fired { int note; int sample; bool isOn; };
    std::vector<Fired> fired;
    int absoluteSample = 0;
    for (int block = 0; block < 100 && seq.isActive(); ++block)
    {
        const auto events = seq.processBlock (512, 44100.0, 120.0);
        for (const auto& e : events)
            fired.push_back ({ e.note, absoluteSample + e.sampleOffset, e.isOn });
        absoluteSample += 512;
    }
    CHECK (! seq.isActive()); // the pattern ended (2 beats)
    CHECK (fired.size() == 6);
    if (fired.size() == 6)
    {
        // Note-offs sort before note-ons at the same time.
        CHECK (fired[0].note == 72 && fired[0].isOn && fired[0].sample == 0);
        CHECK (fired[1].note == 72 && ! fired[1].isOn && std::abs (fired[1].sample - 11025) <= 2);
        CHECK (fired[2].note == 76 && fired[2].isOn && std::abs (fired[2].sample - 11025) <= 2);
        CHECK (fired[3].note == 76 && ! fired[3].isOn && std::abs (fired[3].sample - 22050) <= 2);
        CHECK (fired[4].note == 79 && fired[4].isOn && std::abs (fired[4].sample - 22050) <= 2);
        CHECK (fired[5].note == 79 && ! fired[5].isOn && std::abs (fired[5].sample - 44100) <= 2);
    }

    // Transposition down: starting at key 48 (C3) plays the
    // root at 48.
    Melody::Sequencer seqDown;
    seqDown.start (sharedPattern, 48);
    const auto firstEvents = seqDown.processBlock (512, 44100.0, 120.0);
    CHECK (firstEvents.size() == 1);
    if (! firstEvents.empty())
        CHECK (firstEvents[0].note == 48 && firstEvents[0].isOn);

    //---- 3. .mid round-trip (the piano roll's Save path):
    //     a pattern written to MIDI loads back identically.
    Melody::Pattern built;
    built.name = "RoundTrip";
    built.category = "User";
    built.bpm = 100.0;
    built.rootNote = 62;
    built.notes = { { 62, 0.0, 0.25, 0.8f }, { 65, 0.25, 0.25, 0.8f }, { 69, 1.0, 0.5, 0.8f } };
    const juce::File roundTripFile = tempDir.getChildFile ("roundtrip.mid");
    CHECK (built.writeToMidiFile (roundTripFile));
    juce::MemoryBlock roundTripData;
    CHECK (roundTripFile.loadFileAsData (roundTripData));
    Melody::Pattern reloaded;
    CHECK (Melody::Pattern::loadFromMidi (roundTripData.getData(), roundTripData.getSize(), reloaded, 120.0));
    CHECK (reloaded.notes.size() == 3);
    CHECK_NEAR (reloaded.bpm, 100.0, 0.01);
    CHECK (reloaded.rootNote == 62);
    if (reloaded.notes.size() == 3)
    {
        CHECK (reloaded.notes[0].note == 62);
        CHECK_NEAR (reloaded.notes[0].startBeats, 0.0, 0.01);
        CHECK_NEAR (reloaded.notes[0].durationBeats, 0.25, 0.01);
        CHECK (reloaded.notes[1].note == 65);
        CHECK_NEAR (reloaded.notes[1].startBeats, 0.25, 0.01);
        CHECK (reloaded.notes[2].note == 69);
        CHECK_NEAR (reloaded.notes[2].startBeats, 1.0, 0.01);
        CHECK_NEAR (reloaded.notes[2].durationBeats, 0.5, 0.01);
    }

    //---- 4. Processor level: Melody on plays the pattern
    //     through the vocal engine, and the pattern ends.
    const juce::File tempBank = tempDir.getChildFile ("Soundbank");
    tempBank.createDirectory();
    PhrazeAudioProcessor proc;
    auto* props = proc.getProperties();
    const juce::String previousPath = props != nullptr ? props->getValue ("soundbankPath") : juce::String();
    proc.getSoundbank().setSoundbankPath (tempBank);
    proc.getSoundbank().ensureLayout();
    writeSineWav (tempBank.getChildFile ("samples").getChildFile ("test-C3.wav"));

    // Put the test pattern in the soundbank's Melodies/User/
    // folder, the same place the piano roll saves to.
    const juce::File userFolder = proc.getMelodyLibrary().getUserFolder();
    userFolder.createDirectory();
    midiFile.copyFileTo (userFolder.getChildFile ("test-pattern.mid"));
    bool foundUserPattern = false;
    for (const auto& e : proc.getMelodyLibrary().getAllEntries())
        if (e.file == "User/test-pattern.mid")
            foundUserPattern = true;
    CHECK (foundUserPattern);

    proc.prepareToPlay (44100.0, 512);

    Phraze::Preset preset;
    preset.name = "MelodyTest";
    preset.mode = Phraze::Mode::Chop;
    preset.sample = "samples/test-C3.wav";
    preset.rootNote = 60;
    preset.voiceDb = 0.0f;
    preset.dryDb = -60.0f;
    preset.reverbDb = -60.0f;
    preset.delayMix = 0.0f;
    preset.formant = 0.0f;
    proc.applyPreset (preset);
    CHECK (proc.hasSample());

    // Melody on, pattern selected, trigger a key: the pattern's
    // first note sounds in the first block.
    proc.setMelodyPattern ("User/test-pattern.mid");
    CHECK (proc.getMelodyPatternFile() == "User/test-pattern.mid");
    setMelodyOn (proc, true);
    CHECK (proc.isMelodyEnabled());
    CHECK (processOneBlock (proc, noteOn (72)) > 0.01);

    // The pattern runs to its end (2 beats = 44100 samples =
    // 87 blocks of 512) and then the output goes silent.
    double tailRms = 0.0;
    for (int i = 0; i < 120; ++i)
        tailRms = processOneBlock (proc, {});
    CHECK (tailRms < 1e-4);

    // Hold-to-play: releasing the trigger key stops the melody
    // early, before the pattern would naturally end (2 beats).
    // Trigger again, let it sound for a few blocks, then release.
    CHECK (processOneBlock (proc, noteOn (72)) > 0.01);
    for (int i = 0; i < 5; ++i)
        CHECK (processOneBlock (proc, {}) > 0.001); // still playing
    {
        juce::MidiBuffer off;
        off.addEvent (juce::MidiMessage::noteOff (1, 72), 0);
        processOneBlock (proc, off);
    }
    double stoppedRms = 0.0;
    for (int i = 0; i < 10; ++i)
        stoppedRms = processOneBlock (proc, {});
    CHECK (stoppedRms < 1e-4); // silent well before the pattern would end

    // Melody off: the same key plays a single note again, and
    // Melody on with no pattern also falls back to a single
    // note (no crash, real audio).
    setMelodyOn (proc, false);
    CHECK (! proc.isMelodyEnabled());
    CHECK (processOneBlock (proc, noteOn (72)) > 0.01);
    for (int i = 0; i < 30; ++i)
        processOneBlock (proc, {});
    proc.setMelodyPattern ("");
    setMelodyOn (proc, true);
    CHECK (processOneBlock (proc, noteOn (72)) > 0.01);
    for (int i = 0; i < 30; ++i)
        processOneBlock (proc, {});

    // Preset round-trip: the melody state is saved in the preset
    // and restored by applyPreset.
    Phraze::Preset saved = proc.getCurrentPreset();
    CHECK (saved.melodyOn == true);
    CHECK (saved.melodyPattern == "");
    proc.setMelodyPattern ("User/test-pattern.mid");
    saved = proc.getCurrentPreset();
    CHECK (saved.melodyPattern == "User/test-pattern.mid");
    const juce::var json = saved.toVar();
    Phraze::Preset parsed;
    CHECK (Phraze::Preset::fromVar (json, parsed));
    CHECK (parsed.melodyOn == true);
    CHECK (parsed.melodyPattern == "User/test-pattern.mid");

    if (props != nullptr)
        props->setValue ("soundbankPath", previousPath);
    tempDir.deleteRecursively();

    std::printf ("melody: pattern loaded (%d notes, root %d, %.1f BPM), "
                 "sequencer fired %d events transposed to the trigger key, "
                 "processor render played the pattern and went silent\n",
                 (int) pattern.notes.size(), pattern.rootNote, pattern.bpm,
                 (int) fired.size());
}
