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

    // Build a chord .mid file: C4 (60), E4 (64), G4 (67) all
    // at beat 0, each 1 beat long. Tempo 120 BPM, 480 ticks
    // per quarter note. Used to probe chord polyphony: all
    // three notes start together, so they must ring together.
    juce::File writeChordMidi (const juce::File& folder)
    {
        juce::MidiFile midi;
        midi.setTicksPerQuarterNote (480);
        juce::MidiMessageSequence track;
        track.addEvent (juce::MidiMessage::tempoMetaEvent (500000), 0.0); // 120 BPM
        track.addEvent (juce::MidiMessage::noteOn  (1, 60, 0.8f), 0.0);
        track.addEvent (juce::MidiMessage::noteOn  (1, 64, 0.8f), 0.0);
        track.addEvent (juce::MidiMessage::noteOn  (1, 67, 0.8f), 0.0);
        track.addEvent (juce::MidiMessage::noteOff (1, 60), 480.0);
        track.addEvent (juce::MidiMessage::noteOff (1, 64), 480.0);
        track.addEvent (juce::MidiMessage::noteOff (1, 67), 480.0);
        track.updateMatchedPairs();
        midi.addTrack (track);

        const juce::File file = folder.getChildFile ("test-chord.mid");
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

    // Range folding: a trigger far from the loaded sample's
    // root is folded by octaves so the pattern stays within
    // one octave of the sample root. Sample root 60 (C3),
    // trigger 84 (C5, 24 above the root) folds to 72, so the
    // pattern plays 72/76/79, not 84/88/91. The pitch class
    // is unchanged (still C). A trigger below the root folds
    // up the same way: 36 folds to 60.
    Melody::Sequencer seqFold;
    seqFold.start (sharedPattern, 84, 60);
    const auto foldEvents = seqFold.processBlock (512, 44100.0, 120.0);
    CHECK (foldEvents.size() == 1);
    if (! foldEvents.empty())
        CHECK (foldEvents[0].note == 72 && foldEvents[0].isOn);
    Melody::Sequencer seqFoldLow;
    seqFoldLow.start (sharedPattern, 36, 60);
    const auto foldLowEvents = seqFoldLow.processBlock (512, 44100.0, 120.0);
    CHECK (foldLowEvents.size() == 1);
    if (! foldLowEvents.empty())
        CHECK (foldLowEvents[0].note == 60 && foldLowEvents[0].isOn);
    // No folding when the trigger is already within an octave
    // of the sample root, and no folding when no sample root
    // is given (-1): trigger 72 with root 60 stays at 72.
    Melody::Sequencer seqNoFold;
    seqNoFold.start (sharedPattern, 72, 60);
    const auto noFoldEvents = seqNoFold.processBlock (512, 44100.0, 120.0);
    CHECK (noFoldEvents.size() == 1);
    if (! noFoldEvents.empty())
        CHECK (noFoldEvents[0].note == 72 && noFoldEvents[0].isOn);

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

    //---- 5. Chord polyphony: a pattern's simultaneous notes
    //     must ring together, even in Chop mode. A 3-note chord
    //     (C-E-G at beat 0) triggered at key 72 plays notes 72,
    //     76, 79 together. Three pitched sines at different
    //     frequencies add in quadrature, so the chord's RMS is
    //     ~sqrt(3) x a single note's RMS. If the pattern notes
    //     choked each other (Chop's per-note choke), only one
    //     note would sound and the ratio would be ~1.
    const juce::File chordFile = writeChordMidi (tempDir);
    chordFile.copyFileTo (userFolder.getChildFile ("test-chord.mid"));
    proc.setMelodyPattern ("User/test-chord.mid");
    CHECK (proc.getMelodyPatternFile() == "User/test-chord.mid");
    setMelodyOn (proc, true);
    double chordMax = 0.0;
    for (int i = 0; i < 10; ++i)
    {
        const double r = processOneBlock (proc, i == 0 ? noteOn (72) : juce::MidiBuffer());
        chordMax = juce::jmax (chordMax, r);
    }
    CHECK (chordMax > 0.01);
    // Release the trigger key so the chord stops cleanly.
    {
        juce::MidiBuffer off;
        off.addEvent (juce::MidiMessage::noteOff (1, 72), 0);
        processOneBlock (proc, off);
    }
    for (int i = 0; i < 10; ++i)
        processOneBlock (proc, {});
    // Single note for comparison: Melody off, same key.
    setMelodyOn (proc, false);
    double singleMax = 0.0;
    for (int i = 0; i < 10; ++i)
    {
        const double r = processOneBlock (proc, i == 0 ? noteOn (72) : juce::MidiBuffer());
        singleMax = juce::jmax (singleMax, r);
    }
    CHECK (singleMax > 0.01);
    {
        juce::MidiBuffer off;
        off.addEvent (juce::MidiMessage::noteOff (1, 72), 0);
        processOneBlock (proc, off);
    }
    for (int i = 0; i < 10; ++i)
        processOneBlock (proc, {});
    const double chordRatio = singleMax > 0.0 ? chordMax / singleMax : 0.0;
    std::printf ("melody: chord polyphony ratio %.2f (chord %.4f vs single %.4f)\n",
                 chordRatio, chordMax, singleMax);
    CHECK (chordRatio > 1.4); // ~sqrt(3) = 1.73 when all 3 notes ring
    setMelodyOn (proc, true);

    // Sequential notes in a pattern must not choke each other
    // either: a long note started at beat 0 must still be
    // sounding after a second note starts at beat 1. Pattern:
    // note 60 for 2 beats, note 64 starting at beat 1 for 1
    // beat. Trigger at 72: note 72 (2 beats) + note 76 (from
    // beat 1). Measure the RMS just before beat 1 (only note
    // 72) and just after beat 1 (both notes, if not choked).
    // Both notes are at the Chop sustain by then, so two notes
    // together read ~sqrt(2) x one note.
    {
        juce::MidiFile midi;
        midi.setTicksPerQuarterNote (480);
        juce::MidiMessageSequence track;
        track.addEvent (juce::MidiMessage::tempoMetaEvent (500000), 0.0);
        track.addEvent (juce::MidiMessage::noteOn  (1, 60, 0.8f), 0.0);
        track.addEvent (juce::MidiMessage::noteOff (1, 60), 960.0);
        track.addEvent (juce::MidiMessage::noteOn  (1, 64, 0.8f), 480.0);
        track.addEvent (juce::MidiMessage::noteOff (1, 64), 960.0);
        track.updateMatchedPairs();
        midi.addTrack (track);
        const juce::File seqFile = tempDir.getChildFile ("test-seq.mid");
        auto* stream = new juce::FileOutputStream (seqFile);
        CHECK (stream->openedOk());
        midi.writeTo (*stream);
        delete stream;
        seqFile.copyFileTo (userFolder.getChildFile ("test-seq.mid"));
    }
    proc.setMelodyPattern ("User/test-seq.mid");
    CHECK (proc.getMelodyPatternFile() == "User/test-seq.mid");
    // 1 beat = 22050 samples = ~43 blocks of 512 at 120 BPM.
    // Beat 1 lands at block ~43.
    double beforeRms = 0.0, afterRms = 0.0;
    for (int i = 0; i < 80; ++i)
    {
        const double r = processOneBlock (proc, i == 0 ? noteOn (72) : juce::MidiBuffer());
        if (i == 30) beforeRms = r;      // beat ~0.7: only note 72
        if (i == 55) afterRms = r;       // beat ~1.3: 72 + 76 if not choked
    }
    std::printf ("melody: sequential polyphony before %.4f after %.4f ratio %.2f\n",
                 beforeRms, afterRms, beforeRms > 0.0 ? afterRms / beforeRms : 0.0);
    CHECK (beforeRms > 0.005);
    CHECK (afterRms > beforeRms * 1.2); // both notes ringing, not just the new one
    {
        juce::MidiBuffer off;
        off.addEvent (juce::MidiMessage::noteOff (1, 72), 0);
        processOneBlock (proc, off);
    }
    for (int i = 0; i < 10; ++i)
        processOneBlock (proc, {});

    // Dense pattern (like the screenshot's Chords pattern): a
    // 3-note chord every 16th (0.25 beats), each note 1 beat
    // long, for 2 beats. Each chord is a different triad
    // (ascending, so the 9 overlapping notes are all distinct
    // pitches and add in quadrature). Chords overlap heavily —
    // after a few 16ths many notes are sounding at once. If
    // pattern notes choked each other, the level would stay
    // flat at one chord; if they ring together it builds as
    // chords accumulate.
    {
        juce::MidiFile midi;
        midi.setTicksPerQuarterNote (480);
        juce::MidiMessageSequence track;
        track.addEvent (juce::MidiMessage::tempoMetaEvent (500000), 0.0);
        // Chord roots ascend by 2 semitones per step; each
        // chord is root/root+4/root+7 (major triad).
        for (int step = 0; step < 8; ++step)
        {
            const int root = 60 + step * 2;
            const double start = step * 120.0; // 0.25 beats = 120 ticks
            const int notes[3] = { root, root + 4, root + 7 };
            for (int n = 0; n < 3; ++n)
            {
                track.addEvent (juce::MidiMessage::noteOn  (1, notes[n], 0.8f), start);
                track.addEvent (juce::MidiMessage::noteOff (1, notes[n]), start + 480.0);
            }
        }
        track.updateMatchedPairs();
        midi.addTrack (track);
        const juce::File denseFile = tempDir.getChildFile ("test-dense.mid");
        auto* stream = new juce::FileOutputStream (denseFile);
        CHECK (stream->openedOk());
        midi.writeTo (*stream);
        delete stream;
        denseFile.copyFileTo (userFolder.getChildFile ("test-dense.mid"));
    }
    proc.setMelodyPattern ("User/test-dense.mid");
    CHECK (proc.getMelodyPatternFile() == "User/test-dense.mid");
    double denseEarly = 0.0, denseLate = 0.0;
    size_t denseActive = 0;
    for (int i = 0; i < 80; ++i)
    {
        const double r = processOneBlock (proc, i == 0 ? noteOn (72) : juce::MidiBuffer());
        if (i == 5)  denseEarly = r;  // ~1 chord sounding
        if (i == 30) // ~4 chords started, 3 still within their 1-beat length
        {
            denseLate = r;
            denseActive = proc.getActiveNotesSnapshot().size();
        }
    }
    std::printf ("melody: dense pattern early %.4f late %.4f ratio %.2f activeNotes %d\n",
                 denseEarly, denseLate, denseEarly > 0.0 ? denseLate / denseEarly : 0.0,
                 (int) denseActive);
    CHECK (denseEarly > 0.005);
    // At block 30 three chords are within their 1-beat length.
    // Transposed +12 (trigger 72, root 60) they are {72,76,79},
    // {74,78,81}, {76,80,83} — 8 distinct pitches (76 repeats),
    // so all 8 must be tracked as active, and the level must
    // have built up well past a single chord. The RMS ratio is
    // a secondary check: with the Chop envelope the earlier
    // chords have decayed to sustain by block 30, and the
    // pitch-shift processing slightly reduces the build-up, so
    // the ratio reads ~1.26 rather than the ideal sqrt(8/3).
    // The denseActive == 8 check above is the primary
    // polyphony proof; a choking pattern would read ~1.0 here.
    CHECK (denseActive == 8);
    CHECK (denseLate > denseEarly * 1.2); // level builds as chords overlap
    {
        juce::MidiBuffer off;
        off.addEvent (juce::MidiMessage::noteOff (1, 72), 0);
        processOneBlock (proc, off);
    }
    for (int i = 0; i < 10; ++i)
        processOneBlock (proc, {});

    // Voice headroom: a very dense chord (24 simultaneous long
    // notes) must all ring. With only 16 voices per synth the
    // oldest voices are stolen and the level plateaus. Compare
    // the max RMS of a 24-note chord vs a 12-note chord: all
    // ringing gives sqrt(24/12) = 1.41x.
    auto chordMaxRms = [&] (const juce::String& file, int count)
    {
        juce::MidiFile midi;
        midi.setTicksPerQuarterNote (480);
        juce::MidiMessageSequence track;
        track.addEvent (juce::MidiMessage::tempoMetaEvent (500000), 0.0);
        for (int n = 0; n < count; ++n)
        {
            track.addEvent (juce::MidiMessage::noteOn  (1, 48 + n, 0.8f), 0.0);
            track.addEvent (juce::MidiMessage::noteOff (1, 48 + n), 960.0);
        }
        track.updateMatchedPairs();
        midi.addTrack (track);
        const juce::File f = tempDir.getChildFile (file);
        auto* stream = new juce::FileOutputStream (f);
        CHECK (stream->openedOk());
        midi.writeTo (*stream);
        delete stream;
        f.copyFileTo (userFolder.getChildFile (file));
        proc.setMelodyPattern ("User/" + file);
        double mx = 0.0;
        for (int i = 0; i < 10; ++i)
        {
            const double r = processOneBlock (proc, i == 0 ? noteOn (72) : juce::MidiBuffer());
            mx = juce::jmax (mx, r);
        }
        juce::MidiBuffer off;
        off.addEvent (juce::MidiMessage::noteOff (1, 72), 0);
        processOneBlock (proc, off);
        for (int i = 0; i < 10; ++i)
            processOneBlock (proc, {});
        return mx;
    };
    const double rms12 = chordMaxRms ("test-chord12.mid", 12);
    const double rms24 = chordMaxRms ("test-chord24.mid", 24);
    std::printf ("melody: 12-note chord %.4f, 24-note chord %.4f, ratio %.2f\n",
                 rms12, rms24, rms12 > 0.0 ? rms24 / rms12 : 0.0);
    CHECK (rms12 > 0.01);
    CHECK (rms24 > 0.01);
    // Full polyphony: 24 notes read sqrt(2) = 1.41x 12 notes.
    // With 16 voices the extra 8 are stolen and the ratio
    // plateaus near 1.0-1.15.
    CHECK (rms24 > rms12 * 1.3);

    // Selecting a pattern with a known key sets the Key and
    // Scale parameters to match it, so the scale lock does not
    // drop the pattern's notes. The key comes from the manifest
    // entry when present, otherwise from a "X minor"/"X Major"
    // token in the filename. A bare note name sets the Key and
    // Chromatic (no filtering); a pattern with no key leaves
    // Key/Scale alone. First move Key/Scale to G Major, so the
    // sync is visible.
    {
        const auto* keyParam = proc.apvts.getRawParameterValue ("key");
        const auto* scaleParam = proc.apvts.getRawParameterValue ("scale");
        auto* keyP = proc.apvts.getParameter ("key");
        auto* scaleP = proc.apvts.getParameter ("scale");
        CHECK (keyParam != nullptr && scaleParam != nullptr && keyP != nullptr && scaleP != nullptr);
        keyP->setValueNotifyingHost (7.0f / 11.0f);   // G
        scaleP->setValueNotifyingHost (1.0f / 2.0f);  // Major
        CHECK ((int) std::round (*keyParam) == 7);    // G
        CHECK ((int) std::round (*scaleParam) == 1);  // Major
        // C minor Chords pattern (the one in the user's screenshot).
        proc.setMelodyPattern ("Chords/Classic trance - C minor - Cm Ab Eb Bb - 138 BPM - Chords.mid");
        CHECK ((int) std::round (*keyParam) == 0);   // C
        CHECK ((int) std::round (*scaleParam) == 2); // Minor
        // Bare note name: sets the Key and Chromatic.
        proc.setMelodyPattern ("Arpeggios/Arp_01_A.mid");
        CHECK ((int) std::round (*keyParam) == 9);   // A
        CHECK ((int) std::round (*scaleParam) == 0); // Chromatic
        // No key in the manifest or filename: Key/Scale untouched.
        proc.setMelodyPattern ("Arpeggios/ARPEGGIO1.mid");
        CHECK ((int) std::round (*keyParam) == 9);   // still A
        CHECK ((int) std::round (*scaleParam) == 0); // still Chromatic
    }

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

    //---- 6. Melody persistence: the melody is session state,
    //     not per-preset. Switching presets — or changing
    //     settings — must never reset the Melody toggle or the
    //     selected pattern.
    setMelodyOn (proc, true);
    proc.setMelodyPattern ("User/test-pattern.mid");
    CHECK (proc.isMelodyEnabled());
    CHECK (proc.getMelodyPatternFile() == "User/test-pattern.mid");

    // A preset with no melody fields (like all factory
    // presets): loading it leaves the melody alone.
    Phraze::Preset plain;
    plain.name = "Plain";
    plain.mode = Phraze::Mode::Chop;
    plain.sample = "samples/test-C3.wav";
    plain.rootNote = 60;
    proc.applyPreset (plain);
    CHECK (proc.isMelodyEnabled());
    CHECK (proc.getMelodyPatternFile() == "User/test-pattern.mid");

    // A preset whose JSON DOES contain melody fields (an old
    // file): they are ignored on load.
    Phraze::Preset oldFile;
    CHECK (Phraze::Preset::fromJson (
        "{\"name\":\"Old\",\"mode\":\"Chop\",\"sample\":\"samples/test-C3.wav\","
        "\"rootNote\":60,\"melodyOn\":false,\"melodyPattern\":\"\"}", oldFile));
    proc.applyPreset (oldFile);
    CHECK (proc.isMelodyEnabled());
    CHECK (proc.getMelodyPatternFile() == "User/test-pattern.mid");

    // The melody still plays after the preset switches.
    CHECK (processOneBlock (proc, noteOn (72)) > 0.01);
    {
        juce::MidiBuffer off;
        off.addEvent (juce::MidiMessage::noteOff (1, 72), 0);
        processOneBlock (proc, off);
    }
    for (int i = 0; i < 10; ++i)
        processOneBlock (proc, {});

    // Changing settings (mode, key) does not clear it either.
    proc.applyModeDefaults ((int) Phraze::Mode::Note);
    if (auto* keyParam = proc.apvts.getParameter ("key"))
        keyParam->setValueNotifyingHost (
            keyParam->getNormalisableRange().convertTo0to1 (5.0f)); // F
    CHECK (proc.isMelodyEnabled());
    CHECK (proc.getMelodyPatternFile() == "User/test-pattern.mid");

    // Presets no longer carry melody state: saving one does
    // not write melody fields.
    {
        Phraze::Preset saved = proc.getCurrentPreset();
        const juce::var json = saved.toVar();
        CHECK (json.getDynamicObject() != nullptr);
        if (json.getDynamicObject() != nullptr)
        {
            CHECK (! json.getDynamicObject()->hasProperty ("melodyOn"));
            CHECK (! json.getDynamicObject()->hasProperty ("melodyPattern"));
        }
    }

    // DAW state round-trip still restores the melody.
    {
        juce::MemoryBlock state;
        proc.getStateInformation (state);
        PhrazeAudioProcessor proc2;
        proc2.getSoundbank().setSoundbankPath (tempBank);
        proc2.prepareToPlay (44100.0, 512);
        proc2.setStateInformation (state.getData(), (int) state.getSize());
        CHECK (proc2.isMelodyEnabled());
        CHECK (proc2.getMelodyPatternFile() == "User/test-pattern.mid");
    }

    if (props != nullptr)
        props->setValue ("soundbankPath", previousPath);
    tempDir.deleteRecursively();

    std::printf ("melody: pattern loaded (%d notes, root %d, %.1f BPM), "
                 "sequencer fired %d events transposed to the trigger key, "
                 "processor render played the pattern and went silent\n",
                 (int) pattern.notes.size(), pattern.rootNote, pattern.bpm,
                 (int) fired.size());
}
