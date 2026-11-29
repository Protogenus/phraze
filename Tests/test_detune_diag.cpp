// TEMPORARY diagnostic: is the pitch shifter itself detuning/smeasuring
// real vocal-like signals? Renders a synthetic vowel (harmonic stack
// with formant-shaped amplitudes, no vibrato) through the voice and
// measures (a) the fundamental vs expected, (b) spectral smear
// (energy between harmonics vs on harmonics), (c) 0-shift transparency
// (lagged correlation of output vs input). A pure sine passes these
// trivially; a vowel exposes phase-vocoder smear.
#include "test_harness.h"
#include "PluginProcessor.h"
#include <cmath>
#include <vector>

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

    juce::MidiBuffer noteOn (int note, int sampleOffset = 0)
    {
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, note, 0.9f), sampleOffset);
        return midi;
    }

    // Synthetic "ah" vowel: f0 = 220 Hz, 12 harmonics, amplitudes
    // shaped by formants near 730 / 1090 / 2440 Hz. No vibrato.
    void writeVowelWav (const juce::File& file, double sampleRate = 44100.0)
    {
        const int numSamples = (int) sampleRate;
        juce::AudioBuffer<float> vowel (2, numSamples);
        const double f0 = 220.0;
        const double formants[3] = { 730.0, 1090.0, 2440.0 };
        for (int i = 0; i < numSamples; ++i)
        {
            const double t = (double) i / sampleRate;
            // 80 ms raised-cosine attack so the onset is clean.
            const double env = juce::jmin (1.0, (double) i / (0.08 * sampleRate));
            double s = 0.0;
            for (int h = 1; h <= 12; ++h)
            {
                const double f = f0 * h;
                double a = 1.0 / (double) h; // 1/h rolloff
                for (double ff : formants)
                    a *= 1.0 + 2.0 * std::exp (-std::pow ((f - ff) / 220.0, 2.0));
                s += a * std::sin (2.0 * juce::MathConstants<double>::pi * f * t);
            }
            const float v = (float) (0.25 * env * s);
            vowel.setSample (0, i, v);
            vowel.setSample (1, i, v);
        }
        juce::WavAudioFormat wav;
        auto* stream = new juce::FileOutputStream (file);
        std::unique_ptr<juce::AudioFormatWriter> writer (
            wav.createWriterFor (stream, sampleRate, 2, 24, {}, 0));
        CHECK (writer != nullptr);
        if (writer != nullptr)
            writer->writeFromAudioSampleBuffer (vowel, 0, numSamples);
    }

    int renderNote (PhrazeAudioProcessor& proc, const juce::MidiBuffer& on,
                    int numBlocks, std::vector<float>& audioOut)
    {
        audioOut.clear();
        int lastAudible = -1;
        for (int b = 0; b < numBlocks; ++b)
        {
            juce::AudioBuffer<float> block (2, 512);
            block.clear();
            juce::MidiBuffer messages = (b == 0) ? on : juce::MidiBuffer();
            proc.processBlock (block, messages);
            if (rmsOf (block) > 0.01)
                lastAudible = b;
            const float* data = block.getReadPointer (0);
            audioOut.insert (audioOut.end(), data, data + 512);
        }
        return lastAudible;
    }

    // DFT magnitude at one frequency over a window (Hann).
    double dftMag (const std::vector<float>& audio, int from, int to,
                   double freq, double sampleRate)
    {
        double re = 0.0, im = 0.0;
        const int n = to - from;
        for (int i = 0; i < n; ++i)
        {
            const double w = 0.5 * (1.0 - std::cos (2.0 * juce::MathConstants<double>::pi * i / (n - 1)));
            const double ph = 2.0 * juce::MathConstants<double>::pi * freq * i / sampleRate;
            const double s = audio[(size_t) (from + i)] * w;
            re += s * std::cos (ph);
            im -= s * std::sin (ph);
        }
        return std::sqrt (re * re + im * im) / n;
    }

    // Peak frequency in [lo, hi] by DFT grid search.
    double peakFreq (const std::vector<float>& audio, int from, int to,
                     double lo, double hi, double sampleRate)
    {
        double bestF = lo, bestM = -1.0;
        for (double f = lo; f <= hi; f += 2.0)
        {
            const double m = dftMag (audio, from, to, f, sampleRate);
            if (m > bestM) { bestM = m; bestF = f; }
        }
        return bestF;
    }

    // Smear ratio: energy halfway between harmonics vs on harmonics.
    // Clean = near 0; chorused/smeared = rises toward 1.
    double smearRatio (const std::vector<float>& audio, int from, int to,
                       double f0, double sampleRate)
    {
        double onH = 0.0, between = 0.0;
        for (int h = 1; h <= 8; ++h)
        {
            onH += dftMag (audio, from, to, f0 * h, sampleRate);
            between += dftMag (audio, from, to, f0 * (h + 0.5), sampleRate);
        }
        return between / juce::jmax (1e-9, onH);
    }

    // Best lagged correlation of output vs input over lags 0..6000.
    double bestCorrelation (const std::vector<float>& out,
                            const std::vector<float>& in,
                            int from, int to)
    {
        double best = -1.0;
        const int n = to - from;
        double inEnergy = 0.0;
        for (int i = 0; i < n; ++i)
            inEnergy += (double) in[(size_t) (from + i)] * in[(size_t) (from + i)];
        for (int lag = 0; lag <= 6000; lag += 16)
        {
            double dot = 0.0, outEnergy = 0.0;
            for (int i = 0; i < n; ++i)
            {
                const double o = (from + i + lag < (int) out.size())
                    ? out[(size_t) (from + i + lag)] : 0.0;
                const double v = in[(size_t) (from + i)];
                dot += o * v;
                outEnergy += o * o;
            }
            const double c = dot / std::sqrt (juce::jmax (1e-12, outEnergy * inEnergy));
            if (c > best) best = c;
        }
        return best;
    }
}

