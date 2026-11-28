#pragma once

#include <JuceHeader.h>
#include "Preset.h"
#include "ScaleLock.h"
#include "PhrazeVoice.h"
#include "SoundbankManager.h"
#include "PresetManager.h"
#include "SampleImporter.h"

// PHRAZE — Vocal Instrument. Audio processor.
//
// Engine (SPEC.md §5): one imported sample, played back at
// different rates (plain varispeed resampling), 16 voices, with
// a keyswitch zone (C0-B0, MIDI 12-23) that sets the Key and a
// vocal zone (C1 and up, MIDI 24-95) that plays the sample.
//
// Signal path:
//   voice synth (formant filter, per-mode ADSR) -> Voice level
//   dry synth   (raw sample, same ADSR)         -> Dry level
//   voice bus -> Reverb (send) -> Reverb level
//   voice bus -> Delay  (send) -> Delay mix
//   sum -> master lowpass (filterCutoff) -> gain -> pan -> out
//
// The Mix Dry default is -inf (SPEC.md §7.2): the main vocal
// path is "Voice"; "Dry" blends in the raw, unfiltered sample
// and "Reverb" is the reverb return level. That reading of the
// three sliders is documented here because the spec does not
// spell out their signal flow.
class PhrazeAudioProcessor : public juce::AudioProcessor,
                             public juce::AudioProcessorValueTreeState::Listener
{
public:
    PhrazeAudioProcessor();
    ~PhrazeAudioProcessor() override;

    //======================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;
    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;
    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int index, const juce::String& newName) override;

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // APVTS listener: keeps VoiceSettings and the current Key in
    // sync with the parameters (automation, GUI, host).
    void parameterChanged (const juce::String& parameterID, float newValue) override;

    //======================================================================
    // Parameters (SPEC.md §7.2).
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    juce::AudioProcessorValueTreeState apvts;

    static const std::vector<std::pair<juce::String, double>>& getDelayTimes();

    //======================================================================
    // Presets, soundbank, import.
    SoundbankManager& getSoundbank() { return soundbank; }
    PresetManager& getPresets() { return presets; }

    // Apply a preset: sets every parameter and loads its sample.
    void applyPreset (const Phraze::Preset& preset);
    void loadPresetAtIndex (int index);
    Phraze::Preset getCurrentPreset() const;

    // Load a library file as the active sample (clicking a file in
    // the Vocal Library). The file is already a trimmed chop in
    // samples/; it becomes the active sample for the current
    // preset, with its root note from the filename when present.
    void loadLibrarySample (const juce::File& file);

    // Import flow (driven by the editor):
    //  beginImport loads the file and reports whether a trim step
    //  is needed; finishImport writes the trimmed sample into the
    //  soundbank, creates the preset and loads it.
    SampleImporter::LoadResult beginImport (const juce::File& file);
    bool finishImport (double trimStartSec, double trimEndSec, Phraze::Mode mode);

    bool hasSample() const { return activeSample != nullptr; }
    int getCurrentKey() const { return currentKey.load(); }
    // True (once) after a keyswitch changed the Key; the editor
    // consumes it to sync the "key" parameter. Returns false if
    // the Key was changed by the dropdown instead.
    bool consumeKeyswitchFlag() { return keyChangedByKeyswitch.exchange (false); }
    ScaleLock::Scale getCurrentScale() const;

    // The active sample buffer (for the editor's waveform displays).
    std::shared_ptr<const juce::AudioBuffer<float>> getActiveSample() const { return activeSample; }
    double getActiveSampleRate() const { return activeSampleRate; }

    // Playback position for the waveform display: the fraction of
    // the trimmed sample the currently playing voice has reached
    // (0.0-1.0), or -1 if no voice is playing.
    double getPlaybackFraction() const;

    // Status text for the status bar.
    juce::String getStatusMessage() const;
    void setStatusMessage (const juce::String& message);

    // Active notes (vocal zone + chord tones), as a lock-free
    // snapshot for the editor's keyboard highlighting.
    std::set<int> getActiveNotesSnapshot() const;

    // Trim-view play preview (through the plugin's own output).
    void startPreview (const juce::AudioBuffer<float>& buffer, double sampleRate,
                       double startSec, double endSec, int rootNote);
    void stopPreview();

    // Inject MIDI from the GUI keyboard (the editor's piano keys).
    // The messages are merged into the next processBlock.
    void injectMidi (const juce::MidiMessage& message);

    // MIDI Learn.
    void setMidiLearnArmed (bool armed);
    bool isMidiLearnArmed() const { return midiLearnArmed.load(); }
    void setMidiLearnTarget (const juce::String& parameterID);
    juce::String getMidiLearnTarget() const;
    void clearMidiLearnBindings();

    // Properties file (per-machine settings: soundbank path, MIDI
    // learn bindings, last preset).
    juce::PropertiesFile* getProperties() { return properties.get(); }

