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

PhrazeAudioProcessor::PhrazeAudioProcessor()
    : AudioProcessor (BusesProperties()
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "Parameters", createParameterLayout()),
      soundbank (PhrazeSettings::get()),
      presets (soundbank),
      lazySliceThread (*this),
      sampleLoadThread (*this)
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
    voiceSettings.tuneSt      = apvts.getRawParameterValue ("tune")->load() / 100.0f;
    voiceSettings.formant     = apvts.getRawParameterValue ("formant")->load();
    voiceSettings.mode        = (int) *apvts.getRawParameterValue ("mode");
    currentKey.store ((int) *apvts.getRawParameterValue ("key"));

    // Restore MIDI Learn bindings (message thread, before the
    // audio thread can run). The bindings are lock-free atomic
    // parameter indices; the audio thread reads them without
    // locking (see handleController).
    for (auto& index : ccParamIndex)
        index.store (-1);
    if (auto* props = PhrazeSettings::get())
    {
        for (int cc = 0; cc < 128; ++cc)
        {
            const juce::String target = props->getValue ("midiLearnCC" + juce::String (cc));
            if (target.isNotEmpty())
                ccParamIndex[(size_t) cc].store (parameterIndexForId (target));
        }
    }

    soundbank.ensureLayout();
    presets.rescan();

    // Lazy-slice worker: sits idle in wait() until a preset
    // selection queues a detection job.
    lazySliceThread.startThread();
    // Sample-load worker: sits idle in wait() until a preset
    // selection, a library sample, or a state restore queues a
    // decode job (audit B13).
    sampleLoadThread.startThread();
}

PhrazeAudioProcessor::~PhrazeAudioProcessor()
{
    // Stop the background workers first: they only touch their
    // own job/result slots and triggerAsyncUpdate, but they must
    // not run while the processor (or the AsyncUpdater base) is
    // being destroyed.
    lazySliceThread.signalThreadShouldExit();
    lazySliceThread.notify();
    lazySliceThread.waitForThreadToExit (2000);
    sampleLoadThread.signalThreadShouldExit();
    sampleLoadThread.notify();
    sampleLoadThread.waitForThreadToExit (2000);
    preview.stop();
}

//======================================================================
// Parameter layout (SPEC.md §7.2). Defaults are the mockup values.

