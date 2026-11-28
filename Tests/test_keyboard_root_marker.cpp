// Root-note marker tests (PhrazeKeyboard): the diamond that marks
// the key playing the sample at its natural pitch.
#include "test_harness.h"
#include "PhrazeKeyboard.h"

void runKeyboardRootMarkerTests()
{
    PhrazeKeyboard keyboard;
    keyboard.setSize (1500, 200);
    const float whiteW = 1500.0f / (float) PhrazeKeyboard::numWhiteKeys;

    // Default root is C3 (MIDI 60), the default sample root.
    CHECK (keyboard.getRootNote() == 60);

    // setRootNote stores the value, including a black-key root and
    // an out-of-range root (stored, but with no key to mark).
    keyboard.setRootNote (61);
    CHECK (keyboard.getRootNote() == 61);
    keyboard.setRootNote (108);
    CHECK (keyboard.getRootNote() == 108);
    keyboard.setRootNote (60);
    CHECK (keyboard.getRootNote() == 60);

    // keyBoundsForNote matches the white/black key bounds for every
    // key on the keyboard.
    for (int i = 0; i < PhrazeKeyboard::numWhiteKeys; ++i)
    {
        const int whiteNote = PhrazeKeyboard::whiteKeyMidi (i);
        const auto b = keyboard.keyBoundsForNote (whiteNote);
        CHECK (! b.isEmpty());
        CHECK (b.getX() == (float) i * whiteW);
        CHECK (b.getWidth() == whiteW);
        CHECK (b.getHeight() == 200.0f);
    }

    // Black keys: C#3 sits on the black key after C3's white key.
    const auto cSharp = keyboard.keyBoundsForNote (61);
    CHECK (! cSharp.isEmpty());
    CHECK (cSharp.getX() > keyboard.keyBoundsForNote (60).getX());
    CHECK (cSharp.getX() < keyboard.keyBoundsForNote (62).getX());
    CHECK (cSharp.getHeight() == 200.0f * 0.62f);

    // Top of the keyboard: G4 (79) is the last white key, F#4 (78)
    // the last black key.
    CHECK (keyboard.keyBoundsForNote (79).getX() == 39.0f * whiteW);
    CHECK (! keyboard.keyBoundsForNote (78).isEmpty());

    // Out of range: no key, empty bounds.
    CHECK (keyboard.keyBoundsForNote (11).isEmpty());
    CHECK (keyboard.keyBoundsForNote (80).isEmpty());
    CHECK (keyboard.keyBoundsForNote (-1).isEmpty());

    // Marker positions run left to right with pitch.
    float lastCentre = -1.0f;
    for (int n = PhrazeKeyboard::lowestNote; n <= PhrazeKeyboard::highestNote; ++n)
    {
        const float centre = keyboard.keyBoundsForNote (n).getCentreX();
        CHECK (centre > lastCentre);
        lastCentre = centre;
    }
}
