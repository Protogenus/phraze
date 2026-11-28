#include "PianoRollView.h"
#include "PhrazeLookAndFeel.h"
#include <cmath>

namespace
{
constexpr int kMargin = 12;
constexpr int kPianoWidth = 72;
constexpr int kRulerHeight = 22;
constexpr int kGridTop = 68;
constexpr int kGridHeight = 540;
constexpr int kGridWidth = 824;
constexpr int kComponentWidth = kMargin + kPianoWidth + kGridWidth + kMargin; // 920
constexpr int kComponentHeight = 680;
constexpr int kEdgeGrabWidth = 6; // px from a note's right edge that resize it
}

PianoRollView::PianoRollView (PhrazeAudioProcessor& p,
                              std::shared_ptr<const Melody::Pattern> initialPattern,
                              const juce::String& initialName,
                              CompletionCallback onDoneIn)
    : processor (p), onDone (std::move (onDoneIn))
{
    setSize (kComponentWidth, kComponentHeight);

    if (initialPattern != nullptr)
        loadPatternIntoGrid (*initialPattern);

    nameLabel.setFont (PhrazeLookAndFeel::bodyFont (14));
    nameLabel.setColour (juce::Label::textColourId, PhrazeLookAndFeel::textMuted);
    addAndMakeVisible (nameLabel);

    nameEditor.setText (initialName.isNotEmpty() ? initialName
                        : (initialPattern != nullptr ? initialPattern->name : juce::String ("My Melody")));
    nameEditor.setFont (PhrazeLookAndFeel::bodyFont (14));
    addAndMakeVisible (nameEditor);

    infoLabel.setFont (PhrazeLookAndFeel::bodyFont (13));
    infoLabel.setColour (juce::Label::textColourId, PhrazeLookAndFeel::textMuted);
    addAndMakeVisible (infoLabel);

    hintLabel.setFont (PhrazeLookAndFeel::bodyFont (12));
    hintLabel.setColour (juce::Label::textColourId, PhrazeLookAndFeel::textMuted);
    hintLabel.setText (juce::String::fromUTF8 ("Click an empty cell to place a note. Drag a note to move it, drag its right edge to change its length. Double-click or right-click a note to delete it."),
                       juce::dontSendNotification);
    addAndMakeVisible (hintLabel);

    playButton.onClick = [this]
    {
        auto pattern = buildPattern();
        if (pattern.notes.empty())
        {
            infoLabel.setText ("Add some notes first, then press Play.", juce::dontSendNotification);
            return;
        }
        processor.triggerMelodyPreview (std::make_shared<const Melody::Pattern> (pattern));
        playing = true;
        stopButton.setEnabled (true);
        infoLabel.setText ("Playing through the vocal engine at the pattern's root.",
                           juce::dontSendNotification);
    };
    addAndMakeVisible (playButton);

    stopButton.setEnabled (false);
    stopButton.onClick = [this]
    {
        processor.stopMelody();
        playing = false;
        stopButton.setEnabled (false);
        infoLabel.setText ("", juce::dontSendNotification);
    };
    addAndMakeVisible (stopButton);

    saveButton.onClick = [this]
    {
        auto pattern = buildPattern();
        if (pattern.notes.empty())
        {
            infoLabel.setText ("Add some notes first, then press Save.", juce::dontSendNotification);
            return;
        }
        auto name = nameEditor.getText().trim();
        if (name.isEmpty())
            name = "My Melody";
        auto saved = processor.getMelodyLibrary().saveUserPattern (name, pattern);
        if (saved.isEmpty())
        {
            infoLabel.setText ("Could not save. Check the soundbank location in Settings.",
                               juce::dontSendNotification);
            return;
        }
        if (playing)
        {
            processor.stopMelody();
            playing = false;
        }
        if (onDone) onDone (saved);
    };
    addAndMakeVisible (saveButton);

    closeButton.onClick = [this]
    {
        if (playing)
            processor.stopMelody();
        if (onDone) onDone ("");
    };
    addAndMakeVisible (closeButton);

    updateInfoLabel();
}

