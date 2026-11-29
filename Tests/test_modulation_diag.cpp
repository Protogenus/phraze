// Diagnostic: measures the slow amplitude / spectral modulation
// ("LFO filter" / phaser sound) the phase vocoder adds to
// pitch-shifted notes. The user hears it on every key EXCEPT the
// root: at 0 shift the shifter is bit-transparent (see
// test_detune_diag.cpp), so the effect appears only while the
// shifter is actually shifting.
//
// Renders the same synthetic "ah" vowel (f0 220 Hz, 12 harmonics,
// formants ~730/1090/2440 Hz, no vibrato) through the voice only
// (dry/reverb/delay off, formant 0, glide 0, Note mode) at root
// (0 shift), +7 and +12 semitones, and measures over the sustained
// portion (0.30-0.95 s, past the ADSR attack/decay):
//   1. Envelope modulation: a one-period boxcar average of |x|
//      (window = round(44100 / shifted f0) samples) is the
//      envelope. A boxcar of exactly one period kills the f0
//      ripple and all its harmonics while passing modulation up
//      to ~f0/2. (An earlier 10 ms RMS-window version was
//      dominated by a windowing artifact: 10 ms holds 2.2 periods
//      of the 220 Hz vowel, so the RMS wobbled at ~20 Hz even on
//      the bit-transparent root render.) Reports depth
//      (max-min)/mean, detrended ripple, and the dominant
//      modulation rate over 0.5-50 Hz.
//   2. Per-harmonic magnitude tracking: the magnitude of each of
//      the first 6 harmonics of the shifted f0, in 20 ms Hann
//      windows stepped every 5 ms. A phase vocoder's phasiness
//      shows up as individual harmonics breathing; the root
//      render gives the leakage-only baseline. Reports the worst
//      harmonic's (max-min)/mean and its dominant rate.
//   3. Band-energy wander: per 100 ms slice, the share of total
//      energy in 600-900, 1400-1800 and 3000-5000 Hz. Checks for
//      SLOW spectral wander (100 ms resolution).
//   4. CPU: 16 simultaneous voices (32 stretchers), same method as
//      the pitch-shift CPU test, so the cost of each preset is
//      comparable.
//
// This is a regression test for the shifter preset: the product
// uses Signalsmith presetDefault (larger FFT). presetCheaper's
// smaller FFT produced a 25 Hz overlap-add ripple on shifted
// notes (RMS depth 0.144 at +7 / 0.161 at +12, harmonics breathing
// 10-23% at exactly the 25 Hz frame rate), so the shifted RMS
// depths are ASSERTED small here — they would fail on
// presetCheaper. Only the root's flatness was asserted before;
// the shifted numbers were printed, not asserted.
#include "test_harness.h"
#include "PluginProcessor.h"
#include <chrono>
#include <cmath>
#include <ctime>
#include <vector>

