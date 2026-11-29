#pragma once

#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "PhrazeLookAndFeel.h"
#include "PhrazeKeyboard.h"
#include "WaveformDisplay.h"
#include "TrimView.h"

// PHRAZE — Vocal Instrument. The editor.
//
// The faceplate is the mockup (UI-SPEC.md), design size 1536x1024
// (3:2). All panels, knobs, sliders, the keyboard, labels and
// colours are custom-drawn to match it, with only the documented
// changes: Attack/Release replace Expression/Randomize in Voice
// Controls; one indicator notch per knob; Mix slider handles sit
// on their tracks.
//
// Layout is proportional: every bound is a fraction of the design
// size, so the window can be resized (fixed 3:2 aspect) and the
// faceplate scales uniformly.
class PhrazeAudioProcessorEditor : public juce::AudioProcessorEditor,
                                   public juce::Timer
{
public:
    explicit PhrazeAudioProcessorEditor (PhrazeAudioProcessor&);
    ~PhrazeAudioProcessorEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void timerCallback() override;

    void mouseDown (const juce::MouseEvent& e) override;

private:
    // A bound in the 1536x1024 design grid, scaled to the window.
    juce::Rectangle<int> design (int x, int y, int w, int h) const;

    // The UI scale (window size / design size). Fonts are set in
    // design pixels and scaled by this, so text stays proportional
    // to the panels. Without it, shrinking the window scaled the
    // boxes down but left the fonts at full size, cramming the
    // text into shrunken boxes. The aspect ratio is fixed at 3:2,
    // so the x and y scales are equal. Fonts are clamped to a 9 px
    // minimum so they never get unreadably tiny.
    float uiScale() const;
    juce::Font scaledFont (int designSize) const;
    juce::Font scaledDisplayFont (int designSize) const;
    juce::Font scaledHeaderFont (int designSize) const;
    juce::Font scaledTitleFont (int designSize) const;
    // Re-applies all label fonts at the current window scale.
    // Called from resized(), which runs on construction and on
    // every window resize.
    void updateFonts();

    void startImport (const juce::File& file);
    void showTrimView (const SampleImporter::LoadResult& result, const juce::File& file);
    void refreshLibraryList();
    void layoutLibraryRows();
    void removeSampleFile (const juce::File& file);
    void removePresetAtIndex (int index);
    void showPresetMenu();
    void showSettingsMenu();
    void checkSoundbankState();
    void locateSoundbank();
    void importExpansionPack();
    void saveCurrentPreset();
    void deleteCurrentPreset();
    void updateReadouts();
    void setReadoutIfChanged (juce::Label& label, const juce::String& paramId, juce::String& cached);
    juce::String formatParamValue (const juce::String& paramId) const;

    // A square button that draws a vector icon (floppy, trash, gear,
    // list, prev/next triangles). The icons are drawn, not text, so
    // they look the same on every platform regardless of font coverage.
    struct IconButton : public juce::TextButton
    {
        enum class Icon { Save, Delete, Settings, Prev, Next, Presets };
        explicit IconButton (Icon icon);
        void paintButton (juce::Graphics& g, bool shouldDrawButtonAsHighlighted,
                          bool shouldDrawButtonAsDown) override;
        Icon icon;
    };

    // One row of the Vocal Library list: a preset, an imported
    // sample, or a section header (a pack name, or "Samples").
    // Preset and sample rows are clickable and show an x
    // (remove) button when selected; section rows are labels
    // only and do nothing when clicked.
    struct LibraryRow : public juce::Component
    {
        enum class Kind { Preset, Sample, Section };

        LibraryRow (Kind kind, const juce::String& label, bool selected,
                    std::function<void()> onSelect, std::function<void()> onRemove);
        void paint (juce::Graphics& g) override;
        void mouseDown (const juce::MouseEvent& e) override;
        void resized() override;
        int getRowHeight() const { return kind == Kind::Section ? 26 : 34; }

        Kind kind;
        juce::String label;
        bool selected = false;
        std::function<void()> onSelect, onRemove;
        juce::TextButton removeButton { "x" };
    };

    PhrazeAudioProcessor& processor;
    PhrazeLookAndFeel lookAndFeel;

    // Header. The Default Presets button opens the preset menu
    // (grouped by pack); presets are also picked from the Vocal
    // Library list. The old header preset selector (arrows + a
    // wide button showing the current preset name) was removed.
    IconButton presetsButton { IconButton::Icon::Presets };
    IconButton saveButton { IconButton::Icon::Save };
    IconButton deleteButton { IconButton::Icon::Delete };
    IconButton settingsButton { IconButton::Icon::Settings };

    // Vocal Library: presets (grouped by pack) and imported
    // samples in one list; import is via the Browse button
    // only (no drag-and-drop).
    juce::TextButton browseButton { "Browse..." };
    juce::Viewport libraryViewport;
    juce::Component libraryList;
    juce::File selectedSampleFile;

    // Waveform panel: the loaded sample's waveform, with the Root
    // Key and Scale Lock controls in a slim strip above it. The
    // Keyswitch & Scale zone map was replaced by the waveform
    // (user decision, 2026-11-28); the dropdowns are kept because
    // they are functional controls.
    juce::Label rootKeyLabel { {}, "Key" };
    juce::ComboBox rootKeyBox;
    juce::Label scaleLabel { {}, "Scale Lock" };
    juce::ComboBox scaleBox;
    // Slices toggle: auto-slicing is on by default after import;
    // turning it off plays the whole trim as a single sample
    // again (the slices stay in the preset, so it can be turned
    // back on). Turning it on for a preset that has no slices
    // detects them on the current trim first.
    juce::TextButton slicesButton { "Slices" };
    WaveformDisplay waveformDisplay;

    // Transpose / Formant.
    juce::Label transposeValueLabel { {}, "0 st" };
    juce::TextButton transposeUpButton { "^" };
    juce::TextButton transposeDownButton { "v" };
    juce::Slider formantKnob;
    juce::Label formantValueLabel { {}, "0.00" };

    // Voice Controls.
    juce::Slider pitchKnob, glideKnob, attackKnob, releaseKnob;
    juce::Label pitchValueLabel { {}, "0 st" };
    juce::Label glideValueLabel { {}, "0 ms" };
    juce::Label attackValueLabel { {}, "2 ms" };
    juce::Label releaseValueLabel { {}, "120 ms" };
    // Mode switch (Chop / Chord / Note): a segmented control, always
    // visible. The mode used to be a preset property set only at
    // import; now it is switchable on the faceplate. The active
    // button is highlighted; the mode is stored in the "mode"
    // parameter (and saved with the preset).
    juce::Label modeLabel { {}, "MODE" };
    juce::TextButton modeChopButton { "Chop" };
    juce::TextButton modeChordButton { "Chord" };
    juce::TextButton modeNoteButton { "Note" };

    // Mix.
    juce::Slider drySlider, voiceSlider, reverbSlider;
    juce::Label dryValueLabel { {}, "0.0 dB" };
    juce::Label voiceValueLabel { {}, "0.0 dB" };
    juce::Label reverbValueLabel { {}, "0.0 dB" };

    // Effects.
    juce::ToggleButton effectsPowerButton;
    // Independent bypass for Reverb and Delay, so Reverb can stay
    // on while Delay is off (the master power used to be the only
    // way to turn Delay off, which also killed Reverb). Each is a
    // small power toggle next to its section label, in the same
    // style as the master power button.
    juce::ToggleButton reverbPowerButton;
    juce::ToggleButton delayPowerButton;
    juce::ComboBox reverbTypeBox;
    juce::Slider reverbMixKnob, reverbSizeKnob;
    juce::Label reverbMixValueLabel { {}, "50 %" };
    juce::Label reverbSizeValueLabel { {}, "60 %" };
    juce::ComboBox delayTimeBox;
    juce::Slider delayMixKnob, delayFeedbackKnob;
    juce::Label delayMixValueLabel { {}, "25 %" };
    juce::Label delayFeedbackValueLabel { {}, "35 %" };

    // Keyboard + status bar.
    PhrazeKeyboard keyboard;
    juce::Label statusLabel { {}, "Ready" };
    juce::TextButton midiLearnButton { "MIDI Learn" };
    juce::Label voicesLabel { {}, "Voices: 32" };

    // APVTS attachments.
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> pitchAttachment, glideAttachment,
        attackAttachment, releaseAttachment, formantAttachment, dryAttachment, voiceAttachment,
        reverbAttachment, reverbMixAttachment, reverbSizeAttachment, delayMixAttachment,
        delayFeedbackAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> rootKeyAttachment,
        scaleAttachment, reverbTypeAttachment, delayTimeAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> effectsPowerAttachment,
        reverbPowerAttachment, delayPowerAttachment;

    // MIDI Learn: the controls that can be learned, and their param IDs.
    std::map<juce::Component*, juce::String> learnableControls;

    std::unique_ptr<juce::DialogWindow> trimDialog;
    std::unique_ptr<juce::FileChooser> fileChooser;

    // Timer-polled state (to avoid redundant repaints).
    juce::String lastStatusText;
    juce::String lastLibrarySignature;
    int lastKey = -1;
    int lastScale = -1;
    int lastRootNote = -1;
    int lastMode = -1;
    int lastSlicesEnabled = -1;
    bool lastHasSample = false;
    // Active notes as a 128-bit mask (audit B12): comparing
    // masks is allocation-free, unlike the old std::set.
    std::array<std::uint64_t, 2> lastActiveNotes {};
    // Cached readout texts (audit B12): a label is only
    // re-set when its text actually changed. Order matches
    // updateReadouts: transpose, formant, pitch, glide,
    // attack, release, dry, voice, reverb, reverbMix,
    // reverbSize, delayMix, delayFeedback.
    std::array<juce::String, 13> lastReadoutTexts;
    // Library refresh throttle (audit B11): the sample-file
    // scan is disk I/O, so it runs at most once a second, and
    // the preset-entries signature is rebuilt only when the
    // preset list version changes.
    int lastLibraryPresetVersion = -1;
    juce::Time lastSampleScanTime;
    juce::String lastLibrarySignatureBase;
};
