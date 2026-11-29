#pragma once

#include <JuceHeader.h>
#include "ScaleLock.h"

// Preset — one imported sample + its settings. SPEC.md §9.
//
// A preset is one JSON file in the soundbank's presets/ folder
// (or an expansion pack's presets/ folder). The sample is a file
// in the soundbank's samples/ folder, referenced by relative path.
// The plugin ships empty: there are no built-in presets.

namespace Phraze
{
    enum class Mode
    {
        Chop,
        Chord,
        Note
    };

    inline Mode modeFromString (const juce::String& s)
    {
        if (s.equalsIgnoreCase ("Chord")) return Mode::Chord;
        if (s.equalsIgnoreCase ("Note"))  return Mode::Note;
        return Mode::Chop;
    }

    inline juce::String modeToString (Mode mode)
    {
        switch (mode)
        {
            case Mode::Chord: return "Chord";
            case Mode::Note:  return "Note";
            default:          return "Chop";
        }
    }

    // Maximum playback length for a mode, in seconds (SPEC.md §5.1.1).
    // The Trim view handles are limited to this, and voices stop at
    // this length even if the stored sample is longer.
    inline double modeMaxSeconds (Mode mode)
    {
        switch (mode)
        {
            case Mode::Chord: return 4.0;
            case Mode::Note:  return 10.0;
            default:          return 2.0;
        }
    }

    // Default Attack/Release for a mode (SPEC.md §5.2, §6).
    // These are the preset defaults when a preset of that mode is
    // created; the Attack/Release knobs then control them live.
    inline void modeDefaultAttackRelease (Mode mode, float& attackMs, float& releaseMs)
    {
        switch (mode)
        {
            case Mode::Chord: attackMs = 5.0f;   releaseMs = 300.0f; break;
            case Mode::Note:  attackMs = 80.0f;  releaseMs = 500.0f; break;
            default:          attackMs = 2.0f;   releaseMs = 120.0f; break;
        }
    }

    // Default Decay/Sustain for a mode (SPEC.md §5.2, §6).
    // Chop: the dry vocal is heard for longer now (decay 0.5 s to a
    // 0.3 sustain) instead of being gated to ~150 ms. Voxana's chop
    // samples are 0.9-1.8 s and its envelope sustains the phrase;
    // PHRAZE's old Chop (decay 0.15 s, sustain 0.0) truncated the
    // dry vocal to a blip and leaned on the FX tail for length.
    inline void modeDefaultDecaySustain (Mode mode, float& decaySec, float& sustain)
    {
        switch (mode)
        {
            case Mode::Chord: decaySec = 0.2f; sustain = 0.4f; break;
            case Mode::Note:  decaySec = 0.2f; sustain = 0.8f; break;
            default:          decaySec = 0.5f; sustain = 0.3f; break;
        }
    }

    // One auto-sliced region: absolute start/end seconds in the
    // stored sample file. Slices are detected on import (see
    // SliceDetector) and map one per key from the root note up.
    struct Slice
    {
        double startSec = 0.0;
        double endSec = 0.0;
    };

    struct Preset
    {
        juce::String name = "Default Preset";
        Mode mode = Mode::Chop;

        // Sample file, relative to the soundbank root, e.g.
        // "samples/Ah-C3.wav". Empty = no sample loaded.
        juce::String sample;

        int rootNote = 60; // MIDI note the sample was recorded at (C3)
        float tune = 0.0f; // cents, -1200..+1200 (preset version 2; version 1 stored semitones)

        float attackMs = 2.0f;
        float releaseMs = 120.0f;
        float gainDb = 0.0f;
        float pan = 0.0f; // -100..+100, 0 = centre
        float glideMs = 0.0f;

        int key = 0; // 0-11, C=0
        ScaleLock::Scale scale = ScaleLock::Scale::Chromatic;

        float pitchSt = 0.0f;      // Voice Controls Pitch, -12..+12
        float transposeSt = 0.0f;  // Transpose steppers, -12..+12
        float formant = 0.0f;      // -1.00..+1.00

        // Mix sliders, dB. -60.0f here means -inf (off).
        float dryDb = 0.0f;
        float voiceDb = 0.0f;
        float reverbDb = -12.0f; // Reverb return sits behind the vocal.

        // Reverb. Mix/Size/Damping/Width are 0..1 fractions.
        juce::String reverbType = "Hall";
        float reverbMix = 0.50f;
        float reverbSize = 0.60f;
        float reverbDamping = 0.50f;
        float reverbWidth = 1.0f;

        // Delay. Time is a note value string, e.g. "1/4 Dotted".
        juce::String delayTime = "1/4 Dotted";
        float delayMix = 0.25f;
        float delayFeedback = 0.35f;

        bool effectsOn = true;
        bool reverbOn = true;
        bool delayOn = true;

