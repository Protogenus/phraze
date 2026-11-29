#pragma once

#include <JuceHeader.h>

// FormantFilter — the v1 DSP behind the Formant knob.
//
// SPEC.md §2: formant-preserving pitch shift is v2. The faceplate
// has a Formant knob, and it must do something in v1, so the knob
// drives a formant filter bank: three parallel bandpass filters
// (F1/F2/F3) whose frequencies shift with the knob. This is NOT
// formant-preserving pitch shift — it is a filter that changes
// the vocal's vowel colour. That distinction is documented here
// and in the final report, not hidden.
//
// At formant = 0 the filter is a transparent bypass. At +1 the
// formants shift up an octave, at -1 down an octave. The output
// crossfades from dry to the shifted formants as |formant| grows.
//
// No allocations on the audio thread: the bandpass coefficients
// for a grid of formant values are precomputed in prepare(), and
// setFormant() only swaps reference-counted coefficient pointers.
class FormantFilter
{
public:
    void prepare (double sampleRate);
    void reset();

    // formant in [-1, 1].
    void setFormant (float formant);

    // One filter instance per channel (the filters are stateful).
    float processSample (float input, int channel);

private:
    static constexpr int numBands = 3;
    static constexpr int numSteps = 41; // -1.00 .. +1.00 in 0.05 steps
    static constexpr float baseFreqs[numBands] = { 500.0f, 1500.0f, 2500.0f };
    static constexpr float bandWeights[numBands] = { 0.5f, 0.35f, 0.15f };
    static constexpr float bandQ = 2.0f;

    // Precomputed coefficients: [step][band].
    juce::dsp::IIR::Coefficients<float>::Ptr coefficients[numSteps][numBands];

    juce::dsp::IIR::Filter<float> filters[2][numBands]; // [channel][band]

    float formantValue = 0.0f;
    float crossfade = 0.0f; // 0 = dry, 1 = fully shifted formants
    double sampleRate = 44100.0;
    bool prepared = false;
    // The grid step the coefficients are currently set to
    // (-1 = not set yet; the first setFormant snaps to the
    // target). setFormant moves at most one step per call
    // toward the target (audit B9: no zipper, no redundant
    // pointer swaps when the step is unchanged).
    int currentStep = -1;
};
