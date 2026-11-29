#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "SliceDetector.h"

//======================================================================
// Helpers

// FNV-1a 64-bit hash, as a hex string. Used as a content hash
// for the embedded sample (juce_cryptography, which has MD5, is
// not linked into this build). It only needs to detect a
// different or corrupt sample, not to resist an attacker.
static juce::String fnv1aHashHex (const void* data, size_t size)
{
    const auto* bytes = static_cast<const uint8_t*> (data);
    uint64_t hash = 14695981039346656037ULL;
    for (size_t i = 0; i < size; ++i)
    {
        hash ^= bytes[i];
        hash *= 1099511628211ULL;
    }
    char buf[17];
    std::snprintf (buf, sizeof (buf), "%016llx", (unsigned long long) hash);
    return juce::String (buf);
}

static float dbToGain (float db)
{
    return db <= -59.9f ? 0.0f : juce::Decibels::decibelsToGain (db);
}

// Preset slices (start/end seconds) as plain pairs, for
// setActiveSound and the DAW state.
static std::vector<std::pair<double, double>> slicesAsPairs (
    const std::vector<Phraze::Slice>& slices)
{
    std::vector<std::pair<double, double>> out;
    for (const auto& s : slices)
        out.emplace_back (s.startSec, s.endSec);
    return out;
}

static std::vector<Phraze::Slice> slicesFromPairs (
    const std::vector<std::pair<double, double>>& pairs)
{
    std::vector<Phraze::Slice> out;
    for (const auto& p : pairs)
        if (p.second > p.first)
            out.push_back ({ p.first, p.second });
    return out;
}

// Slices as a JSON string ("[[0.0,0.42],[0.42,0.91]]") for the
// DAW state property (a plain string is safe in the XML state).
static juce::String slicesToJson (const std::vector<std::pair<double, double>>& slices)
{
    juce::Array<juce::var> arr;
    for (const auto& p : slices)
    {
        juce::Array<juce::var> pair;
        pair.add (p.first);
        pair.add (p.second);
        arr.add (juce::var (pair));
    }
    return juce::JSON::toString (juce::var (arr), false);
}

