#include "PluginProcessor.h"
#include "PluginEditor.h"

//======================================================================
// Helpers

static float dbToGain (float db)
{
    return db <= -59.9f ? 0.0f : juce::Decibels::decibelsToGain (db);
}

static const juce::StringArray& reverbTypeNames()
{
    static const juce::StringArray names { "Hall", "Room", "Plate" };
    return names;
}

const std::vector<std::pair<juce::String, double>>& PhrazeAudioProcessor::getDelayTimes()
{
    // Note value -> beats (1/4 = 1 beat).
    static const std::vector<std::pair<juce::String, double>> times =
    {
        { "1/32", 0.125 }, { "1/16", 0.25 },
        { "1/16 Triplet", 0.25 * 2.0 / 3.0 }, { "1/16 Dotted", 0.375 },
        { "1/8", 0.5 }, { "1/8 Triplet", 0.5 * 2.0 / 3.0 }, { "1/8 Dotted", 0.75 },
        { "1/4", 1.0 }, { "1/4 Triplet", 2.0 / 3.0 }, { "1/4 Dotted", 1.5 },
        { "1/2", 2.0 }, { "1/2 Dotted", 3.0 }, { "1/1", 4.0 }
    };
    return times;
}

static int delayTimeIndexForName (const juce::String& name)
{
    const auto& times = PhrazeAudioProcessor::getDelayTimes();
    for (int i = 0; i < (int) times.size(); ++i)
        if (times[(size_t) i].first == name)
            return i;
    return 9; // "1/4 Dotted"
}

static juce::StringArray delayTimeNames()
{
    juce::StringArray names;
    for (const auto& t : PhrazeAudioProcessor::getDelayTimes())
        names.add (t.first);
    return names;
}

//======================================================================
// Construction

std::unique_ptr<juce::PropertiesFile> PhrazeAudioProcessor::createPropertiesFile()
{
    const auto dir = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                         .getChildFile ("PHRAZE");
    dir.createDirectory();
    return std::make_unique<juce::PropertiesFile> (
        dir.getChildFile ("PHRAZE.settings"),
        juce::PropertiesFile::Options()); // default storage format is storeAsXML
}

PhrazeAudioProcessor::PhrazeAudioProcessor()
    : AudioProcessor (BusesProperties()
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "Parameters", createParameterLayout()),
      properties (createPropertiesFile()),
      soundbank (properties.get()),
      presets (soundbank)
{
    for (int i = 0; i < 16; ++i)
    {
        voiceSynth.addVoice (new PhrazeVoice (voiceSettings, true));  // formant path
        drySynth.addVoice (new PhrazeVoice (voiceSettings, false));   // raw sample path
    }

    // Keep VoiceSettings and the current Key in sync with the
    // parameters (GUI, automation, host).
    for (const auto& id : { "attack", "release", "glide", "pitch", "transpose",
                            "tune", "formant", "mode", "key" })
        apvts.addParameterListener (id, this);

    voiceSettings.attackMs    = apvts.getRawParameterValue ("attack")->load();
    voiceSettings.releaseMs   = apvts.getRawParameterValue ("release")->load();
    voiceSettings.glideMs     = apvts.getRawParameterValue ("glide")->load();
    voiceSettings.pitchSt     = apvts.getRawParameterValue ("pitch")->load();
    voiceSettings.transposeSt = apvts.getRawParameterValue ("transpose")->load();
    voiceSettings.tuneSt      = apvts.getRawParameterValue ("tune")->load();
    voiceSettings.formant     = apvts.getRawParameterValue ("formant")->load();
    voiceSettings.mode        = (int) *apvts.getRawParameterValue ("mode");
    currentKey.store ((int) *apvts.getRawParameterValue ("key"));

    // Restore MIDI Learn bindings.
    if (properties != nullptr)
    {
        for (int cc = 0; cc < 128; ++cc)
        {
            const juce::String target = properties->getValue ("midiLearnCC" + juce::String (cc));
            if (target.isNotEmpty())
                ccMap[cc] = target;
        }
    }

    soundbank.ensureLayout();
    presets.rescan();
}

PhrazeAudioProcessor::~PhrazeAudioProcessor()
{
    preview.stop();
}

//======================================================================
// Parameter layout (SPEC.md §7.2). Defaults are the mockup values.

