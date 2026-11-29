// Waveform trim tests: the main-GUI trim region (setTrimRegion).
//
// Loads a long sample, sets trim regions, and confirms the voice
// starts at trimStart and stops at trimEnd, the region clamps to
// the mode max and the 0.1 s minimum, a mode switch shrinks an
// over-long region, and the trim round-trips through preset JSON.
//
// The stored sample is the FULL imported file (the trim is a
// region on it), so the region can move anywhere in the file.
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

    void writeSineWav (const juce::File& file, double lengthSec, double sampleRate = 44100.0)
    {
        const int numSamples = (int) (lengthSec * sampleRate);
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

void runWaveformTrimTests()
{
    // A throwaway soundbank in the temp directory, with a 4 s
    // sine sample. The processor's own settings file is left as
    // it was: the previous soundbankPath is restored at the end.
    const juce::File tempBank = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                    .getChildFile ("PhrazeTests-TrimBank");
    tempBank.deleteRecursively();
    tempBank.createDirectory();

    PhrazeAudioProcessor proc;

    auto* props = proc.getProperties();
    CHECK (props != nullptr);
    const juce::String previousPath = props != nullptr ? props->getValue ("soundbankPath") : juce::String();

    proc.getSoundbank().setSoundbankPath (tempBank);
    proc.getSoundbank().ensureLayout();
    writeSineWav (tempBank.getChildFile ("samples").getChildFile ("test-C3.wav"), 4.0);

    proc.prepareToPlay (44100.0, 512);

    // A Chop preset with a trim region in the middle of the file.
    Phraze::Preset preset;
    preset.name = "TrimTest";
    preset.mode = Phraze::Mode::Chop;
    preset.sample = "samples/test-C3.wav";
    preset.rootNote = 60;
    preset.trimStartSec = 1.0;
    preset.trimEndSec = 2.0;
    preset.voiceDb = 0.0f;
    preset.dryDb = -60.0f;    // dry path off
    preset.reverbDb = -60.0f; // reverb return off (no tail to wait for)
    preset.delayMix = 0.0f;   // delay return off
    preset.formant = 0.0f;    // formant filter bypassed
    preset.slicesEnabled = false; // lazy slicing would map keys to 0.5 s slices, not the whole trim — this test measures the trim, not the slices
    preset.glideMs = 0.0f;
    proc.applyPreset (preset);
    CHECK (proc.waitForSampleLoad());

    CHECK (proc.hasSample());
    CHECK_NEAR (proc.getTrimStartSec(), 1.0, 1e-9);
    CHECK_NEAR (proc.getTrimEndSec(), 2.0, 1e-9);
    CHECK_NEAR (proc.getCurrentPreset().trimStartSec, 1.0, 1e-9);
    CHECK_NEAR (proc.getCurrentPreset().trimEndSec, 2.0, 1e-9);

    // 1. The voice starts AT trimStart: after ~0.5 s of audio at
    // the root note (rate 1.0), the playhead — a fraction of the
    // FULL 4 s file — is (1.0 + 0.5) / 4 = 0.375. If the voice
    // wrongly started at 0, it would be 0.5 / 4 = 0.125.
    processOneBlock (proc, noteOn (60));
    for (int i = 0; i < 42; ++i)
        processOneBlock (proc, {});
    CHECK_NEAR (proc.getPlaybackFraction(), 0.375, 0.03);

    // 2. The voice stops AT trimEnd: the region is 1.0 s long
    // (~86 blocks of 512), so after 100 blocks there is no
    // audio and the playhead is -1 (no voice playing). The last
    // audible block is around the trim end, not the mode cap.
    int lastAudibleBlock = -1;
    for (int i = 43; i < 100; ++i)
    {
        if (processOneBlock (proc, {}) > 0.01)
            lastAudibleBlock = i;
    }
    CHECK (lastAudibleBlock >= 80);
    CHECK (lastAudibleBlock <= 90);
    CHECK_NEAR (proc.getPlaybackFraction(), -1.0, 1e-9);
    CHECK (processOneBlock (proc, {}) < 1e-4);
    processOneBlock (proc, noteOff (60));
    for (int i = 0; i < 30; ++i)
        processOneBlock (proc, {});

    // 3. Clamping (Chop mode, 2 s max, 4 s file, 0.1 s minimum).
    proc.setTrimRegion (0.0, 5.0); // over the mode max
    CHECK_NEAR (proc.getTrimStartSec(), 0.0, 1e-9);
    CHECK_NEAR (proc.getTrimEndSec(), 2.0, 1e-9);
    proc.setTrimRegion (1.0, 1.05); // under the 0.1 s minimum
    CHECK_NEAR (proc.getTrimStartSec(), 1.0, 1e-9);
    CHECK_NEAR (proc.getTrimEndSec(), 1.1, 1e-9);
    proc.setTrimRegion (3.5, 5.0); // past the end of the file
    CHECK_NEAR (proc.getTrimStartSec(), 3.5, 1e-9);
    CHECK_NEAR (proc.getTrimEndSec(), 4.0, 1e-9);
    // A region running to the end of the file is stored as
    // trimEnd 0 (= to end) in the preset.
    CHECK_NEAR (proc.getCurrentPreset().trimStartSec, 3.5, 1e-9);
    CHECK_NEAR (proc.getCurrentPreset().trimEndSec, 0.0, 1e-9);
    proc.setTrimRegion (0.0, 0.0); // 0 = to end, clamped to Chop max
    CHECK_NEAR (proc.getTrimStartSec(), 0.0, 1e-9);
    CHECK_NEAR (proc.getTrimEndSec(), 2.0, 1e-9);

    // 4. A mode switch shrinks an over-long region. Note allows
    // 10 s, so [0, 4] (the whole file) is fine there; switching
    // to Chop (2 s) via the UI path shrinks it from the end.
    proc.applyModeDefaults (2); // Note
    proc.setTrimRegion (0.0, 8.0);
    CHECK_NEAR (proc.getTrimEndSec(), 4.0, 1e-9);
    proc.applyModeDefaults (0); // Chop
    CHECK_NEAR (proc.getTrimStartSec(), 0.0, 1e-9);
    CHECK_NEAR (proc.getTrimEndSec(), 2.0, 1e-9);

    // 5. The trim round-trips through preset JSON, including
    // the trimEnd 0 (= to end) convention.
    {
        Phraze::Preset p;
        p.trimStartSec = 1.25;
        p.trimEndSec = 3.5;
        Phraze::Preset back;
        CHECK (Phraze::Preset::fromJson (p.toJson(), back));
        CHECK_NEAR (back.trimStartSec, 1.25, 1e-9);
        CHECK_NEAR (back.trimEndSec, 3.5, 1e-9);
    }
    {
        Phraze::Preset p;
        p.trimStartSec = 0.5;
        p.trimEndSec = 0.0;
        Phraze::Preset back;
        CHECK (Phraze::Preset::fromJson (p.toJson(), back));
        CHECK_NEAR (back.trimStartSec, 0.5, 1e-9);
        CHECK_NEAR (back.trimEndSec, 0.0, 1e-9);
    }

    // 6. Moving the trim while a note is held takes effect
    // without re-loading: the voice stops at the NEW end.
    proc.applyPreset (preset); // back to [1.0, 2.0], Chop
    CHECK (proc.waitForSampleLoad());
    processOneBlock (proc, noteOn (60));
    for (int i = 0; i < 20; ++i)
        processOneBlock (proc, {});
    CHECK (proc.getPlaybackFraction() > 0.0);
    proc.setTrimRegion (1.0, 1.2); // shrink the end to 1.2 s
    int audibleAfterShrink = 0;
    for (int i = 0; i < 40; ++i)
        if (processOneBlock (proc, {}) > 0.01)
            ++audibleAfterShrink;
    // The voice had ~0.2 s left (1.2 - 1.0 minus the ~0.23 s
    // already played), so only a few more blocks are audible.
    CHECK (audibleAfterShrink <= 20);
    CHECK_NEAR (proc.getPlaybackFraction(), -1.0, 1e-9);
    processOneBlock (proc, noteOff (60));
    for (int i = 0; i < 30; ++i)
        processOneBlock (proc, {});

    // 7. Moving the trim START while a note is held does not
    // move the playhead (Greptile P2 fix): the voice keeps
    // reading from the start it began at, so the playhead must
    // be measured from that saved start, not the current trim
    // start — otherwise it jumps when the start moves.
    proc.applyPreset (preset); // back to [1.0, 2.0], Chop
    CHECK (proc.waitForSampleLoad());
    processOneBlock (proc, noteOn (60));
    for (int i = 0; i < 42; ++i)
        processOneBlock (proc, {});
    CHECK_NEAR (proc.getPlaybackFraction(), 0.375, 0.03);
    proc.setTrimRegion (1.5, 2.0); // move the start; the voice keeps playing from 1.0
    for (int i = 0; i < 22; ++i)
        processOneBlock (proc, {});
    // Played ~0.75 s from the 1.0 s start: (1.0 + 0.75) / 4 =
    // 0.4375. With the bug it would read (1.5 + 0.75) / 4 =
    // 0.5625.
    CHECK_NEAR (proc.getPlaybackFraction(), 0.4375, 0.03);
    processOneBlock (proc, noteOff (60));
    for (int i = 0; i < 30; ++i)
        processOneBlock (proc, {});

    // 8. Extending the trim while a note is held (during the
    // shifter's flush phase) does not insert silence (Greptile
    // P2 fix): the voice fed zeros past the old trim end, and
    // those zeros were already queued in the shifter when the
    // trim extended, coming out as a silence hole that cut off
    // the later audio. The voice now feeds the file's real
    // continuation past the trim end, so the extension is
    // seamless.
    {
        Phraze::Preset p2;
        p2.name = "TrimExtendTest";
        p2.mode = Phraze::Mode::Note; // 10 s cap
        p2.sample = "samples/test-C3.wav";
        p2.rootNote = 60;
        p2.trimStartSec = 0.0;
        p2.trimEndSec = 0.5;
        p2.voiceDb = 0.0f;
        p2.dryDb = -60.0f;
        p2.reverbDb = -60.0f;
        p2.delayMix = 0.0f;
        p2.formant = 0.0f;
        p2.slicesEnabled = false; // lazy slicing would map keys to 0.5 s slices, not the whole trim — this test measures the trim, not the slices
        p2.glideMs = 0.0f;
        proc.applyPreset (p2);
        CHECK (proc.waitForSampleLoad());
        CHECK_NEAR (proc.getTrimEndSec(), 0.5, 1e-9);

        // Play to 0.488 s (42 blocks) — inside the shifter's
        // flush phase (its input runs ~140 ms ahead of its
        // output, so the voice is already feeding past the old
        // trim end). Then extend the trim to 1.5 s.
        processOneBlock (proc, noteOn (60));
        for (int i = 0; i < 41; ++i)
            processOneBlock (proc, {});
        proc.setTrimRegion (0.0, 1.5);
        CHECK_NEAR (proc.getTrimEndSec(), 1.5, 1e-9);

        // Render to ~1.6 s. The audio must stay continuous
        // through the extension (no silence hole) and last to
        // the new trim end (~129 blocks).
        int lastAudible = -1;
        int silentBlocks = 0;
        for (int b = 42; b < 140; ++b)
        {
            const double rms = processOneBlock (proc, {});
            if (rms > 0.01)
                lastAudible = b;
            else if (b < 125)
                ++silentBlocks; // silence before the new end = a hole
        }
        std::printf ("trim extend: last audible block %d (expect ~129), silent blocks before the new end %d (expect 0)\n",
                     lastAudible, silentBlocks);
        CHECK (lastAudible >= 120 && lastAudible <= 135);
        CHECK (silentBlocks <= 1);
        processOneBlock (proc, noteOff (60));
        for (int i = 0; i < 30; ++i)
            processOneBlock (proc, {});
    }

    proc.releaseResources();
    if (props != nullptr)
        props->setValue ("soundbankPath", previousPath);
    tempBank.deleteRecursively();
    std::printf ("waveform trim: voice starts/stops at the trim, clamps, mode switch and JSON round-trip OK\n");
}