void PianoRollView::loadPatternIntoGrid (const Melody::Pattern& pattern)
{
    notes.clear();
    if (pattern.notes.empty())
        return;

    // Pitch range: 3 octaves C2-B4 by default, expanding to fit
    // the pattern's notes (rounded to octave boundaries).
    int minNote = 127, maxNote = 0;
    for (const auto& n : pattern.notes)
    {
        minNote = juce::jmin (minNote, n.note);
        maxNote = juce::jmax (maxNote, n.note);
    }
    lowPitch  = juce::jmax (24, juce::jmin (36, (minNote / 12) * 12));
    highPitch = juce::jmin (83, juce::jmax (71, ((maxNote / 12) + 1) * 12 - 1));

    // Time: 2 bars by default, up to 4 bars. A longer pattern is
    // loaded truncated to its first 4 bars.
    int neededSteps = (int) std::ceil (pattern.lengthBeats() * 4.0 / 16.0) * 16;
    numSteps = juce::jlimit (32, maxSteps, neededSteps);

    bool truncated = false;
    for (const auto& n : pattern.notes)
    {
        int start = (int) std::lround (n.startBeats * 4.0);
        int length = juce::jmax (1, (int) std::lround (n.durationBeats * 4.0));
        if (n.note < lowPitch || n.note > highPitch || start >= numSteps)
        {
            truncated = true;
            continue;
        }
        length = juce::jmin (length, numSteps - start);
        notes.push_back ({ n.note, start, length });
    }
    if (truncated)
        infoLabel.setText ("This pattern is longer than 4 bars, so only its first 4 bars are shown.",
                           juce::dontSendNotification);
}

Melody::Pattern PianoRollView::buildPattern() const
{
    Melody::Pattern pattern;
    pattern.name = nameEditor.getText().trim();
    if (pattern.name.isEmpty())
        pattern.name = "My Melody";
    pattern.category = "User";
    pattern.bpm = 120.0;

    auto sorted = notes;
    std::sort (sorted.begin(), sorted.end(), [] (const RollNote& a, const RollNote& b)
    {
        if (a.startStep != b.startStep) return a.startStep < b.startStep;
        return a.pitch < b.pitch;
    });
    for (const auto& n : sorted)
    {
        double startBeats = n.startStep * 0.25;
        double durBeats = n.lengthSteps * 0.25;
        pattern.notes.push_back ({ n.pitch, startBeats, durBeats, 0.8f });
    }
    // The length is derived from the notes (Pattern::lengthBeats
    // is the end of the last note), so there is nothing to set.
    // Root = first note chronologically (ties: lowest pitch), the
    // same rule Melody::Pattern::loadFromMidi uses.
    if (! pattern.notes.empty())
        pattern.rootNote = pattern.notes.front().note;
    return pattern;
}

void PianoRollView::updateInfoLabel()
{
    if (infoLabel.getText().isNotEmpty())
        return;
    infoLabel.setText (juce::String (notes.size()) + (notes.size() == 1 ? " note" : " notes")
                       + "  |  " + juce::String (numSteps / 16) + (numSteps / 16 == 1 ? " bar" : " bars")
                       + "  |  " + ScaleLock::noteName (lowPitch) + " - " + ScaleLock::noteName (highPitch),
                       juce::dontSendNotification);
}

//======================================================================
// Grid geometry

int PianoRollView::stepToX (int step) const
{
    return gridBounds.getX() + (int) std::lround ((double) step * gridBounds.getWidth() / numSteps);
}

int PianoRollView::pitchToY (int pitch) const
{
    const int numRows = highPitch - lowPitch + 1;
    return gridBounds.getY() + (int) std::lround ((double) (highPitch - pitch) * gridBounds.getHeight() / numRows);
}

int PianoRollView::xToStep (int x) const
{
    const int local = juce::jlimit (0, gridBounds.getWidth() - 1, x - gridBounds.getX());
    return juce::jlimit (0, numSteps - 1, local * numSteps / gridBounds.getWidth());
}

int PianoRollView::yToPitch (int y) const
{
    const int numRows = highPitch - lowPitch + 1;
    const int local = juce::jlimit (0, gridBounds.getHeight() - 1, y - gridBounds.getY());
    return juce::jlimit (lowPitch, highPitch, highPitch - local * numRows / gridBounds.getHeight());
}

