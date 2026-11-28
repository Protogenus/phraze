#include "PhrazeKeyboard.h"

PhrazeKeyboard::PhrazeKeyboard()
{
    setWantsKeyboardFocus (false);
}

void PhrazeKeyboard::setActiveNotes (const std::set<int>& notes)
{
    if (notes != activeNotes)
    {
        activeNotes = notes;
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

    if (midiNote <= 23)
        return true; // keyswitch zone is always clickable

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
    const juce::Colour keyswitchBlue (0xff2a4a8a);
    const juce::Colour rootBlue (0xff3b82f6);
    const juce::Colour triggered (0xffa855f7);
    const juce::Colour black (0xff010102);
    const juce::Colour blackGreyed (0xff232030);

    // White keys.
    for (int i = 0; i < numWhiteKeys; ++i)
    {
        const int note = whiteKeyMidi (i);
        const auto keyBounds = whiteKeyBounds (i).reduced (0.5f, 0.0f);

        juce::Colour fill = lavender;
        if (note <= 23)
        {
            fill = (note % 12 == currentKey) ? rootBlue : keyswitchBlue;
        }
        else if (! ScaleLock::isNoteInScale (note, currentKey, currentScale))
        {
            fill = greyed;
        }

        if (activeNotes.count (note) > 0)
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
        if (note <= 23)
        {
            fill = (note % 12 == currentKey) ? rootBlue : juce::Colour (0xff1a2a4a);
        }
        else if (! ScaleLock::isNoteInScale (note, currentKey, currentScale))
        {
            fill = blackGreyed;
        }

        if (activeNotes.count (note) > 0)
            fill = triggered;

        g.setColour (fill);
        g.fillRoundedRectangle (keyBounds, 2.0f);
        g.setColour (juce::Colour (0xff3a3454));
        g.drawRoundedRectangle (keyBounds, 2.0f, 0.5f);
    }
}
