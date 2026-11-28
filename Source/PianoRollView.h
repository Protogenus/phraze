#pragma once

#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "MelodyPattern.h"

// PianoRollView — create your own melody on a piano-roll grid.
//
// A dialog (opened from the Melody section's Edit button). Pitch
// runs up the left (3 octaves, C2-B4 by default, expanding to fit
// a loaded pattern's notes), time runs left to right in 16th-note
// steps (2 bars by default, up to 4 bars). Clicking an empty cell
// places a 1-step note; dragging a note moves it; dragging a
// note's right edge changes its length; double-click (or
// right-click) a note deletes it. Play plays the edited melody
// through the vocal engine (at the pattern's root, so it sounds
// as written); Save writes it as a .mid file into the soundbank's
// Melodies/User/ folder, and it appears under "User" in the
// pattern picker.
//
// Scope (v1): pitch + time + note on/off + length. No velocity
// editing, no CC lanes, no zoom. The grid holds at most 4 bars;
// a longer pattern is loaded truncated to its first 4 bars (the
// info label says so). Notes are 16th-note steps (0.25 beats).
class PianoRollView : public juce::Component
{
public:
    // onDone is called with the saved relative file path
    // ("User/<name>.mid") when Save succeeds, or "" when the
    // dialog is closed without saving. The editor closes the
    // dialog on the next message-thread pass (see TrimView).
    using CompletionCallback = std::function<void (const juce::String& savedFile)>;

    PianoRollView (PhrazeAudioProcessor& processor,
                   std::shared_ptr<const Melody::Pattern> initialPattern,
                   const juce::String& initialName,
                   CompletionCallback onDone);

    void paint (juce::Graphics& g) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent& e) override;
    void mouseDoubleClick (const juce::MouseEvent& e) override;

private:
    struct RollNote
    {
        int pitch = 60;
        int startStep = 0;
        int lengthSteps = 1;
    };

    void loadPatternIntoGrid (const Melody::Pattern& pattern);
    Melody::Pattern buildPattern() const;
    void updateInfoLabel();

    // Grid geometry (recomputed in resized()).
    int stepToX (int step) const;
    int pitchToY (int pitch) const;
    int xToStep (int x) const;
    int yToPitch (int y) const;
    int noteAt (int step, int pitch) const; // index into notes, or -1

    PhrazeAudioProcessor& processor;
    CompletionCallback onDone;

    std::vector<RollNote> notes;

    // Grid range (adaptive: expands to fit a loaded pattern).
    int lowPitch = 36;  // C2
    int highPitch = 71; // B4
    int numSteps = 32;  // 2 bars of 16ths
    static constexpr int maxSteps = 64; // 4 bars

    // Grid area (set in resized()).
    juce::Rectangle<int> gridBounds;
    int pianoWidth = 72;
    int rulerHeight = 24;

    // Drag state.
    int dragNoteIndex = -1;
    bool dragResizing = false;
    int dragStartStep = 0, dragStartPitch = 0;
    int dragOrigStart = 0, dragOrigPitch = 0, dragOrigLength = 0;
    bool dragMoved = false;

    bool playing = false;

    juce::TextButton playButton { "Play" };
    juce::TextButton stopButton { "Stop" };
    juce::TextButton saveButton { "Save" };
    juce::TextButton closeButton { "Close" };
    juce::TextEditor nameEditor;
    juce::Label nameLabel { {}, "Name" };
    juce::Label infoLabel;
    juce::Label hintLabel;
};