juce::AudioProcessorValueTreeState::ParameterLayout PhrazeAudioProcessor::createParameterLayout()
{
    using namespace juce;

    auto msText = [] (float v, int) { return String (v, v < 10.0f ? 1 : 0) + " ms"; };
    auto stText = [] (float v, int) { return String ((int) std::round (v)) + " st"; };
    auto pctText = [] (float v, int) { return String ((int) std::round (v)) + " %"; };
    auto dbText = [] (float v, int)
    {
        if (v <= -59.9f) return juce::String::fromUTF8 ("-∞ dB");
        return String (v, 1) + " dB";
    };
    auto dbFromText = [] (const String& text)
    {
        if (text.containsIgnoreCase ("inf")) return -60.0f;
        return text.getFloatValue();
    };
    auto hzText = [] (float v, int)
    {
        if (v >= 1000.0f) return String (v / 1000.0f, 1) + " kHz";
        return String ((int) v) + " Hz";
    };

    std::vector<std::unique_ptr<RangedAudioParameter>> params;

    auto addFloat = [&] (const String& id, const String& name,
                         float minV, float maxV, float def, float interval,
                         const AudioParameterFloatAttributes& attr = {})
    {
        params.push_back (std::make_unique<AudioParameterFloat> (
            ParameterID { id, 1 }, name,
            NormalisableRange<float> (minV, maxV, interval), def, attr));
    };

    addFloat ("attack", "Attack", 0.0f, 500.0f, 2.0f, 0.1f,
              AudioParameterFloatAttributes().withLabel ("ms")
                  .withStringFromValueFunction (msText));
    addFloat ("release", "Release", 10.0f, 2000.0f, 120.0f, 1.0f,
              AudioParameterFloatAttributes().withLabel ("ms")
                  .withStringFromValueFunction (msText));
    addFloat ("pitch", "Pitch", -12.0f, 12.0f, 0.0f, 1.0f,
              AudioParameterFloatAttributes().withLabel ("st")
                  .withStringFromValueFunction (stText));
    addFloat ("glide", "Glide Time", 0.0f, 500.0f, 0.0f, 1.0f,
              AudioParameterFloatAttributes().withLabel ("ms")
                  .withStringFromValueFunction (msText));
    addFloat ("transpose", "Transpose", -12.0f, 12.0f, 0.0f, 1.0f,
              AudioParameterFloatAttributes().withLabel ("st")
                  .withStringFromValueFunction (stText));
    addFloat ("formant", "Formant", -1.0f, 1.0f, 0.0f, 0.01f,
              AudioParameterFloatAttributes()
                  .withStringFromValueFunction ([] (float v, int) { return String (v, 2); }));
    addFloat ("dryLevel", "Mix Dry", -60.0f, 0.0f, 0.0f, 0.1f,
              AudioParameterFloatAttributes().withLabel ("dB")
                  .withStringFromValueFunction (dbText)
                  .withValueFromStringFunction (dbFromText));
    addFloat ("voiceLevel", "Mix Voice", -60.0f, 0.0f, 0.0f, 0.1f,
              AudioParameterFloatAttributes().withLabel ("dB")
                  .withStringFromValueFunction (dbText)
                  .withValueFromStringFunction (dbFromText));
    addFloat ("reverbLevel", "Mix Reverb", -60.0f, 0.0f, 0.0f, 0.1f,
              AudioParameterFloatAttributes().withLabel ("dB")
                  .withStringFromValueFunction (dbText)
                  .withValueFromStringFunction (dbFromText));

    params.push_back (std::make_unique<AudioParameterChoice> (
        ParameterID { "reverbType", 1 }, "Reverb Type", reverbTypeNames(), 0));

    addFloat ("reverbMix", "Reverb Mix", 0.0f, 100.0f, 50.0f, 0.5f,
              AudioParameterFloatAttributes().withLabel ("%")
                  .withStringFromValueFunction (pctText));
    addFloat ("reverbSize", "Reverb Size", 0.0f, 100.0f, 60.0f, 0.5f,
              AudioParameterFloatAttributes().withLabel ("%")
                  .withStringFromValueFunction (pctText));
    addFloat ("reverbDamping", "Reverb Damping", 0.0f, 100.0f, 50.0f, 0.5f,
              AudioParameterFloatAttributes().withLabel ("%")
                  .withStringFromValueFunction (pctText));
    addFloat ("reverbWidth", "Reverb Width", 0.0f, 100.0f, 100.0f, 0.5f,
              AudioParameterFloatAttributes().withLabel ("%")
                  .withStringFromValueFunction (pctText));

    params.push_back (std::make_unique<AudioParameterChoice> (
        ParameterID { "delayTime", 1 }, "Delay Time", delayTimeNames(), 9));

    addFloat ("delayMix", "Delay Mix", 0.0f, 100.0f, 25.0f, 0.5f,
              AudioParameterFloatAttributes().withLabel ("%")
                  .withStringFromValueFunction (pctText));
    addFloat ("delayFeedback", "Delay Feedback", 0.0f, 100.0f, 35.0f, 0.5f,
              AudioParameterFloatAttributes().withLabel ("%")
                  .withStringFromValueFunction (pctText));

    params.push_back (std::make_unique<AudioParameterBool> (
        ParameterID { "effectsOn", 1 }, "Effects Power", true));
    // Independent bypass for Reverb and Delay. The master power
    // used to be the only way to turn Delay off, which also killed
    // Reverb. Now Reverb can stay on while Delay is off (and vice
    // versa); the effective send is (effectsOn && reverbOn) and
    // (effectsOn && delayOn).
    params.push_back (std::make_unique<AudioParameterBool> (
        ParameterID { "reverbOn", 1 }, "Reverb Power", true));
    params.push_back (std::make_unique<AudioParameterBool> (
        ParameterID { "delayOn", 1 }, "Delay Power", true));

    addFloat ("gain", "Gain", -60.0f, 6.0f, 0.0f, 0.1f,
              AudioParameterFloatAttributes().withLabel ("dB")
                  .withStringFromValueFunction ([] (float v, int) { return String (v, 1) + " dB"; }));
    addFloat ("pan", "Pan", -100.0f, 100.0f, 0.0f, 1.0f,
              AudioParameterFloatAttributes()
                  .withStringFromValueFunction ([] (float v, int) { return String ((int) v); }));
    addFloat ("tune", "Tune", -12.0f, 12.0f, 0.0f, 1.0f,
              AudioParameterFloatAttributes().withLabel ("st")
                  .withStringFromValueFunction (stText));
    addFloat ("filterCutoff", "Filter Cutoff", 20.0f, 20000.0f, 20000.0f, 0.0f,
              AudioParameterFloatAttributes().withLabel ("Hz")
                  .withStringFromValueFunction (hzText));

    params.push_back (std::make_unique<AudioParameterChoice> (
        ParameterID { "mode", 1 }, "Mode",
        StringArray { "Chop", "Chord", "Note" }, 0));
    params.push_back (std::make_unique<AudioParameterChoice> (
        ParameterID { "key", 1 }, "Key",
        StringArray { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }, 0));
    params.push_back (std::make_unique<AudioParameterChoice> (
        ParameterID { "scale", 1 }, "Scale Lock",
        StringArray { "Chromatic", "Major", "Minor" }, 0));

    return { params.begin(), params.end() };
}

