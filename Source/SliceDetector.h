#pragma once

#include <JuceHeader.h>
#include <vector>
#include <utility>

// SliceDetector — automatic slicing for import (SPEC.md §5.1.1).
//
// When a sample is imported, the trim region is cut into slices,
// one per key, Voxana-style: every key plays a different piece of
// the vocal instead of the same piece pitched around. Slices are
// stored in the preset as absolute start/end seconds in the file.
//
// Detection is energy-based onset detection on the region:
// short-time RMS frames, an adaptive threshold from the region's
// own noise floor, and a new slice at each onset (a loud frame
// after a quiet gap). Short slices (< 0.1 s) are merged away, and
// the count is capped at 32. When too few onsets are found (fewer
// than 2 slices — a continuous tone, a single burst, silence),
// the region is divided equally instead. A region shorter than
// 2x the minimum slice length is one slice (no slicing).
//
// Pure functions over a buffer: no state, no audio-thread use
// (detection runs on the message thread at import).
class SliceDetector
{
public:
    static constexpr int kMaxSlices = 32;
    static constexpr double kMinSliceSec = 0.1;
    // Target length for the equal-division fallback.
    static constexpr double kFallbackSliceSec = 0.5;

    // Slices of [startSec, endSec) as (start, end) seconds,
    // absolute in the file, in time order. Always at least one
    // slice, covering the whole region.
    static std::vector<std::pair<double, double>> detectSlices (
        const juce::AudioBuffer<float>& buffer, double sampleRate,
        double startSec, double endSec);

    // Equal divisions of [startSec, endSec) into N slices
    // (the fallback when onset detection finds too few).
    static std::vector<std::pair<double, double>> equalSlices (
        double startSec, double endSec);
};
