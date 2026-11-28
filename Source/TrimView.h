#pragma once

#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "SampleImporter.h"

// TrimView — the trim step for long files. SPEC.md §5.1.1.
//
// A file longer than 2 s opens this view instead of being imported
// as-is. It shows the waveform, Play/Stop buttons, and start/end
// handles. The handles are restricted by mode: Chop 2 s, Chord
// 4 s, Note 10 s, minimum 0.1 s. Switching mode sets the
// selection to the new mode's max length (anchored at the current
// start, clamped to the file), so the handles visibly move.
// Clicking and holding inside the selection (away from the
// handles) and dragging moves the whole selection window to a new
// spot in the sample. The Trim view sets the INITIAL trim region
// on the full sample (which is stored whole in the soundbank);
// it does not cut the audio. The main waveform's handles can
// move the region afterwards.
class TrimView : public juce::Component
{
public:
    using CompletionCallback = std::function<void (bool accepted, double startSec,
                                                   double endSec, Phraze::Mode mode)>;

    TrimView (PhrazeAudioProcessor& processor,
              const SampleImporter::LoadResult& loadResult,
              const juce::File& sourceFile,
              CompletionCallback onDone);

    ~TrimView() override;

    void paint (juce::Graphics& g) override;
    void resized() override;

private:
    // The waveform + handles.
    struct WaveformDisplay : public juce::Component
    {
        WaveformDisplay (TrimView& owner);
        void paint (juce::Graphics& g) override;
        void mouseDown (const juce::MouseEvent& e) override;
        void mouseDrag (const juce::MouseEvent& e) override;
        void mouseUp (const juce::MouseEvent& e) override;

        TrimView& owner;
        int draggingHandle = 0; // -1 start, +1 end, 0 none
        // Move-drag: pressing inside the selection (away from the
        // handles) drags the whole selection window. The offset
        // (in seconds) from the press point to the selection start.
        bool draggingSelection = false;
        double dragPressOffsetSec = 0.0;
    };

    void setMode (Phraze::Mode mode);
    void updateInfoLabel();
    void startPlayback();
    void stopPlayback();
    double xToSeconds (int x) const;
    int secondsToX (double seconds) const;

    PhrazeAudioProcessor& processor;
    SampleImporter::LoadResult loadResult;
    juce::File sourceFile;
    CompletionCallback onDone;

    Phraze::Mode currentMode = Phraze::Mode::Chop;
    double startSec = 0.0;
    double endSec = 2.0;
    double fileLengthSec = 0.0;
    bool playing = false;

    // Precomputed waveform peaks (min/max per column).
    std::vector<float> peakMin, peakMax;
    int peakColumns = 0;

    WaveformDisplay waveform;
    juce::TextButton chopButton { "Chop" };
    juce::TextButton chordButton { "Chord" };
    juce::TextButton noteButton { "Note" };
    juce::TextButton playButton { "Play" };
    juce::TextButton stopButton { "Stop" };
    juce::TextButton useButton { "Use this chop" };
    juce::TextButton cancelButton { "Cancel" };
    juce::Label titleLabel;
    juce::Label infoLabel;
    juce::Label modeLabel;

    friend struct WaveformDisplay;
};