namespace
{
    juce::MidiBuffer noteOn (int note, int sampleOffset = 0)
    {
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, note, 0.9f), sampleOffset);
        return midi;
    }

    // Synthetic "ah" vowel: f0 = 220 Hz, 12 harmonics, amplitudes
    // shaped by formants near 730 / 1090 / 2440 Hz. No vibrato.
    // Identical to the detune diag's vowel.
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

    void renderNote (PhrazeAudioProcessor& proc, const juce::MidiBuffer& on,
                     int numBlocks, std::vector<float>& audioOut)
    {
        audioOut.clear();
        for (int b = 0; b < numBlocks; ++b)
        {
            juce::AudioBuffer<float> block (2, 512);
            block.clear();
            juce::MidiBuffer messages = (b == 0) ? on : juce::MidiBuffer();
            proc.processBlock (block, messages);
            const float* data = block.getReadPointer (0);
            audioOut.insert (audioOut.end(), data, data + 512);
        }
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

    // Dominant frequency of a mean-removed series sampled at
    // sampleRateHz, over [loHz, hiHz]. Returns the peak frequency
    // and its share of the total DFT magnitude in the range.
    void dominantRate (const std::vector<double>& series, double sampleRateHz,
                       double loHz, double hiHz, double& rateOut, double& shareOut)
    {
        const int n = (int) series.size();
        double mean = 0.0;
        for (double v : series) mean += v;
        mean /= juce::jmax (1, n);
        double bestRate = loHz, bestMag = -1.0, totalMag = 0.0;
        for (double f = loHz; f <= hiHz + 1e-9; f += 0.25)
        {
            double re = 0.0, im = 0.0;
            for (int i = 0; i < n; ++i)
            {
                const double ph = 2.0 * juce::MathConstants<double>::pi * f * i / sampleRateHz;
                re += (series[(size_t) i] - mean) * std::cos (ph);
                im -= (series[(size_t) i] - mean) * std::sin (ph);
            }
            const double m = std::sqrt (re * re + im * im);
            totalMag += m;
            if (m > bestMag) { bestMag = m; bestRate = f; }
        }
        rateOut = bestRate;
        shareOut = totalMag > 0.0 ? bestMag / totalMag : 0.0;
    }

    struct EnvelopeStats
    {
        double mean = 0.0;
        double depth = 0.0;      // (max-min)/mean of the |x| boxcar
        double ripple = 0.0;     // RMS(env - 210 ms moving avg)/mean
        double domRateHz = 0.0;
        double domShare = 0.0;
        double rmsDepth = 0.0;   // (max-min)/mean of the one-period RMS
        // rmsDepth is phase-independent (Parseval): if the harmonic
        // magnitudes are flat, the period RMS is flat. A large
        // |x| depth with a small rmsDepth means the harmonics keep
        // their levels but their relative phases drift (crest-factor
        // breathing = classic phase-vocoder phasiness), not a level
        // pump.
    };

    // One-period boxcar envelope of |x|, sampled every 5 ms, plus
    // the one-period RMS over the same windows.
    EnvelopeStats analyseEnvelope (const std::vector<float>& audio,
                                   int from, int to, double sampleRate,
                                   double f0)
    {
        const int period = juce::jmax (1, (int) std::lround (sampleRate / f0));
        // Cumulative sums of |x| and x^2 for O(1) boxcars.
        std::vector<double> cum (audio.size() + 1, 0.0);
        std::vector<double> cum2 (audio.size() + 1, 0.0);
        for (size_t i = 0; i < audio.size(); ++i)
        {
            cum[i + 1] = cum[i] + std::abs ((double) audio[i]);
            cum2[i + 1] = cum2[i] + (double) audio[i] * (double) audio[i];
        }
        const int step = (int) (0.005 * sampleRate); // 5 ms
        std::vector<double> env;
        std::vector<double> rmsEnv;
        for (int i = from; i + period <= to; i += step)
        {
            env.push_back ((cum[(size_t) (i + period)] - cum[(size_t) i]) / period);
            rmsEnv.push_back (std::sqrt ((cum2[(size_t) (i + period)] - cum2[(size_t) i]) / period));
        }

        const int n = (int) env.size();
        double mean = 0.0;
        for (double v : env) mean += v;
        mean /= juce::jmax (1, n);
        double mn = 1e9, mx = 0.0;
        for (double v : env) { mn = juce::jmin (mn, v); mx = juce::jmax (mx, v); }
        double rmsMean = 0.0;
        for (double v : rmsEnv) rmsMean += v;
        rmsMean /= juce::jmax (1, n);
        double rmsMn = 1e9, rmsMx = 0.0;
        for (double v : rmsEnv) { rmsMn = juce::jmin (rmsMn, v); rmsMx = juce::jmax (rmsMx, v); }

        // Ripple vs a 210 ms (42-point) moving average.
        double rippleSq = 0.0;
        for (int i = 0; i < n; ++i)
        {
            double s = 0.0;
            int c = 0;
            for (int k = i - 21; k <= i + 21; ++k)
                if (k >= 0 && k < n) { s += env[(size_t) k]; ++c; }
            const double d = env[(size_t) i] - s / juce::jmax (1, c);
            rippleSq += d * d;
        }
        const double ripple = std::sqrt (rippleSq / juce::jmax (1, n)) / juce::jmax (1e-12, mean);

        double rate = 0.0, share = 0.0;
        dominantRate (env, 200.0, 0.5, 50.0, rate, share);

        EnvelopeStats st;
        st.mean = mean;
        st.depth = mean > 0.0 ? (mx - mn) / mean : 0.0;
        st.ripple = ripple;
        st.domRateHz = rate;
        st.domShare = share;
        st.rmsDepth = rmsMean > 0.0 ? (rmsMx - rmsMn) / rmsMean : 0.0;
        return st;
    }

    struct HarmonicStats
    {
        int worstHarmonic = 0;
        double worstDepth = 0.0; // (max-min)/mean of the worst harmonic
        double worstRateHz = 0.0;
        double meanDepth = 0.0;  // mean (max-min)/mean over harmonics 1-6
    };

    // Magnitude of harmonics 1-6 of f0, in 20 ms Hann windows
    // stepped every 5 ms.
    HarmonicStats analyseHarmonics (const std::vector<float>& audio,
                                    int from, int to, double sampleRate,
                                    double f0)
    {
        const int win = (int) (0.02 * sampleRate);  // 882
        const int step = (int) (0.005 * sampleRate); // 220
        HarmonicStats hs;
        double depthSum = 0.0;
        for (int h = 1; h <= 6; ++h)
        {
            const double freq = f0 * h;
            std::vector<double> mag;
            for (int i = from; i + win <= to; i += step)
                mag.push_back (dftMag (audio, i, i + win, freq, sampleRate));
            const int n = (int) mag.size();
            double mean = 0.0;
            for (double v : mag) mean += v;
            mean /= juce::jmax (1, n);
            double mn = 1e9, mx = 0.0;
            for (double v : mag) { mn = juce::jmin (mn, v); mx = juce::jmax (mx, v); }
            const double depth = mean > 0.0 ? (mx - mn) / mean : 0.0;
            depthSum += depth;
            if (depth > hs.worstDepth)
            {
                double rate = 0.0, share = 0.0;
                dominantRate (mag, 200.0, 0.5, 50.0, rate, share);
                hs.worstHarmonic = h;
                hs.worstDepth = depth;
                hs.worstRateHz = rate;
            }
        }
        hs.meanDepth = depthSum / 6.0;
        return hs;
    }

    // Per-slice energy share in each band, as a fraction of the
    // 100-5500 Hz total. Returns (max-min) of the share across
    // slices for each band.
    struct BandWander
    {
        double wander600_900 = 0.0;
        double wander1400_1800 = 0.0;
        double wander3000_5000 = 0.0;
    };

    BandWander analyseBandWander (const std::vector<float>& audio,
                                  int from, int to, double sampleRate)
    {
        const int sliceSamples = (int) (0.1 * sampleRate); // 4410
        const int nSlice = (to - from) / sliceSamples;
        std::vector<double> s600, s1400, s3000;
        for (int s = 0; s < nSlice; ++s)
        {
            const int a = from + s * sliceSamples;
            const int b = a + sliceSamples;
            double e600 = 0.0, e1400 = 0.0, e3000 = 0.0, eTot = 0.0;
            for (double f = 100.0; f <= 5500.0; f += 20.0)
            {
                const double m = dftMag (audio, a, b, f, sampleRate);
                const double e = m * m;
                eTot += e;
                if (f >= 600.0 && f <= 900.0) e600 += e;
                else if (f >= 1400.0 && f <= 1800.0) e1400 += e;
                else if (f >= 3000.0 && f <= 5000.0) e3000 += e;
            }
            s600.push_back (eTot > 0.0 ? e600 / eTot : 0.0);
            s1400.push_back (eTot > 0.0 ? e1400 / eTot : 0.0);
            s3000.push_back (eTot > 0.0 ? e3000 / eTot : 0.0);
        }
        auto wander = [] (const std::vector<double>& v) {
            double mn = 1e9, mx = 0.0;
            for (double x : v) { mn = juce::jmin (mn, x); mx = juce::jmax (mx, x); }
            return mx - mn;
        };
        BandWander bw;
        bw.wander600_900 = wander (s600);
        bw.wander1400_1800 = wander (s1400);
        bw.wander3000_5000 = wander (s3000);
        return bw;
    }
}

