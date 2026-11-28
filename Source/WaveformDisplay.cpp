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
        g.setFont (PhrazeLookAndFeel::headerFont (14));
        g.drawText (juce::String::fromUTF8 ("No vocal loaded — import a file"),
                    bounds, juce::Justification::centred, true);
        return;
    }

    const float midY = (float) h * 0.5f;
    const float scale = (float) h * 0.46f;

    // Centre line.
    g.setColour (PhrazeLookAndFeel::panelBorder);
    g.drawLine (0.0f, midY, (float) w, midY, 1.0f);

    // The waveform, drawn from the precomputed peaks.
    const int columns = juce::jmin (peakColumns, w);
    for (int col = 0; col < columns; ++col)
    {
        const int peakIndex = (int) ((int64_t) col * peakColumns / juce::jmax (1, w));
        const float mn = peakMin[(size_t) peakIndex];
        const float mx = peakMax[(size_t) peakIndex];
        const float x = (float) col;
        const float top = midY - mx * scale;
        const float bottom = midY - mn * scale;

        g.setColour (PhrazeLookAndFeel::accentBright.withAlpha (0.85f));
        g.drawLine (x, top, x, juce::jmax (top + 1.0f, bottom), 1.0f);
    }

    // Playback position line.
    if (playbackFraction >= 0.0 && playbackFraction <= 1.0)
    {
        const float x = (float) (playbackFraction * (double) w);
        g.setColour (juce::Colours::white.withAlpha (0.9f));
        g.drawLine (x, 0.0f, x, (float) h, 2.0f);
    }
}
