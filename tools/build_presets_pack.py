#!/usr/bin/env python3
"""Build the PHRAZE factory preset pack from presets.zip.

Reads ~/workspace/user/files/presets.zip (or an extracted dir),
cleans up names, categorises, decodes MP3s to WAV, and writes an
expansion-pack bundle under ~/workspace/phraze/Presets/:

  Presets/
    README.md
    manifest.json
    expansions/<Category>/presets/<Title>.json
    expansions/<Category>/samples/<file>.wav

The audio is NOT committed to the repo (too large, ~200 MB);
this script + manifest.json are the reproducible source of truth.
Run:  python3 tools/build_presets_pack.py [--dry-run]

Naming rules (documented in Presets/README.md):
- Strip the Looperman ID prefix (looperman-[la]-NNNNNNN-NNNNNNN-).
- Hyphens/underscores become spaces; collapse whitespace.
- Fix typos: dril->drill, earie->eerie, acappela->acapella,
  indiant->indian.
- Drop a trailing "sample" (everything is a sample); keep "loop".
- Strip a leading producer handle followed by "-x-" (prodbyzapz-x-).
- Title-case, but keep BPM ("140 BPM"), key ("C Minor", "B Major")
  and note-range ("D3-A5") tokens readable.
- Keep the root-note token where one exists (the d3-a5 range).

Category rules (single category per file, first match wins):
- solo short "ahh" vocal files (the 4 non-Looperman files) -> Vocal Ahhs
- acapella MP3s (looperman-a-*) -> Acapellas
- filename contains "drill" -> Drill Choir (renamed to "Sus Choir"
  by the user, see CATEGORY_RENAME)
- filename contains gospel/church/sunday-service/angels/soulful -> Gospel Choir
- filename contains ambient/dreamy/ethereal/cinematic/mystical/pad/
  reversed/washed -> Ambient Choir
- otherwise -> Choir Loops

User renames (2026-11-28): the cleaned titles are renamed per
RENAME in this file, and the titles in REMOVED are dropped
completely — the pack is 53 presets, not 68.

Mode rule: duration <= 2.0 s -> Chop, otherwise Note.
Root note: explicit note token in the filename (the d3-a5 range ->
D3, the bottom of the range); otherwise the HPS-detected root
from tools/roots.json (built by tools/detect_roots.py, the
Python twin of Source/PitchDetector.cpp); otherwise C3 (60).
The old pack defaulted every root to C3, which is why most
presets played the wrong note (the detune). One kept preset
(Stock Rap, unpitched speech) has no detection and stays C3.
Key/scale: from a clear key token in the filename
("_C_minor", "_B_major", "-in-d-minor"); otherwise C / Chromatic.
Files over the 60 s import cap are skipped, never cut.
"""
import json
import os
import re
import shutil
import subprocess
import sys
import wave
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
ZIP = Path.home() / "workspace/user/files/presets.zip"
EXTRACT = Path("/tmp/presets-extract/presets")
OUT = REPO / "Presets"
MAX_SECONDS = 60.0

# ---------------- categorisation ----------------
ACAPELLA_PREFIX = "looperman-a-"
SOLO_AHH = {
    "acappela-vocal-ahh-female.wav",
    "ahh-female-elegant-vocal_B_major.wav",
    "nelly-style-vocal-ahh_120bpm_C_minor.wav",
    "trance-female-vox-ahh.wav",
}

def categorise(name: str) -> str:
    low = name.lower()
    if name in SOLO_AHH:
        return "Vocal Ahhs"
    if low.startswith(ACAPELLA_PREFIX):
        return "Acapellas"
    if "drill" in low or "dril" in low:
        return "Drill Choir"
    if any(k in low for k in ("gospel", "church", "sunday-service", "angels", "soulful")):
        return "Gospel Choir"
    if any(k in low for k in ("ambient", "dreamy", "ethereal", "cinematic",
                               "mystical", "pad", "reversed", "washed")):
        return "Ambient Choir"
    return "Choir Loops"

# ---------------- name cleanup ----------------
TYPO_FIX = {
    "dril": "drill",
    "earie": "eerie",
    "acappela": "acapella",
    "indiant": "indian",
}
PRODUCER_LEAD = ("prodbyzapz-x-",)

