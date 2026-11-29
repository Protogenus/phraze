#include "PitchDetector.h"
#include <cmath>
#include <vector>
#include <algorithm>

namespace Phraze
{
    namespace
    {
        constexpr double kRmsFloor = 0.001;   // -60 dBFS: below this is silence
        constexpr double kSupportFraction = 0.01; // harmonic slot counts if > 1% of max magnitude
        constexpr int kMinSupport = 3;
        constexpr double kGridStepBins = 0.25; // log-HPS grid resolution, in bins
        constexpr double kEpsilon = 1e-12;     // keeps log() finite on empty bins
    }

    DetectedPitch PitchDetector::detectRootNote (const juce::AudioBuffer<float>& buffer,
                                                 double sampleRate)
    {
        DetectedPitch result;
        const int numSamples = buffer.getNumSamples();
        const int numChannels = buffer.getNumChannels();
        if (numSamples < fftSize || numChannels < 1 || sampleRate <= 0.0)
            return result;

        // Loudest fftSize window, by RMS (hop 4096 samples).
        // Mixing to mono first keeps the scan cheap and the
        // detector independent of channel layout.
        const int hop = 4096;
        double bestRms = 0.0;
        int bestStart = 0;
        for (int start = 0; start + fftSize <= numSamples; start += hop)
        {
            double sum = 0.0;
            for (int i = 0; i < fftSize; ++i)
            {
                double s = 0.0;
                for (int ch = 0; ch < numChannels; ++ch)
                    s += buffer.getSample (ch, start + i);
                s /= (double) numChannels;
                sum += s * s;
            }
            const double rms = std::sqrt (sum / fftSize);
            if (rms > bestRms)
            {
                bestRms = rms;
                bestStart = start;
            }
        }
        if (bestRms < kRmsFloor)
            return result; // silence: no pitch to detect

        // Mono, Hann-windowed, into the FFT input (first half of
        // the 2*fftSize working array).
        std::vector<float> fftData ((size_t) fftSize * 2, 0.0f);
        for (int i = 0; i < fftSize; ++i)
        {
            double s = 0.0;
            for (int ch = 0; ch < numChannels; ++ch)
                s += buffer.getSample (ch, bestStart + i);
            s /= (double) numChannels;
            // Hann window.
            const double w = 0.5 * (1.0 - std::cos (2.0 * juce::MathConstants<double>::pi
                                                     * (double) i / (double) (fftSize - 1)));
            fftData[(size_t) i] = (float) (s * w);
        }

        juce::dsp::FFT fft (fftOrder);
        fft.performFrequencyOnlyForwardTransform (fftData.data(), true);
        // fftData[0..fftSize/2] now holds the magnitudes.
        const int numBins = fftSize / 2;
        const double binHz = sampleRate / fftSize;

        auto magnitudeAt = [&] (double bin) -> double
        {
            // Linear interpolation at fractional bins.
            const int i = (int) std::floor (bin);
            const double frac = bin - (double) i;
            if (i < 0)
                return 0.0;
            if (i + 1 > numBins)
                return (i <= numBins) ? fftData[(size_t) i] : 0.0;
            return fftData[(size_t) i] * (1.0 - frac) + fftData[(size_t) i + 1] * frac;
        };

        const double loBin = minHz / binHz;
        const double hiBin = maxHz / binHz;
        double maxMag = 0.0;
        for (int b = (int) std::ceil (loBin); b <= (int) std::floor (hiBin) && b <= numBins; ++b)
            maxMag = std::max (maxMag, (double) fftData[(size_t) b]);
        if (maxMag <= 0.0)
            return result;

        // Log-HPS on a 0.25-bin grid.
        std::vector<double> gridBins;
        std::vector<double> gridValues;
        double bestValue = -1e30;
        double bestBin = loBin;
        size_t bestIdx = 0;
        for (double k = loBin; k <= hiBin; k += kGridStepBins)
        {
            double lh = 0.0;
            for (int h = 1; h <= 5; ++h)
                lh += std::log (magnitudeAt (k * h) + kEpsilon);
            gridBins.push_back (k);
            gridValues.push_back (lh);
            if (lh > bestValue)
            {
                bestValue = lh;
                bestBin = k;
                bestIdx = gridBins.size() - 1;
            }
        }
        if (gridValues.empty())
            return result;

        // Confidence gates: level (peak vs median) and
        // prominence (peak vs one-semitone neighbours).
        std::vector<double> sortedValues = gridValues;
        std::sort (sortedValues.begin(), sortedValues.end());
        const double median = sortedValues[sortedValues.size() / 2];
        result.level = (float) (bestValue - median);

        const double semiBins = bestBin * (std::pow (2.0, 1.0 / 12.0) - 1.0);
        double awayMax = -1e30;
        for (size_t i = 0; i < gridBins.size(); ++i)
        {
            const double d = std::abs (gridBins[i] - bestBin);
            if (d >= semiBins * 0.8 && d <= semiBins * 1.5)
                awayMax = std::max (awayMax, gridValues[i]);
        }
        result.prominence = (float) (awayMax > -1e29 ? bestValue - awayMax : 0.0);

        if (result.level < minLevel || result.prominence < minProminence)
            return result;

        // Parabolic interpolation of the log-HPS peak.
        double freqHz = 0.0;
        if (bestIdx > 0 && bestIdx + 1 < gridBins.size())
        {
            const double a = gridValues[bestIdx - 1];
            const double b = gridValues[bestIdx];
            const double c = gridValues[bestIdx + 1];
            const double denom = a - 2.0 * b + c;
            double shift = (std::abs (denom) > 1e-12) ? 0.5 * (a - c) / denom : 0.0;
            shift = std::max (-0.5, std::min (0.5, shift));
            freqHz = (bestBin + shift * kGridStepBins) * binHz;
        }
        else
        {
            freqHz = bestBin * binHz;
        }

        // Harmonic support: a near-pure tone has no harmonic
        // series, so the HPS peak is meaningless there — use the
        // strongest spectral peak instead.
        int support = 0;
        for (int h = 1; h <= 5; ++h)
            if (magnitudeAt (bestBin * h) > kSupportFraction * maxMag)
                ++support;
        if (support < kMinSupport)
        {
            int peakBin = (int) std::ceil (loBin);
            double peakMag = -1.0;
            for (int b = (int) std::ceil (loBin); b <= (int) std::floor (hiBin) && b <= numBins; ++b)
            {
                if (fftData[(size_t) b] > peakMag)
                {
                    peakMag = fftData[(size_t) b];
                    peakBin = b;
                }
            }
            // Parabolic interpolation on log magnitude: the raw
            // bin is up to half a bin (1.35 Hz) off, which is
            // ~2% at the bottom of the range — too coarse for a
            // frequency estimate even though the MIDI note is
            // usually still right.
            double peakFreqBin = (double) peakBin;
            if (peakBin > 0 && peakBin < numBins)
            {
                const double a = std::log (fftData[(size_t) peakBin - 1] + kEpsilon);
                const double b = std::log (fftData[(size_t) peakBin] + kEpsilon);
                const double c = std::log (fftData[(size_t) peakBin + 1] + kEpsilon);
                const double denom = a - 2.0 * b + c;
                double shift = (std::abs (denom) > 1e-12) ? 0.5 * (a - c) / denom : 0.0;
                shift = std::max (-0.5, std::min (0.5, shift));
                peakFreqBin = peakBin + shift;
            }
            freqHz = peakFreqBin * binHz;
        }

        result.frequencyHz = (float) freqHz;
        int midi = (int) std::lround (69.0 + 12.0 * std::log2 (freqHz / 440.0));
        result.midiNote = juce::jlimit (24, 96, midi);
        result.found = true;
        return result;
    }
}
