#pragma once

#include <JuceHeader.h>
#include "Preset.h"

// SampleImporter — loading a user-supplied audio file and turning
// it into a chop. SPEC.md §5.1 and §5.1.1.
//
// Rules:
//  - Accept WAV, AIFF, FLAC, MP3. Import cap: 60 s / 100 MB — longer
//    files are rejected with a clear message.
//    MP3 is decoded to PCM on import (JUCE's built-in MP3 decoder,
//    already registered by AudioFormatManager::registerBasicFormats)
//    and stored as WAV in the soundbank, like every other format.
//  - File <= 2 s: imported as-is, no trim step.
//  - File > 2 s: the Trim view opens; the default selection is
//    the first 2 s after the first sample above -40 dBFS.
//  - Trim handles are restricted by mode: Chop 2 s, Chord 4 s,
//    Note 10 s, minimum 0.1 s in every mode.
//  - The FULL file is stored in the soundbank (up to the 60 s /
//    100 MB cap); the trim is a region on it (trimStartSec /
//    trimEndSec in the preset), set by the Trim view at import
//    and movable later from the main waveform's handles. The
//    stored file is never cut down to the trim.
//  - The voice fades 5 ms out at the trim end (the ADSR attack
//    covers the start), so a chop cut mid-waveform does not
//    click — the fades are live, not baked into the stored file.
//  - Root note comes from the filename (e.g. Ah-C3.wav -> C3),
//    otherwise from pitch detection on the audio (SPEC.md §5.1),
//    otherwise the root-note picker, default C3 (MIDI 60).
//    Precedence: filename token > detected pitch > C3. Detection
//    runs at import time on the message thread — never on the
//    audio thread.
class SampleImporter
{
public:
    struct LoadResult
    {
        bool ok = false;
        juce::String error; // human-readable, shown to the user
        // Shared, not by value (audit B14): the buffer is up to
        // ~23 MB, and the old by-value buffer was copied on every
        // hand-off (loadFile -> beginImport -> pendingImport ->
        // TrimView -> startPreview). The struct itself is now
        // cheap to copy; the audio lives in one shared buffer.
        std::shared_ptr<const juce::AudioBuffer<float>> buffer;
        double sourceSampleRate = 44100.0;
        double lengthSec = 0.0;
        int rootNote = 60;
        bool rootNoteFromFilename = false;
        bool rootNoteFromDetection = false;
        bool needsTrim = false; // true when the file is longer than 2 s
    };

    // Load a file for import. Does not write anything to the
    // soundbank — that happens after the user confirms the trim.
    static LoadResult loadFile (const juce::File& file);

    // Root note from a filename, e.g. "Ah-C3.wav" -> 60,
    // "Vocal_Fs2.wav" -> 54 (F#2). Octave numbers follow the
    // spec's convention: C3 = MIDI 60 (SPEC.md §5.1).
    static int parseRootNoteFromFilename (const juce::String& filename);

    // Time (seconds) of the first sample above the threshold
    // (default -40 dBFS), scanning all channels. 0 when the file
    // is silent or the threshold is never crossed.
    static double findFirstAboveThreshold (const juce::AudioBuffer<float>& buffer,
                                           double sampleRate,
                                           float thresholdDb = -40.0f);

    // Default trim selection for a long file: the first 2 s after
    // the first sample above -40 dBFS, clamped to the mode max.
    static void defaultSelection (double fileLengthSec, Phraze::Mode mode,
                                  double& startSec, double& endSec);

    // Clamp a selection to the file and to the mode's limits.
    // Minimum length 0.1 s, maximum modeMaxSeconds(mode).
    // If the selection is wider than the mode allows, it shrinks
    // from the end (SPEC.md §5.1.1).
    static void clampSelection (double fileLengthSec, Phraze::Mode mode,
                                double& startSec, double& endSec);

    // Copy [startSec, endSec) into a new buffer and apply 5 ms
    // linear fades at both ends.
    static juce::AudioBuffer<float> extractRegion (const juce::AudioBuffer<float>& buffer,
                                                   double sampleRate,
                                                   double startSec, double endSec);

    static bool isSupportedAudioFile (const juce::File& file);
};