        // NOTE: Melody was removed from PHRAZE (2026-11-28).
        // Old preset files that still contain melodyOn /
        // melodyPattern load fine; those properties are simply
        // ignored (see fromVar).

        double trimStartSec = 0.0;
        double trimEndSec = 0.0; // 0 = to the end of the sample

        // Auto-slices of the sample (SPEC.md §5.1.1): one slice
        // per key from the root note up. Empty = no slicing, the
        // whole trim plays on every key (today's single-sample
        // behaviour). slicesEnabled=false also plays the whole
        // trim, but keeps the detected slices in the file so
        // slicing can be turned back on without re-importing.
        std::vector<Slice> slices;
        bool slicesEnabled = true;

        // ------------------------------------------------------------------
        // JSON (SPEC.md §9). dryDb == -60 is written as null, matching
        // the spec's example ("dryDb": null).
        // ------------------------------------------------------------------
        juce::var toVar() const
        {
            auto* obj = new juce::DynamicObject();
            obj->setProperty ("version", 2);
            obj->setProperty ("name", name);
            obj->setProperty ("mode", modeToString (mode));
            obj->setProperty ("sample", sample);
            obj->setProperty ("rootNote", rootNote);
            obj->setProperty ("tune", tune);
            obj->setProperty ("attackMs", attackMs);
            obj->setProperty ("releaseMs", releaseMs);
            obj->setProperty ("gainDb", gainDb);
            obj->setProperty ("pan", pan);
            obj->setProperty ("glideMs", glideMs);
            obj->setProperty ("key", juce::String (ScaleLock::keyName (key)));
            obj->setProperty ("scale", ScaleLock::scaleToString (scale));
            obj->setProperty ("pitchSt", pitchSt);
            obj->setProperty ("transposeSt", transposeSt);
            obj->setProperty ("formant", formant);

            auto* mix = new juce::DynamicObject();
            mix->setProperty ("dryDb", dryDb <= -59.9f ? juce::var() : juce::var (dryDb));
            mix->setProperty ("voiceDb", voiceDb);
            mix->setProperty ("reverbDb", reverbDb);
            obj->setProperty ("mix", juce::var (mix));

            auto* reverb = new juce::DynamicObject();
            reverb->setProperty ("type", reverbType);
            reverb->setProperty ("mix", reverbMix);
            reverb->setProperty ("size", reverbSize);
            reverb->setProperty ("damping", reverbDamping);
            reverb->setProperty ("width", reverbWidth);
            obj->setProperty ("reverb", juce::var (reverb));

            auto* delay = new juce::DynamicObject();
            delay->setProperty ("time", delayTime);
            delay->setProperty ("mix", delayMix);
            delay->setProperty ("feedback", delayFeedback);
            obj->setProperty ("delay", juce::var (delay));

            obj->setProperty ("effectsOn", effectsOn);
            obj->setProperty ("reverbOn", reverbOn);
            obj->setProperty ("delayOn", delayOn);
            obj->setProperty ("trimStartSec", trimStartSec);
            obj->setProperty ("trimEndSec", trimEndSec);
            if (! slices.empty())
            {
                juce::Array<juce::var> sliceArr;
                for (const auto& s : slices)
                {
                    juce::Array<juce::var> pair;
                    pair.add (s.startSec);
                    pair.add (s.endSec);
                    sliceArr.add (juce::var (pair));
                }
                obj->setProperty ("slices", juce::var (sliceArr));
            }
            obj->setProperty ("slicesEnabled", slicesEnabled);
            return juce::var (obj);
        }

        juce::String toJson() const
        {
            return juce::JSON::toString (toVar(), true);
        }

        // JUCE 9's DynamicObject::getProperty has no default-value
        // overload, so missing properties are handled here: a void
        // (missing or JSON null) value falls back to `fallback`.
        static juce::var propertyOr (const juce::DynamicObject* obj, const char* name,
                                     const juce::var& fallback)
        {
            const juce::var value = obj->getProperty (juce::Identifier (name));
            return value.isVoid() ? fallback : value;
        }

