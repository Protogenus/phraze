#pragma once

#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "SampleImporter.h"

// TrimView — the trim step for long files. SPEC.md §5.1.1.
//
// A file longer than 2 s opens this view instead of being imported
// as-is. It shows the waveform, a play-preview button, and
// start/end handles. The handles are restricted by mode:
// Chop 2 s, Chord 4 s, Note 10 s, minimum 0.1 s. Changing the
// mode shrinks an over-wide selection from the end. Only the
// trimmed region is stored in the soundbank.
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
    };

    void setMode (Phraze::Mode mode);
    void updateInfoLabel();
    void restartPreviewIfPlaying();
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
    bool previewing = false;

    // Precomputed waveform peaks (min/max per column).
    std::vector<float> peakMin, peakMax;
    int peakColumns = 0;

    WaveformDisplay waveform;
    juce::TextButton chopButton { "Chop" };
    juce::TextButton chordButton { "Chord" };
    juce::TextButton noteButton { "Note" };
    juce::TextButton previewButton { "Preview" };
    juce::TextButton useButton { "Use this chop" };
    juce::TextButton cancelButton { "Cancel" };
    juce::Label titleLabel;
    juce::Label infoLabel;
    juce::Label modeLabel;

    friend struct WaveformDisplay;
};
