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

    void writeVowelWav (const juce::File& file, double sampleRate = 44100.0)
    {
        // Synthetic vowel: 110 Hz harmonic stack, amplitudes
        // shaped by a formant envelope with peaks near
        // 730/1090/2440 Hz (an /a/-like vowel), 2 s long.
        const int numSamples = (int) (2.0 * sampleRate);
        juce::AudioBuffer<float> vowel (2, numSamples);
        auto envelope = [] (double f) {
            auto gauss = [] (double f, double c, double sigmaOct, double w) {
                const double o = std::log2 (f / c) / sigmaOct;
                return w * std::exp (-0.5 * o * o);
            };
            return 0.30 + gauss (f, 730.0, 0.30, 1.0)
                       + gauss (f, 1090.0, 0.30, 0.8)
                       + gauss (f, 2440.0, 0.35, 0.6);
        };
        for (int i = 0; i < numSamples; ++i)
        {
            double s = 0.0;
            for (int h = 1; h <= 36; ++h)
            {
                const double f = 110.0 * h;
                if (f > 4000.0) break;
                s += envelope (f) * std::sin (2.0 * juce::MathConstants<double>::pi
                                              * f * (double) i / sampleRate + 0.7 * h);
            }
            s *= 0.25;
            const double fade = juce::jmin (1.0, juce::jmin ((double) i, (double) (numSamples - i))
                                                  / (0.01 * sampleRate));
            vowel.setSample (0, i, (float) (s * fade));
            vowel.setSample (1, i, (float) (s * fade));
        }

        juce::WavAudioFormat wav;
        auto* stream = new juce::FileOutputStream (file);
        std::unique_ptr<juce::AudioFormatWriter> writer (
            wav.createWriterFor (stream, sampleRate, 2, 24, {}, 0));
        CHECK (writer != nullptr);
        if (writer != nullptr)
            writer->writeFromAudioSampleBuffer (vowel, 0, numSamples);
    }

    // Share of the 300-3500 Hz energy in [loHz, hiHz], measured
    // on a 4096-sample Hann-windowed segment at `fromSample`
    // (steady state, past the ADSR attack/decay and the
    // shifter's latency).
    double bandEnergyShare (const std::vector<float>& audio, int fromSample,
                            double loHz, double hiHz, double sampleRate = 44100.0)
    {
        const int N = 4096;
        // performFrequencyOnlyForwardTransform requires an array
        // of 2 * getSize() floats (some FFT engines need the
        // extra space); passing only N corrupts the heap.
        std::vector<float> data ((size_t) (2 * N), 0.0f);
        for (int i = 0; i < N; ++i)
        {
            const double w = 0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi
                                                   * i / (N - 1));
            data[(size_t) i] = (float) (audio[(size_t) (fromSample + i)] * w);
        }
        juce::dsp::FFT fft (12); // 2^12 = 4096
        fft.performFrequencyOnlyForwardTransform (data.data());
        const double binHz = sampleRate / N;
        auto band = [&] (double lo, double hi) {
            double s = 0.0;
            for (int i = (int) (lo / binHz); i < (int) (hi / binHz) && i < N / 2; ++i)
                s += (double) data[(size_t) i] * data[(size_t) i];
            return s;
        };
        const double total = band (300.0, 3500.0);
        return total > 0.0 ? band (loHz, hiHz) / total : 0.0;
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
    preset.slicesEnabled = false; // lazy slicing would map keys to 0.5 s slices, not the whole trim — this test measures the trim, not the slices
    proc.applyPreset (preset);
    CHECK (proc.waitForSampleLoad());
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
    CHECK (proc.waitForSampleLoad());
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
        CHECK (proc.waitForSampleLoad());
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

