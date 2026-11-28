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
natural rate.
