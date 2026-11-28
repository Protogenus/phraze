#pragma once

#include <JuceHeader.h>
#include "ScaleLock.h"

// ZoneMap — the KEYSWITCH & SCALE panel's mini keyboard.
//
// SPEC.md §8.4 / UI-SPEC.md §3B: 3 octaves, C0 through C3, with
// three colour zones and labels above them:
//   blue   Keyswitch     C0-B0
//   purple Vocal Slices  C1-B1
//   green  Scale Locked  C2-C3 (extending onto the C3 key)
// Octave labels C0, C1, C2, C3 sit under their C keys.
//
// The zone map is a legend / display, not a second playable
// keyboard. The green zone is the scale reference: it shows which
// notes the current Key/Scale allows (working interpretation,
// SPEC.md §8.9) — in-scale notes in the green zone are bright
// green, out-of-scale notes are dim.
class ZoneMap : public juce::Component
{
public:
    ZoneMap();

    void setKeyAndScale (int key, ScaleLock::Scale scale);

    void paint (juce::Graphics& g) override;

private:
    static constexpr int numWhiteKeys = 22; // C0 .. C3

    static int whiteKeyMidi (int whiteIndex)
    {
        static const int offsets[] = { 0, 2, 4, 5, 7, 9, 11 };
        return 12 + (whiteIndex / 7) * 12 + offsets[whiteIndex % 7];
    }

    static bool hasBlackKeyAfter (int whiteIndex)
    {
        const int degree = whiteIndex % 7;
        return degree == 0 || degree == 1 || degree == 3 || degree == 4 || degree == 5;
    }

    juce::Rectangle<float> whiteKeyBounds (int whiteIndex, float top, float height) const;
    juce::Rectangle<float> blackKeyBounds (int whiteIndex, float top, float height) const;

    int currentKey = 0;
    ScaleLock::Scale currentScale = ScaleLock::Scale::Chromatic;
};
