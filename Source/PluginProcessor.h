#pragma once

#include <JuceHeader.h>
#include "Preset.h"
#include "ScaleLock.h"
#include "PhrazeVoice.h"
#include "SoundbankManager.h"
#include "PresetManager.h"
#include "SampleImporter.h"
#include "MelodyPattern.h"
#include "MelodyLibrary.h"

// PHRAZE — Vocal Instrument. Audio processor.
//
// Engine (SPEC.md §5): one imported sample, played back at
// different pitches (duration-preserving pitch shift via
// Signalsmith Stretch — the pitch changes, the duration does
// not), 32 voices, with a vocal zone (MIDI 12-95) that plays
// the sample, scale-locked. The Key is set via the dropdown
// only; there is no keyswitch zone.
//
// Signal path:
//   voice synth (formant filter, per-mode ADSR) -> Voice level
//   dry synth   (raw sample, same ADSR)         -> Dry level
//   voice bus -> Reverb (send) -> Reverb level
//   voice bus -> Delay  (send) -> Delay mix
//   sum -> master lowpass (filterCutoff) -> gain -> pan -> out
//
// The Mix Dry default is 0.0 dB (changed 2026-11-28): the main
// vocal path is "Voice"; "Dry" blends in the raw, unfiltered
// sample and "Reverb" is the reverb return level. That reading
// of the three sliders is documented here because the spec does
// not spell out their signal flow.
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

    // Called ONLY by the editor's Mode buttons (not by the mode
    // parameter listener): sets the mode and applies that mode's
    // best Attack/Release defaults + Glide 0. The mode parameter
    // itself deliberately does NOT reset attack/release/glide —
    // otherwise a preset load, a project reload, or host
    // automation of mode would clobber the preset's and the
    // user's own values.
    void applyModeDefaults (int modeIndex);

    // Load a library file as the active sample (clicking a file in
    // the Vocal Library). The file becomes the active sample for
    // the current preset, with its root note from the filename
    // when present. The whole file plays (trim 0 to end); the
    // waveform's handles can narrow it down afterwards.
    void loadLibrarySample (const juce::File& file);

    // Import flow (driven by the editor):
    //  beginImport loads the file and reports whether a trim step
    //  is needed; finishImport writes the FULL sample into the
    //  soundbank, creates the preset (with the trim region) and
    //  loads it. The trim is a region on the stored file, not an
    //  extracted cut, so the main waveform's handles can move it
    //  later.
    SampleImporter::LoadResult beginImport (const juce::File& file);
    bool finishImport (double trimStartSec, double trimEndSec, Phraze::Mode mode);

    // Set the playable trim region of the active sample (message
    // thread — the main waveform's trim handles). Clamps to the
    // file and to the current mode's max (minimum 0.1 s), updates
    // the live sounds without interrupting playback (the sounds'
    // trim is atomic: a playing voice stops at the new end, a new
    // note starts at the new start), and records the region in
    // the current preset, so it is saved with the preset and
    // embedded in the DAW state. The sample itself is unchanged —
    // the full imported file stays loaded, so the region can move
    // anywhere in it.
    void setTrimRegion (double trimStartSec, double trimEndSec);
    // The active trim, in seconds. The end is resolved: a stored
    // trimEnd of 0 (= to the end of the sample) is returned as
    // the sample length.
    double getTrimStartSec() const;
    double getTrimEndSec() const;

    bool hasSample() const { return activeSample != nullptr; }
    int getCurrentKey() const { return currentKey.load(); }
    // The loaded sample's root note (C3 = 60 by default): the key
    // that plays the sample at its natural pitch.
    int getRootNote() const { return voiceSettings.rootNote.load(); }
    ScaleLock::Scale getCurrentScale() const;

    // The active sample buffer (for the editor's waveform displays).
    std::shared_ptr<const juce::AudioBuffer<float>> getActiveSample() const { return activeSample; }
    double getActiveSampleRate() const { return activeSampleRate; }

    // Playback position for the waveform display: the fraction of
    // the FULL sample the currently playing voice has reached
    // (0.0-1.0), or -1 if no voice is playing. The waveform shows
    // the whole file, so the line moves inside the trim region.
    double getPlaybackFraction() const;

    // Status text for the status bar.
    juce::String getStatusMessage() const;
    void setStatusMessage (const juce::String& message);

    // Active notes (vocal zone + chord tones), as a lock-free
    // snapshot for the editor's keyboard highlighting.
    std::set<int> getActiveNotesSnapshot() const;

    // Trim-view play preview (through the plugin's own output).
    // The mode is passed in so the preview voice's time cap
    // matches the TrimView mode — otherwise a Chord (4 s) or Note
    // (10 s) selection would be cut off at the Chop cap (2 s).
    void startPreview (const juce::AudioBuffer<float>& buffer, double sampleRate,
                       double startSec, double endSec, int rootNote,
                       Phraze::Mode mode = Phraze::Mode::Chop);
    void stopPreview();

    // Inject MIDI from the GUI keyboard (the editor's piano keys).
    // The messages are merged into the next processBlock.
    void injectMidi (const juce::MidiMessage& message);

    // Melody mode. When enabled, pressing a single piano key
    // plays a whole melody pattern through the vocal engine,
    // transposed so the pattern's root lands on the pressed key.
    // The pattern is a sequence of MIDI notes (a built-in .mid
    // from Melodies/, or a user melody saved from the piano
    // roll); each pattern note triggers the loaded vocal sample
    // pitched to that note, through the same voice synths as a
    // direct key press. A new key press restarts the pattern
    // (choke). The melody plays only while the trigger key is
    // held: releasing it stops the pattern (sequencer + voices).
    // When Melody is off, or no pattern is selected, a key press
    // plays a single note exactly as before.
    MelodyLibrary& getMelodyLibrary() { return melodyLibrary; }
    bool isMelodyEnabled() const { return melodyEnabled.load(); }
    // The selected pattern's relative file path (e.g.
    // "Arpeggios/Arp_01_A.mid" or "User/My Melody.mid"), or ""
    // when none is selected. Stored in the preset/state.
    juce::String getMelodyPatternFile() const;
    // Select a pattern (message thread): loads it via the
    // library and hands it to the audio thread. Stores the file
    // path for the preset/state.
    // Select a melody pattern by its relative file path. When
    // syncKeyScale is true (a user picking a pattern), the
    // pattern's key — from the manifest entry, or from a
    // "X minor"/"X Major" token in the filename — sets the Key
    // and Scale parameters so the scale lock does not drop the
    // pattern's notes. Pass false when a preset load or project
    // restore is setting the pattern: the preset's (or DAW
    // state's) own Key/Scale win.
    void setMelodyPattern (const juce::String& file, bool syncKeyScale = true);
    // Play a pattern immediately at its root note (no
    // transposition), for the piano roll's Play button. Does NOT
    // change the selected pattern or the Melody on/off state.
    // The pattern is played through the vocal engine; pass
    // nullptr to stop.
    void triggerMelodyPreview (std::shared_ptr<const Melody::Pattern> pattern);
    // Stop a playing pattern (message thread).
    void stopMelody();

    // MIDI Learn.
    void setMidiLearnArmed (bool armed);
    bool isMidiLearnArmed() const { return midiLearnArmed.load(); }
    void setMidiLearnTarget (const juce::String& parameterID);
    juce::String getMidiLearnTarget() const;
    void clearMidiLearnBindings();
    // Drains the MIDI-learn event queue (called on the message
    // thread by the editor timer). The audio thread only enqueues
    // CC numbers here; all binding, file I/O and status text
    // happen on the message thread.
    void processMidiLearnQueue();

    // Properties file (per-machine settings: soundbank path, MIDI
    // learn bindings, last preset).
    juce::PropertiesFile* getProperties() { return properties.get(); }

