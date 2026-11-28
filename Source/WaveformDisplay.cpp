#include "WaveformDisplay.h"
#include "PhrazeLookAndFeel.h"

WaveformDisplay::WaveformDisplay()
{
}

void WaveformDisplay::setSample (std::shared_ptr<const juce::AudioBuffer<float>> buffer, double newSampleRate)
{
    if (buffer == sample)
        return;

    sample = buffer;
    sampleRate = newSampleRate;
    peakMin.clear();
    peakMax.clear();
    peakColumns = 0;

    if (sample != nullptr && sample->getNumSamples() > 0)
    {
        // Precompute peaks (one pass over the buffer), as in the
        // Trim dialog's waveform display.
        peakColumns = 1024;
        peakMin.assign ((size_t) peakColumns, 0.0f);
        peakMax.assign ((size_t) peakColumns, 0.0f);
        const int numSamples = sample->getNumSamples();
        const int numChannels = sample->getNumChannels();
        for (int col = 0; col < peakColumns; ++col)
        {
            const int from = (int) ((int64_t) col * numSamples / peakColumns);
            const int to = (int) ((int64_t) (col + 1) * numSamples / peakColumns);
            float mn = 0.0f, mx = 0.0f;
            for (int i = from; i < to; ++i)
            {
                for (int ch = 0; ch < numChannels; ++ch)
                {
                    const float s = sample->getSample (ch, i);
                    mn = juce::jmin (mn, s);
                    mx = juce::jmax (mx, s);
                }
            }
            peakMin[(size_t) col] = mn;
            peakMax[(size_t) col] = mx;
        }
    }

    playbackFraction = -1.0;
    repaint();
}

double WaveformDisplay::sampleLengthSec() const
{
    return (sample != nullptr && sample->getNumSamples() > 0 && sampleRate > 0.0)
        ? (double) sample->getNumSamples() / sampleRate : 0.0;
}

double WaveformDisplay::xToSeconds (int x) const
{
    const int w = getWidth();
    const double lengthSec = sampleLengthSec();
    if (w <= 0 || lengthSec <= 0.0)
        return 0.0;
    return juce::jlimit (0.0, lengthSec, (double) x / (double) w * lengthSec);
}

int WaveformDisplay::secondsToX (double seconds) const
{
    const int w = getWidth();
    const double lengthSec = sampleLengthSec();
    if (w <= 0 || lengthSec <= 0.0)
        return 0;
    return (int) (seconds / lengthSec * (double) w);
}

void WaveformDisplay::setTrim (double startSec, double endSec)
{
    // Ignore external updates while the user is dragging — the
    // drag writes through to the processor and the timer reads it
    // back, so the values agree, but ignoring avoids any feedback
    // while the handles are moving.
    if (draggingHandle != 0 || draggingSelection)
        return;

    const double lengthSec = sampleLengthSec();
    const double end = endSec > 0.0 ? endSec : lengthSec;
    if (std::abs (startSec - trimStartSec) < 1e-9 && std::abs (end - trimEndSec) < 1e-9)
        return;

    trimStartSec = juce::jlimit (0.0, lengthSec, startSec);
    trimEndSec = juce::jlimit (0.0, lengthSec, end);
    repaint();
}

void WaveformDisplay::setMode (Phraze::Mode newMode)
{
    // The mode only clamps the region while dragging; the
    // processor is the authority for the trim itself (the editor
    // timer syncs it back here), so storing the mode is enough.
    mode = newMode;
}

void WaveformDisplay::setSlices (const std::vector<std::pair<double, double>>& slices)
{
    if (slices.size() == slicesSec.size())
    {
        bool same = true;
        for (size_t i = 0; i < slices.size(); ++i)
            if (std::abs (slices[i].first - slicesSec[i].first) > 1e-9
                || std::abs (slices[i].second - slicesSec[i].second) > 1e-9)
                same = false;
        if (same)
            return;
    }
    slicesSec = slices;
    repaint();
}

void WaveformDisplay::setPlaybackFraction (double fraction)
{
    // Repaint only on a real change, so the 30 Hz editor timer
    // does not repaint a static display every tick.
    if (std::abs (fraction - playbackFraction) > 0.001)
    {
        playbackFraction = fraction;
        repaint();
    }
}

void WaveformDisplay::applyTrimChange (bool committed)
{
    if (onTrimChanged)
        onTrimChanged (trimStartSec, trimEndSec, committed);
}

void WaveformDisplay::mouseDown (const juce::MouseEvent& e)
{
    if (sample == nullptr || peakColumns == 0)
        return;

    const int startX = secondsToX (trimStartSec);
    const int endX = secondsToX (trimEndSec);

    if (std::abs (e.x - startX) <= 8)       draggingHandle = -1;
    else if (std::abs (e.x - endX) <= 8)    draggingHandle = 1;
    else if (e.x > startX && e.x < endX)
    {
        // Pressed inside the region, away from the handles:
        // drag the whole region to a new spot.
        draggingSelection = true;
        dragPressOffsetSec = xToSeconds (e.x) - trimStartSec;
    }
    else if (std::abs (e.x - startX) < std::abs (e.x - endX)) draggingHandle = -1;
    else                                    draggingHandle = 1;

    mouseDrag (e);
}

