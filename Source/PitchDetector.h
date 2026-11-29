#pragma once

#include <JuceHeader.h>

// PitchDetector — fundamental detection by harmonic product
// spectrum (HPS), used to set the root note when a sample is
// imported without a note token in its filename (SPEC.md §5.1).
//
// Method: mix to mono, take the loudest 16384-sample window,
// Hann window, FFT, and score each candidate frequency in
// 65-1000 Hz by the sum of log magnitudes at harmonics 1..5
// (factors 2..5 downsample the spectrum). The spectrum is
// linearly interpolated at fractional bins: plain per-bin HPS
// collapses when harmonics fall between bins, and locks onto
// subharmonics on bass-heavy material.
//
// Two details that make it work on real material:
//  - Harmonic support: if fewer than 3 of the 5 harmonic slots
//    exceed 1% of the strongest magnitude in range, there is no
//    harmonic series (a near-pure tone) and the HPS peak is
//    meaningless, so the strongest spectral peak is used instead.
//  - Confidence gates: the log-HPS peak must stand out from the
//    median over the grid (level) and from its neighbours one
//    semitone away (prominence). White noise fails the level
//    gate, pink noise and unpitched speech fail the prominence
//    gate, silence fails the RMS floor. Anything that fails
//    returns found=false and the caller falls back to C3.
//
// Calibrated on synthetic sines/vowels/chords at known pitches
// (all exact), white/pink noise, transient bursts and silence
// (all rejected), and the 53 factory-preset samples (52
// detected; "Stock Rap" is unpitched speech and correctly
// returns no detection). See Tests/test_pitch_detector.cpp and
// tools/detect_roots.py (the Python twin of this algorithm).
namespace Phraze
{
    struct DetectedPitch
    {
        bool found = false;
        int midiNote = 60;      // nearest MIDI note to the detected f0
        float frequencyHz = 0.0f;
        float level = 0.0f;     // log-HPS peak minus median (gate >= 6.0)
        float prominence = 0.0f; // log-HPS peak minus one-semitone neighbours (gate >= 1.5)
    };

    class PitchDetector
    {
    public:
        // FFT size (2^14) and the vocal search range, in Hz.
        static constexpr int fftOrder = 14;
        static constexpr int fftSize = 1 << fftOrder;
        static constexpr double minHz = 65.0;
        static constexpr double maxHz = 1000.0;

        // Confidence gates (see the header comment).
        static constexpr float minLevel = 6.0f;
        static constexpr float minProminence = 1.5f;

        // Detect the fundamental of the loudest part of the
        // buffer. Runs on the message thread at import time
        // only — never on the audio thread. Fast: one FFT plus
        // an RMS scan (well under a second even for a 60 s file).
        static DetectedPitch detectRootNote (const juce::AudioBuffer<float>& buffer,
                                             double sampleRate);
    };
}