static std::vector<std::pair<double, double>> slicesFromJson (const juce::String& json)
{
    std::vector<std::pair<double, double>> out;
    const juce::var parsed = juce::JSON::parse (json);
    if (! parsed.isArray())
        return out;
    for (const auto& item : *parsed.getArray())
    {
        if (! item.isArray() || item.getArray()->size() < 2)
            continue;
        const double s = (double) (*item.getArray())[0];
        const double e = (double) (*item.getArray())[1];
        if (e > s)
            out.emplace_back (s, e);
    }
    return out;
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
      presets (soundbank),
      lazySliceThread (*this)
{
    // 32 voices per synth: a Chord-mode triad is 3 notes per
    // key, and Note mode is fully polyphonic, so dense playing
    // can have 20+ notes sounding at once. With 16 voices the
    // oldest were stolen and the level plateaued, so chords
    // sounded choked. Idle voices cost nothing (JUCE only
    // renders active ones).
    for (int i = 0; i < 32; ++i)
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

    // Restore MIDI Learn bindings (message thread, before the
    // audio thread can run). The bindings are lock-free atomic
    // parameter indices; the audio thread reads them without
    // locking (see handleController).
    for (auto& index : ccParamIndex)
        index.store (-1);
    if (properties != nullptr)
    {
        for (int cc = 0; cc < 128; ++cc)
        {
            const juce::String target = properties->getValue ("midiLearnCC" + juce::String (cc));
            if (target.isNotEmpty())
                ccParamIndex[(size_t) cc].store (parameterIndexForId (target));
        }
    }

    soundbank.ensureLayout();
    presets.rescan();

    // Lazy-slice worker: sits idle in wait() until a preset
    // selection queues a detection job.
    lazySliceThread.startThread();
}

PhrazeAudioProcessor::~PhrazeAudioProcessor()
{
    // Stop the lazy-slice worker first: it only touches its own
    // job/result slots and triggerAsyncUpdate, but it must not
    // run while the processor (or the AsyncUpdater base) is being
    // destroyed.
    lazySliceThread.signalThreadShouldExit();
    lazySliceThread.notify();
    lazySliceThread.waitForThreadToExit (2000);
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
    addFloat ("reverbLevel", "Mix Reverb", -60.0f, 0.0f, -12.0f, 0.1f,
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
        // Only the mode itself is updated here. The mode's best
        // Attack/Release defaults + Glide 0 are applied ONLY from
        // the UI mode buttons (applyModeDefaults), never from this
        // listener — otherwise a preset load (applyPreset sets
        // mode), a project reload (replaceState sets mode after
        // attack), or host automation of mode would clobber the
        // preset's and the user's own attack/release/glide.
        voiceSettings.mode = (int) newValue;
    }
    else if (parameterID == "key")       currentKey.store ((int) newValue);
}

// Called ONLY by the editor's Mode buttons. Sets the mode and
// applies that mode's best Attack/Release defaults + Glide 0,
// so the user gets the best experience for that mode
// immediately. The knobs are attached to the parameters, so
// setting the values moves them. This is deliberately NOT done
// in parameterChanged for "mode": a preset load, a project
// reload, or host automation of mode must not clobber the
// preset's or the user's own values.
void PhrazeAudioProcessor::applyModeDefaults (int modeIndex)
{
    modeIndex = juce::jlimit (0, 2, modeIndex);
    setChoiceParameter ("mode", modeIndex);
    float attackMs = 2.0f, releaseMs = 120.0f;
    Phraze::modeDefaultAttackRelease ((Phraze::Mode) modeIndex, attackMs, releaseMs);
    setParameterValue ("attack", attackMs);
    setParameterValue ("release", releaseMs);
    setParameterValue ("glide", 0.0f);
    // The trim cannot outlive the new mode's max: shrink it from
    // the end (the same clamp the Trim dialog applies on a mode
    // switch). A Note trim of 8 s becomes 2 s in Chop. The mode
    // is stored explicitly first, so the clamp uses the new mode
    // even if the parameter listener has not run yet.
    voiceSettings.mode.store (modeIndex);
    double start = 0.0, end = 0.0;
    {
        const juce::ScopedLock lock (stateLock);
        start = activeTrimStartSec;
        end = activeTrimEndSec;
    }
    setTrimRegion (start, end);
}

int PhrazeAudioProcessor::parameterIndexForId (const juce::String& id) const
{
    const auto& params = getParameters();
    for (int i = 0; i < params.size(); ++i)
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (params[i]))
            if (ranged->getParameterID() == id)
                return i;
    return -1;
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

    // The delay buffer covers 4 beats at the 20 BPM floor: 4 beats
    // * 60 s / 20 BPM = 12 s. The old 2 s buffer only fit 1/1 at
    // 120 BPM; below that (and for 1/2 dotted below 90 BPM) the
    // time was silently clamped.
    delayBuffer.setSize (2, (int) (sampleRate * 12.0) + 1024, false, false, true);
    delayBuffer.clear();
    delayWritePos = 0;
    smoothedDelaySamples = 0.0;
    delayWasActive = false;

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
            {
                bpm.store (*bpmValue);
                hostBpmValid.store (true);
            }
        }
    }

    // Trim-view preview commands (start/stop enqueued on the
    // message thread) are applied on the audio thread, before
    // any rendering.
    preview.processCommands();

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
    // The delay time is smoothed (~20 ms time constant) and the
    // read is fractionally interpolated, so changing the time or
    // the tempo does not click. Feedback is capped at 95% (100%
    // would ring forever). When the delay is bypassed the buffer
    // is cleared, so toggling it back on does not replay stale
    // audio.
    const bool delayOn = *apvts.getRawParameterValue ("delayOn") > 0.5f;
    const bool delayActive = effectsOn && delayOn;
    const double targetDelaySamples = getDelaySeconds() * currentSampleRate;
    const double smoothCoeff = 1.0 - std::exp (-(double) numSamples / (0.02 * currentSampleRate));
    if (smoothedDelaySamples <= 0.0)
        smoothedDelaySamples = targetDelaySamples;
    else
        smoothedDelaySamples += (targetDelaySamples - smoothedDelaySamples) * smoothCoeff;

    if (! delayActive)
    {
        if (delayWasActive)
        {
            delayBuffer.clear();
            delayWritePos = 0;
            smoothedDelaySamples = targetDelaySamples;
        }
        delayWasActive = false;
    }
    else
    {
        delayWasActive = true;
        const int delaySize = delayBuffer.getNumSamples();
        const float feedback = juce::jmin (0.95f,
            *apvts.getRawParameterValue ("delayFeedback") / 100.0f);
        const float mix = *apvts.getRawParameterValue ("delayMix") / 100.0f;

        float* line0 = delayBuffer.getWritePointer (0);
        float* line1 = delayBuffer.getWritePointer (1);
        int writePos = delayWritePos;
        for (int i = 0; i < numSamples; ++i)
        {
            double readPosF = (double) writePos - smoothedDelaySamples;
            while (readPosF < 0.0)
                readPosF += (double) delaySize;
            const int r0 = (int) readPosF;
            const int r1 = (r0 + 1) % delaySize;
            const float frac = (float) (readPosF - (double) r0);
            const float d0 = line0[r0] * (1.0f - frac) + line0[r1] * frac;
            const float d1 = line1[r0] * (1.0f - frac) + line1[r1] * frac;
            const float in0 = voiceBuffer.getSample (0, i);
            const float in1 = voiceBuffer.getSample (1, i);
            line0[writePos] = in0 + d0 * feedback;
            line1[writePos] = in1 + d1 * feedback;
            buffer.addSample (0, i, d0 * mix);
            buffer.addSample (1, i, d1 * mix);
            if (++writePos >= delaySize)
                writePos = 0;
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
    if (preview.isActive())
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
    // used to stack up to 32 voices of the same sample, each started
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
            chokeAllVoices();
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

                incrementNoteCount (note);

                synthMidi.addEvent (message, samplePosition);

                if (mode == Phraze::Mode::Chord)
                {
                    const auto tones = chordTonesFor (note);
                    activeChords[note] = tones;
                    for (int tone : tones)
                    {
                        synthMidi.addEvent (juce::MidiMessage::noteOn (
                            channel, tone, message.getFloatVelocity()), samplePosition);
                        incrementNoteCount (tone);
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
                decrementNoteCount (note);

                synthMidi.addEvent (message, samplePosition);

                auto it = activeChords.find (note);
                if (it != activeChords.end())
                {
                    for (int tone : it->second)
                    {
                        synthMidi.addEvent (juce::MidiMessage::noteOff (
                            message.getChannel(), tone, message.getFloatVelocity()),
                            samplePosition);
                        decrementNoteCount (tone);
                    }
                    activeChords.erase (it);
                }
            }
        }
        else if (message.isAllNotesOff() || message.isAllSoundOff())
        {
            // Tested BEFORE isController(): isController() is true
            // for every CC, including CC 123 (All Notes Off) and
            // CC 120 (All Sound Off), so this branch used to be
            // dead code and a host panic / transport stop left
            // stuck notes. All Notes Off releases every voice
            // (the synths handle the message with a tail); All
            // Sound Off silences everything immediately.
            const int channel = message.getChannel();
            if (message.isAllSoundOff())
            {
                voiceSynth.allNotesOff (channel, false);
                drySynth.allNotesOff (channel, false);
            }
            else
            {
                synthMidi.addEvent (message, samplePosition);
            }
            clearNoteCounts();
            activeChords.clear();
        }
        else if (message.isController())
        {
            handleController (message);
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

void PhrazeAudioProcessor::incrementNoteCount (int note)
{
    if (note < 0 || note > 127)
        return;
    auto& count = activeNoteCounts[(size_t) note];
    if (count.load() < 255)
        count.fetch_add (1);
}

void PhrazeAudioProcessor::decrementNoteCount (int note)
{
    if (note < 0 || note > 127)
        return;
    auto& count = activeNoteCounts[(size_t) note];
    // Guard against underflow: a note-off can arrive for a note
    // whose count was already cleared by the choke or by All
    // Notes Off. Only the audio thread mutates the counts, so
    // this load-then-subtract cannot race with another writer.
    if (count.load() > 0)
        count.fetch_sub (1);
}

void PhrazeAudioProcessor::clearNoteCounts()
{
    for (auto& count : activeNoteCounts)
        count.store (0);
}

//======================================================================
// Voice choke (Chop/Chord mode: a new key press cuts off everything
// currently sounding).

void PhrazeAudioProcessor::chokeAllVoices()
{
    for (int channel = 1; channel <= 16; ++channel)
    {
        voiceSynth.allNotesOff (channel, false);
        drySynth.allNotesOff (channel, false);
    }
    clearNoteCounts();
    activeChords.clear();
}

void PhrazeAudioProcessor::handleController (const juce::MidiMessage& message)
{
    const int cc = message.getControllerNumber();
    const float normalised = (float) message.getControllerValue() / 127.0f;

    if (midiLearnArmed.load())
    {
        // Learning: only enqueue the CC number. The binding, the
        // file I/O and the status text happen on the message
        // thread in processMidiLearnQueue(). No lock, no file I/O
        // and no String work on the audio thread.
        int start1 = 0, start2 = 0, blockSize1 = 0, blockSize2 = 0;
        learnFifo.prepareToWrite (1, start1, blockSize1, start2, blockSize2);
        if (blockSize1 > 0)
        {
            learnQueue[start1] = cc;
            learnFifo.finishedWrite (1);
        }
        // (If the queue is full the CC is dropped; the user just
        // moves the controller again.)
        return;
    }

    // A bound CC drives its parameter. The binding is a lock-free
    // atomic index into the parameter list, so this read needs no
    // lock.
    const int paramIndex = (cc >= 0 && cc < 128) ? ccParamIndex[(size_t) cc].load() : -1;
    if (paramIndex >= 0)
    {
        const auto& params = getParameters();
        if (paramIndex < params.size())
            params[paramIndex]->setValueNotifyingHost (normalised);
    }
}

void PhrazeAudioProcessor::processMidiLearnQueue()
{
    // Message thread only (called by the editor timer). Binds the
    // first queued CC while learning is armed, then drains the
    // rest. All persistence and status text happens here.
    int start1 = 0, start2 = 0, blockSize1 = 0, blockSize2 = 0;
    learnFifo.prepareToRead (learnFifo.getNumReady(), start1, blockSize1, start2, blockSize2);
    auto processOne = [this] (int cc)
    {
        if (! midiLearnArmed.load() || midiLearnTarget.isEmpty())
            return;
        const int index = parameterIndexForId (midiLearnTarget);
        if (index >= 0 && cc >= 0 && cc < 128)
        {
            ccParamIndex[(size_t) cc].store (index);
            if (properties != nullptr)
            {
                properties->setValue ("midiLearnCC" + juce::String (cc), midiLearnTarget);
                properties->saveIfNeeded();
            }
            setStatusMessage ("MIDI Learn: CC " + juce::String (cc) + " controls " + midiLearnTarget);
        }
        midiLearnArmed.store (false);
        midiLearnTarget.clear();
    };
    for (int i = 0; i < blockSize1; ++i) processOne (learnQueue[start1 + i]);
    for (int i = 0; i < blockSize2; ++i) processOne (learnQueue[start2 + i]);
    learnFifo.finishedRead (blockSize1 + blockSize2);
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
                                           double trimStartSec, double trimEndSec,
                                           const std::vector<std::pair<double, double>>& slicesSec)
{
    // Record the effective trim (clamped to the buffer, the same
    // clamping PhrazeSound applies) and the sample, under the
    // state lock, so getStateInformation can snapshot them from
    // any thread. The synth swap below uses the `buffer`
    // parameter, not the members, so it runs outside the lock.
    const double lengthSec = (buffer != nullptr && buffer->getNumSamples() > 0)
        ? (double) buffer->getNumSamples() / sampleRate : 0.0;
    {
        const juce::ScopedLock lock (stateLock);
        activeSample = buffer;
        activeSampleRate = sampleRate;
        activeTrimStartSec = juce::jlimit (0.0, lengthSec, trimStartSec);
        activeTrimEndSec = trimEndSec > 0.0 ? juce::jlimit (0.0, lengthSec, trimEndSec) : lengthSec;
        if (activeTrimEndSec <= activeTrimStartSec)
            activeTrimEndSec = lengthSec;
        activeSlicesSec = slicesSec;
    }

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

    voiceSettings.rootNote.store (rootNote);

    if (buffer != nullptr && buffer->getNumSamples() > 0)
    {
        voiceSynth.addSound (new PhrazeSound (buffer, sampleRate, rootNote, trimStartSec, trimEndSec, slicesSec));
        drySynth.addSound (new PhrazeSound (buffer, sampleRate, rootNote, trimStartSec, trimEndSec, slicesSec));
    }

    suspendProcessing (false);
}

void PhrazeAudioProcessor::setTrimRegion (double trimStartSec, double trimEndSec)
{
    double lengthSec = 0.0;
    {
        const juce::ScopedLock lock (stateLock);
        if (activeSample != nullptr && activeSample->getNumSamples() > 0)
            lengthSec = (double) activeSample->getNumSamples() / activeSampleRate;
    }
    if (lengthSec <= 0.0)
        return;

    // trimEnd 0 = to the end of the sample.
    double start = trimStartSec, end = trimEndSec <= 0.0 ? lengthSec : trimEndSec;
    const auto mode = static_cast<Phraze::Mode> (voiceSettings.mode.load());
    SampleImporter::clampSelection (lengthSec, mode, start, end);

    {
        const juce::ScopedLock lock (stateLock);
        activeTrimStartSec = start;
        activeTrimEndSec = end;
        // Keep the 0 = to end convention in the stored preset: a
        // region running to the end of the file is stored as 0.
        currentPreset.trimStartSec = start;
        currentPreset.trimEndSec = end >= lengthSec ? 0.0 : end;
    }

    // Update the live sounds without stopping playback. The
    // sounds' trim is atomic, so the audio thread picks the new
    // region up on the next block: a playing voice stops at the
    // new end, a new note starts at the new start. No
    // suspendProcessing, no sound swap — the buffer is the same.
    for (int i = 0; i < voiceSynth.getNumSounds(); ++i)
        if (auto* s = dynamic_cast<PhrazeSound*> (voiceSynth.getSound (i).get()))
            s->setTrim (start, end);
    for (int i = 0; i < drySynth.getNumSounds(); ++i)
        if (auto* s = dynamic_cast<PhrazeSound*> (drySynth.getSound (i).get()))
            s->setTrim (start, end);
}

double PhrazeAudioProcessor::getTrimStartSec() const
{
    const juce::ScopedLock lock (stateLock);
    return activeTrimStartSec;
}

double PhrazeAudioProcessor::getTrimEndSec() const
{
    const juce::ScopedLock lock (stateLock);
    return activeTrimEndSec;
}

void PhrazeAudioProcessor::setSlicesEnabled (bool enabled)
{
    // Snapshot the live sample/trim first (detection below runs
    // outside the lock: it scans up to 10 s of audio).
    std::shared_ptr<const juce::AudioBuffer<float>> buffer;
    double rate = 44100.0, t0 = 0.0, t1 = 0.0;
    int root = 60;
    std::vector<std::pair<double, double>> slices;
    {
        const juce::ScopedLock lock (stateLock);
        buffer = activeSample;
        rate = activeSampleRate;
        t0 = activeTrimStartSec;
        t1 = activeTrimEndSec;
        root = voiceSettings.rootNote.load();
        slices = slicesAsPairs (currentPreset.slices);
    }

    if (enabled && slices.empty() && buffer != nullptr && buffer->getNumSamples() > 0)
    {
        // Never sliced: detect on the current trim now, and keep
        // the result in the preset so it saves with it.
        slices = SliceDetector::detectSlices (*buffer, rate, t0, t1);
        const juce::ScopedLock lock (stateLock);
        currentPreset.slices = slicesFromPairs (slices);
    }
    if (! enabled)
        slices.clear();

    {
        const juce::ScopedLock lock (stateLock);
        currentPreset.slicesEnabled = enabled;
    }

    // Swap the sounds (stops playing notes, like setActiveSound
    // always does): the voices read the new slices at note-on.
    setActiveSound (buffer, rate, root, t0, t1, slices);
}

bool PhrazeAudioProcessor::getSlicesEnabled() const
{
    const juce::ScopedLock lock (stateLock);
    return currentPreset.slicesEnabled;
}

std::vector<std::pair<double, double>> PhrazeAudioProcessor::getActiveSlices() const
{
    const juce::ScopedLock lock (stateLock);
    return activeSlicesSec;
}

//======================================================================
// Lazy auto-slicing on preset select (SPEC.md §5.1.1).

PhrazeAudioProcessor::LazySliceThread::LazySliceThread (PhrazeAudioProcessor& ownerRef)
    : juce::Thread ("PHRAZE lazy slice"), owner (ownerRef)
{
}

void PhrazeAudioProcessor::LazySliceThread::startJob (
    std::shared_ptr<const juce::AudioBuffer<float>> buffer, double rate,
    double startSec, double endSec, std::uint64_t generation,
    const juce::String& presetPath)
{
    const juce::ScopedLock lock (jobLock);
    jobBuffer = buffer;
    jobRate = rate;
    jobStartSec = startSec;
    jobEndSec = endSec;
    jobGeneration = generation;
    jobPresetPath = presetPath;
    hasJob = true;
    notify();
}

PhrazeAudioProcessor::LazySliceThread::Result PhrazeAudioProcessor::LazySliceThread::takeResult()
{
    const juce::ScopedLock lock (resultLock);
    Result taken = result;
    result.ready = false;
    return taken;
}

void PhrazeAudioProcessor::LazySliceThread::run()
{
    while (! threadShouldExit())
    {
        wait (-1);
        if (threadShouldExit())
            break;

        std::shared_ptr<const juce::AudioBuffer<float>> buffer;
        double rate = 44100.0, t0 = 0.0, t1 = 0.0;
        std::uint64_t generation = 0;
        juce::String presetPath;
        {
            const juce::ScopedLock lock (jobLock);
            if (! hasJob)
                continue;
            buffer = jobBuffer;
            rate = jobRate;
            t0 = jobStartSec;
            t1 = jobEndSec;
            generation = jobGeneration;
            presetPath = jobPresetPath;
            hasJob = false;
        }

        // Test hook only: slow the worker down so a test can
        // select a second preset mid-detection and prove the
        // stale result is discarded. 0 in production.
        if (const int delayMs = owner.lazySliceTestDelayMs.load())
            sleep (delayMs);
        if (threadShouldExit())
            break;

        // Pure function over the snapshot buffer: safe here.
        const auto slices = SliceDetector::detectSlices (*buffer, rate, t0, t1);
        {
            const juce::ScopedLock lock (resultLock);
            result = { generation, presetPath, slices, true };
        }
        owner.triggerAsyncUpdate();
    }
}

void PhrazeAudioProcessor::maybeStartLazySlice()
{
    // Called at the end of applyPreset's successful sample load
    // (message thread). Only for presets that are enabled and
    // have no slices yet. Presets with slices are untouched;
    // imports are already sliced synchronously in finishImport,
    // so they never reach this with empty slices.
    std::shared_ptr<const juce::AudioBuffer<float>> buffer;
    double rate = 44100.0, t0 = 0.0, t1 = 0.0;
    juce::String presetPath;
    bool enabled = false, empty = true;
    {
        const juce::ScopedLock lock (stateLock);
        buffer = activeSample;
        rate = activeSampleRate;
        t0 = activeTrimStartSec;
        t1 = activeTrimEndSec;
        presetPath = currentPresetFilePath;
        enabled = currentPreset.slicesEnabled;
        empty = currentPreset.slices.empty();
    }
    if (! enabled || ! empty || buffer == nullptr || buffer->getNumSamples() <= 0)
        return;

    const auto generation = ++sliceGeneration;
    lazySlicing = true;
    setStatusMessage ("Slicing...");
    lazySliceThread.startJob (buffer, rate, t0, t1, generation, presetPath);
}

void PhrazeAudioProcessor::handleAsyncUpdate()
{
    // Message thread: a background detection finished.
    const auto result = lazySliceThread.takeResult();
    if (! result.ready)
        return;

    // This result belongs to the latest job only when its
    // generation is still current; a newer job means a newer
    // result is on its way, so leave the flag alone. When it is
    // current, this job is done — clear the "Slicing..."
    // indicator now, even if the checks below discard the
    // result (the user may have flipped slicing off, or filled
    // the slices with the toggle, while it was running).
    const bool current = (result.generation == sliceGeneration.load());
    if (current)
    {
        lazySlicing = false;
        setStatusMessage ("Ready");
    }

    // Staleness checks, all read under the lock: the user may
    // have selected another preset (different file), flipped
    // slicing off, or filled the slices another way (the Slices
    // toggle detects synchronously) while this job was running.
    // A stale result is discarded — never applied to the wrong
    // preset and never saved into the wrong preset file.
    juce::String presetPath;
    bool slicesEnabled = false, slicesEmpty = true;
    std::shared_ptr<const juce::AudioBuffer<float>> buffer;
    double rate = 44100.0, t0 = 0.0, t1 = 0.0;
    int root = 60;
    {
        const juce::ScopedLock lock (stateLock);
        presetPath = currentPresetFilePath;
        slicesEnabled = currentPreset.slicesEnabled;
        slicesEmpty = currentPreset.slices.empty();
        buffer = activeSample;
        rate = activeSampleRate;
        t0 = activeTrimStartSec;
        t1 = activeTrimEndSec;
        root = voiceSettings.rootNote.load();
    }
    if (! current || presetPath != result.presetPath || ! slicesEnabled || ! slicesEmpty
        || buffer == nullptr || buffer->getNumSamples() <= 0)
        return;

    // Still the same preset, still enabled, still unsliced:
    // store the slices, swap the sounds so the new slices play
    // (the waveform's divider lines follow via getActiveSlices),
    // and save the preset file, the same as the toggle path.
    {
        const juce::ScopedLock lock (stateLock);
        currentPreset.slices = slicesFromPairs (result.slices);
    }
    setActiveSound (buffer, rate, root, t0, t1, result.slices);
    if (const auto* entry = presets.getCurrentEntry();
        entry != nullptr && entry->file.getFullPathName() == result.presetPath)
    {
        Phraze::Preset toSave;
        {
            const juce::ScopedLock lock (stateLock);
            toSave = currentPreset;
        }
        presets.savePreset (toSave, true);
    }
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
    {
        const juce::ScopedLock lock (stateLock);
        currentPreset = preset;
        if (const auto* entry = presets.getCurrentEntry())
            currentPresetFilePath = entry->file.getFullPathName();
    }

    // Mode FIRST, then the preset's own attack/release/glide.
    // The mode parameter listener no longer resets them, but
    // ordering mode first keeps the intent explicit: the preset's
    // values win over the mode defaults.
    setChoiceParameter ("mode", (int) preset.mode);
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
                                preset.trimStartSec, trimEnd,
                                preset.slicesEnabled ? slicesAsPairs (preset.slices)
                                                     : std::vector<std::pair<double, double>> {});
                setStatusMessage ("Ready");
                // Presets that have no slices yet are sliced
                // lazily on a background thread (no-op when the
                // preset already has slices, or slicing is off).
                maybeStartLazySlice();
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
    {
        const juce::ScopedLock lock (stateLock);
        currentPresetFilePath = presets.getEntries()[(size_t) index].file.getFullPathName();
    }
    applyPreset (preset);
}

Phraze::Preset PhrazeAudioProcessor::getCurrentPreset() const
{
    Phraze::Preset preset;
    {
        const juce::ScopedLock lock (stateLock);
        preset = currentPreset;
    }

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

    {
        const juce::ScopedLock lock (stateLock);
        currentPreset.sample = "samples/" + file.getFileName();
        currentPreset.rootNote = rootNote;
        // A raw library sample plays as one sample (no preset,
        // no slices): clear any slices the previous preset had,
        // or saveCurrentPreset would store them with this sample.
        currentPreset.slices.clear();
        // Invalidate any lazy-slice job still running for the
        // previous preset: its result must not be applied to
        // this sample (the preset path no longer changes here,
        // so the generation is the only guard). No job is
        // outstanding for the raw sample itself.
        ++sliceGeneration;
        lazySlicing = false;
    }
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

    // The FULL file is stored in the soundbank (up to the 60 s /
    // 100 MB cap, enforced at load). The trim is a region on it
    // (trimStartSec/trimEndSec in the preset), not an extracted
    // cut — the main waveform's handles let the user move the
    // region around the full track later. The old code extracted
    // the region here and stored only that, so a loaded sample
    // could never be re-trimmed. The 5 ms fades the extracted
    // region used to get are now applied live by the voice at
    // the trim end (the ADSR attack covers the start).
    const double lengthSec = pendingImport.lengthSec;
    double start = trimStartSec, end = trimEndSec <= 0.0 ? lengthSec : trimEndSec;
    SampleImporter::clampSelection (lengthSec, mode, start, end);
    // Keep the 0 = to end convention in the stored preset.
    const double storedEnd = end >= lengthSec ? 0.0 : end;

    const juce::String baseName = pendingImportFile.getFileNameWithoutExtension();
    const juce::String sampleName = soundbank.uniqueSampleFileName (
        juce::File::createLegalFileName (baseName) + ".wav");
    const juce::File sampleFile = soundbank.writeSampleWav (
        sampleName, pendingImport.buffer, pendingImport.sourceSampleRate);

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
        mode, start, storedEnd);

    // Auto-slice the trim region on import (SPEC.md §5.1.1):
    // onset detection on the region the user will play, equal
    // divisions when too few onsets are found. One slice per key
    // from the root note up, Voxana-style.
    preset.slices = slicesFromPairs (
        SliceDetector::detectSlices (pendingImport.buffer,
                                     pendingImport.sourceSampleRate, start, end));
    preset.slicesEnabled = true;

    const juce::File presetFile = presets.savePreset (preset, false);
    if (presetFile == juce::File())
    {
        setStatusMessage ("Could not save the preset.");
        return false;
    }
    {
        const juce::ScopedLock lock (stateLock);
        currentPresetFilePath = presetFile.getFullPathName();
    }

    applyPreset (preset);
    setStatusMessage ("Imported " + sampleName);
    pendingImport = {};
    pendingImportFile = juce::File();
    return true;
}

//======================================================================
// State
//
// The project is self-contained: the active sample (the full
// imported file) is embedded in the state as a 24-bit WAV
// (base64 in the XML — JUCE encodes binary ValueTree properties
// that way), with its sample rate, root note, trim, and an MD5
// hash. Moving the project to another machine, or moving the
// soundbank, still loads the sample. The
// preset file path and name are kept as a fallback for states
// saved before embedding existed.
// getStateInformation may be called off the message thread, so
// the snapshot (preset, preset file, sample, trim) is copied
// under stateLock; the WAV encoding happens outside the lock
// from the copied shared_ptr.

void PhrazeAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    std::shared_ptr<const juce::AudioBuffer<float>> sample;
    double sampleRate = 44100.0;
    double trimStartSec = 0.0, trimEndSec = 0.0;
    juce::String presetFile, presetName;
    std::vector<std::pair<double, double>> slices;
    bool slicesEnabled = true;
    {
        const juce::ScopedLock lock (stateLock);
        sample = activeSample;
        sampleRate = activeSampleRate;
        trimStartSec = activeTrimStartSec;
        trimEndSec = activeTrimEndSec;
        presetFile = currentPresetFilePath;
        presetName = currentPreset.name;
        slices = activeSlicesSec;
        slicesEnabled = currentPreset.slicesEnabled;
    }

    auto state = apvts.copyState();
    if (presetFile.isNotEmpty())
        state.setProperty ("presetFile", presetFile, nullptr);
    state.setProperty ("presetName", presetName, nullptr);
    // The slices actually playing (with the embedded sample, so
    // the project stays self-contained even if the preset file
    // is gone or was edited since).
    if (! slices.empty())
        state.setProperty ("slicesJson", slicesToJson (slices), nullptr);
    state.setProperty ("slicesEnabled", slicesEnabled, nullptr);

    if (sample != nullptr && sample->getNumSamples() > 0)
    {
        // Embed the active sample as a 24-bit WAV.
        juce::MemoryBlock wavBlock;
        juce::WavAudioFormat wavFormat;
        std::unique_ptr<juce::OutputStream> stream =
            std::make_unique<juce::MemoryOutputStream> (wavBlock, false);
        std::unique_ptr<juce::AudioFormatWriter> writer (
            wavFormat.createWriterFor (stream, juce::AudioFormatWriterOptions()
                .withSampleRate (sampleRate)
                .withNumChannels (sample->getNumChannels())
                .withBitsPerSample (24)));
        if (writer != nullptr)
        {
            writer->writeFromAudioSampleBuffer (*sample, 0, sample->getNumSamples());
            writer.reset(); // flush into wavBlock before hashing
            state.setProperty ("sampleWav",
                               juce::var (wavBlock.getData(), wavBlock.getSize()), nullptr);
            state.setProperty ("sampleHash",
                               fnv1aHashHex (wavBlock.getData(), wavBlock.getSize()),
                               nullptr);
            state.setProperty ("sampleRate", sampleRate, nullptr);
            state.setProperty ("sampleRootNote", voiceSettings.rootNote.load(), nullptr);
            state.setProperty ("sampleTrimStartSec", trimStartSec, nullptr);
            state.setProperty ("sampleTrimEndSec", trimEndSec, nullptr);
        }
    }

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

    // Load the preset first (its settings), then restore the
    // stored parameter values on top, so knob tweaks made after
    // loading the preset survive a save/reopen. The mode
    // parameter listener no longer resets attack/release/glide,
    // so the order here cannot clobber them.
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

    // The embedded sample, when present and valid, overrides
    // whatever the preset loaded from the soundbank — this is
    // what makes the project self-contained. It is applied after
    // the preset load and the parameter restore, so it is never
    // overwritten by a soundbank lookup. (The var is held in a
    // local: getProperty returns a temporary, and getBinaryData
    // points into it — using it directly would dangle.)
    const juce::var sampleWavVar = state.getProperty ("sampleWav", juce::var());
    if (auto* wavData = sampleWavVar.getBinaryData())
    {
        if (wavData->getSize() > 0)
        {
            const juce::String storedHash = state.getProperty ("sampleHash", "").toString();
            const juce::String actualHash = fnv1aHashHex (wavData->getData(),
                                                          wavData->getSize());
            if (storedHash.isEmpty() || storedHash == actualHash)
            {
                juce::WavAudioFormat wavFormat;
                // The reader takes ownership of the stream (its
                // destructor deletes it), so it must be
                // heap-allocated; true means it is also deleted if
                // opening fails.
                std::unique_ptr<juce::AudioFormatReader> reader (
                    wavFormat.createReaderFor (
                        new juce::MemoryInputStream (*wavData, false), true));
                if (reader != nullptr && reader->lengthInSamples > 0)
                {
                    auto buffer = std::make_shared<juce::AudioBuffer<float>> (
                        (int) reader->numChannels, (int) reader->lengthInSamples);
                    reader->read (buffer.get(), 0, (int) reader->lengthInSamples, 0, true, true);
                    const int rootNote = (int) state.getProperty ("sampleRootNote", 60);
                    const double trimStart = (double) state.getProperty ("sampleTrimStartSec", 0.0);
                    const double trimEnd = (double) state.getProperty ("sampleTrimEndSec", 0.0);
                    // Slices: the state's own copy wins (it is the
                    // project as saved); without one, keep the
                    // slices the preset load above applied.
                    std::vector<std::pair<double, double>> slices;
                    const juce::String slicesJson = state.getProperty ("slicesJson", "").toString();
                    if (slicesJson.isNotEmpty())
                        slices = slicesFromJson (slicesJson);
                    else
                    {
                        const juce::ScopedLock lock (stateLock);
                        slices = activeSlicesSec;
                    }
                    const bool slicesEnabled = (bool) state.getProperty ("slicesEnabled", true);
                    if (! slicesEnabled)
                        slices.clear();
                    setActiveSound (buffer, reader->sampleRate, rootNote, trimStart, trimEnd, slices);
                    {
                        const juce::ScopedLock lock (stateLock);
                        currentPreset.rootNote = rootNote;
                        currentPreset.trimStartSec = trimStart;
                        currentPreset.trimEndSec = trimEnd;
                        currentPreset.slices = slicesFromPairs (slices);
                        currentPreset.slicesEnabled = slicesEnabled;
                        if (presetName.isNotEmpty())
                            currentPreset.name = presetName;
                    }
                    setStatusMessage ("Ready");
                    return;
                }
            }
            // Hash mismatch or undecodable: fall through to the
            // preset's soundbank sample (already loaded above),
            // rather than loading a wrong or corrupt sample.
            setStatusMessage ("Embedded sample failed its check — using the soundbank sample.");
        }
    }
}

