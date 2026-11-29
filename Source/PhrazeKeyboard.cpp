#include "PhrazeKeyboard.h"

PhrazeKeyboard::PhrazeKeyboard()
{
    setWantsKeyboardFocus (false);
}

PhrazeKeyboard::~PhrazeKeyboard()
{
    // A note held on the keyboard when it is destroyed (editor
    // closed mid-hold) must be released, or the voice plays on
    // with no note-off ever arriving.
    if (heldNote >= 0)
    {
        noteOff (heldNote);
        heldNote = -1;
    }
}

void PhrazeKeyboard::setActiveNotes (const std::array<std::uint64_t, 2>& mask)
{
    if (mask != activeNotesMask)
    {
        activeNotesMask = mask;
        repaint();
    }
}

void PhrazeKeyboard::setKeyAndScale (int key, ScaleLock::Scale scale)
{
    if (key != currentKey || scale != currentScale)
    {
        currentKey = key;
        currentScale = scale;
        repaint();
    }
}

void PhrazeKeyboard::setRootNote (int midiNote)
{
    if (midiNote != rootNote)
    {
        rootNote = midiNote;
        repaint();
    }
}

juce::Rectangle<float> PhrazeKeyboard::keyBoundsForNote (int midiNote) const
{
    if (midiNote < lowestNote || midiNote > highestNote)
        return {};

    // White-key degree (0-6) for each pitch class, -1 for black.
    static const int whiteDegree[] = { 0, -1, 1, -1, 2, 3, -1, 4, -1, 5, -1, 6 };
    const int pc = (midiNote - lowestNote) % 12;
    const int octave = (midiNote - lowestNote) / 12;

    if (whiteDegree[pc] >= 0)
        return whiteKeyBounds (octave * 7 + whiteDegree[pc]);

    // Black key: the black key after the white key below it.
    return blackKeyBounds (octave * 7 + whiteDegree[pc - 1]);
}

juce::Rectangle<float> PhrazeKeyboard::whiteKeyBounds (int whiteIndex) const
{
    const float w = (float) getWidth() / (float) numWhiteKeys;
    return { (float) whiteIndex * w, 0.0f, w, (float) getHeight() };
}

juce::Rectangle<float> PhrazeKeyboard::blackKeyBounds (int whiteIndex) const
{
    const float whiteW = (float) getWidth() / (float) numWhiteKeys;
    const float blackW = whiteW * 0.62f;
    const float x = (float) (whiteIndex + 1) * whiteW - blackW * 0.5f;
    return { x, 0.0f, blackW, (float) getHeight() * 0.62f };
}

bool PhrazeKeyboard::isNoteEnabled (int midiNote) const
{
    if (midiNote < lowestNote || midiNote > highestNote)
        return false;

    return ScaleLock::isNoteInScale (midiNote, currentKey, currentScale);
}

int PhrazeKeyboard::noteAtPoint (juce::Point<int> point) const
{
    const float whiteW = (float) getWidth() / (float) numWhiteKeys;

    // Black keys first (they sit on top).
    if (point.y < getHeight() * 0.62f)
    {
        const int whiteIndex = juce::jlimit (0, numWhiteKeys - 1, (int) (point.x / whiteW));
        for (int i = juce::jmax (0, whiteIndex - 1); i <= juce::jmin (numWhiteKeys - 1, whiteIndex + 1); ++i)
        {
            if (hasBlackKeyAfter (i) && blackKeyBounds (i).contains (point.toFloat()))
                return whiteKeyMidi (i) + 1;
        }
    }

    const int whiteIndex = juce::jlimit (0, numWhiteKeys - 1, (int) (point.x / whiteW));
    return whiteKeyMidi (whiteIndex);
}

void PhrazeKeyboard::noteOn (int midiNote)
{
    if (onMidi)
        onMidi (juce::MidiMessage::noteOn (1, midiNote, 0.9f));
}