void runModulationDiagTests()
{
    std::printf ("modulation diag: shifter preset = presetDefault (block 5292, interval 1323, frame rate 33.3 Hz)\n");

    const juce::File tempBank = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                    .getChildFile ("PhrazeTests-ModDiag");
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
    preset.name = "ModDiag";
    preset.mode = Phraze::Mode::Note;
    preset.sample = "samples/vowel-A3.wav";
    preset.rootNote = 57; // A3 = 220 Hz
    preset.key = 0;
    preset.voiceDb = 0.0f;
    preset.dryDb = -60.0f;
    preset.reverbDb = -60.0f;
    preset.delayMix = 0.0f;
    preset.formant = 0.0f;
    preset.slicesEnabled = false; // lazy slicing would map keys to 0.5 s slices, not the whole trim — this test measures the trim, not the slices
    proc.applyPreset (preset);
    CHECK (proc.waitForSampleLoad());
    CHECK (proc.hasSample());

    // Sustained portion: 0.30-0.95 s (past the 80 ms attack and
    // 0.2 s decay; the ADSR is flat at sustain 0.8 there and the
    // input vowel is flat, so any modulation is the shifter).
    const int envFrom = 13230; // 0.30 s
    const int envTo = 41895;   // 0.95 s
    const int bandFrom = 13230; // 0.30 s
    const int bandTo = 39690;   // 0.90 s (6 x 100 ms slices)
    std::vector<float> audio;

    auto measure = [&] (int note, const char* label, double shiftSt, double f0) {
        renderNote (proc, noteOn (note), 120, audio);
        const EnvelopeStats st = analyseEnvelope (audio, envFrom, envTo, 44100.0, f0);
        const HarmonicStats hs = analyseHarmonics (audio, envFrom, envTo, 44100.0, f0);
        const BandWander bw = analyseBandWander (audio, bandFrom, bandTo, 44100.0);
        std::printf ("modulation diag: %s (%+g st, f0 %.1f): env mean %.4f, |x| depth %.3f, RMS depth %.3f, ripple %.3f, dom rate %.2f Hz (share %.2f)\n",
                     label, shiftSt, f0, st.mean, st.depth, st.rmsDepth, st.ripple, st.domRateHz, st.domShare);
        std::printf ("modulation diag: %s harmonics 1-6: mean depth %.3f, worst H%d depth %.3f at %.2f Hz\n",
                     label, hs.meanDepth, hs.worstHarmonic, hs.worstDepth, hs.worstRateHz);
        std::printf ("modulation diag: %s band wander (max-min share, 6x100 ms): 600-900 Hz %.3f, 1400-1800 Hz %.3f, 3000-5000 Hz %.3f\n",
                     label, bw.wander600_900, bw.wander1400_1800, bw.wander3000_5000);
        return st;
    };

    // 1. Root (57): 0 shift. Must be near-flat: the shifter is
    // bit-transparent at 0 shift, so this is the measurement's
    // own noise floor. Sanity-checked, not just printed.
    const EnvelopeStats root = measure (57, "root 57", 0.0, 220.0);
    CHECK (root.mean > 0.01);
    CHECK (root.ripple < 0.02);
    CHECK (root.depth < 0.05);

    // 2. Fifth (64): +7 st (f0 329.6 Hz). 3. Octave (69): +12 st
    // (f0 440 Hz). With presetDefault the level pump is gone:
    // measured RMS depth 0.017 / 0.021 (root baseline 0.007),
    // vs 0.144 / 0.161 on presetCheaper. Asserted small here so
    // a return to the cheaper preset fails the suite.
    const EnvelopeStats fifth = measure (64, "fifth 64", 7.0, 329.63);
    CHECK (fifth.rmsDepth < 0.05);
    const EnvelopeStats octave = measure (69, "octave 69", 12.0, 440.0);
    CHECK (octave.rmsDepth < 0.05);

    // 4. CPU: 16 simultaneous voices (both synths = up to 32
    // stretchers), same method as the pitch-shift CPU test.
    // Both wall time and process CPU time are printed: wall time
    // is inflated when other processes share this VM's CPUs,
    // CPU time (std::clock) is the load-independent measure of
    // what the plugin itself costs.
    {
        preset.mode = Phraze::Mode::Note;
        proc.applyPreset (preset);
        CHECK (proc.waitForSampleLoad());
        juce::MidiBuffer sixteen;
        for (int n = 0; n < 16; ++n)
            sixteen.addEvent (juce::MidiMessage::noteOn (1, 48 + n, 0.9f), 0);
        const auto t0 = std::chrono::steady_clock::now();
        const std::clock_t c0 = std::clock();
        const int blocks = 86; // ~1 s of audio
        for (int b = 0; b < blocks; ++b)
        {
            juce::AudioBuffer<float> block (2, 512);
            block.clear();
            juce::MidiBuffer messages = (b == 0) ? sixteen : juce::MidiBuffer();
            proc.processBlock (block, messages);
        }
        const auto t1 = std::chrono::steady_clock::now();
        const std::clock_t c1 = std::clock();
        const double elapsed = std::chrono::duration<double> (t1 - t0).count();
        const double cpuSec = (double) (c1 - c0) / CLOCKS_PER_SEC;
        const double audioSec = blocks * 512 / 44100.0;
        std::printf ("modulation diag: CPU 16 voices (32 stretchers) render %.2f s audio in %.3f s wall / %.3f s CPU = %.0f%% of one core (CPU time)\n",
                     audioSec, elapsed, cpuSec, cpuSec / audioSec * 100.0);
    }

    if (props != nullptr)
        props->setValue ("soundbankPath", previousPath);
    tempBank.deleteRecursively();
}
