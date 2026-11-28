#pragma once

#include <JuceHeader.h>

// MelodyPattern — a melody pattern: a sequence of MIDI notes
// loaded from a .mid file (built-in patterns from the Melodies/
// folder, or user melodies saved from the piano roll).
//
// The pattern is stored RELATIVE: each note's pitch is absolute
// as written in the file, and the pattern's ROOT is its first
// note (chronologically; ties broken by lowest pitch). When the
// user presses a key, every pattern note is shifted by
// (pressedKey - rootNote), so the melody starts on the pressed
// key. That is the transposition rule, and it is documented here
// because it is the one thing the piano roll and the sequencer
// must agree on.
//
// MelodySequencer is pure logic (no audio, no GUI): given a
// pattern, a trigger note and a tempo it produces the note
// on/off events for each block, so it can be unit-tested without
// a processor. The processor applies the events to its voice
// synths (and applies the scale lock there, since the sequencer
// does not know the Key/Scale).
namespace Melody
{
    struct Note
    {
        int note = 60;            // MIDI pitch as written in the file
        double startBeats = 0.0;  // start, in beats from the pattern start
        double durationBeats = 0.25; // length, in beats (0.25 = one 16th)
        float velocity = 0.9f;    // 0.0-1.0
    };

    struct Pattern
    {
        juce::String name;     // display name, e.g. "Arp_01_A"
        juce::String category; // Melodies, Arpeggios, Chords, Bass, Riffs, Drums, User
        juce::String file;     // relative path, e.g. "Arpeggios/Arp_01_A.mid" or "User/My Melody.mid"
        int rootNote = 60;     // first note (chronologically; ties: lowest pitch)
        double bpm = 120.0;    // the file's tempo, or 120 when it has none
        std::vector<Note> notes; // sorted by startBeats, then pitch

        bool isValid() const { return ! notes.empty(); }

        // Total length of the pattern, in beats (end of the last
        // note). 0 when empty.
        double lengthBeats() const;

        // Load from raw MIDI file bytes. Returns false when the
        // bytes are not a readable MIDI file. Merges every track
        // into one sequence (a pattern is the whole file: a Chords
        // file's simultaneous notes stay simultaneous). Tempo comes
        // from the first tempo meta event; fallbackBpm when the
        // file has none.
        static bool loadFromMidi (const void* data, size_t size, Pattern& out,
                                  double fallbackBpm = 120.0);

        // Write the pattern as a Type 0 MIDI file (one track, 480
        // ticks per quarter note, tempo meta event). Used by the
        // piano roll to save user melodies.
        bool writeToMidiFile (const juce::File& file) const;
    };

    // One sequencer event for a block: a note-on or note-off at a
    // sample offset within the block.
    struct Event
    {
        int sampleOffset = 0; // samples into the block
        int note = 60;        // transposed MIDI pitch
        bool isOn = true;
        float velocity = 0.9f;
    };

    // MelodySequencer — plays a Pattern, transposed to a trigger
    // note, at a tempo. Position is kept in beats (not samples),
    // so a tempo change mid-pattern does not drift the timing:
    // each block advances by numSamples / samplesPerBeat at the
    // tempo given for that block.
    //
    // The sequencer does NOT know the Key/Scale or the vocal
    // range: it emits every transposed note, and the processor
    // skips out-of-scale notes (Major/Minor) and notes outside
    // MIDI 12-95 when it applies the events. Skipping is safe
    // because the note-off for a skipped note-on is skipped the
    // same way (the same note always gives the same in-scale
    // answer).
    class Sequencer
    {
    public:
        // Start the pattern, transposed so its root lands on
        // triggerNote. Notes that transpose outside MIDI 12-95
        // are dropped from the event list at start (they can
        // never sound). A pattern with no notes, or no notes in
        // range, does not start.
        //
        // Range folding: when sampleRootNote >= 0, the trigger
        // note is folded by octaves to land in the octave
        // starting at the loaded sample's root note (root to
        // root + 12) before the transposition is computed. The
        // pattern still starts on the pressed key's pitch class
        // (the user hears it in the key they pressed), but the
        // vocal sample stays near its natural pitch instead of
        // being pitched two octaves up (thin, chipmunky) or
        // below its root (muddy). Pass -1 (the default) to
        // disable folding.
        void start (std::shared_ptr<const Pattern> pattern, int triggerNote,
                    int sampleRootNote = -1);
        void stop();
        bool isActive() const { return active; }
        int getTriggerNote() const { return triggerNote; }

        // Advance one block at the given tempo and return the
        // events (note-ons and note-offs) that fall in this
        // block, in time order (note-offs before note-ons at the
        // same time, so a retrigger on the same pitch is clean).
        // Returns an empty list when nothing is playing.
        std::vector<Event> processBlock (int numSamples, double sampleRate, double bpm);

    private:
        struct TimedEvent
        {
            double beatTime = 0.0;
            int note = 60;
            bool isOn = true;
            float velocity = 0.9f;
        };

        std::shared_ptr<const Pattern> pattern;
        std::vector<TimedEvent> events; // sorted by (beatTime, note-off first)
        double positionBeats = 0.0;     // position at the start of the current block
        size_t nextEventIndex = 0;
        int triggerNote = -1;
        bool active = false;
    };
}
