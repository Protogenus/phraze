// Pitch-shift tests: the voice changes pitch WITHOUT changing
// duration (Signalsmith Stretch). A note an octave up must
// sound at the right pitch AND last as long as the root note;
// a fifth up the same; and a chord's tones must end together.
// These tests would fail under the old varispeed resampling
// (an octave up played at 2x speed, half as long; a triad's
// tones ending at three different times).
#include "test_harness.h"
#include "PluginProcessor.h"
#include <chrono>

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
        const int numSamples = (int) sampleRate; // 1 s of 440 Hz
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

    // Render a note and record the per-block RMS plus the raw
    // audio (channel 0). Returns the last block index whose RMS
    // is above `threshold` (-1 if never audible).
    int renderNote (PhrazeAudioProcessor& proc, const juce::MidiBuffer& on,
                    int numBlocks, std::vector<float>& audioOut,
                    std::vector<double>& rmsOut, double threshold = 0.01)
    {
        audioOut.clear();
        rmsOut.clear();
        int lastAudible = -1;
        for (int b = 0; b < numBlocks; ++b)
        {
            juce::AudioBuffer<float> block (2, 512);
            block.clear();
            juce::MidiBuffer messages = (b == 0) ? on : juce::MidiBuffer();
            proc.processBlock (block, messages);
            const double rms = rmsOf (block);
            rmsOut.push_back (rms);
            if (rms > threshold)
                lastAudible = b;
            const float* data = block.getReadPointer (0);
            audioOut.insert (audioOut.end(), data, data + 512);
        }
        return lastAudible;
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

    void setMode (PhrazeAudioProcessor& proc, const char* modeName)
    {
        if (auto* param = proc.apvts.getParameter ("mode"))
            param->setValueNotifyingHost (modeName == nullptr ? 0.0f
                : (std::strcmp (modeName, "Chord") == 0 ? 0.5f
                : (std::strcmp (modeName, "Note") == 0 ? 1.0f : 0.0f)));
    }
}

