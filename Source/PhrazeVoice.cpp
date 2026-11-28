#include "PhrazeVoice.h"
#include "signalsmith-stretch.h"

// The pitch shifter (Signalsmith Stretch, vendored in
// third_party/signalsmith). Pimpl so the vendored headers are
// only parsed here, not by every file that includes the voice.
//
// One stretcher per voice. It is configured for the host rate
// (presetCheaper, stereo) and primed per note with outputSeek,
// so the first output aligns with the trim start. The voice
// streams the sample through it at the natural rate; the
// stretcher changes only the pitch, never the duration.
struct PhrazeVoice::VoicePitchShifter
{
    // Fixed seed so renders are deterministic (the stretcher
    // randomises phases of noisy components).
    signalsmith::stretch::SignalsmithStretch<float> stretch { 12345 };
    double preparedRate = -1.0;

    void prepare (double sampleRate)
    {
        // The Synthesiser calls setCurrentPlaybackSampleRate
        // with 0 when voices are added (before prepareToPlay).
        // A zero rate would configure the stretcher with a zero
        // block size and crash (integer divide by zero in the
        // STFT). Ignore non-positive rates; a real rate arrives
        // in prepareToPlay, and startNote prepares again.
        if (sampleRate <= 0.0 || sampleRate == preparedRate)
            return;
        stretch.presetCheaper (2, (float) sampleRate);
        preparedRate = sampleRate;
    }

    void setShift (double semitones)
    {
        stretch.setTransposeSemitones ((float) semitones);
    }

    // How many input samples outputSeek needs (latency, in host
    // samples). The voice feeds this many from the trim start
    // to prime the shifter, then streams from there.
    int seekLength() const
    {
        return stretch.outputSeekLength (1.0f);
    }

    void outputSeek (const float* const* inputs, int numSamples)
    {
        stretch.outputSeek (inputs, numSamples);
    }

    void process (const float* const* inputs, int numSamples, float* const* outputs)
    {
        stretch.process (inputs, numSamples, outputs, numSamples);
    }
};

PhrazeVoice::PhrazeVoice (VoiceSettings& voiceSettings, bool enableFormant)
    : settings (voiceSettings), formantEnabled (enableFormant),
      shifter (std::make_unique<VoicePitchShifter>())
{
}

PhrazeVoice::~PhrazeVoice() = default;

bool PhrazeVoice::canPlaySound (juce::SynthesiserSound* sound)
{
    return dynamic_cast<PhrazeSound*> (sound) != nullptr;
}

void PhrazeVoice::setCurrentPlaybackSampleRate (double newRate)
{
    SynthesiserVoice::setCurrentPlaybackSampleRate (newRate);
    // The Synthesiser calls this with 0 when voices are added
    // (before prepareToPlay). Keep the last valid rate instead:
    // startNote divides by hostSampleRate, and the shifter is
    // only prepared for a real rate (see VoicePitchShifter).
    if (newRate > 0.0)
        hostSampleRate = newRate;
    adsr.setSampleRate (hostSampleRate);
    formantL.prepare (hostSampleRate);
    formantR.prepare (hostSampleRate);
    if (shifter != nullptr)
        shifter->prepare (hostSampleRate);
}

double PhrazeVoice::getTargetShift() const
{
    if (currentSound == nullptr)
        return 0.0;

    const double totalShift = (double) settings.pitchSt.load()
                            + (double) settings.transposeSt.load()
                            + (double) settings.tuneSt.load();

    return (double) currentNote - currentSound->rootNote + totalShift;
}

void PhrazeVoice::updateAdsr()
{
    const auto mode = static_cast<Phraze::Mode> (settings.mode.load());
    float decaySec = 0.15f, sustain = 0.0f;
    Phraze::modeDefaultDecaySustain (mode, decaySec, sustain);

    const float attack = settings.attackMs.load() / 1000.0f;
    const float release = settings.releaseMs.load() / 1000.0f;

    if (attack != lastAttack || decaySec != lastDecay
        || sustain != lastSustain || release != lastRelease)
    {
        lastAttack = attack; lastDecay = decaySec;
        lastSustain = sustain; lastRelease = release;
        adsr.setParameters (juce::ADSR::Parameters (attack, decaySec, sustain, release));
    }
}