//======================================================================
// MIDI Learn, status, active notes, preview

void PhrazeAudioProcessor::setMidiLearnArmed (bool armed)
{
    midiLearnArmed.store (armed);
    if (! armed)
    {
        midiLearnTarget.clear();
        // Drop any CCs queued while armed; they are stale now.
        int start1 = 0, start2 = 0, blockSize1 = 0, blockSize2 = 0;
        learnFifo.prepareToRead (learnFifo.getNumReady(), start1, blockSize1, start2, blockSize2);
        learnFifo.finishedRead (blockSize1 + blockSize2);
    }
}

void PhrazeAudioProcessor::setMidiLearnTarget (const juce::String& parameterID)
{
    // Message thread only (the editor's mouseDown). The audio
    // thread never reads this — it only enqueues CC numbers.
    midiLearnTarget = parameterID;
}

juce::String PhrazeAudioProcessor::getMidiLearnTarget() const
{
    return midiLearnTarget;
}

void PhrazeAudioProcessor::clearMidiLearnBindings()
{
    for (auto& index : ccParamIndex)
        index.store (-1);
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
    for (int i = 0; i < 128; ++i)
        if (activeNoteCounts[(size_t) i].load() > 0)
            notes.insert (i);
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
    for (auto& count : commands)
        count = Command();
    for (auto*& sound : retired)
        sound = nullptr;
}