        static bool fromVar (const juce::var& v, Preset& out)
        {
            if (! v.isObject())
                return false;

            auto* obj = v.getDynamicObject();
            if (obj == nullptr)
                return false;

            out.name        = propertyOr (obj, "name", "Default Preset").toString();
            out.mode        = modeFromString (propertyOr (obj, "mode", "Chop").toString());
            out.sample      = propertyOr (obj, "sample", "").toString();
            out.rootNote    = (int) propertyOr (obj, "rootNote", 60);
            out.tune        = (float) propertyOr (obj, "tune", 0.0);
            // Preset version 1 stored tune in whole semitones;
            // version 2 stores cents. Migrate old files so a
            // saved +2 st still sounds +2 st (200 cents). Files
            // with no version field are treated as version 1.
            if ((int) propertyOr (obj, "version", 1) < 2)
                out.tune *= 100.0f;
            out.attackMs    = (float) propertyOr (obj, "attackMs", 2.0);
            out.releaseMs   = (float) propertyOr (obj, "releaseMs", 120.0);
            out.gainDb      = (float) propertyOr (obj, "gainDb", 0.0);
            out.pan         = (float) propertyOr (obj, "pan", 0.0);
            out.glideMs     = (float) propertyOr (obj, "glideMs", 0.0);
            out.pitchSt     = (float) propertyOr (obj, "pitchSt", 0.0);
            out.transposeSt = (float) propertyOr (obj, "transposeSt", 0.0);
            out.formant     = (float) propertyOr (obj, "formant", 0.0);
            out.effectsOn   = (bool) propertyOr (obj, "effectsOn", true);
            out.reverbOn    = (bool) propertyOr (obj, "reverbOn", true);
            out.delayOn     = (bool) propertyOr (obj, "delayOn", true);
            // melodyOn / melodyPattern are deliberately NOT read:
            // Melody was removed (2026-11-28), so old files that
            // still carry them load with those fields ignored.
            out.trimStartSec = (double) propertyOr (obj, "trimStartSec", 0.0);
            out.trimEndSec   = (double) propertyOr (obj, "trimEndSec", 0.0);
            out.slices.clear();
            if (auto slicesVar = obj->getProperty ("slices"); slicesVar.isArray())
            {
                for (const auto& item : *slicesVar.getArray())
                {
                    if (! item.isArray() || item.getArray()->size() < 2)
                        continue;
                    Slice s;
                    s.startSec = (double) (*item.getArray())[0];
                    s.endSec = (double) (*item.getArray())[1];
                    if (s.endSec > s.startSec)
                        out.slices.push_back (s);
                }
            }
            out.slicesEnabled = (bool) propertyOr (obj, "slicesEnabled", true);

            const juce::String keyName = propertyOr (obj, "key", "C").toString();
            out.key = 0;
            static const char* names[] = { "C", "C#", "D", "D#", "E", "F",
                                           "F#", "G", "G#", "A", "A#", "B" };
            for (int i = 0; i < 12; ++i)
                if (keyName.equalsIgnoreCase (names[i]))
                    out.key = i;

            out.scale = ScaleLock::scaleFromString (propertyOr (obj, "scale", "Chromatic").toString());

            if (auto mix = obj->getProperty ("mix"); mix.isObject())
            {
                auto* m = mix.getDynamicObject();
                const juce::var dry = m->getProperty ("dryDb");
                // An explicit null in the file is a saved -inf
                // (toVar writes null for dryDb <= -59.9), so it
                // still loads as -60. A missing dryDb is the new
                // default, 0.0 dB.
                out.dryDb    = m->hasProperty ("dryDb")
                    ? (dry.isVoid() ? -60.0f : (float) dry) : 0.0f;
                out.voiceDb  = (float) propertyOr (m, "voiceDb", 0.0);
                out.reverbDb = (float) propertyOr (m, "reverbDb", -12.0);
            }

            if (auto reverb = obj->getProperty ("reverb"); reverb.isObject())
            {
                auto* r = reverb.getDynamicObject();
                out.reverbType    = propertyOr (r, "type", "Hall").toString();
                out.reverbMix     = (float) propertyOr (r, "mix", 0.50);
                out.reverbSize    = (float) propertyOr (r, "size", 0.60);
                out.reverbDamping = (float) propertyOr (r, "damping", 0.50);
                out.reverbWidth   = (float) propertyOr (r, "width", 1.0);
            }

            if (auto delay = obj->getProperty ("delay"); delay.isObject())
            {
                auto* d = delay.getDynamicObject();
                out.delayTime     = propertyOr (d, "time", "1/4 Dotted").toString();
                out.delayMix      = (float) propertyOr (d, "mix", 0.25);
                out.delayFeedback = (float) propertyOr (d, "feedback", 0.35);
            }

            return true;
        }

        static bool fromJson (const juce::String& json, Preset& out)
        {
            return fromVar (juce::JSON::parse (json), out);
        }

        // A fresh preset for a newly imported sample.
        static Preset forNewSample (const juce::String& name,
                                    const juce::String& sampleRelativePath,
                                    int rootNote, Mode mode,
                                    double trimStartSec, double trimEndSec)
        {
            Preset p;
            p.name = name;
            p.mode = mode;
            p.sample = sampleRelativePath;
            p.rootNote = rootNote;
            p.trimStartSec = trimStartSec;
            p.trimEndSec = trimEndSec;
            modeDefaultAttackRelease (mode, p.attackMs, p.releaseMs);
            return p;
        }
    };
}
