# PHRAZE — VOCAL INSTRUMENT: UI Specification

**Source:** user's structured specification, 2026-11-28, reproduced
here so the build can follow it without needing OCR.
**Mockup file:** `~/workspace/voxana-re/work/ui/PHRAZE-mockup-final-ui.png`
(1536×1024). Design size 1536×1024 (3:2).
**Status:** authoritative for layout, labels, states, and styling.
Where this file and SPEC.md §8 disagree, this file wins for the UI.

**Change applied (user decision, 2026-11-28):** the Voice Controls
knobs read Pitch, Glide, **Attack, Release** — not Expression /
Randomize as in the original mockup. Same positions, size, style.
See §4A and the note at the end of §6.

**Golden rule (user decision, 2026-11-28):** no demos, toys,
mockups, placeholders, example data, or fake UI elements. The
mockup's example `.wav` filenames are OCR/mockup info — ignore
them completely, never add them in any form. The library ships
empty and shows only files the user adds. The "five rows" in the
mockup is an example count, not a fixed count.

## 1. Overall Aesthetic & Layout Skeleton

Theme: Dark futuristic/cyberpunk audio plugin UI with deep
charcoal/obsidian panels (#0d0c14–#1c192b), subtle metallic/beveled
borders, and glowing violet/purple (#8b5cf6 / #a855f7), blue
(#3b82f6), and lime/chartreuse green (#84cc16) accents.

Grid / Flex Structure:

- Top Header Bar (full width): Brand logo/title on left, preset
  selector in center, action icon buttons on right.
- Upper Workspace (3 columns): VOCAL LIBRARY (left, ~33%),
  WAVEFORM (center, ~45%), TRANSPOSE / FORMANT
  (right, ~22%).
- Lower Workspace (3 columns): VOICE CONTROLS (left, ~39%),
  MIX (center, ~21%), EFFECTS (right, ~40%).
- Full-Width Virtual Piano Keyboard (spanning bottom above
  status bar).
- Bottom Status Bar (compact single row).

## 1A. Fonts (Google Fonts, embedded — user decision, 2026-11-28)

The TTF files live in `Assets/Fonts/` and are compiled into the
plugin as binary data (`juce_add_binary_data`, `PhrazeBinaryData`),
so the plugin does not depend on the fonts being installed on the
user's machine. They load at runtime via
`juce::Typeface::createSystemTypefaceFor` (PhrazeLookAndFeel).

- **Audiowide** (Regular) — the display font. The PHRAZE logo,
  and all value readouts: Pitch, Glide, Attack, Release,
  Transpose, Formant, Reverb Mix/Size, Delay Mix/Feedback.
- **Orbitron** (Regular + Bold) — the header/titles font. Panel
  titles (VOCAL LIBRARY, WAVEFORM, VOICE CONTROLS, MIX,
  EFFECTS) in Orbitron Bold 18 pt, and the "VOCAL INSTRUMENT"
  subtitle.
- **Inter** (Regular, Medium, Bold) — the body font. Everything
  else: labels, buttons, dropdowns, the status bar, the Vocal
  Library file list, the TrimView text, popup menus.
- **DejaVu Sans** (system font, not embedded) — only the three Mix
  readouts (Dry/Voice/Reverb), because they show "-∞ dB" at the
  minimum and none of Audiowide, Orbitron or Inter contains the
  ∞ glyph (U+221E). Verified by inspecting the font files.

## 2. Top Header Bar

Left — Logo & Title:

- Icon: Vertical soundwave/equalizer bars in a gradient from
  cyan/blue to purple/pink.
- Title text: PHRAZE (wide/futuristic geometric sans-serif,
  uppercase, light/white).
- Subtitle text: VOCAL INSTRUMENT (small tracked-out uppercase
  underneath).

Center — Preset Bar:

- Previous preset button (◀) and Next preset button (▶) on the
  left of the selector.
- Dropdown select box showing "Default Preset" with a down
  arrow (▼).

Right — Utility Icon Buttons (3 square dark buttons):

- Save (floppy disk icon)
- Delete (trash can icon)
- Settings (gear icon)

## 3. Upper Workspace

### A. VOCAL LIBRARY (Top-Left Panel)

- Panel Header: small purple diamond + VOCAL LIBRARY (18 pt).
- No dropzone and no drag-and-drop: import is via the Browse...
  button only (dark bordered button, at the bottom of the panel).
- The panel is the full library: presets AND imported audio in
  one list (user decision, 2026-11-28).
  - Presets first, grouped by pack (same grouping as the header
    preset menu): a muted section header with the pack name,
    then one row per preset. Clicking a preset row loads it.
    The current preset's row is highlighted.
  - Imported samples below, under a "Samples" section header:
    one row per file the user has added, with a music note icon
    and the real filename. Clicking a sample row loads it as the
    current sound.
  - The list ships empty — on first open there are no rows.
  - The mockup shows example filenames in the list. Ignore them
    completely — they are OCR/mockup info, not content, and must
    never be added to the product in any form. Rows show only
    files the user adds, under their real filenames.
  - Selected/Active row highlighted with a glowing purple/violet
    background and border, plus an × (remove/clear) button on
    the right. Removing a preset deletes the preset file (with
    confirmation); removing a sample deletes it from the
    soundbank (with confirmation).

### B. WAVEFORM (Top-Center Panel)

**Replaces the KEYSWITCH & SCALE zone map (user decision,
2026-11-28).** The user did not like the zone-map mini keyboard
and asked for a waveform display instead. The Scale Lock and Key
dropdowns are kept — they are functional controls — in a slim
strip above the waveform.

- Panel Header: small purple diamond + WAVEFORM (18 pt).
- Top Controls Row (2 dropdowns, slim strip):
  - Left: Label Scale Lock above dropdown showing
    Chromatic (▼).
  - Right: Label Key above dropdown showing just the note name,
    e.g. C (▼). (The old "C-1 - B-1" text read like a range and hid
    what the Key is; it now shows the note name only, so the two
    dropdowns read as one thing, e.g. "Major" + "G" = G Major.)
  - When Scale Lock is Chromatic the Key dropdown is greyed out
    (disabled), because the Key has no audible effect in
    Chromatic mode. It is enabled for Major and Minor.
- Waveform Display (below the strip, fills the rest of the
  panel):
  - Shows the FULL imported sample's waveform, drawn in the
    violet accent (#a855f7) on the dark panel background
    (#0d0c14), with a centre line in the panel border colour.
    Same palette, fonts, and rounded-corner style as the rest
    of the faceplate.
  - The trim region (the part that plays) is highlighted; the
    rest of the track is dimmed. The region has draggable
    handles at its start and end (violet bars with white grip
    dots, as in the Trim dialog): dragging a handle resizes the
    region, and dragging inside the region (away from the
    handles) moves the whole region to a new spot in the track.
    The region is clamped to the current mode's max (Chop 2 s,
    Chord 4 s, Note 10 s, minimum 0.1 s) and to the file.
    Releasing a drag saves the preset with the new trim.
  - A white playback position line moves across the waveform
    while a note is playing (a fraction of the full sample, so
    it moves inside the trim region); hidden when nothing is
    playing.
  - When no sample is loaded, shows the muted placeholder
    text "No vocal loaded — import a file" centred in the
    display.
  - The stored sample is the full imported file (SPEC.md
    §5.1.1); the trim is a region on it. Old presets whose
    stored sample is already a trimmed region simply show that
    region as their full sample.
- The keyboard has no keyswitch zone (removed 2026-11-28): every
  key from C-1 up is a vocal slice, and the scale lock (Major /
  Minor) filters the GUI keyboard and MIDI input. The Key is set
  via the dropdown only. Out-of-scale keys are greyed.
- Root-note marker (added 2026-11-28): a small white diamond with
  a violet edge sits near the bottom of the key that plays the
  loaded sample at its natural pitch (no shift). It follows the
  sample's root note (C3 by default, or the note in the filename),
  so it moves when a different sample or preset is loaded. It shows
  even when the root key is greyed out by the scale lock.

### C. TRANSPOSE & FORMANT (Top-Right Panel)

- Top Section — TRANSPOSE:
  - Header: TRANSPOSE
  - Value display box: 0 st on the left, paired with a stacked
    up/down stepper button (▲ / ▼) on the right.
- Bottom Section — FORMANT:
  - Header: FORMANT
  - Large dark rotary knob with a glowing purple/blue ring arc
    and indicator line.
  - Value readout box below knob: 0.00.

## 4. Lower Workspace

### A. VOICE CONTROLS (Bottom-Left Panel)

- Panel Header: small purple diamond + VOICE CONTROLS (18 pt)
- Four Rotary Knobs arranged evenly in a row. Each has a label
  above, a dark metallic rotary knob with a glowing purple/violet
  arc ring, and a readout box below:
  - Pitch — readout: 0 st
  - Glide — readout: 0 ms
  - Attack — readout: 2 ms
  - Release — readout: 120 ms
- **Updated version (user decision, 2026-11-28):** the mockup
  showed Expression (100 %) and Randomize (0 %) in the last two
  slots. They are replaced by Attack (2 ms) and Release
  (120 ms). Same positions, size, style — only labels, values,
  and functions change. Expression and Randomize are removed
  from the product entirely.
- **Mode switch (user decision, 2026-11-28):** a MODE row below
  the knobs — three buttons, Chop / Chord / Note, in one radio
  group. The active button glows purple. Tapping one switches
  the mode immediately (it is the "mode" parameter, saved with
  the preset) and sets the best defaults for that mode:
  Attack/Release jump to the mode's defaults (Chop 2/120 ms,
  Chord 5/300 ms, Note 80/500 ms) and Glide goes to 0, so the
  knobs move to the right values on their own. The mode used to
  be a preset property set only at import; now it is always
  visible and switchable on the faceplate. Chop = short one-shot
  chops (2 s max, monophonic —
  a new chop cuts off the previous one); Chord = a chord per key
  (4 s max, a new chord cuts off the previous one); Note =
  sustained melodic notes (10 s max, polyphonic).

### B. MIX (Bottom-Center Panel)

- Panel Header: small purple diamond + MIX (18 pt). The diamond
  is the same on every panel title (VOCAL LIBRARY, WAVEFORM,
  VOICE CONTROLS, MIX, EFFECTS). Title layout rule: the title
  text box is panelY+8 to panelY+32 in design pixels (all
  offsets scaled by the window scale), the diamond's centre is
  the title text box centre so it sits on the same line as the
  title at any window size, and the nearest content below is
  at least 2 design px below the title box — no title ever
  overlaps another element.
- Three Vertical Faders (Sliders) side-by-side. Each has a label
  above, a vertical slot with a glowing purple/violet fill bar
  and a slim pill fader thumb, and a dB readout box below:
  - Dry — fader at the top, readout: 0.0 dB
  - Voice — fader near middle/upper-middle, readout: 0.0 dB
  - Reverb — fader near the top, readout: -12.0 dB
- The fader thumb sits ON the slot (connected, no gap) — the
  mockup render shows the slider tops detached; that is an
  artefact to correct, not copy (SPEC.md §8.8).

### C. EFFECTS (Bottom-Right Panel)

- Panel Header: small purple diamond + EFFECTS (18 pt); power
  toggle button (glowing purple power icon in a dark rounded
  square) on the top-right.
- Split into Two Sub-columns by a vertical divider line:
  - Left Sub-column — Reverb:
    - Sub-label: Reverb.
    - Dropdown select: Hall (▼), with a small power toggle at
      the right end of the same row (same glowing purple power
      icon style as the master). Turning Reverb off while Delay
      stays on is supported now; the master power used to be the
      only way to turn Delay off, which also killed Reverb.
    - Two smaller rotary knobs below with glowing purple rings
      and readout boxes: Mix — 50 %; Size — 60 %
  - Right Sub-column — Delay:
    - Sub-label: Delay
    - Dropdown select: 1/4 Dotted (▼), with a small power toggle
      at the right end of the same row.
    - Two smaller rotary knobs below with glowing purple rings
      and readout boxes: Mix — 25 %; Feedback — 35 %

## 5. Bottom Piano Keyboard & Status Bar

- Virtual Piano Strip:
  - Wide multi-octave piano keyboard with standard white keys
    and raised black keys. Measured from the mockup: 40 white
    keys and 30 black keys (about 6 octaves, artist-drawn —
    reproduce the count and proportions exactly).
  - Several adjacent keys in the lower-middle section (E through
    B / C area) are illuminated in glowing purple/lavender to
    indicate active/triggered or mapped notes. In the build:
    keys light up purple when triggered, and the mapped vocal
    range shows a subtle purple tint.
- Status Bar (bottom strip):
  - Left: Glowing purple indicator dot + Ready
  - Centre: Melody toggle button, pattern picker button
    (shows the selected pattern's name, or "No pattern"),
    Edit button (opens the piano roll). The picker and Edit
    are greyed out while Melody is off.
  - Right: Radio/dot indicator + MIDI Learn, followed by
    Voices: 16

## 6. Quick Summary Checklist

Controls needed: Custom rotary knobs (with value readout boxes),
vertical faders (with dB readouts), dropdown selects, steppers
(0 st), drag-and-drop file zone + file list with active selection
& delete ×, waveform display with playback position line, bottom
playable/highlighted piano keyboard, preset bar, header icon
buttons, and effects power toggle. Melody mode: a Melody toggle,
a pattern picker button, and an Edit button in the status bar,
plus the piano roll dialog (§8).

Exact text strings to include: PHRAZE, VOCAL INSTRUMENT, Default
Preset, VOCAL LIBRARY, Browse...,
WAVEFORM, Scale Lock, Chromatic, Key, C, TRANSPOSE, 0 st, FORMANT,
0.00, VOICE CONTROLS, Pitch, Glide, 0 ms, Attack, 2 ms, Release,
120 ms, MIX, Dry, 0.0 dB, Voice, 0.0 dB, Reverb, -12.0 dB, EFFECTS,
Hall, Mix, 50 %, Size, 60 %, Delay, 1/4 Dotted, 25 %, Feedback,
Ready, MIDI Learn, Voices: 16.

File-list row filenames: none are shipped. The mockup's example
filenames are OCR/mockup info — ignore them completely, never add
them. The library ships empty; rows show only files the user adds,
under their real filenames.

Knob rules (SPEC.md §8.8): every knob has exactly ONE indicator
notch — a single line on the knob face. The mockup render shows
multiple notches on some knobs; those are artefacts. Do not
reproduce them.

## 7. Trim Sample Dialog (SPEC.md §5.1.1)

Shown when an imported file is longer than 2 s. Compact dialog
(760×480): title with filename, a Mode row (Chop / Chord / Note
radio buttons), Play and Stop buttons, the waveform with
start/end handles, an info line, and Use this chop / Cancel.

The dialog sets the INITIAL trim region on the full sample
(which is stored whole in the soundbank); it does not cut the
audio. The main waveform's handles can move the region
afterwards.

- Switching mode sets the selection to the new mode's max length
  (Chop 2 s, Chord 4 s, Note 10 s; minimum 0.1 s), anchored at
  the current start and clamped to the file — so the handles
  visibly move.
- Play starts the current selection from its start (through the
  preview player); Stop silences it.
- Clicking and holding inside the selection (away from the
  handles) and dragging moves the whole selection window to a new
  spot in the sample, same length, clamped inside the file.
  Dragging a handle still resizes that end.

## 8. Melody Mode

When Melody is on, pressing a single piano key plays a whole
melody pattern through the vocal engine, transposed so the
pattern starts on the pressed key. The pattern is a sequence of
MIDI notes from a .mid file; each pattern note triggers the
loaded vocal sample pitched to that note, through the same voice
engine as playing the key directly. The sound always comes from
the user's own loaded vocal sample — the patterns are MIDI only,
no audio.

- Transposition rule: the pattern's root is its first note
  (chronologically; ties: lowest pitch). Every pattern note is
  shifted by (pressedKey − rootNote), so the melody starts on
  the pressed key.
- Tempo: the host tempo when the host provides one, otherwise
  the pattern's own BPM (from the .mid tempo / the manifest).
- Controls (status bar, §5): a Melody toggle button (glows
  purple when on, like the active Mode button), a pattern picker
  button showing the selected pattern's name ("No pattern" when
  none is selected), and an Edit button that opens the piano
  roll. The picker and Edit are greyed out while Melody is off.
- Pattern picker (popup menu, grouped by category): Melodies,
  Arpeggios, Chords, Bass, Riffs, Drums, then User. Each item
  shows the pattern name, and its key and BPM where known
  (e.g. "Arp_01_A  (A  120 BPM)"). The current pattern is
  ticked. The last item is "Edit Melody..." (opens the piano
  roll). When no patterns are found the menu shows
  "(No melody patterns found)".
- Behaviour: pressing a new key while a pattern is playing
  restarts the pattern from the pressed key (the same choke as
  Chop mode — the new pattern replaces the old one). Releasing
  the key does not stop the pattern; it plays to its end.
  Pattern notes go through the same scale-lock and choke rules
  as direct key presses (out-of-scale pattern notes are skipped
  in Major/Minor). Melody on with no pattern selected behaves
  exactly like Melody off (a single note). Melody is an
  additional layer over Chop/Chord/Note — it does not change
  those modes.
- The Melody on/off state and the selected pattern are saved in
  the preset and in the DAW project state.

### 8A. Piano Roll Dialog ("Piano Roll - Edit Melody", 920×680)

A separate dialog for creating your own melody. Dark panels,
violet accent, Orbitron title, Inter body — the same theme as
the faceplate.

- Grid: pitch on the vertical axis (3 octaves, C2–B4 by
  default; expands to fit a loaded pattern's notes, up to
  C1–B5), time on the horizontal axis in 16th-note steps
  (2 bars by default, up to 4 bars). A piano strip on the left
  shows the note names on the C rows. Bar numbers ("Bar 1",
  "Bar 2", ...) sit above the grid.
- Interactions: click an empty cell to place a 1-step note
  (click-and-drag places and positions it in one gesture);
  drag a note to move it; drag a note's right edge to change
  its length; double-click (or right-click) a note to delete
  it. A hint line under the grid states all four.
- Name field (top left) for the melody's name; an info line
  (top right) shows the note count, bar count, and pitch range.
- Play plays the edited melody through the vocal engine at the
  pattern's root (so it sounds as written); Stop silences it.
  Save writes it as a .mid file into the soundbank's
  Melodies/User/ folder and closes the dialog; the saved
  melody is selected and appears under "User" in the pattern
  picker. Close closes without saving.
- Opening the piano roll with a pattern selected loads that
  pattern's notes into the grid for editing. A pattern longer
  than 4 bars is loaded truncated to its first 4 bars (the
  info line says so).
- Scope (v1): pitch + time + note on/off + length. No velocity
  editing, no CC lanes, no zoom.