PhrazeAudioProcessor::PreviewPlayer::~PreviewPlayer()
{
    drainRetiredSounds();
}

void PhrazeAudioProcessor::PreviewPlayer::setSampleRate (double newRate)
{
    voice.setCurrentPlaybackSampleRate (newRate);
}

// Message thread: enqueue a start command. The buffer is copied
// into a shared_ptr here (a user action, not the audio thread);
// the audio thread takes ownership when it applies the command.
void PhrazeAudioProcessor::PreviewPlayer::start (const juce::AudioBuffer<float>& buffer,
                                                 double sampleRate, double startSec,
                                                 double endSec, int rootNote, Phraze::Mode mode)
{
    drainRetiredSounds();
    int start1 = 0, start2 = 0, blockSize1 = 0, blockSize2 = 0;
    commandFifo.prepareToWrite (1, start1, blockSize1, start2, blockSize2);
    if (blockSize1 > 0)
    {
        Command& cmd = commands[start1];
        cmd.start = true;
        cmd.buffer = std::make_shared<const juce::AudioBuffer<float>> (buffer);
        cmd.sampleRate = sampleRate;
        cmd.startSec = startSec;
        cmd.endSec = endSec;
        cmd.rootNote = rootNote;
        cmd.mode = mode;
        commandFifo.finishedWrite (1);
    }
    // (If the queue is full the start is dropped; the audio
    // thread drains it every block, so this should not happen.)
}

