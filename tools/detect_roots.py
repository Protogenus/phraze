#!/usr/bin/env python3
"""HPS pitch detection for the PHRAZE factory preset pack.

Runs the same algorithm as Source/PitchDetector.cpp over the
pack's sample WAVs and writes the detected roots to
tools/roots.json, keyed by the original source filename from
presets.zip. The builder (tools/build_presets_pack.py) reads
roots.json and applies the detected root where the filename
carries no note token. Run:  python3 tools/detect_roots.py

Algorithm (identical in the C++ detector):
  1. Mix to mono. Take the loudest 16384-sample window (hop
     4096); RMS below -60 dBFS -> no detection (silence).
  2. Hann window, 16384-point FFT, magnitude spectrum.
  3. Log-HPS on a 0.25-bin grid over 65-1000 Hz: the sum of
     log magnitudes at harmonics 1..5, with linear interpolation
     of the spectrum at fractional bins. (Plain per-bin HPS
     collapses when harmonics fall between bins, and picks
     subharmonics on bass-heavy material; interpolation fixes
     both.)
  4. Parabolic interpolation of the log-HPS peak -> frequency.
  5. Harmonic support: if fewer than 3 of the 5 harmonic slots
     exceed 1% of the strongest magnitude in range, there is no
     harmonic series (a near-pure tone) -> fall back to the
     strongest spectral peak in range.
  6. Confidence gates (both must pass):
     - level: peak log-HPS minus the median log-HPS over the
       grid, >= 6.0 (white noise scores 2.6-3.3).
     - prominence: peak log-HPS minus the highest log-HPS about
       one semitone away, >= 1.5 (pink noise scores 0.0-0.9,
       real detections 2.4+).
  7. MIDI = round(69 + 12*log2(f/440)), clamped to 24..96.

Calibrated on synthetic sines/vowels/chords at known pitches
(all exact), white/pink noise and silence (all rejected), and
the 53 pack files (all detected, weakest real scores: level
7.8, prominence 2.4).

Inputs: the built pack's sample WAVs, read from the cleanup
worktree's Presets/ (~/workspace/phraze-cleanup/Presets) — the
exact audio the presets reference — plus Presets/manifest.json
for the source-file mapping.
"""
import json
import math
from pathlib import Path

import numpy as np
from scipy.io import wavfile

FFT_SIZE = 16384
HOP = 4096
MIN_HZ = 65.0
MAX_HZ = 1000.0
HPS_FACTORS = (1, 2, 3, 4, 5)
RMS_FLOOR = 0.001  # -60 dBFS
SUPPORT_FRACTION = 0.01  # harmonic slot counts if > 1% of max magnitude
MIN_SUPPORT = 3
MIN_LEVEL = 6.0
MIN_PROMINENCE = 1.5
NOTE_NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]


def note_name(midi: int) -> str:
    return f"{NOTE_NAMES[midi % 12]}{midi // 12 - 2}"