void PhrazeAudioProcessor::parameterChanged (const juce::String& parameterID, float newValue)
{
    // newValue is the unnormalised (natural-range) value.
    if (parameterID == "attack")    voiceSettings.attackMs = newValue;
    else if (parameterID == "release")   voiceSettings.releaseMs = newValue;
    else if (parameterID == "glide")     voiceSettings.glideMs = newValue;
    else if (parameterID == "pitch")     voiceSettings.pitchSt = newValue;
    else if (parameterID == "transpose") voiceSettings.transposeSt = newValue;
    else if (parameterID == "tune")      voiceSettings.tuneSt = newValue;
    else if (parameterID == "formant")   voiceSettings.formant = newValue;
    else if (parameterID == "mode")
    {
        voiceSettings.mode = (int) newValue;
        // Best defaults for the new mode, so the user gets the
        // best experience for that mode immediately: the
        // Attack/Release knobs jump to the mode's defaults
        // (Chop 2/120 ms, Chord 5/300 ms, Note 80/500 ms) and
        // Glide goes to 0. The knobs are attached to the
        // parameters, so setting the values moves them. This
        // works from the faceplate buttons, the TrimView mode
        // selector, and host automation. (Setting a different
        // parameter from here is safe: those handlers only update
        // atomics, and "mode" itself is not set again, so there
        // is no recursion.)
        float attackMs = 2.0f, releaseMs = 120.0f;
        Phraze::modeDefaultAttackRelease ((Phraze::Mode) (int) newValue, attackMs, releaseMs);
        setParameterValue ("attack", attackMs);
        setParameterValue ("release", releaseMs);
        setParameterValue ("glide", 0.0f);
    }
    else if (parameterID == "key")       currentKey.store ((int) newValue);
}

//======================================================================
// Audio setup

void PhrazeAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate;
    currentBlockSize = samplesPerBlock;

    voiceSynth.setCurrentPlaybackSampleRate (sampleRate);
    drySynth.setCurrentPlaybackSampleRate (sampleRate);
    preview.setSampleRate (sampleRate);

    reverb.prepare (juce::dsp::ProcessSpec { sampleRate, (uint32_t) samplesPerBlock, 2 });
    reverb.reset();

    delayBuffer.setSize (2, (int) (sampleRate * 2.0) + 1024, false, false, true);
    delayBuffer.clear();
    delayWritePos = 0;

    masterLowpass.prepare (juce::dsp::ProcessSpec { sampleRate, (uint32_t) samplesPerBlock, 2 });
    masterLowpass.reset();
    lastCutoffHz = -1.0f;

    voiceBuffer.setSize (2, samplesPerBlock, false, false, true);
    dryBuffer.setSize (2, samplesPerBlock, false, false, true);
    reverbBuffer.setSize (2, samplesPerBlock, false, false, true);
    previewBuffer.setSize (2, samplesPerBlock, false, false, true);
}

void PhrazeAudioProcessor::releaseResources()
{
}

bool PhrazeAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    // Stereo output only; this is an instrument with no audio input.
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;
    return true;
}

//======================================================================
// Audio rendering

void PhrazeAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer,
                                         juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0)
        return;

    // Tempo for the tempo-synced delay.
    if (auto* playHead = getPlayHead())
    {
        if (auto pos = playHead->getPosition())
        {
            if (auto bpmValue = pos->getBpm())
                bpm.store (*bpmValue);
        }
    }

    // Split the MIDI: vocal-zone notes (12-95) go to the synths
    // (with chord tones in Chord mode), scale-locked. GUI-keyboard
    // MIDI is merged in first.
    {
        const juce::ScopedLock lock (guiMidiLock);
        midiMessages.addEvents (guiMidiBuffer, 0, -1, 0);
        guiMidiBuffer.clear();
    }
    juce::MidiBuffer synthMidi;
    handleMidi (midiMessages, synthMidi);

    voiceBuffer.setSize (2, numSamples, false, false, true);
    dryBuffer.setSize (2, numSamples, false, false, true);
    voiceBuffer.clear();
    dryBuffer.clear();

    voiceSynth.renderNextBlock (voiceBuffer, synthMidi, 0, numSamples);
    drySynth.renderNextBlock (dryBuffer, synthMidi, 0, numSamples);

    buffer.clear();

    // Voice bus (the processed vocal path).
    const float voiceTarget = dbToGain (*apvts.getRawParameterValue ("voiceLevel"));
    voiceBuffer.applyGainRamp (0, numSamples, currentVoiceGain, voiceTarget);
    currentVoiceGain = voiceTarget;
    buffer.addFrom (0, 0, voiceBuffer, 0, 0, numSamples);
    buffer.addFrom (1, 0, voiceBuffer, 1, 0, numSamples);

    // Dry bus (the raw sample, no formant).
    const float dryTarget = dbToGain (*apvts.getRawParameterValue ("dryLevel"));
    dryBuffer.applyGainRamp (0, numSamples, currentDryGain, dryTarget);
    currentDryGain = dryTarget;
    buffer.addFrom (0, 0, dryBuffer, 0, 0, numSamples);
    buffer.addFrom (1, 0, dryBuffer, 1, 0, numSamples);

    const bool effectsOn = *apvts.getRawParameterValue ("effectsOn") > 0.5f;
    const bool reverbOn = *apvts.getRawParameterValue ("reverbOn") > 0.5f;

    // Reverb send: the voice bus through the reverb, mixed back at
    // the Mix Reverb slider level. Active only when the master
    // Effects power AND the Reverb power are both on.
    const float reverbTarget = (effectsOn && reverbOn) ? dbToGain (*apvts.getRawParameterValue ("reverbLevel")) : 0.0f;
    if (reverbTarget > 0.0f || currentReverbGain > 0.001f)
    {
        reverbBuffer.makeCopyOf (voiceBuffer);
        updateReverbParameters();
        juce::dsp::AudioBlock<float> block (reverbBuffer);
        juce::dsp::ProcessContextReplacing<float> context (block);
        reverb.process (context);
        reverbBuffer.applyGainRamp (0, numSamples, currentReverbGain, reverbTarget);
        currentReverbGain = reverbTarget;
        buffer.addFrom (0, 0, reverbBuffer, 0, 0, numSamples);
        buffer.addFrom (1, 0, reverbBuffer, 1, 0, numSamples);
    }
    else
    {
        currentReverbGain = 0.0f;
    }

    // Delay send: the voice bus through a tempo-synced feedback
    // delay, mixed back at the Delay Mix level. Active only when
    // the master Effects power AND the Delay power are both on.
    const bool delayOn = *apvts.getRawParameterValue ("delayOn") > 0.5f;
    if (effectsOn && delayOn)
    {
        const double delaySec = getDelaySeconds();
        const int delaySize = delayBuffer.getNumSamples();
        const int delaySamples = (int) juce::jlimit (1.0, (double) delaySize - 1,
                                                     delaySec * currentSampleRate);
        const float feedback = *apvts.getRawParameterValue ("delayFeedback") / 100.0f;
        const float mix = *apvts.getRawParameterValue ("delayMix") / 100.0f;

        int writePos = delayWritePos;
        for (int i = 0; i < numSamples; ++i)
        {
            const int readPos = (writePos - delaySamples + delaySize) % delaySize;
            for (int ch = 0; ch < 2; ++ch)
            {
                float* line = delayBuffer.getWritePointer (ch);
                const float delayed = line[readPos];
                const float input = voiceBuffer.getSample (ch, i);
                line[writePos] = input + delayed * feedback;
                buffer.addSample (ch, i, delayed * mix);
            }
            writePos = (writePos + 1) % delaySize;
        }
        delayWritePos = writePos;
    }

    // Master lowpass (filterCutoff; default 20 kHz = open).
    const float cutoff = *apvts.getRawParameterValue ("filterCutoff");
    if (cutoff != lastCutoffHz)
    {
        lastCutoffHz = cutoff;
        masterLowpass.coefficients =
            juce::dsp::IIR::Coefficients<float>::makeLowPass (currentSampleRate, cutoff);
    }
    {
        juce::dsp::AudioBlock<float> block (buffer);
        juce::dsp::ProcessContextReplacing<float> context (block);
        masterLowpass.process (context);
    }

    // Master gain and pan.
    const float gainTarget = dbToGain (*apvts.getRawParameterValue ("gain"));
    buffer.applyGainRamp (0, numSamples, currentMasterGain, gainTarget);
    currentMasterGain = gainTarget;

    const float pan = *apvts.getRawParameterValue ("pan") / 100.0f; // -1..1
    const float targetLeft = juce::jmin (1.0f, 1.0f - pan);
    const float targetRight = juce::jmin (1.0f, 1.0f + pan);
    buffer.applyGainRamp (0, 0, numSamples, currentPanLeft, targetLeft);
    buffer.applyGainRamp (1, 0, numSamples, currentPanRight, targetRight);
    currentPanLeft = targetLeft;
    currentPanRight = targetRight;

    // Trim-view preview, mixed in after the master chain.
    if (preview.active)
    {
        previewBuffer.setSize (2, numSamples, false, false, true);
        previewBuffer.clear();
        preview.render (previewBuffer, numSamples);
        buffer.addFrom (0, 0, previewBuffer, 0, 0, numSamples, 0.8f);
        buffer.addFrom (1, 0, previewBuffer, 1, 0, numSamples, 0.8f);
    }

    // Clear any channels beyond stereo.
    for (int ch = 2; ch < buffer.getNumChannels(); ++ch)
        buffer.clear (ch, 0, numSamples);
}

