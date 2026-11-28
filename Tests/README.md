# PHRAZE tests

Real tests, not fake passing tests. Every assertion checks actual
behaviour of the code it names; a failure prints the file and line
and the test binary exits non-zero.

## What is tested

- `test_scale_lock.cpp` — the Key/Scale tables: which notes are in
  scale, scale degrees, chord steps, note names, and the per-mode
  max lengths and default Attack/Release/Decay/Sustain.
- `test_trim_math.cpp` — the import math: root-note parsing from
  filenames, trim clamping (mode max, 0.1 s minimum, shrink from
  the end), the first-above-threshold scan, region extraction with
  the 5 ms fades, and supported file extensions.
- `test_preset_json.cpp` — preset JSON: a full round-trip, the
  `dryDb: null` rule for -inf, malformed input rejected, missing
  fields falling back to defaults, and `forNewSample` picking up
  the mode's default Attack/Release.
- `test_plugin_render.cpp` — the whole audio path, unhosted: the
  processor renders silence with no sample, real audio when a note
  is played, silence again after note-off + release, audio from
  MIDI 12 (a vocal note, not a keyswitch), audio an octave up
  (varispeed at another pitch), the MIDI scale filter, the
  Trim-view preview, and a Chord-mode triad (no 7th). The sine
  sample is generated in the test; no audio fixture is bundled
  with the plugin, which ships empty.
- `test_utf8_strings.cpp` — JUCE 9's `String(const char*)` reads
  bytes as Latin-1, so every non-ASCII user-visible string must go
  through `juce::String::fromUTF8`. This test locks in that the
  "-∞ dB" text decodes to U+221E (and that a plain literal decodes
  to the mojibake "â", so the trap stays visible), and that the
  Dry level parameter's text at its minimum is exactly "-∞ dB".

## Running

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target PhrazeTests -j2
./build/PhrazeTests
```

The test binary links the real plugin sources (including the
editor), so it also catches compile errors in the UI code. It
uses the plugin target's generated `JuceHeader.h`.

## Acceptance checklist (for a release)

- [ ] `PhrazeTests` passes.
- [ ] The Windows VST3 loads in FL Studio and the faceplate
      matches the mockup (see UI-SPEC.md).
- [ ] Import a vocal, trim it, save a preset, reload the project:
      the preset and sample come back.
- [ ] The Key dropdown changes the Key; the GUI keyboard is
      scale-locked and the piano roll is not.
- [ ] MIDI Learn binds a CC to a knob and the binding survives a
      reload.
