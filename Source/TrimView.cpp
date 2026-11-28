#include "TrimView.h"
#include "PhrazeLookAndFeel.h"

TrimView::TrimView (PhrazeAudioProcessor& proc,
                    const SampleImporter::LoadResult& result,
                    const juce::File& file,
                    CompletionCallback done)
    : processor (proc), loadResult (result), sourceFile (file), onDone (std::move (done)),
      waveform (*this)
{
    fileLengthSec = loadResult.lengthSec;

    // Default selection: the first 2 s after the first sample
    // above -40 dBFS (SPEC.md §5.1.1).
    startSec = SampleImporter::findFirstAboveThreshold (loadResult.buffer,
                                                        loadResult.sourceSampleRate);
    endSec = juce::jmin (fileLengthSec, startSec + 2.0);
    SampleImporter::clampSelection (fileLengthSec, currentMode, startSec, endSec);

    // Precompute waveform peaks (one pass over the buffer).
    peakColumns = 1024;
    peakMin.assign ((size_t) peakColumns, 0.0f);
    peakMax.assign ((size_t) peakColumns, 0.0f);
    const auto& buffer = loadResult.buffer;
    const int numSamples = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();
    for (int col = 0; col < peakColumns; ++col)
    {
        const int from = (int) ((int64_t) col * numSamples / peakColumns);
        const int to = (int) ((int64_t) (col + 1) * numSamples / peakColumns);
        float mn = 0.0f, mx = 0.0f;
        for (int i = from; i < to; ++i)
        {
            for (int ch = 0; ch < numChannels; ++ch)
            {
                const float s = buffer.getSample (ch, i);
                mn = juce::jmin (mn, s);
                mx = juce::jmax (mx, s);
            }
        }
        peakMin[(size_t) col] = mn;
        peakMax[(size_t) col] = mx;
    }

    titleLabel.setText (juce::String::fromUTF8 ("Trim Sample — ") + sourceFile.getFileName(),
                        juce::dontSendNotification);
    titleLabel.setFont (juce::Font (juce::FontOptions (18.0f, juce::Font::bold)));
    titleLabel.setColour (juce::Label::textColourId, PhrazeLookAndFeel::textLight);
    addAndMakeVisible (titleLabel);

    modeLabel.setText ("Mode:", juce::dontSendNotification);
    modeLabel.setFont (juce::Font (juce::FontOptions (14.0f)));
    modeLabel.setColour (juce::Label::textColourId, PhrazeLookAndFeel::textMuted);
    addAndMakeVisible (modeLabel);

    auto setupModeButton = [this] (juce::TextButton& button, Phraze::Mode mode)
    {
        button.setClickingTogglesState (true);
        button.setRadioGroupId (1);
        button.onClick = [this, mode] { setMode (mode); };
        addAndMakeVisible (button);
    };
    setupModeButton (chopButton, Phraze::Mode::Chop);
    setupModeButton (chordButton, Phraze::Mode::Chord);
    setupModeButton (noteButton, Phraze::Mode::Note);
    chopButton.setToggleState (true, juce::dontSendNotification);

    previewButton.setClickingTogglesState (true);
    previewButton.onClick = [this]
    {
        previewing = previewButton.getToggleState();
        if (previewing)
        {
            processor.startPreview (loadResult.buffer, loadResult.sourceSampleRate,
                                    startSec, endSec, loadResult.rootNote);
        }
        else
        {
            processor.stopPreview();
        }
    };
    addAndMakeVisible (previewButton);

    useButton.onClick = [this]
    {
        processor.stopPreview();
        if (onDone) onDone (true, startSec, endSec, currentMode);
    };
    addAndMakeVisible (useButton);

    cancelButton.onClick = [this]
    {
        processor.stopPreview();
        if (onDone) onDone (false, 0.0, 0.0, currentMode);
    };
    addAndMakeVisible (cancelButton);

    infoLabel.setFont (juce::Font (juce::FontOptions (14.0f)));
    infoLabel.setColour (juce::Label::textColourId, PhrazeLookAndFeel::textLight);
    addAndMakeVisible (infoLabel);
    updateInfoLabel();

    addAndMakeVisible (waveform);
    setSize (900, 560);
}

TrimView::~TrimView()
{
    processor.stopPreview();
}

void TrimView::setMode (Phraze::Mode mode)
{
    currentMode = mode;
    // Switching mode shrinks an over-wide selection from the end.
    SampleImporter::clampSelection (fileLengthSec, currentMode, startSec, endSec);
    updateInfoLabel();
    waveform.repaint();
    restartPreviewIfPlaying();
}

void TrimView::updateInfoLabel()
{
    const double length = endSec - startSec;
    infoLabel.setText ("Selection: " + juce::String (length, 2) + " s  (max "
                       + juce::String (Phraze::modeMaxSeconds (currentMode), 1) + " s for "
                       + Phraze::modeToString (currentMode) + ")   File: "
                       + juce::String (fileLengthSec, 1) + " s",
                       juce::dontSendNotification);
}

void TrimView::restartPreviewIfPlaying()
{
    if (previewing)
    {
        processor.startPreview (loadResult.buffer, loadResult.sourceSampleRate,
                                startSec, endSec, loadResult.rootNote);
    }
}