// Message thread: enqueue a stop command.
void PhrazeAudioProcessor::PreviewPlayer::stop()
{
    drainRetiredSounds();
    int start1 = 0, start2 = 0, blockSize1 = 0, blockSize2 = 0;
    commandFifo.prepareToWrite (1, start1, blockSize1, start2, blockSize2);
    if (blockSize1 > 0)
    {
        commands[start1] = Command(); // start = false
        commandFifo.finishedWrite (1);
    }
}

// Message thread: delete sounds the audio thread retired. Called
// from start/stop and the destructor.
void PhrazeAudioProcessor::PreviewPlayer::drainRetiredSounds()
{
    int start1 = 0, start2 = 0, blockSize1 = 0, blockSize2 = 0;
    retireFifo.prepareToRead (retireFifo.getNumReady(), start1, blockSize1, start2, blockSize2);
    for (int i = 0; i < blockSize1; ++i) { delete retired[start1 + i]; retired[start1 + i] = nullptr; }
    for (int i = 0; i < blockSize2; ++i) { delete retired[start2 + i]; retired[start2 + i] = nullptr; }
    retireFifo.finishedRead (blockSize1 + blockSize2);
}

// Audio thread: apply every pending command, in order.
void PhrazeAudioProcessor::PreviewPlayer::processCommands()
{
    int start1 = 0, start2 = 0, blockSize1 = 0, blockSize2 = 0;
    commandFifo.prepareToRead (commandFifo.getNumReady(), start1, blockSize1, start2, blockSize2);
    for (int i = 0; i < blockSize1; ++i)
    {
        const Command& cmd = commands[start1 + i];
        if (cmd.start) applyStart (cmd); else applyStop();
    }
    for (int i = 0; i < blockSize2; ++i)
    {
        const Command& cmd = commands[start2 + i];
        if (cmd.start) applyStart (cmd); else applyStop();
    }
    commandFifo.finishedRead (blockSize1 + blockSize2);
}

