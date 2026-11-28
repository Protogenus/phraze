#include "MelodyPattern.h"

namespace Melody
{
    double Pattern::lengthBeats() const
    {
        double end = 0.0;
        for (const auto& n : notes)
            end = juce::jmax (end, n.startBeats + n.durationBeats);
        return end;
    }

    bool Pattern::loadFromMidi (const void* data, size_t size, Pattern& out,
                                double fallbackBpm)
    {
        if (data == nullptr || size == 0)
            return false;

        juce::MidiFile midiFile;
        juce::MemoryInputStream stream (data, size, false);
        if (! midiFile.readFrom (stream))
            return false;

        const int ticksPerQuarter = midiFile.getTimeFormat();
        if (ticksPerQuarter <= 0)
            return false; // SMPTE time format: not a beat-based file

        struct OpenNote
        {
            int note = 0;
            int startTicks = 0;
            float velocity = 0.9f;
        };

        std::vector<Note> found;
        double bpm = fallbackBpm > 0.0 ? fallbackBpm : 120.0;
        bool foundTempo = false;

        const int numTracks = midiFile.getNumTracks();
        for (int t = 0; t < numTracks; ++t)
        {
            const juce::MidiMessageSequence* track = midiFile.getTrack (t);
            if (track == nullptr)
                continue;

            // Open note-ons, keyed by pitch (a pitch can repeat
            // before its note-off in arpeggios, so keep a queue
            // per pitch, not a single slot).
            std::map<int, std::vector<OpenNote>> open;

            for (int i = 0; i < track->getNumEvents(); ++i)
            {
                const auto& event = track->getEventPointer (i)->message;
                const int ticks = track->getEventTime (i);

                if (event.isTempoMetaEvent() && ! foundTempo)
                {
                    const double secondsPerQuarter = event.getTempoSecondsPerQuarterNote();
                    if (secondsPerQuarter > 0.0)
                    {
                        bpm = 60.0 / secondsPerQuarter;
                        foundTempo = true;
                    }
                }
                else if (event.isNoteOn())
                {
                    const int note = event.getNoteNumber();
                    OpenNote on;
                    on.note = note;
                    on.startTicks = ticks;
                    on.velocity = event.getFloatVelocity();
                    open[note].push_back (on);
                }
                else if (event.isNoteOff())
                {
                    const int note = event.getNoteNumber();
                    auto it = open.find (note);
                    if (it != open.end() && ! it->second.empty())
                    {
                        const OpenNote on = it->second.front();
                        it->second.erase (it->second.begin());
                        Note n;
                        n.note = note;
                        n.startBeats = (double) on.startTicks / (double) ticksPerQuarter;
                        n.durationBeats = juce::jmax (0.05, (double) (ticks - on.startTicks)
                                                              / (double) ticksPerQuarter);
                        n.velocity = on.velocity;
                        found.push_back (n);
                    }
                    // An unmatched note-off is ignored.
                }
            }

            // Notes still open at the end of the track get a
            // default one-16th duration.
            for (auto& pair : open)
            {
                for (const auto& on : pair.second)
                {
                    Note n;
                    n.note = on.note;
                    n.startBeats = (double) on.startTicks / (double) ticksPerQuarter;
                    n.durationBeats = 0.25;
                    n.velocity = on.velocity;
                    found.push_back (n);
                }
            }
        }

        if (found.empty())
            return false;

        std::sort (found.begin(), found.end(),
                   [] (const Note& a, const Note& b)
                   {
                       if (a.startBeats != b.startBeats)
                           return a.startBeats < b.startBeats;
                       return a.note < b.note;
                   });

        out.notes = found;
        out.bpm = bpm;
        // The root is the first note chronologically; ties are
        // broken by lowest pitch (the sort above already orders
        // same-time notes by pitch, so the first note is it).
        out.rootNote = found.front().note;
        return true;
    }

    bool Pattern::writeToMidiFile (const juce::File& file) const
    {
        if (notes.empty())
            return false;

        juce::MidiFile midiFile;
        midiFile.setTicksPerQuarterNote (480);
        juce::MidiMessageSequence track;

        // Tempo meta event (120 BPM default for a user melody;
        // the pattern's bpm when it has one).
        const int microsecondsPerQuarter = (int) std::llround (60000000.0 / juce::jmax (20.0, bpm));
        track.addEvent (juce::MidiMessage::tempoMetaEvent (microsecondsPerQuarter), 0.0);

        for (const auto& n : notes)
        {
            const double startTicks = n.startBeats * 480.0;
            const double endTicks = (n.startBeats + n.durationBeats) * 480.0;
            const uint8 velocity = (uint8) juce::jlimit (1, 127, (int) std::lround (n.velocity * 127.0f));
            track.addEvent (juce::MidiMessage::noteOn (1, n.note, velocity), startTicks);
            track.addEvent (juce::MidiMessage::noteOff (1, n.note, (uint8) 0), endTicks);
        }

        track.addEvent (juce::MidiMessage::endOfTrack(), lengthBeats() * 480.0 + 1.0);
        track.updateMatchedPairs();
        midiFile.addTrack (track);

        juce::FileOutputStream stream (file);
        if (! stream.openedOk())
            return false;
        return midiFile.writeTo (stream);
    }