void runPitchShiftTests()
{
    const juce::File tempBank = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                    .getChildFile ("PhrazeTests-PitchShift");
    tempBank.deleteRecursively();
    tempBank.createDirectory();

    PhrazeAudioProcessor proc;
    auto* props = proc.getProperties();
    const juce::String previousPath = props != nullptr ? props->getValue ("soundbankPath") : juce::String();
    proc.getSoundbank().setSoundbankPath (tempBank);
    proc.getSoundbank().ensureLayout();
    writeSineWav (tempBank.getChildFile ("samples").getChildFile ("test-C3.wav"));
    proc.prepareToPlay (44100.0, 512);

    // A 1 s 440 Hz sine rooted at C3 (60), Note mode (10 s cap,
    // so the trim is what ends the note), dry path off, no
    // reverb/delay/formant — the voice alone.
    Phraze::Preset preset;
    preset.name = "PitchShiftTest";
    preset.mode = Phraze::Mode::Note;
    preset.sample = "samples/test-C3.wav";
    preset.rootNote = 60;
    preset.key = 0; // C
    preset.voiceDb = 0.0f;
    preset.dryDb = -60.0f;
    preset.reverbDb = -60.0f;
    preset.delayMix = 0.0f;
    preset.formant = 0.0f;
    proc.applyPreset (preset);
    CHECK (proc.hasSample());
    setMode (proc, "Note");

    std::vector<float> audio;
    std::vector<double> rms;
    int lastAudible = -1;

    // 1. Root note (60): 440 Hz, audible for the full 1 s trim
    // (44100 samples = 86.1 blocks of 512).
    lastAudible = renderNote (proc, noteOn (60), 120, audio, rms);
    const double rootFreq = estimateFreq (audio, 4410, 22050, 44100.0);
    std::printf ("pitch shift: root 60 -> %.1f Hz (expect 440), last audible block %d (expect ~86)\n",
                 rootFreq, lastAudible);
    CHECK (rootFreq > 400.0 && rootFreq < 480.0);
    CHECK (lastAudible >= 80 && lastAudible <= 95);
    const int rootLastAudible = lastAudible;

    // 2. Octave up (72): 880 Hz, and the SAME duration as the
    // root. Varispeed would give 880 Hz but end at ~43 blocks
    // (half the trim, 2x speed).
    lastAudible = renderNote (proc, noteOn (72), 120, audio, rms);
    const double octaveFreq = estimateFreq (audio, 4410, 22050, 44100.0);
    std::printf ("pitch shift: octave 72 -> %.1f Hz (expect 880), last audible block %d (expect ~86, same as root)\n",
                 octaveFreq, lastAudible);
    CHECK (octaveFreq > 800.0 && octaveFreq < 960.0);
    CHECK (lastAudible >= 80 && lastAudible <= 95);
    CHECK (std::abs (lastAudible - rootLastAudible) <= 4);

    // 3. Fifth up (67): ~659 Hz, same duration as the root.
    // Varispeed would end at ~57 blocks (1/1.498 of the trim).
    lastAudible = renderNote (proc, noteOn (67), 120, audio, rms);
    const double fifthFreq = estimateFreq (audio, 4410, 22050, 44100.0);
    std::printf ("pitch shift: fifth 67 -> %.1f Hz (expect 659), last audible block %d (expect ~86, same as root)\n",
                 fifthFreq, lastAudible);
    CHECK (fifthFreq > 600.0 && fifthFreq < 720.0);
    CHECK (lastAudible >= 80 && lastAudible <= 95);
    CHECK (std::abs (lastAudible - rootLastAudible) <= 4);

    // 4. Chord mode: a C triad (60, 64, 67) must end together.
    // Varispeed ends the tones at 1.00 s (C), 0.79 s (E) and
    // 0.67 s (G), so the late window (0.85-0.95 s) would hold
    // only C (~0.58x the early RMS). With the pitch shifter all
    // three tones are still sounding there (~1.0x).
    preset.mode = Phraze::Mode::Chord;
    proc.applyPreset (preset);
    setMode (proc, "Chord");
    {
        juce::MidiBuffer chord;
        chord.addEvent (juce::MidiMessage::noteOn (1, 60, 0.9f), 0);
        const int chordLast = renderNote (proc, chord, 120, audio, rms);
        // Window RMS: early (0.3-0.4 s, blocks 26-34) vs late
        // (0.85-0.95 s, blocks 73-81). Both are past the 0.2 s
        // decay, so both sit at the sustain level.
        auto windowRms = [&rms] (int fromBlock, int toBlock) {
            double s = 0.0;
            int n = 0;
            for (int b = fromBlock; b <= toBlock && b < (int) rms.size(); ++b)
            {
                s += rms[(size_t) b] * rms[(size_t) b];
                ++n;
            }
            return n > 0 ? std::sqrt (s / n) : 0.0;
        };
        const double early = windowRms (26, 34);
        const double late = windowRms (73, 81);
        const double ratio = early > 0.0 ? late / early : 0.0;
        std::printf ("pitch shift: chord early RMS %.4f late RMS %.4f ratio %.2f (expect ~1.0, varispeed ~0.58), last block %d\n",
                     early, late, ratio, chordLast);
        CHECK (early > 0.01);
        CHECK (ratio > 0.85);
        CHECK (chordLast >= 80 && chordLast <= 95);
    }

    // 5. CPU: 16 simultaneous voices (Note mode, both synths =
    // up to 32 stretchers) must render faster than real time.
    // Measured, not asserted tightly — the bound only catches
    // a pathological blow-up. The number is printed for the
    // report.
    {
        preset.mode = Phraze::Mode::Note;
        proc.applyPreset (preset);
        setMode (proc, "Note");
        juce::MidiBuffer sixteen;
        for (int n = 0; n < 16; ++n)
            sixteen.addEvent (juce::MidiMessage::noteOn (1, 48 + n, 0.9f), 0);
        const auto t0 = std::chrono::steady_clock::now();
        const int blocks = 86; // ~1 s of audio
        for (int b = 0; b < blocks; ++b)
        {
            juce::AudioBuffer<float> block (2, 512);
            block.clear();
            juce::MidiBuffer messages = (b == 0) ? sixteen : juce::MidiBuffer();
            proc.processBlock (block, messages);
        }
        const auto t1 = std::chrono::steady_clock::now();
        const double elapsed = std::chrono::duration<double> (t1 - t0).count();
        const double audioSec = blocks * 512 / 44100.0;
        const double load = elapsed / audioSec;
        std::printf ("pitch shift: 16 voices (32 stretchers) render %.2f s audio in %.3f s wall = %.0f%% of one core\n",
                     audioSec, elapsed, load * 100.0);
        CHECK (load < 3.0); // generous: must be nowhere near real-time trouble
    }

    if (props != nullptr)
        props->setValue ("soundbankPath", previousPath);
    tempBank.deleteRecursively();
}
