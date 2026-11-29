#pragma once

#include <JuceHeader.h>
#include "Preset.h"
#include "ScaleLock.h"
#include "PhrazeVoice.h"
#include "PhrazeSettings.h"
#include "SoundbankManager.h"
#include "PresetManager.h"
#include "SampleImporter.h"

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
                             public juce::AudioProcessorValueTreeState::Listener,
                             private juce::AsyncUpdater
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

    // Auto-slices (SPEC.md §5.1.1). Slicing is automatic on
    // import; setSlicesEnabled(false) plays the whole trim as a
    // single sample again (the detected slices stay in the preset,
    // so turning it back on needs no re-import). Enabling slices
    // on a preset that has none runs detection on the current
    // trim first. getActiveSlices returns the slices actually
    // playing (empty when slicing is off or there is no sample),
    // as (start, end) seconds for the waveform display.
    void setSlicesEnabled (bool enabled);
    bool getSlicesEnabled() const;
    std::vector<std::pair<double, double>> getActiveSlices() const;

    // Lazy slicing on preset select (SPEC.md §5.1.1): selecting
    // a preset that has no slices (and has slicing enabled)
    // detects its slices on a background thread instead of all
    // at once. isLazySlicing is true from the moment a detection
    // starts until its result has been applied or discarded; the
    // editor's status bar shows "Slicing..." while it is true
    // (the processor sets the status message itself).
    bool isLazySlicing() const { return lazySlicing.load(); }
    // Deliver a pending lazy-slice result synchronously
    // (message thread only). The AsyncUpdater normally delivers
    // it via the message loop; tests have no running loop, so
    // they drive it through here while waiting. A no-op when
    // nothing is pending.
    void processPendingLazySliceUpdate() { handleUpdateNowIfNeeded(); }
    // Test-only hook: slow the background detection down by this
    // many milliseconds, so a test can select a second preset
    // mid-detection and prove the stale result is discarded.
    // 0 (the default) means no delay.
    void setLazySliceTestDelayMs (int ms) { lazySliceTestDelayMs.store (ms); }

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
    // The same snapshot as a 128-bit mask (audit B12): the
    // editor compares masks every timer tick instead of
    // building a std::set (which allocated on every tick).
    std::array<std::uint64_t, 2> getActiveNotesBitmask() const;

    // Trim-view play preview (through the plugin's own output).
    // The mode is passed in so the preview voice's time cap
    // matches the TrimView mode — otherwise a Chord (4 s) or Note
    // (10 s) selection would be cut off at the Chop cap (2 s).
    // The buffer is shared (audit B14), not copied.
    void startPreview (const std::shared_ptr<const juce::AudioBuffer<float>>& buffer,
                       double sampleRate,
                       double startSec, double endSec, int rootNote,
                       Phraze::Mode mode = Phraze::Mode::Chop);
    void stopPreview();

    // Inject MIDI from the GUI keyboard (the editor's piano keys).
    // The messages are merged into the next processBlock through
    // a lock-free queue (audit A1): the old CriticalSection +
    // MidiBuffer was taken on the audio thread.
    void injectMidi (const juce::MidiMessage& message);

    // Master limiter gain (1.0 = transparent). Test hook: the
    // limiter is designed to sit at 1.0 for any normal-level
    // render (audit A4).
    float getLimiterGain() const { return limiterGain; }

    // Test hooks for the off-thread sample load (audit B13).
    // waitForSampleLoad pumps the AsyncUpdater (the tests run
    // no message loop) and returns false on timeout.
    bool isSampleLoading() const { return sampleLoading.load(); }
    void setSampleLoadTestDelayMs (int ms) { sampleLoadTestDelayMs.store (ms); }
    bool waitForSampleLoad (int timeoutMs = 10000);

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
    // learn bindings, last preset). Shared process-wide via
    // PhrazeSettings (audit D21) — every instance reads and
    // writes the same file, under a process lock.
    juce::PropertiesFile* getProperties() { return PhrazeSettings::get(); }

