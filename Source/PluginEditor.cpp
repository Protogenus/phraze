#include "PluginEditor.h"

// Design grid (1536x1024, UI-SPEC.md). All bounds are in this
// grid and scaled to the window by design().
namespace PhrazeLayout
{
    constexpr int W = 1536, H = 1024;
    constexpr int margin = 16, gap = 16;

    // Header bar.
    constexpr int headerY = 8, headerH = 56;

    // Upper workspace: Vocal Library 33%, Keyswitch & Scale 45%,
    // Transpose/Formant 22%.
    constexpr int upperY = 76, upperH = 388;
    constexpr int libraryX = 16,   libraryW = 486;
    constexpr int waveformX = 518, waveformW = 662;
    constexpr int transposeX = 1196, transposeW = 324;

    // Lower workspace: Voice Controls 39%, Mix 21%, Effects 40%.
    constexpr int lowerY = 476, lowerH = 288;
    constexpr int voiceX = 16,  voiceW = 574;
    constexpr int mixX = 606,   mixW = 309;
    constexpr int effectsX = 931, effectsW = 589;

    // Keyboard + status bar.
    constexpr int keyboardY = 776, keyboardH = 184;
    constexpr int statusY = 972, statusH = 44;
}

using namespace PhrazeLayout;

//======================================================================
// Editor

PhrazeAudioProcessorEditor::PhrazeAudioProcessorEditor (PhrazeAudioProcessor& p)
    : AudioProcessorEditor (&p), processor (p)
{
    setLookAndFeel (&lookAndFeel);
    // Open at the design size, but never larger than the screen:
    // clamp to 60% of the primary display's usable area (excludes
    // the taskbar) so the whole window, including its resize corner,
    // is reachable on small monitors. 60% (not 92% or 75%) because
    // the 1536x1024 design size already nearly fills a 1080p screen,
    // so a 92% clamp only shaves ~3% and a 75% clamp still opens
    // very large; 60% opens at about 972x648 on 1080p. The window
    // stays resizable (fixed 3:2 aspect) for larger screens.
    int initW = W, initH = H;
    if (auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
    {
        const auto area = display->userArea;
        const double scale = juce::jmin (1.0, juce::jmin (
            (area.getWidth() * 0.60) / (double) W,
            (area.getHeight() * 0.60) / (double) H));
        initW = (int) (W * scale);
        initH = (int) (H * scale);
    }
    setSize (initW, initH);
    setResizable (true, true);
    setResizeLimits (768, 512, 3072, 2048);
    if (auto* constrainer = getConstrainer())
        constrainer->setFixedAspectRatio (1.5f);

    auto& apvts = processor.apvts;

    // ---- Header ------------------------------------------------------
    presetPrevButton.onClick = [this]
    {
        const int index = processor.getPresets().navigate (-1);
        if (index >= 0) processor.loadPresetAtIndex (index);
        refreshPresetMenuButton();
    };
    presetNextButton.onClick = [this]
    {
        const int index = processor.getPresets().navigate (1);
        if (index >= 0) processor.loadPresetAtIndex (index);
        refreshPresetMenuButton();
    };
    presetMenuButton.onClick = [this] { showPresetMenu(); };
    saveButton.onClick = [this] { saveCurrentPreset(); };
    deleteButton.onClick = [this] { deleteCurrentPreset(); };
    settingsButton.onClick = [this] { showSettingsMenu(); };

    addAndMakeVisible (presetPrevButton);
    addAndMakeVisible (presetNextButton);
    addAndMakeVisible (presetMenuButton);
    addAndMakeVisible (saveButton);
    addAndMakeVisible (deleteButton);
    addAndMakeVisible (settingsButton);

    // ---- Vocal Library ----------------------------------------------
    browseButton.onClick = [this]
    {
        fileChooser = std::make_unique<juce::FileChooser> (
            "Import a vocal file", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.mp3");
        // The callback fires asynchronously; the editor may be
        // closed by then (hosts close plugin UIs constantly), so
        // it holds a SafePointer and bails out if the editor is
        // gone instead of touching a dead `this`.
        juce::Component::SafePointer<PhrazeAudioProcessorEditor> safeThis (this);
        fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                      | juce::FileBrowserComponent::canSelectFiles,
                                  [safeThis] (const juce::FileChooser& chooser)
                                  {
                                      if (safeThis == nullptr)
                                          return;
                                      const auto file = chooser.getResult();
                                      if (file.existsAsFile())
                                          safeThis->startImport (file);
                                  });
    };
    addAndMakeVisible (browseButton);
    libraryViewport.setViewedComponent (&libraryList, false);
    libraryViewport.setScrollBarsShown (true, false);
    addAndMakeVisible (libraryViewport);

    // ---- Waveform ----------------------------------------------------
    // Scale Lock and Key live in a slim strip above the waveform.
    // Scale Lock is on the left, Key on the right. The Key
    // dropdown shows just the note name (C, D, E...) — the old
    // "C-1 - B-1" text read like a range and hid what the Key is.
    // Together the two dropdowns read as one thing, e.g. "Major"
    // + "G" = G Major. The Key is set via this dropdown only.
    for (int i = 0; i < 12; ++i)
        rootKeyBox.addItem (juce::String (ScaleLock::keyName (i)), i + 1);
    scaleBox.addItemList ({ "Chromatic", "Major", "Minor" }, 1);

    rootKeyLabel.setColour (juce::Label::textColourId, PhrazeLookAndFeel::textMuted);
    scaleLabel.setColour (juce::Label::textColourId, PhrazeLookAndFeel::textMuted);
    addAndMakeVisible (rootKeyLabel);
    addAndMakeVisible (rootKeyBox);
    addAndMakeVisible (scaleLabel);
    addAndMakeVisible (scaleBox);
    addAndMakeVisible (waveformDisplay);
    // Trim handles on the waveform: dragging a handle (or the
    // region itself) moves the playable region live — the next
    // note plays the new region — and releasing the drag saves
    // the preset with the new trim, so the region survives a
    // preset change and a project reload.
    waveformDisplay.onTrimChanged = [this] (double startSec, double endSec, bool committed)
    {
        processor.setTrimRegion (startSec, endSec);
        if (committed)
            saveCurrentPreset();
    };

    // ---- Transpose / Formant -----------------------------------------
    auto stepTranspose = [this] (int delta)
    {
        auto* param = processor.apvts.getParameter ("transpose");
        const float current = *processor.apvts.getRawParameterValue ("transpose");
        const float next = juce::jlimit (-12.0f, 12.0f, current + (float) delta);
        param->setValueNotifyingHost (param->getNormalisableRange().convertTo0to1 (next));
    };
    transposeUpButton.onClick = [stepTranspose] { stepTranspose (1); };
    transposeDownButton.onClick = [stepTranspose] { stepTranspose (-1); };
    transposeValueLabel.setColour (juce::Label::textColourId, PhrazeLookAndFeel::textLight);
    transposeValueLabel.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (transposeValueLabel);
    addAndMakeVisible (transposeUpButton);
    addAndMakeVisible (transposeDownButton);
    addAndMakeVisible (formantKnob);
    formantValueLabel.setColour (juce::Label::textColourId, PhrazeLookAndFeel::textLight);
    formantValueLabel.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (formantValueLabel);

    // ---- Knobs, sliders, combos --------------------------------------
    auto setupKnob = [this] (juce::Slider& knob, const juce::String& paramId, float defaultValue)
    {
        knob.setSliderStyle (juce::Slider::RotaryVerticalDrag);
        knob.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        knob.setDoubleClickReturnValue (true, defaultValue);
        addAndMakeVisible (knob);
        learnableControls[&knob] = paramId;
        knob.addMouseListener (this, false);
    };
    auto setupFader = [this] (juce::Slider& slider, const juce::String& paramId, float defaultValue)
    {
        slider.setSliderStyle (juce::Slider::LinearVertical);
        slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        slider.setDoubleClickReturnValue (true, defaultValue);
        addAndMakeVisible (slider);
        learnableControls[&slider] = paramId;
        slider.addMouseListener (this, false);
    };

    setupKnob (formantKnob, "formant", 0.0f);
    setupKnob (pitchKnob, "pitch", 0.0f);
    setupKnob (glideKnob, "glide", 50.0f);
    setupKnob (attackKnob, "attack", 2.0f);
    setupKnob (releaseKnob, "release", 120.0f);
    setupKnob (reverbMixKnob, "reverbMix", 35.0f);
    setupKnob (reverbSizeKnob, "reverbSize", 60.0f);
    setupKnob (delayMixKnob, "delayMix", 25.0f);
    setupKnob (delayFeedbackKnob, "delayFeedback", 35.0f);

    setupFader (drySlider, "dryLevel", -60.0f);
    setupFader (voiceSlider, "voiceLevel", 0.0f);
    setupFader (reverbSlider, "reverbLevel", -12.0f); // double-click reset = the new default

    reverbTypeBox.addItemList ({ "Hall", "Room", "Plate" }, 1);
    for (const auto& t : PhrazeAudioProcessor::getDelayTimes())
        delayTimeBox.addItem (t.first, delayTimeBox.getNumItems() + 1);
    addAndMakeVisible (reverbTypeBox);
    addAndMakeVisible (delayTimeBox);

    effectsPowerButton.setClickingTogglesState (true);
    addAndMakeVisible (effectsPowerButton);

    // Reverb / Delay power toggles: same power-glyph ToggleButton
    // style as the master, attached to "reverbOn" / "delayOn".
    reverbPowerButton.setClickingTogglesState (true);
    delayPowerButton.setClickingTogglesState (true);
    addAndMakeVisible (reverbPowerButton);
    addAndMakeVisible (delayPowerButton);

    // Mode switch: three toggle buttons in one radio group. Tapping
    // one sets the "mode" parameter (0 = Chop, 1 = Chord, 2 = Note);
    // the timer keeps the toggle states in sync when the parameter
    // changes from elsewhere (preset load, host automation).
    auto setMode = [this] (int modeIndex)
    {
        // The UI mode buttons are the ONLY place mode defaults
        // are applied: the mode's best Attack/Release + Glide 0.
        // The mode parameter listener deliberately does not do
        // this, so a preset load, a project reload, or host
        // automation of mode cannot clobber the preset's or the
        // user's own values.
        processor.applyModeDefaults (modeIndex);
    };
    modeChopButton.setClickingTogglesState (true);
    modeChordButton.setClickingTogglesState (true);
    modeNoteButton.setClickingTogglesState (true);
    modeChopButton.setRadioGroupId (1);
    modeChordButton.setRadioGroupId (1);
    modeNoteButton.setRadioGroupId (1);
    // Segmented-control look: the active button glows purple, the
    // inactive ones are dark. (TextButton "on" colours.)
    for (auto* b : { &modeChopButton, &modeChordButton, &modeNoteButton })
    {
        b->setColour (juce::TextButton::buttonColourId, PhrazeLookAndFeel::panelBgDark);
        b->setColour (juce::TextButton::buttonOnColourId, PhrazeLookAndFeel::accentPurple);
        b->setColour (juce::TextButton::textColourOnId, juce::Colours::white);
        b->setColour (juce::TextButton::textColourOffId, PhrazeLookAndFeel::textMuted);
    }
    modeChopButton.onClick = [setMode] { setMode (0); };
    modeChordButton.onClick = [setMode] { setMode (1); };
    modeNoteButton.onClick = [setMode] { setMode (2); };
    modeLabel.setColour (juce::Label::textColourId, PhrazeLookAndFeel::textMuted);
    addAndMakeVisible (modeLabel);
    addAndMakeVisible (modeChopButton);
    addAndMakeVisible (modeChordButton);
    addAndMakeVisible (modeNoteButton);

    for (auto* label : { &pitchValueLabel, &glideValueLabel, &attackValueLabel, &releaseValueLabel,
                         &dryValueLabel, &voiceValueLabel, &reverbValueLabel,
                         &reverbMixValueLabel, &reverbSizeValueLabel,
                         &delayMixValueLabel, &delayFeedbackValueLabel })
    {
        // The three Mix readouts (Dry/Voice/Reverb) use DejaVu Sans
        // because they show "-∞ dB" at the minimum, and none of
        // Audiowide, Orbitron or Inter contains the ∞ glyph (U+221E).
        // DejaVu Sans is the system font on Linux; on Windows/macOS
        // it falls back to the default font, which contains ∞ too.
        label->setColour (juce::Label::textColourId, PhrazeLookAndFeel::textLight);
        label->setJustificationType (juce::Justification::centred);
        addAndMakeVisible (label);
    }

    // ---- Keyboard + status bar ---------------------------------------
    keyboard.setMidiCallback ([this] (const juce::MidiMessage& m) { processor.injectMidi (m); });
    addAndMakeVisible (keyboard);

    statusLabel.setColour (juce::Label::textColourId, PhrazeLookAndFeel::textLight);
    addAndMakeVisible (statusLabel);

    midiLearnButton.setClickingTogglesState (true);
    midiLearnButton.onClick = [this]
    {
        const bool armed = midiLearnButton.getToggleState();
        processor.setMidiLearnArmed (armed);
        if (armed)
            processor.setStatusMessage ("MIDI Learn: click a control");
    };
    addAndMakeVisible (midiLearnButton);

    voicesLabel.setColour (juce::Label::textColourId, PhrazeLookAndFeel::textMuted);
    voicesLabel.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (voicesLabel);

    // ---- Melody mode (status bar) ------------------------------------
    // The toggle is bound to the "melodyOn" parameter; the pattern
    // button opens the picker menu; Edit opens the piano roll.
    // They live in the status bar so the faceplate layout is
    // untouched.
    melodyToggle.setClickingTogglesState (true);
    addAndMakeVisible (melodyToggle);

    melodyPatternButton.onClick = [this] { showMelodyPatternMenu(); };
    addAndMakeVisible (melodyPatternButton);

    melodyEditButton.onClick = [this] { showPianoRoll(); };
    addAndMakeVisible (melodyEditButton);

    // Stops the currently playing melody (sequencer + sounding
    // voices) without turning Melody off or changing the pattern.
    melodyStopButton.onClick = [this] { processor.stopMelody(); };
    addAndMakeVisible (melodyStopButton);

    // ---- APVTS attachments -------------------------------------------
    pitchAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, "pitch", pitchKnob);
    glideAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, "glide", glideKnob);
    attackAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, "attack", attackKnob);
    releaseAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, "release", releaseKnob);
    formantAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, "formant", formantKnob);
    dryAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, "dryLevel", drySlider);
    voiceAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, "voiceLevel", voiceSlider);
    reverbAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, "reverbLevel", reverbSlider);
    reverbMixAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, "reverbMix", reverbMixKnob);
    reverbSizeAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, "reverbSize", reverbSizeKnob);
    delayMixAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, "delayMix", delayMixKnob);
    delayFeedbackAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, "delayFeedback", delayFeedbackKnob);

    rootKeyAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, "key", rootKeyBox);
    scaleAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, "scale", scaleBox);
    reverbTypeAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, "reverbType", reverbTypeBox);
    delayTimeAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, "delayTime", delayTimeBox);
    effectsPowerAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "effectsOn", effectsPowerButton);
    reverbPowerAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "reverbOn", reverbPowerButton);
    delayPowerAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "delayOn", delayPowerButton);
    melodyAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "melodyOn", melodyToggle);

    refreshPresetMenuButton();
    refreshLibraryList();
    startTimerHz (30);

    // Ask about the soundbank location once, after the editor opens.
    juce::Component::SafePointer<PhrazeAudioProcessorEditor> safeThis (this);
    juce::MessageManager::callAsync ([safeThis] { if (safeThis != nullptr) safeThis->checkSoundbankState(); });
}