void PhrazeAudioProcessor::updateReverbParameters()
{
    const int type = (int) *apvts.getRawParameterValue ("reverbType");
    const float size = *apvts.getRawParameterValue ("reverbSize") / 100.0f;
    const float damping = *apvts.getRawParameterValue ("reverbDamping") / 100.0f;
    const float width = *apvts.getRawParameterValue ("reverbWidth") / 100.0f;
    const float mix = *apvts.getRawParameterValue ("reverbMix") / 100.0f;

    float roomSize = 0.5f;
    switch (type)
    {
        case 1:  roomSize = 0.10f + 0.35f * size; break; // Room
        case 2:  roomSize = 0.45f + 0.45f * size; break; // Plate
        default: roomSize = 0.25f + 0.65f * size; break; // Hall
    }

    juce::Reverb::Parameters params;
    params.roomSize = roomSize;
    params.damping = damping;
    params.wetLevel = mix;
    params.dryLevel = 0.0f; // we only want the wet signal; dry is the voice bus
    params.width = width;
    params.freezeMode = 0.0f;
    reverb.setParameters (params);
}

double PhrazeAudioProcessor::getDelaySeconds() const
{
    const int index = (int) *apvts.getRawParameterValue ("delayTime");
    const auto& times = getDelayTimes();
    const double beats = times[(size_t) juce::jlimit (0, (int) times.size() - 1, index)].second;
    return beats * 60.0 / juce::jmax (20.0, bpm.load());
}

//======================================================================
// MIDI routing