// Audio thread: move the current sound to the retire queue (the
// message thread deletes it) instead of freeing it here.
void PhrazeAudioProcessor::PreviewPlayer::retireSound()
{
    if (sound == nullptr)
        return;
    int start1 = 0, start2 = 0, blockSize1 = 0, blockSize2 = 0;
    retireFifo.prepareToWrite (1, start1, blockSize1, start2, blockSize2);
    if (blockSize1 > 0)
    {
        retired[start1] = sound.release();
        retireFifo.finishedWrite (1);
    }
    else
    {
        // Retire queue full (should not happen — the message
        // thread drains it on every start/stop): fall back to
        // freeing here rather than leaking.
        sound.reset();
    }
}

// Audio thread.
void PhrazeAudioProcessor::PreviewPlayer::applyStart (const Command& cmd)
{
    voice.stopNote (0.0f, false);
    retireSound();
    settings.mode = (int) cmd.mode; // the voice's time cap follows the TrimView mode
    settings.rootNote = cmd.rootNote;
    sound = std::make_unique<PhrazeSound> (cmd.buffer, cmd.sampleRate,
                                           cmd.rootNote, cmd.startSec, cmd.endSec);
    // Play the sample's ROOT note, not a fixed note 60: playing
    // 60 for a sample rooted at C2 would preview it 24 semitones
    // up. At the root note the rate is 1.0 and the preview sounds
    // like the sample itself.
    voice.startNote (cmd.rootNote, 0.9f, sound.get(), 0);
    active = true;
}

// Audio thread.
void PhrazeAudioProcessor::PreviewPlayer::applyStop()
{
    if (active)
    {
        voice.stopNote (0.0f, false);
        active = false;
    }
    retireSound();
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
        retireSound();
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