juce::AudioProcessorValueTreeState::ParameterLayout PhrazeAudioProcessor::createParameterLayout()
{
    using namespace juce;

    auto msText = [] (float v, int) { return String (v, v < 10.0f ? 1 : 0) + " ms"; };
    auto stText = [] (float v, int) { return String ((int) std::round (v)) + " st"; };
    auto centsText = [] (float v, int) { return String ((int) std::round (v)) + " cents"; };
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
    // Tune is in cents (-1200..+1200, 1-cent steps, i.e. +/-12
    // semitones at cent resolution). The voice's internal
    // setting stays in semitones (VoiceSettings::tuneSt), so
    // both load sites below divide the parameter by 100.
    // Preset JSON stores cents too (version 2; version-1 files
    // are migrated x100 on load in Preset::fromVar).
    addFloat ("tune", "Tune", -1200.0f, 1200.0f, 0.0f, 1.0f,
              AudioParameterFloatAttributes().withLabel ("cents")
                  .withStringFromValueFunction (centsText));
    // Filter Cutoff: skew 0.2, so the host's linear 0..1 maps
    // roughly logarithmically across 20 Hz..20 kHz (audit A2 —
    // the old range was linear, so the whole bottom half of the
    // range was one octave and the top was unusable). Midpoint
    // is ~644 Hz instead of 10 kHz. (JUCE's skew is
    // proportion^(1/skew), so 0.2 — not 5.0 — is the value that
    // puts the midpoint at 644 Hz; 5.0 would put it at 17.4 kHz.)
    // Caveat: a stored normalised value now maps to a different
    // Hz, so a project that automated this host-only parameter
    // below 20 kHz will sound different. The default (20 kHz,
    // fully open) is unchanged.
    params.push_back (std::make_unique<AudioParameterFloat> (
        ParameterID { "filterCutoff", 1 }, "Filter Cutoff",
        juce::NormalisableRange<float> (20.0f, 20000.0f, 0.0f, 0.2f), 20000.0f,
        AudioParameterFloatAttributes().withLabel ("Hz")
            .withStringFromValueFunction (hzText)));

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
    else if (parameterID == "tune")      voiceSettings.tuneSt = newValue / 100.0f;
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
    // MIDI is merged in first, lock-free (audit A1).
    {
        const int numReady = guiMidiFifo.getNumReady();
        if (numReady > 0)
        {
            int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
            guiMidiFifo.prepareToRead (numReady, start1, size1, start2, size2);
            for (int i = 0; i < size1; ++i)
                midiMessages.addEvent (guiMidiQueue[(size_t) (start1 + i)], 0);
            for (int i = 0; i < size2; ++i)
                midiMessages.addEvent (guiMidiQueue[(size_t) (start2 + i)], 0);
            guiMidiFifo.finishedRead (size1 + size2);
        }
    }
    synthMidiBuffer.clear();
    handleMidi (midiMessages, synthMidiBuffer);

    // Reused render buffers: setSize only grows (audit A1 — the
    // old code called setSize every block, which reallocates
    // whenever the host block grows).
    auto ensureBufferSize = [] (juce::AudioBuffer<float>& buf, int numSamples)
    {
        if (buf.getNumSamples() < numSamples)
            buf.setSize (2, numSamples, false, false, true);
    };
    ensureBufferSize (voiceBuffer, numSamples);
    ensureBufferSize (dryBuffer, numSamples);
    voiceBuffer.clear();
    dryBuffer.clear();

    voiceSynth.renderNextBlock (voiceBuffer, synthMidiBuffer, 0, numSamples);
    // Skip the dry synth entirely when the Dry level is at zero
    // (audit B7): it is a second full 32-voice render of the
    // same sample, and its output would be multiplied by zero.
    // The gain is ramped, so the synth is skipped only once the
    // ramp has actually reached zero (or the target is zero and
    // the ramp is already there).
    const float dryTarget = dbToGain (*apvts.getRawParameterValue ("dryLevel"));
    if (dryTarget > 0.0f || currentDryGain > 0.001f)
    {
        drySynth.renderNextBlock (dryBuffer, synthMidiBuffer, 0, numSamples);
    }
    else
    {
        currentDryGain = 0.0f;
    }

    buffer.clear();

    // Voice bus (the processed vocal path).
    const float voiceTarget = dbToGain (*apvts.getRawParameterValue ("voiceLevel"));
    voiceBuffer.applyGainRamp (0, numSamples, currentVoiceGain, voiceTarget);
    currentVoiceGain = voiceTarget;
    buffer.addFrom (0, 0, voiceBuffer, 0, 0, numSamples);
    buffer.addFrom (1, 0, voiceBuffer, 1, 0, numSamples);

    // Dry bus (the raw sample, no formant). dryTarget was
    // already read above for the dry-synth skip (audit B7).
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
        // Voice-bus read pointers, hoisted out of the loop
        // (audit B10): the old code called getSample() per
        // sample, which is a function call plus a bounds check.
        const float* voice0 = voiceBuffer.getReadPointer (0);
        const float* voice1 = voiceBuffer.getReadPointer (1);
        int writePos = delayWritePos;
        for (int i = 0; i < numSamples; ++i)
        {
            double readPosF = (double) writePos - smoothedDelaySamples;
            while (readPosF < 0.0)
                readPosF += (double) delaySize;
            const int r0 = (int) readPosF;
            // Wrap check, not % (audit B10): r0 is in range, so
            // r0+1 is either in range or exactly delaySize.
            const int r1 = (r0 + 1 >= delaySize) ? 0 : r0 + 1;
            const float frac = (float) (readPosF - (double) r0);
            const float d0 = line0[r0] * (1.0f - frac) + line0[r1] * frac;
            const float d1 = line1[r0] * (1.0f - frac) + line1[r1] * frac;
            const float in0 = voice0[i];
            const float in1 = voice1[i];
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
    // Bypassed at the top of the range (audit A2): a filter
    // running fully open still colours the sound slightly and
    // costs CPU. Otherwise the cutoff is Nyquist-clamped
    // (makeLowPass asserts at Nyquist — at a 32 kHz host rate
    // the 20 kHz top of the range is above it) and smoothed
    // (~15 ms), so a cutoff sweep does not zipper. The
    // coefficients are assigned in place from a stack array
    // (audit A1): the old makeLowPass shared_ptr allocated on
    // every cutoff change.
    const float cutoffParam = *apvts.getRawParameterValue ("filterCutoff");
    const float nyquist = (float) (currentSampleRate * 0.5);
    const float targetCutoff = juce::jmin (cutoffParam, nyquist * 0.999f);
    const bool bypassLowpass = cutoffParam >= 19999.0f;
    if (bypassLowpass != lowpassBypassed)
    {
        lowpassBypassed = bypassLowpass;
        if (bypassLowpass)
            masterLowpass.reset(); // stale state would thump on re-entry
        else
            smoothedCutoffHz = targetCutoff; // snap on re-entry, no sweep from 20 kHz
    }
    if (! lowpassBypassed)
    {
        const double cutoffSmoothCoeff = 1.0 - std::exp (-(double) numSamples / (0.015 * currentSampleRate));
        smoothedCutoffHz += (float) ((targetCutoff - smoothedCutoffHz) * cutoffSmoothCoeff);
        if (std::abs (smoothedCutoffHz - lastCutoffHz) > 0.5f)
        {
            lastCutoffHz = smoothedCutoffHz;
            *masterLowpass.state = juce::dsp::IIR::ArrayCoefficients<float>::makeLowPass (
                currentSampleRate, juce::jmax (20.0f, smoothedCutoffHz));
        }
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
        ensureBufferSize (previewBuffer, numSamples);
        previewBuffer.clear();
        preview.render (previewBuffer, numSamples);
        buffer.addFrom (0, 0, previewBuffer, 0, 0, numSamples, 0.8f);
        buffer.addFrom (1, 0, previewBuffer, 1, 0, numSamples, 0.8f);
    }

    // Conservative master limiter (audit A4). Dry and Voice are
    // both 0 dB by default, and a 3-voice chord plus reverb and
    // delay can push the sum past 0 dBFS — before this there
    // was nothing between the mix and the host. The limiter
    // sits at unity while the block peak stays below -0.17 dBFS
    // (0.98), so a normal-level render is bit-identical; a hot
    // block is scaled by exactly threshold/peak, so no sample
    // can exceed the threshold. Attack is instant (the gain
    // drops in the same block the peak appears); release is a
    // 100 ms ramp back to unity.
    {
        float peak = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
        {
            const float* data = buffer.getReadPointer (ch);
            for (int i = 0; i < numSamples; ++i)
                peak = juce::jmax (peak, std::abs (data[i]));
        }
        constexpr float limiterThreshold = 0.98f;
        const float targetGain = peak > limiterThreshold ? limiterThreshold / peak : 1.0f;
        if (targetGain < limiterGain)
            limiterGain = targetGain; // instant attack
        else if (targetGain > limiterGain)
            limiterGain += (targetGain - limiterGain)
                * (float) (1.0 - std::exp (-(double) numSamples / (0.1 * currentSampleRate)));
        if (limiterGain < 1.0f)
            buffer.applyGain (limiterGain);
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
            // Stop all currently sounding voices with a fast
            // 4 ms release (audit A3 — the old instant cut
            // clicked) in both synths, so the new chop starts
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
                    // Fixed-size chord tones (audit A1): no
                    // std::vector allocation on the audio thread.
                    int tones[2] = { -1, -1 };
                    const int numTones = chordTonesFor (note, tones);
                    activeChordToneCounts[(size_t) note] = (uint8_t) numTones;
                    for (int t = 0; t < numTones; ++t)
                    {
                        activeChordTones[(size_t) note][(size_t) t] = tones[t];
                        synthMidi.addEvent (juce::MidiMessage::noteOn (
                            channel, tones[t], message.getFloatVelocity()), samplePosition);
                        incrementNoteCount (tones[t]);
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

                const uint8_t numTones = activeChordToneCounts[(size_t) note];
                for (int t = 0; t < numTones; ++t)
                {
                    const int tone = activeChordTones[(size_t) note][(size_t) t];
                    synthMidi.addEvent (juce::MidiMessage::noteOff (
                        message.getChannel(), tone, message.getFloatVelocity()),
                        samplePosition);
                    decrementNoteCount (tone);
                }
                activeChordToneCounts[(size_t) note] = 0;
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
            activeChordToneCounts.fill (0);
        }
        else if (message.isController())
        {
            handleController (message);
        }
    }
}

int PhrazeAudioProcessor::chordTonesFor (int midiNote, int* outTones) const
{
    const int key = currentKey.load();
    const auto scale = getCurrentScale();
    int intervals[2] = { 4, 7 };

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
        intervals[0] = 4;
        intervals[1] = 7;
    }
    else
    {
        // Diatonic triad: 3rd and 5th by scale degree. The 7th
        // is left out for the same reason as above.
        intervals[0] = ScaleLock::semitonesToDegreeAbove (midiNote, key, scale, 2); // 3rd
        intervals[1] = ScaleLock::semitonesToDegreeAbove (midiNote, key, scale, 4); // 5th
    }

    int count = 0;
    for (int i = 0; i < 2; ++i)
    {
        const int tone = midiNote + intervals[i];
        if (tone >= 12 && tone <= 95 && tone != midiNote)
            outTones[count++] = tone;
    }
    return count;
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
    // Fast 4 ms release instead of an instant cut (audit A3):
    // cutting a voice dead mid-waveform clicks. The voices fade
    // out and finish themselves when the envelope ends; the new
    // chop starts on a free voice in the same block. The
    // All Sound Off path in handleMidi still uses the instant
    // allNotesOff — that is a deliberate panic silence, not a
    // musical choke.
    for (int i = 0; i < voiceSynth.getNumVoices(); ++i)
        if (auto* voice = dynamic_cast<PhrazeVoice*> (voiceSynth.getVoice (i)))
            voice->startQuickRelease();
    for (int i = 0; i < drySynth.getNumVoices(); ++i)
        if (auto* voice = dynamic_cast<PhrazeVoice*> (drySynth.getVoice (i)))
            voice->startQuickRelease();
    clearNoteCounts();
    activeChordToneCounts.fill (0);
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
            // Copy the target first: a lambda cannot capture a
            // member variable by value.
            const juce::String target = midiLearnTarget;
            PhrazeSettings::write ([cc, target] (juce::PropertiesFile* props)
            {
                props->setValue ("midiLearnCC" + juce::String (cc), target);
            });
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

    // A new sample resets the glide source (audit C17): the
    // previous sample's last shift is meaningless for the new
    // one, and gliding from it would smear the first note.
    voiceSettings.hasLastShift.store (false);
    voiceSettings.lastShift.store (0.0);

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

PhrazeAudioProcessor::SampleLoadThread::SampleLoadThread (PhrazeAudioProcessor& ownerRef)
    : juce::Thread ("PHRAZE sample load"), owner (ownerRef)
{
}

void PhrazeAudioProcessor::SampleLoadThread::startJob (Job newJob)
{
    const juce::ScopedLock lock (jobLock);
    job = std::move (newJob);
    job.hasJob = true;
    notify();
}

PhrazeAudioProcessor::SampleLoadThread::Result PhrazeAudioProcessor::SampleLoadThread::takeResult()
{
    const juce::ScopedLock lock (resultLock);
    Result taken = result;
    result.ready = false;
    return taken;
}

void PhrazeAudioProcessor::SampleLoadThread::run()
{
    while (! threadShouldExit())
    {
        wait (-1);
        if (threadShouldExit())
            break;

        Job current;
        {
            const juce::ScopedLock lock (jobLock);
            if (! job.hasJob)
                continue;
            current = job;
            job.hasJob = false;
        }

        // Test hook only: slow the worker down so a test can
        // switch presets mid-load and prove the stale result
        // is discarded. 0 in production.
        if (const int delayMs = owner.sampleLoadTestDelayMs.load())
            sleep (delayMs);
        if (threadShouldExit())
            break;

        Result out;
        out.generation = current.generation;
        out.kind = current.kind;
        out.rootNote = current.rootNote;
        out.trimStartSec = current.trimStartSec;
        out.trimEndSec = current.trimEndSec;
        out.slices = current.slices;
        out.slicesEnabled = current.slicesEnabled;
        out.presetName = current.presetName;
        out.sampleFileName = current.file.getFileName();

        if (current.fromEmbedded)
        {
            // Embedded WAV from a DAW state: verify the hash
            // (a corrupt or wrong sample falls back to the
            // soundbank sample) and decode from memory.
            const auto* wavData = current.wavBytes.get();
            if (wavData == nullptr || wavData->getSize() == 0)
            {
                out.ok = false;
                out.error = "Embedded sample is empty.";
            }
            else if (! current.storedHash.isEmpty()
                     && current.storedHash != fnv1aHashHex (wavData->getData(), wavData->getSize()))
            {
                out.ok = false;
                out.error = "Embedded sample failed its check.";
            }
            else
            {
                juce::WavAudioFormat wavFormat;
                std::unique_ptr<juce::AudioFormatReader> reader (
                    wavFormat.createReaderFor (
                        new juce::MemoryInputStream (*wavData, false), true));
                if (reader != nullptr && reader->lengthInSamples > 0)
                {
                    auto buffer = std::make_shared<juce::AudioBuffer<float>> (
                        (int) reader->numChannels, (int) reader->lengthInSamples);
                    reader->read (buffer.get(), 0, (int) reader->lengthInSamples, 0, true, true);
                    out.buffer = buffer;
                    out.sampleRate = reader->sampleRate;
                    out.lengthSec = (double) reader->lengthInSamples / reader->sampleRate;
                    out.ok = true;
                }
                else
                {
                    out.ok = false;
                    out.error = "Could not decode the embedded sample.";
                }
            }
        }
        else
        {
            // File load (preset select, library sample). The
            // decode — disk I/O plus MP3/WAV decode of up to
            // 60 s — is the work that used to block the host
            // thread; it happens here now.
            auto load = SampleImporter::loadFile (current.file);
            if (load.ok)
            {
                out.buffer = load.buffer;
                out.sampleRate = load.sourceSampleRate;
                out.lengthSec = load.lengthSec;
                // A library sample plays at the root detected
                // from its filename; a preset plays at the
                // root the preset stores.
                if (current.rootFromFile && load.rootNoteFromFilename)
                    out.rootNote = load.rootNote;
                out.ok = true;
            }
            else
            {
                out.ok = false;
                out.error = load.error;
            }
        }

        {
            const juce::ScopedLock lock (resultLock);
            out.ready = true;
            result = std::move (out);
        }
        owner.triggerAsyncUpdate();
    }
}

void PhrazeAudioProcessor::requestSampleLoad (const juce::File& file, const Phraze::Preset& preset)
{
    const auto generation = ++sampleLoadGeneration;
    sampleLoading = true;
    setStatusMessage ("Loading sample...");
    SampleLoadThread::Job job;
    job.file = file;
    job.rootNote = preset.rootNote;
    job.rootFromFile = false;
    job.trimStartSec = preset.trimStartSec;
    job.trimEndSec = preset.trimEndSec;
    job.slices = preset.slicesEnabled ? slicesAsPairs (preset.slices)
                                      : std::vector<std::pair<double, double>> {};
    job.slicesEnabled = preset.slicesEnabled;
    job.generation = generation;
    job.kind = SampleLoadThread::Job::Kind::Preset;
    sampleLoadThread.startJob (std::move (job));
}

bool PhrazeAudioProcessor::waitForSampleLoad (int timeoutMs)
{
    const auto deadline = juce::Time::getCurrentTime() + juce::RelativeTime::milliseconds (timeoutMs);
    while (isSampleLoading())
    {
        // Deliver the pending AsyncUpdater result: the tests
        // run no message loop, so nothing else would.
        processPendingLazySliceUpdate();
        juce::Thread::sleep (5);
        if (juce::Time::getCurrentTime() > deadline)
            return false;
    }
    processPendingLazySliceUpdate();
    return true;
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
    // Message thread: a background sample load finished
    // (audit B13). Apply it only when its generation is still
    // current — a newer request means a newer result is on its
    // way, so a stale one is discarded silently. The load
    // flag clears only for the current result: a stale result
    // means another load is still in flight.
    const auto loadResult = sampleLoadThread.takeResult();
    if (loadResult.ready)
    {
        const bool current = (loadResult.generation == sampleLoadGeneration.load());
        if (current)
        {
            sampleLoading = false;
            if (loadResult.ok)
            {
                const double trimEnd = loadResult.trimEndSec > 0.0
                    ? loadResult.trimEndSec : loadResult.lengthSec;
                setActiveSound (loadResult.buffer, loadResult.sampleRate, loadResult.rootNote,
                                loadResult.trimStartSec, trimEnd, loadResult.slices);
                if (loadResult.kind == SampleLoadThread::Job::Kind::Library)
                {
                    const juce::ScopedLock lock (stateLock);
                    currentPreset.sample = "samples/" + loadResult.sampleFileName;
                    currentPreset.rootNote = loadResult.rootNote;
                    // A raw library sample plays as one sample
                    // (no preset, no slices): clear any slices
                    // the previous preset had, or
                    // saveCurrentPreset would store them with
                    // this sample.
                    currentPreset.slices.clear();
                    // Invalidate any lazy-slice job still
                    // running for the previous preset: its
                    // result must not be applied to this sample
                    // (the preset path no longer changes here,
                    // so the generation is the only guard).
                    ++sliceGeneration;
                    lazySlicing = false;
                    setStatusMessage ("Loaded " + loadResult.sampleFileName);
                }
                else if (loadResult.kind == SampleLoadThread::Job::Kind::Embedded)
                {
                    const juce::ScopedLock lock (stateLock);
                    currentPreset.rootNote = loadResult.rootNote;
                    currentPreset.trimStartSec = loadResult.trimStartSec;
                    currentPreset.trimEndSec = loadResult.trimEndSec;
                    currentPreset.slices = slicesFromPairs (loadResult.slices);
                    currentPreset.slicesEnabled = loadResult.slicesEnabled;
                    if (loadResult.presetName.isNotEmpty())
                        currentPreset.name = loadResult.presetName;
                    // The embedded sample replaces whatever the
                    // preset load started slicing: a lazy result
                    // computed from the soundbank sample must not
                    // be applied to this one.
                    ++sliceGeneration;
                    lazySlicing = false;
                    setStatusMessage ("Ready");
                }
                else
                {
                    setStatusMessage ("Ready");
                    // Presets that have no slices yet are sliced
                    // lazily on a background thread (no-op when
                    // the preset already has slices, or slicing
                    // is off).
                    maybeStartLazySlice();
                }
            }
            else
            {
                if (loadResult.kind == SampleLoadThread::Job::Kind::Embedded)
                {
                    // A bad embedded sample falls back to the
                    // soundbank sample the preset load already
                    // put in place — do not clear it.
                    setStatusMessage ("Embedded sample failed its check — using the soundbank sample.");
                }
                else
                {
                    setActiveSound (nullptr, 44100.0, loadResult.rootNote, 0.0, 0.0);
                    setStatusMessage ("Could not load sample: " + loadResult.error);
                }
            }
        }
    }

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
    // and save the preset file when it is a user preset. A pack
    // preset is never saved from a background job (see below).
    {
        const juce::ScopedLock lock (stateLock);
        currentPreset.slices = slicesFromPairs (result.slices);
    }
    setActiveSound (buffer, rate, root, t0, t1, result.slices);
    if (const auto* entry = presets.getCurrentEntry();
        entry != nullptr && entry->file.getFullPathName() == result.presetPath)
    {
        // A background job must never save a pack preset: the
        // redirect in savePreset would write a copy into the
        // user's presets/ folder for every factory preset
        // played, and the library would fill with duplicates
        // under the "Soundbank" pack. The slices stay in memory
        // for this session (setActiveSound above) and are
        // re-detected on the next select. User presets save in
        // place, as before.
        if (! entry->file.isAChildOf (soundbank.getExpansionsFolder()))
        {
            Phraze::Preset toSave;
            {
                const juce::ScopedLock lock (stateLock);
                toSave = currentPreset;
            }
            presets.savePreset (toSave, true);
        }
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
            // Async load (audit B13): the decode runs on the
            // background thread and the sample swaps in when it
            // finishes. The parameters above already applied, so
            // the UI shows the new preset at once and the host
            // never blocks on a decode. The old code decoded
            // here, synchronously, while suspendProcessing muted
            // the output.
            requestSampleLoad (sampleFile, preset);
            return;
        }

        // No load is coming for a missing sample, so invalidate
        // any in-flight load: its result must not swap a sample
        // in after this clear.
        ++sampleLoadGeneration;
        sampleLoading = false;
        setActiveSound (nullptr, 44100.0, preset.rootNote, 0.0, 0.0);
        setStatusMessage ("Sample missing: " + juce::File (preset.sample).getFileName()
                          + juce::String::fromUTF8 (" — locate it or re-import."));
        return;
    }

    // A preset with no sample: same invalidation, then clear.
    ++sampleLoadGeneration;
    sampleLoading = false;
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
    // Async load (audit B13): the decode runs on the
    // background thread; the sample, the current-preset update
    // and the status text all happen in handleAsyncUpdate when
    // it finishes. The root note is detected from the filename
    // by the worker (rootFromFile), falling back to the current
    // root when the filename carries no note.
    const auto generation = ++sampleLoadGeneration;
    sampleLoading = true;
    setStatusMessage ("Loading sample...");
    SampleLoadThread::Job job;
    job.file = file;
    job.rootNote = voiceSettings.rootNote.load();
    job.rootFromFile = true;
    job.trimStartSec = 0.0;
    job.trimEndSec = 0.0;
    job.slicesEnabled = false;
    job.generation = generation;
    job.kind = SampleLoadThread::Job::Kind::Library;
    sampleLoadThread.startJob (std::move (job));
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

    // createLegalFileName can return empty when the source name
    // is all characters it strips — fall back to "Sample"
    // instead of writing a file called ".wav".
    const juce::String baseName = pendingImportFile.getFileNameWithoutExtension();
    juce::String legalBase = juce::File::createLegalFileName (baseName);
    if (legalBase.isEmpty())
        legalBase = "Sample";
    const juce::String sampleName = soundbank.uniqueSampleFileName (legalBase + ".wav");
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
        SliceDetector::detectSlices (*pendingImport.buffer,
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
    // Async decode (audit B13): the embedded WAV used to be
    // decoded here, on the host thread, while suspendProcessing
    // muted the output. The bytes are copied into a shared
    // block and decoded on the background thread; the hash check
    // and the swap happen there / in handleAsyncUpdate. A hash
    // mismatch or an undecodable file falls through to the
    // preset's soundbank sample (already loaded above) — the
    // worker reports the failure and the apply step leaves the
    // soundbank sample in place.
    const juce::var sampleWavVar = state.getProperty ("sampleWav", juce::var());
    if (auto* wavData = sampleWavVar.getBinaryData())
    {
        if (wavData->getSize() > 0)
        {
            const juce::String storedHash = state.getProperty ("sampleHash", "").toString();
            const int rootNote = (int) state.getProperty ("sampleRootNote", 60);
            const double trimStart = (double) state.getProperty ("sampleTrimStartSec", 0.0);
            const double trimEnd = (double) state.getProperty ("sampleTrimEndSec", 0.0);
            // Slices: the state's own copy wins (it is the
            // project as saved); without one, keep the slices
            // the preset load above applied.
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

            const auto generation = ++sampleLoadGeneration;
            sampleLoading = true;
            setStatusMessage ("Loading sample...");
            SampleLoadThread::Job job;
            job.fromEmbedded = true;
            job.wavBytes = std::make_shared<const juce::MemoryBlock> (wavData->getData(), wavData->getSize());
            job.storedHash = storedHash;
            job.rootNote = rootNote;
            job.rootFromFile = false;
            job.trimStartSec = trimStart;
            job.trimEndSec = trimEnd;
            job.slices = slices;
            job.slicesEnabled = slicesEnabled;
            job.presetName = presetName;
            job.generation = generation;
            job.kind = SampleLoadThread::Job::Kind::Embedded;
            sampleLoadThread.startJob (std::move (job));
            return;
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
    PhrazeSettings::write ([] (juce::PropertiesFile* props)
    {
        for (int cc = 0; cc < 128; ++cc)
            props->removeValue ("midiLearnCC" + juce::String (cc));
    });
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

std::array<std::uint64_t, 2> PhrazeAudioProcessor::getActiveNotesBitmask() const
{
    std::array<std::uint64_t, 2> mask {};
    for (int i = 0; i < 128; ++i)
        if (activeNoteCounts[(size_t) i].load() > 0)
            mask[(size_t) (i / 64)] |= (std::uint64_t) 1 << (i % 64);
    return mask;
}

void PhrazeAudioProcessor::injectMidi (const juce::MidiMessage& message)
{
    // Lock-free (audit A1): the message thread writes, the
    // audio thread reads. A full queue drops the message — the
    // GUI keyboard can only produce a few per block.
    int start1 = 0, start2 = 0, blockSize1 = 0, blockSize2 = 0;
    guiMidiFifo.prepareToWrite (1, start1, blockSize1, start2, blockSize2);
    if (blockSize1 > 0)
    {
        guiMidiQueue[(size_t) start1] = message;
        guiMidiFifo.finishedWrite (1);
    }
}

void PhrazeAudioProcessor::startPreview (const std::shared_ptr<const juce::AudioBuffer<float>>& buffer,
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

// Message thread: enqueue a start command. The buffer is shared
// (audit B14) — the old code copied the whole buffer into a new
// shared_ptr here. The audio thread takes ownership when it
// applies the command.
void PhrazeAudioProcessor::PreviewPlayer::start (const std::shared_ptr<const juce::AudioBuffer<float>>& buffer,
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
        cmd.buffer = buffer;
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
double PhrazeAudioProcessor::getTailLengthSeconds() const
{
    // The tail is the reverb decay plus the delay's feedback
    // tail (audit A5): the old hard-coded 2.0 s cut both off.
    // Measured (Tests/test_audit_round2.cpp): a reverb tail at
    // the largest room falls below -60 dBFS in ~2.5 s, and the
    // delay at 95% feedback is still audible past 3 s. 4.0 s
    // covers both with margin. (At 95% feedback the delay can
    // ring longer still — the host renders the tail we report,
    // so a very long feedback tail is truncated the same way
    // every delay plugin truncates one.)
    return 4.0;
}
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
