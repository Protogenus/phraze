#include "PhrazeVoice.h"
#include "signalsmith-stretch.h"
#include <deque>
#include <limits>

// 4-point Catmull-Rom interpolation (audit C15): the voice
// resamples the source to the host rate, and linear
// interpolation has no anti-aliasing — a resampled sine at a
// non-integer ratio shows imaging sidebands ~-30 dB.
// Catmull-Rom uses the neighbours on both sides and pushes the
// imaging down ~-50 dB, at the cost of two extra reads per
// sample. `index` is the sample at or below the position,
// `frac` the fractional part, `lastIndex` the last valid
// sample index (both neighbours are clamped to the buffer).
float PhrazeVoice::catmullRomSample (const float* data, int index, int lastIndex, float frac) noexcept
{
    const int i0 = juce::jmax (0, index - 1);
    const int i2 = juce::jmin (index + 1, lastIndex);
    const int i3 = juce::jmin (index + 2, lastIndex);
    const float y0 = data[i0];
    const float y1 = data[index];
    const float y2 = data[i2];
    const float y3 = data[i3];
    return y1 + 0.5f * frac * (y2 - y0 + frac * (2.0f * y0 - 5.0f * y1 + 4.0f * y2 - y3
        + frac * (3.0f * (y1 - y2) + y3 - y0)));
}

// The pitch shifter (Signalsmith Stretch, vendored in
// third_party/signalsmith). Pimpl so the vendored headers are
// only parsed here, not by every file that includes the voice.
//
// One stretcher per voice. It is configured for the host rate
// (presetDefault, stereo) and primed per note with outputSeek,
// so the first output aligns with the trim start. The voice
// streams the sample through it at the natural rate; the
// stretcher changes only the pitch, never the duration.
struct PhrazeVoice::VoicePitchShifter
{
    // Fixed seed so renders are deterministic (the stretcher
    // randomises phases of noisy components).
    signalsmith::stretch::SignalsmithStretch<float> stretch { 12345 };
    double preparedRate = -1.0;

    void prepare (double sampleRate)
    {
        // The Synthesiser calls setCurrentPlaybackSampleRate
        // with 0 when voices are added (before prepareToPlay).
        // A zero rate would configure the stretcher with a zero
        // block size and crash (integer divide by zero in the
        // STFT). Ignore non-positive rates; a real rate arrives
        // in prepareToPlay, and startNote prepares again.
        if (sampleRate <= 0.0 || sampleRate == preparedRate)
            return;
        // presetDefault (the library's larger-FFT preset), not
        // presetCheaper: presetCheaper's smaller FFT produced a
        // 25 Hz overlap-add ripple on shifted notes — the level
        // pumped ~15% and harmonics breathed 10-23% at exactly
        // the 25 Hz frame rate (see Tests/test_modulation_diag.cpp).
        // presetDefault removes the pump; it costs ~1.4x the CPU
        // (82% vs 54-63% of one core at 16 voices) and stays well
        // under one core.
        stretch.presetDefault (2, (float) sampleRate);
        // NO formant compensation (setFormantSemitones is left
        // at the library default: formantMultiplier 1,
        // formantCompensation false). PR #5 turned it on
        // (setFormantSemitones(0, true)) so a pitched vowel kept
        // its formants, and on a synthetic steady vowel it did:
        // the 600-900 Hz band held 28% at +7 / 34% at +12. But
        // on real choir audio the compensation destroys the
        // time-domain envelope — measured on Trina Choir
        // (Tests/test_shift_quality_diag.cpp): bare shifter at
        // +/-4 semitones keeps envCorr 0.95-0.98, with the
        // compensation on it collapses to 0.54 (fluxCorr ~0 at
        // +/-2, onset structure gone), while band drift stays
        // small. The compensation re-imposes each input frame's
        // spectral envelope, which smears real, evolving audio
        // apart. With it off the formants shift with the pitch
        // like a classic sampler (centroid x1.26 at +4) and the
        // envelope survives (0.97). The Formant knob's filter
        // bank is a separate colour control, not this.
        preparedRate = sampleRate;
    }

    void setShift (double semitones)
    {
        stretch.setTransposeSemitones ((float) semitones);
    }

    // How many input samples outputSeek needs (latency, in host
    // samples). The voice feeds this many from the trim start
    // to prime the shifter, then streams from there.
    int seekLength() const
    {
        return stretch.outputSeekLength (1.0f);
    }

