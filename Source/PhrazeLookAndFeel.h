#pragma once

#include <JuceHeader.h>

// PhrazeLookAndFeel — the custom-drawn faceplate styling.
//
// Everything is vector-drawn to match the mockup (UI-SPEC.md):
// dark obsidian panels, violet/purple accents, one indicator
// notch per knob (SPEC.md §8.8 — the render's multiple notches
// are artefacts), Mix slider handles sitting ON their tracks.
struct PhrazeLookAndFeel : public juce::LookAndFeel_V4
{
    PhrazeLookAndFeel();

    // Palette (UI-SPEC.md §1).
    static const juce::Colour panelBg;        // #14121f
    static const juce::Colour panelBgDark;    // #0d0c14
    static const juce::Colour panelBorder;    // #2a2640
    static const juce::Colour accentPurple;   // #8b5cf6
    static const juce::Colour accentBright;   // #a855f7
    static const juce::Colour accentBlue;     // #3b82f6
    static const juce::Colour accentGreen;    // #84cc16
    static const juce::Colour textLight;      // #e8e6f0
    static const juce::Colour textMuted;      // #8a86a0
    static const juce::Colour selectedRow;    // #3e1697
    static const juce::Colour whiteKey;       // #ad9acf
    static const juce::Colour blackKey;       // #010102

    // Fonts (UI-SPEC.md §1) — embedded from Assets/Fonts/, loaded
    // from binary data so the plugin does not depend on the fonts
    // being installed on the user's machine.
    //   Audiowide  — display font (value readouts, PHRAZE logo).
    //   Orbitron   — header/titles font (panel titles, VOCAL INSTRUMENT).
    //   Inter      — body font (labels, buttons, dropdowns, status).
    // If the embedded data is missing, each falls back to the
    // default sans so the UI still renders.
    static juce::Font displayFont (int size);  // Audiowide
    static juce::Font headerFont (int size);   // Orbitron Bold
    static juce::Font titleFont (int size);    // Audiowide
    static juce::Font bodyFont (int size);     // Inter Regular
    static juce::Font bodyFontMedium (int size); // Inter Medium
    static juce::Font bodyFontBold (int size);   // Inter Bold

    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPos, float rotaryStartAngle, float rotaryEndAngle,
                           juce::Slider& slider) override;

    void drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPos, float minSliderPos, float maxSliderPos,
                           const juce::Slider::SliderStyle style,
                           juce::Slider& slider) override;

    void drawComboBox (juce::Graphics& g, int width, int height, bool isButtonDown,
                       int buttonX, int buttonY, int buttonW, int buttonH,
                       juce::ComboBox& box) override;
    juce::Font getComboBoxFont (juce::ComboBox& box) override;

    void drawPopupMenuBackground (juce::Graphics& g, int width, int height) override;
    void drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area,
                            bool isSeparator, bool isActive, bool isHighlighted,
                            bool isTicked, bool hasSubMenu, const juce::String& text,
                            const juce::String& shortcutKeyText,
                            const juce::Drawable* icon, const juce::Colour* textColour) override;

    void drawButtonBackground (juce::Graphics& g, juce::Button& button,
                               const juce::Colour& backgroundColour,
                               bool shouldDrawButtonAsHighlighted,
                               bool shouldDrawButtonAsDown) override;
    void drawButtonText (juce::Graphics& g, juce::TextButton& button,
                         bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;

    // The Effects power toggle: a power glyph in a dark rounded
    // square, glowing purple when on.
    void drawToggleButton (juce::Graphics& g, juce::ToggleButton& button,
                           bool shouldDrawButtonAsHighlighted,
                           bool shouldDrawButtonAsDown) override;
};
