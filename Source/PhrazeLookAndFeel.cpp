#include "PhrazeLookAndFeel.h"
#include "PhrazeBinaryData.h"

// Embedded fonts, loaded lazily from the binary data and cached.
// Each returns a null TypefacePtr if the resource is missing, in
// which case the font helpers fall back to the default sans.
//
// NOTE: the generated BinaryData getNamedResource() looks resources
// up by a hash of the C++ identifier name (e.g. "AudiowideRegular_ttf"),
// NOT by the original filename ("Audiowide-Regular.ttf"). Passing a
// filename never matches, so the fonts silently fell back to the
// default sans. Load from the direct binary-data symbols instead.
namespace
{
    juce::Typeface::Ptr loadTypeface (const void* data, int size)
    {
        if (data != nullptr && size > 0)
            if (auto tf = juce::Typeface::createSystemTypefaceFor (data, (size_t) size))
                return tf;
        return {};
    }

    juce::Typeface::Ptr audiowideTypeface()
    {
        static juce::Typeface::Ptr tf = loadTypeface (PhrazeBinaryData::AudiowideRegular_ttf,
                                                      PhrazeBinaryData::AudiowideRegular_ttfSize);
        return tf;
    }
    juce::Typeface::Ptr orbitronRegularTypeface()
    {
        static juce::Typeface::Ptr tf = loadTypeface (PhrazeBinaryData::OrbitronRegular_ttf,
                                                      PhrazeBinaryData::OrbitronRegular_ttfSize);
        return tf;
    }
    juce::Typeface::Ptr orbitronBoldTypeface()
    {
        static juce::Typeface::Ptr tf = loadTypeface (PhrazeBinaryData::OrbitronBold_ttf,
                                                      PhrazeBinaryData::OrbitronBold_ttfSize);
        return tf;
    }
    juce::Typeface::Ptr interRegularTypeface()
    {
        static juce::Typeface::Ptr tf = loadTypeface (PhrazeBinaryData::InterRegular_ttf,
                                                      PhrazeBinaryData::InterRegular_ttfSize);
        return tf;
    }
    juce::Typeface::Ptr interMediumTypeface()
    {
        static juce::Typeface::Ptr tf = loadTypeface (PhrazeBinaryData::InterMedium_ttf,
                                                      PhrazeBinaryData::InterMedium_ttfSize);
        return tf;
    }
    juce::Typeface::Ptr interBoldTypeface()
    {
        static juce::Typeface::Ptr tf = loadTypeface (PhrazeBinaryData::InterBold_ttf,
                                                      PhrazeBinaryData::InterBold_ttfSize);
        return tf;
    }

    // Build a Font from a (possibly null) typeface. Falls back to
    // the default sans when the embedded font is missing.
    juce::Font fontFromTypeface (juce::Typeface::Ptr tf, int size, float kerning = 0.0f)
    {
        juce::Font f;
        if (tf != nullptr)
            f = juce::Font (juce::FontOptions ((float) size).withTypeface (tf));
        else
            f = juce::Font (juce::FontOptions ((float) size));
        if (kerning != 0.0f)
            f = f.withExtraKerningFactor (kerning);
        return f;
    }
}

const juce::Colour PhrazeLookAndFeel::panelBg      (0xff14121f);
const juce::Colour PhrazeLookAndFeel::panelBgDark  (0xff0d0c14);
const juce::Colour PhrazeLookAndFeel::panelBorder  (0xff2a2640);
const juce::Colour PhrazeLookAndFeel::accentPurple (0xff8b5cf6);
const juce::Colour PhrazeLookAndFeel::accentBright (0xffa855f7);
const juce::Colour PhrazeLookAndFeel::accentBlue   (0xff3b82f6);
const juce::Colour PhrazeLookAndFeel::accentGreen  (0xff84cc16);
const juce::Colour PhrazeLookAndFeel::textLight    (0xffe8e6f0);
const juce::Colour PhrazeLookAndFeel::textMuted    (0xff8a86a0);
const juce::Colour PhrazeLookAndFeel::selectedRow  (0xff3e1697);
const juce::Colour PhrazeLookAndFeel::whiteKey     (0xffad9acf);
const juce::Colour PhrazeLookAndFeel::blackKey     (0xff010102);