    void outputSeek (const float* const* inputs, int numSamples)
    {
        stretch.outputSeek (inputs, numSamples);
        // New note: restart the level correction at unity. It
        // converges to the shift's gain within a few chunks.
        agcGain = 1.0f;
        // The AGC stays off until the shifter has settled
        // (see process()): the first chunks after a reset are
        // still filling, so their output RMS is low and the
        // target would overshoot, then decay slowly back.
        agcSamplesSinceSeek = 0;
        agcSettleSamples = seekLength();
        agcActive = false;
        agcConverged = false;
        agcTargetMean = 0.0;
        agcTargetCount = 0;
        // New note: the input-RMS history belongs to the old
        // note — clear it, or the first aligned targets would
        // compare against the previous note's tail.
        agcInHistory.clear();
        agcInHistorySamples = 0;
    }

    // Level correction for the shifter's own small level
    // factor. Without formant compensation (see prepare()) the
    // factor is near unity — measured ~0.94-0.97 at +/-4 st on
    // real choir audio, 1.00 at 0 st — so the AGC is a safety
    // net that keeps notes even in level across the keyboard,
    // not a large correction. It is a broadband gain (so it
    // cannot move the formants), and is smoothed so it cannot
    // pump. (When the compensation was on, the factor was
    // 0.38-0.67x and the AGC did real work; the compensation
    // is off now because it destroyed the envelope, but the
    // AGC stays as the safety net.)
    // ALIGNMENT: the target compares the output chunk against
    // the input chunk that PRODUCED it — the input fed
    // seekLength (~0.12 s) ago, because outputSeek makes the
    // output lag the fed input by that much. The first version
    // compared against the chunk fed in the SAME call, which
    // measured the input's own envelope change over 0.12 s
    // instead of the shifter's level factor: on Trina Choir's
    // swelling onset the early targets ran 1.18-2.59, the fast
    // attack (0.3) yanked the gain up, and the freeze locked
    // it 35-55% too hot (+0 frozen 1.54x, ideal 1.00; +4
    // 2.26x, ideal 1.63; +4 @48k 2.84x with wander) — the
    // faint distortion on the root note, plus the limiter
    // clamping the hot signal. agcInHistory holds recent
    // per-chunk input ENERGY values (not RMS) so the aligned
    // window — which straddles at most two chunks, because
    // seekLength is not a multiple of the host block size —
    // can be combined exactly instead of picking one
    // neighbouring chunk. (Picking one chunk biased the
    // window ~172 samples forward at 44.1 kHz, which
    // inflated the early targets on a rising envelope and
    // froze the gain ~11% hot at +0 and ~26% hot at -4.)
    // Measured with it: sine/vowel/ooh all 1.02-1.14x at
    // +7/+12/+16 st, vowel band energies unchanged.
    // The correction only starts once the shifter has
    // settled after a note start: measuring during the
    // priming fill makes the target overshoot, and the slow
    // release then drags the level down over ~1 s on every
    // note (a 50% slow swell, visible in the modulation
    // test as root RMS depth 0.515). Waiting out the
    // priming length keeps the gain flat from the start.
    // Once converged, the gain tracks only slowly and
    // symmetrically: the per-chunk target jitters ~2% as
    // STFT frames slide past the 512-sample chunks, and
    // chasing that jitter with the fast attack makes the
    // gain wander (a 5% slow drift in the modulation test).
    // After convergence the gain is frozen: the
    // compensation factor is a property of the shift and
    // the sample, roughly constant for a note, so a frozen
    // gain restores the level without wandering. (Slow
    // tracking was tried: it let the gain creep after the
    // target and made the fifth's depth worse, 0.078.)
    float agcGain = 1.0f;
    int agcSamplesSinceSeek = 0;
    int agcSettleSamples = 0;
    bool agcActive = false;
    bool agcConverged = false;
    double agcTargetMean = 0.0; // running mean of the aligned targets since activation
    int agcTargetCount = 0;
    struct AgcHistoryEntry { double energy; int numSamples; };
    std::deque<AgcHistoryEntry> agcInHistory;
    int agcInHistorySamples = 0;

