#include "SliceDetector.h"
#include <algorithm>
#include <cmath>

namespace
{
    // Frame RMS in dB, mono-mixed, window 1024 / hop 512.
    std::vector<double> frameLevelsDb (const juce::AudioBuffer<float>& buffer,
                                       double sampleRate, int startSample, int endSample)
    {
        constexpr int window = 1024;
        constexpr int hop = 512;
        const int numChannels = buffer.getNumChannels();
        std::vector<double> levels;
        if (endSample <= startSample || numChannels <= 0)
            return levels;

        for (int pos = startSample; pos < endSample; pos += hop)
        {
            const int n = juce::jmin (window, endSample - pos);
            double sum = 0.0;
            for (int i = 0; i < n; ++i)
            {
                double s = 0.0;
                for (int ch = 0; ch < numChannels; ++ch)
                    s += buffer.getSample (ch, pos + i);
                s /= (double) numChannels;
                sum += s * s;
            }
            const double rms = std::sqrt (sum / (double) juce::jmax (1, n));
            levels.push_back (20.0 * std::log10 (rms + 1e-9));
        }
        (void) sampleRate;
        return levels;
    }

    double percentile (std::vector<double> values, double p)
    {
        if (values.empty())
            return -90.0;
        std::sort (values.begin(), values.end());
        const double idx = p * (double) (values.size() - 1);
        const size_t lo = (size_t) std::floor (idx);
        const size_t hi = (size_t) std::ceil (idx);
        return values[lo] + (values[hi] - values[lo]) * (idx - (double) lo);
    }
}

std::vector<std::pair<double, double>> SliceDetector::equalSlices (double startSec, double endSec)
{
    std::vector<std::pair<double, double>> slices;
    const double length = endSec - startSec;
    if (length <= 0.0)
        return slices;
    if (length < 2.0 * kMinSliceSec)
    {
        slices.emplace_back (startSec, endSec);
        return slices;
    }
    const int count = juce::jlimit (2, kMaxSlices,
                                    (int) std::llround (length / kFallbackSliceSec));
    const double step = length / (double) count;
    for (int i = 0; i < count; ++i)
        slices.emplace_back (startSec + step * i, startSec + step * (i + 1));
    slices.back().second = endSec;
    return slices;
}

std::vector<std::pair<double, double>> SliceDetector::detectSlices (
    const juce::AudioBuffer<float>& buffer, double sampleRate,
    double startSec, double endSec)
{
    const double lengthSec = endSec - startSec;
    if (lengthSec <= 0.0 || sampleRate <= 0.0 || buffer.getNumSamples() <= 0)
        return {};

    const int startSample = (int) std::llround (startSec * sampleRate);
    const int endSample = (int) std::llround (endSec * sampleRate);
    const int fileSamples = buffer.getNumSamples();
    const int s0 = juce::jlimit (0, fileSamples, startSample);
    const int s1 = juce::jlimit (0, fileSamples, endSample);
    if (s1 <= s0)
        return { { startSec, endSec } };

    // Short region: not enough room for two real slices.
    if (lengthSec < 2.0 * kMinSliceSec)
        return { { startSec, endSec } };

    constexpr int hop = 512;
    const double hopSec = (double) hop / sampleRate;
    const std::vector<double> levels = frameLevelsDb (buffer, sampleRate, s0, s1);
    if (levels.size() < 4)
        return equalSlices (startSec, endSec);

    // Adaptive threshold: 12 dB above the region's own quiet
    // floor (20th percentile), clamped to a sane band. A vocal
    // phrase's gaps sit near the floor and its syllables well
    // above it; a file that is uniformly loud gets a threshold
    // near its own level, so no false onsets fire.
    const double noise = percentile (levels, 0.20);
    const double threshold = juce::jlimit (-45.0, -12.0, noise + 12.0);

    // A quiet gap is ~60 ms of frames below the threshold.
    const int minQuietFrames = juce::jmax (1, (int) std::llround (0.060 / hopSec));
    std::vector<double> boundaries;
    boundaries.push_back (startSec); // slice 0 always starts here

    int quietRun = 0;
    bool inSlice = levels[0] > threshold;
    for (size_t i = 0; i < levels.size(); ++i)
    {
        if (levels[i] > threshold)
        {
            if (! inSlice && quietRun >= minQuietFrames)
            {
                // Onset: first loud frame after a real gap.
                boundaries.push_back (startSec + (double) i * hopSec);
                inSlice = true;
            }
            else if (! inSlice)
            {
                // Loud again but the gap was too short to be a
                // boundary (a dip inside one syllable).
                inSlice = true;
            }
            quietRun = 0;
        }
        else
        {
            ++quietRun;
            if (inSlice && quietRun >= minQuietFrames)
                inSlice = false;
        }
    }

    // Merge slices shorter than the minimum: walk the boundaries
    // in order, skipping any that would start a slice shorter
    // than kMinSliceSec (it merges forward into the next slice);
    // if the final slice is too short, drop its start boundary
    // instead (it merges backward).
    std::vector<double> kept;
    kept.push_back (boundaries[0]);
    for (size_t i = 1; i < boundaries.size(); ++i)
    {
        if (boundaries[i] - kept.back() >= kMinSliceSec)
            kept.push_back (boundaries[i]);
    }
    if (kept.size() > 1 && endSec - kept.back() < kMinSliceSec)
        kept.pop_back();

    // Onset strength of each boundary (for the cap): the energy
    // jump into the slice, mean dB of the first ~50 ms minus the
    // ~50 ms before the boundary. The region start has no jump
    // and is always kept.
    auto onsetStrength = [&] (double boundarySec)
    {
        const int frame = (int) std::llround ((boundarySec - startSec) / hopSec);
        const int span = juce::jmax (1, (int) std::llround (0.050 / hopSec));
        double before = 0.0, after = 0.0;
        int nb = 0, na = 0;
        for (int i = frame - span; i < frame; ++i)
            if (i >= 0 && i < (int) levels.size()) { before += levels[(size_t) i]; ++nb; }
        for (int i = frame; i < frame + span; ++i)
            if (i >= 0 && i < (int) levels.size()) { after += levels[(size_t) i]; ++na; }
        if (nb == 0 || na == 0)
            return 0.0;
        return after / na - before / nb;
    };

    std::vector<double> finalBoundaries = kept;
    if ((int) finalBoundaries.size() > kMaxSlices)
    {
        // Keep the region start plus the strongest onsets.
        std::vector<std::pair<double, double>> scored; // (strength, boundary)
        for (size_t i = 1; i < finalBoundaries.size(); ++i)
            scored.emplace_back (onsetStrength (finalBoundaries[i]), finalBoundaries[i]);
        std::sort (scored.begin(), scored.end(),
                   [] (const auto& a, const auto& b) { return a.first > b.first; });
        scored.resize ((size_t) (kMaxSlices - 1));
        finalBoundaries.clear();
        finalBoundaries.push_back (startSec);
        for (const auto& s : scored)
            finalBoundaries.push_back (s.second);
        std::sort (finalBoundaries.begin(), finalBoundaries.end());
    }

    if (finalBoundaries.size() < 2)
        return equalSlices (startSec, endSec);

    std::vector<std::pair<double, double>> slices;
    for (size_t i = 0; i < finalBoundaries.size(); ++i)
    {
        const double s = finalBoundaries[i];
        const double e = (i + 1 < finalBoundaries.size()) ? finalBoundaries[i + 1] : endSec;
        slices.emplace_back (s, e);
    }
    return slices;
}
