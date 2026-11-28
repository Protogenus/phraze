#include "ZoneMap.h"

ZoneMap::ZoneMap()
{
    setWantsKeyboardFocus (false);
}

void ZoneMap::setKeyAndScale (int key, ScaleLock::Scale scale)
{
    if (key != currentKey || scale != currentScale)
    {
        currentKey = key;
        currentScale = scale;
        repaint();
    }
}

juce::Rectangle<float> ZoneMap::whiteKeyBounds (int whiteIndex, float top, float height) const
{
    const float w = (float) getWidth() / (float) numWhiteKeys;
    return { (float) whiteIndex * w, top, w, height };
}

juce::Rectangle<float> ZoneMap::blackKeyBounds (int whiteIndex, float top, float height) const
{
    const float whiteW = (float) getWidth() / (float) numWhiteKeys;
    const float blackW = whiteW * 0.62f;
    const float x = (float) (whiteIndex + 1) * whiteW - blackW * 0.5f;
    return { x, top, blackW, height * 0.62f };
}

void ZoneMap::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff0d0c14));
    g.fillRect (bounds);

    const float labelH = 22.0f;
    const float keyTop = labelH + 4.0f;
    const float keyH = (float) getHeight() - keyTop - 18.0f; // room for octave labels

    const juce::Colour blue (0xff3b82f6);
    const juce::Colour purple (0xffa855f7);
    const juce::Colour green (0xff84cc16);
    const juce::Colour greenDim (0xff3f5a1e);
    const juce::Colour lavender (0xffad9acf);
    const juce::Colour black (0xff010102);

    // Zone labels + underline bars. The zones span white-key
    // indices: blue 0-6 (C0-B0), purple 7-13 (C1-B1), green 14-21 (C2-C3).
    struct Zone { const char* label; juce::Colour colour; int firstWhite; int lastWhite; };
    const Zone zones[] = {
        { "Keyswitch",    blue,   0, 6 },
        { "Vocal Slices", purple, 7, 13 },
        { "Scale Locked", green,  14, 21 },
    };

    const float whiteW = (float) getWidth() / (float) numWhiteKeys;
    g.setFont (juce::Font (juce::FontOptions (13.0f, juce::Font::bold)));
    for (const auto& zone : zones)
    {
        const float x0 = (float) zone.firstWhite * whiteW;
        const float x1 = (float) (zone.lastWhite + 1) * whiteW;
        const float cx = (x0 + x1) * 0.5f;

        g.setColour (zone.colour);
        g.drawText (zone.label, juce::Rectangle<float> (x0, 0.0f, x1 - x0, labelH - 4.0f),
                    juce::Justification::centred, true);
        g.fillRect (x0 + 4.0f, labelH - 3.0f, x1 - x0 - 8.0f, 2.0f);
        juce::ignoreUnused (cx);
    }

    // White keys, tinted by zone.
    for (int i = 0; i < numWhiteKeys; ++i)
    {
        const int note = whiteKeyMidi (i);
        const auto keyBounds = whiteKeyBounds (i, keyTop, keyH).reduced (0.5f, 0.0f);

        juce::Colour fill = lavender;
        if (note <= 23)
        {
            fill = blue.withAlpha (0.55f);
        }
        else if (note <= 35)
        {
            fill = purple.withAlpha (0.45f);
        }
        else
        {
            // Green zone: the scale reference.
            fill = ScaleLock::isNoteInScale (note, currentKey, currentScale)
                       ? green.withAlpha (0.75f) : greenDim.withAlpha (0.5f);
        }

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
        if (note > 48)
            continue;

        const auto keyBounds = blackKeyBounds (i, keyTop, keyH);
        juce::Colour fill = black;
        if (note <= 23)       fill = juce::Colour (0xff16294d);
        else if (note <= 35)  fill = juce::Colour (0xff2e1a4d);
        else
        {
            fill = ScaleLock::isNoteInScale (note, currentKey, currentScale)
                       ? juce::Colour (0xff2a4413) : juce::Colour (0xff1a1a12);
        }

        g.setColour (fill);
        g.fillRoundedRectangle (keyBounds, 2.0f);
    }

    // Octave labels under the C keys.
    g.setColour (juce::Colour (0xff8a86a0));
    g.setFont (juce::Font (juce::FontOptions (12.0f)));
    for (int octave = 0; octave <= 3; ++octave)
    {
        const int whiteIndex = octave * 7;
        const float x = (float) whiteIndex * whiteW;
        g.drawText ("C" + juce::String (octave),
                    juce::Rectangle<float> (x, keyTop + keyH + 2.0f, whiteW, 16.0f),
                    juce::Justification::centredLeft, true);
    }
}