void PhrazeAudioProcessor::handleMidi (const juce::MidiBuffer& midi, juce::MidiBuffer& synthMidi)
{
    const auto mode = static_cast<Phraze::Mode> (voiceSettings.mode.load());

    // Choke: in Chop and Chord modes a new chop/chord replaces the
    // previous one instead of layering on top of it. Spamming keys
    // used to stack up to 16 voices of the same sample, each started
    // at a different moment, so the sample was heard from many
    // different positions at once. When a new vocal note arrives,
    // stop every voice that is currently sounding (once per block,
    // before any of the new notes are added) and let the new
    // note(s) start clean. Notes in the same block (a chord's tones,
    // or keys pressed together) are all added after the choke, so
    // they sound together. Note mode stays polyphonic.
    if (mode == Phraze::Mode::Chop || mode == Phraze::Mode::Chord)
    {
        bool hasVocalNoteOn = false;
        for (const auto metadata : midi)
        {
            const auto& message = metadata.getMessage();
            if (message.isNoteOn())
            {
                const int note = message.getNoteNumber();
                if (note >= 12 && note <= 95
                    && ScaleLock::isNoteInScale (note, currentKey.load(), getCurrentScale()))
                {
                    hasVocalNoteOn = true;
                    break;
                }
            }
        }
        if (hasVocalNoteOn)
        {
            // Stop all currently sounding voices immediately (no
            // release tail) in both synths, so the new chop starts
            // clean and nothing from the previous chop leaks under
            // it. Clear the active-note display state too, so the
            // GUI keyboard does not keep showing the choked notes
            // as held.
            for (int channel = 1; channel <= 16; ++channel)
            {
                voiceSynth.allNotesOff (channel, false);
                drySynth.allNotesOff (channel, false);
            }
            activeNotesLow.store (0);
            activeNotesHigh.store (0);
            activeChords.clear();
        }
    }

    for (const auto metadata : midi)
    {
        const auto& message = metadata.getMessage();
        const int samplePosition = metadata.samplePosition;

        if (message.isNoteOn())
        {
            const int note = message.getNoteNumber();
            const int channel = message.getChannel();

            if (note >= 12 && note <= 95)
            {
                // Scale lock: MIDI notes follow the same rule as the
                // GUI keyboard. In Chromatic mode every note is in
                // scale, so nothing is filtered. Out-of-scale notes
                // make no sound. This covers FL Studio's typing
                // keyboard, the piano roll, and MIDI controllers —
                // they all arrive as identical MIDI notes, so the
                // plugin cannot tell them apart; the filter applies
                // to all of them. Note-offs are NOT filtered, so a
                // note can always be stopped even if the scale
                // changed while it was held (no stuck notes).
                if (! ScaleLock::isNoteInScale (note, currentKey.load(), getCurrentScale()))
                    continue;

                const uint64_t bit = 1ULL << (note % 64);
                if (note < 64) activeNotesLow.fetch_or (bit);
                else           activeNotesHigh.fetch_or (bit);

                synthMidi.addEvent (message, samplePosition);

                if (mode == Phraze::Mode::Chord)
                {
                    const auto tones = chordTonesFor (note);
                    activeChords[note] = tones;
                    for (int tone : tones)
                    {
                        synthMidi.addEvent (juce::MidiMessage::noteOn (
                            channel, tone, message.getFloatVelocity()), samplePosition);
                        const uint64_t toneBit = 1ULL << (tone % 64);
                        if (tone < 64) activeNotesLow.fetch_or (toneBit);
                        else           activeNotesHigh.fetch_or (toneBit);
                    }
                }
            }
            // Notes outside 12-95 do nothing.
        }
        else if (message.isNoteOff())
        {
            const int note = message.getNoteNumber();
            if (note >= 12 && note <= 95)
            {
                const uint64_t bit = 1ULL << (note % 64);
                if (note < 64) activeNotesLow.fetch_and (~bit);
                else           activeNotesHigh.fetch_and (~bit);

                synthMidi.addEvent (message, samplePosition);

                auto it = activeChords.find (note);
                if (it != activeChords.end())
                {
                    for (int tone : it->second)
                    {
                        synthMidi.addEvent (juce::MidiMessage::noteOff (
                            message.getChannel(), tone, message.getFloatVelocity()),
                            samplePosition);
                        const uint64_t toneBit = 1ULL << (tone % 64);
                        if (tone < 64) activeNotesLow.fetch_and (~toneBit);
                        else           activeNotesHigh.fetch_and (~toneBit);
                    }
                    activeChords.erase (it);
                }
            }
        }
        else if (message.isController())
        {
            handleController (message);
        }
        else if (message.isAllNotesOff() || message.isAllSoundOff())
        {
            synthMidi.addEvent (message, samplePosition);
            activeNotesLow.store (0);
            activeNotesHigh.store (0);
            activeChords.clear();
        }
    }
}

std::vector<int> PhrazeAudioProcessor::chordTonesFor (int midiNote) const
{
    const int key = currentKey.load();
    const auto scale = getCurrentScale();
    std::vector<int> intervals;

    if (scale == ScaleLock::Scale::Chromatic
        || ScaleLock::scaleDegree (midiNote, key, scale) < 0)
    {
        // Chromatic, or a note outside the scale: a major triad
        // (the working default — the exact chord voicings are to
        // be confirmed against the user's presets, SPEC.md §6).
        // Triad only: the 7th was dropped because it made chords
        // sound out of tune. A 7th stacks a fourth copy of the
        // vocal a major 7th (11 semitones) above the root — one
        // semitone below the octave — and its harmonics beat
        // against the root's harmonics, which reads as
        // out-of-tune on a vocal chop. A plain triad stays clean.
        intervals = { 4, 7 };
    }
    else
    {
        // Diatonic triad: 3rd and 5th by scale degree. The 7th
        // is left out for the same reason as above.
        intervals = {
            ScaleLock::semitonesToDegreeAbove (midiNote, key, scale, 2), // 3rd
            ScaleLock::semitonesToDegreeAbove (midiNote, key, scale, 4)  // 5th
        };
    }

    std::vector<int> tones;
    for (int interval : intervals)
    {
        const int tone = midiNote + interval;
        if (tone >= 12 && tone <= 95 && tone != midiNote)
            tones.push_back (tone);
    }
    return tones;
}

void PhrazeAudioProcessor::handleController (const juce::MidiMessage& message)
{
    const int cc = message.getControllerNumber();
    const float normalised = (float) message.getControllerValue() / 127.0f;

    if (midiLearnArmed.load() && midiLearnTarget.isNotEmpty())
    {
        {
            const juce::ScopedLock lock (ccMapLock);
            ccMap[cc] = midiLearnTarget;
        }
        if (properties != nullptr)
        {
            properties->setValue ("midiLearnCC" + juce::String (cc), midiLearnTarget);
            properties->saveIfNeeded();
        }
        setStatusMessage ("MIDI Learn: CC " + juce::String (cc) + " controls " + midiLearnTarget);
        midiLearnArmed.store (false);
        midiLearnTarget.clear();
        return;
    }

    juce::String paramId;
    {
        const juce::ScopedLock lock (ccMapLock);
        auto it = ccMap.find (cc);
        if (it != ccMap.end())
            paramId = it->second;
    }

    if (paramId.isNotEmpty())
    {
        if (auto* param = apvts.getParameter (paramId))
            param->setValueNotifyingHost (normalised);
    }
}