    void process (const float* const* inputs, int numSamples, float* const* outputs)
    {
        if (numSamples <= 0)
            return;

        // Input RMS (both channels) before the shifter.
        double inEnergy = 0.0;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < numSamples; ++i)
            {
                const double s = inputs[c][i];
                inEnergy += s * s;
            }
        const double inRms = std::sqrt (inEnergy / (2.0 * numSamples));

        stretch.process (inputs, numSamples, outputs, numSamples);

        // Output RMS (both channels) before the gain.
        double outEnergy = 0.0;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < numSamples; ++i)
            {
                const double s = outputs[c][i];
                outEnergy += s * s;
            }
        const double outRms = std::sqrt (outEnergy / (2.0 * numSamples));

        // Record this chunk's input energy and trim the
        // history to a seekLength + one-chunk window, so it
        // always covers the take-window the aligned RMS is
        // computed from (see below). The trim is by sample
        // count, so it holds for any host block size (FL's
        // variable blocks included). The 1024-entry cap is
        // a safety net for pathological tiny chunks; at
        // normal block sizes the window holds ~13 entries.
        agcInHistory.push_back ({ inEnergy, numSamples });
        agcInHistorySamples += numSamples;
        while (! agcInHistory.empty()
               && agcInHistorySamples - agcInHistory.front().numSamples
                      > agcSettleSamples + numSamples)
        {
            agcInHistorySamples -= agcInHistory.front().numSamples;
            agcInHistory.pop_front();
        }
        while (agcInHistory.size() > 1024)
        {
            agcInHistorySamples -= agcInHistory.front().numSamples;
            agcInHistory.pop_front();
        }

        // The AGC only runs once the shifter has settled
        // after outputSeek: during the priming fill the
        // output RMS is low, so the target would overshoot
        // and the slow release would drag the level down
        // over ~1 s on every note. It also waits until the
        // input-energy history covers a full seekLength plus
        // one chunk, so the first target it uses is a properly
        // aligned one (see below) — one call later, ~12 ms.
        agcSamplesSinceSeek += numSamples;
        if (agcSamplesSinceSeek >= agcSettleSamples
            && agcInHistorySamples >= agcSettleSamples + numSamples)
            agcActive = true;

        // Aligned input RMS: the energy of the fed input over
        // the window that produced THIS output chunk — the
        // numSamples-wide window ending seekLength samples
        // before the end of the fed history. Walked backward
        // from the deque end so the window is exact even
        // though seekLength is not a multiple of the chunk
        // size (the window straddles at most two entries;
        // each contributes its overlapped fraction of its
        // energy). Falls back to the current chunk if the
        // history does not cover the window yet — the target
        // is not used until activation anyway.
        double alignedInRms = inRms;
        {
            double alignedEnergy = 0.0;
            int covered = 0;
            int consumedFromEnd = 0;
            for (auto it = agcInHistory.rbegin();
                 it != agcInHistory.rend() && covered < numSamples; ++it)
            {
                const int n = it->numSamples;
                // This entry spans distances [consumedFromEnd,
                // consumedFromEnd + n) from the deque end; the
                // take-window spans [seekLength, seekLength +
                // numSamples).
                const int overlapStart = std::max (consumedFromEnd, agcSettleSamples);
                const int overlapEnd = std::min (consumedFromEnd + n,
                                                 agcSettleSamples + numSamples);
                if (overlapEnd > overlapStart)
                {
                    const int overlap = overlapEnd - overlapStart;
                    alignedEnergy += it->energy * ((double) overlap / (double) n);
                    covered += overlap;
                }
                consumedFromEnd += n;
                if (consumedFromEnd >= agcSettleSamples + numSamples)
                    break;
            }
            if (covered >= numSamples)
                alignedInRms = std::sqrt (alignedEnergy / (2.0 * numSamples));
        }

        if (agcActive && ! agcConverged && alignedInRms > 1e-4 && outRms > 1e-6)
        {
            const double target = alignedInRms / outRms;
            // Converge to the RUNNING MEAN of the aligned
            // targets, not the instantaneous one. The
            // per-chunk target jitters ~±20% as STFT frames
            // slide past the host chunks (at +4: 0.84-1.39),
            // so freezing on one chunk is luck-dependent:
            // at 48 kHz it never landed within 2% and the
            // gain wandered ±22% for the whole note, and at
            // 44.1 kHz it locked 6-11% off the true factor.
            // The mean is the true level factor (it is
            // constant for a note at a fixed shift); the
            // gain slews to it with the same fast-up /
            // slow-down coefficients and freezes within 2%
            // of it, deterministically.
            ++agcTargetCount;
            agcTargetMean += (target - agcTargetMean) / agcTargetCount;
            const double clamped = std::min (8.0, std::max (0.25, agcTargetMean));
            const double diff = clamped - agcGain;
            // Fast initial convergence from 1.0 to the
            // shift's true gain (a few chunks). Once the
            // gain is within 2% of the mean target, freeze
            // it: the factor is constant for the note, and
            // any further chasing only adds wander.
            const double coeff = diff > 0.0 ? 0.3 : 0.05;
            agcGain = (float) (agcGain + diff * coeff);
            if (std::abs (clamped - agcGain) < 0.02)
                agcConverged = true;
        }

        if (agcGain != 1.0f)
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < numSamples; ++i)
                    outputs[c][i] *= agcGain;
    }
};

