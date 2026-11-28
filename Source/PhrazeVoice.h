#pragma once

#include <JuceHeader.h>
#include "Preset.h"
#include "FormantFilter.h"

// VoiceSettings — the live values every voice reads. Owned by the
// processor; the voices hold a reference. All atomics, so the
// audio thread can read them while the message thread (or the
// host, via automation) writes them.
struct VoiceSettings
{
    std::atomic<float> attackMs { 2.0f };
    std::atomic<float> releaseMs { 120.0f };
    std::atomic<float> glideMs { 50.0f };
    std::atomic<float> pitchSt { 0.0f };
    std::atomic<float> transposeSt { 0.0f };
    std::atomic<float> tuneSt { 0.0f };
    std::atomic<float> formant { 0.0f };
    std::atomic<int> mode { 0 }; // 0 Chop, 1 Chord, 2 Note
    std::atomic<int> rootNote { 60 };
};

// PhrazeSound — one imported sample, shared by every voice.
// The buffer is the trimmed region only (SPEC.md §5.1.1); the
// original long file is never stored. Applies to the vocal zone
// (MIDI 12-95). The Key is set via the dropdown only; there is
// no keyswitch zone.
class PhrazeSound : public juce::SynthesiserSound
{
public:
    PhrazeSound (std::shared_ptr<const juce::AudioBuffer<float>> buffer,
                 double sourceSampleRate, int rootNote,
                 double trimStartSec, double trimEndSec)
        : sample (std::move (buffer)),
          sourceSampleRate (sourceSampleRate),
          rootNote (rootNote)
    {
        const double lengthSec = sample != nullptr
            ? (double) sample->getNumSamples() / sourceSampleRate : 0.0;
        trimStartSamples = (int) std::llround (juce::jlimit (0.0, lengthSec, trimStartSec) * sourceSampleRate);
        trimEndSamples = (int) std::llround (juce::jlimit (0.0, lengthSec,
                                                           trimEndSec > 0.0 ? trimEndSec : lengthSec)
                                            * sourceSampleRate);
        if (trimEndSamples <= trimStartSamples)
            trimEndSamples = sample != nullptr ? sample->getNumSamples() : 0;
    }

    bool appliesToNote (int midiNoteNumber) override
    {
        return midiNoteNumber >= 12 && midiNoteNumber <= 95;
    }

    bool appliesToChannel (int /*midiChannel*/) override { return true; }

    std::shared_ptr<const juce::AudioBuffer<float>> sample;
    double sourceSampleRate = 44100.0;
    int rootNote = 60;
    int trimStartSamples = 0;
    int trimEndSamples = 0;
};

// PhrazeVoice — one voice of the sampler. Plain varispeed
// resampling (SPEC.md §5.2): rate = 2 ^ ((n - root) / 12),
// which gives the classic bright-when-up / dark-when-down chop
// sound. No timestretch in v1.
//
// Behaviour:
//  - ADSR: attack/release from the live knobs, decay/sustain
//    from the mode (SPEC.md §5.2, §6).
//  - Playback is capped by the mode (Chop 2 s, Chord 4 s,
//    Note 10 s) and by the trim end, whichever comes first.
//  - Glide: on a reused voice, the pitch ratio slews from the
//    previous note's ratio to the new note's ratio over glideMs.
//  - Formant: when formantEnabled, the sample passes through the
//    formant filter bank; the dry synth's voices have it off, so
//    the Mix Dry slider blends the raw sample.
class PhrazeVoice : public juce::SynthesiserVoice
{
public:
    PhrazeVoice (VoiceSettings& settings, bool formantEnabled);

    bool canPlaySound (juce::SynthesiserSound* sound) override;
    void startNote (int midiNoteNumber, float velocity,
                    juce::SynthesiserSound* sound,
                    int currentPitchWheelPosition) override;
    void stopNote (float velocity, bool allowTailOff) override;
    void pitchWheelMoved (int /*newPitchWheelValue*/) override {}
    void controllerMoved (int /*controllerNumber*/, int /*newControllerValue*/) override {}
    void renderNextBlock (juce::AudioBuffer<float>& outputBuffer,
                          int startSample, int numSamples) override;
    void setCurrentPlaybackSampleRate (double newRate) override;

    // Playback position for the editor's waveform display: the
    // fraction of the trimmed sample played (0.0-1.0), or -1 when
    // this voice is not playing. Written on the audio thread,
    // read on the message thread (atomic, so it is safe).
    float getPlayheadFraction() const { return playheadFraction.load(); }
    bool isPlaying() const { return playheadFraction.load() >= 0.0f; }

private:
    double getTargetRatio() const;
    void updateAdsr();

    // End the voice and drop the sound pointer, so a deleted
    // sound can never be dereferenced by a stale voice.
    void finishVoice();

    VoiceSettings& settings;
    const bool formantEnabled;

    juce::ADSR adsr;
    const PhrazeSound* currentSound = nullptr;

    double hostSampleRate = 44100.0;
    double sourcePosition = 0.0; // in source samples
    double currentRatio = 0.0;   // playback rate, slewed by glide
    double lastRatio = 0.0;      // ratio this voice last played at
    int samplesPlayed = 0;       // output samples since note on
    int currentNote = -1;
    float velocity = 0.0f;
    bool noteIsOn = false;

    // Playback fraction for the waveform display (0.0-1.0, or -1
    // when not playing). Updated on the audio thread.
    std::atomic<float> playheadFraction { -1.0f };

    FormantFilter formantL, formantR;

    // Cached ADSR values so setParameters is only called on change.
    float lastAttack = -1.0f, lastDecay = -1.0f, lastSustain = -1.0f, lastRelease = -1.0f;
};