// Formants shift WITH the pitch (no formant compensation):
// the pitch shifter moves the whole spectrum, formants
// included, like a classic sampler. The synthetic vowel
// (110 Hz, formants 730/1090/2440 Hz) is rendered at the
// root, +7 and +12 semitones; the 600-900 Hz band (first
// formant) must LOSE share as the pitch rises (the formant
// moves up out of the band) and the 1400-1800 Hz band must
// GAIN share (the formant moves up into it). Measured
// without compensation: 600-900 Hz 25% -> 4% (+7) / 2%
// (+12); 1400-1800 Hz 7% -> 21% (+7) / 33% (+12). The old
// version of this test asserted the opposite (compensation
// holding the shares near the input: 28% / 34% and 5% /
// 6%). The compensation was removed because on real choir
// audio it destroyed the time-domain envelope (bare shifter
// envCorr 0.95-0.98 at +/-4, comp ON 0.54 — see
// Tests/test_shift_quality_diag.cpp). Pitch accuracy is
// asserted too: the fundamental must track the shift
// (110 -> ~165 / 220 Hz). The envelope preservation itself
// is asserted in the diag test on real choir audio, where
// the envelope actually varies; a steady synthetic vowel
// has a flat envelope, so an envCorr there would be
// meaningless.
void runFormantShiftTests()
{
    const juce::File tempBank = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                    .getChildFile ("PhrazeTests-Formants");
    tempBank.deleteRecursively();
    tempBank.createDirectory();

    PhrazeAudioProcessor proc;
    auto* props = proc.getProperties();
    const juce::String previousPath = props != nullptr ? props->getValue ("soundbankPath") : juce::String();
    proc.getSoundbank().setSoundbankPath (tempBank);
    proc.getSoundbank().ensureLayout();
    writeVowelWav (tempBank.getChildFile ("samples").getChildFile ("vowel-C3.wav"));
    proc.prepareToPlay (44100.0, 512);

    // 2 s vowel rooted at C3 (60), Note mode, voice alone.
    Phraze::Preset preset;
    preset.name = "FormantTest";
    preset.mode = Phraze::Mode::Note;
    preset.sample = "samples/vowel-C3.wav";
    preset.rootNote = 60;
    preset.key = 0; // C
    preset.voiceDb = 0.0f;
    preset.dryDb = -60.0f;
    preset.reverbDb = -60.0f;
    preset.delayMix = 0.0f;
    preset.formant = 0.0f;
    preset.slicesEnabled = false; // lazy slicing would map keys to 0.5 s slices, not the whole trim — this test measures the trim, not the slices
    proc.applyPreset (preset);
    CHECK (proc.waitForSampleLoad());
    CHECK (proc.hasSample());
    setMode (proc, "Note");

    // Steady window 0.7-0.8 s: past the ADSR attack/decay and
    // the shifter's latency, inside the 2 s trim.
    const int windowSample = (int) (0.7 * 44100.0);
    double rootLow = 0.0, rootMid = 0.0;
    auto check = [&] (int note, const char* label, double expectFreq) {
        std::vector<float> audio;
        std::vector<double> rms;
        renderNote (proc, noteOn (note), 200, audio, rms);
        const double low = bandEnergyShare (audio, windowSample, 600.0, 900.0);
        const double mid = bandEnergyShare (audio, windowSample, 1400.0, 1800.0);
        // Pitch via autocorrelation of the steady window:
        // the fundamental period is the first strong peak.
        // (Zero-crossing counting is meaningless on a
        // harmonic stack — it returned 2640 Hz for the 110 Hz
        // root, the top harmonic's crossings, not f0. And the
        // project's HPS PitchDetector locks onto the octave
        // here: the formant boosts the 2nd-5th harmonics so
        // the 220 Hz candidate out-scores 110 Hz. Autocorr
        // measures the period directly and is unaffected by
        // either.) Lags cover 80-300 Hz; the smallest lag
        // whose correlation is within 15% of the max is the
        // period (a multiple of the period correlates too).
        auto autocorrFreq = [] (const std::vector<float>& audio, int fromSample, double sampleRate) {
            const int N = 4096;
            double mean = 0.0;
            for (int i = 0; i < N; ++i) mean += audio[(size_t) (fromSample + i)];
            mean /= N;
            const int minLag = (int) (sampleRate / 300.0);
            const int maxLag = (int) (sampleRate / 80.0);
            std::vector<double> corr ((size_t) (maxLag + 1), 0.0);
            double maxCorr = 0.0;
            for (int lag = minLag; lag <= maxLag; ++lag)
            {
                double c = 0.0;
                for (int i = 0; i < N - lag; ++i)
                    c += (audio[(size_t) (fromSample + i)] - mean)
                       * (audio[(size_t) (fromSample + i + lag)] - mean);
                corr[(size_t) lag] = c / (N - lag);
                maxCorr = juce::jmax (maxCorr, corr[(size_t) lag]);
            }
            for (int lag = minLag; lag <= maxLag; ++lag)
                if (corr[(size_t) lag] > 0.85 * maxCorr)
                    return sampleRate / lag;
            return 0.0;
        };
        const double freq = autocorrFreq (audio, windowSample, 44100.0);
        std::printf ("formants: %s (note %d) 600-900 Hz %.1f%%, 1400-1800 Hz %.1f%%, f0 %.1f Hz (expect %.0f)\n",
                     label, note, low * 100.0, mid * 100.0, freq, expectFreq);
        // Pitch must track the shift.
        CHECK (freq > expectFreq - 30.0 && freq < expectFreq + 30.0);
        if (note == 60)
        {
            // Anchor: the unshifted vowel's shape.
            rootLow = low;
            rootMid = mid;
            CHECK (low > 0.15);
            CHECK (mid < 0.12);
        }
        else
        {
            // Formants move WITH the pitch: the low band loses
            // share (its formant moved up out of it) and the
            // mid band gains share (a formant moved up into
            // it). Both moves are large (low 25% -> 4%/2%,
            // mid 7% -> 21%/33%), so a 5-point margin is wide.
            CHECK (low < rootLow - 0.05);
            CHECK (mid > rootMid + 0.05);
        }
    };
    check (60, "root", 110.0);
    check (67, "+7 st", 164.8);
    check (72, "+12 st", 220.0);

    if (props != nullptr)
        props->setValue ("soundbankPath", previousPath);
    tempBank.deleteRecursively();
}

