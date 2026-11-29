// Plugin render tests: the whole audio path, unhosted —
// instantiate the processor, apply a preset with a generated
// sine sample, and assert real audio comes out (and stops).
// The sample is generated in the test; the plugin still ships
// empty (no fixture is bundled with it).
#include "test_harness.h"
#include "PluginProcessor.h"

namespace
{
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

    juce::MidiBuffer noteOff (int note, int sampleOffset = 0)
    {
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOff (1, note), sampleOffset);
        return midi;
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

void runPluginRenderTests()
{
    // A throwaway soundbank in the temp directory. The processor's
    // own settings file is left as it was: the previous
    // soundbankPath is restored at the end.
    const juce::File tempBank = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                    .getChildFile ("PhrazeTests-Soundbank");
    tempBank.deleteRecursively();
    tempBank.createDirectory();

    PhrazeAudioProcessor proc;

    auto* props = proc.getProperties();
    CHECK (props != nullptr);
    const juce::String previousPath = props != nullptr ? props->getValue ("soundbankPath") : juce::String();

    proc.getSoundbank().setSoundbankPath (tempBank);
    proc.getSoundbank().ensureLayout();
    writeSineWav (tempBank.getChildFile ("samples").getChildFile ("test-C3.wav"));

    proc.prepareToPlay (44100.0, 512);

    // 1. No sample loaded: the output is silence.
    CHECK_NEAR (processOneBlock (proc, {}), 0.0, 1e-9);
    CHECK_NEAR (processOneBlock (proc, noteOn (60)), 0.0, 1e-9);

    // 2. Apply a preset with the sine sample and play the root note:
    // real audio comes out.
    Phraze::Preset preset;
    preset.name = "Test";
    preset.mode = Phraze::Mode::Chop;
    preset.sample = "samples/test-C3.wav";
    preset.rootNote = 60;
    preset.key = 7; // G
    preset.voiceDb = 0.0f;
    preset.dryDb = -60.0f;    // dry path off
    preset.reverbDb = -60.0f; // reverb return off (no tail to wait for)
    preset.delayMix = 0.0f;   // delay return off
    preset.formant = 0.0f;    // formant filter bypassed
    proc.applyPreset (preset);
    CHECK (proc.waitForSampleLoad());

    CHECK (proc.hasSample());
    CHECK (proc.getCurrentKey() == 7);

    const double rootRms = processOneBlock (proc, noteOn (60));
    CHECK (rootRms > 0.01);

    // 3. Note off: after the release (120 ms) the output is silent.
    processOneBlock (proc, noteOff (60));
    double tailRms = 0.0;
    for (int i = 0; i < 30; ++i)
        tailRms = processOneBlock (proc, {});
    CHECK (tailRms < 1e-4);

    // 4. MIDI 12 (C-1) is a vocal note now, not a keyswitch: it
    // sounds, and it does not change the Key (the Key is set via
    // the dropdown / "key" parameter only).
    CHECK (processOneBlock (proc, noteOn (12)) > 0.01);
    CHECK (proc.getCurrentKey() == 7);
    processOneBlock (proc, noteOff (12));
    for (int i = 0; i < 30; ++i)
        processOneBlock (proc, {});

    // 5. An octave up (MIDI 72) also sounds — the pitch shifter
    // works at another pitch, not just the root.
    CHECK (processOneBlock (proc, noteOn (72)) > 0.01);
    processOneBlock (proc, noteOff (72));
    for (int i = 0; i < 30; ++i)
        processOneBlock (proc, {});

    // 6. MIDI scale filter: with Scale Lock on Major and Key C,
    // an out-of-scale MIDI note (C#, MIDI 61) makes no sound,
    // while an in-scale note (D, MIDI 62) sounds. In Chromatic
    // mode the out-of-scale note sounds again (Chromatic filters
    // nothing). The Key and scale are set through the public APVTS
    // parameters (setChoiceParameter is private to the processor).
    auto setKey = [&proc] (int key)
    {
        auto* param = proc.apvts.getParameter ("key");
        CHECK (param != nullptr);
        if (param != nullptr)
            param->setValueNotifyingHost (
                param->getNormalisableRange().convertTo0to1 ((float) key));
    };
    auto setScale = [&proc] (int index)
    {
        auto* param = proc.apvts.getParameter ("scale");
        CHECK (param != nullptr);
        if (param != nullptr)
            param->setValueNotifyingHost (
                param->getNormalisableRange().convertTo0to1 ((float) index));
    };
    setKey (0); // C
    CHECK (proc.getCurrentKey() == 0);
    setScale (1); // Major
    CHECK (proc.getCurrentScale() == ScaleLock::Scale::Major);
    CHECK (proc.getCurrentKey() == 0); // C
    CHECK_NEAR (processOneBlock (proc, noteOn (61)), 0.0, 1e-9); // C# — out of C Major
    processOneBlock (proc, noteOff (61));
    CHECK (processOneBlock (proc, noteOn (62)) > 0.01); // D — in C Major
    processOneBlock (proc, noteOff (62));
    for (int i = 0; i < 30; ++i)
        processOneBlock (proc, {});
    setScale (0); // Chromatic
    CHECK (processOneBlock (proc, noteOn (61)) > 0.01); // C# sounds in Chromatic
    processOneBlock (proc, noteOff (61));
    for (int i = 0; i < 30; ++i)
        processOneBlock (proc, {});

    // 7. Trim-view preview: startPreview plays the selection
    // through the plugin output with no note held, for the FULL
    // selection length (not just a blip), and stopPreview
    // silences it. (Regression test: the TrimView Play button
    // was reported to play only ~0.5 ms of audio. The old test
    // only checked the max RMS over 10 blocks, which passes
    // even if the preview dies after a few samples — this one
    // requires audible audio in every block up to the end of
    // the 1 s selection.)
    {
        juce::AudioBuffer<float> sine (2, 44100);
        for (int i = 0; i < 44100; ++i)
        {
            const float s = 0.5f * std::sin (2.0f * juce::MathConstants<float>::pi
                                             * 440.0f * (float) i / 44100.0f);
            sine.setSample (0, i, s);
            sine.setSample (1, i, s);
        }
        proc.startPreview (std::make_shared<const juce::AudioBuffer<float>> (sine), 44100.0, 0.0, 1.0, 60);
        // Render the full 1 s selection (86 blocks of 512) and
        // record the last block with audible audio.
        int lastAudibleBlock = -1;
        for (int i = 0; i < 86; ++i)
        {
            const double rms = processOneBlock (proc, {});
            if (rms > 0.01)
                lastAudibleBlock = i;
        }
        std::printf ("preview: last audible block = %d of 86 (1 s selection)\n",
                     lastAudibleBlock);
        CHECK (lastAudibleBlock >= 80); // audible through ~the full 1 s
        proc.stopPreview();
        double afterRms = 0.0;
        for (int i = 0; i < 10; ++i)
            afterRms = juce::jmax (afterRms, processOneBlock (proc, {}));
        CHECK (afterRms < 1e-4);
    }

    // 8. Chord mode is a triad only. Playing C (60) in Chord mode
    // (Chromatic scale, so a major triad) lights up 60, 64 and 67
    // — and NOT 71, the major 7th. The 7th was dropped because it
    // made chords sound out of tune (11 semitones sits a semitone
    // below the octave, so its harmonics beat against the root).
    // Verified diatonic too: C in C Major is {60, 64, 67} and
    // D in C Major is {62, 65, 69} (D minor triad) — the 3rd and
    // 5th are the correct diatonic intervals by scale degree.
    {
        auto* modeParam = proc.apvts.getParameter ("mode");
        CHECK (modeParam != nullptr);
        if (modeParam != nullptr)
            modeParam->setValueNotifyingHost (
                modeParam->getNormalisableRange().convertTo0to1 (1.0f)); // Chord
        setScale (0); // Chromatic
        processOneBlock (proc, noteOn (60));
        const auto notes = proc.getActiveNotesSnapshot();
        CHECK (notes.count (60) > 0);
        CHECK (notes.count (64) > 0); // major 3rd
        CHECK (notes.count (67) > 0); // 5th
        CHECK (notes.count (71) == 0); // no major 7th
        CHECK (notes.size() == 3);
        processOneBlock (proc, noteOff (60));
        for (int i = 0; i < 30; ++i)
            processOneBlock (proc, {});

        // Diatonic: C in C Major is a major triad, D in C Major
        // is a minor triad.
        setKey (0); // C
        setScale (1); // Major
        processOneBlock (proc, noteOn (60));
        const auto notesC = proc.getActiveNotesSnapshot();
        CHECK (notesC.size() == 3);
        CHECK (notesC.count (60) > 0);
        CHECK (notesC.count (64) > 0);
        CHECK (notesC.count (67) > 0);
        processOneBlock (proc, noteOff (60));
        for (int i = 0; i < 30; ++i)
            processOneBlock (proc, {});
        processOneBlock (proc, noteOn (62)); // D
        const auto notesD = proc.getActiveNotesSnapshot();
        CHECK (notesD.size() == 3);
        CHECK (notesD.count (62) > 0);
        CHECK (notesD.count (65) > 0); // minor 3rd (F)
        CHECK (notesD.count (69) > 0); // 5th (A)
        processOneBlock (proc, noteOff (62));
        for (int i = 0; i < 30; ++i)
            processOneBlock (proc, {});
        setScale (0); // back to Chromatic
    }

    // 9. Mode defaults come ONLY from the UI mode buttons
    // (applyModeDefaults), never from the mode parameter itself.
    // Setting the mode parameter (preset load, project reload,
    // host automation) must NOT reset attack/release/glide;
    // applyModeDefaults (what the faceplate buttons call) does.
    {
        auto* modeParam = proc.apvts.getParameter ("mode");
        auto* attackParam = proc.apvts.getParameter ("attack");
        auto* releaseParam = proc.apvts.getParameter ("release");
        auto* glideParam = proc.apvts.getParameter ("glide");
        CHECK (modeParam != nullptr && attackParam != nullptr
               && releaseParam != nullptr && glideParam != nullptr);
        auto setParam = [] (juce::RangedAudioParameter* p, float value)
        {
            p->setValueNotifyingHost (p->getNormalisableRange().convertTo0to1 (value));
        };
        auto paramValue = [] (juce::RangedAudioParameter* p)
        {
            return p->getNormalisableRange().convertFrom0to1 (p->getValue());
        };
        // Tweak attack/release away from every mode default.
        setParam (attackParam, 100.0f);
        setParam (releaseParam, 400.0f);
        setParam (glideParam, 200.0f);
        // Changing the mode parameter alone must NOT reset them.
        setParam (modeParam, 1.0f); // Chord
        CHECK_NEAR (paramValue (attackParam), 100.0, 1e-4);
        CHECK_NEAR (paramValue (releaseParam), 400.0, 1e-4);
        CHECK_NEAR (paramValue (glideParam), 200.0, 1e-4);
        setParam (modeParam, 2.0f); // Note
        CHECK_NEAR (paramValue (attackParam), 100.0, 1e-4);
        CHECK_NEAR (paramValue (releaseParam), 400.0, 1e-4);
        CHECK_NEAR (paramValue (glideParam), 200.0, 1e-4);
        // The UI path (mode buttons) DOES apply the defaults.
        proc.applyModeDefaults (1); // Chord
        CHECK_NEAR (paramValue (attackParam), 5.0, 1e-4);
        CHECK_NEAR (paramValue (releaseParam), 300.0, 1e-4);
        CHECK_NEAR (paramValue (glideParam), 0.0, 1e-6);
        proc.applyModeDefaults (2); // Note
        CHECK_NEAR (paramValue (attackParam), 80.0, 1e-4);
        CHECK_NEAR (paramValue (releaseParam), 500.0, 1e-4);
        CHECK_NEAR (paramValue (glideParam), 0.0, 1e-6);
        proc.applyModeDefaults (0); // Chop
        CHECK_NEAR (paramValue (attackParam), 2.0, 1e-4);
        CHECK_NEAR (paramValue (releaseParam), 120.0, 1e-4);
        CHECK_NEAR (paramValue (glideParam), 0.0, 1e-6);
    }

    // 10. A preset's own attack/release survive applyPreset even
    // when its mode differs from the current one (applyPreset
    // sets mode first, and the mode listener no longer resets
    // them). Before the fix, applying a Note preset with
    // attack 100 / release 400 while in Chop mode reset them to
    // the Note defaults (80/500).
    {
        Phraze::Preset p2;
        p2.name = "Test2";
        p2.mode = Phraze::Mode::Note;
        p2.sample = "samples/test-C3.wav";
        p2.rootNote = 60;
        p2.attackMs = 100.0f;
        p2.releaseMs = 400.0f;
        p2.glideMs = 200.0f;
        p2.voiceDb = 0.0f;
        p2.dryDb = -60.0f;
        p2.reverbDb = -60.0f;
        p2.delayMix = 0.0f;
        proc.applyPreset (p2);
        CHECK (proc.waitForSampleLoad());
        auto paramValue = [&proc] (const char* id)
        {
            auto* param = proc.apvts.getParameter (id);
            return param->getNormalisableRange().convertFrom0to1 (param->getValue());
        };
        CHECK_NEAR (paramValue ("attack"), 100.0, 1e-4);
        CHECK_NEAR (paramValue ("release"), 400.0, 1e-4);
        CHECK_NEAR (paramValue ("glide"), 200.0, 1e-4);
        CHECK_NEAR (paramValue ("mode"), 2.0, 1e-4); // Note
        // Back to Chop defaults for the tests below.
        proc.applyModeDefaults (0);
    }

    // 11. CC 123 (All Notes Off) and CC 120 (All Sound Off) are
    // handled. They used to be dead code: isController() is true
    // for every CC, so the branch that checked for them never
    // ran and a host panic left stuck notes.
    {
        auto cc = [] (int number)
        {
            juce::MidiBuffer midi;
            midi.addEvent (juce::MidiMessage::controllerEvent (1, number, 0), 0);
            return midi;
        };
        proc.applyModeDefaults (0); // Chop (monophonic, no chord tones)
        CHECK (processOneBlock (proc, noteOn (60)) > 0.01);
        CHECK (proc.getActiveNotesSnapshot().count (60) > 0);
        processOneBlock (proc, cc (123)); // All Notes Off
        CHECK (proc.getActiveNotesSnapshot().empty());
        double tailRms = 0.0;
        for (int i = 0; i < 30; ++i)
            tailRms = processOneBlock (proc, {});
        CHECK (tailRms < 1e-4);

        CHECK (processOneBlock (proc, noteOn (60)) > 0.01);
        CHECK (proc.getActiveNotesSnapshot().count (60) > 0);
        processOneBlock (proc, cc (120)); // All Sound Off
        CHECK (proc.getActiveNotesSnapshot().empty());
        double afterRms = 0.0;
        for (int i = 0; i < 5; ++i)
            afterRms = juce::jmax (afterRms, processOneBlock (proc, {}));
        CHECK (afterRms < 1e-4);
    }

    // 12. The TrimView preview plays at the sample's ROOT note,
    // not a fixed note 60. A 440 Hz sine rooted at C2 (48) must
    // preview at 440 Hz; the old code started the preview voice
    // at note 60, which would play it 24 semitones up (880 Hz).
    // Frequency is estimated from zero crossings over the middle
    // of the preview.
    {
        juce::AudioBuffer<float> sine (2, 44100);
        for (int i = 0; i < 44100; ++i)
        {
            const float s = 0.5f * std::sin (2.0f * juce::MathConstants<float>::pi
                                             * 440.0f * (float) i / 44100.0f);
            sine.setSample (0, i, s);
            sine.setSample (1, i, s);
        }
        proc.startPreview (std::make_shared<const juce::AudioBuffer<float>> (sine), 44100.0, 0.0, 1.0, 48); // root C2
        juce::AudioBuffer<float> out (2, 22016); // 43 blocks of 512 (~0.5 s)
        out.clear();
        for (int b = 0; b < 43; ++b)
        {
            juce::AudioBuffer<float> block (2, 512);
            block.clear();
            juce::MidiBuffer empty;
            proc.processBlock (block, empty);
            const int offset = b * 512;
            for (int ch = 0; ch < 2; ++ch)
                out.copyFrom (ch, offset, block, ch, 0, 512);
        }
        proc.stopPreview();
        // Count zero crossings between 0.1 s and 0.5 s (skipping
        // the attack transient).
        int crossings = 0;
        const float* data = out.getReadPointer (0);
        for (int i = 4410 + 1; i < 22016; ++i)
            if ((data[i - 1] < 0.0f) != (data[i] < 0.0f))
                ++crossings;
        const double seconds = (22016 - 4410) / 44100.0;
        const double freq = (crossings / 2.0) / seconds;
        std::printf ("preview: estimated frequency = %.1f Hz (expected 440)\n", freq);
        CHECK (freq > 400.0 && freq < 480.0);
    }

    // 13. Chord shared tones use reference counts. C {60,64,67}
    // and G {67,71,74} share 67: releasing C must leave 67
    // highlighted (it is still held by the G chord). With the
    // old bitmask code, releasing C cleared it. Also covers the
    // choke case: releasing a choked chord's root must not clear
    // the new chord's tones. (In Chromatic mode the fallback is
    // a major triad, so G is {67,71,74}.)
    {
        auto* modeParam = proc.apvts.getParameter ("mode");
        modeParam->setValueNotifyingHost (
            modeParam->getNormalisableRange().convertTo0to1 (1.0f)); // Chord
        setScale (0); // Chromatic
        // Two chord roots in the same block (choke fires once,
        // then both chords sound together).
        juce::MidiBuffer both;
        both.addEvent (juce::MidiMessage::noteOn (1, 60, 0.9f), 0);
        both.addEvent (juce::MidiMessage::noteOn (1, 67, 0.9f), 0);
        processOneBlock (proc, both);
        const auto notesBoth = proc.getActiveNotesSnapshot();
        CHECK (notesBoth.size() == 5);
        CHECK (notesBoth.count (60) > 0);
        CHECK (notesBoth.count (64) > 0);
        CHECK (notesBoth.count (67) > 0);
        CHECK (notesBoth.count (71) > 0);
        CHECK (notesBoth.count (74) > 0);
        // Release C: 67 stays (held by the G chord).
        processOneBlock (proc, noteOff (60));
        const auto notesG = proc.getActiveNotesSnapshot();
        CHECK (notesG.size() == 3);
        CHECK (notesG.count (60) == 0);
        CHECK (notesG.count (64) == 0);
        CHECK (notesG.count (67) > 0);
        CHECK (notesG.count (71) > 0);
        CHECK (notesG.count (74) > 0);
        processOneBlock (proc, noteOff (67));
        for (int i = 0; i < 30; ++i)
            processOneBlock (proc, {});
        CHECK (proc.getActiveNotesSnapshot().empty());

        // Choke case: press C, then press G (choke replaces C's
        // chord with G's), then release C — G's tones must stay.
        processOneBlock (proc, noteOn (60));
        CHECK (proc.getActiveNotesSnapshot().size() == 3);
        processOneBlock (proc, noteOn (67));
        const auto notesAfterChoke = proc.getActiveNotesSnapshot();
        CHECK (notesAfterChoke.size() == 3);
        CHECK (notesAfterChoke.count (67) > 0);
        CHECK (notesAfterChoke.count (71) > 0);
        CHECK (notesAfterChoke.count (74) > 0);
        processOneBlock (proc, noteOff (60)); // releasing the choked root
        const auto notesKept = proc.getActiveNotesSnapshot();
        CHECK (notesKept.size() == 3);
        CHECK (notesKept.count (67) > 0);
        CHECK (notesKept.count (71) > 0);
        CHECK (notesKept.count (74) > 0);
        processOneBlock (proc, noteOff (67));
        for (int i = 0; i < 30; ++i)
            processOneBlock (proc, {});
        CHECK (proc.getActiveNotesSnapshot().empty());
        proc.applyModeDefaults (0); // back to Chop
    }

    // 14. State round-trip: the sample is embedded in the state,
    // so a project moved to a machine without the soundbank still
    // loads its sample — and the tweaked attack/release survive
    // the reload (the old code stored an absolute preset path
    // and a name, so it loaded silent or the wrong preset).
    {
        // Tweak attack/release away from the mode defaults, then
        // save the state.
        auto* attackParam = proc.apvts.getParameter ("attack");
        auto* releaseParam = proc.apvts.getParameter ("release");
        attackParam->setValueNotifyingHost (
            attackParam->getNormalisableRange().convertTo0to1 (100.0f));
        releaseParam->setValueNotifyingHost (
            releaseParam->getNormalisableRange().convertTo0to1 (400.0f));
        juce::MemoryBlock state;
        proc.getStateInformation (state);
        CHECK (state.getSize() > 100000); // the embedded WAV is in there

        // Simulate moving to another machine: delete the
        // soundbank sample file.
        tempBank.getChildFile ("samples").getChildFile ("test-C3.wav").deleteFile();

        // A fresh processor with an empty soundbank.
        PhrazeAudioProcessor proc2;
        const juce::File emptyBank = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                         .getChildFile ("PhrazeTests-EmptyBank");
        emptyBank.deleteRecursively();
        emptyBank.createDirectory();
        proc2.getSoundbank().setSoundbankPath (emptyBank);
        proc2.getSoundbank().ensureLayout();
        proc2.prepareToPlay (44100.0, 512);
        proc2.setStateInformation (state.getData(), (int) state.getSize());
        CHECK (proc2.waitForSampleLoad());

        CHECK (proc2.hasSample()); // the embedded sample loaded
        auto paramValue2 = [&proc2] (const char* id)
        {
            auto* param = proc2.apvts.getParameter (id);
            return param->getNormalisableRange().convertFrom0to1 (param->getValue());
        };
        CHECK_NEAR (paramValue2 ("attack"), 100.0, 1e-4);
        CHECK_NEAR (paramValue2 ("release"), 400.0, 1e-4);
        juce::AudioBuffer<float> buffer (2, 512);
        buffer.clear();
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.9f), 0);
        proc2.processBlock (buffer, midi);
        CHECK (rmsOf (buffer) > 0.01); // it sounds, with no soundbank
        emptyBank.deleteRecursively();
    }

    // 14b. Old DAW states still load: a project saved before
    // Melody was removed carries a "melodyOn" parameter value
    // and a "melodyPattern" state property. Both must be
    // ignored, not fail the load.
    {
        juce::MemoryBlock state;
        proc.getStateInformation (state);
        std::unique_ptr<juce::XmlElement> xml (juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize()));
        CHECK (xml != nullptr);
        if (xml != nullptr)
        {
            xml->setAttribute ("melodyPattern", "Arpeggios/Arp_01_A.mid");
            // The APVTS parameter children are PARAM elements
            // with id/value attributes.
            bool hasParams = false;
            for (auto* child : xml->getChildIterator())
                if (child->hasTagName ("PARAM")) { hasParams = true; break; }
            CHECK (hasParams);
            auto* stale = new juce::XmlElement ("PARAM");
            stale->setAttribute ("id", "melodyOn");
            stale->setAttribute ("value", 1.0);
            xml->addChildElement (stale);
            juce::MemoryBlock doctored;
            juce::AudioProcessor::copyXmlToBinary (*xml, doctored);

            PhrazeAudioProcessor proc3;
            const juce::File emptyBank = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                             .getChildFile ("PhrazeTests-EmptyBank2");
            emptyBank.deleteRecursively();
            emptyBank.createDirectory();
            proc3.getSoundbank().setSoundbankPath (emptyBank);
            proc3.getSoundbank().ensureLayout();
            proc3.prepareToPlay (44100.0, 512);
            proc3.setStateInformation (doctored.getData(), (int) doctored.getSize());
            CHECK (proc3.waitForSampleLoad());
            CHECK (proc3.apvts.getParameter ("melodyOn") == nullptr); // parameter is gone
            CHECK (proc3.hasSample());
            juce::AudioBuffer<float> buffer (2, 512);
            buffer.clear();
            juce::MidiBuffer midi;
            midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.9f), 0);
            proc3.processBlock (buffer, midi);
            CHECK (rmsOf (buffer) > 0.01);
            emptyBank.deleteRecursively();
        }
    }

    // Library: the Vocal Library list is built from the preset
    // menu groups and the sample file list. With a preset saved
    // in the soundbank and a sample imported, both must appear.
    // (Re-write the sample: section 14 above deleted it to
    // simulate moving to a machine without the soundbank.)
    {
        writeSineWav (tempBank.getChildFile ("samples").getChildFile ("test-C3.wav"));

        Phraze::Preset libPreset;
        libPreset.name = "LibraryTest";
        libPreset.mode = Phraze::Mode::Chop;
        libPreset.sample = "samples/test-C3.wav";
        libPreset.rootNote = 60;
        const juce::File savedFile = proc.getPresets().savePreset (libPreset, false);
        CHECK (savedFile != juce::File());
        proc.getPresets().rescan();

        const auto groups = proc.getPresets().getMenuGroups();
        CHECK (groups.size() == 1);
        if (groups.size() == 1)
        {
            CHECK (groups[0].first == "Soundbank");
            CHECK (groups[0].second.size() == 1);
            if (groups[0].second.size() == 1)
                CHECK (groups[0].second[0] == "LibraryTest");
        }

        const auto samples = proc.getSoundbank().listSampleFiles();
        CHECK (samples.size() == 1);
        if (samples.size() == 1)
            CHECK (samples[0].getFileName() == "test-C3.wav");
    }

    // 15. Default reverb is lighter: the Mix Reverb return
    // defaults to -12 dB, so the wet-only tail after the voice
    // ends sits well below the voice level. (At the old 0 dB
    // default the tail was nearly as loud as the voice.)
    {
        // The APVTS parameter itself defaults to -12 dB.
        PhrazeAudioProcessor fresh;
        auto* reverbParam = fresh.apvts.getParameter ("reverbLevel");
        CHECK (reverbParam != nullptr);
        if (reverbParam != nullptr)
            CHECK_NEAR (reverbParam->getNormalisableRange().convertFrom0to1 (
                            reverbParam->getValue()), -12.0, 1e-4);

        Phraze::Preset revPreset;
        revPreset.name = "ReverbDefault";
        revPreset.mode = Phraze::Mode::Chop;
        revPreset.sample = "samples/test-C3.wav";
        revPreset.rootNote = 60;
        revPreset.voiceDb = 0.0f;
        revPreset.dryDb = -60.0f;  // dry path off
        // reverbDb is deliberately left at the struct default
        // (-12 dB): this section tests the default itself.
        revPreset.delayMix = 0.0f; // delay return off
        revPreset.formant = 0.0f;
        proc.applyPreset (revPreset);
        CHECK (proc.waitForSampleLoad());
        CHECK_NEAR (revPreset.reverbDb, -12.0, 1e-6);

        // Flush any leftover reverb from the earlier sections.
        for (int i = 0; i < 30; ++i)
            processOneBlock (proc, {});

        // Play the 1 s trim; the voice ends at the trim end
        // (one-shot, block ~86). Measure the voice level while
        // it sounds, then the pure reverb tail after it ends.
        double voiceSum = 0.0;
        int voiceBlocks = 0;
        double tailSum = 0.0;
        int tailBlocks = 0;
        for (int b = 0; b < 120; ++b)
        {
            juce::MidiBuffer midi;
            if (b == 0)
                midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.9f), 0);
            const double rms = processOneBlock (proc, midi);
            if (b >= 20 && b < 50)
            {
                voiceSum += rms * rms;
                ++voiceBlocks;
            }
            else if (b >= 90 && b < 116)
            {
                tailSum += rms * rms;
                ++tailBlocks;
            }
        }
        const double voiceRms = std::sqrt (voiceSum / juce::jmax (1, voiceBlocks));
        const double tailRms = std::sqrt (tailSum / juce::jmax (1, tailBlocks));
        std::printf ("reverb default: voice RMS %.4f, tail RMS %.4f (ratio %.3f)\n",
                     voiceRms, tailRms, tailRms / juce::jmax (1e-9, voiceRms));
        CHECK (voiceRms > 0.01);
        // Calibrated: the ratio is 0.125 at the -12 dB default and
        // 0.314 at the old 0 dB default, so 0.2 passes the new
        // default with margin and rejects the old one.
        CHECK (tailRms < 0.2 * voiceRms);
    }

    // Restore the machine's settings and clean up.
    if (props != nullptr)
    {
        if (previousPath.isEmpty())
            props->removeValue ("soundbankPath");
        else
            props->setValue ("soundbankPath", previousPath);
        props->saveIfNeeded();
    }
    tempBank.deleteRecursively();
}