int PianoRollView::noteAt (int step, int pitch) const
{
    for (int i = 0; i < (int) notes.size(); ++i)
        if (notes[(size_t) i].pitch == pitch
            && step >= notes[(size_t) i].startStep
            && step < notes[(size_t) i].startStep + notes[(size_t) i].lengthSteps)
            return i;
    return -1;
}

//======================================================================
// Mouse

void PianoRollView::mouseDown (const juce::MouseEvent& e)
{
    if (! gridBounds.contains (e.getPosition()))
        return;

    const int step = xToStep (e.x);
    const int pitch = yToPitch (e.y);
    const int idx = noteAt (step, pitch);

    if (e.mods.isRightButtonDown())
    {
        if (idx >= 0)
        {
            notes.erase (notes.begin() + idx);
            updateInfoLabel();
            repaint();
        }
        return;
    }

    if (idx >= 0)
    {
        dragNoteIndex = idx;
        const auto& note = notes[(size_t) idx];
        const int rightEdgeX = stepToX (note.startStep + note.lengthSteps);
        dragResizing = (e.x >= rightEdgeX - kEdgeGrabWidth);
        dragStartStep = step;
        dragStartPitch = pitch;
        dragOrigStart = note.startStep;
        dragOrigPitch = note.pitch;
        dragOrigLength = note.lengthSteps;
    }
    else
    {
        // Clicking an empty cell places a 1-step note and starts
        // a move drag, so a click-and-drag places and positions
        // it in one gesture.
        notes.push_back ({ pitch, step, 1 });
        dragNoteIndex = (int) notes.size() - 1;
        dragResizing = false;
        dragStartStep = step;
        dragStartPitch = pitch;
        dragOrigStart = step;
        dragOrigPitch = pitch;
        dragOrigLength = 1;
    }
    dragMoved = false;
    updateInfoLabel();
    repaint();
}

void PianoRollView::mouseDrag (const juce::MouseEvent& e)
{
    if (dragNoteIndex < 0 || dragNoteIndex >= (int) notes.size())
        return;

    const int step = juce::jlimit (0, numSteps - 1, xToStep (e.x));
    const int pitch = yToPitch (e.y);
    auto& note = notes[(size_t) dragNoteIndex];

    if (dragResizing)
    {
        note.lengthSteps = juce::jlimit (1, numSteps - note.startStep, step - note.startStep + 1);
    }
    else
    {
        const int newStart = juce::jlimit (0, numSteps - note.lengthSteps,
                                           dragOrigStart + (step - dragStartStep));
        note.startStep = newStart;
        note.pitch = juce::jlimit (lowPitch, highPitch, dragOrigPitch + (pitch - dragStartPitch));
    }
    dragMoved = true;
    updateInfoLabel();
    repaint();
}

void PianoRollView::mouseUp (const juce::MouseEvent&)
{
    dragNoteIndex = -1;
    dragResizing = false;
}

void PianoRollView::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (! gridBounds.contains (e.getPosition()))
        return;
    const int idx = noteAt (xToStep (e.x), yToPitch (e.y));
    if (idx >= 0)
    {
        notes.erase (notes.begin() + idx);
        dragNoteIndex = -1;
        updateInfoLabel();
        repaint();
    }
}

//======================================================================
// Layout and painting

void PianoRollView::resized()
{
    nameLabel.setBounds (kMargin, 10, 48, 28);
    nameEditor.setBounds (kMargin + 52, 10, 300, 28);
    infoLabel.setBounds (kMargin + 364, 10, getWidth() - kMargin - 364 - kMargin, 28);

    gridBounds = { kMargin + kPianoWidth, kGridTop, kGridWidth, kGridHeight };

    hintLabel.setBounds (kMargin, kGridTop + kGridHeight + 6, getWidth() - 2 * kMargin, 18);

    const int buttonY = getHeight() - 42;
    const int buttonW = 90;
    const int gap = 10;
    int x = getWidth() - kMargin - 4 * buttonW - 3 * gap;
    playButton.setBounds (x, buttonY, buttonW, 30);  x += buttonW + gap;
    stopButton.setBounds (x, buttonY, buttonW, 30);  x += buttonW + gap;
    saveButton.setBounds (x, buttonY, buttonW, 30);  x += buttonW + gap;
    closeButton.setBounds (x, buttonY, buttonW, 30);
}