def clean_title(filename: str) -> str:
    stem = Path(filename).stem
    # Strip the Looperman ID prefix.
    stem = re.sub(r"^looperman-[la]-\d+-\d+-", "", stem)
    # Strip a leading producer handle followed by -x-.
    for p in PRODUCER_LEAD:
        if stem.startswith(p):
            stem = stem[len(p):]
    # Normalise a note range (d3-a5) BEFORE separators become spaces.
    stem = re.sub(r"\b([a-gA-G])(\d)-([a-gA-G])(\d)\b",
                  lambda m: m.group(1).upper() + m.group(2) + "-" + m.group(3).upper() + m.group(4), stem)
    # Separators to spaces.
    s = re.sub(r"[_-]+", " ", stem)
    s = re.sub(r"\s+", " ", s).strip()
    # Re-join a note range the separator step split (D3 A5 -> D3-A5).
    s = re.sub(r"\b([A-G])(\d)\s+([A-G])(\d)\b", r"\1\2-\3\4", s)
    # Typo fixes (whole words).
    words = []
    for w in s.split(" "):
        words.append(TYPO_FIX.get(w.lower(), w))
    s = " ".join(words)
    # Drop a trailing "sample".
    s = re.sub(r"\s+sample$", "", s, flags=re.I)
    # "part4" -> "Part 4", standalone "p2" -> "Pt 2".
    s = re.sub(r"\bpart(\d)", r"Part \1", s, flags=re.I)
    s = re.sub(r"\bp(\d)\b", r"Pt \1", s, flags=re.I)
    # Contractions.
    s = re.sub(r"\bcant\b", "Can't", s, flags=re.I)
    s = re.sub(r"\bdont\b", "Don't", s, flags=re.I)
    # Normalise BPM / key tokens before title-casing.
    s = re.sub(r"(\d+)\s*bpm", r"\1 BPM", s, flags=re.I)
    s = re.sub(r"\b([A-G])\s+(minor|major)\b",
               lambda m: m.group(1).upper() + " " + m.group(2).capitalize(), s, flags=re.I)
    # Title-case, preserving tokens that already carry capitals/digits.
    out = []
    for w in s.split(" "):
        if re.match(r"^[A-G]\d?-[A-G]\d?$", w) or w in ("BPM", "Pt"):
            out.append(w)
        elif re.search(r"\d", w):
            # Capitalise a leading lowercase letter (rasputin1963).
            out.append(w[0].upper() + w[1:] if w[0].islower() else w)
        elif w.lower() in ("x", "ii", "iii", "iv", "v"):
            out.append(w.upper() if w.lower() != "x" else "x")
        else:
            out.append(w.capitalize())
    s = " ".join(out)
    # "X" between artists reads better lower-case: "Kanye x J Cole".
    s = re.sub(r"\s+X\s+", " x ", s)
    return s

# ---------------- audio info ----------------
def wav_duration(path: Path) -> float:
    with wave.open(str(path), "rb") as w:
        return w.getnframes() / w.getframerate()

def mp3_info(path: Path):
    def probe(args):
        out = subprocess.run(
            ["ffprobe", "-v", "error", "-show_entries", args,
             "-of", "csv=p=0", str(path)],
            capture_output=True, text=True, check=True).stdout.strip()
        return out
    dur = float(probe("format=duration").split(",")[0])
    stream = probe("stream=sample_rate,channels").splitlines()
    if stream:
        parts = stream[0].split(",")
        sr = int(parts[0]) if parts else 44100
    else:
        sr = 44100
    return dur, sr, 2

def decode_mp3_to_wav(src: Path, dst: Path):
    subprocess.run(
        ["ffmpeg", "-y", "-v", "error", "-i", str(src),
         "-ac", "2", "-ar", "44100", "-sample_fmt", "s16", str(dst)],
        check=True)

# ---------------- root note / key ----------------
NOTE_SEMITONE = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}

def parse_root_note_token(filename: str):
    """Bottom of a note range (d3-a5 -> D3), or None."""
    m = re.search(r"\b([a-gA-G])(\d)\s*-\s*([a-gA-G])(\d)\b", filename)
    if m:
        return (int(m.group(2)) + 2) * 12 + NOTE_SEMITONE[m.group(1).upper()]
    return None

def load_detected_roots():
    """tools/roots.json: source filename -> detected MIDI root."""
    path = REPO / "tools" / "roots.json"
    if not path.exists():
        return {}
    with open(path) as f:
        data = json.load(f)
    return {name: int(v["midi"]) for name, v in data.items()}

def resolve_root_note(filename: str, detected: dict) -> int:
    """Precedence: filename token > HPS-detected pitch > C3 (60).
    Mirrors SampleImporter::loadFile (SPEC.md §5.1)."""
    token = parse_root_note_token(filename)
    if token is not None:
        return token
    if filename in detected:
        return detected[filename]
    return 60