ScaleLock::Scale PhrazeAudioProcessor::getCurrentScale() const
{
    const int index = (int) *apvts.getRawParameterValue ("scale");
    switch (index)
    {
        case 1:  return ScaleLock::Scale::Major;
        case 2:  return ScaleLock::Scale::Minor;
        default: return ScaleLock::Scale::Chromatic;
    }
}

double PhrazeAudioProcessor::getPlaybackFraction() const
{
    // The first playing voice wins; the voice and dry synths play
    // the same sample in lockstep, so either will do. -1 when
    // nothing is playing. The voices are a fixed array (created
    // at startup), so reading them from the message thread is
    // safe; the fraction itself is an atomic.
    for (int i = 0; i < voiceSynth.getNumVoices(); ++i)
    {
        if (auto* voice = dynamic_cast<PhrazeVoice*> (voiceSynth.getVoice (i)))
        {
            const float f = voice->getPlayheadFraction();
            if (f >= 0.0f)
                return (double) f;
        }
    }
    return -1.0;
}

void PhrazeAudioProcessor::setActiveSound (std::shared_ptr<const juce::AudioBuffer<float>> buffer,
                                           double sampleRate, int rootNote,
                                           double trimStartSec, double trimEndSec)
{
    // Stop the audio callback while the sounds are swapped, so no
    // voice can render from a deleted sound.
    suspendProcessing (true);
    for (int ch = 1; ch <= 16; ++ch)
    {
        voiceSynth.allNotesOff (ch, false);
        drySynth.allNotesOff (ch, false);
    }
    voiceSynth.clearSounds();
    drySynth.clearSounds();

    activeSample = buffer;
    activeSampleRate = sampleRate;
    voiceSettings.rootNote.store (rootNote);

    if (buffer != nullptr && buffer->getNumSamples() > 0)
    {
        voiceSynth.addSound (new PhrazeSound (buffer, sampleRate, rootNote, trimStartSec, trimEndSec));
        drySynth.addSound (new PhrazeSound (buffer, sampleRate, rootNote, trimStartSec, trimEndSec));
    }

    suspendProcessing (false);
}

//======================================================================
// Presets and import

void PhrazeAudioProcessor::setParameterValue (const juce::String& id, float value)
{
    if (auto* param = apvts.getParameter (id))
        param->setValueNotifyingHost (param->getNormalisableRange().convertTo0to1 (value));
}

void PhrazeAudioProcessor::setChoiceParameter (const juce::String& id, int index)
{
    if (auto* param = apvts.getParameter (id))
    {
        const int maxIndex = (int) param->getNormalisableRange().end;
        param->setValueNotifyingHost (
            param->getNormalisableRange().convertTo0to1 ((float) juce::jlimit (0, maxIndex, index)));
    }
}

void PhrazeAudioProcessor::applyPreset (const Phraze::Preset& preset)
{
    currentPreset = preset;

    setParameterValue ("attack", preset.attackMs);
    setParameterValue ("release", preset.releaseMs);
    setParameterValue ("pitch", preset.pitchSt);
    setParameterValue ("glide", preset.glideMs);
    setParameterValue ("transpose", preset.transposeSt);
    setParameterValue ("formant", preset.formant);
    setParameterValue ("dryLevel", preset.dryDb);
    setParameterValue ("voiceLevel", preset.voiceDb);
    setParameterValue ("reverbLevel", preset.reverbDb);
    setChoiceParameter ("reverbType", reverbTypeNames().indexOf (preset.reverbType));
    setParameterValue ("reverbMix", preset.reverbMix * 100.0f);
    setParameterValue ("reverbSize", preset.reverbSize * 100.0f);
    setParameterValue ("reverbDamping", preset.reverbDamping * 100.0f);
    setParameterValue ("reverbWidth", preset.reverbWidth * 100.0f);
    setChoiceParameter ("delayTime", delayTimeIndexForName (preset.delayTime));
    setParameterValue ("delayMix", preset.delayMix * 100.0f);
    setParameterValue ("delayFeedback", preset.delayFeedback * 100.0f);
    setParameterValue ("effectsOn", preset.effectsOn ? 1.0f : 0.0f);
    setParameterValue ("reverbOn", preset.reverbOn ? 1.0f : 0.0f);
    setParameterValue ("delayOn", preset.delayOn ? 1.0f : 0.0f);
    setParameterValue ("gain", preset.gainDb);
    setParameterValue ("pan", preset.pan);
    setParameterValue ("tune", preset.tune);
    setChoiceParameter ("mode", (int) preset.mode);
    setChoiceParameter ("key", preset.key);
    setChoiceParameter ("scale", (int) preset.scale);

    voiceSettings.rootNote.store (preset.rootNote);

    if (preset.sample.isNotEmpty())
    {
        const auto* entry = presets.getCurrentEntry();
        const juce::File sampleFile = soundbank.resolveSample (
            preset.sample, entry != nullptr ? entry->file : juce::File());

        if (sampleFile.existsAsFile())
        {
            auto load = SampleImporter::loadFile (sampleFile);
            if (load.ok)
            {
                const double trimEnd = preset.trimEndSec > 0.0 ? preset.trimEndSec : load.lengthSec;
                auto buffer = std::make_shared<const juce::AudioBuffer<float>> (std::move (load.buffer));
                setActiveSound (buffer, load.sourceSampleRate, preset.rootNote,
                                preset.trimStartSec, trimEnd);
                setStatusMessage ("Ready");
                return;
            }

            setActiveSound (nullptr, 44100.0, preset.rootNote, 0.0, 0.0);
            setStatusMessage ("Could not load sample: " + load.error);
            return;
        }

        setActiveSound (nullptr, 44100.0, preset.rootNote, 0.0, 0.0);
        setStatusMessage ("Sample missing: " + juce::File (preset.sample).getFileName()
                          + juce::String::fromUTF8 (" — locate it or re-import."));
        return;
    }

    setActiveSound (nullptr, 44100.0, preset.rootNote, 0.0, 0.0);
}

void PhrazeAudioProcessor::loadPresetAtIndex (int index)
{
    Phraze::Preset preset;
    if (! presets.loadPreset (index, preset))
        return;

    presets.selectPresetByFile (presets.getEntries()[(size_t) index].file);
    applyPreset (preset);
}