PhrazeVoice::PhrazeVoice (VoiceSettings& voiceSettings, bool enableFormant)
    : settings (voiceSettings), formantEnabled (enableFormant),
      shifter (std::make_unique<VoicePitchShifter>())
{
}

PhrazeVoice::~PhrazeVoice() = default;

bool PhrazeVoice::canPlaySound (juce::SynthesiserSound* sound)
{
    return dynamic_cast<PhrazeSound*> (sound) != nullptr;
}

void PhrazeVoice::setCurrentPlaybackSampleRate (double newRate)
{
    SynthesiserVoice::setCurrentPlaybackSampleRate (newRate);
    // The Synthesiser calls this with 0 when voices are added
    // (before prepareToPlay). Keep the last valid rate instead:
    // startNote divides by hostSampleRate, and the shifter is
    // only prepared for a real rate (see VoicePitchShifter).
    if (newRate > 0.0)
        hostSampleRate = newRate;
    adsr.setSampleRate (hostSampleRate);
    formantL.prepare (hostSampleRate);
    formantR.prepare (hostSampleRate);
    if (shifter != nullptr)
        shifter->prepare (hostSampleRate);
    // Pre-allocate the scratch buffers now (preparation, not
    // the render path), so the first note allocates nothing.
    prepareScratchBuffers();
}

void PhrazeVoice::ensureScratchCapacity (int numSamples)
{
    if ((int) inL.size() < numSamples)
    {
        inL.resize ((size_t) numSamples);
        inR.resize ((size_t) numSamples);
        outL.resize ((size_t) numSamples);
        outR.resize ((size_t) numSamples);
    }
    if (shifter != nullptr)
    {
        const int seekLen = shifter->seekLength();
        if (seekLen > 0 && (int) seekL.size() < seekLen)
        {
            // resize() value-initialises the new elements to 0,
            // so the buffers are zeroed for the dummy seek below.
            seekL.resize ((size_t) seekLen);
            seekR.resize ((size_t) seekLen);
        }
    }
}

void PhrazeVoice::prepareScratchBuffers()
{
    ensureScratchCapacity (kMaxPreallocatedBlock);
    // Prime the shifter's internal buffers (its STFT process
    // buffer and pre-roll buffer) with a dummy seek, so the
    // first real note does not allocate inside the library
    // either. outputSeek resets the stretcher first, and
    // startNote re-seeks with the real trim audio, so this
    // state is discarded — it only sizes the buffers.
    if (shifter != nullptr && shifter->preparedRate > 0.0)
    {
        const int seekLen = shifter->seekLength();
        if (seekLen > 0 && (int) seekL.size() >= seekLen)
        {
            const float* in[2] = { seekL.data(), seekR.data() };
            shifter->outputSeek (in, seekLen);
        }
    }
}

double PhrazeVoice::getTargetShift() const
{
    if (currentSound == nullptr)
        return 0.0;

    const double totalShift = (double) settings.pitchSt.load()
                            + (double) settings.transposeSt.load()
                            + (double) settings.tuneSt.load();

    return (double) currentNote - currentSound->rootNote + totalShift;
}

