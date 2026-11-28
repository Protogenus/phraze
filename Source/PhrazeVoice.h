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
    std::atomic<float> glideMs { 0.0f };
    std::atomic<float> pitchSt { 0.0f };
    std::atomic<float> transposeSt { 0.0f };
    std::atomic<float> tuneSt { 0.0f };
    std::atomic<float> formant { 0.0f };
    std::atomic<int> mode { 0 }; // 0 Chop, 1 Chord, 2 Note
    std::atomic<int> rootNote { 60 };
};

// PhrazeSound — one imported sample, shared by every voice.
// The buffer is the FULL imported file (up to the 60 s import
// cap); the playable region is the trim (trimStartSec /
// trimEndSec in the preset), which the main waveform's handles
// can move anywhere in the file. The trim is atomic, so the
// message thread (a waveform drag, a mode switch) can move it
// while the audio thread is reading it — the buffer itself never
// changes after construction. Applies to the vocal zone
// (MIDI 12-95). The Key is set via the dropdown only; there is
// no keyswitch zone.
class PhrazeSound : public juce::SynthesiserSound
{
public:
    PhrazeSound (std::shared_ptr<const juce::AudioBuffer<float>> buffer,
                 double sourceSampleRate, int rootNote,
                 double trimStartSec, double trimEndSec,
                 const std::vector<std::pair<double, double>>& slicesSec = {})
        : sample (std::move (buffer)),
          sourceSampleRate (sourceSampleRate),
          rootNote (rootNote)
    {
        setTrim (trimStartSec, trimEndSec);
        for (const auto& s : slicesSec)
        {
            const int start = (int) std::llround (juce::jlimit (0.0, lengthSec(), s.first) * sourceSampleRate);
            const int end = (int) std::llround (juce::jlimit (0.0, lengthSec(), s.second) * sourceSampleRate);
            if (end > start)
                slices.emplace_back (start, end);
        }
    }

    // Which slice a note plays: slice 0 on the root key, slice 1
    // on root+1, and so on, clamped to the last slice. Notes below
    // the root play slice 0. No slices (empty) means the whole
    // trim plays on every key — the single-sample behaviour.
    static int sliceIndexForNote (int midiNote, int rootNote, int numSlices)
    {
        if (numSlices <= 0)
            return -1;
        return juce::jlimit (0, numSlices - 1, midiNote - rootNote);
    }

    // Move the playable region (seconds, trimEnd 0 = to the end
    // of the sample). Clamped to the buffer. Safe to call from
    // the message thread while voices are rendering: the trim is
    // atomic, and a playing voice stops at the new end on its
    // next block while a new note starts at the new start.
    void setTrim (double trimStartSec, double trimEndSec)
    {
        const double lengthSec = sample != nullptr
            ? (double) sample->getNumSamples() / sourceSampleRate : 0.0;
        const int start = (int) std::llround (juce::jlimit (0.0, lengthSec, trimStartSec) * sourceSampleRate);
        int end = (int) std::llround (juce::jlimit (0.0, lengthSec,
                                                    trimEndSec > 0.0 ? trimEndSec : lengthSec)
                                     * sourceSampleRate);
        if (end <= start)
            end = sample != nullptr ? sample->getNumSamples() : 0;
        trimStartSamples.store (start);
        trimEndSamples.store (end);
    }

    int getTrimStartSamples() const { return trimStartSamples.load(); }
    int getTrimEndSamples() const { return trimEndSamples.load(); }

    bool appliesToNote (int midiNoteNumber) override
    {
        return midiNoteNumber >= 12 && midiNoteNumber <= 95;
    }

    bool appliesToChannel (int /*midiChannel*/) override { return true; }

    std::shared_ptr<const juce::AudioBuffer<float>> sample;
    double sourceSampleRate = 44100.0;
    int rootNote = 60;
    std::atomic<int> trimStartSamples { 0 };
    std::atomic<int> trimEndSamples { 0 };
    // Auto-slices, in source samples, absolute in the file,
    // immutable after construction (so the audio thread can read
    // them at note-on with no lock). Empty = no slicing: the
    // whole trim plays on every key.
    std::vector<std::pair<int, int>> slices;

private:
    double lengthSec() const
    {
        return sample != nullptr ? (double) sample->getNumSamples() / sourceSampleRate : 0.0;
    }
};

