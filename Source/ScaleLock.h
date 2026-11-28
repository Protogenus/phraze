#pragma once

#include <JuceHeader.h>

// ScaleLock — the Key/Scale tables for the scale lock.
//
// SPEC.md §5.3: the scale lock applies to the GUI keyboard AND
// to MIDI input (typing keyboard, piano roll, MIDI controller).
// Out-of-scale notes in the vocal zone make no sound. In
// Chromatic mode every note is in scale, so nothing is filtered.
// The Key is set via the dropdown only. The engine itself is
// always chromatic. This class is pure logic (no audio, no GUI)
// so it can be unit-tested.
namespace ScaleLock
{
    enum class Scale
    {
        Chromatic,
        Major,
        Minor
    };

    // Semitone offsets (from the key root) that belong to the scale.
    inline const int* scaleIntervals (Scale scale, int& numIntervals)
    {
        static const int chromatic[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
        static const int major[]     = { 0, 2, 4, 5, 7, 9, 11 };
        static const int minor[]     = { 0, 2, 3, 5, 7, 8, 10 }; // natural minor

        switch (scale)
        {
            case Scale::Chromatic: numIntervals = 12; return chromatic;
            case Scale::Major:     numIntervals = 7;  return major;
            case Scale::Minor:     numIntervals = 7;  return minor;
        }

        numIntervals = 12;
        return chromatic;
    }

    inline Scale scaleFromString (const juce::String& s)
    {
        if (s.equalsIgnoreCase ("Major")) return Scale::Major;
        if (s.equalsIgnoreCase ("Minor")) return Scale::Minor;
        return Scale::Chromatic;
    }

    inline juce::String scaleToString (Scale scale)
    {
        switch (scale)
        {
            case Scale::Major: return "Major";
            case Scale::Minor: return "Minor";
            default:           return "Chromatic";
        }
    }

    // Is this MIDI note in the current Key/Scale?
    inline bool isNoteInScale (int midiNote, int key, Scale scale)
    {
        if (scale == Scale::Chromatic)
            return true;

        int numIntervals = 0;
        const int* intervals = scaleIntervals (scale, numIntervals);
        const int pc = ((midiNote - key) % 12 + 12) % 12;

        for (int i = 0; i < numIntervals; ++i)
            if (intervals[i] == pc)
                return true;

        return false;
    }

    // The scale degree (0-based index into the scale's intervals)
    // of a note, or -1 if the note is not in the scale. Used for
    // chord construction: the 3rd is degree+2, the 5th degree+4,
    // the 7th degree+6, wrapping octaves.
    inline int scaleDegree (int midiNote, int key, Scale scale)
    {
        int numIntervals = 0;
        const int* intervals = scaleIntervals (scale, numIntervals);
        const int pc = ((midiNote - key) % 12 + 12) % 12;

        for (int i = 0; i < numIntervals; ++i)
            if (intervals[i] == pc)
                return i;

        return -1;
    }

    // Semitone offset (from the played note) of the scale degree
    // `steps` above the note's own degree. Wraps octaves.
    inline int semitonesToDegreeAbove (int midiNote, int key, Scale scale, int steps)
    {
        const int degree = scaleDegree (midiNote, key, scale);
        if (degree < 0)
            return 0;

        int numIntervals = 0;
        const int* intervals = scaleIntervals (scale, numIntervals);
        const int targetDegree = degree + steps;
        const int octaves = targetDegree / numIntervals;
        const int wrapped = targetDegree % numIntervals;

        return octaves * 12 + (intervals[wrapped] - intervals[degree]);
    }

    inline const char* keyName (int key)
    {
        static const char* names[] = { "C", "C#", "D", "D#", "E", "F",
                                       "F#", "G", "G#", "A", "A#", "B" };
        return names[((key % 12) + 12) % 12];
    }

    // "C3", "F#4", ... MIDI 60 = C3 (SPEC.md §5.1: C3 = 60).
    inline juce::String noteName (int midiNote)
    {
        const int octave = (midiNote / 12) - 2;
        return juce::String (keyName (midiNote)) + juce::String (octave);
    }

    // True for the five black keys of the octave (C#, D#, F#,
    // G#, A#). Used by the piano roll's left-hand strip.
    inline bool isBlackKey (int midiNote)
    {
        const int pc = ((midiNote % 12) + 12) % 12;
        return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
    }
}