PhrazeLookAndFeel::PhrazeLookAndFeel()
{
    setColour (juce::Slider::textBoxTextColourId, textLight);
    setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour (juce::ComboBox::textColourId, textLight);
    setColour (juce::ComboBox::backgroundColourId, panelBgDark);
    setColour (juce::ComboBox::arrowColourId, textMuted);
    setColour (juce::ComboBox::outlineColourId, panelBorder);
    setColour (juce::PopupMenu::backgroundColourId, juce::Colour (0xff12101e));
    setColour (juce::PopupMenu::textColourId, textLight);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, selectedRow);
    setColour (juce::PopupMenu::highlightedTextColourId, juce::Colours::white);
    setColour (juce::TextButton::textColourOffId, textLight);
    setColour (juce::TextButton::textColourOnId, juce::Colours::white);
    setColour (juce::TextButton::buttonColourId, panelBg);
    setColour (juce::TextButton::buttonOnColourId, selectedRow);
    setColour (juce::Label::textColourId, textLight);
    setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
}

juce::Font PhrazeLookAndFeel::displayFont (int size)
{
    // Audiowide — the display font for value readouts.
    return fontFromTypeface (audiowideTypeface(), size);
}

juce::Font PhrazeLookAndFeel::headerFont (int size)
{
    // Orbitron Bold — panel titles and the VOCAL INSTRUMENT subtitle.
    // Orbitron is a wide geometric face, so it keeps a little
    // letterspacing but less than the old default-sans headers.
    return fontFromTypeface (orbitronBoldTypeface(), size, 0.12f);
}

juce::Font PhrazeLookAndFeel::titleFont (int size)
{
    // Audiowide — the big PHRAZE logo text.
    return fontFromTypeface (audiowideTypeface(), size, 0.20f);
}

juce::Font PhrazeLookAndFeel::bodyFont (int size)
{
    // Inter Regular — body text.
    return fontFromTypeface (interRegularTypeface(), size);
}

juce::Font PhrazeLookAndFeel::bodyFontMedium (int size)
{
    // Inter Medium — slightly heavier body text.
    return fontFromTypeface (interMediumTypeface(), size);
}

juce::Font PhrazeLookAndFeel::bodyFontBold (int size)
{
    // Inter Bold — bold body text.
    return fontFromTypeface (interBoldTypeface(), size);
}

void PhrazeLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                                          float sliderPos, float rotaryStartAngle,
                                          float rotaryEndAngle, juce::Slider& slider)
{
    const float centreX = x + width * 0.5f;
    const float centreY = y + height * 0.5f;
    const float radius = juce::jmin (width, height) * 0.5f - 6.0f;
    const float angle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);

    // Value arc (outside the disc): dark track + purple value arc.
    const float arcRadius = radius + 3.0f;
    juce::Path trackArc;
    trackArc.addArc (centreX - arcRadius, centreY - arcRadius, arcRadius * 2.0f, arcRadius * 2.0f,
                     rotaryStartAngle, rotaryEndAngle, true);
    g.setColour (juce::Colour (0xff2a2640));
    g.strokePath (trackArc, juce::PathStrokeType (3.0f));

    if (sliderPos > 0.001f)
    {
        juce::Path valueArc;
        valueArc.addArc (centreX - arcRadius, centreY - arcRadius, arcRadius * 2.0f, arcRadius * 2.0f,
                         rotaryStartAngle, angle, true);
        // Glow underlay + bright core.
        g.setColour (accentPurple.withAlpha (0.35f));
        g.strokePath (valueArc, juce::PathStrokeType (7.0f));
        g.setColour (accentBright);
        g.strokePath (valueArc, juce::PathStrokeType (3.0f));
    }

    // The disc: dark metallic radial gradient.
    juce::ColourGradient discGradient (juce::Colour (0xff322e46), centreX - radius * 0.4f, centreY - radius * 0.4f,
                                       juce::Colour (0xff100e18), centreX, centreY, true);
    g.setGradientFill (discGradient);
    g.fillEllipse (centreX - radius, centreY - radius, radius * 2.0f, radius * 2.0f);
    g.setColour (juce::Colour (0xff3a3454));
    g.drawEllipse (centreX - radius, centreY - radius, radius * 2.0f, radius * 2.0f, 1.0f);

    // ONE indicator notch (SPEC.md §8.8): a single white line from
    // near the centre to near the rim, at the value angle.
    const float notchStart = radius * 0.25f;
    const float notchEnd = radius * 0.88f;
    const float dx = std::sin (angle);
    const float dy = -std::cos (angle);
    g.setColour (juce::Colours::white);
    g.drawLine (centreX + dx * notchStart, centreY + dy * notchStart,
                centreX + dx * notchEnd, centreY + dy * notchEnd, 2.5f);

    juce::ignoreUnused (slider);
}

void PhrazeLookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height,
                                          float sliderPos, float minSliderPos, float maxSliderPos,
                                          const juce::Slider::SliderStyle style,
                                          juce::Slider& slider)
{
    if (style != juce::Slider::LinearVertical)
    {
        LookAndFeel_V4::drawLinearSlider (g, x, y, width, height, sliderPos,
                                          minSliderPos, maxSliderPos, style, slider);
        return;
    }

    // sliderPos is the thumb's PIXEL Y position in the slider's
    // local coordinates (top = max, bottom = min). It is NOT a
    // 0.0-1.0 proportion. The old code treated it as one, which
    // placed the thumb far off-screen and filled the whole track
    // — so the faders looked like just a coloured line with no
    // handle. See juce_Slider.cpp getLinearSliderPos().
    const float centreX = (float) x + (float) width * 0.5f;
    const float trackW = 6.0f;
    const float top = (float) y + 4.0f;
    const float bottom = (float) (y + height) - 4.0f;

    // The slot.
    g.setColour (juce::Colour (0xff0a0912));
    g.fillRoundedRectangle (centreX - trackW * 0.5f, top, trackW, bottom - top, trackW * 0.5f);
    g.setColour (juce::Colour (0xff2a2640));
    g.drawRoundedRectangle (centreX - trackW * 0.5f, top, trackW, bottom - top, trackW * 0.5f, 1.0f);

    // The glowing fill, from the thumb down to the bottom.
    const float thumbY = juce::jlimit (top, bottom, sliderPos);
    if (thumbY < bottom - 1.0f)
    {
        juce::ColourGradient fillGradient (accentBright, centreX, thumbY,
                                           accentPurple, centreX, bottom, false);
        g.setGradientFill (fillGradient);
        g.fillRoundedRectangle (centreX - trackW * 0.5f, thumbY, trackW, bottom - thumbY,
                                trackW * 0.5f);
    }

    // The thumb: a slim, minimal handle — a small pill centred on
    // the track. The old thumb was a big chunky 20 px block that
    // read as goofy; this one is sleek and stays clearly visible
    // against the glowing fill, without dominating the fader.
    const float thumbW = 28.0f;
    const float thumbH = 10.0f;
    juce::ColourGradient thumbGradient (juce::Colour (0xfff0edff), centreX, thumbY - thumbH * 0.5f,
                                        juce::Colour (0xffc4b5e6), centreX, thumbY + thumbH * 0.5f, false);
    g.setGradientFill (thumbGradient);
    g.fillRoundedRectangle (centreX - thumbW * 0.5f, thumbY - thumbH * 0.5f, thumbW, thumbH, thumbH * 0.5f);
    g.setColour (accentBright);
    g.drawRoundedRectangle (centreX - thumbW * 0.5f, thumbY - thumbH * 0.5f, thumbW, thumbH, thumbH * 0.5f, 1.0f);

    juce::ignoreUnused (minSliderPos, maxSliderPos);
}

juce::Font PhrazeLookAndFeel::getComboBoxFont (juce::ComboBox& /*box*/)
{
    return bodyFont (15);
}

void PhrazeLookAndFeel::drawComboBox (juce::Graphics& g, int width, int height, bool isButtonDown,
                                      int /*buttonX*/, int /*buttonY*/, int /*buttonW*/, int /*buttonH*/,
                                      juce::ComboBox& box)
{
    const auto bounds = juce::Rectangle<float> (0, 0, (float) width, (float) height);
    g.setColour (panelBgDark);
    g.fillRoundedRectangle (bounds, 5.0f);
    g.setColour (isButtonDown || box.hasKeyboardFocus (true) ? accentPurple : panelBorder);
    g.drawRoundedRectangle (bounds.reduced (0.5f), 5.0f, 1.0f);

    // Chevron.
    const float cx = (float) width - 14.0f;
    const float cy = (float) height * 0.5f;
    juce::Path chevron;
    chevron.addTriangle (cx - 5.0f, cy - 2.0f, cx + 5.0f, cy - 2.0f, cx, cy + 4.0f);
    g.setColour (textMuted);
    g.fillPath (chevron);
}