Phraze::Preset PhrazeAudioProcessor::getCurrentPreset() const
{
    Phraze::Preset preset = currentPreset;

    // The live knob values win over the stored preset values.
    preset.attackMs    = *apvts.getRawParameterValue ("attack");
    preset.releaseMs   = *apvts.getRawParameterValue ("release");
    preset.pitchSt     = *apvts.getRawParameterValue ("pitch");
    preset.glideMs     = *apvts.getRawParameterValue ("glide");
    preset.transposeSt = *apvts.getRawParameterValue ("transpose");
    preset.formant     = *apvts.getRawParameterValue ("formant");
    preset.dryDb       = *apvts.getRawParameterValue ("dryLevel");
    preset.voiceDb     = *apvts.getRawParameterValue ("voiceLevel");
    preset.reverbDb    = *apvts.getRawParameterValue ("reverbLevel");
    preset.reverbType  = reverbTypeNames()[(int) *apvts.getRawParameterValue ("reverbType")];
    preset.reverbMix     = *apvts.getRawParameterValue ("reverbMix") / 100.0f;
    preset.reverbSize    = *apvts.getRawParameterValue ("reverbSize") / 100.0f;
    preset.reverbDamping = *apvts.getRawParameterValue ("reverbDamping") / 100.0f;
    preset.reverbWidth   = *apvts.getRawParameterValue ("reverbWidth") / 100.0f;
    preset.delayTime     = getDelayTimes()[(size_t) (int) *apvts.getRawParameterValue ("delayTime")].first;
    preset.delayMix      = *apvts.getRawParameterValue ("delayMix") / 100.0f;
    preset.delayFeedback = *apvts.getRawParameterValue ("delayFeedback") / 100.0f;
    preset.effectsOn     = *apvts.getRawParameterValue ("effectsOn") > 0.5f;
    preset.reverbOn      = *apvts.getRawParameterValue ("reverbOn") > 0.5f;
    preset.delayOn       = *apvts.getRawParameterValue ("delayOn") > 0.5f;
    preset.gainDb        = *apvts.getRawParameterValue ("gain");
    preset.pan           = *apvts.getRawParameterValue ("pan");
    preset.tune          = *apvts.getRawParameterValue ("tune");
    preset.mode          = static_cast<Phraze::Mode> ((int) *apvts.getRawParameterValue ("mode"));
    preset.key           = (int) *apvts.getRawParameterValue ("key");
    preset.scale         = getCurrentScale();
    preset.rootNote      = voiceSettings.rootNote.load();
    return preset;
}

void PhrazeAudioProcessor::loadLibrarySample (const juce::File& file)
{
    auto load = SampleImporter::loadFile (file);
    if (! load.ok)
    {
        setStatusMessage ("Could not load sample: " + load.error);
        return;
    }

    const int rootNote = load.rootNoteFromFilename ? load.rootNote
                                                   : voiceSettings.rootNote.load();
    auto buffer = std::make_shared<const juce::AudioBuffer<float>> (std::move (load.buffer));
    setActiveSound (buffer, load.sourceSampleRate, rootNote, 0.0, load.lengthSec);

    currentPreset.sample = "samples/" + file.getFileName();
    currentPreset.rootNote = rootNote;
    setStatusMessage ("Loaded " + file.getFileName());
}

SampleImporter::LoadResult PhrazeAudioProcessor::beginImport (const juce::File& file)
{
    pendingImportFile = file;
    pendingImport = SampleImporter::loadFile (file);
    return pendingImport;
}

bool PhrazeAudioProcessor::finishImport (double trimStartSec, double trimEndSec,
                                         Phraze::Mode mode)
{
    if (! pendingImport.ok)
        return false;

    auto region = SampleImporter::extractRegion (pendingImport.buffer,
                                                 pendingImport.sourceSampleRate,
                                                 trimStartSec, trimEndSec);

    const juce::String baseName = pendingImportFile.getFileNameWithoutExtension();
    const juce::String sampleName = soundbank.uniqueSampleFileName (
        juce::File::createLegalFileName (baseName) + ".wav");
    const juce::File sampleFile = soundbank.writeSampleWav (
        sampleName, region, pendingImport.sourceSampleRate);

    if (sampleFile == juce::File())
    {
        setStatusMessage ("Could not save the sample to the soundbank.");
        return false;
    }

    // Unique preset name (the file name is uniquified separately).
    juce::String presetName = baseName;
    int suffix = 2;
    auto nameTaken = [&] (const juce::String& name)
    {
        for (const auto& e : presets.getEntries())
            if (e.name == name)
                return true;
        return false;
    };
    while (nameTaken (presetName))
        presetName = baseName + " " + juce::String (suffix++);

    Phraze::Preset preset = Phraze::Preset::forNewSample (
        presetName, "samples/" + sampleName, pendingImport.rootNote,
        mode, trimStartSec, trimEndSec);

    const juce::File presetFile = presets.savePreset (preset, false);
    if (presetFile == juce::File())
    {
        setStatusMessage ("Could not save the preset.");
        return false;
    }

    applyPreset (preset);
    setStatusMessage ("Imported " + sampleName);
    pendingImport = {};
    pendingImportFile = juce::File();
    return true;
}

//======================================================================
// State

void PhrazeAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    if (const auto* entry = presets.getCurrentEntry())
        state.setProperty ("presetFile", entry->file.getFullPathName(), nullptr);
    state.setProperty ("presetName", currentPreset.name, nullptr);

    std::unique_ptr<juce::XmlElement> xml (state.createXml());
    copyXmlToBinary (*xml, destData);
}

void PhrazeAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml (getXmlFromBinary (data, sizeInBytes));
    if (xml == nullptr)
        return;

    auto state = juce::ValueTree::fromXml (*xml);
    if (! state.isValid())
        return;

    const juce::String presetFile = state.getProperty ("presetFile", "").toString();
    const juce::String presetName = state.getProperty ("presetName", "").toString();

    // Load the preset first (its sample and its settings), then
    // restore the stored parameter values on top, so knob tweaks
    // made after loading the preset survive a save/reopen.
    presets.rescan();
    int index = -1;
    if (presetFile.isNotEmpty())
        index = presets.selectPresetByFile (juce::File (presetFile));
    if (index < 0 && presetName.isNotEmpty())
    {
        for (int i = 0; i < presets.getNumPresets(); ++i)
        {
            if (presets.getEntries()[(size_t) i].name == presetName)
            {
                index = i;
                break;
            }
        }
    }
    if (index >= 0)
        loadPresetAtIndex (index);

    apvts.replaceState (state);
}

//======================================================================
// MIDI Learn, status, active notes, preview

void PhrazeAudioProcessor::setMidiLearnArmed (bool armed)
{
    midiLearnArmed.store (armed);
    if (! armed)
        midiLearnTarget.clear();
}

void PhrazeAudioProcessor::setMidiLearnTarget (const juce::String& parameterID)
{
    midiLearnTarget = parameterID;
}

juce::String PhrazeAudioProcessor::getMidiLearnTarget() const
{
    return midiLearnTarget;
}

void PhrazeAudioProcessor::clearMidiLearnBindings()
{
    {
        const juce::ScopedLock lock (ccMapLock);
        ccMap.clear();
    }
    if (properties != nullptr)
    {
        for (int cc = 0; cc < 128; ++cc)
            properties->removeValue ("midiLearnCC" + juce::String (cc));
        properties->saveIfNeeded();
    }
}

juce::String PhrazeAudioProcessor::getStatusMessage() const
{
    const juce::ScopedLock lock (statusLock);
    return statusMessage;
}

void PhrazeAudioProcessor::setStatusMessage (const juce::String& message)
{
    const juce::ScopedLock lock (statusLock);
    statusMessage = message;
}

std::set<int> PhrazeAudioProcessor::getActiveNotesSnapshot() const
{
    std::set<int> notes;
    const uint64_t low = activeNotesLow.load();
    const uint64_t high = activeNotesHigh.load();
    for (int i = 0; i < 64; ++i)
    {
        if ((low >> i) & 1ULL)  notes.insert (i);
        if ((high >> i) & 1ULL) notes.insert (i + 64);
    }
    return notes;
}

void PhrazeAudioProcessor::injectMidi (const juce::MidiMessage& message)
{
    const juce::ScopedLock lock (guiMidiLock);
    guiMidiBuffer.addEvent (message, 0);
}

void PhrazeAudioProcessor::startPreview (const juce::AudioBuffer<float>& buffer,
                                         double sampleRate, double startSec,
                                         double endSec, int rootNote, Phraze::Mode mode)
{
    preview.start (buffer, sampleRate, startSec, endSec, rootNote, mode);
}

void PhrazeAudioProcessor::stopPreview()
{
    preview.stop();
}

PhrazeAudioProcessor::PreviewPlayer::PreviewPlayer()
    : voice (settings, true)
{
    settings.mode = 0;
    settings.attackMs = 2.0f;
    settings.releaseMs = 120.0f;
    settings.glideMs = 0.0f;
    settings.formant = 0.0f;
}

void PhrazeAudioProcessor::PreviewPlayer::setSampleRate (double newRate)
{
    voice.setCurrentPlaybackSampleRate (newRate);
}

void PhrazeAudioProcessor::PreviewPlayer::start (const juce::AudioBuffer<float>& buffer,
                                                 double sampleRate, double startSec,
                                                 double endSec, int rootNote, Phraze::Mode mode)
{
    stop();
    settings.mode = (int) mode; // the voice's time cap follows the TrimView mode
    auto shared = std::make_shared<const juce::AudioBuffer<float>> (buffer);
    sound = std::make_unique<PhrazeSound> (shared, sampleRate, rootNote, startSec, endSec);
    settings.rootNote = rootNote;
    voice.startNote (60, 0.9f, sound.get(), 0);
    active = true;
}

void PhrazeAudioProcessor::PreviewPlayer::stop()
{
    if (active)
    {
        voice.stopNote (0.0f, false);
        active = false;
    }
    sound.reset();
}

void PhrazeAudioProcessor::PreviewPlayer::render (juce::AudioBuffer<float>& output, int numSamples)
{
    if (! active)
        return;

    voice.renderNextBlock (output, 0, numSamples);
    // Do NOT use voice.getCurrentlyPlayingNote() here: it reads
    // the base class's currentlyPlayingNote, which is private to
    // SynthesiserVoice and only the Synthesiser (a friend) sets
    // it. This voice is standalone — no Synthesiser ever sets
    // it — so it always returns -1, and the old code killed the
    // preview after the first block (the "Play plays ~0.5 ms"
    // bug). The voice's own isPlaying() (playheadFraction, set
    // to -1 by finishVoice) is the correct end signal.
    if (! voice.isPlaying())
    {
        active = false;
        sound.reset();
    }
}

//======================================================================
// Boilerplate

const juce::String PhrazeAudioProcessor::getName() const { return "PHRAZE"; }
bool PhrazeAudioProcessor::acceptsMidi() const { return true; }
bool PhrazeAudioProcessor::producesMidi() const { return false; }
bool PhrazeAudioProcessor::isMidiEffect() const { return false; }
double PhrazeAudioProcessor::getTailLengthSeconds() const { return 2.0; }
int PhrazeAudioProcessor::getNumPrograms() { return 1; }
int PhrazeAudioProcessor::getCurrentProgram() { return 0; }
void PhrazeAudioProcessor::setCurrentProgram (int) {}
const juce::String PhrazeAudioProcessor::getProgramName (int) { return {}; }
void PhrazeAudioProcessor::changeProgramName (int, const juce::String&) {}

juce::AudioProcessorEditor* PhrazeAudioProcessor::createEditor()
{
    return new PhrazeAudioProcessorEditor (*this);
}

bool PhrazeAudioProcessor::hasEditor() const { return true; }

// This creates new instances of the plugin.
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PhrazeAudioProcessor();
}
