// Audit round 2 tests (user's code audit, 2026-11-28): one test
// per observable behaviour change. Items with no observable
// behaviour change (pure performance: B6 per-block shift, B7 dry
// skip, B9 formant smoothing steady-state, B10 delay wrap) are
// covered by the existing render/formant tests passing
// unchanged, and are noted in the audit report instead.
#include "test_harness.h"
#include "PluginProcessor.h"
#include "PhrazeVoice.h"
#include "PhrazeKeyboard.h"
#include "SampleImporter.h"
#include "SoundbankManager.h"
#include "PresetManager.h"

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

    double maxAbsOf (const juce::AudioBuffer<float>& buffer)
    {
        double peak = 0.0;
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            for (int i = 0; i < buffer.getNumSamples(); ++i)
                peak = juce::jmax (peak, (double) std::abs (buffer.getSample (ch, i)));
        return peak;
    }

    // Largest sample-to-sample step in a block: a hard cut shows
    // up here even when the RMS looks fine.
    double maxStepOf (const juce::AudioBuffer<float>& buffer)
    {
        double step = 0.0;
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            for (int i = 1; i < buffer.getNumSamples(); ++i)
                step = juce::jmax (step, (double) std::abs (buffer.getSample (ch, i)
                                                            - buffer.getSample (ch, i - 1)));
        return step;
    }

    bool isFiniteBuffer (const juce::AudioBuffer<float>& buffer)
    {
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            for (int i = 0; i < buffer.getNumSamples(); ++i)
                if (! std::isfinite (buffer.getSample (ch, i)))
                    return false;
        return true;
    }

    juce::AudioBuffer<float> processBlock (PhrazeAudioProcessor& proc, const juce::MidiBuffer& midi)
    {
        juce::AudioBuffer<float> buffer (2, 512);
        buffer.clear();
        juce::MidiBuffer messages = midi;
        proc.processBlock (buffer, messages);
        return buffer;
    }

    juce::MidiBuffer noteOn (int note, float velocity = 0.9f, int sampleOffset = 0)
    {
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, note, velocity), sampleOffset);
        return midi;
    }

    juce::MidiBuffer noteOff (int note, int sampleOffset = 0)
    {
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOff (1, note), sampleOffset);
        return midi;
    }

    void writeSineWav (const juce::File& file, double freq, float amplitude = 0.5f,
                       double seconds = 1.0, double sampleRate = 44100.0)
    {
        const int numSamples = (int) (seconds * sampleRate);
        juce::AudioBuffer<float> sine (2, numSamples);
        for (int i = 0; i < numSamples; ++i)
        {
            const float s = amplitude * std::sin (2.0f * juce::MathConstants<float>::pi
                                                  * (float) freq * (float) i / (float) sampleRate);
            sine.setSample (0, i, s);
            sine.setSample (1, i, s);
        }
        juce::WavAudioFormat wav;
        auto* stream = new juce::FileOutputStream (file);
        // createWriterFor does NOT check whether the stream
        // opened: a file Windows refuses to create (e.g. "*"
        // in the name) still yields a non-null writer whose
        // writes go nowhere, and the failure only surfaces
        // downstream. Fail loudly here instead.
        CHECK (! stream->failedToOpen());
        std::unique_ptr<juce::AudioFormatWriter> writer (
            wav.createWriterFor (stream, sampleRate, 2, 24, {}, 0));
        CHECK (writer != nullptr);
        if (writer != nullptr)
            writer->writeFromAudioSampleBuffer (sine, 0, numSamples);
    }

    double estimateFreq (const std::vector<float>& audio, int fromSample,
                         int toSample, double sampleRate)
    {
        int crossings = 0;
        for (int i = fromSample + 1; i < toSample && i < (int) audio.size(); ++i)
            if ((audio[i - 1] < 0.0f) != (audio[i] < 0.0f))
                ++crossings;
        const double seconds = (toSample - fromSample) / sampleRate;
        return seconds > 0.0 ? (crossings / 2.0) / seconds : 0.0;
    }

    Phraze::Preset makePreset (const juce::String& sample, int rootNote, Phraze::Mode mode)
    {
        Phraze::Preset preset;
        preset.name = "Audit";
        preset.mode = mode;
        preset.sample = sample;
        preset.rootNote = rootNote;
        preset.voiceDb = 0.0f;
        preset.dryDb = -60.0f;    // dry path off unless a test says otherwise
        preset.reverbDb = -60.0f; // reverb return off
        preset.delayMix = 0.0f;   // delay return off
        preset.formant = 0.0f;    // formant filter bypassed
        preset.glideMs = 0.0f;
        preset.slicesEnabled = false; // these tests measure the voice/trim, not the lazy slices
        Phraze::modeDefaultAttackRelease (mode, preset.attackMs, preset.releaseMs);
        return preset;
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

    // A4: a normal-level render must not engage the limiter at
    // all — the gain stays at unity and the peak is the voice's
    // own level, not a clamped one.
    void testLimiterNormalRenderUnchanged (PhrazeAudioProcessor& proc)
    {
        auto preset = makePreset ("samples/sine-440.wav", 60, Phraze::Mode::Chop);
        proc.applyPreset (preset);
        CHECK (proc.waitForSampleLoad());
        CHECK (proc.getLimiterGain() == 1.0f);

        double peak = 0.0;
        processBlock (proc, noteOn (60));
        for (int i = 0; i < 30; ++i)
            peak = juce::jmax (peak, maxAbsOf (processBlock (proc, {})));

        std::printf ("limiter normal: peak %.4f, gain %.4f\n", peak, proc.getLimiterGain());
        CHECK (peak > 0.3 && peak < 0.6); // the 0.5 sine, not a clamped one
        CHECK (proc.getLimiterGain() == 1.0f);
        processBlock (proc, noteOff (60));
        for (int i = 0; i < 30; ++i)
            processBlock (proc, {});
    }

    // A4: a hot render (loud sample + dry + a 3-voice chord)
    // must be clamped at the limiter ceiling, and the gain must
    // recover to unity once the sound stops.
    void testLimiterClampsHotRender (PhrazeAudioProcessor& proc)
    {
        auto preset = makePreset ("samples/sine-440-loud.wav", 60, Phraze::Mode::Chord);
        preset.dryDb = 0.0f; // dry path on too: ~5.7 peak pre-limiter
        proc.applyPreset (preset);
        CHECK (proc.waitForSampleLoad());

        double peak = 0.0;
        processBlock (proc, noteOn (60));
        for (int i = 0; i < 30; ++i)
            peak = juce::jmax (peak, maxAbsOf (processBlock (proc, {})));

        const float gainWhileHot = proc.getLimiterGain();
        std::printf ("limiter hot: peak %.4f, gain %.4f\n", peak, gainWhileHot);
        CHECK (peak <= 0.99);
        CHECK (gainWhileHot < 1.0f);

        processBlock (proc, noteOff (60));
        for (int i = 0; i < 40; ++i)
            processBlock (proc, {});
        CHECK (proc.getLimiterGain() > 0.95f);
    }

    // A3: the Chop choke must not cut the old note dead — the
    // output in the block after the choke has no hard step.
    // An instant cut would step by up to the old note's level
    // (~0.5); the 4 ms release keeps the step at the signal's
    // own slope (~0.02).
    void testChokeFastRelease (PhrazeAudioProcessor& proc)
    {
        auto preset = makePreset ("samples/sine-220.wav", 60, Phraze::Mode::Chop);
        proc.applyPreset (preset);
        CHECK (proc.waitForSampleLoad());

        processBlock (proc, noteOn (60));
        for (int i = 0; i < 30; ++i)
            processBlock (proc, {});

        double step = 0.0;
        step = juce::jmax (step, maxStepOf (processBlock (proc, noteOn (62))));
        for (int i = 0; i < 2; ++i)
            step = juce::jmax (step, maxStepOf (processBlock (proc, {})));

        std::printf ("choke: max step after choke %.4f\n", step);
        CHECK (step < 0.05);
        processBlock (proc, noteOff (62));
        for (int i = 0; i < 30; ++i)
            processBlock (proc, {});
    }

    // A2: the filter-cutoff parameter has skew 5.0 (midpoint
    // ~644 Hz, not 10 kHz); at the top of the range the lowpass
    // is bypassed, so a 10 kHz sine passes at full level, while
    // a 10 kHz cutoff attenuates it by ~3 dB; and at a 32 kHz
    // sample rate the 20 kHz cutoff is clamped to Nyquist
    // instead of asserting in makeLowPass.
    void testLowpassBypassSkewAndNyquistClamp (PhrazeAudioProcessor& proc,
                                               const juce::File& tempBank)
    {
        auto* cutoff = proc.apvts.getParameter ("filterCutoff");
        CHECK (cutoff != nullptr);
        if (cutoff == nullptr)
            return;
        const auto& range = cutoff->getNormalisableRange();
        CHECK_NEAR (range.convertFrom0to1 (0.5f), 644.4, 10.0);
        CHECK_NEAR (range.convertFrom0to1 (0.0f), 20.0, 0.1);
        CHECK_NEAR (range.convertFrom0to1 (1.0f), 20000.0, 0.1);

        // The filter is a 2nd-order Butterworth (-3 dB at the
        // cutoff), so a sine at the cutoff should read ~0.707 of
        // the open level. The test uses a 1 kHz sine, not 10 kHz:
        // the pitch shifter spreads a 10 kHz sine's spectrum
        // (its STFT sidebands pass the filter at full level),
        // which pushes the measured ratio to 0.87 at 10 kHz.
        // At 1 kHz the shifter is clean and the ratio is 0.707.
        auto preset = makePreset ("samples/sine-1k.wav", 60, Phraze::Mode::Note);
        proc.applyPreset (preset);
        CHECK (proc.waitForSampleLoad());

        auto renderSteadyRms = [&proc] (float cutoffHz)
        {
            auto* param = proc.apvts.getParameter ("filterCutoff");
            param->setValueNotifyingHost (param->getNormalisableRange().convertTo0to1 (cutoffHz));
            processBlock (proc, noteOn (60));
            for (int i = 0; i < 40; ++i)
                processBlock (proc, {});
            double sum = 0.0;
            int count = 0;
            for (int i = 0; i < 20; ++i)
            {
                const auto block = processBlock (proc, {});
                for (int ch = 0; ch < block.getNumChannels(); ++ch)
                    for (int s = 0; s < block.getNumSamples(); ++s)
                    {
                        sum += (double) block.getSample (ch, s) * block.getSample (ch, s);
                        ++count;
                    }
            }
            processBlock (proc, noteOff (60));
            // Wait out the full 500 ms Note release (plus margin)
            // before the next render, or the first note's tail
            // contaminates the second measurement.
            for (int i = 0; i < 80; ++i)
                processBlock (proc, {});
            return std::sqrt (sum / juce::jmax (1, count));
        };

        // The ratio check below is also the regression test for
        // the mono-filter bug (audit A2, 2026-11-28): a single
        // juce::dsp::IIR::Filter on a stereo block only filters
        // the left channel, which reads 0.866 (sqrt((0.5+1)/2))
        // instead of 0.707 and fails the 0.6-0.8 band.
        const double rmsOpen = renderSteadyRms (20000.0f);
        const double rms1k = renderSteadyRms (1000.0f);
        std::printf ("lowpass: RMS open %.4f, at 1k %.4f (ratio %.3f)\n",
                     rmsOpen, rms1k, rms1k / juce::jmax (1e-9, rmsOpen));
        CHECK (rmsOpen > 0.15); // the signal is there, unattenuated
        CHECK (rms1k / juce::jmax (1e-9, rmsOpen) > 0.6
               && rms1k / juce::jmax (1e-9, rmsOpen) < 0.8); // ~3 dB at the cutoff

        // Nyquist clamp: 20 kHz cutoff at a 32 kHz rate must
        // render finite, non-silent audio, not trip makeLowPass.
        PhrazeAudioProcessor proc32;
        proc32.getSoundbank().setSoundbankPath (tempBank);
        proc32.prepareToPlay (32000.0, 512);
        proc32.applyPreset (preset);
        CHECK (proc32.waitForSampleLoad());
        bool finite = true;
        double peak = 0.0;
        processBlock (proc32, noteOn (60));
        for (int i = 0; i < 20; ++i)
        {
            const auto block = processBlock (proc32, {});
            finite = finite && isFiniteBuffer (block);
            peak = juce::jmax (peak, maxAbsOf (block));
        }
        CHECK (finite);
        CHECK (peak > 0.05);
    }

    // A5: the reported tail must cover the measured reverb tail
    // (time from note-off until the output is below -60 dBFS).
    void testTailLength (PhrazeAudioProcessor& proc)
    {
        CHECK (proc.getTailLengthSeconds() >= 4.0);
        auto preset = makePreset ("samples/sine-440.wav", 60, Phraze::Mode::Note);
        preset.reverbDb = 0.0f; // Hall reverb at full return
        proc.applyPreset (preset);
        CHECK (proc.waitForSampleLoad());

        processBlock (proc, noteOn (60));
        for (int i = 0; i < 60; ++i)
            processBlock (proc, {});
        processBlock (proc, noteOff (60));

        double tailSec = -1.0;
        for (int block = 0; block < 520; ++block) // 6 s max
        {
            if (rmsOf (processBlock (proc, {})) < 1e-3)
            {
                tailSec = (block + 1) * 512.0 / 44100.0;
                break;
            }
        }
        std::printf ("tail: measured %.2f s, reported %.1f s\n",
                     tailSec, proc.getTailLengthSeconds());
        CHECK (tailSec > 0.0); // it did decay within the window
        CHECK (tailSec < proc.getTailLengthSeconds());
    }

    // B12: the active-note bitmask matches the notes that are
    // sounding, without building a std::set.
    void testActiveNotesBitmask (PhrazeAudioProcessor& proc)
    {
        auto preset = makePreset ("samples/sine-440.wav", 60, Phraze::Mode::Note);
        proc.applyPreset (preset);
        CHECK (proc.waitForSampleLoad());

        auto mask = proc.getActiveNotesBitmask();
        CHECK (mask[0] == 0 && mask[1] == 0);
        processBlock (proc, noteOn (60));
        mask = proc.getActiveNotesBitmask();
        CHECK (mask[0] == (1ULL << 60) && mask[1] == 0);
        processBlock (proc, noteOn (72));
        mask = proc.getActiveNotesBitmask();
        CHECK (mask[0] == (1ULL << 60) && mask[1] == (1ULL << 8));
        processBlock (proc, noteOff (60));
        mask = proc.getActiveNotesBitmask();
        CHECK (mask[0] == 0 && mask[1] == (1ULL << 8));
        processBlock (proc, noteOff (72));
        mask = proc.getActiveNotesBitmask();
        CHECK (mask[0] == 0 && mask[1] == 0);
    }

    // B13: switching presets mid-load discards the stale
    // result — the sample that ends up playing is the second
    // preset's (440 Hz), not the first's (220 Hz).
    void testAsyncLoadStaleDiscard (PhrazeAudioProcessor& proc)
    {
        proc.setSampleLoadTestDelayMs (400);
        auto presetA = makePreset ("samples/sine-220.wav", 60, Phraze::Mode::Chop);
        presetA.slicesEnabled = false;
        auto presetB = makePreset ("samples/sine-440.wav", 60, Phraze::Mode::Chop);
        presetB.slicesEnabled = false;
        proc.applyPreset (presetA);
        proc.applyPreset (presetB); // before A's load finishes
        CHECK (proc.waitForSampleLoad());
        proc.setSampleLoadTestDelayMs (0);

        std::vector<float> audio;
        processBlock (proc, noteOn (60));
        for (int i = 0; i < 60; ++i)
        {
            const auto block = processBlock (proc, {});
            for (int s = 0; s < block.getNumSamples(); ++s)
                audio.push_back (0.5f * (block.getSample (0, s) + block.getSample (1, s)));
        }
        const double freq = estimateFreq (audio, 4410, 22050, 44100.0);
        std::printf ("stale load: rendered %.1f Hz (expect 440, not 220)\n", freq);
        CHECK (freq > 400.0 && freq < 480.0);
        processBlock (proc, noteOff (60));
        for (int i = 0; i < 30; ++i)
            processBlock (proc, {});
    }

    // B13: a project saved with an embedded sample reloads it
    // off-thread even when the soundbank has no copy of it.
    void testAsyncEmbeddedState (PhrazeAudioProcessor& proc, const juce::File& tempBank)
    {
        auto preset = makePreset ("samples/sine-440.wav", 60, Phraze::Mode::Chop);
        proc.applyPreset (preset);
        CHECK (proc.waitForSampleLoad());
        juce::MemoryBlock state;
        proc.getStateInformation (state);
        CHECK (state.getSize() > 100000); // the embedded WAV is in there

        PhrazeAudioProcessor proc2;
        const juce::File emptyBank = tempBank.getParentDirectory()
            .getChildFile ("PhrazeTests-AuditRound2-Empty");
        emptyBank.deleteRecursively();
        emptyBank.createDirectory();
        proc2.getSoundbank().setSoundbankPath (emptyBank);
        proc2.getSoundbank().ensureLayout();
        proc2.prepareToPlay (44100.0, 512);
        proc2.setStateInformation (state.getData(), (int) state.getSize());
        CHECK (proc2.waitForSampleLoad());
        CHECK (proc2.hasSample());
        processBlock (proc2, noteOn (60));
        double rms = 0.0;
        for (int i = 0; i < 10; ++i)
            rms = juce::jmax (rms, rmsOf (processBlock (proc2, {})));
        CHECK (rms > 0.01); // the embedded sample plays, no soundbank copy needed
        processBlock (proc2, noteOff (60));
        for (int i = 0; i < 30; ++i)
            processBlock (proc2, {});
        emptyBank.deleteRecursively();
    }

    // C15: Catmull-Rom interpolation of a 3 kHz sine at 44.1 kHz
    // stays within 0.5% of the true value at every fractional
    // position; linear interpolation is ~2.3% off at this
    // frequency, so the check rejects the old code.
    void testCatmullRomImaging()
    {
        const int numSamples = 44100;
        std::vector<float> sine ((size_t) numSamples);
        for (int i = 0; i < numSamples; ++i)
            sine[(size_t) i] = std::sin (2.0 * juce::MathConstants<double>::pi
                                         * 3000.0 * i / 44100.0);

        double catmullMaxErr = 0.0, linearMaxErr = 0.0;
        for (int i = 2; i < numSamples - 3; ++i)
        {
            const float frac = 0.37f; // a non-integer position
            const double pos = i + frac;
            const double truth = std::sin (2.0 * juce::MathConstants<double>::pi
                                           * 3000.0 * pos / 44100.0);
            const double catmull = PhrazeVoice::catmullRomSample (sine.data(), i, numSamples - 1, frac);
            const double linear = sine[(size_t) i] * (1.0 - frac) + sine[(size_t) i + 1] * frac;
            catmullMaxErr = juce::jmax (catmullMaxErr, std::abs (catmull - truth));
            linearMaxErr = juce::jmax (linearMaxErr, std::abs (linear - truth));
        }
        std::printf ("catmull-rom: max err %.5f, linear max err %.5f\n", catmullMaxErr, linearMaxErr);
        CHECK (catmullMaxErr < 0.005);
        CHECK (linearMaxErr > 0.01); // the check discriminates
    }

    // C16: stealing a voice must not cut the old note dead.
    // The loud note (72, played first, neither lowest nor
    // highest) is the one JUCE steals for the 33rd note; its
    // cut would step by up to ~0.5, the 3 ms crossfade keeps
    // the step at the signal's own slope.
    void testStealCrossfade (PhrazeAudioProcessor& proc)
    {
        auto preset = makePreset ("samples/sine-220.wav", 60, Phraze::Mode::Note);
        proc.applyPreset (preset);
        CHECK (proc.waitForSampleLoad());

        juce::MidiBuffer all;
        all.addEvent (juce::MidiMessage::noteOn (1, 72, 1.0f), 0); // loud, stolen
        for (int note = 60; note <= 71; ++note)
            all.addEvent (juce::MidiMessage::noteOn (1, note, 0.05f), 0);
        for (int note = 73; note <= 91; ++note)
            all.addEvent (juce::MidiMessage::noteOn (1, note, 0.05f), 0);
        processBlock (proc, all);
        for (int i = 0; i < 30; ++i)
            processBlock (proc, {});

        double steadyStep = 0.0;
        for (int i = 0; i < 5; ++i)
            steadyStep = juce::jmax (steadyStep, maxStepOf (processBlock (proc, {})));

        double stealStep = 0.0;
        stealStep = juce::jmax (stealStep, maxStepOf (processBlock (proc, noteOn (92, 0.5f))));
        stealStep = juce::jmax (stealStep, maxStepOf (processBlock (proc, {})));

        std::printf ("steal: steady step %.4f, steal step %.4f\n", steadyStep, stealStep);
        CHECK (steadyStep > 0.005); // the loud note is really sounding
        CHECK (stealStep < 3.0 * steadyStep);

        juce::MidiBuffer offs;
        for (int note = 60; note <= 92; ++note)
            offs.addEvent (juce::MidiMessage::noteOff (1, note), 0);
        processBlock (proc, offs);
        for (int i = 0; i < 40; ++i)
            processBlock (proc, {});
    }

    // C17: glide is tracked at processor level, so a note on a
    // FRESH voice still slides from the previous note's pitch.
    // The first note is quiet (so it does not dominate the
    // frequency estimate) and stays held, forcing the second
    // note onto a different voice; the second note is loud and
    // its first 150 ms must still be well below its target
    // pitch (330 Hz) — a per-voice glide would start at 330.
    void testGlideProcessorLevel (PhrazeAudioProcessor& proc)
    {
        auto preset = makePreset ("samples/sine-220.wav", 60, Phraze::Mode::Note);
        preset.glideMs = 200.0f;
        proc.applyPreset (preset);
        CHECK (proc.waitForSampleLoad());

        processBlock (proc, noteOn (60, 0.1f));
        for (int i = 0; i < 30; ++i)
            processBlock (proc, {});

        std::vector<float> audio;
        processBlock (proc, noteOn (64, 1.0f));
        for (int i = 0; i < 18; ++i) // ~210 ms
        {
            const auto block = processBlock (proc, {});
            for (int s = 0; s < block.getNumSamples(); ++s)
                audio.push_back (0.5f * (block.getSample (0, s) + block.getSample (1, s)));
        }
        // Skip the first 50 ms (shifter priming + attack), then
        // estimate over 50-200 ms of the glide: ~250 Hz, not 330.
        const double freq = estimateFreq (audio, 2205, 8820, 44100.0);
        std::printf ("glide: early freq %.1f Hz (expect ~250, not 330)\n", freq);
        CHECK (freq > 200.0 && freq < 300.0);
        processBlock (proc, noteOff (60));
        processBlock (proc, noteOff (64));
        for (int i = 0; i < 40; ++i)
            processBlock (proc, {});
    }

    // D27: destroying the keyboard mid-hold releases the note.
    void testKeyboardDestructorReleasesNote()
    {
        std::vector<int> noteOns, noteOffs;
        {
            PhrazeKeyboard keyboard;
            keyboard.setBounds (0, 0, 1200, 100);
            keyboard.setMidiCallback ([&noteOns, &noteOffs] (const juce::MidiMessage& m)
            {
                if (m.isNoteOn())
                    noteOns.push_back (m.getNoteNumber());
                else if (m.isNoteOff())
                    noteOffs.push_back (m.getNoteNumber());
            });

            const auto bounds = keyboard.keyBoundsForNote (60);
            const juce::Point<float> centre (bounds.getCentreX(), bounds.getCentreY());
            const auto now = juce::Time::getCurrentTime();
            juce::MouseEvent e (juce::Desktop::getInstance().getMainMouseSource(),
                                centre, juce::ModifierKeys(), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                &keyboard, &keyboard, now, centre, now, 1, false);
            keyboard.mouseDown (e);
            CHECK (noteOns.size() == 1 && noteOns[0] == 60);
            CHECK (noteOffs.empty());
        } // keyboard destroyed here, mid-hold
        CHECK (noteOffs.size() == 1 && noteOffs[0] == 60);
    }

    // D18: deleting a preset moves it to the Trash — the file
    // leaves the soundbank and the library no longer lists it.
    // The bank lives under the home directory, not /tmp: on
    // Linux, trashing a file off a tmpfs mount is unsupported
    // ("Trashing on system internal mounts is not supported"),
    // so a /tmp bank would fail the move for environmental
    // reasons, not because the code is wrong. On Linux the test
    // also proves the file is actually in the freedesktop trash
    // (not just gone) and cleans it out again.
    void testDeletePresetMovesToTrash()
    {
        const juce::File bankDir = juce::File::getSpecialLocation (juce::File::userHomeDirectory)
                                       .getChildFile ("PhrazeTests-TrashBank");
        bankDir.deleteRecursively();
        bankDir.createDirectory();

        PhrazeAudioProcessor proc;
        auto* props = proc.getProperties();
        const juce::String previousPath = props != nullptr ? props->getValue ("soundbankPath") : juce::String();
        proc.getSoundbank().setSoundbankPath (bankDir);
        proc.getSoundbank().ensureLayout();
        writeSineWav (bankDir.getChildFile ("samples").getChildFile ("sine-440.wav"), 440.0);
        proc.prepareToPlay (44100.0, 512);

        auto preset = makePreset ("samples/sine-440.wav", 60, Phraze::Mode::Chop);
        preset.name = "AuditDeleteMe";
        const juce::File written = proc.getPresets().savePreset (preset, false);
        CHECK (written.existsAsFile());
        proc.getPresets().rescan();

        int index = -1;
        const auto& entries = proc.getPresets().getEntries();
        for (int i = 0; i < (int) entries.size(); ++i)
            if (entries[(size_t) i].file == written)
                index = i;
        CHECK (index >= 0);
        if (index < 0)
        {
            restoreBank (proc, previousPath);
            bankDir.deleteRecursively();
            return;
        }

        CHECK (proc.getPresets().deletePresetAtIndex (index));
        CHECK (! written.existsAsFile());
        proc.getPresets().rescan();
        bool stillListed = false;
        for (const auto& entry : proc.getPresets().getEntries())
            if (entry.file == written)
                stillListed = true;
        CHECK (! stillListed);

#if JUCE_LINUX
        const auto trashFiles = juce::File::getSpecialLocation (juce::File::userHomeDirectory)
                                    .getChildFile (".local/share/Trash/files");
        bool inTrash = false;
        for (const auto& f : trashFiles.findChildFiles (juce::File::findFiles, false, "AuditDeleteMe*"))
        {
            inTrash = true;
            f.deleteFile();
        }
        CHECK (inTrash);
#endif

        restoreBank (proc, previousPath);
        bankDir.deleteRecursively();
    }

    // D28: resolveSample rejects path traversal and absolute
    // paths outside the soundbank, and still resolves a normal
    // relative path.
    void testResolveSampleRejectsTraversal (PhrazeAudioProcessor& proc)
    {
        const auto& bank = proc.getSoundbank();
        const juce::File presetFile = bank.getPresetsFolder().getChildFile ("x.json");
        CHECK (! bank.resolveSample ("../escape.wav", presetFile).existsAsFile());
        CHECK (! bank.resolveSample ("samples/../../escape.wav", presetFile).existsAsFile());
        CHECK (! bank.resolveSample ("/etc/passwd", presetFile).existsAsFile());
        CHECK (! bank.resolveSample ("", presetFile).existsAsFile());
        CHECK (bank.resolveSample ("samples/sine-440.wav", presetFile).existsAsFile());
        // A ".." inside a plain filename is fine (not a segment).
        const juce::File dotted = bank.getSamplesFolder().getChildFile ("a..b.wav");
        writeSineWav (dotted, 440.0);
        CHECK (bank.resolveSample ("samples/a..b.wav", presetFile).existsAsFile());
        dotted.deleteFile();
    }

    // D20: extractRegion clamps start/end to the buffer, and a
    // degenerate region yields an empty buffer.
    void testExtractRegionClamps()
    {
        juce::AudioBuffer<float> buffer (2, 100);
        for (int i = 0; i < 100; ++i)
        {
            buffer.setSample (0, i, (float) i);
            buffer.setSample (1, i, (float) i);
        }
        const auto clamped = SampleImporter::extractRegion (buffer, 44100.0, -1.0, 10.0);
        CHECK (clamped.getNumSamples() == 100);
        // The 5 ms fades cover the first/last 50 samples (fade =
        // min(220, 50)): sample 0 is faded to 0, sample 50 keeps
        // gain 49/50, so its value is 50 * 49/50 = 49.
        CHECK_NEAR (clamped.getSample (0, 0), 0.0, 1e-9);
        CHECK_NEAR (clamped.getSample (0, 50), 49.0, 1e-9);
        const auto degenerate = SampleImporter::extractRegion (buffer, 44100.0, 0.005, 0.001);
        CHECK (degenerate.getNumSamples() == 0);
        const auto pastEnd = SampleImporter::extractRegion (buffer, 44100.0, 0.1, 0.2);
        CHECK (pastEnd.getNumSamples() == 0);
    }

    // D25: sample files sort case-insensitively.
    void testCaseInsensitiveSort (PhrazeAudioProcessor& proc)
    {
        const auto samplesDir = proc.getSoundbank().getSamplesFolder();
        writeSineWav (samplesDir.getChildFile ("banana.wav"), 440.0);
        writeSineWav (samplesDir.getChildFile ("Apple.wav"), 440.0);
        writeSineWav (samplesDir.getChildFile ("cherry.wav"), 440.0);

        const auto files = proc.getSoundbank().listSampleFiles();
        int apple = -1, banana = -1, cherry = -1;
        for (int i = 0; i < (int) files.size(); ++i)
        {
            if (files[(size_t) i].getFileName() == "Apple.wav") apple = i;
            if (files[(size_t) i].getFileName() == "banana.wav") banana = i;
            if (files[(size_t) i].getFileName() == "cherry.wav") cherry = i;
        }
        CHECK (apple >= 0 && banana >= 0 && cherry >= 0);
        CHECK (apple < banana && banana < cherry);
    }

    // D24: a source name that is all illegal characters falls
    // back to "Sample" instead of writing a file called ".wav".
    // The fixture must strip to empty under createLegalFileName
    // ("#@,;:<>*^|?\/") yet still be a file Windows can create:
    // "*" is stripped but is illegal in a Windows filename, so
    // "***.wav" can never exist on Windows — beginImport failed
    // there because the file was never written (CI runs
    // 46217587622 + 46217937461). "#@,;^" are all stripped and
    // all legal on Windows, so this exercises the fallback on
    // every platform. ("!" is legal everywhere, so "!!!.wav"
    // would not trigger the fallback.)
    void testEmptyLegalNameFallback (PhrazeAudioProcessor& proc)
    {
        const auto weird = proc.getSoundbank().getSamplesFolder().getChildFile ("#@,;^.wav");
        writeSineWav (weird, 440.0);
        const auto result = proc.beginImport (weird);
        CHECK (result.ok);
        CHECK (proc.finishImport (0.0, 0.0, Phraze::Mode::Chop));
        CHECK (proc.getCurrentPreset().sample == "samples/Sample.wav");
        CHECK (proc.getSoundbank().getSamplesFolder().getChildFile ("Sample.wav").existsAsFile());
    }

    // D23: writeSampleWav writes a readable 24-bit WAV (temp +
    // rename) and returns an empty File for a null buffer.
    void testWriteSampleWav (PhrazeAudioProcessor& proc)
    {
        juce::AudioBuffer<float> sine (2, 44100);
        for (int i = 0; i < 44100; ++i)
        {
            const float s = 0.5f * std::sin (2.0f * juce::MathConstants<float>::pi
                                             * 440.0f * (float) i / 44100.0f);
            sine.setSample (0, i, s);
            sine.setSample (1, i, s);
        }
        auto buf = std::make_shared<const juce::AudioBuffer<float>> (std::move (sine));
        const auto written = proc.getSoundbank().writeSampleWav ("audit-write.wav", buf, 44100.0);
        CHECK (written.existsAsFile());

        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatReader> reader (
            wav.createReaderFor (new juce::FileInputStream (written), true));
        CHECK (reader != nullptr);
        if (reader != nullptr)
        {
            CHECK_NEAR (reader->sampleRate, 44100.0, 1.0);
            juce::AudioBuffer<float> back (2, (int) reader->lengthInSamples);
            reader->read (&back, 0, back.getNumSamples(), 0, true, true);
            CHECK_NEAR (back.getSample (0, 100),
                        0.5 * std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * 100.0 / 44100.0),
                        1e-4);
        }
        CHECK (proc.getSoundbank().writeSampleWav ("null.wav", nullptr, 44100.0) == juce::File());
    }

    // D22: the default soundbank is under Documents, not the
    // roaming AppData folder; a legacy AppData soundbank that
    // actually has content still wins (migration fallback).
    void testSoundbankDefaultIsDocuments()
    {
        const juce::File legacy = juce::File::getSpecialLocation (
            juce::File::userApplicationDataDirectory).getChildFile ("PHRAZE").getChildFile ("Soundbank");
        legacy.deleteRecursively(); // a leftover must not skew the test

        {
            SoundbankManager mgr (nullptr);
            std::printf ("soundbank default: %s\n", mgr.getSoundbankPath().getFullPathName().toRawUTF8());
            CHECK (mgr.getSoundbankPath().getFullPathName().contains ("Documents"));
            CHECK (mgr.getSoundbankPath().getFileName() == "Soundbank");
        }

        legacy.getChildFile ("presets").createDirectory();
        CHECK (legacy.getChildFile ("presets").getChildFile ("legacy.json").create());
        {
            SoundbankManager mgr (nullptr);
            CHECK (mgr.getSoundbankPath() == legacy);
        }
        legacy.deleteRecursively();

        // An EMPTY legacy directory does not win.
        legacy.createDirectory();
        {
            SoundbankManager mgr (nullptr);
            CHECK (mgr.getSoundbankPath().getFullPathName().contains ("Documents"));
        }
        legacy.deleteRecursively();
    }

    // B7: the dry synth is skipped when dry gain is zero, but
    // it still runs when dry is on — a voice-off / dry-on
    // render produces real audio.
    void testDrySynthStillRunsWhenNeeded (PhrazeAudioProcessor& proc)
    {
        auto preset = makePreset ("samples/sine-440.wav", 60, Phraze::Mode::Note);
        preset.voiceDb = -60.0f;
        preset.dryDb = 0.0f;
        proc.applyPreset (preset);
        CHECK (proc.waitForSampleLoad());

        processBlock (proc, noteOn (60));
        double rms = 0.0;
        for (int i = 0; i < 40; ++i)
            rms = juce::jmax (rms, rmsOf (processBlock (proc, {})));
        std::printf ("dry-only render RMS %.4f\n", rms);
        CHECK (rms > 0.1);
        processBlock (proc, noteOff (60));
        for (int i = 0; i < 40; ++i)
            processBlock (proc, {});
    }
}

    // Tune is now cents (user decision, 2026-11-28): the
    // parameter spans -1200..+1200 in 1-cent steps, and the
    // voice shifts by tune/100 semitones. +100 cents must
    // sound exactly a semitone up, +50 exactly a quarter tone.
    void testTuneInCents (PhrazeAudioProcessor& proc)
    {
        auto* tuneParam = dynamic_cast<juce::AudioParameterFloat*> (proc.apvts.getParameter ("tune"));
        CHECK (tuneParam != nullptr);
        if (tuneParam == nullptr)
            return;
        CHECK_NEAR (tuneParam->range.start, -1200.0, 1e-6);
        CHECK_NEAR (tuneParam->range.end, 1200.0, 1e-6);
        CHECK_NEAR (tuneParam->range.interval, 1.0, 1e-6);
        CHECK (tuneParam->getLabel() == "cents");
        CHECK_NEAR (tuneParam->get(), 0.0, 1e-6); // a fresh processor sits at its default
        tuneParam->setValueNotifyingHost (tuneParam->getNormalisableRange().convertTo0to1 (100.0f));
        CHECK (tuneParam->getCurrentValueAsText().contains ("cents"));

        auto preset = makePreset ("samples/sine-440.wav", 60, Phraze::Mode::Note);
        proc.applyPreset (preset);
        CHECK (proc.waitForSampleLoad());

        auto renderFreq = [&proc, tuneParam] (float tuneCents)
        {
            tuneParam->setValueNotifyingHost (tuneParam->getNormalisableRange().convertTo0to1 (tuneCents));
            std::vector<float> audio;
            for (int b = 0; b < 60; ++b)
            {
                auto block = processBlock (proc, b == 0 ? noteOn (60) : juce::MidiBuffer());
                const float* data = block.getReadPointer (0);
                audio.insert (audio.end(), data, data + 512);
            }
            const double freq = estimateFreq (audio, 8820, 26460, 44100.0);
            processBlock (proc, noteOff (60));
            for (int i = 0; i < 50; ++i)
                processBlock (proc, {});
            return freq;
        };

        const double f0 = renderFreq (0.0f);
        const double fPlus50 = renderFreq (50.0f);
        const double fPlus100 = renderFreq (100.0f);
        const double fMinus100 = renderFreq (-100.0f);
        std::printf ("tune cents: 0 -> %.1f Hz (expect 440), +50 -> %.1f (expect 452.9), +100 -> %.1f (expect 466.2), -100 -> %.1f (expect 415.3)\n",
                     f0, fPlus50, fPlus100, fMinus100);
        CHECK_NEAR (f0, 440.0, 6.0);
        CHECK_NEAR (fPlus50, 452.9, 6.0);
        CHECK_NEAR (fPlus100, 466.2, 6.0);
        CHECK_NEAR (fMinus100, 415.3, 6.0);
    }