private:
    static std::unique_ptr<juce::PropertiesFile> createPropertiesFile();
    //======================================================================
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
    // Smoothed delay time (in samples), so changing the delay
    // time or the tempo does not click. Tracks the target with a
    // ~20 ms time constant; the read is fractionally interpolated.
    double smoothedDelaySamples = 0.0;
    bool delayWasActive = false;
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

    // The Key (0-11, C=0), kept in sync with the "key" APVTS
    // parameter by parameterChanged. The Key is set via the
    // dropdown only; there is no keyswitch zone.
    std::atomic<int> currentKey { 0 }; // 0-11, C=0
    std::atomic<double> bpm { 120.0 };

    // MIDI from the GUI keyboard, merged into the next block.
    juce::MidiBuffer guiMidiBuffer;
    juce::CriticalSection guiMidiLock;

    // Chord tracking: root note -> the chord tones it triggered.
    std::map<int, std::vector<int>> activeChords;

    // Active notes as per-note reference counts (audio thread
    // writes, message thread reads for the keyboard highlight).
    // A bitmask was wrong here: two chords sharing a tone (e.g.
    // C {60,64,67} and E {64,67,71} share 67) cleared the shared
    // tone when the first chord was released, even though the
    // second chord still held it. With counts, a tone is only
    // cleared when its count reaches zero.
    std::array<std::atomic<uint8_t>, 128> activeNoteCounts;
    void incrementNoteCount (int note);
    void decrementNoteCount (int note);
    void clearNoteCounts();

    // MIDI Learn (lock-free: the audio thread never locks and
    // never does file I/O).
    //  - ccParamIndex[cc] is the index into apvts.getParameters()
    //    of the parameter that CC controls, or -1 when unbound.
    //    Written only on the message thread, read lock-free on
    //    the audio thread.
    //  - The learn queue carries CC numbers from the audio thread
    //    to the message thread; processMidiLearnQueue() (called
    //    by the editor timer) does the binding, persistence and
    //    status text. midiLearnTarget is message-thread only.
    std::atomic<bool> midiLearnArmed { false };
    juce::String midiLearnTarget;
    std::array<std::atomic<int>, 128> ccParamIndex;
    juce::AbstractFifo learnFifo { 32 };
    int learnQueue[32] = {};
    int parameterIndexForId (const juce::String& id) const;

    // Preview (Trim view). The preview voice and its sound live
    // on the AUDIO thread only. The message thread (TrimView Play
    // / Stop) only enqueues a command into a lock-free queue;
    // processPreviewCommands() (called at the top of
    // processBlock) applies it. That fixes the old data race,
    // where startPreview/stopPreview mutated a plain PhrazeVoice
    // and reset() the sound while the audio thread rendered it
    // (use-after-free), and `active` was a non-atomic bool.
    // A sound the audio thread drops is retired into a return
    // queue and deleted on the MESSAGE thread (drained by
    // startPreview/stopPreview and the destructor), so no heap
    // free happens on the audio thread either.
    struct PreviewPlayer
    {
        PreviewPlayer();
        ~PreviewPlayer();
        void setSampleRate (double newRate);
        // Message thread: enqueue a start/stop command.
        void start (const juce::AudioBuffer<float>& buffer, double sampleRate,
                    double startSec, double endSec, int rootNote,
                    Phraze::Mode mode = Phraze::Mode::Chop);
        void stop();
        // Message thread: delete sounds the audio thread retired.
        void drainRetiredSounds();
        // Audio thread: apply pending commands, then render.
        void processCommands();
        void render (juce::AudioBuffer<float>& output, int numSamples);
        bool isActive() const { return active; }

        struct Command
        {
            bool start = false;
            std::shared_ptr<const juce::AudioBuffer<float>> buffer;
            double sampleRate = 44100.0;
            double startSec = 0.0, endSec = 0.0;
            int rootNote = 60;
            Phraze::Mode mode = Phraze::Mode::Chop;
        };

        VoiceSettings settings;
        PhrazeVoice voice;
        std::unique_ptr<PhrazeSound> sound;
        bool active = false; // audio thread only

    private:
        void applyStart (const Command& cmd);
        void applyStop();
        void retireSound();
        juce::AbstractFifo commandFifo { 8 };
        Command commands[8];
        juce::AbstractFifo retireFifo { 32 };
        PhrazeSound* retired[32] = {};
    };
    PreviewPlayer preview;

    //======================================================================
    // Melody mode (see the public section). The sequencer and the
    // current pattern live on the AUDIO thread only. The message
    // thread (pattern picker, piano roll, preset/state load) only
    // enqueues commands into a lock-free queue; processMelody
    // (called from processBlock) applies them. That is the same
    // shape as the PreviewPlayer, and it avoids the old
    // trim-preview data race (a plain voice mutated from the
    // message thread while the audio thread rendered it).
    // Pattern data itself is reference-counted and cached in the
    // MelodyLibrary, which always holds a reference, so the audio
    // thread never frees a pattern.
    struct MelodyCommand
    {
        bool setPattern = false;
        std::shared_ptr<const Melody::Pattern> pattern; // null = clear
        int triggerNote = -1; // >= 0: start the pattern at this note
        bool stop = false;
    };
    void processMelodyCommands();
    // Advance the sequencer one block and add its events to
    // synthMidi (note-ons/offs, scale-locked, through the voice
    // synths). Audio thread only.
    void processMelody (int numSamples, juce::MidiBuffer& synthMidi);
    // Stop every sounding voice, clear the note counts and chord
    // tracking, and stop the melody sequencer. Audio thread only.
    void chokeAllVoices();
    // Start the current pattern at a trigger note (audio thread
    // only): chokes the previous sound, then starts the
    // sequencer. Does nothing when no pattern is loaded.
    void startMelodyPattern (int triggerNote);
    // Message thread: enqueue a command for the audio thread.
    void enqueueMelodyCommand (const MelodyCommand& cmd);
    Melody::Sequencer melodySequencer;
    std::shared_ptr<const Melody::Pattern> melodyPattern; // audio thread only
    // Notes the sequencer actually started (audio thread only):
    // a pattern note-off is only sent when its note-on was sent,
    // so a note skipped by the scale lock (or by a scale change
    // mid-pattern) can never leave a stuck voice.
    std::array<bool, 128> melodyNoteOn {};
    int melodyTriggerNote = -1; // audio thread only
    std::atomic<bool> melodyEnabled { false };
    std::atomic<bool> hostBpmValid { false };
    juce::AbstractFifo melodyFifo { 8 };
    MelodyCommand melodyCommands[8];

    // Pending import (between beginImport and finishImport).
    SampleImporter::LoadResult pendingImport;
    juce::File pendingImportFile;

    // The preset currently loaded (sample, root, trim, mode). The
    // live knob values come from the APVTS, not from here.
    // Guarded by stateLock: getStateInformation may be called off
    // the message thread, while applyPreset writes this from the
    // message thread.
    Phraze::Preset currentPreset;
    juce::String currentPresetFilePath; // the file the preset came from
    // The selected melody pattern's relative file path (e.g.
    // "Arpeggios/Arp_01_A.mid" or "User/My Melody.mid"), or ""
    // when none is selected. Guarded by stateLock, like the
    // preset: getStateInformation may be called off the message
    // thread, while setMelodyPattern writes it from the message
    // thread.
    juce::String melodyPatternFile;
    mutable juce::CriticalSection stateLock;

    // The active sample's effective trim (seconds, clamped to the
    // buffer — the same clamping PhrazeSound applies). Guarded by
    // stateLock; written by setActiveSound, read by
    // getStateInformation so the embedded sample round-trips
    // with its trim.
    double activeTrimStartSec = 0.0;
    double activeTrimEndSec = 0.0;

    std::unique_ptr<juce::PropertiesFile> properties;
    SoundbankManager soundbank;
    PresetManager presets;
    // Declared after soundbank: the library needs the soundbank
    // (members initialise in declaration order).
    MelodyLibrary melodyLibrary;

    juce::String statusMessage = "Ready";
    juce::CriticalSection statusLock;

    double currentSampleRate = 44100.0;
    int currentBlockSize = 512;
};
