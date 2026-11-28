#include "PhrazeVoice.h"

PhrazeVoice::PhrazeVoice (VoiceSettings& voiceSettings, bool enableFormant)
    : settings (voiceSettings), formantEnabled (enableFormant)
{
}

bool PhrazeVoice::canPlaySound (juce::SynthesiserSound* sound)
{
    return dynamic_cast<PhrazeSound*> (sound) != nullptr;
}

void PhrazeVoice::setCurrentPlaybackSampleRate (double newRate)
{
    SynthesiserVoice::setCurrentPlaybackSampleRate (newRate);
    hostSampleRate = newRate;
    adsr.setSampleRate (newRate);
    formantL.prepare (newRate);
    formantR.prepare (newRate);
}

double PhrazeVoice::getTargetRatio() const
{
    if (currentSound == nullptr)
        return 0.0;

    const double totalShift = (double) settings.pitchSt.load()
                            + (double) settings.transposeSt.load()
                            + (double) settings.tuneSt.load();

    return std::pow (2.0, ((double) currentNote - currentSound->rootNote + totalShift) / 12.0)
         * (currentSound->sourceSampleRate / hostSampleRate);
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
    // slides from the previous note's pitch (lastRatio) to the
    // new pitch. It applies whether or not the previous note is
    // still held. With Glide at 0 (the default) the stored ratio
    // is ignored, so chops stay clean; turning the knob up gives
    // an audible slide. (An earlier fix restricted glide to a
    // true legato retrigger, which made the knob do nothing in
    // Chop mode because the choke kills the previous voice
    // first — so Glide never engaged.)
    currentSound = phrazeSound;
    currentNote = midiNoteNumber;
    velocity = newVelocity;
    noteIsOn = true;
    samplesPlayed = 0;
    sourcePosition = (double) currentSound->getTrimStartSamples();

    const double target = getTargetRatio();
    if (settings.glideMs.load() > 0.0f && lastRatio > 0.0)
        currentRatio = lastRatio;
    else
        currentRatio = target;

    updateAdsr();
    adsr.noteOn();
}

void PhrazeVoice::finishVoice()
{
    currentSound = nullptr;
    noteIsOn = false;
    playheadFraction.store (-1.0f);
    // lastRatio is deliberately NOT cleared here: Glide is a
    // portamento, and the next note slides from the pitch this
    // voice last played at. With Glide at 0 (the default) the
    // stored ratio is ignored, so there is no smear.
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
    // 5 ms fade-out as the voice approaches the trim end, so a
    // chop cut mid-waveform does not click. The trim region used
    // to be baked into the stored sample with fades at both ends;
    // the stored sample is now the full file, so the fade has to
    // happen here. The start is covered by the ADSR attack.
    const double endFadeSamples = 0.005 * currentSound->sourceSampleRate;

    for (int i = 0; i < numSamples; ++i)
    {
        if (! noteIsOn && ! adsr.isActive())
        {
            finishVoice();
            return;
        }

        if (sourcePosition >= (double) trimEnd || samplesPlayed >= modeMaxSamples)
        {
            // One-shot: the sample or the mode's time is up.
            lastRatio = currentRatio;
            finishVoice();
            return;
        }

        // Glide slew toward the target ratio.
        const double target = getTargetRatio();
        if (glideAlpha >= 1.0)
            currentRatio = target;
        else
            currentRatio += (target - currentRatio) * glideAlpha;

        // Linear-interpolated read at the current position.
        const int index = (int) sourcePosition;
        const float frac = (float) (sourcePosition - (double) index);
        const int index2 = juce::jmin (index + 1, lastIndex);

        const float env = adsr.getNextSample();
        const double remainingToTrimEnd = (double) trimEnd - sourcePosition;
        const float endFade = remainingToTrimEnd < endFadeSamples
            ? (float) juce::jlimit (0.0, 1.0, remainingToTrimEnd / endFadeSamples) : 1.0f;
        const float gain = env * velocity * endFade;

        if (outputBuffer.getNumChannels() > 0)
        {
            const float s0 = buffer.getSample (0, index) * (1.0f - frac)
                           + buffer.getSample (0, index2) * frac;
            const float out0 = formantEnabled ? formantL.processSample (s0 * gain, 0) : s0 * gain;
            outputBuffer.addSample (0, startSample + i, out0);
        }

        if (outputBuffer.getNumChannels() > 1)
        {
            const int ch = numChannels > 1 ? 1 : 0;
            const float s1 = buffer.getSample (ch, index) * (1.0f - frac)
                           + buffer.getSample (ch, index2) * frac;
            const float out1 = formantEnabled ? formantR.processSample (s1 * gain, 1) : s1 * gain;
            outputBuffer.addSample (1, startSample + i, out1);
        }

        sourcePosition += currentRatio;
        ++samplesPlayed;
    }

    lastRatio = currentRatio;

    // Playback position for the editor's waveform display, as a
    // fraction of the FULL sample (the waveform shows the whole
    // file, so the line moves inside the trim region).
    if (currentSound != nullptr && currentSound->sample != nullptr)
    {
        const double total = (double) currentSound->sample->getNumSamples();
        playheadFraction.store (total > 0.0
            ? (float) juce::jlimit (0.0, 1.0, sourcePosition / total)
            : 0.0f);
    }

    if (! noteIsOn && ! adsr.isActive())
        finishVoice();
}