    //======================================================================
    // Sequencer

    void Sequencer::start (std::shared_ptr<const Pattern> newPattern, int newTriggerNote,
                         int sampleRootNote)
    {
        stop();

        if (newPattern == nullptr || ! newPattern->isValid())
            return;

        // Fold the trigger note by octaves so the pattern's root
        // lands in the octave starting at the loaded sample's
        // root note (see the header). The pitch class is
        // unchanged — the user hears the pattern in the key they
        // pressed — but the sample is never pitched below its
        // natural pitch or more than an octave above it, so a
        // low trigger does not go muddy and a high trigger does
        // not go chipmunky.
        int effectiveTrigger = newTriggerNote;
        if (sampleRootNote >= 0)
        {
            while (effectiveTrigger > sampleRootNote + 12)
                effectiveTrigger -= 12;
            while (effectiveTrigger < sampleRootNote)
                effectiveTrigger += 12;
        }

        const int transposition = effectiveTrigger - newPattern->rootNote;
        pattern = newPattern;
        triggerNote = effectiveTrigger;
        events.clear();

        for (const auto& n : pattern->notes)
        {
            const int transposed = n.note + transposition;
            // Notes outside the vocal zone (MIDI 12-95) can never
            // sound, so they are dropped here with their note-off.
            if (transposed < 12 || transposed > 95)
                continue;
            TimedEvent on;
            on.beatTime = n.startBeats;
            on.note = transposed;
            on.isOn = true;
            on.velocity = n.velocity;
            events.push_back (on);
            TimedEvent off;
            off.beatTime = n.startBeats + n.durationBeats;
            off.note = transposed;
            off.isOn = false;
            off.velocity = 0.0f;
            events.push_back (off);
        }

        if (events.empty())
        {
            pattern = nullptr;
            triggerNote = -1;
            return;
        }

        // Time order; at the same time, note-offs first so a
        // retrigger on the same pitch is clean.
        std::sort (events.begin(), events.end(),
                   [] (const TimedEvent& a, const TimedEvent& b)
                   {
                       if (a.beatTime != b.beatTime)
                           return a.beatTime < b.beatTime;
                       // At the same time, note-offs first.
                       if (a.isOn != b.isOn)
                           return ! a.isOn;
                       return false;
                   });

        positionBeats = 0.0;
        nextEventIndex = 0;
        active = true;
    }

    void Sequencer::stop()
    {
        pattern = nullptr;
        events.clear();
        positionBeats = 0.0;
        nextEventIndex = 0;
        triggerNote = -1;
        active = false;
    }

    std::vector<Event> Sequencer::processBlock (int numSamples, double sampleRate, double bpm)
    {
        std::vector<Event> out;
        if (! active || pattern == nullptr || numSamples <= 0 || sampleRate <= 0.0)
            return out;

        const double safeBpm = bpm > 0.0 ? bpm : 120.0;
        const double samplesPerBeat = sampleRate * 60.0 / safeBpm;
        const double blockBeats = (double) numSamples / samplesPerBeat;
        const double blockEnd = positionBeats + blockBeats;

        while (nextEventIndex < events.size())
        {
            const TimedEvent& e = events[nextEventIndex];
            if (e.beatTime >= blockEnd)
                break;
            // An event at or after the block start, before the
            // block end. (An event slightly before the block
            // start can only happen if the tempo jumped; it fires
            // at offset 0 rather than being lost.)
            const double offsetBeats = juce::jmax (0.0, e.beatTime - positionBeats);
            Event ev;
            ev.sampleOffset = (int) std::llround (offsetBeats * samplesPerBeat);
            ev.sampleOffset = juce::jlimit (0, numSamples - 1, ev.sampleOffset);
            ev.note = e.note;
            ev.isOn = e.isOn;
            ev.velocity = e.velocity;
            out.push_back (ev);
            ++nextEventIndex;
        }

        positionBeats = blockEnd;

        if (nextEventIndex >= events.size())
        {
            // All events fired. The pattern is done once the
            // position has passed the last event's time; the
            // voices' release tails continue on their own.
            active = false;
            triggerNote = -1;
        }

        return out;
    }
}
