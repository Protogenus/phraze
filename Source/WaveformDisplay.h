#pragma once

#include <JuceHeader.h>
#include <functional>
#include <vector>
#include "Preset.h"
#include "SampleImporter.h"

// Waveform display for the main editor's WAVEFORM panel.
//
// Shows the FULL imported sample's waveform and a playback
// position line while a note is playing. The trim region (the
// part that plays) is highlighted in the violet accent; the rest
// of the sample is dimmed. The region has draggable handles at
// its start and end, so the user can pick any part of the track
// to play: dragging a handle resizes the region, and dragging
// inside the region (away from the handles) moves the whole
// region to a new spot — the same interaction as the Trim
// dialog. When no sample is loaded it shows a placeholder
// message.
//
// The trim is the preset's trimStartSec / trimEndSec (trimEnd 0 =
// to the end of the sample). The stored sample is the full
// imported file, so the region can move anywhere in it. Old
// presets whose stored sample is already a trimmed region simply
// show that region as their full sample. The region is clamped
// to the current mode's max (Chop 2 s, Chord 4 s, Note 10 s,
// minimum 0.1 s) and to the file.
class WaveformDisplay : public juce::Component
{
public:
    WaveformDisplay();

    // Set the sample to display (nullptr = no sample). Recomputes
    // the peaks. Call when the active sample changes.
    void setSample (std::shared_ptr<const juce::AudioBuffer<float>> buffer, double sampleRate);

    // The trim region, in seconds (end 0 = to the end of the
    // sample). A no-op when unchanged, so the editor timer can
    // call it every tick. Ignored while the user is dragging a
    // handle — the drag writes through to the processor and the
    // timer reads it back, so the values agree, but ignoring
    // avoids any feedback while the handles are moving.
    void setTrim (double trimStartSec, double trimEndSec);
    double getTrimStartSec() const { return trimStartSec; }
    // Effective end (a stored 0 is resolved to the sample length).
    double getTrimEndSec() const { return trimEndSec; }

    // The mode the trim is clamped against while dragging.
    // Set by the editor timer.
    void setMode (Phraze::Mode newMode);

    // Auto-slices, as (start, end) seconds in the file. A no-op
    // when unchanged, so the editor timer can call it every tick.
    // The divider lines are drawn at each slice start after the
    // first (the first is the trim start, which already has a
    // handle).
    void setSlices (const std::vector<std::pair<double, double>>& slicesSec);

    // Playback position as a fraction of the FULL sample
    // (0.0-1.0), or -1 if nothing is playing. Repaints when it
    // changes.
    void setPlaybackFraction (double fraction);

    // Called when the user drags a handle or moves the region.
    // `committed` is true on mouse-up (the drag finished) — the
    // editor saves the preset then. The region is already clamped
    // to the mode and the file. Called on the message thread.
    std::function<void (double startSec, double endSec, bool committed)> onTrimChanged;

    void paint (juce::Graphics& g) override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent& e) override;

private:
    double xToSeconds (int x) const;
    int secondsToX (double seconds) const;
    double sampleLengthSec() const;
    void applyTrimChange (bool committed);

    std::shared_ptr<const juce::AudioBuffer<float>> sample;
    double sampleRate = 44100.0;
    std::vector<float> peakMin, peakMax;
    int peakColumns = 0;
    double playbackFraction = -1.0;

    Phraze::Mode mode = Phraze::Mode::Chop;
    // Effective trim, in seconds (the end is always resolved to
    // the sample length, never stored as 0 here).
    double trimStartSec = 0.0;
    double trimEndSec = 0.0;
    // Auto-slices, as (start, end) seconds in the file.
    std::vector<std::pair<double, double>> slicesSec;
    int draggingHandle = 0; // -1 start, +1 end, 0 none
    // Move-drag: pressing inside the region (away from the
    // handles) drags the whole region. The offset (in seconds)
    // from the press point to the region start.
    bool draggingSelection = false;
    double dragPressOffsetSec = 0.0;
};