PhrazeAudioProcessorEditor::~PhrazeAudioProcessorEditor()
{
    // Disarm MIDI Learn so a stale armed state does not linger
    // after the UI closes (and so queued learn CCs are dropped).
    processor.setMidiLearnArmed (false);
    setLookAndFeel (nullptr);
}

juce::Rectangle<int> PhrazeAudioProcessorEditor::design (int x, int y, int w, int h) const
{
    const float sx = (float) getWidth() / (float) W;
    const float sy = (float) getHeight() / (float) H;
    return { (int) (x * sx), (int) (y * sy), (int) (w * sx), (int) (h * sy) };
}

float PhrazeAudioProcessorEditor::uiScale() const
{
    return juce::jmin ((float) getWidth() / (float) W, (float) getHeight() / (float) H);
}

juce::Font PhrazeAudioProcessorEditor::scaledFont (int designSize) const
{
    // Inter — the body font.
    return PhrazeLookAndFeel::bodyFont ((int) juce::jmax (9.0f, (float) designSize * uiScale()));
}

juce::Font PhrazeAudioProcessorEditor::scaledDisplayFont (int designSize) const
{
    // Audiowide — the display font for value readouts.
    return PhrazeLookAndFeel::displayFont ((int) juce::jmax (9.0f, (float) designSize * uiScale()));
}

juce::Font PhrazeAudioProcessorEditor::scaledHeaderFont (int designSize) const
{
    return PhrazeLookAndFeel::headerFont ((int) juce::jmax (9.0f, (float) designSize * uiScale()));
}

juce::Font PhrazeAudioProcessorEditor::scaledTitleFont (int designSize) const
{
    return PhrazeLookAndFeel::titleFont ((int) juce::jmax (9.0f, (float) designSize * uiScale()));
}

