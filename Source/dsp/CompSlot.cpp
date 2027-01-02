#include "CompSlot.h"

namespace stcomp
{

void CompSlot::prepare (double sampleRate, int maxBlockSize, int numChannels, int qualityIndex)
{
    fs = sampleRate;
    maxBlock = maxBlockSize;
    channels = numChannels;
    quality = juce::jlimit (0, 3, qualityIndex);

    oversampler.prepare (fs, maxBlock, channels, 3);
    oversampler.setFactorIndex (quality);

    int maxOs = 0;
    for (int q = 0; q < 4; ++q) maxOs = juce::jmax (maxOs, oversampler.getLatencySamples (q));
    maxLookahead = (int) std::ceil ((double) limits::lookaheadMaxMs * 0.001 * fs);
    maxLatency = maxLookahead + maxOs;
    lookahead.prepare (channels, maxLookahead + 1);
    for (auto* line : { &dryDelay, &waitDelay }) line->prepare (channels, maxLatency + 1);
    keyDelay.prepare (channels, (kNumSlots - 1) * maxLatency + 1);
    deltaBefore.prepare (channels, maxLookahead + 1);
    deltaAfter.prepare (channels, maxOs + maxLatency + 1);

    comp.prepare (fs, maxBlock);
    character.prepare (fs * (double) st::dsp::Oversampler::factorForIndex (quality), channels);
    scEq.prepare (fs, channels);

    for (auto* b : { &detector, &listenBuf, &keyBuf, &dry, &takenBuf }) b->setSize (channels, maxBlock, false, true, true);
    for (auto* r : { &mixRamp, &shareRamp }) r->assign ((size_t) maxBlock, 1.0f);
    for (auto* s : { &outGain, &makeup, &mixAmount, &share }) s->prepare (fs, 20.0);
    placeDelays();
}

void CompSlot::reset() noexcept
{
    comp.reset();
    character.reset();
    scEq.reset();
    oversampler.reset();
    for (auto* line : { &lookahead, &dryDelay, &keyDelay, &waitDelay, &deltaBefore, &deltaAfter }) line->reset();
    for (auto* s : { &outGain, &makeup, &mixAmount, &share }) s->setCurrentAndTarget (s->getTarget());
    lastColour = 0.0f;
    clearFrame();
}

void CompSlot::setQuality (int index)
{
    quality = juce::jlimit (0, 3, index);
    oversampler.setFactorIndex (quality);
    character.prepare (fs * (double) st::dsp::Oversampler::factorForIndex (quality), channels);
    oversampler.reset();
    for (auto* line : { &lookahead, &dryDelay, &keyDelay, &waitDelay, &deltaBefore, &deltaAfter }) line->reset();
    placeDelays();
}

void CompSlot::setSettings (const SlotSettings& s) noexcept
{
    if (s.externalSidechain && ! settings.externalSidechain) keyDelay.reset();     // (nobody has fed it meanwhile)
    settings = s;
    comp.setSettings (s.comp);
    scEq.setSettings (s.sidechain);
    outGain.setTarget (st::dsp::dbToGain (s.outputDb));
    mixAmount.setTarget (juce::jlimit (0.0f, 1.0f, s.mix));
    placeDelays();
}

void CompSlot::setPlace (int samplesBefore, int samplesToWait) noexcept
{
    keyDelay.setDelay (samplesBefore);
    if (samplesToWait > 0 && ! std::exchange (waitRuns, true)) waitDelay.reset();
    wait = samplesToWait;
    placeDelays();
}

void CompSlot::placeDelays() noexcept
{
    lookaheadSamples = lookaheadFor (settings.lookaheadMs);
    lookahead.setDelay (lookaheadSamples);
    dryDelay.setDelay (getLatencySamples());
    waitDelay.setDelay (wait);
    deltaBefore.setDelay (lookaheadSamples);
    deltaAfter.setDelay (oversamplingLatency (quality) + wait);
}

void CompSlot::compress (float* const* d, const Block& b, float* const* taken) noexcept
{
    using namespace st::dsp;
    const int numCh = b.numCh, n = b.n;
    const auto mode = b.mode;
    const bool listening = b.listening;

    // ---- channel mode: which channels are detected and processed (M/S modes work on mid / side)
    const bool stereo = numCh == 2;
    const bool ms = stereo && (mode == ChannelMode::midSide || mode == ChannelMode::mid || mode == ChannelMode::side);
    int first = 0, count = numCh;
    if (stereo && (mode == ChannelMode::mid || mode == ChannelMode::left)) count = 1;
    if (stereo && (mode == ChannelMode::side || mode == ChannelMode::right)) { first = 1; count = 1; }

    // ---- detector: avoid copying main -> detector when internal, no SC EQ, no lookahead overwrite, and no M/S/listen
    const bool ext = settings.externalSidechain && b.key != nullptr && b.key->getNumChannels() > 0 && b.key->getNumSamples() >= n;
    const float* source[2] = { d[0], d[1] };
    if (ext)
    {
        const int last = b.key->getNumChannels() - 1;
        for (int c = 0; c < numCh; ++c) source[c] = b.key->getReadPointer (juce::jmin (c, last));
        const bool isLate = keyDelay.getDelay() > 0;     // the compressors before this one have made the signal late
        for (int c = 0; c < numCh; ++c)
        {
            if (! isLate) { keyDelay.feedChannel (c, source[c], n); continue; }
            float* k = keyBuf.getWritePointer (c);
            std::memcpy (k, source[c], (size_t) n * sizeof (float));
            keyDelay.processChannel (c, k, n);
            source[c] = k;
        }
        keyDelay.advance (n);
    }
    if (b.tap != nullptr) b.tap->push (source, numCh, n);
    const bool scActive = scEq.isActive();
    const float* detRead[2];
    if (! scActive && ! ms && ! listening && (ext || lookaheadSamples == 0))
    {
        detRead[0] = source[0];
        detRead[1] = numCh > 1 ? source[1] : nullptr;
    }
    else
    {
        float* det[2] = { detector.getWritePointer (0), numCh > 1 ? detector.getWritePointer (1) : nullptr };
        for (int c = 0; c < numCh; ++c) std::memcpy (det[c], source[c], (size_t) n * sizeof (float));
        if (scActive) scEq.process (det, numCh, n);
        if (listening)
            for (int c = 0; c < numCh; ++c) std::memcpy (listenBuf.getWritePointer (c), det[c], (size_t) n * sizeof (float));
        if (ms)
        {
            encodeMidSide (d[0], d[1], n);
            encodeMidSide (det[0], det[1], n);
        }
        detRead[0] = det[0];
        detRead[1] = det[1];
    }

    // ---- lookahead: the audio is late, the detector isn't (when delay == 0, processChannel only keeps ring warm)
    for (int c = 0; c < numCh; ++c) lookahead.processChannel (c, d[c], n);
    lookahead.advance (n);

    float* whole[2] = { takenBuf.getWritePointer (0), numCh > 1 ? takenBuf.getWritePointer (1) : nullptr };
    if (taken != nullptr)
        for (int c = 0; c < numCh; ++c) std::memcpy (whole[c], d[c], (size_t) n * sizeof (float));

    // ---- gain computer + ballistics (base rate), applied before the colour stage
    const float* detPtrs[2] = { detRead[first], count > 1 ? detRead[1] : nullptr };
    comp.computeGain (detPtrs, count, n);
    float grStrong = 0.0f, grSum = 0.0f;
    if (count == 2 && comp.wasLinkedMono())
    {
        float* x0 = d[0];
        float* x1 = d[1];
        const float* g = comp.getGainDb (0);
        const float* f = comp.getGain (0);
        Float4 vMin = four (0.0f), vMax = four (0.0f), vSum = four (0.0f);
        int i = 0;
        for (; i + 4 <= n; i += 4)
        {
            const Float4 vf = load4 (f + i);
            store4 (x0 + i, load4 (x0 + i) * vf);
            store4 (x1 + i, load4 (x1 + i) * vf);
            const Float4 vg = load4 (g + i);
            vMin = smaller (vMin, vg);
            vMax = larger (vMax, vg);
            vSum += vg;
        }
        const float lo = juce::jmin (juce::jmin (lane (vMin, 0), lane (vMin, 1)), juce::jmin (lane (vMin, 2), lane (vMin, 3)));
        const float hi = juce::jmax (juce::jmax (lane (vMax, 0), lane (vMax, 1)), juce::jmax (lane (vMax, 2), lane (vMax, 3)));
        grStrong = st::LevelHistory::strongerGain (lo, hi);
        grSum = lane (vSum, 0) + lane (vSum, 1) + lane (vSum, 2) + lane (vSum, 3);
        for (; i < n; ++i)
        {
            x0[i] *= f[i]; x1[i] *= f[i];
            grStrong = st::LevelHistory::strongerGain (grStrong, g[i]);
            grSum += g[i];
        }
        grSum *= 2.0f;
    }
    else
    {
        for (int k = 0; k < count; ++k)
        {
            float* x = d[first + k];
            const float* g = comp.getGainDb (k);
            const float* f = comp.getGain (k);
            Float4 vMin = four (0.0f), vMax = four (0.0f), vSum = four (0.0f);
            int i = 0;
            for (; i + 4 <= n; i += 4)
            {
                store4 (x + i, load4 (x + i) * load4 (f + i));
                const Float4 vg = load4 (g + i);
                vMin = smaller (vMin, vg);
                vMax = larger (vMax, vg);
                vSum += vg;
            }
            const float lo = juce::jmin (juce::jmin (lane (vMin, 0), lane (vMin, 1)), juce::jmin (lane (vMin, 2), lane (vMin, 3)));
            const float hi = juce::jmax (juce::jmax (lane (vMax, 0), lane (vMax, 1)), juce::jmax (lane (vMax, 2), lane (vMax, 3)));
            grStrong = st::LevelHistory::strongerGain (grStrong, st::LevelHistory::strongerGain (lo, hi));
            grSum += lane (vSum, 0) + lane (vSum, 1) + lane (vSum, 2) + lane (vSum, 3);
            for (; i < n; ++i)
            {
                x[i] *= f[i];
                grStrong = st::LevelHistory::strongerGain (grStrong, g[i]);
                grSum += g[i];
            }
        }
    }
    const float grMean = meanGain = grSum / (float) (n * count);
    if (taken != nullptr)
    {
        for (int c = 0; c < numCh; ++c)
            for (int i = 0; i < n; ++i) taken[c][i] = whole[c][i] - d[c][i];
        if (ms) decodeMidSide (taken[0], taken[1], n);
    }
    if (ms) decodeMidSide (d[0], d[1], n);

    // ---- oversampled colour: the style's harmonics + character drive (bypass oversampler completely at 1x)
    {
        const auto& info = getStyleInfo (settings.comp.style);
        const float colour = Compressor::colourAmount (settings.comp.style, grMean);
        if (quality == 0)
        {
            character.process (d, numCh, n, info.harmonics, lastColour, colour, settings.character, settings.drive);
        }
        else
        {
            juce::dsp::AudioBlock<float> block (d, (size_t) numCh, (size_t) n);
            auto up = oversampler.processUp (block);
            float* upPtrs[2] = { up.getChannelPointer (0), numCh > 1 ? up.getChannelPointer (1) : nullptr };
            character.process (upPtrs, numCh, (int) up.getNumSamples(), info.harmonics, lastColour, colour,
                               settings.character, settings.drive);
            oversampler.processDown (block);
        }
        lastColour = colour;
    }

    grDb.store (grStrong, std::memory_order_relaxed);
    detectorDb.store (comp.getDetectorDb(), std::memory_order_relaxed);
}

void CompSlot::process (float* const* x, const Block& b, float* const* sum, float* const* delta) noexcept
{
    using namespace st::dsp;
    const int numCh = b.numCh, n = b.n;
    float inPeak = 0.0f, outPeak = 0.0f;
    for (int c = 0; c < numCh; ++c)
    {
        float* r = dry.getWritePointer (c);
        std::memcpy (r, x[c], (size_t) n * sizeof (float));
        inPeak = juce::jmax (inPeak, peakOf (r, n));
        dryDelay.processChannel (c, r, n);
    }
    dryDelay.advance (n);

    float* taken[2] = { keyBuf.getWritePointer (0), numCh > 1 ? keyBuf.getWritePointer (1) : nullptr };     // (the key has been read by then)
    compress (x, b, delta != nullptr ? taken : nullptr);

    const bool moves = mixAmount.isSmoothing() || share.isSmoothing() || makeup.isSmoothing() || (b.output && outGain.isSmoothing());
    mixAmount.fillRamp (mixRamp.data(), n);
    const bool shareMoves = share.isSmoothing();
    share.fillRamp (shareRamp.data(), n);
    const float* const mx = mixRamp.data();
    const float* const sh = shareRamp.data();

    if (delta != nullptr)
    {
        // what the gain takes away of the chain's signal, in step with what the compressors before it took
        for (int c = 0; c < numCh; ++c)
        {
            float* t = taken[c];
            if (sum == nullptr)
            {
                deltaBefore.processChannel (c, delta[c], n);
                for (int i = 0; i < n; ++i) delta[c][i] += sh[i] * mx[i] * t[i];
                deltaAfter.processChannel (c, delta[c], n);
            }
            else
            {
                for (int i = 0; i < n; ++i) t[i] *= sh[i] * mx[i];
                deltaAfter.processChannel (c, t, n);
                for (int i = 0; i < n; ++i) delta[c][i] += t[i];
            }
        }
        if (sum == nullptr) deltaBefore.advance (n);
        deltaAfter.advance (n);
    }

    // ---- make-up, mix, output gain
    const float* r[2] = { dry.getReadPointer (0), numCh > 1 ? dry.getReadPointer (1) : nullptr };
    if (moves)
        for (int i = 0; i < n; ++i)
        {
            const float mk = makeup.getNext(), og = b.output ? outGain.getNext() : 1.0f;
            for (int c = 0; c < numCh; ++c) x[c][i] = (r[c][i] + mx[i] * (x[c][i] * mk - r[c][i])) * og;
        }
    else
    {
        const float og = b.output ? outGain.getCurrent() : 1.0f, wet = mx[0] * makeup.getCurrent() * og, untouched = (1.0f - mx[0]) * og;
        for (int c = 0; c < numCh; ++c)
        {
            if (untouched == 0.0f && juce::exactlyEqual (wet, 1.0f)) continue;
            for (int i = 0; i < n; ++i) x[c][i] = wet * x[c][i] + untouched * r[c][i];
        }
    }

    // ---- its share of the rack
    if (sum != nullptr)
    {
        for (int c = 0; c < numCh; ++c)
        {
            outPeak = juce::jmax (outPeak, peakOf (x[c], n));
            waitDelay.processChannel (c, x[c], n);
            for (int i = 0; i < n; ++i) sum[c][i] += sh[i] * x[c][i];
        }
        waitDelay.advance (n);
        waitRuns = true;
    }
    else
    {
        waitRuns = false;
        if (shareMoves || sh[0] < 1.0f)
            for (int c = 0; c < numCh; ++c)
                for (int i = 0; i < n; ++i) x[c][i] = r[c][i] + sh[i] * (x[c][i] - r[c][i]);
        for (int c = 0; c < numCh; ++c) outPeak = juce::jmax (outPeak, peakOf (x[c], n));
    }
    meter (inPeak, b.output ? outPeak : outPeak * outGain.getCurrent(), settings.bypass ? 0.0f : grDb.load (std::memory_order_relaxed), comp.getDetectorDb());
}

void CompSlot::meter (float inPeak, float outPeak, float gr, float det) noexcept
{
    frameIn = juce::jmax (frameIn, inPeak);
    frameOut = juce::jmax (frameOut, outPeak);
    frameGr = st::LevelHistory::strongerGain (frameGr, gr);
    frameDet = juce::jmax (frameDet, det);
}

void CompSlot::pushFrame() noexcept
{
    history.push ({ st::dsp::gainToDb (frameIn, -120.0f), st::dsp::gainToDb (frameOut, -120.0f), frameGr, frameDet });
    clearFrame();
}

} // namespace stcomp