def parse_key_scale(filename: str):
    low = filename.lower()
    m = re.search(r"([a-g])[\s_-]?(minor|major)\b", low)
    if m:
        key = NOTE_SEMITONE[m.group(1).upper()]
        return key, "Minor" if m.group(2) == "minor" else "Major"
    return 0, "Chromatic"

KEY_NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]

# ---------------- preset JSON (matches Source/Preset.h schema) ----------------
def preset_json(title, mode, sample_rel, root, key, scale):
    attack, release = (2.0, 120.0) if mode == "Chop" else (80.0, 500.0)
    return {
        "version": 2,
        "name": title,
        "mode": mode,
        "sample": sample_rel,
        "rootNote": root,
        "tune": 0.0,
        "attackMs": attack,
        "releaseMs": release,
        "gainDb": 0.0,
        "pan": 0.0,
        "glideMs": 0.0,
        "key": KEY_NAMES[key],
        "scale": scale,
        "pitchSt": 0.0,
        "transposeSt": 0.0,
        "formant": 0.0,
        "mix": {"dryDb": 0.0, "voiceDb": 0.0, "reverbDb": -12.0},
        "reverb": {"type": "Hall", "mix": 0.5, "size": 0.6,
                   "damping": 0.5, "width": 1.0},
        "delay": {"time": "1/4 Dotted", "mix": 0.25, "feedback": 0.35},
        "effectsOn": True, "reverbOn": True, "delayOn": True,
        "trimStartSec": 0.0, "trimEndSec": 0.0,
    }

# ---------------- user renames / removals (2026-11-28) ----------------
# The user renamed the factory presets and removed the ones not
# listed. Keys are the cleaned titles clean_title() produces;
# values are the user's new names, used verbatim. The "Drill
# Choir" category is renamed to "Sus Choir". Any preset whose
# cleaned title is in REMOVED is dropped completely.
CATEGORY_RENAME = {"Drill Choir": "Sus Choir"}

RENAME = {
    # Vocal Ahhs
    "Acapella Vocal Ahh Female": "Female Ether Ahh",
    "Trance Female Vox Ahh": "Female Punchy Ahh",
    "Nelly Style Vocal Ahh 120 BPM C Minor": "Nelly Ahh",
    # Gospel Choir
    "Atonement Church Choir": "Choir of Angels I",
    "Choir Of Angels": "Choir of Angels II",
    "Choir Of Angels 3": "Choir of Angels III",
    "Give Me Refuge Childrens Gospel Choir": "Youth Gospel Choir",
    "Gospel Choir x Kanye Soulful": "Ye Gospel Choir",
    "Sunday Service Kanye x J Cole Choir": "Ye Cole Choir",
    "Lights Trap Gospel Choir": "Trap Gospel Choir I",
    "Washed Out Church Choir": "Bassy Choir",
    # Choir Loops
    "Awaken Freya Female Choir": "Female Nord Choir",
    "Bright Choir": "Bright Morning Choir I",
    "Bulgarian Choir Loop Don't Explain": "Bulgar Choir",
    "Can't Let Go Pt 2 Melodic Choir": "Melodic Choir",
    "Choir In D Minor": "Melodic D Minor Choir",
    "Choir": "Siren Choir",
    "Cubeatz Choir By Rasmus Oskar": "Oskar Choir",
    "Eerie Choir By Rasmus Oskar": "Dark Oskar Choir",
    "Epic Choir Vocals Idol Brebeats x Lian Wolf": "Glass Idol",
    "Epic Choir Vocals Phantom Brebeats x Lian Wolf": "Phantom Down",
    "Evil Choir Loop 02": "Cheap Bassy Choir",
    "Female Soprano Choir": "Female Soprano Choir",
    "Foreign Choir Melody 140 BPM": "Foreign Lands",
    "Fwym 145 BPM Choir Loop Kanye Type Loop": "Ye FWYM Choir",
    "Kanye Choir": "Trina Choir",
    "Metro Boomin Choir II Rasmus Oskar": "Metro Oskar Choir",
    "Poison Pack 5 Choir": "Gregor Choir",
    "Rasputin1963 M F Ooh Choir": "Glass Ooh",
    "Rasputin1963 Superfattened Soul Choir": "Superfat Choir",
    "Ricobeatz Encore Choir 3 Of 3 Loops": "Encore Choir",
    "Sending Me Melodic Choir": "Bright Morning Choir II",
    "Soft Retro Male Oohs": "Male Retro Choir",
    "Stack It Up Choir Melody 150 BPM": "Chill Choir",
    "The Demon Choir": "Gothic Choir I",
    "Violation Choir": "Gothic Choir II",
    "Whacked Pt 2 Choir Melody 160 BPM": "Thick Gothic Choir",
    # Ambient Choir
    "Choir Pad": "High Choir Pad",
    "Cinematic Choir Pad Its A Movie Collection": "Movie Choir",
    "Hellion Emotional Ambient Choir Vocals": "Emotional Choir",
    "Mystical Voices": "Mystic Choir Pad",
    "Reversed Female Choir": "Female Reversed Choir",
    # Drill Choir (category renamed to Sus Choir)
    "Dark Drill Choir And Pad Melody": "Dark Melodies Choir",
    "Drill Choir Vocal Loop Ooh": "Female Dark Melodies Choir",
    "Epic Drill Trap Choir Maseli": "Female Maseli Choir I",
    "Epic Drill Trap Choir 2 Maseli": "Female Maseli Choir II",
    "Extinct Drill Choir": "Gargoyle Choir",
    "Female Choir Drill": "Reconing Choir",
    # Acapellas
    "Feel What I Feel": "Nordic Siren Choir",
    "Kanye Type Low Male Voice Choir Soul Vocal": "Ye Low Chant",
    "Lyrical Rap Verse": "Stock Rap",
    "Pray For The Days Chorus With Indian Chant": "Native Chant",
    "Simple Chanting Capella Loop": "Eastern Chant",
}