private:
    //======================================================================
    int chordTonesFor (int midiNote, int* outTones) const;
    void handleMidi (const juce::MidiBuffer& midi, juce::MidiBuffer& synthMidi);
    void handleController (const juce::MidiMessage& message);
    void setActiveSound (std::shared_ptr<const juce::AudioBuffer<float>> buffer,
                         double sampleRate, int rootNote,
                         double trimStartSec, double trimEndSec,
                         const std::vector<std::pair<double, double>>& slicesSec = {});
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
    // Master lowpass, one IIR filter per channel sharing one
    // coefficients object (audit A2 fix, 2026-11-28):
    // juce::dsp::IIR::Filter is MONO-only — its process() asserts
    // a single channel and only touches channel 0 — so passing
    // it a stereo block silently left the right channel
    // unfiltered (a 1 kHz sine at a 1 kHz cutoff read 0.866
    // instead of 0.707: sqrt((0.5 + 1)/2)). ProcessorDuplicator
    // gives each channel its own filter state on the same
    // coefficients.
    juce::dsp::ProcessorDuplicator<juce::dsp::IIR::Filter<float>,
                                   juce::dsp::IIR::Coefficients<float>> masterLowpass;
    float lastCutoffHz = -1.0f; // cutoff the installed coefficients were built for
    // Smoothed cutoff (audit A2): the installed coefficients
    // follow this, not the raw parameter, so a cutoff sweep
    // does not zipper. Bypassed at the top of the range.
    float smoothedCutoffHz = 20000.0f;
    bool lowpassBypassed = true;

    // Conservative master limiter (audit A4): 1.0 while the
    // output stays below the threshold; reduced only when a
    // block would otherwise exceed it.
    float limiterGain = 1.0f;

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
    // Lock-free (audit A1): a fixed 256-slot queue + AbstractFifo.
    // The GUI keyboard can only produce a few messages per block
    // (note on/off); a full queue drops the oldest message's
    // neighbour — the user just presses the key again.
    static constexpr int guiMidiQueueSize = 256;
    juce::AbstractFifo guiMidiFifo { guiMidiQueueSize };
    std::array<juce::MidiMessage, guiMidiQueueSize> guiMidiQueue;

    // Reused synth MIDI buffer (audit A1): processBlock used to
    // allocate a fresh MidiBuffer every block.
    juce::MidiBuffer synthMidiBuffer;

    // Chord tracking: root note -> the chord tones it triggered.
    // Fixed-size (audit A1): a triad is at most 2 extra tones,
    // so the old std::map<int, std::vector<int>> allocated on
    // every chord note-on and note-off.
    std::array<std::array<int, 2>, 128> activeChordTones {};
    std::array<uint8_t, 128> activeChordToneCounts {};

    // Active notes as per-note reference counts (audio thread
    // writes, message thread reads for the keyboard highlight).
    // A bitmask was wrong here: two chords sharing a tone (e.g.
    // C {60,64,67} and E {64,67,71} share 67) cleared the shared
    // tone when the first chord was released, even though the
    // second chord still held it. With counts, a tone is only
    // cleared when its count reaches zero.
    // Value-initialized to zero: std::atomic's default
    // constructor leaves the value uninitialized, and without
    // the {} a fresh processor could report a random phantom
    // note as active — a key rendered as triggered with nothing
    // played (caught by the auto-slice screenshot test, F#4 lit
    // on a fresh processor).
    std::array<std::atomic<uint8_t>, 128> activeNoteCounts {};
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
        void start (const std::shared_ptr<const juce::AudioBuffer<float>>& buffer,
                    double sampleRate, double startSec, double endSec, int rootNote,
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

    // Stop every sounding voice and clear the note counts and
    // chord tracking. Audio thread only.
    void chokeAllVoices();
    std::atomic<bool> hostBpmValid { false };

    // Pending import (between beginImport and finishImport).
    SampleImporter::LoadResult pendingImport;
    juce::File pendingImportFile;

    // Lazy auto-slicing on preset select (SPEC.md §5.1.1).
    // Selecting a preset that has no slices (and has slicing
    // enabled) detects its slices on a background thread — never
    // on the audio thread, never on the message thread, so the
    // UI cannot freeze — and the result is applied back on the
    // message thread via AsyncUpdater. A generation counter
    // makes stale results harmless: selecting another preset
    // bumps the generation, and a result whose generation or
    // preset file no longer matches the current preset is
    // discarded, never applied and never saved.
    struct LazySliceThread : public juce::Thread
    {
        explicit LazySliceThread (PhrazeAudioProcessor& ownerRef);
        // Message thread: queue a detection job, replacing any
        // still-pending one. The buffer is reference-counted, so
        // the audio stays alive until detection finishes.
        void startJob (std::shared_ptr<const juce::AudioBuffer<float>> buffer, double rate,
                       double startSec, double endSec, std::uint64_t generation,
                       const juce::String& presetPath);
        struct Result
        {
            std::uint64_t generation = 0;
            juce::String presetPath;
            std::vector<std::pair<double, double>> slices;
            bool ready = false;
        };
        // Message thread: take a finished result, if any.
        Result takeResult();
        void run() override;
    private:
        PhrazeAudioProcessor& owner;
        juce::CriticalSection jobLock;
        bool hasJob = false;
        std::shared_ptr<const juce::AudioBuffer<float>> jobBuffer;
        double jobRate = 44100.0, jobStartSec = 0.0, jobEndSec = 0.0;
        std::uint64_t jobGeneration = 0;
        juce::String jobPresetPath;
        juce::CriticalSection resultLock;
        Result result;
    };
    LazySliceThread lazySliceThread;
    std::atomic<std::uint64_t> sliceGeneration { 0 };
    std::atomic<bool> lazySlicing { false };
    std::atomic<int> lazySliceTestDelayMs { 0 };

    // Background sample loading (audit B13). Preset switches
    // and state restores used to decode the sample
    // synchronously on the host/message thread (up to 60 s of
    // audio) while suspendProcessing muted the output. The
    // decode now runs on this thread; the result is applied
    // back on the message thread via the same AsyncUpdater the
    // lazy slicer uses (handleAsyncUpdate drains both). A
    // generation counter makes stale results harmless:
    // switching presets bumps the generation, and a result
    // whose generation is no longer current is discarded.
    struct SampleLoadThread : public juce::Thread
    {
        explicit SampleLoadThread (PhrazeAudioProcessor& ownerRef);
        // A load job: either a file (preset select, library
        // sample) or the embedded WAV from a DAW state. Only
        // one job is kept: a new request replaces a still-
        // pending one (its result would be stale anyway).
        struct Job
        {
            bool hasJob = false;
            bool fromEmbedded = false;
            juce::File file;
            std::shared_ptr<const juce::MemoryBlock> wavBytes;
            juce::String storedHash;
            int rootNote = 60;
            bool rootFromFile = false; // library sample: use the detected root
            double trimStartSec = 0.0, trimEndSec = 0.0;
            std::vector<std::pair<double, double>> slices;
            bool slicesEnabled = true;
            juce::String presetName; // embedded state only
            std::uint64_t generation = 0;
            enum class Kind { Preset, Library, Embedded };
            Kind kind = Kind::Preset;
        };
        void startJob (Job job);
        struct Result
        {
            bool ready = false;
            bool ok = false;
            juce::String error;
            std::shared_ptr<const juce::AudioBuffer<float>> buffer;
            double sampleRate = 44100.0;
            double lengthSec = 0.0;
            int rootNote = 60;
            double trimStartSec = 0.0, trimEndSec = 0.0;
            std::vector<std::pair<double, double>> slices;
            bool slicesEnabled = true;
            juce::String presetName;
            juce::String sampleFileName; // library kind: status text
            std::uint64_t generation = 0;
            Job::Kind kind = Job::Kind::Preset;
        };
        // Message thread: take a finished result, if any.
        Result takeResult();
        void run() override;
    private:
        PhrazeAudioProcessor& owner;
        juce::CriticalSection jobLock;
        Job job;
        juce::CriticalSection resultLock;
        Result result;
    };
    SampleLoadThread sampleLoadThread;
    std::atomic<std::uint64_t> sampleLoadGeneration { 0 };
    std::atomic<bool> sampleLoading { false };
    std::atomic<int> sampleLoadTestDelayMs { 0 };
    // Message thread: queue a sample load for a preset (the
    // parameters are already applied by applyPreset; the sample
    // swaps in when the decode finishes).
    void requestSampleLoad (const juce::File& file, const Phraze::Preset& preset);
    // Message thread, called at the end of applyPreset's
    // successful sample load: start a background detection when
    // the loaded preset is enabled and has no slices yet.
    void maybeStartLazySlice();
    // AsyncUpdater (message thread): a background detection
    // finished. Applies its slices when the result still
    // belongs to the current preset (same generation and file,
    // slicing still on, slices still empty), saves the preset
    // file, and clears the "Slicing..." status. Stale results
    // are discarded.
    void handleAsyncUpdate() override;

    // The preset currently loaded (sample, root, trim, mode). The
    // live knob values come from the APVTS, not from here.
    // Guarded by stateLock: getStateInformation may be called off
    // the message thread, while applyPreset writes this from the
    // message thread.
    Phraze::Preset currentPreset;
    juce::String currentPresetFilePath; // the file the preset came from
    mutable juce::CriticalSection stateLock;

    // The active sample's effective trim (seconds, clamped to the
    // buffer — the same clamping PhrazeSound applies). Guarded by
    // stateLock; written by setActiveSound, read by
    // getStateInformation so the embedded sample round-trips
    // with its trim.
    double activeTrimStartSec = 0.0;
    double activeTrimEndSec = 0.0;
    // The slices actually playing, as (start, end) seconds in the
    // file. Guarded by stateLock; written by setActiveSound, read
    // by getActiveSlices (waveform) and getStateInformation (so
    // the DAW state round-trips them with the embedded sample).
    std::vector<std::pair<double, double>> activeSlicesSec;

    SoundbankManager soundbank;
    PresetManager presets;

    juce::String statusMessage = "Ready";
    juce::CriticalSection statusLock;

    double currentSampleRate = 44100.0;
    int currentBlockSize = 512;
};