private:
    static std::unique_ptr<juce::PropertiesFile> createPropertiesFile();
    //======================================================================
    void setKeyFromKeyswitch (int key);
    std::vector<int> chordTonesFor (int midiNote) const;
    void handleMidi (const juce::MidiBuffer& midi, juce::MidiBuffer& synthMidi);
    void handleController (const juce::MidiMessage& message);
    void setActiveSound (std::shared_ptr<const juce::AudioBuffer<float>> buffer,
                         double sampleRate, int rootNote,
                         double trimStartSec, double trimEndSec);
    void updateReverbParameters();
    double getDelaySeconds() const;
    void setParameterValue (const juce::String& id, float value);
    void setChoiceParameter (const juce::String& id, int index);

    //======================================================================
    VoiceSettings voiceSettings;
    juce::Synthesiser voiceSynth; // formant path -> Voice level
    juce::Synthesiser drySynth;   // raw sample path -> Dry level

    std::shared_ptr<const juce::AudioBuffer<float>> activeSample;
    double activeSampleRate = 44100.0;

    // Effects.
    juce::dsp::Reverb reverb;
    juce::AudioBuffer<float> delayBuffer;
    int delayWritePos = 0;
    juce::dsp::IIR::Filter<float> masterLowpass; // one filter, per-channel state inside
    float lastCutoffHz = -1.0f;

    // Reused render buffers (allocated once, resized as needed).
    juce::AudioBuffer<float> voiceBuffer, dryBuffer, reverbBuffer, previewBuffer;

    // Smoothed mix levels (ramped per block, no zipper noise).
    float currentDryGain = 0.0f;
    float currentVoiceGain = 1.0f;
    float currentReverbGain = 0.0f;
    float currentMasterGain = 1.0f;
    float currentPanLeft = 1.0f;
    float currentPanRight = 1.0f;

    std::atomic<int> currentKey { 0 }; // 0-11, C=0
    // Set by a keyswitch note; the editor's timer consumes it to
    // push the Key to the "key" parameter (so the dropdown follows).
    // Without this flag the timer overwrote the parameter every
    // tick, clobbering a dropdown change before parameterChanged
    // could run — so changing Root Key did nothing until another
    // UI interaction forced a refresh.
    std::atomic<bool> keyChangedByKeyswitch { false };
    std::atomic<double> bpm { 120.0 };

    // MIDI from the GUI keyboard, merged into the next block.
    juce::MidiBuffer guiMidiBuffer;
    juce::CriticalSection guiMidiLock;

    // Chord tracking: root note -> the chord tones it triggered.
    std::map<int, std::vector<int>> activeChords;

    // Active notes as two 64-bit bitmasks (lock-free, audio thread).
    std::atomic<uint64_t> activeNotesLow { 0 };
    std::atomic<uint64_t> activeNotesHigh { 0 };

    // MIDI Learn.
    std::atomic<bool> midiLearnArmed { false };
    juce::String midiLearnTarget;
    juce::CriticalSection ccMapLock;
    std::map<int, juce::String> ccMap; // CC number -> parameter ID

    // Preview (Trim view).
    struct PreviewPlayer
    {
        PreviewPlayer();
        void start (const juce::AudioBuffer<float>& buffer, double sampleRate,
                    double startSec, double endSec, int rootNote);
        void stop();
        void setSampleRate (double newRate);
        void render (juce::AudioBuffer<float>& output, int numSamples);

        VoiceSettings settings;
        PhrazeVoice voice;
        std::unique_ptr<PhrazeSound> sound;
        bool active = false;
    };
    PreviewPlayer preview;

    // Pending import (between beginImport and finishImport).
    SampleImporter::LoadResult pendingImport;
    juce::File pendingImportFile;

    // The preset currently loaded (sample, root, trim, mode). The
    // live knob values come from the APVTS, not from here.
    Phraze::Preset currentPreset;

    std::unique_ptr<juce::PropertiesFile> properties;
    SoundbankManager soundbank;
    PresetManager presets;

    juce::String statusMessage = "Ready";
    juce::CriticalSection statusLock;

    double currentSampleRate = 44100.0;
    int currentBlockSize = 512;
};
