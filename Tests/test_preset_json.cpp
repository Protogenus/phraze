// Preset JSON tests (Preset.h): round-trip, the dryDb null
// rule, and malformed input.
#include "test_harness.h"
#include "Preset.h"

void runPresetJsonTests()
{
    // A preset with distinctive values in every field.
    Phraze::Preset p;
    p.name = "Test Chop";
    p.mode = Phraze::Mode::Chord;
    p.sample = "samples/Ah-C3.wav";
    p.rootNote = 62;
    p.tune = 50.0f; // cents (preset version 2)
    p.attackMs = 5.0f;
    p.releaseMs = 300.0f;
    p.gainDb = -3.0f;
    p.pan = -25.0f;
    p.glideMs = 80.0f;
    p.key = 7;
    p.scale = ScaleLock::Scale::Minor;
    p.pitchSt = 2.0f;
    p.transposeSt = -2.0f;
    p.formant = 0.5f;
    p.dryDb = -60.0f; // -inf: written as null
    p.voiceDb = -3.0f;
    p.reverbDb = -6.0f;
    p.reverbType = "Room";
    p.reverbMix = 0.5f;
    p.reverbSize = 0.7f;
    p.reverbDamping = 0.4f;
    p.reverbWidth = 0.8f;
    p.delayTime = "1/8";
    p.delayMix = 0.1f;
    p.delayFeedback = 0.2f;
    p.effectsOn = false;
    p.trimStartSec = 0.1;
    p.trimEndSec = 1.5;

    const juce::String json = p.toJson();

    // dryDb == -60 is written as JSON null (SPEC.md §9).
    CHECK (json.contains ("\"dryDb\": null"));

    Phraze::Preset q;
    CHECK (Phraze::Preset::fromJson (json, q));
    CHECK (q.name == "Test Chop");
    CHECK (q.mode == Phraze::Mode::Chord);
    CHECK (q.sample == "samples/Ah-C3.wav");
    CHECK (q.rootNote == 62);
    CHECK_NEAR (q.tune, 50.0, 1e-6);
    CHECK_NEAR (q.attackMs, 5.0, 1e-6);
    CHECK_NEAR (q.releaseMs, 300.0, 1e-6);
    CHECK_NEAR (q.gainDb, -3.0, 1e-6);
    CHECK_NEAR (q.pan, -25.0, 1e-6);
    CHECK_NEAR (q.glideMs, 80.0, 1e-6);
    CHECK (q.key == 7);
    CHECK (q.scale == ScaleLock::Scale::Minor);
    CHECK_NEAR (q.pitchSt, 2.0, 1e-6);
    CHECK_NEAR (q.transposeSt, -2.0, 1e-6);
    CHECK_NEAR (q.formant, 0.5, 1e-6);
    CHECK_NEAR (q.dryDb, -60.0, 1e-6); // null reads back as -60
    CHECK_NEAR (q.voiceDb, -3.0, 1e-6);
    CHECK_NEAR (q.reverbDb, -6.0, 1e-6);
    CHECK (q.reverbType == "Room");
    CHECK_NEAR (q.reverbMix, 0.5, 1e-6);
    CHECK_NEAR (q.reverbSize, 0.7, 1e-6);
    CHECK_NEAR (q.reverbDamping, 0.4, 1e-6);
    CHECK_NEAR (q.reverbWidth, 0.8, 1e-6);
    CHECK (q.delayTime == "1/8");
    CHECK_NEAR (q.delayMix, 0.1, 1e-6);
    CHECK_NEAR (q.delayFeedback, 0.2, 1e-6);
    CHECK (q.effectsOn == false);
    CHECK_NEAR (q.trimStartSec, 0.1, 1e-9);
    CHECK_NEAR (q.trimEndSec, 1.5, 1e-9);

    // A finite dryDb round-trips as a number, not null.
    {
        Phraze::Preset a;
        a.dryDb = -12.0f;
        Phraze::Preset b;
        CHECK (Phraze::Preset::fromJson (a.toJson(), b));
        CHECK_NEAR (b.dryDb, -12.0, 1e-6);
        CHECK (! a.toJson().contains ("\"dryDb\": null"));
    }

    // Malformed input is rejected, not silently accepted.
    {
        Phraze::Preset bad;
        CHECK (! Phraze::Preset::fromJson ("{ this is not json", bad));
        CHECK (! Phraze::Preset::fromJson ("", bad));
        CHECK (! Phraze::Preset::fromJson ("[]", bad));
    }

    // A missing field falls back to its default.
    {
        Phraze::Preset minimal;
        CHECK (Phraze::Preset::fromJson ("{\"name\": \"Bare\"}", minimal));
        CHECK (minimal.name == "Bare");
        CHECK (minimal.mode == Phraze::Mode::Chop);
        CHECK (minimal.rootNote == 60);
        CHECK_NEAR (minimal.dryDb, 0.0, 1e-6); // missing dryDb = new default (0.0 dB)
        CHECK_NEAR (minimal.reverbDb, -12.0, 1e-6); // missing reverbDb = new default
    }

    // The Mix Reverb default is -12 dB: the reverb sits behind
    // the vocal instead of level with it. An explicit 0.0 still
    // round-trips as 0.0 — the default never overwrites a value.
    {
        Phraze::Preset fresh;
        CHECK_NEAR (fresh.reverbDb, -12.0, 1e-6);
        CHECK_NEAR (fresh.dryDb, 0.0, 1e-6);
        CHECK_NEAR (fresh.voiceDb, 0.0, 1e-6);

        Phraze::Preset a;
        Phraze::Preset aBack;
        CHECK (Phraze::Preset::fromJson (a.toJson(), aBack));
        CHECK_NEAR (aBack.reverbDb, -12.0, 1e-6); // default round-trips

        Phraze::Preset loud;
        loud.reverbDb = 0.0f;
        Phraze::Preset back;
        CHECK (Phraze::Preset::fromJson (loud.toJson(), back));
        CHECK_NEAR (back.reverbDb, 0.0, 1e-6); // explicit 0.0 preserved
        CHECK (loud.toJson().contains ("\"reverbDb\": 0"));
    }

    // forNewSample picks up the mode's default Attack/Release.
    {
        auto chop = Phraze::Preset::forNewSample ("X", "samples/X.wav", 60,
                                                  Phraze::Mode::Chop, 0.0, 2.0);
        CHECK_NEAR (chop.attackMs, 2.0, 1e-6);
        CHECK_NEAR (chop.releaseMs, 120.0, 1e-6);
        auto note = Phraze::Preset::forNewSample ("Y", "samples/Y.wav", 60,
                                                  Phraze::Mode::Note, 0.0, 2.0);
        CHECK_NEAR (note.attackMs, 80.0, 1e-6);
        CHECK_NEAR (note.releaseMs, 500.0, 1e-6);
    }

    // Tune is cents in preset version 2. A version-1 file stored
    // whole semitones, so its tune migrates x100 on load (+2 st
    // still sounds +2 st). New files write version 2 and their
    // tune round-trips unchanged.
    {
        Phraze::Preset oldVersion;
        CHECK (Phraze::Preset::fromJson (
            "{\"version\": 1, \"name\": \"Old\", \"tune\": 2.0}", oldVersion));
        CHECK_NEAR (oldVersion.tune, 200.0, 1e-6);

        Phraze::Preset noVersion;
        CHECK (Phraze::Preset::fromJson (
            "{\"name\": \"NoVer\", \"tune\": -1.0}", noVersion));
        CHECK_NEAR (noVersion.tune, -100.0, 1e-6); // no version field = version 1

        Phraze::Preset newVersion;
        CHECK (Phraze::Preset::fromJson (
            "{\"version\": 2, \"name\": \"New\", \"tune\": 200.0}", newVersion));
        CHECK_NEAR (newVersion.tune, 200.0, 1e-6);

        Phraze::Preset written;
        written.tune = 50.0f;
        CHECK (written.toJson().contains ("\"version\": 2"));
        Phraze::Preset readBack;
        CHECK (Phraze::Preset::fromJson (written.toJson(), readBack));
        CHECK_NEAR (readBack.tune, 50.0, 1e-6);
    }
}