void PhrazeLookAndFeel::drawPopupMenuBackground (juce::Graphics& g, int width, int height)
{
    g.fillAll (juce::Colour (0xff12101e));
    g.setColour (panelBorder);
    g.drawRect (0, 0, width, height, 1);
}

void PhrazeLookAndFeel::drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area,
                                           bool isSeparator, bool isActive, bool isHighlighted,
                                           bool isTicked, bool hasSubMenu, const juce::String& text,
                                           const juce::String& shortcutKeyText,
                                           const juce::Drawable* icon, const juce::Colour* textColour)
{
    if (isSeparator)
    {
        g.setColour (panelBorder);
        g.fillRect (area.reduced (8, 0).withHeight (1).withY (area.getCentreY()));
        return;
    }

    if (isHighlighted && isActive)
    {
        g.setColour (selectedRow);
        g.fillRect (area);
    }

    g.setColour (textColour != nullptr ? *textColour
                                       : (isActive ? textLight : textMuted));
    g.setFont (bodyFont (14));
    const int tickW = isTicked ? 18 : 4;
    g.drawText (text, area.withX (area.getX() + tickW).withWidth (area.getWidth() - tickW),
                juce::Justification::centredLeft, true);

    if (isTicked)
    {
        g.setColour (accentBright);
        g.drawText (juce::String::charToString ((juce::juce_wchar) 0x2713),
                    area.withWidth (18), juce::Justification::centred, true);
    }

    juce::ignoreUnused (hasSubMenu, shortcutKeyText, icon);
}

void PhrazeLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button,
                                              const juce::Colour& /*backgroundColour*/,
                                              bool shouldDrawButtonAsHighlighted,
                                              bool shouldDrawButtonAsDown)
{
    const auto bounds = button.getLocalBounds().toFloat();
    // A toggled-on TextButton glows purple so its state is
    // visible: the Mode buttons (Chop/Chord/Note), the Melody
    // toggle, and MIDI Learn when armed. (This used to ignore
    // the toggle state entirely, so the Mode buttons never
    // showed which mode was active.)
    const bool on = button.getToggleState();
    g.setColour (shouldDrawButtonAsDown ? selectedRow
                                        : (on ? accentPurple
                                              : (shouldDrawButtonAsHighlighted ? juce::Colour (0xff1e1a30) : panelBg)));
    g.fillRoundedRectangle (bounds, 5.0f);
    g.setColour (on || shouldDrawButtonAsHighlighted || shouldDrawButtonAsDown ? accentPurple : panelBorder);
    g.drawRoundedRectangle (bounds.reduced (0.5f), 5.0f, 1.0f);
}

void PhrazeLookAndFeel::drawButtonText (juce::Graphics& g, juce::TextButton& button,
                                        bool /*shouldDrawButtonAsHighlighted*/,
                                        bool /*shouldDrawButtonAsDown*/)
{
    g.setColour (button.getToggleState() ? juce::Colours::white : textLight);
    g.setFont (bodyFontBold (15));
    g.drawText (button.getButtonText(), button.getLocalBounds(),
                juce::Justification::centred, true);
}

void PhrazeLookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& button,
                                          bool shouldDrawButtonAsHighlighted,
                                          bool shouldDrawButtonAsDown)
{
    const auto bounds = button.getLocalBounds().toFloat();
    const bool on = button.getToggleState();

    g.setColour (shouldDrawButtonAsDown ? selectedRow : panelBgDark);
    g.fillRoundedRectangle (bounds, 6.0f);
    g.setColour (on ? accentPurple : (shouldDrawButtonAsHighlighted ? accentPurple : panelBorder));
    g.drawRoundedRectangle (bounds.reduced (0.5f), 6.0f, on ? 1.5f : 1.0f);

    // Power glyph: a circle with a gap at the top, and a vertical
    // line through the gap.
    const float cx = bounds.getCentreX();
    const float cy = bounds.getCentreY() + 1.0f;
    const float r = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.26f;
    const juce::Colour glyphColour = on ? accentBright : textMuted;

    juce::Path arc;
    arc.addArc (cx - r, cy - r, r * 2.0f, r * 2.0f,
                -juce::MathConstants<float>::pi * 0.38f,
                juce::MathConstants<float>::pi * 1.38f, true);
    g.setColour (glyphColour);
    g.strokePath (arc, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved,
                                            juce::PathStrokeType::rounded));

    g.drawLine (cx, cy - r - 4.0f, cx, cy - r * 0.15f, 2.2f);
}
