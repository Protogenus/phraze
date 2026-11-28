# PHRAZE — Vocal Instrument

A vocal chop sampler VST3 / AU / Standalone, built from scratch in JUCE 9.
Users import their own vocals/audio; the plugin ships empty (no demo
samples, no built-in library). See `SPEC.md` in `~/workspace/voxana-re/`
for the build spec and `UI-SPEC.md` for the UI spec.

## Building

### Windows (supported — MSVC via GitHub Actions)

Push to `main` (or run the workflow manually) and download the
`PHRAZE-Windows-VST3` artifact from the Actions run. The workflow
(`.github/workflows/windows.yml`) builds with Microsoft's compiler on
`windows-latest` and fetches JUCE 9.0.5 itself, so the repo does not
vendor JUCE. Drop the `PHRAZE.vst3` folder into your VST3 folder.

### Linux (dev / test only)

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target PHRAZE_All -j2
ctest --test-dir build --output-on-failure
```

JUCE is expected at `third_party/JUCE` (clone `--branch 9.0.5`).

## Layout

- `Source/` — plugin code (processor, editor, engine, UI components)
- `Tests/` — real tests (scale lock, trim math, preset JSON, render, UTF-8)
- `cmake/` — MinGW cross-compile toolchain and supplemental headers
  (legacy; the supported Windows build is MSVC via Actions)
- `UI-SPEC.md` — authoritative UI layout/labels/styling
- `WINDOWS-BUILD.md` — notes on the MinGW cross-build attempt