double TrimView::xToSeconds (int x) const
{
    const int w = waveform.getWidth();
    if (w <= 0)
        return 0.0;
    return juce::jlimit (0.0, fileLengthSec, (double) x / (double) w * fileLengthSec);
}

int TrimView::secondsToX (double seconds) const
{
    const int w = waveform.getWidth();
    if (w <= 0 || fileLengthSec <= 0.0)
        return 0;
    return (int) (seconds / fileLengthSec * (double) w);
}

void TrimView::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff14121f));
}

void TrimView::resized()
{
    auto bounds = getLocalBounds().reduced (20);
    titleLabel.setBounds (bounds.removeFromTop (30));
    auto modeRow = bounds.removeFromTop (40);
    modeLabel.setBounds (modeRow.removeFromLeft (50));
    chopButton.setBounds (modeRow.removeFromLeft (90).reduced (2));
    chordButton.setBounds (modeRow.removeFromLeft (90).reduced (2));
    noteButton.setBounds (modeRow.removeFromLeft (90).reduced (2));
    modeRow.removeFromLeft (20);
    previewButton.setBounds (modeRow.removeFromLeft (110).reduced (2));
    bounds.removeFromTop (10);
    waveform.setBounds (bounds.removeFromTop (340));
    bounds.removeFromTop (10);
    infoLabel.setBounds (bounds.removeFromTop (24));
    bounds.removeFromTop (10);
    auto buttonRow = bounds.removeFromTop (36);
    cancelButton.setBounds (buttonRow.removeFromRight (120).reduced (2));
    useButton.setBounds (buttonRow.removeFromRight (160).reduced (2));
}

//======================================================================
// Waveform display

TrimView::WaveformDisplay::WaveformDisplay (TrimView& o) : owner (o) {}

void TrimView::WaveformDisplay::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff0d0c14));
    g.fillRoundedRectangle (bounds, 6.0f);

    const int w = getWidth();
    const int h = getHeight();
    const float midY = (float) h * 0.5f;
    const float scale = (float) h * 0.46f;

    // The waveform, drawn from the precomputed peaks.
    const int columns = juce::jmin (owner.peakColumns, w);
    for (int col = 0; col < columns; ++col)
    {
        const int peakIndex = (int) ((int64_t) col * owner.peakColumns / juce::jmax (1, w));
        const float mn = owner.peakMin[(size_t) peakIndex];
        const float mx = owner.peakMax[(size_t) peakIndex];
        const float x = (float) col;
        const float top = midY - mx * scale;
        const float bottom = midY - mn * scale;

        const double colTime = (double) col / (double) w * owner.fileLengthSec;
        const bool inSelection = colTime >= owner.startSec && colTime <= owner.endSec;
        g.setColour (inSelection ? PhrazeLookAndFeel::accentBright.withAlpha (0.85f)
                                 : juce::Colour (0xff6d6390).withAlpha (0.5f));
        g.drawLine (x, top, x, juce::jmax (top + 1.0f, bottom), 1.0f);
    }

    // The selection region.
    const int startX = owner.secondsToX (owner.startSec);
    const int endX = owner.secondsToX (owner.endSec);
    g.setColour (PhrazeLookAndFeel::accentPurple.withAlpha (0.12f));
    g.fillRect ((float) startX, 0.0f, (float) (endX - startX), (float) h);

    // The handles.
    g.setColour (PhrazeLookAndFeel::accentBright);
    g.fillRect ((float) startX - 2.0f, 0.0f, 4.0f, (float) h);
    g.fillRect ((float) endX - 2.0f, 0.0f, 4.0f, (float) h);

    // Grip dots on the handles.
    g.setColour (juce::Colours::white);
    for (float y = 8.0f; y < h - 8.0f; y += 12.0f)
    {
        g.fillEllipse ((float) startX - 1.0f, y, 2.0f, 2.0f);
        g.fillEllipse ((float) endX - 1.0f, y, 2.0f, 2.0f);
    }
}

void TrimView::WaveformDisplay::mouseDown (const juce::MouseEvent& e)
{
    const int startX = owner.secondsToX (owner.startSec);
    const int endX = owner.secondsToX (owner.endSec);

    if (std::abs (e.x - startX) <= 8)       draggingHandle = -1;
    else if (std::abs (e.x - endX) <= 8)    draggingHandle = 1;
    else if (std::abs (e.x - startX) < std::abs (e.x - endX)) draggingHandle = -1;
    else                                    draggingHandle = 1;

    mouseDrag (e);
}

void TrimView::WaveformDisplay::mouseDrag (const juce::MouseEvent& e)
{
    const double seconds = owner.xToSeconds (e.x);

    if (draggingHandle < 0) owner.startSec = seconds;
    else if (draggingHandle > 0) owner.endSec = seconds;

    SampleImporter::clampSelection (owner.fileLengthSec, owner.currentMode,
                                    owner.startSec, owner.endSec);
    owner.updateInfoLabel();
    repaint();
}

void TrimView::WaveformDisplay::mouseUp (const juce::MouseEvent&)
{
    draggingHandle = 0;
    owner.restartPreviewIfPlaying();
}
