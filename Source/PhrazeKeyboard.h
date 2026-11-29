#pragma once

#include <JuceHeader.h>
#include <array>
#include <cstdint>
#include "ScaleLock.h"

// PhrazeKeyboard — the full-width bottom piano keyboard.
//
// SPEC.md §8.7: 40 white keys and 30 black keys, measured from the
// mockup (about 6 octaves, artist-drawn — reproduce the count and
// proportions exactly). C-1 is at the left edge.
//
// Behaviour (SPEC.md §5.3):
//  - All keys (C-1 and up) are vocal slices. Scale lock greys out
//    out-of-scale keys when Scale Lock is Major/Minor; all keys
//    live when Chromatic. Out-of-scale keys do not trigger from
//    the GUI. (The old blue keyswitch octave C-1-B-1 was removed:
//    the Key is set via the dropdown only.)
//  - Keys light up purple when triggered (played from the GUI, a
//    MIDI keyboard, or the FL piano roll).
class PhrazeKeyboard : public juce::Component
{
public:
    static constexpr int lowestNote = 12;  // C-1
    static constexpr int highestNote = 79; // G4
    static constexpr int numWhiteKeys = 40;
    static constexpr int numBlackKeys = 30;

    using MidiCallback = std::function<void (const juce::MidiMessage&)>;

    PhrazeKeyboard();
    ~PhrazeKeyboard() override;

    void setMidiCallback (MidiCallback callback) { onMidi = std::move (callback); }

    // The notes currently sounding (from the processor), for the
    // purple illumination. A 128-bit mask (audit B12): the old
    // std::set allocated on every timer tick just to compare.
    void setActiveNotes (const std::array<std::uint64_t, 2>& mask);

    // Key (0-11) and Scale Lock, for the scale greying.
    void setKeyAndScale (int key, ScaleLock::Scale scale);

    // The sample's root note: the key that plays the sample at its
    // natural pitch (no shift). The keyboard draws a small diamond
    // on that key so the baseline is visible at a glance; it moves
    // whenever a different sample or preset is loaded.
    void setRootNote (int midiNote);
    int getRootNote() const { return rootNote; }

    // Bounds of the key (white or black) for a MIDI note, or an
    // empty rectangle when the note is outside the keyboard.
    juce::Rectangle<float> keyBoundsForNote (int midiNote) const;

    void paint (juce::Graphics& g) override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent& e) override;

    // MIDI note of the white key at index i (0 = C-1).
    static int whiteKeyMidi (int whiteIndex)
    {
        static const int offsets[] = { 0, 2, 4, 5, 7, 9, 11 };
        return lowestNote + (whiteIndex / 7) * 12 + offsets[whiteIndex % 7];
    }

private:
    int noteAtPoint (juce::Point<int> point) const;
    bool isNoteEnabled (int midiNote) const;
    juce::Rectangle<float> whiteKeyBounds (int whiteIndex) const;
    juce::Rectangle<float> blackKeyBounds (int whiteIndex) const; // black key after whiteIndex, if any
    static bool hasBlackKeyAfter (int whiteIndex)
    {
        const int degree = whiteIndex % 7;
        return degree == 0 || degree == 1 || degree == 3 || degree == 4 || degree == 5;
    }

    void noteOn (int midiNote);
    void noteOff (int midiNote);

    MidiCallback onMidi;
    std::array<std::uint64_t, 2> activeNotesMask {};
    bool isNoteActive (int midiNote) const
    {
        if (midiNote < 0 || midiNote > 127)
            return false;
        return (activeNotesMask[(size_t) (midiNote / 64)] >> (midiNote % 64)) & 1u;
    }
    int currentKey = 0;
    ScaleLock::Scale currentScale = ScaleLock::Scale::Chromatic;
    int rootNote = 60; // C3 — the default sample root
    int heldNote = -1;
};
