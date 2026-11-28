# PHRAZE — Built-in Melody Patterns

The built-in patterns for Melody mode. When Melody mode is enabled and you
press a piano key, the selected pattern plays transposed to that key.

**260 patterns** in 6 categories. Total size ~0.4 MB (MIDI files are tiny).
`manifest.json` lists every pattern with its category, pack, key/BPM, note
count and pitch range — that is what the Melody mode UI reads to list them.

## Categories

| Category | Count | What is in it |
|---|---:|---|
| Melodies | 81 | Lead / melody lines |
| Arpeggios | 56 | Arpeggiated patterns |
| Chords | 61 | Chord progressions, pads, plucks and stabs |
| Bass | 56 | Basslines |
| Riffs | 2 | Short riffs |
| Drums | 4 | Trance drum pattern (full + kick / clap / open hat) |

## Where they came from

The files are from five MIDI packs the user owns and supplied:

| Pack | Files used | Notes |
|---|---|---|
| Afterhours Trance MIDI Melodies (MIDI Klowd) | 30 | Named loops and melodies; sorted into Melodies (22), Chords (3), Arpeggios (3), Riffs (2) by name |
| Trance MIDI Melodies 1 (MIDI Klowd) | 45 | `RTM_Melody_01`–`45`, all Melodies |
| Trance MIDI Melodies 3 (MIDI Klowd) | 45 | LEAD 1–14 (Melodies), ARPEGGIO 1–12 + SHORT_ARPEGGIO (Arpeggios), TRANCE_BASSLINE 1–7 + DELAYED (Bass), TRANCE_PAD / GATE / PLUCK / STAB (Chords) |
| Trance MIDI Riffs & Arpeggios 2 (MIDI Klowd) | 40 | `Arp_01`–`40`, all Arpeggios; the trailing letter in the name is the key |
| Zynthion Trance MIDI Pack | 100 | 4 chord progressions in all 12 keys (138 BPM, 8 bars), split into Chords (48) and Bass (48), plus 4 drum files |

Only the `.mid` files were kept. The demo MP3s, PDFs, cover images and
macOS `__MACOSX` resource-fork files from the packs were not copied in.

## What was left out (and why)

- **48 Zynthion combined files** (`Chords and bass/<key>/<progression>.mid`).
  Each one holds the chords and the bass of one progression on two tracks.
  Its note content is byte-for-byte identical to the union of the separate
  `… - Chords.mid` and `… - Bass.mid` files for the same progression
  (verified: identical note multisets including pitch, timing and channel).
  The split files are kept because a single-part file is what Melody mode
  plays; keeping the combined copies would store the same notes twice.
- **No byte-identical duplicates** were found between packs, so nothing else
  was deduplicated.

## Naming

Original filenames are kept as-is. Zynthion and Riffs files carry their key
(and BPM for Zynthion) in the name; the Melodies 1 / Melodies 3 / Afterhours
files do not name a key, so the manifest records the tempo embedded in the
file instead where one exists. There are no filename collisions between packs
inside any category, so no pack prefixes were needed.

## User melodies

User-created melodies (from the piano-roll editor) do **not** go in this
folder. They are saved as `.mid` files in the soundbank's
`Melodies/User/` folder (created on demand when the first melody is
saved), separate from these built-in patterns, so updating the built-ins
never touches them. They appear under the **"User"** category in the
pattern picker, after the built-in categories, and play exactly like a
built-in pattern.