void PhrazeAudioProcessorEditor::updateFonts()
{
    // Every label font, in design pixels, scaled to the window.
    // Body labels use Inter; value readouts use Audiowide.
    // The three Mix readouts (Dry/Voice/Reverb) stay on DejaVu
    // Sans because they show "-∞ dB" at the minimum, and none of
    // Audiowide, Orbitron or Inter contains the ∞ glyph (U+221E).
    rootKeyLabel.setFont (scaledFont (13));
    scaleLabel.setFont (scaledFont (13));
    transposeValueLabel.setFont (scaledDisplayFont (16));
    formantValueLabel.setFont (scaledDisplayFont (14));
    modeLabel.setFont (scaledFont (13));
    for (auto* label : { &pitchValueLabel, &glideValueLabel, &attackValueLabel, &releaseValueLabel,
                         &reverbMixValueLabel, &reverbSizeValueLabel,
                         &delayMixValueLabel, &delayFeedbackValueLabel })
        label->setFont (scaledDisplayFont (14));
    for (auto* label : { &dryValueLabel, &voiceValueLabel, &reverbValueLabel })
        label->setFont (juce::Font ("DejaVu Sans", juce::jmax (9.0f, 14.0f * uiScale()), juce::Font::plain));
    statusLabel.setFont (scaledFont (14));
    voicesLabel.setFont (scaledFont (14));
}

//======================================================================
// Painting — the static faceplate chrome (panels, headers, logo).

void PhrazeAudioProcessorEditor::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();

    // Background: near-black with a deep purple glow at the top.
    g.fillAll (juce::Colour (0xff0a0910));
    juce::ColourGradient glow (juce::Colour (0xff2a1a4d).withAlpha (0.55f), bounds.getCentreX(), 0.0f,
                               juce::Colours::transparentBlack, bounds.getCentreX(), bounds.getHeight() * 0.45f, false);
    g.setGradientFill (glow);
    g.fillRect (bounds);

    auto drawPanel = [&] (const juce::Rectangle<int>& panel, const juce::String& header)
    {
        const auto r = panel.toFloat();
        g.setColour (PhrazeLookAndFeel::panelBg);
        g.fillRoundedRectangle (r, 10.0f);
        g.setColour (PhrazeLookAndFeel::panelBorder);
        g.drawRoundedRectangle (r.reduced (0.5f), 10.0f, 1.0f);
        // Soft purple glow along the top edge.
        g.setColour (PhrazeLookAndFeel::accentPurple.withAlpha (0.35f));
        g.drawLine (r.getX() + 12.0f, r.getY() + 1.0f, r.getRight() - 12.0f, r.getY() + 1.0f, 1.5f);

        if (header.isNotEmpty())
        {
            // Panel title + diamond. Every offset here is a design
            // pixel multiplied by the window scale, so the title,
            // the diamond and the content below all move together
            // at any window size. (The old code mixed raw pixel
            // offsets — title box at +8 with a fixed 22 px height,
            // diamond at +19*s — with scaled content positions, so
            // at any size other than 100% the title drifted into
            // the labels below it and the diamond sat ~7 px above
            // the text. The title box bottom is panelY+32 design;
            // the nearest content below is the Waveform labels at
            // +34 and the Effects sub-labels at +36, so there is
            // always a clean gap.)
            const float s = uiScale();
            const float titleX = (float) panel.getX() + 30.0f * s;
            const float titleY = (float) panel.getY() + 8.0f * s;
            const float titleW = (float) panel.getWidth() - 32.0f * s;
            const float titleH = 24.0f * s;

            // Small purple diamond beside the title — the same
            // shape, size and colour on every panel. Its centre is
            // the title text box centre, so it sits on the same
            // line as the title at every window size.
            juce::Path diamond;
            const float cx = (float) panel.getX() + 16.0f * s;
            const float cy = titleY + titleH * 0.5f;
            diamond.addPolygon (juce::Point<float> (cx, cy), 4, 5.0f * s,
                                juce::MathConstants<float>::pi * 0.25f);
            g.setColour (PhrazeLookAndFeel::accentPurple);
            g.fillPath (diamond);

            g.setColour (PhrazeLookAndFeel::textMuted);
            g.setFont (scaledHeaderFont (18));
            g.drawText (header, (int) titleX, (int) titleY, (int) titleW, (int) titleH,
                        juce::Justification::centredLeft, true);
        }
    };

    // ---- Logo --------------------------------------------------------
    {
        const float lx = 24.0f * (float) getWidth() / (float) W;
        const float ly = 14.0f * (float) getHeight() / (float) H;
        const float barW = 7.0f * (float) getWidth() / (float) W;
        const float heights[] = { 18.0f, 34.0f, 26.0f, 40.0f, 22.0f };
        const juce::Colour barColours[] = {
            juce::Colour (0xff22d3ee), juce::Colour (0xff3b82f6), juce::Colour (0xff8b5cf6),
            juce::Colour (0xffa855f7), juce::Colour (0xffec4899),
        };
        for (int i = 0; i < 5; ++i)
        {
            g.setColour (barColours[i]);
            const float h = heights[i] * (float) getHeight() / (float) H;
            g.fillRoundedRectangle (lx + i * (barW + 3.0f), ly + 40.0f * (float) getHeight() / (float) H - h,
                                    barW, h, 2.0f);
        }

        g.setColour (juce::Colours::white);
        g.setFont (scaledTitleFont (30));
        g.drawText ("PHRAZE", 92 * (float) getWidth() / (float) W, 10 * (float) getHeight() / (float) H,
                    300, 30, juce::Justification::centredLeft, true);
        g.setColour (PhrazeLookAndFeel::textMuted);
        g.setFont (scaledHeaderFont (11));
        g.drawText ("VOCAL INSTRUMENT", 92 * (float) getWidth() / (float) W, 40 * (float) getHeight() / (float) H,
                    300, 16, juce::Justification::centredLeft, true);
    }

    // ---- Panels ------------------------------------------------------
    drawPanel (design (libraryX, upperY, libraryW, upperH), "VOCAL LIBRARY");
    drawPanel (design (waveformX, upperY, waveformW, upperH), "WAVEFORM");
    drawPanel (design (transposeX, upperY, transposeW, upperH), "");
    drawPanel (design (voiceX, lowerY, voiceW, lowerH), "VOICE CONTROLS");
    drawPanel (design (mixX, lowerY, mixW, lowerH), "MIX");
    drawPanel (design (effectsX, lowerY, effectsW, lowerH), "EFFECTS");

    // Transpose / Formant headers (inside the shared panel).
    g.setColour (PhrazeLookAndFeel::textMuted);
    g.setFont (scaledHeaderFont (13));
    g.drawText ("TRANSPOSE", design (transposeX + 16, upperY + 10, 200, 18),
                juce::Justification::centredLeft, true);
    g.drawText ("FORMANT", design (transposeX + 16, upperY + 108, 200, 18),
                juce::Justification::centredLeft, true);

    // Voice Controls knob labels.
    // The offsets are design pixels scaled by the window scale —
    // the old raw -26 px offset did not scale, so at small window
    // sizes the labels drifted up into the panel title.
    const float s = uiScale();
    g.setFont (scaledHeaderFont (13));
    auto knobLabel = [&] (const juce::Slider& knob, const juce::String& text)
    {
        const auto kb = knob.getBounds();
        g.drawText (text, kb.getX(), (int) (kb.getY() - 26.0f * s), kb.getWidth(), (int) (18.0f * s),
                    juce::Justification::centred, true);
    };
    knobLabel (pitchKnob, "Pitch");
    knobLabel (glideKnob, "Glide");
    knobLabel (attackKnob, "Attack");
    knobLabel (releaseKnob, "Release");

    // Mix slider labels.
    auto faderLabel = [&] (const juce::Slider& slider, const juce::String& text)
    {
        const auto sb = slider.getBounds();
        g.drawText (text, sb.getX(), (int) (sb.getY() - 26.0f * s), sb.getWidth(), (int) (18.0f * s),
                    juce::Justification::centred, true);
    };
    faderLabel (drySlider, "Dry");
    faderLabel (voiceSlider, "Voice");
    faderLabel (reverbSlider, "Reverb");

    // Effects sub-labels and divider.
    g.drawText ("Reverb", design (effectsX + 16, lowerY + 36, 200, 18),
                juce::Justification::centredLeft, true);
    g.drawText ("Delay", design (effectsX + 305, lowerY + 36, 200, 18),
                juce::Justification::centredLeft, true);
    g.setColour (PhrazeLookAndFeel::panelBorder);
    const auto dividerX = design (effectsX + 292, lowerY + 40, 1, lowerH - 56);
    g.fillRect (dividerX);

    // Effects knob labels (offsets in design pixels, scaled).
    auto smallKnobLabel = [&] (const juce::Slider& knob, const juce::String& text)
    {
        const auto kb = knob.getBounds();
        g.drawText (text, kb.getX(), (int) (kb.getY() - 22.0f * s), kb.getWidth(), (int) (16.0f * s),
                    juce::Justification::centred, true);
    };
    smallKnobLabel (reverbMixKnob, "Mix");
    smallKnobLabel (reverbSizeKnob, "Size");
    smallKnobLabel (delayMixKnob, "Mix");
    smallKnobLabel (delayFeedbackKnob, "Feedback");

    // ---- Status bar --------------------------------------------------
    const auto statusBar = design (16, statusY, 1504, statusH);
    g.setColour (PhrazeLookAndFeel::panelBgDark);
    g.fillRoundedRectangle (statusBar.toFloat(), 6.0f);
    g.setColour (PhrazeLookAndFeel::panelBorder);
    g.drawRoundedRectangle (statusBar.toFloat().reduced (0.5f), 6.0f, 1.0f);

    // Glowing purple dot before the status text (offset and size
    // in design pixels, scaled — the old raw 14/8 px values let
    // the dot overlap the status text at small window sizes).
    g.setColour (PhrazeLookAndFeel::accentBright);
    g.fillEllipse ((float) statusBar.getX() + 14.0f * s, (float) statusBar.getCentreY() - 4.0f * s,
                   8.0f * s, 8.0f * s);
}

