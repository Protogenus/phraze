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

    // 4. MIDI 12 (C0) is a vocal note now, not a keyswitch: it
    // sounds, and it does not change the Key (the Key is set via
    // the dropdown / "key" parameter only).
    CHECK (processOneBlock (proc, noteOn (12)) > 0.01);
    CHECK (proc.getCurrentKey() == 7);
    processOneBlock (proc, noteOff (12));
    for (int i = 0; i < 30; ++i)
        processOneBlock (proc, {});

    // 5. An octave up (MIDI 72) also sounds — varispeed works at
    // another pitch, not just the root.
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
        proc.startPreview (sine, 44100.0, 0.0, 1.0, 60);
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

    // 9. Selecting a mode sets the best defaults for it: the
    // Attack/Release knobs jump to the mode's defaults and Glide
    // goes to 0, so the user gets the best experience for that
    // mode immediately.
    {
        auto* modeParam = proc.apvts.getParameter ("mode");
        auto* attackParam = proc.apvts.getParameter ("attack");
        auto* releaseParam = proc.apvts.getParameter ("release");
        auto* glideParam = proc.apvts.getParameter ("glide");
        CHECK (modeParam != nullptr && attackParam != nullptr
               && releaseParam != nullptr && glideParam != nullptr);
        auto setMode = [&] (float index)
        {
            modeParam->setValueNotifyingHost (
                modeParam->getNormalisableRange().convertTo0to1 (index));
        };
        auto paramValue = [] (juce::RangedAudioParameter* p)
        {
            return p->getNormalisableRange().convertFrom0to1 (p->getValue());
        };
        setMode (1.0f); // Chord
        CHECK_NEAR (paramValue (attackParam), 5.0, 1e-4);
        CHECK_NEAR (paramValue (releaseParam), 300.0, 1e-4);
        CHECK_NEAR (paramValue (glideParam), 0.0, 1e-6);
        setMode (2.0f); // Note
        CHECK_NEAR (paramValue (attackParam), 80.0, 1e-4);
        CHECK_NEAR (paramValue (releaseParam), 500.0, 1e-4);
        CHECK_NEAR (paramValue (glideParam), 0.0, 1e-6);
        setMode (0.0f); // Chop
        CHECK_NEAR (paramValue (attackParam), 2.0, 1e-4);
        CHECK_NEAR (paramValue (releaseParam), 120.0, 1e-4);
        CHECK_NEAR (paramValue (glideParam), 0.0, 1e-6);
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
