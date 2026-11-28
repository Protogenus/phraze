// Scale lock tests (ScaleLock.h / Preset.h mode tables).
#include "test_harness.h"
#include "ScaleLock.h"
#include "Preset.h"
#include "PhrazeKeyboard.h"

void runScaleLockTests()
{
    // Chromatic: every note is in scale, in any key.
    for (int key = 0; key < 12; ++key)
        for (int note = 0; note < 128; ++note)
            CHECK (ScaleLock::isNoteInScale (note, key, ScaleLock::Scale::Chromatic));

    // C Major: C D E F G A B in; the five black keys out.
    const int majorIn[]  = { 60, 62, 64, 65, 67, 69, 71 };
    const int majorOut[] = { 61, 63, 66, 68, 70 };
    for (int n : majorIn)  CHECK (ScaleLock::isNoteInScale (n, 0, ScaleLock::Scale::Major));
    for (int n : majorOut) CHECK (! ScaleLock::isNoteInScale (n, 0, ScaleLock::Scale::Major));

    // G Major (key 7): F# is in, F natural is out.
    CHECK (ScaleLock::isNoteInScale (66, 7, ScaleLock::Scale::Major));
    CHECK (! ScaleLock::isNoteInScale (65, 7, ScaleLock::Scale::Major));

    // A natural minor (key 9): A B C D E F G in; A# C# D# F# G# out.
    const int minorIn[]  = { 69, 71, 72, 74, 76, 77, 79 };
    const int minorOut[] = { 70, 73, 75, 78, 80 };
    for (int n : minorIn)  CHECK (ScaleLock::isNoteInScale (n, 9, ScaleLock::Scale::Minor));
    for (int n : minorOut) CHECK (! ScaleLock::isNoteInScale (n, 9, ScaleLock::Scale::Minor));

    // Scale degrees (C Major): C=0, E=2, B=6, F#=-1.
    CHECK (ScaleLock::scaleDegree (60, 0, ScaleLock::Scale::Major) == 0);
    CHECK (ScaleLock::scaleDegree (64, 0, ScaleLock::Scale::Major) == 2);
    CHECK (ScaleLock::scaleDegree (71, 0, ScaleLock::Scale::Major) == 6);
    CHECK (ScaleLock::scaleDegree (66, 0, ScaleLock::Scale::Major) == -1);

    // Chord steps from C (C Major): +2 degrees (3rd) = 4 semitones,
    // +4 (5th) = 7, +6 (7th) = 11; +7 is the octave (12), +8 the
    // 2nd above the octave (14).
    CHECK (ScaleLock::semitonesToDegreeAbove (60, 0, ScaleLock::Scale::Major, 2) == 4);
    CHECK (ScaleLock::semitonesToDegreeAbove (60, 0, ScaleLock::Scale::Major, 4) == 7);
    CHECK (ScaleLock::semitonesToDegreeAbove (60, 0, ScaleLock::Scale::Major, 6) == 11);
    CHECK (ScaleLock::semitonesToDegreeAbove (60, 0, ScaleLock::Scale::Major, 7) == 12);
    CHECK (ScaleLock::semitonesToDegreeAbove (60, 0, ScaleLock::Scale::Major, 8) == 14);

    // Names.
    CHECK (juce::String (ScaleLock::keyName (0)) == "C");
    CHECK (juce::String (ScaleLock::keyName (1)) == "C#");
    CHECK (juce::String (ScaleLock::keyName (11)) == "B");
    CHECK (ScaleLock::noteName (60) == "C3");
    CHECK (ScaleLock::noteName (69) == "A3");
    CHECK (ScaleLock::noteName (72) == "C4");

    // Keyboard octave convention (user decision 2026-11-28): the
    // keyboard uses the same octave numbering as sample filenames
    // and the piano roll (C3 = MIDI 60), so the key that plays a
    // sample at root pitch is the one called C3. That numbering is
    // one octave below the mockup's, where MIDI 12 was C0.
    // Audio behaviour is unchanged — only the octave labels move.
    CHECK (PhrazeKeyboard::lowestNote == 12);
    CHECK (PhrazeKeyboard::highestNote == 79);
    CHECK (ScaleLock::noteName (PhrazeKeyboard::lowestNote) == "C-1");
    CHECK (ScaleLock::noteName (PhrazeKeyboard::highestNote) == "G4");
    CHECK (ScaleLock::noteName (60) == "C3");
    CHECK (PhrazeKeyboard::whiteKeyMidi (0) == 12);
    CHECK (PhrazeKeyboard::whiteKeyMidi (39) == 79);

    // Mode tables (SPEC.md §5.1.1, §5.2, §6).
    CHECK_NEAR (Phraze::modeMaxSeconds (Phraze::Mode::Chop), 2.0, 1e-9);
    CHECK_NEAR (Phraze::modeMaxSeconds (Phraze::Mode::Chord), 4.0, 1e-9);
    CHECK_NEAR (Phraze::modeMaxSeconds (Phraze::Mode::Note), 10.0, 1e-9);

    float a = 0, r = 0;
    Phraze::modeDefaultAttackRelease (Phraze::Mode::Chop, a, r);
    CHECK_NEAR (a, 2.0, 1e-6);   CHECK_NEAR (r, 120.0, 1e-6);
    Phraze::modeDefaultAttackRelease (Phraze::Mode::Chord, a, r);
    CHECK_NEAR (a, 5.0, 1e-6);   CHECK_NEAR (r, 300.0, 1e-6);
    Phraze::modeDefaultAttackRelease (Phraze::Mode::Note, a, r);
    CHECK_NEAR (a, 80.0, 1e-6);  CHECK_NEAR (r, 500.0, 1e-6);

    float d = 0, s = 0;
    Phraze::modeDefaultDecaySustain (Phraze::Mode::Chop, d, s);
    CHECK_NEAR (d, 0.5, 1e-6);   CHECK_NEAR (s, 0.3, 1e-6);
    Phraze::modeDefaultDecaySustain (Phraze::Mode::Chord, d, s);
    CHECK_NEAR (d, 0.2, 1e-6);   CHECK_NEAR (s, 0.4, 1e-6);
    Phraze::modeDefaultDecaySustain (Phraze::Mode::Note, d, s);
    CHECK_NEAR (d, 0.2, 1e-6);   CHECK_NEAR (s, 0.8, 1e-6);

    // Mode name round-trip.
    CHECK (Phraze::modeToString (Phraze::Mode::Chord) == "Chord");
    CHECK (Phraze::modeFromString ("Note") == Phraze::Mode::Note);
    CHECK (Phraze::modeFromString ("nonsense") == Phraze::Mode::Chop);
}
