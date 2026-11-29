#include "SampleImporter.h"
#include "PitchDetector.h"
#include <regex>

static juce::AudioFormatManager& formatManager()
{
    static juce::AudioFormatManager manager;
    static bool initialised = false;
    if (! initialised)
    {
        manager.registerBasicFormats();
        initialised = true;
    }
    return manager;
}

bool SampleImporter::isSupportedAudioFile (const juce::File& file)
{
    const juce::String ext = file.getFileExtension().toLowerCase();
    return ext == ".wav" || ext == ".aif" || ext == ".aiff" || ext == ".flac"
        || ext == ".mp3";
}

int SampleImporter::parseRootNoteFromFilename (const juce::String& filename)
{
    const std::string stem = filename.upToLastOccurrenceOf (".", false, true).toStdString();

    // Note token: letter A-G, optional accidental (#, s = sharp,
    // b = flat), octave digit. Take the LAST match in the stem,
    // so "Ah-C3" gives C3, not the A in "Ah". The letter must
    // start the stem or follow a delimiter (space, -, _, .),
    // and the octave digit must end the stem or be followed by
    // a delimiter — otherwise a word like "Tone220" would be
    // misread as E2 and "Take1" as E1, and detection would
    // never run for those files.
    static const std::regex notePattern (R"((?:^|[^A-Za-z0-9])([A-Ga-g])([#sSb]?)(-?\d)(?![A-Za-z0-9]))");
    std::smatch match;
    std::string::const_iterator searchStart = stem.cbegin();
    int foundMidi = -1;

    while (std::regex_search (searchStart, stem.cend(), match, notePattern))
    {
        const char letter = (char) std::toupper (match[1].str()[0]);
        const std::string acc = match[2].str();
        const int octave = std::stoi (match[3].str());

        int semitone = -1;
        switch (letter)
        {
            case 'C': semitone = 0;  break;
            case 'D': semitone = 2;  break;
            case 'E': semitone = 4;  break;
            case 'F': semitone = 5;  break;
            case 'G': semitone = 7;  break;
            case 'A': semitone = 9;  break;
            case 'B': semitone = 11; break;
            default: break;
        }

        if (semitone >= 0)
        {
            if (acc == "#" || acc == "s" || acc == "S") semitone += 1;
            else if (acc == "b" || acc == "B")          semitone -= 1;

            const int midi = (octave + 2) * 12 + semitone; // C3 = 60 (SPEC.md §5.1)
            if (midi >= 0 && midi <= 127)
                foundMidi = midi;
        }

        searchStart = match.suffix().first;
    }

    return foundMidi;
}

double SampleImporter::findFirstAboveThreshold (const juce::AudioBuffer<float>& buffer,
                                                double sampleRate,
                                                float thresholdDb)
{
    const float threshold = juce::Decibels::decibelsToGain (thresholdDb);
    const int numSamples = buffer.getNumSamples();

    for (int i = 0; i < numSamples; ++i)
    {
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        {
            if (std::abs (buffer.getSample (ch, i)) > threshold)
                return (double) i / sampleRate;
        }
    }

    return 0.0;
}

void SampleImporter::defaultSelection (double fileLengthSec, Phraze::Mode mode,
                                       double& startSec, double& endSec)
{
    // Default selection: the first 2 s of the file, clamped to the
    // mode's limits. (The Trim view computes its own default from
    // the first sample above -40 dBFS; this helper is the plain
    // from-the-start default and is currently unused by the UI.)
    startSec = 0.0;
    endSec = juce::jmin (fileLengthSec, 2.0);
    clampSelection (fileLengthSec, mode, startSec, endSec);
}

void SampleImporter::clampSelection (double fileLengthSec, Phraze::Mode mode,
                                     double& startSec, double& endSec)
{
    const double maxLen = Phraze::modeMaxSeconds (mode);
    const double minLen = 0.1;

    startSec = juce::jlimit (0.0, fileLengthSec, startSec);
    endSec   = juce::jlimit (0.0, fileLengthSec, endSec);

    if (endSec - startSec > maxLen)
        endSec = startSec + maxLen; // shrink from the end

    if (endSec - startSec < minLen)
    {
        endSec = startSec + minLen;
        if (endSec > fileLengthSec)
        {
            endSec = fileLengthSec;
            startSec = juce::jmax (0.0, endSec - minLen);
        }
    }
}