void WaveformDisplay::mouseDrag (const juce::MouseEvent& e)
{
    if (sample == nullptr || peakColumns == 0)
        return;

    const double lengthSec = sampleLengthSec();
    const double seconds = xToSeconds (e.x);

    if (draggingSelection)
    {
        // Move the whole region, same length, clamped inside
        // the file.
        const double length = trimEndSec - trimStartSec;
        double newStart = juce::jlimit (0.0, lengthSec - length,
                                        seconds - dragPressOffsetSec);
        trimStartSec = newStart;
        trimEndSec = newStart + length;
    }
    else if (draggingHandle < 0) trimStartSec = seconds;
    else if (draggingHandle > 0) trimEndSec = seconds;

    SampleImporter::clampSelection (lengthSec, mode, trimStartSec, trimEndSec);
    repaint();
    // Live update: the processor moves the playable region
    // immediately, so the next note plays the new region.
    applyTrimChange (false);
}

void WaveformDisplay::mouseUp (const juce::MouseEvent&)
{
    if (draggingHandle == 0 && ! draggingSelection)
        return;
    draggingHandle = 0;
    draggingSelection = false;
    // Commit: the editor saves the preset with the new trim.
    applyTrimChange (true);
}

void WaveformDisplay::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff0d0c14));
    g.fillRoundedRectangle (bounds, 6.0f);

    const int w = getWidth();
    const int h = getHeight();

    if (sample == nullptr || peakColumns == 0)
    {
        g.setColour (PhrazeLookAndFeel::textMuted);
        g.setFont (PhrazeLookAndFeel::bodyFont (14));
        g.drawText (juce::String::fromUTF8 ("No vocal loaded — import a file"),
                    bounds, juce::Justification::centred, true);
        return;
    }

    const float midY = (float) h * 0.5f;
    const float scale = (float) h * 0.46f;

    // Centre line.
    g.setColour (PhrazeLookAndFeel::panelBorder);
    g.drawLine (0.0f, midY, (float) w, midY, 1.0f);

    const double lengthSec = sampleLengthSec();
    const int startX = secondsToX (trimStartSec);
    const int endX = secondsToX (trimEndSec);

    // Dim the parts of the track outside the trim, so the
    // playable region stands out.
    g.setColour (juce::Colours::black.withAlpha (0.45f));
    if (startX > 0)
        g.fillRect (0.0f, 0.0f, (float) startX, (float) h);
    if (endX < w)
        g.fillRect ((float) endX, 0.0f, (float) (w - endX), (float) h);

    // The trim region tint.
    g.setColour (PhrazeLookAndFeel::accentPurple.withAlpha (0.12f));
    g.fillRect ((float) startX, 0.0f, (float) (endX - startX), (float) h);

    // The waveform, drawn from the precomputed peaks: bright
    // inside the trim, muted outside it.
    const int columns = juce::jmin (peakColumns, w);
    for (int col = 0; col < columns; ++col)
    {
        const int peakIndex = (int) ((int64_t) col * peakColumns / juce::jmax (1, w));
        const float mn = peakMin[(size_t) peakIndex];
        const float mx = peakMax[(size_t) peakIndex];
        const float x = (float) col;
        const float top = midY - mx * scale;
        const float bottom = midY - mn * scale;

        const double colTime = (double) col / (double) w * lengthSec;
        const bool inSelection = colTime >= trimStartSec && colTime <= trimEndSec;
        g.setColour (inSelection ? PhrazeLookAndFeel::accentBright.withAlpha (0.85f)
                                 : juce::Colour (0xff6d6390).withAlpha (0.5f));
        g.drawLine (x, top, x, juce::jmax (top + 1.0f, bottom), 1.0f);
    }

    // The handles: violet bars with white grip dots, as in the
    // Trim dialog.
    g.setColour (PhrazeLookAndFeel::accentBright);
    g.fillRect ((float) startX - 2.0f, 0.0f, 4.0f, (float) h);
    g.fillRect ((float) endX - 2.0f, 0.0f, 4.0f, (float) h);

    // Slice dividers: a thin violet line at each slice start
    // after the first (the first is the trim start, which already
    // has a handle). They only ever fall inside the trim, since
    // slices are detected on the trim region.
    g.setColour (PhrazeLookAndFeel::accentBright.withAlpha (0.55f));
    for (size_t i = 1; i < slicesSec.size(); ++i)
    {
        const int x = secondsToX (slicesSec[i].first);
        if (x > startX && x < endX)
            g.drawLine ((float) x, 0.0f, (float) x, (float) h, 1.0f);
    }
    g.setColour (juce::Colours::white);
    for (float y = 8.0f; y < h - 8.0f; y += 12.0f)
    {
        g.fillEllipse ((float) startX - 1.0f, y, 2.0f, 2.0f);
        g.fillEllipse ((float) endX - 1.0f, y, 2.0f, 2.0f);
    }

    // Playback position line (fraction of the full sample, so it
    // moves inside the trim region while a note plays).
    if (playbackFraction >= 0.0 && playbackFraction <= 1.0)
    {
        const float x = (float) (playbackFraction * (double) w);
        g.setColour (juce::Colours::white.withAlpha (0.9f));
        g.drawLine (x, 0.0f, x, (float) h, 2.0f);
    }
}
