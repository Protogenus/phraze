// Shift-quality diagnostic: how much of REAL choir audio survives
// the pitch shifter at small shifts.
//
// User report (2026-11-28, FL Studio, latest builds — presetDefault
// stretcher + AGC fix + root-note fix + auto-slicing): the root key
// sounds clean-ish (distortion audible faintly even there), but 1
// key away the sound starts degrading and by +/-4 semitones it is
// a chaotic mess of glitchy sounds and the original sound is almost
// gone. Slices ON vs OFF makes no difference (ruled out by the
// user), so the fault is in the shifted path itself. All prior
// shifter measurements used synthetic steady vowels — the BEST case
// for a phase vocoder. This test uses a real factory-pack choir
// loop (Trina Choir, 6.4 s, root 66) — polyphonic, reverberant,
// transient-rich: the WORST case.
//
// What it measures (analysis window 0.5-2.5 s, past the ADSR attack
// / decay and the shifter's 0.12 s settle):
//   1. Degradation curve: the full voice chain at shifts -4..+4,
//      each render compared with the +0 render (same ADSR, so any
//      difference is the shifter): RMS-envelope correlation,
//      spectral-flux correlation + flux ratio, band-share drift,
//      RMS ratio, spectral flatness.
//   2. Round-trip at 0 shift: voice +0 and the raw stretcher at +0
//      (formant comp on and off) vs the untouched input — if the
//      STFT round-trip alone colours real choir audio, that is the
//      faint root distortion, quantified.
//   3. Formant-comp ablation at +/-2 and +/-4: the raw stretcher
//      with setFormantSemitones(0, true) vs without, same input.
//   4. AGC ablation: the voice render (AGC on) vs the raw
//      stretcher render (no AGC, same comp) at +/-4. The AGC gain
//      is inside the voice's pimpl and has no test hook, so it is
//      inferred: per-window RMS ratio voice/raw ~= 0.72 (ADSR
//      sustain 0.8 x velocity 0.9) x agcGain. Its mean gives the
//      frozen gain; its wander gives the AGC's instability.
//   5. Variable block sizes (FL Studio uses them; JUCE splits
//      blocks at MIDI events): the same renders with randomized
//      32-2048-sample blocks, plus a note starting mid-block.
//      The AGC updates once per chunk, so its convergence and
//      frozen gain depend on chunk size.
//   6. Host rate 48 kHz with the 44.1 kHz fixture (FL often runs
//      at 48 kHz): voice +0/+4 at 48 kHz vs the input resampled
//      to 48 kHz, side by side with the 44.1 kHz numbers.
//   7. Slices ON vs OFF at +4 (quick confirmation only — the user
//      already ruled slices out).
//
// The fixture is a diagnostic file only: Tests/shift-diag-choir.wav
// (extracted from the factory pack zip). The plugin ships empty;
// the test skips cleanly when the fixture is absent, following the
// pattern in Tests/test_factory_presets.cpp.
#include "test_harness.h"
#include "PluginProcessor.h"
#include "PhrazeVoice.h"
#include "signalsmith-stretch.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

namespace
{
    constexpr double kSampleRate = 44100.0;
    constexpr int kRootNote = 66; // Trina Choir's detected root
    constexpr double kWinFromSec = 0.5;  // analysis window start
    constexpr double kWinToSec = 2.5;    // analysis window end
    constexpr double kRenderSec = 3.0;

    juce::File findFixture()
    {
        juce::File dir = juce::File::getCurrentWorkingDirectory();
        for (int i = 0; i < 6 && dir != juce::File(); ++i)
        {
            const juce::File candidate = dir.getChildFile ("Tests")
                                            .getChildFile ("shift-diag-choir.wav");
            if (candidate.existsAsFile())
                return candidate;
            dir = dir.getParentDirectory();
        }
        return {};
    }