void PhrazeVoice::updateAdsr()
{
    const auto mode = static_cast<Phraze::Mode> (settings.mode.load());
    float decaySec = 0.15f, sustain = 0.0f;
    Phraze::modeDefaultDecaySustain (mode, decaySec, sustain);

    const float attack = settings.attackMs.load() / 1000.0f;
    const float release = settings.releaseMs.load() / 1000.0f;

    if (attack != lastAttack || decaySec != lastDecay
        || sustain != lastSustain || release != lastRelease)
    {
        lastAttack = attack; lastDecay = decaySec;
        lastSustain = sustain; lastRelease = release;
        adsr.setParameters (juce::ADSR::Parameters (attack, decaySec, sustain, release));
    }
}

void PhrazeVoice::startNote (int midiNoteNumber, float newVelocity,
                             juce::SynthesiserSound* sound,
                             int /*currentPitchWheelPosition*/)
{
    const auto* phrazeSound = dynamic_cast<PhrazeSound*> (sound);
    if (phrazeSound == nullptr || phrazeSound->sample == nullptr
        || phrazeSound->getTrimEndSamples() <= phrazeSound->getTrimStartSamples())
    {
        clearCurrentNote();
        return;
    }

    // Glide is a proper portamento: when glideMs > 0, a new note
    // slides the pitch shift from the previous note's shift
    // (semitones) to the new note's shift. It applies whether or
    // not the previous note is still held. With Glide at 0 (the
    // default) the stored shift is ignored, so chops stay clean;
    // turning the knob up gives an audible slide. (An earlier fix
    // restricted glide to a true legato retrigger, which made the
    // knob do nothing in Chop mode because the choke kills the
    // previous voice first — so Glide never engaged.)
    currentSound = phrazeSound;
    currentNote = midiNoteNumber;
    velocity = newVelocity;
    noteIsOn = true;
    samplesPlayed = 0;

    naturalRatio = currentSound->sourceSampleRate / hostSampleRate;
    const int trimStart = currentSound->getTrimStartSamples();

    // Slice selection: with slices, the note plays its own slice
    // (slice 0 on the root key, slice 1 on root+1, clamped to the
    // last slice) instead of the whole trim. The slice is still
    // pitch-shifted to the note, exactly like the trim is. The
    // effective start is the slice start clamped into the trim,
    // and the stop is the nearer of the slice end and the trim
    // end (recomputed each block, so a trim drag still caps a
    // playing slice). Without slices both stay at the trim, so
    // single-sample behaviour is unchanged.
    int sliceEnd = std::numeric_limits<int>::max();
    int noteStart = trimStart;
    const int sliceIndex = PhrazeSound::sliceIndexForNote (
        midiNoteNumber, currentSound->rootNote, (int) currentSound->slices.size());
    if (sliceIndex >= 0)
    {
        const auto& slice = currentSound->slices[(size_t) sliceIndex];
        noteStart = juce::jmax (trimStart, slice.first);
        sliceEnd = slice.second;
    }
    noteTrimStartSamples = noteStart;
    noteEndSamples = sliceEnd;

    // Glide (audit C17): the previous shift is tracked at
    // processor level. The exchange atomically reads the last
    // shift and stores this note's target, so two notes
    // starting in the same block chain correctly, and the value
    // is reset on a sound swap (no stale glide).
    const double target = getTargetShift();
    if (settings.glideMs.load() > 0.0f && settings.hasLastShift.load())
        currentShift = settings.lastShift.exchange (target);
    else
    {
        currentShift = target;
        settings.lastShift.store (target);
        settings.hasLastShift.store (true);
    }

    // Steal crossfade (audit C16): if JUCE stole this voice
    // for the new note, the old note was cut dead in the
    // previous block. Crossfade from its last output sample
    // over 3 ms instead of starting from a discontinuity. The
    // steal only counts if it happened in the immediately
    // preceding block — a voice that has sat idle since a
    // panic stop (All Sound Off) has a stale last output, and
    // crossfading from it would add a blip, not remove one.
    if (wasStolen && blocksSinceStop <= 1)
    {
        stealCrossfadeTotal = stealCrossfadeRemaining
            = juce::jmax (1, (int) (0.003 * hostSampleRate));
        stealFromL = lastOutputL;
        stealFromR = lastOutputR;
    }
    else
    {
        stealCrossfadeRemaining = 0;
    }
    wasStolen = false;
    blocksSinceStop = 0;

    // Prime the shifter so its first output aligns with the trim
    // start (no latency gap on note-on). outputSeek consumes the
    // first L samples of the trim region; the input position
    // continues from there. The priming reads past the trim end
    // into the rest of the file (not zeros): the shifter's input
    // runs ahead of its output by its latency, so if the trim is
    // extended while the voice is playing, the pipeline already
    // holds the correct continuation instead of zeros that would
    // come out as a silence hole. The voice's outputs are still
    // capped at the trim length, so the extra audio is only heard
    // if the trim actually extends. Only the end of the file is
    // zero-padded (the trim cannot extend past it).
    shifter->prepare (hostSampleRate);
    shifter->setShift (currentShift);
    const int seekLen = shifter->seekLength();
    if ((int) seekL.size() < seekLen)
    {
        seekL.resize ((size_t) seekLen);
        seekR.resize ((size_t) seekLen);
    }
    const int numChannels = currentSound->sample->getNumChannels();
    const int lastIndex = currentSound->sample->getNumSamples() - 1;
    const int chR = numChannels > 1 ? 1 : 0;
    // Read pointers hoisted out of the loop (audit B8), and
    // Catmull-Rom interpolation (audit C15) in place of the
    // linear interpolation, which had no anti-aliasing.
    const float* srcL = currentSound->sample->getReadPointer (0);
    const float* srcR = currentSound->sample->getReadPointer (chR);
    double pos = (double) noteTrimStartSamples;
    for (int i = 0; i < seekLen; ++i)
    {
        if (pos < (double) (lastIndex + 1))
        {
            const int index = (int) pos;
            const float frac = (float) (pos - (double) index);
            seekL[(size_t) i] = catmullRomSample (srcL, index, lastIndex, frac);
            seekR[(size_t) i] = catmullRomSample (srcR, index, lastIndex, frac);
            pos += naturalRatio;
        }
        else
        {
            seekL[(size_t) i] = 0.0f;
            seekR[(size_t) i] = 0.0f;
        }
    }
    const float* seekIn[2] = { seekL.data(), seekR.data() };
    shifter->outputSeek (seekIn, seekLen);
    sourcePosition = pos;

    updateAdsr();
    // Reset the formant filter state per note (audit B9): the
    // filters are stateful, and a new note starting with the
    // previous note's filter state smears the attack.
    formantL.reset();
    formantR.reset();
    adsr.noteOn();
}