void PianoRollView::paint (juce::Graphics& g)
{
    g.fillAll (PhrazeLookAndFeel::panelBgDark);

    const int numRows = highPitch - lowPitch + 1;
    const double rowH = (double) gridBounds.getHeight() / numRows;
    const double stepW = (double) gridBounds.getWidth() / numSteps;

    //--- Piano strip (left): white/black key colours, note names
    //    on the C rows.
    for (int pitch = lowPitch; pitch <= highPitch; ++pitch)
    {
        const int y = pitchToY (pitch);
        const bool isBlack = ScaleLock::isBlackKey (pitch);
        g.setColour (isBlack ? PhrazeLookAndFeel::blackKey : PhrazeLookAndFeel::whiteKey);
        g.fillRect (kMargin, y, kPianoWidth - 4, (int) std::ceil (rowH));
        if (pitch % 12 == 0)
        {
            g.setColour (PhrazeLookAndFeel::textLight);
            g.setFont (PhrazeLookAndFeel::bodyFont (11));
            g.drawText (ScaleLock::noteName (pitch), kMargin + 4, y, kPianoWidth - 8,
                        (int) std::ceil (rowH), juce::Justification::centredLeft);
        }
    }

    //--- Ruler: bar numbers at each bar start.
    g.setColour (PhrazeLookAndFeel::textMuted);
    g.setFont (PhrazeLookAndFeel::bodyFont (11));
    for (int bar = 0; bar < numSteps / 16; ++bar)
    {
        const int x = stepToX (bar * 16);
        g.drawText ("Bar " + juce::String (bar + 1), x + 4, kGridTop - kRulerHeight,
                    60, kRulerHeight, juce::Justification::centredLeft);
    }

    //--- Grid.
    g.setColour (PhrazeLookAndFeel::panelBg);
    g.fillRect (gridBounds);
    // Horizontal row lines (stronger on C rows).
    for (int pitch = lowPitch; pitch <= highPitch + 1; ++pitch)
    {
        const int y = pitchToY (pitch);
        g.setColour (pitch % 12 == 0 ? PhrazeLookAndFeel::panelBorder
                                      : PhrazeLookAndFeel::panelBorder.withAlpha (0.4f));
        g.drawHorizontalLine (y, (float) gridBounds.getX(), (float) gridBounds.getRight());
    }
    // Vertical step lines (stronger on beats, strongest on bars).
    for (int step = 0; step <= numSteps; ++step)
    {
        const int x = stepToX (step);
        if (step % 16 == 0)
            g.setColour (PhrazeLookAndFeel::panelBorder);
        else if (step % 4 == 0)
            g.setColour (PhrazeLookAndFeel::panelBorder.withAlpha (0.7f));
        else
            g.setColour (PhrazeLookAndFeel::panelBorder.withAlpha (0.35f));
        g.drawVerticalLine (x, (float) gridBounds.getY(), (float) gridBounds.getBottom());
    }
    g.setColour (PhrazeLookAndFeel::panelBorder);
    g.drawRect (gridBounds);

    //--- Notes.
    for (int i = 0; i < (int) notes.size(); ++i)
    {
        const auto& note = notes[(size_t) i];
        const int x = stepToX (note.startStep);
        const int w = (int) std::lround (note.lengthSteps * stepW);
        const int y = pitchToY (note.pitch);
        const int h = (int) std::ceil (rowH) - 1;
        juce::Rectangle<float> r ((float) x + 1.0f, (float) y + 1.0f,
                                  (float) juce::jmax (4, w - 2), (float) h);
        g.setColour (i == dragNoteIndex ? PhrazeLookAndFeel::accentBright
                                        : PhrazeLookAndFeel::accentPurple);
        g.fillRoundedRectangle (r, 3.0f);
        g.setColour (PhrazeLookAndFeel::textLight.withAlpha (0.6f));
        g.drawRoundedRectangle (r, 3.0f, 1.0f);
        // Resize handle: a lighter strip on the right edge.
        g.setColour (PhrazeLookAndFeel::textLight.withAlpha (0.85f));
        g.fillRect (r.getRight() - 3.0f, r.getY() + 3.0f, 2.0f, r.getHeight() - 6.0f);
    }
}