    bool loadWav (const juce::File& file, juce::AudioBuffer<float>& buffer, double& rateOut)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        if (reader == nullptr)
            return false;
        rateOut = reader->sampleRate;
        buffer.setSize ((int) reader->numChannels, (int) reader->lengthInSamples);
        reader->read (&buffer, 0, (int) reader->lengthInSamples, 0, true, true);
        return true;
    }

    std::vector<float> monoMix (const juce::AudioBuffer<float>& buffer)
    {
        const int n = buffer.getNumSamples();
        const int ch = buffer.getNumChannels();
        std::vector<float> mono ((size_t) n, 0.0f);
        for (int c = 0; c < ch; ++c)
        {
            const float* d = buffer.getReadPointer (c);
            for (int i = 0; i < n; ++i)
                mono[(size_t) i] += d[i] / (float) ch;
        }
        return mono;
    }

    double pearson (const std::vector<double>& a, const std::vector<double>& b)
    {
        const size_t n = std::min (a.size(), b.size());
        if (n < 3)
            return 0.0;
        double ma = 0.0, mb = 0.0;
        for (size_t i = 0; i < n; ++i) { ma += a[i]; mb += b[i]; }
        ma /= (double) n; mb /= (double) n;
        double num = 0.0, da = 0.0, db = 0.0;
        for (size_t i = 0; i < n; ++i)
        {
            num += (a[i] - ma) * (b[i] - mb);
            da += (a[i] - ma) * (a[i] - ma);
            db += (b[i] - mb) * (b[i] - mb);
        }
        return (da > 0.0 && db > 0.0) ? num / std::sqrt (da * db) : 0.0;
    }

    // DFT magnitude at one frequency over [from, to) (Hann window).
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

    // 24 log-spaced analysis frequencies, 100 Hz - 10 kHz.
    std::vector<double> analysisFreqs()
    {
        std::vector<double> freqs;
        for (int i = 0; i < 24; ++i)
            freqs.push_back (100.0 * std::pow (100.0, (double) i / 23.0));
        return freqs;
    }

    struct SegStats
    {
        double rms = 0.0;
        double peak = 0.0;
        double flatness = 0.0;      // mean spectral flatness (0..1, higher = noisier)
        double totalFlux = 0.0;
        std::vector<double> bandShares; // 5 bands, mean over 100 ms windows
        std::vector<double> env;    // RMS per 50 ms window
        std::vector<double> flux;   // spectral flux per 25 ms window
        double centroidHz = 0.0;    // energy-weighted mean frequency
    };

    // Analyse [fromSec, toSec) of mono audio. Spectra are computed
    // once on a 25 ms grid and reused for flux (25 ms), flatness
    // (25 ms) and band shares (4 x 25 ms = 100 ms).
    SegStats analyseSegment (const std::vector<float>& audio, double sampleRate,
                             double fromSec, double toSec)
    {
        SegStats st;
        const int from = (int) (fromSec * sampleRate);
        const int to = (int) std::min (toSec * sampleRate, (double) audio.size());
        if (to - from < 4096)
            return st;

        double sum2 = 0.0;
        for (int i = from; i < to; ++i)
        {
            const double s = audio[(size_t) i];
            sum2 += s * s;
            st.peak = std::max (st.peak, std::abs (s));
        }
        st.rms = std::sqrt (sum2 / (to - from));

        const auto freqs = analysisFreqs();
        const int win25 = (int) (0.025 * sampleRate);
        const int nWin = (to - from) / win25;
        // mag[w][f]: magnitude spectrum of window w.
        std::vector<std::vector<double>> mag ((size_t) nWin, std::vector<double> (freqs.size(), 0.0));
        for (int w = 0; w < nWin; ++w)
        {
            const int a = from + w * win25;
            double geoSum = 0.0, arithSum = 0.0;
            for (size_t f = 0; f < freqs.size(); ++f)
            {
                const double m = dftMag (audio, a, a + win25, freqs[f], sampleRate) + 1e-12;
                mag[(size_t) w][f] = m;
                geoSum += std::log (m);
                arithSum += m;
            }
            st.flatness += std::exp (geoSum / (double) freqs.size())
                         / (arithSum / (double) freqs.size());
        }
        st.flatness /= std::max (1, nWin);

        // Energy-weighted spectral centroid (mean frequency).
        {
            double num = 0.0, den = 0.0;
            for (int w = 0; w < nWin; ++w)
                for (size_t f = 0; f < freqs.size(); ++f)
                {
                    const double e = mag[(size_t) w][f] * mag[(size_t) w][f];
                    num += freqs[f] * e;
                    den += e;
                }
            st.centroidHz = den > 0.0 ? num / den : 0.0;
        }

        // Spectral flux: positive magnitude increases between
        // consecutive 25 ms windows, summed over frequencies.
        for (int w = 1; w < nWin; ++w)
        {
            double f = 0.0;
            for (size_t i = 0; i < freqs.size(); ++i)
                f += std::max (0.0, mag[(size_t) w][i] - mag[(size_t) (w - 1)][i]);
            st.flux.push_back (f);
            st.totalFlux += f;
        }

        // Band shares: energy in 5 bands as a fraction of the
        // 100 Hz-10 kHz total, averaged over 100 ms windows.
        const double bandEdges[6] = { 100.0, 400.0, 1000.0, 2500.0, 5000.0, 10000.0 };
        std::vector<double> shareSum (5, 0.0);
        int nBandWin = 0;
        for (int w = 0; w + 4 <= nWin; w += 4)
        {
            double bandE[5] = { 0.0, 0.0, 0.0, 0.0, 0.0 };
            double totE = 0.0;
            for (int k = 0; k < 4; ++k)
                for (size_t f = 0; f < freqs.size(); ++f)
                {
                    const double e = mag[(size_t) (w + k)][f] * mag[(size_t) (w + k)][f];
                    totE += e;
                    for (int b = 0; b < 5; ++b)
                        if (freqs[f] >= bandEdges[b] && freqs[f] < bandEdges[b + 1])
                            bandE[b] += e;
                }
            if (totE > 0.0)
            {
                for (int b = 0; b < 5; ++b)
                    shareSum[(size_t) b] += bandE[b] / totE;
                ++nBandWin;
            }
        }
        st.bandShares.assign (5, 0.0);
        for (int b = 0; b < 5; ++b)
            st.bandShares[(size_t) b] = shareSum[(size_t) b] / std::max (1, nBandWin);

        // RMS envelope, 50 ms windows.
        const int win50 = (int) (0.050 * sampleRate);
        for (int a = from; a + win50 <= to; a += win50)
        {
            double e = 0.0;
            for (int i = a; i < a + win50; ++i)
                e += (double) audio[(size_t) i] * audio[(size_t) i];
            st.env.push_back (std::sqrt (e / win50));
        }
        return st;
    }

    struct Comparison
    {
        double envCorr = 0.0;   // RMS-envelope correlation (dynamics preserved?)
        double fluxCorr = 0.0;  // spectral-flux correlation (onsets preserved?)
        double fluxRatio = 0.0; // total flux vs reference (>1 = invented transients)
        double bandDrift = 0.0; // mean |band-share difference| (timbre moved?)
        double rmsRatio = 0.0;  // overall level vs reference
    };

    Comparison compareSegs (const SegStats& a, const SegStats& ref)
    {
        Comparison c;
        c.envCorr = pearson (a.env, ref.env);
        c.fluxCorr = pearson (a.flux, ref.flux);
        c.fluxRatio = ref.totalFlux > 0.0 ? a.totalFlux / ref.totalFlux : 0.0;
        double drift = 0.0;
        for (size_t b = 0; b < 5 && b < a.bandShares.size() && b < ref.bandShares.size(); ++b)
            drift += std::abs (a.bandShares[b] - ref.bandShares[b]);
        c.bandDrift = drift / 5.0;
        c.rmsRatio = ref.rms > 0.0 ? a.rms / ref.rms : 0.0;
        return c;
    }

    // Best-lag sample correlation between two mono renders over
    // [fromSec, toSec) (lags -32..+32 samples). Only meaningful
    // when the two signals should be time-aligned (the +0
    // round-trip): 1.0 = bit-identical up to gain, lower =
    // phase smearing.
    double bestLagCorr (const std::vector<float>& a, const std::vector<float>& b,
                        double sampleRate, double fromSec, double toSec)
    {
        const int from = (int) (fromSec * sampleRate);
        const int to = (int) std::min (toSec * sampleRate, (double) std::min (a.size(), b.size()));
        double best = -1.0;
        for (int lag = -32; lag <= 32; ++lag)
        {
            std::vector<double> x, y;
            for (int i = from; i < to; ++i)
            {
                const int j = i + lag;
                if (j >= 0 && j < (int) b.size())
                {
                    x.push_back (a[(size_t) i]);
                    y.push_back (b[(size_t) j]);
                }
            }
            best = std::max (best, pearson (x, y));
        }
        return best;
    }

    // Render one note through the processor into mono audio.
    // blockSizes: empty = fixed 512-sample blocks; otherwise the
    // block sizes to use in order (cycles if the render is
    // longer). noteOffset: sample offset of the note-on inside
    // the first block (MIDI-split simulation).
    std::vector<float> renderVoiceNote (PhrazeAudioProcessor& proc, int note,
                                        const std::vector<int>& blockSizes,
                                        int noteOffset = 0)
    {
        std::vector<float> out;
        juce::MidiBuffer on;
        juce::MidiBuffer emptyMidi;
        on.addEvent (juce::MidiMessage::noteOn (1, note, 0.9f), noteOffset);
        const int totalSamples = (int) (kRenderSec * kSampleRate);
        int produced = 0;
        size_t bsIndex = 0;
        bool first = true;
        while (produced < totalSamples)
        {
            const int bs = blockSizes.empty() ? 512
                : blockSizes[bsIndex++ % blockSizes.size()];
            const int chunk = std::min (bs, totalSamples - produced);
            juce::AudioBuffer<float> block (2, chunk);
            block.clear();
            proc.processBlock (block, first ? on : emptyMidi);
            first = false;
            for (int i = 0; i < chunk; ++i)
                out.push_back (0.5f * (block.getSample (0, i) + block.getSample (1, i)));
            produced += chunk;
        }
        // Note off + drain so the next render starts clean (Note
        // mode is polyphonic; without this the previous note
        // would keep sounding into the next render).
        juce::MidiBuffer off;
        off.addEvent (juce::MidiMessage::noteOff (1, note, 0.0f), 0);
        for (int b = 0; b < 60; ++b)
        {
            juce::AudioBuffer<float> block (2, 512);
            block.clear();
            proc.processBlock (block, b == 0 ? off : emptyMidi);
        }
        return out;
    }

    // Render the stereo input through the raw Signalsmith
    // stretcher, mirroring the voice's priming exactly:
    // presetDefault, optional setFormantSemitones(0, true),
    // setTransposeSemitones, outputSeek of seekLength samples,
    // then 512-sample chunks from there. The input is read at
    // naturalRatio (sourceRate/hostRate) with Catmull-Rom, the
    // same resampling the voice uses — so hostRate != sourceRate
    // exercises the 48 kHz path.
    std::vector<float> renderRawShifter (const juce::AudioBuffer<float>& input,
                                         double sourceRate, double hostRate,
                                         double shiftSt, bool formantComp)
    {
        signalsmith::stretch::SignalsmithStretch<float> stretch { 12345 };
        stretch.presetDefault (2, (float) hostRate);
        if (formantComp)
            stretch.setFormantSemitones (0.0f, true);
        stretch.setTransposeSemitones ((float) shiftSt);

        const int seekLen = stretch.outputSeekLength (1.0f);
        const int numSamples = input.getNumSamples();
        const int lastIndex = numSamples - 1;
        const double naturalRatio = sourceRate / hostRate;
        const float* srcL = input.getReadPointer (0);
        const float* srcR = input.getReadPointer (input.getNumChannels() > 1 ? 1 : 0);

        auto readAt = [&] (double pos, int ch) {
            const float* src = ch == 0 ? srcL : srcR;
            if (pos >= (double) (lastIndex + 1))
                return 0.0f;
            const int index = (int) pos;
            const float frac = (float) (pos - (double) index);
            return PhrazeVoice::catmullRomSample (src, index, lastIndex, frac);
        };

        std::vector<float> seekL ((size_t) std::max (1, seekLen), 0.0f);
        std::vector<float> seekR ((size_t) std::max (1, seekLen), 0.0f);
        double pos = 0.0;
        for (int i = 0; i < seekLen; ++i)
        {
            seekL[(size_t) i] = readAt (pos, 0);
            seekR[(size_t) i] = readAt (pos, 1);
            pos += naturalRatio;
        }
        if (seekLen > 0)
        {
            const float* in[2] = { seekL.data(), seekR.data() };
            stretch.outputSeek (in, seekLen);
        }

        const int totalOut = (int) (kRenderSec * hostRate);
        std::vector<float> out;
        out.reserve ((size_t) totalOut);
        std::vector<float> inL (512), inR (512), outL (512), outR (512);
        int produced = 0;
        while (produced < totalOut)
        {
            const int chunk = std::min (512, totalOut - produced);
            for (int i = 0; i < chunk; ++i)
            {
                inL[(size_t) i] = readAt (pos, 0);
                inR[(size_t) i] = readAt (pos, 1);
                pos += naturalRatio;
            }
            const float* in[2] = { inL.data(), inR.data() };
            float* o[2] = { outL.data(), outR.data() };
            stretch.process (in, chunk, o, chunk);
            for (int i = 0; i < chunk; ++i)
                out.push_back (0.5f * (outL[(size_t) i] + outR[(size_t) i]));
            produced += chunk;
        }
        return out;
    }

    // Resample mono audio from one rate to another (Catmull-Rom),
    // for building the 48 kHz reference from the 44.1 kHz input.
    std::vector<float> resampleMono (const std::vector<float>& in, double fromRate,
                                     double toRate, double fromSec, double toSec)
    {
        const int lastIndex = (int) in.size() - 1;
        std::vector<float> out;
        const int n = (int) ((toSec - fromSec) * toRate);
        out.reserve ((size_t) n);
        for (int i = 0; i < n; ++i)
        {
            const double pos = (fromSec + (double) i / toRate) * fromRate;
            if (pos >= (double) (lastIndex + 1))
            {
                out.push_back (0.0f);
                continue;
            }
            const int index = (int) pos;
            out.push_back (PhrazeVoice::catmullRomSample (in.data(), index, lastIndex,
                                                           (float) (pos - (double) index)));
        }
        return out;
    }

    // Plain varispeed resampling (classic sampler): read the
    // source faster/slower, no vocoder. The output is shorter
    // (up) or longer (down) by 2^(shift/12). The reference for
    // the metrics is the input TIME-WARPED by the same rate, so
    // the comparison is content-aligned: a clean varispeed
    // should score ~1.0 on every shape metric.
    std::vector<float> renderVarispeed (const juce::AudioBuffer<float>& input,
                                        double shiftSt)
    {
        const double rate = std::pow (2.0, shiftSt / 12.0);
        const int numSamples = input.getNumSamples();
        const int lastIndex = numSamples - 1;
        const float* srcL = input.getReadPointer (0);
        const float* srcR = input.getReadPointer (input.getNumChannels() > 1 ? 1 : 0);
        std::vector<float> out;
        const int totalOut = (int) (kRenderSec * kSampleRate);
        out.reserve ((size_t) totalOut);
        double pos = 0.0;
        for (int i = 0; i < totalOut; ++i)
        {
            if (pos >= (double) (lastIndex + 1))
            {
                out.push_back (0.0f);
                continue;
            }
            const int index = (int) pos;
            const float frac = (float) (pos - (double) index);
            out.push_back (0.5f * (PhrazeVoice::catmullRomSample (srcL, index, lastIndex, frac)
                                  + PhrazeVoice::catmullRomSample (srcR, index, lastIndex, frac)));
            pos += rate;
        }
        return out;
    }

    // Time-warped reference: inputMono read at `rate` speed over
    // [fromSec, toSec) of OUTPUT time (i.e. input time
    // [fromSec*rate, toSec*rate)).
    std::vector<float> warpReference (const std::vector<float>& inputMono,
                                      double rate, double fromSec, double toSec,
                                      double sampleRate)
    {
        const int lastIndex = (int) inputMono.size() - 1;
        std::vector<float> out;
        const int n = (int) ((toSec - fromSec) * sampleRate);
        out.reserve ((size_t) n);
        for (int i = 0; i < n; ++i)
        {
            const double pos = (fromSec + (double) i / sampleRate) * rate * sampleRate;
            if (pos >= (double) (lastIndex + 1))
            {
                out.push_back (0.0f);
                continue;
            }
            const int index = (int) pos;
            out.push_back (PhrazeVoice::catmullRomSample (inputMono.data(), index, lastIndex,
                                                           (float) (pos - (double) index)));
        }
        return out;
    }

    void printRow (const char* label, const Comparison& c, double flatness)
    {
        std::printf ("shift-quality: %-28s envCorr %.3f  fluxCorr %.3f  fluxRatio %.2f  bandDrift %.3f  rmsRatio %.3f  flatness %.3f\n",
                     label, c.envCorr, c.fluxCorr, c.fluxRatio, c.bandDrift, c.rmsRatio, flatness);
    }

    // Replay the AGC update rule over the targets the voice's AGC
    // actually sees. The voice pairs the FED input chunk with the
    // OUTPUT chunk of the same process() call — but outputSeek
    // makes the output lag the fed input by seekLength (5292
    // samples), so the target is RMS(input[5292 + k*512]) /
    // RMS(output[k*512]), i.e. the input's own envelope change
    // over 0.12 s times the comp factor. The AGC activates at
    // call k=10 (cumulative 5632 >= 5292). Returns {gain, freeze
    // call (-1 = never froze in the simulated calls)}.
    std::pair<double, int> simulateAgcGain (const std::vector<float>& input,
                                            const std::vector<float>& rawRender)
    {
        double gain = 1.0;
        int freezeCall = -1;
        for (int k = 10; k < 80; ++k)
        {
            const int fedStart = 5292 + k * 512;
            const int outStart = k * 512;
            if (fedStart + 512 > (int) std::min (rawRender.size(), input.size())
                || outStart + 512 > (int) rawRender.size())
                break;
            double ei = 0.0, eo = 0.0;
            for (int i = 0; i < 512; ++i)
            {
                ei += (double) input[(size_t) (fedStart + i)] * input[(size_t) (fedStart + i)];
                eo += (double) rawRender[(size_t) (outStart + i)] * rawRender[(size_t) (outStart + i)];
            }
            const double target = std::min (8.0, std::max (0.25, std::sqrt (ei / std::max (1e-12, eo))));
            const double diff = target - gain;
            gain += diff * (diff > 0.0 ? 0.3 : 0.05);
            if (std::abs (target - gain) < 0.02)
            {
                freezeCall = k;
                break;
            }
        }
        return { gain, freezeCall };
    }

    // Pump the lazy-slice completion until the job finishes (copied
    // pattern from Tests/test_auto_slice.cpp — no message loop runs
    // in a test, so the AsyncUpdater completion must be driven).
    bool waitForLazySlice (PhrazeAudioProcessor& proc, int timeoutMs = 5000)
    {
        const auto deadline = juce::Time::getCurrentTime() + juce::RelativeTime::milliseconds (timeoutMs);
        while (proc.isLazySlicing())
        {
            proc.processPendingLazySliceUpdate();
            juce::Thread::sleep (10);
            if (juce::Time::getCurrentTime() > deadline)
                return false;
        }
        proc.processPendingLazySliceUpdate();
        return true;
    }
}