void runAuditRound2Tests()
{
    const juce::File tempBank = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                    .getChildFile ("PhrazeTests-AuditRound2");
    tempBank.deleteRecursively();
    tempBank.createDirectory();

    PhrazeAudioProcessor proc;
    auto* props = proc.getProperties();
    const juce::String previousPath = props != nullptr ? props->getValue ("soundbankPath") : juce::String();
    proc.getSoundbank().setSoundbankPath (tempBank);
    proc.getSoundbank().ensureLayout();
    writeSineWav (tempBank.getChildFile ("samples").getChildFile ("sine-440.wav"), 440.0);
    writeSineWav (tempBank.getChildFile ("samples").getChildFile ("sine-220.wav"), 220.0);
    writeSineWav (tempBank.getChildFile ("samples").getChildFile ("sine-440-loud.wav"), 440.0, 0.95f);
    writeSineWav (tempBank.getChildFile ("samples").getChildFile ("sine-1k.wav"), 1000.0);
    writeSineWav (tempBank.getChildFile ("samples").getChildFile ("sine-10k.wav"), 10000.0);
    proc.prepareToPlay (44100.0, 512);

    testLimiterNormalRenderUnchanged (proc);
    testLimiterClampsHotRender (proc);
    testChokeFastRelease (proc);
    testLowpassBypassSkewAndNyquistClamp (proc, tempBank);
    testTailLength (proc);
    testActiveNotesBitmask (proc);
    testAsyncLoadStaleDiscard (proc);
    testAsyncEmbeddedState (proc, tempBank);
    testCatmullRomImaging();
    testStealCrossfade (proc);
    testGlideProcessorLevel (proc);
    testKeyboardDestructorReleasesNote();
    testDeletePresetMovesToTrash();
    testResolveSampleRejectsTraversal (proc);
    testExtractRegionClamps();
    testCaseInsensitiveSort (proc);
    testEmptyLegalNameFallback (proc);
    testWriteSampleWav (proc);
    testSoundbankDefaultIsDocuments();
    testDrySynthStillRunsWhenNeeded (proc);
    testTuneInCents (proc);

    restoreBank (proc, previousPath);
    tempBank.deleteRecursively();
}