void PhrazeKeyboard::noteOff (int midiNote)
{
    if (onMidi)
        onMidi (juce::MidiMessage::noteOff (1, midiNote, 0.0f));
}

void PhrazeKeyboard::mouseDown (const juce::MouseEvent& e)
{
    const int note = noteAtPoint (e.getPosition());
    if (! isNoteEnabled (note))
        return;

    heldNote = note;
    noteOn (note);
}

void PhrazeKeyboard::mouseDrag (const juce::MouseEvent& e)
{
    const int note = noteAtPoint (e.getPosition());
    if (note == heldNote)
        return;

    if (heldNote >= 0)
        noteOff (heldNote);

    if (! isNoteEnabled (note))
    {
        heldNote = -1;
        return;
    }

    heldNote = note;
    noteOn (note);
}

void PhrazeKeyboard::mouseUp (const juce::MouseEvent&)
{
    if (heldNote >= 0)
    {
        noteOff (heldNote);
        heldNote = -1;
    }
}

void PhrazeKeyboard::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff0d0c14));
    g.fillRect (bounds);

    const juce::Colour lavender (0xffad9acf);
    const juce::Colour greyed (0xff3a3648);
    const juce::Colour triggered (0xffa855f7);
    const juce::Colour black (0xff010102);
    const juce::Colour blackGreyed (0xff232030);

    // White keys.
    for (int i = 0; i < numWhiteKeys; ++i)
    {
        const int note = whiteKeyMidi (i);
        const auto keyBounds = whiteKeyBounds (i).reduced (0.5f, 0.0f);

        juce::Colour fill = lavender;
        if (! ScaleLock::isNoteInScale (note, currentKey, currentScale))
        {
            fill = greyed;
        }

        if (isNoteActive (note))
            fill = triggered;

        g.setColour (fill);
        g.fillRect (keyBounds);
        g.setColour (juce::Colour (0xff0d0c14));
        g.drawRect (keyBounds, 1.0f);
    }

    // Black keys.
    for (int i = 0; i < numWhiteKeys; ++i)
    {
        if (! hasBlackKeyAfter (i))
            continue;

        const int note = whiteKeyMidi (i) + 1;
        if (note > highestNote)
            continue;

        const auto keyBounds = blackKeyBounds (i);
        juce::Colour fill = black;
        if (! ScaleLock::isNoteInScale (note, currentKey, currentScale))
        {
            fill = blackGreyed;
        }

        if (isNoteActive (note))
            fill = triggered;

        g.setColour (fill);
        g.fillRoundedRectangle (keyBounds, 2.0f);
        g.setColour (juce::Colour (0xff3a3454));
        g.drawRoundedRectangle (keyBounds, 2.0f, 0.5f);
    }

    // Root-note marker: a small white diamond with a violet edge on
    // the key that plays the sample at its natural pitch. It draws
    // last so it sits on top of the key, and it shows even when the
    // root is greyed out by the scale lock — the baseline is the
    // baseline regardless of which notes the scale allows.
    if (rootNote >= lowestNote && rootNote <= highestNote)
    {
        const auto key = keyBoundsForNote (rootNote);
        if (! key.isEmpty())
        {
            const float d = juce::jmin (key.getWidth() * 0.42f, 14.0f);
            const float cx = key.getCentreX();
            const float cy = key.getBottom() - juce::jmin (key.getHeight() * 0.18f, 22.0f);
            juce::Path diamond;
            diamond.startNewSubPath (cx, cy - d * 0.5f);
            diamond.lineTo (cx + d * 0.5f, cy);
            diamond.lineTo (cx, cy + d * 0.5f);
            diamond.lineTo (cx - d * 0.5f, cy);
            diamond.closeSubPath();
            g.setColour (juce::Colour (0xffffffff));
            g.fillPath (diamond);
            g.setColour (triggered);
            g.strokePath (diamond, juce::PathStrokeType (1.0f));
        }
    }
}