void PhrazeVoice::startNote (int midiNoteNumber, float newVelocity,
                             juce::SynthesiserSound* sound,
                             int /*currentPitchWheelPosition*/)
{
    const auto* phrazeSound = dynamic_cast<PhrazeSound*> (sound);
    if (phrazeSound == nullptr || phrazeSound->sample == nullptr
        || phrazeSound->getTrimEndSamples() <= phrazeSound->getTrimStartSamples())
    {
        clearCurrentNote();
        return;
    }

    // Glide is a proper portamento: when glideMs > 0, a new note
    // slides the pitch shift from the previous note's shift
    // (semitones) to the new note's shift. It applies whether or
    // not the previous note is still held. With Glide at 0 (the
    // default) the stored shift is ignored, so chops stay clean;
    // turning the knob up gives an audible slide. (An earlier fix
    // restricted glide to a true legato retrigger, which made the
    // knob do nothing in Chop mode because the choke kills the
    // previous voice first — so Glide never engaged.)
    currentSound = phrazeSound;
    currentNote = midiNoteNumber;
    velocity = newVelocity;
    noteIsOn = true;
    samplesPlayed = 0;

    naturalRatio = currentSound->sourceSampleRate / hostSampleRate;
    const int trimStart = currentSound->getTrimStartSamples();
    const int trimEnd = currentSound->getTrimEndSamples();
    noteTrimStartSamples = trimStart;

    const double target = getTargetShift();
    if (settings.glideMs.load() > 0.0f && hasLastShift)
        currentShift = lastShift;
    else
        currentShift = target;

    // Prime the shifter so its first output aligns with the trim
    // start (no latency gap on note-on). outputSeek consumes the
    // first L samples of the trim region; the input position
    // continues from there. Short trims are padded with zeros.
    shifter->prepare (hostSampleRate);
    shifter->setShift (currentShift);
    const int seekLen = shifter->seekLength();
    if ((int) seekL.size() < seekLen)
    {
        seekL.resize ((size_t) seekLen);
        seekR.resize ((size_t) seekLen);
    }
    const int numChannels = currentSound->sample->getNumChannels();
    const int lastIndex = currentSound->sample->getNumSamples() - 1;
    double pos = (double) trimStart;
    for (int i = 0; i < seekLen; ++i)
    {
        if (pos < (double) trimEnd)
        {
            const int index = (int) pos;
            const float frac = (float) (pos - (double) index);
            const int index2 = juce::jmin (index + 1, lastIndex);
            seekL[(size_t) i] = currentSound->sample->getSample (0, index) * (1.0f - frac)
                               + currentSound->sample->getSample (0, index2) * frac;
            const int ch = numChannels > 1 ? 1 : 0;
            seekR[(size_t) i] = currentSound->sample->getSample (ch, index) * (1.0f - frac)
                               + currentSound->sample->getSample (ch, index2) * frac;
            pos += naturalRatio;
        }
        else
        {
            seekL[(size_t) i] = 0.0f;
            seekR[(size_t) i] = 0.0f;
        }
    }
    const float* seekIn[2] = { seekL.data(), seekR.data() };
    shifter->outputSeek (seekIn, seekLen);
    sourcePosition = pos;

    updateAdsr();
    adsr.noteOn();
}

void PhrazeVoice::finishVoice()
{
    currentSound = nullptr;
    noteIsOn = false;
    playheadFraction.store (-1.0f);
    // lastShift is deliberately NOT cleared here: Glide is a
    // portamento, and the next note slides from the shift this
    // voice last played at. With Glide at 0 (the default) the
    // stored shift is ignored, so there is no smear.
    clearCurrentNote();
    adsr.reset();
}

void PhrazeVoice::stopNote (float /*velocity*/, bool allowTailOff)
{
    noteIsOn = false;
    if (allowTailOff)
    {
        adsr.noteOff();
    }
    else
    {
        finishVoice();
    }
}