//======================================================================
// Layout

void PhrazeAudioProcessorEditor::resized()
{
    // Fonts scale with the window (see uiScale), so text stays
    // proportional to the panels instead of cramming into shrunken
    // boxes at small window sizes.
    updateFonts();

    // Header.
    presetPrevButton.setBounds (design (620, 16, 40, 40));
    presetNextButton.setBounds (design (668, 16, 40, 40));
    presetMenuButton.setBounds (design (716, 16, 260, 40));
    saveButton.setBounds (design (1384, 16, 40, 40));
    deleteButton.setBounds (design (1432, 16, 40, 40));
    settingsButton.setBounds (design (1480, 16, 40, 40));

    // Vocal Library: no dropzone — the file list fills the
    // panel, with the Browse button at the bottom.
    libraryViewport.setBounds (design (libraryX + 16, upperY + 48, 454, 280));
    browseButton.setBounds (design (libraryX + 16, upperY + 340, 120, 32));

    // Scale Lock & Key.
    scaleLabel.setBounds (design (waveformX + 16, upperY + 34, 300, 18));
    scaleBox.setBounds (design (waveformX + 16, upperY + 54, 300, 36));
    rootKeyLabel.setBounds (design (waveformX + 332, upperY + 34, 300, 18));
    rootKeyBox.setBounds (design (waveformX + 332, upperY + 54, 300, 36));
    waveformDisplay.setBounds (design (waveformX + 16, upperY + 108, 630, 264));

    // Transpose / Formant.
    transposeValueLabel.setBounds (design (transposeX + 16, upperY + 34, 150, 36));
    transposeUpButton.setBounds (design (transposeX + 166, upperY + 34, 28, 17));
    transposeDownButton.setBounds (design (transposeX + 166, upperY + 53, 28, 17));
    formantKnob.setBounds (design (transposeX + 92, upperY + 140, 140, 140));
    formantValueLabel.setBounds (design (transposeX + 92, upperY + 284, 140, 24));

    // Voice Controls: 4 knobs.
    const int knobW = 120, knobH = 120, knobY = lowerY + 64;
    const int knobXs[] = { voiceX + 16, voiceX + 156, voiceX + 296, voiceX + 436 };
    pitchKnob.setBounds (design (knobXs[0], knobY, knobW, knobH));
    glideKnob.setBounds (design (knobXs[1], knobY, knobW, knobH));
    attackKnob.setBounds (design (knobXs[2], knobY, knobW, knobH));
    releaseKnob.setBounds (design (knobXs[3], knobY, knobW, knobH));
    pitchValueLabel.setBounds (design (knobXs[0], knobY + knobH + 8, knobW, 24));
    glideValueLabel.setBounds (design (knobXs[1], knobY + knobH + 8, knobW, 24));
    attackValueLabel.setBounds (design (knobXs[2], knobY + knobH + 8, knobW, 24));
    releaseValueLabel.setBounds (design (knobXs[3], knobY + knobH + 8, knobW, 24));

    // Mode switch row, below the knob value readouts.
    const int modeY = lowerY + 228;
    modeLabel.setBounds (design (voiceX + 16, modeY, 50, 32));
    modeChopButton.setBounds (design (voiceX + 76, modeY, 140, 32));
    modeChordButton.setBounds (design (voiceX + 224, modeY, 140, 32));
    modeNoteButton.setBounds (design (voiceX + 372, modeY, 140, 32));

    // Mix: 3 vertical faders.
    const int faderW = 64, faderH = 160, faderY = lowerY + 64;
    const int faderXs[] = { mixX + 16, mixX + 122, mixX + 228 };
    drySlider.setBounds (design (faderXs[0], faderY, faderW, faderH));
    voiceSlider.setBounds (design (faderXs[1], faderY, faderW, faderH));
    reverbSlider.setBounds (design (faderXs[2], faderY, faderW, faderH));
    dryValueLabel.setBounds (design (faderXs[0] - 8, faderY + faderH + 8, faderW + 16, 24));
    voiceValueLabel.setBounds (design (faderXs[1] - 8, faderY + faderH + 8, faderW + 16, 24));
    reverbValueLabel.setBounds (design (faderXs[2] - 8, faderY + faderH + 8, faderW + 16, 24));

    // Effects.
    effectsPowerButton.setBounds (design (effectsX + effectsW - 52, lowerY + 12, 36, 36));
    // Power toggles at the end of the same row as each effect's
    // dropdown, so Reverb can be on while Delay is off (and vice
    // versa) without a stray button beside the label.
    reverbTypeBox.setBounds (design (effectsX + 16, lowerY + 58, 200, 32));
    reverbPowerButton.setBounds (design (effectsX + 224, lowerY + 58, 32, 32));
    delayTimeBox.setBounds (design (effectsX + 305, lowerY + 58, 200, 32));
    delayPowerButton.setBounds (design (effectsX + 513, lowerY + 58, 32, 32));
    const int fxKnobW = 90, fxKnobH = 90, fxKnobY = lowerY + 118;
    reverbMixKnob.setBounds (design (effectsX + 29, fxKnobY, fxKnobW, fxKnobH));
    reverbSizeKnob.setBounds (design (effectsX + 149, fxKnobY, fxKnobW, fxKnobH));
    delayMixKnob.setBounds (design (effectsX + 318, fxKnobY, fxKnobW, fxKnobH));
    delayFeedbackKnob.setBounds (design (effectsX + 438, fxKnobY, fxKnobW, fxKnobH));
    reverbMixValueLabel.setBounds (design (effectsX + 29, fxKnobY + fxKnobH + 6, fxKnobW, 24));
    reverbSizeValueLabel.setBounds (design (effectsX + 149, fxKnobY + fxKnobH + 6, fxKnobW, 24));
    delayMixValueLabel.setBounds (design (effectsX + 318, fxKnobY + fxKnobH + 6, fxKnobW, 24));
    delayFeedbackValueLabel.setBounds (design (effectsX + 438, fxKnobY + fxKnobH + 6, fxKnobW, 24));

    // Keyboard + status bar.
    keyboard.setBounds (design (16, keyboardY, 1504, keyboardH));
    statusLabel.setBounds (design (44, statusY, 600, statusH));
    // Melody mode (status bar, between the status text and MIDI
    // Learn): the on/off toggle, the pattern picker button, the
    // Edit button that opens the piano roll, and the Stop button
    // that silences a playing melody. 8 px gaps; the pattern
    // button is wide enough for a pattern name.
    melodyToggle.setBounds (design (664, statusY + 8, 90, 28));
    melodyPatternButton.setBounds (design (762, statusY + 8, 232, 28));
    melodyEditButton.setBounds (design (1002, statusY + 8, 72, 28));
    melodyStopButton.setBounds (design (1082, statusY + 8, 60, 28));
    midiLearnButton.setBounds (design (1150, statusY + 8, 130, 28));
    voicesLabel.setBounds (design (1300, statusY, 200, statusH));

    layoutLibraryRows();
}

//======================================================================
// Timer — polls the processor (message thread) and keeps the GUI in
// sync. Readouts are polled rather than driven by valueChanged
// callbacks, so no GUI work happens on the audio thread.