juce::AudioBuffer<float> SampleImporter::extractRegion (const juce::AudioBuffer<float>& buffer,
                                                        double sampleRate,
                                                        double startSec, double endSec)
{
    // Clamp to the buffer: an unclamped start/end could read
    // past the end (or before the start) of the sample. A
    // degenerate region (end <= start after clamping) yields an
    // empty buffer rather than a negative-size one.
    const int numBufferSamples = buffer.getNumSamples();
    const int startSample = juce::jlimit (0, numBufferSamples, (int) std::llround (startSec * sampleRate));
    const int endSample   = juce::jlimit (0, numBufferSamples, (int) std::llround (endSec * sampleRate));
    const int numSamples  = juce::jmax (0, endSample - startSample);

    juce::AudioBuffer<float> region (buffer.getNumChannels(), numSamples);
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        region.copyFrom (ch, 0, buffer, ch, startSample, numSamples);

    // 5 ms linear fades at both ends (SPEC.md §5.1).
    const int fadeSamples = (int) std::llround (0.005 * sampleRate);
    const int fade = juce::jmin (fadeSamples, numSamples / 2);
    for (int i = 0; i < fade; ++i)
    {
        const float gain = (float) i / (float) fade;
        for (int ch = 0; ch < region.getNumChannels(); ++ch)
        {
            region.setSample (ch, i, region.getSample (ch, i) * gain);
            region.setSample (ch, numSamples - 1 - i,
                              region.getSample (ch, numSamples - 1 - i) * gain);
        }
    }

    return region;
}

SampleImporter::LoadResult SampleImporter::loadFile (const juce::File& file)
{
    LoadResult result;

    if (! file.existsAsFile())
    {
        result.error = "File not found: " + file.getFileName();
        return result;
    }

    if (! isSupportedAudioFile (file))
    {
        result.error = "Unsupported file type. Import WAV, AIFF, FLAC or MP3.";
        return result;
    }

    // Import cap: 100 MB (SPEC.md §5.1.1).
    if (file.getSize() > 100 * 1024 * 1024)
    {
        result.error = juce::String::fromUTF8 ("File is larger than 100 MB — trim it and try again.");
        return result;
    }

    std::unique_ptr<juce::AudioFormatReader> reader (formatManager().createReaderFor (file));
    if (reader == nullptr)
    {
        result.error = "Could not read this audio file.";
        return result;
    }

    result.sourceSampleRate = reader->sampleRate;
    result.lengthSec = (double) reader->lengthInSamples / reader->sampleRate;

    // Import cap: 60 seconds (SPEC.md §5.1.1).
    if (result.lengthSec > 60.0)
    {
        result.error = juce::String::fromUTF8 ("File is longer than 60 seconds — trim it to under 60 seconds and try again.");
        return result;
    }

    juce::AudioBuffer<float> buffer ((int) reader->numChannels,
                                     (int) reader->lengthInSamples);
    reader->read (&buffer, 0, (int) reader->lengthInSamples, 0, true, true);
    result.buffer = std::make_shared<const juce::AudioBuffer<float>> (std::move (buffer));

    const int fromName = parseRootNoteFromFilename (file.getFileName());
    if (fromName >= 0)
    {
        result.rootNote = fromName;
        result.rootNoteFromFilename = true;
    }
    else
    {
        // No note token: detect the pitch from the audio.
        // Unpitched material (speech, noise) returns no
        // detection and falls back to C3 as before. The
        // buffer is a shared_ptr after the audit (B14); the
        // detector takes a plain reference, so dereference it.
        const Phraze::DetectedPitch detected =
            Phraze::PitchDetector::detectRootNote (*result.buffer, result.sourceSampleRate);
        if (detected.found)
        {
            result.rootNote = detected.midiNote;
            result.rootNoteFromDetection = true;
        }
        else
        {
            result.rootNote = 60; // C3 default
        }
    }

    result.needsTrim = result.lengthSec > 2.0;
    result.ok = true;
    return result;
}
