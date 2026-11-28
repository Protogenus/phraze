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
    preset.key = 7; // G — so the keyswitch test below has something to change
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

    // 4. A keyswitch note (C0, MIDI 12) makes no sound and sets
    // the Key to C.
    CHECK_NEAR (processOneBlock (proc, noteOn (12)), 0.0, 1e-9);
    CHECK (proc.getCurrentKey() == 0);
    processOneBlock (proc, noteOff (12));

    // 5. An octave up (MIDI 72) also sounds — varispeed works at
    // another pitch, not just the root.
    CHECK (processOneBlock (proc, noteOn (72)) > 0.01);
    processOneBlock (proc, noteOff (72));
    for (int i = 0; i < 30; ++i)
        processOneBlock (proc, {});

    // 6. MIDI scale filter: with Scale Lock on Major and Key C
    // (set by the keyswitch test above), an out-of-scale MIDI
    // note (C#, MIDI 61) makes no sound, while an in-scale note
    // (D, MIDI 62) sounds. In Chromatic mode the out-of-scale
    // note sounds again (Chromatic filters nothing). The scale
    // is set through the public APVTS parameter (setChoiceParameter
    // is private to the processor).
    auto setScale = [&proc] (int index)
    {
        auto* param = proc.apvts.getParameter ("scale");
        CHECK (param != nullptr);
        if (param != nullptr)
            param->setValueNotifyingHost (
                param->getNormalisableRange().convertTo0to1 ((float) index));
    };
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