void PhrazeAudioProcessorEditor::timerCallback()
{
    // Drain the MIDI-learn event queue: the audio thread only
    // enqueues CC numbers here; the binding, file I/O and status
    // text happen on the message thread in processMidiLearnQueue.
    processor.processMidiLearnQueue();

    // Active notes -> keyboard illumination.
    const auto notes = processor.getActiveNotesSnapshot();
    if (notes != lastActiveNotes)
    {
        lastActiveNotes = notes;
        keyboard.setActiveNotes (notes);
    }

    // Key / Scale -> keyboard scale lock.
    const int key = processor.getCurrentKey();
    const int scale = (int) *processor.apvts.getRawParameterValue ("scale");
    if (key != lastKey || scale != lastScale)
    {
        lastKey = key;
        lastScale = scale;
        keyboard.setKeyAndScale (key, static_cast<ScaleLock::Scale> (scale));
    }

    // Root note -> keyboard root marker. The marker follows the
    // loaded sample or preset, so it moves when either changes.
    const int root = processor.getRootNote();
    if (root != lastRootNote)
    {
        lastRootNote = root;
        keyboard.setRootNote (root);
    }

    // The Key has no audible effect in Chromatic mode, so grey
    // the Key dropdown out there; enable it for Major/Minor.
    // The timer polls the scale parameter, so this also follows
    // a preset load or host automation, not just the dropdown.
    rootKeyBox.setEnabled (scale != 0);

    // Mode -> mode switch buttons. The buttons set the parameter on
    // click, but the parameter can also change from a preset load
    // or host automation, so the toggle states follow it here.
    // setToggleState with dontSendNotification avoids re-triggering
    // the onClick handler.
    const int mode = (int) *processor.apvts.getRawParameterValue ("mode");
    if (mode != lastMode)
    {
        lastMode = mode;
        modeChopButton.setToggleState (mode == 0, juce::dontSendNotification);
        modeChordButton.setToggleState (mode == 1, juce::dontSendNotification);
        modeNoteButton.setToggleState (mode == 2, juce::dontSendNotification);
    }

    // Waveform: the active sample (setSample is a no-op when the
    // sample has not changed), the mode the trim clamps against,
    // the trim region, and the playback position. All repaint
    // only on a real change.
    waveformDisplay.setSample (processor.getActiveSample(), processor.getActiveSampleRate());
    waveformDisplay.setMode ((Phraze::Mode) mode);
    waveformDisplay.setTrim (processor.getTrimStartSec(), processor.getTrimEndSec());
    waveformDisplay.setPlaybackFraction (processor.getPlaybackFraction());

    updateReadouts();

    // Status text.
    juce::String status = processor.getStatusMessage();
    if (processor.isMidiLearnArmed())
    {
        status = processor.getMidiLearnTarget().isNotEmpty()
                     ? "MIDI Learn: " + processor.getMidiLearnTarget() + juce::String::fromUTF8 (" — move a MIDI control")
                     : "MIDI Learn: click a control";
    }
    if (status != lastStatusText)
    {
        lastStatusText = status;
        statusLabel.setText (status, juce::dontSendNotification);
    }

    midiLearnButton.setToggleState (processor.isMidiLearnArmed(), juce::dontSendNotification);

    refreshPresetMenuButton();
    refreshMelodyControls();

    // The library list, only when it changed: sample files,
    // preset entries (pack + name), and which preset is current
    // (so the selected preset row follows arrow/menu loads).
    const auto files = processor.getSoundbank().listSampleFiles();
    juce::String signature = juce::String (files.size()) + "|"
                           + (selectedSampleFile == juce::File() ? juce::String()
                                                                 : selectedSampleFile.getFileName());
    for (const auto& f : files)
        signature += f.getFileName();
    signature += "|";
    for (const auto& e : processor.getPresets().getEntries())
        signature += e.pack + "/" + e.name + ";";
    signature += "|" + juce::String (processor.getPresets().getCurrentIndex());
    if (signature != lastLibrarySignature)
    {
        lastLibrarySignature = signature;
        refreshLibraryList();
    }
}

void PhrazeAudioProcessorEditor::updateReadouts()
{
    transposeValueLabel.setText (formatParamValue ("transpose"), juce::dontSendNotification);
    formantValueLabel.setText (formatParamValue ("formant"), juce::dontSendNotification);
    pitchValueLabel.setText (formatParamValue ("pitch"), juce::dontSendNotification);
    glideValueLabel.setText (formatParamValue ("glide"), juce::dontSendNotification);
    attackValueLabel.setText (formatParamValue ("attack"), juce::dontSendNotification);
    releaseValueLabel.setText (formatParamValue ("release"), juce::dontSendNotification);
    dryValueLabel.setText (formatParamValue ("dryLevel"), juce::dontSendNotification);
    voiceValueLabel.setText (formatParamValue ("voiceLevel"), juce::dontSendNotification);
    reverbValueLabel.setText (formatParamValue ("reverbLevel"), juce::dontSendNotification);
    reverbMixValueLabel.setText (formatParamValue ("reverbMix"), juce::dontSendNotification);
    reverbSizeValueLabel.setText (formatParamValue ("reverbSize"), juce::dontSendNotification);
    delayMixValueLabel.setText (formatParamValue ("delayMix"), juce::dontSendNotification);
    delayFeedbackValueLabel.setText (formatParamValue ("delayFeedback"), juce::dontSendNotification);
}

juce::String PhrazeAudioProcessorEditor::formatParamValue (const juce::String& paramId) const
{
    const float v = *processor.apvts.getRawParameterValue (paramId);

    if (paramId == "pitch" || paramId == "transpose" || paramId == "tune")
        return juce::String ((int) std::round (v)) + " st";
    if (paramId == "glide" || paramId == "attack" || paramId == "release")
        return juce::String (v, v < 10.0f ? 1 : 0) + " ms";
    if (paramId == "formant")
        return juce::String (v, 2);
    if (paramId == "dryLevel" || paramId == "voiceLevel" || paramId == "reverbLevel")
    {
        if (v <= -59.9f) return juce::String::fromUTF8 ("-∞ dB");
        return juce::String (v, 1) + " dB";
    }
    if (paramId == "reverbMix" || paramId == "reverbSize"
        || paramId == "delayMix" || paramId == "delayFeedback")
        return juce::String ((int) std::round (v)) + " %";

    return juce::String (v);
}

//======================================================================
// Presets

void PhrazeAudioProcessorEditor::refreshPresetMenuButton()
{
    const juce::String name = processor.getPresets().getCurrentName();
    if (name != lastPresetButtonText)
    {
        lastPresetButtonText = name;
        presetMenuButton.setButtonText (name);
    }
}

void PhrazeAudioProcessorEditor::showPresetMenu()
{
    juce::PopupMenu menu;
    const auto groups = processor.getPresets().getMenuGroups();
    const auto* current = processor.getPresets().getCurrentEntry();

    int itemId = 1;
    std::map<int, int> idToIndex;
    for (const auto& group : groups)
    {
        menu.addSectionHeader (group.first);
        for (const auto& name : group.second)
        {
            int index = -1;
            for (int i = 0; i < processor.getPresets().getNumPresets(); ++i)
            {
                const auto& e = processor.getPresets().getEntries()[(size_t) i];
                if (e.pack == group.first && e.name == name)
                {
                    index = i;
                    break;
                }
            }
            const bool ticked = current != nullptr && current->pack == group.first
                             && current->name == name;
            menu.addItem (itemId, name, true, ticked);
            idToIndex[itemId++] = index;
        }
    }

    if (groups.empty())
        menu.addItem (1, juce::String::fromUTF8 ("(No presets — import a vocal file)"), false);

    juce::Component::SafePointer<PhrazeAudioProcessorEditor> safeThis (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&presetMenuButton),
                        [safeThis, idToIndex] (int result)
                        {
                            if (safeThis == nullptr || result <= 0)
                                return;
                            auto it = idToIndex.find (result);
                            if (it != idToIndex.end() && it->second >= 0)
                            {
                                safeThis->processor.loadPresetAtIndex (it->second);
                                safeThis->refreshPresetMenuButton();
                            }
                        });
}

//======================================================================
// Melody mode

void PhrazeAudioProcessorEditor::refreshMelodyControls()
{
    const bool on = processor.isMelodyEnabled();
    if (on != lastMelodyOn)
    {
        lastMelodyOn = on;
        melodyToggle.setToggleState (on, juce::dontSendNotification);
        // The picker, Edit and Stop are only meaningful while
        // Melody is on.
        melodyPatternButton.setEnabled (on);
        melodyEditButton.setEnabled (on);
        melodyStopButton.setEnabled (on);
    }

    const juce::String file = processor.getMelodyPatternFile();
    if (file != lastMelodyPattern)
    {
        lastMelodyPattern = file;
        juce::String text = "No pattern";
        if (file.isNotEmpty())
        {
            text = juce::File (file).getFileNameWithoutExtension();
            // The display name from the manifest (or the User
            // scan). Only runs when the selection changed.
            for (const auto& e : processor.getMelodyLibrary().getAllEntries())
                if (e.file == file) { text = e.name; break; }
        }
        melodyPatternButton.setButtonText (text);
    }
}