void PhrazeVoice::renderNextBlock (juce::AudioBuffer<float>& outputBuffer,
                                   int startSample, int numSamples)
{
    if (currentSound == nullptr || currentSound->sample == nullptr)
        return;

    updateAdsr();

    if (formantEnabled)
    {
        const float formant = settings.formant.load();
        formantL.setFormant (formant);
        formantR.setFormant (formant);
    }

    const auto mode = static_cast<Phraze::Mode> (settings.mode.load());
    const double modeMaxSamples = Phraze::modeMaxSeconds (mode) * hostSampleRate;
    const double glideMs = (double) settings.glideMs.load();
    const double glideSamples = glideMs * hostSampleRate / 1000.0;
    const double glideAlpha = glideSamples > 0.0
        ? 1.0 - std::exp (-1.0 / glideSamples) : 1.0;

    const auto& buffer = *currentSound->sample;
    const int numChannels = buffer.getNumChannels();
    // Loaded once per block: the trim is atomic (the waveform can
    // move it from the message thread), so a change mid-block
    // takes effect on the next block.
    const int trimEnd = currentSound->getTrimEndSamples();
    const int lastIndex = buffer.getNumSamples() - 1;
    const double totalSamples = (double) buffer.getNumSamples();

    // How many outputs this voice will produce in total: the
    // shorter of the trim length and the mode max, both in host
    // (output) samples. The played length is therefore the trim
    // length regardless of pitch — an octave up is the same
    // length as the root, and a chord's tones end together.
    // Recomputed each block from the CURRENT trim end: the trim
    // can move while a note is held (waveform handles), and the
    // voice must stop at the new end, not the length it started
    // with.
    const double curTrimLenHost = (double) (trimEnd - noteTrimStartSamples)
                                * hostSampleRate / currentSound->sourceSampleRate;
    const int maxOutputs = (int) std::min (juce::jmax (0.0, curTrimLenHost), modeMaxSamples);
    // 5 ms fade-out over the last outputs, so a chop cut
    // mid-waveform does not click. The trim region used to be
    // baked into the stored sample with fades at both ends; the
    // stored sample is now the full file, so the fade has to
    // happen here. The start is covered by the ADSR attack.
    const double endFadeSamples = 0.005 * hostSampleRate;

    // Scratch buffers for the shifter, grown only when the host
    // block grows, so the audio thread does not allocate per
    // block.
    if ((int) inL.size() < numSamples)
    {
        inL.resize ((size_t) numSamples);
        inR.resize ((size_t) numSamples);
        outL.resize ((size_t) numSamples);
        outR.resize ((size_t) numSamples);
    }

    int produced = 0; // outputs written this call
    while (produced < numSamples)
    {
        if (! noteIsOn && ! adsr.isActive())
        {
            finishVoice();
            return;
        }

        const int remainingOutputs = maxOutputs - samplesPlayed;
        if (remainingOutputs <= 0)
        {
            // One-shot: the trim or the mode's time is up.
            lastShift = currentShift;
            hasLastShift = true;
            finishVoice();
            return;
        }

        // Glide slew toward the target shift (semitones). The
        // shifter applies it at its spectrum boundaries, so a
        // glide moves in ~40 ms steps — fine for this knob
        // (default 0, off).
        const double target = getTargetShift();
        if (glideAlpha >= 1.0)
            currentShift = target;
        else
            currentShift += (target - currentShift) * glideAlpha;
        shifter->setShift (currentShift);

        const int chunk = juce::jmin (numSamples - produced, remainingOutputs);

        // Feed the shifter the next chunk of source at the
        // natural rate. Past the trim end we feed zeros, so the
        // shifter flushes its tail and the last outputs are
        // produced (its output lags its input by its latency).
        for (int i = 0; i < chunk; ++i)
        {
            if (sourcePosition < (double) trimEnd)
            {
                const int index = (int) sourcePosition;
                const float frac = (float) (sourcePosition - (double) index);
                const int index2 = juce::jmin (index + 1, lastIndex);
                inL[(size_t) i] = buffer.getSample (0, index) * (1.0f - frac)
                                 + buffer.getSample (0, index2) * frac;
                const int ch = numChannels > 1 ? 1 : 0;
                inR[(size_t) i] = buffer.getSample (ch, index) * (1.0f - frac)
                                 + buffer.getSample (ch, index2) * frac;
                sourcePosition += naturalRatio;
            }
            else
            {
                inL[(size_t) i] = 0.0f;
                inR[(size_t) i] = 0.0f;
            }
        }

        const float* inCh[2] = { inL.data(), inR.data() };
        float* outCh[2] = { outL.data(), outR.data() };
        shifter->process (inCh, chunk, outCh);

        for (int i = 0; i < chunk; ++i)
        {
            const float env = adsr.getNextSample();
            const double remainingToEnd = (double) (remainingOutputs - i);
            const float endFade = remainingToEnd < endFadeSamples
                ? (float) juce::jlimit (0.0, 1.0, remainingToEnd / endFadeSamples) : 1.0f;
            const float gain = env * velocity * endFade;

            if (outputBuffer.getNumChannels() > 0)
            {
                const float out0 = formantEnabled
                    ? formantL.processSample (outL[(size_t) i] * gain, 0)
                    : outL[(size_t) i] * gain;
                outputBuffer.addSample (0, startSample + produced + i, out0);
            }

            if (outputBuffer.getNumChannels() > 1)
            {
                const float out1 = formantEnabled
                    ? formantR.processSample (outR[(size_t) i] * gain, 1)
                    : outR[(size_t) i] * gain;
                outputBuffer.addSample (1, startSample + produced + i, out1);
            }
        }

        produced += chunk;
        samplesPlayed += chunk;
    }

    lastShift = currentShift;
    hasLastShift = true;

    // Playback position for the editor's waveform display, as a
    // fraction of the FULL sample (the waveform shows the whole
    // file, so the line moves inside the trim region). The
    // audible position is the output position (samplesPlayed),
    // mapped back to source samples at the natural rate — the
    // shifter's latency means the input position runs ahead of
    // what is heard.
    if (currentSound != nullptr && currentSound->sample != nullptr)
    {
        const double audibleSource = (double) currentSound->getTrimStartSamples()
                                   + (double) samplesPlayed * naturalRatio;
        playheadFraction.store (totalSamples > 0.0
            ? (float) juce::jlimit (0.0, 1.0, audibleSource / totalSamples)
            : 0.0f);
    }

    if (! noteIsOn && ! adsr.isActive())
        finishVoice();
}