// PhrazeVoice — one voice of the sampler. Duration-preserving
// pitch shift (Signalsmith Stretch, vendored in
// third_party/signalsmith): the sample is read at its natural
// rate and the shifter changes the pitch without changing the
// duration, so a chop played an octave up is the same length as
// at the root — and all three tones of a chord end together.
// The varispeed resampling this replaces tied pitch to speed
// (an octave up played at 2x speed, half as long).
//
// Behaviour:
//  - ADSR: attack/release from the live knobs, decay/sustain
//    from the mode (SPEC.md §5.2, §6).
//  - Playback is capped by the mode (Chop 2 s, Chord 4 s,
//    Note 10 s) and by the trim end, whichever comes first.
//    Both caps are in output samples, so the played length is
//    the trim length regardless of pitch.
//  - Glide: on a reused voice, the pitch shift slews from the
//    previous note's shift (semitones) to the new note's shift
//    over glideMs.
//  - Formant: when formantEnabled, the pitch-shifted output
//    passes through the formant filter bank; the dry synth's
//    voices have it off, so the Mix Dry slider blends the raw
//    sample.
class PhrazeVoice : public juce::SynthesiserVoice
{
public:
    PhrazeVoice (VoiceSettings& settings, bool formantEnabled);
    ~PhrazeVoice() override;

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
    // fraction of the FULL sample played (0.0-1.0), or -1 when
    // this voice is not playing. The waveform shows the whole
    // file with the trim region highlighted, so the position is
    // relative to the file, not the trim — the line moves inside
    // the trim region while a note plays. Written on the audio
    // thread, read on the message thread (atomic, so it is safe).
    float getPlayheadFraction() const { return playheadFraction.load(); }
    bool isPlaying() const { return playheadFraction.load() >= 0.0f; }

private:
    // Pitch shift for the current note, in semitones
    // (note - root + pitch + transpose + tune).
    double getTargetShift() const;
    void updateAdsr();

    // Pre-allocate the shifter scratch buffers (and prime the
    // shifter's internal buffers with a dummy seek) during
    // preparation, so the first note does not allocate on the
    // audio thread. Called from setCurrentPlaybackSampleRate.
    // The buffers only grow; a host block larger than
    // kMaxPreallocatedBlock still resizes on first use (once),
    // via the guards in startNote / renderNextBlock.
    void prepareScratchBuffers();
    void ensureScratchCapacity (int numSamples);
    static constexpr int kMaxPreallocatedBlock = 4096;

    // End the voice and drop the sound pointer, so a deleted
    // sound can never be dereferenced by a stale voice.
    void finishVoice();

    VoiceSettings& settings;
    const bool formantEnabled;

    // The pitch shifter (Signalsmith Stretch). Pimpl so the
    // vendored headers are only parsed in PhrazeVoice.cpp.
    // One per voice; prepared for the host sample rate in
    // setCurrentPlaybackSampleRate, primed per note in
    // startNote via outputSeek.
    struct VoicePitchShifter;
    std::unique_ptr<VoicePitchShifter> shifter;

    juce::ADSR adsr;
    const PhrazeSound* currentSound = nullptr;

    double hostSampleRate = 44100.0;
    // Natural playback rate: source samples per host sample
    // (sourceSampleRate / hostSampleRate). The sample is read
    // at this rate and the shifter changes only the pitch.
    double naturalRatio = 1.0;
    double sourcePosition = 0.0; // in source samples
    // Pitch shift in semitones, slewed by glide.
    double currentShift = 0.0;
    double lastShift = 0.0;      // shift this voice last played at
    bool hasLastShift = false;   // lastShift is valid (0.0 is a real shift)
    int samplesPlayed = 0;       // output samples since note on
    // Trim start (source samples) at note-on. The trim can move
    // while a note is held (waveform handles), so the stop point
    // is recomputed each block from the CURRENT trim end and
    // this start — the voice stops at the new end, it does not
    // keep playing the trim length it started with.
    int noteTrimStartSamples = 0;
    // Slice end (source samples) for this note, or INT_MAX when
    // the sound has no slices. The voice stops at the nearer of
    // this and the current trim end (see renderNextBlock).
    int noteEndSamples = std::numeric_limits<int>::max();
    int currentNote = -1;
    float velocity = 0.0f;
    bool noteIsOn = false;

    // Scratch buffers for the shifter. Pre-allocated during
    // preparation (see prepareScratchBuffers), so the first note
    // does not allocate on the audio thread; they only grow, so
    // a host block larger than kMaxPreallocatedBlock resizes
    // them once, on first use. in/out are per render block;
    // seek is the priming input for outputSeek at note start.
    std::vector<float> inL, inR, outL, outR, seekL, seekR;

    // Playback fraction for the waveform display (0.0-1.0, or -1
    // when not playing). Updated on the audio thread.
    std::atomic<float> playheadFraction { -1.0f };

    FormantFilter formantL, formantR;

    // Cached ADSR values so setParameters is only called on change.
    float lastAttack = -1.0f, lastDecay = -1.0f, lastSustain = -1.0f, lastRelease = -1.0f;
};