void PhrazeAudioProcessorEditor::showMelodyPatternMenu()
{
    juce::PopupMenu menu;
    const auto entries = processor.getMelodyLibrary().getAllEntries();
    const juce::String current = processor.getMelodyPatternFile();

    int itemId = 1;
    std::map<int, juce::String> idToFile;
    juce::String currentCategory;
    for (const auto& e : entries)
    {
        if (e.category != currentCategory)
        {
            currentCategory = e.category;
            menu.addSectionHeader (currentCategory);
        }
        juce::String label = e.name;
        if (e.key.isNotEmpty() || e.bpm > 0.0)
        {
            juce::String meta;
            if (e.key.isNotEmpty())
                meta = e.key;
            if (e.bpm > 0.0)
            {
                if (meta.isNotEmpty())
                    meta += "  ";
                meta += juce::String (e.bpm, 0) + " BPM";
            }
            label += "  (" + meta + ")";
        }
        menu.addItem (itemId, label, true, current == e.file);
        idToFile[itemId++] = e.file;
    }

    if (entries.empty())
        menu.addItem (1, "(No melody patterns found)", false);

    menu.addSeparator();
    const int editItemId = itemId++;
    menu.addItem (editItemId, "Edit Melody...", true, false);

    // The menu fires asynchronously; the editor may be closed by
    // then, so the callback holds a SafePointer (created here,
    // while `this` is alive) instead of a raw `this`.
    juce::Component::SafePointer<PhrazeAudioProcessorEditor> safeThis (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&melodyPatternButton),
                        [safeThis, idToFile, editItemId] (int result)
                        {
                            if (safeThis == nullptr || result <= 0)
                                return;
                            if (result == editItemId)
                            {
                                safeThis->showPianoRoll();
                                return;
                            }
                            auto it = idToFile.find (result);
                            if (it != idToFile.end())
                            {
                                safeThis->processor.setMelodyPattern (it->second);
                                safeThis->refreshMelodyControls();
                            }
                        });
}

void PhrazeAudioProcessorEditor::showPianoRoll()
{
    if (pianoRollDialog != nullptr)
    {
        pianoRollDialog->toFront (true);
        return;
    }

    // Open with the selected pattern loaded for editing, or an
    // empty grid when none is selected.
    std::shared_ptr<const Melody::Pattern> pattern;
    juce::String name;
    const juce::String file = processor.getMelodyPatternFile();
    if (file.isNotEmpty())
    {
        pattern = processor.getMelodyLibrary().loadPattern (file);
        if (pattern != nullptr)
            name = pattern->name;
    }

    auto* roll = new PianoRollView (processor, pattern, name,
        [this] (const juce::String& savedFile)
        {
            // Close the dialog on the next message-thread pass, so
            // the PianoRollView is not deleted from inside its own
            // button handler. The editor may be closed by then,
            // so this holds a SafePointer.
            juce::Component::SafePointer<PhrazeAudioProcessorEditor> safeThis (this);
            juce::MessageManager::callAsync ([safeThis, savedFile]
            {
                if (safeThis == nullptr)
                    return;
                safeThis->pianoRollDialog.reset();
                if (savedFile.isNotEmpty())
                {
                    // The saved melody is now in the library
                    // (getAllEntries scans the User folder from
                    // disk, so it shows up immediately); select
                    // it and refresh the picker.
                    safeThis->processor.setMelodyPattern (savedFile);
                    safeThis->refreshMelodyControls();
                    safeThis->processor.setStatusMessage ("Saved melody: " + savedFile);
                }
            });
        });

    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned (roll);
    options.dialogTitle = "Piano Roll - Edit Melody";
    options.dialogBackgroundColour = PhrazeLookAndFeel::panelBgDark;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = false;
    options.resizable = false;

    pianoRollDialog.reset (options.create());
    pianoRollDialog->setVisible (true);
    pianoRollDialog->centreWithSize (920, 680);
}

void PhrazeAudioProcessorEditor::saveCurrentPreset()
{
    if (! processor.hasSample())
    {
        processor.setStatusMessage ("Import a sample first, then save a preset.");
        return;
    }
    auto preset = processor.getCurrentPreset();
    const auto* current = processor.getPresets().getCurrentEntry();
    if (current != nullptr)
        preset.name = current->name;
    else if (preset.name.isEmpty() || preset.name == "Default Preset")
        preset.name = juce::File (preset.sample).getFileNameWithoutExtension();

    processor.getPresets().savePreset (preset, current != nullptr);
    processor.setStatusMessage ("Saved preset: " + preset.name);
    refreshPresetMenuButton();
}

void PhrazeAudioProcessorEditor::deleteCurrentPreset()
{
    const auto* current = processor.getPresets().getCurrentEntry();
    if (current == nullptr)
    {
        processor.setStatusMessage ("No preset to delete.");
        return;
    }

    const juce::String name = current->name;
    juce::Component::SafePointer<PhrazeAudioProcessorEditor> safeThis (this);
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions()
            .withIconType (juce::MessageBoxIconType::QuestionIcon)
            .withTitle ("Delete preset?")
            .withMessage ("Delete the preset \"" + name + "\"? The preset file will be removed. The sample stays in the Vocal Library.")
            .withButton ("Delete", 1)
            .withButton ("Cancel", 0),
        [safeThis] (int result)
        {
            if (safeThis == nullptr || result != 1)
                return;

            safeThis->processor.getPresets().deleteCurrentPreset();
            if (safeThis->processor.getPresets().getNumPresets() > 0)
            {
                safeThis->processor.loadPresetAtIndex (0);
            }
            else
            {
                // No presets left: clear the sound, keep the knobs.
                auto preset = safeThis->processor.getCurrentPreset();
                preset.sample = "";
                safeThis->processor.applyPreset (preset);
            }
            safeThis->refreshPresetMenuButton();
            safeThis->refreshLibraryList();
        });
}

//======================================================================
// Vocal Library

void PhrazeAudioProcessorEditor::refreshLibraryList()
{
    const auto files = processor.getSoundbank().listSampleFiles();
    const auto groups = processor.getPresets().getMenuGroups();
    const auto* current = processor.getPresets().getCurrentEntry();
    libraryList.removeAllChildren();

    // Presets first, grouped by pack — the same grouping as
    // the header preset menu. Clicking a preset loads it.
    for (const auto& group : groups)
    {
        auto* header = new LibraryRow (LibraryRow::Kind::Section, group.first,
                                        false, nullptr, nullptr);
        libraryList.addAndMakeVisible (header);

        for (const auto& name : group.second)
        {
            int index = -1;
            for (int i = 0; i < processor.getPresets().getNumPresets(); ++i)
            {
                const auto& e = processor.getPresets().getEntries()[(size_t) i];
                if (e.pack == group.first && e.name == name)
                {
                    index = i;
                    break;
                }
            }
            if (index < 0)
                continue;

            const bool isCurrent = current != nullptr
                && current->pack == group.first && current->name == name;
            auto* row = new LibraryRow (LibraryRow::Kind::Preset, name, isCurrent,
                [this, index]
                {
                    processor.loadPresetAtIndex (index);
                    refreshPresetMenuButton();
                    refreshLibraryList();
                },
                [this, index] { removePresetAtIndex (index); });
            libraryList.addAndMakeVisible (row);
        }
    }

    // Imported samples below the presets.
    if (! files.empty())
    {
        auto* header = new LibraryRow (LibraryRow::Kind::Section, "Samples",
                                        false, nullptr, nullptr);
        libraryList.addAndMakeVisible (header);

        for (const auto& file : files)
        {
            auto* row = new LibraryRow (LibraryRow::Kind::Sample, file.getFileName(),
                                        file == selectedSampleFile,
                [this, file]
                {
                    selectedSampleFile = file;
                    processor.loadLibrarySample (file);
                    refreshLibraryList();
                },
                [this, file] { removeSampleFile (file); });
            libraryList.addAndMakeVisible (row);
        }
    }

    layoutLibraryRows();
    libraryViewport.repaint();
}

void PhrazeAudioProcessorEditor::layoutLibraryRows()
{
    int y = 0;
    for (int i = 0; i < libraryList.getNumChildComponents(); ++i)
    {
        auto* row = dynamic_cast<LibraryRow*> (libraryList.getChildComponent (i));
        const int h = row != nullptr ? row->getRowHeight() : 34;
        libraryList.getChildComponent (i)->setBounds (0, y, libraryList.getWidth(), h);
        y += h;
    }
    const int height = juce::jmax (y, libraryViewport.getHeight());
    libraryList.setSize (libraryViewport.getWidth(), height);
}

void PhrazeAudioProcessorEditor::removePresetAtIndex (int index)
{
    if (index < 0 || index >= processor.getPresets().getNumPresets())
        return;

    const auto& entry = processor.getPresets().getEntries()[(size_t) index];
    const juce::String name = entry.name;
    const bool wasCurrent = processor.getPresets().getCurrentIndex() == index;

    juce::Component::SafePointer<PhrazeAudioProcessorEditor> safeThis (this);
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions()
            .withIconType (juce::MessageBoxIconType::QuestionIcon)
            .withTitle ("Delete preset?")
            .withMessage ("Delete the preset \"" + name + "\"? The preset file will be removed. The sample stays in the Vocal Library.")
            .withButton ("Delete", 1)
            .withButton ("Cancel", 0),
        [safeThis, index, wasCurrent] (int result)
        {
            if (safeThis == nullptr || result != 1)
                return;

            if (! safeThis->processor.getPresets().deletePresetAtIndex (index))
                return;

            if (wasCurrent)
            {
                if (safeThis->processor.getPresets().getNumPresets() > 0)
                {
                    safeThis->processor.loadPresetAtIndex (0);
                }
                else
                {
                    // No presets left: clear the sound, keep the knobs.
                    auto preset = safeThis->processor.getCurrentPreset();
                    preset.sample = "";
                    safeThis->processor.applyPreset (preset);
                }
            }
            safeThis->refreshPresetMenuButton();
            safeThis->refreshLibraryList();
        });
}