void PhrazeVoice::finishVoice()
{
    currentSound = nullptr;
    noteIsOn = false;
    playheadFraction.store (-1.0f);
    // The processor-level lastShift is deliberately NOT cleared
    // here: Glide is a portamento, and the next note slides from
    // the shift this voice last played at. With Glide at 0 (the
    // default) the stored shift is ignored, so there is no
    // smear. (It is reset on a sound swap, in setActiveSound.)
    clearCurrentNote();
    adsr.reset();
}

void PhrazeVoice::stopNote (float /*velocity*/, bool allowTailOff)
{
    noteIsOn = false;
    if (allowTailOff)
    {
        adsr.noteOff();
    }
    else
    {
        // Instant stop (a JUCE voice steal, or All Sound Off).
        // If the voice was sounding, the new note that steals
        // it crossfades from the last output sample (audit
        // C16) — record the steal here; startNote consumes it.
        // blocksSinceStop is reset so the steal only counts if
        // the new note starts in the immediately following
        // block (a panic stop followed by a much later note
        // must not crossfade from a stale value).
        if (currentSound != nullptr)
        {
            wasStolen = true;
            blocksSinceStop = 0;
        }
        finishVoice();
    }
}

void PhrazeVoice::startQuickRelease()
{
    if (currentSound == nullptr)
        return;
    // Fast 4 ms release for the Chop/Chord choke (audit A3).
    // updateAdsr() refreshes the cached ADSR values from the
    // live knobs first; the release is then shortened to 4 ms
    // and lastRelease updated, so updateAdsr() restores the
    // real release on the next startNote instead of thinking
    // it is already set. The voice fades out and finishes
    // itself when the envelope ends.
    updateAdsr();
    lastRelease = 0.004f;
    adsr.setParameters (juce::ADSR::Parameters (lastAttack, lastDecay, lastSustain, lastRelease));
    noteIsOn = false;
    adsr.noteOff();
}