REMOVED = {
    # Vocal Ahhs
    "Ahh Female Elegant Vocal B Major",
    # Gospel Choir
    "Choirs And Angels 2",
    "Heaven x Church Choir",
    # Choir Loops
    "Amazing Choir Hook",
    "Cavernous Male Choir",
    "Hbsamples Hbs Inferno Choir D3-A5 104 BPM",
    "Metro Boomin x Gunna Type Loop Choir",
    "Modal Choral Oohs",
    "Old School Ooh Choir",
    "Ys Production Choir Simple Melody",
    # Ambient Choir
    "Ambient Pad Choir",
    "Angel Choir Pad Part 4",
    "Dreamy Ethereal Choir 1",
    # Drill Choir
    "Ying Yang Choir Drill",
    # Acapellas
    "Rock The Party",
}

def safe_filename(title: str) -> str:
    s = re.sub(r'[\\/:*?"<>|]', "", title)
    s = re.sub(r"\s+", " ", s).strip()
    return s or "Preset"

def main():
    dry_run = "--dry-run" in sys.argv
    if not EXTRACT.is_dir():
        print(f"extract dir missing: {EXTRACT} (unzip presets.zip first)")
        return 1

    files = sorted(EXTRACT.glob("*.wav")) + sorted(EXTRACT.glob("*.mp3"))
    detected_roots = load_detected_roots()
    rows = []
    skipped = []
    removed = []
    for f in files:
        if f.suffix.lower() == ".wav":
            dur = wav_duration(f)
            sr = 44100
        else:
            dur, sr, _ch = mp3_info(f)
        if dur > MAX_SECONDS:
            skipped.append((f.name, round(dur, 1), "over 60 s import cap"))
            continue
        cat = CATEGORY_RENAME.get(categorise(f.name), categorise(f.name))
        title = clean_title(f.name)
        if title in REMOVED:
            removed.append((f.name, title))
            continue
        if title not in RENAME:
            print(f"ERROR: no rename for {title!r} ({f.name}) — update RENAME/REMOVED")
            return 1
        title = RENAME[title]
        mode = "Chop" if dur <= 2.0 else "Note"
        root = resolve_root_note(f.name, detected_roots)
        key, scale = parse_key_scale(f.name)
        rows.append({"src": f, "category": cat, "title": title,
                     "duration": round(dur, 2), "sampleRate": sr,
                     "mode": mode, "rootNote": root, "key": key, "scale": scale})

    # Deduplicate titles within a category.
    seen = {}
    for r in rows:
        k = (r["category"], r["title"])
        if k in seen:
            seen[k] += 1
            r["title"] = f"{r['title']} {seen[k]}"
        else:
            seen[k] = 1
        r["sampleFile"] = safe_filename(r["title"]) + ".wav"
        r["presetFile"] = safe_filename(r["title"]) + ".json"

    # Report.
    from collections import Counter
    print(f"files: {len(rows)} kept, {len(skipped)} skipped, {len(removed)} removed by user list")
    print("by category:", dict(Counter(r["category"] for r in rows)))
    print("by mode:", dict(Counter(r["mode"] for r in rows)))
    print("skipped:")
    for name, dur, why in skipped:
        print(f"  {name} ({dur}s) — {why}")
    print("removed:")
    for name, title in removed:
        print(f"  {name} — {title}")
    print()
    print(f"{'category':14s} {'title':52s} {'mode':6s} {'dur':>6s} {'root':>4s} {'key/scale'}")
    for r in sorted(rows, key=lambda r: (r["category"], r["title"])):
        print(f"{r['category']:14s} {r['title'][:52]:52s} {r['mode']:6s} "
              f"{r['duration']:6.2f} {r['rootNote']:4d} {KEY_NAMES[r['key']]} {r['scale']}")

    if dry_run:
        return 0

    # Write the pack.
    if OUT.exists():
        shutil.rmtree(OUT)
    total_bytes = 0
    manifest = []
    for r in rows:
        pack_dir = OUT / "expansions" / r["category"]
        samples_dir = pack_dir / "samples"
        presets_dir = pack_dir / "presets"
        samples_dir.mkdir(parents=True, exist_ok=True)
        presets_dir.mkdir(parents=True, exist_ok=True)
        dst_wav = samples_dir / r["sampleFile"]
        if r["src"].suffix.lower() == ".wav":
            shutil.copyfile(r["src"], dst_wav)
        else:
            decode_mp3_to_wav(r["src"], dst_wav)
        total_bytes += dst_wav.stat().st_size
        js = preset_json(r["title"], r["mode"], "samples/" + r["sampleFile"],
                         r["rootNote"], r["key"], r["scale"])
        (presets_dir / r["presetFile"]).write_text(json.dumps(js, indent=2) + "\n")
        manifest.append({
            "title": r["title"], "category": r["category"],
            "sourceFile": r["src"].name,
            "sampleFile": r["sampleFile"], "presetFile": r["presetFile"],
            "durationSec": r["duration"], "sampleRate": r["sampleRate"],
            "mode": r["mode"], "rootNote": r["rootNote"],
            "key": KEY_NAMES[r["key"]], "scale": r["scale"],
        })

    (OUT / "manifest.json").write_text(json.dumps(
        {"pack": "PHRAZE Factory Presets (presets.zip)",
         "presets": manifest,
         "skipped": [{"file": n, "durationSec": d, "reason": w}
                     for n, d, w in skipped]}, indent=2) + "\n")

    readme = """# PHRAZE Factory Presets — from presets.zip

This is the prepared expansion-pack bundle built from the user's
`presets.zip` (73 audio files). It is NOT committed to the repo:
the audio is ~200 MB, which would bloat the repository.

## Install

Copy the `expansions/` folders into your PHRAZE soundbank's
`expansions/` folder (the soundbank path is shown in the plugin's
Settings menu). Each category folder is one expansion pack, so the
preset menu groups presets by category. Restart or rescan the
soundbank and the presets appear in the preset menu.

## Contents

See `manifest.json` for the full list (title, category, source
file, duration, mode, root note, key/scale).

## How it was built

`tools/build_presets_pack.py` reproduces this bundle from
`~/workspace/user/files/presets.zip`. Run it with `--dry-run` to
review the names, categories and modes before writing files.

- Names: the user renamed every preset (see RENAME in
  tools/build_presets_pack.py) and removed 15 that are not
  listed there, so the pack is 53 presets. The Looperman ID
  prefix is stripped, hyphens become spaces, typos are fixed
  (dril->drill, earie->eerie, acappela->acapella,
  indiant->indian), a trailing "sample" is dropped, BPM/key/
  range tokens are kept readable. Root notes are HPS-detected
  from the audio (tools/roots.json); a filename note token
  would win, but no kept file carries one, and the one
  unpitched file (Stock Rap) falls back to C3.
- Categories (first match wins): Vocal Ahhs (the four short solo
  "ahh" vocals), Acapellas (the Looperman acapella MP3s), Sus
  Choir (renamed from Drill Choir), Gospel Choir, Ambient
  Choir, Choir Loops.
- Mode: duration <= 2.0 s -> Chop, otherwise Note (longer phrases
  sustain; the user can switch mode on the faceplate).
- Trim: the full file is kept (trimStart 0, trimEnd 0 = to end);
  playback is capped by the mode (Chop 2 s, Note 10 s).
- MP3s are decoded to 16-bit 44.1 kHz stereo WAV, matching the
  plugin's import behaviour. Files over the 60 s import cap are
  skipped, never cut (listed in manifest.json under "skipped").
"""
    (OUT / "README.md").write_text(readme)
    print(f"\nwrote {len(rows)} presets, {total_bytes/1e6:.1f} MB -> {OUT}")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
