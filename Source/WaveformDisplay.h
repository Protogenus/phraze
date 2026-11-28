#pragma once

#include <JuceHeader.h>
#include <vector>

// Waveform display for the main editor's WAVEFORM panel.
//
// Shows the active (trimmed) sample's waveform and a playback
// position line while a note is playing. Display-only — there
// are no trim handles here; trimming happens in the Trim dialog
// when a file is imported. When no sample is loaded it shows a
// placeholder message.
//
// The active sample IS the trimmed region (SPEC.md §5.1.1: only
// the trimmed region is stored), so the whole waveform shown is
// the part that plays.
class WaveformDisplay : public juce::Component
{
public:
    WaveformDisplay();

    // Set the sample to display (nullptr = no sample). Recomputes
    // the peaks. Call when the active sample changes.
    void setSample (std::shared_ptr<const juce::AudioBuffer<float>> buffer, double sampleRate);

    // Playback position as a fraction of the sample (0.0-1.0),
    // or -1 if nothing is playing. Repaints when it changes.
    void setPlaybackFraction (double fraction);

    void paint (juce::Graphics& g) override;

private:
    std::shared_ptr<const juce::AudioBuffer<float>> sample;
    double sampleRate = 44100.0;
    std::vector<float> peakMin, peakMax;
    int peakColumns = 0;
    double playbackFraction = -1.0;
};