void PhrazeVoice::renderNextBlock (juce::AudioBuffer<float>& outputBuffer,
                                   int startSample, int numSamples)
{
    if (currentSound == nullptr || currentSound->sample == nullptr)
    {
        // Idle: count the blocks since the voice stopped, so
        // startNote can tell a fresh steal (previous block)
        // from a stale one (audit C16).
        ++blocksSinceStop;
        return;
    }

    updateAdsr();

    if (formantEnabled)
    {
        const float formant = settings.formant.load();
        formantL.setFormant (formant);
        formantR.setFormant (formant);
    }

    const auto mode = static_cast<Phraze::Mode> (settings.mode.load());
    const double modeMaxSamples = Phraze::modeMaxSeconds (mode) * hostSampleRate;
    const double glideMs = (double) settings.glideMs.load();
    const double glideSamples = glideMs * hostSampleRate / 1000.0;
    // The target shift is computed once per block (audit B6):
    // it only changes when the note, pitch, transpose or tune
    // changes, and the old code called getTargetShift() (3
    // atomic loads) once per shifter chunk.
    const double targetShift = getTargetShift();

    const auto& buffer = *currentSound->sample;
    const int numChannels = buffer.getNumChannels();
    // Loaded once per block: the trim is atomic (the waveform can
    // move it from the message thread), so a change mid-block
    // takes effect on the next block. The stop is the nearer of
    // the trim end and this note's slice end (INT_MAX without
    // slices), so a slice never plays past its own end even if
    // the trim is longer.
    const int trimEnd = juce::jmin (currentSound->getTrimEndSamples(), noteEndSamples);
    const int lastIndex = buffer.getNumSamples() - 1;
    const double totalSamples = (double) buffer.getNumSamples();

    // How many outputs this voice will produce in total: the
    // shorter of the trim length and the mode max, both in host
    // (output) samples. The played length is therefore the trim
    // length regardless of pitch — an octave up is the same
    // length as the root, and a chord's tones end together.
    // Recomputed each block from the CURRENT trim end: the trim
    // can move while a note is held (waveform handles), and the
    // voice must stop at the new end, not the length it started
    // with.
    const double curTrimLenHost = (double) (trimEnd - noteTrimStartSamples)
                                * hostSampleRate / currentSound->sourceSampleRate;
    const int maxOutputs = (int) std::min (juce::jmax (0.0, curTrimLenHost), modeMaxSamples);
    // 5 ms fade-out over the last outputs, so a chop cut
    // mid-waveform does not click. The trim region used to be
    // baked into the stored sample with fades at both ends; the
    // stored sample is now the full file, so the fade has to
    // happen here. The start is covered by the ADSR attack.
    const double endFadeSamples = 0.005 * hostSampleRate;

    // Scratch buffers for the shifter, grown only when the host
    // block grows, so the audio thread does not allocate per
    // block.
    if ((int) inL.size() < numSamples)
    {
        inL.resize ((size_t) numSamples);
        inR.resize ((size_t) numSamples);
        outL.resize ((size_t) numSamples);
        outR.resize ((size_t) numSamples);
    }

    int produced = 0; // outputs written this call
    while (produced < numSamples)
    {
        if (! noteIsOn && ! adsr.isActive())
        {
            finishVoice();
            return;
        }

        const int remainingOutputs = maxOutputs - samplesPlayed;
        if (remainingOutputs <= 0)
        {
            // One-shot: the trim or the mode's time is up.
            settings.lastShift.store (currentShift);
            settings.hasLastShift.store (true);
            finishVoice();
            return;
        }

        const int chunk = juce::jmin (numSamples - produced, remainingOutputs);

        // Glide slew toward the target shift (semitones). The
        // coefficient is per-sample (time constant =
        // glideSamples), so the advance for this chunk is the
        // exact closed form of applying it `chunk` times —
        // advancing once per chunk with the per-sample
        // coefficient would stretch a 200 ms glide to ~102 s at
        // 512-sample blocks, and the speed would change with the
        // host's block size. The shifter applies the shift at
        // its spectrum boundaries, so a glide moves in ~40 ms
        // steps — fine for this knob (default 0, off).
        if (glideMs <= 0.0)
            currentShift = targetShift;
        else
            currentShift = targetShift - (targetShift - currentShift) * std::exp (-(double) chunk / glideSamples);
        shifter->setShift (currentShift);

        // Feed the shifter the next chunk of source at the
        // natural rate. Past the trim end we keep feeding the
        // file's audio (up to the end of the file), NOT zeros:
        // the shifter's input runs ahead of its output by its
        // latency, so zeros fed here would already be queued in
        // its pipeline if the trim is extended before the voice
        // finishes — they would come out as a silence hole and
        // cut off the later audio. Feeding the real continuation
        // keeps the input timeline aligned with output time; the
        // voice's outputs are still capped at the trim length
        // (remainingOutputs), so the extra audio is only heard
        // if the trim actually extends. Only the end of the file
        // is zero-fed (to flush the shifter's tail), and the trim
        // cannot extend past it.
        // Read pointers are hoisted out of the loop (audit B8)
        // and the resampling is Catmull-Rom (audit C15), not
        // linear — linear interpolation has no anti-aliasing.
        const float* srcL = buffer.getReadPointer (0);
        const float* srcR = buffer.getReadPointer (numChannels > 1 ? 1 : 0);
        for (int i = 0; i < chunk; ++i)
        {
            if (sourcePosition < totalSamples)
            {
                const int index = (int) sourcePosition;
                const float frac = (float) (sourcePosition - (double) index);
                inL[(size_t) i] = catmullRomSample (srcL, index, lastIndex, frac);
                inR[(size_t) i] = catmullRomSample (srcR, index, lastIndex, frac);
                sourcePosition += naturalRatio;
            }
            else
            {
                inL[(size_t) i] = 0.0f;
                inR[(size_t) i] = 0.0f;
            }
        }

        const float* inCh[2] = { inL.data(), inR.data() };
        float* outCh[2] = { outL.data(), outR.data() };
        shifter->process (inCh, chunk, outCh);

        for (int i = 0; i < chunk; ++i)
        {
            const float env = adsr.getNextSample();
            const double remainingToEnd = (double) (remainingOutputs - i);
            const float endFade = remainingToEnd < endFadeSamples
                ? (float) juce::jlimit (0.0, 1.0, remainingToEnd / endFadeSamples) : 1.0f;
            const float gain = env * velocity * endFade;

            float final0 = 0.0f, final1 = 0.0f;
            if (outputBuffer.getNumChannels() > 0)
            {
                final0 = formantEnabled
                    ? formantL.processSample (outL[(size_t) i] * gain, 0)
                    : outL[(size_t) i] * gain;
            }
            if (outputBuffer.getNumChannels() > 1)
            {
                final1 = formantEnabled
                    ? formantR.processSample (outR[(size_t) i] * gain, 1)
                    : outR[(size_t) i] * gain;
            }

            // Steal crossfade (audit C16): the stolen note was
            // cut dead; blend from its last output sample over
            // the first 3 ms of this note instead of starting
            // from a discontinuity.
            if (stealCrossfadeRemaining > 0)
            {
                const float t = 1.0f - (float) stealCrossfadeRemaining / (float) stealCrossfadeTotal;
                final0 = final0 * t + stealFromL * (1.0f - t);
                final1 = final1 * t + stealFromR * (1.0f - t);
                --stealCrossfadeRemaining;
            }

            if (outputBuffer.getNumChannels() > 0)
                outputBuffer.addSample (0, startSample + produced + i, final0);
            if (outputBuffer.getNumChannels() > 1)
                outputBuffer.addSample (1, startSample + produced + i, final1);

            lastOutputL = final0;
            lastOutputR = final1;
        }

        produced += chunk;
        samplesPlayed += chunk;
    }

    settings.lastShift.store (currentShift);
    settings.hasLastShift.store (true);

    // Playback position for the editor's waveform display, as a
    // fraction of the FULL sample (the waveform shows the whole
    // file, so the line moves inside the trim region). The
    // audible position is the output position (samplesPlayed),
    // mapped back to source samples at the natural rate — the
    // shifter's latency means the input position runs ahead of
    // what is heard. It is measured from the trim start the
    // note STARTED at (noteTrimStartSamples): the voice keeps
    // reading from there even if the trim start moves while the
    // note is held, so using the current trim start would move
    // the playhead even though the audio did not move.
    if (currentSound != nullptr && currentSound->sample != nullptr)
    {
        const double audibleSource = (double) noteTrimStartSamples
                                   + (double) samplesPlayed * naturalRatio;
        playheadFraction.store (totalSamples > 0.0
            ? (float) juce::jlimit (0.0, 1.0, audibleSource / totalSamples)
            : 0.0f);
    }

    if (! noteIsOn && ! adsr.isActive())
        finishVoice();
}