void runShiftQualityDiagTests()
{
    const juce::File fixture = findFixture();
    if (! fixture.existsAsFile())
    {
        std::printf ("shift-quality: fixture Tests/shift-diag-choir.wav not present — skipped\n");
        return;
    }

    juce::AudioBuffer<float> inputBuf;
    double inputRate = 0.0;
    CHECK (loadWav (fixture, inputBuf, inputRate));
    if (inputBuf.getNumSamples() == 0)
        return;
    CHECK (inputBuf.getNumChannels() == 2);
    CHECK_NEAR (inputRate, 44100.0, 1.0);
    const std::vector<float> inputMono = monoMix (inputBuf);
    std::printf ("shift-quality: fixture %s, %.2f s, 44.1 kHz stereo, peak %.3f rms %.3f\n",
                 fixture.getFileName().toRawUTF8(),
                 (double) inputBuf.getNumSamples() / inputRate,
                 [&] { double p = 0.0; for (float s : inputMono) p = std::max (p, (double) std::abs (s)); return p; }(),
                 [&] { double e = 0.0; for (float s : inputMono) e += (double) s * s; return std::sqrt (e / (double) inputMono.size()); }());

    const juce::File tempBank = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                    .getChildFile ("PhrazeTests-ShiftDiag");
    tempBank.deleteRecursively();
    tempBank.createDirectory();

    PhrazeAudioProcessor proc;
    auto* props = proc.getProperties();
    const juce::String previousPath = props != nullptr ? props->getValue ("soundbankPath") : juce::String();
    proc.getSoundbank().setSoundbankPath (tempBank);
    proc.getSoundbank().ensureLayout();
    CHECK (fixture.copyFileTo (tempBank.getChildFile ("samples").getChildFile ("trina-choir.wav")));
    proc.prepareToPlay (kSampleRate, 512);

    Phraze::Preset preset;
    preset.name = "ShiftDiag";
    preset.mode = Phraze::Mode::Note;
    preset.sample = "samples/trina-choir.wav";
    preset.rootNote = kRootNote;
    preset.key = 0;
    preset.scale = ScaleLock::Scale::Chromatic;
    preset.attackMs = 2.0f;   // flat envelope fast, so the window is post-decay
    preset.releaseMs = 500.0f;
    preset.voiceDb = 0.0f;
    preset.dryDb = -60.0f;
    preset.reverbDb = -60.0f;
    preset.delayMix = 0.0f;
    preset.formant = 0.0f;    // knob bypassed; this is the shifter's own comp
    preset.slicesEnabled = false;
    proc.applyPreset (preset);
    CHECK (proc.waitForSampleLoad());
    CHECK (proc.hasSample());

    const SegStats inputSeg = analyseSegment (inputMono, kSampleRate, kWinFromSec, kWinToSec);
    std::printf ("shift-quality: input segment 0.5-2.5 s: rms %.4f flatness %.3f totalFlux %.3f\n",
                 inputSeg.rms, inputSeg.flatness, inputSeg.totalFlux);
    CHECK (inputSeg.rms > 0.01);

    auto renderVoice = [&] (int shiftSt, const std::vector<int>& blockSizes = {},
                            int noteOffset = 0) {
        return renderVoiceNote (proc, kRootNote + shiftSt, blockSizes, noteOffset);
    };

    // ---- 1. Degradation curve: full voice chain, -4..+4, fixed 512 ----
    std::printf ("shift-quality: --- 1. voice chain, fixed 512 blocks, ref = voice +0 ---\n");
    std::vector<float> voiceZero = renderVoice (0);
    const SegStats zeroSeg = analyseSegment (voiceZero, kSampleRate, kWinFromSec, kWinToSec);
    CHECK (zeroSeg.rms > 0.005);
    {
        const Comparison c = compareSegs (zeroSeg, inputSeg);
        const double corr0 = bestLagCorr (voiceZero, inputMono, kSampleRate, kWinFromSec, kWinToSec);
        std::printf ("shift-quality: voice +0 vs input: sampleCorr(best lag) %.3f\n", corr0);
        printRow ("voice +0 vs input", c, zeroSeg.flatness);
        // The +0 round-trip is transparent on real audio: these
        // bounds guard it (measured 1.000 / 1.000 / 1.000).
        CHECK (corr0 > 0.99);
        CHECK (c.envCorr > 0.95);
        CHECK (c.fluxCorr > 0.95);
    }
    std::vector<std::vector<float>> voiceRenders (9);
    for (int shift = -4; shift <= 4; ++shift)
    {
        std::vector<float>& render = voiceRenders[(size_t) (shift + 4)];
        render = (shift == 0) ? voiceZero : renderVoice (shift);
        const SegStats seg = analyseSegment (render, kSampleRate, kWinFromSec, kWinToSec);
        CHECK (seg.rms > 0.005);
        char label[32];
        std::snprintf (label, sizeof (label), "voice %+d st", shift);
        printRow (label, compareSegs (seg, zeroSeg), seg.flatness);
    }

    // ---- 2. Round-trip at 0: raw stretcher +0 (comp on/off) vs input ----
    std::printf ("shift-quality: --- 2. round-trip at 0 shift, raw stretcher vs input ---\n");
    const std::vector<float> rawZeroComp = renderRawShifter (inputBuf, kSampleRate, kSampleRate, 0.0, true);
    const std::vector<float> rawZeroNoComp = renderRawShifter (inputBuf, kSampleRate, kSampleRate, 0.0, false);
    for (const auto& [label, render] : { std::pair<const char*, const std::vector<float>*> { "raw +0 comp ON", &rawZeroComp },
                                         { "raw +0 comp OFF", &rawZeroNoComp } })
    {
        const SegStats seg = analyseSegment (*render, kSampleRate, kWinFromSec, kWinToSec);
        CHECK (seg.rms > 0.005);
        const double corr = bestLagCorr (*render, inputMono, kSampleRate, kWinFromSec, kWinToSec);
        std::printf ("shift-quality: %s vs input: sampleCorr(best lag) %.3f\n", label, corr);
        printRow (label, compareSegs (seg, inputSeg), seg.flatness);
        CHECK (corr > 0.99); // raw round-trip at 0 shift is transparent
    }
    {
        // Attack window [0, 0.5] s at +0: the user hears faint
        // distortion even on the root — if the shifter's priming
        // colours the attack, it shows here (the main window
        // starts at 0.5 s, past all settling).
        const SegStats inAtt = analyseSegment (inputMono, kSampleRate, 0.0, 0.5);
        const SegStats vAtt = analyseSegment (voiceZero, kSampleRate, 0.0, 0.5);
        const SegStats rAtt = analyseSegment (rawZeroComp, kSampleRate, 0.0, 0.5);
        std::printf ("shift-quality: attack [0, 0.5] s at +0: voice vs input sampleCorr %.3f envCorr %.3f fluxCorr %.3f bandDrift %.3f rmsRatio %.3f; raw comp ON vs input sampleCorr %.3f envCorr %.3f\n",
                     bestLagCorr (voiceZero, inputMono, kSampleRate, 0.0, 0.5),
                     pearson (vAtt.env, inAtt.env), pearson (vAtt.flux, inAtt.flux),
                     [&] { double d = 0.0; for (size_t b = 0; b < 5; ++b) d += std::abs (vAtt.bandShares[b] - inAtt.bandShares[b]); return d / 5.0; }(),
                     vAtt.rms / std::max (1e-9, inAtt.rms),
                     bestLagCorr (rawZeroComp, inputMono, kSampleRate, 0.0, 0.5),
                     pearson (rAtt.env, inAtt.env));
        // The AGC's target series at +0 and +4 (comp ON): per
        // 512-sample chunk inRms/outRms from activation (sample
        // 5292 = seekLength) onward. If the early targets spike,
        // the asymmetric slew (0.3 up / 0.05 down) + freeze-on-
        // proximity locks the gain too high — that is the AGC
        // overshoot mechanism, measured directly.
        auto printTargets = [&] (const std::vector<float>& rawRender, const char* label) {
            std::printf ("shift-quality: AGC targets %s (inRms/outRms per 512 chunk from 0.12 s):", label);
            double mn = 1e9, mx = 0.0, mean = 0.0;
            int n = 0;
            for (int c = 0; c < 30; ++c)
            {
                const int s = 5292 + c * 512;
                if (s + 512 > (int) std::min (rawRender.size(), inputMono.size()))
                    break;
                double ei = 0.0, eo = 0.0;
                for (int i = s; i < s + 512; ++i)
                {
                    ei += (double) inputMono[(size_t) i] * inputMono[(size_t) i];
                    eo += (double) rawRender[(size_t) i] * rawRender[(size_t) i];
                }
                const double t = std::sqrt (ei / std::max (1e-12, eo));
                mn = std::min (mn, t); mx = std::max (mx, t); mean += t; ++n;
                if (c < 12)
                    std::printf (" %.2f", t);
            }
            std::printf (" ... mean %.2f min %.2f max %.2f (n=%d)\n", mean / std::max (1, n), mn, mx, n);
        };
        printTargets (rawZeroComp, "+0 comp ON");
        // Gain trajectory at +0: per-50 ms envelope ratio
        // voice/raw over the first 1.0 s. The targets above are
        // exactly 1.00 from 0.12 s on, so the AGC should have
        // stayed at 1.0 — yet the voice +0 render is 1.107x the
        // input (implied gain ~1.54 if the ADSR factor is 0.72).
        // This shows WHEN the extra gain appears: a flat 1.107
        // from the start means the ADSR factor is not 0.72 (or
        // the gain froze before 0.12 s); a ramp in the first
        // 0.2 s is the ADSR attack/decay shape.
        {
            const SegStats v0 = analyseSegment (voiceZero, kSampleRate, 0.0, 1.0);
            const SegStats r0 = analyseSegment (rawZeroComp, kSampleRate, 0.0, 1.0);
            std::printf ("shift-quality: voice/raw +0 env ratio per 50 ms (first 1.0 s):");
            for (size_t i = 0; i < v0.env.size() && i < r0.env.size(); ++i)
                std::printf (" %.2f", r0.env[i] > 1e-6 ? v0.env[i] / r0.env[i] : 0.0);
            std::printf ("\n");
        }
    }
    {
        // Voice +0 vs raw +0 comp ON: same comp, difference is the
        // AGC + ADSR + voice plumbing.
        const SegStats rawSeg = analyseSegment (rawZeroComp, kSampleRate, kWinFromSec, kWinToSec);
        printRow ("voice +0 vs raw +0 comp ON", compareSegs (zeroSeg, rawSeg), zeroSeg.flatness);
        // AGC simulation at +0: the misaligned targets predict
        // the frozen gain; compare with the measured implied gain
        // (voice/raw rms ratio / 0.72 ADSR factor).
        const auto sim0 = simulateAgcGain (inputMono, rawZeroComp);
        std::printf ("shift-quality: AGC simulation +0: predicted frozen gain %.3f (froze at call %d), measured implied gain %.3f\n",
                     sim0.first, sim0.second, (zeroSeg.rms / std::max (1e-9, rawSeg.rms)) / 0.72);
        // The simulation replays the AGC rule over the misaligned
        // targets and predicts the frozen gain (measured 1.538,
        // predicted 1.477): agreement locks in the mechanism —
        // the AGC measures the input's envelope slope over the
        // 0.12 s seek, not the comp factor.
        CHECK (std::abs (sim0.first - (zeroSeg.rms / std::max (1e-9, rawSeg.rms)) / 0.72) < 0.5);
    }

    // ---- 3. Formant-comp ablation at +/-2, +/-4 (raw stretcher) ----
    std::printf ("shift-quality: --- 3. raw stretcher, comp ON vs OFF, ref = input ---\n");
    std::vector<std::vector<float>> rawComp (9), rawNoComp (9);
    for (int shift : { -4, -2, 2, 4 })
    {
        rawComp[(size_t) (shift + 4)] = renderRawShifter (inputBuf, kSampleRate, kSampleRate, (double) shift, true);
        rawNoComp[(size_t) (shift + 4)] = renderRawShifter (inputBuf, kSampleRate, kSampleRate, (double) shift, false);
        for (const auto& [tag, render] : { std::pair<const char*, const std::vector<float>*> { "comp ON", &rawComp[(size_t) (shift + 4)] },
                                            { "comp OFF", &rawNoComp[(size_t) (shift + 4)] } })
        {
            const SegStats seg = analyseSegment (*render, kSampleRate, kWinFromSec, kWinToSec);
            CHECK (seg.rms > 0.005);
            char label[32];
            std::snprintf (label, sizeof (label), "raw %+d st %s", shift, tag);
            printRow (label, compareSegs (seg, inputSeg), seg.flatness);
            // The bare shifter (comp OFF) preserves the envelope
            // at +/-4 (measured 0.970 / 0.955): this guards the
            // shifter itself. The comp-ON envelope collapse
            // (0.535 / 0.696) is printed, not asserted — it is
            // the bug this diagnostic documents, and asserting
            // it would bake the bug in.
            if (std::string (tag) == "comp OFF")
                CHECK (compareSegs (seg, inputSeg).envCorr > 0.90);
        }
    }
    // Spectral centroids: a correct +4 shift moves the centroid
    // up ~x1.26 if the formants move with the pitch (comp OFF),
    // and leaves it near the input if the formants are held
    // (comp ON). This also verifies the comp-OFF renders really
    // are shifting pitch (not passing through unchanged).
    {
        const double cIn = inputSeg.centroidHz;
        const double cP4 = analyseSegment (rawComp[8], kSampleRate, kWinFromSec, kWinToSec).centroidHz;
        const double cP4o = analyseSegment (rawNoComp[8], kSampleRate, kWinFromSec, kWinToSec).centroidHz;
        const double cM4 = analyseSegment (rawComp[0], kSampleRate, kWinFromSec, kWinToSec).centroidHz;
        const double cM4o = analyseSegment (rawNoComp[0], kSampleRate, kWinFromSec, kWinToSec).centroidHz;
        std::printf ("shift-quality: centroids (Hz): input %.0f | +4 comp ON %.0f (x%.2f) comp OFF %.0f (x%.2f, expect x1.26) | -4 comp ON %.0f (x%.2f) comp OFF %.0f (x%.2f, expect x0.79)\n",
                     cIn, cP4, cP4 / cIn, cP4o, cP4o / cIn, cM4, cM4 / cIn, cM4o, cM4o / cIn);
    }

    // ---- 4. AGC inference at +/-4: voice (AGC on) vs raw comp ON ----
    // Per-window RMS ratio voice/raw ~= 0.72 (ADSR sustain 0.8 x
    // velocity 0.9) x agcGain. Mean ratio / 0.72 = the frozen gain;
    // wander of the ratio = AGC instability. Also cross-check the
    // comp's own level factor: raw comp ON / raw comp OFF RMS.
    // The AGC target series at +4 (see the lambda in section 2):
    // per-chunk inRms/outRms from activation onward.
    {
        const auto& rawPlus4 = rawComp[8];
        std::printf ("shift-quality: AGC targets +4 comp ON (inRms/outRms per 512 chunk from 0.12 s):");
        double mn = 1e9, mx = 0.0, mean = 0.0;
        int n = 0;
        for (int c = 0; c < 30; ++c)
        {
            const int s = 5292 + c * 512;
            if (s + 512 > (int) std::min (rawPlus4.size(), inputMono.size()))
                break;
            double ei = 0.0, eo = 0.0;
            for (int i = s; i < s + 512; ++i)
            {
                ei += (double) inputMono[(size_t) i] * inputMono[(size_t) i];
                eo += (double) rawPlus4[(size_t) i] * rawPlus4[(size_t) i];
            }
            const double t = std::sqrt (ei / std::max (1e-12, eo));
            mn = std::min (mn, t); mx = std::max (mx, t); mean += t; ++n;
            if (c < 12)
                std::printf (" %.2f", t);
        }
        std::printf (" ... mean %.2f min %.2f max %.2f (n=%d)\n", mean / std::max (1, n), mn, mx, n);
    }
    std::printf ("shift-quality: --- 4. AGC: voice vs raw comp ON (same comp) ---\n");
    for (int shift : { -4, 4 })
    {
        const SegStats vSeg = analyseSegment (voiceRenders[(size_t) (shift + 4)], kSampleRate, kWinFromSec, kWinToSec);
        const SegStats rSeg = analyseSegment (rawComp[(size_t) (shift + 4)], kSampleRate, kWinFromSec, kWinToSec);
        const SegStats rNoSeg = analyseSegment (rawNoComp[(size_t) (shift + 4)], kSampleRate, kWinFromSec, kWinToSec);
        std::vector<double> ratio;
        for (size_t i = 0; i < vSeg.env.size() && i < rSeg.env.size(); ++i)
            if (rSeg.env[i] > 1e-6)
                ratio.push_back (vSeg.env[i] / rSeg.env[i]);
        double mean = 0.0;
        for (double r : ratio) mean += r;
        mean /= (double) std::max<size_t> (1, ratio.size());
        double var = 0.0, maxDev = 0.0;
        for (double r : ratio)
        {
            var += (r - mean) * (r - mean);
            maxDev = std::max (maxDev, std::abs (r - mean) / mean);
        }
        const double wander = ratio.empty() ? 0.0 : std::sqrt (var / (double) ratio.size()) / mean;
        std::printf ("shift-quality: AGC %+d st: voice/raw env ratio mean %.3f -> implied frozen agcGain %.3f "
                     "(0.72 = ADSR only), wander (std/mean) %.3f, max dev %.3f; comp level factor (raw compON/compOFF rms) %.3f; "
                     "voice-vs-raw envCorr %.3f fluxCorr %.3f bandDrift %.3f\n",
                     shift, mean, mean / 0.72, wander, maxDev,
                     rSeg.rms / std::max (1e-9, rNoSeg.rms),
                     pearson (vSeg.env, rSeg.env), pearson (vSeg.flux, rSeg.flux),
                     [&] { double d = 0.0; for (size_t b = 0; b < 5; ++b) d += std::abs (vSeg.bandShares[b] - rSeg.bandShares[b]); return d / 5.0; }());
        const auto sim = simulateAgcGain (inputMono, rawComp[(size_t) (shift + 4)]);
        std::printf ("shift-quality:   AGC simulation %+d st: predicted frozen gain %.3f (froze at call %d), measured implied gain %.3f\n",
                     shift, sim.first, sim.second, mean / 0.72);
        CHECK (std::abs (sim.first - mean / 0.72) < 0.5);
    }

    // ---- 5. Variable block sizes (FL Studio) ----
    std::printf ("shift-quality: --- 5. variable blocks (32-2048, seeded), ref = voice +0 fixed ---\n");
    std::mt19937 rng (1234);
    std::uniform_int_distribution<int> blockDist (32, 2048);
    std::vector<int> varBlocks;
    for (int i = 0; i < 200; ++i)
        varBlocks.push_back (blockDist (rng));
    for (int shift : { 0, 2, 4, -4 })
    {
        const std::vector<float> render = renderVoice (shift, varBlocks);
        const SegStats seg = analyseSegment (render, kSampleRate, kWinFromSec, kWinToSec);
        CHECK (seg.rms > 0.005);
        char label[40];
        std::snprintf (label, sizeof (label), "voice %+d st VAR blocks", shift);
        printRow (label, compareSegs (seg, zeroSeg), seg.flatness);
        // Implied frozen gain for this block pattern (vs raw comp ON).
        const SegStats rSeg = (shift == 0)
            ? analyseSegment (rawZeroComp, kSampleRate, kWinFromSec, kWinToSec)
            : analyseSegment (rawComp[(size_t) (shift + 4)], kSampleRate, kWinFromSec, kWinToSec);
        std::vector<double> ratio;
        for (size_t i = 0; i < seg.env.size() && i < rSeg.env.size(); ++i)
            if (rSeg.env[i] > 1e-6)
                ratio.push_back (seg.env[i] / rSeg.env[i]);
        double mean = 0.0;
        for (double r : ratio) mean += r;
        mean /= (double) std::max<size_t> (1, ratio.size());
        double var = 0.0;
        for (double r : ratio) var += (r - mean) * (r - mean);
        const double wander = ratio.empty() ? 0.0 : std::sqrt (var / (double) ratio.size()) / mean;
        std::printf ("shift-quality:   var-blocks %+d st: implied frozen agcGain %.3f, ratio wander %.3f\n",
                     shift, mean / 0.72, wander);
    }
    {
        // MIDI-split: the note starts mid-block (offset 300 in a
        // 512 block), then variable blocks.
        std::vector<int> splitBlocks;
        splitBlocks.push_back (512);
        for (int b : varBlocks) splitBlocks.push_back (b);
        const std::vector<float> render = renderVoice (4, splitBlocks, 300);
        const SegStats seg = analyseSegment (render, kSampleRate, kWinFromSec, kWinToSec);
        CHECK (seg.rms > 0.005);
        printRow ("voice +4 st MIDI-split", compareSegs (seg, zeroSeg), seg.flatness);
    }

    // ---- 6. Host rate 48 kHz, 44.1 kHz sample ----
    std::printf ("shift-quality: --- 6. host 48 kHz, ref = input resampled to 48 kHz ---\n");
    const std::vector<float> input48 = resampleMono (inputMono, kSampleRate, 48000.0, 0.0,
                                                      (double) inputBuf.getNumSamples() / kSampleRate);
    const SegStats input48Seg = analyseSegment (input48, 48000.0, kWinFromSec, kWinToSec);
    PhrazeAudioProcessor proc48;
    proc48.getSoundbank().setSoundbankPath (tempBank);
    proc48.prepareToPlay (48000.0, 512);
    proc48.applyPreset (preset);
    CHECK (proc48.waitForSampleLoad());
    CHECK (proc48.hasSample());
    std::vector<float> render48Plus4;
    for (int shift : { 0, 4 })
    {
        std::vector<float> render;
        {
            juce::MidiBuffer on;
            juce::MidiBuffer emptyMidi;
            on.addEvent (juce::MidiMessage::noteOn (1, kRootNote + shift, 0.9f), 0);
            const int totalSamples = (int) (kRenderSec * 48000.0);
            int produced = 0;
            bool first = true;
            while (produced < totalSamples)
            {
                const int chunk = std::min (512, totalSamples - produced);
                juce::AudioBuffer<float> block (2, chunk);
                block.clear();
                proc48.processBlock (block, first ? on : emptyMidi);
                first = false;
                for (int i = 0; i < chunk; ++i)
                    render.push_back (0.5f * (block.getSample (0, i) + block.getSample (1, i)));
                produced += chunk;
            }
        }
        if (shift == 4)
            render48Plus4 = render;
        const SegStats seg = analyseSegment (render, 48000.0, kWinFromSec, kWinToSec);
        CHECK (seg.rms > 0.005);
        char label[32];
        std::snprintf (label, sizeof (label), "voice %+d st @48k", shift);
        printRow (label, compareSegs (seg, input48Seg), seg.flatness);
        if (shift == 0)
            std::printf ("shift-quality: voice +0 @48k vs input48: sampleCorr(best lag) %.3f\n",
                         bestLagCorr (render, input48, 48000.0, kWinFromSec, kWinToSec));
    }
    {
        const std::vector<float> raw48 = renderRawShifter (inputBuf, kSampleRate, 48000.0, 4.0, true);
        const SegStats seg = analyseSegment (raw48, 48000.0, kWinFromSec, kWinToSec);
        CHECK (seg.rms > 0.005);
        printRow ("raw +4 st comp ON @48k", compareSegs (seg, input48Seg), seg.flatness);
        // AGC inference at 48 kHz: voice +4 vs raw +4 env ratio.
        // The voice +4 @48k flux was much worse than @44.1k — if
        // the ratio wanders here (gain never freezing), the AGC
        // is amplitude-modulating the output at 48 kHz.
        const SegStats v48Seg = analyseSegment (render48Plus4, 48000.0, kWinFromSec, kWinToSec);
        std::vector<double> ratio;
        for (size_t i = 0; i < v48Seg.env.size() && i < seg.env.size(); ++i)
            if (seg.env[i] > 1e-6)
                ratio.push_back (v48Seg.env[i] / seg.env[i]);
        double mean = 0.0;
        for (double r : ratio) mean += r;
        mean /= (double) std::max<size_t> (1, ratio.size());
        double var = 0.0, maxDev = 0.0;
        for (double r : ratio)
        {
            var += (r - mean) * (r - mean);
            maxDev = std::max (maxDev, std::abs (r - mean) / mean);
        }
        std::printf ("shift-quality: AGC +4 st @48k: voice/raw env ratio mean %.3f -> implied frozen agcGain %.3f, wander %.3f, max dev %.3f (44.1k: gain 2.261, wander 0.000)\n",
                     mean, mean / 0.72,
                     ratio.empty() ? 0.0 : std::sqrt (var / (double) ratio.size()) / mean, maxDev);
    }
    proc48.releaseResources();

    // ---- 7. Slices ON vs OFF at +4 (quick confirmation only) ----
    std::printf ("shift-quality: --- 7. slices ON vs OFF at +4 (confirmation) ---\n");
    {
        PhrazeAudioProcessor procSlices;
        procSlices.getSoundbank().setSoundbankPath (tempBank);
        procSlices.prepareToPlay (kSampleRate, 512);
        Phraze::Preset slicePreset = preset;
        slicePreset.name = "ShiftDiagSlices";
        slicePreset.slicesEnabled = true;
        const juce::File saved = procSlices.getPresets().savePreset (slicePreset, false);
        CHECK (saved.existsAsFile());
        int sliceIndex = -1;
        for (size_t i = 0; i < procSlices.getPresets().getEntries().size(); ++i)
            if (procSlices.getPresets().getEntries()[i].name == "ShiftDiagSlices")
                sliceIndex = (int) i;
        CHECK (sliceIndex >= 0);
        procSlices.loadPresetAtIndex (sliceIndex);
        CHECK (procSlices.waitForSampleLoad());
        CHECK (waitForLazySlice (procSlices));
        CHECK (! procSlices.isLazySlicing());
        const auto slices = procSlices.getActiveSlices();
        std::printf ("shift-quality: lazy slices on Trina Choir: %d slices\n", (int) slices.size());
        CHECK (! slices.empty());
        for (size_t i = 0; i < slices.size(); ++i)
            std::printf ("shift-quality:   slice %d: %.3f-%.3f s (%.3f s)\n", (int) i,
                         slices[i].first, slices[i].second, slices[i].second - slices[i].first);
        const int idx4 = PhrazeSound::sliceIndexForNote (kRootNote + 4, kRootNote, (int) slices.size());
        std::printf ("shift-quality: root+4 plays slice %d (%.3f-%.3f s, %.3f s)\n", idx4,
                     slices[(size_t) idx4].first, slices[(size_t) idx4].second,
                     slices[(size_t) idx4].second - slices[(size_t) idx4].first);
        // The onset detector finds no onsets on this continuous
        // pad, so it falls back to equal 0.5 s divisions: 13
        // slices over 6.4 s, and root+4 plays slice 4. This
        // confirms the mapping the user asked about — keys above
        // the last slice would clamp to slice 12, but root+4 is
        // well inside the range.
        CHECK (slices.size() == 13);
        CHECK (idx4 == 4);
        CHECK_NEAR (slices[(size_t) idx4].second - slices[(size_t) idx4].first, 0.492, 0.01);
        const std::vector<float> sliced = renderVoiceNote (procSlices, kRootNote + 4, {});
        // The slice is only 0.492 s long, so it plays in the first
        // ~0.5 s of the render: analyse [0.15, 0.49] s (past the
        // 0.12 s shifter settle) for both renders, not the
        // [0.5, 2.5] s window — that window is silent for the
        // sliced render because the slice already ended.
        const SegStats slicedSeg = analyseSegment (sliced, kSampleRate, 0.15, 0.49);
        const SegStats plainSeg = analyseSegment (voiceRenders[8], kSampleRate, 0.15, 0.49);
        CHECK (slicedSeg.rms > 0.005);
        printRow ("voice +4 st slices ON", compareSegs (slicedSeg, zeroSeg), slicedSeg.flatness);
        std::printf ("shift-quality: slices ON vs OFF at +4: envCorr %.3f fluxCorr %.3f bandDrift %.3f\n",
                     pearson (slicedSeg.env, plainSeg.env), pearson (slicedSeg.flux, plainSeg.flux),
                     [&] { double d = 0.0; for (size_t b = 0; b < 5; ++b) d += std::abs (slicedSeg.bandShares[b] - plainSeg.bandShares[b]); return d / 5.0; }());
        procSlices.releaseResources();
    }

    // ---- 8. Varispeed reference: plain resampling, no vocoder ----
    // The comparison point for the fix decision: if varispeed at
    // +/-4 keeps the original intact while the vocoder destroys
    // it, the problem is architectural (duration-preserving
    // shifting forces the vocoder), not a tuning tweak.
    std::printf ("shift-quality: --- 8. varispeed reference (no vocoder), ref = time-warped input ---\n");
    for (int shift : { -4, 4 })
    {
        const double rate = std::pow (2.0, (double) shift / 12.0);
        const std::vector<float> vs = renderVarispeed (inputBuf, (double) shift);
        // Warped reference on the same absolute timeline as the
        // render (output time 0-3 s), so [0.5, 2.5] s analyses
        // align sample-for-sample.
        const std::vector<float> warped = warpReference (inputMono, rate, 0.0, kRenderSec, kSampleRate);
        const SegStats vsSeg = analyseSegment (vs, kSampleRate, kWinFromSec, kWinToSec);
        const SegStats wSeg = analyseSegment (warped, kSampleRate, kWinFromSec, kWinToSec);
        CHECK (vsSeg.rms > 0.005);
        char label[32];
        std::snprintf (label, sizeof (label), "varispeed %+d st", shift);
        const Comparison vsCmp = compareSegs (vsSeg, wSeg);
        printRow (label, vsCmp, vsSeg.flatness);
        const double vsCorr = bestLagCorr (vs, warped, kSampleRate, kWinFromSec, kWinToSec);
        std::printf ("shift-quality: varispeed %+d st vs warped input: sampleCorr(best lag) %.3f, centroid %.0f Hz (x%.2f, expect x%.2f)\n",
                     shift, vsCorr,
                     vsSeg.centroidHz, vsSeg.centroidHz / std::max (1.0, wSeg.centroidHz), rate);
        // Varispeed keeps the original intact (measured 1.000 on
        // every shape metric at both +/-4): the reference point
        // that proves the destruction is the vocoder, not the
        // shift itself.
        CHECK (vsCmp.envCorr > 0.99);
        CHECK (vsCmp.fluxCorr > 0.99);
        CHECK (vsCorr > 0.99);
    }

    if (props != nullptr)
        props->setValue ("soundbankPath", previousPath);
    tempBank.deleteRecursively();
}