void PhrazeAudioProcessorEditor::removeSampleFile (const juce::File& file)
{
    juce::Component::SafePointer<PhrazeAudioProcessorEditor> safeThis (this);
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions()
            .withIconType (juce::MessageBoxIconType::QuestionIcon)
            .withTitle ("Remove sample?")
            .withMessage ("Remove \"" + file.getFileName() + "\" from the Vocal Library? The file will be deleted from the soundbank. Presets using it will no longer find their sample.")
            .withButton ("Remove", 1)
            .withButton ("Cancel", 0),
        [safeThis, file] (int result)
        {
            if (safeThis == nullptr || result != 1)
                return;

            if (safeThis->selectedSampleFile == file)
                safeThis->selectedSampleFile = juce::File();

            if (safeThis->processor.getCurrentPreset().sample.endsWith (file.getFileName()))
            {
                auto preset = safeThis->processor.getCurrentPreset();
                preset.sample = "";
                safeThis->processor.applyPreset (preset);
            }

            file.deleteFile();
            safeThis->processor.getPresets().rescan();
            safeThis->refreshLibraryList();
        });
}

//======================================================================
// Import

void PhrazeAudioProcessorEditor::startImport (const juce::File& file)
{
    if (! SampleImporter::isSupportedAudioFile (file))
    {
        processor.setStatusMessage ("Unsupported file type. Import WAV, AIFF or FLAC.");
        return;
    }

    const auto result = processor.beginImport (file);
    if (! result.ok)
    {
        processor.setStatusMessage (result.error);
        return;
    }

    if (result.needsTrim)
        showTrimView (result, file);
    else
        processor.finishImport (0.0, result.lengthSec, Phraze::Mode::Chop);

    refreshLibraryList();
    refreshPresetMenuButton();
}

void PhrazeAudioProcessorEditor::showTrimView (const SampleImporter::LoadResult& result,
                                               const juce::File& file)
{
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned (new TrimView (
        processor, result, file,
        [this] (bool accepted, double startSec, double endSec, Phraze::Mode mode)
        {
            // Close the dialog on the next message-thread pass, so
            // the TrimView is not deleted from inside its own
            // button handler. The editor may be closed by then,
            // so this holds a SafePointer.
            juce::Component::SafePointer<PhrazeAudioProcessorEditor> safeThis (this);
            juce::MessageManager::callAsync ([safeThis, accepted, startSec, endSec, mode]
            {
                if (safeThis == nullptr)
                    return;
                safeThis->trimDialog.reset();
                if (accepted)
                    safeThis->processor.finishImport (startSec, endSec, mode);
                safeThis->refreshLibraryList();
                safeThis->refreshPresetMenuButton();
            });
        }));
    options.dialogTitle = "Trim Sample";
    options.dialogBackgroundColour = juce::Colour (0xff14121f);
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = false;
    options.resizable = false;

    trimDialog.reset (options.create());
    trimDialog->setVisible (true);
    trimDialog->centreWithSize (760, 480);
}

//======================================================================
// Settings / soundbank

void PhrazeAudioProcessorEditor::showSettingsMenu()
{
    juce::PopupMenu menu;
    menu.addItem (1, "Change Soundbank Location...");
    menu.addItem (2, "Locate Soundbank Folder...");
    menu.addItem (3, "Import Expansion Pack...");
    menu.addItem (4, "Rescan Soundbank");
    menu.addItem (5, "Clear MIDI Learn Bindings");
    menu.addSeparator();
    menu.addItem (6, "About PHRAZE");

    // The menu fires asynchronously; the editor may be closed by
    // then, so the callback holds a SafePointer (created here,
    // while `this` is alive) instead of a raw `this`.
    juce::Component::SafePointer<PhrazeAudioProcessorEditor> safeThis (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&settingsButton),
                        [safeThis] (int result)
                        {
                            if (safeThis == nullptr)
                                return;
                            switch (result)
                            {
                                case 1:
                                case 2: safeThis->locateSoundbank(); break;
                                case 3: safeThis->importExpansionPack(); break;
                                case 4:
                                    safeThis->processor.getPresets().rescan();
                                    safeThis->refreshLibraryList();
                                    safeThis->refreshPresetMenuButton();
                                    safeThis->processor.setStatusMessage ("Soundbank rescanned.");
                                    break;
                                case 5:
                                    safeThis->processor.clearMidiLearnBindings();
                                    safeThis->processor.setStatusMessage ("MIDI Learn bindings cleared.");
                                    break;
                                case 6:
                                    juce::AlertWindow::showMessageBoxAsync (
                                        juce::MessageBoxIconType::NoIcon, "PHRAZE",
                                        juce::String::fromUTF8 ("PHRAZE — Vocal Instrument, v1.0.0.\n\n"
                                        "Import your own vocal audio and play it as a melody in any key.\n"
                                        "The plugin ships empty: it contains no audio. You supply the vocals."));
                                    break;
                                default: break;
                            }
                        });
}

void PhrazeAudioProcessorEditor::locateSoundbank()
{
    fileChooser = std::make_unique<juce::FileChooser> (
        "Locate Soundbank Folder", processor.getSoundbank().getSoundbankPath());
    juce::Component::SafePointer<PhrazeAudioProcessorEditor> safeThis (this);
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectDirectories,
                              [safeThis] (const juce::FileChooser& chooser)
                              {
                                  if (safeThis == nullptr)
                                      return;
                                  const auto dir = chooser.getResult();
                                  if (! dir.isDirectory())
                                      return;
                                  safeThis->processor.getSoundbank().setSoundbankPath (dir);
                                  // A located soundbank clears a
                                  // previous "dismissed" prompt, so
                                  // a future missing folder prompts
                                  // again.
                                  if (safeThis->processor.getProperties() != nullptr)
                                      safeThis->processor.getProperties()->removeValue ("soundbankPromptDismissed");
                                  safeThis->processor.getPresets().rescan();
                                  safeThis->refreshLibraryList();
                                  safeThis->refreshPresetMenuButton();
                                  safeThis->processor.setStatusMessage ("Soundbank: " + dir.getFullPathName());
                              });
}

void PhrazeAudioProcessorEditor::importExpansionPack()
{
    fileChooser = std::make_unique<juce::FileChooser> ("Choose an expansion pack folder", juce::File());
    juce::Component::SafePointer<PhrazeAudioProcessorEditor> safeThis (this);
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectDirectories,
                              [safeThis] (const juce::FileChooser& chooser)
                              {
                                  if (safeThis == nullptr)
                                      return;
                                  const auto packDir = chooser.getResult();
                                  if (! packDir.isDirectory())
                                      return;
                                  auto dest = safeThis->processor.getSoundbank().getExpansionsFolder()
                                                  .getChildFile (packDir.getFileName());
                                  if (dest.isDirectory())
                                  {
                                      safeThis->processor.setStatusMessage ("That expansion pack is already installed.");
                                      return;
                                  }
                                  if (packDir.copyDirectoryTo (dest))
                                  {
                                      safeThis->processor.getPresets().rescan();
                                      safeThis->refreshPresetMenuButton();
                                      safeThis->processor.setStatusMessage ("Installed expansion pack: " + packDir.getFileName());
                                  }
                                  else
                                  {
                                      safeThis->processor.setStatusMessage ("Could not install the expansion pack.");
                                  }
                              });
}

