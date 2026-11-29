#include "FormantFilter.h"

void FormantFilter::prepare (double newSampleRate)
{
    sampleRate = newSampleRate;
    prepared = true;

    for (int step = 0; step < numSteps; ++step)
    {
        const float formant = -1.0f + (float) step * 0.05f;
        const float multiplier = std::pow (2.0f, formant);

        for (int band = 0; band < numBands; ++band)
        {
            const float freq = juce::jlimit (80.0f, (float) (sampleRate * 0.45),
                                             baseFreqs[band] * multiplier);
            coefficients[step][band]
                = juce::dsp::IIR::Coefficients<float>::makeBandPass (sampleRate, freq, bandQ);
        }
    }

    reset();
    setFormant (formantValue);
}

void FormantFilter::reset()
{
    for (int ch = 0; ch < 2; ++ch)
        for (int band = 0; band < numBands; ++band)
            filters[ch][band].reset();
}

void FormantFilter::setFormant (float formant)
{
    formantValue = juce::jlimit (-1.0f, 1.0f, formant);
    crossfade = juce::jmin (1.0f, std::abs (formantValue) * 1.5f);

    if (! prepared)
        return;

    const int targetStep = juce::jlimit (0, numSteps - 1,
                                         (int) std::llround ((formantValue + 1.0f) / 0.05f));

    // Smooth the grid step and skip unchanged steps (audit B9).
    // Jumping the step on a knob move zippered, and reassigning
    // all six coefficient pointers on every voice every block
    // was wasted work when nothing had changed. The step moves
    // at most one grid step (0.05) per call toward the target —
    // a full -1..+1 sweep takes ~40 blocks (~0.5 s), so a knob
    // turn glides instead of zippering. The first call snaps
    // straight to the target (currentStep < 0).
    if (currentStep < 0)
        currentStep = targetStep;
    else if (targetStep > currentStep)
        ++currentStep;
    else if (targetStep < currentStep)
        --currentStep;
    else
        return;

    for (int ch = 0; ch < 2; ++ch)
        for (int band = 0; band < numBands; ++band)
            filters[ch][band].coefficients = coefficients[currentStep][band];
}

float FormantFilter::processSample (float input, int channel)
{
    if (crossfade <= 0.001f || ! prepared)
        return input;

    const int ch = juce::jlimit (0, 1, channel);

    float bandSum = 0.0f;
    for (int band = 0; band < numBands; ++band)
        bandSum += bandWeights[band] * filters[ch][band].processSample (input);

    // Bandpassed audio is quieter than the dry signal; 2.0x is an
    // approximate level match so the knob does not just get quieter.
    return input * (1.0f - crossfade) + bandSum * 2.0f * crossfade;
}