def detect_root(mono: np.ndarray, sample_rate: int):
    """Return (midi, freq_hz, level, prominence) or None."""
    if len(mono) < FFT_SIZE:
        return None

    best_rms = 0.0
    best_start = 0
    for start in range(0, len(mono) - FFT_SIZE + 1, HOP):
        seg = mono[start:start + FFT_SIZE]
        rms = float(np.sqrt(np.mean(seg * seg)))
        if rms > best_rms:
            best_rms = rms
            best_start = start
    if best_rms < RMS_FLOOR:
        return None

    window = mono[best_start:best_start + FFT_SIZE].astype(np.float64)
    window *= np.hanning(FFT_SIZE)
    mag = np.abs(np.fft.rfft(window))
    bin_hz = sample_rate / FFT_SIZE
    nyquist_bin = FFT_SIZE // 2

    def mag_at(fbin: float) -> float:
        i = int(math.floor(fbin))
        frac = fbin - i
        if i < 0:
            return 0.0
        if i + 1 >= len(mag):
            return float(mag[-1]) if i < len(mag) else 0.0
        return float(mag[i] * (1.0 - frac) + mag[i + 1] * frac)

    lo_bin = MIN_HZ / bin_hz
    hi_bin = MAX_HZ / bin_hz
    max_mag = float(np.max(mag[int(math.ceil(lo_bin)):int(math.floor(hi_bin)) + 1]))

    # Log-HPS on a 0.25-bin grid.
    grid = {}
    k = lo_bin
    while k <= hi_bin:
        grid[k] = sum(math.log(mag_at(k * h) + 1e-12) for h in HPS_FACTORS)
        k += 0.25
    keys = sorted(grid)
    best_k = max(keys, key=lambda kk: grid[kk])
    best_h = grid[best_k]

    # Confidence gates.
    level = best_h - float(np.median(list(grid.values())))
    semi_bins = best_k * (2.0 ** (1.0 / 12.0) - 1.0)
    away = [v for kk, v in grid.items()
            if semi_bins * 0.8 <= abs(kk - best_k) <= semi_bins * 1.5]
    prominence = best_h - max(away) if away else 0.0
    if level < MIN_LEVEL or prominence < MIN_PROMINENCE:
        return None

    # Parabolic interpolation of the log-HPS peak.
    i = keys.index(best_k)
    if 0 < i < len(keys) - 1:
        a, b, c = grid[keys[i - 1]], grid[keys[i]], grid[keys[i + 1]]
        denom = a - 2.0 * b + c
        shift = 0.5 * (a - c) / denom if abs(denom) > 1e-12 else 0.0
        shift = max(-0.5, min(0.5, shift))
    else:
        shift = 0.0
    f_hps = (best_k + shift * 0.25) * bin_hz

    # Harmonic support: a near-pure tone has no harmonic series,
    # so the HPS peak is meaningless there — use the strongest
    # spectral peak instead.
    support = sum(1 for h in HPS_FACTORS
                  if mag_at(best_k * h) > SUPPORT_FRACTION * max_mag)
    if support < MIN_SUPPORT:
        mseg = mag[int(math.ceil(lo_bin)):int(math.floor(hi_bin)) + 1]
        j = int(np.argmax(mseg))
        peak_bin = int(math.ceil(lo_bin)) + j
        # Parabolic interpolation on log magnitude (same as the
        # C++ detector): the raw bin is up to half a bin off,
        # ~2% at the bottom of the range.
        if 0 < peak_bin < len(mag) - 1:
            a = math.log(mag[peak_bin - 1] + 1e-12)
            b = math.log(mag[peak_bin] + 1e-12)
            c = math.log(mag[peak_bin + 1] + 1e-12)
            denom = a - 2.0 * b + c
            shift = 0.5 * (a - c) / denom if abs(denom) > 1e-12 else 0.0
            shift = max(-0.5, min(0.5, shift))
            freq = (peak_bin + shift) * bin_hz
        else:
            freq = peak_bin * bin_hz
    else:
        freq = f_hps

    midi = int(round(69 + 12 * math.log2(freq / 440.0)))
    midi = max(24, min(96, midi))
    return midi, freq, level, prominence


def main():
    repo = Path(__file__).resolve().parent.parent
    cleanup_pack = Path.home() / "workspace/phraze-cleanup/Presets"
    manifest = json.loads((cleanup_pack / "manifest.json").read_text())
    out = {}
    rows = []
    for entry in manifest["presets"]:
        sample = (cleanup_pack / "expansions" / entry["category"]
                  / "samples" / entry["sampleFile"])
        sr, data = wavfile.read(str(sample))
        mono = (data.astype(np.float64).mean(axis=1) if data.ndim == 2
                else data.astype(np.float64))
        if data.dtype == np.int16:
            mono /= 32768.0
        elif data.dtype == np.int32:
            mono /= 2147483648.0
        result = detect_root(mono, sr)
        rows.append((entry["title"], entry["sourceFile"], result))
        if result is not None:
            midi, freq, level, prom = result
            out[entry["sourceFile"]] = {
                "midi": midi, "note": note_name(midi),
                "freqHz": round(freq, 1),
                "level": round(level, 2), "prominence": round(prom, 2),
            }

    print(f"{'title':28s} {'detected':>8s} {'freq':>7s} {'level':>6s} {'prom':>6s}")
    undetected = 0
    for title, src, result in sorted(rows):
        if result is None:
            print(f"{title[:28]:28s} {'---':>8s}")
            undetected += 1
        else:
            midi, freq, level, prom = result
            print(f"{title[:28]:28s} {note_name(midi):>8s} {freq:7.1f} "
                  f"{level:6.2f} {prom:6.2f}")
    print(f"\ndetected {len(out)}/53, undetected {undetected}")
    if out:
        levels = sorted(v["level"] for v in out.values())
        proms = sorted(v["prominence"] for v in out.values())
        print(f"level: min {levels[0]:.2f} (threshold {MIN_LEVEL}), "
              f"prominence: min {proms[0]:.2f} (threshold {MIN_PROMINENCE})")

    dest = repo / "tools" / "roots.json"
    dest.write_text(json.dumps(out, indent=2, sort_keys=True) + "\n")
    print(f"wrote {dest} ({len(out)} entries)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