void PhrazeAudioProcessorEditor::checkSoundbankState()
{
    auto& bank = processor.getSoundbank();

    if (! bank.soundbankExists())
    {
        // A previous "Continue Empty" dismissal is remembered,
        // so this does not re-appear on every editor open when
        // the user dismissed it with Esc.
        if (processor.getProperties() != nullptr
            && processor.getProperties()->getValue ("soundbankPromptDismissed") == "1")
            return;

        juce::Component::SafePointer<PhrazeAudioProcessorEditor> safeThis (this);
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions()
                .withIconType (juce::MessageBoxIconType::WarningIcon)
                .withTitle ("Soundbank folder missing")
                .withMessage (juce::String::fromUTF8 ("Your soundbank folder is not available (the drive may be unplugged). PHRAZE opened empty — import a vocal file, or locate the folder."))
                .withButton ("Locate Soundbank Folder...", 1)
                .withButton ("Use Default Folder", 2)
                .withButton ("Continue Empty", 0),
            [safeThis] (int result)
            {
                if (safeThis == nullptr)
                    return;
                if (result == 1)
                    safeThis->locateSoundbank();
                else if (result == 2)
                    safeThis->processor.getSoundbank().setSoundbankPath (safeThis->processor.getSoundbank().getSoundbankPath());
                else
                {
                    // Dismissed (Continue Empty / Esc): remember
                    // it so this prompt does not re-appear on
                    // every editor open. Locating a soundbank
                    // later clears it.
                    if (safeThis->processor.getProperties() != nullptr)
                    {
                        safeThis->processor.getProperties()->setValue ("soundbankPromptDismissed", "1");
                        safeThis->processor.getProperties()->saveIfNeeded();
                    }
                }
            });
        return;
    }

    if (processor.getProperties() != nullptr
        && processor.getProperties()->getValue ("soundbankPath").isEmpty())
    {
        juce::Component::SafePointer<PhrazeAudioProcessorEditor> safeThis (this);
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions()
                .withIconType (juce::MessageBoxIconType::QuestionIcon)
                .withTitle ("Where should PHRAZE keep its soundbank?")
                .withMessage ("Presets and vocal samples live in a soundbank folder. You can keep it on an external drive to save space on your system drive.")
                .withButton ("Use Default Folder", 1)
                .withButton ("Choose Folder...", 2),
            [safeThis] (int result)
            {
                if (safeThis == nullptr)
                    return;
                if (result == 2)
                {
                    safeThis->locateSoundbank();
                }
                else
                {
                    // Store the default explicitly so this is asked once.
                    safeThis->processor.getSoundbank().setSoundbankPath (safeThis->processor.getSoundbank().getSoundbankPath());
                }
            });
    }
}

//======================================================================
// MIDI Learn

void PhrazeAudioProcessorEditor::mouseDown (const juce::MouseEvent& e)
{
    if (! processor.isMidiLearnArmed())
        return;

    auto it = learnableControls.find (e.eventComponent);
    if (it != learnableControls.end())
        processor.setMidiLearnTarget (it->second);
}

//======================================================================
// Inner components

PhrazeAudioProcessorEditor::IconButton::IconButton (Icon i) : icon (i)
{
    setClickingTogglesState (false);
}

void PhrazeAudioProcessorEditor::IconButton::paintButton (juce::Graphics& g,
                                                          bool shouldDrawButtonAsHighlighted,
                                                          bool shouldDrawButtonAsDown)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour (shouldDrawButtonAsDown ? PhrazeLookAndFeel::selectedRow
                                        : (shouldDrawButtonAsHighlighted
                                               ? juce::Colour (0xff1e1a30)
                                               : PhrazeLookAndFeel::panelBg));
    g.fillRoundedRectangle (bounds, 5.0f);
    g.setColour (shouldDrawButtonAsHighlighted || shouldDrawButtonAsDown
                     ? PhrazeLookAndFeel::accentPurple
                     : PhrazeLookAndFeel::panelBorder);
    g.drawRoundedRectangle (bounds.reduced (0.5f), 5.0f, 1.0f);

    const float cx = bounds.getCentreX();
    const float cy = bounds.getCentreY();
    g.setColour (PhrazeLookAndFeel::textLight);

    if (icon == Icon::Prev || icon == Icon::Next)
    {
        // Filled triangle (the preset arrows in the mockup).
        juce::Path triangle;
        if (icon == Icon::Prev)
        {
            triangle.addTriangle (cx - 6.0f, cy, cx + 5.0f, cy - 6.0f, cx + 5.0f, cy + 6.0f);
        }
        else
        {
            triangle.addTriangle (cx + 6.0f, cy, cx - 5.0f, cy - 6.0f, cx - 5.0f, cy + 6.0f);
        }
        g.fillPath (triangle);
        return;
    }

    if (icon == Icon::Save)
    {
        // Floppy disk.
        juce::Path disk;
        disk.addRoundedRectangle (cx - 8.0f, cy - 8.0f, 16.0f, 16.0f, 2.0f);
        g.strokePath (disk, juce::PathStrokeType (1.6f));
        g.fillRect (cx - 4.0f, cy - 8.0f, 8.0f, 6.0f);
        g.drawLine (cx - 4.0f, cy + 2.0f, cx + 4.0f, cy + 2.0f, 1.2f);
        g.drawLine (cx - 4.0f, cy + 5.0f, cx + 4.0f, cy + 5.0f, 1.2f);
    }
    else if (icon == Icon::Delete)
    {
        // Trash can.
        g.drawLine (cx - 7.0f, cy - 7.0f, cx + 7.0f, cy - 7.0f, 1.6f);
        g.drawLine (cx - 2.0f, cy - 7.0f, cx - 2.0f, cy - 9.0f, 1.6f);
        g.drawLine (cx + 2.0f, cy - 7.0f, cx + 2.0f, cy - 9.0f, 1.6f);
        juce::Path can;
        can.startNewSubPath (cx - 6.0f, cy - 4.0f);
        can.lineTo (cx - 4.5f, cy + 8.0f);
        can.lineTo (cx + 4.5f, cy + 8.0f);
        can.lineTo (cx + 6.0f, cy - 4.0f);
        can.closeSubPath();
        g.strokePath (can, juce::PathStrokeType (1.6f));
        g.drawLine (cx - 2.0f, cy - 1.0f, cx - 1.5f, cy + 5.0f, 1.2f);
        g.drawLine (cx + 2.0f, cy - 1.0f, cx + 1.5f, cy + 5.0f, 1.2f);
    }
    else
    {
        // Gear.
        for (int i = 0; i < 8; ++i)
        {
            const float angle = (float) i * juce::MathConstants<float>::pi / 4.0f;
            const float dx = std::sin (angle), dy = -std::cos (angle);
            g.drawLine (cx + dx * 6.5f, cy + dy * 6.5f, cx + dx * 9.5f, cy + dy * 9.5f, 2.0f);
        }
        g.drawEllipse (cx - 5.5f, cy - 5.5f, 11.0f, 11.0f, 1.8f);
        g.fillEllipse (cx - 1.8f, cy - 1.8f, 3.6f, 3.6f);
    }
}

PhrazeAudioProcessorEditor::LibraryRow::LibraryRow (Kind k, const juce::String& labelText,
                                                    bool isSelected,
                                                    std::function<void()> onSel,
                                                    std::function<void()> onRem)
    : kind (k), label (labelText), selected (isSelected),
      onSelect (std::move (onSel)), onRemove (std::move (onRem))
{
    removeButton.setColour (juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
    removeButton.onClick = [this] { if (onRemove) onRemove(); };
    addAndMakeVisible (removeButton);
    removeButton.setVisible (selected && kind != Kind::Section);
}

void PhrazeAudioProcessorEditor::LibraryRow::resized()
{
    removeButton.setBounds (getWidth() - 30, 5, 24, 24);
}

void PhrazeAudioProcessorEditor::LibraryRow::mouseDown (const juce::MouseEvent&)
{
    if (kind == Kind::Section)
        return;
    if (onSelect) onSelect();
}

void PhrazeAudioProcessorEditor::LibraryRow::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();

    if (kind == Kind::Section)
    {
        // Pack / section header: muted label with a thin divider
        // underneath. Not clickable.
        g.setColour (PhrazeLookAndFeel::textMuted);
        g.setFont (PhrazeLookAndFeel::bodyFont (12));
        g.drawText (label, bounds.getX() + 10.0f, 0.0f,
                    bounds.getWidth() - 20.0f, bounds.getHeight(),
                    juce::Justification::centredLeft, true);
        g.setColour (PhrazeLookAndFeel::panelBorder);
        g.drawLine (bounds.getX() + 10.0f, bounds.getHeight() - 1.0f,
                    bounds.getRight() - 10.0f, bounds.getHeight() - 1.0f, 1.0f);
        return;
    }

    if (selected)
    {
        g.setColour (PhrazeLookAndFeel::selectedRow);
        g.fillRoundedRectangle (bounds.reduced (1.0f), 5.0f);
        g.setColour (PhrazeLookAndFeel::accentBright.withAlpha (0.5f));
        g.drawRoundedRectangle (bounds.reduced (1.0f), 5.0f, 1.0f);
    }

    // Music note icon.
    g.setColour (selected ? juce::Colours::white : PhrazeLookAndFeel::textMuted);
    const float nx = bounds.getX() + 10.0f;
    const float ny = bounds.getCentreY();
    g.fillEllipse (nx, ny + 1.0f, 7.0f, 5.0f);
    g.drawLine (nx + 6.5f, ny + 2.0f, nx + 6.5f, ny - 9.0f, 1.6f);
    g.drawLine (nx + 6.5f, ny - 9.0f, nx + 12.0f, ny - 6.0f, 1.6f);

    g.setColour (selected ? juce::Colours::white : PhrazeLookAndFeel::textLight);
    g.setFont (PhrazeLookAndFeel::bodyFont (13));
    g.drawText (label, bounds.getX() + 26.0f, 0.0f,
                bounds.getWidth() - 56.0f, bounds.getHeight(),
                juce::Justification::centredLeft, true);
}