void runDetuneDiagTests()
{
    const juce::File tempBank = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                    .getChildFile ("PhrazeTests-DetuneDiag");
    tempBank.deleteRecursively();
    tempBank.createDirectory();

    PhrazeAudioProcessor proc;
    auto* props = proc.getProperties();
    const juce::String previousPath = props != nullptr ? props->getValue ("soundbankPath") : juce::String();
    proc.getSoundbank().setSoundbankPath (tempBank);
    proc.getSoundbank().ensureLayout();
    writeVowelWav (tempBank.getChildFile ("samples").getChildFile ("vowel-A3.wav"));
    proc.prepareToPlay (44100.0, 512);

    // Voice alone: dry/reverb/delay off, formant 0, glide 0 (default),
    // Note mode so the 1 s trim is what ends the note.
    Phraze::Preset preset;
    preset.name = "DetuneDiag";
    preset.mode = Phraze::Mode::Note;
    preset.sample = "samples/vowel-A3.wav";
    preset.rootNote = 57; // A3 = 220 Hz
    preset.key = 0;
    preset.voiceDb = 0.0f;
    preset.dryDb = -60.0f;
    preset.reverbDb = -60.0f;
    preset.delayMix = 0.0f;
    preset.formant = 0.0f;
    proc.applyPreset (preset);
    CHECK (proc.waitForSampleLoad());
    CHECK (proc.hasSample());

    // Reference: the input vowel itself, rendered at the root is the
    // baseline. Load the file back for the correlation check.
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::vector<float> inputVowel;
    {
        std::unique_ptr<juce::AudioFormatReader> reader (
            fm.createReaderFor (tempBank.getChildFile ("samples").getChildFile ("vowel-A3.wav")));
        CHECK (reader != nullptr);
        if (reader != nullptr)
        {
            juce::AudioBuffer<float> buf ((int) reader->numChannels, (int) reader->lengthInSamples);
            reader->read (&buf, 0, (int) reader->lengthInSamples, 0, true, true);
            const float* d = buf.getReadPointer (0);
            inputVowel.assign (d, d + (int) reader->lengthInSamples);
        }
    }

    const int winFrom = 13230; // 0.3 s
    const int winTo = 35280;   // 0.8 s
    std::vector<float> audio;

    // 1. Root (57): 220 Hz. Smear + 0-shift transparency.
    renderNote (proc, noteOn (57), 120, audio);
    const double rootPeak = peakFreq (audio, winFrom, winTo, 150.0, 400.0, 44100.0);
    const double rootSmear = smearRatio (audio, winFrom, winTo, 220.0, 44100.0);
    const double rootCorr = bestCorrelation (audio, inputVowel, winFrom, winTo);
    std::printf ("detune diag: root 57 -> peak %.1f Hz (expect 220), smear %.3f, 0-shift corr %.3f\n",
                 rootPeak, rootSmear, rootCorr);

    // 2. Fifth (64): 329.6 Hz.
    renderNote (proc, noteOn (64), 120, audio);
    const double fifthPeak = peakFreq (audio, winFrom, winTo, 250.0, 450.0, 44100.0);
    const double fifthSmear = smearRatio (audio, winFrom, winTo, 329.63, 44100.0);
    std::printf ("detune diag: fifth 64 -> peak %.1f Hz (expect 329.6), smear %.3f\n",
                 fifthPeak, fifthSmear);

    // 3. Octave (69): 440 Hz.
    renderNote (proc, noteOn (69), 120, audio);
    const double octPeak = peakFreq (audio, winFrom, winTo, 350.0, 550.0, 44100.0);
    const double octSmear = smearRatio (audio, winFrom, winTo, 440.0, 44100.0);
    std::printf ("detune diag: octave 69 -> peak %.1f Hz (expect 440), smear %.3f\n",
                 octPeak, octSmear);

    (void) previousPath;
}