// Glide (Greptile P1 fix): the glide must advance by the number
// of samples rendered, not once per chunk. A 200 ms glide from
// the root (440 Hz) to the octave (880 Hz) must be (nearly)
// complete within ~3-4x the glide time, at ANY host block size.
// With the per-chunk bug, a 200 ms glide at 512-sample blocks
// has a ~102 s time constant, so the pitch stays near 440 Hz
// for the whole note. Driven at the voice level so the block
// size is exact (the processor always uses the host's block),
// plus a processor-level check that the APVTS glide parameter
// reaches the voice and the Chop choke reuses it.
void runGlideTests()
{
    const double sampleRate = 44100.0;
    const int numSamples = (int) (2.0 * sampleRate); // 2 s 440 Hz sine
    auto buffer = std::make_shared<juce::AudioBuffer<float>> (2, numSamples);
    for (int i = 0; i < numSamples; ++i)
    {
        const float s = 0.5f * std::sin (2.0f * juce::MathConstants<float>::pi
                                         * 440.0f * (float) i / (float) sampleRate);
        buffer->setSample (0, i, s);
        buffer->setSample (1, i, s);
    }
    auto sound = std::make_shared<PhrazeSound> (buffer, sampleRate, 60, 0.0, 2.0);

    auto renderVoice = [] (PhrazeVoice& voice, int blockSize, double seconds,
                           std::vector<float>& audioOut)
    {
        audioOut.clear();
        const int total = (int) (seconds * 44100.0);
        int rendered = 0;
        while (rendered < total)
        {
            const int chunk = juce::jmin (blockSize, total - rendered);
            juce::AudioBuffer<float> block (2, chunk);
            block.clear();
            voice.renderNextBlock (block, 0, chunk);
            const float* data = block.getReadPointer (0);
            audioOut.insert (audioOut.end(), data, data + chunk);
            rendered += chunk;
        }
    };

    // Voice level, at three block sizes.
    for (int blockSize : { 64, 512, 2048 })
    {
        VoiceSettings settings;
        settings.glideMs = 200.0f;
        settings.mode = 0; // Chop
        settings.rootNote = 60;
        PhrazeVoice voice (settings, false); // formant off
        voice.setCurrentPlaybackSampleRate (sampleRate);

        std::vector<float> audio;
        voice.startNote (60, 0.9f, sound.get(), 0);
        renderVoice (voice, blockSize, 0.25, audio); // sets lastShift = 0 st
        voice.startNote (72, 0.9f, sound.get(), 0);  // retrigger: glides 0 -> +12 st
        renderVoice (voice, blockSize, 1.0, audio);

        // Late window (0.7-0.9 s after the retrigger, 3.5-4.5x the
        // glide time): the glide has settled, expect ~880 Hz.
        const double lateFreq = estimateFreq (audio, (int) (0.7 * sampleRate),
                                              (int) (0.9 * sampleRate), sampleRate);
        // Early window (0.05-0.15 s): still gliding, well below 880
        // (and above 440 — it started at the root and is moving).
        const double earlyFreq = estimateFreq (audio, (int) (0.05 * sampleRate),
                                               (int) (0.15 * sampleRate), sampleRate);
        std::printf ("glide: voice block %d, early %.0f Hz (expect 440-750), late %.0f Hz (expect ~880)\n",
                     blockSize, earlyFreq, lateFreq);
        CHECK (earlyFreq > 400.0 && earlyFreq < 750.0);
        CHECK (lateFreq > 800.0 && lateFreq < 960.0);
    }

    // Processor level (512-sample blocks): the glide parameter
    // reaches the voice and the Chop choke reuses it, so a real
    // key press glides. Same 1 s sine / Chop setup as above.
    const juce::File tempBank = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                    .getChildFile ("PhrazeTests-Glide");
    tempBank.deleteRecursively();
    tempBank.createDirectory();

    PhrazeAudioProcessor proc;
    auto* props = proc.getProperties();
    const juce::String previousPath = props != nullptr ? props->getValue ("soundbankPath") : juce::String();
    proc.getSoundbank().setSoundbankPath (tempBank);
    proc.getSoundbank().ensureLayout();
    writeSineWav (tempBank.getChildFile ("samples").getChildFile ("test-C3.wav"));
    proc.prepareToPlay (44100.0, 512);

    Phraze::Preset preset;
    preset.name = "GlideTest";
    preset.mode = Phraze::Mode::Chop;
    preset.sample = "samples/test-C3.wav";
    preset.rootNote = 60;
    preset.key = 0; // C
    preset.voiceDb = 0.0f;
    preset.dryDb = -60.0f;
    preset.reverbDb = -60.0f;
    preset.delayMix = 0.0f;
    preset.formant = 0.0f;
    preset.slicesEnabled = false; // lazy slicing would map keys to 0.5 s slices, not the whole trim — this test measures the trim, not the slices
    preset.glideMs = 200.0f;
    proc.applyPreset (preset);
    CHECK (proc.waitForSampleLoad());
    CHECK (proc.hasSample());
    setMode (proc, "Chop");

    std::vector<float> audio;
    std::vector<double> rms;
    renderNote (proc, noteOn (60), 22, audio, rms); // 0.25 s at the root
    renderNote (proc, noteOn (72), 86, audio, rms); // retrigger: glides to the octave
    const double lateFreq = estimateFreq (audio, (int) (0.7 * 44100.0),
                                          (int) (0.9 * 44100.0), 44100.0);
    const double earlyFreq = estimateFreq (audio, (int) (0.05 * 44100.0),
                                           (int) (0.15 * 44100.0), 44100.0);
    std::printf ("glide: processor block 512, early %.0f Hz (expect 440-750), late %.0f Hz (expect ~880)\n",
                 earlyFreq, lateFreq);
    CHECK (earlyFreq > 400.0 && earlyFreq < 750.0);
    CHECK (lateFreq > 800.0 && lateFreq < 960.0);

    if (props != nullptr)
        props->setValue ("soundbankPath", previousPath);
    tempBank.deleteRecursively();
}
