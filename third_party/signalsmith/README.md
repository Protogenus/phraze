# Signalsmith Stretch (vendored)

Duration-preserving pitch shifting for PHRAZE's voices. The
voice reads the sample at its natural rate and this library
shifts the pitch without changing the duration, so a chop
played an octave up is the same length as at the root.

Source: https://github.com/signalsmith-audio/signalsmith-stretch
(header `signalsmith-stretch.h`, version 1.3.2) and its
dependency https://github.com/signalsmith-audio/linear
(`signalsmith-linear/stft.h` + `signalsmith-linear/fft.h`).
Both are MIT licensed (see LICENSE-stretch.txt and
LICENSE-linear.txt). No modifications to the vendored files.

Only these three headers are vendored; the repos' tests,
examples, CMake files and web demos are not included. The
FFT uses the libraries' built-in backend (no
`SIGNALSMITH_USE_*` define), so no platform FFT files are
needed.

Used by `Source/PhrazeVoice.cpp` (via a pimpl, so the
headers are only parsed there). The voice configures the
stretcher with `presetCheaper` (2 channels, host rate),
sets the transpose in semitones per note, primes it with
`outputSeek` at note start so the first output aligns with
the trim start, then streams the sample through it at the
natural rate. Since 2026-11-28 the voice also calls
`setFormantSemitones (0.0f, true)`: the stretcher's
formant compensation re-imposes each input frame's
spectral envelope on the shifted spectrum, so the pitch
moves but the vowel (formants) stays put. The fundamental
estimate is left on auto-detect — passing an explicit
base made the envelope estimate too smooth and the
correction did nothing (measured on a synthetic vowel).

The compensation also scales the overall level down by
a shift- and signal-dependent factor (measured: +12 st
sine 0.38x, vowel 0.67x, soft "ooh" 0.35x), so the voice
adds a feedforward RMS-matching AGC around the stretcher
(`VoicePitchShifter::process` in `Source/PhrazeVoice.cpp`,
not part of this library): per chunk it measures the
input and output RMS, smooths a gain toward input/output
(fast attack 0.3, slow release 0.05, clamped to 0.25-8x),
and applies it to the output. It is a broadband gain, so
it restores the level without moving the formants
(measured: sine/vowel/ooh all 1.02-1.14x at +7/+12/+16 st,
vowel band energies unchanged). The gain resets to 1.0 on
`outputSeek` (new note) and holds when the input is silent
(so the shifter's tail flush is not boosted).
